// translate.js - ARM (ARMv6 + VFPv2, ARM mode) -> WebAssembly, in the browser.
// A port of tools/armrecomp.py that writes a WebAssembly module directly (no C compiler), so the page can
// build the game from the player's own program file. The website holds only this translator and the runtime.
//
// How the code is translated (labelled so later fixes know what they rely on):
//  * Each function is followed from its first instruction (only reachable code is translated, so the literal
//    pools between functions are never taken for code) - the same walk as armrecomp.py.
//  * Registers r0-r15 and the flags N Z C V live in WebAssembly locals while a function runs. They are written
//    back to the Cpu structure (rt/cpu.h) before any call and on return, and read back after a call ("spill" /
//    "reload"). VFP registers stay in Cpu.v (memory).
//  * A function's code is split into blocks at every jump target; a loop with a br_table picks the block
//    ("goto" = set the block number, branch to the loop).
//  * Reading pc gives the instruction's address + 8, as on the ARM.
//  * bl / blx: a call. A function returns with bx lr, mov pc, lr or a pop / ldm that loads pc from the stack.
//  * mov lr, pc followed by an instruction that writes pc: a call through a pointer.
//  * ldrls pc, [pc, rN, lsl #2]: a switch table (the entries follow the next instruction).
//  * Loads from the program's own read-only text (pc-relative literals) are folded to constants.
import { MachO } from './macho.js';

// ------------------------------------------------------------------ Cpu layout (rt/cpu.h, checked with clang)
const CPU = { r: 0, nf: 64, zf: 68, cf: 72, vf: 76, sc: 80, v: 88, fn: 216, fz: 220, fc: 224, fv: 228 };

// ------------------------------------------------------------------ WebAssembly encoding
const T = { i32: 0x7f, i64: 0x7e, f32: 0x7d, f64: 0x7c };
const OP = {
  unreachable: 0x00, block: 0x02, loop: 0x03, if: 0x04, else: 0x05, end: 0x0b, br: 0x0c, br_table: 0x0e, return: 0x0f, call: 0x10,
  drop: 0x1a, lget: 0x20, lset: 0x21, ltee: 0x22,
  i32load: 0x28, i64load: 0x29, f32load: 0x2a, f64load: 0x2b, i32load8s: 0x2c, i32load8u: 0x2d, i32load16s: 0x2e, i32load16u: 0x2f,
  i32store: 0x36, i64store: 0x37, f32store: 0x38, f64store: 0x39, i32store8: 0x3a, i32store16: 0x3b,
  i32const: 0x41, i64const: 0x42,
  i32eqz: 0x45, i32eq: 0x46, i32ne: 0x47, i32lts: 0x48, i32ltu: 0x49, i32gts: 0x4a, i32gtu: 0x4b, i32les: 0x4c, i32leu: 0x4d, i32ges: 0x4e, i32geu: 0x4f,
  i64eqz: 0x50,
  i32clz: 0x67, i32add: 0x6a, i32sub: 0x6b, i32mul: 0x6c, i32and: 0x71, i32or: 0x72, i32xor: 0x73, i32shl: 0x74, i32shrs: 0x75, i32shru: 0x76, i32rotr: 0x78,
  i64add: 0x7c, i64sub: 0x7d, i64mul: 0x7e, i64or: 0x84, i64shl: 0x86, i64shrs: 0x87, i64shru: 0x88,
  f32abs: 0x8b, f32neg: 0x8c, f32sqrt: 0x91, f32add: 0x92, f32sub: 0x93, f32mul: 0x94, f32div: 0x95,
  f64abs: 0x99, f64neg: 0x9a, f64sqrt: 0x9f, f64add: 0xa0, f64sub: 0xa1, f64mul: 0xa2, f64div: 0xa3,
  i32wrap: 0xa7, i64exts: 0xac, i64extu: 0xad,
  f32cvts: 0xb2, f32cvtu: 0xb3, f32demote: 0xb6, f64cvts: 0xb7, f64cvtu: 0xb8, f64promote: 0xbb,
  i32ext8s: 0xc0, i32ext16s: 0xc1,
};

class Bytes {
  constructor() { this.a = new Uint8Array(1 << 16); this.n = 0; }
  grow(k) { if (this.n + k > this.a.length) { let m = this.a.length * 2; while (m < this.n + k) m *= 2; const b = new Uint8Array(m); b.set(this.a.subarray(0, this.n)); this.a = b; } }
  b(x) { this.grow(1); this.a[this.n++] = x; }
  u(v) { v >>>= 0; do { let x = v & 0x7f; v >>>= 7; if (v) x |= 0x80; this.b(x); } while (v); }   // unsigned LEB128
  s(v) { v |= 0; for (;;) { const x = v & 0x7f; v >>= 7; if ((v === 0 && !(x & 0x40)) || (v === -1 && (x & 0x40))) { this.b(x); return; } this.b(x | 0x80); } }   // signed LEB128 (i32)
  bytes(arr) { this.grow(arr.length); this.a.set(arr, this.n); this.n += arr.length; }
  str(s) { const e = new TextEncoder().encode(s); this.u(e.length); this.bytes(e); }
  out() { return this.a.subarray(0, this.n); }
}

const COND_NAMES = ['EQ', 'NE', 'CS', 'CC', 'MI', 'PL', 'VS', 'VC', 'HI', 'LS', 'GE', 'LT', 'GT', 'LE', 'AL', 'NV'];
class Unsupported extends Error {}
const ror = (v, n) => { n &= 31; return n ? ((v >>> n) | (v << (32 - n))) >>> 0 : v >>> 0; };
const hex = (v) => (v >>> 0).toString(16);

// imports the game module takes from the runtime (rt/cpu.c, rt/link.c): name -> [params, results]
const HELPERS = {
  call_addr: [[T.i32, T.i32], []], jump_addr: [[T.i32, T.i32], []], unsupported: [[T.i32, T.i32, T.i32], []], svc: [[T.i32, T.i32], []],
  sh_lsl: [[T.i32, T.i32, T.i32, T.i32], [T.i32]], sh_lsr: [[T.i32, T.i32, T.i32, T.i32], [T.i32]], sh_asr: [[T.i32, T.i32, T.i32, T.i32], [T.i32]], sh_ror: [[T.i32, T.i32, T.i32, T.i32], [T.i32]],
  cpsr_get: [[T.i32], [T.i32]], cpsr_set_flags: [[T.i32, T.i32], []], fpscr_get: [[T.i32], [T.i32]], fpscr_set: [[T.i32, T.i32], []],
  vfp_cmp: [[T.i32, T.f64, T.f64], []],
  cvt_s32_trunc: [[T.f64], [T.i32]], cvt_s32_round: [[T.f64], [T.i32]], cvt_u32_trunc: [[T.f64], [T.i32]], cvt_u32_round: [[T.f64], [T.i32]],
  missing_import_named: [[T.i32, T.i32, T.i32], []],
};

const sanitize = (name) => name.replace(/[^A-Za-z0-9_]/g, '_');

