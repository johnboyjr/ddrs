/* host.c - memcpy & co, a never-freeing host allocator, and printf-style formatting for logs. */
#include "host.h"

void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n) {
    u8 *a = d; const u8 *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void *memset(void *d, int v, size_t n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
int memcmp(const void *x, const void *y, size_t n) { const u8 *a = x, *b = y; for (; n; n--, a++, b++) if (*a != *b) return *a - *b; return 0; }
size_t strlen(const char *s) { const char *p = s; while (*p) p++; return (size_t)(p - s); }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (u8)*a - (u8)*b; }
int strncmp(const char *a, const char *b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b || !*a) return (u8)*a - (u8)*b; } return 0; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }

/* host heap: grows the wasm memory above the guest block */
extern u8 __heap_base;
static u8 *hp;
void *hmalloc(size_t n) {
    if (!hp) hp = &__heap_base;
    n = (n + 15) & ~(size_t)15;
    u8 *p = hp; hp += n;
    size_t need = (size_t)hp, have = __builtin_wasm_memory_size(0) * 65536u;
    if (need > have) {
        if (__builtin_wasm_memory_grow(0, (need - have + 65535) / 65536) == (size_t)-1) fatal("out of host memory");
    }
    return p;
}
void *hcalloc(size_t n) { return memset(hmalloc(n), 0, n); }

/* ---- formatting: %d %i %u %x %X %o %c %s %p %f %g %e %ld %lld %lu %llu %%, width, precision, - 0 + space flags */
static int put(char *o, int max, int k, char ch) { if (k < max - 1) o[k] = ch; return k + 1; }

static int fmt_num(char *o, int max, int k, u64 v, int neg, int base, int upper, int width, int prec, int left, int zero, int plus, int space) {
    char buf[32]; int n = 0;
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0 && prec != 0) buf[n++] = '0';
    while (v) { buf[n++] = dg[v % (u64)base]; v /= (u64)base; }
    while (n < prec) buf[n++] = '0';
    char sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;
    int len = n + (sign != 0);
    if (!left && !zero) for (; len < width; width--) k = put(o, max, k, ' ');
    if (sign) k = put(o, max, k, sign);
    if (!left && zero) for (; len < width; width--) k = put(o, max, k, '0');
    while (n) k = put(o, max, k, buf[--n]);
    if (left) for (; len < width; width--) k = put(o, max, k, ' ');
    return k;
}

int fmt_double(char *o, int max, int k, double x, char conv, int width, int prec, int left, int zero, int plus, int space) {
    char buf[64]; int n = 0;
    if (prec < 0) prec = 6;
    int neg = x < 0 || (x == 0 && 1 / x < 0);
    if (neg) x = -x;
    if (x != x) { buf[n++] = 'n'; buf[n++] = 'a'; buf[n++] = 'n'; }
    else if (x > 1e300) { buf[n++] = 'i'; buf[n++] = 'n'; buf[n++] = 'f'; }
    else {
        int ex = 0;
        if (conv == 'e' || conv == 'E' || ((conv == 'g' || conv == 'G') && x != 0 && (x < 1e-4 || x >= 1e15))) {
            while (x >= 10) { x /= 10; ex++; }
            while (x > 0 && x < 1) { x *= 10; ex--; }
            conv = 'e';
        }
        if (conv == 'g' || conv == 'G') { if (prec == 0) prec = 1; int digits = 1; double t = x; while (t >= 10) { t /= 10; digits++; } prec = prec > digits ? prec - digits : 0; }
        double r = 0.5; for (int i = 0; i < prec; i++) r /= 10;
        x += r;
        if (conv == 'e' && x >= 10) { x /= 10; ex++; }
        u64 ip = (u64)x; double fp = x - (double)ip;
        char ib[24]; int in = 0; if (!ip) ib[in++] = '0'; while (ip) { ib[in++] = (char)('0' + ip % 10); ip /= 10; }
        while (in) buf[n++] = ib[--in];
        if (prec > 0) { buf[n++] = '.'; for (int i = 0; i < prec && n < 60; i++) { fp *= 10; int d = (int)fp; buf[n++] = (char)('0' + d); fp -= d; } }
        if (conv == 'e') { buf[n++] = 'e'; buf[n++] = ex < 0 ? '-' : '+'; if (ex < 0) ex = -ex; buf[n++] = (char)('0' + ex / 10 % 10); buf[n++] = (char)('0' + ex % 10); }
    }
    char sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;
    int len = n + (sign != 0);
    if (!left && !zero) for (; len < width; width--) k = put(o, max, k, ' ');
    if (sign) k = put(o, max, k, sign);
    if (!left && zero) for (; len < width; width--) k = put(o, max, k, '0');
    for (int i = 0; i < n; i++) k = put(o, max, k, buf[i]);
    if (left) for (; len < width; width--) k = put(o, max, k, ' ');
    return k;
}

