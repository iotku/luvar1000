#!/usr/bin/env python3
"""Edits tags in real files of every format FFmpeg can make, and scans .cue files.

usage: library_files_test.py path/to/luvar-library
"""
import os, pathlib, resource, signal, stat, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

TOOL = os.path.abspath(sys.argv[1])
failures = []

def run(*args, ok=True, **kw):
    r = subprocess.run(args, capture_output=True, text=True, **kw)
    if ok and r.returncode:
        raise RuntimeError(f"{r.stderr.strip()} from {args}")
    return r

def ffmpeg(*args):
    return run("ffmpeg", "-v", "error", "-nostdin", "-y", *map(str, args)).stdout

def check(name, condition, detail=""):
    if not condition:
        failures.append(name)
        print(f"FAILED {name} {detail}")

def tags(path):
    out = {}
    for line in run(TOOL, "tags", str(path)).stdout.splitlines():
        name, _, value = line.partition("=")
        out.setdefault(name, []).append(value)
    return out

def audio(path):
    return ffmpeg("-i", path, "-map", "0:a", "-c", "copy", "-f", "md5", "-")

def pictures(path):
    return run("ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "stream=codec_name", "-of", "csv=p=0", str(path)).stdout.split()

CODEC = {"ogg": ["-c:a", "libvorbis"], "opus": ["-c:a", "libopus", "-ar", "48000"], "m4a": ["-c:a", "aac"], "aiff": ["-write_id3v2", "1"]}
WITH_PICTURE = {"flac", "mp3", "m4a"}

def format_test(d, ext):
    path = d / f"{ext}.{ext}"
    picture = ["-i", d / "cover.png", "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v", "attached_pic"] if ext in WITH_PICTURE else []
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=0.1*sin(2764*t):d=1:s=48000", *picture, *CODEC.get(ext, []),
           "-metadata", "title=Old", "-metadata", "artist=Someone", "-metadata", "comment=Keep me", "-metadata", "genre=Pop", path)
    if ext == "tta":  # FFmpeg gives it APE tags, which must not end up hidden behind others
        content = path.read_bytes()
        r = run(TOOL, "tag", "title=x", str(path), ok=False)
        check("tta: APE tags are left alone", r.returncode == 1 and "APE" in r.stderr and path.read_bytes() == content, r)
        ffmpeg("-i", path, "-map_metadata", "-1", "-fflags", "+bitexact", "-c", "copy", d / "plain.tta")
        path = d / "plain.tta"
    original = tags(path)
    before, had = audio(path), pictures(path)
    check(f"{ext}: has a picture to keep", bool(had) == (ext in WITH_PICTURE), had)
    os.chmod(path, 0o640)
    run(TOOL, "tag", "title=Jóga 中", "artist=One", "artist=Two", "album artist=Band", "tracknumber=3", "totaltracks=12", "genre=",
        "my own field=yes", "replaygain_track_gain=-3.21 dB", str(path))
    got = tags(path)
    want = {"title": ["Jóga 中"], "artist": ["One", "Two"], "album artist": ["Band"], "tracknumber": ["3"], "totaltracks": ["12"],
            "comment": ["Keep me"], "my own field": ["yes"], "replaygain_track_gain": ["-3.21 dB"]}
    if ext == "tta":
        del want["comment"]
    if ext == "wma":
        want["artist"] = ["One; Two"]
    for name, values in want.items():
        check(f"{ext}: {name}", got.get(name) == values, f"gave {got.get(name)}")
    check(f"{ext}: genre removed", "genre" not in got)
    run(TOOL, "tag", "tracknumber=4", "my own field=", str(path))
    got = tags(path)
    check(f"{ext}: total kept", (got.get("tracknumber"), got.get("totaltracks")) == (["4"], ["12"]), got)
    run(TOOL, "tag", "totaltracks=", str(path))
    got = tags(path)
    check(f"{ext}: own field removed", "my own field" not in got and got.get("replaygain_track_gain") == ["-3.21 dB"], got)
    check(f"{ext}: total removed", (got.get("tracknumber"), got.get("totaltracks")) == (["4"], None), got)
    edited = tags(path)
    def turn(now, wanted):  # as undo does it
        run(TOOL, "tag", *[f"{n}={v}" for n in {**now, **wanted} if now.get(n) != wanted.get(n) for v in wanted.get(n, [""])], str(path))
        got = tags(path)
        if ext == "wma":  # which holds several values as one
            got, wanted = ({n: "; ".join(v) for n, v in t.items()} for t in (got, wanted))
        check(f"{ext}: old values come back", got == wanted, (got, wanted))
    turn(edited, original)
    turn(original, edited)
    check(f"{ext}: same audio", audio(path) == before)
    check(f"{ext}: same pictures", pictures(path) == had, pictures(path))
    check(f"{ext}: same permissions", stat.S_IMODE(path.stat().st_mode) == 0o640)

