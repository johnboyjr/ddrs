/* gl.c - the OpenGL pieces that can't just be passed to the page (gen/gl_calls.c passes the
 * rest to web/gles1.js): glGetString (returns text in the program's memory) and the
 * EAGLContext hooks used by uikit.c. */
#include "host.h"
u32 gstatic(u32 n);
WASM_IMPORT(js_gl_hook) u32 js_gl_hook(int what, u32 a);   /* 0 context made, 1 drawable storage, 2 present */

void I__glGetString(Cpu *c) {
    static u32 s[4];
    static const char *txt[4] = { "Imagination Technologies", "PowerVR MBX (WebGL)", "OpenGL ES-CM 1.1",
        "GL_OES_matrix_palette GL_OES_framebuffer_object GL_IMG_texture_compression_pvrtc GL_OES_vertex_buffer_object" };
    u32 i = c->r[0] - 0x1F00;                  /* GL_VENDOR, GL_RENDERER, GL_VERSION, GL_EXTENSIONS */
    if (i > 3) { c->r[0] = 0; return; }
    if (!s[i]) { s[i] = gstatic((u32)strlen(txt[i]) + 1); strcpy(gptr(s[i]), txt[i]); }
    c->r[0] = s[i];
}
void gl_context_made(void) { js_gl_hook(0, 0); }
int gl_renderbuffer_storage(void) { return (int)js_gl_hook(1, 0); }
void gl_present(void) { js_gl_hook(2, 0); }
WASM_EXPORT(guest_base) u32 guest_base(void) { return (u32)(size_t)guest; }
