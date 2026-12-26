<img src="packaging/icon.svg" width="112" align="right" alt="A teal fish with headphones">

# luvar1000

A native Linux music player for people who miss foobar2000: the same things in the same places,
bit-perfect output, and your existing Windows DSP and decoder components.

![The main window: library tree, playlist and spectrum](docs/images/main-window.png)

- Gapless playback through ALSA, PipeWire or JACK, untouched all the way to the DAC when nothing alters the sound
- An 18-band equalizer, a parametric one that loads AutoEq's headphone corrections, crossfader, limiter, SoX resampler and other DSPs of its own, and internet radio stations to search, built in
- Windows DSPs and decoders, 32-bit and 64-bit, in a separate Wine process that can crash without stopping the music
- Your [Navidrome](https://www.navidrome.org) server in the library, beside your own files, through
  foo_navidrome: see [below](#navidrome)
- Library, playlists, searches, title formatting, converter and file operations
- Layouts you can rearrange, light or dark, with playlists grouped by album if you like

![Dark colours, albums grouped with their covers, and a larger spectrum](docs/images/albums-dark.png)

### How is this different from fooyin?

[fooyin](https://github.com/fooyin/fooyin) is a customisable player with its own plugins and scripting. It is
further along, and does things that this does not, such as playing audio CDs. If you do not need
foobar2000 components, look at it first.

This one is for keeping what you already use. **It runs Windows foobar2000 components as they are**: you install
the same `.fb2k-component` file, and use its own settings.

- DSPs and decoders work in playback and in the converter, also those that nobody has ported to Linux.
- Components such as foo_navidrome can also bring a music server into the library, with covers and scrobbling.
- They need Wine, which the Flatpak includes. The player itself is a native Linux program and runs without it.
- Not everything works: components that add panels to the main window do not, and others may not either.

Menus, preferences and shortcuts are meant to be where you remember them, too.

It is in early development. Importing layouts and scripted panels is planned, but not there yet.
The music and covers in the pictures are made up.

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

[foo_navidrome](https://github.com/santiagorod92/foo_navidrome), a separate project, is a Windows component for
[Navidrome](https://www.navidrome.org) music servers. It runs here with more than playback:

- The server's songs are in the album list, filters, searches and autoplaylists like local files, and
  looking through them does not wait for the server
- Covers from the server, in the player and in the desktop's player widget
- Scrobbling to the server, if you turn it on in the component's settings
- Its browser, and its settings inside Preferences, also under Wayland

To set it up:

1. Install the component under *Preferences > Components*.
2. Enter your server in *Preferences > Tools > Navidrome*.
3. In *Preferences > Media Library > Library viewers*, select its viewer, press *Add to Media Library*,
   then *OK*.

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
- `docs/bridge-protocol.md` wire format, `docs/bridge-findings.md` test results

## Building on Linux

`nix develop` provides everything: compilers, xwin, and on x86-64 also Wine and a virtual
display. Without Nix, install CMake, Ninja, pkg-config, a C++20 compiler, and the
development files of Qt 6.4 or later, FFmpeg, alsa-lib, soxr, SQLite, TagLib, zlib and libdbus.
Those of PipeWire and JACK are optional. The worker also needs clang-cl, lld, LLVM and xwin.

    nix develop
    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
    tools/build-worker.sh          # or: x64, x86, --clean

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
    build/luvar-play song.flac another.flac              # through the sound server
    build/luvar-play --list-devices
    build/luvar-play -d jack song.flac
    build/luvar-play -d hw:CARD=DAC,DEV=0 song.flac      # straight to the device, bit-perfect
    build/luvar-play -d hw:CARD=DAC,DEV=0 --worker "wine worker/build/x64/luvar-worker64.exe" --decoder component.dll --dsd song.dsf
    build/luvar-play album.cue                           # --track N for one of its tracks
    build/luvar-play --replaygain album *.flac
    build/luvar-convert -f opus -o ~/Phone -p '%artist%/%album%/%tracknumber%. %title%' album.cue *.flac
    build/luvar-library add ~/Music                      # then: scan, search, folders, remove
    build/luvar-library search 'artist HAS bach SORT BY %date%'
    build/luvar-library tag artist='New name' song.flac    # and: tags song.flac
    build/luvar-library move ~/Music '%album artist%/%album%/%tracknumber%. %title%' 'genre IS jazz'   # shows; --go does it
    build/luvar-library play 'genre IS jazz' | xargs -o -d '\n' build/luvar-play

`--dsd` sends DSD as DoP. Use it only with a DAC that supports DoP; others play it as noise.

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
