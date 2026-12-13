/* libc.c - the C library functions the program imports, on guest memory.
 *
 * Calling convention (iPhone OS, ARMv6): arguments in r0-r3 then the stack; float and double
 * arguments and results in core registers (a double = two registers, low word first);
 * 64-bit values are NOT moved to an even register (Apple's rule), so they take the next two.
 * Files: the app's own files are under "/app" (read from the .ipa by the page); the game's
 * saves go under "/docs" and are kept by the page in the browser's storage.
 */
#include "objc.h"

const char *nsstr(u32 o);
u32 new_nsstring(const char *p);
u32 make_nsstring(const char *p);
u32 gstatic(u32 n);
int fmt_double(char *o, int max, int k, double x, char conv, int width, int prec, int left, int zero, int plus, int space);

static double d_of(u32 lo, u32 hi) { union { u64 u; double d; } x; x.u = lo | (u64)hi << 32; return x.d; }
static void ret_d(Cpu *c, double d) { union { u64 u; double d; } x; x.d = d; c->r[0] = (u32)x.u; c->r[1] = (u32)(x.u >> 32); }
static u64 u64_of(u32 lo, u32 hi) { return lo | (u64)hi << 32; }
int hfmt_s(char *o, int max, const char *f, ...) { va_list ap; va_start(ap, f); int n = hfmt(o, max, f, ap); va_end(ap); return n; }

/* ---------------------------------------------------------------- memory and strings */
void I__malloc(Cpu *c) { c->r[0] = gmalloc(c->r[0]); }
void I__calloc(Cpu *c) { u32 n = c->r[0] * c->r[1], a = gmalloc(n); memset(gptr(a), 0, n); c->r[0] = a; }
void I__free(Cpu *c) { gfree(c->r[0]); }
void I__memcpy(Cpu *c) { memmove(gptr(c->r[0]), gptr(c->r[1]), c->r[2]); }
void I__memmove(Cpu *c) { memmove(gptr(c->r[0]), gptr(c->r[1]), c->r[2]); }
void I__memset(Cpu *c) { memset(gptr(c->r[0]), (int)c->r[1], c->r[2]); }
void I__memcmp(Cpu *c) { c->r[0] = (u32)memcmp(gptr(c->r[0]), gptr(c->r[1]), c->r[2]); }
void I__strlen(Cpu *c) { c->r[0] = gstrlen(c->r[0]); }
void I__strcmp(Cpu *c) { c->r[0] = (u32)strcmp(gptr(c->r[0]), gptr(c->r[1])); }
void I__strcpy(Cpu *c) { strcpy(gptr(c->r[0]), gptr(c->r[1])); }
void I__strchr(Cpu *c) { u32 s = c->r[0]; u8 ch = (u8)c->r[1]; for (;; s++) { if (MR8(s) == ch) { c->r[0] = s; return; } if (!MR8(s)) { c->r[0] = 0; return; } } }
void I__strstr(Cpu *c) {
    u32 h = c->r[0]; const char *n = gptr(c->r[1]); u32 nl = (u32)strlen(n);
    for (; MR8(h); h++) if (!strncmp(gptr(h), n, nl)) { c->r[0] = h; return; }
    c->r[0] = nl ? 0 : h;
}
void I__wcslen(Cpu *c) { u32 s = c->r[0], n = 0; while (MR32(s + 4 * n)) n++; c->r[0] = n; }

