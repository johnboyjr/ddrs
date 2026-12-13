/* mem.c - the program's memory, and its malloc / free.
 *
 * Guest address map (labelled - other files rely on it):
 *   0x00000000 - 0x00000fff  never used (null pointer page)
 *   0x00001000 - 0x0014ffff  the program as loaded from its file (code, data, bss)
 *   0x00180000 - 0x001bffff  "addresses" of the Apple / libc functions it imports (4 bytes each):
 *                            a call to one of them goes to the runtime (cpu.c call_addr)
 *   0x001c0000 - 0x001fffff  "addresses" of methods of the Apple classes we provide (objc.c)
 *   0x00200000 - 0x003fffff  things the runtime makes for the program and never frees
 *                            (class structures, constant strings, ...): gstatic()
 *   0x00400000 - GUEST_SIZE - 4 MB   the program's heap (malloc / new / Objective-C objects)
 *   last 4 MB                the stacks (main thread at the very top)
 */
#include "host.h"

static u8 guest_mem[GUEST_SIZE] __attribute__((aligned(4096)));
u8 *const guest = guest_mem;

#define STATIC_LO 0x00200000u
#define STATIC_HI 0x00400000u
#define HEAP_LO   0x00400000u
#define HEAP_HI   (GUEST_SIZE - (4u << 20))

static u32 static_top = STATIC_LO;
u32 gstatic(u32 n) {                     /* zeroed, 16-byte aligned, never freed */
    u32 a = (static_top + 15) & ~15u;
    if (a + n > STATIC_HI) fatal("guest static area full");
    static_top = a + n;
    return a;
}

/* ---- the heap: size classes of 16 bytes up to 1 KB, then 8 steps per power of two.
 * Each block has an 8-byte header: [size class | 0x80000000 if free] [requested size]. Free
 * blocks of a class are kept in a list (the "next" pointer is in the block). Large blocks
 * (over 1 MB) go back on a list of their own and are reused first-fit. Simple and fast; the
 * game allocates mostly at scene changes. */
#define NCLASS 160
static u32 class_size[NCLASS];
static int nclass;
static u32 free_list[NCLASS];
static u32 heap_top = HEAP_LO;
static u32 big_free;                     /* list of freed big blocks: [hdr][next] */
u32 heap_in_use, heap_peak;

static void classes_init(void) {
    if (nclass) return;
    u32 s = 16;
    while (s <= 1024) { class_size[nclass++] = s; s += 16; }
    for (u32 p = 1024; p < (1u << 20); p *= 2)
        for (int k = 1; k <= 8; k++) class_size[nclass++] = p + p / 8 * (u32)k;
}

static int class_of(u32 n) {
    if (n <= 1024) return (int)((n + 15) / 16) - 1 < 0 ? 0 : (int)((n + 15) / 16) - 1;
    int lo = 64, hi = nclass - 1;
    while (lo < hi) { int m = (lo + hi) / 2; if (class_size[m] >= n) hi = m; else lo = m + 1; }
    return class_size[lo] >= n ? lo : -1;
}

static u32 take(u32 total) {
    u32 a = (heap_top + 7) & ~7u;
    if (a + total > HEAP_HI) fatal("the game ran out of memory (%u MB in use)", heap_in_use >> 20);
    heap_top = a + total;
    return a;
}

u32 gmalloc(u32 n) {
    classes_init();
    if (n == 0) n = 1;
    int k = class_of(n);
    u32 b;
    if (k >= 0) {
        if (free_list[k]) { b = free_list[k]; free_list[k] = MR32(b + 8); }
        else b = take(8 + class_size[k]);
        MW32(b, (u32)k);
    } else {                                     /* big: first fit in the freed big blocks */
        u32 need = (n + 4095) & ~4095u, prev = 0;
        for (b = big_free; b; prev = b, b = MR32(b + 8)) if ((MR32(b) & 0x7FFFFFF) >= need) break;
        if (b) { if (prev) MW32(prev + 8, MR32(b + 8)); else big_free = MR32(b + 8); MW32(b, (MR32(b) & 0x7FFFFFF) | 0x8000000u); }
        else { b = take(8 + need); MW32(b, need | 0x8000000u); }
    }
    MW32(b + 4, n);
    heap_in_use += n; if (heap_in_use > heap_peak) heap_peak = heap_in_use;
    return b + 8;
}

void gfree(u32 a) {
    if (!a) return;
    if (a < HEAP_LO || a >= HEAP_HI) return;      /* not ours (static data): ignore, as free() of junk would crash */
    u32 b = a - 8, h = MR32(b);
    heap_in_use -= MR32(b + 4);
    if (h & 0x8000000u) { MW32(b + 8, big_free); big_free = b; return; }
    if (h >= NCLASS) fatal("free of a bad pointer %x", a);
    MW32(b + 8, free_list[h]); free_list[h] = b;
}

u32 gsize(u32 a) { return a ? MR32(a - 4) : 0; }

u32 grealloc(u32 a, u32 n) {
    if (!a) return gmalloc(n);
    if (!n) { gfree(a); return 0; }
    u32 old = MR32(a - 4), h = MR32(a - 8);
    u32 cap = (h & 0x8000000u) ? (h & 0x7FFFFFF) : class_size[h];
    if (n <= cap) { heap_in_use += n - old; MW32(a - 4, n); return a; }
    u32 b = gmalloc(n);
    memcpy(guest + b, guest + a, old < n ? old : n);
    gfree(a);
    return b;
}

u32 gstrdup(const char *s) { u32 n = (u32)strlen(s) + 1, a = gmalloc(n); memcpy(guest + a, s, n); return a; }
u32 gstrlen(u32 a) { u32 n = 0; while (MR8(a + n)) n++; return n; }

/* memory in the game's own heap, for the page (custom songs: their title strings, web/songs.js) */
WASM_EXPORT(guest_alloc) u32 guest_alloc(u32 n) { return gmalloc(n); }