HOLDS = {"m4a": {"front"}, "wv": {"front", "back"}, "tta": set()}  # the others: all

def inside(path):
    return sorted(tuple(line.split("\t")[:3]) for line in run(TOOL, "pictures", str(path)).stdout.splitlines()) # WMA files have an order of their own

def picture_test(d, ext):
    path = d / f"picture.{ext}"
    ffmpeg("-f", "lavfi", "-i", "aevalsrc=0.1*sin(2764*t):d=1:s=48000", *CODEC.get(ext, []), "-metadata", "title=Old", "-metadata", "artist=Someone", path)
    if ext == "tta":
        ffmpeg("-i", path, "-map_metadata", "-1", "-fflags", "+bitexact", "-c", "copy", d / "picture-plain.tta")
        path = d / "picture-plain.tta"
    before, had = audio(path), tags(path)
    png, jpg = d / "cover.png", d / "large.jpg"
    entry = lambda what, file: (what, "image/png" if file == png else "image/jpeg", str(file.stat().st_size))
    holds = HOLDS.get(ext, {"front", "back", "disc", "artist"})
    want = []
    for what, file in (("front", png), ("back", jpg), ("disc", png), ("artist", jpg)):
        content = path.read_bytes()
        r = run(TOOL, "picture", what, str(file), str(path), ok=False)
        if what in holds:
            want.append(entry(what, file))
            check(f"{ext}: {what} added", r.returncode == 0 and path.read_bytes().count(file.read_bytes()) == sum(w[2] == want[-1][2] for w in want) or ext in ("ogg", "opus"), r)
        else:
            check(f"{ext}: {what} refused", r.returncode == 1 and "hold" in r.stderr and path.read_bytes() == content, r)
    check(f"{ext}: all pictures", inside(path) == sorted(want), inside(path))
    if not want:
        return
    if ext in ("flac", "mp3", "m4a", "ogg", "opus", "wma", "aiff"):
        seen_by_others = len(pictures(path))  # FFmpeg before 8 does not show all large ones in WMA files
        check(f"{ext}: others see them", seen_by_others == len(want) or (ext == "wma" and seen_by_others), pictures(path))
    run(TOOL, "picture", "front", str(jpg), str(path))
    want[0] = entry("front", jpg)
    check(f"{ext}: one replaced", inside(path) == sorted(want), inside(path))
    check(f"{ext}: tags stay", tags(path) == had, tags(path))
    run(TOOL, "tag", "title=New", str(path))
    check(f"{ext}: pictures stay", inside(path) == sorted(want), inside(path))
    run(TOOL, "picture", "front", "none", str(path))
    check(f"{ext}: one removed", inside(path) == sorted(want[1:]), inside(path))
    run(TOOL, "picture", "all", "none", str(path))
    check(f"{ext}: all removed", inside(path) == [] and jpg.read_bytes() not in path.read_bytes() and tags(path) == {**had, "title": ["New"]}, inside(path))
    check(f"{ext}: same audio with pictures", audio(path) == before)

