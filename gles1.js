// gles1.js - OpenGL ES 1.1 (the iPhone OS 2 subset DDR S uses) on top of WebGL 1.
// Called from the game's code through js_gl(n, a0..a8): n indexes gl_name(n) in the wasm.
// Floats arrive as their bit patterns (f()). Pointers are guest addresses (the game's memory).
//
// What is emulated (labelled - the shaders are generated from these states):
//   matrix stacks (modelview / projection / texture) and the OES matrix palette (skinned
//   models: up to 9 matrices, 3 weights a vertex), client-side vertex arrays and buffer objects
//   (glDrawArrays), texture environment MODULATE / REPLACE / DECAL / ADD, alpha test, blending,
//   culling, depth, scissor, "lighting" with no lights (the game sets no normals or lights:
//   only the global ambient and the material - emission + ambient x ambient), framebuffer
//   objects (the one made from the drawable is the canvas), PVRTC textures (WebGL extension on
//   iPhones; decoded here otherwise).
import { decodePVRTC } from './pvrtc.js';

const GL = {
  TEXTURE_2D: 0x0DE1, BLEND: 0x0BE2, ALPHA_TEST: 0x0BC0, DEPTH_TEST: 0x0B71, CULL_FACE: 0x0B44, SCISSOR_TEST: 0x0C11,
  LIGHTING: 0x0B50, MATRIX_PALETTE_OES: 0x8840, VERTEX_ARRAY: 0x8074, NORMAL_ARRAY: 0x8075, COLOR_ARRAY: 0x8076,
  TEXTURE_COORD_ARRAY: 0x8078, MATRIX_INDEX_ARRAY_OES: 0x8844, WEIGHT_ARRAY_OES: 0x86AD,
  MODELVIEW: 0x1700, PROJECTION: 0x1701, TEXTURE: 0x1702,
  BYTE: 0x1400, UNSIGNED_BYTE: 0x1401, SHORT: 0x1402, UNSIGNED_SHORT: 0x1403, FLOAT: 0x1406, FIXED: 0x140C,
  MODULATE: 0x2100, DECAL: 0x2101, REPLACE: 0x1E01, ADD: 0x0104,
  ARRAY_BUFFER: 0x8892,
};

const fbits = new Float32Array(1), ubits = new Uint32Array(fbits.buffer);
const f = (u) => { ubits[0] = u; return fbits[0]; };

// ---- 4x4 matrices, column-major like OpenGL
const ident = () => new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);
// scratch space reused every call/draw, so drawing makes little garbage (fewer collection pauses):
// the operand of translate/scale/rotate/ortho/frustum, the per-draw MVP, the bone matrices, converted vertices
const T1 = new Float32Array(16), MVP = new Float32Array(16), PAL = new Float32Array(9 * 16);
let FIX = new Float32Array(4096);
const setM = (...v) => { T1.set(v); return T1; };
function mul(a, b, out) {                  // a * b (into out, or a new matrix: stored matrices are never changed in place)
  const r = out || new Float32Array(16);
  for (let c = 0; c < 4; c++) for (let rw = 0; rw < 4; rw++) {
    let s = 0; for (let k = 0; k < 4; k++) s += a[k * 4 + rw] * b[c * 4 + k]; r[c * 4 + rw] = s;
  }
  return r;
}

