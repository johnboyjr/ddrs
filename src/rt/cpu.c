/* cpu.c - what the translated code calls for things that aren't plain C: calls through
 * pointers, shifts by a register, VFP compares and conversions, flags. */
#include "host.h"

#define IMPORT_ADDR_LO 0x00180000u          /* see mem.c: import i is at IMPORT_ADDR_LO + 4*i */
#define NATIVE_ADDR_LO 0x001c0000u          /* objc.c: native method k is at NATIVE_ADDR_LO + 4*k */
void objc_native_call(Cpu *c, u32 k);        /* objc.c */

u32 import_addr(int i) { return IMPORT_ADDR_LO + 4u * (u32)i; }

static GuestFn find_func(u32 a) {
    int lo = 0, hi = func_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (func_table[m].addr == a) return func_table[m].fn;
        if (func_table[m].addr < a) lo = m + 1; else hi = m - 1;
    }
    return 0;
}

u32 call_depth;
void call_addr(Cpu *c, u32 t) {
    t &= ~1u;                                 /* (a Thumb bit would be here - this program has none) */
    GuestFn f = find_func(t);
    if (f) { f(c); return; }
    if (t >= IMPORT_ADDR_LO && t < IMPORT_ADDR_LO + 4u * (u32)import_count) { import_table[(t - IMPORT_ADDR_LO) / 4].fn(c); return; }
    if (t == 0x001bff00u) { void al_buffer_data_static(Cpu *); al_buffer_data_static(c); return; }   /* audio.c (alcGetProcAddress) */
    if (t == 0x001bff04u) { void alc_mixer_rate(Cpu *); alc_mixer_rate(c); return; }
    if (t == 0x001bfff0u) fatal("a pure virtual C++ function was called (lr %x)", c->r[14]);
    if (t >= NATIVE_ADDR_LO && t < NATIVE_ADDR_LO + 0x40000u) { objc_native_call(c, (t - NATIVE_ADDR_LO) / 4); return; }
    /* an import stub address (a pointer taken to an imported function) */
    for (int i = 0; i < import_count; i++) if (import_table[i].addr == t) { import_table[i].fn(c); return; }
    fatal("call to %x, which is not a function (lr %x)", t, c->r[14]);
}
void jump_addr(Cpu *c, u32 t) { call_addr(c, t); }

void unsupported(Cpu *c, u32 pc, u32 insn) {
    fatal("reached code the translator could not do: %x (%08x), lr %x", pc, insn, c->r[14]);
}
void svc(Cpu *c, u32 n) { (void)c; fatal("svc %x (a system call made directly)", n); }

/* shifts by a register amount (0-255); with carry: sets c->sc like the ARM's shifter */
u32 sh_lsl(Cpu *c, u32 v, u32 n, int carry) {
    if (n == 0) { if (carry) c->sc = c->cf; return v; }
    if (n < 32) { if (carry) c->sc = (v >> (32 - n)) & 1; return v << n; }
    if (carry) c->sc = n == 32 ? (v & 1) : 0;
    return 0;
}
u32 sh_lsr(Cpu *c, u32 v, u32 n, int carry) {
    if (n == 0) { if (carry) c->sc = c->cf; return v; }
    if (n < 32) { if (carry) c->sc = (v >> (n - 1)) & 1; return v >> n; }
    if (carry) c->sc = n == 32 ? (v >> 31) : 0;
    return 0;
}
u32 sh_asr(Cpu *c, u32 v, u32 n, int carry) {
    if (n == 0) { if (carry) c->sc = c->cf; return v; }
    if (n < 32) { if (carry) c->sc = (v >> (n - 1)) & 1; return (u32)((s32)v >> n); }
    if (carry) c->sc = v >> 31;
    return (u32)((s32)v >> 31);
}
u32 sh_ror(Cpu *c, u32 v, u32 n, int carry) {
    if (n == 0) { if (carry) c->sc = c->cf; return v; }
    n &= 31;
    if (n == 0) { if (carry) c->sc = v >> 31; return v; }
    u32 r = (v >> n) | (v << (32 - n));
    if (carry) c->sc = r >> 31;
    return r;
}

u32 cpsr_get(Cpu *c) { return c->nf << 31 | c->zf << 30 | c->cf << 29 | c->vf << 28 | 0x10; }
void cpsr_set_flags(Cpu *c, u32 v) { c->nf = v >> 31; c->zf = (v >> 30) & 1; c->cf = (v >> 29) & 1; c->vf = (v >> 28) & 1; }
u32 fpscr_get(Cpu *c) { return c->fn << 31 | c->fz << 30 | c->fc << 29 | c->fv << 28 | (c->fpscr & 0x0FFFFFFF); }
void fpscr_set(Cpu *c, u32 v) { c->fn = v >> 31; c->fz = (v >> 30) & 1; c->fc = (v >> 29) & 1; c->fv = (v >> 28) & 1; c->fpscr = v & 0x0FFFFFFF; }

/* VFP compare -> FPSCR NZCV:  equal 0110, less 1000, greater 0010, unordered 0011 */
void vfp_cmp(Cpu *c, double a, double b) {
    if (a != a || b != b) { c->fn = 0; c->fz = 0; c->fc = 1; c->fv = 1; }
    else if (a == b) { c->fn = 0; c->fz = 1; c->fc = 1; c->fv = 0; }
    else if (a < b) { c->fn = 1; c->fz = 0; c->fc = 0; c->fv = 0; }
    else { c->fn = 0; c->fz = 0; c->fc = 1; c->fv = 0; }
}

/* float -> int, saturating like the VFP (NaN -> 0) */
u32 cvt_s32_trunc(double x) {
    if (x != x) return 0;
    if (x >= 2147483647.0) return 0x7FFFFFFF;
    if (x <= -2147483648.0) return 0x80000000u;
    return (u32)(s32)x;
}
static double rne(double x) {                /* round to nearest, ties to even (the FPSCR default) */
    double f = __builtin_floor(x), d = x - f;
    if (d > 0.5) return f + 1;
    if (d < 0.5) return f;
    return (f - 2.0 * __builtin_floor(f / 2.0)) == 0 ? f : f + 1;
}
u32 cvt_s32_round(double x) { return x != x ? 0 : cvt_s32_trunc(rne(x)); }
u32 cvt_u32_trunc(double x) {
    if (x != x || x <= 0) return 0;
    if (x >= 4294967295.0) return 0xFFFFFFFFu;
    return (u32)x;
}
u32 cvt_u32_round(double x) { return x != x ? 0 : cvt_u32_trunc(rne(x)); }

void missing_import(Cpu *c, const char *name, int *seen) {
    if (!*seen) { *seen = 1; LOG("[import] not written yet: %s (returns 0)", name); }
    c->r[0] = 0; c->r[1] = 0;
}
