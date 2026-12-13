#!/usr/bin/env python3
"""ddrs_patch - put your own StepMania songs into a copy of your DDR S .ipa (for the DDR S web page).

    python ddrs_patch.py list  "DDR_S.ipa"
    python ddrs_patch.py patch "DDR_S.ipa" "Custom Songs" [--slots slots.txt] [--out NEW.ipa]

What it does (labelled, so later fixes know what they rely on):
  * Each song replaces one of the game's 27 song slots (the game's song tables have a fixed size).
    The two "Lesson by DJ" slots (25, 26) are never used.
  * Per slot it writes, under the slot's own file names (read from YOUR program file, not built in):
      <code>.ssq        the charts (converted with sm2ddr.py, 150 ticks/s: the game accepts 75 or 150)
      <music>.mp3       the song;  <preview>.mp3: a 15 s preview
      <title tex>.pvr   a 256x32 title image (16-bit RGBA 4444, PVR v2: the same format as the game's)
  * It adds custom_songs.json: the web page reads it when the game starts and puts each song's
    title, BPM, difficulty ratings, max combos, length and groove radar into the game's tables.
    The program file itself is never changed (the page checks it is exactly version 1.1.5).
  * Your .ipa is only read. The result is a NEW .ipa next to it.
Needs: Python 3.9+, Pillow, numpy, and ffmpeg on PATH (or ffmpeg.exe next to this file).
"""
import argparse, io, json, math, os, shutil, struct, subprocess, sys, zipfile, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import sm2ddr  # noqa: E402  (the DDR X recomp's StepMania reader and SSQ writer)

# ---------------------------------------------------------------- the one program version this works with
EXE_SIZE, EXE_CRC = 1917984, 0x91365491          # DDR S European 1.1.5 (same check as the web page)
# Addresses in that program (found by reading it; see the DDR S web README):
TAB_CODE = 0x113400       # NSString* per slot: chart name (<code>.ssq)
TAB_MP3 = 0x112EAC        # NSString* per slot: song file
TAB_PREVIEW = 0x112F18    # NSString* per slot: preview file
TAB_NAMETEX_EN = 0x1151A8 # NSString* per slot: title texture (English / other languages)
TAB_NAMETEX_JA = 0x115214 # NSString* per slot: title texture (Japanese)
TAB_TITLE = 0x112DB8      # NSString* per slot: title text
# (the web page's songs.js holds the addresses of the number tables it fills from custom_songs.json)
SLOTS = 27
NEVER = {25, 26}          # "Lesson by DJ" (tutorial)
TPS = 150

DIFF_ORDER = [4, 1, 2, 3]  # the game's per-slot rows: beginner, basic, difficult, expert (SSQ difficulty ids)


def die(msg):
    print("error: " + msg)
    sys.exit(1)


# ---------------------------------------------------------------- reading the program (Mach-O, 32-bit)
class Exe:
    def __init__(self, data):
        self.d = data
        if struct.unpack_from("<I", data, 0)[0] != 0xFEEDFACE:
            die("the program in this .ipa is not a 32-bit iPhone program")
        ncmds = struct.unpack_from("<I", data, 16)[0]
        self.segs, p = [], 28
        for _ in range(ncmds):
            cmd, size = struct.unpack_from("<II", data, p)
            if cmd == 1:
                vm, vs, fo, fs = struct.unpack_from("<IIII", data, p + 24)
                self.segs.append((vm, vs, fo, fs))
            p += size

    def u32(self, a):
        for vm, vs, fo, fs in self.segs:
            if vm <= a < vm + vs:
                return struct.unpack_from("<I", self.d, fo + a - vm)[0]
        raise ValueError(hex(a))

    def read(self, a, n):
        for vm, vs, fo, fs in self.segs:
            if vm <= a < vm + vs:
                return self.d[fo + a - vm: fo + a - vm + n]
        raise ValueError(hex(a))

    def nsstring(self, a):       # a constant NSString: {isa, flags, chars, length}
        flags, chars, n = self.u32(a + 4), self.u32(a + 8), self.u32(a + 12)
        if flags & 0x10:
            return self.read(chars, 2 * n).decode("utf-16-le")
        return self.read(chars, n).decode("latin-1")

    def table(self, base):
        return [self.nsstring(self.u32(base + 4 * i)) for i in range(SLOTS)]


