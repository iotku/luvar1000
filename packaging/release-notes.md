An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Visualisations of components**: Geiss, Matrix and MilkDrop 2 draw in panels, in windows and on the whole screen, under Wayland, too.
- **More components work**: those that add commands to the menu of tracks, such as BPM Analyser. See the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).
- **Scripted panels**: panels written in JavaScript, in the way of the Spider Monkey Panel component, with an editor and three samples. Scripts by others are not tried yet.
- **A second interface**, *Columns*, with captions on panels and groups in several levels. It can import layouts of Columns UI (`.fcl`); that is not tried with files from real use yet.
- **Themes**: the layout, colours, fonts and columns as one file, to export and import.
- **Playlist**: choose, align and make your own columns, colours in them, groupings with covers. Playlists can be duplicated and turned into autoplaylists. Tracks can be dropped on playlist tabs.
- **Playlist manager**: number of tracks, duration, size, and columns of your own.
- **Tags**: *Properties* edits the values of each track, numbers tracks and fills fields from file names. It has pages for ReplayGain and for pictures in files, which can be added, replaced and removed.
- **Playback statistics**: how often and when tracks were played, and ratings.
- **Converter**: joins tracks into one file with a cue sheet, and can use other programs as the encoder.
- **Command line**: controls the player that is running, such as `--next` or `--track-command`. See `--help`.
- **Scratchbox**: a panel for notes.

## Better

- **PipeWire**: if the sound card does not take the rate of a file, the player converts it itself. This ended audible faults with SNES music (32 kHz) on a card that ran at 44.1 kHz.
- **Tracks from servers** are kept while they play, so jumps in them are quick, and the waveform fills in. After a restart, playback goes on with the same track.
- **Sliders of components** go to where you click, and follow the mouse wheel.
- **DSPs** can be switched off without losing their place and settings.
- **The status bar** shows the rate that the sound card runs at.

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
