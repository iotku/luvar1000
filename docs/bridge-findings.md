# Bridge findings (M0)

## Status against the pass criteria, 2026-12-23

| Check | Status |
|---|---|
| Reference gain DSP bit-exact | **Passed** with the prebuilt v1 worker; our worker not built yet |
| Real DSPs, 3 of 5 | Not tested: needs component files |
| Resampler rate and duration | Client passes against a fake worker; not tested under Wine |
| 4-DSP chain at 10x real time | Not tested on real hardware |
| Dialog while audio continues | Client passes against a fake worker; not tested under Wine |
| Crash and recovery | Crash detection passed under Wine; bypass and restart pass against a fake worker |
| 32-bit component | Not tested |
| Decoder spike | Not started |

## What was measured

Prebuilt `foobar-dsp-host` v0.1.0 (x64, protocol v1) with its reference component, in
Debian 13 with Wine 10.0, amd64 emulated by Rosetta on an arm64 Mac:

- Two gain stages gave exactly x0.25 on 4096 frames of float noise.
- 192 kHz stereo, two stages: 132x real time. Per 4096-frame block: median 0.12 ms,
  p99 0.83 ms, max 0.99 ms. Emulated, so only a rough guide.
- Killing the worker closed the pipe, and the parent saw it (time not measured).
- The first start took 22.7 s, including creating a new Wine prefix. The player must create the prefix ahead
  of time and show progress, not do it when playback starts.

Our client, against `tests/fake_worker.cpp`: all six tests pass in release and
with address and undefined-behaviour sanitizers on emulated amd64, and with the thread
sanitizer on native arm64 (repeated five times).

## Facts that shaped the design

- 64-bit components process `double` samples and 32-bit ones `float`, so the wire format is
  f64. Protocol v1 sends f32, which would lose bits from 32-bit integer sources.
- Protocol v1 replies omit the output sample rate and layout, and its config dialog
  blocks audio. Version 2 fixes both.
- 32-bit Wine does not start correctly under Rosetta, so x86 components can only be tested
  on real x86-64 hardware or CI.

## Known gaps

- `worker/` and `tests/wine_test.cpp`'s run against it are **unproven**: the worker needs MSVC
  and has never been compiled.
- Components get no track information, so DSPs that read tags of the playing track
  will not work yet.
- Component settings stored outside presets are lost when the worker exits.
