/* foundation.c - the Foundation classes the program uses: NSObject, strings, numbers, arrays,
 * dictionaries, sets, autorelease pools, bundle, user defaults, dates.
 * Each class keeps its data on the C side (native_data) except constant strings, whose layout
 * the compiler fixed: { isa, flags, const char *chars, u32 length }. */
#include "objc.h"

u32 gstatic(u32 n);
void obj_dispose(u32 obj);
void pool_push(u32 g); void pool_pop(u32 g);
u32 sel_intern(const char *name);

/* ================================================================ NSObject */
static void NSObject_alloc(Cpu *c) { ret(c, obj_alloc(SELF)); }
static void NSObject_new(Cpu *c) { u32 o = obj_alloc(SELF); ret(c, msg(o, "init")); }
static void NSObject_init(Cpu *c) { ret(c, SELF); }
static void NSObject_retain(Cpu *c) { ret(c, obj_retain(SELF)); }
static void NSObject_release(Cpu *c) { obj_release(SELF); }
static void NSObject_autorelease(Cpu *c) { ret(c, obj_autorelease(SELF)); }
static void NSObject_retainCount(Cpu *c) { ret(c, retain_count(SELF)); }
static void NSObject_dealloc(Cpu *c) { obj_dispose(SELF); }
static void NSObject_class(Cpu *c) { ret(c, obj_class(SELF)); }
static void NSObject_cclass(Cpu *c) { ret(c, SELF); }          /* +class: the class itself */
static void NSObject_superclass(Cpu *c) { ret(c, class_super(obj_class(SELF))); }
static void NSObject_self(Cpu *c) { ret(c, SELF); }
static void NSObject_isKindOfClass(Cpu *c) { ret(c, is_kind_of(SELF, ARG(0))); }
static void NSObject_isMemberOfClass(Cpu *c) { ret(c, obj_class(SELF) == ARG(0)); }
static void NSObject_respondsToSelector(Cpu *c) { ret(c, lookup_imp(obj_class(SELF), ARG(0)) != 0); }
static void NSObject_instancesRespond(Cpu *c) { ret(c, lookup_imp(SELF, ARG(0)) != 0); }
static void NSObject_isEqual(Cpu *c) { ret(c, SELF == ARG(0)); }
static void NSObject_hash(Cpu *c) { ret(c, SELF >> 2); }
static void NSObject_performSelector(Cpu *c) { u32 a[1] = { 0 }; ret(c, msgv(SELF, ARG(0), 0, a)); }
static void NSObject_performSelector1(Cpu *c) { u32 a[1] = { ARG(1) }; ret(c, msgv(SELF, ARG(0), 1, a)); }
static void NSObject_performSelector2(Cpu *c) { u32 a[2] = { ARG(1), ARG(2) }; ret(c, msgv(SELF, ARG(0), 2, a)); }
/* performSelectorOnMainThread:withObject:waitUntilDone: - everything is the main thread here */
static void NSObject_performOnMain(Cpu *c) { u32 a[1] = { ARG(1) }; msgv(SELF, ARG(0), 1, a); }
static void NSObject_copy(Cpu *c) { ret(c, msg(SELF, "copyWithZone:", 0)); }
static void NSObject_mutableCopy(Cpu *c) { ret(c, msg(SELF, "mutableCopyWithZone:", 0)); }
static void NSObject_description(Cpu *c);
static void NSObject_zone(Cpu *c) { ret(c, 0); }
static void NSObject_conformsTo(Cpu *c) { ret(c, 0); }

/* ================================================================ strings
 * Our NSString objects hold a C string (UTF-8) on the C side; constant strings point at theirs. */
typedef struct { char *s; u32 len; } Str;
static u32 string_class(void) { static u32 k; if (!k) k = class_named("NSString"); return k; }
static u32 const_class(void) { static u32 k; if (!k) k = class_named("NSConstantString"); return k; }

/* Constant strings with non-ASCII text (Japanese, accented letters) are UTF-16 in the program (flag 0x10:
   __ustring). They are converted to UTF-8 the first time they are read, and kept (by address). */
static struct { u32 o; Str *s; } u16cache[2048];
static Str *const_utf16(u32 o) {
    u32 h = (o >> 4) & 2047;
    while (u16cache[h].o && u16cache[h].o != o) h = (h + 1) & 2047;
    if (u16cache[h].o == o) return u16cache[h].s;
    u32 p = MR32(o + 8), n = MR32(o + 12);
    char *out = hmalloc(n * 3 + 1); u32 k = 0;
    for (u32 i = 0; i < n; i++) {
        u32 ch = MR16(p + 2 * i);
        if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < n) { u32 lo = MR16(p + 2 * i + 2); if (lo >= 0xDC00 && lo < 0xE000) { ch = 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00); i++; } }
        if (ch < 0x80) out[k++] = (char)ch;
        else if (ch < 0x800) { out[k++] = (char)(0xC0 | (ch >> 6)); out[k++] = (char)(0x80 | (ch & 63)); }
        else if (ch < 0x10000) { out[k++] = (char)(0xE0 | (ch >> 12)); out[k++] = (char)(0x80 | ((ch >> 6) & 63)); out[k++] = (char)(0x80 | (ch & 63)); }
        else { out[k++] = (char)(0xF0 | (ch >> 18)); out[k++] = (char)(0x80 | ((ch >> 12) & 63)); out[k++] = (char)(0x80 | ((ch >> 6) & 63)); out[k++] = (char)(0x80 | (ch & 63)); }
    }
    out[k] = 0;
    Str *s = hmalloc(sizeof(Str)); s->s = out; s->len = k;
    u16cache[h].o = o; u16cache[h].s = s;
    return s;
}
#define CONST_UTF16(o) (MR32((o) + 4) & 0x10)
const char *nsstr(u32 o) {                     /* the characters of any of our string objects (UTF-8) */
    if (!o) return 0;
    if (obj_class(o) == const_class()) return CONST_UTF16(o) ? const_utf16(o)->s : gptr(MR32(o + 8));
    Str *s = native_data(o);
    return s ? s->s : "";
}
u32 nsstr_len(u32 o) {
    if (obj_class(o) == const_class()) return CONST_UTF16(o) ? const_utf16(o)->len : MR32(o + 12);
    Str *s = native_data(o); return s ? s->len : 0;
}
static Str *str_new(const char *p, u32 n) {
    Str *s = hmalloc(sizeof(Str));             /* (host memory for strings is not freed - see dealloc) */
    s->s = hmalloc(n + 1); memcpy(s->s, p, n); s->s[n] = 0; s->len = n;
    return s;
}
u32 new_nsstring_len(const char *p, u32 n, int mutable_) {
    u32 o = obj_alloc(mutable_ ? class_named("NSMutableString") : string_class());
    set_native_data(o, str_new(p, n));
    return o;
}
u32 new_nsstring(const char *p) { return new_nsstring_len(p, (u32)strlen(p), 0); }
u32 make_nsstring(const char *p) {             /* a constant string (static, never freed) */
    u32 n = (u32)strlen(p), o = gstatic(16), chars = gstatic(n + 1);
    memcpy(gptr(chars), p, n + 1);
    MW32(o, const_class()); MW32(o + 4, 0x7C8); MW32(o + 8, chars); MW32(o + 12, n);
    return o;
}
static void NSString_dealloc(Cpu *c) { set_native_data(SELF, 0); obj_dispose(SELF); }
static void NSString_UTF8String(Cpu *c) {      /* a C string the program may keep until the pool drains */
    const char *s = nsstr(SELF);
    if (obj_class(SELF) == const_class() && !CONST_UTF16(SELF)) { ret(c, MR32(SELF + 8)); return; }   /* (UTF-16 constants: a UTF-8 copy, below) */
    u32 n = (u32)strlen(s), a = gmalloc(n + 1);
    memcpy(gptr(a), s, n + 1);
    /* free it later with the autorelease pool: wrap it in an NSData that owns it */
    extern u32 data_owning(u32 bytes, u32 len);
    obj_autorelease(data_owning(a, n + 1));
    ret(c, a);
}
static void NSString_length(Cpu *c) {
    /* (UTF-16 length; the program's strings are ASCII so bytes = characters) */
    ret(c, nsstr_len(SELF));
}
static void NSString_stringWithUTF8String(Cpu *c) { ret(c, obj_autorelease(new_nsstring(gptr(ARG(0))))); }
static void NSString_initWithUTF8String(Cpu *c) { u32 o = SELF; set_native_data(o, str_new(gptr(ARG(0)), gstrlen(ARG(0)))); ret(c, o); }
/* C strings in another encoding (the game's Japanese text: Shift-JIS, encoding 8): the browser decodes them
   (js_decode_text -> UTF-8). ASCII (1) and UTF-8 (4) are kept as they are. */
