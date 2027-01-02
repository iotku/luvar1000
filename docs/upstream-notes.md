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
| `LibraryIndex.h` | Loads the whole `foo_navidrome-library.tsv` into a `std::map` (~120–145 MB for ~200k tracks) | Binary search a read-only `mmap` of the sorted TSV | `linux/shims/linux_library_index.h`, swapped in by CMake |
| `SongSnapshot.h`, `SubsonicCore.cpp`, `CoreBrowserClient.h`, `NavidromeLibraryFilesystem.cpp` | Buffers all `search3` JSON pages before parsing, slurps the whole snapshot file at once, keeps a permanent `m_songsData` copy (~225 MB), and copies all `Song`s + `BrowserNode`s in `rebuildRoot()` | Batch-stream `getAllSongs` (4 pages at a time), stream snapshots to/from disk without pinning `m_songsData`, and build library entries directly from `songs` | `linux/shims/linux_song_snapshot.h` and `linux/shims/linux_subsonic_songs.inc`, wired by CMake |
| `MediaEnrichmentLogic.h` | `CoverCache` keeps up to 48 MB in RAM alongside its 256 MB disk cache and the player's own cover caches | Lower in-RAM cap to 8 MB | Replaced by CMake |
| `NavidromePlaylistSync.cpp` | `syncRatingsToPlaylists()` enumerates every playlist, pulling all playlist entries over IPC into `luvar-host` even though hints there do not update the player's playlists | Update only the currently playing handle | Replaced by CMake |

*Menus* is only our own taste, and nothing for upstream: its commands are in *File*, and we have them in *Library > Navidrome*. *Open Navidrome
Browser* is only for keys here, as *Library > Navidrome Browser* does the same. CMake changes where they are.

Seen in passing, and of no concern for Linux: *Album Info* in `src/platform/win/BrowserWindow.cpp` opens a fixed Last.fm address, the
one of "Back in Black", in place of `info.lastFmUrl`. Our browser shows the album's own.

Also seen, the same on all systems: since 1.56 the list of songs is only fetched again after the server has scanned its files. So a
rating or star that was just set shows in playlists at once, but in the library not before the next scan.

## What to follow when a new version comes

`tools/update-navidrome.sh VERSION` fetches a version and replaces `upstream/`. Then:

1. **Build.** A new function that the platforms have to provide shows as an undefined symbol: components are linked with `--no-undefined`.
   They are declared in `NavidromeLibraryPlatform.h` and `NavidromeAudioMuse.h`. CMake stops if one of its changes finds no place: see whether it is still needed.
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

Left out on purpose: the updater, the panel for Columns UI, and the bridge to ESLyric. They have no counterpart here.
