An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New components that work

- **AVS** (`foo_vis_avs`) draws in its panel, and its full screen keeps moving. Before, the panel stayed blank.
- **Shpeck** (`foo_vis_shpeck`), which runs visualisations made for Winamp, starts and shows them. It brings none: its preferences ask for a Winamp folder with `Plugins\vis_*.dll`. So far tried with AVS.
- **TagBox** (`foo_tagbox`) shows and edits the tags of what is selected in the playlist. Before, its panel ended the component. So far only tried in automated tests.

What is known of these and others is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

## Better

- **Waveform seekbar**: tracks that are slow to decode, such as those of game consoles, fill in much sooner. If you go far ahead, it continues from there and fills in the rest afterwards.
- **Typing in a component's panel**: Delete, Ctrl+A and other keys for text go to its field, not to the playlist.
- **When a component stops**, the console also names what it asked for last that the player does not have. Please include that line in a report.

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The one of 0.1.5 does not work with this version.

For what came before, see the notes of [0.1.5](https://github.com/iotku/luvar1000/releases/tag/v0.1.5), with options for FFmpeg and better import of Columns UI layouts, and [0.1.4](https://github.com/iotku/luvar1000/releases/tag/v0.1.4), with DSD files without conversion and toolbars above any panel.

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