def mp3_picture_test(d):
    folder = d / "mp3-pictures"
    folder.mkdir()
    png = str(d / "cover.png")
    for form, after, back in (("id3v1", "id3v1+id3v2.4", True), ("ape", "ape", True), ("id3v2.3", "id3v2.3", True), ("id3v1+id3v2.4+ape", "id3v1+id3v2.4+ape", True)):
        m = tone(folder / f"{form}.mp3", "-metadata", "title=T")
        run(TOOL, "mp3-tags", form, str(m))
        run(TOOL, "picture", "back", png, str(m))
        run(TOOL, "picture", "front", png, str(m))
        check(f"mp3: pictures with {form}", kinds(m) == after and sorted(p[0] for p in inside(m)) == ["back", "front"] and tags(m)["title"] == ["T"], (kinds(m), inside(m), tags(m)))
        r = run(TOOL, "picture", "disc", png, str(m), ok=False)
        check(f"mp3: a disc with {form}", (r.returncode == 1) == (form == "ape"), r)
        run(TOOL, "picture", "all", "none", str(m))
        check(f"mp3: no pictures with {form}", inside(m) == [] and tags(m)["title"] == ["T"])
    n = tone(folder / "none.mp3", "-id3v2_version", "0", "-map_metadata", "-1")
    run(TOOL, "picture", "all", "none", str(n))
    check("mp3: nothing removed makes no tags", kinds(n) == "none", kinds(n))
    # A cover only in the APE tag, beside ID3v2, does not come back
    both = tone(folder / "both.mp3", "-metadata", "title=T")
    run(TOOL, "mp3-tags", "ape", str(both))
    run(TOOL, "picture", "front", png, str(both))
    ape = both.read_bytes()
    plain = tone(folder / "plain.mp3", "-metadata", "title=T", "-id3v2_version", "4", "-write_id3v1", "0").read_bytes()
    size = 10 + sum(b << s for b, s in zip(plain[6:10], (21, 14, 7, 0)))
    both.write_bytes(plain[:size] + ape)
    check("mp3: found in the APE tag", [p[0] for p in inside(both)] == ["front"] and "id3v2" in kinds(both) and "ape" in kinds(both), (inside(both), kinds(both)))
    run(TOOL, "picture", "front", "none", str(both))
    check("mp3: gone from both", inside(both) == [], inside(both))

def tone(path, *more):
    ffmpeg("-f", "lavfi", "-i", "sine=d=0.5", *more, path)
    return path

def kinds(path):
    return run(TOOL, "mp3-tags", str(path)).stdout.split("\t")[0]

def raw_kinds(path):  # as others see them
    data = path.read_bytes()
    return "+".join(filter(None, ["id3v1" if data[-128:-125] == b"TAG" and data[-131:-120] != b"APETAGEX\xd0\x07\0" else "", f"id3v2.{data[3]}" if data[:3] == b"ID3" else "", "ape" if b"APETAGEX" in data else ""]))

def seen(path, name):  # by FFmpeg
    return run("ffprobe", "-v", "error", "-show_entries", f"format_tags={name}", "-of", "default=nk=1:nw=1", str(path)).stdout.strip()

