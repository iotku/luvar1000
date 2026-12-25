#!/usr/bin/env python3
"""Plays from a radio station and a web server on this computer.

    tests/radio_test.py build/luvar-play build/fake-worker

Needs ffmpeg to make what they send. Nothing is heard.
"""
import concurrent.futures, http.server, os, re, subprocess, sys, tempfile, threading, time

player, worker = sys.argv[1:]
folder = tempfile.mkdtemp()


def make(name, seconds, *options, tone=440):
    path = os.path.join(folder, name)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", f"sine={tone}:r=44100:d={seconds}", "-ac", "2", *options, path], check=True)
    with open(path, "rb") as f:
        return f.read()


has = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True).stdout
MP3 = make("a.mp3", 20, *(["-c:a", "libmp3lame"] if "libmp3lame" in has else ["-c:a", "mp2", "-f", "mp3"]), "-b:a", "128k", "-metadata", "title=From the file")
RAW = MP3[MP3.index(b"\xff\xfb") if b"\xff\xfb" in MP3 else 0:]
AAC = make("a.aac", 20, "-c:a", "aac", "-b:a", "128k")


def chain(ending, *options):  # as Icecast sends it: a new Ogg stream for each song
    return [make(f"{n}{ending}", 3, *options, "-metadata", f"title=Song {n}", "-metadata", f"artist=Band {n}", tone=300 * n) for n in (1, 2)]


OGG = {"/vorbis": ("audio/ogg", chain(".ogg", *(["-c:a", "libvorbis"] if "libvorbis" in has else ["-c:a", "vorbis", "-strict", "-2"]))),
       "/oggflac": ("audio/ogg", chain(".oga", "-c:a", "flac"))}
if "libopus" in has:
    OGG["/opus"] = ("audio/ogg", chain(".opus", "-c:a", "libopus", "-ar", "48000"))
INTERVAL = 4000
seen = {}  # requests by path
finished = threading.Event()


def icy(data, titles):
    """Titles are sent every INTERVAL bytes, by the position in the data."""
    out = b""
    for at in range(0, len(data) - INTERVAL + 1, INTERVAL):
        out += data[at:at + INTERVAL]
        title = next((t for start, t in reversed(titles) if at >= start), None)
        text = b"" if title is None else b"StreamTitle='" + title + b"';StreamUrl='';"
        blocks = (len(text) + 15) // 16
        out += bytes([blocks]) + text.ljust(blocks * 16, b"\0")
    return out


