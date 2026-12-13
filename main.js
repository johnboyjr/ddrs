// main.js - the page: gets the player's own DDR S .ipa, builds the game from it in this browser (game.js) and runs it
// and connects it to the screen (WebGL), sound (Web Audio), touch and tilt.
// Only our code is on the website; the game's files come from the player's .ipa and stay in
// this browser (IndexedDB).
import { openIpa } from './zip.js';
import { GLES1 } from './gles1.js';
import { GameAudio } from './audio.js';
import { buildGame, crc32, EXPECTED } from './game.js';
import { applyCustomSongs } from './songs.js';
const TRANSLATOR_VERSION = 1;   // (raise when translate.js changes: rebuilds the cached game)

const $ = (id) => document.getElementById(id);
const status = (t) => { $('status').textContent = t; };
window.addEventListener('unhandledrejection', (e) => { const m = (e.reason && e.reason.message) || String(e.reason); status('Error: ' + m); log('ERROR: ' + m); showLog('Something went wrong: ' + m); });
const logLines = [];
const log = (t) => { console.log(t); logLines.push(t); if (logLines.length > 2000) logLines.shift(); };
window.ddrsLog = logLines;
// the log, on screen (the "log" button; shown by itself when something goes wrong) - for reporting problems
function showLog(msg) {
  $('logmsg').textContent = msg || '';
  $('logtext').textContent = logLines.slice(-80).join('\n');
  $('logbox').hidden = false;
  const pre = $('logtext'); pre.scrollTop = pre.scrollHeight;
}
$('logbtn').addEventListener('click', () => showLog(''));
$('logclose').addEventListener('click', () => { $('logbox').hidden = true; });
$('logcopy').addEventListener('click', () => { try { navigator.clipboard.writeText(($('logmsg').textContent + '\n' + logLines.slice(-200).join('\n')).trim()); $('logcopy').textContent = 'Copied'; } catch (e) {} });
window.addEventListener('error', (e) => { log('ERROR: ' + e.message); showLog('Something went wrong: ' + e.message); });

// ---------------------------------------------------------------- stored files (IndexedDB)
function db() {
  return new Promise((ok, bad) => {
    const r = indexedDB.open('ddrs', 1);
    r.onupgradeneeded = () => { r.result.createObjectStore('ipa'); r.result.createObjectStore('docs'); };
    r.onsuccess = () => ok(r.result); r.onerror = () => bad(r.error);
  });
}
// (storage can be missing or refused in some viewers: then the page still runs, it just asks again next time)
async function idbGet(store, key) { try { return await idbGet0(store, key); } catch (e) { return undefined; } }
async function idbPut(store, key, v) { try { return await idbPut0(store, key, v); } catch (e) { return false; } }   // true: written
async function idbAll(store) { try { return await idbAll0(store); } catch (e) { return new Map(); } }
async function idbGet0(store, key) { const d = await db(); return new Promise((ok) => { const r = d.transaction(store).objectStore(store).get(key); r.onsuccess = () => ok(r.result); r.onerror = () => ok(undefined); }); }
async function idbPut0(store, key, v) { const d = await db(); return new Promise((ok) => { const t = d.transaction(store, 'readwrite'); t.objectStore(store).put(v, key); t.oncomplete = () => ok(true); t.onerror = t.onabort = () => ok(false); }); }
async function idbAll0(store) {
  const d = await db();
  return new Promise((ok) => {
    const out = new Map(), r = d.transaction(store).objectStore(store).openCursor();
    r.onsuccess = () => { const c = r.result; if (c) { out.set(c.key, c.value); c.continue(); } else ok(out); };
    r.onerror = () => ok(out);
  });
}