// ------------------------------------------------------------------ the translator
export class Translator {
  // rtHas(name): whether the runtime has I_<name>; guestBase: where guest memory starts in the shared memory;
  // nameAddr(name): an address (in runtime memory) of the import's name as a C string, for placeholders
  constructor(exeBytes, { rtHas, guestBase, nameAddr, seenAddr }) {
    const m = this.m = new MachO(exeBytes);
    const text = m.section('__TEXT', '__text');
    this.textLo = text.addr; this.textHi = text.addr + text.size;
    this.funcs = m.functions();
    this.fstart = new Set(this.funcs.map((f) => f[0]));
    this.fname = new Map(this.funcs);
    this.imports = m.imports();
    const st = m.stubSection();
    this.stubLo = st.addr; this.stubHi = st.addr + st.size;
    this.ro = m.sections.filter((s) => s.seg === '__TEXT').map((s) => [s.addr, s.addr + s.size]);
    this.problems = [];
    this.GB = guestBase >>> 0;
    this.rtHas = rtHas; this.nameAddr = nameAddr; this.seenAddr = seenAddr;
    // function index space: helper imports, I_ imports (as used), placeholders, then the program's functions
    this.importFuncs = [];          // [module, name, typeIndex]
    this.importIndex = new Map();   // name -> function index
    this.types = []; this.typeKey = new Map();
    for (const [n, [p, r]] of Object.entries(HELPERS)) this.addImport(n, p, r);
    // every import name the program has: a runtime function I_<name> or a placeholder (defined in this module)
    this.importNames = [...new Set(this.imports.values())].sort();
    this.placeholders = [];
    for (const n of this.importNames) {
      const fn = 'I_' + sanitize(n);
      if (rtHas(fn)) this.addImport(fn, [T.i32], []);
      else this.placeholders.push(n);
    }
    this.nImported = this.importFuncs.length;
    this.placeholderIndex = new Map(this.placeholders.map((n, i) => [n, this.nImported + i]));
    this.funcIndex = new Map(this.funcs.map(([a], i) => [a, this.nImported + this.placeholders.length + i]));
  }
  type(params, results) {
    const k = params.join(',') + '>' + results.join(',');
    if (!this.typeKey.has(k)) { this.typeKey.set(k, this.types.length); this.types.push([params, results]); }
    return this.typeKey.get(k);
  }
  addImport(name, params, results) { this.importIndex.set(name, this.importFuncs.length); this.importFuncs.push(['rt', name, this.type(params, results)]); }
  word(a) { return this.m.u32(a); }
  isRo(a) { return this.ro.some(([lo, hi]) => a >= lo && a < hi); }
  // the function index a direct call / tail call to target uses, or -1 for a call through call_addr
  calleeIndex(target) {
    if (target >= this.stubLo && target < this.stubHi) {
      const name = this.imports.get(target);
      if (!name) throw new Unsupported('stub without import ' + hex(target));
      const fn = 'I_' + sanitize(name);
      return this.importIndex.has(fn) ? this.importIndex.get(fn) : this.placeholderIndex.get(name);
    }
    if (this.fstart.has(target)) return this.funcIndex.get(target);
    return -1;
  }

  // ---------------------------------------------------------------- the walk (same as armrecomp.py)
  writesPcEnd(w) {
    const op = (w >>> 25) & 7;
    if ((w & 0x0FFFFFF0) === 0x012FFF10) return true;
    if (op === 4 && ((w >>> 20) & 1) && (w & 0x8000)) return true;
    if ((op === 2 || op === 3) && ((w >>> 20) & 1) && ((w >>> 12) & 15) === 15 && !(op === 3 && (w & 0x10))) return true;
    if ((op === 0 || op === 1) && ((w >>> 12) & 15) === 15 && ![8, 9, 10, 11].includes((w >>> 21) & 15)) {
      if (!(op === 0 && (w & 0x90) === 0x90)) return true;
    }
    return false;
  }
  switchCount(a, rn) {
    for (let back = 1; back < 6; back++) {
      const w = this.word(a - 4 * back);
      if ((w & 0x0FF00000) === 0x03500000 && ((w >>> 16) & 15) === rn) return ror(w & 0xFF, ((w >>> 8) & 15) * 2) + 1;
    }
    throw new Unsupported('switch without a bound at ' + hex(a));
  }
  walk(start) {
    const seen = new Set(), order = [], targets = new Set(), work = [start], switches = new Map(), fallthrough = new Set();
    while (work.length) {
      let a = work.pop();
      while (!seen.has(a)) {
        if (!(a >= this.textLo && a < this.textHi)) throw new Unsupported('runs outside the text at ' + hex(a));
        if (this.fstart.has(a) && a !== start) { fallthrough.add(a); break; }
        seen.add(a); order.push(a);
        const w = this.word(a), cond = w >>> 28, op = (w >>> 25) & 7;
        let ends = false;
        if ((w & 0x0FFFFFFF) === 0x01A0E00F && this.writesPcEnd(this.word(a + 4))) { seen.add(a + 4); order.push(a + 4); a += 8; continue; }
        if (op === 5 && cond !== 15) {
          let off = w & 0xFFFFFF; if (off & 0x800000) off -= 0x1000000;
          const t = (a + 8 + off * 4) >>> 0;
          if (!(w & 0x01000000)) {
            if (!this.fstart.has(t) && t >= this.textLo && t < this.textHi) { targets.add(t); work.push(t); }
            if (cond === 14) ends = true;
          }
        } else if ((w & 0x0FFFFFF0) === 0x079FF100) {
          const rn = w & 15, n = this.switchCount(a, rn);
          const entries = []; for (let i = 0; i < n; i++) entries.push(this.word(a + 8 + 4 * i));
          switches.set(a, [rn, entries]);
          for (const t of entries) { targets.add(t); work.push(t); }
          for (let i = 0; i < n; i++) seen.add(a + 8 + 4 * i);
          if (cond === 14) ends = true; else targets.add(a + 4);
        } else if (this.writesPcEnd(w)) { if (cond === 14) ends = true; }
        if (ends) break;
        a += 4;
      }
    }
    order.sort((x, y) => x - y);
    return { seen, order, targets, switches, fallthrough };
  }

  // ---------------------------------------------------------------- one function -> a WebAssembly function body
  functionBody(start) {
    const W = this.walk(start);
    return new FnEmit(this, start, W).emit();
  }

  // ---------------------------------------------------------------- the whole module
  build(progress) {
    const funcTypeIdx = this.type([T.i32], []);
    const bodies = [];
    let k = 0;
    for (const [a, name] of this.funcs) {
      let body;
      try { body = this.functionBody(a); }
      catch (e) {
        if (!(e instanceof Unsupported)) throw e;
        this.problems.push(hex(a) + ' ' + name + ': ' + e.message);
        body = FnEmit.unsupportedBody(this, a);
      }
      bodies.push(body);
      if (progress && (++k % 200 === 0)) progress(k, this.funcs.length);
    }
    // placeholders: void m(Cpu *c) { missing_import_named(c, "<name>", &seen); }
    const phBodies = this.placeholders.map((n) => {
      const b = new Bytes(); b.u(0);
      b.b(OP.lget); b.u(0); b.b(OP.i32const); b.s(this.nameAddr(n)); b.b(OP.i32const); b.s(this.seenAddr(n));
      b.b(OP.call); b.u(this.importIndex.get('missing_import_named')); b.b(OP.end);
      return b.out().slice();
    });
    const mod = new Bytes();
    mod.bytes([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00]);
    const section = (id, fill) => { const s = new Bytes(); fill(s); mod.b(id); mod.u(s.n); mod.bytes(s.out()); };
    section(1, (s) => { s.u(this.types.length); for (const [p, r] of this.types) { s.b(0x60); s.u(p.length); for (const x of p) s.b(x); s.u(r.length); for (const x of r) s.b(x); } });
    section(2, (s) => {
      s.u(this.importFuncs.length + 1);
      for (const [mo, n, ti] of this.importFuncs) { s.str(mo); s.str(n); s.b(0x00); s.u(ti); }
      s.str('rt'); s.str('memory'); s.b(0x02); s.b(0x00); s.u(1);           // memory (min 1 page; the runtime's)
    });
    const nf = this.placeholders.length + bodies.length;
    section(3, (s) => { s.u(nf); for (let i = 0; i < nf; i++) s.u(funcTypeIdx); });
    // exports: placeholders p<i>, functions f<hex addr>
    section(7, (s) => {
      s.u(nf);
      this.placeholders.forEach((n, i) => { s.str('p' + i); s.b(0x00); s.u(this.nImported + i); });
      this.funcs.forEach(([a], i) => { s.str('f' + hex(a)); s.b(0x00); s.u(this.nImported + this.placeholders.length + i); });
    });
    section(10, (s) => { s.u(nf); for (const b of [...phBodies, ...bodies]) { s.u(b.length); s.bytes(b); } });
    return mod.out().slice();
  }
}

