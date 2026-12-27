An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## New

- **Components ask before they change tags.** A window lists the files, the tags and the new values, and nothing is written until you allow it: once, always, not now or never. The last answers can be changed under *Preferences > Components*, in the right-click menu of the component. This covers changes that a component asks the player to make, which is the usual way.
- **DSP presets**: "Off" is always there, for no DSPs at all. The page *DSP Manager* now follows the switcher in the toolbar, which is locked while bit-perfect output is attempted.
- **The properties panel** writes changed tags only when you press *Apply*, no longer at once.
- **The title bar** shows the version.

## Fixed

- **A sound card "(not found now)" under PipeWire**, after it had been used directly through ALSA. PipeWire gives it another number each time it comes back, and the player only knew the old one.
- **The switchers in the toolbar** could get stuck: they no longer opened, nor showed what was chosen elsewhere.
- **OpenLyrics**: Japanese, Chinese and Korean are shown if there are fonts for them, *Preferences* in its menu opens its page, and its external window is no longer white. That window begins with the next track, and its background cannot be see-through.
- **Windows that a component opens over its page** in the preferences, such as the choice of a font, appear on the screen where the player is.
- **Changing tags** no longer changes the creation date of a file, only the date of its last change. The exception is a file that is in use, such as the track that plays, if the new tags need more room than there is.

## Better

- **Less memory for components.** Each has a process of its own, which now only loads what the component uses. In one test OpenLyrics took 50 MB instead of 169 MB.

If you build it yourself, build the player and the worker (`tools/build-worker.sh`) together, as the protocol between them has changed.

For what came before, see the notes of [0.1.2](https://github.com/iotku/luvar1000/releases/tag/v0.1.2), with lyrics and imported themes, and [0.1.1](https://github.com/iotku/luvar1000/releases/tag/v0.1.1).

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
