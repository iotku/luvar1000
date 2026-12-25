An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New since 0.0.1

- Takes far less memory with a large library, and no longer more with each scan.
- The window opens before the library is loaded, and network shares are scanned much faster. An unfinished scan goes on where it stopped, and *Rescan* can be limited to the selected folders.
- PipeWire: other programs are no longer silenced by the automatic buffer size, which can now also be chosen.
- If the audio output does not work, playback pauses and says why, instead of skipping through the playlist.
- New oscilloscope and VU meter. A double-click shows any visualisation on the whole screen. The spectrum goes up to 20 kHz.
- The album list counts files, so albums with a cue sheet are not counted twice.
- The playback buttons are the last to disappear from a narrow toolbar.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