// ---------------------------------------------------------------- start
let gameStarted = false;                         // (once the game runs, a new .ipa needs a reload: "use another .ipa")
async function start(ipaBlob, onValid) {
  $('pick').hidden = true;
  status('Reading your .ipa ...');
  // the .ipa stays packed in memory: each file is unpacked when the game asks for it (zip.js)
  const app = await openIpa(ipaBlob);
  const exe = app.get('/app/DDRSEU');
  if (!exe) throw new Error('This .ipa has no DDRSEU program - it must be DDR S, European version 1.1.5.');
  // (the program file is only read: translated below, and loaded into the game's memory)
  const docs = await idbAll('docs');
  // the game's save files: written to browser storage as soon as the game writes them (no delay), and all
  // written again when the page is hidden or closed
  let prefWarned = false;
  const dirty = new Set();
  // a write that fails (storage full or refused) stays marked and is tried again with the next save; the player
  // is told once, on screen and in the log, so progress isn't lost without anyone knowing
  let saveWarned = false;
  const saveOne = (k) => idbPut('docs', k, docs.get(k)).then((ok) => {
    if (ok) return;
    dirty.add(k);
    log('[page] could not save ' + k + ' to browser storage (full or not allowed): it is tried again with the next save');
    if (!saveWarned) { saveWarned = true; status('Saving failed: browser storage is full or not allowed here. Your progress may not be kept.'); }
  });
  const saveDocs = (k) => { if (k) dirty.add(k); const list = [...dirty]; dirty.clear(); for (const d of list) saveOne(d); };
  const flushAll = () => { for (const k of docs.keys()) dirty.add(k); saveDocs(); };
  document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'hidden') flushAll(); });
  window.addEventListener('pagehide', flushAll);

  status('Starting ...');
  const canvas = $('screen');
  const audio = new GameAudio(log);
  audio.readFile = (p) => app.get(p);           // (preloading the selected song from the .ipa)
  // timing setting (log panel): how much later the game's song clock starts than the music is heard.
  // + makes the arrows reach the targets later, - earlier. Saved in this browser. Applies from the next song.
  const lsGet = (k) => { try { return localStorage.getItem(k); } catch (e) { return null; } };
  const lsSet = (k, v) => { try { localStorage.setItem(k, v); } catch (e) {} };
  audio.offsetMs = parseInt(lsGet('ddrs.timingMs') || '0', 10) || 0;
  const showT = () => { $('tval').textContent = (audio.offsetMs > 0 ? '+' : '') + audio.offsetMs + ' ms'; };
  const stepT = (d) => { audio.offsetMs = Math.max(-300, Math.min(300, audio.offsetMs + d)); lsSet('ddrs.timingMs', String(audio.offsetMs)); showT(); log('[audio] timing ' + audio.offsetMs + ' ms (from the next song)'); };
  $('tminus').addEventListener('click', () => stepT(-10)); $('tplus').addEventListener('click', () => stepT(10)); showT();
  let mem, ex, gles;
  const dec = new TextDecoder();
  const cstr = (p) => { const u = new Uint8Array(mem.buffer); let e = p; while (u[e]) e++; return dec.decode(u.subarray(p, e)); };
  const fileData = (p) => docs.get(p) || app.get(p);
  const env = {
    js_log: (p, n) => log(dec.decode(new Uint8Array(mem.buffer, p, n))),
    js_abort: (p, n) => { const m = dec.decode(new Uint8Array(mem.buffer, p, n)); log('FATAL: ' + m); status('The game stopped: ' + m); showLog('The game stopped: ' + m); throw new Error(m); },
    js_now: () => performance.now(),
    js_wall: () => Date.now(),
    js_math: (f, a, b) => [Math.sin, Math.cos, Math.tan, Math.pow, (x, y) => x % y, Math.atan2, Math.exp, Math.log, Math.asin, Math.acos, Math.atan, Math.floor, Math.ceil][f](a, b),
    js_file_size: (p) => { const s = cstr(p); const d = docs.get(s); return d ? d.length : app.size(s); },
    js_file_read: (p, off, n, dst) => { const d = fileData(cstr(p)); new Uint8Array(mem.buffer).set(d.subarray(off, off + n), dst); return n; },
    js_file_write: (p, off, n, src, trunc) => {
      const s = cstr(p);
      let d = trunc ? new Uint8Array(0) : (docs.get(s) || new Uint8Array(0));
      if (off + n > d.length) { const nd = new Uint8Array(off + n); nd.set(d); d = nd; }
      d.set(new Uint8Array(mem.buffer, src, n), off);
      docs.set(s, d); saveDocs(s);
    },
    js_pref_get: (k, out, max) => {
      let v = null; try { v = localStorage.getItem('ddrs.' + cstr(k)); } catch (e) {}   // (storage refused: as if unset)
      if (v === null) return -1;
      const b = new TextEncoder().encode(v); const n = Math.min(b.length, max - 1);
      new Uint8Array(mem.buffer).set(b.subarray(0, n), out); new Uint8Array(mem.buffer)[out + n] = 0; return n;
    },
    js_pref_set: (k, v) => {
      try { if (v) localStorage.setItem('ddrs.' + cstr(k), cstr(v)); else localStorage.removeItem('ddrs.' + cstr(k)); }
      catch (e) { if (!prefWarned) { prefWarned = true; log('[page] browser storage refused a setting (full or restricted): the game goes on without saving it'); } }
    },
    js_decode_text: (enc, src, len, out, cap) => {
      // NSStringEncoding -> the browser's decoder name (Shift-JIS is the one the game uses)
      const name = { 3: 'euc-jp', 5: 'iso-8859-1', 8: 'shift_jis', 12: 'windows-1252', 21: 'iso-2022-jp', 30: 'macintosh' }[enc];
      if (!name) { log('[text] encoding ' + enc + ' not known: kept as UTF-8'); return -1; }
      let t; try { t = new TextDecoder(name).decode(new Uint8Array(mem.buffer, src, len)); } catch (e) { return -1; }
      const b = new TextEncoder().encode(t), n = Math.min(b.length, cap - 1);
      new Uint8Array(mem.buffer).set(b.subarray(0, n), out); return n;
    },
    js_alert: (t, m) => log(`[alert] ${cstr(t)}: ${cstr(m)}`),
    js_open_url: (u) => { window.open(cstr(u), '_blank'); },
    js_language: (out, max) => {
      const l = (navigator.language || 'en').slice(0, 2);
      const pick = ['en', 'ja', 'de', 'fr', 'it', 'es'].includes(l) ? l : 'en';
      new Uint8Array(mem.buffer).set(new TextEncoder().encode(pick + '\0'), out); return 2;
    },
    js_draw_text: (text, font, size, w, h, align, lb, out) => {
      let c; if (typeof OffscreenCanvas !== 'undefined') c = new OffscreenCanvas(w, h); else { c = document.createElement('canvas'); c.width = w; c.height = h; }
      const g = c.getContext('2d', { willReadFrequently: true });
      g.fillStyle = '#fff'; g.font = `${size}px "${cstr(font)}", Helvetica, Arial, sans-serif`; g.textBaseline = 'top';
      g.textAlign = ['left', 'center', 'right'][align] || 'left';
      const x = align === 1 ? w / 2 : align === 2 ? w : 0;
      cstr(text).split('\n').forEach((line, i) => g.fillText(line, x, i * size * 1.2));
      const px = g.getImageData(0, 0, w, h).data, o = new Uint8Array(mem.buffer, out, w * h);
      for (let i = 0; i < w * h; i++) o[i] = px[i * 4 + 3];
    },
    js_gl: (n, a0, a1, a2, a3, a4, a5, a6, a7, a8) => gles.call(n, a0, a1, a2, a3, a4, a5, a6, a7, a8),
    js_gl_hook: (w, a) => gles.hook(w, a),
    ...audio.imports(),
  };
  // the runtime (our code), then the game: translated here from your own program file (game.js, translate.js).
  // The translation is kept in this browser, so it is done once per device.
  const rres = await fetch('rt.wasm');
  if (!rres.ok) throw new Error('rt.wasm is missing next to this page.');
  const rtBytes = new Uint8Array(await rres.arrayBuffer());
  const rtModule = await WebAssembly.compile(rtBytes);
  for (const imp of WebAssembly.Module.imports(rtModule)) if (imp.kind === 'function' && !env[imp.name]) env[imp.name] = () => 0;
  if (exe.length !== EXPECTED.size || crc32(exe) !== EXPECTED.crc32) throw new Error('This .ipa holds a different version of DDR S. This page needs ' + EXPECTED.label + '.');
  if (onValid) await onValid();                 // (the right version: now keep it in this browser)
  // (the saved game points into this exact runtime: a new runtime or translator builds it again)
  const cacheKey = 'game-' + EXPECTED.crc32.toString(16) + '-' + TRANSLATOR_VERSION + '-' + crc32(rtBytes).toString(16);
  const cached = await idbGet('ipa', cacheKey);
  if (!cached) status('Building the game from your copy (once per device) ...');
  let inst;
  const g = await buildGame({ rtModule, env, exe, log, cachedGame: cached ? new Uint8Array(cached) : null,
    progress: (k, n) => status(`Building the game from your copy: ${Math.round(100 * k / n)}%`),
    onRuntime: (r) => { inst = r; ex = r.exports; mem = ex.memory; } });
  if (!cached) {
    idbPut('ipa', cacheKey, g.gameBytes);
    try { const d = await db(); const t = d.transaction('ipa', 'readwrite'), st = t.objectStore('ipa');   // drop older saved builds
      st.getAllKeys().onsuccess = (e) => { for (const k of e.target.result) if (String(k).startsWith('game-') && k !== cacheKey) st.delete(k); }; } catch (e) {}
  }
  audio.attach(inst);

  // the screen: 320 x 480 (the iPhone's), scaled to fit
  // Quality (log panel): Balanced draws at most 2x the iPhone's 320 x 480, Sharp at the screen's full
  // resolution (3x on most iPhones: 2.25 times the pixels of 2x). Saved in this browser.
  // Auto (the default): starts at the screen's full resolution and steps down one level while the graphics can't
  // keep up (see autoQuality below); it starts again from full at the next visit.
  let quality = lsGet('ddrs.quality') || 'auto', autoCap = 99;
  const showQ = () => {
    for (const [id, q] of [['qauto', 'auto'], ['qbal', 'balanced'], ['qsharp', 'sharp']]) $(id).className = quality === q ? 'on' : '';
    $('qnote').textContent = ` drawing at ${canvas.width} x ${canvas.height}`;
  };
  const fit = () => {
    const vw = window.innerWidth, vh = window.innerHeight, s = Math.min(vw / 320, vh / 480);
    canvas.style.width = Math.floor(320 * s) + 'px'; canvas.style.height = Math.floor(480 * s) + 'px';
    // full: as sharp as the screen, never more pixels than it has (rounding s * devicePixelRatio up could give
    // 4x on a 3x phone: 1280 x 1920, more than the screen shows)
    const dpr = window.devicePixelRatio || 1;
    const full = Math.max(1, Math.min(Math.round(s * dpr), Math.ceil(dpr)));
    const k = quality === 'sharp' ? full : quality === 'balanced' ? Math.min(full, 2) : Math.min(full, autoCap);
    canvas.width = 320 * k; canvas.height = 480 * k;
    if (gles) gles.scale = k;
  };
  fit(); window.addEventListener('resize', fit);
  for (const [id, q] of [['qauto', 'auto'], ['qbal', 'balanced'], ['qsharp', 'sharp']]) $(id).addEventListener('click', () => { quality = q; autoCap = 99; lsSet('ddrs.quality', q); fit(); showQ(); log('[gl] quality ' + q); });
  gles = new GLES1(inst, canvas, log);
  fit(); showQ();
  // shader variants used before: compiled now, before the game needs them
  let shaderKeys = []; try { shaderKeys = JSON.parse(lsGet('ddrs.shaders') || '[]'); } catch (e) {}
  const warmed = gles.prewarm(shaderKeys);
  if (warmed) log(`[gl] ${warmed} shader variants compiled ahead`);
  gles.onNewProgram = (k) => { if (!shaderKeys.includes(k) && shaderKeys.length < 200) { shaderKeys.push(k); lsSet('ddrs.shaders', JSON.stringify(shaderKeys)); } };

  const p = ex.host_alloc(exe.length);
  new Uint8Array(mem.buffer).set(exe, p);
  if (!ex.load_exe(p, exe.length)) { status('This is not the DDR S program this site was made for (it needs the European version 1.1.5).'); return; }
  if (app.has('/app/custom_songs.json')) applyCustomSongs(app.get('/app/custom_songs.json'), ex, log);   // (an .ipa made by the song patcher)
  gameStarted = true;
  ex.start();
  window.ddrsPeek = (a, f) => { const dv = new DataView(mem.buffer, ex.guest_base()); return f ? dv.getFloat32(a, true) : dv.getUint32(a, true); };   // (debugging)
  window.ddrsTrace = (sel, n = 50) => { const b = new TextEncoder().encode(sel + '\0'); const q = ex.host_alloc(b.length); new Uint8Array(mem.buffer).set(b, q); ex.debug_trace(q, n); };   // (debugging)
  status('');
  $('game').hidden = false;

  // touches: the iPhone's points (320 x 480)
  const pt = (e) => { const r = canvas.getBoundingClientRect(); return [(e.clientX - r.left) * 320 / r.width, (e.clientY - r.top) * 480 / r.height]; };
  const down = new Set();
  // how long ago a touch happened (event.timeStamp is on the performance.now() clock): the game judges it at
  // that time, not when a slow frame let the page see it (rt/uikit.c: touch_event)
  const age = (e) => { const a = performance.now() - e.timeStamp; return a > 0 && a < 200 ? a : 0; };
  canvas.addEventListener('pointerdown', (e) => {
    audio.resume(); askMotion();
    canvas.setPointerCapture(e.pointerId); down.add(e.pointerId);
    const [x, y] = pt(e); const t0 = performance.now(); ex.touch_event(0, e.pointerId, x, y, age(e)); const dt = performance.now() - t0;
    if (dt > 4) log(`[slow] a touch took ${dt.toFixed(1)} ms`);   // (a hitch: what the touch made the game do)
    e.preventDefault();
  });
  canvas.addEventListener('pointermove', (e) => { if (!down.has(e.pointerId)) return; const [x, y] = pt(e); ex.touch_event(1, e.pointerId, x, y, age(e)); e.preventDefault(); });
  const up = (cancel) => (e) => { if (!down.delete(e.pointerId)) return; const [x, y] = pt(e); ex.touch_event(cancel ? 4 : 3, e.pointerId, x, y, age(e)); };
  canvas.addEventListener('pointerup', up(false));
  canvas.addEventListener('pointercancel', up(true));   // (an interrupted touch: the game gets "cancelled", so no arrow stays held)
  for (const ev of ['touchend', 'click']) window.addEventListener(ev, () => audio.resume(), { passive: true });   // (iOS unlocks sound on these)
  canvas.addEventListener('touchstart', (e) => e.preventDefault(), { passive: false });

  // tilt (the game's shake / accelerometer): device motion, in g, iPhone axes
  let motionAsked = false;
  function askMotion() {
    if (motionAsked) return; motionAsked = true;
    const on = () => window.addEventListener('devicemotion', (e) => { const a = e.accelerationIncludingGravity; if (a && a.x !== null) ex.accel_event(a.x / 9.81, a.y / 9.81, a.z / 9.81); });
    if (window.DeviceMotionEvent && DeviceMotionEvent.requestPermission) DeviceMotionEvent.requestPermission().then((r) => { if (r === 'granted') on(); }).catch(() => {});
    else on();
  }

  // frames: the game's loop once every 1/60 s (more often on 120 Hz screens is skipped)
  // "Unlock all songs" (log panel): saved in this browser and applied each time, a few seconds after the start
  // (once the game has read its save). The game also stores the unlocks in its own save.
  let unlockAll = lsGet('ddrs.unlockAll') === '1';
  const showU = () => { $('unlock').className = unlockAll ? 'on' : ''; $('unlock').textContent = unlockAll ? 'All songs unlocked' : 'Unlock all songs'; };
  const doUnlock = () => { const n = ex.unlock_all_songs(); $('unote').textContent = n > 0 ? ` ${n} songs opened (they show up the next time the song list opens)` : ''; };
  $('unlock').addEventListener('click', () => { if (unlockAll) return; unlockAll = true; lsSet('ddrs.unlockAll', '1'); showU(); if (frames > 200) doUnlock(); });
  showU();
  let last = performance.now(), acc = 0, frames = 0, slow = 0, worst = 0, ftSum = 0, ftN = 0, slowDetail = 0;
  // every 10 s: how many frames were slow to compute (over 12 ms: can show as a hitch)
  // and the average time the game took per frame (its code and its drawing calls; the GPU's work is not included)
  setInterval(() => {
    if (ftN) { log(`[perf] game frame ${(ftSum / ftN).toFixed(1)} ms on average over ${ftN} frames`); window.ddrsPerf = ftSum / ftN; }
    if (slow) log(`[slow] ${slow} frames over 12 ms in the last 10 s (worst ${worst.toFixed(0)} ms)`);
    slow = 0; worst = 0; ftSum = 0; ftN = 0; slowDetail = 0;
  }, 10000);
  log(`[page] ${navigator.userAgent}`);
  // Auto quality: in each 3 s, if over a quarter of the screen refreshes come late (over 22 ms apart) while the
  // game's own frame work was quick (under 8 ms), the graphics are the limit: one level lower resolution.
  let qWin = 0, qLate = 0, qN = 0, lastFt = 0;
  const autoQuality = (gap, now) => {
    if (quality !== 'auto' || document.visibilityState !== 'visible') return;
    if (ex.in_song && ex.in_song()) { qWin = now; qLate = 0; qN = 0; return; }   // (never mid-song: a resize hitches)
    qN++; if (gap > 22 && gap < 250 && lastFt < 8) qLate++;
    if (now - qWin < 3000) return;
    if (qN > 60 && qLate > qN / 4 && canvas.width > 320) {
      autoCap = Math.max(1, Math.round(canvas.width / 320) - 1); fit(); showQ();
      log(`[gl] quality auto: frames were late (${qLate} of ${qN}), now drawing at ${canvas.width} x ${canvas.height}`);
    }
    qWin = now; qLate = 0; qN = 0;
  };
  const tick = (now) => {
    autoQuality(now - last, now);
    acc += now - last; last = now;
    // After a hitch, catch up the missed frames gently (at most 2 a refresh, so a short hitch is made up over a
    // few refreshes without a burst); only a very long gap (over 250 ms: the page was hidden, or a stall) is let go.
    if (acc > 250) acc = 16.7;
    let n = 0;
    try {
      while (acc >= 16.6 && n < 2) {
        const f0 = performance.now();
        const st = gles.stat; st.ms = 0; st.draws = 0; st.up = 0; st.tex = 0; st.orphan = 0;
        ex.frame(); acc -= 16.67; n++; frames++;
        if (frames === 200 && unlockAll) doUnlock();
        const ft = performance.now() - f0; lastFt = ft;
        if (ft > 500) log(`[slow] frame ${frames} took ${ft.toFixed(0)} ms`);
        else if (ft > 12) {
          slow++; if (ft > worst) worst = ft;
          // what the slow frame spent its time on (at most a few lines every 10 s): drawing calls vs the game's code
          if (slowDetail < 4) { slowDetail++; const st = gles.stat; log(`[slow] frame ${frames}: ${ft.toFixed(0)} ms (drawing calls ${st.ms.toFixed(1)} ms, game code ${(ft - st.ms).toFixed(1)} ms; ${st.draws} draws, ${(st.up / 1024).toFixed(0)} KB vertices, ${st.tex} textures${st.orphan ? ', ring renewed' : ''})`); }
        }
        ftSum += ft; ftN++;
      }
    } catch (e) {
      log('ERROR in frame ' + frames + ': ' + (e && e.stack || e));
      showLog('The game stopped in frame ' + frames + ': ' + (e && e.message || e));
      return;                                   // (stops the loop: the log shows what happened)
    }
    requestAnimationFrame(tick);
  };
  requestAnimationFrame(tick);
}