/* ---------------------------------------------------------------- printf family */
/* format with the program's arguments, starting at argument number first */
u32 format_guest(const char *f, Cpu *c, int first, char *o, u32 max) {
    int k = 0, ai = first;
#define NEXT() arg(c, ai++)
#define PUT(ch) do { if ((u32)k < max - 1) o[k] = (ch); k++; } while (0)
    for (; *f; f++) {
        if (*f != '%') { PUT(*f); continue; }
        const char *start = f++;
        int left = 0, zero = 0, plus = 0, space = 0, width = 0, prec = -1, lng = 0;
        for (;; f++) { if (*f == '-') left = 1; else if (*f == '0') zero = 1; else if (*f == '+') plus = 1; else if (*f == ' ') space = 1; else if (*f == '#') ; else break; }
        if (*f == '*') { width = (int)NEXT(); f++; } else while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = (int)NEXT(); f++; } else while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0'); }
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'q' || *f == 'L') { if (*f == 'l' || *f == 'q') lng++; f++; }
        char spec[48]; int sn = 0; for (const char *p = start; p <= f && sn < 40; p++) if (*p != 'l' && *p != 'q' && *p != 'h' && *p != 'z') spec[sn++] = *p; spec[sn] = 0;
        char tmp[512]; int tn = 0;
        switch (*f) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            if (lng >= 2) { u32 lo = NEXT(), hi = NEXT(); spec[sn - 1] = 'l'; spec[sn] = 'l'; spec[sn + 1] = *f; spec[sn + 2] = 0; tn = hfmt_s(tmp, sizeof tmp, spec, u64_of(lo, hi)); }
            else tn = hfmt_s(tmp, sizeof tmp, spec, NEXT());
            break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': { u32 lo = NEXT(), hi = NEXT(); tn = fmt_double(tmp, sizeof tmp, 0, d_of(lo, hi), *f, width, prec, left, zero, plus, space); if (tn < (int)sizeof tmp) tmp[tn] = 0; break; }
        case 's': { u32 s = NEXT(); tn = hfmt_s(tmp, sizeof tmp, spec, s ? gptr(s) : "(null)"); break; }
        case 'S': { u32 s = NEXT(); while (s && MR16(s) && tn < 500) { tmp[tn++] = (char)MR16(s); s += 2; } tmp[tn] = 0; break; }
        case '@': { u32 obj = NEXT(); const char *s = obj ? nsstr(msg(obj, "description")) : "(null)"; spec[sn - 1] = 's'; tn = hfmt_s(tmp, sizeof tmp, spec, s ? s : ""); break; }
        case 'p': tn = hfmt_s(tmp, sizeof tmp, "0x%x", NEXT()); break;
        case '%': tmp[0] = '%'; tn = 1; break;
        default: tmp[0] = '%'; tmp[1] = *f; tn = 2; if (!*f) { tn = 1; f--; } break;
        }
        for (int i = 0; i < tn && i < (int)sizeof tmp; i++) PUT(tmp[i]);
    }
    if (max) o[(u32)k < max ? (u32)k : max - 1] = 0;
    return (u32)k;
#undef NEXT
#undef PUT
}

static char line[4096]; static int linen;
static void out_text(const char *s, u32 n) {         /* program output -> the log, line by line */
    for (u32 i = 0; i < n; i++) {
        if (s[i] == '\n' || linen == (int)sizeof line - 1) { line[linen] = 0; LOG("[game] %s", line); linen = 0; if (s[i] == '\n') continue; }
        line[linen++] = s[i];
    }
}
void I__printf(Cpu *c) { char b[4096]; u32 n = format_guest(gptr(c->r[0]), c, 1, b, sizeof b); out_text(b, n < sizeof b ? n : sizeof b - 1); c->r[0] = n; }
void I__puts(Cpu *c) { out_text(gptr(c->r[0]), gstrlen(c->r[0])); out_text("\n", 1); c->r[0] = 1; }
void I__putchar(Cpu *c) { char ch = (char)c->r[0]; out_text(&ch, 1); }
void I__fprintf(Cpu *c) { char b[4096]; u32 n = format_guest(gptr(c->r[1]), c, 2, b, sizeof b); out_text(b, n < sizeof b ? n : sizeof b - 1); c->r[0] = n; }
void I__sprintf(Cpu *c) { char b[8192]; u32 n = format_guest(gptr(c->r[1]), c, 2, b, sizeof b); memcpy(gptr(c->r[0]), b, (n < sizeof b ? n : sizeof b - 1) + 1); c->r[0] = n; }
void I__vsnprintf(Cpu *c) {                           /* (char *s, size_t n, fmt, va_list ap): va_list = pointer to the arguments */
    /* make a Cpu whose "stack" is the va_list so format_guest can read the arguments */
    Cpu v = *c; v.r[13] = c->r[3];
    char b[8192]; u32 n = format_guest(gptr(c->r[2]), &v, 4, b, sizeof b), max = c->r[1];
    if (max) { u32 k = n < max - 1 ? n : max - 1; memcpy(gptr(c->r[0]), b, k); MW8(c->r[0] + k, 0); }
    c->r[0] = n;
}
void I__NSLog(Cpu *c) { char b[4096]; const char *f = nsstr(c->r[0]); format_guest(f ? f : "", c, 1, b, sizeof b); LOG("[game] %s", b); }

