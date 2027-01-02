# Notes on foo_navidrome upstream

**Nobody has contacted the author of foo_navidrome about any of this.** This is only a record, for the case that somebody wants to
do so one day. Nothing here is to be sent, as an issue, a pull request or a message, unless the maintainer of this project decides to.
The component works as it is, and nothing here should cause its author work.

It is about version 1.56.0. Our part is in `native/components/foo_navidrome`: `upstream/` has the author's files, unmodified, and
`linux/` what the author has once for Windows and once for the Mac. The core compiled for Linux without a patch.
CMake makes a few small changes in a copy in the build folder, and stops if it no longer finds their places: see *Threads*,
`platformName()` and *Menus* below.

## What could be different, so that Linux needs less

Each is small. None but the first changes anything for Windows or the Mac.

| File in `src/core` | Why | The smallest change | What we do now |
|---|---|---|---|
| `SubsonicCore.h`, `m_lastError` | *Threads*: all share one, without a lock. The thread sanitizer found it here, and Windows has the same: while the browser loads, a scrobble can read the error of the browser, or a text that is being replaced, and may then be dropped or kept for the wrong reason | `static inline thread_local Error m_lastError;`: every use is in the thread that set it | This change, made by CMake |
| `SubsonicCore.cpp`, `m_folderCache` | *Threads*: the same, for the list of music folders | A mutex in `cachedMusicFolders()` and `refreshMusicFolders()`, not held while the server is asked | This change, made by CMake |
| `SubsonicCore.cpp`, `MediaEnrichmentLogic.cpp` | What is not Windows is taken for a Mac: they include `CommonCrypto/CommonDigest.h` for MD5 | `#elif defined(__APPLE__)`, and an MD5 of its own for the rest | `linux/shims/CommonCrypto/CommonDigest.h`, with our own MD5 |
| `main.cpp`, `osVersion()` | `sys/sysctl.h` and `kern.osproductversion` are only on the Mac | `#ifdef __APPLE__`, and `uname()` for the rest | `linux/shims/sys/sysctl.h` |
| `main.cpp`, `platformName()` | Says "macOS" for all that is not Windows, also in the diagnostics | A third case, "Linux" | CMake replaces the word |
| `NavidromeAudioMuse.h`, `promptForText()` | It returns what the user typed, so it has to wait. A dialog must not hold up the main thread here | `promptForText(title, label, text, then)`, where `then` gets the answer | The first call shows the dialog and says "cancelled". OK runs the command again, and that call returns the text |
| `NavidromeMenus.cpp` | Includes `third_party/panels_ui/src/update/updater.h` for the update command, although the updater belongs to the platforms | Declare the one function in `NavidromeLibraryPlatform.h` | `linux/shims/updater.h`, with only the one declaration, and no updater. The original is left out: `panels_ui` has no license file |
| `NavidromeDebugLog.h` | Reads settings for debugging with `getenv()`, which is not safe beside threads that change the environment | Read them once, at the start | Nothing: it only matters if something calls `setenv()` |
| `tests/ScrobbleQueueTests.cpp` | Its files are always the same ones in the folder for temporary files, so two runs at once disturb each other | A folder with a random name | The test has a `TMPDIR` of its own |

*Menus* is only our own taste, and nothing for upstream: its commands are in *File*, and we have them in *Library > Navidrome*. *Open Navidrome
Browser* is only for keys here, as *Library > Navidrome Browser* does the same. CMake changes where they are.

Seen in passing, and of no concern for Linux: *Album Info* in `src/platform/win/BrowserWindow.cpp` opens a fixed Last.fm address, the
one of "Back in Black", in place of `info.lastFmUrl`. Our browser shows the album's own.

Also seen, the same on all systems: since 1.56 the list of songs is only fetched again after the server has scanned its files. So a
rating or star that was just set shows in playlists at once, but in the library not before the next scan. Since `linux/client.cpp` reads that saved list for *All Songs*, the same goes for the
browser there, also after a restart.

## Memory opportunities in upstream core (not patched here)

The remaining scan-peak and cache memory consumers inside `upstream/src/core/` are **intentionally not patched** in `CMakeLists.txt` so `tools/update-navidrome.sh` stays low-risk and we do not maintain a fork of upstream core logic that could silently shadow future upstream fixes or new `Song` fields. Most of these are cross-platform improvements that would benefit Windows and macOS too if ever contributed upstream.

