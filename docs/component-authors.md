# Your component on Linux, without Wine

*This is new, and only on the branch `native-components`. Until a release has it, things may still change.*

Most components run in this player under Wine as they are, and nothing has to be done for that. If you have the source of one, you can
also compile it for Linux, with the same foobar2000 SDK. It then starts faster, takes less memory, and works on ARM.
It stays yours: in your repository, under your license.

## What carries over

| Part | Work |
|---|---|
| Decoders, DSPs, tag readers, services such as a scrobbler | Mostly none but what GCC or Clang finds |
| Settings in `cfg_var` and `advconfig` | None. Advanced settings appear in *Preferences > Advanced* |
| `http_client`, `playback_control`, `playlist_manager`, `metadb`, title formatting, menus of tracks | None |
| Settings pages and dialogs made with Win32, WTL or ATL | Described anew, see *Windows* |
| Lists and trees, such as a browser for a server | Described anew |
| Panels that draw themselves, visualisations, DirectX | Not possible. They stay with Wine |

## Start

You need CMake 3.22, GCC 13 or newer, and the source of this player, for the SDK and `native/component`.

```
cp -r luvar1000/native/component/example foo_dsp_mine
cd foo_dsp_mine
cmake -B build -DLUVAR1000=/path/to/luvar1000
cmake --build build --target foo_dsp_example-package
```

`build/foo_dsp_example.fb2k-component` is the file to install, under *Preferences > Components*. The example is a DSP with a dialog, in one
file. For a component of your own:

```cmake
add_component(foo_mine main.cpp decoder.cpp)
target_link_libraries(foo_mine PRIVATE something)
add_component_package(foo_mine release/foo_mine.fb2k-component)
```

The last line takes along what is in your package for Windows or the Mac, so that one file serves all systems:

    foo_mine.dll                  Windows, 32 bits
    x64/foo_mine.dll              Windows, 64 bits
    mac/foo_mine.component        macOS
    linux-x86_64/foo_mine.so      Linux
    linux-aarch64/foo_mine.so     Linux on ARM, if you build it there

If a file has both, the player uses the one for Windows until the user picks *Version to use > Native, without Wine* in the list
of components. Settings are not taken over between the two.

## What compilers find

- Include `<SDK/foobar2000.h>` and single files of `<helpers/...>`. `foobar2000+atl.h` has no ATL here, and there is no libPPUI.
- `#ifdef _WIN32` around what is for Windows. What is not Windows is not always a Mac: ask for `__APPLE__` or `__linux__`.
- Names of files: small and capital letters differ, and folders are separated by `/`. Paths and all texts are UTF-8.
- `#include <sdk\cfg_var.h>` needs `/`, and the same letters as the file: `<SDK/cfg_var.h>`. This was the most frequent change in a
  component we tried.
- `wchar_t` has 4 bytes, `long` has 8.
- A `static const` member whose address is taken needs `constexpr`. Names such as `M_PI` are macros.
- If settings are made with the `cfg_var` from before foobar2000 2.0 (`get_data_raw()`, or `cfg_string::get_ptr()`):
  `target_compile_definitions(foo_mine PRIVATE LUVAR_CFG_VAR_LEGACY)`.
- Texts that are not UTF-8, such as Shift-JIS in old formats, go through `iconv`.
- A component exports nothing but its entry point; `add_component` sees to that. Do not rely on finding symbols of another component.
- Link libraries of your own into it. Only the C and C++ libraries are sure to be there. Build on a system no newer than
  Ubuntu 24.04, so that it also loads in the Flatpak.

## Windows

`#include <luvar_ui.h>`. A component says what is in a window, and the player draws it in its own colours. There are no window handles.

| Service | For |
|---|---|
| `luvar::page` | A page of the preferences: text, password, number, switch, choice, list, button, table |
| `luvar::player_windows::show_dialog` | A dialog with the same parts, also for the settings of a DSP (`show_config_popup`) |
| `luvar::tree` | Rows that are loaded when somebody opens them, with a search, a menu, and dragging tracks out |
| `luvar::text_panel` | Lines that may have times, such as lyrics |

The header explains each. Examples: `native/component/example` for a dialog, `native/components/foo_navidrome/linux` for all of them.

## What differs from foobar2000

- A component runs in a process of its own, and is started again after a crash. It may run more than once at a time: for playback,
  while the library is read, and for a page of the preferences. Settings are shared and saved when a page is applied.
- Only `luvar_ui.h` shows windows. `popup_message` is shown by the player; the clipboard and dialogs for files are not available.
- These services are missing: `contextmenu_manager`, `mainmenu_manager`, `playlist_incoming_item_filter`, `search_index_manager`,
  `library_search_ui`, `fileDialog`, `imageLoader`, `imageViewer`, `replaygain_scanner`, `resampler_manager` and `progress_meter`. Autoplaylists are
  refused, and `library_manager` knows whether a track is in a folder of the library, and does not list the library. `X::get()` of a service that is missing ends the process, as in foobar2000; `X::tryGet()` does not.
- Commands of the main menu are only reached if they are under *View > Visualisations*.

## Two examples

Both were compiled and tried here by us, not by their authors, and are not part of the player. They are not in this repository.

| | Changes to existing files | New |
|---|---|---|
| A scrobbler, [foo_listenbrainz2](https://github.com/phw/foo_listenbrainz2) | 7 lines: `#ifdef _WIN32` around its page and ATL, one `#include` | Its page, 90 lines |
| A decoder, [foo_input_pmd](https://github.com/stuerp/foo_input_pmd), 15,000 lines | 35 lines: 34 names in `#include`, one `constexpr` | Its page, 72 lines, and 141 for the few functions of Windows that it reads files and names with |

## Trying it

`luvar-host` is the program that runs it. To see what it says, start the player in a terminal. To try one without the player:

```
build/bridge-cli --worker build/native/component/luvar-host -- run in.wav out.wav foo_dsp_mine.so
build/bridge-cli --worker build/native/component/luvar-host -- decode foo_input_mine.so song.ext out.wav
```

If something of the SDK is missing that you need, please open an issue with the name of the service.
