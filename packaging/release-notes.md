An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

Updating is recommended: earlier versions could damage a file if the disk was full while its tags were saved.

## Fixed

- **Tags**:
  - With a full disk, adding a cover or longer tags to an MP3, FLAC or Ogg file cut off the end of the song, and was reported as done. Now there is an error, and the file stays as it was.
  - Some old fields in the tags of MP3 files (ID3v2.3), such as those for volume adjustment, are no longer dropped when other tags are changed.
- **Layout**: it is saved, too, when you log out, or end the player with Ctrl+C in a terminal.
- **Crashes**: some rare ones are gone, such as when a sound device is unplugged during a fade, when a radio station cannot be reached again, or when the layout changes while a menu is open.
- **PipeWire**: the player no longer stays muted after you unmute it in the system's mixer.
- **Components**:
  - The settings of some older ones are no longer lost when two of them save theirs.
  - With Wine 10, some no longer freeze for 10 seconds when they ask what is in a playlist.
  - If one fails to update, its old version comes back.

What is known of components is in the [list of tested components](https://github.com/iotku/luvar1000/blob/main/docs/components.md).

If you build it yourself, build the worker again, too, with `tools/build-worker.sh`. Some of the fixes are in it.

For what came before, see the notes of [0.1.8](https://github.com/iotku/luvar1000/releases/tag/v0.1.8), with videos of visualisations and more for the converter.

## Known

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
