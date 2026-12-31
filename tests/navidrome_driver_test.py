#!/usr/bin/env python3
"""Tests what tests/navidrome_test.py rests on, without a component: the driver, with a stand-in that gets things from the web through it and with
the fake worker of the other tests; and how results are compared. Usage: navidrome_driver_test.py DRIVER FAKE_WORKER"""
import argparse, copy, os, socket, sys, tempfile, threading, time, unittest

import navidrome_media as media
import navidrome_test as test
from navidrome_server import PASSWORD, USER, Server

DRIVER, FAKE = (os.path.abspath(p) for p in sys.argv[1:3])
HERE = os.path.dirname(os.path.abspath(__file__))


class Raw:
    """A server that says what it is given, to whatever is asked, and keeps what it was asked"""
    def __init__(self, *answers, hold=0):
        self.asked, self.answers, self.hold = [], list(answers), hold
        self.socket = socket.create_server(("127.0.0.1", 0))
        self.address = "http://127.0.0.1:%d" % self.socket.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        for a in self.answers:
            try: c, _ = self.socket.accept()
            except OSError: return
            with c:
                got = b""
                while b"\r\n\r\n" not in got or (b"Content-Length: 3" in got and not got.endswith(b"a=1")): got += c.recv(65536)
                self.asked.append(got.decode())
                time.sleep(self.hold)
                try: c.sendall(a)
                except OSError: pass

    def close(self): self.socket.close()