// ------------------------------------------------------------------ one function's code
const NTMP = 10;
class FnEmit {
  constructor(t, start, W) {
    this.t = t; this.start = start; Object.assign(this, W);
    this.name = t.fname.get(start) || '';
    // locals: 0 = c (param); 1-16 = r0-r15; 17-20 = N Z C V; 21 = block number; 22.. = i32 temps; then i64, f64 temps
    this.R = (n) => 1 + n; this.F = { n: 17, z: 18, c: 19, v: 20 }; this.LBL = 21; this.TMP0 = 22; this.I64 = 22 + NTMP; this.D0 = 23 + NTMP;
    this.b = new Bytes();
    this.ctrl = [];
    this.tmpUsed = 0;
    // registers this function may touch (spilled / reloaded around calls): every register field of every instruction
    let used = 0x4000 | 0x2000 | 0x100f;   // r0-r3, r12, sp, lr always
    for (const a of this.order) {
      const w = t.word(a);
      used |= (1 << (w & 15)) | (1 << ((w >>> 8) & 15)) | (1 << ((w >>> 12) & 15)) | (1 << ((w >>> 16) & 15));
      if (((w >>> 25) & 7) === 4) used |= w & 0xFFFF;
    }
    this.used = []; for (let n = 0; n < 15; n++) if (used & (1 << n)) this.used.push(n);
  }
  static unsupportedBody(t, a) {
    const b = new Bytes(); b.u(0);
    b.b(OP.lget); b.u(0); b.b(OP.i32const); b.s(a); b.b(OP.i32const); b.s(0); b.b(OP.call); b.u(t.importIndex.get('unsupported')); b.b(OP.end);
    return b.out().slice();
  }
  // -- low-level helpers
  op(x) { this.b.b(x); }
  i32(v) { this.b.b(OP.i32const); this.b.s(v | 0); }
  get(l) { this.b.b(OP.lget); this.b.u(l); }
  set(l) { this.b.b(OP.lset); this.b.u(l); }
  tee(l) { this.b.b(OP.ltee); this.b.u(l); }
  call(idx) { this.b.b(OP.call); this.b.u(idx); }
  helper(n) { this.call(this.t.importIndex.get(n)); }
  mem(o, align, off) { this.b.b(o); this.b.u(align); this.b.u(off >>> 0); }
  // guest memory (address on the stack): loads / stores at guest base
  gld(o) { this.mem(o, 0, this.t.GB); }
  gst(o) { this.mem(o, 0, this.t.GB); }
  gld_off(k) { this.mem(OP.i32load, 0, this.t.GB + k); }   // load word at (address on the stack) + k
  // Cpu fields: c pointer then the field
  cpuLd(off, o = OP.i32load) { this.get(0); this.mem(o, o === OP.f64load ? 3 : 2, off); }
  tmp() { if (this.tmpUsed >= NTMP) throw new Error('out of temps'); return this.TMP0 + this.tmpUsed++; }
  free(n = 1) { this.tmpUsed -= n; }
  open(kind, opc, bt = 0x40) { this.op(opc); this.op(bt); this.ctrl.push(kind); }
  close() { this.op(OP.end); this.ctrl.pop(); }
  depthOf(kind) { const i = this.ctrl.lastIndexOf(kind); if (i < 0) throw new Error('no ' + kind); return this.ctrl.length - 1 - i; }
  // -- registers
  rd(n, pc) { if (n === 15) this.i32(pc + 8); else this.get(this.R(n)); }
  wr(n) { this.set(this.R(n)); }            // value on the stack -> rN (n != 15)
  spill() {
    for (const n of this.used) { this.get(0); this.get(this.R(n)); this.mem(OP.i32store, 2, CPU.r + 4 * n); }
    for (const [k, off] of [['n', CPU.nf], ['z', CPU.zf], ['c', CPU.cf], ['v', CPU.vf]]) { this.get(0); this.get(this.F[k]); this.mem(OP.i32store, 2, off); }
  }
  reload() {
    for (const n of this.used) { this.cpuLd(CPU.r + 4 * n); this.wr(n); }
    for (const [k, off] of [['n', CPU.nf], ['z', CPU.zf], ['c', CPU.cf], ['v', CPU.vf]]) { this.cpuLd(off); this.set(this.F[k]); }
  }
  ret() { this.spill(); this.op(OP.return); }
  // call a function index (or call_addr with a constant target) as a normal call
  callTarget(target) {
    const idx = this.t.calleeIndex(target);
    this.spill();
    if (idx >= 0) { this.get(0); this.call(idx); } else { this.get(0); this.i32(target); this.helper('call_addr'); }
    this.reload();
  }
  tailCall(target) {
    const idx = this.t.calleeIndex(target);
    this.spill();
    if (idx >= 0) { this.get(0); this.call(idx); } else { this.get(0); this.i32(target); this.helper('call_addr'); }
    this.op(OP.return);
  }
  // value on the stack: call / jump through it
  callPtr() { const t = this.tmp(); this.set(t); this.spill(); this.get(0); this.get(t); this.helper('call_addr'); this.reload(); this.free(); }
  jumpPtr() { const t = this.tmp(); this.set(t); this.spill(); this.get(0); this.get(t); this.helper('jump_addr'); this.op(OP.return); this.free(); }
  goto(target) { this.i32(this.blockOf.get(target)); this.set(this.LBL); this.op(OP.br); this.b.u(this.depthOf('D')); }
  unsupportedHere(pc, w) { this.spill(); this.get(0); this.i32(pc); this.i32(w); this.helper('unsupported'); this.op(OP.return); }
  // condition (pushes 0/1)
  cond(c) {
    const F = this.F;
    switch (c) {
      case 0: this.get(F.z); break; case 1: this.get(F.z); this.op(OP.i32eqz); break;
      case 2: this.get(F.c); break; case 3: this.get(F.c); this.op(OP.i32eqz); break;
      case 4: this.get(F.n); break; case 5: this.get(F.n); this.op(OP.i32eqz); break;
      case 6: this.get(F.v); break; case 7: this.get(F.v); this.op(OP.i32eqz); break;
      case 8: this.get(F.c); this.get(F.z); this.op(OP.i32eqz); this.op(OP.i32and); break;
      case 9: this.get(F.c); this.op(OP.i32eqz); this.get(F.z); this.op(OP.i32or); break;
      case 10: this.get(F.n); this.get(F.v); this.op(OP.i32eq); break;
      case 11: this.get(F.n); this.get(F.v); this.op(OP.i32ne); break;
      case 12: this.get(F.z); this.op(OP.i32eqz); this.get(F.n); this.get(F.v); this.op(OP.i32eq); this.op(OP.i32and); break;
      case 13: this.get(F.z); this.get(F.n); this.get(F.v); this.op(OP.i32ne); this.op(OP.i32or); break;
      default: throw new Unsupported('condition ' + c);
    }
  }

