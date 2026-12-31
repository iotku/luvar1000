An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Album list**: *Starred*, *Recently Added*, *Most Played*, *Recently Played* and *Random Albums* above *All Music*, which they do not change.
  They are there if the library has a server, and otherwise can be turned on under *Preferences > Media Library > Album List*. *Starred* needs
  `foo_navidrome`; what is played most goes by what was played in this player.
- **Menus**: submenus, names and marks are as in the original, and *Help* explains title formatting and search queries.
- **Converter**: warns before files that have lost sound already, such as MP3s, are converted to such a format again.

## Fixed

- **Navidrome browser** (`foo_navidrome` 1.53 or newer): dragging something out of it no longer crashes the component. Dropping it into a playlist
  is new and little tried so far, above all on Wayland.
- **Navidrome browser**: with a large library, a click no longer takes seconds.
- **Memory**: large playlists that were removed, and large steps of *Undo*, leave memory after a minute. A track in several playlists is loaded once.
- **Spectrum**: needs a third less of the CPU.

What is known of components is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The player does not work with that of an older version.

For what came before, see the notes of [0.2.0](https://github.com/iotku/luvar1000/releases/tag/v0.2.0).

## Known

- **AVS (Shpeck)**: its editor can still open behind the player under KDE Plasma.
- **Flatpak on KDE**: shares that were opened in the file manager still do not play there. Mount them permanently (`/etc/fstab`). See [the issue](https://github.com/iotku/luvar1000/issues/6).
- **Flatpak**: of the official encoders, those for MP3, FLAC and WavPack are included, those for Opus and Ogg Vorbis are not. FFmpeg makes these formats there.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