Two steady-state consumers in the long-lived `luvar-host` are already avoided without patching `upstream/` by using upstream's own public seams in `linux/`:
- `linux/library_mmap.cpp` installs a read-only `mmap` binary-search resolver on `navidrome::trackPathResolver()` (auto-remapping on `foo_navidrome-library.tsv` changes and falling back to upstream's resolver if the TSV format ever changes), avoiding loading ~120–145 MB into `LibraryIndex::m_tracks` for playback, covers, scrobbling, and lyrics.
- `linux/client.cpp` wraps `CoreBrowserClient` (`IBrowserClient::getAllSongs()`) to stream `foo_navidrome-songs.snapshot` page-by-page when the server scan stamp matches, avoiding pinning ~225 MB in `SubsonicCore::m_songsData` when using *All Songs* in the browser. (Library scans already run in an ephemeral `luvar-host` from `Controller::listFolder()` that exits immediately after scanning.)

An experimental prototype covering all five items below (tested against the full Linux suite) is preserved on branch `perf/native-navidrome-memory` (`7b40d9f`) for future reference.

| File in `src/core` | What happens now (~200k-track library) | Potential upstream fix | Estimated savings |
|---|---|---|---|
| `LibraryIndex.h`, `LibraryIndex::m_tracks` | Loads the entire `foo_navidrome-library.tsv` into a `std::map<std::string, std::string>` on first lookup (mitigated in the long-lived `luvar-host` by `linux/library_mmap.cpp`; still used during scans) | Binary-search a read-only `mmap` / `MapViewOfFile` (or compact sorted flat buffer) over the already-sorted `path\turi\n` TSV file | ~120–145 MB during scans (already saved in long-lived host on Linux) |
| `SubsonicCore.cpp`, `m_songsData` (`getAllSongsCached`) | Retains a `std::vector<Song>` copy in `m_songsData` after `rebuildRoot()` even though `foo_navidrome-songs.snapshot` is already written to disk (mitigated for browser *All Songs* by `linux/client.cpp`) | Avoid pinning `m_songsData` when a disk snapshot is in use (or clear it after `rebuildRoot()`) | ~225 MB in scan process / non-snapshot *All Songs* |
| `SubsonicCore.cpp` (`getAllSongs`) & `SongSnapshot.h` (`readSongSnapshot`, `writeSongSnapshot`) | Buffers all `expected / 500` raw `search3` JSON responses in `ahead` (~200 MB) before parsing, accumulates another ~200 MB in `std::vector<std::string> pages` to write the snapshot, and `readSongSnapshot()` reads the whole ~200 MB file into one string before slicing copies into `pages` (~400 MB peak) | Fetch and parse in batches of `kParallelPages` (4 pages ≈ 2 MB), stream snapshot pages directly to `.tmp` as they arrive, and stream-read one page at a time from `std::ifstream` | ~400 MB scan peak |
| `NavidromeLibraryFilesystem.cpp` (`rebuildRoot`) & `LibraryIndex.h` (`libraryEntries`) | Copies every `Song` into `withUris` (~225 MB), allocates a temporary `std::make_shared<BrowserNode>` per song just to build `TrackURI`, and keeps `songs`, `withUris`, `std::set<std::string> used`, and `entries` alive at the same time | Convert `Song` → `TrackURI` directly without `BrowserNode` or `withUris`, use a reserved `std::unordered_set` for `used`, and free `songs` before `index().replace(entries)` | ~450 MB scan peak |
| `NavidromePlaylistSync.cpp` (`syncRatingsToPlaylists`) & `MediaEnrichmentLogic.h` (`CoverCache::kMaxBytes`) | `syncRatingsToPlaylists()` calls `playlist_get_all_items()` across every playlist (mitigated in `luvar-host` by weak `TrackTable` + lazy packed playlists, though it still pulls playlist URLs if not yet fetched). `CoverCache` keeps up to 48 MB in RAM alongside its 256 MB disk cache and `luvar1000`'s own cover caches | Limit rating hints to handles with loaded info; lower `CoverCache::kMaxBytes` (e.g. 8 MB) | Avoids unnecessary playlist IPC; ~40 MB cover cache cap |

## What to follow when a new version comes

`tools/update-navidrome.sh VERSION` fetches a version and replaces `upstream/`. Then:

1. **Build.** A new function that the platforms have to provide shows as an undefined symbol: components are linked with `--no-undefined`.
   They are declared in `NavidromeLibraryPlatform.h` and `NavidromeAudioMuse.h`. CMake also stops if `browser_client` in `linux/client.cpp`
   lacks a function of `IBrowserClient`: pass it on like the others. And it stops if one of its changes finds no place: see whether it is still needed.
2. **Unit tests.** `tests/*.cpp` is built with the few core files that it needs. If one more is needed, add it to `CMakeLists.txt`.
3. **Compare `src/platform/win` of the two versions.** The build cannot notice what is new there:

   | There | Here |
   |---|---|
   | `WinHttpClient`, `SubsonicClientWin` | `linux/client.cpp`: headers, time limits, which errors are tried again |
   | `NavidromeLibraryServiceWin` | `linux/client.cpp`, `linux/system.cpp` |
   | `NavidromePluginWin`, `NavidromeLocalPrefsWin`, `LibrariesPrefsWin`, `BrowserSectionsPrefsWin`, `RadioPrefsWin`, `AudioMusePrefsWin` | `linux/pages.cpp`: the same settings, names, order and defaults |
   | `BrowserWindow`, `BrowserWindowActions`, `BrowserPrompts` | `linux/browser.cpp` |
   | `LyricsWindow` | `linux/lyrics.cpp` |

4. **Settings.** A new one that is kept by its GUID or as `foo_navidrome.…` is taken over from the Windows component without a change.
   Look at `linux/settings_import.h` if one has a path in it, or if its name begins with something else.
5. **Services.** `X::get()` of the SDK ends the whole player if the host has no such service. So look for new ones:
   `grep -ohE '\b[a-z_0-9]+::get\(\)' upstream/src/core/* | sort -u`. In 1.56.0 they are `dsp_config_manager`, `http_client`, `metadb`,
   `metadb_io_v2`, `playback_control`, `playlist_manager` and `replaygain_manager`, and the hint lists have to be `metadb_hint_list_v3`.
6. **Texts.** They come from the core (`tr()`). A text of ours that the core no longer has shows in English.
7. **Memory.** `linux/library_mmap.cpp` and `linux/client.cpp` read the two files that the core saves, `foo_navidrome-library.tsv` and
   `foo_navidrome-songs.snapshot`. If their format or `songSnapshotKey()` changes, all still works, by the core's own way, but takes the memory
   that it took before. So compare `LibraryIndex.h`, `SongSnapshot.h` and that function.

Left out on purpose: the updater, the panel for Columns UI, and the bridge to ESLyric. They have no counterpart here.