/* ---------------------------------------------------------------- files */
WASM_IMPORT(js_file_size) int js_file_size(const char *path);                       /* -1: no such file */
WASM_IMPORT(js_file_read) int js_file_read(const char *path, u32 off, u32 n, void *dst);
WASM_IMPORT(js_file_write) void js_file_write(const char *path, u32 off, u32 n, const void *src, int truncate);

int vfs_exists(const char *path) { return js_file_size(path) >= 0; }
static void norm(const char *in, char *out) {         /* "/app/x/../y" style tidy-up; anything else as it is */
    int k = 0;
    for (const char *p = in; *p && k < 500; p++) { if (p[0] == '/' && p[1] == '/') continue; out[k++] = *p; }
    out[k] = 0;
}
int vfs_read_all(const char *path, u32 *bytes, u32 *len) {
    char p[512]; norm(path, p);
    int n = js_file_size(p); if (n < 0) return 0;
    u32 a = gmalloc((u32)n + 1);
    js_file_read(p, 0, (u32)n, gptr(a)); MW8(a + (u32)n, 0);
    *bytes = a; *len = (u32)n; return 1;
}

/* FILE: a guest block { magic, slot } so the program can hold a pointer to it */
#define MAXF 32
static struct { int used; char path[512]; u32 pos; int writing; u32 g; } files[MAXF];
#define FILE_MAGIC 0x46494C45u
void I__fopen(Cpu *c) {
    char p[512]; norm(gptr(c->r[0]), p); const char *mode = gptr(c->r[1]);
    int w = mode[0] == 'w' || mode[0] == 'a';
    if (!w && js_file_size(p) < 0) { c->r[0] = 0; return; }
    int k = -1; for (int i = 0; i < MAXF; i++) if (!files[i].used) { k = i; break; }
    if (k < 0) { c->r[0] = 0; return; }
    files[k].used = 1; strcpy(files[k].path, p); files[k].writing = w; files[k].pos = 0;
    if (mode[0] == 'w') js_file_write(p, 0, 0, 0, 1);
    if (mode[0] == 'a') { int n = js_file_size(p); files[k].pos = n > 0 ? (u32)n : 0; }
    if (!files[k].g) files[k].g = gstatic(16);
    MW32(files[k].g, FILE_MAGIC); MW32(files[k].g + 4, (u32)k);
    c->r[0] = files[k].g;
}
static int fslot(u32 f) { if (!f || MR32(f) != FILE_MAGIC) return -1; int k = (int)MR32(f + 4); return k < MAXF && files[k].used ? k : -1; }
void I__fclose(Cpu *c) { int k = fslot(c->r[0]); if (k >= 0) files[k].used = 0; c->r[0] = 0; }
void I__fread(Cpu *c) {                               /* (ptr, size, n, FILE) */
    int k = fslot(c->r[3]); if (k < 0) { c->r[0] = 0; return; }
    u32 sz = c->r[1], want = sz * c->r[2]; int total = js_file_size(files[k].path);
    if (total < 0 || files[k].pos >= (u32)total) { c->r[0] = 0; return; }
    if (want > (u32)total - files[k].pos) want = (u32)total - files[k].pos;
    js_file_read(files[k].path, files[k].pos, want, gptr(c->r[0]));
    files[k].pos += want; c->r[0] = sz ? want / sz : 0;
}
void I__fwrite(Cpu *c) {
    u32 f = c->r[3];
    if (f && MR32(f) == 2) { out_text(gptr(c->r[0]), c->r[1] * c->r[2]); c->r[0] = c->r[2]; return; }   /* stderr */
    int k = fslot(f); if (k < 0) { c->r[0] = 0; return; }
    u32 n = c->r[1] * c->r[2];
    js_file_write(files[k].path, files[k].pos, n, gptr(c->r[0]), 0);
    files[k].pos += n; c->r[0] = c->r[2];
}
void I__fseek(Cpu *c) {
    int k = fslot(c->r[0]); if (k < 0) { c->r[0] = (u32)-1; return; }
    s32 off = (s32)c->r[1]; int wh = (int)c->r[2], total = js_file_size(files[k].path);
    s32 base = wh == 0 ? 0 : wh == 1 ? (s32)files[k].pos : total;
    files[k].pos = (u32)(base + off); c->r[0] = 0;
}
void I__ftell(Cpu *c) { int k = fslot(c->r[0]); c->r[0] = k < 0 ? (u32)-1 : files[k].pos; }
void I__fgetpos(Cpu *c) { int k = fslot(c->r[0]); if (k < 0) { c->r[0] = (u32)-1; return; } MW32(c->r[1], files[k].pos); MW32(c->r[1] + 4, 0); c->r[0] = 0; }
void I__stat(Cpu *c) {                                /* (path, struct stat *): only "exists" and the size (st_size at +48 on iPhone OS 2) */
    char p[512]; norm(gptr(c->r[0]), p); int n = js_file_size(p);
    if (n < 0) { c->r[0] = (u32)-1; return; }
    memset(gptr(c->r[1]), 0, 96); MW32(c->r[1] + 48, (u32)n); MW16(c->r[1] + 4, 0x81A4);   /* st_mode: regular file */
    c->r[0] = 0;
}
void I__NSSearchPathForDirectoriesInDomains(Cpu *c) {      /* -> an array with "/docs" */
    u32 a = msg(class_named("NSMutableArray"), "array"); msg(a, "addObject:", make_nsstring("/docs")); c->r[0] = a;
}

