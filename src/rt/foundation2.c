/* foundation2.c - the rest of the Apple methods the program uses (from the list of selectors
 * it sends that are not its own): ranges in strings, scanner, character sets, sorting,
 * localized strings, fonts and text drawing, a few UIApplication questions.
 * NSRange = { location, length }: methods returning one use objc_msgSend_stret (r0 = result). */
#include "objc.h"

const char *nsstr(u32 o); u32 nsstr_len(u32 o);
u32 new_nsstring(const char *p); u32 new_nsstring_len(const char *p, u32 n, int mutable_); u32 make_nsstring(const char *p);
u32 data_owning(u32 bytes, u32 len);
int vfs_read_all(const char *path, u32 *bytes, u32 *len);
#define STRET (c->r[0])
#define STSELF (c->r[1])
#define STARG(n) arg(c, (n) + 3)
#define NOT_FOUND 0x7FFFFFFFu

static void self_(Cpu *c) { ret(c, SELF); }
static void retain_self(Cpu *c) { ret(c, obj_retain(SELF)); }   /* copy of an immutable object */
static void zero(Cpu *c) { ret(c, 0); }
static void one(Cpu *c) { ret(c, 1); }

/* ---------------------------------------------------------------- strings */
static void Str_rangeOfString(Cpu *c) {            /* stret */
    const char *s = nsstr(STSELF), *f = nsstr(STARG(0)); u32 r[2] = { NOT_FOUND, 0 };
    u32 n = (u32)strlen(f);
    if (n) for (u32 i = 0; s[i]; i++) if (!strncmp(s + i, f, n)) { r[0] = i; r[1] = n; break; }
    memcpy(gptr(STRET), r, 8);
}
static void Str_substringWithRange(Cpu *c) { const char *s = nsstr(SELF); u32 loc = ARG(0), len = ARG(1), n = (u32)strlen(s); if (loc > n) loc = n; if (len > n - loc) len = n - loc; ret(c, obj_autorelease(new_nsstring_len(s + loc, len, 0))); }
static void Str_lineRangeForRange(Cpu *c) {        /* stret: (r0 result, r1 self, r2 sel, r3 loc, [sp] len) */
    const char *s = nsstr(STSELF); u32 loc = c->r[3], len = arg(c, 4), n = (u32)strlen(s);
    u32 a = loc > n ? n : loc; while (a > 0 && s[a - 1] != '\n') a--;
    u32 b = loc + len; if (b > n) b = n; while (b < n && s[b] != '\n') b++; if (b < n) b++;
    u32 r[2] = { a, b - a }; memcpy(gptr(STRET), r, 8);
}
static void Str_replace(Cpu *c) {                  /* stringByReplacingCharactersInRange:withString: (loc, len, str) */
    const char *s = nsstr(SELF), *w = nsstr(ARG(2)); u32 loc = ARG(0), len = ARG(1), n = (u32)strlen(s), wn = (u32)strlen(w);
    if (loc > n) loc = n; if (len > n - loc) len = n - loc;
    char *b = hmalloc(n - len + wn + 1); memcpy(b, s, loc); memcpy(b + loc, w, wn); memcpy(b + loc + wn, s + loc + len, n - loc - len + 1);
    ret(c, obj_autorelease(new_nsstring(b)));
}
static void Str_compare(Cpu *c) { int r = strcmp(nsstr(SELF), nsstr(ARG(0))); ret(c, r < 0 ? (u32)-1 : r > 0 ? 1 : 0); }
static void Str_initWithString(Cpu *c) { const char *s = nsstr(ARG(0)); set_native_data(SELF, 0); u32 o = new_nsstring(s ? s : ""); void *d = native_data(o); set_native_data(SELF, d); set_native_data(o, 0); ret(c, SELF); }
static void Str_initWithContentsOfFile(Cpu *c) {   /* (NSString) */
    u32 b, n; if (!vfs_read_all(nsstr(ARG(0)), &b, &n)) { ret(c, 0); return; }
    u32 o = new_nsstring_len(gptr(b), n, 0); gfree(b); ret(c, o);
}

