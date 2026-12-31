#!/usr/bin/env python3
"""A made-up music server that speaks the Subsonic API as Navidrome does, for tests. Needs only Python.

    tests/navidrome_server.py [--port 4533] [--songs 300] [--seed 1] [--log requests.jsonl]

It listens on 127.0.0.1 only. User "tester", password "sesame-öffne", API key "made-up-key". What it has is in navidrome_library.py.
Each request is written down as a line of JSON: what was asked, whether the login was right, but nothing of the login itself.

Trouble on demand, from Python with Server.trouble() and Server.down(), or by http://127.0.0.1:PORT/control/...:
    trouble?kind=status&value=503&path=stream&times=2   HTTP status; the next two requests whose path has "stream" in it
    trouble?kind=error&value=70                         a Subsonic error
    trouble?kind=slow&value=3                           seconds before the answer
    trouble?kind=break&value=1000                       the connection ends after so many bytes of the body
    trouble?kind=garbage                                no JSON at all
    calm                                                none of these any more
    login?password=...&key=...                          others from now on; an empty key: it has expired
    down?seconds=5                                      nobody listens
    state                                               stars, ratings, plays, playlists and so on
"""
import argparse, collections, hashlib, http.server, json, re, socket, sys, threading, time, urllib.parse
from xml.sax.saxutils import escape, quoteattr

import navidrome_media as media
from navidrome_library import Library

USER, PASSWORD, KEY = "tester", "sesame-öffne", "made-up-key"
EXTENSIONS = {"apiKeyAuthentication": [1], "formPost": [1], "indexBasedQueue": [1], "playbackReport": [1], "songLyrics": [1, 2], "sonicSimilarity": [1], "transcodeOffset": [1]}
SECRET = {"u", "t", "s", "p", "apiKey"} # never written down
SCANNED = "2025-12-01T10:00:00Z"


