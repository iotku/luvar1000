An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Lyrics with OpenLyrics**: [foo_openlyrics](https://github.com/jacquesh/foo_openlyrics) works as a panel in the layout or in a window of its own. It shows lyrics from files, scrolls them with the music, and can find missing ones online. Install it under *Preferences > Components*, then add its panel in layout editing mode. Panels of other components can work the same way.
- **Themes from foobar2000**: *View > Layout > Import layout* reads the `.fth` files of its Default User Interface: layout, tabs, columns, colours, fonts and toolbars. Not yet: how the playlist is grouped, and the options of single panels. What is left out is listed before you import, and it can be undone.
- **Toolbar**: right-click it for switchers of the DSP preset, output device, playlist, ReplayGain and audio stream, an oscilloscope, a peak meter, a VU meter and layout editing. *Customize buttons* puts any command of the menus there.
- **Converter**: a choice of FLAC's compression level, which is now 8 at first, and new files can go beside the originals, which are never overwritten.
- **Cue sheets inside FLAC files**, in the block that the format has for them, divide a file into tracks.
- **ReplayGain scan**: can look for true peaks, under *Preferences > Advanced*.

## Fixed

- **Typing in a very long playlist** no longer stops the window. A key looks for a title that begins with it, which took about 25 seconds with 200,000 tracks and is now immediate.

## Better

- **Much less memory** with the large library of a server. In one test with 194,000 tracks in a playlist, 237 MB instead of 465 MB.
- **Visualisations** no longer keep a process of their own in the background when none is shown.
- **Files that nothing can play yet** stay in the playlist, so they play once you have installed a decoder.
- **Dragging tracks** beside a cover that is taller than its album shows the right place, and no longer moves other tracks.
- **The View menu** no longer lists the settings of every DSP.

If you build it yourself, build the player and the worker (`tools/build-worker.sh`) together, as the protocol between them has changed.

For what came before, see the notes of [0.1.1](https://github.com/iotku/luvar1000/releases/tag/v0.1.1) and [0.1.0](https://github.com/iotku/luvar1000/releases/tag/v0.1.0).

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
