/* loader.c - put the program in memory, link it to our runtime, and start it.
 *
 * The page (web/ddrs.js) reads the executable out of the player's own .ipa and hands it to
 * load_exe(). It must be the exact file the code was translated from (DDR S, European
 * version 1.1.5): the size and CRC-32 are checked.
 */
#include "objc.h"

u32 gstatic(u32 n);
u32 import_addr(int i);
u32 make_nsstring(const char *s);              /* foundation.c: a string object that is never freed */
void natives_register_all(void);               /* natives.c */

static Cpu the_cpu;

WASM_EXPORT(host_alloc) void *host_alloc(u32 n) { return hmalloc(n); }

static u32 crc32(const u8 *p, u32 n) {
    static u32 t[256]; static int ready;
    if (!ready) { for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; } ready = 1; }
    u32 c = ~0u; while (n--) c = t[(c ^ *p++) & 0xFF] ^ (c >> 8); return ~c;
}

/* data the program imports from Apple's libraries: each symbol is the address of a variable */
static u32 data_symbol(const char *name) {
    static struct { const char *name; u32 addr; } made[32]; static int nmade;
    for (int i = 0; i < nmade; i++) if (!strcmp(made[i].name, name)) return made[i].addr;
    u32 a = 0;
    if (!strcmp(name, "_CGAffineTransformIdentity")) {
        a = gstatic(24); float id[6] = { 1, 0, 0, 1, 0, 0 }; memcpy(gptr(a), id, 24);
    } else if (!strcmp(name, "_kCFAllocatorDefault") || !strcmp(name, "_mach_task_self_")) {
        a = gstatic(4); MW32(a, !strcmp(name, "_mach_task_self_") ? 0x103 : 0);
    } else if (!strcmp(name, "___stderrp")) {
        a = gstatic(8); MW32(a, a + 4); MW32(a + 4, 2);          /* FILE *stderr -> a "FILE" whose first word is fd 2 (libc.c) */
    } else if (!strcmp(name, "_kCFRunLoopCommonModes")) {
        a = gstatic(4); MW32(a, make_nsstring("kCFRunLoopCommonModes"));
    } else if (!strcmp(name, "_kEAGLColorFormatRGBA8")) {
        a = gstatic(4); MW32(a, make_nsstring("EAGLColorFormatRGBA8"));
    } else if (!strcmp(name, "_kEAGLColorFormatRGB565")) {
        a = gstatic(4); MW32(a, make_nsstring("EAGLColorFormat565"));
    } else if (!strcmp(name, "_kEAGLDrawablePropertyColorFormat")) {
        a = gstatic(4); MW32(a, make_nsstring("EAGLDrawablePropertyColorFormat"));
    } else if (!strcmp(name, "_kEAGLDrawablePropertyRetainedBacking")) {
        a = gstatic(4); MW32(a, make_nsstring("EAGLDrawablePropertyRetainedBacking"));
    } else if (!strcmp(name, "_NSInternalInconsistencyException")) {
        a = gstatic(4); MW32(a, make_nsstring("NSInternalInconsistencyException"));
    } else return 0;
    made[nmade].name = name; made[nmade++].addr = a;
    return a;
}

static int unknown_symbols;
static u32 resolve(const char *name) {
    if (!strncmp(name, "_OBJC_CLASS_$_", 14)) {
        u32 c = class_named(name + 14);
        if (!c) fatal("the program needs the Apple class %s, which is not written yet", name + 14);
        return c;
    }
    if (!strncmp(name, "_OBJC_METACLASS_$_", 18)) {
        u32 c = class_named(name + 18);
        if (!c) fatal("the program needs the Apple class %s, which is not written yet", name + 18);
        return MR32(c);
    }
    if (!strcmp(name, "___CFConstantStringClassReference")) return class_named("NSConstantString");
    if (!strcmp(name, "___cxa_pure_virtual")) return 0x001bfff0u;      /* cpu.c call_addr: reports it */
    if (!strcmp(name, "__objc_empty_cache") || !strcmp(name, "__objc_empty_vtable")) return 0;
    for (int i = 0; i < import_count; i++) if (!strcmp(import_table[i].name, name)) {
        u32 d = data_symbol(name);
        return d ? d : import_addr(i);
    }
    u32 d = data_symbol(name);
    if (d) return d;
    if (!strncmp(name, "__ZTV", 5) || !strncmp(name, "__ZTI", 5) || !strncmp(name, "__ZTS", 5)) {
        /* C++ type information of the C++ library (for typeid / dynamic_cast / catch): a block of
         * zeros per symbol is enough while nothing uses run-time type checks */
        static struct { const char *n; u32 a; } ti[16]; static int nti;
        for (int i = 0; i < nti; i++) if (!strcmp(ti[i].n, name)) return ti[i].a;
        u32 a = gstatic(64);
        if (nti < 16) { ti[nti].n = name; ti[nti++].a = a; }
        return a;
    }
    LOG("[load] unknown symbol %s", name);
    unknown_symbols++;
    return 0;
}

WASM_EXPORT(load_exe) int load_exe(const u8 *exe, u32 len) {
    if (len != exe_size || crc32(exe, len) != exe_crc32) {
        LOG("[load] this is not the DDR S program this build was made from (size %u, CRC %08x; wanted %u, %08x)", len, crc32(exe, len), exe_size, exe_crc32);
        return 0;
    }
    for (int i = 0; i < seg_count; i++) {
        const SegEntry *s = &seg_table[i];
        memset(guest + s->vmaddr, 0, s->vmsize);
        memcpy(guest + s->vmaddr, exe + s->fileoff, s->filesize);
    }
    cpu = &the_cpu;
    natives_register_all();
    for (int i = 0; i < bind_count; i++) {
        const BindEntry *b = &bind_table[i];
        u32 v = resolve(b->name);
        MW32(b->addr, b->add ? MR32(b->addr) + v : v);
    }
    if (unknown_symbols) { LOG("[load] %d unknown symbols", unknown_symbols); return 0; }
    objc_init();
    { void audio_install_song_clock(void); audio_install_song_clock(); }
    LOG("[load] program loaded: %d functions, %d links", func_count, bind_count);
    return 1;
}

u32 main_thread_stack_top(void) { return GUEST_SIZE - 64; }

WASM_EXPORT(start) void start(void) {
    Cpu *c = cpu;
    c->r[13] = main_thread_stack_top();
    for (u32 i = 0; i < mod_init_count; i++) {            /* C++ static constructors */
        u32 f = MR32(mod_init_addr + 4 * i);
        guest_call(f, 0, 0);
    }
    LOG("[load] static constructors done");
    /* main(argc, argv): argv = { "DDRSEU", NULL } */
    u32 argv = gstatic(8), a0 = gstatic(16);
    strcpy(gptr(a0), "DDRSEU"); MW32(argv, a0); MW32(argv + 4, 0);
    /* _main's address: the function named _main (from the program's own symbols, rt/link.c) */
    u32 mainf = main_addr;
    u32 args[2] = { 1, argv };
    guest_call(mainf, 2, args);                          /* returns when UIApplicationMain has set everything up (uikit.c) */
    LOG("[load] main returned: the game runs from frame()");
}
