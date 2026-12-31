#!/usr/bin/env python3
"""Converts real files and checks the results with FFmpeg's own programs.

usage: convert_test.py path/to/luvar-convert path/to/luvar-library
"""
import array, math, os, pathlib, re, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

CONVERT, LIBRARY = map(os.path.abspath, sys.argv[1:3])
LOSSLESS = {"flac": "flac", "wav": "wav", "wavpack": "wv", "alac": "m4a"}
LOSSY = {"mp3": "mp3", "opus": "opus", "vorbis": "ogg", "aac": "m4a"}
failures = []

def run(*args, ok=True, binary=False):
    r = subprocess.run([str(a) for a in args], capture_output=True, text=not binary)
    if ok and r.returncode:
        raise RuntimeError(f"exit code {r.returncode}, {r.stderr!r} from {args}") # negative: a signal
    return r

def ffmpeg(*args, **kw):
    return run("ffmpeg", "-v", "error", "-nostdin", "-y", *args, **kw).stdout

def check(name, condition, detail=""):
    if not condition:
        failures.append(name)
        print(f"FAILED {name} {detail}")

def pcm(path, form="s32le"):
    return ffmpeg("-i", path, "-map", "0:a", "-f", form, "-", binary=True)

def floats(path):
    return array.array("f", pcm(path, "f32le"))

def probe(path, what):
    return run("ffprobe", "-v", "error", "-select_streams", "a", "-show_entries", f"stream={what}", "-of", "csv=p=0", path).stdout.strip(" ,\n")

def tags(path):
    out = {}
    for line in run(LIBRARY, "tags", path).stdout.splitlines():
        name, _, value = line.partition("=")
        out.setdefault(name, []).append(value)
    return out

def pictures(path):
    r = run("ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "stream=codec_name", "-of", "csv=p=0", path)
    return r.stdout.split()

def loudness(samples):
    return 10 * math.log10(sum(s * s for s in samples) / len(samples) + 1e-20)

def make(d):
    tone = "0.3*sin(2*PI*441*t)+0.1*sin(2*PI*3001*t)"
    ffmpeg("-f", "lavfi", "-i", "color=red:s=16x16", "-frames:v", "1", d / "cover.png")
    noise = f"{tone}+0.05*(random(0)-0.5)"
    ffmpeg("-f", "lavfi", "-i", f"aevalsrc={noise}|0.2*sin(2*PI*700*t):d=1.3:s=44100", "-i", d / "cover.png", "-map", "0:a", "-map", "1:v",
           "-disposition:v", "attached_pic", "-sample_fmt", "s16", d / "cd.flac")
    run(LIBRARY, "tag", "title=Título", "artist=A/B", "artist=Two", "album=Al", "tracknumber=3", "totaltracks=9", "date=1999",
        "replaygain_track_gain=-6.02 dB", "own field=x", d / "cd.flac")
    ffmpeg("-f", "lavfi", "-i", f"aevalsrc={noise}:d=0.7:s=96000", "-c:a", "pcm_s24le", d / "mono24.wav")
    ffmpeg("-f", "lavfi", "-i", f"aevalsrc={noise}:d=0.5:s=48000", "-c:a", "pcm_s32le", d / "int32.wav")
    ffmpeg("-f", "lavfi", "-i", f"aevalsrc={noise}:d=0.5:s=48000", "-c:a", "pcm_f32le", d / "float.wav")
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=" + "|".join(f"{a}*sin(2*PI*{f}*t)" for a, f in ((.4, 440), (.2, 440), (.1, 440), (.3, 50), (.05, 440), (.025, 440)))
           + ":c=5.1:d=1:s=48000", "-c:a", "pcm_s16le", d / "surround.wav")

def lossless_test(d, form):
    ext, out = LOSSLESS[form], d / form
    run(CONVERT, "-f", form, "-o", out, d / "cd.flac", d / "mono24.wav", d / "int32.wav", d / "float.wav", d / "surround.wav")
    for name, source, bits in (("cd", "cd.flac", 16), ("mono24", "mono24.wav", 24), ("surround", "surround.wav", 16)):
        made = out / f"{name}.{ext}"
        check(f"{form}: {name} is identical", pcm(made) == pcm(d / source))
        real = probe(made, "bits_per_sample" if form == "wav" else "bits_per_raw_sample")
        check(f"{form}: {name} has {bits} bits", real == str(bits), real)
    if form in ("wav", "wavpack"):
        check(f"{form}: int32 is identical", pcm(out / f"int32.{ext}") == pcm(d / "int32.wav"))
    if form == "wav":
        check("wav: float is identical", pcm(out / "float.wav", "f32le") == pcm(d / "float.wav", "f32le"))
    else:
        a, b = floats(out / f"float.{ext}"), floats(d / "float.wav")
        check(f"{form}: float is dithered to 24 bits", len(a) == len(b) and max(abs(x - y) for x, y in zip(a, b)) < 4 / 2**23)
    tag_test(form, out / f"cd.{ext}")