/* ---------------------------------------------------------------- NSCharacterSet / NSScanner */
static void CS_withChars(Cpu *c) { u32 o = obj_alloc(SELF); const char *s = nsstr(ARG(0)); char *d = hmalloc((u32)strlen(s) + 1); strcpy(d, s); set_native_data(o, d); ret(c, obj_autorelease(o)); }
static int in_set(u32 set, char ch) { const char *s = native_data(set); if (!s) return 0; for (; *s; s++) if (*s == ch) return 1; return 0; }
/* scanner: the string on the C side, the position in the object's word at +4 */
typedef struct { char *s; u32 len; } SStr;
static const char *scan_s(u32 sc) { SStr *s = native_data(sc); return s ? s->s : ""; }
static void Scan_upTo(Cpu *c) {                    /* scanUpToCharactersFromSet:intoString: */
    const char *s = scan_s(SELF); u32 p = MR32(SELF + 4), st = p;
    while (s[p] && !in_set(ARG(0), s[p])) p++;
    if (p == st) { ret(c, 0); return; }
    if (ARG(1)) MW32(ARG(1), obj_autorelease(new_nsstring_len(s + st, p - st, 0)));
    MW32(SELF + 4, p); ret(c, 1);
}
static void Scan_chars(Cpu *c) {                   /* scanCharactersFromSet:intoString: */
    const char *s = scan_s(SELF); u32 p = MR32(SELF + 4), st = p;
    while (s[p] && in_set(ARG(0), s[p])) p++;
    if (p == st) { ret(c, 0); return; }
    if (ARG(1)) MW32(ARG(1), obj_autorelease(new_nsstring_len(s + st, p - st, 0)));
    MW32(SELF + 4, p); ret(c, 1);
}
static void Scan_isAtEnd(Cpu *c) { ret(c, !scan_s(SELF)[MR32(SELF + 4)]); }

/* ---------------------------------------------------------------- arrays */
static void Arr_initWithArray(Cpu *c) { u32 src = ARG(0), n = msg(src, "count"); for (u32 i = 0; i < n; i++) msg(SELF, "addObject:", msg(src, "objectAtIndex:", i)); ret(c, SELF); }
static void Arr_sortUsingFunction(Cpu *c) {        /* (NSInteger (*)(id, id, void *), context): insertion sort, stable */
    u32 fn = ARG(0), ctx = ARG(1), n = msg(SELF, "count");
    u32 *a = hmalloc(n * 4 + 4);
    for (u32 i = 0; i < n; i++) a[i] = obj_retain(msg(SELF, "objectAtIndex:", i));
    for (u32 i = 1; i < n; i++) {
        u32 v = a[i]; int j = (int)i - 1;
        while (j >= 0) { u32 args[3] = { a[j], v, ctx }; if ((s32)guest_call(fn, 3, args) <= 0) break; a[j + 1] = a[j]; j--; }
        a[j + 1] = v;
    }
    msg(SELF, "removeAllObjects");
    for (u32 i = 0; i < n; i++) { msg(SELF, "addObject:", a[i]); obj_release(a[i]); }
}

/* ---------------------------------------------------------------- NSData */
static void Data_initWithContentsOfFile(Cpu *c) {
    u32 b, n; if (!vfs_read_all(nsstr(ARG(0)), &b, &n)) { obj_release(SELF); ret(c, 0); return; }
    u32 o = data_owning(b, n); obj_release(SELF); ret(c, o);
}
static void Data_getBytesRange(Cpu *c) {           /* getBytes:range: (buf, loc, len) */
    u32 bytes = msg(SELF, "bytes"); memcpy(gptr(ARG(0)), gptr(bytes + ARG(1)), ARG(2));
}

/* ---------------------------------------------------------------- NSNumber / NSDate extras */
static void Num_initWithInteger(Cpu *c) { u32 o = msg(class_named("NSNumber"), "numberWithInt:", ARG(0)); obj_release(SELF); ret(c, obj_retain(o)); }
static void Date_timeIntervalSinceDate(Cpu *c) { union { double d; u64 u; } x; x.d = 0; ret64(c, x.u); }   /* (NSDate objects are all "now" here) */

