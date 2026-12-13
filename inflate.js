// inflate.js - raw DEFLATE (zip method 8) decoder, synchronous. The game reads files synchronously, so files
// from the .ipa are unpacked on the spot when it asks for them (zip.js) instead of all at start.
// A plain implementation of RFC 1951 (stored, fixed and dynamic Huffman blocks).
const LBASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258];
const LEXT = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
const DBASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577];
const DEXT = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13];
const CLORDER = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15];

// a canonical Huffman table: counts per length, symbols in order
function huff(lengths, n) {
  const count = new Uint16Array(16), sym = new Uint16Array(n), offs = new Uint16Array(16);
  for (let i = 0; i < n; i++) count[lengths[i]]++;
  count[0] = 0;
  for (let i = 1; i < 16; i++) offs[i] = offs[i - 1] + count[i - 1];
  for (let i = 0; i < n; i++) if (lengths[i]) sym[offs[lengths[i]]++] = i;
  return { count, sym };
}
let FIXED_L, FIXED_D;
function fixed() {
  if (FIXED_L) return;
  const l = new Uint8Array(288);
  for (let i = 0; i < 144; i++) l[i] = 8; for (let i = 144; i < 256; i++) l[i] = 9; for (let i = 256; i < 280; i++) l[i] = 7; for (let i = 280; i < 288; i++) l[i] = 8;
  FIXED_L = huff(l, 288);
  const d = new Uint8Array(30).fill(5); FIXED_D = huff(d, 30);
}

// src: compressed bytes; size: the unpacked size (from the zip directory)
export function inflateRaw(src, size) {
  const out = new Uint8Array(size);
  let op = 0, ip = 0, bitbuf = 0, bitcnt = 0;
  const bits = (n) => {
    while (bitcnt < n) { if (ip >= src.length) throw new Error('compressed data ends early'); bitbuf |= src[ip++] << bitcnt; bitcnt += 8; }
    const v = bitbuf & ((1 << n) - 1); bitbuf >>>= n; bitcnt -= n; return v;
  };
  const decode = (h) => {
    let code = 0, first = 0, index = 0;
    for (let len = 1; len < 16; len++) {
      code |= bits(1);
      const c = h.count[len];
      if (code - c < first) return h.sym[index + (code - first)];
      index += c; first += c; first <<= 1; code <<= 1;
    }
    throw new Error('bad compressed data');
  };
  let last = 0;
  while (!last) {
    last = bits(1);
    const type = bits(2);
    if (type === 0) {
      bitbuf = 0; bitcnt = 0;
      const len = src[ip] | (src[ip + 1] << 8); ip += 4;
      out.set(src.subarray(ip, ip + len), op); ip += len; op += len;
      continue;
    }
    let lh, dh;
    if (type === 1) { fixed(); lh = FIXED_L; dh = FIXED_D; }
    else if (type === 2) {
      const nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
      const cl = new Uint8Array(19);
      for (let i = 0; i < ncode; i++) cl[CLORDER[i]] = bits(3);
      const ch = huff(cl, 19), lens = new Uint8Array(nlen + ndist);
      for (let i = 0; i < nlen + ndist;) {
        const s = decode(ch);
        if (s < 16) lens[i++] = s;
        else { let rep = 0, v = 0; if (s === 16) { v = lens[i - 1]; rep = 3 + bits(2); } else if (s === 17) rep = 3 + bits(3); else rep = 11 + bits(7); while (rep--) lens[i++] = v; }
      }
      lh = huff(lens, nlen); dh = huff(lens.subarray(nlen), ndist);
    } else throw new Error('bad compressed block');
    for (;;) {
      let s = decode(lh);
      if (s < 256) { out[op++] = s; continue; }
      if (s === 256) break;
      s -= 257;
      const len = LBASE[s] + bits(LEXT[s]);
      const ds = decode(dh), dist = DBASE[ds] + bits(DEXT[ds]);
      for (let k = 0; k < len; k++, op++) out[op] = out[op - dist];
    }
  }
  return out;
}