class Base(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.settings = os.path.join(folder.name, "one", "settings")
        os.makedirs(self.settings)

    def session(self, component, *worker):
        s = test.Session(argparse.Namespace(component=component, driver=DRIVER, worker=list(worker)), self.settings)
        self.addCleanup(s.__exit__)
        return s


class Web(Base):
    def setUp(self):
        super().setUp()
        self.s = self.session("stand-in", sys.executable, os.path.join(HERE, "navidrome_stand_in.py"))

    def get(self, how, url):
        r = self.s.ask("cover", f"{how} {url}", self.s.file())
        self.assertTrue(r["ok"], r)
        with open(self.s.file(), "rb") as f: status, headers, problem, body = f.read().split(b"\0", 3)
        return status.decode(), headers.decode(), problem.decode(), body

    def raw(self, *answers, **more):
        r = Raw(*answers, **more)
        self.addCleanup(r.close)
        return r

    def test_ways_of_a_body(self):
        body = bytes(range(256)) * 3000
        r = self.raw(b"HTTP/1.1 200 OK\r\nContent-Length: %d\r\nX-A: b\r\n\r\n" % len(body) + body, b"HTTP/1.0 200 OK\r\n\r\n" + body, b"HTTP/1.1 404 Not Found\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n1;x=y\r\n!\r\n0\r\n\r\n",
                     b"HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n")
        self.assertEqual(self.get("get", r.address + "/a?b=c&d=%20"), ("200 OK", f"Content-Length: {len(body)}\r\nX-A: b\r\n", "", body))
        self.assertEqual(self.get("parts", r.address), ("200 OK", "", "", body))
        self.assertEqual(self.get("get", r.address), ("404 Not Found", "Transfer-Encoding: chunked\r\n", "", b"hello!"))
        self.assertEqual(self.get("parts", r.address)[2:], ("", b""))
        self.assertTrue(r.asked[0].startswith("GET /a?b=c&d=%20 HTTP/1.1\r\n"))
        self.assertIn("X-Mine: yes\r\n", r.asked[0])
        self.assertNotIn("elsewhere", r.asked[0])
        self.assertNotIn("gzip", r.asked[0])
        self.assertTrue(r.asked[1].startswith("GET / "))

    def test_post(self):
        r = self.raw(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
        self.assertEqual(self.get("post", r.address + "/x")[3], b"ok")
        self.assertTrue(r.asked[0].startswith("POST /x "))
        self.assertIn("Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 3\r\n\r\na=1", r.asked[0])

    def test_trouble(self):
        r = self.raw(b"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort", b"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort", b"HTTP/1.1 302 Found\r\nLocation: /there\r\n\r\n", b"HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\n!", b"SSH-2.0-no\r\n\r\n")
        self.assertEqual(self.get("get", r.address)[2:], ("Connection closed", b""))
        status, _, problem, body = self.get("parts", r.address)
        self.assertEqual((status, problem, body), ("200 OK", "Connection closed", b"short"))
        self.assertEqual(self.get("get", r.address)[3], b"!")
        self.assertTrue(r.asked[-1].startswith("GET /there "))
        self.assertIn("no web server", self.get("get", r.address)[2])
        r.close()
        self.assertEqual(self.get("get", r.address)[2], "Connection refused")

    def test_only_this_machine(self):
        for url in ("http://192.0.2.1/", "http://example.com/x", "http://127.0.0.1.example.com/", "https://127.0.0.1/", "file:///etc/hostname"): self.assertIn("the test only", self.get("get", url)[2], url)
        r = self.raw(b"HTTP/1.1 302 Found\r\nLocation: http://192.0.2.1/\r\n\r\n")
        self.assertIn("only asks this machine", self.get("get", r.address)[2])

    def test_giving_up(self):
        body = b"x" * 3_000_000
        r = self.raw(b"HTTP/1.1 200 OK\r\nContent-Length: 3000000\r\n\r\n" + body, b"HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\n!")
        slow = self.raw(b"", hold=0.3) # which may not even be asked
        got = self.get("leave", r.address)[3]
        self.assertTrue(0 < len(got) < len(body))
        t = time.time()
        self.assertEqual(self.get("drop", slow.address)[2], "dropped")
        self.assertLess(time.time() - t, 0.25)
        time.sleep(0.5)
        self.assertEqual(self.get("get", r.address)[3], b"!") # it goes on
        self.assertEqual(sum("gave_up" in e for e in self.s.ask("events")["events"]), 2)

    def test_music_server(self):
        music = Server()
        self.addCleanup(music.close)
        login = f"u={USER}&p=enc:{PASSWORD.encode().hex()}&v=1.16.1&c=test&f=json"
        self.assertIn(b'"status":"ok"', self.get("get", f"{music.address}/rest/ping.view?{login}")[3].replace(b" ", b""))
        url = f"{music.address}/rest/stream.view?{login}&id={music.library.song_id(0)}"
        whole, parts = self.get("get", url)[3], self.get("parts", url)[3]
        self.assertEqual(whole, parts)
        rate, channels, bits, pcm = media.decode(whole)
        self.assertEqual(pcm, b"".join(music.library.tone(0).pcm()))


class Linux(Base):
    """With a worker that is a Linux program, as luvar-host is"""

    def setUp(self):
        super().setUp()
        self.s = self.session("foo_fake.dll", FAKE)

    def test_what_there_is(self):
        self.assertGreater(self.s.pid, 1)
        self.assertGreater(self.s.memory(), 0)
        for what in ("versions", "inputs", "dsps", "settings", "viewers", "visuals", "commands"): self.assertTrue(self.s.ask(what)["ok"], what)
        self.assertEqual(self.s.ask("viewers")["folder"], "fake://")
        self.assertFalse(self.s.ask("nonsense")["ok"])

    def test_folder_and_sound(self):
        found = self.s.ask("folder", "fake://shelf", "all")
        self.assertTrue(found["known"])
        self.assertEqual(len(found["tracks"]), found["count"])
        self.assertFalse(self.s.ask("folder", "other://shelf", "all")["known"])
        o = self.s.ask("open", "fake://song?1")
        self.assertTrue(o["ok"], o)
        self.assertGreater(o["handle"], 0)
        r = self.s.ask("read", o["handle"], 100, self.s.file())
        self.assertGreaterEqual(r["frames"], 100)
        self.assertEqual(os.path.getsize(self.s.file()), r["frames"] * int(r["formats"][0].split()[1]) * 4)
        self.assertTrue(self.s.ask("close", o["handle"])["ok"])

    def test_player(self):
        self.s.ask("folder", "fake://shelf", "brief")
        for what in (("listen",), ("list", 1, "Mine", "0,1,2"), ("play", 1), ("pause",), ("resume",), ("position", 3), ("stop",)): self.assertTrue(self.s.ask(*what)["ok"], what)
        lists = self.s.ask("events")["lists"]
        self.assertEqual([(l["name"], l["active"], len(l["tracks"])) for l in lists if l["name"] == "Mine"], [("Mine", True, 3)])
        self.assertFalse(self.s.ask("play", 99999999)["ok"])

    def test_gone(self):
        os.kill(self.s.pid, 9)
        with self.assertRaises(test.Problem): self.s.ask("versions"); time.sleep(0.2); self.s.ask("versions")


class Comparing(unittest.TestCase):
    A = {"about": {"worker": ["wine"]}, "library": {"count": 2, "tracks": {"x": {"length": 3.0, "tags": [["title", "A"]]}}}, "playing": {"whole": {"scrobbles": [{"song": 1, "at": 3.4}]}}, "trouble": {"down": {"problem": "Network (winhttp err=12029)"}}, "measured": {"300": {"memory_after_mb": 80}}}

    def differ(self, change):
        b = copy.deepcopy(self.A)
        change(b)
        return test.compare(self.A, b)

    def test_same(self): self.assertEqual(test.compare(self.A, copy.deepcopy(self.A)), ([], {}))

    def test_found(self):
        self.assertEqual(self.differ(lambda b: b["library"]["tracks"]["x"]["tags"][0].__setitem__(1, "B"))[0], [("library/tracks/x/tags", '[["title", "A"]]', '[["title", "B"]]')])
        self.assertEqual(self.differ(lambda b: b["library"].pop("count"))[0], [("library/count", "2", "nothing")])
        self.assertEqual(self.differ(lambda b: b["library"].update(more=1))[0], [("library/more", "nothing", "1")])
        self.assertEqual(self.differ(lambda b: b["playing"]["whole"]["scrobbles"][0].update(at=9))[0], [("playing/whole/scrobbles/0/at", "3.4", "9")])
        self.assertEqual(self.differ(lambda b: b["playing"]["whole"]["scrobbles"].append({"song": 1, "at": 3.4}))[0][0][0], "playing/whole/scrobbles/count")
        self.assertEqual(len(self.differ(lambda b: b["trouble"]["down"].update(problem="Wrong password"))[0]), 1)

    def test_versions_and_decoding(self):
        a = {"basics": {"versions": {"versions": [["N", "1.55.0", ""]]}}, "sound": {"1": {"by": "player: x", "address": "x", "sound": {"samples": "aa"}}, "requests": {"asked": {}}}}
        b = {"basics": {"versions": {"versions": [["N", "1.56.0", ""]]}}, "sound": {"1": {"by": "component", "sound": {"samples": "aa"}}, "requests": {"asked": {"GET /rest/stream.view {} token ok 200": 1}}}}
        self.assertEqual(test.compare(a, b)[0], [])
        b["sound"]["1"]["sound"]["samples"] = "ab"
        self.assertEqual([p for p, _, _ in test.compare(a, b)[0]], ["sound/1/sound/samples"])

    def test_allowed(self):
        def change(b):
            b["about"]["worker"] = ["luvar-host"]
            b["measured"]["300"]["memory_after_mb"] = 20
            b["playing"]["whole"]["scrobbles"][0]["at"] = 3.9
            b["trouble"]["down"]["problem"] = "Connection refused"
        bad, fine = self.differ(change)
        self.assertEqual(bad, [])
        self.assertEqual(sorted(p for paths in fine.values() for p in paths), ["about/worker", "measured/300/memory_after_mb", "trouble/down/problem"])


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1])
