An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Less memory**: the player and its components need less of it, above all Navidrome with a large library.
- **Components can be turned off**: clear the check mark in *Preferences > Components*. The component stays installed with its settings, but nothing of it
  runs. If you do not use Navidrome, turn its native version off there.
- **Layouts**: *View > Layout > Export layout* now saves the playlist's columns and grouping, too. Importing such a file brings them back, and
  *Undo layout change* returns to what you had. Layouts that were exported earlier do not have them, so export yours again.
- **Columns interface**: scripts for the colours of rows and cells, columns that sort by another pattern or are only in some playlists, and
  panels that hide by themselves. Imported `.fcl` layouts bring all of these along.
- **Without Wine**: if you build the player yourself, `-DWINDOWS_COMPONENTS=OFF` makes one that only uses components for Linux and never starts Wine.

## Fixed

- **Imported layouts**: their column *Length* showed `?` for every track. It now shows the length, and how far the playing track is.
- **Videos of a component**: the player could crash, rarely, just as a video was finished or cancelled.

What is known of components is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. That of 0.3.0 still works, but uses more memory; older ones do not work.

For what came before, see the notes of [0.3.0](https://github.com/iotku/luvar1000/releases/tag/v0.3.0).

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