/* ---------------------------------------------------------------- localized strings (Localizable.strings: a binary plist dict of strings) */
static u32 strings_dict;
static u32 bp_int(const u8 *p, int n) { u32 v = 0; for (int i = 0; i < n; i++) v = v << 8 | p[i]; return v; }
static void load_strings(void) {
    if (strings_dict) return;
    strings_dict = msg(msg(class_named("NSMutableDictionary"), "alloc"), "init");
    WASM_IMPORT(js_language) int js_language(char *out, int max);
    char lang[8] = "en"; js_language(lang, sizeof lang);
    char path[64] = "/app/"; int k = 5; for (int i = 0; lang[i] && k < 50; i++) path[k++] = lang[i];
    const char *tail = ".lproj/Localizable.strings"; while (*tail) path[k++] = *tail++; path[k] = 0;
    u32 b, n;
    if (!vfs_read_all(path, &b, &n) && !vfs_read_all("/app/en.lproj/Localizable.strings", &b, &n)) return;
    const u8 *d = (const u8 *)gptr(b);
    if (n < 40 || memcmp(d, "bplist00", 8)) { gfree(b); return; }
    const u8 *t = d + n - 32; int osz = t[6], rsz = t[7]; u32 nobj = bp_int(t + 12, 4), top = bp_int(t + 20, 4), otab = bp_int(t + 28, 4);
    #define OFF(i) bp_int(d + otab + (i) * (u32)osz, osz)
    const u8 *o = d + OFF(top);
    if ((o[0] >> 4) != 0xD) { gfree(b); return; }
    u32 cnt = o[0] & 15; const u8 *q = o + 1;
    if (cnt == 15) { int ib = 1 << (q[0] & 15); cnt = bp_int(q + 1, ib); q += 1 + ib; }
    for (u32 i = 0; i < cnt; i++) {
        u32 obj[2] = { bp_int(q + i * (u32)rsz, rsz), bp_int(q + (cnt + i) * (u32)rsz, rsz) }; u32 str[2] = { 0, 0 };
        for (int kk = 0; kk < 2; kk++) {
            if (obj[kk] >= nobj) continue;
            const u8 *s = d + OFF(obj[kk]); u32 len = s[0] & 15; const u8 *sp = s + 1;
            if (len == 15) { int ib = 1 << (sp[0] & 15); len = bp_int(sp + 1, ib); sp += 1 + ib; }
            char *buf = hmalloc(len * 3 + 1); u32 bn = 0;
            if ((s[0] >> 4) == 5) { memcpy(buf, sp, len); bn = len; }
            else if ((s[0] >> 4) == 6) for (u32 j = 0; j < len; j++) {            /* UTF-16 big-endian -> UTF-8 */
                u32 ch = (u32)sp[2 * j] << 8 | sp[2 * j + 1];
                if (ch < 0x80) buf[bn++] = (char)ch;
                else if (ch < 0x800) { buf[bn++] = (char)(0xC0 | ch >> 6); buf[bn++] = (char)(0x80 | (ch & 63)); }
                else { buf[bn++] = (char)(0xE0 | ch >> 12); buf[bn++] = (char)(0x80 | ((ch >> 6) & 63)); buf[bn++] = (char)(0x80 | (ch & 63)); }
            }
            buf[bn] = 0; str[kk] = make_nsstring(buf);
        }
        if (str[0] && str[1]) msg(strings_dict, "setObject:forKey:", str[1], str[0]);
    }
    gfree(b);
}
static void Bundle_localized(Cpu *c) {             /* localizedStringForKey:value:table: */
    load_strings();
    u32 v = msg(strings_dict, "objectForKey:", ARG(0));
    ret(c, v ? v : ARG(1) ? ARG(1) : ARG(0));
}

/* ---------------------------------------------------------------- UIFont and text drawing (the page's canvas) */
typedef struct { char name[64]; float size; } Font;
static void Font_fontWithNameSize(Cpu *c) {
    u32 o = obj_alloc(SELF); Font *f = hcalloc(sizeof(Font));
    const char *n = nsstr(ARG(0)); u32 k = 0; while (n && n[k] && k < 63) { f->name[k] = n[k]; k++; } f->size = ARGF(1);
    set_native_data(o, f); ret(c, obj_autorelease(o));
}
static void Font_pointSize(Cpu *c) { Font *f = native_data(SELF); retf(c, f ? f->size : 12); }
WASM_IMPORT(js_draw_text) void js_draw_text(const char *text, const char *font, float size, int w, int h, int align, int linebreak, u8 *alpha_out);
void *bitmap_of_pushed(u32 *w, u32 *h, u32 *bpr, u32 *data, int *gray);   /* image.c */
static void Str_drawInRect(Cpu *c) {               /* drawInRect:withFont:lineBreakMode:alignment: -> CGSize (stret) */
    u32 self = STSELF; float rx = argf(c, 3), ry = argf(c, 4), rw = argf(c, 5), rh = argf(c, 6);
    u32 font = arg(c, 7), lb = arg(c, 8), al = arg(c, 9);
    Font *f = native_data(font);
    u32 w, h, bpr, data; int gray;
    int ok = bitmap_of_pushed(&w, &h, &bpr, &data, &gray) != 0;
    if (ok && rw > 0 && rh > 0) {
        int iw = (int)rw, ih = (int)rh;
        u8 *a = hmalloc((u32)(iw * ih));       /* (host memory is not freed: text drawing happens at load time) */
        memset(a, 0, (u32)(iw * ih));
        js_draw_text(nsstr(self), f ? f->name : "Helvetica", f ? f->size : 12, iw, ih, (int)al, (int)lb, a);
        /* UIKit draws with the origin at the top-left (the context is flipped for it) */
        for (int y = 0; y < ih; y++) for (int x = 0; x < iw; x++) {
            int dx = (int)rx + x, dy = (int)ry + y;
            if (dx < 0 || dy < 0 || (u32)dx >= w || (u32)dy >= h) continue;
            u8 v = a[y * iw + x];
            if (gray) { u32 p = data + (u32)dy * bpr + (u32)dx; if (v > MR8(p)) MW8(p, v); }
            else { u32 p = data + (u32)dy * bpr + (u32)dx * 4; if (v > MR8(p + 3)) { MW8(p, v); MW8(p + 1, v); MW8(p + 2, v); MW8(p + 3, v); } }
        }
    }
    float sz[2] = { rw, rh }; memcpy(gptr(STRET), sz, 8);
}

