# Codebase Audit Findings (`57ad30f`)

An audit of commit `57ad30f` claimed much more than what is here. The claims were compared with the code of 2026-12-29 and 2026-12-30, and
measured where that was possible. This keeps what came of it.

1. [Building](#1-building)
2. [Memory](#2-memory)
3. [Speed](#3-speed)
4. [Major Shortcomings, Concurrency Bugs, Crashes & UB](#4-major-shortcomings-concurrency-bugs-crashes--ub)

---

## 1. Building

Most of this was done before: precompiled headers, ccache, mold or lld, Ninja and options for tests and tools; on Windows optimised code
with `/MP`; caches in CI. The remarks on single includes were not gone through again.

## 2. Memory

### 2.1 Fixed

- ReplayGain scan: about 100 KB of buffers stayed for each track until all were done, 20 GB for 200,000 tracks. Now only what an album needs.
- Scripted panels: a request that was given up or replaced stayed until the panel was loaded again.
- `pipewire_output.cpp`: the loop, if it could not be started.

### 2.2 Not real, or no longer so

- Outputs that could not be opened: they are closed by the next attempt or with the output.
- `Download` keeps 3 files, not 8. `Watcher` closes what it opened. Followers of the player that are gone are removed.
- `Covers`: forgets what was wanted before each repaint, so there is neither a backlog nor a cover that is loaded twice.
- Worker: DirectDraw sheets are given back, `send()` no longer copies, and of the sound 10 seconds are kept unless a component asks for more.

### 2.3 Real, but left

- `Given` and the worker's `Database` keep each track that a component was told of, as it may ask for it later. The library is the limit.
- An `XMLHttpRequest` whose `onreadystatechange` mentions itself stays until its panel is loaded again.
- `WorkerClient`: Wine is not ended if no thread can be started for it.
- Vulkan: surfaces and devices that are gone stay in a table, a few bytes each.

## 3. Speed

Measured with 200,000 tracks on a fast computer.

### 3.1 Fixed

- Saving a playlist of that size took 0.3 seconds, during which the window stood still, 3 seconds after each change. It is done in the background.
- Moving or renaming files: 15 ms for each in the library's database, now 0.2 seconds for all together.
- Scripts that select many entries of a playlist or add many files. The album list no longer counts files if it does not show that.

### 3.2 Fast enough

- Title formatting and sorting (0.1 seconds for all tracks), searches (0.01, with `SORT BY` 0.05), copying a playlist to search in it (0.004).
- What is done 10 times a second while playing, the lines of the spectrum, `ring_output.h`, and waiting in short steps.

### 3.3 Real, but left

- A changed playlist is written as a whole, also if it only got another name.
- The preferences look for output devices before they open, so a sound server that hangs holds them up for some seconds.
- Changing tags copies the file first. That is on purpose: see `docs/library.md`.

### 3.4 Not looked at

- Missing checks for a full memory with FFmpeg's and TagLib's objects, and what is copied for each frame in `encoder.cpp`.
- How often the worker copies a picture for a panel. For videos this was improved a lot in 0.1.8.

---

## 4. Major Shortcomings, Concurrency Bugs, Crashes & UB

Each was read again and, where possible, tried on 2026-12-29. Many of the original claims did not hold.

### 4.1 Fixed

- **Found while checking**: with a full disk, adding a picture or longer tags to MP3, FLAC and Ogg files cut off the end of the sound,
  and was reported as done. TagLib does not say that a write failed. `tag_file.cpp` now writes through a stream of its own
  that does, and the file stays as it was.
- Frames of ID3v2.3 that TagLib drops when it reads (RVAD, EQUA, TRDA, TSIZ) stay in the file.
- `file_operations.cpp`: temporary files no longer change the umask of the process for a moment.
- `watcher.cpp`: a path that cannot be looked at no longer ends the player.
- `stream.cpp`: reading or seeking after a connection could not be made again; the shift; the chosen audio track and DoP for web files.
- `alsa_output.cpp`: a device that goes away during a fade no longer ends the player.
- `pipewire_output.cpp`: "muted" ends when the volume in the system's mixer is unmuted; a server that hangs is given up after 5 seconds.
- `chain_host.cpp`: an answer that cannot be read lets the sound through unchanged. A restarted worker has 30 seconds, not 180.
- `sources.cpp`: a late answer from the web no longer reaches a component host that has gone.
- `components.cpp`: names that start with a dot are refused, and a failed update puts the old version back.
- `main.cpp`: SIGTERM, SIGINT and SIGHUP save the layout and window like quitting from the menu does.
- Scripted panels may be removed while their menu is open; `HandleList` with a negative index; arrays of a false length; `StackBlur()` without memory.
- Context menus of the playlist, facets and album list that are open while the layout changes.
- `panels.cpp`: two receivers of `connect()`, and an autoplaylist that is gone. `controller.cpp`: a track that is taken away as it begins.
- `luvar_play.cpp`: no longer busy when its terminal is gone.
- Worker: old-style settings of two workers no longer replace each other's; asking for the contents of a playlist no longer waits 10
  seconds with the C++ runtime of Wine 10; it ends without a deadlock when the player is gone; a crash within the crash
  handler ends it; empty chunks of a DSP are left out; `vkCreateDevice` found without an instance.

### 4.2 Not real, or no longer so

- `Watcher`: use after free of `cancel_`. `WorkerClient::hasExited()` and `EINTR`.
- Path traversal in archives: `unpackZip()` refuses such names, and there is a test.
- `tag_file.cpp` null pointer, `video_file.cpp` with a `frame_size` of 0, the converter's loop, `moved_files.cpp` and `playlist_files.cpp` with `npos`.
- `ProgressDialog`: double delete. `PageView::draw()`: overflow. `visualisation.cpp`, `on_top.cpp`: null pointers. The other receivers of `connect()`.
- Worker: `viewer.cpp` mutex, `wined3d_create`, `sound.cpp` erase, most of the globals (one thread only) and null pointers.

### 4.3 Real, but left

- If the computer stops while a tag is written, the whole file is in `.tagging-*` beside it (see `docs/library.md`), but nothing points that out.
- Exporting a playlist overwrites a file called `NAME.m3u.new`.
- `luvar-convert -j` ends abruptly if a thread cannot be started.
- `validUtf8()` accepts overlong sequences.
- `WorkerClient` calls `unwanted()` while it holds its mutex. What is passed only reads the time and flags.
- `look().mutex` is held while a message is written to a worker.
- `getenv()` in one thread while another calls `setenv()`.
- `ring_output.cpp`: `drop()` and the fade against the callback of the device, which may be heard as a click.
- Replacing a file by its copy, where it cannot be changed in place, loses its extended attributes.
- What a script saves in `on_script_unload` while the player quits is lost.
- Worker: tables of imported functions are patched without a lock.
- Seen once, on 2026-12-31, on 64-bit ARM with 8 tests at once: `ui.rendering` ended with "tcache_thread_shutdown(): unaligned tcache chunk
  detected", which means that something wrote past its memory. More than 70 runs under the same load since, 32 of them with glibc's checking
  allocator, were fine, and CI runs the test with the address sanitizer. The cause is not known.
