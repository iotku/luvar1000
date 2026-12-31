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

Components that come with the player are in `native/components/`, each in its folder with a `CMakeLists.txt`.