/* ---------------------------------------------------------------- misc */
static void App_openURL(Cpu *c) { WASM_IMPORT(js_open_url) void js_open_url(const char *u); js_open_url(nsstr(ARG(0))); ret(c, 1); }
static void URL_withString(Cpu *c) { ret(c, ARG(0)); }  /* (a URL is its string here) */
static void Obj_methodForSelector(Cpu *c) { ret(c, lookup_imp(obj_class(SELF), ARG(0))); }
static void Notif_post(Cpu *c) { (void)c; }

#define M(cls, k, sel, fn) { cls, k, sel, fn }
const NativeMethod foundation2_methods[] = {
    M("NSString", '-', "rangeOfString:", Str_rangeOfString), M("NSString", '-', "substringWithRange:", Str_substringWithRange),
    M("NSString", '-', "lineRangeForRange:", Str_lineRangeForRange), M("NSString", '-', "stringByReplacingCharactersInRange:withString:", Str_replace),
    M("NSString", '-', "compare:", Str_compare), M("NSString", '-', "initWithString:", Str_initWithString),
    M("NSString", '-', "initWithContentsOfFile:", Str_initWithContentsOfFile),
    M("NSString", '-', "drawInRect:withFont:lineBreakMode:alignment:", Str_drawInRect),
    M("NSCharacterSet", '+', "characterSetWithCharactersInString:", CS_withChars),
    M("NSScanner", '-', "scanUpToCharactersFromSet:intoString:", Scan_upTo), M("NSScanner", '-', "scanCharactersFromSet:intoString:", Scan_chars),
    M("NSScanner", '-', "isAtEnd", Scan_isAtEnd),
    M("NSArray", '-', "initWithArray:", Arr_initWithArray), M("NSMutableArray", '-', "sortUsingFunction:context:", Arr_sortUsingFunction),
    M("NSData", '-', "initWithContentsOfFile:", Data_initWithContentsOfFile), M("NSData", '-', "initWithContentsOfMappedFile:", Data_initWithContentsOfFile),
    M("NSData", '-', "getBytes:range:", Data_getBytesRange),
    M("NSNumber", '-', "initWithInteger:", Num_initWithInteger), M("NSNumber", '-', "copyWithZone:", retain_self), M("NSNumber", '-', "copy", retain_self),
    M("NSDate", '-', "timeIntervalSinceDate:", Date_timeIntervalSinceDate),
    M("NSBundle", '-', "localizedStringForKey:value:table:", Bundle_localized),
    M("UIFont", '+', "fontWithName:size:", Font_fontWithNameSize), M("UIFont", '-', "pointSize", Font_pointSize),
    M("UIApplication", '-', "openURL:", App_openURL), M("UIApplication", '-', "isIdleTimerDisabled", one), M("UIApplication", '-', "isStatusBarHidden", one),
    M("UIView", '-', "isMultipleTouchEnabled", one), M("CALayer", '-', "isOpaque", one),
    M("NSURL", '+', "URLWithString:", URL_withString), M("NSObject", '-', "methodForSelector:", Obj_methodForSelector),
    M("NSNotificationCenter", '-', "postNotificationName:object:", Notif_post),
};
const int foundation2_nmethods = sizeof foundation2_methods / sizeof foundation2_methods[0];
static void unused_(void) { (void)self_; (void)zero; }