def mp3_test(d):
    folder = d / "mp3"
    folder.mkdir()
    old = ["-id3v2_version", "3", "-metadata", "title=Old", "-metadata", "artist=Someone", "-metadata", "genre=Rock", "-metadata", "date=2001-05-03"]
    a = tone(folder / "a.mp3", *old)
    check("mp3: made as 2.3", kinds(a) == raw_kinds(a) == "id3v2.3", raw_kinds(a))
    run(TOOL, "tag", "title=Jóga 中", "artist=One", "artist=Two", "mood=Calm", "artistsortorder=Someone, A", "totaltracks=9", "tracknumber=2", str(a))
    want = {"title": ["Jóga 中"], "artist": ["One", "Two"], "mood": ["Calm"], "artistsortorder": ["Someone, A"], "genre": ["Rock"], "date": ["2001-05-03"], "tracknumber": ["2"], "totaltracks": ["9"]}
    has = lambda p: {k: v for k, v in tags(p).items() if k in want}
    check("mp3: an edit keeps ID3v2.3 and adds no other kind", raw_kinds(a) == "id3v2.3", raw_kinds(a))
    check("mp3: 2.3 holds what came with 2.4, too", has(a) == want, tags(a))
    check("mp3: others read it", (seen(a, "title"), seen(a, "TSOP") or seen(a, "artist-sort")) == ("Jóga 中", "Someone, A"), seen(a, "artist-sort"))
    run(TOOL, "tag", "album=Again", str(a))
    check("mp3: also after another edit", raw_kinds(a) == "id3v2.3" and has(a) == want, tags(a))
    # From one form to another
    for form in ("ape", "id3v2.4+id3v1", "ape+id3v1", "id3v2.3", "id3v2.4", "id3v2.3+id3v1+ape"):
        run(TOOL, "mp3-tags", form, str(a))
        check(f"mp3: into {form}", sorted(raw_kinds(a).split("+")) == sorted(form.split("+")) == sorted(kinds(a).split("+")), raw_kinds(a))
        check(f"mp3: all of it in {form}", has(a) == want and tags(a)["album"] == ["Again"], tags(a))
    # An edit reaches all of them
    run(TOOL, "tag", "title=Everywhere", str(a))
    for form in ("id3v1", "ape"):
        b = folder / f"{form}.mp3"
        b.write_bytes(a.read_bytes())
        data = b.read_bytes()
        check(f"mp3: edited in {form}", {"id3v1": data[-125:-95].rstrip(b"\0") == b"Everywhere", "ape": data.count(b"Everywhere") >= 1 and "Jóga".encode() not in data[data.index(b"APETAGEX"):]}[form])
    # What only APE tags have stays there
    c = tone(folder / "c.mp3", *old)
    run(TOOL, "mp3-tags", "ape", str(c))
    run(TOOL, "tag", "replaygain_track_gain=-1.00 dB", "title=", "artist=", "genre=", "date=", str(c))
    ape = c.read_bytes()
    ape = ape[ape.index(b"APETAGEX"):]
    e = tone(folder / "e.mp3", *old)
    e.write_bytes(e.read_bytes() + ape)
    run(TOOL, "tag", "title=New", str(e))
    check("mp3: gain in APE tags stays", raw_kinds(e) == "id3v2.3+ape" and b"-1.00 dB" in e.read_bytes() and e.read_bytes().count(b"APETAGEX") == ape.count(b"APETAGEX"), raw_kinds(e))
    run(TOOL, "mp3-tags", "id3v2.4", str(e))
    check("mp3: and moves along", tags(e).get("replaygain_track_gain") == ["-1.00 dB"] and tags(e)["title"] == ["New"], tags(e))
    # ID3v1 alone, while there is room
    v1 = tone(folder / "v1.mp3", "-id3v2_version", "3", "-metadata", "title=Short")
    run(TOOL, "mp3-tags", "id3v1", str(v1))
    run(TOOL, "tag", "artist=Me", "genre=Rock", "tracknumber=7", str(v1))
    check("mp3: ID3v1 stays alone", raw_kinds(v1) == "id3v1" and tags(v1) == {"title": ["Short"], "artist": ["Me"], "genre": ["Rock"], "tracknumber": ["7"]}, tags(v1))
    run(TOOL, "tag", "artist=A name that is longer than ID3v1 allows", str(v1))
    check("mp3: ID3v2 comes where it is needed", raw_kinds(v1) == "id3v1+id3v2.4" and tags(v1)["artist"] == ["A name that is longer than ID3v1 allows"], tags(v1))
    # What ID3v2.3 cannot hold
    m = tone(folder / "m.mp3", *old)
    run(TOOL, "tag", "date=2001-05", str(m))
    check("mp3: nothing is lost for the sake of 2.3", raw_kinds(m) == "id3v2.4" and tags(m)["date"] == ["2001-05"] and tags(m)["title"] == ["Old"], tags(m))
    content = m.read_bytes()
    r = run(TOOL, "mp3-tags", "id3v2.3", str(m), ok=False)
    check("mp3: refused rather than cut", r.returncode == 1 and "2.3" in r.stderr and m.read_bytes() == content, r)
    # Pictures go along
    p = tone(folder / "p.mp3", "-i", d / "cover.png", "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v", "attached_pic", *old)
    before = audio(p)
    picture = (d / "cover.png").read_bytes()
    for form in ("ape", "id3v2.3", "id3v2.4"):
        run(TOOL, "mp3-tags", form, str(p))
        check(f"mp3: picture in {form}", p.read_bytes().count(picture) == 1)
    check("mp3: one picture, same sound", len(pictures(p)) == 1 and audio(p) == before, pictures(p))
    n = tone(folder / "n.mp3", "-id3v2_version", "0", "-map_metadata", "-1")
    check("mp3: none", kinds(n) == "none", kinds(n))
    run(TOOL, "tag", "title=First", str(n))
    check("mp3: tags for a file without", raw_kinds(n) == "id3v1+id3v2.4", raw_kinds(n))
    r = run(TOOL, "mp3-tags", "ape", str(d / "cover.png"), ok=False)
    check("mp3: other files are refused", r.returncode == 1)

