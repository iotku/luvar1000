# foo_navidrome

Source of [foo_navidrome](https://github.com/santiagorod92/foo_navidrome), Copyright (c) 2026 Santiago Rodriguez, [MIT License](LICENSE).

`VERSION` says which version this is, and `COMMIT` which commit, where that is known. The files are as in that version, unmodified
(`CMakeLists.txt` makes a few small changes to a copy in the build folder, see `docs/upstream-notes.md`):
`src/core`, `tests` and `LICENSE`. The updater and everything else in `third_party` are left out, as are the parts for Windows and
the Mac. Change nothing here: `tools/update-navidrome.sh` replaces it all.
