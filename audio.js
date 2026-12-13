import { decodeImaWav } from './adpcm.js';
// audio.js - the game's sound with Web Audio (rt/audio.c calls these through js_* imports).
// Music: whole MP3 files decoded by the browser; the game is told the music is running
// (music_started) when it is really heard: after decoding and the output latency, so the
// game's song clock (time since that moment) matches what you hear.
// Sound effects: OpenAL buffers made from the PCM data the game gives (alBufferDataStatic).

export class GameAudio {
  constructor(log) {
    this.log = log || (() => {});
    const AC = globalThis.AudioContext || globalThis.webkitAudioContext;
    this.ctx = AC ? new AC({ latencyHint: 'interactive' }) : null;
    this.decoded = new Map();      // path -> AudioBuffer | Promise (oldest first)
    this.readFile = null;          // (path) -> the .ipa file's bytes: set by the page, for preloading
    this.music = new Map();        // queue -> { node, gain }
    this.buffers = new Map();      // OpenAL buffer -> AudioBuffer
    this.sources = new Map();      // OpenAL source -> { node, gain, end }
    this.musicGain = 1; this.offsetMs = 0; this.tokens = new Map(); this.timers = new Map();   // offsetMs: extra delay before telling the game (calibration)
  }
  attach(wasm) {
    this.w = wasm;
    // Recovery after a phone call, Siri or switching apps: iOS stops web audio ("interrupted" / "suspended").
    // Try to start it again when the page is back in front, and on the next touch (resume() is called on touches).
    // With the song clock on the audio clock (songPosMs) the game's song time waits while the sound is stopped.
    if (this.ctx) {
      this.ctx.onstatechange = () => this.log('[audio] sound ' + this.ctx.state);
      document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'visible') this.resume(); });
      window.addEventListener('pageshow', () => this.resume());
    }
  }
  // (call from a touch / click: iOS only lets sound start from one.) "playback": sound even with the iPhone's
  // ring / silent switch on silent (otherwise web audio follows that switch, like a ringtone)
  resume() {
    try { if (navigator.audioSession && navigator.audioSession.type !== 'playback') navigator.audioSession.type = 'playback'; } catch (e) {}
    if (this.ctx && this.ctx.state !== 'running') {
      this.ctx.resume().then(() => this.log('[audio] sound on (' + this.ctx.state + ')'), (e) => this.log('[audio] sound could not start: ' + e));
    }
  }
  mem() { return new Uint8Array(this.w.exports.memory.buffer); }
  cstr(p) { const u = this.mem(); let e = p; while (u[e]) e++; return new TextDecoder().decode(u.subarray(p, e)); }
  latencyMs() { if (!this.ctx) return 0; return 1000 * ((this.ctx.outputLatency || 0) + (this.ctx.baseLatency || 0)); }

  // ---- decoded music: kept by file path, within a memory budget (a full song is ~35 MB decoded: 44.1 kHz stereo
  // float). A decode that finishes after its entry was dropped is not put back (it could otherwise grow past the
  // budget when many decodes overlap).
  cacheBytes(b) { return b && b.length ? b.length * b.numberOfChannels * 4 : 0; }
  trimCache() {
    const budget = 110 << 20;                     // about 3 full songs
    let used = 0; for (const v of this.decoded.values()) used += this.cacheBytes(v);
    for (const [k, v] of this.decoded) {          // oldest first; never the one playing
      if (used <= budget) break;
      if ([...this.music.values()].some((m) => m.node.buffer === v)) continue;
      this.decoded.delete(k); used -= this.cacheBytes(v);
    }
  }
  touchCache(key) { const v = this.decoded.get(key); if (v !== undefined) { this.decoded.delete(key); this.decoded.set(key, v); } }
  decode(key, bytes) {                            // bytes: an ArrayBuffer of the whole file, as the game passes it
    if (!this.ctx) return null;
    if (this.decoded.has(key)) { this.touchCache(key); return this.decoded.get(key); }
    const t0 = performance.now(), copy = bytes.slice(0);   // (decodeAudioData takes its buffer)
    const keep = (b, how) => {
      if (this.decoded.get(key) === p) { this.decoded.set(key, b); this.trimCache(); }   // (only if still wanted)
      this.log(`[audio] ${key.split('/').pop()} decoded${how} in ${(performance.now() - t0).toFixed(0)} ms`);
      return b;
    };
    const p = this.ctx.decodeAudioData(bytes).then((b) => keep(b, ''), (e) => {
      // (IMA ADPCM WAV music: only Safari decodes it, so decode it here for other browsers: adpcm.js)
      const b = decodeImaWav(this.ctx, new Uint8Array(copy));
      if (b) return keep(b, ' (IMA ADPCM, by the page)');
      this.log('[audio] could not decode ' + key + ': ' + e); if (this.decoded.get(key) === p) this.decoded.delete(key);
      return null;
    });
    this.decoded.set(key, p); this.trimCache();
    return p;
  }
  musicLoad(pathPtr, ptr, len) {
    const key = this.cstr(pathPtr);
    this.decode(key, this.mem().slice(ptr, ptr + len).buffer);
  }
  // Preload: when a song's preview (<name>_s.mp3) starts, decode the full song (<name>.mp3) in the background,
  // so starting it has no decoding delay. The game's MP3 files are stored with the halves of every byte from
  // offset 64 on swapped, and the game swaps them back when it loads one: the same is done here.
  preloadFor(previewKey) {
    const m = /^(.*)_s\.mp3$/.exec(previewKey);
    if (!m || !this.readFile) return;
    const key = m[1] + '.mp3';
    if (this.decoded.has(key)) return;
    // done in small pieces between frames (all at once it held up a frame by ~50 ms while scrolling the list)
    if (this.preloading === key) return;
    this.preloading = key;
    setTimeout(() => {
      if (this.preloading !== key) return;
      const raw = this.readFile(key); if (!raw) { this.preloading = null; return; }
      const b = new Uint8Array(raw.length); b.set(raw);
      let i = 64;
      const step = () => {
        if (this.preloading !== key) return;                  // (another song was picked: this one is dropped)
        const end = Math.min(b.length, i + (256 << 10));
        for (; i < end; i++) { const v = b[i]; b[i] = ((v & 15) << 4) | (v >> 4); }
        if (i < b.length) { setTimeout(step, 0); return; }
        this.preloading = null;
        if (this.decoded.has(key)) return;
        this.log('[audio] preloading ' + key.split('/').pop());
        this.decode(key, b.buffer);
      };
      step();
    }, 0);
  }
  // the music heard now, ms into the song, minus the Timing setting (rt/audio.c: the game's song time).
  // From the audio output clock (getOutputTimestamp: the moment being heard), else currentTime - latency.
  // Smoothed: the audio clock moves in steps on some devices (iPhone Safari), and arrows following it directly
  // stutter. So the song time runs on performance.now() (smooth), and is pulled gently toward the audio clock:
  // a tenth of the difference at most every 50 ms (snapping only if it is over 80 ms off: a pause or a seek).
  songPosMs(q) {
    const m = this.music.get(q);
    if (!m || !this.ctx) return -1e9;
    let heard;
    const ts = this.ctx.getOutputTimestamp ? this.ctx.getOutputTimestamp() : null;
    if (ts && ts.contextTime > 0 && ts.performanceTime > 0) heard = ts.contextTime + (performance.now() - ts.performanceTime) / 1000;
    else heard = this.ctx.currentTime - this.latencyMs() / 1000;
    const audioMs = (heard - m.ctxStart + m.skip) * 1000 - this.offsetMs, now = performance.now();
    if (m.base === undefined || this.ctx.state !== 'running') { m.base = audioMs - now; m.fixAt = now; return audioMs; }   // (paused: follow the audio, so the song waits)
    const err = audioMs - (now + m.base);
    if (Math.abs(err) > 80) { m.base += err; this.log(`[audio] song clock re-synced (${err.toFixed(0)} ms off)`); }
    else if (now - m.fixAt >= 50) { m.base += err * 0.1; m.fixAt = now; }
    return now + m.base;
  }
  // Per queue: a token for the start in progress (a stop or a newer start cancels it, also while it is still
  // decoding) and the pending "music started" timer (cancelled with it, so the game never gets a stale start).
  musicStart(q, pathPtr) {
    const key = this.cstr(pathPtr);
    this.musicStop(q, true);
    const token = (this.tokens.get(q) || 0) + 1; this.tokens.set(q, token);
    const live = () => this.tokens.get(q) === token;
    const started = performance.now();
    // tell the game the music started: in ms (>= 0), or now as having started -ms ago (< 0)
    const tell = (ms) => {
      if (ms < 0) { this.log(`[audio] game told the song started ${(-ms).toFixed(0)} ms ago`); this.w.exports.music_started(q, -ms); return; }
      const t = setTimeout(() => { if (this.timers.get(q) === t) this.timers.delete(q); if (live()) this.w.exports.music_started(q, 0); }, ms);
      this.timers.set(q, t);
    };
    const go = (buf) => {
      if (!live()) return;                       // (stopped or replaced while it was still decoding: don't play it)
      if (!buf || !this.ctx) { tell(0); return; }
      // if decoding took a while, start into the song by that much, so it stays where the game is
      const late = (performance.now() - started) / 1000, skip = late > 0.05 ? late : 0;
      // the game's song clock should read 0 when the song's first sample is heard: that is the output latency
      // (plus the Timing setting) from now, minus the part skipped while decoding. Negative: it was already
      // heard that long ago, and the game is told so (tell): the music itself is never delayed.
      const delay = this.latencyMs() + this.offsetMs - skip * 1000;
      const node = this.ctx.createBufferSource(); node.buffer = buf;
      const gain = this.ctx.createGain(); gain.gain.value = this.musicGain;
      node.connect(gain).connect(this.ctx.destination);
      node.onended = () => { if (this.music.get(q)?.node === node) { this.music.delete(q); this.w.exports.music_ended(q); } };
      node.start(0, skip);
      this.log(`[audio] playing ${buf.duration.toFixed(1)} s of music, volume ${this.musicGain.toFixed(2)}, sound ${this.ctx.state}`);
      this.music.set(q, { node, gain, ctxStart: this.ctx.currentTime, skip });
      if (skip) this.log(`[audio] song started ${(late * 1000).toFixed(0)} ms late (still decoding): joined at that point`);
      tell(delay);
    };
    const d = this.decoded.get(key);
    if (d === undefined) { this.log('[audio] music not loaded: ' + key); go(null); }
    else { this.touchCache(key); if (d instanceof Promise) d.then(go); else go(d); }
    this.preloadFor(key);
  }
  musicStop(q, quiet) {
    if (!quiet) this.log(`[audio] music stop (queue ${q})${this.music.has(q) ? '' : ' (nothing playing)'}`);
    this.tokens.set(q, (this.tokens.get(q) || 0) + 1);                                      // cancels a start still decoding
    const t = this.timers.get(q); if (t) { clearTimeout(t); this.timers.delete(q); }        // and its "started" message
    const m = this.music.get(q); if (m) { this.music.delete(q); try { m.node.stop(); } catch {} }
  }
  musicVolume(q, v) { if (v !== this.musicGain) this.log(`[audio] music volume ${v.toFixed(2)} (queue ${q})`); this.musicGain = v; const m = this.music.get(q); if (m) m.gain.gain.value = v; }

  alBuffer(buf, ptr, len, format, freq) {
    if (!this.ctx || !len) return;
    const ch = format === 0x1102 || format === 0x1103 ? 2 : 1, bits = format === 0x1101 || format === 0x1103 ? 16 : 8;
    const frames = Math.floor(len / (ch * bits / 8));
    const ab = this.ctx.createBuffer(ch, Math.max(1, frames), freq || 22050);
    const dv = new DataView(this.w.exports.memory.buffer, ptr, len);
    for (let c = 0; c < ch; c++) {
      const out = ab.getChannelData(c);
      for (let i = 0; i < frames; i++) out[i] = bits === 16 ? dv.getInt16((i * ch + c) * 2, true) / 32768 : (dv.getUint8(i * ch + c) - 128) / 128;
    }
    this.buffers.set(buf, ab);
  }
  alPlay(src, buf, gain, pitch, loop) {
    this.alStop(src);
    const ab = this.buffers.get(buf); if (!ab || !this.ctx) return;
    const node = this.ctx.createBufferSource(); node.buffer = ab; node.loop = !!loop; node.playbackRate.value = pitch || 1;
    const g = this.ctx.createGain(); g.gain.value = gain;
    node.connect(g).connect(this.ctx.destination); node.start();
    this.sources.set(src, { node, gain: g, end: loop ? Infinity : this.ctx.currentTime + ab.duration / (pitch || 1) });
  }
  alStop(src) { const s = this.sources.get(src); if (s) { this.sources.delete(src); try { s.node.stop(); } catch {} } }
  alPlaying(src) { const s = this.sources.get(src); return s && this.ctx && this.ctx.currentTime < s.end ? 1 : 0; }
  alGain(src, g) { const s = this.sources.get(src); if (s) s.gain.gain.value = g; }

  imports() {
    return {
      js_music_load: (f, p, n) => this.musicLoad(f, p, n), js_music_start: (q, f) => this.musicStart(q, f),
      js_music_stop: (q) => this.musicStop(q), js_music_volume: (q, v) => this.musicVolume(q, v),
      js_song_pos_ms: (q) => this.songPosMs(q),
      js_al_buffer: (b, p, n, fmt, fr) => this.alBuffer(b, p, n, fmt, fr), js_al_play: (s, b, g, p, l) => this.alPlay(s, b, g, p, l),
      js_al_stop: (s) => this.alStop(s), js_al_playing: (s) => this.alPlaying(s), js_al_gain: (s, g) => this.alGain(s, g),
    };
  }
}
