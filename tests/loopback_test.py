#!/usr/bin/env python3
"""Plays files through ALSA's loopback card and checks that every bit arrives.

    sudo modprobe snd-aloop
    tests/loopback_test.py build/luvar-play [WORKER_COMMAND DECODER_DLL FILE.dsf RAW]

Needs ffmpeg, arecord and access to the sound devices. The optional arguments test DSD, as DoP and raw:
RAW holds the expected stereo DSD bytes, interleaved, most significant bit first. With - as the
WORKER_COMMAND, the player reads the file itself.
"""
import array, fcntl, math, os, pty, random, struct, subprocess, sys, tempfile, termios, time

# The card has 8 separate cables. Name one, as the sound server may briefly hold the first at either
# end after a test, and then the player and the recorder would be given different ones.
PLAY, CAPTURE = "hw:CARD=Loopback,DEV=0,SUBDEV=7", "hw:CARD=Loopback,DEV=1,SUBDEV=7"
player = os.path.abspath(sys.argv[1])
failed = False
details = "" # about the last capture, shown if a check fails


def noise(seconds, rate, bits, seed):
    r = random.Random(seed)
    raw = r.randbytes(int(seconds * rate) * 8)
    if bits == 32:
        return raw
    keep = (0xFFFFFFFF << (32 - bits)) & 0xFFFFFFFF
    v = memoryview(raw).cast("I")
    return struct.pack(f"<{len(v)}I", *(x & keep for x in v))


def encode(path, s32, rate, bits):
    fmt = {16: ["-sample_fmt", "s16"], 24: ["-sample_fmt", "s32", "-bits_per_raw_sample", "24"]}[bits]
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s32le", "-ar", str(rate), "-ac", "2", "-i", "-", *fmt, path], input=s32, check=True)


def capture(rate, args, keys=(), kind="S32_LE"):
    """Returns the captured audio and what the player printed. keys: (seconds, key) pairs."""
    out, log = tempfile.TemporaryFile(), tempfile.TemporaryFile()
    recorder = subprocess.Popen(["arecord", "-D", CAPTURE, "-f", kind, "-r", str(rate), "-c", "2", "-t", "raw"], stdout=out, stderr=log)
    capture.recording = time.time()
    time.sleep(0.3)
    master, slave = pty.openpty()
    # The player only reads keys from a terminal it is in the foreground of.
    p = subprocess.Popen([player, "-d", PLAY, *args], stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         preexec_fn=lambda: (os.setsid(), fcntl.ioctl(0, termios.TIOCSCTTY, 0)))
    begin = capture.begin = time.time()
    for at, key in keys:
        time.sleep(max(0, begin + at - time.time()))
        os.write(master, key)
    text = p.communicate(timeout=120)[0].decode()
    time.sleep(0.5)
    recorder.terminate()
    recorder.wait()
    os.close(master)
    os.close(slave)
    out.seek(0)
    log.seek(0)
    global details
    got = out.read()
    details = f"captured {len(got) // 8} frames, {'some' if any(got) else 'no'} sound\n{log.read().decode()}{text}"
    return got, text


def difference(source, got, rate):
    """Says where the capture first departs from the source, and where it picks up again."""
    start = got.find(source[:800])
    if start < 0:
        return "source not found in the capture"
    n = 0
    while n < len(source) and got[start + n:start + n + 8] == source[n:n + 8]:
        n += 8
    if n == len(source):
        return ""
    text = f"exact for {n / 8 / rate:.4f} s of {len(source) / 8 / rate:.4f}"
    if start + n >= len(got):
        return text + ", then the capture ends"
    zeros = 0
    while got[start + n + zeros:start + n + zeros + 8] == bytes(8):
        zeros += 8
    text += f", then {zeros // 8} silent frames" if zeros else ""
    for skip in range(0, len(source) - n - 800, 8 * 64):
        at = got.find(source[n + skip:n + skip + 800], start + n)
        if at >= 0:
            return text + f"; source frame {(n + skip) // 8} is at captured frame {(at - start) // 8}"
    return text + "; the rest never appears"


