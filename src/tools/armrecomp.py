"""ARM (ARMv6 + VFPv2, ARM mode) -> C translator for the DDR S iPhone program.

Usage:  python armrecomp.py <DDRSEU executable> <output folder>

Writes:
  code_NNN.c   every function of the program as a C function  void F_xxxxxx(Cpu *c)
  funcs.h      their prototypes
  table.c      address -> function table (for calls through pointers: C++ virtuals,
               Objective-C methods, callbacks), and the import list
  imports.h    one  void I_name(Cpu *c)  per Apple / libc function the program calls -
               written by hand in ../rt (anything missing is reported by the runtime)

How the code is translated (labelled so later fixes know what they rely on):
  * Each function is followed from its first instruction (only reachable code is
    translated, so the literal pools between functions are never taken for code).
  * Registers live in Cpu.r[]; flags N Z C V in Cpu; VFP registers in Cpu.v (s0-s31 = d0-d15).
  * Reading pc gives the instruction's address + 8, as on the ARM.
  * bl / blx: a C call. A function returns with  bx lr,  mov pc, lr  or a pop / ldm that
    loads pc from the stack - i.e. the program's normal compiled calling convention.
  * mov lr, pc  followed by an instruction that writes pc: a call through a pointer.
  * ldrls pc, [pc, rN, lsl #2]: a switch table (the entries follow the next instruction).
  * Loads from the program's own read-only text (pc-relative literals) are folded to constants.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import macho  # noqa: E402

COND = ['EQ', 'NE', 'CS', 'CC', 'MI', 'PL', 'VS', 'VC', 'HI', 'LS', 'GE', 'LT', 'GT', 'LE', 'AL', 'NV']
COND_C = {
    0: 'c->zf', 1: '!c->zf', 2: 'c->cf', 3: '!c->cf', 4: 'c->nf', 5: '!c->nf', 6: 'c->vf', 7: '!c->vf',
    8: '(c->cf && !c->zf)', 9: '(!c->cf || c->zf)', 10: '(c->nf == c->vf)', 11: '(c->nf != c->vf)',
    12: '(!c->zf && c->nf == c->vf)', 13: '(c->zf || c->nf != c->vf)', 14: None,
}


class Unsupported(Exception):
    pass


def ror(v, n):
    n &= 31
    return ((v >> n) | (v << (32 - n))) & 0xFFFFFFFF if n else v


def sanitize(name):
    return re.sub(r'[^A-Za-z0-9_]', '_', name)


class Translator:
    def __init__(self, m):
        self.m = m
        text = m.section('__TEXT', '__text')
        self.text_lo, self.text_hi = text.addr, text.addr + text.size
        self.funcs = m.functions()
        self.fstart = {a for a, _ in self.funcs}
        self.fname = dict(self.funcs)
        self.imports = m.imports()
        st = m.stub_section()
        self.stub_lo, self.stub_hi = st.addr, st.addr + st.size
        self.used_imports = set()
        ro = [s for s in m.sections if s.seg == '__TEXT']
        self.ro = [(s.addr, s.addr + s.size) for s in ro]
        self.problems = []

    # ---------------------------------------------------------------- helpers
    def word(self, a):
        return self.m.u32(a)

    def is_ro(self, a):
        return any(lo <= a < hi for lo, hi in self.ro)

    def callee(self, target):
        """C call for a direct call / tail call to target"""
        if self.stub_lo <= target < self.stub_hi:
            name = self.imports.get(target)
            if not name:
                raise Unsupported('stub without import %#x' % target)
            self.used_imports.add(name)
            return 'I_%s(c);' % sanitize(name)
        if target in self.fstart:
            return 'F_%06x(c);' % target
        return 'call_addr(c, 0x%x);' % target

    # ---------------------------------------------------------------- operands
    def reg(self, n, pc):
        return '0x%xu' % (pc + 8) if n == 15 else 'c->r[%d]' % n

    def shifter_reg(self, w, pc, want_carry):
        """value expression and carry expression of a register operand (bits 11:0, bit 4 = 0/1)"""
        rm = w & 15
        v = self.reg(rm, pc)
        typ = (w >> 5) & 3
        if w & 0x10:                                   # shift by register
            rs = (w >> 8) & 15
            amt = '(c->r[%d] & 0xFF)' % rs
            fn = ['sh_lsl', 'sh_lsr', 'sh_asr', 'sh_ror'][typ]
            return '%s(c, %s, %s, %d)' % (fn, v, amt, 1 if want_carry else 0), 'c->sc'
        n = (w >> 7) & 31
        if typ == 0:
            if n == 0:
                return v, 'c->cf'
            return '(%s << %d)' % (v, n), '((%s >> %d) & 1)' % (v, 32 - n)
        if typ == 1:
            if n == 0:
                return '0u', '(%s >> 31)' % v
            return '(%s >> %d)' % (v, n), '((%s >> %d) & 1)' % (v, n - 1)
        if typ == 2:
            if n == 0:
                return '(u32)((s32)%s >> 31)' % v, '(%s >> 31)' % v
            return '(u32)((s32)%s >> %d)' % (v, n), '((%s >> %d) & 1)' % (v, n - 1)
        if n == 0:                                      # RRX
            return '((%s >> 1) | (c->cf << 31))' % v, '(%s & 1)' % v
        return '((%s >> %d) | (%s << %d))' % (v, n, v, 32 - n), '((%s >> %d) & 1)' % (v, n - 1)

    # ---------------------------------------------------------------- one instruction
    def insn(self, pc, w, ctx):
        """C statements for the instruction at pc (without the condition). ctx: function info.
        Returns (code, ends) - ends: control does not continue to pc+4 (unconditionally)."""
        cond = w >> 28
        op = (w >> 25) & 7
        if cond == 15:
            if op == 5:                                  # BLX imm (to Thumb) - not used by this program
                raise Unsupported('blx imm')
            raise Unsupported('unconditional space %08x' % w)
        if op in (0, 1):
            return self.dp_or_misc(pc, w, ctx)
        if op in (2, 3):
            if op == 3 and w & 0x10:
                return self.media(pc, w), False
            return self.ldr_str(pc, w, ctx)
        if op == 4:
            return self.ldm_stm(pc, w, ctx)
        if op == 5:
            off = w & 0xFFFFFF
            if off & 0x800000:
                off -= 0x1000000
            target = (pc + 8 + off * 4) & 0xFFFFFFFF
            if w & 0x01000000:                           # BL
                return 'c->r[14] = 0x%xu; %s' % (pc + 4, self.callee(target)), False
            if target in ctx['body_targets_ok'](target):
                return 'goto L_%x;' % target, True
            return '%s return;' % self.callee(target), True   # tail call
        if op == 6 or (op == 7 and not (w & 0x01000000)):
            return self.vfp(pc, w, ctx), False
        if op == 7:
            return 'svc(c, 0x%x);' % (w & 0xFFFFFF), False
        raise Unsupported('%08x' % w)

    # data processing and the misc / multiply / extra load-store space
    def dp_or_misc(self, pc, w, ctx):
        I = (w >> 25) & 1
        if not I and (w & 0x90) == 0x90:
            if (w & 0xF0) == 0x90:
                return self.multiply(pc, w), False
            return self.extra_ls(pc, w, ctx)
        opc = (w >> 21) & 15
        S = (w >> 20) & 1
        if 8 <= opc <= 11 and not S:                     # misc space
            return self.misc(pc, w, ctx)
        rn, rd = (w >> 16) & 15, (w >> 12) & 15
        logical = opc in (0, 1, 8, 9, 12, 13, 14, 15)
        want_carry = S and logical
        if I:
            imm = ror(w & 0xFF, ((w >> 8) & 15) * 2)
            op2 = '0x%xu' % imm
            carry = ('%du' % (imm >> 31)) if ((w >> 8) & 15) else 'c->cf'
        else:
            op2, carry = self.shifter_reg(w, pc, want_carry)
        a = self.reg(rn, pc)
        out = []
        if want_carry and 'sh_' in op2:
            out.append('u32 op2 = %s; u32 sco = c->sc;' % op2)
            op2, carry = 'op2', 'sco'
        elif want_carry:
            out.append('u32 op2 = %s; u32 sco = %s;' % (op2, carry))
            op2, carry = 'op2', 'sco'
        else:
            out.append('u32 op2 = %s;' % op2)
            op2 = 'op2'
        names = ['AND', 'EOR', 'SUB', 'RSB', 'ADD', 'ADC', 'SBC', 'RSC', 'TST', 'TEQ', 'CMP', 'CMN', 'ORR', 'MOV', 'BIC', 'MVN']
        res = {
            0: '%s & %s' % (a, op2), 1: '%s ^ %s' % (a, op2), 2: '%s - %s' % (a, op2), 3: '%s - %s' % (op2, a),
            4: '%s + %s' % (a, op2), 5: '%s + %s + c->cf' % (a, op2), 6: '%s - %s - !c->cf' % (a, op2),
            7: '%s - %s - !c->cf' % (op2, a), 8: '%s & %s' % (a, op2), 9: '%s ^ %s' % (a, op2),
            10: '%s - %s' % (a, op2), 11: '%s + %s' % (a, op2), 12: '%s | %s' % (a, op2), 13: op2,
            14: '%s & ~%s' % (a, op2), 15: '~%s' % op2,
        }[opc]
        out.append('u32 res = %s;' % res)
        if S:
            out.append('c->nf = res >> 31; c->zf = res == 0;')
            if logical:
                out.append('c->cf = %s;' % carry)
            elif opc in (2, 10):        # SUB / CMP: a - b
                out.append('c->cf = %s >= op2; c->vf = ((%s ^ op2) & (%s ^ res)) >> 31;' % (a, a, a))
            elif opc == 3:              # RSB: b - a
                out.append('c->cf = op2 >= %s; c->vf = ((op2 ^ %s) & (op2 ^ res)) >> 31;' % (a, a))
            elif opc in (4, 11):        # ADD / CMN
                out.append('c->cf = res < %s; c->vf = ((%s ^ res) & (op2 ^ res)) >> 31;' % (a, a))
            elif opc == 5:              # ADC
                out.append('{ u64 t = (u64)%s + op2 + c->cf; c->cf = (u32)(t >> 32); } c->vf = ((%s ^ res) & (op2 ^ res)) >> 31;' % (a, a))
            elif opc == 6:              # SBC
                out.append('{ u64 t = (u64)%s - op2 - !c->cf; c->cf = !(u32)(t >> 32); } c->vf = ((%s ^ op2) & (%s ^ res)) >> 31;' % (a, a, a))
            elif opc == 7:              # RSC
                out.append('{ u64 t = (u64)op2 - %s - !c->cf; c->cf = !(u32)(t >> 32); } c->vf = ((op2 ^ %s) & (op2 ^ res)) >> 31;' % (a, a))
        if 8 <= opc <= 11:
            return '{ %s }' % ' '.join(out), False
        if rd == 15:
            if S:
                raise Unsupported('movs pc (exception return)')
            # writing pc: a return (mov pc, lr) or a jump / call through a register
            if opc == 13 and not I and (w & 0xFF0) == 0 and (w & 15) == 14:
                return '{ %s return; }' % ' '.join(out[:-1]) if False else 'return;', True
            out.append('c->r[15] = res;')
            return '{ %s %s }' % (' '.join(out), ctx['pc_write'](pc)), True
        out.append('c->r[%d] = res;' % rd)
        return '{ %s }' % ' '.join(out), False

    def misc(self, pc, w, ctx):
        if (w & 0x0FFFFFF0) == 0x012FFF10:              # BX
            rm = w & 15
            if rm == 14:
                return 'return;', True
            return '%s' % ctx['jump_reg'](pc, 'c->r[%d]' % rm), True
        if (w & 0x0FFFFFF0) == 0x012FFF30:              # BLX reg
            rm = w & 15
            return '{ u32 t = c->r[%d]; c->r[14] = 0x%xu; call_addr(c, t); }' % (rm, pc + 4), False
        if (w & 0x0FFF0FF0) == 0x016F0F10:              # CLZ
            return 'c->r[%d] = c->r[%d] ? (u32)__builtin_clz(c->r[%d]) : 32;' % ((w >> 12) & 15, w & 15, w & 15), False
        if (w & 0x0FBF0FFF) == 0x010F0000:              # MRS
            return 'c->r[%d] = cpsr_get(c);' % ((w >> 12) & 15), False
        if (w & 0x0FB0FFF0) == 0x0120F000 and (w & 0x00080000):   # MSR cpsr_f, rm
            return 'cpsr_set_flags(c, c->r[%d]);' % (w & 15), False
        if (w & 0x0FF000B0) == 0x01200080:              # SMLAW<y>  (smlawb / smlawt)
            rd, ra, rs, rm = (w >> 16) & 15, (w >> 12) & 15, (w >> 8) & 15, w & 15
            half = '(s32)(s16)(c->r[%d] >> 16)' % rs if w & 0x40 else '(s32)(s16)c->r[%d]' % rs
            return 'c->r[%d] = (u32)((s32)(((s64)(s32)c->r[%d] * %s) >> 16) + (s32)c->r[%d]);' % (rd, rm, half, ra), False
        raise Unsupported('misc %08x' % w)

    def multiply(self, pc, w):
        op = (w >> 21) & 15
        S = (w >> 20) & 1
        rd, rn, rs, rm = (w >> 16) & 15, (w >> 12) & 15, (w >> 8) & 15, w & 15
        if op in (0, 1):                                 # MUL / MLA
            e = 'c->r[%d] * c->r[%d]' % (rm, rs) + (' + c->r[%d]' % rn if op == 1 else '')
            s = 'c->r[%d] = %s;' % (rd, e)
            if S:
                s += ' c->nf = c->r[%d] >> 31; c->zf = c->r[%d] == 0;' % (rd, rd)
            return s
        if op == 3:                                      # MLS (v6T2) - not in v6
            raise Unsupported('mls')
        if op in (4, 5, 6, 7):                           # UMULL UMLAL SMULL SMLAL  (rd = RdHi, rn = RdLo)
            sign = op in (6, 7)
            prod = '(u64)((s64)(s32)c->r[%d] * (s64)(s32)c->r[%d])' % (rm, rs) if sign else '((u64)c->r[%d] * c->r[%d])' % (rm, rs)
            if op in (5, 7):
                prod += ' + (((u64)c->r[%d] << 32) | c->r[%d])' % (rd, rn)
            s = '{ u64 t = %s; c->r[%d] = (u32)t; c->r[%d] = (u32)(t >> 32);' % (prod, rn, rd)
            if S:
                s += ' c->nf = (u32)(t >> 63); c->zf = t == 0;'
            return s + ' }'
        raise Unsupported('mul op %d' % op)

    def media(self, pc, w):
        # sign / zero extend:  cond 0110 1xxx 1111 Rd rot 0111 Rm
        if (w & 0x0F8F03F0) == 0x068F0070 and ((w >> 16) & 15) == 15:
            kind = (w >> 20) & 7
            rd, rm, rot = (w >> 12) & 15, w & 15, ((w >> 10) & 3) * 8
            v = 'c->r[%d]' % rm if not rot else '((c->r[%d] >> %d) | (c->r[%d] << %d))' % (rm, rot, rm, 32 - rot)
            e = {2: '(u32)(s32)(s8)%s', 3: '(u32)(s32)(s16)%s', 6: '(u32)(u8)%s', 7: '(u32)(u16)%s'}.get(kind)
            if e:
                return 'c->r[%d] = %s;' % (rd, e % v)
        raise Unsupported('media %08x' % w)

    # -- loads and stores
    def addr_mode(self, pc, w, offset_expr):
        """(address expression, writeback statement) for P U W addressing"""
        P, U, W = (w >> 24) & 1, (w >> 23) & 1, (w >> 21) & 1
        rn = (w >> 16) & 15
        base = self.reg(rn, pc)
        sign = '+' if U else '-'
        if P:
            addr = '(%s %s %s)' % (base, sign, offset_expr)
            wb = 'c->r[%d] = a;' % rn if W else ''
        else:
            addr = base
            wb = 'c->r[%d] = %s %s %s;' % (rn, base, sign, offset_expr)
        return addr, wb

    def ldr_str(self, pc, w, ctx):
        I, B, L = (w >> 25) & 1, (w >> 22) & 1, (w >> 20) & 1
        P, U, W = (w >> 24) & 1, (w >> 23) & 1, (w >> 21) & 1
        rn, rd = (w >> 16) & 15, (w >> 12) & 15
        if I:
            off, _ = self.shifter_reg(w & ~0x10, pc, False)
        else:
            off = '0x%xu' % (w & 0xFFF)
        # literal from the program's own read-only text: a constant
        if rn == 15 and not I and P and not W and L and not B:
            a = (pc + 8 + ((w & 0xFFF) if U else -(w & 0xFFF))) & 0xFFFFFFFF
            if self.is_ro(a):
                val = self.word(a)
                if rd == 15:
                    return '%s' % ctx['jump_const'](pc, val), True
                return 'c->r[%d] = 0x%xu;' % (rd, val), False
        addr, wb = self.addr_mode(pc, w, off)
        if L:
            ld = 'MR8(a)' if B else 'MR32(a)'
            if rd == 15:
                if P and not I and rn == 13:
                    pass
                s = '{ u32 a = %s; u32 v = %s; %s c->r[15] = v; %s }' % (addr, ld, wb, ctx['pc_load'](pc, w))
                return s, True
            if wb and rd == rn:
                return '{ u32 a = %s; u32 v = %s; %s c->r[%d] = v; }' % (addr, ld, wb, rd), False
            return '{ u32 a = %s; %s c->r[%d] = %s; }' % (addr, wb, rd, ld), False
        val = self.reg(rd, pc) if rd != 15 else '0x%xu' % (pc + 12)
        st = 'MW8(a, %s);' % val if B else 'MW32(a, %s);' % val
        return '{ u32 a = %s; %s %s }' % (addr, st, wb), False

    def extra_ls(self, pc, w, ctx):
        P, U, I, W, L = (w >> 24) & 1, (w >> 23) & 1, (w >> 22) & 1, (w >> 21) & 1, (w >> 20) & 1
        rn, rd = (w >> 16) & 15, (w >> 12) & 15
        sh = (w >> 5) & 3
        if sh == 0:
            raise Unsupported('swp %08x' % w)
        off = '0x%xu' % (((w >> 4) & 0xF0) | (w & 15)) if I else 'c->r[%d]' % (w & 15)
        if rn == 15 and I and P and not W and L and sh in (1, 2, 3):
            pass   # (pc-relative halfword loads are read at run time like any other)
        addr, wb = self.addr_mode(pc, w, off)
        if L:
            ld = {1: 'MR16(a)', 2: '(u32)(s32)(s8)MR8(a)', 3: '(u32)(s32)(s16)MR16(a)'}[sh]
            if wb and rd == rn:
                return '{ u32 a = %s; u32 v = %s; %s c->r[%d] = v; }' % (addr, ld, wb, rd), False
            return '{ u32 a = %s; %s c->r[%d] = %s; }' % (addr, wb, rd, ld), False
        if sh == 1:
            return '{ u32 a = %s; MW16(a, c->r[%d]); %s }' % (addr, rd, wb), False
        if sh == 2:                                      # LDRD
            if rd & 1:
                raise Unsupported('ldrd odd')
            return '{ u32 a = %s; %s u32 v0 = MR32(a), v1 = MR32(a + 4); c->r[%d] = v0; c->r[%d] = v1; }' % (addr, wb, rd, rd + 1), False
        if rd & 1:                                       # STRD
            raise Unsupported('strd odd')
        return '{ u32 a = %s; MW32(a, c->r[%d]); MW32(a + 4, c->r[%d]); %s }' % (addr, rd, rd + 1, wb), False

    def ldm_stm(self, pc, w, ctx):
        P, U, S, W, L = (w >> 24) & 1, (w >> 23) & 1, (w >> 22) & 1, (w >> 21) & 1, (w >> 20) & 1
        rn = (w >> 16) & 15
        regs = [i for i in range(16) if w & (1 << i)]
        if S:
            raise Unsupported('ldm/stm ^')
        n = len(regs)
        if U:
            start = '4' if P else '0'
        else:
            start = '-%d' % (4 * n) if P else '-%d' % (4 * n - 4)
        new = ('c->r[%d] + %d' if U else 'c->r[%d] - %d') % (rn, 4 * n)
        out = ['u32 a = c->r[%d] + (%s);' % (rn, start)]
        if L:
            for i, r in enumerate(regs):
                if r == rn:
                    out.append('u32 vb = MR32(a + %d);' % (4 * i))
                elif r == 15:
                    out.append('u32 vpc = MR32(a + %d);' % (4 * i))
                else:
                    out.append('c->r[%d] = MR32(a + %d);' % (r, 4 * i))
            if W and rn not in regs:
                out.append('c->r[%d] = %s;' % (rn, new.replace('c->r[%d]' % rn, '(a - (%s))' % start)))
            if rn in regs:
                out.append('c->r[%d] = vb;' % rn)
            if 15 in regs:
                out.append('c->r[15] = vpc;')
                if rn == 13:
                    out.append('return;')           # pop {..., pc}: the function returns
                else:
                    out.append(ctx['pc_load'](pc, w))
                return '{ %s }' % ' '.join(out), True
            return '{ %s }' % ' '.join(out), False
        for i, r in enumerate(regs):
            v = '0x%xu' % (pc + 12) if r == 15 else 'c->r[%d]' % r
            out.append('MW32(a + %d, %s);' % (4 * i, v))
        if W:
            out.append('c->r[%d] = %s;' % (rn, new.replace('c->r[%d]' % rn, '(a - (%s))' % start)))
        return '{ %s }' % ' '.join(out), False

    # -- VFP (cp10 = single, cp11 = double)
    def vfp(self, pc, w, ctx):
        cp = (w >> 8) & 15
        if cp not in (10, 11):
            raise Unsupported('coprocessor %d (%08x)' % (cp, w))
        dbl = cp == 11
        op = (w >> 24) & 15
        Sd = ((w >> 12) & 15) << 1 | ((w >> 22) & 1)
        Sn = ((w >> 16) & 15) << 1 | ((w >> 7) & 1)
        Sm = (w & 15) << 1 | ((w >> 5) & 1)
        Dd, Dn, Dm = (w >> 12) & 15, (w >> 16) & 15, w & 15
        rd = (w >> 12) & 15
        if (w >> 21) & 0x7F == 0x62:                     # 1100 010x : two-register transfers
            L = (w >> 20) & 1
            rn = (w >> 16) & 15
            if dbl:                                      # vmov d, rd, rn  /  vmov rd, rn, d
                if L:
                    return 'c->r[%d] = c->v.u[%d]; c->r[%d] = c->v.u[%d];' % (rd, 2 * Dm, rn, 2 * Dm + 1)
                return 'c->v.u[%d] = c->r[%d]; c->v.u[%d] = c->r[%d];' % (2 * Dm, rd, 2 * Dm + 1, rn)
            if L:                                        # vmov rd, rn, s, s+1
                return 'c->r[%d] = c->v.u[%d]; c->r[%d] = c->v.u[%d];' % (rd, Sm, rn, Sm + 1)
            return 'c->v.u[%d] = c->r[%d]; c->v.u[%d] = c->r[%d];' % (Sm, rd, Sm + 1, rn)
        if op in (12, 13):                               # loads / stores (and multiples)
            P, U, D, W, L = (w >> 24) & 1, (w >> 23) & 1, (w >> 22) & 1, (w >> 21) & 1, (w >> 20) & 1
            rn = (w >> 16) & 15
            imm = (w & 0xFF) * 4
            base = self.reg(rn, pc)
            if P and not W:                              # vldr / vstr
                a = '(%s %s 0x%x)' % (base, '+' if U else '-', imm)
                if rn == 15:
                    lit = (pc + 8 + (imm if U else -imm)) & 0xFFFFFFFF
                    if self.is_ro(lit) and L:
                        if dbl:
                            return 'c->v.u[%d] = 0x%xu; c->v.u[%d] = 0x%xu;' % (2 * Dd, self.word(lit), 2 * Dd + 1, self.word(lit + 4))
                        return 'c->v.u[%d] = 0x%xu;' % (Sd, self.word(lit))
                if dbl:
                    if L:
                        return '{ u32 a = %s; c->v.u[%d] = MR32(a); c->v.u[%d] = MR32(a + 4); }' % (a, 2 * Dd, 2 * Dd + 1)
                    return '{ u32 a = %s; MW32(a, c->v.u[%d]); MW32(a + 4, c->v.u[%d]); }' % (a, 2 * Dd, 2 * Dd + 1)
                if L:
                    return 'c->v.u[%d] = MR32(%s);' % (Sd, a)
                return 'MW32(%s, c->v.u[%d]);' % (a, Sd)
            # multiple: IA (P=0 U=1), DB (P=1 U=0 W=1).  Doubles: imm8 = 2n (or 2n+1 for the "X" form)
            words = w & 0xFF
            if dbl:
                first, count = 2 * Dd, (words // 2) * 2
            else:
                first, count = Sd, words
            if P == U:
                raise Unsupported('vldm mode %08x' % w)
            out = ['u32 a = %s;' % ('%s - 0x%x' % (base, words * 4) if P else base)]
            for i in range(count):
                if L:
                    out.append('c->v.u[%d] = MR32(a + %d);' % (first + i, 4 * i))
                else:
                    out.append('MW32(a + %d, c->v.u[%d]);' % (4 * i, first + i))
            if W:
                out.append('c->r[%d] = %s;' % (rn, '%s - 0x%x' % (base, words * 4) if P else '%s + 0x%x' % (base, words * 4)))
            return '{ %s }' % ' '.join(out)
        if op == 14 and (w & 0x10):                      # single register transfers
            opc1 = (w >> 21) & 7
            L = (w >> 20) & 1
            if opc1 == 7:                                # vmrs / vmsr
                reg = (w >> 16) & 15
                if L:
                    if reg == 1 and rd == 15:           # vmrs APSR_nzcv, fpscr
                        return 'c->nf = c->fn; c->zf = c->fz; c->cf = c->fc; c->vf = c->fv;'
                    if reg == 1:
                        return 'c->r[%d] = fpscr_get(c);' % rd
                    return 'c->r[%d] = 0;' % rd          # fpsid / fpexc: not used for anything
                if reg == 1:
                    return 'fpscr_set(c, c->r[%d]);' % rd
                return ';'
            if dbl:                                      # vmov d[lo/hi] <-> r
                idx = 2 * Dn + (opc1 & 1)
                return ('c->r[%d] = c->v.u[%d];' if L else 'c->v.u[%d] = c->r[%d];') % ((rd, idx) if L else (idx, rd))
            if opc1 == 0:
                return ('c->r[%d] = c->v.u[%d];' % (rd, Sn)) if L else ('c->v.u[%d] = c->r[%d];' % (Sn, rd))
            raise Unsupported('vfp xfer %08x' % w)
        if op != 14:
            raise Unsupported('vfp %08x' % w)
        # data processing
        pqrs = ((w >> 23) & 1) << 3 | ((w >> 20) & 3) << 1 | ((w >> 6) & 1)
        if dbl:
            fd, fn, fm = 'c->v.d[%d]' % Dd, 'c->v.d[%d]' % Dn, 'c->v.d[%d]' % Dm
        else:
            fd, fn, fm = 'c->v.f[%d]' % Sd, 'c->v.f[%d]' % Sn, 'c->v.f[%d]' % Sm
        if pqrs != 15:
            e = {
                0: '%s = %s + %s * %s;' % (fd, fd, fn, fm),            # vmla
                1: '%s = %s - %s * %s;' % (fd, fd, fn, fm),            # vmls
                2: '%s = -%s + %s * %s;' % (fd, fd, fn, fm),           # vnmls
                3: '%s = -%s - %s * %s;' % (fd, fd, fn, fm),           # vnmla
                4: '%s = %s * %s;' % (fd, fn, fm),                     # vmul
                5: '%s = -(%s * %s);' % (fd, fn, fm),                  # vnmul
                6: '%s = %s + %s;' % (fd, fn, fm),                     # vadd
                7: '%s = %s - %s;' % (fd, fn, fm),                     # vsub
                8: '%s = %s / %s;' % (fd, fn, fm),                     # vdiv
            }.get(pqrs)
            if not e:
                raise Unsupported('vfp dp %d %08x' % (pqrs, w))
            return e
        ext = ((w >> 16) & 15) << 1 | ((w >> 7) & 1)
        sm_i = 'c->v.u[%d]' % Sm                                       # int sources are in a single register
        sd_i = 'c->v.u[%d]' % Sd
        if ext == 0:
            return '%s = %s;' % (fd, fm)
        if ext == 1:
            return '%s = %s(%s);' % (fd, 'fabs' if dbl else 'fabsf', fm)
        if ext == 2:
            return '%s = -%s;' % (fd, fm)
        if ext == 3:
            return '%s = %s(%s);' % (fd, 'sqrt' if dbl else 'sqrtf', fm)
        if ext in (8, 9):
            return 'vfp_cmp(c, %s, %s);' % (fd, fm)
        if ext in (10, 11):
            return 'vfp_cmp(c, %s, 0.0);' % fd
        if ext == 15:
            if dbl:                                                    # vcvt.f32.f64  Sd = Dm
                return 'c->v.f[%d] = (float)c->v.d[%d];' % (Sd, Dm)
            return 'c->v.d[%d] = (double)c->v.f[%d];' % (Dd, Sm)       # vcvt.f64.f32  Dd = Sm
        if ext == 16:
            return '%s = (%s)(u32)%s;' % (fd, 'double' if dbl else 'float', sm_i)
        if ext == 17:
            return '%s = (%s)(s32)%s;' % (fd, 'double' if dbl else 'float', sm_i)
        if ext in (24, 25, 26, 27):
            src = 'c->v.d[%d]' % Dm if dbl else 'c->v.f[%d]' % Sm
            fn = {24: 'cvt_u32_round', 25: 'cvt_u32_trunc', 26: 'cvt_s32_round', 27: 'cvt_s32_trunc'}[ext]
            return '%s = %s(%s);' % (sd_i, fn, src)
        raise Unsupported('vfp ext %d %08x' % (ext, w))

    # ---------------------------------------------------------------- a whole function
    def function(self, start):
        """C source of the function at start, and the set of addresses it covered"""
        seen, order, targets, work = set(), [], set(), [start]
        switch_tables = {}
        info = {}

        def next_func_after(a):
            return a in self.fstart and a != start

        while work:
            a = work.pop()
            while a not in seen:
                if not (self.text_lo <= a < self.text_hi):
                    raise Unsupported('runs outside the text at %#x' % a)
                if next_func_after(a):              # fell into the next function: a tail call to it
                    info.setdefault('fallthrough', set()).add(a)
                    break
                seen.add(a)
                order.append(a)
                w = self.word(a)
                cond = w >> 28
                op = (w >> 25) & 7
                ends = False
                # mov lr, pc ; <instruction writing pc>  =  a call through a pointer: continues at a+8
                if (w & 0x0FFFFFFF) == 0x01A0E00F and self.writes_pc_end(self.word(a + 4)):
                    seen.add(a + 4)
                    order.append(a + 4)
                    a += 8
                    continue
                # branch
                if op == 5 and cond != 15:
                    off = w & 0xFFFFFF
                    if off & 0x800000:
                        off -= 0x1000000
                    t = (a + 8 + off * 4) & 0xFFFFFFFF
                    if not (w & 0x01000000):
                        if t not in self.fstart and self.text_lo <= t < self.text_hi:
                            targets.add(t)
                            work.append(t)
                        if cond == 14:
                            ends = True
                # switch:  ldrls pc, [pc, rN, lsl #2]  -> table at a+8
                elif (w & 0x0FFFFFF0) == 0x079FF100:
                    rn = w & 15
                    n = self.switch_count(a, rn)
                    entries = [self.word(a + 8 + 4 * i) for i in range(n)]
                    switch_tables[a] = (rn, entries)
                    for t in entries:
                        targets.add(t)
                        work.append(t)
                    for i in range(n):
                        seen.add(a + 8 + 4 * i)
                    if cond == 14:
                        ends = True
                    else:
                        targets.add(a + 4)
                elif self.writes_pc_end(w):
                    if cond == 14:
                        ends = True
                if ends:
                    break
                a += 4
        self._switch = switch_tables
        return self.emit(start, sorted(order), targets, switch_tables, info.get('fallthrough', set()))

    def switch_count(self, a, rn):
        for back in range(1, 6):
            p = a - 4 * back
            w = self.word(p)
            if (w & 0x0FF00000) == 0x03500000 and ((w >> 16) & 15) == rn:   # cmp rn, #imm
                return ror(w & 0xFF, ((w >> 8) & 15) * 2) + 1
        raise Unsupported('switch without a bound at %#x' % a)

    def writes_pc_end(self, w):
        """an instruction after which control never falls through (when unconditional)"""
        op = (w >> 25) & 7
        if (w & 0x0FFFFFF0) == 0x012FFF10:                       # bx
            return True
        if op == 4 and (w >> 20) & 1 and w & 0x8000:              # ldm with pc
            return True
        if op in (2, 3) and (w >> 20) & 1 and ((w >> 12) & 15) == 15 and not (op == 3 and w & 0x10):
            return True
        if op in (0, 1) and ((w >> 12) & 15) == 15 and not ((w >> 21) & 15 in (8, 9, 10, 11)):
            if not (op == 0 and (w & 0x90) == 0x90):
                return True
        return False

    def emit(self, start, order, targets, switch_tables, fallthrough):
        lines = []
        name = self.fname.get(start, '')
        lines.append('/* %s */' % name.replace('*/', '* /'))
        lines.append('void F_%06x(Cpu *c) {' % start)
        seen = set(order)
        prev_movlr = None

        def body_ok(t):
            return {t} if (t in seen and t != start) or (t == start and t in targets) else set()

        def jump_reg(pc, expr):
            return '{ u32 t = %s; jump_addr(c, t); return; }' % expr

        def jump_const(pc, val):
            return '{ %s return; }' % self.callee(val)

        def pc_write(pc):
            return 'jump_addr(c, c->r[15]); return;'

        def pc_load(pc, w):
            return 'jump_addr(c, c->r[15]); return;'

        ctx = {'body_targets_ok': body_ok, 'jump_reg': jump_reg, 'jump_const': jump_const,
               'pc_write': pc_write, 'pc_load': pc_load}
        i = 0
        last = None
        while i < len(order):
            a = order[i]
            w = self.word(a)
            if last is not None and a != last + 4:
                # a gap: the code before ended (branch / return); nothing falls into here
                pass
            lines.append('L_%x:;' % a)      # (every instruction has a label: any jump lands somewhere)
            cond = w >> 28
            try:
                if a in switch_tables:
                    rn, entries = switch_tables[a]
                    cases = ' '.join('case %d: goto L_%x;' % (k, t) for k, t in enumerate(entries))
                    code = 'switch (c->r[%d]) { %s default: break; }' % (rn, cases)
                    ends = cond == 14
                    # skip the table words
                elif (w & 0x0FFFFFFF) == 0x01A0E00F and i + 1 < len(order) and order[i + 1] == a + 4 and self.writes_pc_end(self.word(a + 4)):
                    # mov lr, pc ; <write pc>  ==  call through a pointer, returning to a+8
                    w2 = self.word(a + 4)
                    tgt = self.pc_target_expr(a + 4, w2)
                    c2 = w2 >> 28
                    call = '{ c->r[14] = 0x%xu; u32 t = %s; call_addr(c, t); }' % (a + 8, tgt)
                    if cond != 14 or c2 != 14:
                        if cond != c2:
                            raise Unsupported('mov lr,pc / call with different conditions at %#x' % a)
                        call = 'if (%s) %s' % (COND_C[cond], call)
                    lines.append('  ' + call + '  /* call through pointer */')
                    if a + 4 in targets:
                        raise Unsupported('jump into the middle of a pointer call at %#x' % a)
                    i += 2
                    last = a + 4
                    # control continues at a+8
                    if i < len(order) and order[i] != a + 8:
                        lines.append('  goto L_%x;' % (a + 8))
                        targets.add(a + 8)
                    continue
                else:
                    code, ends = self.insn(a, w, ctx)
            except Unsupported as e:
                self.problems.append('%#x %s: %s' % (a, name, e))
                code, ends = 'unsupported(c, 0x%x, 0x%08x);' % (a, w), True
            if cond != 14 and cond != 15:
                code = 'if (%s) { %s }' % (COND_C[cond], code)
            lines.append('  ' + code)
            nxt = a + 4
            # where does the code go after this instruction?
            if i + 1 < len(order):
                follow = order[i + 1]
            else:
                follow = None
            uncond_end = ends and cond == 14
            if not uncond_end and follow != nxt:
                if nxt in fallthrough or (nxt in self.fstart and nxt != start):
                    lines.append('  %s return;' % self.callee(nxt))
                elif nxt in seen:
                    lines.append('  goto L_%x;' % nxt)
                    targets.add(nxt)
                elif a in switch_tables:
                    lines.append('  goto L_%x;' % nxt)
                else:
                    lines.append('  unsupported(c, 0x%x, 0); return;  /* runs off the end */' % nxt)
            last = a
            i += 1
        lines.append('}')
        return '\n'.join(lines)

    def pc_target_expr(self, pc, w):
        """C expression for the address an instruction writing pc jumps to (used for pointer calls)"""
        op = (w >> 25) & 7
        if (w & 0x0FFFFFF0) == 0x012FFF10:
            return 'c->r[%d]' % (w & 15)
        if op in (2, 3):
            I = (w >> 25) & 1
            P, U = (w >> 24) & 1, (w >> 23) & 1
            rn = (w >> 16) & 15
            if not P or (w >> 21) & 1 or (w >> 22) & 1:
                raise Unsupported('pointer call load form %08x' % w)
            if I:
                off, _ = self.shifter_reg(w & ~0x10, pc, False)
            else:
                off = '0x%xu' % (w & 0xFFF)
            return 'MR32(%s %s %s)' % (self.reg(rn, pc), '+' if U else '-', off)
        if op in (0, 1):
            opc = (w >> 21) & 15
            if opc == 13:
                if op == 1:
                    return '0x%xu' % ror(w & 0xFF, ((w >> 8) & 15) * 2)
                v, _ = self.shifter_reg(w, pc, False)
                return v
        raise Unsupported('pointer call form %08x' % w)


def main():
    exe, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    m = macho.MachO(open(exe, 'rb').read())
    t = Translator(m)
    funcs = []
    bodies = []
    for a, name in t.funcs:
        try:
            src = t.function(a)
        except Unsupported as e:
            t.problems.append('%#x %s: %s' % (a, name, e))
            src = '/* %s */\nvoid F_%06x(Cpu *c) { unsupported(c, 0x%x, 0); }' % (name.replace('*/', ''), a, a)
        funcs.append(a)
        bodies.append(src)
    # write in chunks
    per = 120
    for k in range(0, len(bodies), per):
        with open(os.path.join(out, 'code_%03d.c' % (k // per)), 'w') as f:
            f.write('#include "cpu.h"\n#include "funcs.h"\n#include "imports.h"\n\n')
            f.write('\n\n'.join(bodies[k:k + per]))
            f.write('\n')
    with open(os.path.join(out, 'funcs.h'), 'w') as f:
        f.write('/* generated by armrecomp.py */\n#pragma once\n#include "cpu.h"\n')
        for a in funcs:
            f.write('void F_%06x(Cpu *c);\n' % a)
    with open(os.path.join(out, 'imports.h'), 'w') as f:
        f.write('/* generated by armrecomp.py: the Apple / libc functions the program calls (written in rt/) */\n#pragma once\n#include "cpu.h"\n')
        for n in sorted(set(t.imports.values())):
            f.write('void I_%s(Cpu *c);\n' % sanitize(n))
    with open(os.path.join(out, 'table.c'), 'w') as f:
        f.write('/* generated by armrecomp.py */\n#include "cpu.h"\n#include "funcs.h"\n#include "imports.h"\n')
        f.write('const FuncEntry func_table[] = {\n')
        for a in funcs:
            f.write('  { 0x%x, F_%06x },\n' % (a, a))
        f.write('};\nconst int func_count = %d;\n' % len(funcs))
        f.write('const ImportEntry import_table[] = {\n')
        for a, n in sorted(t.imports.items()):
            kind = 'stub' if t.stub_lo <= a < t.stub_hi else 'ptr'
            f.write('  { 0x%x, "%s", %s, %d },\n' % (a, n, 'I_' + sanitize(n), kind == 'stub'))
        f.write('};\nconst int import_count = %d;\n' % len(t.imports))
        # the loader's link list (see rt/loader.c): segments to copy from the file, and slots to
        # point at imported symbols (pointer slots of imported functions / data, and the
        # relocations in the Objective-C data). Only addresses and Apple / libc names.
        segs = [(n, vm, vs, fo, fs) for (n, vm, vs, fo, fs) in m.segments if n in ('__TEXT', '__DATA')]
        f.write('const SegEntry seg_table[] = {\n')
        for (n, vm, vs, fo, fs) in segs:
            f.write('  { 0x%x, 0x%x, 0x%x, 0x%x },\n' % (vm, vs, fo, fs))
        f.write('};\nconst int seg_count = %d;\n' % len(segs))
        binds = [(a, n, 0) for a, n in sorted(t.imports.items()) if not (t.stub_lo <= a < t.stub_hi)]
        binds += [(a, n, 1) for a, n in m.ext_relocs()]
        f.write('const BindEntry bind_table[] = {\n')
        for a, n, rel in binds:
            f.write('  { 0x%x, "%s", %d },\n' % (a, n, rel))
        f.write('};\nconst int bind_count = %d;\n' % len(binds))
        import zlib
        f.write('const u32 exe_size = %d, exe_crc32 = 0x%08x;\n' % (len(m.d), zlib.crc32(m.d) & 0xFFFFFFFF))
        for nm_, sect in (('classlist', '__objc_classlist'), ('catlist', '__objc_catlist'), ('selrefs', '__objc_selrefs')):
            sc = m.section('__DATA', sect)
            f.write('const u32 objc_%s_addr = 0x%x, objc_%s_count = %d;\n' % (nm_, sc.addr if sc else 0, nm_, sc.size // 4 if sc else 0))
        # functions the runtime calls by name (rt/uikit.c, rt/loader.c)
        named = {n: a for a, n in t.funcs}
        for want, var in (('_main', 'main_addr'), ('_igl3D_RenderAllScenes', 'addr_igl3D_RenderAllScenes'),
                          ('_iglSprite_RenderAll', 'addr_iglSprite_RenderAll'), ('_iglDebugFont_RenderAllImpl', 'addr_iglDebugFont_RenderAllImpl'),
                          ('_s_RunOnGameThread', 'addr_s_RunOnGameThread'), ('_s_InputThreadExec', 'addr_s_InputThreadExec')):
            f.write('const u32 %s = 0x%x;\n' % (var, named[want]))
        mif = m.section('__DATA', '__mod_init_func')
        f.write('const u32 mod_init_addr = 0x%x, mod_init_count = %d;\n' % (mif.addr, mif.size // 4))
    with open(os.path.join(out, 'problems.txt'), 'w') as f:
        f.write('\n'.join(t.problems) + '\n')
    print('functions: %d   instructions not translated: %d (see problems.txt)' % (len(funcs), len(t.problems)))


if __name__ == '__main__':
    main()