export class GLES1 {
  constructor(wasm, canvas, log) {
    this.w = wasm; this.log = log || (() => {});
    this.base = wasm.exports.guest_base();
    this.names = [];
    for (let i = 0; ; i++) { const p = wasm.exports.gl_name(i); if (!p) break; this.names.push(this.cstr(p)); }
    this.gl = canvas ? (canvas.getContext('webgl', { alpha: false, depth: true, stencil: false, antialias: false, preserveDrawingBuffer: true })) : null;
    this.canvas = canvas;
    if (this.gl) {
      this.pvrtcExt = this.gl.getExtension('WEBGL_compressed_texture_pvrtc');
      this.log('[gl] WebGL: ' + this.gl.getParameter(this.gl.VERSION) + (this.pvrtcExt ? ', PVRTC textures on the GPU' : ', PVRTC textures decoded'));
    }
    this.stack = { [GL.MODELVIEW]: [ident()], [GL.PROJECTION]: [ident()], [GL.TEXTURE]: [ident()] };
    this.mode = GL.MODELVIEW;
    this.palette = Array.from({ length: 32 }, ident); this.curPal = 0;
    this.enabled = new Set(); this.client = new Set();
    this.arrays = {};                        // per client state: { size, type, stride, ptr, buf }
    this.texEnv = GL.MODULATE; this.alphaFunc = 0x207; this.alphaRef = 0;
    this.ambient = [0.2, 0.2, 0.2, 1]; this.matAmbient = [0.2, 0.2, 0.2, 1]; this.matEmission = [0, 0, 0, 1]; this.matDiffuse = [0.8, 0.8, 0.8, 1];
    this.nextId = 1; this.textures = new Map(); this.buffers = new Map(); this.boundTex = 0; this.boundBuf = 0;
    this.texInfo = new Map();
    this.programs = new Map(); this.stream = {}; this._scale = 1;
    this.stat = { ms: 0, draws: 0, up: 0, tex: 0, orphan: 0 };   // per frame (main.js reads and clears it): for the log
    this.draws = 0;
    this.handlers = this.makeHandlers();
  }
  cstr(p) { const u = new Uint8Array(this.w.exports.memory.buffer); let e = p; while (u[e]) e++; return new TextDecoder().decode(u.subarray(p, e)); }
  get u8() { return new Uint8Array(this.w.exports.memory.buffer); }
  g(ptr) { return this.base + ptr; }        // guest pointer -> offset in wasm memory
  i32(ptr) { return new Int32Array(this.w.exports.memory.buffer, this.g(ptr), 1)[0]; }
  wi32(ptr, v) { new DataView(this.w.exports.memory.buffer).setInt32(this.g(ptr), v, true); }
  top() { if (this.mode === GL.MATRIX_PALETTE_OES) return null; const s = this.stack[this.mode] || (this.stack[this.mode] = [ident()]); return s[s.length - 1]; }
  setTop(m) {
    if (this.mode === GL.MATRIX_PALETTE_OES) { this.palette[this.curPal] = m; return; }
    const s = this.stack[this.mode] || (this.stack[this.mode] = [ident()]); s[s.length - 1] = m;
  }
  cur() { return this.mode === GL.MATRIX_PALETTE_OES ? this.palette[this.curPal] : this.top(); }
  multCur(m) { this.setTop(mul(this.cur(), m)); }

  // the canvas pixels per iPhone point (Quality). The game sets its viewport once, in points: when the scale
  // changes (Quality, Auto), the viewport and scissor are set again at the new scale, or the picture would be
  // drawn at the old size (zoomed in or shrunk).
  get scale() { return this._scale; }
  set scale(k) {
    this._scale = k;
    const gl = this.gl; if (!gl) return;
    if (this.vp) { const [x, y, w, h] = this.vp; gl.viewport(x * k, y * k, w * k, h * k); }
    if (this.sc) { const [x, y, w, h] = this.sc; gl.scissor(x * k, y * k, w * k, h * k); }
  }
  call(n, a0, a1, a2, a3, a4, a5, a6, a7, a8) {
    const name = this.names[n];
    const h = this.handlers[name];
    if (!h) { if (!this.warned) this.warned = {}; if (!this.warned[name]) { this.warned[name] = 1; this.log('[gl] not done yet: ' + name); } return 0; }
    const t0 = performance.now();
    const r = h(a0, a1, a2, a3, a4, a5, a6, a7, a8) >>> 0;
    this.stat.ms += performance.now() - t0;
    return r;
  }
  hook(what) {
    if (what === 1) return 1;                // renderbufferStorage:fromDrawable: - the canvas
    if (what === 2) { this.presented = (this.presented || 0) + 1; return 1; }
    return 0;
  }

