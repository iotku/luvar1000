#!/usr/bin/env python3
"""Plays through PipeWire and JACK, and compares what arrives there with the source.

    tests/server_test.py build/luvar-play [pipewire] [jack]

pipewire needs a running server and pw-record; it uses a virtual sink of its own. jack needs jackd
and jack_rec, and starts a server without hardware. Both need ffmpeg.
"""
import array, math, os, pty, random, signal, struct, subprocess, sys, tempfile, time, fcntl, termios, re

player = os.path.abspath(sys.argv[1])
which = sys.argv[2:] or ["pipewire", "jack"]
failed = False


def noise(frames, bits, seed):  # floats that hold integers of that size
    r = random.Random(seed)
    half = 1 << (bits - 1)
    return array.array("f", (r.randrange(-half // 2, half // 2) / half for _ in range(frames * 2)))


def flac(path, samples, rate, bits):
    ints = array.array("i", (int(x * 2147483648) for x in samples))
    fmt = ["-sample_fmt", "s16"] if bits == 16 else ["-sample_fmt", "s32", "-bits_per_raw_sample", "24"]
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s32le", "-ar", str(rate), "-ac", "2", "-i", "-", *fmt, path], input=ints.tobytes(), check=True)


def wav_floats(path, raw=False):
    out = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-f", "f32le", "-"], capture_output=True).stdout
    return array.array("f", out[:len(out) // 8 * 8])


def play(device, args, keys=()):
    master, slave = pty.openpty()
    p = subprocess.Popen([player, "-d", device, *args], stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         preexec_fn=lambda: (os.setsid(), fcntl.ioctl(0, termios.TIOCSCTTY, 0)))
    begin = time.time()
    for at, key in keys:
        time.sleep(max(0, begin + at - time.time()))
        os.write(master, key)
    text = p.communicate(timeout=60)[0].decode()
    os.close(master)
    os.close(slave)
    return text


def report(name, ok, detail=""):
    global failed
    failed |= not ok
    print("ok  " if ok else "FAIL", name, "" if ok else detail, flush=True)


def compare(source, got):
    """The stretches of the source that arrived intact, for the message when some did not."""
    a, b = source.tobytes(), got.tobytes()
    parts, at, last = [], 0, None
    while at + 256 <= len(a) and len(parts) < 12:
        found = b.find(a[at:at + 256])
        if found < 0:
            at += 256
            continue
        n = 0
        while at + n < len(a) and b[found + n:found + n + 8] == a[at + n:at + n + 8]:
            n += 8
        parts.append(f"source {at // 8}..{(at + n) // 8} at {found // 8}")
        at += max(n, 256)
    return f"{len(a) // 8} frames, captured {len(b) // 8}: " + "; ".join(parts) + "\n"


def tone_error(samples, rate, hertz):
    """How far the loudest whole second is from a pure tone, in dB below it."""
    left = samples[0::2]
    first = next((i for i, v in enumerate(left) if abs(v) > 0.01), None)
    if first is None or first + rate > len(left):
        return 0
    x = left[first + rate // 4:first + rate // 4 + rate // 2]
    w = 2 * math.pi * hertz / rate
    c = 2 / len(x) * sum(v * math.cos(w * i) for i, v in enumerate(x))
    s = 2 / len(x) * sum(v * math.sin(w * i) for i, v in enumerate(x))
    rest = sum((v - c * math.cos(w * i) - s * math.sin(w * i)) ** 2 for i, v in enumerate(x)) / len(x)
    return 10 * math.log10((c * c + s * s) / 2 / max(rest, 1e-30))


def pipewire(d):
    sink, card = "luvar-test", "luvar-card"
    subprocess.run(["pw-cli", "create-node", "adapter", "{ factory.name=support.null-audio-sink node.name=" + sink +
                    " media.class=Audio/Sink object.linger=true audio.position=[ FL FR ] node.description=\"Luvar Test Analog Stereo\" device.profile.description=\"Analog Stereo\" }"], check=True, stdout=subprocess.DEVNULL)
    time.sleep(0.5)

    def record(rate, args, keys=()):
        path = f"{d}/rec.wav"
        r = subprocess.Popen(["pw-record", "-P", "{ stream.capture.sink=true }", "--target", sink, "--rate", str(rate), "--channels", "2", "--format", "f32", path],
                             stdout=subprocess.DEVNULL)
        time.sleep(0.7)
        text = play("pipewire:" + sink, args, keys)
        time.sleep(0.3)
        r.send_signal(signal.SIGINT)
        r.wait()
        return wav_floats(path), text

    try:
        for rate, bits in ((44100, 16), (96000, 24)):
            s = noise(2 * rate, bits, rate)
            flac(f"{d}/{rate}.flac", s, rate, bits)
            got, text = record(rate, [f"{d}/{rate}.flac"])
            report("PipeWire: the status has the short name of the device", "PipeWire: Luvar Test, " in text, text)
            report(f"PipeWire runs at {rate} Hz and gets every {bits}-bit sample", s.tobytes() in got.tobytes(), compare(s, got) + text)
        s = noise(3 * 44100, 16, 1)
        cut = 2 * 60001
        flac(f"{d}/a.flac", s[:cut], 44100, 16)
        flac(f"{d}/b.flac", s[cut:], 44100, 16)
        got, text = record(44100, [f"{d}/a.flac", f"{d}/b.flac"])
        report("PipeWire: two tracks join without a gap", s.tobytes() in got.tobytes(), compare(s, got) + text)
        got, text = record(44100, [f"{d}/a.flac", f"{d}/b.flac"], [(1.2, b" "), (2.0, b" ")])
        whole = got.tobytes()
        first = whole.find(s[:200].tobytes())
        n = 0
        while first >= 0 and n < len(s) and whole[first + 4 * n:first + 4 * n + 8] == s[n:n + 2].tobytes():
            n += 2
        report("PipeWire: pause and resume lose nothing", 0 < n < len(s) and s[n:].tobytes() in whole, f"{n} of {len(s)} before the pause\n{compare(s, got)}{text}")

        got, text = record(44100, [f"{d}/a.flac", f"{d}/b.flac"], [(1.1, b"\x1b[D")])
        report("PipeWire: going back to the start loses nothing there", got.tobytes().count(s[:2 * 4096].tobytes()) == 2, compare(s, got) + text)

        # Alone on what poses as a sound card. The recorder is linked by hand, as it would count as another program
        subprocess.run(["pw-cli", "create-node", "adapter", "{ factory.name=support.null-audio-sink node.name=" + card +
                        " device.api=alsa media.class=Audio/Sink object.linger=true audio.position=[ FL FR ] }"], check=True, stdout=subprocess.DEVNULL)
        time.sleep(0.5)

        def alone(args, meanwhile):
            with open(f"{d}/alone", "w+b") as said:
                p = subprocess.Popen([player, "-d", "pipewire:" + card, "--exclusive", *args], stdin=subprocess.DEVNULL, stdout=said, stderr=subprocess.STDOUT)
                time.sleep(1)
                result = meanwhile()
                p.wait(timeout=30)
                said.seek(0)
                return result, said.read().decode()

        s = noise(4 * 96000, 24, 5)
        flac(f"{d}/alone.flac", s, 96000, 24)

        def capture():
            r = subprocess.Popen(["pw-record", "--target", "0", "-P", "{ node.name=luvar-ear }", "--rate", "96000", "--channels", "2", "--format", "f32", f"{d}/alone.wav"], stdout=subprocess.DEVNULL)
            time.sleep(0.4)
            for side in ("FL", "FR"):
                subprocess.run(["pw-link", f"{card}:monitor_{side}", f"luvar-ear:input_{side}"], check=True)
            other = subprocess.run(["timeout", "1", "pw-play", "--target", card, f"{d}/a.flac"], capture_output=True).returncode
            time.sleep(1)
            r.send_signal(signal.SIGINT)
            r.wait()
            return other
        other, text = alone([f"{d}/alone.flac"], capture)
        got = wav_floats(f"{d}/alone.wav")
        middle = got[96000 // 2:96000 * 3 // 2]  # half a second
        report("PipeWire, exclusive: every 24-bit sample arrives, others are refused, and the status says bit-perfect",
               len(middle) == 96000 and any(middle) and middle.tobytes() in s.tobytes() and other not in (0, 124) and ", exclusive" in text and ", bit-perfect" in text and "not bit-perfect" not in text,
               f"the other: {other}, {compare(s, got)}{text}")
        first = subprocess.Popen(["pw-play", "--target", card, f"{d}/alone.flac"], stdout=subprocess.DEVNULL)
        time.sleep(0.5)
        text = play("pipewire:" + card, ["--exclusive", f"{d}/b.flac"])
        first.terminate()
        first.wait()
        report("PipeWire: a device in use is shared after all, and the status says so", "did not give exclusive access" in text and ", exclusive" not in text, text)

        # A server set to small cycles, which it would make even smaller at this rate
        limits = {"clock.min-quantum": "32", "clock.quantum": "128", "clock.max-quantum": "128"}
        listed = subprocess.run(["pw-metadata", "-n", "settings"], capture_output=True, text=True).stdout
        before = {k: listed.split(f"key:'{k}' value:'")[1].split("'")[0] for k in limits}
        change = lambda values: [subprocess.run(["pw-metadata", "-n", "settings", "0", k, v], check=True, stdout=subprocess.DEVNULL) for k, v in values.items()]
        change(limits)
        flac(f"{d}/long.flac", noise(12 * 44100, 16, 3), 44100, 16)
        sizes, shown = [], []
        try:
            # The last with another program playing, which wants small cycles and must get them
            for args, usual in (([], False), (["--buffer", "256"], False), (["--buffer", "-1"], False), ([], True), ([], "shared")):
                if usual:
                    change(before | {"clock.min-quantum": "32"})
                other = subprocess.Popen(["pw-play", "--target", sink, "--latency", "256", f"{d}/long.flac"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) if usual == "shared" else None
                p = subprocess.Popen([player, "-d", "pipewire:" + sink, *args, f"{d}/long.flac"], stdin=subprocess.DEVNULL, stdout=(said := open(f"{d}/said", "w+b")), stderr=subprocess.DEVNULL)
                time.sleep(0.8)
                top = subprocess.run(["pw-top", "-b", "-n", "3"], capture_output=True, text=True).stdout
                for q in filter(None, (p, other)):
                    q.terminate()
                    q.wait()
                said.seek(0)
                shown.append(int(([b"0"] + re.findall(rb"buffer (\d+)", said.read()))[-1]))
                said.close()
                # The first lists come before anything was measured
                sizes += [n for l in top.splitlines() if l.split()[-1:] == [sink] and l.startswith("R") and (n := int(l.split()[2]))][-1:] or [0]
        finally:
            change(before)
        report("PipeWire uses the buffer size asked for, and by default one that suits the server and other programs", sizes == [128, 256, 64, 1024, 256], str(sizes))

        report("PipeWire: the status tells the buffer size in use", shown == sizes, f"{shown}, not {sizes}")

        # A device that lacks the file's rate: the server would follow the file, and convert for the device itself
        fixed = "luvar-fixed"
        subprocess.run(["pw-cli", "create-node", "adapter", "{ factory.name=support.null-audio-sink node.name=" + fixed +
                        " media.class=Audio/Sink object.linger=true audio.rate=44100 audio.position=[ FL FR ] }"], check=True, stdout=subprocess.DEVNULL)
        time.sleep(0.5)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=f=1000:r=32000:d=3", "-c:a", "pcm_s16le", f"{d}/32000.wav"], check=True)
        p = subprocess.Popen([player, "-d", "pipewire:" + fixed, f"{d}/32000.wav"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        time.sleep(1.8)
        top = subprocess.run(["pw-top", "-b", "-n", "2"], capture_output=True, text=True).stdout
        text = p.communicate(timeout=30)[0].decode()
        subprocess.run(["pw-cli", "destroy", fixed], stdout=subprocess.DEVNULL)
        rates = [l.split()[3] for l in top.splitlines() if l.startswith("R") and l.split()[-1] == fixed]
        report("PipeWire runs at the rate of a device that lacks the file's, and the status says why", rates[-1:] == ["44100"] and "does not take the file's rate" in text, f"{rates}\n{text}\n{top}")

        # The user has fixed the server at another rate.
        settings = ["pw-metadata", "-n", "settings", "0", "clock.force-rate"]
        subprocess.run([*settings, "48000"], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc=0.5*sin(2*PI*1000*t)|0.5*sin(2*PI*1000*t):s=44100:d=2", "-c:a", "pcm_s24le", f"{d}/tone.wav"], check=True)
        try:
            got, text = record(48000, [f"{d}/tone.wav"])
        finally:
            subprocess.run([*settings, "0"], stdout=subprocess.DEVNULL)
        clean = tone_error(got, 48000, 1000)
        report("PipeWire at another rate gets a clean tone, and the status says why", clean > 110 and "resampled, as PipeWire runs at 48 kHz" in text, f"{clean:.0f} dB\n{text}")
        p = subprocess.Popen([player, "-d", "pipewire:" + card, f"{d}/long.flac"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        time.sleep(1.5)
        subprocess.run(["pw-cli", "destroy", card], stdout=subprocess.DEVNULL)
        begin = time.time()
        text = p.communicate(timeout=30)[0].decode()
        report("PipeWire: a device that disappears ends playback with an error", "error: PipeWire: " + card + " is gone" in text and time.time() - begin < 2, f"{time.time() - begin:.1f} s\n{text}")
    finally:
        for made in (sink, card):
            subprocess.run(["pw-cli", "destroy", made], stdout=subprocess.DEVNULL)
    text = play("pipewire:no-such-sink", [f"{d}/a.flac"])
    report("PipeWire: a sink that does not exist gives an error", "error: PipeWire" in text and "→" not in text, text)


def jack(d):
    env = "luvar-test"
    os.environ["JACK_DEFAULT_SERVER"] = env
    s = noise(3 * 44100, 16, 2)
    flac(f"{d}/j.flac", s, 44100, 16)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc=0.5*sin(2*PI*1000*t)|0.5*sin(2*PI*1000*t):s=44100:d=4", "-c:a", "pcm_s24le", f"{d}/jt.wav"], check=True)
    for rate, file in ((44100, "j.flac"), (48000, "jt.wav")):
        server = subprocess.Popen(["jackd", "-n", env, "-r", "-d", "dummy", "-r", str(rate), "-p", "1024"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.5)
        p = subprocess.Popen([player, "-d", "jack", f"{d}/{file}"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        time.sleep(0.6)
        ports = subprocess.run(["jack_lsp", "-c"], capture_output=True, text=True).stdout
        name = next((l.split(":")[0] for l in ports.splitlines() if ":out_1" in l and not l.startswith(" ")), "luvar1000")
        subprocess.run(["jack_rec", "-f", f"{d}/jack.wav", "-d", "2", "-b", "24", f"{name}:out_1", f"{name}:out_2"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        text = p.communicate(timeout=30)[0].decode()
        got = wav_floats(f"{d}/jack.wav")
        if rate == 44100:
            middle = got[rate // 2 * 2:rate * 3 // 2 * 2]  # a second of it
            report("JACK at the file's rate gets every sample", len(middle) == rate * 2 and any(middle) and middle.tobytes() in s.tobytes(), f"{len(got)} samples\n{text}\n{ports}")
            report("JACK: connected to the speakers", "system:playback_1" in ports and f"{name}:out_1" in ports.split("system:playback_1", 1)[1], ports)
        else:
            report("JACK at another rate gets a clean tone, and the status says why",
                   tone_error(got, rate, 1000) > 100 and "resampled, as JACK runs at 48 kHz" in text, f"{tone_error(got, rate, 1000):.0f} dB\n{text}")
            p = subprocess.Popen([player, "-d", "jack", f"{d}/{file}"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            time.sleep(1)
        server.terminate()
        server.wait()
    text = p.communicate(timeout=20)[0].decode()
    report("JACK: the server stopping ends playback with an error", p.returncode == 1 and "error: the JACK server stopped" in text, text)
    text = play("jack", [f"{d}/j.flac"])
    report("JACK: no server gives an error", "no JACK server is running" in text, text)


with tempfile.TemporaryDirectory() as d:
    for w in which:
        {"pipewire": pipewire, "jack": jack}[w](d)
sys.exit(failed)
