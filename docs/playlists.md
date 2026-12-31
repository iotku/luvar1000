# Playlists

Kept in `playlists.db` beside the library. Each entry carries what was known about its track, so
playlists open without reading any file and may hold files outside the library. A track that is in
several of them is in memory once.

- Every edit of an ordinary playlist can be undone, 100 steps back. Removed playlists can be restored
  until the program ends. After a minute, large ones (5000 entries, with what can be undone in them) go from
  memory to `removed-playlists` in the same folder. These come back complete, but without what could be undone.
- An autoplaylist is a search (`docs/query.md`) that follows the library and cannot be edited. It adds
  new matches at the end, or keeps to the search's order if told to.
- The queue plays before anything else, and playback continues after the queued entry.
- If the playing entry is removed, playback continues with what followed it.

Playback orders: default, repeat playlist, repeat track, random, and shuffle by tracks, albums or
folders. Random never plays the same entry twice in a row; the shuffled orders play everything once
before starting again.

Reads `.m3u`, `.m3u8`, `.pls` and `.fpl`; writes `.m3u8`.

`.fpl` is foobar2000's own format, which its makers do not publish. The reader follows the description in
https://github.com/rr-/fpl_reader and was tried with that project's sample files, written by versions 0.9.1
to 1.3.9. Files of version 2 are untested. Files older than 0.9 are refused, and the
`.fplite` files that version 2 keeps for itself are not read.

A playlist from another computer lists files by the paths they had there, such as `C:\Music\Album\Song.flac`.
Files are looked for in the library, by the last folders and the name, whatever their case, together with
the length or size if the playlist has them; then in the playlist's folder and those above it. What is not
found, or could be several files, stays in the list with the path it had.

Not compared with the original yet: a shuffled round repeats in the same order until the program is
restarted, and random goes back through what was played.
