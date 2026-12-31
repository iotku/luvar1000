#!/usr/bin/env python3
"""Tests of the made-up server itself: tests/navidrome_server_test.py"""
import hashlib, http.client, json, socket, struct, tempfile, time, unittest, urllib.parse, urllib.request, xml.etree.ElementTree as ET, zlib

import navidrome_media as media
from navidrome_library import AWKWARD, Library
from navidrome_server import KEY, PASSWORD, USER, Server

TOKEN = {"u": USER, "s": "salt", "t": hashlib.md5((PASSWORD + "salt").encode()).hexdigest(), "v": "1.16.1", "c": "test"}


class Case(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.log = tempfile.NamedTemporaryFile()
        cls.server = Server(log=cls.log.name)
        cls.lib = cls.server.library

    @classmethod
    def tearDownClass(cls): cls.server.close()
    def setUp(self): self.server.calm()

    def get(self, name, /, login=TOKEN, headers={}, form="json", **q):
        url = f"{self.server.address}/rest/{name}.view?" + urllib.parse.urlencode({**login, **({"f": form} if form else {}), **q}, doseq=True)
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=5) as r: return r.status, r.headers, r.read()
        except urllib.error.HTTPError as e: return e.code, e.headers, e.read()

    def ask(self, name, /, **q): return json.loads(self.get(name, **q)[2])["subsonic-response"]
    def code(self, name, /, **q): return self.ask(name, **q).get("error", {}).get("code")

    def test_login(self):
        self.assertEqual(self.ask("ping")["status"], "ok")
        for login, code in [({"u": USER, "p": PASSWORD}, None), ({"u": USER, "p": "enc:" + PASSWORD.encode().hex()}, None), ({"apiKey": KEY}, None), ({**TOKEN, "s": "other"}, 40), ({"u": USER, "p": "no"}, 40),
                            ({"u": "x", "p": PASSWORD}, 40), ({}, 10), ({"u": USER}, 10), ({"apiKey": "no"}, 44), ({"apiKey": KEY, "u": USER}, 43)]:
            self.assertEqual(self.code("getArtists", login=login), code, login)
        self.server.key = ""
        self.assertEqual(self.code("ping", login={"apiKey": KEY}), 44)
        self.server.key = KEY
        self.assertEqual(self.code("getOpenSubsonicExtensions", login={}), None)

    def test_library_is_the_same_each_time(self):
        other = Library()
        self.assertEqual([other.song(i) for i in range(300)], [self.lib.song(i) for i in range(300)])
        self.assertEqual(hashlib.md5(json.dumps([other.song(i) for i in range(300)]).encode()).hexdigest(), hashlib.md5(json.dumps([self.lib.song(i) for i in range(300)]).encode()).hexdigest())
        self.assertNotEqual(Library(2).song(200), self.lib.song(200))
        self.assertEqual((len(self.lib.albums), len({s["id"] for s in map(self.lib.song, range(300))})), (40, 300))

    def test_answers_agree(self):
        paged = [s for at in range(0, 400, 100) for s in self.ask("search3", query="", artistCount=0, albumCount=0, songCount=100, songOffset=at)["searchResult3"]["song"]]
        self.assertEqual(len(paged), 300)
        self.assertEqual(self.ask("getScanStatus")["scanStatus"]["count"], 300)
        artists = [a for i in self.ask("getArtists")["artists"]["index"] for a in i["artist"]]
        albums = [b for a in artists for b in self.ask("getArtist", id=a["id"])["artist"].get("album", [])]
        self.assertEqual(len(albums), 39) # one has no artist
        listed = self.ask("getAlbumList2", type="newest", size=500)["albumList2"]["album"]
        self.assertEqual(len(listed), 40)
        by_id = {s["id"]: s for s in paged}
        songs = [s for a in listed for s in self.ask("getAlbum", id=a["id"])["album"]["song"]]
        self.assertEqual({s["id"]: s for s in songs}, by_id)
        for s in paged[:20]: self.assertEqual(self.ask("getSong", id=s["id"])["song"], s)
        self.assertEqual({r[3] for r in AWKWARD if not r[2]}, {"empty"})
        self.assertEqual(self.code("getSong", id="nothing"), 70)
        self.assertEqual(self.code("getSong"), 10)
        self.assertEqual(self.ask("search3", query="straße")["searchResult3"]["song"][0]["title"], "Straße")
        self.assertEqual(sum(g["songCount"] for g in self.ask("getGenres")["genres"]["genre"]), sum(len(s["genres"]) for s in paged))

    def test_formats(self):
        for name, q in [("ping", {}), ("getAlbum", {"id": self.lib.album_id(9)}), ("getAlbum", {"id": self.lib.album_id(4)}), ("getLyricsBySongId", {"id": self.lib.song_id(1)}), ("getGenres", {}), ("getSong", {"id": "no"})]:
            told = self.ask(name, **q)
            _, headers, body = self.get(name, form=None, **q)
            self.assertEqual(headers["Content-Type"], "application/xml")
            root = ET.fromstring(body.decode())
            def check(element, value):
                for k, v in value.items():
                    inside = [e for e in element if e.tag.split("}")[1] == k]
                    if isinstance(v, dict): check(inside[0], v)
                    elif isinstance(v, list):
                        self.assertEqual(len(inside), len(v))
                        for e, one in zip(inside, v): check(e, one) if isinstance(one, dict) else self.assertEqual(e.text, str(one))
                    elif k == "value": self.assertEqual(element.text or "", v)
                    else: self.assertEqual(element.get(k), str(v).lower() if isinstance(v, bool) else str(v))
            check(root, told)

    def test_changes(self):
        id, other = self.lib.song_id(100), self.lib.song_id(101)
        count = self.ask("getSong", id=id)["song"].get("playCount", 0)
        self.ask("star", id=id); self.ask("setRating", id=id, rating=4); self.ask("scrobble", id=[id, other], time=[1700000000000, 1700000001000], submission="true")
        song = self.ask("getSong", id=id)["song"]
        self.assertEqual((bool(song["starred"]), song["userRating"], song["playCount"], song["played"]), (True, 4, count + 1, "2023-11-14T22:13:20Z"))
        self.assertIn(id, [s["id"] for s in self.ask("getStarred2")["starred2"]["song"]])
        self.ask("unstar", id=id); self.ask("setRating", id=id, rating=0); self.ask("scrobble", id=id, submission="false")
        song = self.ask("getSong", id=id)["song"]
        self.assertTrue("starred" not in song and "userRating" not in song and song["playCount"] == count + 1)
        self.assertEqual(self.code("setRating", id=id, rating=9), 0)
        self.assertEqual(self.code("star", id="no"), 70)

    def test_playlists_and_the_rest(self):
        made = self.ask("createPlaylist", name="Neu & schön", songId=[self.lib.song_id(i) for i in (1, 2, 3)])["playlist"]
        self.ask("updatePlaylist", playlistId=made["id"], songIndexToRemove=[0, 2], songIdToAdd=self.lib.song_id(9), name="Anders")
        now = self.ask("getPlaylist", id=made["id"])["playlist"]
        self.assertEqual((now["name"], [s["id"] for s in now["entry"]]), ("Anders", [self.lib.song_id(2), self.lib.song_id(9)]))
        self.ask("deletePlaylist", id=made["id"])
        self.assertEqual(self.code("getPlaylist", id=made["id"]), 70)
        self.ask("savePlayQueue", id=[self.lib.song_id(4)], current=self.lib.song_id(4), position=1234)
        self.assertEqual(self.ask("getPlayQueue")["playQueue"]["position"], 1234)
        self.ask("createBookmark", id=self.lib.song_id(4), position=99)
        self.assertEqual(len(self.ask("getBookmarks")["bookmarks"]["bookmark"]), 2)
        self.ask("deleteBookmark", id=self.lib.song_id(4))
        self.ask("createInternetRadioStation", name="Neu", streamUrl="http://127.0.0.1:9/x")
        self.assertEqual(len(self.ask("getInternetRadioStations")["internetRadioStations"]["internetRadioStation"]), 3)
        self.assertEqual(len(self.ask("getPodcasts", id="pod-1")["podcasts"]["channel"][0]["episode"]), 3)
        self.assertTrue(self.ask("startScan")["scanStatus"]["scanning"])
        self.assertTrue(self.ask("getScanStatus")["scanStatus"]["scanning"])
        self.assertFalse(self.ask("getScanStatus")["scanStatus"]["scanning"])
        words = self.ask("getLyricsBySongId", id=self.lib.song_id(2), enhanced="true")["lyricsList"]["structuredLyrics"]
        self.assertEqual([w["kind"] for w in words], ["main", "translation"])
        self.assertEqual(self.ask("getLyricsBySongId", id=self.lib.song_id(3))["lyricsList"]["structuredLyrics"], [])

    def test_sound(self):
        first = self.lib.first[14] # all formats
        for i in range(first, first + 7):
            song = self.lib.song(i)
            status, headers, whole = self.get("stream", id=song["id"])
            self.assertEqual((status, headers["Accept-Ranges"], headers["Content-Type"]), (200, "bytes", song["contentType"]))
            rate, channels, bits, pcm = media.decode(whole)
            self.assertEqual((rate, channels, bits, len(pcm)), (song["samplingRate"], song["channelCount"], song["bitDepth"], song["duration"] * rate * channels * bits // 8))
            other = "wav" if song["suffix"] == "flac" else "flac"
            _, headers, converted = self.get("stream", id=song["id"], format=other)
            self.assertEqual((headers["Transfer-Encoding"], headers["Content-Length"]), ("chunked", None))
            self.assertEqual(media.decode(converted), (rate, channels, bits, pcm))
            late = media.decode(self.get("stream", id=song["id"], format=other, timeOffset=1)[2])[3]
            self.assertEqual(late, pcm[rate * channels * bits // 8:])
        for given, status, expected in [("bytes=10-19", 206, whole[10:20]), ("bytes=100-", 206, whole[100:]), ("bytes=-7", 206, whole[-7:]), (f"bytes={len(whole)}-", 416, b""), ("bytes=5-2", 416, b""), ("lines=1-2", 200, whole)]:
            answer = self.get("stream", id=song["id"], headers={"Range": given})
            self.assertEqual((answer[0], answer[2]), (status, expected), given)
        self.assertEqual(self.get("stream", id=self.lib.song_id(5), format="mp3")[2], self.get("download", id=self.lib.song_id(5))[2])
        self.assertEqual(media.decode(self.get("stream", id=self.lib.song_id(5), maxBitRate=128)[2])[:3], (22050, 1, 16))
        self.assertEqual(self.code("stream", id="no"), 70)

    def test_covers(self):
        for size, expected in ((0, 200), (64, 64), (5000, 200)):
            _, headers, png = self.get("getCoverArt", id=f"al-{self.lib.album_id(0)}_0", **({"size": size} if size else {}))
            self.assertEqual((headers["Content-Type"], struct.unpack_from(">II", png, 16)), ("image/png", (expected, expected)))
            at, body = 8, b""
            while at < len(png):
                n, kind = struct.unpack_from(">I4s", png, at)
                self.assertEqual(struct.unpack_from(">I", png, at + 8 + n)[0], zlib.crc32(png[at + 4:at + 8 + n]))
                if kind == b"IDAT": body += png[at + 8:at + 8 + n]
                at += 12 + n
            self.assertEqual(len(zlib.decompress(body)), expected * (expected * 3 + 1))
        self.assertEqual(self.get("getCoverArt", id=self.lib.song(0)["coverArt"], size=64)[2], self.get("getCoverArt", id=f"al-{self.lib.album_id(0)}_0", size=64)[2])
        self.assertEqual(self.code("getCoverArt", id=f"al-{self.lib.album_id(10)}_0"), 70)

    def test_trouble(self):
        self.server.trouble("status", 503, "ping", 2)
        self.assertEqual([self.get("ping")[0] for _ in range(3)], [503, 503, 200])
        self.server.trouble("error", 70, "getArtists", 1)
        self.assertEqual(self.code("getArtists"), 70)
        self.server.trouble("slow", 0.3, "ping", 1)
        began = time.time()
        self.get("ping")
        self.assertGreater(time.time() - began, 0.29)
        self.server.trouble("break", 1000, "stream", 1)
        with self.assertRaises(http.client.IncompleteRead) as broken: self.get("stream", id=self.lib.song_id(0))
        self.assertEqual(len(broken.exception.partial), 1000)
        self.server.trouble("garbage", path="ping", times=1)
        with self.assertRaises(ValueError): self.ask("ping")
        kept = http.client.HTTPConnection("127.0.0.1", self.server.port, timeout=5)
        kept.request("GET", "/rest/ping"); kept.getresponse().read()
        self.server.down()
        with self.assertRaises(OSError): socket.create_connection(("127.0.0.1", self.server.port), 1)
        kept.close()
        self.server.up()
        self.assertEqual(self.ask("ping")["status"], "ok")
        self.assertEqual(self.get("nonsense")[0], 404)

    def test_log(self):
        before = len(self.server.requests)
        self.get("getAlbum", id=self.lib.album_id(1), headers={"X-Mine": "1", "Range": "bytes=0-1"})
        self.get("ping", login={"apiKey": "wrong"})
        while len(self.server.requests) < before + 2: time.sleep(0.01) # written once the answer is out
        with open(self.log.name, encoding="utf-8") as f: text = f.read()
        lines = [json.loads(l) for l in text.splitlines()]
        first, last = lines[-2:]
        self.assertEqual((first["path"], first["login"], first["headers"]["Range"], first["headers"]["X-Mine"], first["query"]), ("/rest/getAlbum.view", "token ok", "bytes=0-1", "1", {"v": "1.16.1", "c": "test", "f": "json", "id": self.lib.album_id(1)}))
        self.assertEqual(last["login"], "key wrong")
        for secret in (TOKEN["t"], PASSWORD, KEY, "salt"): self.assertNotIn(secret, text)

    def test_form(self):
        body = urllib.parse.urlencode({**TOKEN, "f": "json", "id": self.lib.song_id(3)}).encode()
        with urllib.request.urlopen(f"{self.server.address}/rest/getSong", body, timeout=5) as r: self.assertEqual(json.loads(r.read())["subsonic-response"]["song"]["id"], self.lib.song_id(3))

    def test_many(self):
        began = time.time()
        lib = Library(songs=200000)
        self.assertEqual((len(lib.albums), len(lib.song_of), lib.song(199999)["albumId"]), (16666, 200000, lib.album_id(16665)))
        self.assertLess(time.time() - began, 15)


if __name__ == "__main__":
    unittest.main()
