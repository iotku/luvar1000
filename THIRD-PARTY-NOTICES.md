# Third-party notices

Used by the component worker for Wine (`worker/`), and by components compiled for Linux and the program that runs them
(`native/component/`). The player itself links none of it.

| What | Where | License |
|---|---|---|
| foobar2000 SDK 2.x, © Peter Pawlowski | `worker/sdk/foobar2000` | BSD-style, `worker/sdk/sdk-license.txt` |
| pfc, © Peter Pawlowski | `worker/sdk/pfc` | zlib-style, `worker/sdk/pfc/pfc-license.txt` |
| foobar-dsp-host, © 2026 Cody Williams | basis of `worker/main.cpp` | MIT, `worker/LICENSE.foobar-dsp-host` |
| foo_navidrome 1.56.0, © Santiago Rodriguez | `native/components/foo_navidrome/upstream`, its core as a native component; the parts for Linux are ours | MIT, `native/components/foo_navidrome/upstream/LICENSE`; in the Flatpak `foo_navidrome/LICENSE` beside this file |

The SDK copy is that of 2026-12-03 from https://www.foobar2000.org/downloads/SDK-2026-12-03.7z, whose SHA-256 is
`76c028ca824ef3ffd8f1339ea98c9cceebfce7f47aa5416ae0cdee7277e26150`. Left out are its libraries and other binaries, the
project files for Xcode, the samples, libPPUI and `helpers-mac`; line breaks are those of Unix, and the project files for
Visual Studio are those of an earlier version, adapted. What we changed in its sources is marked with `luvar:` and
collected in `worker/sdk/luvar.patch`, see `docs/sdk.md`. No ATL is needed, clang accepts all AVX functions, and it compiles
and works on Linux.

## In the Flatpak

The Flatpak also contains these, unmodified, as separate files unless noted:

| What | From | License |
|---|---|---|
| Wine | Flathub's `org.winehq.Wine`, whose sources are in its `org.winehq.Wine.Sources` extension | LGPL 2.1 or later |
| soxr 0.1.3 | https://downloads.sourceforge.net/project/soxr/ | LGPL 2.1 or later |
| QuickJS 2026-06-04, © 2017-2021 Fabrice Bellard and Charlie Gordon | https://bellard.org/quickjs/, part of the player's own program file. Its license is in `/app/share/licenses/quickjs` | MIT |