  // -- operands: a register operand with an immediate or register shift. Returns { val(), carry() } emitters.
  // (want_carry: register shifts call sh_* with carry = 1, which sets Cpu.sc; Cpu.cf must be current for a 0 shift)
  shifter(w, pc, wantCarry) {
    const rm = w & 15, typ = (w >>> 5) & 3;
    const v = () => this.rd(rm, pc);
    if (w & 0x10) {
      const rs = (w >>> 8) & 15, fn = ['sh_lsl', 'sh_lsr', 'sh_asr', 'sh_ror'][typ];
      return {
        val: () => {
          if (wantCarry) { this.get(0); this.get(this.F.c); this.mem(OP.i32store, 2, CPU.cf); }
          this.get(0); v(); this.get(this.R(rs)); this.i32(0xFF); this.op(OP.i32and); this.i32(wantCarry ? 1 : 0); this.helper(fn);
        },
        carry: () => this.cpuLd(CPU.sc),
        regShift: true,
      };
    }
    const n = (w >>> 7) & 31;
    const bit = (k) => () => { v(); if (k) { this.i32(k); this.op(OP.i32shru); } this.i32(1); this.op(OP.i32and); };
    if (typ === 0) {
      if (n === 0) return { val: v, carry: () => this.get(this.F.c) };
      return { val: () => { v(); this.i32(n); this.op(OP.i32shl); }, carry: bit(32 - n) };
    }
    if (typ === 1) {
      if (n === 0) return { val: () => this.i32(0), carry: () => { v(); this.i32(31); this.op(OP.i32shru); } };
      return { val: () => { v(); this.i32(n); this.op(OP.i32shru); }, carry: bit(n - 1) };
    }
    if (typ === 2) {
      if (n === 0) return { val: () => { v(); this.i32(31); this.op(OP.i32shrs); }, carry: () => { v(); this.i32(31); this.op(OP.i32shru); } };
      return { val: () => { v(); this.i32(n); this.op(OP.i32shrs); }, carry: bit(n - 1) };
    }
    if (n === 0) return { val: () => { v(); this.i32(1); this.op(OP.i32shru); this.get(this.F.c); this.i32(31); this.op(OP.i32shl); this.op(OP.i32or); }, carry: bit(0) };   // RRX
    return { val: () => { v(); this.i32(n); this.op(OP.i32rotr); }, carry: bit(n - 1) };
  }

  // ---------------------------------------------------------------- instructions. Each returns `ends`
  // (control does not continue to pc+4 when the instruction runs).
  insn(pc, w) {
    const cond = w >>> 28, op = (w >>> 25) & 7;
    if (cond === 15) throw new Unsupported(op === 5 ? 'blx imm' : 'unconditional space ' + hex(w));
    if (op === 0 || op === 1) return this.dpOrMisc(pc, w);
    if (op === 2 || op === 3) {
      if (op === 3 && (w & 0x10)) { this.media(pc, w); return false; }
      return this.ldrStr(pc, w);
    }
    if (op === 4) return this.ldmStm(pc, w);
    if (op === 5) {
      let off = w & 0xFFFFFF; if (off & 0x800000) off -= 0x1000000;
      const target = (pc + 8 + off * 4) >>> 0;
      if (w & 0x01000000) { this.i32(pc + 4); this.wr(14); this.callTarget(target); return false; }   // BL
      if ((this.seen.has(target) && target !== this.start) || (target === this.start && this.targets.has(target))) { this.goto(target); return true; }
      this.tailCall(target); return true;
    }
    if (op === 6 || (op === 7 && !(w & 0x01000000))) { this.vfp(pc, w); return false; }
    if (op === 7) { this.spill(); this.get(0); this.i32(w & 0xFFFFFF); this.helper('svc'); this.reload(); return false; }
    throw new Unsupported(hex(w));
  }

  dpOrMisc(pc, w) {
    const I = (w >>> 25) & 1;
    if (!I && (w & 0x90) === 0x90) {
      if ((w & 0xF0) === 0x90) { this.multiply(pc, w); return false; }
      return this.extraLs(pc, w);
    }
    const opc = (w >>> 21) & 15, S = (w >>> 20) & 1;
    if (opc >= 8 && opc <= 11 && !S) return this.misc(pc, w);
    const rn = (w >>> 16) & 15, rd = (w >>> 12) & 15;
    const logical = [0, 1, 8, 9, 12, 13, 14, 15].includes(opc);
    const wantCarry = S && logical;
    const OP2 = this.tmp(), SCO = this.tmp(), A = this.tmp(), RES = this.tmp();
    // op2 (and the shifter carry)
    if (I) {
      const rot = ((w >>> 8) & 15) * 2, imm = ror(w & 0xFF, rot);
      this.i32(imm); this.set(OP2);
      if (wantCarry) { if (rot) this.i32(imm >>> 31); else this.get(this.F.c); this.set(SCO); }
    } else {
      const s = this.shifter(w, pc, wantCarry);
      s.val(); this.set(OP2);
      if (wantCarry) { s.carry(); this.set(SCO); }
    }
    const usesA = opc !== 13 && opc !== 15;
    if (usesA) { this.rd(rn, pc); this.set(A); }
    const a = () => this.get(A), o = () => this.get(OP2);
    // result
    switch (opc) {
      case 0: case 8: a(); o(); this.op(OP.i32and); break;
      case 1: case 9: a(); o(); this.op(OP.i32xor); break;
      case 2: case 10: a(); o(); this.op(OP.i32sub); break;
      case 3: o(); a(); this.op(OP.i32sub); break;
      case 4: case 11: a(); o(); this.op(OP.i32add); break;
      case 5: a(); o(); this.op(OP.i32add); this.get(this.F.c); this.op(OP.i32add); break;
      case 6: a(); o(); this.op(OP.i32sub); this.get(this.F.c); this.op(OP.i32eqz); this.op(OP.i32sub); break;
      case 7: o(); a(); this.op(OP.i32sub); this.get(this.F.c); this.op(OP.i32eqz); this.op(OP.i32sub); break;
      case 12: a(); o(); this.op(OP.i32or); break;
      case 13: o(); break;
      case 14: a(); o(); this.i32(-1); this.op(OP.i32xor); this.op(OP.i32and); break;
      case 15: o(); this.i32(-1); this.op(OP.i32xor); break;
    }
    this.set(RES);
    const res = () => this.get(RES);
    if (S) {
      const F = this.F;
      // C and V first (they may need the old C), then N Z
      const vSub = (x, y) => { x(); y(); this.op(OP.i32xor); x(); res(); this.op(OP.i32xor); this.op(OP.i32and); this.i32(31); this.op(OP.i32shru); this.set(F.v); };   // ((x ^ y) & (x ^ res)) >> 31
      const vAdd = (x, y) => { x(); res(); this.op(OP.i32xor); y(); res(); this.op(OP.i32xor); this.op(OP.i32and); this.i32(31); this.op(OP.i32shru); this.set(F.v); };   // ((x ^ res) & (y ^ res)) >> 31
      const t64 = (sub, x, y) => {   // carry from a 64-bit x +/- y +/- carry: add -> (t >> 32), sub -> !(t >> 32)
        x(); this.op(OP.i64extu); y(); this.op(OP.i64extu); this.op(sub ? OP.i64sub : OP.i64add);
        this.get(F.c); if (sub) this.op(OP.i32eqz); this.op(OP.i64extu); this.op(sub ? OP.i64sub : OP.i64add);
        this.b.b(OP.i64const); this.b.s(32); this.op(OP.i64shru); this.op(OP.i32wrap);
        if (sub) { this.op(OP.i32eqz); }
        this.set(F.c);
      };
      if (logical) { this.get(SCO); this.set(F.c); }
      else if (opc === 2 || opc === 10) { a(); o(); this.op(OP.i32geu); this.set(F.c); vSub(a, o); }
      else if (opc === 3) { o(); a(); this.op(OP.i32geu); this.set(F.c); vSub(o, a); }
      else if (opc === 4 || opc === 11) { res(); a(); this.op(OP.i32ltu); this.set(F.c); vAdd(a, o); }
      else if (opc === 5) { t64(false, a, o); vAdd(a, o); }
      else if (opc === 6) { t64(true, a, o); vSub(a, o); }
      else if (opc === 7) { t64(true, o, a); vSub(o, a); }
      res(); this.i32(31); this.op(OP.i32shru); this.set(F.n);
      res(); this.op(OP.i32eqz); this.set(F.z);
    }
    this.free(4);
    if (opc >= 8 && opc <= 11) return false;
    if (rd === 15) {
      if (S) throw new Unsupported('movs pc (exception return)');
      if (opc === 13 && !I && (w & 0xFF0) === 0 && (w & 15) === 14) { this.ret(); return true; }   // mov pc, lr
      this.get(RES); this.jumpPtr(); return true;
    }
    this.get(RES); this.wr(rd);
    return false;
  }