def open_ipa(path):
    z = zipfile.ZipFile(path)
    names = z.namelist()
    app = next((n.split("/")[1] for n in names if n.startswith("Payload/") and n.count("/") >= 2 and n.split("/")[1].endswith(".app")), None)
    if not app:
        die("this is not an .ipa (no Payload/*.app inside)")
    prefix = f"Payload/{app}/"
    exe = z.read(prefix + "DDRSEU") if prefix + "DDRSEU" in names else None
    if exe is None:
        die("this .ipa has no DDRSEU program: it must be DDR S")
    if len(exe) != EXE_SIZE or (zlib.crc32(exe) & 0xFFFFFFFF) != EXE_CRC:
        die("this .ipa holds a different version of DDR S; this tool needs the European version 1.1.5")
    return z, prefix, Exe(exe)


def slot_files(exe):
    code, mp3, prev, en, ja, title = (exe.table(t) for t in (TAB_CODE, TAB_MP3, TAB_PREVIEW, TAB_NAMETEX_EN, TAB_NAMETEX_JA, TAB_TITLE))
    return [dict(slot=i, code=code[i], mp3=mp3[i], preview=prev[i], tex_en=en[i], tex_ja=ja[i], title=title[i]) for i in range(SLOTS)]


# ---------------------------------------------------------------- charts
def read_chunks(data):
    out, p = [], 0
    while p + 4 <= len(data):
        n = struct.unpack_from("<I", data, p)[0]
        if n == 0:
            break
        kind, param, count = struct.unpack_from("<HHI", data, p + 4)
        out.append((kind, param, count, data[p:p + n]))
        p += n
    return out


def build_ssq(song):
    """The song's charts as a DDR S .ssq, plus per-row (feet, max combo, chart) for the game's tables."""
    args = argparse.Namespace(tps=TPS)
    data, levels, shift = sm2ddr.convert_charts(song, args)
    chunks = read_chunks(data)
    head = [c for c in chunks if c[0] != 3]
    single = {c[1] >> 8: c for c in chunks if c[0] == 3 and (c[1] & 0xFF) == 0x14 and (c[1] >> 8) in DIFF_ORDER}
    if not single:
        raise sm2ddr.ConvertError("no dance-single Beginner/Easy/Medium/Hard chart (DDR S has only those four)")
    # every slot needs all four (beginner, basic, difficult, expert): a missing one gets the nearest chart
    order = DIFF_ORDER
    have = [d for d in order if d in single]
    for d in order:
        if d not in single:
            near = min(have, key=lambda h: abs(order.index(h) - order.index(d)))
            b = bytearray(single[near][3]); struct.pack_into("<H", b, 6, d << 8 | 0x14)
            single[d] = (3, d << 8 | 0x14, single[near][2], bytes(b))
            levels_from = {4: 0, 1: 1, 2: 2, 3: 3}
            levels[levels_from[d]] = levels[levels_from[near]]
            sm2ddr.note(f"no {['Beginner','Basic','Difficult','Expert'][order.index(d)]} chart: the {['Beginner','Basic','Difficult','Expert'][order.index(near)]} chart is used for it too")
    dropped = [c for c in chunks if c[0] == 3 and c not in single.values()]
    if dropped:
        sm2ddr.note(f"{len(dropped)} doubles / Challenge charts left out (DDR S has single Beginner-Expert only)")
    body = b"".join(c[3] for c in head)
    for diff in sorted(single):
        c = single[diff]
        body += c[3]
        # each DDR S song has a second, matching set (style 0x18): the same chart
        b = bytearray(c[3]); struct.pack_into("<H", b, 6, diff << 8 | 0x18); body += bytes(b)
    rows = []
    for k, diff in enumerate(DIFF_ORDER):
        meter = levels[{4: 0, 1: 1, 2: 2, 3: 3}[diff]]        # sm2ddr's single level slots: 0 beginner, 1 easy, 2 medium, 3 hard
        c = single.get(diff)
        rows.append(dict(diff=diff, feet=max(1, min(10, meter)) if c else 0, combo=c[2] if c else 0, chunk=c[3] if c else None))
    last = max(max(struct.unpack_from(f"<{c[2]}i", c[3], 12)) for c in single.values())
    bars = max(1, math.ceil(last / 4096))                       # Training Mode's "Bar End" (the game's bar-count table)
    return body + b"\0\0\0\0", rows, shift, bars


