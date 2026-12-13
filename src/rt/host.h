/* host.h - the little C library the runtime itself uses (we build without a libc).
 * "host" = our own C code; "guest" = the DDR S program and its memory (cpu.h). */
#pragma once
#include "cpu.h"
#include <stddef.h>
#include <stdarg.h>

#define WASM_IMPORT(name) __attribute__((import_module("env"), import_name(#name)))
#define WASM_EXPORT(name) __attribute__((export_name(#name)))

/* from JavaScript (web/ddrs.js) */
WASM_IMPORT(js_log) void js_log(const char *s, int len);
WASM_IMPORT(js_abort) void js_abort(const char *s, int len);
WASM_IMPORT(js_now) double js_now(void);                 /* ms since page load (performance.now) */
WASM_IMPORT(js_wall) double js_wall(void);               /* ms since 1970 (Date.now) */
WASM_IMPORT(js_math) double js_math(int fn, double a, double b);   /* 0 sin 1 cos 2 tan 3 pow 4 fmod 5 atan2 6 exp 7 log 8 asin 9 acos 10 atan 11 floor 12 ceil */

void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int v, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);

void *hmalloc(size_t n);          /* host memory: never freed (small, long-lived tables) */
void *hcalloc(size_t n);

int hfmt(char *out, int max, const char *fmt, va_list ap);   /* printf-style formatting for our logs */
void logf_(const char *fmt, ...);
#define LOG(...) logf_(__VA_ARGS__)
_Noreturn void fatal(const char *fmt, ...);

/* guest memory helpers */
u32 gmalloc(u32 n);              /* rt/mem.c: the program's malloc */
void gfree(u32 a);
u32 grealloc(u32 a, u32 n);
u32 gstrdup(const char *s);
static inline char *gptr(u32 a) { return (char *)(guest + a); }
static inline u32 gaddr(const void *p) { return (u32)((const u8 *)p - guest); }
u32 gstrlen(u32 a);

/* the stack arguments of a call: argument n (0-based, counting r0-r3 first) */
static inline u32 arg(Cpu *c, int n) { return n < 4 ? c->r[n] : MR32(c->r[13] + 4u * (u32)(n - 4)); }
