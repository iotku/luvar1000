An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Videos of visualisations**: right-click tracks, then *Convert > Video of a visualisation...*. It works with the player's own ones and with those of components, such as MilkDrop 2, Geiss and AVS. A preview lets you set them up first, and the video goes on from there. Videos are made faster than they play in most cases, above all with a graphics card that encodes them. The time left is shown.
- **Converter**:
  - MP3 has profiles, such as V0, V2 and 320 CBR.
  - The official encoders, such as LAME, can be used in place of FFmpeg, which stays the default.
  - Each running file shows its progress, and below are the speed of all together ("20x realtime") and the time left.
  - Tracks from a server, such as those of foo_navidrome, can be converted, too.

## Better

- **Visualisations of components** use next to no CPU while nobody sees them: in a tab in the background, or with the window minimised. While they are shown, some move more smoothly, and all need a little less memory.
- **Waveform seekbar**: uses less CPU while a track plays.

## Fixed

- **Tray menu**: a click on *Play* during playback no longer takes away its mark.

What is known of these components and others is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The player does not work with that of an older version.

For what came before, see the notes of [0.1.7](https://github.com/iotku/luvar1000/releases/tag/v0.1.7), with fixes for MilkDrop 2 and TagBox, and [0.1.6](https://github.com/iotku/luvar1000/releases/tag/v0.1.6), with AVS, Shpeck and TagBox.

## Known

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
