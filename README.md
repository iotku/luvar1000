<img src="packaging/icon.svg" width="64" align="right" alt="A teal fish with headphones">

# luvar1000

A native Linux music player for people who miss foobar2000: the same things in the same places,
bit-perfect output, and your existing Windows DSP and decoder components. [Website](https://iotku.pw/luvar1000/)

<p>
  <a href="docs/images/main-window.png"><img src="docs/images/main-window.png" width="49%" alt="The main window in light colours: library tree, playlist with ratings, spectrum and waveform seekbar"></a>
  <a href="docs/images/albums-dark.png"><img src="docs/images/albums-dark.png" width="49%" alt="Dark colours, albums grouped with their covers, ratings, and a larger spectrum"></a>
</p>

- Gapless playback through ALSA, PipeWire or JACK, untouched all the way to the DAC when nothing alters the sound
- An 18-band equalizer, a parametric one that loads AutoEq's headphone corrections, crossfader, limiter, SoX resampler and other DSPs of its own, and internet radio stations to search, built in
- Windows DSPs and decoders, 32-bit and 64-bit, in a separate Wine process that can crash without stopping the music
- Your [Navidrome](https://www.navidrome.org) server in the library, beside your own files, through
  foo_navidrome: see [below](#navidrome)
- Library, playlists, searches, title formatting, play counts and ratings, converter and file operations
- Layouts you can rearrange, light or dark, with playlists grouped by album if you like

## Why luvar1000?

**It runs foobar2000 components as they are.** Install the same `.fb2k-component` file you would on Windows, and use
its own settings. No port, no waiting for one.

![Windows components as panels: OpenLyrics beside the playlist, MilkDrop and AVS below it, and songs starred on a Navidrome server at the left](docs/images/components.webp)

*OpenLyrics, MilkDrop and AVS as panels of the main window, with a Navidrome server's starred songs in the album list.
The status bar shows that the output is bit-perfect.*

That matters because so much of what makes foobar2000 good is in its components. Many have been refined for years by
people who know their subject, and are still actively maintained. No single new player could match that work, and this
one does not try to: when the author of a component releases a new version, you can install it here the same day.

- **DSPs and decoders** work in playback and in the converter, also for formats that the player does not
  read by itself, such as Nintendo 64 music (`.miniusf`).
- **Whole music servers**: foo_navidrome puts one in the library beside your files, with covers and scrobbling.
- **A crash stays contained.** Components run in processes of their own, so the music and the player go on.
- **Wine is only for components.** The player is a native Linux program, with its own equalizers, resampler, crossfader and
  other DSPs, and direct bit-perfect output. The Flatpak includes Wine, so there is nothing to set up.
- **You already know it.** Menus, preferences and shortcuts are meant to be where you remember them.

### Why not just run foobar2000 in Wine?

Because then everything depends on Wine: the window, the sound, the library, the tray icon. It works for some people and
not for others, and a setup that works today can break with the next update of Wine or of the distribution. When it
does, you have no player.

This player uses Wine too, but **keeps it contained**. It only does what nothing else can, which is to run the components,
in the background and in processes of their own. The window, playback, library and sound output never touch it.

- **Easy to install**: one `flatpak install`. The Wine prefix for components is made automatically, and is separate from
  your own `~/.wine`, so neither can break the other.
- **It does not change under you**: the Flatpak brings its own Wine, the same version on every distribution, and updating
  your system leaves it alone.
- **If Wine fails, the music does not**: a component that crashes is started again, and everything that needs no component
  plays on as if nothing had happened.
- **Sound goes straight to PipeWire, JACK or ALSA**, not through Wine's audio layer. The device can follow each file's sample
  rate, and the status bar tells whether the output is bit-perfect, and if not, why.
- **Desktop controls**: media keys, the player widget and the lock screen work through MPRIS, with title, cover and seeking.
- **A native tray icon and notifications**, native file dialogs, and the player's own window runs on Wayland without XWayland.
- **No components, no Wine**: it is not even started then.

### What about fooyin?

[fooyin](https://github.com/fooyin/fooyin) is another good native player, with plugins and scripting of its own.
The difference is the components: if you have some that you would miss, this player is for you.

### What does not work

Not every component works. [This list](docs/components.md) says which were tried, and how far. Visualisations and
other panels can be part of the layout. If one that you rely on fails, [open an issue](https://github.com/iotku/luvar1000/issues).

It is young and developed quickly. Themes of the default interface (`.fth`) and layouts of Columns UI (`.fcl`) can be imported, but not every part of them [is taken over](docs/interface.md#themes-of-the-originals-default-interface).
[Scripted panels](docs/scripted-panels.md) are new, need QuickJS from 2025 or later when building (`tools/build-quickjs.sh` builds it where the system's is older), and were not tried with scripts by others.

This project is independent. It is not affiliated with, endorsed by, or derived from
foobar2000 or its author. That name is used here only to state compatibility.

## Installing

On x86-64 Linux with [Flatpak](https://flatpak.org/setup/), which many distributions already have:

    curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
    flatpak install --user ./io.github.iotku.luvar1000.flatpak

Then start it from the menu, or with `flatpak run io.github.iotku.luvar1000`. If it is not in the menu
yet, log out and in once.

- Wine and everything else is included. The first installation also gets the KDE runtime from
  Flathub, about 2 GB on disk, unless another program has brought it.
- Add Windows components under File > Preferences > Components.
- To update, run the same two commands again. Settings, playlists and components stay.
- To remove it: `flatpak uninstall --delete-data io.github.iotku.luvar1000` also deletes those.

All versions are under [Releases](https://github.com/iotku/luvar1000/releases). `docs/flatpak.md`
says what the sandbox allows and why.

## Navidrome

[foo_navidrome](https://github.com/santiagorod92/foo_navidrome), a separate project, is a component for
[Navidrome](https://www.navidrome.org) music servers. It comes with the player, compiled for Linux, and needs no Wine. Its author has nothing to do
with this version, so please [report problems here](https://github.com/iotku/luvar1000/issues) first. It does more than playback:

- The server's songs are in the album list, filters, searches and autoplaylists like local files, and
  looking through them does not wait for the server
- Covers from the server, in the player and in the desktop's player widget
- Scrobbling to the server, if you turn it on in the component's settings
- Its browser and lyrics as windows or panels, and its settings inside Preferences

To set it up:

1. Enter your server in *Preferences > Tools > Navidrome*, and press *Apply*. Until then it does nothing and takes no memory.
   The check mark in *Preferences > Components* turns it off again.
2. In *Preferences > Media Library > Library viewers*, select its viewer, press *Add to Media Library*,
   then *OK*.

The version for Windows works as well. If it is installed it stays in use: right-click it in *Preferences > Components*, *Version to use*, to change.
The native one takes over its settings.

`docs/interface.md` has more on [music servers](docs/interface.md#music-servers-in-the-library).

## Source

- `src/ui/` the graphical interface, described in `docs/interface.md`
- `src/bridge/` native client and crash recovery
- `src/core/` title formatting, searches and playlists, described in `docs/titleformat.md`,
  `docs/query.md` and `docs/playlists.md`
- `src/components/` installing and using Windows components
- `src/library/` the music library, described in `docs/library.md`
- `src/convert/` the converter, described in `docs/converter.md`
- `src/audio/` decoding, gapless playback and output, described in `docs/audio.md`
- `worker/` the Windows side, a separate CMake project
- `native/component/` components compiled for Linux, described in `docs/native-components.md` and, for authors, `docs/component-authors.md`
- `docs/sdk.md` our copy of the foobar2000 SDK, what we changed in it and how to update it
- `docs/bridge-protocol.md` wire format, `docs/bridge-findings.md` test results,
  `docs/components.md` the components that were tried

## Building on Linux

`nix develop` provides everything: compilers, xwin, and on x86-64 also Wine and a virtual
display. Without Nix, install CMake, Ninja, pkg-config, a C++20 compiler, and the
development files of Qt 6.4 or later, FFmpeg, alsa-lib, soxr, SQLite, TagLib, zlib and libdbus.
Those of PipeWire, JACK and [QuickJS](docs/scripted-panels.md#the-engine) are optional. The worker also needs clang-cl, lld, LLVM and xwin.

    nix develop
    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
    tools/build-worker.sh          # or: x64, x86, --clean

Without components for Windows, add `-DWINDOWS_COMPONENTS=OFF` to the first `cmake`. The player then never uses Wine and needs no worker.
It still has its own DSPs and decoders, and components for Linux such as Navidrome. `-DNATIVE_COMPONENTS=OFF` leaves those out, too.

`build-worker.sh` writes the worker, `shared.dll` and a test component to `worker/build/x64`
and `worker/build/Win32`. Its first run downloads the Microsoft C++ runtime and Windows SDK
(needs about 3 GB while unpacking, 1.1 GB afterwards) and asks you to accept Microsoft's license.
Those files must not be committed or redistributed. On Windows, `worker/build.ps1` does the
same job with Visual Studio.

### Building the Flatpak

    nix develop --command tools/build-worker.sh   # or without Nix, see above
    tools/build-flatpak.sh                        # needs flatpak and flatpak-builder

This makes `build-flatpak/io.github.iotku.luvar1000.flatpak`. Add `--install` to install it too.
See `docs/flatpak.md` for what the sandbox allows and why.

To start clean:

    cmake --fresh -S . -B build -G Ninja      # reset CMake, e.g. after "Does not match the generator"
    cmake --build build --clean-first         # recompile the native side
    tools/build-worker.sh --clean             # recompile the worker
    rm -rf ~/.local/share/luvar1000/wine      # recreate the Wine prefix
    rm -rf ~/.cache/luvar-xwin                # download the Microsoft SDK again

Start the player, or play something from the command line:

    build/luvar1000                                      # also takes files and folders
    build/luvar1000 --next                               # asks the running player; --help shows what else
    build/luvar-play song.flac another.flac              # through the sound server
    build/luvar-play --list-devices
    build/luvar-play -d jack song.flac
    build/luvar-play -d hw:CARD=DAC,DEV=0 song.flac      # straight to the device, bit-perfect
    build/luvar-play -d hw:CARD=DAC,DEV=0 --dsd song.dsf         # DSD, not converted
    build/luvar-play album.cue                           # --track N for one of its tracks
    build/luvar-play --replaygain album *.flac
    build/luvar-convert -f opus -o ~/Phone -p '%artist%/%album%/%tracknumber%. %title%' album.cue *.flac
    build/luvar-library add ~/Music                      # then: scan, search, folders, remove
    build/luvar-library search 'artist HAS bach SORT BY %date%'
    build/luvar-library tag artist='New name' song.flac    # and: tags song.flac
    build/luvar-library move ~/Music '%album artist%/%album%/%tracknumber%. %title%' 'genre IS jazz'   # shows; --go does it
    build/luvar-library play 'genre IS jazz' | xargs -o -d '\n' build/luvar-play

`--dsd` sends DSD as it is: raw if the device takes that, else as DoP, which DACs that do not support it play as noise.
`--dop` always sends DoP.

Test the result under Wine:

    xvfb-run -a build/wine-test worker/build/x64 worker/build/Win32
    xvfb-run -a build/wine-test worker/build/Win32 worker/build/x64

Try a component:

    build/bridge-cli --worker wine worker/build/x64/luvar-worker64.exe -- run in.wav out.wav component.dll
    build/bridge-cli --worker wine worker/build/x64/luvar-worker64.exe -- decode component.dll song.ext out.wav
    build/bridge-cli --worker wine worker/build/x64/luvar-worker64.exe -- decode component.dll song.dsf out.wav dsd   # DoP, not converted

Or install it in the player, under *Preferences > Components*. Components run in their own Wine prefix, `~/.local/share/luvar1000/wine`. Your `~/.wine`,
`WINEPREFIX` and `WINEARCH` are not used. Set `LUVAR_WINEPREFIX` to use another place.

Licensed under MIT. See `THIRD-PARTY-NOTICES.md` for the worker's dependencies.

## Contributing

Issues and pull requests are welcome. AI may help to write them, but the discussion that follows is between people:
see [CONTRIBUTING.md](CONTRIBUTING.md).

## Support

I'm an underemployed software engineer, and I work on luvar1000 in my own time. If you'd like to help cover expenses,
donations are appreciated at [ko-fi.com/iotku](https://ko-fi.com/iotku). They are strictly optional: the player is free,
and nothing in it depends on them.