  misc(pc, w) {
    if ((w & 0x0FFFFFF0) === 0x012FFF10) {                       // BX
      const rm = w & 15;
      if (rm === 14) { this.ret(); return true; }
      this.get(this.R(rm)); this.jumpPtr(); return true;
    }
    if ((w & 0x0FFFFFF0) === 0x012FFF30) {                       // BLX reg
      const rm = w & 15, t = this.tmp();
      this.get(this.R(rm)); this.set(t); this.i32(pc + 4); this.wr(14); this.get(t); this.free(); this.callPtr(); return false;
    }
    if ((w & 0x0FFF0FF0) === 0x016F0F10) {           // CLZ (i32.clz gives 32 for 0, as the ARM)
      this.get(this.R(w & 15)); this.op(OP.i32clz); this.wr((w >>> 12) & 15); return false;
    }
    if ((w & 0x0FBF0FFF) === 0x010F0000) {                       // MRS
      this.get(0); this.get(this.F.n); this.mem(OP.i32store, 2, CPU.nf); this.get(0); this.get(this.F.z); this.mem(OP.i32store, 2, CPU.zf);
      this.get(0); this.get(this.F.c); this.mem(OP.i32store, 2, CPU.cf); this.get(0); this.get(this.F.v); this.mem(OP.i32store, 2, CPU.vf);
      this.get(0); this.helper('cpsr_get'); this.wr((w >>> 12) & 15); return false;
    }
    if ((w & 0x0FB0FFF0) === 0x0120F000 && (w & 0x00080000)) {   // MSR cpsr_f, rm
      const v = this.R(w & 15), F = this.F;
      this.get(v); this.i32(31); this.op(OP.i32shru); this.set(F.n);
      this.get(v); this.i32(30); this.op(OP.i32shru); this.i32(1); this.op(OP.i32and); this.set(F.z);
      this.get(v); this.i32(29); this.op(OP.i32shru); this.i32(1); this.op(OP.i32and); this.set(F.c);
      this.get(v); this.i32(28); this.op(OP.i32shru); this.i32(1); this.op(OP.i32and); this.set(F.v);
      return false;
    }
    if ((w & 0x0FF000B0) === 0x01200080) {                       // SMLAW<y>
      const rd = (w >>> 16) & 15, ra = (w >>> 12) & 15, rs = (w >>> 8) & 15, rm = w & 15;
      this.get(this.R(rm)); this.op(OP.i64exts);
      this.get(this.R(rs)); if (w & 0x40) { this.i32(16); this.op(OP.i32shrs); } else this.op(OP.i32ext16s);
      this.op(OP.i64exts); this.op(OP.i64mul); this.b.b(OP.i64const); this.b.s(16); this.op(OP.i64shrs); this.op(OP.i32wrap);
      this.get(this.R(ra)); this.op(OP.i32add); this.wr(rd); return false;
    }
    throw new Unsupported('misc ' + hex(w));
  }

  multiply(pc, w) {
    const op = (w >>> 21) & 15, S = (w >>> 20) & 1;
    const rd = (w >>> 16) & 15, rn = (w >>> 12) & 15, rs = (w >>> 8) & 15, rm = w & 15;
    if (op === 0 || op === 1) {
      this.get(this.R(rm)); this.get(this.R(rs)); this.op(OP.i32mul);
      if (op === 1) { this.get(this.R(rn)); this.op(OP.i32add); }
      this.wr(rd);
      if (S) { this.get(this.R(rd)); this.i32(31); this.op(OP.i32shru); this.set(this.F.n); this.get(this.R(rd)); this.op(OP.i32eqz); this.set(this.F.z); }
      return;
    }
    if (op >= 4 && op <= 7) {                                   // UMULL UMLAL SMULL SMLAL (rd = RdHi, rn = RdLo)
      const sign = op >= 6, ext = sign ? OP.i64exts : OP.i64extu, T64 = this.I64;
      this.get(this.R(rm)); this.op(ext); this.get(this.R(rs)); this.op(ext); this.op(OP.i64mul);
      if (op === 5 || op === 7) {
        this.get(this.R(rd)); this.op(OP.i64extu); this.b.b(OP.i64const); this.b.s(32); this.op(OP.i64shl);
        this.get(this.R(rn)); this.op(OP.i64extu); this.op(OP.i64or); this.op(OP.i64add);
      }
      this.set(T64);
      this.get(T64); this.op(OP.i32wrap); this.wr(rn);
      this.get(T64); this.b.b(OP.i64const); this.b.s(32); this.op(OP.i64shru); this.op(OP.i32wrap); this.wr(rd);
      if (S) { this.get(T64); this.b.b(OP.i64const); this.b.s(63); this.op(OP.i64shru); this.op(OP.i32wrap); this.set(this.F.n); this.get(T64); this.op(OP.i64eqz); this.set(this.F.z); }
      return;
    }
    throw new Unsupported('mul op ' + op);
  }

  media(pc, w) {
    if ((w & 0x0F8F03F0) === 0x068F0070 && ((w >>> 16) & 15) === 15) {
      const kind = (w >>> 20) & 7, rd = (w >>> 12) & 15, rm = w & 15, rot = ((w >>> 10) & 3) * 8;
      if ([2, 3, 6, 7].includes(kind)) {
        this.get(this.R(rm)); if (rot) { this.i32(rot); this.op(OP.i32rotr); }
        if (kind === 2) this.op(OP.i32ext8s); else if (kind === 3) this.op(OP.i32ext16s);
        else if (kind === 6) { this.i32(0xFF); this.op(OP.i32and); } else { this.i32(0xFFFF); this.op(OP.i32and); }
        this.wr(rd); return;
      }
    }
    throw new Unsupported('media ' + hex(w));
  }

