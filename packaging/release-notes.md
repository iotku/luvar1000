An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Fixed

- **MilkDrop 2** no longer stops now and then. It ended when its turn came to a preset with a very long path.
- **OpenLyrics** searches for lyrics by itself again. *Search sources* in its preferences was empty, and *Apply* saved it like that. If that happened to you, click *Reset page* there and then *Apply*, which brings the usual sources back.
- **Syntax help** in the preferences of OpenLyrics opens a window on title formatting. Before, it ended the component.
- **Open containing folder** shows the file in the file manager, also in the Flatpak.
- **Play and Pause** are separate in the menu of the tray icon, and the one that applies is marked.

## New

- **Options for FFmpeg**, under *Preferences > Playback > Decoding > FFmpeg*: mix surround sound down to stereo, and compression of loud and quiet parts for AC-3. Both are off at first.

## Better

- **AC-3 files** keep their full dynamics. Before, they were compressed as the files ask for.
- **Imported Columns UI layouts** (`.fcl`): covers beside the groups, toolbars within the layout with their own buttons, columns that share the width, and panels of installed components.
- **Title formatting** has more functions and fields, such as `$channels`, `%codec_long%` and `%queue_total%`, and its help lists more of them.
- **The stream selector** says what the stream is, such as "MP3 / CBR, 128 kbps, 44100Hz, 2ch", also if there is only one.
- **Buttons** is the new name of the toolbar part that was called "Playback buttons", as it can have any button.

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The one of 0.1.4 does not work with this version.

For what came before, see the notes of [0.1.4](https://github.com/iotku/luvar1000/releases/tag/v0.1.4), with DSD files without conversion and toolbars above any panel, and [0.1.3](https://github.com/iotku/luvar1000/releases/tag/v0.1.3), where components began to ask before they change tags.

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
