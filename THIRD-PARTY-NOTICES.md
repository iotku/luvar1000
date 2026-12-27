# Third-party notices

Used by the Windows component worker (`worker/`) only. The native player links none of it.

| What | Where | License |
|---|---|---|
| foobar2000 SDK 2.x, © 2002-2025 Peter Pawlowski | `worker/sdk/foobar2000` | BSD-style, `worker/sdk/sdk-license.txt` |
| pfc, © 2002-2024 Peter Pawlowski | `worker/sdk/pfc` | zlib-style, `worker/sdk/pfc/pfc-license.txt` |
| foobar-dsp-host, © 2026 Cody Williams | basis of `worker/main.cpp` | MIT, `worker/LICENSE.foobar-dsp-host` |

The SDK copy comes from `foobar-dsp-host` commit `bb4456b66b3673a7cdeb18cd1a3a570f232706bc`,
which carries one change: `shared/filedialogs_vista.cpp` no longer needs ATL. We made one
more: `pfc/audio_math.cpp` marks its AVX and SSE4.1 functions so that clang accepts them.
Only the folders the worker needs are included.

## In the Flatpak

The Flatpak also contains these, unmodified, as separate files unless noted:

| What | From | License |
|---|---|---|
| Wine | Flathub's `org.winehq.Wine`, whose sources are in its `org.winehq.Wine.Sources` extension | LGPL 2.1 or later |
| soxr 0.1.3 | https://downloads.sourceforge.net/project/soxr/ | LGPL 2.1 or later |
| QuickJS 2026-06-04, © 2017-2021 Fabrice Bellard and Charlie Gordon | https://bellard.org/quickjs/, part of the player's own program file. Its license is in `/app/share/licenses/quickjs` | MIT |