def tag_test(form, made):
    got = tags(made)
    want = {"title": ["Título"], "artist": ["A/B", "Two"], "album": ["Al"], "tracknumber": ["3"], "totaltracks": ["9"], "date": ["1999"],
            "replaygain_track_gain": ["-6.02 dB"], "own field": ["x"]}
    for name, value in want.items():
        check(f"{form}: tag {name}", got.get(name) == value, got.get(name))
    if form not in ("wav", "wavpack", "opus", "vorbis"):  # FFmpeg shows no pictures for the first two
        check(f"{form}: picture", pictures(made) == ["png"], pictures(made))

def lossy_test(d, form):
    ext, out = LOSSY[form], d / form
    run(CONVERT, "-f", form, "-o", out, d / "cd.flac", d / "surround.wav" if form != "mp3" else d / "mono24.wav")
    made = out / f"cd.{ext}"
    rate = 48000 if form == "opus" else 44100
    want = array.array("f", ffmpeg("-i", d / "cd.flac", "-map", "0:a", "-ar", str(rate), "-f", "f32le", "-", binary=True))
    got = floats(made)
    slack = 1024 if form == "aac" else 1  # the last AAC frame is not cut
    check(f"{form}: same length", 0 <= len(got) - len(want) <= 2 * slack or abs(len(got) - len(want)) <= 2, f"{len(got)} for {len(want)}")
    n = min(len(got), len(want))
    noise = loudness([a - b for a, b in zip(got[:n], want[:n])]) - loudness(want[:n])
    check(f"{form}: sounds the same, and is not shifted", noise < -15, f"{noise:.1f} dB")
    if form != "mp3":
        a, b = floats(out / f"surround.{ext}"), floats(d / "surround.wav")
        for c in range(6):
            x, y = loudness(a[c::6]), loudness(b[c::6])
            check(f"{form}: channel {c}", abs(x - y) < 1.5, f"{x:.1f} for {y:.1f} dB")
    else:
        check("mp3: 96 kHz becomes 48", probe(out / "mono24.mp3", "sample_rate,channels") == "48000,1", probe(out / "mono24.mp3", "sample_rate,channels"))
    tag_test(form, made)

