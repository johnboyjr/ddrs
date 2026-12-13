// adpcm.js - IMA ADPCM WAV (format 17) -> AudioBuffer. Some of the game's music loops use it: Safari decodes
// it, other browsers don't, so the page decodes it here when the browser can't (audio.js).
const STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
  157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
  1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
  15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767];
const IDX = [-1, -1, -1, -1, 2, 4, 6, 8];

// bytes: the whole .wav file (Uint8Array). Returns null if it is not IMA ADPCM.
export function decodeImaWav(ctx, bytes) {
  let dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (dv.getUint32(0, false) !== 0x52494646 || dv.getUint32(8, false) !== 0x57415645) return null;   // RIFF WAVE
  let p = 12, fmt = null, data = null;
  while (p + 8 <= bytes.length) {
    const id = dv.getUint32(p, false), n = dv.getUint32(p + 4, true);
    if (id === 0x666d7420) fmt = { tag: dv.getUint16(p + 8, true), ch: dv.getUint16(p + 10, true), rate: dv.getUint32(p + 12, true), align: dv.getUint16(p + 20, true) };
    else if (id === 0x64617461) data = [p + 8, Math.min(n, bytes.length - p - 8)];
    p += 8 + n + (n & 1);
  }
  if (!fmt || !data || fmt.tag !== 17) return null;
  // The game's IMA files have the two 4-bit halves of every data byte swapped (headers and samples).
  // Found on XAC_TITLE_MSTR.wav: as stored, most block headers are invalid (step index > 88), which is why
  // ffmpeg and Chrome reject them; with every byte swapped back, all headers are valid and each block starts
  // where the one before ended. iOS plays them. Swap them back, then decode as standard IMA ADPCM.
  if (looksSwapped(bytes, data, fmt)) {
    const copy = bytes.slice(); for (let i = data[0]; i < data[0] + data[1]; i++) { const v = copy[i]; copy[i] = ((v & 15) << 4) | (v >> 4); }
    bytes = copy;
  }
  dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const { ch, rate, align } = fmt, perBlock = (align - 4 * ch) * 2 / ch + 1;      // samples per channel in a block
  const blocks = Math.floor(data[1] / align), total = blocks * perBlock;
  const buf = ctx.createBuffer(ch, Math.max(1, total), rate), out = [];
  for (let c = 0; c < ch; c++) out.push(buf.getChannelData(c));
  return decodeExact(ctx, bytes, dv, data, ch, rate, align, perBlock, blocks, buf, out);
}

// swapped files: most block headers have a step index over 88 as stored
function looksSwapped(bytes, data, fmt) {
  let bad = 0, n = 0;
  for (let o = data[0]; o + fmt.align <= data[0] + data[1] && n < 64; o += fmt.align, n++)
    for (let c = 0; c < fmt.ch; c++) if (bytes[o + 4 * c + 2] > 88) bad++;
  return bad > n / 4;
}

// (the sample loop, written plainly: nibble order low then high, 8 samples per 4-byte group per channel)
function decodeExact(ctx, bytes, dv, data, ch, rate, align, perBlock, blocks, buf, out) {
  for (let b = 0; b < blocks; b++) {
    const o = data[0] + b * align, base = b * perBlock;
    const pred = [], idx = [];
    for (let c = 0; c < ch; c++) {
      pred[c] = dv.getInt16(o + 4 * c, true); idx[c] = Math.min(88, dv.getUint8(o + 4 * c + 2)); out[c][base] = pred[c] / 32768;
    }
    let q = o + 4 * ch, s = 1;
    while (q + 4 * ch <= o + align) {
      for (let c = 0; c < ch; c++) {
        let n = 0;
        for (let k = 0; k < 4; k++) {
          const byte = bytes[q + 4 * c + k];
          for (let h = 0; h < 2; h++) {
            const nib = h ? byte >> 4 : byte & 15, st = STEP[idx[c]];
            let d = st >> 3; if (nib & 4) d += st; if (nib & 2) d += st >> 1; if (nib & 1) d += st >> 2;
            pred[c] = Math.max(-32768, Math.min(32767, pred[c] + (nib & 8 ? -d : d)));
            idx[c] = Math.max(0, Math.min(88, idx[c] + IDX[nib & 7]));
            const at = base + s + n++;
            if (at < out[c].length) out[c][at] = pred[c] / 32768;
          }
        }
      }
      q += 4 * ch; s += 8;
    }
  }
  return buf;
}
