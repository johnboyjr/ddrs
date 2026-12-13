// run-node.mjs <ddrs.wasm | rt.wasm> <DDRSEU.app folder> [frames] - boots the game without a browser
// (no picture or sound: calls to OpenGL / audio are counted). For testing the runtime.
// With rt.wasm the program is translated here by web/translate.js (as the page does); with ddrs.wasm
// (the clang build, tools/build.sh) it is already in the file.
import fs from 'fs';
import path from 'path';
import { fileURLToPath, pathToFileURL } from 'url';
// the page's files: web/ next to tools/ (the working folder), or the top folder above src/tools/ (the GitHub package)
const here = path.dirname(fileURLToPath(import.meta.url));
const webDir = [path.join(here, '../web'), path.join(here, '../..')].find((d) => fs.existsSync(path.join(d, 'gles1.js')));
if (!webDir) { console.error('run-node: the page files (gles1.js, game.js) were not found next to tools/ or above src/tools/'); process.exit(1); }
const { GLES1 } = await import(pathToFileURL(path.join(webDir, 'gles1.js')).href);
const { buildGame } = await import(pathToFileURL(path.join(webDir, 'game.js')).href);

const [wasmPath, appDir, framesArg] = process.argv.slice(2);
const frames = +(framesArg || 60);
const saves = new Map();
const prefs = new Map();
let mem, ex;
const dec = new TextDecoder('utf-8');
const cstr = (p) => { const u = new Uint8Array(mem.buffer); let e = p; while (u[e]) e++; return dec.decode(u.subarray(p, e)); };
const fileOf = (p) => p.startsWith('/app/') ? path.join(appDir, p.slice(5)) : null;
const counts = {};
let vclock = 0; const wall0 = Date.now();   // simulated clock: 1/60 s per frame
const reads = {};

const env = {
  js_log: (p, n) => console.log(dec.decode(new Uint8Array(mem.buffer, p, n))),
  js_abort: (p, n) => { const m = dec.decode(new Uint8Array(mem.buffer, p, n)); console.log('FATAL: ' + m); throw new Error(m); },
  js_now: () => vclock,
  js_wall: () => wall0 + vclock,
  js_math: (f, a, b) => [Math.sin, Math.cos, Math.tan, Math.pow, (x, y) => x % y, Math.atan2, Math.exp, Math.log, Math.asin, Math.acos, Math.atan, Math.floor, Math.ceil][f](a, b),
  js_file_size: (p) => {
    const s = cstr(p);
    if (saves.has(s)) return saves.get(s).length;
    const f = fileOf(s);
    try { const st = f ? fs.statSync(f) : null; return st && st.isFile() ? st.size : -1; } catch { return -1; }
  },
  js_file_read: (p, off, n, dst) => {
    const s = cstr(p);
    const data = saves.has(s) ? saves.get(s) : fs.readFileSync(fileOf(s));
    reads[s] = (reads[s] || 0) + 1;
    new Uint8Array(mem.buffer).set(data.subarray(off, off + n), dst);
    return n;
  },
  js_file_write: (p, off, n, src, trunc) => {
    const s = cstr(p);
    let d = trunc ? new Uint8Array(0) : (saves.get(s) || new Uint8Array(0));
    if (off + n > d.length) { const nd = new Uint8Array(off + n); nd.set(d); d = nd; }
    d.set(new Uint8Array(mem.buffer, src, n), off);
    saves.set(s, d);
  },
  js_pref_get: (k, out, max) => {
    const v = prefs.get(cstr(k)); if (v === undefined) return -1;
    const b = new TextEncoder().encode(v); const n = Math.min(b.length, max - 1);
    new Uint8Array(mem.buffer).set(b.subarray(0, n), out); new Uint8Array(mem.buffer)[out + n] = 0; return n;
  },
  js_pref_set: (k, v) => { if (v) prefs.set(cstr(k), cstr(v)); else prefs.delete(cstr(k)); },
  js_alert: (t, m) => console.log(`[alert] ${cstr(t)}: ${cstr(m)}`),
};
// anything else the wasm imports (OpenGL, sound ...): count the calls, return 0
const mod = await WebAssembly.compile(fs.readFileSync(wasmPath));
for (const imp of WebAssembly.Module.imports(mod)) {
  if (imp.kind === 'function' && !env[imp.name]) env[imp.name] = (...a) => { counts[imp.name] = (counts[imp.name] || 0) + 1; return 0; };
}
let gles;
const glCounts = {};
env.js_gl = (n, ...a) => { const nm = gles.names[n]; glCounts[nm] = (glCounts[nm] || 0) + 1; return gles.call(n, ...a); };
env.js_gl_hook = (w, a) => gles.hook(w, a);
env.js_language = (out, max) => { new Uint8Array(mem.buffer).set([101, 110, 0], out); return 2; };
env.js_draw_text = () => {};
// sound (no audio device here): music "starts" at once
let startedQueues = [];
env.js_music_start = (q) => { startedQueues.push(q); counts.music_start = (counts.music_start || 0) + 1; };
let inst;
if (path.basename(wasmPath).startsWith('rt')) {
  const exeBytes = new Uint8Array(fs.readFileSync(path.join(appDir, 'DDRSEU')));
  const g = await buildGame({ rtModule: mod, env, exe: exeBytes, onRuntime: (r) => { inst = r; ex = r.exports; mem = ex.memory; } });
  if (process.env.SAVE_GAME) fs.writeFileSync(process.env.SAVE_GAME, g.gameBytes);
} else inst = await WebAssembly.instantiate(mod, { env });
ex = inst.exports; mem = ex.memory;
gles = new GLES1(inst, null, (m) => console.log(m));
const exe = fs.readFileSync(path.join(appDir, 'DDRSEU'));
const p = ex.host_alloc(exe.length);
new Uint8Array(mem.buffer).set(exe, p);
if (!ex.load_exe(p, exe.length)) process.exit(1);
const t0 = performance.now();
ex.start();
for (let i = 0; i < frames; i++) {
  for (const q of startedQueues.splice(0)) ex.music_started(q);
  ex.frame();
  vclock += 1000 / 60;
}
console.log(`${frames} frames in ${(performance.now() - t0).toFixed(0)} ms`);
console.log('calls to the page:', JSON.stringify(counts));
console.log('draw calls:', gles.draws, 'GL calls:', JSON.stringify(glCounts));
console.log('files read:', Object.keys(reads).length, Object.keys(reads).slice(0, 12).join(' '));
