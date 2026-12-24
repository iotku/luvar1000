# Bridge findings (M0)

## Status against the pass criteria, 2026-12-23

"CI" is GitHub's x86-64 Ubuntu 24.04 runner, using Debian 13 with Wine 10.0 in a container.
"Mac" is the same container under Rosetta emulation, so its timings are only a rough guide.
"VM" is Ubuntu 26.04 on x86-64 with 2 virtual cores, using Wine 11.0 from `nix develop` and
the worker built by `tools/build-worker.sh` (clang-cl). CI's worker is built by Visual Studio.

| Check | Status |
|---|---|
| Gain DSP bit-exact | **Passed**, 64-bit and 32-bit (CI) |
| Real DSPs, at least 3 of 5 | **Passed for the 3 supplied**, 64-bit (Mac, VM) and 32-bit (VM): Dehum, Declick, Crossmix. Presets survive a new process for Dehum and Declick; not checked for Crossmix |
| Resampler rate and duration | **Passed** with the half-rate fixture (CI). No real resampler tried |
| 4-DSP chain at 10x real time | **Passed** with light fixture DSPs: 142x 64-bit, 133x 32-bit (CI); 35x and 38x (VM) |
| Dialog while audio continues | **Passed** with the fixture (CI). All three real dialogs open and draw correctly (Mac) |
| Crash and recovery | **Passed**: bypassed, then replaced in under 0.1 s (CI), 2-4 s (VM) |
| 32-bit component | **Passed** with the fixture (CI, VM) and the 3 real components (VM) |
| Decoder | **Passed** with the test decoder, 64-bit and 32-bit (VM): exact samples, tags, subsongs, seeking, damaged files. No real decoder component tried |

## Real components (64-bit, 44.1 kHz stereo, default settings)

| Component | Evidence that it works | Speed: Mac 64 / VM 64 / VM 32 | Audio held back |
|---|---|---|---|
| Dehum 1.1.3 | 50 Hz hum fell from -20.0 to -70.5 dB; 1 kHz tone unchanged | 36x / 87x / 82x | 0 s |
| Declick 1.1.4 | Mean click step fell from 0.699 to 0.015; tones unchanged | 18x / 16x / 13x | up to 7.2 s |
| Crossmix | A 20 s fade-out and a 40 s fade-in came out as 50.55 s instead of 60 s | 127x / 106x / 146x | up to 40 s |
| All three chained | Hum and clicks both removed | 16x / 14x / 13x | up to 12 s in a 12 s file |

32-bit and 64-bit gave the same measurements. The VM runs used one track, so Crossmix only had
to pass audio through there; its mixing was tested on the Mac, 64-bit only.

Declick's slowest single block took up to 202 ms, against 93 ms of audio in the block.

Crossmix mixes only the parts of a track end or start below its threshold (-35 dBFS), and only
if the next track fills its 30 s buffer. Shorter or loud-ended tracks pass through unmixed.

The component files are not in this repository and must not be added to it.

## Decoders

- A component opens files through the player, so the worker provides a read-only `file://` file
  system. Opening for writing is refused: the player will edit tags itself.
- 60 s of 48 kHz stereo decoded in 0.22 s on the VM with a trivial decoder. That is the cost of
  the bridge alone, about 270x real time.
- Decoding has its own thread, so it does not hold up the DSP chain. A decoder that crashes
  still ends the whole worker. The player should use one worker for decoding and another for DSPs.
- 32-bit components work in `float`, so 32-bit integer files lose their lowest bits there.
- Names with `? * " < > |` work through our file system, but not in components that open files
  themselves. Names with a backslash or invalid UTF-8 do not work at all.
- Run with `LUVAR_TRACE_SERVICES=1` to list what a component asked the player for and did not get.

## Consequences for the player

- DSPs can hold tens of seconds of audio. The playback position must subtract the reported
  latency, seeking must reset the chain, and a crash loses whatever was held.
- One block can take longer than it lasts, so the buffer after the DSP chain must hold well
  over 200 ms. Never run the chain close to the output callback.
- Creating a Wine prefix takes 4-5 s on CI, 16-23 s on the Mac and up to 37 s on the VM. Do it during setup with
  progress shown, not when playback starts.
- The user's `~/.wine` may be 32-bit only, which cannot run 64-bit components. The worker
  therefore uses its own prefix and ignores `WINEPREFIX` and `WINEARCH`.
- Stopping Wine while it creates a prefix leaves 32-bit support broken until the prefix is
  deleted. The start timeout is 3 minutes for that reason.
- Starting the worker takes about 13 s on the VM even with an existing prefix, when no other Wine
  process is running. The cause is not known. Keep one worker running between tracks.
- A new prefix opens a hidden "install Mono" dialog and waits forever, so the client disables
  Mono and Gecko unless `WINEDLLOVERRIDES` is set.
- The worker needs a display to create its window. It exits with an explanation if Wine's
  session was started without one.
- 64-bit components use `double` samples and 32-bit ones `float`, so the wire format is f64.
- 32-bit Wine does not start correctly under Rosetta. Test x86 components on real x86-64.

## Known gaps

- Stream titles and other information that changes during playback are not passed on, nor are
  album art or unaltered DSD (DoP works only if the decoder makes it).
- Components get no track information, so DSPs that read tags will not work yet.
- Component settings stored outside presets are lost when the worker exits.
- No automated test covers the end-of-track flag; only the manual Crossmix run does.
