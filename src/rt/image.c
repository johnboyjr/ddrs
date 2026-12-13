/* image.c - PNG decoding (incl. Apple's "CgBI" PNGs), UIImage, and the Core Graphics calls
 * the program uses to turn images into OpenGL textures (bitmap context + draw image). */
#include "objc.h"

const char *nsstr(u32 o);
int vfs_read_all(const char *path, u32 *bytes, u32 *len);

/* ================================================================ inflate (RFC 1951) */
typedef struct { const u8 *in; u32 inlen, pos, bitbuf, bitcnt; u8 *out; u32 outlen, outcap; int err; } Inf;
static u32 bits(Inf *s, int n) {
    while (s->bitcnt < (u32)n) { if (s->pos >= s->inlen) { s->err = 1; return 0; } s->bitbuf |= (u32)s->in[s->pos++] << s->bitcnt; s->bitcnt += 8; }
    u32 v = s->bitbuf & ((1u << n) - 1); s->bitbuf >>= n; s->bitcnt -= (u32)n; return v;
}
typedef struct { u16 count[16], symbol[320]; } Huff;
static void huff_build(Huff *h, const u8 *len, int n) {
    u16 offs[16]; memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0; offs[1] = 0;
    for (int i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (int i = 0; i < n; i++) if (len[i]) h->symbol[offs[len[i]]++] = (u16)i;
}
static int decode_sym(Inf *s, const Huff *h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)bits(s, 1); int cnt = h->count[l];
        if (code - cnt < first) return h->symbol[index + (code - first)];
        index += cnt; first += cnt; first <<= 1; code <<= 1;
        if (s->err) return -1;
    }
    s->err = 1; return -1;
}
static void out_byte(Inf *s, u8 b) { if (s->outlen < s->outcap) s->out[s->outlen] = b; else s->err = 2; s->outlen++; }
static const u16 lbase[] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const u8 lext[] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const u16 dbase[] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const u8 dext[] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static void inflate_block(Inf *s, const Huff *lt, const Huff *dt) {
    for (;;) {
        int sym = decode_sym(s, lt); if (s->err) return;
        if (sym < 256) { out_byte(s, (u8)sym); continue; }
        if (sym == 256) return;
        sym -= 257; if (sym >= 29) { s->err = 3; return; }
        u32 len = lbase[sym] + bits(s, lext[sym]);
        int ds = decode_sym(s, dt); if (ds < 0 || ds >= 30) { s->err = 3; return; }
        u32 dist = dbase[ds] + bits(s, dext[ds]);
        if (dist > s->outlen) { s->err = 4; return; }
        for (u32 i = 0; i < len; i++) out_byte(s, s->outlen - dist < s->outcap ? s->out[s->outlen - dist] : 0);
    }
}
static int inflate_raw(const u8 *in, u32 inlen, u8 *out, u32 outcap, u32 *outlen) {
    Inf s; memset(&s, 0, sizeof s); s.in = in; s.inlen = inlen; s.out = out; s.outcap = outcap;
    static Huff flt, fdt; static int fixed_ready;
    if (!fixed_ready) { u8 l[288]; for (int i = 0; i < 144; i++) l[i] = 8; for (int i = 144; i < 256; i++) l[i] = 9; for (int i = 256; i < 280; i++) l[i] = 7; for (int i = 280; i < 288; i++) l[i] = 8; huff_build(&flt, l, 288); for (int i = 0; i < 30; i++) l[i] = 5; huff_build(&fdt, l, 30); fixed_ready = 1; }
    int last;
    do {
        last = (int)bits(&s, 1); int type = (int)bits(&s, 2);
        if (type == 0) {
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.pos + 4 > s.inlen) return 0;
            u32 len = s.in[s.pos] | (u32)s.in[s.pos + 1] << 8; s.pos += 4;
            for (u32 i = 0; i < len && s.pos < s.inlen; i++) out_byte(&s, s.in[s.pos++]);
        } else if (type == 1) inflate_block(&s, &flt, &fdt);
        else if (type == 2) {
            Huff lt, dt; u8 lens[320]; static const u8 ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            int hlit = (int)bits(&s, 5) + 257, hdist = (int)bits(&s, 5) + 1, hclen = (int)bits(&s, 4) + 4;
            memset(lens, 0, sizeof lens);
            for (int i = 0; i < hclen; i++) lens[ord[i]] = (u8)bits(&s, 3);
            huff_build(&lt, lens, 19);
            int n = 0; memset(lens, 0, sizeof lens);
            while (n < hlit + hdist && !s.err) {
                int sym = decode_sym(&s, &lt);
                if (sym < 16) lens[n++] = (u8)sym;
                else { int rep = 0; u8 v = 0;
                       if (sym == 16) { if (!n) return 0; v = lens[n - 1]; rep = 3 + (int)bits(&s, 2); }
                       else if (sym == 17) rep = 3 + (int)bits(&s, 3); else rep = 11 + (int)bits(&s, 7);
                       while (rep-- && n < hlit + hdist) lens[n++] = v; }
            }
            huff_build(&lt, lens, hlit); huff_build(&dt, lens + hlit, hdist);
            inflate_block(&s, &lt, &dt);
        } else return 0;
        if (s.err) return 0;
    } while (!last);
    *outlen = s.outlen; return 1;
}

