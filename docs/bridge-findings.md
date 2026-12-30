# Bridge findings (M0)

`docs/components.md` says in short which components work. This has the measurements.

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
| Decoder | **Passed** with the test decoder, 64-bit and 32-bit (VM): exact samples, tags, subsongs, seeking, damaged files. Two real DSD decoders also pass, see below |

## Real components (64-bit, 44.1 kHz stereo, default settings)

| Component | Evidence that it works | Speed: Mac 64 / VM 64 / VM 32 | Audio held back |
|---|---|---|---|
| Dehum 1.1.3 | 50 Hz hum fell from -20.0 to -70.5 dB; 1 kHz tone unchanged | 36x / 87x / 82x | 0 s |
| Declick 1.1.4 | Mean click step fell from 0.699 to 0.015; tones unchanged | 18x / 16x / 13x | up to 7.2 s |
| Crossmix | A 20 s fade-out and a 40 s fade-in came out as 50.55 s instead of 60 s | 127x / 106x / 146x | up to 40 s |
| All three chained | Hum and clicks both removed | 16x / 14x / 13x | up to 12 s in a 12 s file |

Graphic Equalizer 0.4.8, 64-bit on the VM: with 1 kHz at +12 dB and its automatic volume at -12 dB, a
100 Hz tone fell by 11.8 dB and a 1 kHz tone stayed the same. The 32-bit dialog opens too.

32-bit and 64-bit gave the same measurements. The VM runs used one track, so Crossmix only had
to pass audio through there; its mixing was tested on the Mac, 64-bit only.

Declick's slowest single block took up to 202 ms, against 93 ms of audio in the block.

Crossmix mixes only the parts of a track end or start below its threshold (-35 dBFS), and only
if the next track fills its 30 s buffer. Shorter or loud-ended tracks pass through unmixed.

The component files are not in this repository and must not be added to it.

## Real decoders (VM)

DSD Decoder 3.0.6 and Super Audio CD Decoder 2.0.30, each 64-bit and 32-bit, on a generated 4 s
DSD64 stereo file saved as DSF and as DFF. All eight combinations gave the same results:

- DSD as DoP: every bit matches the source, from the start, after seeking, and after seeking
  back from the end.
- Converted to 44.1 kHz PCM: 1 and 3 kHz tones at the right level, noise at least 62 dB below them.
  Audio after a seek is identical to an unbroken decode.
- ID3v2 tags read from DSF. Speed 10x to 39x real time.

Not tried: SACD images, DST compression, WavPack DSD, multichannel, rates above DSD64, a DAC.

- They return PCM whenever the playback flag is set. For DSD, open with `kDsd` and without
  `kPlayback`. Part of `kDsd` is a private flag of these two decoders.
- They stay at the end once they reach it. The worker therefore initialises a decoder again
  before seeking back from the end.
- Custom filters were not tried. Tag editing is not available.

## Decoders

- Decoders ask the player for the output settings, track database, tag readers, MD5, a console
  and message boxes. A missing one ends the worker, so `worker/host_player.cpp` provides them.
  The database is empty, and messages go to stderr.

- Wine's `msvcp140_2.dll` has `std::cyl_bessel_i` only as a stub that ends the process. foo_input_dsd 3.0.6 needs it
  for every rate that is no multiple of 44.1 kHz. `worker/runtime.cpp` puts a function of ours in its place when a component is
  loaded. With it, 44.1 to 192 kHz work in both workers.
- foo_midi 3.3.0 keeps notes on tracks (`metadb_index_manager`), and did not open files without that. The worker keeps
  them in memory only. Tried with its built-in synthesizer (LibADLMIDI), not with SoundFonts, VSTi or CLAP plug-ins. Its menu
  commands for single tracks are not available.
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
- Wine cannot open files with non-ASCII names unless the locale is UTF-8. The client sets
  `LC_ALL=C.UTF-8` for the worker when it is not.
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
- Settings dialogs may ask the player for the active DSPs (`dsp_config_manager`), and count on it to
  register the common controls. Without the first, Graphic Equalizer 0.4.8 reported "Service not
  found"; without the second, its dialog did not open and gave no error. The worker does both. A
  component sees only the DSPs in its own process, not those of the other bitness.
- Windows reports the channel of a vertical slider (`TBM_GETCHANNELRECT`) as if it were horizontal;
  Wine does not. Every click in Graphic Equalizer therefore moved the band to its maximum. The
  worker swaps the axes when Wine has not.
- The worker's manifest asks for version 6 of the common controls. Without it, drop-down lists in
  Graphic Equalizer showed one line, and windows had the old look.
- `LUVAR_TRACE_SERVICES=1` makes the worker name each service that a component missed.
- 64-bit components use `double` samples and 32-bit ones `float`, so the wire format is f64.
- 32-bit Wine does not start correctly under Rosetta. Test x86 components on real x86-64.


- Some components (Geiss) open files by plain Windows paths, such as `Z:\folder\file`, instead of `file://` ones. The worker's file
  system takes both. It lets components write, but only inside their profile folder. They may also move away what they
  brought along (Matrix does), as the player keeps another copy.
- The original puts a component's 64-bit library in place of the 32-bit one, so its other files are beside it. Matrix stayed
  blank without them. The player therefore copies them into the `x64` folder.
- Geiss asks for a setting of the player (`config_object`) before it goes to full screen, and Matrix for the cover of what is
  played (`now_playing_album_art_notify_manager`). Without these services both gave up. There are settings now, with
  default values, and covers come from the player.
- A component that gives up calls `abort`. Its process then waited forever for its threads instead of ending, so the
  player did not notice. The worker now ends at once.
