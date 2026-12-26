# DSPs and decoders of our own

Each lives in a folder of its own, `native/dsp/NAME/` or `native/decoder/NAME/`, and is found by CMake. Adding one
changes **no other file**, so any number of them can be written at the same time, by people or agents, and merged
without conflicts.

    tools/new-native.sh dsp stereo-width        # or: decoder NAME; starts from native/template
    cmake -S native -B build-native -DONLY=stereo-width
    cmake --build build-native
    ctest --test-dir build-native --output-on-failure

This needs a C++20 compiler and CMake, but neither Qt, FFmpeg nor the rest of the player, and takes seconds. Use a build
folder for each plugin if several are worked on in the same checkout.

## What is in a folder

| File | |
|---|---|
| `plugin.cpp` | `LUVAR_DSP(stereo_width) { return {...}; }`, or `LUVAR_DECODER`: the folder's name with `_` for `-` |
| `test.cpp` | Must be there. Defines `ownTests()`, with the helpers in `native/sdk/check.h` |
| other `.cpp`, `.h` | Optional. All but `test.cpp` are built |
| `plugin.cmake` | Only if it needs a library: `target_link_libraries(${PLUGIN} PRIVATE ...)` |

`native/sdk/native.h` is all that a plugin sees of the player. The player does the rest: the lists, *About*, the
settings window, saving, chains with Windows components, and the converter.

## Rules

- Everything but the `LUVAR_...` function is in an anonymous namespace, or in one with the plugin's name if there are
  several files. All plugins end up in one program.
- The folder's name and the `id` of each setting are in the settings of users. They never change.
- `about` names the authors and license of what it builds upon. No code under the GPL, and other people's code only with
  its notice in `THIRD-PARTY-NOTICES.md`. LGPL libraries are only linked dynamically.
- A new library also has to be in `flake.nix`, the README, CI and the Flatpak. Avoid it if you can. This is the one case in
  which a plugin touches files outside of its folder.

## DSPs

- `process()` gets chunks of any size, and must give the same whatever their size is. The rate or the number of channels can change
  between any two of them. Samples are `double`, and may be beyond -1..1.
- What is held back is given in `latency`, in seconds, and comes out with `kFlush`. The position that is shown depends on
  it. `kEndOfTrack` says that a track ended; the next one may follow without a gap, so do not cut anything there. If more or less
  audio comes out than went in, set `keepsLength = false`.
- `reset()` forgets the audio, not the settings.
- `set()` comes from another thread while `process()` runs. Use a mutex or atomics, and avoid clicks.
- With settings that do nothing, not a bit of the audio should change.
- `problem()` says what is wrong with a text. The window shows it, and such settings never reach the DSP.

## Decoders

- The end of a file's name decides who plays it: a Windows component if one is installed for it, then a decoder from here,
  then FFmpeg.
- `open()` throws `audio::Error` for what it cannot play. `info()` is complete from the start, with `mask` from
  `audio::defaultMask()` unless the file says more, and `bits` 0 for formats that are not made of integers.
- `seek()` is exact to the sample, also after the end.
- Files come from anywhere: check every size and offset. `checkDecoder()` tries 300 damaged copies of a test file.

## What is checked for all of them

Names and settings; settings that make no sense; each number at both of its ends; the same result in one piece and in
many, and after `reset()`; that no audio is lost and latency is right; changes of rate and channels; settings changed
from another thread. For decoders, `checkDecoder()` compares all samples and seeking. Run it with `-DSANITIZE=ON` and `-DSANITIZE_THREAD=ON`
as well. CI does all of this with the player.

## For an agent that writes one

> Write the native DSP (or decoder) NAME as docs/native-plugins.md says. Start with `tools/new-native.sh`, change only
> files in its folder, and build only it, in a build folder of its own. It is done when its tests pass, also with
> `-DSANITIZE=ON`, and `test.cpp` checks what it is for against values that do not come from its own code.

The older ones (`src/audio/equalizer.cpp`, `resampler_dsp.cpp` and `standard_dsps.cpp`) are still part of the player.
