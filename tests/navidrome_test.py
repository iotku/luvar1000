#!/usr/bin/env python3
"""Runs foo_navidrome against the made-up server (navidrome_server.py) as the player does, writes down what comes out, and compares two such files.

    tests/navidrome_test.py run --driver build/navidrome-driver --component DIR/foo_navidrome.dll --out wine.json -- wine DIR/luvar-worker64.exe
    tests/navidrome_test.py run --driver build/navidrome-driver --component DIR/foo_navidrome.so --out native.json -- build/luvar-host
    tests/navidrome_test.py compare wine.json native.json
    tests/navidrome_test.py show wine.json

run takes about two minutes; --only NAME does one part, --many 200000 also measures a large library. compare says what differs and ends with 1,
unless all of it is in ALLOWED below. Nothing here is right or wrong by itself: the version for Windows is the measure.
"""
import argparse, hashlib, json, os, re, shutil, struct, subprocess, sys, tempfile, threading, time, traceback, urllib.request

import navidrome_media as media
from navidrome_server import KEY, PASSWORD, USER, Server

NOTHING = object() # what a file has where only the other has something
def one_only(a, b): return a is NOTHING or b is NOTHING
def nothing_new(a, b): return b is NOTHING or b == []
def lost(value): return isinstance(value, str) and re.search(r"network|connect|winhttp|unreachable|server does not answer", value, re.I)

# What may differ, and why: a pattern for the path, and perhaps what has to be true of the two values. The first that fits counts
ALLOWED = [
    (r"about/.*", "says which program was run"),
    (r"measured/.*", "times and memory, to be read, not compared"),
    (r"basics/versions/.*", "the version compiled for Linux is newer, and may describe itself differently"),
    (r"basics/worker", "names the program that loads the component"),
    (r".*/requests/agents", "the version for Windows asks servers itself, the one for Linux through the player"),
    (r"sound.*/by", "who decodes: the component, or the player from an address. The samples are compared either way"),
    (r"sound.*/(address|requests/asked/GET /rest/stream.*)", "only one side decodes itself, so only the other gives the address, and only it asks for the sound", one_only),
    (r"basics/described/.*", "windows that the player draws: only without Wine"),
    (r"basics/(settings|viewers|visuals)/.*", "without Wine these windows are described, see basics/described", nothing_new),
    (r"library/requests/asked/.*search3.*|library/again/requests|(trouble|commands)/requests/asked/.*search3.*", "from 1.56 on the songs are only asked for again after a scan of the server"),
    (r"commands/folder_afterwards.*", "the same: ratings and stars show in the library after the next scan"),
    (r"(playing|unreachable)/requests/asked/GET /rest/stream.*", "from 1.56 on it has the server prepare the tracks that come next", one_only),
    (r"trouble/breaks off/problem", "a connection that breaks off is noticed as such, not by what is missing in the text"),
    (r"(trouble|unreachable)/.*problem", "both say that the server was not reached, each in the words of its system", lambda a, b: lost(a) and lost(b)),
]


def guid(group, item): return "A1B2C3D4-1111-2222-AABB-CCDDEEFF%02X%02X" % (group, item)

# NavidromeGuids.h: s is text, i a number or a switch
SETTINGS = {"url": ("s", 1, 1), "user": ("s", 1, 2), "password": ("s", 1, 3), "key": ("s", 1, 6), "headers": ("s", 1, 0x0A), "scrobble": ("i", 1, 0x0B), "format": ("s", 1, 0x0C), "bitrate": ("i", 1, 0x0D), "language": ("s", 8, 1),
            "lyrics": ("i", 0x0C, 1), "path_style": ("i", 0x0D, 1)}


def write_settings(folder, **values):
    """The file of worker/host_config.cpp, by both of its names"""
    text = lambda b: struct.pack("<I", len(b)) + b
    out = struct.pack("<II", 0x3143564C, len(values))
    for name, value in values.items():
        kind, group, item = SETTINGS[name]
        out += text(f"{kind}cfg_var.{guid(group, item)}".encode()) + text(value.encode() if kind == "s" else struct.pack("<q", value))
    os.makedirs(folder, exist_ok=True)
    for name in "settings", "native.config": # under Wine, and native
        with open(os.path.join(folder, name), "wb") as f: f.write(out)


class Problem(Exception):
    pass


