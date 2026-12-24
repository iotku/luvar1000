# Playlists

Kept in `playlists.db` beside the library. Each entry carries what was known about its track, so
playlists open without reading any file and may hold files outside the library.

- Every edit of an ordinary playlist can be undone, 100 steps back. Removed playlists can be restored
  until the program ends.
- An autoplaylist is a search (`docs/query.md`) that follows the library and cannot be edited. It adds
  new matches at the end, or keeps to the search's order if told to.
- The queue plays before anything else, and playback continues after the queued entry.
- If the playing entry is removed, playback continues with what followed it.

Playback orders: default, repeat playlist, repeat track, random, and shuffle by tracks, albums or
folders. Random never plays the same entry twice in a row; the shuffled orders play everything once
before starting again.

Reads `.m3u`, `.m3u8` and `.pls`; writes `.m3u8`.

Not compared with the original yet: a shuffled round repeats in the same order until the program is
restarted, and random goes back through what was played. `.fpl` files are not read yet.
