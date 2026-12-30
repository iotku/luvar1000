#!/usr/bin/env python3
"""Plays from a radio station and a web server on this computer.

    tests/radio_test.py build/luvar-play build/fake-worker

Needs ffmpeg to make what they send. Nothing is heard.
"""
import base64, concurrent.futures, http.server, os, re, shutil, socket, ssl, subprocess, sys, tempfile, threading, time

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
            if self.path in ("/mp3", "/mp3?safe", "/old", "/aac", "/aac?direct"):
                kind, data = ("audio/aac", AAC) if self.path.startswith("/aac") else ("audio/mpeg", RAW)
                self.head(kind, meta, line=b"ICY 200 OK" if self.path == "/old" else b"HTTP/1.0 200 OK")
                self.send(icy(data, [(0, "Böse Band - It's one; two".encode("latin1")), (48000, "Björk - Jóga".encode())]))
            elif self.path == "/drops":  # ends in the middle of a song, and refuses the second attempt
                if count == 2:
                    return self.send_error(503)
                self.head("audio/mpeg", meta)
                self.send(icy(RAW[:64000], [(0, b"Part %d" % count)]))
            elif self.path == "/returns":  # once
                if count == 2:
                    return self.send_error(503)
                self.head("audio/mpeg")
                self.send(RAW[:64000] if count == 1 else RAW)
                if count > 1:
                    finished.wait(30)
            elif self.path == "/silent":
                self.head("audio/mpeg")
                self.wfile.write(RAW[:40000])
                finished.wait(30)
            elif self.path.startswith("/hls/"):  # its parts are elsewhere
                self.wfile.write(b"HTTP/1.0 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\n\r\n#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:20\n#EXTINF:20,\n"
                                 + f"https://localhost:{self.path.split('/')[2]}/part.aac\n#EXT-X-ENDLIST\n".encode())
            elif self.path == "/part.aac":
                self.wfile.write(b"HTTP/1.0 200 OK\r\nContent-Type: audio/aac\r\nContent-Length: %d\r\n\r\n" % len(AAC) + AAC)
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


environment = {k: v for k, v in os.environ.items() if k.lower() not in ("http_proxy", "no_proxy")} | {"SSL_CERT_FILE": os.path.join(folder, "ca.pem")}
server = Server(("127.0.0.1", 0), Station)
threading.Thread(target=server.serve_forever, daemon=True).start()
address = f"http://127.0.0.1:{server.server_port}"
failed = []


# Servers with certificates: one of an authority that is trusted here, one for another name, and one of nobody
def certificates():
    def run(*more):
        subprocess.run(["openssl", *more], cwd=folder, check=True, capture_output=True)
    run("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=Test authority", "-addext", "basicConstraints=critical,CA:TRUE", "-keyout", "ca.key", "-out", "ca.pem")
    for name, host in (("good", "localhost"), ("other", "elsewhere.test")):
        with open(os.path.join(folder, name + ".ext"), "w") as f:
            f.write(f"subjectAltName=DNS:{host}\nbasicConstraints=CA:FALSE\n")
        run("req", "-newkey", "rsa:2048", "-nodes", "-subj", f"/CN={host}", "-keyout", name + ".key", "-out", name + ".csr")
        run("x509", "-req", "-in", name + ".csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-days", "2", "-extfile", name + ".ext", "-out", name + ".pem")
    run("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost", "-keyout", "own.key", "-out", "own.pem")


class Secure(Server):
    def __init__(self, name):
        super().__init__(("127.0.0.1", 0), Station)
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(os.path.join(folder, name + ".pem"), os.path.join(folder, name + ".key"))
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def finish_request(self, request, client):
        try:
            with self.context.wrap_socket(request, server_side=True) as s:
                super().finish_request(s, client)
        except OSError:
            pass  # refused, as is wanted


class Proxy(http.server.BaseHTTPRequestHandler):
    asked = []

    def log_message(self, *_):
        pass

    def join(self, to):
        def pump(a, b):
            try:
                while data := a.recv(65536):
                    b.sendall(data)
            except OSError:
                pass
        threading.Thread(target=pump, args=(self.connection, to), daemon=True).start()
        pump(to, self.connection)

    def do_CONNECT(self):
        self.asked.append(self.path)
        self.wfile.write(b"HTTP/1.1 200 Connected\r\n\r\n")
        with socket.create_connection(("127.0.0.1", int(self.path.split(":")[1]))) as to:
            self.join(to)

    def do_GET(self):  # each name is this computer
        self.asked.append(self.path)
        if "login.invalid" in self.path and self.headers["Proxy-Authorization"] != "Basic " + base64.b64encode(b"me:p@ss%").decode():
            self.wfile.write(b'HTTP/1.1 407 Who are you\r\nProxy-Authenticate: Basic realm="x"\r\nContent-Length: 0\r\n\r\n')
            return
        with socket.create_connection(("127.0.0.1", server.server_port)) as to:
            path = "/" + self.path.split("/", 3)[3]
            to.sendall(f"GET {path} HTTP/1.0\r\n".encode() + b"".join(f"{k}: {v}\r\n".encode() for k, v in self.headers.items()) + b"\r\n")
            self.join(to)


def report(name, good, text=""):
    print("ok  " if good else "FAIL", name, "" if good else "\n" + text)
    if not good:
        failed.append(name)


def play(path, seconds, *more, prefix="", whole=False, more_environment={}):
    """What it said, with the time of each line, and how long it took to stop."""
    p = subprocess.Popen([player, "-d", "null", *more, path if whole else prefix + address + path], env=environment | more_environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True)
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
    text, _, _ = play("/returns", 9)
    report("and says why, until it is", 0 <= when(text, "trying again: Server returned 5") < when(text, "connected again") and text.count("connected again") == 1 and "error" not in text, text)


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