class Station(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def head(self, kind, *more, line=b"HTTP/1.0 200 OK"):
        self.wfile.write(line + b"\r\ncontent-type: " + kind.encode() + b"\r\nicy-name: Test Radio\r\nicy-genre: Tests\r\nicy-br: 128\r\n" + b"".join(m + b"\r\n" for m in more) + b"\r\n")

    def send(self, data, burst=96000, rate=16000):  # some at once, then as it is played
        begun = time.time()
        for at in range(0, len(data), 2000):
            while (at - burst) / rate > time.time() - begun:
                if finished.wait(0.02):
                    return
            self.wfile.write(data[at:at + 2000])

    def do_GET(self):
        count = seen[self.path] = seen.get(self.path, 0) + 1
        seen["agent"] = self.headers.get("User-Agent", "")
        assert self.headers.get("Icy-MetaData") == "1"
        meta = f"icy-metaint: {INTERVAL}".encode()
        try:
            if self.path in ("/mp3", "/old", "/aac"):
                kind, data = ("audio/aac", AAC) if self.path == "/aac" else ("audio/mpeg", RAW)
                self.head(kind, meta, line=b"ICY 200 OK" if self.path == "/old" else b"HTTP/1.0 200 OK")
                self.send(icy(data, [(0, "Böse Band - It's one; two".encode("latin1")), (48000, "Björk - Jóga".encode())]))
            elif self.path == "/drops":  # ends in the middle of a song, and refuses the second attempt
                if count == 2:
                    return self.send_error(503)
                self.head("audio/mpeg", meta)
                self.send(icy(RAW[:64000], [(0, b"Part %d" % count)]))
            elif self.path == "/silent":
                self.head("audio/mpeg")
                self.wfile.write(RAW[:40000])
                finished.wait(30)
            elif self.path == "/never":
                finished.wait(30)
            elif self.path in OGG:
                self.head(OGG[self.path][0])
                self.send(b"".join(OGG[self.path][1]), burst=10**9)
                finished.wait(30)
            elif self.path in ("/file.mp3", "/key.mp3?secret"):  # with a break
                if "key" in self.path and self.headers.get("X-Key") != "abc":
                    return self.send_error(403)
                start = int(re.match(r"bytes=(\d+)", self.headers.get("Range", "bytes=0-")).group(1))
                self.wfile.write(b"HTTP/1.0 206 Partial\r\nAccept-Ranges: bytes\r\nContent-Type: audio/mpeg\r\nContent-Length: %d\r\nContent-Range: bytes %d-%d/%d\r\n\r\n" % (len(MP3) - start, start, len(MP3) - 1, len(MP3)))
                self.wfile.write(MP3[start:start + 100000])
            else:
                self.send_error(404)
        except (BrokenPipeError, ConnectionResetError):
            pass


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 32


server = Server(("127.0.0.1", 0), Station)
threading.Thread(target=server.serve_forever, daemon=True).start()
address = f"http://127.0.0.1:{server.server_port}"
failed = []


def report(name, good, text=""):
    print("ok  " if good else "FAIL", name, "" if good else "\n" + text)
    if not good:
        failed.append(name)


def play(path, seconds, *more, prefix=""):
    """What it said, with the time of each line, and how long it took to stop."""
    p = subprocess.Popen([player, "-d", "null", *more, prefix + address + path], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True)
    lines, begun = [], time.time()
    reader = threading.Thread(target=lambda: lines.extend((time.time() - begun, l) for l in p.stdout))
    reader.start()
    try:
        p.wait(seconds)
        took = 0
    except subprocess.TimeoutExpired:
        p.terminate()
        asked = time.time()
        p.wait()
        took = time.time() - asked
    reader.join()
    return "".join(f"{t:5.1f} {l}" for t, l in lines), took, p.returncode


def when(text, what):
    return next((float(l[:5]) for l in text.splitlines() if what in l), -1)


def station(path, name):
    text, took, _ = play(path, 9)
    first, second = when(text, "now: Böse Band - It's one; two"), when(text, "now: Björk - Jóga")
    # The second begins 3 s into the audio, though that has arrived at once
    report(f"{name}: the station, and each song when it is heard", 0 <= first < 2 and 2 < second - first < 5 and "Test Radio" in text and "error" not in text, text)
    report(f"{name}: connects only once", seen[path] == 1, str(seen[path]))
    report(f"{name}: stops at once", took < 2, str(took))


def drops():
    text, _, _ = play("/drops", 12)
    report("a station that breaks off is connected again", 0 <= when(text, "Part 1") < when(text, "Part 3") and "error" not in text, text)


def silent():
    text, took, _ = play("/silent", 5)
    report("a station that falls silent can be stopped", took < 2 and "Test Radio" in text, text + str(took))


def never():
    text, took, _ = play("/never", 2)
    report("a server that does not answer can be stopped", took < 2, text + str(took))


def ogg(path):
    text, _, _ = play(path, 6)
    first, second = when(text, "now: Band 1 - Song 1"), when(text, "now: Band 2 - Song 2")
    report(f"{path[1:]}: songs of an Ogg station", 0 <= first < 2 and 2 < second - first < 5 and "error" not in text, text)


def file():
    text, _, code = play("/file.mp3", 40, "--start", "14")
    report("a file on a web server plays from the middle to the end, though the connection breaks", code == 0 and "From the file" in text and "now:" not in text and seen["/file.mp3"] > 1, text)


def missing():
    text, _, code = play("/none", 10)
    report("an address with nothing there gives an error", code == 1 and "404" in text, text)


def elsewhere():
    """A component knows where it is, and which header is wanted. The address may hold a key, so it is not shown."""
    ours = ("--worker", worker, "--decoder", "/any.dll")
    text, _, code = play("/key.mp3?secret", 40, "--start", "14", *ours, prefix="fake://elsewhere")
    report("a track that a component leaves to us plays from its server", code == 0 and seen["/key.mp3?secret"] > 1, text)
    text, _, code = play("/none?secret", 10, *ours, prefix="fake://elsewhere")
    ours = text.replace("fake://elsewhere" + address + "/none?secret", "")
    report("its errors do not show the address", code == 1 and "404" in text and "secret" not in ours, text)


with concurrent.futures.ThreadPoolExecutor(20) as pool:
    for job in [pool.submit(*j) for j in [(station, "/mp3", "MP3"), (station, "/aac", "AAC"), (station, "/old", "an old server"), (drops,), (silent,), (never,), (file,), (missing,), (elsewhere,), *((ogg, p) for p in OGG)]]:
        job.result()
report("it says who asks", re.match(r"\w+/\d", seen["agent"]) is not None, seen["agent"])
finished.set()
subprocess.run(["rm", "-r", folder])
sys.exit(1 if failed else 0)