- A window that a component opens can stay behind the player, as desktops may ignore a window that asks to be in front. The
  worker minimises and restores it, which they do not ignore. A click on the player put it behind again, and the desktop cannot
  be told that it belongs to the player, as one is a window of X11 and the other of Wayland. So the worker makes such windows
  topmost while the player or one of them has the focus, and takes that back when the user goes to another program. KWin
  keeps to both, and the other program is then above them. It asks again until the window has it, as that may belong to
  another thread. The editor of AVS is a tool window, which desktops leave out of Alt+Tab, so the worker makes such windows
  ordinary ones, with the same room inside. KWin does not let a window of Wine take the focus from the player: it marks it as wanting
  attention instead, and on a user's desktop it stayed out of sight until clicked in the taskbar. So windows are made topmost before they appear, and the mark is taken back. With the player's own *Always on top* both
  are in one layer, where KWin puts a new window below the active one, so the script for that (`src/ui/on_top.cpp`) raises them. `LUVAR_TRACE_WINDOWS=1` tells what it does with each.
- A mirrored panel is far outside of all screens, so components took the first screen for theirs, and the mouse for being
  elsewhere: full screen was on the wrong monitor, and menus at the edge of the player. The worker now answers for Windows
  (`worker/screens.cpp`). The player says which screen it is on as a place among all of them, as Wine may count pixels
  differently. Checked with Geiss, Matrix and two screens of 1280 x 800 side by side, without a window manager.
- With KWin that was not enough when the primary screen is to the right of the player's. Both take their panel out of our
  window (`SetParent`), which puts it on the primary screen, show it, and move it then. Wine 11 asks for the full screen before
  it moves the window, and KWin does not move a full screen window. The worker now moves the panel before it is shown. Checked
  with the player in KWin 6.8 (Wayland), Wine 11 and both orders of the screens, also with different scales.
- Matrix's *Tuning...* needs the service that gives keys to windows without a loop of their own (`modeless_dialog_manager`).
- MilkDrop asks for the newest version of the playlists (`playlist_manager_v6`) while it is loaded, and gives up without it: exception
  `0xAA67913C` again, with "forced cast failure" for the debugger. The worker has all versions now. What components note about a
  playlist lasts until the worker ends, and removed playlists are not offered. The worker also names the calls that led to a crash,
  as `file.dll+offset`.
- Geiss freezes in panels that are more than 1.4 times as high as wide: its movement "terra" takes `sqrt(y + 1.4)`, where y is counted
  in halves of the width, and then waits in a loop for "not a number" to become positive. It holds the lock that its window needs
  for the next size, so that worker answers no more. `worker/visual.cpp` keeps its panel wide enough.
- Panels that are higher than the whole screen of Wine stay black. That is only so in tests with a small virtual screen.
- Titles are formatted by the player's own code, `src/core/titleformat.cpp`, which the worker contains. Without that service
  a component that shows the title of what is played stops the worker: exception `0xAA67913C` is "service not found".

## Known gaps

- Stream titles and other information that changes during playback are not passed on, nor is
  raw DSD. DoP carries the same bits, but only for decoders that can make it.
- DSPs are not told which track they process, so those that read its tags will not work.
- A component cannot add, remove or reorder active DSPs. It can switch its own off and on.
- No automated test covers the end-of-track flag; only the manual Crossmix run does.

## Commands on tracks

- Components decode through `input_manager`, so that is where the worker steps in: if no loaded component knows the file, it
  asks the player for the sound. Tags that a component changes are compared before and after, and only the difference goes to the player.
- With Wine 10, `wait_for()` of `std::condition_variable` keeps the mutex, so whoever should wake it waits, too. Wine 11 does not.
  The worker uses the functions of Windows itself.
- Whether a command is a menu of its own only shows when it is instantiated. The worker does so without tracks, as the
  original does for its list of shortcuts. A component that fails at that, even with an access violation, counts as one that may have a menu.
- Rosetta ends the process where Windows would report an access violation, so that part is only tested on real x86 (`LUVAR_NO_FAULTS` skips it).
- Dialogs that derive from `message_filter_impl_base` crash in their constructor without the service `message_loop`.

## Visualisations

Checked with Wine 10.0 in a container, with software rendering, by `tests/wine_test.cpp`; the fixture draws one panel in each way.

- `BitBlt` from a window that is outside the screen has what was drawn with GDI, and nothing of what was drawn with
  Direct2D, Direct3D 9 or 11, or OpenGL. `worker/capture.cpp` therefore copies each picture just before it is presented:
  by replacing `Present` in the function tables that all swap chains share (Direct2D's window targets use them, too), and
  `SwapBuffers` among the component's imports. Direct3D 12 and DirectComposition are not covered.
- Vulkan's functions are found by name, so `worker/capture_vulkan.cpp` replaces `GetProcAddress` among the imports and hands
  out its own for the few that matter. Before a picture is presented, it is copied to memory, which waits for the card.
- A `Drawn` message for each picture keeps the worker from sending more than the player shows.
- The player with the real worker, Wine 11 (`ui-test real_visuals`, by hand): all but Vulkan, which came later, are shown, at 20 to 30
  pictures a second on two slow cores with software rendering, and up to 0.13 s after what is heard.
- What GDI draws in a window that is larger than the whole screen is lost, but for one pixel. Panels never are.
- Outside NixOS, Wine from Nix (`nix develop`) finds no graphics driver, so only GDI panels draw. Mesa from Nix has to be in
  `LD_LIBRARY_PATH`, with `LIBGL_DRIVERS_PATH` and `__EGL_VENDOR_LIBRARY_FILENAMES`.
- Menus that a component opens in a hidden window would be seen by nobody. `TrackPopupMenu` is replaced among its imports,
  and the player shows the menu.
