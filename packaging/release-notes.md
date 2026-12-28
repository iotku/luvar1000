An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **DSD files without conversion**: `.dsf` and uncompressed `.dff` files go to the device as they are, without a component, if so set under *Preferences > Playback > Output*: raw where an ALSA device takes that, else as DoP. Where the output cannot take DSD, such as PipeWire, they play as PCM. This is tested bit for bit, but not yet with a real DAC, so turn the volume down at first.
- **Toolbars above any panel**, such as a playlist switcher as wide as the playlist. In the layout editing mode, right-click a panel and tick *Toolbar above*. A right-click on the toolbar then chooses its parts and its own buttons.
- **A search box for the library**, for any toolbar. Enter shows what was found.

## Better

- **Imported themes** (`.fth`): panels of components are put in their places with their settings, toolbars within the layout stay there, and buttons of toolbars and some options of panels are taken over.
- **Playlist tabs** come and go like the toolbars, with *Playlist tabs above*, and the playlist stays.
- **Preferences of a component** open with all of its pages in sight.
- **The menu of the tray icon** marks whether the player is stopped, playing or paused.
- **Playback statistics**: dates that foobar2000 wrote into tags are read.

## Fixed

- What is met in the list for bit-perfect output no longer has a tooltip that says why it is not.

If you build it yourself, only the player needs to be built again, not the worker.

For what came before, see the notes of [0.1.3](https://github.com/iotku/luvar1000/releases/tag/v0.1.3), where components began to ask before they change tags, and [0.1.2](https://github.com/iotku/luvar1000/releases/tag/v0.1.2), with lyrics and imported themes.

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
