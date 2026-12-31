"""The music of the made-up server: always the same for a seed and a number of songs, whatever the version of Python.

The first albums are the awkward ones. A song is only put together when somebody asks for it, so 200,000 take little memory.
"""
import datetime, hashlib

import navidrome_media as media

LONG = "Ein sehr langer Titel, der einfach nicht aufhören will, " * 8 + "bis er doch aufhört"
SLASHES = ["AC/DC: Live?", "back\\slash", 'a "quoted" <tag> | pipe', "50% & more = #1 + 1", "..", "ends with a dot.", "?*?", "tab\there", "semi;colon, comma", "two\nlines"]
FORMATS = [("flac", 44100, 2, 16), ("wav", 44100, 2, 16), ("flac", 96000, 2, 24), ("wav", 8000, 1, 16), ("flac", 48000, 1, 16), ("wav", 48000, 2, 24), ("flac", 22050, 2, 16)]
GAINS = [ # track and album gain, track and album peak
    {"trackGain": 64.0, "albumGain": -51.0, "trackPeak": 0.000031, "albumPeak": 1.0}, {"trackGain": -23.456789, "trackPeak": 3.999},
    {"albumGain": 1.5, "albumPeak": 0.5}, {"trackGain": 0.0, "albumGain": 0.0, "trackPeak": 0.0, "albumPeak": 0.0}, {"trackGain": -7.03, "albumGain": -6.5, "trackPeak": 0.0, "albumPeak": -1.0},
    {"trackGain": 0.0, "albumGain": 0.0, "trackPeak": 1.0, "albumPeak": 1.0}, {}, {"trackPeak": 0.75}]
WORDS = ("Amber Brook Cinder Dawn Echo Fable Garden Harbour Iris Juniper Kettle Lantern Meadow North Orchard Paper Quiet River Silver Timber "
         "Umbra Velvet Willow Yonder Zephyr").split()
GENRES = ["Rock", "Jazz", "Électronique", "ロック", "Drum & Bass", "Singer/Songwriter", "Ambient"]
AWKWARD = [ # name, artist, songs, what is odd
    ("Grüße aus Köln", "Björk Ångström", 5, "umlauts"), ("夜の音楽", "山田太郎", 6, "japanese"), ("Cafe\u0301 Noir", "Ame\u0301lie", 4, "combining"),
    ("Very Long", "Someone Patient", 3, "long"), ("AC/DC\\Live: What?", "AC/DC", len(SLASHES), "slashes"), ("Various Things", "Various Artists", 7, "compilation"),
    ("Three Discs", "The Set", 9, "discs"), ("Undated", "Nobody Knows", 3, "bare"), ("Loud & Quiet", "The Gains", len(GAINS), "gains"),
    ("Together", "Anna", 4, "many"), ("Without a Picture", "Faceless", 3, "coverless"), ("Nothing in Here", "Empty Handed", 0, "empty"),
    ("Twice", "The Echoes", 4, "twice"), ("", "", 3, "nameless"), ("Formats", "The Technicians", len(FORMATS), "formats"), ("שלום 🎵", "مرحبا", 3, "others"), ("Twice", "The Other Echoes", 2, "namesake")]
CREATED = datetime.datetime(2024, 1, 1)