def radar(chunk, seconds, bpm):
    """A rough groove radar (stream, voltage, air, freeze, chaos) from a chart: an approximation of the
    arcade formulas, scaled like the game's own values (about 0-6). Labelled: approximate, not Konami's."""
    if not chunk:
        return [0.0] * 5
    n = struct.unpack_from("<I", chunk, 8)[0]
    offs = struct.unpack_from(f"<{n}i", chunk, 12)
    panels = chunk[12 + 4 * n: 12 + 5 * n]
    steps = [p for p in panels if p]
    jumps = sum(1 for p in steps if bin(p).count("1") >= 2)
    freezes = sum(1 for p in panels if p == 0)
    dens = len(steps) / max(1.0, seconds)
    peak = 0
    for i in range(len(offs)):                          # most steps in any 4 measures (4 * 4096 units)
        j = i
        while j < len(offs) and offs[j] - offs[i] < 4 * 4096:
            j += 1
        peak = max(peak, j - i)
    odd = sum(1 for o in offs if o % 1024 not in (0, 512))   # off the 8th-note grid
    vals = [dens / 1.3, peak / 22.0, jumps / max(1, len(steps)) * 12, freezes / max(1, len(steps)) * 25, odd / max(1, len(steps)) * 10 + bpm / 400]
    return [round(max(0.0, min(6.0, v)), 2) for v in vals]


# ---------------------------------------------------------------- audio
def ffmpeg_exe():
    local = HERE / "ffmpeg.exe"
    if local.exists():
        return str(local)
    exe = shutil.which("ffmpeg")
    if not exe:
        die("ffmpeg was not found: put ffmpeg.exe next to this script, or install it on PATH")
    return exe


def make_mp3(src, shift, start=None, length=None, fade=False):
    args = [ffmpeg_exe(), "-v", "error"]
    if start is not None:
        args += ["-ss", f"{max(0.0, start):.3f}", "-t", f"{length:.3f}"]
    args += ["-i", str(src)]
    filt = ["aformat=sample_rates=44100:channel_layouts=stereo"]
    if shift > 0 and start is None:
        filt.append(f"adelay={round(shift * 1000)}:all=1")
    if fade:
        filt += ["afade=t=in:d=0.5", f"afade=t=out:st={max(0, length - 1.5):.3f}:d=1.5"]
    # plain MP3 frames like the game's own files: no ID3 tag, no Xing/LAME info frame
    args += ["-af", ",".join(filt), "-map_metadata", "-1", "-c:a", "libmp3lame", "-b:a", "160k",
             "-id3v2_version", "0", "-write_id3v1", "0", "-write_xing", "0", "-f", "mp3", "-"]
    run = subprocess.run(args, capture_output=True)
    if run.returncode or not run.stdout:
        raise sm2ddr.ConvertError(f"ffmpeg could not make an MP3: {run.stderr[:300]!r}")
    return run.stdout


# The game's MP3 files are stored with the two 4-bit halves of every byte from offset 64 on swapped;
# the game swaps them back when it loads a song (found by comparing a file with what the game hands to
# its audio player: every byte from 64 on, nothing before). So ours are stored the same way.
NIBBLE_SWAP = bytes(((x & 15) << 4) | (x >> 4) for x in range(256))
def game_mp3(data):
    return data[:64] + data[64:].translate(NIBBLE_SWAP)