  // -- loads and stores. addrMode: pushes the access address; wb(): emits the base writeback (or nothing)
  addrMode(pc, w, offVal) {
    const P = (w >>> 24) & 1, U = (w >>> 23) & 1, Wb = (w >>> 21) & 1, rn = (w >>> 16) & 15;
    const base = () => this.rd(rn, pc);
    const sum = () => { base(); offVal(); this.op(U ? OP.i32add : OP.i32sub); };
    if (P) return { addr: sum, wb: Wb ? (A) => { this.get(A); this.wr(rn); } : null };
    return { addr: base, wb: () => { sum(); this.wr(rn); } };
  }
  ldrStr(pc, w) {
    const I = (w >>> 25) & 1, B = (w >>> 22) & 1, L = (w >>> 20) & 1, P = (w >>> 24) & 1, U = (w >>> 23) & 1, Wb = (w >>> 21) & 1;
    const rn = (w >>> 16) & 15, rd = (w >>> 12) & 15;
    let off;
    if (I) { const s = this.shifter(w & ~0x10, pc, false); off = s.val; }
    else off = () => this.i32(w & 0xFFF);
    if (rn === 15 && !I && P && !Wb && L && !B) {                  // a literal in the program's read-only text: a constant
      const a = (pc + 8 + (U ? (w & 0xFFF) : -(w & 0xFFF))) >>> 0;
      if (this.t.isRo(a)) {
        const val = this.t.word(a);
        if (rd === 15) { this.tailCall(val); return true; }
        this.i32(val); this.wr(rd); return false;
      }
    }
    const { addr, wb } = this.addrMode(pc, w, off);
    const A = this.tmp();
    addr(); this.set(A);
    if (L) {
      const ld = () => { this.get(A); this.gld(B ? OP.i32load8u : OP.i32load); };
      if (rd === 15) { const V = this.tmp(); ld(); this.set(V); if (wb) wb(A); this.get(V); this.free(2); this.jumpPtr(); return true; }
      if (wb && rd === rn) { const V = this.tmp(); ld(); this.set(V); wb(A); this.get(V); this.wr(rd); this.free(2); return false; }
      if (wb) wb(A);
      ld(); this.wr(rd); this.free(); return false;
    }
    this.get(A); if (rd === 15) this.i32(pc + 12); else this.rd(rd, pc);
    if (B) this.gst(OP.i32store8); else this.gst(OP.i32store);
    if (wb) wb(A);
    this.free(); return false;
  }
  extraLs(pc, w) {
    const I = (w >>> 22) & 1, L = (w >>> 20) & 1, rn = (w >>> 16) & 15, rd = (w >>> 12) & 15, sh = (w >>> 5) & 3;
    if (sh === 0) throw new Unsupported('swp ' + hex(w));
    const off = I ? () => this.i32(((w >>> 4) & 0xF0) | (w & 15)) : () => this.get(this.R(w & 15));
    const { addr, wb } = this.addrMode(pc, w, off);
    const A = this.tmp();
    addr(); this.set(A);
    if (L) {
      const ld = () => { this.get(A); this.gld(sh === 1 ? OP.i32load16u : sh === 2 ? OP.i32load8s : OP.i32load16s); };
      if (wb && rd === rn) { const V = this.tmp(); ld(); this.set(V); wb(A); this.get(V); this.wr(rd); this.free(2); return false; }
      if (wb) wb(A);
      ld(); this.wr(rd); this.free(); return false;
    }
    if (sh === 1) { this.get(A); this.rd(rd, pc); this.gst(OP.i32store16); if (wb) wb(A); this.free(); return false; }
    if (rd & 1) throw new Unsupported(sh === 2 ? 'ldrd odd' : 'strd odd');
    if (sh === 2) {                                             // LDRD
      if (wb) wb(A);
      const V0 = this.tmp(), V1 = this.tmp();
      this.get(A); this.gld(OP.i32load); this.set(V0); this.get(A); this.i32(4); this.op(OP.i32add); this.gld(OP.i32load); this.set(V1);
      this.get(V0); this.wr(rd); this.get(V1); this.wr(rd + 1); this.free(3); return false;
    }
    this.get(A); this.rd(rd, pc); this.gst(OP.i32store); this.get(A); this.i32(4); this.op(OP.i32add); this.rd(rd + 1, pc); this.gst(OP.i32store);   // STRD
    if (wb) wb(A);
    this.free(); return false;
  }
  // -- VFP (cp10 = single, cp11 = double). Registers in Cpu.v: s<k> at v + 4k, d<k> at v + 8k.
  vU(k) { return CPU.v + 4 * k; }
  vD(k) { return CPU.v + 8 * k; }
  ldU(k) { this.cpuLd(this.vU(k)); }
  stU(k, val) { this.get(0); val(); this.mem(OP.i32store, 2, this.vU(k)); }
  ldF(k) { this.cpuLd(this.vU(k), OP.f32load); }
  ldD(k) { this.get(0); this.mem(OP.f64load, 3, this.vD(k)); }
  vfp(pc, w) {
    const cp = (w >>> 8) & 15;
    if (cp !== 10 && cp !== 11) throw new Unsupported('coprocessor ' + cp + ' (' + hex(w) + ')');
    const dbl = cp === 11, op = (w >>> 24) & 15;
    const Sd = (((w >>> 12) & 15) << 1) | ((w >>> 22) & 1), Sn = (((w >>> 16) & 15) << 1) | ((w >>> 7) & 1), Sm = ((w & 15) << 1) | ((w >>> 5) & 1);
    const Dd = (w >>> 12) & 15, Dn = (w >>> 16) & 15, Dm = w & 15, rd = (w >>> 12) & 15;
    if (((w >>> 21) & 0x7F) === 0x62) {                         // two-register transfers
      const L = (w >>> 20) & 1, rn = (w >>> 16) & 15, k = dbl ? 2 * Dm : Sm;
      if (L) { this.ldU(k); this.wr(rd); this.ldU(k + 1); this.wr(rn); }
      else { this.stU(k, () => this.get(this.R(rd))); this.stU(k + 1, () => this.get(this.R(rn))); }
      return;
    }
    if (op === 12 || op === 13) {                               // loads / stores (and multiples)
      const P = (w >>> 24) & 1, U = (w >>> 23) & 1, Wb = (w >>> 21) & 1, L = (w >>> 20) & 1, rn = (w >>> 16) & 15;
      const imm = (w & 0xFF) * 4;
      if (P && !Wb) {                                           // vldr / vstr
        if (rn === 15 && L) {
          const lit = (pc + 8 + (U ? imm : -imm)) >>> 0;
          if (this.t.isRo(lit)) {
            if (dbl) { this.stU(2 * Dd, () => this.i32(this.t.word(lit))); this.stU(2 * Dd + 1, () => this.i32(this.t.word(lit + 4))); }
            else this.stU(Sd, () => this.i32(this.t.word(lit)));
            return;
          }
        }
        const A = this.tmp();
        this.rd(rn, pc); this.i32(imm); this.op(U ? OP.i32add : OP.i32sub); this.set(A);
        if (dbl) {
          if (L) { this.stU(2 * Dd, () => { this.get(A); this.gld(OP.i32load); }); this.stU(2 * Dd + 1, () => { this.get(A); this.gld_off(4); }); }
          else { this.get(A); this.ldU(2 * Dd); this.gst(OP.i32store); this.get(A); this.i32(4); this.op(OP.i32add); this.ldU(2 * Dd + 1); this.gst(OP.i32store); }
        } else if (L) this.stU(Sd, () => { this.get(A); this.gld(OP.i32load); });
        else { this.get(A); this.ldU(Sd); this.gst(OP.i32store); }
        this.free(); return;
      }
      // multiple: IA (P=0 U=1), DB (P=1 U=0 W=1). Doubles: imm8 = 2n (or 2n+1 for the "X" form)
      const words = w & 0xFF;
      const first = dbl ? 2 * Dd : Sd, count = dbl ? Math.floor(words / 2) * 2 : words;
      if (P === U) throw new Unsupported('vldm mode ' + hex(w));
      const A = this.tmp();
      this.rd(rn, pc); if (P) { this.i32(words * 4); this.op(OP.i32sub); } this.set(A);
      for (let i = 0; i < count; i++) {
        if (L) this.stU(first + i, () => { this.get(A); this.gld_off(4 * i); });
        else { this.get(A); this.i32(4 * i); this.op(OP.i32add); this.ldU(first + i); this.gst(OP.i32store); }
      }
      if (Wb) { this.rd(rn, pc); this.i32(words * 4); this.op(P ? OP.i32sub : OP.i32add); this.wr(rn); }
      this.free(); return;
    }
    if (op === 14 && (w & 0x10)) {                              // single register transfers
      const opc1 = (w >>> 21) & 7, L = (w >>> 20) & 1;
      if (opc1 === 7) {                                         // vmrs / vmsr
        const reg = (w >>> 16) & 15;
        if (L) {
          if (reg === 1 && rd === 15) {                         // vmrs APSR_nzcv, fpscr
            this.cpuLd(CPU.fn); this.set(this.F.n); this.cpuLd(CPU.fz); this.set(this.F.z); this.cpuLd(CPU.fc); this.set(this.F.c); this.cpuLd(CPU.fv); this.set(this.F.v);
            return;
          }
          if (reg === 1) { this.get(0); this.helper('fpscr_get'); this.wr(rd); return; }
          this.i32(0); this.wr(rd); return;                     // fpsid / fpexc: not used for anything
        }
        if (reg === 1) { this.get(0); this.get(this.R(rd)); this.helper('fpscr_set'); }
        return;
      }
      if (dbl) {                                                // vmov d[lo/hi] <-> r
        const idx = 2 * Dn + (opc1 & 1);
        if (L) { this.ldU(idx); this.wr(rd); } else this.stU(idx, () => this.get(this.R(rd)));
        return;
      }
      if (opc1 === 0) { if (L) { this.ldU(Sn); this.wr(rd); } else this.stU(Sn, () => this.get(this.R(rd))); return; }
      throw new Unsupported('vfp xfer ' + hex(w));
    }
    if (op !== 14) throw new Unsupported('vfp ' + hex(w));
    // data processing
    const pqrs = (((w >>> 23) & 1) << 3) | (((w >>> 20) & 3) << 1) | ((w >>> 6) & 1);
    const ld = dbl ? (k) => this.ldD(k) : (k) => this.ldF(k);
    const D = dbl ? Dd : Sd, N = dbl ? Dn : Sn, M = dbl ? Dm : Sm;
    const O = dbl ? { add: OP.f64add, sub: OP.f64sub, mul: OP.f64mul, div: OP.f64div, neg: OP.f64neg, abs: OP.f64abs, sqrt: OP.f64sqrt }
                  : { add: OP.f32add, sub: OP.f32sub, mul: OP.f32mul, div: OP.f32div, neg: OP.f32neg, abs: OP.f32abs, sqrt: OP.f32sqrt };
    const store = (val) => { this.get(0); val(); if (dbl) this.mem(OP.f64store, 3, this.vD(D)); else this.mem(OP.f32store, 2, this.vU(D)); };
    const nm = () => { ld(N); ld(M); this.op(O.mul); };
    if (pqrs !== 15) {
      const f = {
        0: () => { ld(D); nm(); this.op(O.add); },                         // vmla
        1: () => { ld(D); nm(); this.op(O.sub); },                         // vmls
        2: () => { ld(D); this.op(O.neg); nm(); this.op(O.add); },         // vnmls
        3: () => { ld(D); this.op(O.neg); nm(); this.op(O.sub); },         // vnmla
        4: () => { nm(); },                                                // vmul
        5: () => { nm(); this.op(O.neg); },                                // vnmul
        6: () => { ld(N); ld(M); this.op(O.add); },                        // vadd
        7: () => { ld(N); ld(M); this.op(O.sub); },                        // vsub
        8: () => { ld(N); ld(M); this.op(O.div); },                        // vdiv
      }[pqrs];
      if (!f) throw new Unsupported('vfp dp ' + pqrs + ' ' + hex(w));
      store(f); return;
    }
    const ext = (((w >>> 16) & 15) << 1) | ((w >>> 7) & 1);
    const toD = () => { if (!dbl) this.op(OP.f64promote); };
    switch (ext) {
      case 0: store(() => ld(M)); return;
      case 1: store(() => { ld(M); this.op(O.abs); }); return;
      case 2: store(() => { ld(M); this.op(O.neg); }); return;
      case 3: store(() => { ld(M); this.op(O.sqrt); }); return;
      case 8: case 9: this.get(0); ld(D); toD(); ld(M); toD(); this.helper('vfp_cmp'); return;
      case 10: case 11: this.get(0); ld(D); toD(); this.b.b(0x44); this.b.bytes(new Uint8Array(8)); this.helper('vfp_cmp'); return;   // f64.const 0
      case 15:
        if (dbl) { this.get(0); this.ldD(Dm); this.op(OP.f32demote); this.mem(OP.f32store, 2, this.vU(Sd)); }      // vcvt.f32.f64 Sd = Dm
        else { this.get(0); this.ldF(Sm); this.op(OP.f64promote); this.mem(OP.f64store, 3, this.vD(Dd)); }        // vcvt.f64.f32 Dd = Sm
        return;
      case 16: store(() => { this.ldU(Sm); this.op(dbl ? OP.f64cvtu : OP.f32cvtu); }); return;
      case 17: store(() => { this.ldU(Sm); this.op(dbl ? OP.f64cvts : OP.f32cvts); }); return;
      case 24: case 25: case 26: case 27: {
        const fn = { 24: 'cvt_u32_round', 25: 'cvt_u32_trunc', 26: 'cvt_s32_round', 27: 'cvt_s32_trunc' }[ext];
        this.stU(Sd, () => { if (dbl) this.ldD(Dm); else { this.ldF(Sm); this.op(OP.f64promote); } this.helper(fn); });
        return;
      }
    }
    throw new Unsupported('vfp ext ' + ext + ' ' + hex(w));
  }