async function main() {
  const q = new URLSearchParams(location.search);
  try {
    // (testing on your own PC / home network only: never on a public site)
    const local = /^(localhost|127\.|192\.168\.|10\.|172\.(1[6-9]|2\d|3[01])\.)/.test(location.hostname);
    if (local && q.get('ipa')) { await start(await (await fetch(q.get('ipa'))).blob()); return; }
    for (const name of local ? ['DDR_S.ipa', 'DDR_S_1.ipa'] : []) {   // test kit: an .ipa placed next to this page on your PC
      try { const h = await fetch(name, { method: 'HEAD' }); if (h.ok) { await start(await (await fetch(name)).blob()); return; } } catch (e) {}
    }
    const saved = await idbGet('ipa', 'ipa');
    if (saved) { $('forget').hidden = false; await start(saved); return; }
  } catch (e) { status('Error: ' + e.message); log(String(e.stack || e)); return; }
  status('');
  window.addEventListener('error', (e) => status('Error: ' + e.message));
  $('pick').hidden = false;
  $('file').addEventListener('change', async () => {
    const f = $('file').files[0]; if (!f) return;
    try { await start(f, () => idbPut('ipa', 'ipa', f)); }
    catch (e) {
      status('Error: ' + e.message); log(String(e.stack || e));
      if (!gameStarted) { $('pick').hidden = false; $('file').value = ''; }   // (pick another file: no reload needed)
    }
  });
}
$('forget').addEventListener('click', async () => { await idbPut('ipa', 'ipa', undefined); location.reload(); });
main();
