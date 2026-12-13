// game.js - builds the game in the browser from the player's own program file and links it to the runtime.
//   1. starts the runtime (rt.wasm: our code only)
//   2. translates the player's DDRSEU program to a WebAssembly module (translate.js)
//   3. puts the translated functions into the runtime's function table and hands the runtime the program's
//      tables (functions, imports, segments, links: rt/link.c)
// After this, the caller runs load_exe() and start() as before.
import { Translator } from './translate.js';

// The runtime was written against this one version of DDR S (European 1.1.5): a few addresses in rt/ are
// that program's (the input thread's globals, rt/uikit.c). Another version is refused by load_exe().
export const EXPECTED = { size: 1917984, crc32: 0x91365491, label: 'DDR S, European version 1.1.5' };

export function crc32(u8) {
  let t = crc32.t;
  if (!t) { t = crc32.t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; } }
  let c = 0xFFFFFFFF;
  for (let i = 0; i < u8.length; i++) c = t[(c ^ u8[i]) & 0xFF] ^ (c >>> 8);
  return (c ^ 0xFFFFFFFF) >>> 0;
}

// rtModule: compiled rt.wasm; env: the page's js_* functions (they get the runtime instance via setInstance)
// cachedGame: optional bytes of a game module built earlier from the same program (skips the translation)
export async function buildGame({ rtModule, env, exe, progress = () => {}, log = console.log, cachedGame = null, onRuntime = () => {} }) {
  const rt = await WebAssembly.instantiate(rtModule, { env });
  const ex = rt.exports;
  onRuntime(rt);
  const mem = () => new Uint8Array(ex.memory.buffer);
  const enc = new TextEncoder();
  const cstr = (s) => { const b = enc.encode(s + '\0'); const p = ex.host_alloc(b.length); mem().set(b, p); return p; };
  const names = new Map(), seen = new Map();
  const nameAddr = (n) => { if (!names.has(n)) names.set(n, cstr(n)); return names.get(n); };
  const seenAddr = (n) => { if (!seen.has(n)) { const p = ex.host_alloc(4); new DataView(ex.memory.buffer).setUint32(p, 0, true); seen.set(n, p); } return seen.get(n); };

  const tr = new Translator(exe, { rtHas: (fn) => typeof ex[fn] === 'function', guestBase: ex.guest_base(), nameAddr, seenAddr });
  let bytes = cachedGame;
  if (!bytes) {
    const t0 = Date.now();
    bytes = tr.build(progress);
    log(`[translate] ${tr.funcs.length} functions translated to WebAssembly in ${Date.now() - t0} ms (${(bytes.length / 1048576).toFixed(1)} MB)` +
        (tr.problems.length ? `, ${tr.problems.length} instructions not translated` : ''));
    for (const p of tr.problems.slice(0, 20)) log('[translate] not translated: ' + p);
  } else {
    for (const n of tr.placeholders) { nameAddr(n); seenAddr(n); }   // (the cached module points at these: same order of allocation)
  }
  const imports = { rt: { memory: ex.memory } };
  for (const [, n] of tr.importFuncs) imports.rt[n] = ex[n];
  const gameModule = await WebAssembly.compile(bytes);
  const game = await WebAssembly.instantiate(gameModule, imports);
  const gx = game.exports;

  // the shared function table: the program's functions and the placeholders, after the runtime's own entries
  const table = ex.__indirect_function_table;
  const tableIndex = new Map();
  const put = (fn) => { const i = table.length; table.grow(1); table.set(i, fn); return i; };
  const funcIdx = tr.funcs.map(([a]) => put(gx['f' + a.toString(16)]));
  for (const [n, f] of tr.placeholders.entries()) tableIndex.set(f, put(gx['p' + n]));
  const importFnIndex = (name) => {
    const fn = 'I_' + name.replace(/[^A-Za-z0-9_]/g, '_');
    if (typeof ex[fn] === 'function') { if (!tableIndex.has(fn)) tableIndex.set(fn, put(ex[fn])); return tableIndex.get(fn); }
    return tableIndex.get(name);
  };

  // the program's tables, in runtime memory (layouts: rt/cpu.h)
  const words = (n) => { const p = ex.host_alloc(n * 4); return [p, new DataView(ex.memory.buffer)]; };
  const set = (k, v) => { if (!ex.link_set(cstr(k), v >>> 0)) throw new Error('runtime does not know ' + k); };
  {
    const [p, dv] = words(2 * tr.funcs.length);
    tr.funcs.forEach(([a], i) => { dv.setUint32(p + 8 * i, a, true); dv.setUint32(p + 8 * i + 4, funcIdx[i], true); });
    set('func_table', p); set('func_count', tr.funcs.length);
  }
  {
    const imps = [...tr.imports.entries()].sort((x, y) => x[0] - y[0]);
    const [p] = words(4 * imps.length);
    imps.forEach(([a, n], i) => {
      const dv = new DataView(ex.memory.buffer), o = p + 16 * i, isStub = a >= tr.stubLo && a < tr.stubHi;
      dv.setUint32(o, a, true); dv.setUint32(o + 4, nameAddr(n), true); dv.setUint32(o + 8, importFnIndex(n), true); dv.setUint32(o + 12, isStub ? 1 : 0, true);
    });
    set('import_table', p); set('import_count', imps.length);
    const binds = imps.filter(([a]) => !(a >= tr.stubLo && a < tr.stubHi)).map(([a, n]) => [a, n, 0]).concat(tr.m.extRelocs().map(([a, n]) => [a, n, 1]));
    const [q] = words(3 * binds.length);
    binds.forEach(([a, n, add], i) => { const dv = new DataView(ex.memory.buffer), o = q + 12 * i; dv.setUint32(o, a, true); dv.setUint32(o + 4, nameAddr(n), true); dv.setUint32(o + 8, add, true); });
    set('bind_table', q); set('bind_count', binds.length);
  }
  {
    const segs = tr.m.segments.filter((s) => s.name === '__TEXT' || s.name === '__DATA');
    const [p] = words(4 * segs.length);
    segs.forEach((s, i) => { const dv = new DataView(ex.memory.buffer), o = p + 16 * i; dv.setUint32(o, s.vm, true); dv.setUint32(o + 4, s.vs, true); dv.setUint32(o + 8, s.fo, true); dv.setUint32(o + 12, s.fs, true); });
    set('seg_table', p); set('seg_count', segs.length);
  }
  set('exe_size', EXPECTED.size); set('exe_crc32', EXPECTED.crc32);
  const mif = tr.m.section('__DATA', '__mod_init_func');
  set('mod_init_addr', mif.addr); set('mod_init_count', mif.size / 4);
  for (const [nm, sect] of [['classlist', '__objc_classlist'], ['catlist', '__objc_catlist'], ['selrefs', '__objc_selrefs']]) {
    const s = tr.m.section('__DATA', sect);
    set(`objc_${nm}_addr`, s ? s.addr : 0); set(`objc_${nm}_count`, s ? s.size / 4 : 0);
  }
  const named = new Map(tr.funcs.map(([a, n]) => [n, a]));
  for (const [want, key] of [['_main', 'main_addr'], ['_igl3D_RenderAllScenes', 'addr_igl3D_RenderAllScenes'], ['_iglSprite_RenderAll', 'addr_iglSprite_RenderAll'],
    ['_iglDebugFont_RenderAllImpl', 'addr_iglDebugFont_RenderAllImpl'], ['_s_RunOnGameThread', 'addr_s_RunOnGameThread'], ['_s_InputThreadExec', 'addr_s_InputThreadExec']]) {
    if (!named.has(want)) throw new Error('the program has no ' + want);
    set(key, named.get(want));
  }
  return { rt, ex, gameBytes: bytes, problems: tr.problems };
}
