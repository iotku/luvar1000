An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## DSP changes are heard within about a second

With a DSP's settings open, a change is now heard within about a second, also when playing from a server. It could take 10 seconds or more before. Adding, removing or reordering DSPs no longer starts the track's stream again.

## Large libraries are quick to filter

The album list's filter now follows your typing, also with a whole server in the library. In our test with about 200,000 tracks:

| | 0.0.4 | 0.0.6 |
|---|---|---|
| Filtering | 0.6 to 2.3 s | under 0.2 s |
| Clearing the filter | 4.4 s | under 0.2 s |
| Showing the list at first | 8.7 s | 1.5 s |

## Also new since 0.0.4

- **The oscilloscope is smooth on the whole screen**, also at 4K.
- In decoder settings shown inside the preferences, a click right after another one no longer gets lost.
- **Less memory with [foo_navidrome](https://github.com/santiagorod92/foo_navidrome)** and other components that are told what is played: each now runs once, where playing and scrobbling used to load the server's list of songs twice.
- A decoder component that wants to know what is played, such as a DSD decoder, no longer starts before you play one of its files.
- ***File > Open...* replaces the playlist and plays at once.** Undo brings the old playlist back. *Add files...*, *Add folder...* and *Add location...* only add, as before.

There is no 0.0.5 download: its build found the lost clicks above, so this version replaces it.

If you build from source, build the workers again with `tools/build-worker.sh`.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
