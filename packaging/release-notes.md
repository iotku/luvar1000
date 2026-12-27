An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Fixed

- **Sorting with groups**: with the playlist grouped by album or folder, a click on a column's header sorts the tracks within each group. It used to sort the whole playlist, which broke the groups apart. Groups that are apart already come together again. *Edit > Sort* still sorts everything.
- **Scroll Lock** keeps the preset in a MilkDrop 2 panel, and lets it go again.
- **Submenus of components** that depend on the tracks work in the menu of tracks. They used to give an error.

If you build it yourself, build the player and the worker (`tools/build-worker.sh`) together, as the protocol between them has changed.

For what came with 0.1.0, such as visualisations, scripted panels and themes, see [its notes](https://github.com/iotku/luvar1000/releases/tag/v0.1.0).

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