int hfmt(char *o, int max, const char *f, va_list ap) {
    int k = 0;
    for (; *f; f++) {
        if (*f != '%') { k = put(o, max, k, *f); continue; }
        f++;
        int left = 0, zero = 0, plus = 0, space = 0, width = 0, prec = -1, lng = 0;
        for (;; f++) { if (*f == '-') left = 1; else if (*f == '0') zero = 1; else if (*f == '+') plus = 1; else if (*f == ' ') space = 1; else break; }
        if (*f == '*') { width = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0'); }
        while (*f == 'l' || *f == 'h' || *f == 'z') { if (*f == 'l') lng++; f++; }
        switch (*f) {
        case 'd': case 'i': { s64 v = lng >= 2 ? va_arg(ap, s64) : va_arg(ap, int); k = fmt_num(o, max, k, v < 0 ? (u64)-v : (u64)v, v < 0, 10, 0, width, prec, left, zero, plus, space); break; }
        case 'u': { u64 v = lng >= 2 ? va_arg(ap, u64) : va_arg(ap, unsigned); k = fmt_num(o, max, k, v, 0, 10, 0, width, prec, left, zero, 0, 0); break; }
        case 'x': case 'X': { u64 v = lng >= 2 ? va_arg(ap, u64) : va_arg(ap, unsigned); k = fmt_num(o, max, k, v, 0, 16, *f == 'X', width, prec, left, zero, 0, 0); break; }
        case 'o': { u64 v = lng >= 2 ? va_arg(ap, u64) : va_arg(ap, unsigned); k = fmt_num(o, max, k, v, 0, 8, 0, width, prec, left, zero, 0, 0); break; }
        case 'p': { k = put(o, max, k, '0'); k = put(o, max, k, 'x'); k = fmt_num(o, max, k, (u64)(size_t)va_arg(ap, void *), 0, 16, 0, 0, -1, 0, 0, 0, 0); break; }
        case 'c': k = put(o, max, k, (char)va_arg(ap, int)); break;
        case 's': { const char *s = va_arg(ap, const char *); if (!s) s = "(null)"; int n = (int)strlen(s); if (prec >= 0 && n > prec) n = prec;
                    if (!left) for (int w = n; w < width; w++) k = put(o, max, k, ' ');
                    for (int i = 0; i < n; i++) k = put(o, max, k, s[i]);
                    if (left) for (int w = n; w < width; w++) k = put(o, max, k, ' ');
                    break; }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': k = fmt_double(o, max, k, va_arg(ap, double), *f, width, prec, left, zero, plus, space); break;
        case '%': k = put(o, max, k, '%'); break;
        default: k = put(o, max, k, '%'); if (*f) k = put(o, max, k, *f); else f--; break;
        }
    }
    if (max > 0) o[k < max ? k : max - 1] = 0;
    return k;
}

void logf_(const char *f, ...) {
    char b[1024]; va_list ap; va_start(ap, f); int n = hfmt(b, sizeof b, f, ap); va_end(ap);
    js_log(b, n < (int)sizeof b ? n : (int)sizeof b - 1);
}
_Noreturn void fatal(const char *f, ...) {
    char b[1024]; va_list ap; va_start(ap, f); int n = hfmt(b, sizeof b, f, ap); va_end(ap);
    js_abort(b, n < (int)sizeof b ? n : (int)sizeof b - 1);
    __builtin_trap();
}
