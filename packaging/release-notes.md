An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## DSPs without Wine

These are built in, and marked *(Native)* in *Preferences > Playback > DSP Manager*:

- **An 18-band equalizer**, also in *View > DSP*. *Drag across bands* lets you draw a curve with the mouse.
- **A parametric equalizer** that loads the `ParametricEQ.txt` of [AutoEq](https://autoeq.app), for headphone corrections.
- **A resampler** with libsoxr. If your device lacks the rate you choose, audio is still converted only once.
- **Crossfader, skip silence, two limiters**, and conversions between mono, stereo and surround.

Your Windows components work as before, and can be mixed with these. Active DSPs are easier to drag: a row changes places once it covers half of its neighbour.

## Internet radio

*View > Internet radio* searches the stations of [radio-browser.info](https://www.radio-browser.info) by name, country, language and tag, and remembers those you add. What you search for, and which stations you play, goes to that service.

## Closer to what you know

- **Playback follows cursor** in the *Playback* menu, and **Always on top** in *View*. Under Wayland the latter needs KDE Plasma.
- **More playback options**: go on where you left off after a restart, stop after the current track, and keep the screen on while playing.
- **The list of components** shows names, versions and modules. Right-click for *About* and *Remove*.
- **The toolbar can be locked** and reset, by right-click.
- **The console** says much more about what goes on, which helps when something does not work.

ALSA's own resampler is no longer used for any device; the player converts instead, at better quality.

If you build from source, build the workers again with `tools/build-worker.sh`.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