/* ---------------------------------------------------------------- time */
double clock_bias_ms;                          /* (audio.c: set only while the game records a song's start) */
extern int song_clock_active; double song_clock_ms(void);
static double clock_ms(void) {                 /* (audio.c: song time; clock_bias_ms: a touch's age, or a song's start) */
    if (song_clock_active) { double s = song_clock_ms(); if (s > -1e8) return s - clock_bias_ms; }
    return js_wall() - clock_bias_ms;
}
void I__gettimeofday(Cpu *c) { double ms = clock_ms(); if (c->r[0]) { u64 us = (u64)(ms * 1000.0); MW32(c->r[0], (u32)(us / 1000000)); MW32(c->r[0] + 4, (u32)(us % 1000000)); } c->r[0] = 0; }
void I__time(Cpu *c) { u32 t = (u32)(js_wall() / 1000.0); if (c->r[0]) MW32(c->r[0], t); c->r[0] = t; }
void I__CFAbsoluteTimeGetCurrent(Cpu *c) { ret_d(c, (js_wall() - clock_bias_ms) / 1000.0 - 978307200.0); }   /* seconds since 2001-01-01 */
void I__usleep(Cpu *c) { c->r[0] = 0; }               /* (nothing waits here: single-threaded - see uikit.c) */
void I__sleep(Cpu *c) { c->r[0] = 0; }
void I__nanosleep(Cpu *c) { c->r[0] = 0; }

/* ---------------------------------------------------------------- numbers */
static u32 rnd_state = 1;
void I__rand(Cpu *c) { rnd_state = rnd_state * 1103515245u + 12345u; c->r[0] = (rnd_state >> 1) & 0x7FFFFFFF; }
void I__srand(Cpu *c) { rnd_state = c->r[0]; }
void I__sin(Cpu *c) { ret_d(c, js_math(0, d_of(c->r[0], c->r[1]), 0)); }
void I__cos(Cpu *c) { ret_d(c, js_math(1, d_of(c->r[0], c->r[1]), 0)); }
void I__tan(Cpu *c) { ret_d(c, js_math(2, d_of(c->r[0], c->r[1]), 0)); }
void I__pow(Cpu *c) { ret_d(c, js_math(3, d_of(c->r[0], c->r[1]), d_of(c->r[2], c->r[3]))); }
void I__fmod(Cpu *c) { ret_d(c, js_math(4, d_of(c->r[0], c->r[1]), d_of(c->r[2], c->r[3]))); }
void I__sinf(Cpu *c) { retf(c, (float)js_math(0, argf(c, 0), 0)); }
void I__cosf(Cpu *c) { retf(c, (float)js_math(1, argf(c, 0), 0)); }
void I__tanf(Cpu *c) { retf(c, (float)js_math(2, argf(c, 0), 0)); }
void I____divsi3(Cpu *c) { s32 a = (s32)c->r[0], b = (s32)c->r[1]; c->r[0] = b ? (u32)(a / b) : 0; }
void I____modsi3(Cpu *c) { s32 a = (s32)c->r[0], b = (s32)c->r[1]; c->r[0] = b ? (u32)(a % b) : 0; }
void I____udivsi3(Cpu *c) { c->r[0] = c->r[1] ? c->r[0] / c->r[1] : 0; }
void I____divdi3(Cpu *c) { s64 a = (s64)u64_of(c->r[0], c->r[1]), b = (s64)u64_of(c->r[2], c->r[3]); ret64(c, b ? (u64)(a / b) : 0); }
void I____moddi3(Cpu *c) { s64 a = (s64)u64_of(c->r[0], c->r[1]), b = (s64)u64_of(c->r[2], c->r[3]); ret64(c, b ? (u64)(a % b) : 0); }
void I____fixdfdi(Cpu *c) { double d = d_of(c->r[0], c->r[1]); ret64(c, (u64)(s64)d); }
void I____floatdidf(Cpu *c) { ret_d(c, (double)(s64)u64_of(c->r[0], c->r[1])); }

