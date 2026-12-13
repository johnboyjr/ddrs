// songs.js - custom songs: applies custom_songs.json (written into the .ipa by patcher/ddrs_patch.py)
// to the game's song tables in memory, after the program is loaded and before it starts.
// The program file itself is never changed. Table addresses are in DDR S European 1.1.5 (the only
// version the page runs); each was found by reading the SKStageData methods named beside it.
const T = {
  bpm:      { at: 0xE9548, stride: 8 },   // +[SKStageData getBpm:]          int32 min, max (-1: one BPM)
  feet:     { at: 0xE9610, stride: 16 },  // +[SKStageData getFootNum:]      int32 x4 (beginner, basic, difficult, expert)
  graph:    { at: 0xE97A0, stride: 80 },  // +[SKStageData getGraphData::]   float x5 per difficulty (groove radar)
  combo:    { at: 0xE9F70, stride: 16 },  // +[SKStageData getMaxCombo::]    int32 x4
  seconds:  { at: 0xEA4C0, stride: 4 },   // +[SKStageData getMusicSecond:]  float
  bars:     { at: 0xEA524, stride: 4 },   // +[SKStageData getBarCount:]     int32 (slots 0-24)
  title:    { at: 0x112DB8 },             // NSString* per slot: the title
  tnTitle:  { at: 0x112E24 },             // NSString* per slot: "TN:" + title
};
const SLOTS = 27;

export function applyCustomSongs(json, ex, log) {
  let list;
  try { list = JSON.parse(new TextDecoder().decode(json)); } catch (e) { log('[songs] custom_songs.json could not be read: ' + e.message); return; }
  if (!list || list.version !== 1 || !Array.isArray(list.songs)) { log('[songs] custom_songs.json: not a version this page knows'); return; }
  const base = ex.guest_base();
  const dv = () => new DataView(ex.memory.buffer);
  const w32 = (a, v) => dv().setInt32(base + a, v | 0, true);
  const wf = (a, v) => dv().setFloat32(base + a, +v || 0, true);
  const r32 = (a) => dv().getUint32(base + a, true);
  // a new constant NSString (UTF-16, as the game's own non-ASCII titles): {isa, flags 0x7d0, chars, length}
  const isa = r32(r32(T.title.at));               // the class of the game's own title strings
  const nsstring = (s) => {
    const u = Array.from(s, (ch) => ch.codePointAt(0)).flatMap((c) => c > 0xFFFF ? [0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 1023)] : [c]);
    const chars = ex.guest_alloc(u.length * 2 + 2), o = ex.guest_alloc(16);
    u.forEach((c, i) => dv().setUint16(base + chars + 2 * i, c, true));
    w32(o, isa); w32(o + 4, 0x7d0); w32(o + 8, chars); w32(o + 12, u.length);
    return o;
  };
  let n = 0;
  for (const s of list.songs) {
    const k = s.slot | 0;
    if (k < 0 || k >= SLOTS || k === 25 || k === 26) { log('[songs] slot ' + k + ' skipped (not a song slot)'); continue; }
    w32(T.bpm.at + 8 * k, s.bpm[0]); w32(T.bpm.at + 8 * k + 4, s.bpm[1]);
    for (let d = 0; d < 4; d++) {
      w32(T.feet.at + 16 * k + 4 * d, s.feet[d]);
      w32(T.combo.at + 16 * k + 4 * d, s.maxcombo[d]);
      for (let r = 0; r < 5; r++) wf(T.graph.at + 80 * k + 20 * d + 4 * r, (s.radar[d] || [])[r]);
    }
    wf(T.seconds.at + 4 * k, s.seconds);
    if (k <= 24 && s.bars) w32(T.bars.at + 4 * k, s.bars);
    if (s.title) { w32(T.title.at + 4 * k, nsstring(s.title)); w32(T.tnTitle.at + 4 * k, nsstring('TN:' + s.title)); }
    n++;
  }
  log(`[songs] ${n} custom song${n === 1 ? '' : 's'} put into the game's song list`);
}
