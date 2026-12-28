# Codebase Audit Findings (`57ad30f`)

This document records the deep-dive audit of `luvar1000` at commit `57ad30f` across four areas:

1. [Build & Compile-Time Bottlenecks](#1-build--compile-time-bottlenecks) *(active work scope)*
2. [Memory Leaks & Wasted Memory](#2-memory-leaks--wasted-memory)
3. [Runtime Performance Bottlenecks](#3-runtime-performance-bottlenecks)
4. [Major Shortcomings, Concurrency Bugs, Crashes & UB](#4-major-shortcomings-concurrency-bugs-crashes--ub)

---

## 1. Build & Compile-Time Bottlenecks

### 1.1 Native Linux/macOS CMake Build (`CMakeLists.txt`, `native/CMakeLists.txt`, `src/ui/script/script.cmake`)

- **No Precompiled Headers (`target_precompile_headers`) anywhere**:
  - `ui` compiles **74 `.cpp` files** plus `ui_autogen/mocs_compilation.cpp`, re-parsing Qt6 (`QtWidgets`, `QtGui`, `QtCore`, `QtDBus`, `QtNetwork`), `controller.h` (504 lines), and STL headers from scratch on every single translation unit.
  - `audio` (20 `.cpp`), `core` (11 `.cpp`), `library` (7 `.cpp`), and `convert` (7 `.cpp`) likewise compile every TU without a PCH.
  - *PCH flag-compatibility notes*:
    - `src/convert/video_file.cpp` has per-file `COMPILE_OPTIONS "-O3"` (`CMakeLists.txt:117`) and must set `SKIP_PRECOMPILE_HEADERS ON`.
    - `src/audio/pipewire_output.cpp` has custom warning flags (`CMakeLists.txt:69`); setting `SKIP_PRECOMPILE_HEADERS ON` avoids PCH flag mismatch issues.
    - Downstream targets (`ui-test`, `player-ui`, `script-test`) add different compile definitions (`QT_TESTLIB_LIB`, `APP_ID`, `GJS_ENGINE`) compared to `ui` (`PRIVATE Qt6::Network`, `HAVE_QUICKJS`), so `REUSE_FROM ui` must **not** be used on targets with mismatched definitions.
- **No compiler cache (`sccache`/`ccache`) or fast linker (`mold`/`lld`) auto-detection**:
  - Neither `CMakeLists.txt` nor `worker/CMakeLists.txt` configures `CMAKE_CXX_COMPILER_LAUNCHER` or `-fuse-ld=mold`/`lld`.
  - `flake.nix` omits `pkgs.ccache` and `pkgs.mold`.
- **Unconditional build of all 21 executables**:
  - `CMakeLists.txt` has no `BUILD_TESTING`, `BUILD_TOOLS`, or `BUILD_WINE_TEST` options; every `cmake --build` builds and links every test binary, CLI tool, and `wine-test` even when iterating only on the player UI or a single subsystem.
- **Monolithic `AUTOMOC` aggregation (`CMakeLists.txt:107`)**:
  - 48 headers in `src/ui/` declare `Q_OBJECT` across 79 classes, and zero `.cpp` files `#include "moc_<name>.cpp"`. CMake therefore packs all 48 headers into a single `ui_autogen/mocs_compilation.cpp` translation unit that re-parses all 48 headers on any edit to any one of them.
  - ~38 of those classes declare no signals, slots, `Q_PROPERTY`, or `Q_CLASSINFO` (care must be taken to keep `Q_OBJECT` on classes relied upon by `qobject_cast`, `findChildren`, or Qt stylesheet class selectors).
- **Monolithic `tests/ui_test.cpp` (8,015 lines, ~120 includes, `AUTOMOC ON`)**:
  - Acts as a single-core critical-path straggler and causes multi-GB compiler peak memory usage under ASan/TSan (forcing `.github/workflows/ci.yml:32` to cap `cmake --build build -j4`). Splitting into feature-focused TUs will unlock full multi-core scaling and reduce peak RAM.
- **Excessive header fan-out & unused includes**:
  - `src/library/library.h:6`: unused `#include <filesystem>` pulled transitively into `database.h`, `playlist_store.h`, `tag_file.h`, `file_operations.h`, `statistics_store.h`, `converter.h`, `batch.h`, `gain_scan.h`, `controller.h`, and all UI TUs.
  - `src/components/components.h:4-5,7`: unused `#include "audio/equalizer.h"` and `#include "audio/resampler_dsp.h"`, plus `#include "bridge/chain_host.h"` where only a `bridge::ChainHost*` pointer is stored.
  - `src/audio/equalizer.h:3`, `src/audio/resampler_dsp.h:3`, `src/audio/standard_dsps.h:4`, `src/audio/player.h:7`, `src/convert/converter.h:5`: include heavy `bridge/worker_client.h` or `bridge/chain_host.h` (`<thread>`, `<condition_variable>`, `<mutex>`, `<sys/types.h>`, etc.) when they only inherit from or hold `bridge::Processor` (`bridge/processor.h`).
  - `src/audio/player.h:9`: includes `resampler.h` only for `std::unique_ptr<Resampler>` (forward-declarable since `~Player()` is out-of-line).
  - `src/audio/output.h:5`: includes `<istream>` only for `std::istream&` (`<iosfwd>` suffices).
  - `src/audio/source.h:3`: pulls `bridge/worker_client.h` into `native/sdk/native.h:4` and every TU in `audio`, `library`, `convert`, `components`, and `ui` solely for `ComponentDecoders`.
  - `src/core/fields.h:6`: unused `#include <memory>`; `<unordered_map>` is only needed by `Packer` (used in 3 `.cpp` files) yet pulled into every file that includes `core/track.h`.
  - `src/core/playlists.h:6`: includes `<random>` (~15k lines) solely for a private `std::mt19937_64` member.
  - `src/ui/dialogs.h:4`: unused `#include "properties.h"`.
  - `src/ui/global_keys.h:7`: includes `<QWidget>` only for a `QWidget*` pointer.
  - `src/ui/controller.h` (504 lines) pulls `secrets.h` (`<QDBusMessage>`, `<QDBusVariant>`) into 39 headers, and `CMakeLists.txt:110` links `Qt6::DBus` `PUBLIC` on `ui`.
  - Minor unused standard headers: `src/bridge/worker_client.h:12` (`<optional>`), `src/components/sources.h:15` (`<vector>`), `src/audio/reservation.h:5` (`<string>`), `src/audio/standard_dsps.h:8` (`<functional>`), `native/sdk/check.h:5` (`<cmath>`).

### 1.2 Linux/Nix Cross-Build of Windows Worker (`worker/CMakeLists.txt`, `tools/build-worker.sh`, `tools/build-quickjs.sh`)

- **Zero PCHs in `worker/CMakeLists.txt`**:
  - Across `x64` and `x86`, the cross-build parses `pfc-lite.h` (~56×), `foobar2000-sdk-pch.h` (~128×), `shared.h` (~26×), and monolithic `<SDK/foobar2000.h>` across `luvar-worker` (42×) and `foo_dsp_fixture` (4×) — roughly **256 full `<windows.h>` + foobar2000 SDK parses from scratch**.
  - Compiles empty MSVC PCH generator stubs (`pfc/stdafx.cpp`, `SDK/stdafx.cpp`, `shared/stdafx.cpp`) and `pfc/selftest.cpp`.
- **Monolithic `worker/host.h` & `worker/window.h` includes**:
  - `worker/host.h:3` includes `<SDK/foobar2000.h>` (100+ SDK headers) and is included by all 21 `worker/*.cpp` files, including 7 files (`colours.cpp`, `runtime.cpp`, `capture.cpp`, `capture_vulkan.cpp`, `screens.cpp`, `fonts.cpp`, `shaders.cpp`) that use zero SDK/PFC symbols.
  - `worker/window.h:3` includes `<SDK/foobar2000.h>` solely for `pfc::stringcvt::string_wide_from_utf8`.
  - `worker/sdk/foobar2000/SDK/component.h:1` and `worker/sdk/foobar2000/foobar2000_component_client/component_client.cpp:1` include full `foobar2000.h` when `foobar2000-lite.h` suffices.
- **`tools/build-worker.sh` re-runs CMake configure unconditionally** (`tools/build-worker.sh:70-71`) on every invocation even when `CMakeCache.txt` already exists (Ninja already tracks `CMakeLists.txt` changes automatically).
- **Single-threaded QuickJS build**:
  - `tools/build-quickjs.sh:17` and `packaging/flatpak/io.github.iotku.luvar1000.yml:59` invoke `make libquickjs.a` without `-j$(nproc)`.

### 1.3 Windows MSVC Worker Build (`worker/build.ps1`, `worker/*.vcxproj`, `worker/sdk/**/*.vcxproj`)

- **Whole Program Optimization (`/GL` + `/LTCG`) on static SDK libraries**:
  - All four vendored SDK `.vcxproj` files (`pfc.vcxproj`, `foobar2000_SDK.vcxproj`, `foobar2000_component_client.vcxproj`, `shared.vcxproj`) set `<WholeProgramOptimization>true</WholeProgramOptimization>`, forcing expensive `/LTCG` link passes and LTCG restarts on every link of `shared.dll`, `luvar-worker*.exe`, and `foo_dsp_fixture.dll`.
- **Missing `/MP`, PCH, and optimization flags on worker & fixture**:
  - `worker/worker.vcxproj` and `worker/fixture/fixture.vcxproj` omit `<UseDebugLibraries>false</UseDebugLibraries>`, `<Optimization>MaxSpeed</Optimization>` (**defaulting MSVC `cl.exe` to `/Od` unoptimized code!**), `<MultiProcessorCompilation>true</MultiProcessorCompilation>` (**compiling all 27 sources in `worker.vcxproj` single-threaded**), precompiled headers, and linker `/OPT:REF` + `/OPT:ICF`.
  - `shared.vcxproj` omits `/MP` (compiling 13 `.cpp` files single-threaded) and uses `$(SolutionDir)` in `OutDir` for `Release|Win32` (`shared.vcxproj:135`).
  - All four SDK `.vcxproj` files emit `ProgramDatabase` (`/Zi`) PDBs even in Release, causing `mspdbsrv.exe` serialization contention under `/MP`.
  - `pfc.vcxproj` contains redundant per-file `<Optimization>`/`<PreprocessorDefinitions>` overrides on `bsearch.cpp`, `guid.cpp`, `other.cpp`, `sort.cpp`, `utf8.cpp`, and `stdafx.cpp` that fragment `/MP` compiler batches.
  - `worker/worker.vcxproj:41-42` references `pfc.vcxproj` before `foobar2000_SDK.vcxproj` (inconsistent with `fixture.vcxproj:40-42` and `worker/CMakeLists.txt:49`, where `SDK` must precede `pfc` because it overrides two `pfc` functions).
- **6 sequential `MSBuild.exe` processes in `worker/build.ps1`**:
  - Invokes MSBuild 6 separate times sequentially (`shared`, `worker`, `fixture` × `x64`, `Win32`), paying MSBuild startup and dependency-graph re-evaluation overhead 6 times instead of running a single parallel `.proj` graph.

### 1.4 CI Pipeline (`.github/workflows/ci.yml`)

- **`worker` job**: Builds `x64` and `Win32` serially on one `windows-2022` runner with zero caching of the rarely-changing vendored SDK builds.
- **`native` job**: Uses `Unix Makefiles` instead of `Ninja`, compiles QuickJS single-threaded from scratch on all 3 matrix legs with no cache, uses no `ccache`, uses default GNU `ld` instead of `mold`, and compiles `wine-test` even though the `native` job never runs it.
- **`wine` job**: Rebuilds `docker/wine.Dockerfile` from scratch on every push with zero BuildKit/GHA layer caching, and builds all CMake targets instead of only `wine-test`.
- **`nix` job**: Caches `xwin` but has no `ccache` caching across `tools/build-worker.sh` and native builds.

---

## 2. Memory Leaks & Wasted Memory

### 2.1 Audio, Bridge, Components & Native (`src/audio/`, `src/bridge/`, `src/components/`, `native/`)

- **Resource / handle / object leaks**:
  - `src/audio/pipewire_output.cpp:355-359`: `pw_thread_loop_new()` leaks if `pw_thread_loop_start()` fails (`pw_thread_loop_destroy(loop)` is never called before `throw Error`).
  - `src/audio/alsa_output.cpp:211-225,236-303`: if `configure()` fails after `snd_pcm_open()` + `Reservation`, `pcm_` and `reservation_` remain open/held until destruction or the next `open()`.
  - `src/audio/pipewire_output.cpp:283-315` & `src/audio/jack_output.cpp:54-75`: half-open PipeWire streams and JACK clients/ports are left open on `open()` error paths.
  - `src/bridge/worker_client.cpp:134-155,170-185`:
    - If `std::thread` construction throws in `WorkerClient::WorkerClient`, pipes (`in_`, `out_`) and the spawned Wine child process leak.
    - When `sendColours()` or `sendScreen()` throws in the constructor, `this` remains registered in global `look().workers` (dangling pointer / UAF).
    - `dup2(0, 0)` / `dup2(1, 1)` when an inherited FD happens to equal `0` or `1` does not clear `O_CLOEXEC`.
  - `src/bridge/worker_client.cpp:365`: `unwanted_` request IDs are inserted on timeout/cancel and only erased when a matching reply arrives; if the worker never replies to a cancelled request, `unwanted_` grows unboundedly.
  - `src/components/sources.h:27`, `src/components/sources.cpp:20`: `Given::tracks_` map only inserts and never evicts or clears, retaining every `core::Track` ever passed to component commands for the lifetime of the `Host`.
  - `src/audio/download.cpp:25,74-99`: global `kept` map pins up to 6 GiB of unlinked temporary files + open FDs for the entire process lifetime (`8 × 768 MiB`) with no idle eviction.
  - `src/audio/ogg_songs.cpp:57-60`: `packet_` vector grows to hold large embedded cover-art comments (4+ MiB) and never calls `shrink_to_fit()`.
  - `src/components/archive.cpp:41-64`: trusts declared uncompressed ZIP entry size up to `1 GiB` and preallocates `std::string(size, '\0')` upfront (zip-bomb memory amplification).
- **Wasted memory & excessive buffer copies**:
  - DSP chain copies `in` (`std::vector<bridge::Chunk>` + all `std::vector<double>` sample payloads) at nearly every stage: `src/components/components.cpp:283-289`, `src/audio/equalizer.cpp:128-129`, `native/dsp/parametric-eq/plugin.cpp:144-149` (also copies `wanted_` on every chunk), `src/audio/standard_dsps.cpp:28-34,50-65`, `src/audio/resampler_dsp.cpp:76`.
  - `src/audio/resampler.cpp:12-40`: `reset()` tears down and recreates the entire `soxr_t` instance instead of calling `soxr_clear()`.
  - `src/bridge/protocol.h:76-82` & `src/bridge/worker_client.cpp:322-326`: `Writer` never calls `reserve()`, and `write()` allocates a second frame buffer copying header + payload instead of using `writev()`.
  - `src/audio/player.cpp:277-281,365-367,494-500,520-521,610-619`: front-erasing `std::vector<double>` slices is `O(K^2)`; the visualization `tap_` allocates and maintains a `std::deque<float>` unconditionally even when no visualizer is open.
  - `src/audio/alsa_output.cpp:173-184,305-347`: `sendScaled()` passes `Block` by value; `history_` buffer is populated even on non-`hw:` devices that cannot rewind; sample conversion executes per-sample `%` and `/`.
  - `src/audio/standard_dsps.cpp:154-188`: `Crossfader::held_` grows up to 30 seconds of stereo `double` audio and shifts the vector via `erase(begin, begin + n)`.

### 2.2 Core, Library, Tags, Convert & Tools (`src/core/`, `src/library/`, `src/tags/`, `src/convert/`, `tools/`)

- **Resource / memory leaks**:
  - `src/library/watcher.cpp:17-29`: if `eventfd()` or `inotify_init1()` throws/fails in the constructor, previously created FDs leak.
  - `src/convert/program.cpp:87-96,106-167`: `said[0]` pipe FD, spawned child process, and `DIR*` handles leak if exceptions are thrown mid-execution.
  - `tools/bridge_cli.cpp:85-89,154-174`: worker input handle is not closed on exception paths; `realpath()` heap allocation leaks if an exception is thrown before `free()`.
  - `src/library/tag_file.cpp:74,232,519,699-700`: raw `new` allocations for TagLib picture/frame objects before ownership transfer can leak if an intermediate call throws.
  - `src/convert/encoder.cpp` & `src/convert/video_file.cpp`: several FFmpeg `avcodec_alloc_context3`/`av_frame_alloc`/`av_packet_alloc` results lack null checks before dereferencing.
- **Wasted memory**:
  - `src/convert/gain_scan.cpp:50-88`: retains every `audio::Loudness` object (and its internal scratch buffers) for every track across the entire batch until completion — multi-GB memory retention on large libraries.
  - `src/core/playlists.cpp:237,291` & `src/library/library.cpp:309`: copying tracks out of old snapshots keeps old 256 KB `core::Packer` blocks pinned alive indefinitely.
  - `src/core/query.cpp:307-309`: allocates `keys(tracks.size())` sized for the entire library even when only 1 track matches the query.
  - `src/library/library.cpp:348,404-412`: builds three redundant maps keyed by file path during scanning/reconciliation.
  - `src/core/fields.cpp:113-119,173`: constructs a throwaway `Packer(0)` (including an `std::unordered_map`) for every standalone `Fields` or `Path` construction.
  - `tools/luvar_library.cpp`, `src/core/playlist_files.cpp`, `tools/bridge_cli.cpp`: read entire files into memory without streaming or size bounds.

### 2.3 UI, Columns & QuickJS Script Engine (`src/ui/`)

- **Memory leaks**:
  - **QuickJS ↔ C++ reference cycle in `XMLHttpRequest`** (`src/ui/script/quickjs_engine.cpp:18-36,246-249`, `src/ui/script/host_utils.cpp:78,395-399`): custom QuickJS classes register no `gc_mark` hook, and `XMLHttpRequest` never clears its `changed` (`onreadystatechange`) JS callback reference after completion, forming an uncollectible cycle between C++ `shared_ptr` and `JSValue`.
  - **Permanent leak of aborted/re-opened XHRs in `Host::asked_`** (`src/ui/script/host_utils.cpp:375,384,389,397` + `src/ui/controller.cpp:1068,1072`): when a request is aborted or `open()` is called again, `controller.cpp` skips invoking `then`, so the entry in `Host::asked_` is never erased.
  - `src/ui/script/quickjs_engine.cpp:251-258`: unchecked `JS_IsArray` / `JS_EXCEPTION` return values can leak `JSValue` references on error paths.
  - `src/ui/component_windows.cpp:477,616-637`: dead/zombie entries in `Controller::followers_` are never pruned.
  - `src/ui/playlist_view.cpp:813-824`: clipboard track cache retains copied `TrackRef`s (and their backing `Packer` blocks) for the lifetime of the process.
- **Wasted memory**:
  - `src/ui/main_window.cpp:126,137-138`: maintains a permanent duplicate active `MainWindow::hidden_` `TrackView` subscribed to controller signals, doubling playlist model memory and reload work.
  - `src/ui/layout.cpp:262-290`: stashed `LayoutView::spare_` widgets remain connected to controller signals while hidden.
  - Unbounded caches: `Covers::last_` (`src/ui/covers.cpp:117`), `TrackModel::tall_` (`src/ui/playlist_view.cpp:206-207`), and `Tracks::seen_`.
  - `src/ui/script/graphics.cpp:84-170`: 1 GB `Bitmap::resized` budget is bypassable, and `blur` / `scaled_` allocations are not accounted against the memory cap.
  - `src/ui/script/host_window.cpp:133-143`: `window.SetProperty` permits up to ~20 GB of accumulated property data.
  - `src/ui/script/quickjs_engine.cpp:251-257`: sparse JS arrays (`new Array(10_000_000)`) bypass QuickJS's 256 MB memory limit during C++ `Value` conversion.
  - `src/ui/main_window.cpp:526-532`: eagerly instantiates all 13 toolbar widgets regardless of whether they appear in the user's layout.

### 2.4 Windows Worker (`worker/`)

- **Resource / handle / GPU object leaks**:
  - `Handler` subclasses (`Mirror`, `Progress`, `Frame`, `Advanced`, `PanelWindow`) in `worker/window.h:41-73`, `worker/mirror.cpp:42-638`, `worker/viewer.cpp:50-76,200-202`, `worker/settings.cpp:80-99,181-213`: leak `HWND`, `HDC`, `HBITMAP`, and Win32 timers on exception paths — and leave dangling `this` pointers in `GWLP_USERDATA` (UAF).
  - `worker/capture_vulkan.cpp:30-141`: never hooks `vkDestroySurfaceKHR` or `vkDestroyDevice`, leaking entries in `g_surfaces`, `g_devices`, and `g_queues`; `prepare()` overwrites or partially fails without destroying previously allocated Vulkan staging buffers/memory/command buffers/fences.
  - `worker/host_player.cpp:95-115`: `Database::tracks_` grows unboundedly for the worker's lifetime.
  - `worker/shaders.cpp:39-42,142-143`: `LoadLibraryW` `HMODULE` refcount leaks on every fallback `D3DCompile` invocation.
  - `worker/capture.cpp:286-302`: DirectDraw `g_seconds` leaks `HDC` and `HBITMAP` handles.
  - `worker/mirror.cpp:427`: raw `new PageInput` heap allocation can leak if `PostMessageW` fails or the window closes before handling the message.
  - `worker/main.cpp:236-288`: partial failure during component loading leaks loaded DLLs and service factories.
- **Wasted memory**:
  - `worker/sound.cpp`: 62-second audio ring vector grows up to ~760 MB and never shrinks or clears on `soundOver()`.
  - `worker/main.cpp:1221`, `worker/sound.cpp:63`, `worker/remote.cpp:283`: redundant `std::vector<audio_sample>` copies on x64 (`double` == `audio_sample`), `dsp_chunk_list_impl` recreated every block (`worker/main.cpp:1219`), and `c.reset()` frees the decode buffer on every iteration (`worker/main.cpp:1171`).
  - `worker/main.cpp:91-101`: `send()` double-copies every IPC frame instead of writing header and payload sequentially.

---

## 3. Runtime Performance Bottlenecks

### 3.1 Audio Real-Time & IPC Hot Paths

- **Repeated device/lock syscalls per 2048-frame slice**:
  - `src/audio/player.cpp:587-588` + `src/audio/alsa_output.cpp:100-104,427-441`: opens `/dev/snd/controlCN` twice per 2048-frame slice (`~21×/sec` at 44.1 kHz, `~188×/sec` at 384 kHz); PipeWire acquires `pw_thread_loop_lock` 5 times per slice.
  - `src/audio/player.cpp:441-447`: performs blocking ALSA rewind + write while holding `Player::mutex_`, stalling UI status queries and playback commands.
- **RT callback & polling overhead**:
  - `src/audio/ring_output.h:35-43`: executes per-frame `%` modulo inside the real-time audio callback instead of two contiguous `memcpy` spans.
  - Sleep-polling loops instead of event/condvar waits: `src/audio/ring_output.cpp:24,62` (3 ms / 2 ms sleeps), `src/bridge/worker_client.cpp:217,304` (250 ms / 5 ms sleeps), `src/audio/reservation.cpp:105` (100 ms sleep), and `src/audio/pipewire_output.cpp:308-338,367-382` (opens up to 80 full PipeWire connections during enumeration/probing).

### 3.2 Core, Library, Query, SQLite & Convert

- **Title formatting & sorting**:
  - `src/core/track_fields.cpp:108-113`: unconditionally unpacks `t.path` and constructs 4 `std::string`s on **every** field lookup, even when the requested field is unrelated to path/filename.
  - `src/core/playlists.cpp:185-199`: re-runs case/diacritic folding inside an `O(N log N)` `std::sort` comparator instead of Schwartzian transform (precomputed sort keys).
  - `src/core/playlists.cpp:366-380`: re-sorts the entire playlist on every individual track change.
  - `src/core/text.cpp:96-113`: `fold()` performs per-character allocations and 3× UTF-8/UTF-32 round-trips.
- **Query engine**:
  - `src/core/query.cpp:154,172-210,289-315`: allocates per track, spawns fresh `std::thread`s per search instead of reusing a pool, hits global `mktime()` mutex contention across threads, and still sorts results even after cancellation.
  - `src/core/statistics.cpp:30-35`: computes `key(t)` while holding a `shared_lock`.
- **SQLite & file tagging**:
  - `src/library/library.cpp:176-180,596-604`: missing SQLite index on `tracks(audio)`, causing `O(M × N)` full-table scans on updates/cue resolution.
  - `src/library/library.cpp:475,497,528`: re-prepares SQL statements inside hot loops.
  - `src/library/playlist_store.cpp:57-83`: deletes and re-inserts all rows on playlist rename and autoplaylist refresh.
  - `src/library/tag_file.cpp:386-434`: copies the entire audio file and runs a 1 MB diff read just to update ~50 bytes of tag metadata.
- **Video/audio conversion**:
  - `src/convert/encoder.cpp:119-126` & `src/convert/video_file.cpp:188-201,271-276`: per-frame heap allocations and unvectorizable modulo loops in pixel/sample conversion.

### 3.3 UI, Rendering, Visualisations & Scripting

- **Playlist & library views**:
  - Any `listsChanged` signal triggers a full `TrackView::reload()` model reset (executed twice because of `MainWindow::hidden_`).
  - `src/ui/playlist_view.cpp:193`: splits grouping strings per track on every rebuild; `O(N)` row shifts whenever an album cover loads; `playlist_view.cpp:365-378` rewrites `QSettings` on every drag pixel.
  - `src/ui/covers.cpp`: `Covers::next()` pops from the front (`O(N)` FIFO) instead of LIFO prioritizing currently visible rows.
  - `src/ui/album_list.cpp:357-368`: sorts the entire library even when `!counts_`.
- **Main-thread UI freezes**:
  - Synchronous blocking on the Qt UI thread in `listDevices()`, `SearchView`, `AutoplaylistDialog`, `PropertiesPanel`, `listEntries()` (150 ms wait), `FileHistory::tidy()`, and uninterruptible `AlbumList`/`Facets` thread-pool teardown.
- **Polling & visualization render loops**:
  - 10 Hz `positionChanged` timer polling across `mpris.cpp:69-73`, `toolbar_parts.cpp:290-303`, `dialogs.cpp:1232-1240`, and `main_window.cpp:620-635`.
  - `src/ui/spectrum.cpp`: recomputes ~8,192 `cos()`, ~4,320 `pow()`, and ~4,800 `QFontMetrics` calls per second instead of caching tables/layouts.
  - `src/ui/visualisation.cpp:166-226`: `drawWave()` allocates ~250 MB/s–1 GB/s of transient buffers during playback.
  - `src/ui/waveform.cpp:159-160,330-351`: uncached per-pixel `paintEvent` and `QDir::entryInfoList()` scans across up to 10,000 cache files.
  - `src/ui/script/host_playlists.cpp:107-179`: `O(N²)` playlist iteration/mutation patterns in script API bindings.

### 3.4 Windows Worker

- **Graphics capture copy amplification**:
  - `worker/capture.cpp`, `worker/capture_vulkan.cpp`, `worker/mirror.cpp`: allocates D3D11/D3D9 staging textures per frame and performs 6–7 full-frame copies per frame (~2–3 GB/s bandwidth at 1080p60).
  - `worker/capture_vulkan.cpp:143-196`: holds `g_mutex` across a 5-second GPU fence wait and calls `vkGetDeviceProcAddr` 10 times per frame.
- **Polling, serialization & quadratic algorithms**:
  - `worker/mirror.cpp:350,458`, `worker/screens.cpp:21-26`: 66 Hz main-thread polling loop.
  - `worker/host_playlists.cpp:255-263`: `playlist_enum_items()` copies the playlist per item (`O(N²)`).
  - `worker/formatting.cpp:20-34,117-124`: rebuilds a full `core::Track` for every formatted field lookup.
  - `worker/sound.cpp:209-214`: stalls `readerThread` with large `memmove` shifts and reallocates FFT twiddle/exponent buffers every frame.

---

## 4. Major Shortcomings, Concurrency Bugs, Crashes & UB

### 4.1 Audio, Bridge & Components

- **Real-time data race (`src/audio/ring_output.h:26-49,59`, `src/audio/ring_output.cpp:31-49,66-70`)**: `drop()` resets ring indices concurrently with an in-flight RT callback `take()`, allowing `write()` to overwrite samples still being read. `ring_output.cpp:79-86` also uses relaxed atomics for fade state with a torn-state race.
- **Use-After-Free on `Host::worker_` (`src/components/sources.cpp:49-55,101-110`)**: `Sources::stop()` detaches its worker thread while in-flight `std::async` tasks still hold references to `Host::worker_`.
- **Uncaught exception terminating `Player::outputLoop()` (`src/audio/player.cpp:444,470`)**: `AlsaOutput::fade()` can throw outside a `try/catch`, calling `std::terminate()`.
- **FFmpeg global data races (`src/audio/native_source.cpp:104,109,394,417,558`)**: unsynchronized mutation of FFmpeg globals across threads; also missing `rate > 0` and `channels > 0` validation.
- **`StreamSource` crash & UB (`src/audio/stream.cpp:69-129`)**: null-pointer dereference (`SIGSEGV`) after failed reconnect, signed shift UB (`1 << (failures_ - 1)`), and dropped `stream`/`dsd` fields.
- **`WorkerClient` deadlocks & lifetime bugs**:
  - `unwanted()` callback invoked while holding `WorkerClient::mutex_`.
  - Global `look().mutex` held across 10-second blocking pipe I/O.
  - Uncaught `ProtocolError` in `ChainHost::process()`.
  - `~ChainHost()` can block for up to 180 seconds waiting on Wine startup.
  - `hasExited()` does not retry `waitpid()` on `EINTR`.
  - Unsynchronized `getenv()`/`setenv()` calls across threads.
- **Security — path traversal & directory clobbering (`src/components/components.cpp:44-61,121-131`)**: `Store::install()` does not sufficiently constrain extracted archive paths or component folder names.
- **Numeric UB & PipeWire bugs**: `isDop`/`silence` `double -> int32_t` overflow UB; PipeWire unmute bug and potential hang in `serverLimit()`.

### 4.2 Core, Library, Tags, Convert & Tools

- **CRITICAL process-wide `umask(0)` race (`src/library/file_operations.cpp:68-69`)**: temporarily mutates process-wide `umask(0)` from a worker thread, affecting file permissions of all concurrent file creations across the process.
- **Use-After-Free & uncaught throw in `Watcher` (`src/library/watcher.h:35`, `src/library/watcher.cpp:17,86,108,112`)**: `cancel_` lifetime/ordering UAF on destruction; uncaught `fs::is_symlink` exception inside `Watcher::run()` terminates the process.
- **Non-RAII `std::thread` vectors**: `src/library/library.cpp:125`, `src/convert/batch.cpp:113`, `src/convert/gain_scan.cpp:57`, `tools/luvar_convert.cpp:166-177` can call `std::terminate()` if an exception occurs before joining.
- **Thread-unsafe libc calls**: unsynchronized `environ`, `getenv`, `strerror`, and `strsignal`.
- **Null derefs, infinite loops, and string-index UB**:
  - `src/library/tag_file.cpp:236-237`: null-pointer dereference.
  - `src/convert/video_file.cpp:183-186`: infinite loop when `frame_size == 0`.
  - `src/convert/converter.cpp:142,182`: potential infinite loop on stalled/zero-progress conversion.
  - `src/core/moved_files.cpp:85`: `erase(std::string::npos)` throws `std::out_of_range`.
  - `src/core/playlist_files.cpp:105-106`: `npos + 3` unsigned wrap-around.
  - `tools/luvar_play.cpp:89-96`: 100% CPU spin on TTY EOF.
- **Data integrity / correctness**:
  - `src/library/tag_file.cpp:379-445`: in-place `pwrite`/`ftruncate` violates atomic file-replacement semantics on crash/power loss, and ID3v2.3 → ID3v2.4 fallback drops non-`PropertyMap` frames.
  - `src/tags/tags.cpp:50-58`: `validUtf8()` accepts overlong sequences and UTF-16 surrogates.

### 4.3 UI & QuickJS Script Engine

- **Use-After-Free in `ScriptPanel` (`src/ui/script/panel.cpp:124-205`)**: missing `QPointer` guard across nested modal event loops (e.g., JS dialog/menu callbacks destroying the panel).
- **Double-delete / re-entrant `close()` in `~ProgressDialog()`**: `src/ui/file_dialogs.cpp:131-135,546-550,604-608`, `src/ui/file_history.cpp:299-305`, `src/ui/main_window.cpp:123`.
- **Out-of-bounds & buffer overflows**:
  - `src/ui/script/host_player.cpp:226`: `HandleList::__at(-1)` out-of-bounds crash.
  - `src/ui/script/quickjs_engine.cpp:251-258`: negative or `NaN` `length` on a JS Proxy causes UB / UI freeze.
  - `src/ui/component_view.cpp:79-91`: buffer overflow in `PageView::draw()`.
- **Null-pointer dereferences & Qt lifetime bugs**:
  - Null derefs in `src/ui/script/graphics.cpp:129-131`, `src/ui/visualisation.cpp:67`, `src/ui/on_top.cpp:63`, `src/ui/controller.cpp:1723`, and unchecked `lists().find(...)` calls.
  - Wrong Qt `connect()` receiver (`c_` instead of `this` with `[this]` lambdas) in `src/ui/playlist_view.cpp:416`, `src/ui/panels.cpp:362,649`, `src/ui/remote.cpp:163`, and `src/ui/file_dialogs.cpp:526` (UAF if widget is destroyed before `Controller`).
  - `src/ui/main.cpp:23-28`: signal-triggered exit skips `MainWindow::save()`.

### 4.4 Windows Worker

- **Wine 10 `std::condition_variable::wait_until` bug + pipe deadlock (`worker/host_playlists.cpp:56,66-96,609`)**.
- **Lock-order & re-entrancy deadlocks**:
  - `worker/viewer.cpp:150-155`: mutex held across `SetWindowTextW` / `SendMessageW`.
  - `worker/capture.cpp:399-405`: `wined3d_create` re-entrancy deadlock.
- **Unsynchronized IAT/vtable hooking & global state**:
  - `worker/runtime.cpp:52-55,106-127`, `worker/capture.cpp:178-186,222-235`: unsynchronized IAT/vtable patching and `IDirect3DDevice9` vtable overwrite.
  - Unsynchronized cross-thread globals in `capture_vulkan.cpp`, `mirror.cpp`, `screens.cpp`, `services.cpp`, `host_player.cpp`, `viewer.cpp`, and `sound.cpp`.
- **Bounds, null-deref & crash-handler bugs**:
  - `worker/sound.cpp:208-213`: unclamped `vector::erase` past `end()`.
  - `worker/host_files.cpp:69`: incorrect `GetFileAttributesW` failure check.
  - Null dereferences in `worker/main.cpp:217,249,1070`, `worker/capture.cpp:360-369`, `worker/capture_vulkan.cpp:36-37`, `worker/host_player.cpp:272`, `worker/settings.cpp:226`, `worker/mirror.cpp:449,456`.
  - `worker/main.cpp:99`: `ExitProcess(3)` invoked while holding `g_outMutex`.
  - `worker/main.cpp:1335-1362`: unhandled-exception crash handler allocates heap memory.
  - `worker/host_config.cpp:46-59,194`: cross-process race on shared `.cfg.new` temp file name when multiple workers save simultaneously.
