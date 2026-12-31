An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

With this version the Default User Interface has nearly everything it is meant to have. Still to come there: the rest of the submenus and the Help menu.

## New

- **Files**:
  - *Copy to...* saves the original files of tracks from a server, such as those of `foo_navidrome`, along with the album's cover as `cover.jpg`.
  - *Run* stays off while there are file conflicts, and the preview shows which files they are.
  - The preview lists all selected files, also those that stay as they are.
  - *Open folder* once files were copied, moved, renamed or converted.
- **Converter**: several files at once with DSPs, too.
- **Playlist**: dragging from an empty place draws a rectangle that selects the tracks it touches.
- **Menus and keys**:
  - Ctrl+W removes the playlist, and Alt+A keeps the window on top.
  - Keys of your own for commands of the selected tracks and for playlists.
  - *Sort* has all ways to sort, for the selected tracks and for the whole playlist.
- **Toolbar**: nearly all buttons have an icon.
- **Spectrum and spectrogram**: more options, such as an area or a line, how fast it falls, and how finely notes are told apart.

## Fixed

- **Very large playlists**: adding, removing and moving tracks holds up the window far less.
- **Moving many files** is faster with a large library.
- **ReplayGain scans** need much less memory.
- **Windows of components**, such as the settings of Geiss, no longer fall behind the player when you click on it.
- **Starting a component** no longer fails now and then because another program ends at that moment.

What is known of components is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. The player does not work with that of an older version.

For what came before, see the notes of [0.1.10](https://github.com/iotku/luvar1000/releases/tag/v0.1.10).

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