def make_preview(music, song, music_secs):
    """A 8-15 s preview from SAMPLESTART. A missing or impossible start (past the end, negative) uses 30% in;
    if that still fails, the start of the song. A bad preview never makes the song itself skipped."""
    ln = min(15.0, max(8.0, song.sample_length if song.sample_length > 0 else 15.0))
    ln = min(ln, max(1.0, music_secs))
    last = max(0.0, music_secs - ln)
    st = song.sample_start
    if not (0 <= st <= last):
        if st >= 0:
            sm2ddr.note(f"SAMPLESTART {st:.1f} s is past the end of the music: the preview starts 30% in")
        st = last * 0.3
    for s0 in (st, 0.0):
        try:
            return make_mp3(music, 0, start=s0, length=ln, fade=True)
        except sm2ddr.ConvertError as e:
            sm2ddr.note(f"preview at {s0:.1f} s failed ({e}); trying the start of the song")
    raise sm2ddr.ConvertError("could not make a preview from the music")


def mp3_seconds(data):
    # (decode at 1 kHz mono and count the samples)
    run = subprocess.run([ffmpeg_exe(), "-v", "error", "-i", "-", "-f", "s16le", "-ac", "1", "-ar", "1000", "-"], input=data, capture_output=True)
    return len(run.stdout) / 2000.0


# ---------------------------------------------------------------- title image (256x32 RGBA4444 PVR v2)
def title_pvr(title, artist):
    from PIL import Image, ImageDraw, ImageFont
    img = Image.new("RGBA", (256, 32), (0, 0, 0, 0))
    g = ImageDraw.Draw(img)
    def font(size):
        for name in ("arialbd.ttf", "Arial Bold.ttf", "DejaVuSans-Bold.ttf", "LiberationSans-Bold.ttf", "msgothic.ttc", "YuGothB.ttc"):
            try:
                return ImageFont.truetype(name, size)
            except OSError:
                pass
        return ImageFont.load_default()
    for size in range(15, 9, -1):                       # the title, as large as fits
        f = font(size)
        if g.textlength(title, font=f) <= 250:
            break
    g.text((3, 1), title, font=f, fill=(255, 255, 255, 255))
    if artist:
        fa = font(10)
        while g.textlength(artist, font=fa) > 250 and len(artist) > 3:
            artist = artist[:-2] + "…"
        g.text((3, 18), artist, font=fa, fill=(255, 255, 255, 255))
    px = img.load()
    body = bytearray()
    for y in range(32):
        for x in range(256):
            r, gg, b, a = px[x, y]
            body += struct.pack("<H", (r >> 4) << 12 | (gg >> 4) << 8 | (b >> 4) << 4 | (a >> 4))
    # PVR v2 header (52 bytes): size, height, width, mipmaps, flags (0x10 = RGBA4444), data size, bpp, masks, 'PVR!', surfaces
    head = struct.pack("<13I", 52, 32, 256, 0, 0x8010, len(body), 16, 0xF000, 0x0F00, 0x00F0, 0x000F, 0x21525650, 1)
    return head + bytes(body)


# ---------------------------------------------------------------- commands
def find_songs(folder):
    out = []
    for d in sorted(p for p in Path(folder).iterdir() if p.is_dir()):
        sims = sorted(list(d.glob("*.ssc")) + list(d.glob("*.sm")), key=lambda p: (p.suffix != ".ssc", p.name))
        if sims:
            out.append((d, sims[0]))
    return out


def read_slots(path, songs):
    """slots.txt: lines 'SLOT = folder name' (# comments). Unlisted songs take the free slots in order."""
    want = {}
    if path:
        for line in Path(path).read_text(encoding="utf-8").splitlines():
            line = line.split("#")[0].strip()
            if "=" in line:
                k, v = line.split("=", 1)
                want[v.strip().lower()] = int(k)
    used, plan = set(), []
    for d, sim in songs:
        s = want.get(d.name.lower())
        if s is not None:
            if s in NEVER or not 0 <= s < SLOTS:
                die(f"slot {s} can't be used (0-24 only)")
            if s in used:
                die(f"slot {s} is given to two songs")
            used.add(s)
        plan.append([d, sim, s])
    free = [i for i in range(SLOTS) if i not in NEVER and i not in used]
    for p in plan:
        if p[2] is None:
            if not free:
                die("more songs than the 25 slots")
            p[2] = free.pop(0)
    return plan


