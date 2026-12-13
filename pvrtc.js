// pvrtc.js - PVRTC 4-bit-per-pixel texture decoding, for browsers without the PVRTC WebGL
// extension (desktops; iPhones upload PVRTC directly). DDR S uses only the 4-bit kind.
//
// Format: 8-byte blocks, one per 4x4 pixels, in Morton ("twiddled") order. A block holds a
// 32-bit modulation word (2 bits a pixel) and a 32-bit colour word with two low-resolution
// colours A and B (plus a mode bit). A and B are spread bilinearly between neighbouring block
// centres (wrapping at the edges), and each pixel blends A to B by its modulation value.

function twiddle(ys, xs, y, x) {
  const minDim = Math.min(xs, ys);
  let t = 0, src = 1, dst = 1, shift = 0;
  while (src < minDim) {
    if (y & src) t |= dst;
    if (x & src) t |= dst << 1;
    src <<= 1; dst <<= 2; shift++;
  }
  const maxV = xs > ys ? x : y;
  return (t | ((maxV >> shift) << (2 * shift))) >>> 0;
}

// colour A (low half) / B (high half) of a colour word -> [r, g, b] 5-bit, a 4-bit
function colA(w) {
  if (w & 0x8000) return [(w & 0x7c00) >> 10, (w & 0x3e0) >> 5, (w & 0x1e) | ((w & 0x1e) >> 4), 0xf];
  return [((w & 0xf00) >> 7) | ((w & 0xf00) >> 11), ((w & 0xf0) >> 3) | ((w & 0xf0) >> 7), ((w & 0xe) << 1) | ((w & 0xe) >> 2), (w & 0x7000) >> 11];
}
function colB(w) {
  if (w & 0x80000000) return [(w & 0x7c000000) >>> 26, (w & 0x3e00000) >>> 21, (w & 0x1f0000) >>> 16, 0xf];
  return [((w & 0xf000000) >>> 23) | ((w & 0xf000000) >>> 27), ((w & 0xf00000) >>> 19) | ((w & 0xf00000) >>> 23), ((w & 0xf0000) >>> 15) | ((w & 0xf0000) >>> 19), (w & 0x70000000) >>> 27];
}

export function decodePVRTC(bytes, width, height, is2bpp) {
  const out = new Uint8Array(width * height * 4);
  if (is2bpp) { for (let i = 0; i < out.length; i += 4) { out[i] = 255; out[i + 2] = 255; out[i + 3] = 255; } return out; }   // (not used by DDR S)
  const bw = Math.max(2, width >> 2), bh = Math.max(2, height >> 2);
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const nb = bw * bh;
  const A = new Float32Array(nb * 4), B = new Float32Array(nb * 4), mod = new Uint32Array(nb), mode = new Uint8Array(nb);
  for (let by = 0; by < bh; by++) for (let bx = 0; bx < bw; bx++) {
    const o = twiddle(bh, bw, by, bx) * 8;
    if (o + 8 > bytes.byteLength) continue;
    const m = dv.getUint32(o, true), c = dv.getUint32(o + 4, true), i = by * bw + bx;
    mod[i] = m; mode[i] = c & 1;
    const a = colA(c), b = colB(c);
    for (let k = 0; k < 4; k++) { A[i * 4 + k] = a[k]; B[i * 4 + k] = b[k]; }
  }
  const W0 = [0, 3, 5, 8], W1 = [0, 4, 4, 8];
  for (let py = 0; py < height; py++) {
    const fy = py - 2, y0 = Math.floor(fy / 4), wy = (fy - y0 * 4) / 4;
    const ya = ((y0 % bh) + bh) % bh, yb = (ya + 1) % bh;
    for (let px = 0; px < width; px++) {
      const fx = px - 2, x0 = Math.floor(fx / 4), wx = (fx - x0 * 4) / 4;
      const xa = ((x0 % bw) + bw) % bw, xb = (xa + 1) % bw;
      const p = ya * bw + xa, q = ya * bw + xb, r = yb * bw + xa, s = yb * bw + xb;
      const w00 = (1 - wx) * (1 - wy), w10 = wx * (1 - wy), w01 = (1 - wx) * wy, w11 = wx * wy;
      const own = (py >> 2) * bw + (px >> 2);
      const bits = (mod[own] >>> (2 * ((py & 3) * 4 + (px & 3)))) & 3;
      const wgt = (mode[own] ? W1 : W0)[bits] / 8, punch = mode[own] && bits === 2;
      const o = (py * width + px) * 4;
      for (let k = 0; k < 4; k++) {
        const a = A[p * 4 + k] * w00 + A[q * 4 + k] * w10 + A[r * 4 + k] * w01 + A[s * 4 + k] * w11;
        const b = B[p * 4 + k] * w00 + B[q * 4 + k] * w10 + B[r * 4 + k] * w01 + B[s * 4 + k] * w11;
        const v = a * (1 - wgt) + b * wgt;
        out[o + k] = Math.min(255, Math.round(k < 3 ? v * 255 / 31 : v * 255 / 15));
      }
      if (punch) out[o + 3] = 0;
    }
  }
  return out;
}
