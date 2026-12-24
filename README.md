# luvar1000

A native Linux music player, in early development. So far only the component bridge
exists: it runs Windows audio components in a separate Wine process and streams audio
through them.

This project is independent. It is not affiliated with, endorsed by, or derived from
foobar2000 or its author. That name is used here only to state compatibility.

- `src/bridge/` native client and crash recovery
- `worker/` the Windows side, a separate CMake project
- `docs/bridge-protocol.md` wire format, `docs/bridge-findings.md` test results

## Building on Linux

`nix develop` provides everything: compilers, xwin, and on x86-64 also Wine and a virtual
display. Without Nix, install CMake, Ninja, a C++20 compiler, clang-cl, lld, LLVM and xwin.

    nix develop
    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
    tools/build-worker.sh          # or: x64, x86, --clean

`build-worker.sh` writes the worker, `shared.dll` and a test component to `worker/build/x64`
and `worker/build/Win32`. Its first run downloads the Microsoft C++ runtime and Windows SDK
(needs about 3 GB while unpacking, 1.1 GB afterwards) and asks you to accept Microsoft's license.
Those files must not be committed or redistributed. On Windows, `worker/build.ps1` does the
same job with Visual Studio.

Test the result under Wine:

    xvfb-run -a build/wine-test worker/build/x64 worker/build/Win32
    xvfb-run -a build/wine-test worker/build/Win32 worker/build/x64

Try a component:

    build/bridge-cli --worker wine worker/build/x64/luvar-worker64.exe -- run in.wav out.wav component.dll

Components run in their own Wine prefix, `~/.local/share/luvar1000/wine`. Your `~/.wine`,
`WINEPREFIX` and `WINEARCH` are not used. Set `LUVAR_WINEPREFIX` to use another place, and
delete the prefix to start afresh.

Licensed under MIT. See `THIRD-PARTY-NOTICES.md` for the worker's dependencies.
