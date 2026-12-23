# luvar1000

A native Linux music player, in early development. So far only the component bridge
exists: it runs Windows audio components in a separate Wine process and streams audio
through them.

This project is independent. It is not affiliated with, endorsed by, or derived from
foobar2000 or its author. That name is used here only to state compatibility.

- `src/bridge/` native client and crash recovery
- `worker/` the Windows side, built with `worker/build.ps1`
- `docs/bridge-protocol.md` wire format, `docs/bridge-findings.md` test results

Build and test (Linux):

    cmake -S . -B build && cmake --build build && ctest --test-dir build

Try a component:

    build/bridge-cli --worker wine worker/build/x64/luvar-worker64.exe -- run in.wav out.wav component.dll

Licensed under MIT. See `THIRD-PARTY-NOTICES.md` for the worker's dependencies.