class Refused(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def xml(name, value):
    """The other format: what is plain becomes an attribute, "value" the text"""
    if isinstance(value, list):
        return "".join(xml(name, v) for v in value)
    if not isinstance(value, dict):
        return f"<{name}>{escape(plain(value))}</{name}>"
    inside = "".join(xml(k, v) for k, v in value.items() if isinstance(v, (dict, list)))
    text = escape(plain(value["value"])) if "value" in value else ""
    attributes = "".join(f" {k}={quoteattr(plain(v))}" for k, v in value.items() if not isinstance(v, (dict, list)) and k != "value")
    return f"<{name}{attributes}>{text}{inside}</{name}>"


def plain(v):
    return ("true" if v else "false") if isinstance(v, bool) else str(v)


class State:
    """What users change"""

    def __init__(self, library):
        self.lock = threading.RLock()
        self.stars, self.ratings, self.plays = {}, {}, {} # by id: when or None; number; (count, when)
        self.scrobbles, self.reports, self.now = [], [], {}
        song = library.song_id
        self.playlists = {}
        for n, (name, songs) in enumerate([("Morgens früh", [0, 5, 6, 5]), ("空", []), ("Everything & more", range(0, library.total, 3))]):
            self.playlists[library._id("playlist", n)] = {"name": name, "songs": [song(i) for i in list(songs)[:400]], "comment": "", "public": n == 2, "created": SCANNED, "changed": SCANNED}
        self.queue = {"songs": [song(1), song(2), song(3)], "current": song(2), "position": 1500, "changedBy": "somebody", "changed": SCANNED}
        self.bookmarks = {song(7): {"position": 2500, "comment": "Hier weiter"}}
        self.radio = {"radio-1": {"name": "Radio Müller", "streamUrl": "http://127.0.0.1:9/stream", "homePageUrl": "http://127.0.0.1:9/"}, "radio-2": {"name": "ラジオ", "streamUrl": "http://127.0.0.1:9/two"}}
        self.podcasts = {"pod-1": {"url": "http://127.0.0.1:9/feed", "title": "Ein Podcast", "description": "Über nichts", "status": "completed"}, "pod-2": {"url": "http://127.0.0.1:9/broken", "status": "error", "errorMessage": "not found"}}
        self.made = 0

    def seen(self):
        with self.lock:
            return json.loads(json.dumps({"stars": self.stars, "ratings": self.ratings, "plays": self.plays, "scrobbles": self.scrobbles, "reports": self.reports,
                                          "playlists": self.playlists, "queue": self.queue, "bookmarks": self.bookmarks, "radio": self.radio, "podcasts": self.podcasts}))


class Server:
    def __init__(self, seed=1, songs=300, port=0, log=None, extensions=None):
        self.library = Library(seed, songs)
        self.state = State(self.library)
        self.extensions = EXTENSIONS if extensions is None else extensions
        self.password, self.key = PASSWORD, KEY
        self.requests, self._log, self._troubles, self._lock = [], open(log, "a", encoding="utf-8") if log else None, [], threading.Lock()
        self._sockets, self._http, self._scans = set(), None, 0
        self._files, self._media_lock = collections.OrderedDict(), threading.Lock()
        self.port = port
        self.up()

    @property
    def address(self): return f"http://127.0.0.1:{self.port}"

    def up(self):
        if self._http: return
        owner = self

        class Http(http.server.ThreadingHTTPServer):
            daemon_threads, allow_reuse_address, request_queue_size = True, True, 64

            def process_request(self, request, client):
                with owner._lock: owner._sockets.add(request)
                super().process_request(request, client)

            def shutdown_request(self, request):
                with owner._lock: owner._sockets.discard(request)
                super().shutdown_request(request)

            def handle_error(self, request, client): # they hang up when they like
                if not isinstance(sys.exc_info()[1], (ConnectionError, ValueError, OSError)): super().handle_error(request, client)

        self._http = Http(("127.0.0.1", self.port), type("Bound", (Handler,), {"owner": self}))
        self.port = self._http.server_address[1]
        threading.Thread(target=self._http.serve_forever, args=(0.05,), daemon=True).start()

    def down(self):
        """Nobody listens any more, and what was connected is not"""
        if not self._http: return
        self._http.shutdown()
        self._http.server_close()
        self._http = None
        with self._lock: gone, self._sockets = self._sockets, set()
        for s in gone:
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass

    def fresh(self):
        """As if nobody had changed anything"""
        self.state = State(self.library)

    def close(self):
        self.down()
        if self._log: self._log.close()

    def trouble(self, kind, value="", path="", times=1 << 30):
        with self._lock: self._troubles.append({"kind": kind, "value": value, "path": path, "left": times})

    def calm(self):
        with self._lock: self._troubles.clear()

    def troubled(self, path):
        with self._lock:
            for t in self._troubles:
                if t["left"] > 0 and t["path"] in path:
                    t["left"] -= 1
                    return t["kind"], t["value"]
        return None, None

    def note(self, line):
        with self._lock:
            self.requests.append(line)
            if self._log:
                self._log.write(json.dumps(line, ensure_ascii=False) + "\n")
                self._log.flush()

    # ---- Files ----

    def file(self, i, kind, start=0):
        with self._media_lock: # the last few are kept, as players ask for one in many parts
            found = self._files.pop((i, kind), None)
            if found is None: found = b"".join(getattr(self.library.tone(i), kind)())
            self._files[i, kind] = found
            while len(self._files) > 8: self._files.popitem(False)
        return found

    # ---- Answers. Each gets the parameters and returns what is in the answer beside the status ----

    def _song_index(self, id):
        i = self.library.song_of.get(id)
        if i is None: raise Refused(70, "data not found")
        return i

    def _album_index(self, id):
        n = self.library.album_of.get(id)
        if n is None: raise Refused(70, "Album not found")
        return n

    def with_state(self, row):
        id, s = row["id"], self.state
        with s.lock:
            if id in s.stars:
                row.pop("starred", None)
                if s.stars[id]: row["starred"] = s.stars[id]
            if id in s.ratings:
                row.pop("userRating", None)
                if s.ratings[id]: row["userRating"] = s.ratings[id]
            if id in s.plays:
                row["playCount"] = row.get("playCount", 0) + s.plays[id][0]
                row["played"] = s.plays[id][1]
        return row

    def song(self, i): return self.with_state(self.library.song(i))
    def album(self, n): return self.with_state(self.library.album(n))
    def songs(self, ids): return [self.song(self.library.song_of[i]) for i in ids]

    def artist(self, name):
        id = self.library.artists[name]
        return self.with_state({"id": id, "name": name, "coverArt": f"ar-{id}_0", "albumCount": len(self.library.artist_albums.get(name, [])), "sortName": name.lower(), "roles": ["artist", "albumartist"]})

    def playlist(self, id, entries=False):
        p = self.state.playlists.get(id)
        if p is None: raise Refused(70, "playlist not found")
        out = {"id": id, "name": p["name"], "comment": p["comment"], "owner": USER, "public": p["public"], "songCount": len(p["songs"]), "created": p["created"], "changed": p["changed"], "coverArt": f"pl-{id}_0",
               "duration": sum(self.library.song(self.library.song_of[s])["duration"] for s in p["songs"])}
        if entries: out["entry"] = self.songs(p["songs"])
        return out

    def do_ping(self, q): return {}
    def do_getLicense(self, q): return {"license": {"valid": True}}
    def do_getOpenSubsonicExtensions(self, q): return {"openSubsonicExtensions": [{"name": n, "versions": v} for n, v in sorted(self.extensions.items())]}
    def do_tokenInfo(self, q): return {"tokenInfo": {"username": USER}}
    def do_getUser(self, q): return {"user": {"username": USER, "scrobblingEnabled": True, "adminRole": True, "streamRole": True, "folder": [1]}}
    def do_getMusicFolders(self, q): return {"musicFolders": {"musicFolder": [{"id": 1, "name": "Music Library"}, {"id": 2, "name": "Leer"}]}}

    def elsewhere(self, q): # in the folder that has nothing
        return "musicFolderId" in q and "1" not in q["musicFolderId"]

    def do_getArtists(self, q):
        index = collections.defaultdict(list)
        if not self.elsewhere(q):
            for name, albums in sorted(self.library.artist_albums.items()):
                if name: index[name[0].upper() if name[0].isascii() and name[0].isalpha() else "#"].append(self.artist(name))
        return {"artists": {"ignoredArticles": "The El La", "index": [{"name": k, "artist": v} for k, v in sorted(index.items())]}}

    def do_getArtist(self, q):
        name = self.library.artist_name.get(q["id"][0])
        if name is None: raise Refused(70, "Artist not found")
        return {"artist": {**self.artist(name), "album": [self.album(n) for n in self.library.artist_albums.get(name, [])]}}

    def do_getAlbum(self, q):
        n = self._album_index(q["id"][0])
        first, count = self.library.first[n], self.library.albums[n][2]
        return {"album": {**self.album(n), "song": [self.song(i) for i in range(first, first + count)]}}

    def do_getSong(self, q): return {"song": self.song(self._song_index(q["id"][0]))}

    def do_getAlbumList2(self, q):
        size, offset, kind = min(int(q.get("size", ["10"])[0]), 500), int(q.get("offset", ["0"])[0]), q["type"][0]
        order = list(range(len(self.library.albums)))
        if kind == "newest": order.reverse()
        elif kind == "starred": order = [n for n in order if "starred" in self.album(n)]
        elif kind == "frequent": order.sort(key=lambda n: -self.album(n)["playCount"])
        elif kind == "random": order.sort(key=lambda n: self.library.number("random", n))
        elif kind == "recent": order = [n for n in order if self.album(n)["playCount"]]
        elif kind == "alphabeticalByName": order.sort(key=lambda n: self.library.albums[n][0].lower())
        elif kind == "alphabeticalByArtist": order.sort(key=lambda n: self.library.albums[n][1].lower())
        elif kind == "byYear":
            low, high = int(q["fromYear"][0]), int(q["toYear"][0])
            years = {n: self.library.song(self.library.first[n]).get("year", 0) for n in order if self.library.albums[n][2]}
            order = sorted((n for n, y in years.items() if min(low, high) <= y <= max(low, high)), key=lambda n: years[n], reverse=low > high)
        elif kind == "byGenre": order = [n for n in order if any(g["name"] == q["genre"][0] for g in self.library.album(n)["genres"])]
        else: raise Refused(0, "type " + kind + " not implemented")
        return {"albumList2": {"album": [] if self.elsewhere(q) else [self.album(n) for n in order[offset:offset + size]]}}

    def do_search3(self, q):
        text = q.get("query", [""])[0].strip('"').lower()
        part = lambda what: (int(q.get(what + "Offset", ["0"])[0]), int(q.get(what + "Count", ["20"])[0]))
        def some(what, total, hit, row):
            offset, count = part(what)
            if not count or self.elsewhere(q): return []
            if not text: return [row(i) for i in range(offset, min(total, offset + count))]
            out = []
            for i in range(total):
                if not hit(i): continue
                if offset: offset -= 1; continue
                out.append(row(i))
                if len(out) == count: break
            return out
        names, albums = [n for n in self.library.artist_albums if n], self.library.albums
        song_hit = lambda i: any(text in s[k].lower() for s in (self.library.song(i),) for k in ("title", "artist", "album"))
        return {"searchResult3": {"artist": some("artist", len(names), lambda i: text in names[i].lower(), lambda i: self.artist(names[i])),
                                  "album": some("album", len(albums), lambda n: text in (albums[n][0] + " " + albums[n][1]).lower(), self.album), "song": some("song", self.library.total, song_hit, self.song)}}

    def do_getStarred2(self, q):
        if self.elsewhere(q): return {"starred2": {}}
        rows = lambda all: [r for r in all if "starred" in r]
        return {"starred2": {"artist": rows(self.artist(n) for n in self.library.artist_albums if n), "album": rows(self.album(n) for n in range(len(self.library.albums))), "song": rows(self.song(i) for i in range(self.library.total))}}

    def do_getGenres(self, q):
        songs, albums = collections.Counter(), collections.defaultdict(set)
        for i in range(self.library.total):
            s = self.library.song(i)
            for g in s["genres"]: songs[g["name"]] += 1; albums[g["name"]].add(s["albumId"])
        return {"genres": {"genre": [{"value": g, "songCount": n, "albumCount": len(albums[g])} for g, n in sorted(songs.items())]}}

    def do_getSongsByGenre(self, q):
        genre, count, offset = q["genre"][0], int(q.get("count", ["10"])[0]), int(q.get("offset", ["0"])[0])
        found = [i for i in range(self.library.total) if any(g["name"] == genre for g in self.library.song(i)["genres"])]
        return {"songsByGenre": {"song": [] if self.elsewhere(q) else [self.song(i) for i in found[offset:offset + count]]}}

    def do_getRandomSongs(self, q): # not random at all
        size = min(int(q.get("size", ["10"])[0]), 500, self.library.total)
        return {"randomSongs": {"song": [] if self.elsewhere(q) else [self.song(i * 7919 % self.library.total) for i in range(size)]}}

    def _near(self, i, count): return [(i + 11 * k) % self.library.total for k in range(1, min(count, 12) + 1)]

    def do_getSimilarSongs2(self, q):
        id, count = q["id"][0], int(q.get("count", ["50"])[0])
        i = self.library.song_of.get(id, 0)
        return {"similarSongs2": {"song": [self.song(k) for k in self._near(i, count)]}}

    def do_getSonicSimilarTracks(self, q):
        near = self._near(self._song_index(q["id"][0]), int(q.get("count", ["10"])[0]))
        return {"sonicMatch": [{"entry": self.song(k), "similarity": round(0.99 - n / 100, 2)} for n, k in enumerate(near)]}

    def do_findSonicPath(self, q):
        a, b, count = self._song_index(q["startSongId"][0]), self._song_index(q["endSongId"][0]), min(int(q.get("count", ["25"])[0]), 10)
        way = [a] + [(a + (b - a) * k // (count - 1)) for k in range(1, count - 1)] + [b]
        return {"sonicMatch": [{"entry": self.song(k), "similarity": 0.9} for k in dict.fromkeys(way)]}

    def do_getTopSongs(self, q):
        albums = self.library.artist_albums.get(q["artist"][0], [])
        return {"topSongs": {"song": [self.song(i) for n in albums for i in range(self.library.first[n], self.library.first[n] + self.library.albums[n][2])][:int(q.get("count", ["50"])[0])]}}

    def do_getArtistInfo2(self, q):
        name = self.library.artist_name.get(q["id"][0])
        if name is None: raise Refused(70, "Artist not found")
        return {"artistInfo2": {"biography": f"{name} is <b>made up</b> &amp; so is this. <a href=\"http://127.0.0.1:9/\">More</a>", "musicBrainzId": "", "lastFmUrl": "http://127.0.0.1:9/artist", "smallImageUrl": self.address + "/share/img",
                                "similarArtist": [self.artist(n) for n in list(self.library.artist_albums)[1:4]]}}

    def do_getAlbumInfo2(self, q):
        n = self._album_index(q["id"][0])
        return {"albumInfo": {"notes": f"About <i>{self.library.albums[n][0]}</i>", "lastFmUrl": "http://127.0.0.1:9/album"}}

    def do_getLyricsBySongId(self, q):
        sets = self.library.lyrics(self._song_index(q["id"][0]))
        if q.get("enhanced", ["false"])[0] != "true":
            sets = [{k: v for k, v in s.items() if k not in ("kind", "cueLine", "offset")} for s in sets if s.get("kind", "main") == "main"]
        return {"lyricsList": {"structuredLyrics": sets}}

    def do_getLyrics(self, q):
        artist, title = q.get("artist", [""])[0], q.get("title", [""])[0]
        for i in range(self.library.total):
            s = self.library.song(i)
            if s["artist"] != artist or s["title"] != title: continue
            for one in self.library.lyrics(i)[:1]:
                stamp = lambda l: "[%02d:%02d.%02d]" % (l["start"] // 60000, l["start"] // 1000 % 60, l["start"] % 1000 // 10) if "start" in l else ""
                return {"lyrics": {"artist": artist, "title": title, "value": "\n".join(stamp(l) + l["value"] for l in one["line"])}}
        return {"lyrics": {}}

    def _starred(self, q, when):
        ids = q.get("id", []) + q.get("albumId", []) + q.get("artistId", [])
        if not ids: raise Refused(10, "Required id parameter is missing")
        known = lambda id: id in self.library.song_of or id in self.library.album_of or id in self.library.artist_name
        if not all(known(i) for i in ids): raise Refused(70, "data not found")
        for i in ids: self.state.stars[i] = when
        return {}

    def do_star(self, q): return self._starred(q, "2025-12-24T18:00:00Z")
    def do_unstar(self, q): return self._starred(q, None)

    def do_setRating(self, q):
        rating = int(q["rating"][0])
        if not 0 <= rating <= 5: raise Refused(0, "rating out of range")
        id = q["id"][0]
        if id not in self.library.song_of and id not in self.library.album_of: raise Refused(70, "data not found")
        self.state.ratings[id] = rating
        return {}

    def do_scrobble(self, q):
        ids, times = q["id"], q.get("time", [])
        if times and len(times) != len(ids): raise Refused(0, "wrong number of timestamps")
        submission = q.get("submission", ["true"])[0] != "false"
        for k, id in enumerate(ids):
            self._song_index(id)
            at = int(times[k]) if times else None
            self.state.scrobbles.append({"id": id, "submission": submission, "time": at, "came": time.time()})
            if submission:
                when = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(at / 1000 if at else time.time()))
                self.state.plays[id] = (self.state.plays.get(id, (0,))[0] + 1, when)
        return {}

    def do_reportPlayback(self, q):
        self._song_index(q["mediaId"][0])
        self.state.reports.append({"id": q["mediaId"][0], "state": q["state"][0], "position": int(q["positionMs"][0]), "ignoreScrobble": q.get("ignoreScrobble", ["false"])[0] == "true", "came": time.time()})
        return {}

    def do_getNowPlaying(self, q):
        last = self.state.reports[-1:] or [s for s in self.state.scrobbles if not s["submission"]][-1:]
        return {"nowPlaying": {"entry": [{**self.song(self.library.song_of[r["id"]]), "username": USER, "minutesAgo": 0, "playerId": 1, "playerName": "test"} for r in last]}}

    def do_getPlaylists(self, q): return {"playlists": {"playlist": [self.playlist(i) for i in self.state.playlists]}}
    def do_getPlaylist(self, q): return {"playlist": self.playlist(q["id"][0], True)}

    def do_createPlaylist(self, q):
        songs = q.get("songId", [])
        for s in songs: self._song_index(s)
        if "playlistId" in q:
            self.playlist(q["playlistId"][0])
            id = q["playlistId"][0]
        else:
            if not q.get("name", [""])[0]: raise Refused(10, "Required parameter name or playlistId is missing")
            self.state.made += 1
            id = self.library._id("new-playlist", self.state.made)
            self.state.playlists[id] = {"name": q["name"][0], "comment": "", "public": False, "created": SCANNED, "changed": SCANNED}
        self.state.playlists[id]["songs"] = list(songs)
        return {"playlist": self.playlist(id, True)}

    def do_updatePlaylist(self, q):
        id = q["playlistId"][0]
        self.playlist(id)
        p = self.state.playlists[id]
        for s in q.get("songIdToAdd", []): self._song_index(s)
        gone = {int(i) for i in q.get("songIndexToRemove", [])}
        p["songs"] = [s for i, s in enumerate(p["songs"]) if i not in gone] + q.get("songIdToAdd", [])
        for k in ("name", "comment"):
            if k in q: p[k] = q[k][0]
        if "public" in q: p["public"] = q["public"][0] == "true"
        return {}

    def do_deletePlaylist(self, q):
        self.playlist(q["id"][0])
        del self.state.playlists[q["id"][0]]
        return {}

    def do_getPlayQueue(self, q):
        u = self.state.queue
        return {"playQueue": {"entry": self.songs(u["songs"]), "current": u["current"], "position": u["position"], "username": USER, "changed": u["changed"], "changedBy": u["changedBy"]}} if u["songs"] else {}

    def do_savePlayQueue(self, q):
        ids = q.get("id", [])
        for i in ids: self._song_index(i)
        self.state.queue = {"songs": ids, "current": q.get("current", [""])[0], "position": int(q.get("position", ["0"])[0]), "changedBy": q.get("c", [""])[0], "changed": SCANNED}
        return {}

    def do_getBookmarks(self, q): return {"bookmarks": {"bookmark": [{**b, "username": USER, "created": SCANNED, "changed": SCANNED, "entry": self.song(self.library.song_of[i])} for i, b in self.state.bookmarks.items()]}}

    def do_createBookmark(self, q):
        self._song_index(q["id"][0])
        self.state.bookmarks[q["id"][0]] = {"position": int(q["position"][0]), "comment": q.get("comment", [""])[0]}
        return {}

    def do_deleteBookmark(self, q):
        if self.state.bookmarks.pop(q["id"][0], None) is None: raise Refused(70, "data not found")
        return {}

    def do_getInternetRadioStations(self, q): return {"internetRadioStations": {"internetRadioStation": [{"id": i, **r} for i, r in self.state.radio.items()]}}

    def do_createInternetRadioStation(self, q):
        self.state.made += 1
        self.state.radio[f"radio-new-{self.state.made}"] = {k: q[k][0] for k in ("name", "streamUrl", "homePageUrl") if k in q}
        return {}

    def do_updateInternetRadioStation(self, q):
        if q["id"][0] not in self.state.radio: raise Refused(70, "data not found")
        self.state.radio[q["id"][0]] = {k: q[k][0] for k in ("name", "streamUrl", "homePageUrl") if k in q}
        return {}

    def do_deleteInternetRadioStation(self, q):
        if self.state.radio.pop(q["id"][0], None) is None: raise Refused(70, "data not found")
        return {}

    def do_getPodcasts(self, q): # Navidrome has none, other servers do
        rows = []
        for id, p in self.state.podcasts.items():
            if "id" in q and id not in q["id"]: continue
            row = {"id": id, **p}
            if q.get("includeEpisodes", ["true"])[0] == "true" and p["status"] == "completed":
                row["episode"] = [{"id": f"{id}-{k}", "streamId": self.library.song_id(k), "channelId": id, "title": f"Folge {k}", "description": "…", "status": "completed" if k < 3 else "skipped", "duration": 5} for k in range(1, 4)]
            rows.append(row)
        return {"podcasts": {"channel": rows}}

    def do_createPodcastChannel(self, q):
        self.state.made += 1
        self.state.podcasts[f"pod-new-{self.state.made}"] = {"url": q["url"][0], "title": "New", "status": "new"}
        return {}

    def do_deletePodcastChannel(self, q):
        if self.state.podcasts.pop(q["id"][0], None) is None: raise Refused(70, "data not found")
        return {}

    def _scan(self, scanning): return {"scanStatus": {"scanning": scanning, "count": self.library.total, "folderCount": len(self.library.albums), "lastScan": SCANNED}}
    def do_startScan(self, q): self._scans = 1; return self._scan(True)
    def do_getScanStatus(self, q):
        self._scans, busy = max(0, self._scans - 1), self._scans > 0
        return self._scan(busy)

    # ---- Login ----

    def login(self, q):
        """(what the log says, code and message if it is refused)"""
        one = lambda k: q.get(k, [""])[0]
        if "apiKey" in q:
            if "u" in q or "t" in q or "p" in q: return "key and more", (43, "Multiple conflicting authentication mechanisms provided")
            return ("key ok", None) if self.key and one("apiKey") == self.key else ("key wrong", (44, "Invalid API key"))
        if not one("u"): return "none", (10, 'missing parameter: "u"')
        wrong = (40, "Wrong username or password")
        if "t" in q:
            right = one("u") == USER and one("t").lower() == hashlib.md5((self.password + one("s")).encode()).hexdigest()
            return ("token ok", None) if right else ("token wrong", wrong)
        if "p" in q:
            given = one("p")
            if given.startswith("enc:"):
                try: given = bytes.fromhex(given[4:]).decode()
                except ValueError: given = ""
            return ("password ok", None) if one("u") == USER and given == self.password else ("password wrong", wrong)
        return "none", (10, 'missing parameter: "t" or "p"')


class Handler(http.server.BaseHTTPRequestHandler):
    owner: Server
    protocol_version = "HTTP/1.1"
    server_version, sys_version = "made-up", ""
    disable_nagle_algorithm, wbufsize = True, 65536

    def log_message(self, *a): pass

    def do_GET(self): self.answer()
    def do_HEAD(self): self.answer()

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.answer(body)

    def answer(self, body=b""):
        o = self.owner
        self.began, self.sent, self.status, self.cut = time.time(), 0, 0, None
        path, _, query = self.path.partition("?")
        q = urllib.parse.parse_qs(query, keep_blank_values=True)
        if self.headers.get("Content-Type", "").startswith("application/x-www-form-urlencoded"):
            for k, v in urllib.parse.parse_qs(body.decode(), keep_blank_values=True).items(): q.setdefault(k, []).extend(v)
        if path.startswith("/control/"): return self.control(path[9:], q)
        found = re.fullmatch(r"/rest/(\w+?)(\.view)?", path)
        said, refused = o.login(q)
        headers = {k: self.headers[k] for k in ("Range", "User-Agent", "Accept", "Accept-Encoding", "Icy-MetaData", "Content-Type") if k in self.headers}
        headers.update({k: v for k, v in self.headers.items() if k.lower().startswith("x-")})
        line = {"time": round(self.began, 3), "method": self.command, "path": path, "query": {k: v if len(v) > 1 else v[0] for k, v in q.items() if k not in SECRET}, "login": said, "headers": headers}
        kind, value = o.troubled(path)
        if kind: line["trouble"] = kind
        try:
            if kind == "slow": time.sleep(float(value))
            if kind == "break": self.cut = int(value or 0)
            if kind == "status": self.send(int(value), "text/plain", b"trouble\n")
            elif kind == "garbage": self.send(200, "application/json", b'{"subsonic-response": {"status": "o')
            elif not found: self.send(404, "text/plain", b"404 page not found\n")
            else: self.rest(found[1], q, (int(value), "trouble") if kind == "error" else refused)
        except ConnectionError:
            line["hung_up"] = True
            self.close_connection = True
        except Broken:
            self.close_connection = True
            self.wfile.flush()
            self.connection.shutdown(socket.SHUT_RDWR)
        finally:
            line.update(status=self.status, sent=self.sent, took=round(time.time() - self.began, 3))
            o.note(line)

    def rest(self, name, q, refused):
        o = self.owner
        try:
            # Which extensions there are can be asked without logging in
            if refused and (refused[1] == "trouble" or name != "getOpenSubsonicExtensions"): raise Refused(*refused)
            if name in ("stream", "download", "getCoverArt"): return getattr(self, name)(q)
            do = getattr(o, "do_" + name, None)
            if do is None: return self.send(404, "text/plain", b"404 page not found\n")
            with o.state.lock if name.startswith(("star", "unstar", "set", "scrobble", "report", "create", "update", "delete", "save")) else threading.Lock(): out = do(q)
            self.reply("ok", out, q)
        except Refused as e: self.reply("failed", {"error": {"code": e.code, "message": str(e)}}, q)
        except KeyError as e: self.reply("failed", {"error": {"code": 10, "message": f"missing parameter: {e}"}}, q)
        except ValueError as e: self.reply("failed", {"error": {"code": 0, "message": str(e)}}, q)

    def reply(self, status, out, q):
        out = {"status": status, "version": "1.16.1", "type": "navidrome", "serverVersion": "0.99.0 (made-up)", "openSubsonic": True, **out}
        form = q.get("f", ["xml"])[0]
        if form == "json": self.send(200, "application/json", json.dumps({"subsonic-response": out}, ensure_ascii=False, separators=(",", ":")).encode())
        elif form == "jsonp": self.send(200, "application/javascript", (q["callback"][0] + "(" + json.dumps({"subsonic-response": out}) + ");").encode())
        else: self.send(200, "application/xml", ('<?xml version="1.0" encoding="UTF-8"?>\n' + xml("subsonic-response", {"xmlns": "http://subsonic.org/restapi", **out})).encode())

    # ---- What goes out ----

    def head(self, status, kind, length=None, more=()):
        self.status = status
        self.send_response(status)
        self.send_header("Content-Type", kind)
        if length is None: self.send_header("Transfer-Encoding", "chunked")
        else: self.send_header("Content-Length", str(length))
        for k, v in more: self.send_header(k, v)
        self.end_headers()

    def write(self, data):
        if self.cut is not None:
            data, short = data[:self.cut], len(data) > self.cut
            self.cut -= len(data)
        else: short = False
        self.wfile.write(data)
        self.sent += len(data)
        if short: raise Broken

    def send(self, status, kind, data, more=()):
        self.head(status, kind, len(data), more)
        if self.command != "HEAD": self.write(data)

    def send_file(self, kind, data, more=()):
        more = [("Accept-Ranges", "bytes"), *more]
        wanted = re.fullmatch(r"bytes=(\d*)-(\d*)", self.headers.get("Range", ""))
        if not wanted or wanted[0] == "bytes=-": return self.send(200, kind, data, more)
        if wanted[1]: start, end = int(wanted[1]), min(int(wanted[2] or len(data)), len(data) - 1)
        else: start, end = max(0, len(data) - int(wanted[2])), len(data) - 1
        if start > end: return self.send(416, "text/plain", b"", [("Content-Range", f"bytes */{len(data)}")])
        self.send(206, kind, data[start:end + 1], [("Content-Range", f"bytes {start}-{end}/{len(data)}"), *more])

    def stream(self, q):
        """As it is, or converted: then in parts, without a length, and it cannot start in the middle but by timeOffset. It converts to WAV and FLAC,
        for less than the song's bitrate to 22050 Hz mono. For other formats it would need an encoder, so those get the file as it is"""
        o, id = self.owner, q["id"][0]
        i = o._song_index(id)
        song, tone = o.library.song(i), o.library.tone(i)
        form, most, start = q.get("format", [""])[0], int(q.get("maxBitRate", ["0"])[0]), int(q.get("timeOffset", ["0"])[0])
        small = form != "raw" and 0 < most < song["bitRate"]
        other = form in ("wav", "flac") and form != song["suffix"]
        if not small and not other and not (start and form != "raw"):
            return self.send_file(song["contentType"], o.file(i, song["suffix"]), [("X-Content-Duration", f"{song['duration']:.1f}"), ("Last-Modified", "Mon, 01 Dec 2025 10:00:00 GMT")])
        if small: tone = media.Tone(i, tone.seconds, 22050, 1, 16)
        kind = form if form in ("wav", "flac") else song["suffix"]
        self.head(200, {"wav": "audio/wav", "flac": "audio/flac"}[kind], None, [("Accept-Ranges", "none"), ("X-Content-Duration", f"{song['duration']:.1f}")])
        if self.command == "HEAD": return
        for part in getattr(tone, kind)(min(start, tone.seconds), True):
            self.wfile.write(b"%x\r\n" % len(part))
            self.write(part)
            self.wfile.write(b"\r\n")
        self.wfile.write(b"0\r\n\r\n")

    def download(self, q):
        i = self.owner._song_index(q["id"][0])
        song = self.owner.library.song(i)
        self.send_file(song["contentType"], self.owner.file(i, song["suffix"]), [("Content-Disposition", "attachment; filename*=UTF-8''" + urllib.parse.quote(song["path"].split("/")[-1]))])

    def getCoverArt(self, q):
        lib, size = self.owner.library, int(q.get("size", ["0"])[0])
        kind, _, id = q["id"][0].partition("-")
        id = id.partition("_")[0]
        number = {"al": lib.album_of, "mf": {id: lib.album_at[lib.song_of[id]]} if id in lib.song_of else {}, "ar": {k: n + 1000 for n, k in enumerate(lib.artist_name)}, "pl": {k: n + 2000 for n, k in enumerate(self.owner.state.playlists)}}.get(kind, {}).get(id)
        if number is None and q["id"][0] in lib.song_of: number = lib.album_at[lib.song_of[q["id"][0]]] # some ask with the song's
        if number is None or (number < len(lib.albums) and lib.albums[number][3] == "coverless"): raise Refused(70, "Artwork not found")
        own = 200 + number % 4 * 100
        self.send(200, "image/png", media.png(number, min(size, own) if size > 0 else own), [("Cache-Control", "public, max-age=315360000")])

    def control(self, what, q):
        o, one = self.owner, lambda k, d="": q.get(k, [d])[0]
        if what == "trouble": o.trouble(one("kind"), one("value"), one("path"), int(one("times", str(1 << 30))))
        elif what == "calm": o.calm()
        elif what == "login":
            if "password" in q: o.password = one("password")
            if "key" in q: o.key = one("key")
        elif what == "down":
            def pause():
                o.down()
                time.sleep(float(one("seconds", "5")))
                o.up()
            threading.Thread(target=pause).start()
        elif what != "state": return self.send(404, "text/plain", b"no such thing\n")
        self.send(200, "application/json", json.dumps(o.state.seen(), ensure_ascii=False, indent=1).encode() if what == "state" else b"{}")


class Broken(Exception):
    pass


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", type=int, default=4533)
    p.add_argument("--songs", type=int, default=300)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--log")
    a = p.parse_args()
    server = Server(a.seed, a.songs, a.port, a.log)
    print(f"{server.address}, {server.library.total} songs in {len(server.library.albums)} albums", flush=True)
    try:
        while True: time.sleep(3600)
    except KeyboardInterrupt: server.close()
