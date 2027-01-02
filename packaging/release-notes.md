An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Navidrome without Wine**: `foo_navidrome` 1.56.0 comes with the player, compiled for Linux, with its settings, browser and lyrics. Enter your server
  under *Preferences > Tools > Navidrome*; until then it does nothing. If you have the version for Windows, that one stays in use:
  right-click it in *Preferences > Components*, *Version to use*, to change. The native one takes over its settings.
  If something does not work in it, please [tell us](https://github.com/iotku/luvar1000/issues) first, not its author.
- **For authors of components**: with its source, a foobar2000 component can be compiled for Linux, mostly without changing it.
  See [Your component on Linux](https://github.com/iotku/luvar1000/blob/main/docs/component-authors.md).
- **Menus**: commands that components have for the menus of the window are there, and can have keys.
- **Album list**: *Starred*, *Recently Added* and the others above *All Music* are on by default, as *Additional Sections* under
  *Preferences > Media Library > Album List*.
- **Library**: cue sheets (`.cue`) are left out at first. Empty *Exclude* under *Preferences > Media Library* to have them back.

## Fixed

- **MilkDrop** no longer ends at its start if the process that compiles shaders fails. It tries again.
- **Album list**: *All Music* stays closed when the library changes.

What is known of components is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The player does not work with that of an older version.

For what came before, see the notes of [0.2.1](https://github.com/iotku/luvar1000/releases/tag/v0.2.1).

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
