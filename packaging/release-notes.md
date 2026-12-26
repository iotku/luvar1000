An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Sound through PipeWire

- **Tracks play from their very beginning.** About the first 23 ms were often lost, at the start and after seeking, when the file's rate was not the one PipeWire ran at.
- **A device chosen by name works** with PipeWire 1.6, where playback could fail with "defined target not found".

## More components work

- **MIDI files play** with [foo_midi](https://github.com/stuerp/foo_midi).
- **foo_input_dsd converts DSD to 48, 96 and 192 kHz**, too. It used to stop there.
- **Changed settings of a decoder are heard at once**, in the track that plays. Internet radio is left alone until you start it again.
- There is now a [list of components that were tried](https://github.com/iotku/luvar1000/blob/main/docs/components.md), and how far.

## Fading, and bit-perfect output

Both are under *Preferences > Playback > Output*:

- **Fading** when pausing, stopping, seeking and changing tracks, with times you can set. Short fades are on at first, so that these no longer cut off.
- **Try to force bit-perfect output** turns off DSPs, ReplayGain, fading and the volume slider, and asks PipeWire for the device alone. **Turn your amplifier down first**: the slider then has no effect.

## Smaller things

- **Files that cannot be read stay in the playlist**, and are read again when you play them.
- **Your place in a track is kept** when you close the window, if you have it go on after a restart.
- **The icon's menu has *Now Playing***.
- Messages at the bottom no longer overlap other text.

If you build from source, build the workers again with `tools/build-worker.sh`.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
