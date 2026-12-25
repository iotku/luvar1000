An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New since 0.0.2

- Internet radio: *File > Add location...* takes stations, web playlists and files on web servers. The song a station announces is shown, and broken connections are made again. The certificates of `https://` stations are not checked.
- *Preferences > Components > Settings...* opens the preferences of a component, such as a decoder. They are kept after a restart.
- *Preferences > Media Library* can leave out file types, such as `*.cue`, or take only some.
- The status bar names the decoder and PipeWire's buffer size. A click opens the settings of each.
- The tracks of an album with a cue sheet are listed only once.
- Each component and DSP has a settings window of its own. Asking for a window that is open, Preferences too, brings it to the front.
- The tracks of a removed music folder disappear at once.
- The menu of visualisations no longer runs into its arrow under Plasma.

If you build from source, build the workers again with `tools/build-worker.sh`.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