WASM_IMPORT(js_decode_text) int js_decode_text(int enc, const u8 *src, int len, char *out, int cap);
static Str *str_from_enc(u32 p, u32 enc) {
    u32 n = gstrlen(p);
    if (enc == 1 || enc == 4 || n == 0) return str_new(gptr(p), n);
    int ascii = 1; for (u32 i = 0; i < n; i++) if (MR8(p + i) & 0x80) { ascii = 0; break; }
    if (ascii) return str_new(gptr(p), n);
    char *out = hmalloc(n * 3 + 4);
    int m = js_decode_text((int)enc, gptr(p), (int)n, out, (int)(n * 3 + 4));
    return m >= 0 ? str_new(out, (u32)m) : str_new(gptr(p), n);
}
static void NSString_stringWithCStringEnc(Cpu *c) { u32 o = obj_alloc(SELF); set_native_data(o, str_from_enc(ARG(0), ARG(1))); ret(c, obj_autorelease(o)); }
static void NSString_initWithCStringEnc(Cpu *c) { set_native_data(SELF, str_from_enc(ARG(0), ARG(1))); ret(c, SELF); }
static void NSString_stringWithString(Cpu *c) { ret(c, obj_autorelease(new_nsstring(nsstr(ARG(0)) ? nsstr(ARG(0)) : ""))); }
static void NSString_init(Cpu *c) { set_native_data(SELF, str_new("", 0)); ret(c, SELF); }
static void NSString_string(Cpu *c) { ret(c, obj_autorelease(new_nsstring_len("", 0, SELF == class_named("NSMutableString")))); }
static void NSString_copy(Cpu *c) { if (obj_class(SELF) == const_class()) { ret(c, SELF); return; } ret(c, new_nsstring(nsstr(SELF))); }
static void NSString_mutableCopy(Cpu *c) { const char *s = nsstr(SELF); ret(c, new_nsstring_len(s, (u32)strlen(s), 1)); }
static void NSString_isEqualToString(Cpu *c) { const char *a = nsstr(SELF), *b = nsstr(ARG(0)); ret(c, a && b && !strcmp(a, b)); }
static void NSString_isEqual(Cpu *c) { u32 o = ARG(0); ret(c, o && (obj_class(o) == const_class() || is_kind_of(o, string_class())) && !strcmp(nsstr(SELF), nsstr(o))); }
static void NSString_hash(Cpu *c) { u32 h = 0; for (const char *p = nsstr(SELF); *p; p++) h = h * 31 + (u8)*p; ret(c, h); }
static void NSString_description(Cpu *c) { ret(c, SELF); }
static void NSString_intValue(Cpu *c) { const char *p = nsstr(SELF); int neg = 0, v = 0; while (*p == ' ') p++; if (*p == '-') neg = 1, p++; else if (*p == '+') p++; while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0'); ret(c, (u32)(neg ? -v : v)); }
static double parse_double(const char *p) {
    double v = 0, sc = 1; int neg = 0; while (*p == ' ') p++;
    if (*p == '-') neg = 1, p++; else if (*p == '+') p++;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (*p == '.') { p++; while (*p >= '0' && *p <= '9') { sc /= 10; v += (*p++ - '0') * sc; } }
    return neg ? -v : v;
}
static void NSString_floatValue(Cpu *c) { retf(c, (float)parse_double(nsstr(SELF))); }
static void NSString_characterAtIndex(Cpu *c) { const char *s = nsstr(SELF); u32 i = ARG(0); ret(c, i < strlen(s) ? (u8)s[i] : 0); }
static void NSString_lowercase(Cpu *c) { const char *s = nsstr(SELF); u32 n = (u32)strlen(s); char *b = hmalloc(n + 1); for (u32 i = 0; i <= n; i++) b[i] = (s[i] >= 'A' && s[i] <= 'Z') ? s[i] + 32 : s[i]; ret(c, obj_autorelease(new_nsstring(b))); }
static void NSString_appendString(Cpu *c) {      /* NSMutableString */
    Str *s = native_data(SELF); const char *b = nsstr(ARG(0));
    if (!s || !b) return;
    u32 n = (u32)strlen(b); char *p = hmalloc(s->len + n + 1);
    memcpy(p, s->s, s->len); memcpy(p + s->len, b, n + 1); s->s = p; s->len += n;
}
static void NSString_stringByAppendingString(Cpu *c) {
    const char *a = nsstr(SELF), *b = nsstr(ARG(0)); u32 na = (u32)strlen(a), nb = b ? (u32)strlen(b) : 0;
    char *p = hmalloc(na + nb + 1); memcpy(p, a, na); if (nb) memcpy(p + na, b, nb); p[na + nb] = 0;
    ret(c, obj_autorelease(new_nsstring_len(p, na + nb, 0)));
}
static void NSString_stringByAppendingPathComponent(Cpu *c) {
    const char *a = nsstr(SELF), *b = nsstr(ARG(0)); u32 na = (u32)strlen(a), nb = (u32)strlen(b);
    char *p = hmalloc(na + nb + 2); memcpy(p, a, na); u32 k = na;
    if (k && p[k - 1] != '/') p[k++] = '/';
    memcpy(p + k, b, nb); p[k + nb] = 0;
    ret(c, obj_autorelease(new_nsstring(p)));
}
static void NSString_getCString(Cpu *c) {        /* getCString:maxLength:encoding: */
    const char *s = nsstr(SELF); u32 dst = ARG(0), max = ARG(1), n = (u32)strlen(s);
    if (n + 1 > max) { ret(c, 0); return; }
    memcpy(gptr(dst), s, n + 1); ret(c, 1);
}
static void NSString_cStringUsingEncoding(Cpu *c) { NSString_UTF8String(c); }
static void NSString_pathExtension(Cpu *c) { const char *s = nsstr(SELF), *d = 0; for (const char *p = s; *p; p++) { if (*p == '.') d = p + 1; if (*p == '/') d = 0; } ret(c, obj_autorelease(new_nsstring(d ? d : ""))); }
static void NSString_stringByDeletingPathExtension(Cpu *c) { const char *s = nsstr(SELF); int cut = -1; for (int i = 0; s[i]; i++) { if (s[i] == '.') cut = i; if (s[i] == '/') cut = -1; } ret(c, obj_autorelease(new_nsstring_len(s, cut < 0 ? (u32)strlen(s) : (u32)cut, 0))); }

static void NSString_stringByDeletingLastPathComponent(Cpu *c) { const char *s = nsstr(SELF); int cut = -1; for (int i = 0; s[i]; i++) if (s[i] == '/' && s[i + 1]) cut = i; ret(c, obj_autorelease(new_nsstring_len(s, cut < 0 ? 0 : (cut == 0 ? 1 : (u32)cut), 0))); }
static void NSString_lastPathComponent(Cpu *c) { const char *s = nsstr(SELF), *l = s; for (const char *p = s; *p; p++) if (*p == '/' && p[1]) l = p + 1; ret(c, obj_autorelease(new_nsstring(l))); }

/* stringWithFormat: / initWithFormat: - the program's formats are printf-style plus %@ */
u32 format_guest(const char *fmt, Cpu *c, int first_arg, char *out, u32 max);   /* libc.c */
static void NSString_stringWithFormat(Cpu *c) {
    char b[4096]; format_guest(nsstr(ARG(0)), c, 3, b, sizeof b);
    ret(c, obj_autorelease(new_nsstring(b)));
}
static void NSString_initWithFormat(Cpu *c) {
    char b[4096]; format_guest(nsstr(ARG(0)), c, 3, b, sizeof b);
    set_native_data(SELF, str_new(b, (u32)strlen(b))); ret(c, SELF);
}
static void NSString_appendFormat(Cpu *c) {
    char b[4096]; format_guest(nsstr(ARG(0)), c, 3, b, sizeof b);
    Str *s = native_data(SELF); if (!s) return;
    u32 n = (u32)strlen(b); char *p = hmalloc(s->len + n + 1); memcpy(p, s->s, s->len); memcpy(p + s->len, b, n + 1); s->s = p; s->len += n;
}

/* ================================================================ NSData (owns a malloc'd block) */
typedef struct { u32 bytes, len; int owns; } Data;
u32 data_owning(u32 bytes, u32 len) {
    u32 o = obj_alloc(class_named("NSData"));
    Data *d = hmalloc(sizeof(Data)); d->bytes = bytes; d->len = len; d->owns = 1;
    set_native_data(o, d); return o;
}
static void NSData_dealloc(Cpu *c) { Data *d = native_data(SELF); if (d && d->owns) gfree(d->bytes); set_native_data(SELF, 0); obj_dispose(SELF); }
static void NSData_bytes(Cpu *c) { Data *d = native_data(SELF); ret(c, d ? d->bytes : 0); }
static void NSData_length(Cpu *c) { Data *d = native_data(SELF); ret(c, d ? d->len : 0); }
int vfs_read_all(const char *path, u32 *bytes, u32 *len);   /* libc.c */
static void NSData_dataWithContentsOfFile(Cpu *c) {
    u32 b, n;
    if (!vfs_read_all(nsstr(ARG(0)), &b, &n)) { ret(c, 0); return; }
    ret(c, obj_autorelease(data_owning(b, n)));
}

/* ================================================================ NSAutoreleasePool */
static void Pool_alloc(Cpu *c) { u32 o = obj_alloc(SELF); ret(c, o); }
static void Pool_init(Cpu *c) { pool_push(SELF); ret(c, SELF); }
static void Pool_release(Cpu *c) { pool_pop(SELF); obj_dispose(SELF); }
static void Pool_addObject(Cpu *c) { obj_autorelease(ARG(0)); }

/* ================================================================ NSNumber */
typedef struct { double d; s64 i; int is_float; } Num;
static u32 num_new(double d, s64 i, int f) { u32 o = obj_alloc(class_named("NSNumber")); Num *n = hmalloc(sizeof(Num)); n->d = d; n->i = i; n->is_float = f; set_native_data(o, n); return obj_autorelease(o); }
static void NSNumber_numberWithInt(Cpu *c) { s32 v = (s32)ARG(0); ret(c, num_new(v, v, 0)); }
static void NSNumber_numberWithBool(Cpu *c) { u32 v = ARG(0) & 0xFF; ret(c, num_new(v, v, 0)); }
static void NSNumber_numberWithFloat(Cpu *c) { float v = ARGF(0); ret(c, num_new(v, (s64)v, 1)); }
static void NSNumber_intValue(Cpu *c) { Num *n = native_data(SELF); ret(c, n ? (u32)(n->is_float ? (s32)n->d : (s32)n->i) : 0); }
static void NSNumber_floatValue(Cpu *c) { Num *n = native_data(SELF); retf(c, n ? (float)(n->is_float ? n->d : (double)n->i) : 0); }
static void NSNumber_isEqual(Cpu *c) {
    Num *a = native_data(SELF), *b = native_data(ARG(0));
    if (!a || !b || !is_kind_of(ARG(0), class_named("NSNumber"))) { ret(c, SELF == ARG(0)); return; }
    ret(c, a->is_float || b->is_float ? (a->is_float ? a->d : (double)a->i) == (b->is_float ? b->d : (double)b->i) : a->i == b->i);
}
static void NSNumber_hash(Cpu *c) { Num *n = native_data(SELF); ret(c, n ? (u32)(n->is_float ? (s64)n->d : n->i) : 0); }
static void NSNumber_compare(Cpu *c) { Num *a = native_data(SELF), *b = native_data(ARG(0)); double x = a ? (a->is_float ? a->d : (double)a->i) : 0, y = b ? (b->is_float ? b->d : (double)b->i) : 0; ret(c, x < y ? (u32)-1 : x > y ? 1 : 0); }
static void NSNumber_description(Cpu *c) { Num *n = native_data(SELF); char b[48]; extern int hfmt_s(char *, int, const char *, ...); if (n && n->is_float) hfmt_s(b, sizeof b, "%g", n->d); else hfmt_s(b, sizeof b, "%lld", n ? n->i : 0); ret(c, obj_autorelease(new_nsstring(b))); }
static void NSNumber_boolValue(Cpu *c) { Num *n = native_data(SELF); ret(c, n ? (n->is_float ? n->d != 0 : n->i != 0) : 0); }

/* ================================================================ collections: one C array of objects */
typedef struct { u32 *a; u32 n, cap; u32 *keys; } Coll;      /* keys: dictionaries */
static Coll *coll(u32 o) { Coll *k = native_data(o); if (!k) { k = hcalloc(sizeof(Coll)); set_native_data(o, k); } return k; }
static void coll_add(Coll *k, u32 v, u32 key) {
    if (k->n == k->cap) {
        u32 nc = k->cap ? k->cap * 2 : 8; u32 *na = hmalloc(nc * 4), *nk = hmalloc(nc * 4);
        if (k->n) { memcpy(na, k->a, k->n * 4); if (k->keys) memcpy(nk, k->keys, k->n * 4); }
        k->a = na; k->keys = nk; k->cap = nc;
    }
    k->a[k->n] = v; k->keys[k->n] = key; k->n++;
}
static void coll_dealloc(Cpu *c) { Coll *k = native_data(SELF); if (k) for (u32 i = 0; i < k->n; i++) { obj_release(k->a[i]); if (k->keys[i]) obj_release(k->keys[i]); } set_native_data(SELF, 0); obj_dispose(SELF); }
static void Array_init(Cpu *c) { coll(SELF); ret(c, SELF); }
static void Array_count(Cpu *c) { ret(c, coll(SELF)->n); }
static void Array_objectAtIndex(Cpu *c) { Coll *k = coll(SELF); u32 i = ARG(0); if (i >= k->n) fatal("objectAtIndex: %u of %u", i, k->n); ret(c, k->a[i]); }
static void Array_addObject(Cpu *c) { coll_add(coll(SELF), obj_retain(ARG(0)), 0); }
static void Array_removeAllObjects(Cpu *c) { Coll *k = coll(SELF); u32 n = k->n; k->n = 0; for (u32 i = 0; i < n; i++) obj_release(k->a[i]); }
static void Array_removeObjectAtIndex(Cpu *c) { Coll *k = coll(SELF); u32 i = ARG(0); if (i >= k->n) return; u32 o = k->a[i]; memmove(k->a + i, k->a + i + 1, (k->n - i - 1) * 4); k->n--; obj_release(o); }
static void Array_removeObject(Cpu *c) { Coll *k = coll(SELF); u32 o = ARG(0); for (u32 i = 0; i < k->n;) { if (k->a[i] == o || msg(k->a[i], "isEqual:", o)) { memmove(k->a + i, k->a + i + 1, (k->n - i - 1) * 4); k->n--; obj_release(o); } else i++; } }
static void Array_containsObject(Cpu *c) { Coll *k = coll(SELF); u32 o = ARG(0); for (u32 i = 0; i < k->n; i++) if (k->a[i] == o || msg(k->a[i], "isEqual:", o)) { ret(c, 1); return; } ret(c, 0); }
static void Array_indexOfObject(Cpu *c) { Coll *k = coll(SELF); u32 o = ARG(0); for (u32 i = 0; i < k->n; i++) if (k->a[i] == o || msg(k->a[i], "isEqual:", o)) { ret(c, i); return; } ret(c, 0x7FFFFFFF); }
static void Array_lastObject(Cpu *c) { Coll *k = coll(SELF); ret(c, k->n ? k->a[k->n - 1] : 0); }
static void Array_insertObjectAtIndex(Cpu *c) { Coll *k = coll(SELF); u32 o = obj_retain(ARG(0)), i = ARG(1); coll_add(k, 0, 0); if (i > k->n - 1) i = k->n - 1; memmove(k->a + i + 1, k->a + i, (k->n - 1 - i) * 4); k->a[i] = o; }
static void Array_array(Cpu *c) { u32 o = obj_alloc(SELF); coll(o); ret(c, obj_autorelease(o)); }
static void Array_arrayWithCapacity(Cpu *c) { Array_array(c); }
static void Array_initWithCapacity(Cpu *c) { coll(SELF); ret(c, SELF); }
static void Array_arrayWithObjects(Cpu *c) { u32 o = obj_alloc(SELF); Coll *k = coll(o); for (int i = 0;; i++) { u32 v = ARG(i); if (!v) break; coll_add(k, obj_retain(v), 0); } ret(c, obj_autorelease(o)); }
static void Array_initWithObjects(Cpu *c) { Coll *k = coll(SELF); for (int i = 0;; i++) { u32 v = ARG(i); if (!v) break; coll_add(k, obj_retain(v), 0); } ret(c, SELF); }
static void Array_arrayWithArray(Cpu *c) { u32 o = obj_alloc(SELF); Coll *k = coll(o), *s = coll(ARG(0)); for (u32 i = 0; i < s->n; i++) coll_add(k, obj_retain(s->a[i]), 0); ret(c, obj_autorelease(o)); }
static void Array_copy(Cpu *c) { u32 o = obj_alloc(class_named("NSArray")); Coll *k = coll(o), *s = coll(SELF); for (u32 i = 0; i < s->n; i++) coll_add(k, obj_retain(s->a[i]), 0); ret(c, o); }
static void Array_mutableCopy(Cpu *c) { u32 o = obj_alloc(class_named("NSMutableArray")); Coll *k = coll(o), *s = coll(SELF); for (u32 i = 0; i < s->n; i++) coll_add(k, obj_retain(s->a[i]), 0); ret(c, o); }
/* fast enumeration: countByEnumeratingWithState:objects:count:  state = { state, itemsPtr, mutationsPtr, extra[5] } */
static void Coll_enumerate(Cpu *c) {
    Coll *k = coll(SELF); u32 st = ARG(0), buf = ARG(1), max = ARG(2), pos = MR32(st);
    if (!pos) { u32 mut = gstatic(4); static u32 mutations; if (!mutations) mutations = mut; MW32(st + 8, mutations); }
    u32 n = 0;
    while (pos < k->n && n < max) { MW32(buf + 4 * n, k->keys && k->keys[pos] && obj_class(SELF) != class_named("NSArray") && obj_class(SELF) != class_named("NSMutableArray") && obj_class(SELF) != class_named("NSSet") && obj_class(SELF) != class_named("NSMutableSet") ? k->keys[pos] : k->a[pos]); pos++; n++; }
    MW32(st, pos); MW32(st + 4, buf);
    ret(c, n);
}
static void Array_objectEnumerator(Cpu *c);

/* dictionaries (keys compared with isEqual:) */
static int dict_find(Coll *k, u32 key) { for (u32 i = 0; i < k->n; i++) if (k->keys[i] == key || msg(k->keys[i], "isEqual:", key)) return (int)i; return -1; }
static void Dict_objectForKey(Cpu *c) { Coll *k = coll(SELF); int i = dict_find(k, ARG(0)); ret(c, i < 0 ? 0 : k->a[i]); }
static void Dict_setObjectForKey(Cpu *c) {
    Coll *k = coll(SELF); u32 v = obj_retain(ARG(0)), key = ARG(1); int i = dict_find(k, key);
    if (i >= 0) { u32 old = k->a[i]; k->a[i] = v; obj_release(old); return; }
    coll_add(k, v, msg(key, "copy"));
}
static void Dict_removeObjectForKey(Cpu *c) { Coll *k = coll(SELF); int i = dict_find(k, ARG(0)); if (i < 0) return; u32 v = k->a[i], key = k->keys[i]; memmove(k->a + i, k->a + i + 1, (k->n - (u32)i - 1) * 4); memmove(k->keys + i, k->keys + i + 1, (k->n - (u32)i - 1) * 4); k->n--; obj_release(v); obj_release(key); }
static void Dict_dictionary(Cpu *c) { u32 o = obj_alloc(SELF); coll(o); ret(c, obj_autorelease(o)); }
static void Dict_allKeys(Cpu *c) { Coll *k = coll(SELF); u32 o = obj_alloc(class_named("NSArray")); Coll *a = coll(o); for (u32 i = 0; i < k->n; i++) coll_add(a, obj_retain(k->keys[i]), 0); ret(c, obj_autorelease(o)); }
static void Dict_allValues(Cpu *c) { Coll *k = coll(SELF); u32 o = obj_alloc(class_named("NSArray")); Coll *a = coll(o); for (u32 i = 0; i < k->n; i++) coll_add(a, obj_retain(k->a[i]), 0); ret(c, obj_autorelease(o)); }
static void Dict_dictionaryWithObjectsAndKeys(Cpu *c) { u32 o = obj_alloc(SELF); Coll *k = coll(o); for (int i = 0;; i += 2) { u32 v = ARG(i); if (!v) break; coll_add(k, obj_retain(v), msg(ARG(i + 1), "copy")); } ret(c, obj_autorelease(o)); }
static void Dict_initWithObjectsAndKeys(Cpu *c) { Coll *k = coll(SELF); for (int i = 0;; i += 2) { u32 v = ARG(i); if (!v) break; coll_add(k, obj_retain(v), msg(ARG(i + 1), "copy")); } ret(c, SELF); }
static void Dict_dictionaryWithObjectForKey(Cpu *c) { u32 o = obj_alloc(SELF); coll_add(coll(o), obj_retain(ARG(0)), msg(ARG(1), "copy")); ret(c, obj_autorelease(o)); }

/* sets */
static void Set_addObject(Cpu *c) { Coll *k = coll(SELF); u32 o = ARG(0); for (u32 i = 0; i < k->n; i++) if (k->a[i] == o || msg(k->a[i], "isEqual:", o)) return; coll_add(k, obj_retain(o), 0); }
static void Set_anyObject(Cpu *c) { Coll *k = coll(SELF); ret(c, k->n ? k->a[0] : 0); }
static void Set_allObjects(Cpu *c) { Dict_allValues(c); }
static void Set_set(Cpu *c) { Dict_dictionary(c); }
static void Set_setWithObject(Cpu *c) { u32 o = obj_alloc(SELF); coll_add(coll(o), obj_retain(ARG(0)), 0); ret(c, obj_autorelease(o)); }
u32 make_set(const u32 *objs, int n) {            /* for UIKit touches: an autoreleased NSSet */
    u32 o = obj_alloc(class_named("NSSet")); Coll *k = coll(o);
    for (int i = 0; i < n; i++) coll_add(k, obj_retain(objs[i]), 0);
    return obj_autorelease(o);
}

/* ================================================================ NSBundle (the app's folder in the virtual file system: "/app") */
static void Bundle_mainBundle(Cpu *c) { static u32 b; if (!b) { b = obj_alloc(SELF); obj_retain(b); } ret(c, b); }
static void Bundle_bundlePath(Cpu *c) { ret(c, make_nsstring("/app")); }
static void Bundle_resourcePath(Cpu *c) { ret(c, make_nsstring("/app")); }
int vfs_exists(const char *path);
static void Bundle_pathForResource(Cpu *c) {       /* pathForResource:ofType: */
    const char *n = nsstr(ARG(0)), *t = ARG(1) ? nsstr(ARG(1)) : 0; char p[512];
    if (t && *t) { char b[512]; int k = 0; const char *q = "/app/"; while (*q) b[k++] = *q++; for (q = n; *q && k < 500; q++) b[k++] = *q; b[k++] = '.'; for (q = t; *q && k < 510; q++) b[k++] = *q; b[k] = 0; memcpy(p, b, (u32)k + 1); }
    else { int k = 0; const char *q = "/app/"; while (*q) p[k++] = *q++; for (q = n; *q && k < 510; q++) p[k++] = *q; p[k] = 0; }
    if (!vfs_exists(p)) { LOG("[bundle] no resource %s", p); ret(c, 0); return; }
    ret(c, obj_autorelease(new_nsstring(p)));
}
static void Bundle_infoDictionary(Cpu *c) { static u32 d; if (!d) { d = obj_alloc(class_named("NSDictionary")); obj_retain(d); coll_add(coll(d), make_nsstring("1.1.5"), make_nsstring("CFBundleVersion")); } ret(c, d); }
static void Bundle_objectForInfoDictionaryKey(Cpu *c) { const char *k = nsstr(ARG(0)); ret(c, k && !strcmp(k, "CFBundleVersion") ? make_nsstring("1.1.5") : 0); }

/* ================================================================ NSUserDefaults: kept in the browser (localStorage) by the page */
WASM_IMPORT(js_pref_get) int js_pref_get(const char *key, char *out, int max);
WASM_IMPORT(js_pref_set) void js_pref_set(const char *key, const char *val);
static void Defaults_standard(Cpu *c) { static u32 d; if (!d) { d = obj_alloc(SELF); obj_retain(d); } ret(c, d); }
static void Defaults_integerForKey(Cpu *c) { char b[64]; ret(c, js_pref_get(nsstr(ARG(0)), b, 64) > 0 ? (u32)(int)parse_double(b) : 0); }
static void Defaults_boolForKey(Cpu *c) { Defaults_integerForKey(c); c->r[0] = c->r[0] != 0; }
static void Defaults_floatForKey(Cpu *c) { char b[64]; retf(c, js_pref_get(nsstr(ARG(0)), b, 64) > 0 ? (float)parse_double(b) : 0); }
static void Defaults_setInteger(Cpu *c) { char b[32]; logf_(""); extern int hfmt_s(char *, int, const char *, ...); hfmt_s(b, 32, "%d", (int)ARG(0)); js_pref_set(nsstr(ARG(1)), b); }
static void Defaults_setBool(Cpu *c) { js_pref_set(nsstr(ARG(1)), (ARG(0) & 0xFF) ? "1" : "0"); }
static void Defaults_setFloat(Cpu *c) { char b[32]; extern int hfmt_s(char *, int, const char *, ...); hfmt_s(b, 32, "%.6f", (double)ARGF(0)); js_pref_set(nsstr(ARG(1)), b); }
static void Defaults_objectForKey(Cpu *c) { char b[1024]; ret(c, js_pref_get(nsstr(ARG(0)), b, 1024) > 0 ? obj_autorelease(new_nsstring(b)) : 0); }
static void Defaults_setObject(Cpu *c) { u32 v = ARG(0); if (!v) { js_pref_set(nsstr(ARG(1)), 0); return; } const char *s = nsstr(msg(v, "description")); js_pref_set(nsstr(ARG(1)), s ? s : ""); }
static void Defaults_synchronize(Cpu *c) { ret(c, 1); }
static void Defaults_dataForKey(Cpu *c) {
    /* binary data is stored hex-encoded */
    static char b[65536]; int n = js_pref_get(nsstr(ARG(0)), b, sizeof b);
    if (n <= 0) { ret(c, 0); return; }
    u32 len = (u32)n / 2, a = gmalloc(len ? len : 1);
    for (u32 i = 0; i < len; i++) { int h = b[2 * i], l = b[2 * i + 1]; h = h <= '9' ? h - '0' : h - 'a' + 10; l = l <= '9' ? l - '0' : l - 'a' + 10; MW8(a + i, h * 16 + l); }
    ret(c, obj_autorelease(data_owning(a, len)));
}
static void Defaults_setData(Cpu *c);

static void NSObject_description(Cpu *c) { char b[96]; extern int hfmt_s(char *, int, const char *, ...); hfmt_s(b, sizeof b, "<%s: %x>", class_name(obj_class(SELF)), SELF); ret(c, obj_autorelease(new_nsstring(b))); }

/* ================================================================ NSDate / NSThread / NSLock / misc */
/* NSDate keeps its moment (seconds since 1970) on the C side. Before, dates had no time at all, so
   timeIntervalSinceDate: was 0 for ever: the Standard Mode "before start" doors waited on it and never opened. */
typedef struct { double t; } DateData;
static double now_1970(void) { return js_wall() / 1000.0; }
static double date_t(u32 o) { DateData *d = o ? native_data(o) : 0; return d ? d->t : now_1970(); }
static u32 date_make(u32 cls, double t) { u32 o = obj_alloc(cls); DateData *d = hcalloc(sizeof(DateData)); d->t = t; set_native_data(o, d); return o; }
static void ret_double(Cpu *c, double v) { union { double d; u64 u; } x; x.d = v; ret64(c, x.u); }
static double arg_double(Cpu *c) { union { double d; u64 u; } x; x.u = (u64)c->r[2] | ((u64)c->r[3] << 32); return x.d; }   /* first double argument: r2:r3 (softfp) */
#define REF_1970 978307200.0                /* 2001-01-01 (the reference date) in seconds since 1970 */
static void Date_timeIntervalSince1970(Cpu *c) { ret_double(c, date_t(SELF)); }
static void Date_date(Cpu *c) { ret(c, obj_autorelease(date_make(SELF, now_1970()))); }
static void Date_dateIn(Cpu *c) { ret(c, obj_autorelease(date_make(SELF, now_1970() + arg_double(c)))); }       /* +dateWithTimeIntervalSinceNow: */
static void Date_init(Cpu *c) { DateData *d = hcalloc(sizeof(DateData)); d->t = now_1970(); set_native_data(SELF, d); ret(c, SELF); }
static void Date_sinceDate(Cpu *c) { ret_double(c, date_t(SELF) - date_t(ARG(0))); }                             /* -timeIntervalSinceDate: */
static void Date_sinceNow(Cpu *c) { ret_double(c, date_t(SELF) - now_1970()); }
static void Date_sinceRef(Cpu *c) { ret_double(c, date_t(SELF) - REF_1970); }
static void Date_classSinceRef(Cpu *c) { ret_double(c, now_1970() - REF_1970); }
static void Date_adding(Cpu *c) { ret(c, obj_autorelease(date_make(obj_class(SELF), date_t(SELF) + arg_double(c)))); }
static void Date_compare(Cpu *c) { double a = date_t(SELF), b = date_t(ARG(0)); ret(c, a < b ? (u32)-1 : a > b ? 1 : 0); }
static void Date_dealloc(Cpu *c) { set_native_data(SELF, 0); obj_dispose(SELF); }
static void Lock_lock(Cpu *c) { (void)c; }
static void Lock_tryLock(Cpu *c) { ret(c, 1); }
void thread_detach(u32 target, u32 sel, u32 arg_);   /* uikit.c: the game thread */
static void Thread_detach(Cpu *c) { thread_detach(ARG(1), ARG(0), ARG(2)); }    /* detachNewThreadSelector:toTarget:withObject: */
static void Thread_isMainThread(Cpu *c) { ret(c, 1); }
static void Thread_sleepForTimeInterval(Cpu *c) { (void)c; }
static void Thread_setThreadPriority(Cpu *c) { ret(c, 1); }
static void Notif_default(Cpu *c) { static u32 d; if (!d) { d = obj_alloc(SELF); obj_retain(d); } ret(c, d); }
static void Notif_addObserver(Cpu *c) { (void)c; }      /* (UIApplication notifications are sent straight to the delegate) */
static void Notif_removeObserver(Cpu *c) { (void)c; }
static void Assert_current(Cpu *c) { static u32 d; if (!d) { d = obj_alloc(SELF); obj_retain(d); } ret(c, d); }
static void Assert_handleFailure(Cpu *c) { LOG("[assert] %s", ARG(2) ? nsstr(ARG(2)) : "?"); }
static void NSException_raise(Cpu *c) { fatal("the game raised an exception: %s", ARG(0) ? nsstr(ARG(0)) : "?"); }
static void Scanner_scannerWithString(Cpu *c) { u32 o = obj_alloc(SELF); set_native_data(o, str_new(nsstr(ARG(0)), nsstr_len(ARG(0)))); MW32(o + 4, 0); ret(c, obj_autorelease(o)); }

void foundation_extra(void) {}
#define M(cls, k, sel, fn) { cls, k, sel, fn }
const NativeClass foundation_classes[] = {
    { "NSObject", 0, 4 },
    { "NSString", "NSObject", 4 }, { "NSMutableString", "NSString", 4 }, { "NSConstantString", "NSString", 16 },
    { "NSData", "NSObject", 4 }, { "NSMutableData", "NSData", 4 },
    { "NSAutoreleasePool", "NSObject", 4 }, { "NSNumber", "NSObject", 4 },
    { "NSArray", "NSObject", 4 }, { "NSMutableArray", "NSArray", 4 },
    { "NSDictionary", "NSObject", 4 }, { "NSMutableDictionary", "NSDictionary", 4 },
    { "NSSet", "NSObject", 4 }, { "NSMutableSet", "NSSet", 4 },
    { "NSBundle", "NSObject", 4 }, { "NSUserDefaults", "NSObject", 4 }, { "NSDate", "NSObject", 4 },
    { "NSThread", "NSObject", 4 }, { "NSLock", "NSObject", 4 }, { "NSNotificationCenter", "NSObject", 4 },
    { "NSAssertionHandler", "NSObject", 4 }, { "NSException", "NSObject", 4 }, { "NSScanner", "NSObject", 8 },
    { "NSCharacterSet", "NSObject", 4 }, { "NSURL", "NSObject", 4 },
};
const int foundation_nclasses = sizeof foundation_classes / sizeof foundation_classes[0];
const NativeMethod foundation_methods[] = {
    M("NSObject", '+', "alloc", NSObject_alloc), M("NSObject", '+', "allocWithZone:", NSObject_alloc), M("NSObject", '+', "new", NSObject_new),
    M("NSObject", '+', "class", NSObject_cclass), M("NSObject", '+', "self", NSObject_self), M("NSObject", '+', "initialize", NSObject_init),
    M("NSObject", '+', "instancesRespondToSelector:", NSObject_instancesRespond), M("NSObject", '+', "retain", NSObject_self), M("NSObject", '+', "release", NSObject_init),
    M("NSObject", '+', "autorelease", NSObject_self), M("NSObject", '+', "isKindOfClass:", NSObject_isKindOfClass), M("NSObject", '+', "respondsToSelector:", NSObject_respondsToSelector),
    M("NSObject", '-', "init", NSObject_init), M("NSObject", '-', "retain", NSObject_retain), M("NSObject", '-', "release", NSObject_release),
    M("NSObject", '-', "autorelease", NSObject_autorelease), M("NSObject", '-', "retainCount", NSObject_retainCount), M("NSObject", '-', "dealloc", NSObject_dealloc),
    M("NSObject", '-', "class", NSObject_class), M("NSObject", '-', "superclass", NSObject_superclass), M("NSObject", '-', "self", NSObject_self),
    M("NSObject", '-', "isKindOfClass:", NSObject_isKindOfClass), M("NSObject", '-', "isMemberOfClass:", NSObject_isMemberOfClass),
    M("NSObject", '-', "respondsToSelector:", NSObject_respondsToSelector), M("NSObject", '-', "isEqual:", NSObject_isEqual), M("NSObject", '-', "hash", NSObject_hash),
    M("NSObject", '-', "performSelector:", NSObject_performSelector), M("NSObject", '-', "performSelector:withObject:", NSObject_performSelector1),
    M("NSObject", '-', "performSelector:withObject:withObject:", NSObject_performSelector2),
    M("NSObject", '-', "performSelectorOnMainThread:withObject:waitUntilDone:", NSObject_performOnMain),
    M("NSObject", '-', "copy", NSObject_copy), M("NSObject", '-', "mutableCopy", NSObject_mutableCopy), M("NSObject", '-', "description", NSObject_description),
    M("NSObject", '-', "zone", NSObject_zone), M("NSObject", '-', "conformsToProtocol:", NSObject_conformsTo),

    M("NSString", '+', "stringWithUTF8String:", NSString_stringWithUTF8String), M("NSString", '+', "stringWithCString:encoding:", NSString_stringWithCStringEnc),
    M("NSString", '+', "stringWithCString:", NSString_stringWithUTF8String), M("NSString", '+', "stringWithFormat:", NSString_stringWithFormat),
    M("NSString", '+', "stringWithString:", NSString_stringWithString), M("NSString", '+', "string", NSString_string),
    M("NSString", '-', "init", NSString_init), M("NSString", '-', "initWithUTF8String:", NSString_initWithUTF8String), M("NSString", '-', "initWithCString:encoding:", NSString_initWithCStringEnc),
    M("NSString", '-', "initWithFormat:", NSString_initWithFormat), M("NSString", '-', "dealloc", NSString_dealloc),
    M("NSString", '-', "UTF8String", NSString_UTF8String), M("NSString", '-', "cString", NSString_UTF8String), M("NSString", '-', "cStringUsingEncoding:", NSString_cStringUsingEncoding),
    M("NSString", '-', "length", NSString_length), M("NSString", '-', "copy", NSString_copy), M("NSString", '-', "copyWithZone:", NSString_copy),
    M("NSString", '-', "mutableCopy", NSString_mutableCopy), M("NSString", '-', "isEqualToString:", NSString_isEqualToString), M("NSString", '-', "isEqual:", NSString_isEqual),
    M("NSString", '-', "hash", NSString_hash), M("NSString", '-', "description", NSString_description), M("NSString", '-', "intValue", NSString_intValue),
    M("NSString", '-', "integerValue", NSString_intValue), M("NSString", '-', "floatValue", NSString_floatValue), M("NSString", '-', "characterAtIndex:", NSString_characterAtIndex),
    M("NSString", '-', "lowercaseString", NSString_lowercase), M("NSString", '-', "stringByAppendingString:", NSString_stringByAppendingString),
    M("NSString", '-', "stringByAppendingPathComponent:", NSString_stringByAppendingPathComponent), M("NSString", '-', "getCString:maxLength:encoding:", NSString_getCString),
    M("NSString", '-', "pathExtension", NSString_pathExtension), M("NSString", '-', "stringByDeletingLastPathComponent", NSString_stringByDeletingLastPathComponent),
    M("NSString", '-', "lastPathComponent", NSString_lastPathComponent), M("NSString", '-', "stringByDeletingPathExtension", NSString_stringByDeletingPathExtension),
    M("NSMutableString", '-', "appendString:", NSString_appendString), M("NSMutableString", '-', "appendFormat:", NSString_appendFormat),
    M("NSConstantString", '-', "retain", NSObject_self), M("NSConstantString", '-', "release", NSObject_init), M("NSConstantString", '-', "autorelease", NSObject_self),

    M("NSData", '-', "bytes", NSData_bytes), M("NSData", '-', "length", NSData_length), M("NSData", '-', "dealloc", NSData_dealloc),
    M("NSData", '+', "dataWithContentsOfFile:", NSData_dataWithContentsOfFile),

    M("NSAutoreleasePool", '+', "alloc", Pool_alloc), M("NSAutoreleasePool", '-', "init", Pool_init), M("NSAutoreleasePool", '-', "release", Pool_release),
    M("NSAutoreleasePool", '-', "drain", Pool_release), M("NSAutoreleasePool", '+', "addObject:", Pool_addObject),

    M("NSNumber", '+', "numberWithInt:", NSNumber_numberWithInt), M("NSNumber", '+', "numberWithInteger:", NSNumber_numberWithInt),
    M("NSNumber", '+', "numberWithBool:", NSNumber_numberWithBool), M("NSNumber", '+', "numberWithFloat:", NSNumber_numberWithFloat),
    M("NSNumber", '-', "intValue", NSNumber_intValue), M("NSNumber", '-', "integerValue", NSNumber_intValue), M("NSNumber", '-', "floatValue", NSNumber_floatValue),
    M("NSNumber", '-', "boolValue", NSNumber_boolValue), M("NSNumber", '-', "isEqual:", NSNumber_isEqual), M("NSNumber", '-', "hash", NSNumber_hash),
    M("NSNumber", '-', "compare:", NSNumber_compare), M("NSNumber", '-', "description", NSNumber_description),

    M("NSArray", '+', "array", Array_array), M("NSArray", '+', "arrayWithObjects:", Array_arrayWithObjects), M("NSArray", '+', "arrayWithArray:", Array_arrayWithArray),
    M("NSArray", '-', "init", Array_init), M("NSArray", '-', "initWithObjects:", Array_initWithObjects), M("NSArray", '-', "count", Array_count),
    M("NSArray", '-', "objectAtIndex:", Array_objectAtIndex), M("NSArray", '-', "containsObject:", Array_containsObject), M("NSArray", '-', "indexOfObject:", Array_indexOfObject),
    M("NSArray", '-', "lastObject", Array_lastObject), M("NSArray", '-', "dealloc", coll_dealloc), M("NSArray", '-', "copy", Array_copy),
    M("NSArray", '-', "mutableCopy", Array_mutableCopy), M("NSArray", '-', "countByEnumeratingWithState:objects:count:", Coll_enumerate),
    M("NSMutableArray", '+', "arrayWithCapacity:", Array_arrayWithCapacity), M("NSMutableArray", '-', "initWithCapacity:", Array_initWithCapacity),
    M("NSMutableArray", '-', "addObject:", Array_addObject), M("NSMutableArray", '-', "removeAllObjects", Array_removeAllObjects),
    M("NSMutableArray", '-', "removeObjectAtIndex:", Array_removeObjectAtIndex), M("NSMutableArray", '-', "removeObject:", Array_removeObject),
    M("NSMutableArray", '-', "insertObject:atIndex:", Array_insertObjectAtIndex), M("NSMutableArray", '-', "removeLastObject", Array_removeAllObjects),

    M("NSDictionary", '+', "dictionary", Dict_dictionary), M("NSDictionary", '+', "dictionaryWithObjectsAndKeys:", Dict_dictionaryWithObjectsAndKeys),
    M("NSDictionary", '+', "dictionaryWithObject:forKey:", Dict_dictionaryWithObjectForKey), M("NSDictionary", '-', "initWithObjectsAndKeys:", Dict_initWithObjectsAndKeys),
    M("NSDictionary", '-', "init", Array_init), M("NSDictionary", '-', "objectForKey:", Dict_objectForKey), M("NSDictionary", '-', "count", Array_count),
    M("NSDictionary", '-', "allKeys", Dict_allKeys), M("NSDictionary", '-', "allValues", Dict_allValues), M("NSDictionary", '-', "dealloc", coll_dealloc),
    M("NSDictionary", '-', "countByEnumeratingWithState:objects:count:", Coll_enumerate),
    M("NSMutableDictionary", '-', "setObject:forKey:", Dict_setObjectForKey), M("NSMutableDictionary", '-', "removeObjectForKey:", Dict_removeObjectForKey),
    M("NSMutableDictionary", '-', "removeAllObjects", Array_removeAllObjects), M("NSMutableDictionary", '+', "dictionaryWithCapacity:", Dict_dictionary),
    M("NSMutableDictionary", '-', "initWithCapacity:", Array_initWithCapacity),

    M("NSSet", '+', "set", Set_set), M("NSSet", '+', "setWithObject:", Set_setWithObject), M("NSSet", '-', "count", Array_count), M("NSSet", '-', "anyObject", Set_anyObject),
    M("NSSet", '-', "allObjects", Set_allObjects), M("NSSet", '-', "containsObject:", Array_containsObject), M("NSSet", '-', "dealloc", coll_dealloc),
    M("NSSet", '-', "countByEnumeratingWithState:objects:count:", Coll_enumerate), M("NSMutableSet", '-', "addObject:", Set_addObject),
    M("NSMutableSet", '-', "removeObject:", Array_removeObject), M("NSMutableSet", '-', "removeAllObjects", Array_removeAllObjects),

    M("NSBundle", '+', "mainBundle", Bundle_mainBundle), M("NSBundle", '-', "bundlePath", Bundle_bundlePath), M("NSBundle", '-', "resourcePath", Bundle_resourcePath),
    M("NSBundle", '-', "pathForResource:ofType:", Bundle_pathForResource), M("NSBundle", '-', "infoDictionary", Bundle_infoDictionary),
    M("NSBundle", '-', "objectForInfoDictionaryKey:", Bundle_objectForInfoDictionaryKey),

    M("NSUserDefaults", '+', "standardUserDefaults", Defaults_standard), M("NSUserDefaults", '-', "integerForKey:", Defaults_integerForKey),
    M("NSUserDefaults", '-', "boolForKey:", Defaults_boolForKey), M("NSUserDefaults", '-', "floatForKey:", Defaults_floatForKey),
    M("NSUserDefaults", '-', "setInteger:forKey:", Defaults_setInteger), M("NSUserDefaults", '-', "setBool:forKey:", Defaults_setBool),
    M("NSUserDefaults", '-', "setFloat:forKey:", Defaults_setFloat), M("NSUserDefaults", '-', "objectForKey:", Defaults_objectForKey),
    M("NSUserDefaults", '-', "setObject:forKey:", Defaults_setObject), M("NSUserDefaults", '-', "synchronize", Defaults_synchronize),
    M("NSUserDefaults", '-', "dataForKey:", Defaults_dataForKey), M("NSUserDefaults", '-', "stringForKey:", Defaults_objectForKey),

    M("NSDate", '+', "date", Date_date), M("NSDate", '-', "timeIntervalSince1970", Date_timeIntervalSince1970),
    M("NSDate", '+', "dateWithTimeIntervalSinceNow:", Date_dateIn), M("NSDate", '-', "init", Date_init),
    M("NSDate", '-', "timeIntervalSinceDate:", Date_sinceDate), M("NSDate", '-', "timeIntervalSinceNow", Date_sinceNow),
    M("NSDate", '-', "timeIntervalSinceReferenceDate", Date_sinceRef), M("NSDate", '+', "timeIntervalSinceReferenceDate", Date_classSinceRef),
    M("NSDate", '-', "dateByAddingTimeInterval:", Date_adding), M("NSDate", '-', "addTimeInterval:", Date_adding),
    M("NSDate", '-', "compare:", Date_compare), M("NSDate", '-', "dealloc", Date_dealloc),
    M("NSThread", '+', "detachNewThreadSelector:toTarget:withObject:", Thread_detach), M("NSThread", '+', "isMainThread", Thread_isMainThread),
    M("NSThread", '+', "sleepForTimeInterval:", Thread_sleepForTimeInterval), M("NSThread", '+', "setThreadPriority:", Thread_setThreadPriority),
    M("NSLock", '-', "lock", Lock_lock), M("NSLock", '-', "unlock", Lock_lock), M("NSLock", '-', "tryLock", Lock_tryLock),
    M("NSNotificationCenter", '+', "defaultCenter", Notif_default), M("NSNotificationCenter", '-', "addObserver:selector:name:object:", Notif_addObserver),
    M("NSNotificationCenter", '-', "removeObserver:", Notif_removeObserver),
    M("NSAssertionHandler", '+', "currentHandler", Assert_current),
    M("NSAssertionHandler", '-', "handleFailureInMethod:object:file:lineNumber:description:", Assert_handleFailure),
    M("NSException", '+', "raise:format:", NSException_raise),
    M("NSScanner", '+', "scannerWithString:", Scanner_scannerWithString),
};
const int foundation_nmethods = sizeof foundation_methods / sizeof foundation_methods[0];
static void Defaults_setData(Cpu *c) { (void)c; }
static void Array_objectEnumerator(Cpu *c) { (void)c; }
