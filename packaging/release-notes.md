An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Layout**:
  - Exported layouts and themes have the main toolbar, too: its parts, rows and buttons.
  - In layout editing, a panel can be split directly from its menu, no longer under *Replace UI element*.
- **Connections**: errors say in words what is wrong, such as with a radio station, and a lost connection is shown while the player tries it again.

## Fixed

- **MilkDrop**: it no longer freezes when you select something in a very long playlist. If a visualisation still stands still, the console says so, with the preset.
- **DSP components**:
  - MathAudio Headphone EQ no longer fails with "AppData Error!" or crashes when you switch other DSPs on or off, convert during playback, or change the settings of another component.
  - A change of the DSP list goes to the components that are running already, where possible, rather than starting them again.
  - If a component cannot be asked again what it offers, its DSP stays in use.
- **Always on top**: in the Flatpak under KDE Plasma, the player says how to allow it, and it works once that is done.

What is known of components is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The fix for MilkDrop is in it.

For what came before, see the notes of [0.1.9](https://github.com/iotku/luvar1000/releases/tag/v0.1.9), which fixes damage to files when their tags are saved on a full disk. If you have an older version, updating is recommended.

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