def unreachable():
    """What is wrong, in words, and the address only once"""
    with socket.socket() as s:  # where nobody listens, as this one does not
        s.bind(("127.0.0.1", 0))
        nobody = f"127.0.0.1:{s.getsockname()[1]}"
        for name, what, says, *more in (("a server that is not there", f"http://{nobody}/x", "127.0.0.1 refuses the connection"),
                                        ("a server with a certificate that is not there", f"https://{nobody}/x", "127.0.0.1 refuses the connection"),
                                        ("a proxy that is not there", "http://station.invalid/x", "the proxy refuses the connection", "--proxy", "me:secret@" + nobody),
                                        ("a name that is not known", "http://nowhere.invalid/x", "cannot find nowhere.invalid. Is the ")):
            text, _, code = play(what, 25, *more, whole=True)
            report(f"{name} is told", code == 1 and says in text and text.count(what) == 1 and "secret" not in text and "Input/output" not in text, text)


def elsewhere():
    """A component knows where it is, and which header is wanted. The address may hold a key, so it is not shown."""
    ours = ("--worker", worker, "--decoder", "/any.dll")
    text, _, code = play("/key.mp3?secret", 40, "--start", "14", *ours, prefix="fake://elsewhere")
    report("a track that a component leaves to us plays from its server", code == 0 and seen["/key.mp3?secret"] > 1, text)
    text, _, code = play("/none?secret", 10, *ours, prefix="fake://elsewhere")
    ours = text.replace("fake://elsewhere" + address + "/none?secret", "")
    report("its errors do not show the address", code == 1 and "404" in text and "secret" not in ours, text)


def web(port, path="/mp3?safe"):
    return f"https://localhost:{port}{path}"


def plays(text):
    return "Test Radio" in text and "error" not in text


def trusted(port):
    text, _, _ = play(web(port), 3, whole=True)
    report("https: a server with a good certificate", plays(text), text)


def refused(name, port):
    text, _, code = play(web(port), 10, whole=True)
    report(f"https: a certificate {name} is refused", code == 1 and "certificate is not trusted" in text and "Test Radio" not in text, text)
    text, _, _ = play(web(port), 3, "--any-certificate", whole=True)
    report(f"https: a certificate {name} is taken if wanted", plays(text), text)


def not_there(port):
    text, _, code = play(web(port, "/none"), 10, whole=True)
    report("https: another problem is not blamed on the certificate", code == 1 and "404" in text and "certificate" not in text, text)


def parts(good, own):
    text, _, _ = play(web(good, f"/hls/{good}"), 3, whole=True)
    report("https: HLS", "aac, 44.1 kHz" in text and "error" not in text, text)
    text, _, _ = play(web(good, f"/hls/{own}"), 10, whole=True)
    report("https: parts of HLS from a server that is not trusted are refused", "aac, 44.1 kHz" not in text and "error" in text, text)
    text, _, _ = play(web(good, f"/hls/{own}"), 3, "--any-certificate", whole=True)
    report("https: and taken if wanted", "aac, 44.1 kHz" in text, text)


def asked(what):
    return any(what in a for a in Proxy.asked)


def tunnel(port):
    text, _, _ = play(web(port), 3, "--proxy", proxy, whole=True)
    report("https: through a proxy", plays(text) and asked(f"localhost:{port}"), text + str(Proxy.asked))


def proxied():
    text, _, _ = play("http://station.invalid/mp3?safe", 3, "--proxy", proxy, whole=True)
    report("a proxy is asked, and knows the name", plays(text) and asked("station.invalid"), text + str(Proxy.asked))
    text, _, _ = play("http://login.invalid/mp3?safe", 3, "--proxy", "me:p%40ss%25@" + proxy, whole=True)
    report("a proxy with a password", plays(text) and asked("login.invalid"), text + str(Proxy.asked))
    text, _, _ = play("http://login.invalid/mp3?safe", 3, "--proxy", "me:wrong@" + proxy, whole=True)
    report("and a wrong one, which is not shown", "error" in text and "wrong" not in text, text)
    system = {"http_proxy": "http://" + proxy}
    text, _, _ = play("http://system.invalid/mp3?safe", 3, whole=True, more_environment=system)
    report("the proxy of the environment", plays(text) and asked("system.invalid"), text + str(Proxy.asked))
    text, _, _ = play("/aac?direct", 3, "--proxy", "none", more_environment=system)
    report("no proxy, though the environment has one", plays(text) and not asked("direct"), text + str(Proxy.asked))


relay = Server(("127.0.0.1", 0), Proxy)
threading.Thread(target=relay.serve_forever, daemon=True).start()
proxy = f"127.0.0.1:{relay.server_port}"
jobs = [(proxied,)]
if shutil.which("openssl"):
    certificates()
    good, other, own = (Secure(n).server_port for n in ("good", "other", "own"))
    jobs += [(trusted, good), (refused, "for another name", other), (refused, "of nobody", own), (not_there, good), (parts, good, own), (tunnel, good)]
else:
    print("skip certificates: there is no openssl")
with concurrent.futures.ThreadPoolExecutor(30) as pool:
    for job in [pool.submit(*j) for j in [(station, "/mp3", "MP3"), (station, "/aac", "AAC"), (station, "/old", "an old server"), (drops,), (silent,), (never,), (file,), (missing,), (unreachable,), (elsewhere,), *((ogg, p) for p in OGG), *jobs]]:
        job.result()
report("it says who asks", re.match(r"\w+/\d", seen["agent"]) is not None, seen["agent"])
finished.set()
subprocess.run(["rm", "-r", folder])
sys.exit(1 if failed else 0)