class Library:
    def __init__(self, seed=1, songs=300, albums=None):
        self.seed, self.total = seed, songs
        self.albums, self.first = [], [] # of each album: its row, and the number of its first song
        rows = list(AWKWARD)
        left = songs - sum(r[2] for r in rows)
        more = (albums if albums is not None else max(40, songs // 12)) - len(rows)
        if left < 0 or more < 1:
            raise ValueError("too few songs or albums for the awkward cases")
        for i in range(more):
            count = left * (i + 1) // more - left * i // more
            rows.append((f"{self.pick(WORDS, 'a', i)} {self.pick(WORDS, 'b', i)} {i + 1}", f"The {self.pick(WORDS, 'c', i // 3)} {i // 3 + 1}", count, "usual"))
        at = 0
        self.artists, self.artist_albums = {}, {} # name: id, and the numbers of the albums
        self.album_of, self.artist_name = {}, {}
        for n, row in enumerate(rows):
            self.albums.append(row)
            self.first.append(at)
            at += row[2]
            self.album_of[self.album_id(n)] = n
            self.artist_albums.setdefault(row[1], []).append(n)
            self.artist(row[1])
        for name in ("Anna", "Ben & Söhne", "千代", "Guest A", "Guest B", "Guest C"):
            self.artist(name)
        self.song_of = {self.song_id(i): i for i in range(songs)}
        self.album_at = [n for n, row in enumerate(rows) for _ in range(row[2])]

    def number(self, *what):
        return int.from_bytes(hashlib.md5("/".join(map(str, (self.seed, *what))).encode()).digest()[:6], "big")

    def pick(self, among, *what):
        return among[self.number(*what) % len(among)]

    def _id(self, *what):
        return hashlib.md5("/".join(map(str, (self.seed, *what))).encode()).hexdigest()[:22]

    def song_id(self, i): return self._id("song", i)
    def album_id(self, n): return self._id("album", n)

    def artist(self, name):
        if name not in self.artists:
            self.artists[name] = self._id("artist", name)
            self.artist_name[self.artists[name]] = name
        return {"id": self.artists[name], "name": name}

    def tone(self, i):
        song = self.song(i)
        return media.Tone(i, song["duration"], song["samplingRate"], song["channelCount"], song["bitDepth"])

    def song(self, i):
        n = self.album_at[i]
        album, artist, count, odd = self.albums[n]
        at = i - self.first[n]
        roll = self.number("song-about", i)
        track, disc, title, artists, album_artists, genres = at + 1, 1, f"{WORDS[roll % 25]} {WORDS[roll // 25 % 25]}", [artist], [artist], [GENRES[self.number("genre", n) % len(GENRES)]]
        suffix, rate, channels, bits = ("wav", 22050, 1, 16) if roll % 3 == 0 else ("flac", 44100, 2, 16)
        year, more = 1960 + self.number("year", n) % 65, {}
        gain = {"trackGain": round(-12 + roll % 1500 / 100, 2), "albumGain": round(-10 + n % 700 / 100, 2), "trackPeak": round(0.5 + roll % 5000 / 10000, 6), "albumPeak": 0.999969} if roll % 5 else {}
        if odd == "umlauts": title = ["Über den Wolken", "Straße", "Ärger & Öl", "Ünïcödé", "Ça va, garçon"][at]
        elif odd == "japanese": title, genres = ["夜", "東京の雨", "さくら", "カタカナ", "「引用」", "全角　スペース"][at], ["ロック"]
        elif odd == "combining": title = ["Café", "Cafe\u0301", "Å", "A\u030a"][at]
        elif odd == "long": title = [LONG, "長い" * 120, "x" * 255][at]
        elif odd == "slashes": title = SLASHES[at]
        elif odd == "compilation": artists, more = [["Guest A", "Guest B", "Guest C", "千代"][at % 4]], {"isCompilation": True}
        elif odd == "discs": disc, track = at // 3 + 1, at % 3 + 1
        elif odd == "bare": year, track, disc, genres, gain = 0, 0, 0, [], {}
        elif odd == "gains": gain = GAINS[at]
        elif odd == "many":
            artists, album_artists, genres = ["Anna", "Ben & Söhne", "千代"][:at + 1], ["Anna", "Ben & Söhne"], GENRES[:at + 1]
            role = lambda role, name, sub="": {"role": role, "artist": self.artist(name), **({"subRole": sub} if sub else {})}
            more = {"contributors": [role("composer", "Guest A"), role("composer", "Guest B"), role("performer", "Guest C", "Violin"), role("Conductor", "千代"), role("artist", "Anna")],
                    "displayComposer": "Guest A, Guest B", "moods": ["Calm", "Late: night"], "groupings": ["Group; one"], "works": [{"name": "Work No. 1"}],
                    "movements": [{"name": "Allegro", "number": at + 1, "count": 4}], "bpm": 120 + at, "musicBrainzId": f"00000000-0000-4000-8000-{at:012d}", "comment": "Zeile 1\nZeile 2"}
        elif odd == "twice": title, track = "The Same", 1
        elif odd == "nameless": title, year = ["", "Only a title", "No artist"][at], 0
        elif odd == "formats": (suffix, rate, channels, bits), title = FORMATS[at], "%s %d Hz, %d channels, %d bits" % FORMATS[at]
        elif odd == "others": title = ["שלום עולם", "🎵🎶 emoji", "Tiếng Việt"][at]
        seconds = 4 + roll % 9 if odd != "formats" else 3
        size = seconds * rate * channels * bits // 8 + 44
        song = {"id": self.song_id(i), "parent": self.album_id(n), "isDir": False, "title": title, "album": album, "artist": " • ".join(artists), "size": size, "suffix": suffix,
                "contentType": {"flac": "audio/flac", "wav": "audio/x-wav"}[suffix], "duration": seconds, "bitRate": rate * channels * bits // 1000, "samplingRate": rate, "bitDepth": bits, "channelCount": channels,
                "path": "/".join(p.replace("/", "_") or "[Unknown]" for p in (artist, album, f"{track:02d} - {title[:60]}.{suffix}")), "created": self.when(n), "albumId": self.album_id(n),
                "type": "music", "isVideo": False, "mediaType": "song", "sortName": title.lower(), "displayArtist": " • ".join(artists), "displayAlbumArtist": " • ".join(album_artists),
                "genres": [{"name": g} for g in genres], "replayGain": gain, "artists": [self.artist(a) for a in artists if a], "albumArtists": [self.artist(a) for a in album_artists if a], **more}
        if artist: song["artistId"] = self.artists[artists[0]]
        if track: song["track"] = track
        if disc: song["discNumber"] = disc
        if year: song["year"] = year
        if genres: song["genre"] = genres[0]
        if odd != "coverless": song["coverArt"] = f"mf-{song['id']}_{n:x}"
        if roll % 7 == 1: song["starred"] = "2025-02-03T04:05:06Z"
        if roll % 4 == 1: song["userRating"] = roll // 4 % 5 + 1
        if roll % 3 == 1:
            song["playCount"] = roll % 40 + 1
            song["played"] = "2025-06-07T08:09:10.123Z" if roll % 2 else "2025-01-02T03:04:05+02:00"
        return song

    def when(self, n): # it came
        return (CREATED + datetime.timedelta(hours=n % 9000)).strftime("%Y-%m-%dT%H:%M:%SZ")

    def songs_of(self, n):
        return [self.song(i) for i in range(self.first[n], self.first[n] + self.albums[n][2])]

    def album(self, n):
        name, artist, count, odd = self.albums[n]
        songs = self.songs_of(n)
        out = {"id": self.album_id(n), "name": name, "title": name, "artist": artist, "songCount": count, "duration": sum(s["duration"] for s in songs), "created": self.when(n), "isDir": True,
               "playCount": sum(s.get("playCount", 0) for s in songs), "genres": songs[0]["genres"] if songs else [], "isCompilation": odd == "compilation", "displayArtist": artist, "artists": [self.artist(artist)] if artist else []}
        if artist: out["artistId"] = self.artists[artist]
        if songs and "year" in songs[0]: out["year"] = songs[0]["year"]
        if songs and "genre" in songs[0]: out["genre"] = songs[0]["genre"]
        if odd != "coverless": out["coverArt"] = f"al-{out['id']}_{n:x}"
        if n % 6 == 1: out["starred"] = "2025-02-03T04:05:06Z"
        return out

    def lyrics(self, i):
        """Pieces of structuredLyrics, or none"""
        if i % 4 == 3:
            return []
        lines = [f"Zeile {k + 1} von Lied {i}" if k != 2 else "" for k in range(5)]
        main = {"displayArtist": "", "displayTitle": "", "lang": "de", "synced": i % 4 != 1, "line": [{"value": t, **({"start": k * 700 + 100} if i % 4 != 1 else {})} for k, t in enumerate(lines)]}
        if i % 4 == 1:
            return [main]
        words = {**main, "kind": "main", "offset": 50}
        words["cueLine"] = [{"index": k, "value": t, "cue": [{"start": k * 700 + 100 + j * 90, "byteStart": t.encode().find(w.encode()), "value": w} for j, w in enumerate(t.split()[:2])]} for k, t in enumerate(lines) if t]
        other = {"lang": "en", "kind": "translation", "synced": True, "line": [{"value": f"Line {k + 1}", "start": k * 700 + 100} for k in range(5)]}
        return [words, other] if i % 4 == 2 else [main]
