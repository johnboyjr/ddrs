/* objc.c - Objective-C runtime for the program: classes, message sending, retain counts.
 * Layouts: objc.h. Runs single-threaded (one Cpu). */
#include "objc.h"

Cpu *cpu;
u32 gstatic(u32 n);
#define NATIVE_ADDR_LO 0x001c0000u
#define HEAP_LO 0x00400000u

/* ---------------------------------------------------------------- small hash maps */
typedef struct { u32 *k, *v; u32 cap, n; } Map;              /* u32 -> u32, key 0 = empty */
static u32 hash32(u32 x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
static void map_put(Map *m, u32 k, u32 v);
static void map_grow(Map *m) {
    Map o = *m;
    m->cap = o.cap ? o.cap * 2 : 1024; m->n = 0;
    m->k = hcalloc(m->cap * 4); m->v = hcalloc(m->cap * 4);
    for (u32 i = 0; i < o.cap; i++) if (o.k[i] && o.k[i] != ~0u) map_put(m, o.k[i], o.v[i]);
    /* (the old arrays are not freed: host memory is never freed; maps grow rarely) */
}
static void map_clear(Map *m) { if (m->k) memset(m->k, 0, m->cap * 4); m->n = 0; }
static void map_put(Map *m, u32 k, u32 v) {
    if ((m->n + 1) * 2 > m->cap) map_grow(m);
    u32 i = hash32(k) & (m->cap - 1), tomb = ~0u;
    for (;; i = (i + 1) & (m->cap - 1)) {
        if (m->k[i] == k) { m->v[i] = v; return; }
        if (m->k[i] == ~0u && tomb == ~0u) tomb = i;
        if (!m->k[i]) break;
    }
    if (tomb != ~0u) i = tomb; else m->n++;
    m->k[i] = k; m->v[i] = v;
}
static int map_get(const Map *m, u32 k, u32 *v) {
    if (!m->cap) return 0;
    for (u32 i = hash32(k) & (m->cap - 1);; i = (i + 1) & (m->cap - 1)) {
        if (m->k[i] == k) { if (v) *v = m->v[i]; return 1; }
        if (!m->k[i]) return 0;
    }
}
static void map_del(Map *m, u32 k) {
    if (!m->cap) return;
    for (u32 i = hash32(k) & (m->cap - 1);; i = (i + 1) & (m->cap - 1)) {
        if (m->k[i] == k) { m->k[i] = ~0u; return; }
        if (!m->k[i]) return;
    }
}

typedef struct { const char **k; u32 *v; u32 cap, n; } SMap;  /* string -> u32 */
static u32 hashs(const char *s) { u32 h = 2166136261u; while (*s) h = (h ^ (u8)*s++) * 16777619u; return h; }
static void smap_put(SMap *m, const char *k, u32 v);
static void smap_grow(SMap *m) {
    SMap o = *m;
    m->cap = o.cap ? o.cap * 2 : 4096; m->n = 0;
    m->k = hcalloc(m->cap * sizeof(char *)); m->v = hcalloc(m->cap * 4);
    for (u32 i = 0; i < o.cap; i++) if (o.k[i]) smap_put(m, o.k[i], o.v[i]);
}
static void smap_put(SMap *m, const char *k, u32 v) {
    if ((m->n + 1) * 2 > m->cap) smap_grow(m);
    u32 i = hashs(k) & (m->cap - 1);
    for (; m->k[i]; i = (i + 1) & (m->cap - 1)) if (!strcmp(m->k[i], k)) { m->v[i] = v; return; }
    m->k[i] = k; m->v[i] = v; m->n++;
}
static int smap_get(const SMap *m, const char *k, u32 *v) {
    if (!m->cap) return 0;
    for (u32 i = hashs(k) & (m->cap - 1); m->k[i]; i = (i + 1) & (m->cap - 1)) if (!strcmp(m->k[i], k)) { if (v) *v = m->v[i]; return 1; }
    return 0;
}

/* ---------------------------------------------------------------- selectors */
static SMap sels;
u32 sel_intern(const char *name) {
    u32 s;
    if (smap_get(&sels, name, &s)) return s;
    s = gstatic((u32)strlen(name) + 1);
    strcpy(gptr(s), name);
    smap_put(&sels, gptr(s), s);
    return s;
}
const char *sel_name(u32 sel) { return sel ? gptr(sel) : "(null)"; }
static void sel_adopt(u32 s) {                 /* a selector string in the program: make it the one for its name */
    if (!s) return;
    u32 have;
    if (!smap_get(&sels, gptr(s), &have)) smap_put(&sels, gptr(s), s);
}
static u32 sel_canon(u32 s) { u32 have; return s && smap_get(&sels, gptr(s), &have) ? have : s; }

/* ---------------------------------------------------------------- classes */
static SMap classes;                           /* name -> class_t */
static Map cat_lists;                          /* class -> host list of extra method lists (categories) */
typedef struct { u32 n, cap; u32 *a; } List;
static void list_add(List *l, u32 v) { if (l->n == l->cap) { u32 *na = hmalloc((l->cap = l->cap ? l->cap * 2 : 4) * 4); memcpy(na, l->a, l->n * 4); l->a = na; } l->a[l->n++] = v; }

static u32 cls_ro(u32 cls) { return MR32(cls + 16) & ~3u; }
static int cls_is_meta(u32 cls) { return MR32(cls_ro(cls)) & 1; }
const char *class_name(u32 cls) { return cls ? gptr(MR32(cls_ro(cls) + 16)) : "nil"; }
u32 class_named(const char *name) { u32 c; return smap_get(&classes, name, &c) ? c : 0; }
u32 class_super(u32 cls) { return MR32(cls + 4); }
u32 class_instance_size(u32 cls) { return MR32(cls_ro(cls) + 8); }
u32 obj_class(u32 obj) { return obj ? MR32(obj) : 0; }
int is_kind_of(u32 obj, u32 cls) { for (u32 k = obj_class(obj); k; k = class_super(k)) if (k == cls) return 1; return 0; }

static u32 find_in_list(u32 ml, u32 sel) {
    if (!ml) return 0;
    u32 es = MR32(ml) & ~3u, n = MR32(ml + 4);
    if (es < 12) es = 12;
    for (u32 i = 0; i < n; i++) { u32 m = ml + 8 + i * es; if (MR32(m) == sel) return MR32(m + 8); }
    return 0;
}

static Map cache;                              /* (class, sel) -> imp */
static u32 ckey(u32 cls, u32 sel) { return (cls * 2654435761u) ^ sel ^ 0x9e3779b9u; }   /* (collisions are checked below) */
static Map cache_cls;                          /* same key -> class (to confirm) */
static Map cache_sel;

u32 lookup_imp(u32 cls, u32 sel) {
    u32 key = ckey(cls, sel), imp, kc, ks;
    if (map_get(&cache, key, &imp) && map_get(&cache_cls, key, &kc) && kc == cls && map_get(&cache_sel, key, &ks) && ks == sel) return imp;
    imp = 0;
    for (u32 k = cls; k && !imp; k = class_super(k)) {
        u32 lists;
        if (map_get(&cat_lists, k, &lists)) {
            List *l = (List *)(size_t)lists;
            for (u32 i = l->n; i-- && !imp;) imp = find_in_list(l->a[i], sel);   /* categories first, newest first */
        }
        if (!imp) imp = find_in_list(MR32(cls_ro(k) + 20), sel);
    }
    map_put(&cache, key, imp); map_put(&cache_cls, key, cls); map_put(&cache_sel, key, sel);
    return imp;
}

u32 ivar_offset(u32 cls, const char *name) {
    for (u32 k = cls; k; k = class_super(k)) {
        u32 il = MR32(cls_ro(k) + 28);
        if (!il) continue;
        u32 es = MR32(il), n = MR32(il + 4);
        for (u32 i = 0; i < n; i++) {
            u32 iv = il + 8 + i * es;
            if (!strcmp(gptr(MR32(iv + 4)), name)) return MR32(MR32(iv));
        }
    }
    return ~0u;
}

/* ---------------------------------------------------------------- native classes */
static const NativeMethod *natives;
static int nnatives;

/* the call address of a native method by its (class, selector) name in the native lists (also for entries
   whose class is not a native class: they are only used this way, as wrappers - see objc_swap_imp) */
u32 native_addr(const char *cls, const char *sel) {
    for (int j = 0; j < nnatives; j++) if (!strcmp(natives[j].cls, cls) && !strcmp(natives[j].sel, sel)) return NATIVE_ADDR_LO + 4u * (u32)j;
    return 0;
}
/* replace the IMP of an instance method in a class's own method list; returns the old IMP (0: not found) */
u32 objc_swap_imp(const char *clsname, const char *selname, u32 imp) {
    u32 cls = class_named(clsname), sel = sel_intern(selname);
    if (!cls || !imp) return 0;
    u32 ml = MR32(cls_ro(cls) + 20);
    if (!ml) return 0;
    u32 es = MR32(ml) & ~3u, n = MR32(ml + 4); if (es < 12) es = 12;
    for (u32 i = 0; i < n; i++) {
        u32 m = ml + 8 + i * es;
        if (MR32(m) == sel) { u32 old = MR32(m + 8); MW32(m + 8, imp); map_clear(&cache); return old; }
    }
    return 0;
}
void objc_native_call(Cpu *c, u32 k) {
    if (k >= (u32)nnatives) fatal("bad native method %u", k);
    natives[k].fn(c);
}

static u32 make_method_list(u32 count) {
    u32 ml = gstatic(8 + 12 * count);
    MW32(ml, 12); MW32(ml + 4, 0);
    return ml;
}

void objc_register_natives(const NativeClass *nc, int ncls, const NativeMethod *nm, int nmeth) {
    natives = nm; nnatives = nmeth;
    /* create classes in order (a class's superclass must come before it in the list) */
    u32 root_meta = 0, root = 0;
    for (int i = 0; i < ncls; i++) {
        u32 cls = gstatic(20), meta = gstatic(20), ro = gstatic(40), mro = gstatic(40);
        u32 nm_ = gstatic((u32)strlen(nc[i].name) + 1); strcpy(gptr(nm_), nc[i].name);
        u32 sup = nc[i].super ? class_named(nc[i].super) : 0;
        if (nc[i].super && !sup) fatal("native class %s: superclass %s not made yet", nc[i].name, nc[i].super);
        int ni = 0, nc_ = 0;
        for (int j = 0; j < nmeth; j++) if (!strcmp(nm[j].cls, nc[i].name)) { if (nm[j].kind == '-') ni++; else nc_++; }
        u32 iml = make_method_list((u32)ni), cml = make_method_list((u32)nc_);
        for (int j = 0; j < nmeth; j++) {
            if (strcmp(nm[j].cls, nc[i].name)) continue;
            u32 ml = nm[j].kind == '-' ? iml : cml, n = MR32(ml + 4), m = ml + 8 + 12 * n;
            MW32(m, sel_intern(nm[j].sel)); MW32(m + 4, 0); MW32(m + 8, NATIVE_ADDR_LO + 4u * (u32)j);
            MW32(ml + 4, n + 1);
        }
        MW32(ro, 0); MW32(ro + 4, nc[i].size); MW32(ro + 8, nc[i].size); MW32(ro + 16, nm_); MW32(ro + 20, iml);
        MW32(mro, 1); MW32(mro + 4, 20); MW32(mro + 8, 20); MW32(mro + 16, nm_); MW32(mro + 20, cml);
        MW32(cls + 16, ro); MW32(meta + 16, mro);
        MW32(cls, meta);
        MW32(cls + 4, sup);
        if (!sup) { root = cls; root_meta = meta; MW32(meta, meta); MW32(meta + 4, cls); }   /* root: metaclass isa = itself, superclass = the root class */
        else { MW32(meta, root_meta); MW32(meta + 4, MR32(sup)); }
        smap_put(&classes, gptr(nm_), cls);
    }
    (void)root;
}

/* ---------------------------------------------------------------- the program's own classes */
static Map initialized;
static void class_init(u32 cls) {             /* +initialize, superclasses first */
    if (!cls || map_get(&initialized, cls, 0)) return;
    map_put(&initialized, cls, 1);
    class_init(class_super(cls));
    u32 meta = MR32(cls);
    u32 imp = find_in_list(MR32(cls_ro(meta) + 20), sel_intern("initialize"));
    if (imp) { u32 a[2] = { cls, sel_intern("initialize") }; guest_call(imp, 2, a); }
}

static void fix_ivars(u32 cls) {              /* non-fragile ivars: move them up if our superclass is bigger */
    u32 sup = class_super(cls); if (!sup) return;
    u32 ro = cls_ro(cls), start = MR32(ro + 4), ssize = class_instance_size(sup);
    if (cls_is_meta(cls) || ssize <= start) return;
    u32 diff = (ssize - start + 3) & ~3u, il = MR32(ro + 28);
    if (il) { u32 es = MR32(il), n = MR32(il + 4); for (u32 i = 0; i < n; i++) { u32 off = MR32(il + 8 + i * es); MW32(off, MR32(off) + diff); } }
    MW32(ro + 4, start + diff); MW32(ro + 8, MR32(ro + 8) + diff);
    LOG("[objc] %s: instance variables moved by %u bytes (%s is bigger here)", class_name(cls), diff, class_name(sup));
}

static void adopt_methods(u32 ml) {
    if (!ml) return;
    u32 es = MR32(ml) & ~3u, n = MR32(ml + 4);
    for (u32 i = 0; i < n; i++) { u32 m = ml + 8 + i * es; sel_adopt(MR32(m)); MW32(m, sel_canon(MR32(m))); }
}
void objc_init(void) {
    /* selectors: every selector the program refers to becomes the one for its name */
    for (u32 i = 0; i < objc_selrefs_count; i++) { u32 a = objc_selrefs_addr + 4 * i; sel_adopt(MR32(a)); }
    for (u32 i = 0; i < objc_selrefs_count; i++) { u32 a = objc_selrefs_addr + 4 * i; MW32(a, sel_canon(MR32(a))); }
    for (u32 i = 0; i < objc_classlist_count; i++) {
        u32 cls = MR32(objc_classlist_addr + 4 * i), meta = MR32(cls);
        adopt_methods(MR32(cls_ro(cls) + 20)); adopt_methods(MR32(cls_ro(meta) + 20));
        smap_put(&classes, class_name(cls), cls);
    }
    /* native method lists were made with sel_intern before the program's selectors were known:
     * point them at the program's selector strings where it has them (same name, one address) */
    for (int j = 0; j < nnatives; j++) { (void)j; }
    for (u32 i = 0; i < objc_classlist_count; i++) {
        u32 cls = MR32(objc_classlist_addr + 4 * i);
        fix_ivars(cls);
    }
    for (u32 i = 0; i < objc_catlist_count; i++) {
        u32 cat = MR32(objc_catlist_addr + 4 * i), cls = MR32(cat + 4);
        u32 im = MR32(cat + 8), cm = MR32(cat + 12);
        adopt_methods(im); adopt_methods(cm);
        for (int k = 0; k < 2; k++) {
            u32 ml = k ? cm : im, target = k ? MR32(cls) : cls, lists;
            if (!ml) continue;
            if (!map_get(&cat_lists, target, &lists)) { List *l = hcalloc(sizeof(List)); lists = (u32)(size_t)l; map_put(&cat_lists, target, lists); }
            list_add((List *)(size_t)lists, ml);
        }
        LOG("[objc] category %s on %s", gptr(MR32(cat)), class_name(cls));
    }
    LOG("[objc] %u classes, %u selectors in the program", objc_classlist_count, objc_selrefs_count);
}

/* ---------------------------------------------------------------- objects */
static Map refs;                               /* object -> extra retains (absent = retain count 1) */
static Map ndata;                              /* object -> host data */
void *native_data(u32 obj) { u32 v; return map_get(&ndata, obj, &v) ? (void *)(size_t)v : 0; }
void set_native_data(u32 obj, void *p) { if (p) map_put(&ndata, obj, (u32)(size_t)p); else map_del(&ndata, obj); }

u32 obj_alloc(u32 cls) {
    class_init(cls);
    u32 n = class_instance_size(cls); if (n < 4) n = 4;
    u32 o = gmalloc(n);
    memset(gptr(o), 0, n);
    MW32(o, cls);
    return o;
}
u32 retain_count(u32 obj) { u32 v = 0; if (obj < HEAP_LO) return 0x7FFFFFFF; map_get(&refs, obj, &v); return v + 1; }
u32 obj_retain(u32 obj) { if (obj >= HEAP_LO) { u32 v = 0; map_get(&refs, obj, &v); map_put(&refs, obj, v + 1); } return obj; }
void obj_release(u32 obj) {
    if (obj < HEAP_LO) return;                 /* constant strings, classes: never freed */
    u32 v = 0;
    if (map_get(&refs, obj, &v) && v) { if (v == 1) map_del(&refs, obj); else map_put(&refs, obj, v - 1); return; }
    msg(obj, "dealloc");
}
void obj_dispose(u32 obj) { map_del(&refs, obj); map_del(&ndata, obj); gfree(obj); }

/* autorelease pools */
typedef struct Pool { List objs; struct Pool *prev; u32 guest_obj; } Pool;
static Pool *pool_top;
u32 obj_autorelease(u32 obj) {
    if (!obj) return 0;
    if (!pool_top) { static int warned; if (!warned++) LOG("[objc] autorelease with no pool: object kept"); return obj; }
    list_add(&pool_top->objs, obj);
    return obj;
}
void pool_push(u32 g) { Pool *p = hcalloc(sizeof(Pool)); p->prev = pool_top; p->guest_obj = g; pool_top = p; set_native_data(g, p); }
void pool_pop(u32 g) {
    Pool *p = native_data(g);
    if (!p) return;
    while (pool_top && pool_top != p) pool_pop(pool_top->guest_obj);   /* inner pools not drained: drain them */
    for (u32 i = 0; i < p->objs.n; i++) obj_release(p->objs.a[i]);
    pool_top = p->prev;
    set_native_data(g, 0);
    /* (Pool memory itself is host memory and is not freed: reuse would need a free list) */
    p->objs.n = 0;
}

/* ---------------------------------------------------------------- calling */
u64 guest_call64(u32 fn, int n, const u32 *a) {
    Cpu *c = cpu;
    u32 save[5] = { c->r[0], c->r[1], c->r[2], c->r[3], c->r[12] }, lr = c->r[14], sp = c->r[13];
    u32 extra = n > 4 ? (u32)(n - 4) : 0;
    c->r[13] = (sp - 4 * extra) & ~7u;
    for (int i = 0; i < n; i++) { if (i < 4) c->r[i] = a[i]; else MW32(c->r[13] + 4u * (u32)(i - 4), a[i]); }
    c->r[14] = 0xFFFFFFF0u;                    /* (nothing returns through lr: the call is a C call) */
    call_addr(c, fn);
    u64 r = c->r[0] | (u64)c->r[1] << 32;
    c->r[0] = save[0]; c->r[1] = save[1]; c->r[2] = save[2]; c->r[3] = save[3]; c->r[12] = save[4];
    c->r[13] = sp; c->r[14] = lr;
    return r;
}
u32 guest_call(u32 fn, int n, const u32 *a) { return (u32)guest_call64(fn, n, a); }

static void report_missing_args(u32 cls, u32 sel, int meta, u32 a2, u32 a3);
static void report_missing(u32 cls, u32 sel, int meta) { report_missing_args(cls, sel, meta, cpu->r[2], cpu->r[3]); }
static void report_missing_args(u32 cls, u32 sel, int meta, u32 a2, u32 a3) {
    static Map seen; u32 k = ckey(cls, sel) ^ 0x5bd1e995u;
    if (map_get(&seen, k, 0)) return;
    map_put(&seen, k, 1);
    const char *nsstr(u32 o);
    const char *s2 = (a2 >= 0x1000 && a2 < GUEST_SIZE && class_named("NSConstantString") && (obj_class(a2) == class_named("NSConstantString") || is_kind_of(a2, class_named("NSString")))) ? nsstr(a2) : 0;
    LOG("[objc] not done yet: %c[%s %s] - returns 0   (arg %x %s%s%s)", meta ? '+' : '-', class_name(cls), sel_name(sel), a2, s2 ? "\"" : "", s2 ? s2 : "", s2 ? "\"" : "");
    (void)a3;
}

u32 msgv(u32 obj, u32 sel, int n, const u32 *args) {
    if (!obj) return 0;
    u32 cls = obj_class(obj);
    class_init(cls_is_meta(cls) ? obj : cls);
    u32 imp = lookup_imp(cls, sel);
    if (!imp) { report_missing(cls, sel, cls_is_meta(cls)); return 0; }
    u32 a[10] = { obj, sel };
    for (int i = 0; i < n && i < 8; i++) a[2 + i] = args[i];
    return guest_call(imp, 2 + n, a);
}
u32 msg(u32 obj, const char *sel, ...) {
    int n = 0; for (const char *p = sel; *p; p++) if (*p == ':') n++;
    u32 args[8]; va_list ap; va_start(ap, sel);
    for (int i = 0; i < n && i < 8; i++) args[i] = va_arg(ap, u32);
    va_end(ap);
    return msgv(obj, sel_intern(sel), n, args);
}

/* ---------------------------------------------------------------- the imported runtime functions */
/* debug trace: the page can name one selector (debug_trace) to log each send of it, with its arguments and result */
static u32 trace_sel, trace_left; static int trace_pending;
#define LOG_TRACE_PENDING (trace_pending ? (trace_pending = 0, 1) : 0)
WASM_EXPORT(debug_trace) void debug_trace(const char *name, int count) { trace_sel = name[0] == '*' ? 0xFFFFFFFFu : sel_intern(name); trace_left = count; }   /* "*": every send */
static void send(Cpu *c, u32 self, u32 sel, u32 start_cls, int self_reg) {
    if (trace_sel && (sel == trace_sel || trace_sel == 0xFFFFFFFFu) && trace_left) {
        trace_left--;
        u32 a2 = c->r[self_reg + 2], a3 = c->r[self_reg + 3];
        trace_pending = 1;
        LOG("[trace] %s %x %s (%x, %x) ...", self ? class_name(obj_class(self)) : "nil", self, sel_name(sel), a2, a3);
    }
    if (!self) { c->r[0] = 0; c->r[1] = 0; return; }
    u32 cls = start_cls ? start_cls : obj_class(self);
    class_init(cls_is_meta(cls) ? self : cls);
    u32 imp = lookup_imp(cls, sel);
    if (!imp) { report_missing(cls, sel, cls_is_meta(cls)); c->r[0] = 0; c->r[1] = 0; return; }
    c->r[self_reg] = self;
    int traced = trace_sel && (sel == trace_sel || trace_sel == 0xFFFFFFFFu) && LOG_TRACE_PENDING;
    u32 dest = self_reg == 1 ? c->r[0] : 0;
    call_addr(c, imp);
    if (traced && dest) { float f[2]; memcpy(f, gptr(dest), 8); LOG("[trace]   ... returned struct (%d, %d)", (int)f[0], (int)f[1]); }
    else if (traced) LOG("[trace]   ... returned %x", c->r[0]);
}
void I__objc_msgSend(Cpu *c) { send(c, c->r[0], c->r[1], 0, 0); }
void I__objc_msgSend_stret(Cpu *c) {           /* r0 = where the struct goes, r1 = self, r2 = _cmd */
    if (!c->r[1]) { return; }                  /* (nil: the struct is left as it was) */
    send(c, c->r[1], c->r[2], 0, 1);
}
void I__objc_msgSendSuper2(Cpu *c) {           /* r0 = struct { receiver, class whose super to start at } */
    u32 s = c->r[0];
    send(c, MR32(s), c->r[1], class_super(MR32(s + 4)), 0);
}
void I__objc_setProperty(Cpu *c) {             /* (self, _cmd, ptrdiff_t offset, id value, BOOL atomic, BOOL copy) */
    u32 self = c->r[0], off = c->r[2], v = c->r[3], copy = arg(c, 5) & 0xFF;
    u32 old = MR32(self + off);
    if (v) v = copy ? msg(v, "copy") : obj_retain(v);
    MW32(self + off, v);
    if (old) obj_release(old);
}
void I__objc_copyStruct(Cpu *c) { memmove(gptr(c->r[0]), gptr(c->r[1]), c->r[2]); }
void I__objc_sync_enter(Cpu *c) { c->r[0] = 0; }
void I__objc_sync_exit(Cpu *c) { c->r[0] = 0; }
void I__objc_enumerationMutation(Cpu *c) { fatal("a collection changed while it was being gone through (%x)", c->r[0]); }