class Session:
    """A worker with the component, from its start to its end"""

    def __init__(self, options, folder, run=None):
        self.run, self.folder, self.files = run, folder, os.path.join(folder, "..", "files")
        os.makedirs(self.files, exist_ok=True)
        component = os.path.abspath(options.component)
        if os.path.basename(options.worker[0]).startswith("wine"): component = "Z:" + component.replace("/", "\\")
        options.worker = [os.path.abspath(w) if os.path.exists(w) else w for w in options.worker]
        where = os.path.dirname(os.path.abspath(options.worker[-1])) if os.path.exists(options.worker[-1]) else os.getcwd()
        self.errors = open(os.path.join(folder, "..", "stderr.txt"), "ab")
        self.process = subprocess.Popen([os.path.abspath(options.driver), component, folder, where, *options.worker], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.errors)
        self.about = self.ask("start", limit=240)
        self.pid = self.about["pid"]
        self.ask("commands") # so that it is loaded
        time.sleep(0.5)      # it still looks at its files

    def ask(self, *what, limit=150):
        """What the driver answers. If the worker says no, that is in "problem"; if it is gone, that is an exception"""
        line = "\t".join(str(w).replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n") for w in what)
        late = threading.Timer(limit, self.process.kill)
        late.start()
        try:
            self.process.stdin.write((line + "\n").encode())
            self.process.stdin.flush()
            said = self.process.stdout.readline()
        except OSError: said = b""
        finally: late.cancel()
        if not said: raise Problem(f"the driver ended at: {what[0]}")
        out = json.loads(said.decode("utf-8", "replace"))
        if out.get("gone"): raise Problem(f"the worker is gone at {what[0]}: {out['problem']}")
        return out

    def file(self, name="out"): return os.path.join(self.files, name)

    def memory(self):
        """Of all processes of the worker, in MB. Wine's server is not one of them"""
        total = 0
        for p in filter(str.isdigit, os.listdir("/proc")):
            try:
                with open(f"/proc/{p}/stat") as f: session = int(f.read().rsplit(")", 1)[1].split()[3])
                if session != self.pid: continue
                with open(f"/proc/{p}/status") as f: total += int(re.search(r"VmRSS:\s*(\d+)", f.read())[1])
            except (OSError, TypeError): pass
        return round(total / 1024, 1)

    def __enter__(self): return self
    def __exit__(self, *a):
        try: self.ask("quit", limit=20)
        except Problem: pass
        try: self.process.wait(20)
        except subprocess.TimeoutExpired: self.process.kill(); self.process.wait()
        self.process.stdin.close(); self.process.stdout.close(); self.errors.close()
        with open(self.errors.name, "rb") as f: said = f.read()
        if self.run and b"rosetta error" in said: self.run.emulator_failed = True # it ends the process at what may be an access violation, see docs/bridge-findings.md


def digest(data): return hashlib.md5(data).hexdigest()


def wait_for(what, seconds=8):
    end = time.time() + seconds
    while time.time() < end:
        if what(): return True
        time.sleep(0.05)
    return False


class Run:
    def __init__(self, options):
        self.options, self.results, self.measured = options, {}, {}
        self.base = tempfile.mkdtemp(prefix="navidrome-test-")
        self.server, self.again, self.emulator_failed = None, {}, False

    def settings(self, name, **more):
        """A folder of settings of its own"""
        folder = os.path.join(self.base, name, "settings")
        write_settings(folder, **{"url": self.server.address, "user": USER, "password": PASSWORD, "language": "en", **more})
        return folder

    def session(self, name, **more): return Session(self.options, self.settings(name, **more), self)

    def tidy(self, value):
        """Without what is new each time: the port, the folder; and without the login"""
        if isinstance(value, dict): return {k: self.tidy(v) for k, v in value.items() if k not in ("ok", "seconds", "pid")}
        if isinstance(value, (list, tuple)): return [self.tidy(v) for v in value]
        if isinstance(value, float): return round(value, 5)
        if not isinstance(value, str): return value
        value = value.replace(f"127.0.0.1:{self.server.port}", "SERVER")
        for path in (self.base, "Z:" + self.base.replace("/", "\\")): value = value.replace(path, "FOLDER")
        return re.sub(r"(?<=[?&])(?:u|t|s|p|apiKey)=[^&]*&?", "", value)

    def part(self, name, do):
        """One part. Its requests to the server are kept as well, sorted, as threads send them in any order"""
        if self.options.only and name not in self.options.only and name.split("-")[0] not in self.options.only: return
        for attempt in range(1, 21):
            began, before, self.emulator_failed = time.time(), len(self.server.requests), False
            self.server.fresh()
            try: out = do()
            except Exception as e:
                out = {"FAILED": f"{type(e).__name__}: {e}"}
                if self.emulator_failed: # once more, from the start. How often is written down
                    self.again[name] = attempt
                    self.server.calm(); self.server.up()
                    self.server.password, self.server.key = PASSWORD, KEY
                    shutil.rmtree(self.base); os.makedirs(self.base)
                    continue
                traceback.print_exc()
            break
        self.server.calm()
        self.server.up()
        self.server.password, self.server.key = PASSWORD, KEY
        time.sleep(0.2)
        asked = self.server.requests[before:]
        count = {}
        for r in asked:
            if r["headers"].get("User-Agent", "").startswith("Python"): continue # the test itself
            q = {k: v for k, v in r["query"].items() if k not in ("v", "c", "f", "time", "positionMs")} # times are compared elsewhere, with some room
            key = f"{r['method']} {r['path']} {json.dumps(q, ensure_ascii=False, sort_keys=True)} {r['login']} {r['status']}" + "".join(f" {k}: {v}" for k, v in sorted(r["headers"].items()) if k == "Range" or k.lower().startswith("x-"))
            count[key] = count.get(key, 0) + 1
        agents = sorted({r["headers"].get("User-Agent", "") for r in asked if not r["headers"].get("User-Agent", "").startswith("Python")})
        self.results[name] = self.tidy({**out, "requests": {"asked": dict(sorted(count.items())), "agents": agents}})
        print(f"{name}: {time.time() - began:.1f} s{'  FAILED' if 'FAILED' in out else ''}", flush=True)

    # ---- Which song is which ----

    def folder(self, s, address="navidrome://server/"):
        found = s.ask("folder", address, "all", limit=600)
        self.tracks = found.get("tracks", [])
        return found

    def at(self, i):
        """The number that song i of the server has in the folder, by its tags"""
        song = self.server.library.song(i)
        for n, t in enumerate(self.tracks):
            tags = {k.lower(): v for k, v in t["tags"]}
            if tags.get("title", "") == song["title"] and tags.get("album", "") == song["album"] and tags.get("tracknumber") == str(song.get("track")) and tags.get("discnumber") == str(song.get("discNumber")): return n
        raise Problem(f"song {i} is not in the folder")

    def usual(self, n):
        """Song n of those without anything odd"""
        return self.server.library.first[17] + n

    def lasting(self, low, high, count):
        """Usual songs of about that length, in seconds"""
        lib = self.server.library
        return [i for i in range(self.usual(0), lib.total) if low <= lib.song(i)["duration"] <= high][:count]

    # ---- The parts ----

    def basics(self):
        """What the component has: versions, decoders, pages, commands; which addresses it plays"""
        with self.session("basics") as s:
            out = {k: s.ask(k) for k in ("versions", "inputs", "dsps", "settings", "viewers", "visuals", "commands", "listens", "described")}
            out["worker"] = f"{s.about['ident']}, {s.about['bits']} bits"
            song = self.server.library.song_id(0)
            out["plays"] = {p: s.ask("plays", p)["plays"] for p in (f"navidrome://track/{song}", "navidrome://track/", "navidrome://server/Nobody/Nothing/01. No.flac", "navidrome://", "navidrome:/x", "http://127.0.0.1:9/a.mp3",
                                                                   f"http://127.0.0.1:9/rest/stream.view?id={song}", "/tmp/a.flac", "subsonic://track/1")}
        return out

    def library(self):
        """The folder of the library: all tracks with tags, lengths, gains; asked again; other addresses; paths as on the server"""
        with self.session("library") as s:
            found = self.folder(s)
            out = {"count": found["count"], "order": digest("\n".join(t["path"] for t in self.tracks).encode()), "tracks": {t["path"]: {k: v for k, v in t.items() if k != "path"} for t in self.tracks}}
            asked = len(self.server.requests)
            again = s.ask("folder", "navidrome://server/", "all")
            out["again"] = {"same": again.get("tracks") == self.tracks, "requests": [r["path"] for r in self.server.requests[asked:]]}
            out["other_addresses"] = {a: {k: s.ask("folder", a, "brief").get(k) for k in ("ok", "known", "count", "problem")} for a in ("navidrome://server", "navidrome://other/", "navidrome://server/The Set/", "navidrome://server/The Set/Three Discs", "navidrome://server/Nobody/", "navidrome://", "other://server/")}
        with self.session("library-server-paths", path_style=1) as s:
            out["server_paths"] = sorted(t["path"] for t in self.folder(s)["tracks"])
        return out

    def fetch(self, address, headers=""):
        r = urllib.request.Request(address, headers=dict(h.split(": ", 1) for h in headers.split("\r\n") if ": " in h))
        with urllib.request.urlopen(r, timeout=20) as f: return f.read()

    def decode(self, s, what, seeks=(1.0, 2.5, 0.0)):
        """Opens, reads to the end, and seeks. If the component leaves the sound to the player, the test does what that would do"""
        o = s.ask("open", what)
        if not o["ok"]: return o
        out = {k: o[k] for k in ("subsongs", "can_seek", "length", "gain", "tech", "tags")}
        out["headers"] = o["headers"]
        if o["elsewhere"]:
            out["by"], out["address"] = "player: " + o["elsewhere"].split("?")[0], o["elsewhere"]
            rate, channels, bits, pcm = media.decode(self.fetch(o["elsewhere"], o["headers"]))
            pcm = media.widen(pcm, bits)
        else:
            out["by"] = "component"
            read = s.ask("read", o["handle"], 0, s.file())
            if not read["ok"]: return {**out, **read}
            rate, channels = map(int, read["formats"][0].split()[:2])
            with open(s.file(), "rb") as f: pcm = f.read()
        out["sound"] = {"rate": rate, "channels": channels, "frames": len(pcm) // 4 // channels, "samples": digest(pcm)}
        half = rate // 2 * channels * 4
        for to in seeks: # half a second from there
            if o["elsewhere"]: part = pcm[round(to * rate) * channels * 4:][:half]
            else:
                moved, read = s.ask("seek", o["handle"], to), s.ask("read", o["handle"], rate // 2, s.file())
                with open(s.file(), "rb") as f: part = f.read()[:half] if moved["ok"] and read["ok"] else b""
            out["sound"][f"from {to}"] = digest(part)
        if not o["elsewhere"]: s.ask("close", o["handle"])
        return out

    def sound(self):
        """Tracks decoded, also from some positions: a hash of the samples; by number, unknown ones"""
        lib = self.server.library
        with self.session("sound") as s:
            self.folder(s)
            songs = [*range(lib.first[14], lib.first[14] + 7), lib.first[0], lib.first[1] + 1, lib.first[4], lib.first[8], lib.first[9] + 3]
            out = {"sound": {str(i): self.decode(s, f"#{self.at(i)}") for i in songs}}
            out["by_id"] = self.decode(s, f"navidrome://track/{lib.song_id(0)}")
            out["unknown_id"] = {k: v for k, v in s.ask("open", "navidrome://track/nothing").items() if k in ("ok", "problem", "elsewhere")}
            out["unknown_name"] = {k: v for k, v in s.ask("open", "navidrome://server/Nobody/Nothing/01. No.flac").items() if k in ("ok", "problem", "elsewhere")}
        return out

    # Settings that change what is asked for, or what is known of a track
    WAYS = {"flac": {"format": "flac"}, "small": {"format": "wav", "bitrate": 128}, "raw": {"format": "raw"}, "headers": {"headers": "X-Mine: made up\n# not this\nX-Other: 2"}, "lyrics": {"lyrics": 1}}

    def sound_set(self, way):
        """The same with a setting: format, bit rate, headers of the user, lyrics as tags"""
        first = self.server.library.first
        with self.session("sound-" + way, **self.WAYS[way]) as s:
            self.folder(s)
            return {str(i): self.decode(s, f"#{self.at(i)}") for i in (first[14], first[14] + 1, first[0], first[0] + 1, first[0] + 2)[:5 if way == "lyrics" else 2]}

    def covers(self):
        """Covers: size and hash; none, unknown, refused once"""
        lib = self.server.library
        with self.session("covers") as s:
            self.folder(s)
            def get(what):
                r = s.ask("cover", what, s.file())
                if not r["ok"]: return r
                with open(s.file(), "rb") as f: return {"size": r["size"], "picture": digest(f.read())}
            out = {str(i): get(f"#{self.at(i)}") for i in (lib.first[0], lib.first[0] + 1, lib.first[1], lib.first[5], lib.first[10], lib.first[15], self.usual(0))}
            out["again"] = get(f"#{self.at(lib.first[0])}")
            out["by_id"] = get(f"navidrome://track/{lib.song_id(0)}")
            out["unknown"] = get("navidrome://track/nothing")
            self.server.trouble("status", 503, "getCoverArt", 1)
            out["refused"] = get(f"#{self.at(self.usual(20))}")
            out["after_that"] = get(f"#{self.at(self.usual(20))}")
        return out

    def commands(self):
        """Commands in the menu of tracks: what the server knows then, what the player was told to do, the playlists"""
        lib = self.server.library
        with self.session("commands") as s:
            self.folder(s)
            ids = {c["name"]: c["id"] for c in s.ask("commands")["commands"]}
            songs = [self.usual(n) for n in (0, 1, 2)]
            numbers = [self.at(i) for i in songs]
            s.ask("listen")
            s.ask("list", 1, "Mine", ",".join(map(str, numbers)))
            s.ask("events")
            state = lambda: {str(i): {k: self.server.song(i).get(k) for k in ("starred", "userRating")} for i in songs}
            out = {"before": state()}
            def run(label, name, which, enough=lambda: False, seconds=2):
                r = s.ask("run", ids[name], ",".join(map(str, which)), 20)
                wait_for(enough, seconds)
                time.sleep(0.5)
                seen = s.ask("events")
                out[label] = {"answer": {k: r.get(k) for k in ("ok", "done", "problem")}, "state": state(), "events": seen["events"], "lists": seen["lists"]}
            is_ = lambda key, value, n: lambda: all(self.server.song(i).get(key) == value for i in songs[:n])
            for stars in (1, 3, 5): run(f"rate {stars}", "★" * stars, numbers[:2], is_("userRating", stars, 2))
            run("no rating", "No rating", numbers[:1], is_("userRating", None, 1))
            run("star", "Star", numbers, lambda: all("starred" in self.server.song(i) for i in songs))
            run("unstar", "Unstar", numbers[:2], is_("starred", None, 2))
            out["folder_afterwards"] = [self.folder(s)["tracks"][n]["tags"] for n in numbers]
            self.server.trouble("status", 503, "setRating")
            run("rate while the server refuses", "★★", numbers[:1], seconds=4)
            self.server.calm()
            run("instant mix", "Instant Mix", numbers[:1], lambda: False, 3)
            run("sonic path", "Sonic Path", [numbers[0], numbers[2]], lambda: False, 3)
            run("sonic path of one", "Sonic Path", numbers[:1])
            run("without its server", "Song Alchemy (AudioMuse-AI)", numbers[:2])
        return out

    def heard(self, began, first=(0, 0)):
        """What the server was told of since then. Times are seconds after that"""
        songs, state = self.server.library.song_of, self.server.state
        with state.lock:
            told = [{"song": songs[x["id"]], "submission": x["submission"], "at": round(x["came"] - began, 1), "played_at": None if x["time"] is None else round(x["time"] / 1000 - began, 1)} for x in state.scrobbles[first[0]:]]
            reports = [{"song": songs[x["id"]], "state": x["state"], "position_seconds": round(x["position"] / 1000, 1), "at": round(x["came"] - began, 1), "ignoreScrobble": x["ignoreScrobble"]} for x in state.reports[first[1]:]]
        return {"scrobbles": told, "reports": reports}

    def told(self): return len(self.server.state.scrobbles), len(self.server.state.reports)

    def playing(self):
        """What the server is told: to the end, paused, skipped, moved ahead, and with that switched off"""
        out = {}
        songs = self.lasting(5, 6, 5)
        with self.session("playing") as s:
            self.folder(s)
            numbers = [self.at(i) for i in songs]
            s.ask("listen")
            s.ask("list", 1, "Mine", ",".join(map(str, numbers)))
            length = lambda n: self.server.library.song(songs[n])["duration"]
            def scene(name, do):
                first, began = self.told(), time.time()
                do()
                time.sleep(1)
                out[name] = {**self.heard(began, first), "events": s.ask("events")["events"], "songs": songs}
            def whole():
                s.ask("play", numbers[0]); time.sleep(length(0))
                s.ask("play", numbers[1]); time.sleep(length(1)) # the next follows by itself
                s.ask("stop")
            scene("two to their end", whole)
            def paused():
                s.ask("play", numbers[2]); time.sleep(1.5)
                s.ask("pause"); time.sleep(3)
                s.ask("resume"); time.sleep(length(2) - 1.5)
                s.ask("stop")
            scene("with a pause", paused)
            def skipped():
                s.ask("play", numbers[3]); time.sleep(1.3)
                s.ask("play", numbers[4]); time.sleep(1.3)
                s.ask("stop")
            scene("skipped", skipped)
            def moved():
                s.ask("play", numbers[3]); time.sleep(1.2)
                s.ask("position", length(3) - 1.5); time.sleep(1.5)
                s.ask("stop")
            scene("moved ahead", moved)
            out["plays"] = {str(i): self.server.song(i).get("playCount") for i in songs}
        with self.session("playing-silent", scrobble=0) as s:
            self.folder(s)
            s.ask("listen")
            first, began = self.told(), time.time()
            s.ask("play", numbers[0]); time.sleep(length(0)); s.ask("stop"); time.sleep(0.5)
            out["switched off"] = self.heard(began, first)
        return out

    def unreachable(self):
        """Played while the server is down: what it is told later, also after a restart"""
        out = {}
        songs = self.lasting(5, 6, 8)[5:]
        name = "unreachable"
        with self.session(name) as s:
            self.folder(s)
            numbers = [self.at(i) for i in songs]
            s.ask("listen")
            s.ask("list", 1, "Mine", ",".join(map(str, numbers)))
            first, began = self.told(), time.time()
            self.server.down()
            s.ask("play", numbers[0]); time.sleep(12) # it tries more than once
            out["cover"] = {k: v for k, v in s.ask("cover", f"#{numbers[1]}", s.file()).items()}
            out["folder"] = {k: v for k, v in s.ask("folder", "navidrome://server/", "brief").items() if k != "first"}
            s.ask("stop")
            self.server.up()
            out["while it was"] = self.heard(began, first)
            s.ask("play", numbers[1]); time.sleep(7); s.ask("stop"); time.sleep(1)
            out["and then"] = self.heard(began, first)
            first, began = self.told(), time.time()
            self.server.down()
            s.ask("play", numbers[2]); time.sleep(8); s.ask("stop"); time.sleep(3)
        self.server.up()
        with Session(self.options, os.path.join(self.base, name, "settings"), self) as s: # what it could not say is still known after a restart
            s.ask("listen") # as the player does; what the component does at its start happens with this
            wait_for(lambda: self.told()[0] > first[0], 10)
            out["after a restart"] = self.heard(began, first)
        return out

    def trouble(self):
        """Errors of the server, wrong password, API key, nothing set, down at start"""
        out = {}
        brief = lambda s: {k: v for k, v in s.ask("folder", "navidrome://server/", "brief", limit=200).items() if k in ("ok", "known", "count", "problem")}
        with self.session("trouble") as s:
            for name, what in {"always 503": ("status", 503), "401": ("status", 401), "error 70": ("error", 70), "no JSON": ("garbage",), "breaks off": ("break", 5000)}.items():
                self.server.trouble(*what, path="search3")
                out[name] = brief(s)
                self.server.calm()
            self.server.trouble("status", 503, "search3", 2)
            out["503 twice"] = brief(s)
        with self.session("trouble-slow") as s:
            self.server.trouble("slow", 3, "search3", 1)
            out["slow"] = brief(s)
        self.server.password = "another"
        with self.session("trouble-password") as s:
            out["wrong password"] = brief(s)
            out["cover with a wrong password"] = {k: v for k, v in s.ask("cover", f"navidrome://track/{self.server.library.song_id(0)}", s.file()).items()}
            self.server.password = PASSWORD
            out["right again"] = brief(s)
        with self.session("trouble-key", user="", password="", key=KEY) as s:
            out["API key"] = brief(s)
        self.server.key = ""
        with self.session("trouble-old-key", user="", password="", key=KEY) as s: out["expired API key"] = brief(s)
        with self.session("trouble-nothing", user="", password="") as s: out["not set up"] = brief(s)
        self.server.down()
        with self.session("trouble-down") as s:
            out["down at start"] = {"commands": len(s.ask("commands").get("commands", [])), **brief(s)}
            self.server.up()
            out["then up"] = brief(s)
        return out

    def offline(self):
        """Copies for later. Its messages may be windows that wait for somebody, so this comes last"""
        lib, out = self.server.library, {}
        song = lib.first[14]
        with self.session("offline") as s:
            self.folder(s)
            ids, n = {c["name"]: c["id"] for c in s.ask("commands")["commands"]}, self.at(song)
            r = s.ask("run", ids["Make Available Offline"], n, 6)
            time.sleep(1)
            out["make"] = {**{k: r.get(k) for k in ("ok", "problem")}, "sound": self.elsewhere(s, n)}
            r = s.ask("run", ids["Remove Offline Copy"], n, 6)
            time.sleep(1)
            out["remove"] = {**{k: r.get(k) for k in ("ok", "problem")}, "sound": self.elsewhere(s, n)}
        return out

    def elsewhere(self, s, n):
        o = s.ask("open", f"#{n}")
        if not o["ok"]: return o
        if o["handle"]:
            s.ask("read", o["handle"], 0, s.file()); s.ask("close", o["handle"])
            with open(s.file(), "rb") as f: return {"by": "component", "samples": digest(f.read())}
        if not o["elsewhere"].startswith("/"): return {"by": "player", "from": "the server"}
        with open(o["elsewhere"], "rb") as f: data = f.read()
        rate, channels, bits, pcm = media.decode(data)
        return {"by": "player", "from": "a file", "samples": digest(media.widen(pcm, bits))}

    # ---- How long, how much ----

    def begin(self, s, n):
        """Seconds until the first sound of track n is there"""
        t = time.time()
        o = s.ask("open", f"#{n}")
        if not o["ok"]: raise Problem(o["problem"])
        if o["elsewhere"]:
            with urllib.request.urlopen(o["elsewhere"], timeout=20) as f: f.read(16384)
        else: s.ask("read", o["handle"], 1024, s.file())
        took = time.time() - t
        if o["handle"]: s.ask("close", o["handle"])
        return took

    def measure(self, songs, server):
        for attempt in range(1, 21):
            self.emulator_failed = False
            try: return self.measured_once(songs, server)
            except Problem:
                if not self.emulator_failed: raise
                self.again[f"measuring {songs}"] = attempt
                shutil.rmtree(self.base); os.makedirs(self.base)
        raise Problem("the emulator ends the worker each time")

    def server_alone(self, server):
        """How long the server itself takes for the whole list, in seconds: listing cannot be faster"""
        t = time.time()
        for at in range(0, server.library.total, 500):
            with urllib.request.urlopen(f"{server.address}/rest/search3.view?u={USER}&p=enc:{PASSWORD.encode().hex()}&v=1.16.1&c=test&f=json&query=&artistCount=0&albumCount=0&songCount=500&songOffset={at}") as f: f.read()
        return round(time.time() - t, 2)

    def measured_once(self, songs, server):
        self.server = server
        alone = self.server_alone(server)
        with self.session(f"measure-{songs}") as s:
            s.ask("commands") # it is loaded
            before, asked = s.memory(), len(server.requests)
            t = time.time()
            found = s.ask("folder", "navidrome://server/", "brief", limit=1800)
            out = {"songs": found.get("count"), "server_alone_seconds": alone, "problem": found.get("problem"), "list_seconds": round(time.time() - t, 2), "first_part_seconds": round(found.get("first", 0), 2), "requests": len(server.requests) - asked,
                   "memory_before_mb": before, "memory_after_mb": s.memory()}
            time.sleep(5)
            out["memory_later_mb"] = s.memory()
            t = time.time()
            s.ask("folder", "navidrome://server/", "brief", limit=1800)
            out["list_again_seconds"] = round(time.time() - t, 2)
            starts = sorted(self.begin(s, n) for n in range(0, found["count"], max(1, found["count"] // 9)))
            out["track_begins_seconds"] = {"median": round(starts[len(starts) // 2], 4), "longest": round(starts[-1], 4), "tracks": len(starts)}
        t = time.time()
        with Session(self.options, os.path.join(self.base, f"measure-{songs}", "settings"), self) as s:
            out["start_seconds"] = round(time.time() - t, 2)
            t = time.time()
            s.ask("folder", "navidrome://server/", "brief", limit=1800)
            out["list_after_restart_seconds"] = round(time.time() - t, 2)
        print(json.dumps({songs: out}), flush=True)
        self.measured[str(songs)] = out

    def all(self):
        self.server = Server(log=self.options.log)
        try:
            for name in ("basics", "library", "sound"): self.part(name, getattr(self, name))
            for way in self.WAYS: self.part("sound-" + way, lambda: self.sound_set(way))
            for name in ("covers", "commands", "playing", "unreachable", "trouble", "offline"): self.part(name, getattr(self, name))
            if not self.options.only: self.measure(self.server.library.total, self.server)
        finally: self.server.close()
        if self.options.many:
            large = Server(songs=self.options.many)
            try: self.measure(self.options.many, large)
            finally: large.close()
        return {"about": {"worker": [os.path.basename(w) for w in self.options.worker], "component": os.path.basename(self.options.component), "made": time.strftime("%Y-%m-%d")}, **self.results, "measured": {**self.measured, **({"parts_begun_again_as_the_emulator_ended_the_worker": self.again} if self.again else {})}}


# ---- Comparing ----

def flat(value, path=""):
    """Every value by its path. Lists without anything named in them are one value"""
    if isinstance(value, dict):
        for k, v in value.items(): yield from flat(v, f"{path}/{k}" if path else k)
    elif isinstance(value, list) and any(isinstance(v, dict) for v in value):
        yield f"{path}/count", len(value)
        for i, v in enumerate(value): yield from flat(v, f"{path}/{i}")
    else: yield path, value


CLOSE = {"at": 1.5, "played_at": 1.5, "position_seconds": 1.5} # seconds that these may be apart: each side has its own clock and its own threads


def same(path, a, b):
    if isinstance(a, bool) or isinstance(b, bool) or not isinstance(a, (int, float)) or not isinstance(b, (int, float)): return a == b
    return abs(a - b) <= CLOSE.get(path.rsplit("/", 1)[-1], 1e-4)


def plain(value):
    """Without what differs by nature: requests that went through the player, which are compared as the server got them, and the order of commands.
    Selection: the version for Windows asks what is selected, for its browser. What is sent after an outage comes from several threads"""
    if isinstance(value, list):
        value = [plain(v) for v in value if not (isinstance(v, dict) and ("web" in v or "gave_up" in v or v.get("command") == "Selection"))]
        return sorted(value, key=lambda c: c["id"]) if value and all(isinstance(v, dict) and {"id", "menu"} <= v.keys() for v in value) else value
    return {k: sorted(plain(v)["reports"], key=lambda r: (r["song"], r["position_seconds"])) if k == "and then" and "reports" in v else plain(v) for k, v in value.items()} if isinstance(value, dict) else value


def compare(a, b, allowed=ALLOWED):
    """(differences that are not allowed, those that are: reason -> paths)"""
    a, b, bad, fine = dict(flat(plain(a))), dict(flat(plain(b))), [], {}
    for path in [*a, *(p for p in b if p not in a)]:
        x, y = a.get(path, NOTHING), b.get(path, NOTHING)
        if x is not NOTHING and y is not NOTHING and same(path, x, y): continue
        reason = next((why for pattern, why, *when in allowed if re.fullmatch(pattern, path) and all(w(x, y) for w in when)), None)
        if reason: fine.setdefault(reason, []).append(path)
        else: bad.append((path, *("nothing" if v is NOTHING else json.dumps(v, ensure_ascii=False) for v in (x, y))))
    return bad, fine


def report(a, b):
    bad, fine = compare(a, b)
    part = None
    for path, x, y in bad:
        if path.split("/")[0] != part: part = path.split("/")[0]; print(f"\n{part}: {sum(p.split('/')[0] == part for p, _, _ in bad)} differences")
        print(f"  {path[len(part) + 1:]}\n    first:  {x[:300]}\n    second: {y[:300]}")
    if fine: print("\nallowed:")
    for why, paths in fine.items(): print(f"  {len(paths)}: {why}")
    print(f"\n{len(bad)} differences that are not allowed" if bad else "\nno other differences")
    return bool(bad)


def summary(r):
    """The gist of one file, in lines"""
    failed = [k for k, v in r.items() if isinstance(v, dict) and "FAILED" in v]
    out = [f"{' '.join(r['about']['worker'])} with {r['about']['component']}, {r['about']['made']}: " + ("FAILED: " + ", ".join(failed) if failed else "all parts ran")]
    for name, part in r.items():
        if name in ("about", "measured"): continue
        about = (getattr(Run, name, None) or Run.sound_set).__doc__
        out.append(f"{name}: {about.splitlines()[0] if about else ''} ({sum(1 for _ in flat({k: v for k, v in part.items() if k != 'requests'}))} values, {sum(part.get('requests', {}).get('asked', {}).values())} requests)")
    return out + [f"{n + ' songs' if n.isdigit() else n}: {json.dumps(m)}" for n, m in r["measured"].items()]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    r = sub.add_parser("run")
    r.add_argument("--driver", required=True)
    r.add_argument("--component", required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--only", action="append", help="a part, such as playing; may be given more than once")
    r.add_argument("--many", type=int, default=0, help="songs of a large library to measure with")
    r.add_argument("--log", help="a file for all requests")
    r.add_argument("--keep", action="store_true", help="the folder with settings and the messages of the worker")
    r.add_argument("worker", nargs="+")
    c = sub.add_parser("compare")
    c.add_argument("first")
    c.add_argument("second")
    sub.add_parser("show").add_argument("file")
    o = p.parse_args()
    load = lambda name: json.load(open(name, encoding="utf-8"))
    if o.what == "compare": return report(load(o.first), load(o.second))
    if o.what == "show": return print("\n".join(summary(load(o.file))))
    run = Run(o)
    try: out = run.all()
    finally:
        if o.keep: print("kept:", run.base)
        else: shutil.rmtree(run.base, ignore_errors=True)
    out["about"]["summary"] = summary(out)
    with open(o.out, "w", encoding="utf-8") as f: json.dump(out, f, ensure_ascii=False, indent=1)
    print("\n".join(out["about"]["summary"]))
    return any("FAILED" in v for v in out.values() if isinstance(v, dict))


if __name__ == "__main__":
    sys.exit(main())
