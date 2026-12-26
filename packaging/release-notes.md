An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Browsing and layouts

- **Facets**: the library as columns, such as genre, artist and album, that narrow each other. It is in the *Library* menu, in *Quick setup*, and a panel for your own layout.
- **New panels**: console, equalizer, library search and peak meter.
- **The playlist manager** is in the *View* menu, which now has the order you may be used to.

## Working with tracks

- **Undo and redo for changes of files**: tags, ReplayGain, moves and renames, in the *Library* menu. The last 20 steps are kept, also after a restart. It does not cover copies, conversions or *MP3 tag types*.
- **A fuller right-click menu**, with cut, copy, paste and sorting of the selection. Choose what it shows under *Preferences > Display > Context Menu*, also for *Now Playing* in the notification area.

## Output

Under *Preferences > Playback > Output*:

- **Choose PipeWire, ALSA or JACK, then the device.**
- **Bit-perfect output is explained**: a list shows what it needs and what is in the way. The option is now called *Attempt bit-perfect output (exclusive mode)*.
- **Going back from ALSA to PipeWire works** on the same sound card. Its PipeWire devices used to vanish from the list while the player used the card.
- **Devices** hides those you never use, and gives each a DSP preset and, with ALSA, a limit of 16 or 24 bits.

## Smaller things

- **Decoders can be turned off and put in order**, under *Preferences > Playback > Decoding*.
- **Fades no longer click** when a sound server fetches audio late.
- The status bar is shorter: server, device, and whether it is exclusive and bit-perfect. Its tooltip has the rest.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
