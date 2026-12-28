An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Fixed

- **MilkDrop 2** no longer freezes for good at some presets. Wine's shader compiler would practically never finish with them. Now such a shader is left out after 3 seconds of computing, and MilkDrop goes on. The console says so. A short pause remains.
- **Changed tags** show at once for the playing track, in the title bar, the tray and everywhere else. Before, only the playlists had them. Components hear of changed tags, too.
- **TagBox**: the lists beside its fields open there and in full, not in the middle of the screen.
- **DSP settings**: if the list of DSPs changes just as the window of one closes, its settings no longer go to another one, and the player no longer crashes.
- **Imported Columns UI layouts**: columns are wide enough for their names. This applies to layouts that you import from now on.

What is known of these components and others is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The fixes for components need it.

For what came before, see the notes of [0.1.6](https://github.com/iotku/luvar1000/releases/tag/v0.1.6), with AVS, Shpeck and TagBox, and [0.1.5](https://github.com/iotku/luvar1000/releases/tag/v0.1.5), with options for FFmpeg and better import of Columns UI layouts.

## Known

- **Flatpak on KDE**: shares that were opened in the file manager still do not play there. Mount them permanently (`/etc/fstab`). See [the issue](https://github.com/iotku/luvar1000/issues/6).
- **Flatpak**: other programs as the encoder are not available inside it.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
