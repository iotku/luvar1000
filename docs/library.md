# The library

An SQLite database, `library.db` in the program's folder under `~/.local/share`. It only holds what
the files say, so it can be deleted and built again; the dates tracks were added are lost.

A scan compares each file's size and modification time with the database, then reads only what is new
or changed, on several threads. Results are stored every 200 files or 5 seconds, and when a scan is
stopped, so the next one reads only the rest. If the player is closed during a scan, it goes on at the
next start, even with *Autoscan* off. Searches run in memory on a snapshot that a scan does not disturb.

The snapshot holds every track, so its size decides how much memory the player takes: 350 to 400 bytes for
a track with 17 tags, 600 to 700 with its place in the album list and a playlist. The whole program takes about
100 MB with 50,000 of them, two thirds of that Qt, FFmpeg and other libraries. Tags and paths are packed
into blocks of 256 KB (`core::Packer`), where an album's folder and common tags are kept once. Small
pieces of memory for each would take several times as much, and leave gaps that cannot be given back.
Whatever refers to a track refers to its whole snapshot, so after a scan everything that keeps tracks
(playlists, their undo steps, the queue, the selection) must move to the new one;
`Playlists::refresh()` does that.

What is large for a moment matters, too: glibc puts it into gaps that were given back before, and keeps those from then on.
So what a server lists is packed as it arrives, a playlist goes to a component in the form in which it is sent
(`PlayerState::List::add()`), and `Controller::giveBackMemory()` follows whatever took much. With 194,000 tracks of a
server in one playlist, the player's own memory is about 130 MB while it plays and 120 MB after that.
Tracks that a component puts into a playlist are packed, too, and a second after the last of many, those that the library
has under the same address are replaced by the library's.

When more than 10,000 entries leave the playlists at once, what they took is given back a second later. Undo keeps
24 bytes for each. Emptying a grouped playlist of 194,000 tracks takes the player from 170 to 123 MB.

The album list sorts everything once for each view, a second or so for 200,000 tracks. Its filter then only takes
away from that, and searches on up to 8 threads; `ui-test filter COUNT` measures it.

Facets reads the values of each column once, less than a second for 200,000 tracks and three columns, and keeps them as
numbers. Choosing something only counts those again, a few milliseconds.

Components take memory in their own processes, `luvar-worker64.exe` and `luvar-worker32.exe`, 20 to 30 MB each before
they do anything. Playlists, recent sound and Direct3D only take memory once a component uses them. foo_navidrome keeps a list of the server's songs (about 1 MB for 1000) and up to 48 MB of covers. So a
component that wants to know what is played has one worker for that, its library's window, decoding and covers. Decoders
share one, which starts with the first file that needs it. Preferences and scans use workers that end with them.

- Hidden files and folders are skipped. Links are followed, each folder once.
- If a library folder is missing, empty or partly unreadable, none of its tracks are removed. It is
  probably a drive that is not connected.
- *File types* in *Preferences > Media Library* leave files out by name, such as `*.cue;*.ogg`. *Restrict to*
  names the only ones wanted. At first `*.cue` is excluded, so an album that is one file with a sheet beside it is there
  as that one file. Empty *Exclude* to have its tracks. Cue sheets that are opened or added to a playlist are not affected. Which files
  such a sheet names is still known, so that moving them without it is noticed.
- The tracks of a folder that is removed are hidden at once. The next scan deletes them from the database.
- A file with a cue sheet in its tags gives one entry per track.
- A file that cannot be read is reported once, and tried again when it changes. A `.cue` file is also
  tried again when something was added to its folder. Files that need a component get another try each
  time the program starts, and all do after an update.
- If a file cannot even be opened, as when a share goes away during a scan, what is known of it stays.
- Folders are looked through 8 at a time, as on a network nearly all of the time is waiting.

- A `.cue` file gives one entry per track, which plays from the audio file it names. They
  stand for that file, which is not listed as well unless the sheet has only one track in it: then the
  file is listed, with its own tags, and not the sheet's track. Of several sheets for one file, that with
  the most tracks is used. The same holds for folders added to a playlist. A sheet whose audio is
  missing is reported.

`luvar-library watch` keeps the library up to date while it runs. It scans about two seconds after the
last change. Network drives do not report changes made by other computers; scan those by hand.

`luvar-library` leaves out files that need a decoder component. The player has them in the library.

## Damaged files

`luvar-library verify FILE...` decodes files and says which are damaged or cut short. Nothing is changed.

## Tags

`luvar-library tags FILE` shows them, `luvar-library tag NAME=VALUE... FILE...` changes them. Fields
that are not named, and pictures, stay as they are.

- The change is made to a copy beside the file first, and stops there if anything is wrong. Then only what differs is written
  into the file, which so keeps the date of its creation, and the copy is removed. This needs room for one more copy of the file.
- If the disk is full, that is an error, and the file stays as it was.
- If the computer stops during that last step, the whole file is in the copy: `.tagging-`, six characters, and the name of the file.
- If a program has the file open and its sound would have to move, for example because a cover is added to the track that plays, the
  copy takes the place of the file. It then has a new creation date. The same happens on drives that cannot tell whether a file is open.
- `tracknumber` and `totaltracks` are separate fields even where the file stores `3/12`.
- Tested with FLAC, MP3, Ogg Vorbis, Opus, M4A, WAV, AIFF, WavPack, TTA and WMA.
- MP3 files keep the kinds of tags that they have, and an edit reaches all of them. Files without any get ID3v2.4 and ID3v1.
  ID3v2.3 stays ID3v2.3 unless it cannot hold a value, such as a date of only year and month: then the tag becomes
  ID3v2.4. Of APE tags beside ID3v2, only fields that they already have are changed.
- `luvar-library mp3-tags FILE...` shows the kinds, `luvar-library mp3-tags id3v2.3+id3v1 FILE...` puts the tags into these.
- WMA holds a single title, artist, copyright and comment, so several values are joined with `; `.
- TTA files with APE tags are refused, because TagLib cannot see those tags.

## Moving, renaming and copying

`luvar-library move FOLDER PATTERN QUERY` names files by title formatting, and `copy` does the same with
copies. Both only show what would happen until `--go` is added.

- Nothing is ever replaced. A file whose new name is taken is reported and stays.
- `/` in the pattern makes folders, `/` in a tag becomes `-`. Names never start with a dot.
- `--others` takes covers and other files along when all music in a folder goes to one new folder.
- Folders left empty are removed, but not the library's own.
- Files that a `.cue` file refers to stay where they are, as the sheet would no longer find them.
- The library and the saved playlists follow a move. Moving to another drive copies first, then removes.