/* ---------------------------------------------------------------- process, threads */
void I__exit(Cpu *c) { fatal("the game called exit(%d)", (int)c->r[0]); }
void I____assert_rtn(Cpu *c) { fatal("assertion failed in the game: %s (%s:%d) %s", gptr(c->r[0]), gptr(c->r[1]), (int)c->r[2], gptr(c->r[3])); }
void I__pthread_create(Cpu *c) {                      /* (pthread_t *, attr, start, arg) */
    void game_thread_start(void); void input_thread_start(u32 arg);
    if (c->r[2] == addr_s_RunOnGameThread) game_thread_start();     /* s_RunOnGameThread: [delegate runOnGameThread] - run once a frame (uikit.c) */
    else if (c->r[2] == addr_s_InputThreadExec) input_thread_start(c->r[3]);   /* s_InputThreadExec: [game inputThreadExec] - one pass per frame and per touch (uikit.c) */
    else LOG("[thread] the game started a thread at %x (arg %x): not run (see uikit.c)", c->r[2], c->r[3]);
    if (c->r[0]) MW32(c->r[0], 0x7001);
    c->r[0] = 0;
}
void I__pthread_join(Cpu *c) { c->r[0] = 0; }
void I__pthread_exit(Cpu *c) { (void)c; }
void I__pthread_mutex_init(Cpu *c) { c->r[0] = 0; }
void I__pthread_mutex_destroy(Cpu *c) { c->r[0] = 0; }
void I__pthread_mutex_lock(Cpu *c) { c->r[0] = 0; }
void I__pthread_mutex_unlock(Cpu *c) { c->r[0] = 0; }
void I__pthread_attr_init(Cpu *c) { c->r[0] = 0; }
void I__pthread_attr_getschedparam(Cpu *c) { if (c->r[1]) MW32(c->r[1], 31); c->r[0] = 0; }
void I__pthread_attr_setschedparam(Cpu *c) { c->r[0] = 0; }
void I__pthread_attr_setschedpolicy(Cpu *c) { c->r[0] = 0; }
void I__pthread_attr_setinheritsched(Cpu *c) { c->r[0] = 0; }
void I__sched_get_priority_max(Cpu *c) { c->r[0] = 47; }
void I__sched_get_priority_min(Cpu *c) { c->r[0] = 15; }
void I__task_info(Cpu *c) { c->r[0] = 0; }
void I____cxa_atexit(Cpu *c) { c->r[0] = 0; }         /* (the game never exits here: destructors are not needed) */

/* ---------------------------------------------------------------- CoreFoundation bits */
void I__CFRelease(Cpu *c) { if (c->r[0]) obj_release(c->r[0]); }
void I__CFArrayCreateMutable(Cpu *c) { c->r[0] = msg(msg(class_named("NSMutableArray"), "alloc"), "init"); }
void I__CFURLCreateFromFileSystemRepresentation(Cpu *c) {   /* (alloc, const UInt8 *path, len, isDir): a URL = an NSString of the path here */
    u32 n = c->r[2]; char *p = hmalloc(n + 1); memcpy(p, gptr(c->r[1]), n); p[n] = 0;
    if (!n) LOG("[cf] CFURLCreateFromFileSystemRepresentation with an empty path (buffer %x)", c->r[1]);
    c->r[0] = new_nsstring(p);
}
