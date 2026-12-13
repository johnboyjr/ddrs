// macho.js - Mach-O reader for the DDR S program (32-bit ARM). A port of tools/macho.py for the browser.
// Reads only what the translator and the loader need: segments and sections, the symbol table (the program
// still has its debug names, so every function is named), and the indirect-symbol table that says which
// Apple / libc function each import stub and pointer slot stands for.
const LC_SEGMENT = 0x1, LC_SYMTAB = 0x2, LC_DYSYMTAB = 0xB;
const INDIRECT_SYMBOL_LOCAL = 0x80000000, INDIRECT_SYMBOL_ABS = 0x40000000;

function cstr(u8, p, max) { let e = p; const lim = max === undefined ? u8.length : Math.min(u8.length, p + max); while (e < lim && u8[e]) e++; let s = ''; for (let i = p; i < e; i++) s += String.fromCharCode(u8[i]); return s; }

export class MachO {
  constructor(bytes) {
    this.d = bytes;
    const dv = this.dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const u = (o) => dv.getUint32(o, true);
    if (u(0) !== 0xFEEDFACE) throw new Error('not a 32-bit little-endian Mach-O program');
    this.cpu = u(4); this.sub = u(8);
    const ncmds = u(16);
    this.segments = []; this.sections = []; this.symbols = []; this.indirect = [];
    let p = 28;
    for (let k = 0; k < ncmds; k++) {
      const cmd = u(p), cs = u(p + 4);
      if (cmd === LC_SEGMENT) {
        const name = cstr(bytes, p + 8, 16);
        const vm = u(p + 24), vs = u(p + 28), fo = u(p + 32), fs = u(p + 36), nsects = u(p + 48);
        this.segments.push({ name, vm, vs, fo, fs });
        let q = p + 56;
        for (let i = 0; i < nsects; i++) {
          this.sections.push({ seg: name, name: cstr(bytes, q, 16), addr: u(q + 32), size: u(q + 36), off: u(q + 40),
            flags: u(q + 56), r1: u(q + 60), r2: u(q + 64) });
          q += 68;
        }
      } else if (cmd === LC_SYMTAB) {
        const symoff = u(p + 8), nsyms = u(p + 12), stroff = u(p + 16);
        for (let i = 0; i < nsyms; i++) {
          const o = symoff + 12 * i;
          this.symbols.push({ name: cstr(bytes, stroff + u(o)), value: u(o + 8), type: bytes[o + 4], sect: bytes[o + 5] });
        }
      } else if (cmd === LC_DYSYMTAB) {
        const indoff = u(p + 8 + 48), nind = u(p + 8 + 52);
        for (let i = 0; i < nind; i++) this.indirect.push(u(indoff + 4 * i));
        this.extreloff = u(p + 8 + 56); this.nextrel = u(p + 8 + 60);
      }
      p += cs;
    }
  }
  section(seg, name) { return this.sections.find((s) => s.seg === seg && s.name === name) || null; }
  // a word at a virtual address (from the file; zero-fill parts read as 0)
  u32(addr) {
    for (const s of this.segments) {
      if (addr >= s.vm && addr < s.vm + s.vs) { const o = addr - s.vm; return o + 4 <= s.fs ? this.dv.getUint32(s.fo + o, true) : 0; }
    }
    throw new Error('address outside the program: ' + addr.toString(16));
  }
  // {address: name} for import stubs (__symbol_stub4) and pointer slots (__la/__nl_symbol_ptr)
  imports() {
    const out = new Map();
    for (const s of this.sections) {
      const kind = s.flags & 0xFF; let step;
      if (kind === 8) step = s.r2; else if (kind === 6 || kind === 7) step = 4; else continue;
      for (let i = 0; i < Math.floor(s.size / step); i++) {
        const idx = this.indirect[s.r1 + i];
        if (idx & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS)) continue;
        out.set(s.addr + i * step, this.symbols[idx].name);
      }
    }
    return out;
  }
  // [[address, symbol name]]: pointers in the data that the loader points at an imported symbol
  extRelocs() {
    const out = [];
    for (let i = 0; i < this.nextrel; i++) {
      const addr = this.dv.getUint32(this.extreloff + 8 * i, true), info = this.dv.getUint32(this.extreloff + 8 * i + 4, true);
      const symnum = info & 0xFFFFFF, ext = (info >>> 27) & 1, length = (info >>> 25) & 3;
      if (!ext || length !== 2) throw new Error('unexpected relocation');
      out.push([addr >>> 0, this.symbols[symnum].name]);
    }
    return out;
  }
  stubSection() { return this.sections.find((s) => (s.flags & 0xFF) === 8) || null; }
  // sorted [[address, name]] of the code in __text: debug (stabs N_FUN) and normal symbols
  functions() {
    const text = this.section('__TEXT', '__text'), found = new Map();
    for (const { name, value, type } of this.symbols) {
      if (!(value >= text.addr && value < text.addr + text.size) || !name) continue;
      if (type === 0x24) { if (!found.has(value)) found.set(value, name); }
      else if (!(type & 0xE0) && (type & 0x0E) === 0x0E) { if (!found.has(value)) found.set(value, name); }
    }
    return [...found.entries()].sort((a, b) => a[0] - b[0]);
  }
}
