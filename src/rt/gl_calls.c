/* gl_calls.c - the OpenGL ES 1.1 functions, each passed to the page's ES 1.1 emulation (web/gles1.js) as
 * js_gl(number, raw argument words). Floats are passed as their bits (the iPhone passes floats in core registers).
 * The numbers follow gl_names (the page reads that list with gl_name()). Standard OpenGL ES names only. */
#include "host.h"
WASM_IMPORT(js_gl) u32 js_gl(int fn, u32 a0, u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8);
const char *const gl_names[] = {"glAlphaFunc", "glBindBuffer", "glBindFramebufferOES", "glBindRenderbufferOES", "glBindTexture", "glBlendFunc", "glBufferData", "glCheckFramebufferStatusOES", "glClear", "glClearColor", "glColorPointer", "glCompressedTexImage2D", "glCullFace", "glCurrentPaletteMatrixOES", "glDeleteBuffers", "glDeleteFramebuffersOES", "glDeleteRenderbuffersOES", "glDeleteTextures", "glDepthMask", "glDisable", "glDisableClientState", "glDrawArrays", "glEnable", "glEnableClientState", "glFramebufferRenderbufferOES", "glFrontFace", "glFrustumf", "glGenBuffers", "glGenFramebuffersOES", "glGenRenderbuffersOES", "glGenTextures", "glGetError", "glGetIntegerv", "glGetRenderbufferParameterivOES", "glLightModelfv", "glLoadIdentity", "glLoadMatrixf", "glMaterialfv", "glMatrixIndexPointerOES", "glMatrixMode", "glOrthof", "glPixelStorei", "glPopMatrix", "glPushMatrix", "glRenderbufferStorageOES", "glRotatef", "glScalef", "glScissor", "glShadeModel", "glTexCoordPointer", "glTexEnvi", "glTexImage2D", "glTexParameterf", "glTexParameteri", "glTranslatef", "glVertexPointer", "glViewport", "glWeightPointerOES"};
WASM_EXPORT(gl_name) const char *gl_name(int i) { return i < 58 ? gl_names[i] : 0; }
void I__glAlphaFunc(Cpu *c) { c->r[0] = js_gl(0, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glBindBuffer(Cpu *c) { c->r[0] = js_gl(1, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glBindFramebufferOES(Cpu *c) { c->r[0] = js_gl(2, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glBindRenderbufferOES(Cpu *c) { c->r[0] = js_gl(3, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glBindTexture(Cpu *c) { c->r[0] = js_gl(4, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glBlendFunc(Cpu *c) { c->r[0] = js_gl(5, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glBufferData(Cpu *c) { c->r[0] = js_gl(6, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glCheckFramebufferStatusOES(Cpu *c) { c->r[0] = js_gl(7, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glClear(Cpu *c) { c->r[0] = js_gl(8, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glClearColor(Cpu *c) { c->r[0] = js_gl(9, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glColorPointer(Cpu *c) { c->r[0] = js_gl(10, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glCompressedTexImage2D(Cpu *c) { c->r[0] = js_gl(11, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glCullFace(Cpu *c) { c->r[0] = js_gl(12, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glCurrentPaletteMatrixOES(Cpu *c) { c->r[0] = js_gl(13, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDeleteBuffers(Cpu *c) { c->r[0] = js_gl(14, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDeleteFramebuffersOES(Cpu *c) { c->r[0] = js_gl(15, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDeleteRenderbuffersOES(Cpu *c) { c->r[0] = js_gl(16, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDeleteTextures(Cpu *c) { c->r[0] = js_gl(17, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDepthMask(Cpu *c) { c->r[0] = js_gl(18, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDisable(Cpu *c) { c->r[0] = js_gl(19, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDisableClientState(Cpu *c) { c->r[0] = js_gl(20, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glDrawArrays(Cpu *c) { c->r[0] = js_gl(21, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glEnable(Cpu *c) { c->r[0] = js_gl(22, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glEnableClientState(Cpu *c) { c->r[0] = js_gl(23, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glFramebufferRenderbufferOES(Cpu *c) { c->r[0] = js_gl(24, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glFrontFace(Cpu *c) { c->r[0] = js_gl(25, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glFrustumf(Cpu *c) { c->r[0] = js_gl(26, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGenBuffers(Cpu *c) { c->r[0] = js_gl(27, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGenFramebuffersOES(Cpu *c) { c->r[0] = js_gl(28, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGenRenderbuffersOES(Cpu *c) { c->r[0] = js_gl(29, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGenTextures(Cpu *c) { c->r[0] = js_gl(30, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGetError(Cpu *c) { c->r[0] = js_gl(31, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGetIntegerv(Cpu *c) { c->r[0] = js_gl(32, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glGetRenderbufferParameterivOES(Cpu *c) { c->r[0] = js_gl(33, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glLightModelfv(Cpu *c) { c->r[0] = js_gl(34, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glLoadIdentity(Cpu *c) { c->r[0] = js_gl(35, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glLoadMatrixf(Cpu *c) { c->r[0] = js_gl(36, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glMaterialfv(Cpu *c) { c->r[0] = js_gl(37, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glMatrixIndexPointerOES(Cpu *c) { c->r[0] = js_gl(38, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glMatrixMode(Cpu *c) { c->r[0] = js_gl(39, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glOrthof(Cpu *c) { c->r[0] = js_gl(40, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glPixelStorei(Cpu *c) { c->r[0] = js_gl(41, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glPopMatrix(Cpu *c) { c->r[0] = js_gl(42, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glPushMatrix(Cpu *c) { c->r[0] = js_gl(43, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glRenderbufferStorageOES(Cpu *c) { c->r[0] = js_gl(44, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glRotatef(Cpu *c) { c->r[0] = js_gl(45, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glScalef(Cpu *c) { c->r[0] = js_gl(46, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glScissor(Cpu *c) { c->r[0] = js_gl(47, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glShadeModel(Cpu *c) { c->r[0] = js_gl(48, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glTexCoordPointer(Cpu *c) { c->r[0] = js_gl(49, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glTexEnvi(Cpu *c) { c->r[0] = js_gl(50, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glTexImage2D(Cpu *c) { c->r[0] = js_gl(51, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glTexParameterf(Cpu *c) { c->r[0] = js_gl(52, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glTexParameteri(Cpu *c) { c->r[0] = js_gl(53, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glTranslatef(Cpu *c) { c->r[0] = js_gl(54, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glVertexPointer(Cpu *c) { c->r[0] = js_gl(55, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glViewport(Cpu *c) { c->r[0] = js_gl(56, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
void I__glWeightPointerOES(Cpu *c) { c->r[0] = js_gl(57, arg(c,0), arg(c,1), arg(c,2), arg(c,3), arg(c,4), arg(c,5), arg(c,6), arg(c,7), arg(c,8)); }
