# Components compiled for Linux

*In work on the branch `native-components`; nothing of it is in a release.*

A foobar2000 component can be compiled for Linux from its own source with the foobar2000 SDK, and then needs no Wine. What it
does with music carries over: decoders, DSPs, library folders on servers, tags, covers, commands, playlists. Windows made with
Win32 do not. A component describes them instead, and the player draws them.

    player ── bridge protocol ─┬─ wine luvar-worker64.exe ── foo_x.dll
                               └─ luvar-host ─────────────── foo_x.so

- **`luvar-host`** loads the component in a process of its own, as the worker does under Wine, and speaks the
  [same protocol](bridge-protocol.md). Both are built from the same files in `worker/`; what differs between Windows and
  Linux is behind `worker/platform.h`.
- **The SDK** is in `worker/sdk`. A component is a `.so` that exports `foobar2000_get_interface` and nothing else.
  `add_component(foo_x a.cpp b.cpp)` in CMake makes one, see `native/component/CMakeLists.txt`.
- **Windows** are services in [`luvar_ui.h`](../native/component/luvar_ui.h): pages of settings, trees, and text such as lyrics.
  They reach the player as `Described`, `ViewInput` and `ViewEvent` in `src/bridge/protocol.h`.
- **The network** is the player's: `http_client` of the SDK asks it, so proxy, certificates and passwords are the same.

Components that come with the player are in `native/components/`, each in its folder with a `CMakeLists.txt`. For authors of others: [Your component on Linux](component-authors.md).

## Those that come with the player

- They are in the list of components as "(Native)", and **rest** until their settings are applied for the first time: nothing is started
  for them, and menus do not have them.
- If the version for Windows is installed, that one stays in use. *Preferences > Components*, right-click, *Version to use* changes
  it. Only one of the two runs, or each song would be counted twice.
- The first time the native one is used, it **takes over the settings** of the version for Windows (`src/components/take_over.cpp`):
  they are copied into `component-settings/native.config`, and folders of Wine's drives become those of Linux. The version for
  Windows keeps its own, so changing back loses nothing; what is set in one afterwards does not reach the other.
- The pages of a native `foo_` component and its *About* ask for **problems to be reported to us first**, as its author neither made nor tested
  this version.
- Addresses such as `navidrome://...` are the same in both, so playlists and the library stay as they are.

## In the player

| Described | Where it is |
|---|---|
| Page | *Preferences*, at its place in the tree. *Apply* saves, and other workers of the component start anew with it |
| Tree | *Library* menu, and as a panel in the layout |
| Text | *View* menu, and as a panel in the layout. It follows the position of what plays, and a click goes there |
| Dialog | In front of the window that is in use. Its worker stays until it is closed |

`src/ui/described_panel.cpp` and `ComponentPage` have the worker, `src/ui/described_*.cpp` the widgets. A tree and a text share the
worker that is told what is played; a page has one of its own, as under Wine.

## Tests

- `native.*`: the component in `worker/fixture`, unchanged, with the checks of the Wine worker.
- `ui.described_*`: the windows, with a made-up component.
- `navidrome.player`: the player with the real foo_navidrome and a made-up server.
- `tests/navidrome_test.py run` and `compare`: the same component natively and under Wine, compared. Needs the version for Windows.
