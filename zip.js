// zip.js - read the player's .ipa (a zip file) in the browser. Only what DDR S needs:
// "stored" and "deflated" entries, decompressed with the browser's DecompressionStream.
export async function readZip(blob, wanted, progress) {
  const buf = new Uint8Array(await blob.arrayBuffer());
  const dv = new DataView(buf.buffer);
  // end of central directory: search backwards for its signature
  let e = buf.length - 22;
  while (e >= 0 && dv.getUint32(e, true) !== 0x06054b50) e--;
  if (e < 0) throw new Error('not a zip / .ipa file');
  const count = dv.getUint16(e + 10, true), cdOff = dv.getUint32(e + 16, true);
  const entries = [];
  for (let i = 0, p = cdOff; i < count; i++) {
    if (dv.getUint32(p, true) !== 0x02014b50) throw new Error('damaged zip directory');
    const method = dv.getUint16(p + 10, true), csize = dv.getUint32(p + 20, true), size = dv.getUint32(p + 24, true);
    const nlen = dv.getUint16(p + 28, true), xlen = dv.getUint16(p + 30, true), clen = dv.getUint16(p + 32, true), off = dv.getUint32(p + 42, true);
    const name = new TextDecoder().decode(buf.subarray(p + 46, p + 46 + nlen));
    entries.push({ name, method, csize, size, off });
    p += 46 + nlen + xlen + clen;
  }
  const out = new Map();
  let done = 0;
  const todo = entries.filter((x) => !x.name.endsWith('/') && wanted(x.name));
  for (const x of todo) {
    const lh = x.off, data0 = lh + 30 + dv.getUint16(lh + 26, true) + dv.getUint16(lh + 28, true);
    const comp = buf.subarray(data0, data0 + x.csize);
    let data;
    if (x.method === 0) data = comp.slice();
    else if (x.method === 8) data = new Uint8Array(await new Response(new Blob([comp]).stream().pipeThrough(new DecompressionStream('deflate-raw'))).arrayBuffer());
    else throw new Error('zip compression method ' + x.method + ' not supported (' + x.name + ')');
    out.set(x.name, data);
    if (progress && (++done % 20 === 0 || done === todo.length)) progress(done, todo.length);
  }
  return out;
}

// openIpa: the .ipa read once into memory (compressed); each file is unpacked only when it is asked for
// (synchronously: inflate.js). Files stored uncompressed (most of the music) are views into the .ipa, not copies.
// A few recently used unpacked files are kept (up to cacheBytes).
import { inflateRaw } from './inflate.js';
export async function openIpa(blob, cacheBytes = 48 << 20) {
  const buf = new Uint8Array(await blob.arrayBuffer());
  const dv = new DataView(buf.buffer);
  let e = buf.length - 22;
  while (e >= 0 && dv.getUint32(e, true) !== 0x06054b50) e--;
  if (e < 0) throw new Error('not a zip / .ipa file');
  const count = dv.getUint16(e + 10, true), cdOff = dv.getUint32(e + 16, true);
  const dir = new Map();
  let app = null;
  for (let i = 0, p = cdOff; i < count; i++) {
    if (dv.getUint32(p, true) !== 0x02014b50) throw new Error('damaged zip directory');
    const method = dv.getUint16(p + 10, true), csize = dv.getUint32(p + 20, true), size = dv.getUint32(p + 24, true);
    const nlen = dv.getUint16(p + 28, true), xlen = dv.getUint16(p + 30, true), clen = dv.getUint16(p + 32, true), off = dv.getUint32(p + 42, true);
    const name = new TextDecoder().decode(buf.subarray(p + 46, p + 46 + nlen));
    p += 46 + nlen + xlen + clen;
    const m = /^Payload\/([^/]+\.app)\/(.+)$/.exec(name);
    if (!m || name.endsWith('/')) continue;
    app = app || m[1];
    dir.set('/app/' + m[2], { method, csize, size, off });
  }
  const cache = new Map(); let cached = 0;
  const unpack = (x) => {
    const data0 = x.off + 30 + dv.getUint16(x.off + 26, true) + dv.getUint16(x.off + 28, true);
    const comp = buf.subarray(data0, data0 + x.csize);
    if (x.method === 0) return comp;
    if (x.method === 8) return inflateRaw(comp, x.size);
    throw new Error('zip compression method ' + x.method + ' not supported');
  };
  return {
    has: (p) => dir.has(p),
    size: (p) => { const x = dir.get(p); return x ? x.size : -1; },
    get(p) {
      const x = dir.get(p); if (!x) return undefined;
      if (cache.has(p)) { const d = cache.get(p); cache.delete(p); cache.set(p, d); return d; }   // (most recent last)
      const d = unpack(x);
      if (x.method !== 0 && d.length < cacheBytes) {
        cache.set(p, d); cached += d.length;
        for (const [k, v] of cache) { if (cached <= cacheBytes) break; cache.delete(k); cached -= v.length; }
      }
      return d;
    },
    count: dir.size,
  };
}