def cmd_list(a):
    z, prefix, exe = open_ipa(a.ipa)
    print("Slots (the song each one replaces):")
    for s in slot_files(exe):
        mark = "  (not used: tutorial)" if s["slot"] in NEVER else ""
        print(f"  {s['slot']:2d}  {s['title']}{mark}")


def cmd_patch(a):
    src = Path(a.ipa)
    z, prefix, exe = open_ipa(src)
    slots = slot_files(exe)
    songs = find_songs(a.songs)
    if not songs:
        die(f"no song folders with a .sm or .ssc file in {a.songs}")
    plan = read_slots(a.slots, songs)
    out = Path(a.out) if a.out else src.with_name(src.stem + " + custom songs.ipa")
    if out.resolve() == src.resolve():
        die("the new .ipa can't replace your original")
    k = 2
    base = out
    while out.exists() and not a.out:
        out = base.with_name(f"{base.stem} ({k}).ipa"); k += 1
    files, info = {}, []
    for d, sim, slot in plan:
        s = slots[slot]
        print(f"[{slot:2d}] {d.name}  ->  replaces {s['title']}")
        try:
            song = sm2ddr.parse_simfile(sim)
            ssq, rows, shift, bars = build_ssq(song)
            music = sm2ddr.find_file(d, getattr(song, "music", "") or "", ("*.ogg", "*.mp3", "*.wav", "*.flac", "*.opus"))
            if not music:
                raise sm2ddr.ConvertError("no music file found next to the simfile")
            full = make_mp3(music, shift)
            secs = mp3_seconds(full)
            prev = make_preview(music, song, secs - shift)
        except sm2ddr.ConvertError as e:
            print(f"     skipped: {e}")
            continue
        bpms = [b for _, b in song.bpms]
        lo, hi = round(min(bpms)), round(max(bpms))
        title = getattr(song, "title", "") or d.name
        artist = getattr(song, "artist", "") or ""
        files[f"{s['code']}.ssq"] = ssq
        files[s["mp3"]] = game_mp3(full)
        files[s["preview"]] = game_mp3(prev)
        tex = title_pvr(title, artist)
        files[f"{s['tex_en']}.pvr"] = tex
        files[f"{s['tex_ja']}.pvr"] = tex
        info.append(dict(slot=slot, title=title, artist=artist, bpm=[lo, hi if hi != lo else -1],
                         feet=[r["feet"] for r in rows], maxcombo=[r["combo"] for r in rows],
                         seconds=round(secs, 2), bars=bars, radar=[radar(r["chunk"], secs, hi) for r in rows],
                         folder=d.name))
    if not info:
        die("no song could be converted")
    files["custom_songs.json"] = json.dumps(dict(version=1, tool="ddrs_patch", songs=info), ensure_ascii=False, indent=1).encode("utf-8")
    tmp = out.with_name(out.name + ".part")
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as w:
        for item in z.infolist():
            rel = item.filename[len(prefix):] if item.filename.startswith(prefix) else None
            if rel in files:
                continue                                        # replaced below
            w.writestr(item, z.read(item.filename), compress_type=item.compress_type)   # (as it was)
        for rel, data in files.items():
            w.writestr(prefix + rel, data, compress_type=zipfile.ZIP_STORED if rel.endswith(".mp3") else zipfile.ZIP_DEFLATED)
    tmp.replace(out)
    print(f"\nWrote {out}  ({len(info)} songs). Your original .ipa was not changed.")
    if sm2ddr.warnings_seen:
        print(f"{len(sm2ddr.warnings_seen)} warnings above.")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("list"); s.add_argument("ipa")
    s = sub.add_parser("patch"); s.add_argument("ipa"); s.add_argument("songs")
    s.add_argument("--slots"); s.add_argument("--out")
    a = p.parse_args()
    (cmd_list if a.cmd == "list" else cmd_patch)(a)


if __name__ == "__main__":
    main()