  // the address an instruction writing pc jumps to (pointer calls): pushes it
  pcTarget(pc, w) {
    const op = (w >>> 25) & 7;
    if ((w & 0x0FFFFFF0) === 0x012FFF10) { this.get(this.R(w & 15)); return; }
    if (op === 2 || op === 3) {
      const I = (w >>> 25) & 1, P = (w >>> 24) & 1, U = (w >>> 23) & 1, rn = (w >>> 16) & 15;
      if (!P || ((w >>> 21) & 1) || ((w >>> 22) & 1)) throw new Unsupported('pointer call load form ' + hex(w));
      this.rd(rn, pc);
      if (I) this.shifter(w & ~0x10, pc, false).val(); else this.i32(w & 0xFFF);
      this.op(U ? OP.i32add : OP.i32sub); this.gld(OP.i32load); return;
    }
    if ((op === 0 || op === 1) && ((w >>> 21) & 15) === 13) {
      if (op === 1) { this.i32(ror(w & 0xFF, ((w >>> 8) & 15) * 2)); return; }
      this.shifter(w, pc, false).val(); return;
    }
    throw new Unsupported('pointer call form ' + hex(w));
  }

  // ---------------------------------------------------------------- the function: blocks and layout
  emit() {
    const t = this.t, order = this.order, seen = this.seen;
    const isPtrCall = (i) => { const a = order[i]; return (t.word(a) & 0x0FFFFFFF) === 0x01A0E00F && i + 1 < order.length && order[i + 1] === a + 4 && t.writesPcEnd(t.word(a + 4)); };
    // block leaders: the start, every jump target, the start of each run of code, and every place a goto may land
    const leaders = new Set([this.start, ...this.targets]);
    for (let i = 0; i < order.length; i++) {
      const a = order[i], next = order[i + 1];
      if (i === 0 || order[i - 1] !== a - 4) leaders.add(a);
      if (seen.has(a + 4) && next !== a + 4) leaders.add(a + 4);
      if (isPtrCall(i)) leaders.add(a + 8);
    }
    for (const a of [...leaders]) if (!seen.has(a) || !order.includes(a)) leaders.delete(a);
    const lead = order.filter((a) => leaders.has(a));
    this.blockOf = new Map(lead.map((a, i) => [a, i]));
    const nb = lead.length;
    const b = this.b;
    // locals: 16 regs + 4 flags + block number + temps (i32), then one i64
    b.u(2); b.u(16 + 4 + 1 + NTMP); b.b(T.i32); b.u(1); b.b(T.i64);
    // entry: registers and flags from the Cpu
    for (const n of this.used) { this.cpuLd(CPU.r + 4 * n); this.wr(n); }
    for (const [k, off] of [['n', CPU.nf], ['z', CPU.zf], ['c', CPU.cf], ['v', CPU.vf]]) { this.cpuLd(off); this.set(this.F[k]); }
    this.i32(this.blockOf.get(this.start)); this.set(this.LBL);
    this.open('D', OP.loop);
    for (let k = nb - 1; k >= 0; k--) this.open('B' + k, OP.block);
    this.get(this.LBL); b.b(OP.br_table); b.u(nb); for (let k = 0; k < nb; k++) b.u(k); b.u(nb - 1);
    let blk = -1;
    for (let i = 0; i < order.length; i++) {
      const a = order[i], w = t.word(a), cond = w >>> 28;
      if (leaders.has(a)) { this.close(); blk++; }                // end of block B_blk: its code follows
      let ends;
      try {
        if (this.switches.has(a)) {
          const [rn, entries] = this.switches.get(a);
          if (cond !== 14) { this.cond(cond); this.open('if', OP.if); }
          // block per case: br_table on rN (out of range: past them all)
          this.open('sw', OP.block);
          for (let k = entries.length - 1; k >= 0; k--) this.open('c' + k, OP.block);
          this.get(this.R(rn)); b.b(OP.br_table); b.u(entries.length); for (let k = 0; k < entries.length; k++) b.u(k); b.u(entries.length);
          for (let k = 0; k < entries.length; k++) { this.close(); this.goto(entries[k]); }
          this.close();
          if (cond !== 14) this.close();
          ends = cond === 14;
        } else if (isPtrCall(i)) {
          const w2 = t.word(a + 4), c2 = w2 >>> 28;
          if (cond !== 14 || c2 !== 14) {
            if (cond !== c2) throw new Unsupported('mov lr,pc / call with different conditions at ' + hex(a));
            this.cond(cond); this.open('if', OP.if);
          }
          this.i32(a + 8); this.wr(14); this.pcTarget(a + 4, w2); this.callPtr();
          if (cond !== 14) this.close();
          if (order[i + 2] !== a + 8) { if (!seen.has(a + 8)) throw new Unsupported('pointer call returns outside the function at ' + hex(a)); this.goto(a + 8); }
          i++;
          continue;
        } else {
          if (cond !== 14) { this.cond(cond); this.open('if', OP.if); }
          const mark = b.n, tmpMark = this.tmpUsed, ctrlMark = this.ctrl.length;
          try { ends = this.insn(a, w); }
          catch (e) {
            if (!(e instanceof Unsupported)) throw e;
            b.n = mark; this.tmpUsed = tmpMark; this.ctrl.length = ctrlMark;   // drop the partial code
            t.problems.push(hex(a) + ' ' + this.name + ': ' + e.message);
            this.unsupportedHere(a, w); ends = true;
          }
          if (cond !== 14) this.close();
        }
      } catch (e) {
        if (!(e instanceof Unsupported)) throw e;
        throw e;
      }
      // where does the code go after this instruction?
      const nxt = a + 4, follow = order[i + 1];
      const uncondEnd = ends && cond === 14;
      if (!uncondEnd && follow !== nxt) {
        if (this.fallthrough.has(nxt) || (t.fstart.has(nxt) && nxt !== this.start)) this.tailCall(nxt);
        else if (seen.has(nxt) && this.blockOf.has(nxt)) this.goto(nxt);
        else this.unsupportedHere(nxt, 0);
      }
    }
    while (this.ctrl.length) this.close();          // loop D (and any block left open)
    b.b(OP.end);
    return b.out().slice();
  }