  makeHandlers() {
    const gl = this.gl, self = this;
    const H = {
      glGetError: () => 0,
      glEnable: (cap) => { self.enabled.add(cap); self.glCap(cap, true); },
      glDisable: (cap) => { self.enabled.delete(cap); self.glCap(cap, false); },
      glEnableClientState: (a) => { self.client.add(a); },
      glDisableClientState: (a) => { self.client.delete(a); },
      glMatrixMode: (m) => {
        // A value that is not a matrix mode (the game sends 0 once, as a song starts) is an error in OpenGL ES:
        // the call is ignored and the mode stays as it was. Do the same as the iPhone.
        if (m !== GL.MATRIX_PALETTE_OES && m !== GL.MODELVIEW && m !== GL.PROJECTION && m !== GL.TEXTURE) {
          if (!self.badMode) { self.badMode = 1; self.log('[gl] glMatrixMode(0x' + (m >>> 0).toString(16) + ') ignored, as on the iPhone'); }
          return;
        }
        self.mode = m;
      },
      glLoadIdentity: () => self.setTop(ident()),
      glLoadMatrixf: (p) => { const m = new Float32Array(16); m.set(new Float32Array(self.w.exports.memory.buffer, self.g(p), 16)); self.setTop(m); },
      glPushMatrix: () => { if (self.mode !== GL.MATRIX_PALETTE_OES) { const s = self.stack[self.mode]; s.push(new Float32Array(s[s.length - 1])); } },
      glPopMatrix: () => { if (self.mode !== GL.MATRIX_PALETTE_OES) { const s = self.stack[self.mode]; if (s.length > 1) s.pop(); } },
      glTranslatef: (x, y, z) => self.multCur(setM(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, f(x), f(y), f(z), 1)),
      glScalef: (x, y, z) => self.multCur(setM(f(x), 0, 0, 0, 0, f(y), 0, 0, 0, 0, f(z), 0, 0, 0, 0, 1)),
      glRotatef: (an, x, y, z) => {
        let a = f(an) * Math.PI / 180, X = f(x), Y = f(y), Z = f(z); const l = Math.hypot(X, Y, Z) || 1; X /= l; Y /= l; Z /= l;
        const c = Math.cos(a), s = Math.sin(a), t = 1 - c;
        self.multCur(setM(t * X * X + c, t * X * Y + s * Z, t * X * Z - s * Y, 0, t * X * Y - s * Z, t * Y * Y + c, t * Y * Z + s * X, 0, t * X * Z + s * Y, t * Y * Z - s * X, t * Z * Z + c, 0, 0, 0, 0, 1));
      },
      glOrthof: (l, r, b, t, n, fa) => {
        const L = f(l), R = f(r), B = f(b), T = f(t), N = f(n), F = f(fa);
        self.multCur(setM(2 / (R - L), 0, 0, 0, 0, 2 / (T - B), 0, 0, 0, 0, -2 / (F - N), 0, -(R + L) / (R - L), -(T + B) / (T - B), -(F + N) / (F - N), 1));
      },
      glFrustumf: (l, r, b, t, n, fa) => {
        const L = f(l), R = f(r), B = f(b), T = f(t), N = f(n), F = f(fa);
        self.multCur(setM(2 * N / (R - L), 0, 0, 0, 0, 2 * N / (T - B), 0, 0, (R + L) / (R - L), (T + B) / (T - B), -(F + N) / (F - N), -1, 0, 0, -2 * F * N / (F - N), 0));
      },
      glCurrentPaletteMatrixOES: (i) => { self.curPal = i; },
      glVertexPointer: (size, type, stride, ptr) => self.pointer(GL.VERTEX_ARRAY, size, type, stride, ptr),
      glColorPointer: (size, type, stride, ptr) => self.pointer(GL.COLOR_ARRAY, size, type, stride, ptr),
      glTexCoordPointer: (size, type, stride, ptr) => self.pointer(GL.TEXTURE_COORD_ARRAY, size, type, stride, ptr),
      glMatrixIndexPointerOES: (size, type, stride, ptr) => self.pointer(GL.MATRIX_INDEX_ARRAY_OES, size, type, stride, ptr),
      glWeightPointerOES: (size, type, stride, ptr) => self.pointer(GL.WEIGHT_ARRAY_OES, size, type, stride, ptr),
      glTexEnvi: (target, pname, param) => { if (pname === 0x2200) self.texEnv = param; },
      glAlphaFunc: (fn, ref) => { self.alphaFunc = fn; self.alphaRef = f(ref); },
      glLightModelfv: (pname, p) => { if (pname === 0x0B53) self.ambient = self.floats(p, 4); },
      glMaterialfv: (face, pname, p) => {
        const v = self.floats(p, 4);
        if (pname === 0x1200) self.matAmbient = v; else if (pname === 0x1201) self.matDiffuse = v;
        else if (pname === 0x1600) { self.matAmbient = v; self.matDiffuse = v; } else if (pname === 0x1601) self.matEmission = v;
      },
      glShadeModel: () => {},
      glPixelStorei: (p, v) => { if (gl) gl.pixelStorei(p, v); },
      glGenTextures: (n, p) => { for (let i = 0; i < n; i++) { const id = self.nextId++; self.wi32(p + 4 * i, id); self.textures.set(id, gl ? gl.createTexture() : {}); } },
      glDeleteTextures: (n, p) => { for (let i = 0; i < n; i++) { const id = self.i32(p + 4 * i), t = self.textures.get(id); if (t && gl) gl.deleteTexture(t); self.textures.delete(id); } },
      glBindTexture: (target, id) => { self.boundTex = id; if (gl) gl.bindTexture(gl.TEXTURE_2D, self.textures.get(id) || null); },
      glTexParameteri: (target, p, v) => { if (gl) gl.texParameteri(gl.TEXTURE_2D, p, v === 0x812F || v === 0x2901 ? v : v); },
      glTexParameterf: (target, p, v) => { if (gl) gl.texParameteri(gl.TEXTURE_2D, p, Math.round(f(v))); },
      glTexImage2D: (target, level, ifmt, w, h, border, fmt, type, ptr) => {
        if (!gl) return;
        const bpp = type === GL.UNSIGNED_BYTE ? ({ 0x1908: 4, 0x1907: 3, 0x1906: 1, 0x1909: 1, 0x190A: 2 }[fmt] || 4) : 2;
        const data = ptr ? (type === GL.UNSIGNED_BYTE ? new Uint8Array(self.w.exports.memory.buffer, self.g(ptr), w * h * bpp) : new Uint16Array(self.w.exports.memory.buffer.slice(self.g(ptr), self.g(ptr) + w * h * 2))) : null;
        if (fmt === 0x1906 && type === GL.UNSIGNED_BYTE) {
          // GL_ALPHA: OpenGL ES 1.1 keeps the vertex colour for an alpha-only texture (modulate: colour = glColor,
          // alpha = glColor.a * texture); WebGL samples it as black. Upload it as white + alpha (LUMINANCE_ALPHA):
          // the same result for the game's text labels (drawn into gray bitmaps, uploaded as GL_ALPHA).
          const la = new Uint8Array(w * h * 2);
          if (data) for (let i = 0; i < w * h; i++) { la[2 * i] = 255; la[2 * i + 1] = data[i]; }
          gl.texImage2D(gl.TEXTURE_2D, level, 0x190A, w, h, 0, 0x190A, type, la); self.stat.tex++;
          return;
        }
        gl.texImage2D(gl.TEXTURE_2D, level, fmt, w, h, 0, fmt, type, data); self.stat.tex++;
      },
      glCompressedTexImage2D: (target, level, ifmt, w, h, border, size, ptr) => {
        if (!gl) return;
        const bytes = new Uint8Array(self.w.exports.memory.buffer, self.g(ptr), size);
        self.stat.tex++;
        if (self.pvrtcExt) gl.compressedTexImage2D(gl.TEXTURE_2D, level, ifmt, w, h, 0, bytes);
        else {
          const rgba = decodePVRTC(bytes, w, h, ifmt === 0x8C01 || ifmt === 0x8C03);
          gl.texImage2D(gl.TEXTURE_2D, level, gl.RGBA, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
        }
      },
      glBlendFunc: (s, d) => { if (gl) gl.blendFunc(s, d); },
      glCullFace: (m) => { if (gl) gl.cullFace(m); },
      glFrontFace: (m) => { if (gl) gl.frontFace(m); },
      glDepthMask: (m) => { if (gl) gl.depthMask(!!m); },
      glClearColor: (r, g2, b, a) => { if (gl) gl.clearColor(f(r), f(g2), f(b), f(a)); },
      glClear: (m) => { if (gl) gl.clear(m & (gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT)); },
      glViewport: (x, y, w, h) => { self.vp = [x, y, w, h]; if (gl) { const s = self.scale; gl.viewport(x * s, y * s, w * s, h * s); } },
      glScissor: (x, y, w, h) => { self.sc = [x, y, w, h]; if (gl) { const s = self.scale; gl.scissor(x * s, y * s, w * s, h * s); } },
      glGetIntegerv: (pname, p) => {
        const v = { 0x0D33: 1024, 0x8842: 9, 0x86A4: 3, 0x84E2: 2, 0x8CA6: 1, 0x8CA7: 1, 0x0BA2: null }[pname];
        if (pname === 0x0BA2) { const vp = self.vp || [0, 0, 320, 480]; for (let i = 0; i < 4; i++) self.wi32(p + 4 * i, vp[i]); return; }
        self.wi32(p, v === undefined ? 0 : v);
      },
      // buffer objects
      glGenBuffers: (n, p) => { for (let i = 0; i < n; i++) { const id = self.nextId++; self.wi32(p + 4 * i, id); self.buffers.set(id, { gl: gl ? gl.createBuffer() : null, data: null }); } },
      glDeleteBuffers: (n, p) => { for (let i = 0; i < n; i++) { const id = self.i32(p + 4 * i), b = self.buffers.get(id); if (b && gl) gl.deleteBuffer(b.gl); self.buffers.delete(id); } },
      glBindBuffer: (target, id) => { if (target === GL.ARRAY_BUFFER) self.boundBuf = id; },
      glBufferData: (target, size, ptr, usage) => {
        const b = self.buffers.get(self.boundBuf); if (!b) return;
        b.data = ptr ? new Uint8Array(self.w.exports.memory.buffer.slice(self.g(ptr), self.g(ptr) + size)) : new Uint8Array(size);
        if (gl) { gl.bindBuffer(gl.ARRAY_BUFFER, b.gl); gl.bufferData(gl.ARRAY_BUFFER, b.data, usage); }
      },
      // framebuffer objects: the canvas is the only framebuffer
      glGenFramebuffersOES: (n, p) => { for (let i = 0; i < n; i++) self.wi32(p + 4 * i, self.nextId++); },
      glGenRenderbuffersOES: (n, p) => { for (let i = 0; i < n; i++) self.wi32(p + 4 * i, self.nextId++); },
      glDeleteFramebuffersOES: () => {}, glDeleteRenderbuffersOES: () => {},
      glBindFramebufferOES: () => {}, glBindRenderbufferOES: () => {}, glFramebufferRenderbufferOES: () => {}, glRenderbufferStorageOES: () => {},
      glCheckFramebufferStatusOES: () => 0x8CD5,
      glGetRenderbufferParameterivOES: (target, pname, p) => { self.wi32(p, pname === 0x8D42 ? 320 : pname === 0x8D43 ? 480 : 0); },
      glDrawArrays: (mode, first, count) => self.draw(mode, first, count),
    };
    return H;
  }

  floats(p, n) { return Array.from(new Float32Array(this.w.exports.memory.buffer.slice(this.g(p), this.g(p) + 4 * n))); }
  pointer(which, size, type, stride, ptr) { this.arrays[which] = { size, type, stride, ptr, buf: this.boundBuf }; }
  glCap(cap, on) {
    const gl = this.gl; if (!gl) return;
    const map = { [GL.BLEND]: gl.BLEND, [GL.DEPTH_TEST]: gl.DEPTH_TEST, [GL.CULL_FACE]: gl.CULL_FACE, [GL.SCISSOR_TEST]: gl.SCISSOR_TEST };
    if (map[cap] !== undefined) on ? gl.enable(map[cap]) : gl.disable(map[cap]);
  }

  // ---- drawing
  // shader variants: the page remembers the ones the game used (onNewProgram) and compiles them at the next
  // start (prewarm), so an effect seen for the first time doesn't cost a compile in the middle of a song
  prewarm(keys) { if (!this.gl) return 0; let n = 0; for (const k of keys) if (typeof k === 'string' && !this.programs.has(k)) { this.program(k, true); n++; } return n; }
  program(key, warm) {
    let p = this.programs.get(key);
    if (p) return p;
    if (!warm && this.onNewProgram) this.onNewProgram(key);
    const gl = this.gl;
    const [hasColor, hasTex, env, alpha, palette, nw, lit] = key.split(',').map(Number);
    const vs = `precision highp float;
attribute vec4 a_pos; attribute vec4 a_col; attribute vec4 a_tex; attribute vec4 a_mi; attribute vec4 a_w;
uniform mat4 u_mvp; uniform mat4 u_proj; uniform mat4 u_texm; uniform mat4 u_pal[9]; uniform vec4 u_color;
varying vec4 v_col; varying vec2 v_tex;
void main() {
  ${palette ? `vec4 p = vec4(0.0);
  ${[0, 1, 2].slice(0, nw).map((i) => `p += a_w[${i}] * (u_pal[int(a_mi[${i}])] * a_pos);`).join('\n  ')}
  gl_Position = u_proj * p;` : `gl_Position = u_mvp * a_pos;`}
  v_col = ${hasColor ? 'a_col' : 'u_color'};
  v_tex = (u_texm * vec4(a_tex.xy, 0.0, 1.0)).xy;
}`;
    const ops = { 0x201: '<', 0x202: '==', 0x203: '<=', 0x204: '>', 0x205: '!=', 0x206: '>=' };
    const alphaTest = alpha === 0x207 ? '' : alpha === 0x200 ? 'discard;' : `if (!(c.a ${ops[alpha] || '>='} u_aref)) discard;`;
    const texOp = !hasTex ? 'vec4 c = v_col;' : {
      [GL.REPLACE]: 'vec4 c = t;',
      [GL.DECAL]: 'vec4 c = vec4(mix(v_col.rgb, t.rgb, t.a), v_col.a);',
      [GL.ADD]: 'vec4 c = vec4(v_col.rgb + t.rgb, v_col.a * t.a);',
    }[env] || 'vec4 c = v_col * t;';
    const fs = `precision mediump float;
varying vec4 v_col; varying vec2 v_tex; uniform sampler2D u_t; uniform float u_aref;
void main() { ${hasTex ? 'vec4 t = texture2D(u_t, v_tex);' : ''} ${texOp} ${alphaTest} gl_FragColor = c; }`;
    const sh = (type, src) => { const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s); if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) this.log('[gl] shader: ' + gl.getShaderInfoLog(s) + '\n' + src); return s; };
    const prog = gl.createProgram();
    gl.attachShader(prog, sh(gl.VERTEX_SHADER, vs)); gl.attachShader(prog, sh(gl.FRAGMENT_SHADER, fs));
    ['a_pos', 'a_col', 'a_tex', 'a_mi', 'a_w'].forEach((n, i) => gl.bindAttribLocation(prog, i, n));
    gl.linkProgram(prog);
    if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) this.log('[gl] link: ' + gl.getProgramInfoLog(prog));
    p = { prog, u: {} };
    for (const n of ['u_mvp', 'u_proj', 'u_texm', 'u_pal', 'u_color', 'u_t', 'u_aref']) p.u[n] = gl.getUniformLocation(prog, n);
    this.programs.set(key, p);
    return p;
  }

  attrib(loc, which, first, count) {
    const gl = this.gl, a = this.arrays[which];
    if (!a || !this.client.has(which)) { gl.disableVertexAttribArray(loc); return false; }
    const esize = { [GL.BYTE]: 1, [GL.UNSIGNED_BYTE]: 1, [GL.SHORT]: 2, [GL.UNSIGNED_SHORT]: 2, [GL.FLOAT]: 4, [GL.FIXED]: 4 }[a.type] || 4;
    const stride = a.stride || a.size * esize;
    const norm = which === GL.COLOR_ARRAY || which === GL.WEIGHT_ARRAY_OES ? a.type !== GL.FLOAT : false;
    const end = (first + count - 1) * stride + a.size * esize;
    let type = a.type;
    if (a.buf && this.buffers.get(a.buf)) {                 // a buffer object: use it as it is
      const b = this.buffers.get(a.buf);
      if (type === GL.FIXED) { this.log('[gl] FIXED in a buffer object: not done'); return false; }
      gl.bindBuffer(gl.ARRAY_BUFFER, b.gl);
      gl.enableVertexAttribArray(loc);
      gl.vertexAttribPointer(loc, a.size, type, norm, stride, a.ptr);
      return true;
    }
    if (type === GL.FIXED) {                                // 16.16 fixed point -> float
      const n = first + count, need = n * a.size, dv = new DataView(this.w.exports.memory.buffer, this.g(a.ptr));
      if (FIX.length < need) FIX = new Float32Array(Math.max(need, FIX.length * 2));   // (grows, never shrinks)
      for (let i = 0; i < n; i++) for (let k = 0; k < a.size; k++) FIX[i * a.size + k] = dv.getInt32(i * stride + 4 * k, true) / 65536;
      const off = this.ringPut(new Uint8Array(FIX.buffer, 0, need * 4), loc);
      gl.enableVertexAttribArray(loc); gl.vertexAttribPointer(loc, a.size, gl.FLOAT, false, 0, off);
      return true;
    }
    const off = this.ringPut(new Uint8Array(this.w.exports.memory.buffer, this.g(a.ptr), end), loc);
    gl.enableVertexAttribArray(loc);
    gl.vertexAttribPointer(loc, a.size, type, norm, stride, off);
    return true;
  }
  // Vertex data from the game's memory: a fresh upload per draw (bufferData) into one stream buffer per attribute.
  // (A shared "ring" buffer filled with bufferSubData was tried: on iPhone Safari each write waits for the GPU to
  // finish with the buffer, which made the game run in slow motion. So: plain uploads.)
  ringPut(bytes, loc) {
    const gl = this.gl;
    let s = this.stream[loc]; if (!s) s = this.stream[loc] = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, s);
    gl.bufferData(gl.ARRAY_BUFFER, bytes, gl.STREAM_DRAW);
    this.stat.up += bytes.length;
    return 0;
  }

  draw(mode, first, count) {
    this.draws++; this.stat.draws++;
    const gl = this.gl; if (!gl || count <= 0) return;
    const hasColor = this.client.has(GL.COLOR_ARRAY) && this.arrays[GL.COLOR_ARRAY] ? 1 : 0;
    const hasTex = this.enabled.has(GL.TEXTURE_2D) && this.client.has(GL.TEXTURE_COORD_ARRAY) ? 1 : 0;
    const palette = this.enabled.has(GL.MATRIX_PALETTE_OES) && this.client.has(GL.MATRIX_INDEX_ARRAY_OES) ? 1 : 0;
    const nw = palette ? Math.min(3, (this.arrays[GL.MATRIX_INDEX_ARRAY_OES] || { size: 1 }).size) : 0;
    const alpha = this.enabled.has(GL.ALPHA_TEST) ? this.alphaFunc : 0x207;
    const lit = this.enabled.has(GL.LIGHTING) ? 1 : 0;
    const p = this.program([hasColor, hasTex, hasTex ? this.texEnv : 0, alpha, palette, nw, lit].join(','));
    gl.useProgram(p.prog);
    const proj = this.stack[GL.PROJECTION][this.stack[GL.PROJECTION].length - 1];
    const mv = this.stack[GL.MODELVIEW][this.stack[GL.MODELVIEW].length - 1];
    gl.uniformMatrix4fv(p.u.u_mvp, false, mul(proj, mv, MVP));
    gl.uniformMatrix4fv(p.u.u_proj, false, proj);
    gl.uniformMatrix4fv(p.u.u_texm, false, this.stack[GL.TEXTURE][this.stack[GL.TEXTURE].length - 1]);
    if (palette) { for (let i = 0; i < 9; i++) PAL.set(this.palette[i], i * 16); gl.uniformMatrix4fv(p.u.u_pal, false, PAL); }
    let col = [1, 1, 1, 1];
    if (lit) col = [0, 1, 2, 3].map((i) => i === 3 ? this.matDiffuse[3] : Math.min(1, this.matEmission[i] + this.matAmbient[i] * this.ambient[i]));
    gl.uniform4fv(p.u.u_color, col);
    gl.uniform1i(p.u.u_t, 0);
    gl.uniform1f(p.u.u_aref, this.alphaRef);
    if (!this.attrib(0, GL.VERTEX_ARRAY, first, count)) return;
    this.attrib(1, GL.COLOR_ARRAY, first, count);
    this.attrib(2, GL.TEXTURE_COORD_ARRAY, first, count);
    if (palette) { this.attrib(3, GL.MATRIX_INDEX_ARRAY_OES, first, count); this.attrib(4, GL.WEIGHT_ARRAY_OES, first, count); }
    else { gl.disableVertexAttribArray(3); gl.disableVertexAttribArray(4); }
    gl.drawArrays(mode, first, count);
  }
}
