# The library

An SQLite database, `library.db` in the program's folder under `~/.local/share`. It only holds what
the files say, so it can be deleted and built again; the dates tracks were added are lost.

A scan compares each file's size and modification time with the database, then reads only what is new
or changed, on several threads. Results are stored every 200 files, so a stopped scan continues where
it was. Searches run in memory on a snapshot that a scan does not disturb.

- Hidden files and folders are skipped. Links are followed, each folder once.
- If a library folder is missing, empty or partly unreadable, none of its tracks are removed. It is
  probably a drive that is not connected.
- A file with a cue sheet in its tags gives one entry per track.
- A file that cannot be read is reported at every scan.

Not done yet: separate `.cue` files, files that need a decoder component, and watching folders for changes.