def options_test(d):
    out = d / "options"
    run(CONVERT, "-f", "wav", "--bits", "24", "--replaygain", "track", "-o", out, d / "cd.flac")
    change = loudness(floats(out / "cd.wav")) - loudness(floats(d / "cd.flac"))
    check("ReplayGain is applied once", abs(change + 6.02) < 0.01 and "replaygain_track_gain" not in tags(out / "cd.wav"), change)
    size = {}
    for level in ("", 0, 8):
        run(CONVERT, *(["--quality", str(level)] if level != "" else []), "-o", out / f"level{level}", d / "cd.flac")
        made = out / f"level{level}" / "cd.flac"
        size[level] = made.stat().st_size
        check(f"FLAC level {level or 'by default'} is identical", pcm(made) == pcm(d / "cd.flac"))
    check("FLAC is compressed the most by default", size[""] == size[8] < size[0], size)
    run(CONVERT, "--rate", "48000", "-o", out, d / "mono24.wav")
    check("rate", probe(out / "mono24.flac", "sample_rate,bits_per_raw_sample") == "48000,24", probe(out / "mono24.flac", "sample_rate,bits_per_raw_sample"))
    run(CONVERT, "-o", out, "-p", "%artist%/%album%/%tracknumber% %title%", d / "cd.flac")
    check("pattern", (out / "A-B, Two/Al/03 Título.flac").exists(), list(out.rglob("*")))
    before = (out / "mono24.flac").read_bytes()
    r = run(CONVERT, "-o", out, d / "mono24.wav", ok=False)
    check("an existing file is kept", r.returncode == 1 and "exists" in r.stderr and (out / "mono24.flac").read_bytes() == before, r)
    run(CONVERT, "--overwrite", "-o", out, d / "mono24.wav")
    check("unless told otherwise", (out / "mono24.flac").read_bytes() != before)
    before = (out / "mono24.flac").read_bytes()
    r = run(CONVERT, "--overwrite", out / "mono24.flac", ok=False)
    check("but never the original", r.returncode == 1 and (out / "mono24.flac").read_bytes() == before, r)
    r = run(CONVERT, "-f", "wav", "-p", "same", "-o", out, d / "cd.flac", d / "mono24.wav", ok=False)
    check("two tracks do not share a name", r.returncode == 1 and "two tracks" in r.stderr, r)
    whole = (d / "cd.flac").read_bytes()
    (d / "cut.flac").write_bytes(whole[: len(whole) // 2])
    r = run(CONVERT, "-f", "wav", "-o", out, d / "cut.flac", ok=False)
    check("a damaged file is refused", r.returncode == 1 and not (out / "cut.wav").exists(), r)
    r = run(CONVERT, "-f", "mp3", "-o", out, d / "surround.wav", ok=False)
    check("too many channels are refused", r.returncode == 1 and "6 channels" in r.stderr, r)
    check("nothing left behind", not [p for p in out.rglob(".*")])

def program_test(d):
    """Encoders that are programs of their own"""
    out = d / "programs"
    tool = d / "my encoder.py"
    tool.write_text("""#!/usr/bin/env python3
import sys, time, pathlib
source, target, what = sys.argv[1:4]
if pathlib.Path(target).exists(): sys.exit("it is there already")
if what == "slow": time.sleep(30)
if what == "nothing": sys.exit(0)
if what == "fail": print("50 %\\r100 %\\r\\x1b[33;1mno\\x1b[0m room for \\"this\\"", file=sys.stderr); sys.exit(3)
data = sys.stdin.buffer.read() if source == "-" else open(source, "rb").read() + sys.stdin.buffer.read()
print("much to say " * 20000)
open(target, "wb").write(b"unknown" * 999 if what == "strange" else data)
""")
    tool.chmod(0o755)
    def by(source, what="copy", *more, ok=True, extension="wav"):
        return run(CONVERT, "--encoder", f"'{tool}' {source} %d {what}", "--extension", extension, "-o", out, *more, ok=ok)
    by("-", "copy", d / "cd.flac", d / "mono24.wav", d / "float.wav", d / "surround.wav")
    for name, source in (("cd", "cd.flac"), ("mono24", "mono24.wav"), ("surround", "surround.wav")):
        made = out / f"{name}.wav"
        check(f"program: {name} is identical", pcm(made) == pcm(d / source))
        head = made.read_bytes()[:8192]
        check(f"program: {name} has a plain header", head[8:16] == b"WAVEfmt " and head[20 + head[16]:][:4] == b"data", head[:80])
        size = int.from_bytes(made.read_bytes()[4:8], "little") + 8
        check(f"program: {name} has its length at the start", abs(size - made.stat().st_size) < 4096 and size > 1000, size)
    check("program: float stays so", pcm(out / "float.wav", "f32le") == pcm(d / "float.wav", "f32le"))
    tag_test("wav", out / "cd.wav")
    by("%s", "copy", "--bits", "16", "--overwrite", "-p", "a b/%filename% 100%%", d / "cd.flac", d / "mono24.wav", d / "float.wav")
    for name in ("cd", "mono24", "float"):
        check(f"program: {name} has 16 bits", probe(out / "a b" / f"{name} 100%.wav", "bits_per_sample") == "16")
    check("program: with fewer bits, what fits is identical", pcm(out / "a b" / "cd 100%.wav") == pcm(d / "cd.flac"))
    r = by("-", "strange", "-p", "odd", d / "cd.flac", extension=".xyz")
    check("program: one warning for tags that an unknown format cannot hold", (out / "odd.xyz").exists() and r.stderr.count("could not keep the tag") == 1, r.stderr)
    r = by("-", "fail", "-p", "failed", d / "cd.flac", ok=False)
    check("program: its error is told", r.returncode == 1 and 'my encoder.py failed with code 3: ' in r.stderr and 'no room for "this"' in r.stderr, r)
    r = by("-", "nothing", "-p", "failed", d / "cd.flac", ok=False)
    check("program: no file is an error", r.returncode == 1 and "made no file" in r.stderr, r)
    for command, extension, why in (("no-such-encoder - %d", "x", "there is no program no-such-encoder"), ("cat", "x", "needs %d"), ("cat '%d", "x", "closing '"), ("cat %d", "", "need an extension"),
                                    ("cat %d", "a/b", "not a file extension")):
        r = run(CONVERT, "--encoder", command, "--extension", extension, "-o", out, "-p", "failed", d / "cd.flac", ok=False)
        check(f"program: {why}", r.returncode == 1 and why in r.stderr, r)
    p = subprocess.Popen([CONVERT, "--encoder", f"sh -c '\"$0\" - \"$1\" slow; true' '{tool}' %d", "--extension", "wav", "-o", str(out), "-p", "failed", str(d / "cd.flac")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.5)
    begin = time.time()
    p.terminate()
    p.wait(timeout=20)
    left = subprocess.run(["pgrep", "-f", str(tool)], capture_output=True, text=True).stdout
    check("program: stopping stops it and what it started", p.returncode == 1 and time.time() - begin < 5 and not left, (p.returncode, left))
    check("program: nothing left behind", not [x for x in out.rglob(".*")] and not list(out.glob("failed*")), list(out.rglob("*")))

def terminal_test(d):
    import pty
    out = d / "terminal"
    ffmpeg("-f", "lavfi", "-i", "anoisesrc=d=60:c=pink:r=44100", "-ac", "2", d / "minute.wav")
    slow = d / "slow encoder.py"
    slow.write_text("#!/usr/bin/env python3\nimport sys, time\nwith open(sys.argv[1], 'rb') as f, open(sys.argv[2], 'wb') as o:\n"
                    "    while data := f.read(1 << 20): o.write(data); time.sleep(0.15)\n")
    slow.chmod(0o755)
    main, side = pty.openpty()
    p = subprocess.Popen([CONVERT, "--encoder", f"'{slow}' %s %d", "--extension", "wav", "-o", str(out), str(d / "minute.wav")], stderr=side, stdout=subprocess.DEVNULL)
    os.close(side)
    text = b""
    try:
        while part := os.read(main, 4096): text += part
    except OSError: pass  # its end
    p.wait()
    seen = [int(x) for x in re.findall(r"(\d+)%, [\d.]+x realtime, [\d:]+ left", text.decode())]
    check("progress goes on while a program encodes", p.returncode == 0 and seen == sorted(seen) and len({x for x in seen if 50 < x < 100}) >= 3, (seen, text[-300:]))
    check("the speed at the end", re.search(r"1:00 of sound in 0:0\d, [\d.]+x realtime", text.decode()), text[-300:])

def official_test(d):
    out = d / "official"
    out.mkdir()
    ffmpeg("-f", "lavfi", "-i", "anoisesrc=d=3:c=pink:r=44100:seed=1", "-ac", "2", "-bitexact", out / "plain.wav") # no tags, so nothing is added
    for form, ext, ours, own in (("mp3", "mp3", [], "lame --quiet -V 0"), ("mp3", "mp3", ["--quality", "2"], "lame --quiet -V 2"), ("mp3", "mp3", ["--bitrate", "320"], "lame --quiet -b 320"),
                                 ("flac", "flac", [], "flac -s -8"), ("flac", "flac", ["--quality", "0"], "flac -s -0"), ("wavpack", "wv", [], "wavpack -q"),
                                 ("opus", "opus", [], "opusenc --quiet --bitrate 160"), ("vorbis", "ogg", [], "oggenc -Q -q 6")):
        program = own.split()[0]
        if not shutil.which(program):
            print(f"no {program} here, which is left out")
            continue
        name = " ".join([program, *ours])
        for source in ("plain", "cd"):
            wav, want = out / f"{source}.wav", out / f"own.{ext}"
            if source == "cd": ffmpeg("-i", d / "cd.flac", "-map", "0:a", "-map_metadata", "-1", "-bitexact", wav)
            want.unlink(missing_ok=True)
            run(*own.split(), *(["-o", want, wav] if program in ("flac", "oggenc") else [wav, "-o", want] if program == "wavpack" else [wav, want]))
            run(CONVERT, "--official", "-f", form, *ours, "--overwrite", "-o", out / "made", wav if source == "plain" else d / "cd.flac")
            made = out / "made" / f"{source}.{ext}"
            a, b = made.read_bytes(), want.read_bytes()
            if program in ("opusenc", "oggenc"): same = pcm(made) == pcm(want) # each file of theirs has a random number
            elif source == "plain": same = a == b
            elif form == "mp3": same = b in a # tags go around it
            else: same = pcm(made) == pcm(want)
            check(f"official: {name} makes what it makes itself of {source}", same, f"{len(a)} for {len(b)}")
            check(f"official: {name} leaves no trace of FFmpeg", b"Lav" not in a)
            if source == "cd": check(f"official: {name} has the tags", tags(made)["title"] == ["Título"] and tags(made)["artist"] == ["A/B", "Two"], tags(made))
    r = run(CONVERT, "--official", "-f", "aac", "-o", out, d / "cd.flac", ok=False)
    check("official: not for all formats", r.returncode == 1 and "no official program for aac" in r.stderr, r)
    r = subprocess.run([CONVERT, "--official", "-f", "mp3", "-o", str(out / "none"), str(d / "cd.flac")], capture_output=True, text=True, env={**os.environ, "PATH": "/nowhere"})
    check("official: a missing one is told", r.returncode == 1 and "there is no program lame" in r.stderr, r)

def cue_test(d):
    folder = d / "disc"
    folder.mkdir()
    ffmpeg("-i", d / "cd.flac", "-map", "0:a", "-map_metadata", "-1", folder / "disc.flac")
    (folder / "disc.cue").write_text('PERFORMER "P"\nTITLE "Disc"\nFILE "disc.flac" WAVE\n  TRACK 01 AUDIO\n    TITLE "a/b"\n    INDEX 01 00:00:00\n'
                                     '  TRACK 02 AUDIO\n    TITLE "c"\n    INDEX 01 00:00:31\n  TRACK 03 AUDIO\n    TITLE "d"\n    INDEX 01 00:01:02\n')
    run(CONVERT, "-o", d / "split", folder / "disc.cue")
    parts = [d / "split" / n for n in ("01. a-b.flac", "02. c.flac", "03. d.flac")]
    check("a sheet gives a file per track", all(p.exists() for p in parts), list((d / "split").iterdir()))
    check("which join to the original", b"".join(pcm(p) for p in parts) == pcm(folder / "disc.flac"))
    got = tags(parts[1])
    got.pop("encoder", None)
    check("with its tags", got == {"title": ["c"], "artist": ["P"], "album artist": ["P"], "album": ["Disc"], "tracknumber": ["02"]}, got)

def block_test(d):  # FLAC's own CUESHEET
    folder = d / "block"
    folder.mkdir()
    ffmpeg("-i", d / "cd.flac", "-map", "0:a", "-map_metadata", "-1", "-metadata", "title=All", "-metadata", "album=Al", folder / "plain.flac")
    plain, sound = (folder / "plain.flac").read_bytes(), pcm(folder / "plain.flac")
    end = len(sound) // 8
    def made(name, tracks, before=b"", rest=plain):  # tracks: number, start, whether it is audio, indexes as (number, start within it)
        block = bytes(128) + bytes(8) + b"\x80" + bytes(258) + bytes([len(tracks) + 1])
        for number, start, audio, indexes in [*tracks, (170, end, True, [])]:
            block += start.to_bytes(8, "big") + bytes([number]) + bytes(12) + (b"\0" if audio else b"\x80") + bytes(13) + bytes([len(indexes)])
            block += b"".join(at.to_bytes(8, "big") + bytes([n]) + bytes(3) for n, at in indexes)
        (folder / name).write_bytes(before + rest[:42] + b"\x05" + len(block).to_bytes(3, "big") + block + rest[42:])  # after STREAMINFO
        out = d / "blocks" / name
        run(CONVERT, "-p", "%tracknumber% %album% %title%", "-o", out, folder / name)
        return sorted(out.iterdir())
    a, b = 588 * 31, 588 * 70
    three = [(1, 0, True, [(1, 0)]), (2, a - 588 * 5, True, [(0, 0), (1, 588 * 5)]), (3, b, True, [(1, 0)])]
    parts = made("disc.flac", three)
    check("FLAC's own sheet divides a file", len(parts) == 3 and [pcm(p) for p in parts] == [sound[:a * 8], sound[a * 8:b * 8], sound[b * 8:]], parts)
    got = tags(parts[1]) if len(parts) == 3 else {}
    check("with a number, and without the title of the whole", got.get("tracknumber") == ["02"] and got.get("album") == ["Al"] and "title" not in got, got)
    check("also after an ID3 tag", len(made("id3.flac", three, b"ID3\x04\0\0\0\0\x01\x05" + bytes(133))) == 3)
    parts = made("data.flac", [*three[:2], (3, b, False, [(1, 0)])])
    check("data is left out", len(parts) == 2 and pcm(parts[1]) == sound[a * 8:b * 8], parts)
    parts = made("one.flac", three[:1])
    check("one track is the file itself", len(parts) == 1 and pcm(parts[0]) == sound and tags(parts[0])["title"] == ["All"], parts)
    parts = made("wrong.flac", [three[0], three[2], three[1]])
    check("nonsense is ignored", len(parts) == 1 and pcm(parts[0]) == sound, parts)
    # A sheet in the tags has names, so it counts
    sheet = 'FILE "x" WAVE\nTRACK 01 AUDIO\nTITLE "a"\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nTITLE "b"\nINDEX 01 00:00:40\n'
    ffmpeg("-i", folder / "plain.flac", "-c", "copy", "-metadata", "CUESHEET=" + sheet, folder / "tagged.flac")
    parts = made("both.flac", three, rest=(folder / "tagged.flac").read_bytes())
    check("a sheet in the tags comes first", [tags(p).get("title") for p in parts] == [["a"], ["b"]], parts)

def join_test(d):
    folder = d / "join"
    folder.mkdir()
    sound = pcm(d / "cd.flac")
    names = ["one", "two", "three"]
    cuts = [0, 588 * 20, 588 * 50, len(sound) // 8]  # frames; on sectors of a CD, as a sheet counts in them
    for i, n in enumerate(names):
        (folder / "raw").write_bytes(pcm(d / "cd.flac", "s16le")[cuts[i] * 4 : cuts[i + 1] * 4])
        ffmpeg("-f", "s16le", "-ar", "44100", "-ac", "2", "-i", folder / "raw", folder / f"{n}.flac")
        run(LIBRARY, "tag", f'title={n} "x"', f"artist=By {n}", "album artist=AA", "album=Al", f"tracknumber={i + 1}", "date=1999",
            "replaygain_album_gain=-3.00 dB", f"replaygain_track_gain=-{i + 1}.00 dB", folder / f"{n}.flac")
    files = [folder / f"{n}.flac" for n in names]
    for form, ext in LOSSLESS.items():
        run(CONVERT, "-f", form, "--join", "name", "-p", "%album artist% - %album%", "-o", folder / form, *files)
        made = folder / form / f"AA - Al.{ext}"
        check(f"joined as {form}, without gaps", pcm(made) == sound)
        run(CONVERT, "-o", folder / form / "again", made)
        parts = [folder / form / "again" / f"0{i + 1}. {n} 'x'.flac" for i, n in enumerate(names)]
        check(f"{form}: the sheet divides it again", all(p.exists() and pcm(p) == pcm(f) for p, f in zip(parts, files)), list((folder / form / "again").iterdir()))
        got = tags(parts[1])
        want = {"title": ["two 'x'"], "artist": ["By two"], "album artist": ["AA"], "album": ["Al"], "tracknumber": ["02"], "date": ["1999"],
                "replaygain_album_gain": ["-3.00 dB"], "replaygain_track_gain": ["-2.00 dB"]}
        check(f"{form}: with the tags", all(got.get(k) == v for k, v in want.items()), got)
    for form, ext in LOSSY.items():
        run(CONVERT, "-f", form, "--join", "all", "-p", "%title%", "-o", folder / form, *files)
        length = float(run("ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", folder / form / f"Al.{ext}").stdout)
        check(f"joined as {form}", abs(length - 1.3) < 0.08, length)
    # Different rates and bits: as the first, with the bits of the best
    run(CONVERT, "--join", "all", "-p", "mixed", "-o", folder, d / "mono24.wav", d / "int32.wav", d / "float.wav")
    check("different rates", probe(folder / "mixed.flac", "sample_rate,bits_per_raw_sample") == "96000,24", probe(folder / "mixed.flac", "sample_rate,bits_per_raw_sample"))
    check("their length", abs(len(floats(folder / "mixed.flac")) - 96000 * 1.7) < 5, len(floats(folder / "mixed.flac")))
    run(CONVERT, "-f", "wav", "--join", "all", "-p", "best", "-o", folder, files[0], files[1], "--replaygain", "track")
    want = [s * 10 ** (-1 / 20) for s in floats(files[0])] + [s * 10 ** (-2 / 20) for s in floats(files[1])]
    check("each has its own gain", max(abs(a - b) for a, b in zip(floats(folder / "best.wav"), want, strict=True)) < 4 / 2**15)
    r = run(CONVERT, "--join", "all", "-p", "no", "-o", folder, files[0], d / "mono24.wav", ok=False)
    check("different channels are refused", r.returncode == 1 and "different channels" in r.stderr and not (folder / "no.flac").exists(), r)
    r = run(CONVERT, "--join", "all", "-p", "no", "-o", folder, files[0], folder / "missing.flac", ok=False)
    check("none is left out", r.returncode == 1 and not (folder / "no.flac").exists(), r)
    r = run(CONVERT, "--overwrite", "--join", "all", "-p", "two", "-o", folder, *files, ok=False)
    check("a joined file does not replace an original", r.returncode == 1 and "original" in r.stderr, r)
    check("no rests of joining", not [p for p in folder.rglob(".*")])

def move_test(d):
    music, db = d / "music", ["--database", d / "move.db"]
    (music / "in").mkdir(parents=True)
    (music / "in/x.flac").write_bytes((d / "cd.flac").read_bytes())
    (music / "in/cover.jpg").write_text("cover")
    run(LIBRARY, *db, "add", music)
    move = [LIBRARY, *db, "move"]
    r = run(*move, "--others", music, "%album artist%/%title%", "title PRESENT")
    check("a move is only shown", "2 files would be moved" in r.stdout and (music / "in/x.flac").exists(), r)
    run(*move, "--others", "--go", music, "%album artist%/%title%", "title PRESENT")
    names = sorted(str(p.relative_to(music)) for p in music.rglob("*"))
    check("then done", names == ["A-B, Two", "A-B, Two/Título.flac", "A-B, Two/cover.jpg"], names)
    r = run(LIBRARY, *db, "scan")
    check("and the library knows", "0 added, 0 updated, 0 removed, 1 unchanged" in r.stdout, r)

def lufs(path):
    out = ffmpeg("-i", path, "-map", "0:a", "-af", "ebur128=metadata=1,ametadata=print:key=lavfi.r128.I:file=-", "-f", "null", "-")
    return float(out.rstrip().rpartition("=")[2])

def verify_test(d):
    folder = d / "verify"
    folder.mkdir()
    good = []
    for form, extension in {**LOSSLESS, **LOSSY}.items():
        run(CONVERT, "-f", form, "-o", folder / form, d / "cd.flac", d / "surround.flac" if (d / "surround.flac").exists() else d / "mono24.wav")
        good += sorted((folder / form).iterdir())
    for kinds in "ape+id3v1", "id3v2.4+ape": # tags behind the sound are none of it
        made = folder / f"{kinds}.mp3"
        shutil.copy(folder / "mp3/cd.mp3", made)
        run(LIBRARY, "mp3-tags", kinds, made)
        good.append(made)
    r = run(LIBRARY, "verify", *good, ok=False)
    check("whole files are fine", r.returncode == 0 and r.stdout.count("no errors found") == len(good), r)
    for name in "flac/cd.flac", "mp3/cd.mp3", "vorbis/cd.ogg":
        for how in "hole", "cut":
            data = bytearray((folder / name).read_bytes())
            middle = len(data) * 2 // 3
            if how == "hole": data[middle:middle + 1500] = bytes(b ^ 0x55 for b in data[middle:middle + 1500])
            else: del data[middle // 2:]
            bad = folder / f"{how}-{pathlib.Path(name).name}"
            bad.write_bytes(data)
            r = run(LIBRARY, "verify", bad, ok=False)
            check(f"a {how} in {name} is found", r.returncode == 1 and ("damaged" in r.stdout or "cannot open" in r.stderr), r)
    r = run(LIBRARY, "verify", folder / "missing.flac", ok=False)
    check("a missing file cannot be verified", r.returncode == 1, r)

def gain_test(d):
    folder = d / "gain"
    folder.mkdir()
    # Two songs of one album with loud and quiet parts, and one of another
    for name, album, level in ("a", "One", 0.5), ("b", "One", 0.1), ("c", "Two", 0.3):
        ffmpeg("-f", "lavfi", "-i", f"aevalsrc='{level}*(0.2+0.8*lt(mod(t,4),2))*(random(0)-0.5)|{level}*sin(2*PI*300*t)*lt(t,6)':d=12:s=44100",
               "-sample_fmt", "s16", "-metadata", f"album={album}", "-metadata", "artist=A", folder / f"{name}.flac")
    files = [folder / f"{n}.flac" for n in "abc"]
    shown = run(LIBRARY, "replaygain", "--albums", *files).stdout
    check("measuring changes nothing", "track " in shown and "album " in shown and "replaygain_track_gain" not in tags(files[0]), shown)
    run(LIBRARY, "replaygain", "--albums", "--write", *files)
    got = [tags(f) for f in files]
    gain = [[float(t[f"replaygain_{kind}_gain"][0].removesuffix(" dB")) for t in got] for kind in ("track", "album")]
    for f, g in zip(files, gain[0]):
        check("gain as FFmpeg measures it", abs(-18 - lufs(f) - g) < 0.1, (f.name, g, lufs(f)))
    ffmpeg("-i", files[0], "-i", files[1], "-filter_complex", "[0:a][1:a]concat=n=2:v=0:a=1", folder / "both.wav")
    check("an album's gain", gain[1][0] == gain[1][1] and abs(-18 - lufs(folder / "both.wav") - gain[1][0]) < 0.1 and abs(gain[1][2] - gain[0][2]) < 0.01, gain)
    peak = max(map(abs, floats(files[0])))
    check("its peak", all(abs(float(t["replaygain_album_peak"][0]) - peak) < 1e-5 for t in got[:2]) and got[1]["replaygain_track_peak"] != got[1]["replaygain_album_peak"], got)
    # Peaks between the samples: noise, and a tone whose samples all miss its peak
    ffmpeg("-f", "lavfi", "-i", "aevalsrc='0.5*(random(0)-0.5)|0.7*sin(2*PI*11025*t+PI/4)*min(1,min(t,5-t)*20)':d=5:s=44100", "-sample_fmt", "s16", folder / "between.wav")
    out = ffmpeg("-i", folder / "between.wav", "-af", "ebur128=peak=true:metadata=1,ametadata=print:key=lavfi.r128.true_peak:file=-", "-f", "null", "-")
    theirs = float(out.rstrip().rpartition("=")[2])
    theirs = 20 * math.log10(theirs) if theirs > 0 else theirs
    run(LIBRARY, "replaygain", "--true-peak", "--write", folder / "between.wav")
    ours = 20 * math.log10(float(tags(folder / "between.wav")["replaygain_track_peak"][0]))
    check("true peak as FFmpeg measures it", abs(ours - theirs) < 0.2 and ours > -3.3, (ours, theirs))
    # Whatever the format, applying what was written gives -18 LUFS
    for form, extension in {**LOSSLESS, **LOSSY}.items():
        run(CONVERT, "-f", form, "-o", folder / form, files[1])
        made = folder / form / f"b.{extension}"
        run(LIBRARY, "replaygain", "--write", made)
        found = tags(made)
        names = {n for n in found if n.startswith(("replaygain_track", "r128_track"))}
        check(f"tags in {form}", names == ({"r128_track_gain"} if form == "opus" else {"replaygain_track_gain", "replaygain_track_peak"}), found)
        run(CONVERT, "-f", "wav", "--bits", "32", "--replaygain", "track", "-o", folder / "applied" / form, made)
        now = lufs(folder / "applied" / form / "b.wav")
        check(f"loudness of {form} after applying it", abs(now + 18) < 0.1, now)
    r = run(LIBRARY, "replaygain", folder / "missing.flac", ok=False)
    check("a missing file is an error", r.returncode == 1, r)

with tempfile.TemporaryDirectory() as t:
    d = pathlib.Path(t).resolve()
    make(d)
    with ThreadPoolExecutor(4) as pool:
        jobs = [pool.submit(lossless_test, d, f) for f in LOSSLESS] + [pool.submit(lossy_test, d, f) for f in LOSSY]
        jobs += [pool.submit(f, d) for f in (options_test, program_test, terminal_test, official_test, cue_test, block_test, join_test, move_test, gain_test, verify_test)]
        for j in jobs:
            try:
                j.result()
            except Exception as e:
                failures.append(str(e))
                print("FAILED", e)
print("failed" if failures else "all good")
sys.exit(bool(failures))
