/* cpu.h - the ARM processor state the translated code works on, and its memory.
 *
 * The program's memory ("guest" memory: its code, data, heap and stack, at the addresses the
 * program expects) is one block inside WebAssembly memory starting at GUEST_BASE. Guest
 * address a is host address GUEST_BASE + a. Both are little-endian, as on the iPhone.
 */
#pragma once
#include <stdint.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

#define GUEST_SIZE (192u << 20)             /* 192 MB of guest address space (the iPhone 3G had 128 MB of RAM) */
extern u8 *const guest;                      /* = GUEST_BASE (rt/mem.c) */

typedef struct Cpu {
    u32 r[16];                               /* r0-r12, sp (13), lr (14), pc (15: only for jumps) */
    u32 nf, zf, cf, vf;                      /* flags N Z C V (0 / 1) */
    u32 sc;                                  /* carry out of the last register-shifted operand (sh_* helpers) */
    union { u32 u[32]; float f[32]; double d[16]; } v;   /* VFP: s0-s31, d0-d15 = (s0,s1), (s2,s3) ... */
    u32 fn, fz, fc, fv;                      /* VFP compare flags (FPSCR NZCV), copied by vmrs APSR_nzcv */
    u32 fpscr;                               /* the rest of FPSCR (rounding mode bits: kept, not used) */
} Cpu;

#define MR8(a)  (*(volatile u8  *)(guest + (u32)(a)))
#define MR16(a) (*(u16 *)(guest + (u32)(a)))
#define MR32(a) (*(u32 *)(guest + (u32)(a)))
#define MW8(a, v)  (*(u8  *)(guest + (u32)(a)) = (u8)(v))
#define MW16(a, v) (*(u16 *)(guest + (u32)(a)) = (u16)(v))
#define MW32(a, v) (*(u32 *)(guest + (u32)(a)) = (u32)(v))

typedef void (*GuestFn)(Cpu *c);
typedef struct { u32 addr; GuestFn fn; } FuncEntry;
typedef struct { u32 addr; const char *name; GuestFn fn; int is_stub; } ImportEntry;
typedef struct { u32 vmaddr, vmsize, fileoff, filesize; } SegEntry;
typedef struct { u32 addr; const char *name; int add; } BindEntry;   /* add: a relocation (the slot holds an addend) */
/* The program's tables (its functions, imports, segments and links). They are made from the player's
   own program file when the page starts (web/translate.js) and handed over with link_set() (rt/link.c):
   nothing of the program is built into this runtime. */
extern FuncEntry *func_table; extern int func_count;
extern SegEntry *seg_table; extern int seg_count;
extern BindEntry *bind_table; extern int bind_count;
extern u32 exe_size, exe_crc32, mod_init_addr, mod_init_count;
extern ImportEntry *import_table; extern int import_count;
extern u32 main_addr, addr_igl3D_RenderAllScenes, addr_iglSprite_RenderAll, addr_iglDebugFont_RenderAllImpl, addr_s_RunOnGameThread, addr_s_InputThreadExec;
extern u32 objc_classlist_addr, objc_classlist_count, objc_catlist_addr, objc_catlist_count, objc_selrefs_addr, objc_selrefs_count;

/* rt/cpu.c */
void call_addr(Cpu *c, u32 target);          /* call through a pointer (C++ virtual, callback, IMP ...) */
void jump_addr(Cpu *c, u32 target);          /* jump (tail call) through a pointer */
void unsupported(Cpu *c, u32 pc, u32 insn);  /* an instruction / path the translator could not do */
void svc(Cpu *c, u32 n);
u32 sh_lsl(Cpu *c, u32 v, u32 n, int carry);
u32 sh_lsr(Cpu *c, u32 v, u32 n, int carry);
u32 sh_asr(Cpu *c, u32 v, u32 n, int carry);
u32 sh_ror(Cpu *c, u32 v, u32 n, int carry);
u32 cpsr_get(Cpu *c);
void cpsr_set_flags(Cpu *c, u32 v);
u32 fpscr_get(Cpu *c);
void fpscr_set(Cpu *c, u32 v);
void vfp_cmp(Cpu *c, double a, double b);
u32 cvt_s32_trunc(double x);
u32 cvt_s32_round(double x);
u32 cvt_u32_trunc(double x);
u32 cvt_u32_round(double x);

static inline float fabsf_(float x) { return __builtin_fabsf(x); }
#define fabsf(x) __builtin_fabsf(x)
#define fabs(x)  __builtin_fabs(x)
#define sqrtf(x) __builtin_sqrtf(x)
#define sqrt(x)  __builtin_sqrt(x)