def volume_change():
    """Seconds from pressing a key to hearing the volume change, and whether nothing was lost by it."""
    source = array.array("i", (int(0.8 * 2**31 * math.sin(i / 20)) & ~0xFFFF for i in range(44100 * 3) for _ in (0, 1)))
    encode(f"{d}/sine.flac", source.tobytes(), 44100, 16)
    pressed = 2.0
    got, text = capture(44100, [f"{d}/sine.flac"], [(pressed, b"-")])
    start = got.find(source.tobytes()[8:808]) // 8 - 1
    out = array.array("i", got[:len(got) // 8 * 8])
    gain, same = 10 ** (-3 / 20), 0
    while out[2 * (start + same)] == source[2 * same]:
        same += 1
    rest = range(same + 2000, 44100 * 3 - 10)
    aligned = all(abs(out[2 * (start + i)] - source[2 * i] * gain) < 4 * 65536 for i in rest)
    return (start + same) / 44100 - (capture.begin - capture.recording + pressed), aligned and start > 0


def report(name, ok, detail=""):
    global failed
    failed |= not ok
    print("ok  " if ok else "FAIL", name, detail, flush=True)
    if not ok:
        print("    " + details.strip().replace("\n", "\n    "), flush=True)


with tempfile.TemporaryDirectory() as d:
    for rate, bits in ((44100, 16), (96000, 24), (192000, 24)):
        source, file = noise(2, rate, bits, rate), f"{d}/{rate}.flac"
        encode(file, source, rate, bits)
        got, text = capture(rate, [file])
        report(f"{bits}-bit {rate} Hz FLAC is bit-exact", source in got and ", bit-perfect" in text, difference(source, got, rate))

    source = noise(3, 44100, 16, 7)
    cut, files = 44100 * 8 + 1234 * 8, [f"{d}/a.flac", f"{d}/b.flac"]
    encode(files[0], source[:cut], 44100, 16)
    encode(files[1], source[cut:], 44100, 16)
    got, text = capture(44100, files)
    report("two tracks join without a gap", source in got, difference(source, got, 44100))

    got, text = capture(44100, [files[0], "--start", "0.5"])
    report("starting at 0.5 s is exact to the sample", source[22050 * 8:cut] in got and source[22049 * 8:cut] not in got, difference(source[22050 * 8:cut], got, 44100))

    long = noise(4, 44100, 16, 8)
    encode(f"{d}/long.flac", long, 44100, 16)
    got, text = capture(44100, [f"{d}/long.flac"], [(1.5, b" "), (2.5, b" ")])
    # The loopback card may repeat or blank its buffer while paused, so check both sides of the pause.
    start = got.find(long[:800])
    same = 0
    while start >= 0 and same < len(long) and got[start + same:start + same + 8] == long[same:same + 8]:
        same += 8
    after = got.find(long[same:], start + same)
    report("pause and resume lose nothing", 0 < same < len(long) and after - start - same > 40000 * 8, f"(paused at {same / 8 / 44100:.2f} s for {(after - start - same) / 8 / 44100:.2f} s)")

    got, text = capture(44100, [files[0], "--gain", "-6"])
    report("a volume change is reported", source[:800] not in got and "not bit-perfect: volume" in text)

    late, aligned = volume_change()
    report("a volume change is heard at once, and loses nothing", aligned and late < 0.2, f"(after {late * 1000:.0f} ms)")

    # A constant level shows the fades themselves: pausing, going on, seeking, skipping to the same and quitting
    level = array.array("i", [2**30]) * (44100 * 2 * 25)
    encode(f"{d}/level.flac", level.tobytes(), 44100, 16)
    got, text = capture(44100, ["--fade", "100", f"{d}/level.flac", f"{d}/level.flac"], [(1.5, b" "), (2.5, b" "), (3.5, b"\x1b[C"), (4.5, b"n"), (5.5, b"q")])
    out = array.array("i", got[:len(got) // 8 * 8])[::2]
    begins = next((i for i, v in enumerate(out) if v), 0)
    steps = [(abs(b - a), i) for i, (a, b) in enumerate(zip(out, out[1:])) if i > begins + 1]
    most = max(steps, default=(0, 0))
    silences, i = [], begins  # where it falls to nothing, in seconds after the start of the player
    while i < len(out):
        if out[i] == 0:
            j = next((k for k in range(i, len(out)) if out[k]), len(out))
            silences.append(((i / 44100 - (capture.begin - capture.recording)), (j - i) / 44100))
            i = j
        i += 1
    report("pausing, seeking, skipping and quitting fade without a step, and soon", begins > 0 and 0 < most[0] < 2**30 / 4410 * 1.1 + 65536 and len(silences) == 4
           and all(0 < at - pressed < 0.35 for (at, _), pressed in zip(silences, (1.5, 3.5, 4.5, 5.5))), f"(largest step {most[0] / 2**30:.4f} at {most[1] / 44100:.2f} s; silent at {[(round(a, 2), round(n, 2)) for a, n in silences]})")

    # The recorder already holds the card at 2 channels, and in the next test at another rate.
    mono = noise(1, 44100, 16, 9)[:44100 * 4]
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s32le", "-ar", "44100", "-ac", "1", "-i", "-", "-sample_fmt", "s16", f"{d}/mono.flac"], input=mono, check=True)
    both = b"".join(mono[i:i + 4] * 2 for i in range(0, len(mono), 4))
    got, text = capture(44100, [f"{d}/mono.flac"])
    report("mono plays on both sides, bit-exact", both in got and ", bit-perfect" in text, difference(both, got, 44100))

    got, text = capture(48000, [files[1]])
    report("a rate held by another program is resampled to, and it is named", any(got) and ("resampled, as arecord (" in text or "resampled, as another program" in text))

    sheet = ('FILE "long.wav" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nTITLE "Second"\nINDEX 01 00:01:30\n')
    open(f"{d}/album.cue", "w").write(sheet)
    got, text = capture(44100, [f"{d}/album.cue"])
    report("the tracks of a cue sheet join exactly", long in got and "Second" in text, difference(long, got, 44100))

    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", "-i", f"{d}/long.flac", "-c", "copy", "-metadata", "CUESHEET=" + sheet, f"{d}/tagged.flac"], check=True)
    got, text = capture(44100, [f"{d}/tagged.flac", "--track", "2"])
    report("one track of a cue sheet in a file's tags is exact", long[105 * 588 * 8 - 8:] not in got and long[105 * 588 * 8:] in got and "[1/1] Second" in text, difference(long[105 * 588 * 8:], got, 44100))

    if len(sys.argv) > 5:
        worker, decoder, dsf, raw = sys.argv[2:6]
        reader = [] if worker == "-" else ["--worker", worker, "--decoder", decoder]
        got, text = capture(176400, [*reader, "--dop", dsf])
        raw = open(raw, "rb").read()
        frames = b"".join(struct.pack("<8B", 0, raw[i + 2], raw[i], m, 0, raw[i + 3], raw[i + 1], m)
                          for i, m in zip(range(0, len(raw), 4), (0x05, 0xFA) * (len(raw) // 8 + 1)))
        ok = frames in got
        if not ok:  # the decoder may start on the other marker
            frames = b"".join(struct.pack("<8B", 0, raw[i + 2], raw[i], m, 0, raw[i + 3], raw[i + 1], m)
                              for i, m in zip(range(0, len(raw), 4), (0xFA, 0x05) * (len(raw) // 8 + 1)))
            ok = frames in got
        report("DSD64 as DoP is bit-exact", ok and " as DoP, " in text and ", bit-perfect" in text, difference(frames, got, 176400))

        # Raw, in every form that a device may ask for. The recorder has the card already, and so decides
        frames = raw[:len(raw) // 8 * 8]
        for kind, width in (("DSD_U32_BE", 4), ("DSD_U32_LE", 4), ("DSD_U16_BE", 2), ("DSD_U16_LE", 2), ("DSD_U8", 1)):
            got, text = capture(352800 // width, [*reader, "--dsd", dsf], kind=kind)
            if "raw" not in text and "Sample format non available" in details:
                print("skip raw DSD: the loopback card of this kernel does not take it")
                break
            channels = []
            for side in (0, 1):
                part = frames[side::2]
                channels.append(b"".join(part[i:i + width][::-1] for i in range(0, len(part), width)) if kind.endswith("LE") else part)
            wanted = bytearray(len(frames))
            for side in (0, 1):
                for b in range(width):
                    wanted[side * width + b::2 * width] = channels[side][b::width]
            at = got.find(wanted)
            rest = got[at + len(wanted):] if at >= 0 else b""
            quiet = 0
            while rest[quiet:quiet + 1] == b"\x69":
                quiet += 1
            report(f"DSD64 raw as {kind} is bit-exact, and ends in silence", at >= 0 and f"DSD64, raw ({kind})" in text and ", bit-perfect" in text and quiet > 2000,
                   f"(found at {at}, {quiet} bytes of silence after it)")
        # Pausing and seeking come upon it anywhere
        got, text = capture(88200, [*reader, "--dsd", dsf, "--start", "0.5"], kind="DSD_U32_BE")
        report("DSD64 raw: a start inside the track plays", "raw (DSD_U32_BE)" in text and ", bit-perfect" in text)

sys.exit(failed)