def safety_test(d):
    folder = d / "safety"
    folder.mkdir()
    a = folder / "a.flac"
    ffmpeg("-f", "lavfi", "-i", "sine=d=0.2", a)
    (folder / "link.flac").symlink_to("a.flac")
    run(TOOL, "tag", "title=Through", str(folder / "link.flac"))
    check("link stays a link", (folder / "link.flac").is_symlink() and tags(a)["title"] == ["Through"])
    os.link(a, folder / "hard.flac")
    run(TOOL, "tag", "title=Both", str(a))
    check("hard links stay together", tags(folder / "hard.flac")["title"] == ["Both"])
    (folder / "hard.flac").unlink()
    # The file stays the same one, with the date of its creation, whether its tags fit where they were or not
    def created(p): return p.stat().st_ino, subprocess.run(["stat", "-c", "%W", str(p)], capture_output=True, text=True).stdout
    for kind in ("flac", "mp3", "ogg", "m4a", "wav"):
        f = folder / f"same.{kind}"
        ffmpeg("-f", "lavfi", "-i", "sine=d=2", f)
        was, sound = created(f), audio(f)
        os.utime(f, (1e9, 1e9))
        for size in (1, 100000, 2):
            run(TOOL, "tag", "title=" + "x" * size, str(f))
            check(f"{kind}: the same file, title of {size}", created(f) == was and f.stat().st_mtime > 1e9 and tags(f)["title"] == ["x" * size] and audio(f) == sound)
        if kind == "flac": # Who reads it goes on with what it had, if the sound would move
            old = f.read_bytes()
            with open(f, "rb") as reader:
                run(TOOL, "tag", *[f"{n}=" + "y" * 100000 for n in ("title", "artist", "album")], str(f))
                check("a file in use is replaced", reader.read() == old and tags(f)["title"] == ["y" * 100000] and audio(f) == sound)
            was = created(f)
            with open(f, "rb") as reader:
                run(TOOL, "tag", *[f"{n}=" + "z" * 100000 for n in ("title", "artist", "album")], str(f))
                check("unless the sound stays in its place", created(f) == was and tags(f)["title"] == ["z" * 100000] and audio(f) == sound)
        f.unlink()
    text = folder / "text.txt"
    text.write_text("words")
    r = run(TOOL, "tag", "title=x", str(text), str(a), ok=False)
    check("a bad file is refused, the next one done", r.returncode == 1 and "text.txt" in r.stderr and text.read_text() == "words" and tags(a)["title"] == ["x"])
    if os.geteuid():
        content = a.read_bytes()
        folder.chmod(0o500)
        r = run(TOOL, "tag", "title=y", str(a), ok=False)
        folder.chmod(0o700)
        check("a protected folder is refused", r.returncode == 1 and a.read_bytes() == content, r.stderr)
    check("nothing left behind", sorted(p.name for p in folder.iterdir()) == ["a.flac", "link.flac", "text.txt"], list(folder.iterdir()))

def full_test(d):
    """A disk that is full (here: a limit for the size of files) must not cost any sound."""
    folder = d / "full"
    folder.mkdir()
    for kind in ("mp3", "flac", "ogg", "m4a", "wv"):
        f = folder / f"a.{kind}"
        ffmpeg("-f", "lavfi", "-i", "anoisesrc=d=5:a=0.4", "-ac", "2", *CODEC.get(kind, []), f)
        was = f.read_bytes()
        for more in (0, 100000):
            def limit():
                signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                resource.setrlimit(resource.RLIMIT_FSIZE, (len(was) + more, len(was) + more))
            r = run(TOOL, "picture", "front", str(d / "large.jpg"), str(f), ok=False, preexec_fn=limit,
                    env=os.environ | {"TEST_TMPDIR": "/nonexistent"}) # the thread sanitizer would write a file there, which the limit cuts off
            check(f"{kind}: no space for a picture, {more} bytes free", r.returncode == 1 and "cannot write to" in r.stderr and f.read_bytes() == was, r.stderr)
    check("nothing left behind on a full disk", len(list(folder.iterdir())) == 5, list(folder.iterdir()))

