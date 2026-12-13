/* audio.c - sound: AudioSession, AudioFile (WAV and MP3), AudioQueue (the music) and OpenAL
 * (sound effects), played by the page with Web Audio (web/audio.js).
 *
 * Music: the game reads MP3 packets with AudioFileReadPackets and queues them on an AudioQueue.
 * Here the page plays the whole MP3 file instead (the queued data itself is not used): a queue
 * plays the file whose packets were last queued on it. The game measures song time from the
 * moment its "is running" listener is called (SoundTrack: gettimeofday there), so the page calls
 * music_started() when the music is really heard (after decoding, plus the output latency).
 */
#include "objc.h"

u32 gstatic(u32 n);
const char *nsstr(u32 o);
int vfs_read_all(const char *path, u32 *bytes, u32 *len);
WASM_IMPORT(js_music_load) void js_music_load(const char *path, const void *bytes, u32 len);   /* (the page keeps decoded music by path) */
WASM_IMPORT(js_music_start) void js_music_start(int queue, const char *path);
WASM_IMPORT(js_music_stop) void js_music_stop(int queue);
WASM_IMPORT(js_music_volume) void js_music_volume(int queue, float v);
WASM_IMPORT(js_al_buffer) void js_al_buffer(int buf, const void *pcm, u32 len, int format, int freq);
WASM_IMPORT(js_al_play) void js_al_play(int src, int buf, float gain, float pitch, int loop);
WASM_IMPORT(js_al_stop) void js_al_stop(int src);
WASM_IMPORT(js_al_playing) int js_al_playing(int src);
WASM_IMPORT(js_al_gain) void js_al_gain(int src, float gain);

static u32 fourcc(const char *s) { return (u32)(u8)s[0] << 24 | (u32)(u8)s[1] << 16 | (u32)(u8)s[2] << 8 | (u8)s[3]; }
#define ERR_PROP 0x7074793Fu                   /* 'pty?' */

/* ---------------------------------------------------------------- AudioSession */
void I__AudioSessionInitialize(Cpu *c) { c->r[0] = 0; }
void I__AudioSessionSetProperty(Cpu *c) { c->r[0] = 0; }
void I__AudioSessionSetActive(Cpu *c) { c->r[0] = 0; }
void I__AudioSessionGetProperty(Cpu *c) {      /* (id, UInt32 *size, void *data): "other audio playing" etc. = 0 */
    if (c->r[2]) { u32 n = c->r[1] ? MR32(c->r[1]) : 4; memset(gptr(c->r[2]), 0, n > 64 ? 64 : n); }
    c->r[0] = 0;
}

static u32 file_of_last_read;
/* ---------------------------------------------------------------- AudioFile */
typedef struct {
    u32 data, len;              /* the whole file, in guest memory */
    int mp3;
    u32 audio_off, audio_len;   /* where the sound data is */
    double rate; u32 channels, bits;
    u32 npackets, *poff, *plen, maxpacket;
    int music_loaded;
    int serial;                 /* unique number of this opened file (for the log) */
    char *name;                 /* its path: the page keeps decoded music by path */
} AFile;
#define MAXAF 64
static AFile *afiles[MAXAF];

static u32 le32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 le16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }

static void parse_wav(AFile *f) {
    const u8 *d = (const u8 *)gptr(f->data);
    for (u32 p = 12; p + 8 <= f->len;) {
        u32 n = le32(d + p + 4);
        if (!memcmp(d + p, "fmt ", 4)) { f->channels = le16(d + p + 10); f->rate = le32(d + p + 12); f->bits = le16(d + p + 22); }
        if (!memcmp(d + p, "data", 4)) { f->audio_off = p + 8; f->audio_len = n > f->len - p - 8 ? f->len - p - 8 : n; break; }
        p += 8 + n + (n & 1);
    }
}
static void parse_mp3(AFile *f) {               /* frame table: MPEG-1/2 layer III */
    static const int br1[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
    static const int br2[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
    static const int sr[4] = { 44100, 48000, 32000, 0 };
    const u8 *d = (const u8 *)gptr(f->data);
    u32 p = 0, cap = 4096;
    if (f->len > 10 && !memcmp(d, "ID3", 3)) p = 10 + ((u32)(d[6] & 127) << 21 | (u32)(d[7] & 127) << 14 | (u32)(d[8] & 127) << 7 | (d[9] & 127));
    f->audio_off = p;
    f->poff = hmalloc(cap * 4); f->plen = hmalloc(cap * 4);
    while (p + 4 <= f->len) {
        if (d[p] != 0xFF || (d[p + 1] & 0xE0) != 0xE0) { p++; continue; }
        int ver = (d[p + 1] >> 3) & 3, layer = (d[p + 1] >> 1) & 3, bri = d[p + 2] >> 4, sri = (d[p + 2] >> 2) & 3, pad = (d[p + 2] >> 1) & 1;
        if (layer != 1 || bri == 0 || bri == 15 || sri == 3 || ver == 1) { p++; continue; }
        int rate = sr[sri] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
        int kbps = ver == 3 ? br1[bri] : br2[bri];
        u32 len = ver == 3 ? (u32)(144000 * kbps / rate + pad) : (u32)(72000 * kbps / rate + pad);
        if (len < 4) { p++; continue; }
        if (!f->npackets) { f->rate = rate; f->channels = ((d[p + 3] >> 6) == 3) ? 1 : 2; }
        if (f->npackets == cap) { u32 *a = hmalloc(cap * 8), *b = hmalloc(cap * 8); memcpy(a, f->poff, cap * 4); memcpy(b, f->plen, cap * 4); f->poff = a; f->plen = b; cap *= 2; }
        f->poff[f->npackets] = p; f->plen[f->npackets] = len > f->len - p ? f->len - p : len; f->npackets++;
        if (len > f->maxpacket) f->maxpacket = len;
        p += len;
    }
    f->audio_len = p - f->audio_off;
}
int hfmt_s(char *, int, const char *, ...);   /* (libc.c) */
static char *opening_path;                     /* (set while -[SoundTrack initWithPath:loadStyle:] runs: see below) */
static int af_new(u32 data, u32 len, const char *name) {
    int k = 1; while (k < MAXAF && afiles[k]) k++;
    if (k == MAXAF) return 0;
    static int serials;
    AFile *f = hcalloc(sizeof(AFile)); f->data = data; f->len = len; f->serial = ++serials;
    const u8 *d = (const u8 *)gptr(data);
    if (len > 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) parse_wav(f);
    else { f->mp3 = 1; parse_mp3(f); }
    afiles[k] = f;
    {   /* a file opened through callbacks has no path: give it a name of its own (never shared) */
        char tmp[48]; const char *nm = name;
        if ((!nm || nm[0] == '(') && opening_path) nm = opening_path;      /* (inside -[SoundTrack initWithPath:loadStyle:]) */
        else if (!nm || nm[0] == '(') { hfmt_s(tmp, sizeof tmp, "(opened by callbacks #%d)", f->serial); nm = tmp; }
        f->name = hmalloc((u32)strlen(nm) + 1); strcpy(f->name, nm);
    }
    return k;
}
void I__AudioFileOpenURL(Cpu *c) {              /* (CFURLRef (our string), perms, typeHint, AudioFileID *out) */
    const char *path = nsstr(c->r[0]); u32 b, n;
    if (!path || !vfs_read_all(path, &b, &n)) { LOG("[audio] no file %s", path ? path : "?"); c->r[0] = 0x6E6F7065; return; }   /* 'nope' */
    int k = af_new(b, n, path);
    MW32(c->r[3], (u32)k); c->r[0] = 0;
}
void I__AudioFileOpenWithCallbacks(Cpu *c) {    /* (client, read, write, getSize, setSize, typeHint, AudioFileID *out): read it all through the game's callbacks */
    u32 client = c->r[0], readf = c->r[1], sizef = c->r[3], out = arg(c, 6);
    u32 a1[1] = { client };
    u64 size = guest_call64(sizef, 1, a1);
    u32 n = (u32)size, b = gmalloc(n + 1), got = gmalloc(4);
    /* OSStatus read(void *client, SInt64 position, UInt32 requestCount, void *buffer, UInt32 *actualCount): position takes 2 words */
    u32 a[6] = { client, 0, 0, n, b, got };
    guest_call(readf, 6, a);
    int k = af_new(b, MR32(got) ? MR32(got) : n, "(callbacks)");
    gfree(got);
    MW32(out, (u32)k); c->r[0] = 0;
}
static AFile *af(u32 id) { return id < MAXAF ? afiles[id] : 0; }
void I__AudioFileClose(Cpu *c) { AFile *f = af(c->r[0]); if (f) { gfree(f->data); afiles[c->r[0]] = 0; } c->r[0] = 0; }
static void put_asbd(u32 a, AFile *f) {
    union { double d; u32 u[2]; } r; r.d = f->rate;
    MW32(a, r.u[0]); MW32(a + 4, r.u[1]);
    if (f->mp3) { MW32(a + 8, fourcc(".mp3")); MW32(a + 12, 0); MW32(a + 16, 0); MW32(a + 20, 1152); MW32(a + 24, 0); MW32(a + 28, f->channels); MW32(a + 32, 0); }
    else {
        u32 bpf = f->channels * f->bits / 8;
        MW32(a + 8, fourcc("lpcm")); MW32(a + 12, 0xC);   /* signed integer, packed */
        MW32(a + 16, bpf); MW32(a + 20, 1); MW32(a + 24, bpf); MW32(a + 28, f->channels); MW32(a + 32, f->bits);
    }
    MW32(a + 36, 0);
}
void I__AudioFileGetProperty(Cpu *c) {          /* (file, prop, UInt32 *ioSize, void *out) */
    AFile *f = af(c->r[0]); u32 prop = c->r[1], sz = c->r[2], out = c->r[3];
    if (!f) { c->r[0] = 0x2D3F3F3F; return; }
    c->r[0] = 0;
    if (prop == fourcc("dfmt")) { put_asbd(out, f); MW32(sz, 40); }
    else if (prop == fourcc("bcnt")) { MW32(out, f->audio_len); MW32(out + 4, 0); MW32(sz, 8); }
    else if (prop == fourcc("pcnt")) { u32 n = f->mp3 ? f->npackets : f->audio_len / (f->channels * f->bits / 8 ? f->channels * f->bits / 8 : 1); MW32(out, n); MW32(out + 4, 0); MW32(sz, 8); }
    else if (prop == fourcc("psze") || prop == fourcc("pkub")) { MW32(out, f->mp3 ? f->maxpacket : f->channels * f->bits / 8); MW32(sz, 4); }
    else if (prop == fourcc("edur")) { union { double d; u32 u[2]; } r; r.d = f->mp3 ? f->npackets * 1152.0 / f->rate : f->audio_len / (f->rate * f->channels * f->bits / 8); MW32(out, r.u[0]); MW32(out + 4, r.u[1]); MW32(sz, 8); }
    else { c->r[0] = ERR_PROP; }
}
void I__AudioFileGetPropertyInfo(Cpu *c) {      /* (file, prop, UInt32 *size, UInt32 *writable) */
    u32 prop = c->r[1], n = prop == fourcc("dfmt") ? 40 : (prop == fourcc("bcnt") || prop == fourcc("pcnt") || prop == fourcc("edur")) ? 8 : (prop == fourcc("psze") || prop == fourcc("pkub")) ? 4 : 0;
    if (c->r[2]) MW32(c->r[2], n);
    if (c->r[3]) MW32(c->r[3], 0);
    c->r[0] = n ? 0 : ERR_PROP;
}
void I__AudioFileReadBytes(Cpu *c) {            /* (file, useCache, SInt64 start (2 words), UInt32 *ioNumBytes, void *buf) */
    AFile *f = af(c->r[0]); u32 start = c->r[2], io = arg(c, 4), buf = arg(c, 5);
    if (!f) { c->r[0] = 0x2D3F3F3F; return; }
    u32 n = MR32(io); if (start >= f->audio_len) n = 0; else if (n > f->audio_len - start) n = f->audio_len - start;
    memcpy(gptr(buf), gptr(f->data + f->audio_off + start), n);
    MW32(io, n); c->r[0] = n ? 0 : 0xFFFFFFD9u;   /* (kAudioFileEndOfFileError = -39) */
}
void I__AudioFileReadPackets(Cpu *c) {          /* (file, useCache, UInt32 *outBytes, AudioStreamPacketDescription *descs, SInt64 start (2 words), UInt32 *ioNumPackets, void *buf) */
    AFile *f = af(c->r[0]); u32 outBytes = c->r[2], descs = c->r[3], start = arg(c, 4), io = arg(c, 6), buf = arg(c, 7);
    if (!f) { c->r[0] = 0x2D3F3F3F; return; }
    file_of_last_read = c->r[0];                  /* (the next AudioQueueEnqueueBuffer plays this file) */
    u32 want = MR32(io), n = 0, bytes = 0;
    if (f->mp3) {
        for (; n < want && start + n < f->npackets; n++) {
            u32 k = start + n;
            memcpy(gptr(buf + bytes), gptr(f->data + f->poff[k]), f->plen[k]);
            if (descs) { MW32(descs + 16 * n, bytes); MW32(descs + 16 * n + 4, 0); MW32(descs + 16 * n + 8, 0); MW32(descs + 16 * n + 12, f->plen[k]); }
            bytes += f->plen[k];
        }
    } else {
        u32 bpf = f->channels * f->bits / 8, total = f->audio_len / bpf;
        if (start < total) { n = want < total - start ? want : total - start; bytes = n * bpf; memcpy(gptr(buf), gptr(f->data + f->audio_off + start * bpf), bytes); }
    }
    MW32(io, n); MW32(outBytes, bytes);
    c->r[0] = 0;
}

/* ---------------------------------------------------------------- AudioQueue (the music) */
typedef struct { u32 cb, user, prop_proc, prop_user; int file, running; float volume; u32 bufs[16]; int nbufs; } Queue;
#define MAXQ 8
static Queue queues[MAXQ];
static int queue_of(u32 id) { return id >= 1 && id < MAXQ && queues[id].cb ? (int)id : 0; }
void I__AudioQueueNewOutput(Cpu *c) {           /* (format, callback, userData, runLoop, mode, flags, AudioQueueRef *out) */
    int k = 1; while (k < MAXQ && queues[k].cb) k++;
    if (k == MAXQ) { c->r[0] = 0x2D3F3F3F; return; }
    memset(&queues[k], 0, sizeof(Queue)); queues[k].cb = c->r[1] ? c->r[1] : 1; queues[k].user = c->r[2]; queues[k].volume = 1;
    MW32(arg(c, 6), (u32)k); c->r[0] = 0;
}
void I__AudioQueueAllocateBuffer(Cpu *c) {      /* (queue, size, AudioQueueBufferRef *out) */
    u32 size = c->r[1], b = gmalloc(28), data = gmalloc(size ? size : 4);
    MW32(b, size); MW32(b + 4, data); MW32(b + 8, 0); MW32(b + 12, 0); MW32(b + 16, 0); MW32(b + 20, 0); MW32(b + 24, 0);
    MW32(c->r[2], b); c->r[0] = 0;
}
void I__AudioQueueFreeBuffer(Cpu *c) { u32 b = c->r[1]; if (b) { gfree(MR32(b + 4)); gfree(b); } c->r[0] = 0; }
void I__AudioQueueEnqueueBuffer(Cpu *c) {       /* (queue, buffer, numDescs, descs): the data is not used - see the top */
    int q = queue_of(c->r[0]); if (q && file_of_last_read) queues[q].file = (int)file_of_last_read;
    c->r[0] = 0;
}
void I__AudioQueuePrime(Cpu *c) { if (c->r[2]) MW32(c->r[2], 0); c->r[0] = 0; }
void I__AudioQueueAddPropertyListener(Cpu *c) { int q = queue_of(c->r[0]); if (q && c->r[1] == fourcc("aqrn")) { queues[q].prop_proc = c->r[2]; queues[q].prop_user = c->r[3]; } c->r[0] = 0; }
void I__AudioQueueGetProperty(Cpu *c) {         /* (queue, prop, void *out, UInt32 *ioSize) */
    int q = queue_of(c->r[0]);
    if (c->r[1] == fourcc("aqrn")) { MW32(c->r[2], q ? (u32)queues[q].running : 0); if (c->r[3]) MW32(c->r[3], 4); c->r[0] = 0; return; }
    c->r[0] = ERR_PROP;
}
void I__AudioQueueSetProperty(Cpu *c) { c->r[0] = 0; }
void I__AudioQueueSetParameter(Cpu *c) {        /* (queue, param, float value): 1 = volume */
    int q = queue_of(c->r[0]);
    if (q && c->r[1] == 1) { queues[q].volume = argf(c, 2); js_music_volume(q, queues[q].volume); }
    c->r[0] = 0;
}
static void tell_running(int q, int running) {
    queues[q].running = running;
    if (queues[q].prop_proc) { u32 a[3] = { queues[q].prop_user, (u32)q, fourcc("aqrn") }; guest_call(queues[q].prop_proc, 3, a); }
}
void I__AudioQueueStart(Cpu *c) {
    int q = queue_of(c->r[0]);
    if (q) {
        AFile *f = af((u32)queues[q].file);
        if (f && !f->music_loaded)   /* (WAV music too: the browser decodes both) */ { js_music_load(f->name, gptr(f->data), f->len); f->music_loaded = 1; }
        LOG("[audio] music starts (queue %d, file %d)", q, f ? f->serial : 0);
        js_music_start(q, f ? f->name : "");   /* -> music_started() when it is heard */
    }
    c->r[0] = 0;
}
void I__AudioQueueStop(Cpu *c) { int q = queue_of(c->r[0]); if (q) { js_music_stop(q); if (queues[q].running) tell_running(q, 0); } c->r[0] = 0; }
void I__AudioQueueFlush(Cpu *c) { c->r[0] = 0; }
void I__AudioQueueDispose(Cpu *c) { int q = queue_of(c->r[0]); if (q) { js_music_stop(q); memset(&queues[q], 0, sizeof(Queue)); } c->r[0] = 0; }
/* ago_ms: the music began that long ago (it started into the song after decoding, or the Timing setting asks for
   an earlier start). The game reads the clock inside the "running" callback to record the start, so during that
   one call the clock reads ago_ms earlier (libc.c: clock_bias_ms). */
extern double clock_bias_ms;
/* Song time from the audio clock. The game's song time is -[SoundTrack getCurrentTime]: the clock now minus the
   clock when the music started. That method is wrapped (ST_getCurrentTime, installed by audio_install_song_clock):
   while it runs, the clock reads song_start_wall + the position of the music being heard (js_song_pos_ms,
   from the browser's audio clock). So song time follows the music exactly, with no drift from the wall clock.
   Everything else in the game keeps the normal clock. */
WASM_IMPORT(js_song_pos_ms) double js_song_pos_ms(int q);   /* the music heard now, ms into the song (minus Timing); < -1e8: none */
int song_clock_active; double song_start_wall; static int song_q;
static u32 st_orig;
void ST_getCurrentTime(Cpu *c) { song_clock_active++; call_addr(c, st_orig); song_clock_active--; }
double song_clock_ms(void) { double p = js_song_pos_ms(song_q); return p < -1e8 ? -1e9 : song_start_wall + p; }
/* The game opens its music inside -[SoundTrack initWithPath:loadStyle:] through callbacks, which carry no path.
   That method is wrapped too: while it runs, the path it was given names the file opened (af_new), so the page
   can keep decoded music by path and preload the full song while its preview plays. */
static u32 st_init_orig;
void ST_initWithPath(Cpu *c) {
    const char *p = nsstr(c->r[2]);
    char *keep = 0; if (p) { keep = hmalloc((u32)strlen(p) + 1); strcpy(keep, p); }
    char *before = opening_path; opening_path = keep;
    call_addr(c, st_init_orig);
    opening_path = before;
}
void audio_install_song_clock(void) {
    u32 w = native_addr("SoundTrack(song clock)", "getCurrentTime");
    st_orig = objc_swap_imp("SoundTrack", "getCurrentTime", w);
    st_init_orig = objc_swap_imp("SoundTrack", "initWithPath:loadStyle:", native_addr("SoundTrack(song clock)", "initWithPath:loadStyle:"));
    LOG(st_orig ? "[audio] song time follows the audio clock" : "[audio] SoundTrack getCurrentTime not found: song time from the wall clock");
}
WASM_EXPORT(music_started) void music_started(int q, double ago_ms) {
    if (!queue_of((u32)q)) return;
    song_q = q; song_start_wall = js_wall() - (ago_ms > 0 ? ago_ms : 0);
    clock_bias_ms = ago_ms > 0 ? ago_ms : 0;
    tell_running(q, 1);
    clock_bias_ms = 0;
}
WASM_EXPORT(music_ended) void music_ended(int q) { if (queue_of((u32)q) && queues[q].running) tell_running(q, 0); }

/* ---------------------------------------------------------------- OpenAL (sound effects) */
typedef struct { int buf; float gain, pitch; int loop; } Source;
#define MAXSRC 64
static Source sources[MAXSRC]; static int nsrc = 1, nbuf = 1;
void I__alcOpenDevice(Cpu *c) { c->r[0] = 0xA1D0; }
void I__alcCreateContext(Cpu *c) { c->r[0] = 0xA1C0; }
void I__alcMakeContextCurrent(Cpu *c) { c->r[0] = 1; }
void I__alcDestroyContext(Cpu *c) { (void)c; }
void I__alcCloseDevice(Cpu *c) { c->r[0] = 1; }
#define EXTRA_ADDR 0x001bff00u                  /* cpu.c: extra_call(k) for EXTRA_ADDR + 4*k */
void I__alcGetProcAddress(Cpu *c) {
    const char *n = gptr(c->r[1]);
    if (!strcmp(n, "alBufferDataStatic")) c->r[0] = EXTRA_ADDR;
    else if (!strcmp(n, "alcMacOSXMixerOutputRate")) c->r[0] = EXTRA_ADDR + 4;
    else { LOG("[audio] alcGetProcAddress(%s): not there", n); c->r[0] = 0; }
}
void al_buffer_data_static(Cpu *c) {            /* (buffer, format, data, size, freq) */
    js_al_buffer((int)c->r[0], gptr(c->r[2]), c->r[3], (int)c->r[1], (int)arg(c, 4));
}
void alc_mixer_rate(Cpu *c) { (void)c; }
void I__alGetError(Cpu *c) { c->r[0] = 0; }
void I__alListener3f(Cpu *c) { (void)c; }
void I__alGenBuffers(Cpu *c) { for (u32 i = 0; i < c->r[0]; i++) MW32(c->r[1] + 4 * i, (u32)nbuf++); }
void I__alDeleteBuffers(Cpu *c) { (void)c; }
void I__alGenSources(Cpu *c) { for (u32 i = 0; i < c->r[0]; i++) { int s = nsrc < MAXSRC ? nsrc++ : MAXSRC - 1; sources[s].gain = 1; sources[s].pitch = 1; MW32(c->r[1] + 4 * i, (u32)s); } }
void I__alDeleteSources(Cpu *c) { for (u32 i = 0; i < c->r[0]; i++) js_al_stop((int)MR32(c->r[1] + 4 * i)); }
static Source *src(u32 s) { return s && s < MAXSRC ? &sources[s] : 0; }
void I__alSourcei(Cpu *c) {                     /* (source, param, value) */
    Source *s = src(c->r[0]); if (!s) return;
    if (c->r[1] == 0x1009) s->buf = (int)c->r[2];          /* AL_BUFFER */
    else if (c->r[1] == 0x1007) s->loop = (int)c->r[2];    /* AL_LOOPING */
}
void I__alSourcef(Cpu *c) {
    Source *s = src(c->r[0]); if (!s) return;
    if (c->r[1] == 0x100A) { s->gain = argf(c, 2); js_al_gain((int)c->r[0], s->gain); }   /* AL_GAIN */
    else if (c->r[1] == 0x1003) s->pitch = argf(c, 2);                                    /* AL_PITCH */
}
void I__alSourcePlay(Cpu *c) { Source *s = src(c->r[0]); if (s) js_al_play((int)c->r[0], s->buf, s->gain, s->pitch, s->loop); }
void I__alSourceStop(Cpu *c) { js_al_stop((int)c->r[0]); }
void I__alSourceRewind(Cpu *c) { js_al_stop((int)c->r[0]); }
void I__alGetSourcei(Cpu *c) {                  /* (source, param, ALint *out): AL_SOURCE_STATE */
    if (c->r[1] == 0x1010) MW32(c->r[2], js_al_playing((int)c->r[0]) ? 0x1012 : 0x1014);
    else if (c->r[1] == 0x1009) { Source *s = src(c->r[0]); MW32(c->r[2], s ? (u32)s->buf : 0); }
    else MW32(c->r[2], 0);
}
void I__alSourceUnqueueBuffers(Cpu *c) { (void)c; }
