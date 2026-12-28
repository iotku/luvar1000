#!/usr/bin/env python3
"""luvar-render: videos of the visualisations, with the software encoder."""
import pathlib, subprocess, sys, tempfile

RENDER = sys.argv[1]
WIDTH, HEIGHT, RATE = 320, 180, 30
failed = 0

def check(what, ok, found=""):
    global failed
    if not ok:
        failed += 1
        print(f"FAILED: {what}: {found}")

def run(*command, ok=True, binary=False):
    r = subprocess.run([str(c) for c in command], capture_output=True)
    if ok and r.returncode:
        sys.exit(f"{command}: {r.stderr.decode()}")
    return r.stdout if ok and binary else r.stdout.decode() if ok else r

def render(source, video, *options, ok=True):
    return run(RENDER, "--encoder", "software", "--size", f"{WIDTH}x{HEIGHT}", "--fps", RATE, *options, source, video, ok=ok)

def pictures(video): # the brightness of each pixel
    all = run("ffmpeg", "-v", "error", "-i", video, "-f", "rawvideo", "-pix_fmt", "yuv420p", "-", binary=True)
    size = WIDTH * HEIGHT * 3 // 2
    return [all[i:i + WIDTH * HEIGHT] for i in range(0, len(all), size)]

def pcm(file):
    return run("ffmpeg", "-v", "error", "-i", file, "-map", "0:a", "-f", "s16le", "-", binary=True)

def differ(a, b): # how many pixels clearly do
    return sum(abs(x - y) > 40 for x, y in zip(a, b))

with tempfile.TemporaryDirectory() as folder:
    d = pathlib.Path(folder)
    source = d / "a.wav" # a second of silence, then a tone
    run("ffmpeg", "-v", "error", "-f", "lavfi", "-i", "aevalsrc=if(gte(t\\,1)\\,0.5*sin(2*PI*1000*t)\\,0)|if(gte(t\\,1)\\,0.5*sin(2*PI*300*t)\\,0):s=44100:d=2.5", source)
    for kind in ("spectrum", "spectrogram", "oscilloscope", "vu_meter", "peak_meter"):
        video = d / f"{kind}.mp4"
        render(source, video, "-v", kind)
        shown = pictures(video)
        check(f"{kind}: 2.5 s of pictures", len(shown) == 75, len(shown))
        check(f"{kind}: nothing moves in silence", differ(shown[2], shown[28]) == 0, differ(shown[2], shown[28]))
        check(f"{kind}: the tone shows when it is heard", differ(shown[28], shown[36]) > 30, differ(shown[28], shown[36]))
        check(f"{kind}: colours", max(set(shown[2]), key=shown[2].count) == 37, max(set(shown[2]), key=shown[2].count))
        length = float(run("ffprobe", "-v", "error", "-select_streams", "a", "-show_entries", "stream=duration", "-of", "csv=p=0", video))
        check(f"{kind}: all of the music", abs(length - 2.5) < 0.03, length)
    again = d / "again.mkv"
    render(source, again, "-v", "spectrogram")
    check("the same each time", pictures(again) == pictures(d / "spectrogram.mp4"))
    check(".mkv: the music is bit-identical", pcm(again) == pcm(source))
    render(source, d / "light.mp4", "--light", "--option", "bars=10")
    check("--light", pictures(d / "light.mp4")[2].count(235) > WIDTH * HEIGHT / 2)

    if "libsvtav1" in run("ffmpeg", "-v", "error", "-encoders"):
        for ending in ("mp4", "mkv"):
            video = d / f"av1.{ending}"
            render(source, video, "-v", "spectrum", "--codec", "av1")
            codec = run("ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "stream=codec_name", "-of", "csv=p=0", video).strip()
            check(f"AV1 in .{ending}", codec == "av1", codec)
            shown, same = pictures(video), pictures(d / "spectrum.mp4")
            off = [differ(a, b) for a, b in zip(shown, same)] # encoders vary at the edges
            change = differ(same[28], same[40]) # what the tone makes of silence
            check(f"AV1 in .{ending}: the same pictures", len(shown) == 75 and max(off) < 250 < change / 2, (len(shown), change, off))

    before = again.read_bytes()
    check("nothing is replaced unasked", render(source, again, ok=False).returncode == 1 and again.read_bytes() == before)
    for name, options in {"other.avi": [], "odd.mp4": ["--size", "321x180"], "none.mp4": ["-v", "none"], "unknown.mp4": ["--encoder", "unknown"], "codec.mp4": ["--codec", "unknown"]}.items():
        r = render(source, d / name, *options, ok=False)
        check(f"{name}: an error", r.returncode == 1 and b"error: " in r.stderr, r)
    left = sorted(p.name for p in d.iterdir())
    check("nothing half done stays", not any("unfinished" in n or n in ("other.avi", "odd.mp4", "none.mp4", "unknown.mp4", "codec.mp4") for n in left), left)

print("failed" if failed else "ok")
sys.exit(bool(failed))