def old_frames_test(d):
    """What TagLib does not read of ID3v2.3 stays."""
    f, plain = d / "old_frames.mp3", d / "old_plain.mp3"
    def frame(name, data): return name + struct.pack(">IH", len(data), 0) + data
    old = [frame(b"RVAD", bytes([3, 16, 1, 2, 3, 4])), frame(b"EQUA", bytes([16, 0x81, 0, 0, 9])), frame(b"PRIV", b"me\0data")]
    body = frame(b"TIT2", b"\0Old") + b"".join(old) + bytes(200)
    ffmpeg("-f", "lavfi", "-i", "sine=d=1", "-write_xing", "0", "-id3v2_version", "0", plain)
    f.write_bytes(b"ID3\3\0\0" + bytes([len(body) >> 21 & 127, len(body) >> 14 & 127, len(body) >> 7 & 127, len(body) & 127]) + body + plain.read_bytes())
    run(TOOL, "tag", "title=New", str(f))
    check("old frames stay", all(o in f.read_bytes() for o in old) and tags(f)["title"] == ["New"])

def cue_test(d):
    music = d / "cue"
    music.mkdir()
    ffmpeg("-f", "lavfi", "-i", "sine=d=6", "-metadata", "genre=Mixed", music / "disc.flac")
    (music / "disc.cue").write_text('PERFORMER "DJ"\nTITLE "Disc"\nFILE "disc.wav" WAVE\n  TRACK 01 AUDIO\n    TITLE "A"\n    INDEX 01 00:00:00\n'
                                    '  TRACK 02 AUDIO\n    TITLE "B"\n    INDEX 01 00:02:00\n  TRACK 03 AUDIO\n    TITLE "Past the end"\n    INDEX 01 01:00:00\n')
    (music / "lost.cue").write_text('FILE "gone.wav" WAVE\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n')
    db = ["--database", str(d / "cue.db")]
    r = run(TOOL, *db, "add", str(music))
    check("a sheet without its audio is skipped", "lost.cue" in r.stderr and "2 added" in r.stdout, r)
    out = run(TOOL, *db, "search", "-f", "%title% %album% %genre% %length% %filename_ext%", "album IS disc").stdout.splitlines()
    check("sheet tracks", out == ["A Disc Mixed 0:02 disc.flac", "B Disc Mixed 0:04 disc.flac"], out)
    check("a sheet plays as a sheet", run(TOOL, *db, "play", "album IS disc").stdout.splitlines() == [str(music / "disc.cue")])

with tempfile.TemporaryDirectory() as t:
    d = pathlib.Path(t).resolve()
    ffmpeg("-f", "lavfi", "-i", "color=red:s=16x16", "-frames:v", "1", d / "cover.png")
    ffmpeg("-f", "lavfi", "-i", "nullsrc=s=600x600,geq=random(1)*255:128:128", "-frames:v", "1", "-q:v", "2", d / "large.jpg")
    with ThreadPoolExecutor(4) as pool:
        jobs = [pool.submit(format_test, d, e) for e in ("flac", "mp3", "ogg", "opus", "m4a", "wav", "aiff", "wv", "tta", "wma")]
        jobs += [pool.submit(picture_test, d, e) for e in ("flac", "mp3", "ogg", "opus", "m4a", "wav", "aiff", "wv", "tta", "wma")] + [pool.submit(mp3_picture_test, d)]
        jobs += [pool.submit(safety_test, d), pool.submit(cue_test, d), pool.submit(full_test, d), pool.submit(old_frames_test, d), pool.submit(mp3_test, d)]
        for j in jobs:
            try:
                j.result()
            except Exception as e:
                failures.append(str(e))
                print("FAILED", e)
print("failed" if failures else "all good")
sys.exit(bool(failures))