/* ================================================================ PNG -> RGBA (straight alpha, top row first) */
typedef struct { u32 w, h; u8 *rgba; } Image;
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static int paeth(int a, int b, int c) { int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p; return pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
static Image *png_decode(const u8 *d, u32 n) {
    if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return 0;
    u32 p = 8, w = 0, h = 0, idat_len = 0; int depth = 0, ctype = 0, interlace = 0, cgbi = 0;
    u8 pal[256 * 4]; memset(pal, 255, sizeof pal);
    for (u32 q = 8; q + 8 <= n;) { u32 len = be32(d + q); if (!memcmp(d + q + 4, "IDAT", 4)) idat_len += len; q += 12 + len; }
    u8 *z = hmalloc(idat_len + 16); u32 zn = 0;
    while (p + 8 <= n) {
        u32 len = be32(d + p); const u8 *t = d + p + 4, *c = d + p + 8;
        if (!memcmp(t, "CgBI", 4)) cgbi = 1;
        else if (!memcmp(t, "IHDR", 4)) { w = be32(c); h = be32(c + 4); depth = c[8]; ctype = c[9]; interlace = c[12]; }
        else if (!memcmp(t, "PLTE", 4)) { for (u32 i = 0; i < len / 3 && i < 256; i++) { pal[i * 4] = c[i * 3]; pal[i * 4 + 1] = c[i * 3 + 1]; pal[i * 4 + 2] = c[i * 3 + 2]; } }
        else if (!memcmp(t, "tRNS", 4) && ctype == 3) { for (u32 i = 0; i < len && i < 256; i++) pal[i * 4 + 3] = c[i]; }
        else if (!memcmp(t, "IDAT", 4)) { memcpy(z + zn, c, len); zn += len; }
        else if (!memcmp(t, "IEND", 4)) break;
        p += 12 + len;
    }
    if (!w || !h || depth != 8 || interlace) { LOG("[image] PNG kind not supported (depth %d, interlace %d)", depth, interlace); return 0; }
    int ch = ctype == 6 ? 4 : ctype == 2 ? 3 : ctype == 4 ? 2 : 1;
    u32 stride = w * (u32)ch, rawcap = (stride + 1) * h, rawn = 0;
    u8 *raw = hmalloc(rawcap);
    if (!inflate_raw(cgbi ? z : z + 2, cgbi ? zn : zn - 2, raw, rawcap, &rawn) || rawn < rawcap) { LOG("[image] PNG data could not be read"); return 0; }
    Image *im = hmalloc(sizeof(Image)); im->w = w; im->h = h; im->rgba = hmalloc(w * h * 4);
    u8 *prev = 0;
    for (u32 y = 0; y < h; y++) {
        u8 *line = raw + y * (stride + 1), f = line[0], *cur = line + 1;
        for (u32 x = 0; x < stride; x++) {
            int a = x >= (u32)ch ? cur[x - (u32)ch] : 0, b = prev ? prev[x] : 0, cc = (prev && x >= (u32)ch) ? prev[x - (u32)ch] : 0;
            int v = cur[x];
            switch (f) { case 1: v += a; break; case 2: v += b; break; case 3: v += (a + b) / 2; break; case 4: v += paeth(a, b, cc); break; }
            cur[x] = (u8)v;
        }
        u8 *o = im->rgba + y * w * 4;
        for (u32 x = 0; x < w; x++) {
            u8 r, g, b, al = 255;
            if (ch == 4) { r = cur[x * 4]; g = cur[x * 4 + 1]; b = cur[x * 4 + 2]; al = cur[x * 4 + 3]; }
            else if (ch == 3) { r = cur[x * 3]; g = cur[x * 3 + 1]; b = cur[x * 3 + 2]; }
            else if (ch == 2) { r = g = b = cur[x * 2]; al = cur[x * 2 + 1]; }
            else if (ctype == 3) { u8 *pp = pal + cur[x] * 4; r = pp[0]; g = pp[1]; b = pp[2]; al = pp[3]; }
            else r = g = b = cur[x];
            if (cgbi) {                              /* Apple's: BGRA, colour already multiplied by alpha */
                u8 t = r; r = b; b = t;
                if (al && al < 255) { r = (u8)(r * 255 / al); g = (u8)(g * 255 / al); b = (u8)(b * 255 / al); }
            }
            o[x * 4] = r; o[x * 4 + 1] = g; o[x * 4 + 2] = b; o[x * 4 + 3] = al;
        }
        prev = cur;
    }
    return im;
}

/* ================================================================ UIImage (also used as the CGImageRef) */
static Image *image_of(u32 o) { return native_data(o); }
static u32 image_from_file(u32 self, const char *path) {
    u32 b, n;
    if (!vfs_read_all(path, &b, &n)) { LOG("[image] no file %s", path); return 0; }
    Image *im = png_decode((const u8 *)gptr(b), n);
    gfree(b);
    if (!im) { LOG("[image] could not read %s", path); return 0; }
    set_native_data(self, im);
    return self;
}
static void UIImage_initWithContentsOfFile(Cpu *c) { u32 r = image_from_file(SELF, nsstr(ARG(0))); if (!r) obj_release(SELF); ret(c, r); }
static void UIImage_imageNamed(Cpu *c) {
    char p[512]; const char *n = nsstr(ARG(0)); int k = 0; const char *q = "/app/";
    while (*q) p[k++] = *q++; while (*n && k < 510) p[k++] = *n++; p[k] = 0;
    u32 o = obj_alloc(SELF);
    if (!image_from_file(o, p)) { obj_release(o); ret(c, 0); return; }
    ret(c, obj_autorelease(o));
}
static void UIImage_imageWithContentsOfFile(Cpu *c) { u32 o = obj_alloc(SELF); if (!image_from_file(o, nsstr(ARG(0)))) { obj_release(o); ret(c, 0); return; } ret(c, obj_autorelease(o)); }
static void UIImage_CGImage(Cpu *c) { ret(c, SELF); }
static void UIImage_size(Cpu *c) { Image *im = image_of(c->r[1]); float s[2] = { im ? (float)im->w : 0, im ? (float)im->h : 0 }; memcpy(gptr(c->r[0]), s, 8); }   /* stret */
static void UIImage_dealloc(Cpu *c) { set_native_data(SELF, 0); extern void obj_dispose(u32); obj_dispose(SELF); }

void I__CGImageGetWidth(Cpu *c) { Image *im = image_of(c->r[0]); c->r[0] = im ? im->w : 0; }
void I__CGImageGetHeight(Cpu *c) { Image *im = image_of(c->r[0]); c->r[0] = im ? im->h : 0; }
void I__CGImageGetAlphaInfo(Cpu *c) { c->r[0] = 3; }            /* kCGImageAlphaLast */
void I__CGImageGetColorSpace(Cpu *c) { c->r[0] = 1; }
void I__CGColorSpaceCreateDeviceRGB(Cpu *c) { c->r[0] = 1; }
void I__CGColorSpaceCreateDeviceGray(Cpu *c) { c->r[0] = 2; }
void I__CGColorSpaceRelease(Cpu *c) { (void)c; }

/* ================================================================ bitmap contexts */
typedef struct { u32 data, w, h, bpr, info, gray; float m[6]; float fill; } Ctx;    /* m: CTM (a b c d tx ty) */
static Ctx *ctx_of(u32 o) { return native_data(o); }
void I__CGBitmapContextCreate(Cpu *c) {        /* (data, w, h, bitsPerComponent, bytesPerRow, colorspace, bitmapInfo) */
    u32 o = obj_alloc(class_named("NSObject"));
    Ctx *k = hcalloc(sizeof(Ctx));
    k->data = c->r[0]; k->w = c->r[1]; k->h = c->r[2]; k->bpr = arg(c, 4); k->gray = arg(c, 5) == 2; k->info = arg(c, 6);
    k->m[0] = 1; k->m[3] = 1;
    set_native_data(o, k); c->r[0] = o;
}
void I__CGContextRelease(Cpu *c) { if (c->r[0]) { set_native_data(c->r[0], 0); obj_release(c->r[0]); } }
static void concat(Ctx *k, const float *t) {   /* CTM = t * CTM */
    float *m = k->m, r[6];
    r[0] = t[0] * m[0] + t[1] * m[2]; r[1] = t[0] * m[1] + t[1] * m[3];
    r[2] = t[2] * m[0] + t[3] * m[2]; r[3] = t[2] * m[1] + t[3] * m[3];
    r[4] = t[4] * m[0] + t[5] * m[2] + m[4]; r[5] = t[4] * m[1] + t[5] * m[3] + m[5];
    memcpy(m, r, sizeof r);
}
void I__CGContextTranslateCTM(Cpu *c) { Ctx *k = ctx_of(c->r[0]); float t[6] = { 1, 0, 0, 1, argf(c, 1), argf(c, 2) }; if (k) concat(k, t); }
void I__CGContextScaleCTM(Cpu *c) { Ctx *k = ctx_of(c->r[0]); float t[6] = { argf(c, 1), 0, 0, argf(c, 2), 0, 0 }; if (k) concat(k, t); }
void I__CGContextConcatCTM(Cpu *c) { Ctx *k = ctx_of(c->r[0]); float t[6]; for (int i = 0; i < 6; i++) t[i] = argf(c, 1 + i); if (k) concat(k, t); }
void I__CGContextSetGrayFillColor(Cpu *c) { Ctx *k = ctx_of(c->r[0]); if (k) k->fill = argf(c, 1); }
void I__CGContextClearRect(Cpu *c) {
    Ctx *k = ctx_of(c->r[0]); if (!k || !k->data) return;
    for (u32 y = 0; y < k->h; y++) memset(gptr(k->data + y * k->bpr), 0, k->gray ? k->w : k->w * 4);
}
void I__CGContextDrawImage(Cpu *c) {           /* (ctx, CGRect rect = 4 floats, image) */
    Ctx *k = ctx_of(c->r[0]); float rx = argf(c, 1), ry = argf(c, 2), rw = argf(c, 3), rh = argf(c, 4);
    Image *im = image_of(arg(c, 5));
    if (!k || !im || !k->data || rw == 0 || rh == 0) return;
    float *m = k->m, det = m[0] * m[3] - m[1] * m[2];
    if (det == 0) return;
    int premul = (k->info & 0x1F) == 1 || (k->info & 0x1F) == 2;   /* kCGImageAlphaPremultipliedLast / First */
    for (u32 row = 0; row < k->h; row++) {
        float dy = (float)k->h - (float)row - 0.5f;               /* device: origin bottom-left */
        for (u32 col = 0; col < k->w; col++) {
            float dx = (float)col + 0.5f, X = dx - m[4], Y = dy - m[5];
            float ux = (X * m[3] - Y * m[2]) / det, uy = (Y * m[0] - X * m[1]) / det;
            if (ux < rx || uy < ry || ux >= rx + rw || uy >= ry + rh) continue;
            u32 sx = (u32)((ux - rx) / rw * (float)im->w), sy = (u32)((ry + rh - uy) / rh * (float)im->h);
            if (sx >= im->w || sy >= im->h) continue;
            const u8 *s = im->rgba + (sy * im->w + sx) * 4;
            if (k->gray) { MW8(k->data + row * k->bpr + col, (s[0] * 77 + s[1] * 150 + s[2] * 29) >> 8); continue; }
            u32 d = k->data + row * k->bpr + col * 4;
            u8 r = s[0], g = s[1], b = s[2], a = s[3];
            if (premul) { r = (u8)(r * a / 255); g = (u8)(g * a / 255); b = (u8)(b * a / 255); }
            MW8(d, r); MW8(d + 1, g); MW8(d + 2, b); MW8(d + 3, a);
        }
    }
}
void I__CGAffineTransformIsIdentity(Cpu *c) { float t[6]; for (int i = 0; i < 6; i++) t[i] = argf(c, i); c->r[0] = t[0] == 1 && t[1] == 0 && t[2] == 0 && t[3] == 1 && t[4] == 0 && t[5] == 0; }
void I__CGAffineTransformScale(Cpu *c) {       /* (result *, CGAffineTransform t (6 floats), sx, sy) */
    float t[6]; for (int i = 0; i < 6; i++) t[i] = argf(c, 1 + i);
    float sx = argf(c, 7), sy = argf(c, 8), r[6] = { t[0] * sx, t[1] * sx, t[2] * sy, t[3] * sy, t[4], t[5] };
    memcpy(gptr(c->r[0]), r, 24);
}
static u32 pushed_ctx;
void *bitmap_of_pushed(u32 *w, u32 *h, u32 *bpr, u32 *data, int *gray) {   /* the context UIKit text drawing goes into */
    Ctx *k = pushed_ctx ? ctx_of(pushed_ctx) : 0;
    if (!k || !k->data) return 0;
    *w = k->w; *h = k->h; *bpr = k->bpr; *data = k->data; *gray = k->gray; return k;
}
void I__UIGraphicsPushContext(Cpu *c) { pushed_ctx = c->r[0]; }
void I__UIGraphicsPopContext(Cpu *c) { (void)c; pushed_ctx = 0; }

#define M(cls, k, sel, fn) { cls, k, sel, fn }
const NativeMethod image_methods[] = {
    M("UIImage", '-', "initWithContentsOfFile:", UIImage_initWithContentsOfFile), M("UIImage", '+', "imageNamed:", UIImage_imageNamed),
    M("UIImage", '+', "imageWithContentsOfFile:", UIImage_imageWithContentsOfFile), M("UIImage", '-', "CGImage", UIImage_CGImage),
    M("UIImage", '-', "size", UIImage_size), M("UIImage", '-', "dealloc", UIImage_dealloc),
};
const int image_nmethods = sizeof image_methods / sizeof image_methods[0];
