An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Waveform seekbar**: the playing track as a waveform, to seek in. It is a panel: turn on *View > Layout > Enable layout editing mode* and right-click where you want it.
- **Preferences** has more of what you may be looking for:
  - *Playlist View*, *Album List* and *Facets*: change columns, headers and views, and what a double-click and a middle click do.
  - *Shell Integration*: what happens to files that you open from the file manager.
  - *Reset page* and *Reset all*, at the bottom of the window.

## Changed

- **Files opened from the file manager play at once**, in a playlist called *Opened files*. They used to be added to the current playlist without playing. *Preferences > Shell Integration* has that choice, too.

## Network shares

- **Tracks from shares that you opened in the desktop's file manager play after a restart, too.** The player has the desktop mount the share again when it is needed.
- **Flatpak on KDE**: these shares still do not work there, as kio-fuse uses a folder with a random name. The player is ready for kio-fuse's next version, where the name should be fixed. Until then, mount the share permanently (`/etc/fstab`). See [the issue](https://github.com/iotku/luvar1000/issues/6).

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