  ldmStm(pc, w) {
    const P = (w >>> 24) & 1, U = (w >>> 23) & 1, S = (w >>> 22) & 1, Wb = (w >>> 21) & 1, L = (w >>> 20) & 1, rn = (w >>> 16) & 15;
    if (S) throw new Unsupported('ldm/stm ^');
    const regs = []; for (let i = 0; i < 16; i++) if (w & (1 << i)) regs.push(i);
    const n = regs.length;
    const start = U ? (P ? 4 : 0) : (P ? -4 * n : -(4 * n - 4));
    const A = this.tmp();
    this.get(this.R(rn)); this.i32(start); this.op(OP.i32add); this.set(A);
    const newBase = () => { this.get(A); this.i32(start); this.op(OP.i32sub); this.i32(4 * n); this.op(U ? OP.i32add : OP.i32sub); this.wr(rn); };
    if (L) {
      const VB = this.tmp(), VPC = this.tmp();
      regs.forEach((r, i) => {
        this.get(A); this.gld_off(4 * i);
        if (r === rn) this.set(VB); else if (r === 15) this.set(VPC); else this.wr(r);
      });
      if (Wb && !regs.includes(rn)) newBase();
      if (regs.includes(rn)) { this.get(VB); this.wr(rn); }
      if (regs.includes(15)) {
        if (rn === 13) { this.free(3); this.ret(); return true; }          // pop {..., pc}: the function returns
        this.get(VPC); this.free(3); this.jumpPtr(); return true;
      }
      this.free(3); return false;
    }
    regs.forEach((r, i) => { this.get(A); this.i32(4 * i); this.op(OP.i32add); if (r === 15) this.i32(pc + 12); else this.get(this.R(r)); this.gst(OP.i32store); });
    if (Wb) newBase();
    this.free(); return false;
  }
}

