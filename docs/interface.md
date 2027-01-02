# The graphical interface

`build/luvar1000` starts it. Files, folders and playlists on the command line are added to the
active playlist. `cmake -DUI=OFF` builds without it, and then without Qt.

| Part | Does |
|---|---|
| Toolbar | Menus, playback buttons, order, a small spectrum, volume and seeking, in one row. In a narrow window the others shrink first, then the menus; the playback buttons always stay. The parts can be dragged around. A right-click offers to lock them in place, to hide or show each, and to reset them all. Off at first: switchers for the DSP preset, the output device, the playlist, ReplayGain and the stream (in files with several, such as languages), a box to search the library (Enter opens the results), an oscilloscope (one wave of all channels), a peak meter, a VU meter, and layout editing mode. While bit-perfect output is attempted, the ReplayGain switcher is off, like the volume. *Customize buttons* puts any command of the menus among the playback buttons; most have an icon, with the name as a tip, and the others show their name. |
| Quick setup | On the first start, and under View > Layout: whole layouts, colours and playlist styles to choose from. What is in use is selected, and stays until something else is. |
| Album list | The library as a tree, in one of six views. View and filter are below it. The filter takes the same queries as the search. Double-click a track to add it; right-click or drag anything. The numbers count files, however many tracks a cue sheet makes of one. |
| Facets | The library as columns of values, such as genre, album artist and album. Each column shows what is left by those before it; Ctrl and Shift choose several values. What is chosen appears in the playlist "Library selection", which is replaced each time; other playlists stay as they are. Double-click or Enter plays it. Right-click a column's header to change, add or remove columns, also with a pattern of your own, or to do without that playlist: a double-click then adds to the active one. A file with several genres or artists counts for each. In the *Library* menu, in *Quick setup*, or as a panel. |
| Tabs | One per playlist. Drag to reorder, double-click to rename, right-click for the rest. Tracks and files can be dropped on a tab, or beside the tabs for a new playlist. While they are held over a tab, its playlist opens. The right-click menu also makes an autoplaylist of a playlist, changes what one looks for, and makes copies. |
| Playlist | Double-click plays. Drag to reorder, or drop files on it. Clicking a column's header sorts the playlist, or with album headers and the like, the tracks below each header. Undo reverts it. Drag a header to move the column. Right-click the headers to choose columns, their alignment, album headers and covers. |
| Status bar | The track, its decoder, and the output: sound server, device, "exclusive" or "direct" if no other program shares it, the rate that the device runs at now, and "bit-perfect" whenever it is. The rate is left out for ALSA names such as `default`, as what is behind them may convert. The tooltip has what the device is given, the buffer size PipeWire uses, and why it is not bit-perfect. Clicking the decoder opens its settings, or the list of decoders for the built-in one. Clicking the output opens its preferences. A double-click on the text shows the playing track in its playlist. A right-click can add how long what is selected is (or the whole playlist), and the volume. |

*File > Open...* puts the files in place of what is in the active playlist and plays them at once; Undo brings the
others back. *Add files...*, *Add folder...* and *Add location...* add to its end and play nothing.

Keys in the playlist: Enter plays, Delete removes, Q adds to the playback queue, Alt+Enter shows
properties. Media keys work while the window has the focus,
and otherwise through the desktop: the player tells it what is played (MPRIS), so that the player widget in
the panel, the lock screen, KDE Connect and `playerctl` show and control it. Shuffle there is "Shuffle
(tracks)"; the addresses of tracks from servers are not told.

Settings are in `~/.config/luvar1000/luvar1000.ini`; the library and playlists are in
`~/.local/share/luvar1000/`, shared with `luvar-library`. Columns, window title and status bar use
[title formatting](titleformat.md), which here also knows about playback:

`%isplaying%`, `%ispaused%`, `%playback_time%`, `%playback_time_remaining%`, both with `_seconds`,
`%list_index%`, `%list_total%`, `%playlist_name%`, `%queue_index%`, `%queue_indexes%`

## Network shares

File dialogs are the desktop's own (through xdg-desktop-portal), so they list the same places as its
file manager. `QT_QPA_PLATFORMTHEME`, if set, decides instead. Files dropped from a file manager as
`smb://` or `sftp://` are played from where they are mounted: by the system (`mount.cifs`), by GNOME
(needs `gvfs-fuse`) or by KDE (needs `kio-fuse`). These mounts last until logging out. The player
has the desktop mount the share again when a track, or a folder of the library, is needed from there. Passwords have to be
saved in the desktop's wallet or keyring. As KDE used a folder with another name each time up to version
5.1.1 of kio-fuse, tracks there have a path through a link in `~/.local/share/luvar1000/shares`. For a music library, mounting the share permanently (`/etc/fstab`) is still
faster and safer; in the Flatpak on KDE it is the only way up to that version. Changes made on a share by other computers are
found at the next start or by *Library > Rescan folders*, not at once.

## Internet radio

*View > Internet Radio* has the stations that were used under *Known stations*. *Search* looks in the public list of
[radio-browser.info](https://www.radio-browser.info), the most popular first, by name, country, language and tag, or
several of them together. The last three are lists that one can also type into: initials such as "uk", missing letters
and small mistakes find the entry, and Enter takes the best one. *Play*, Enter or a double-click puts a station into the playlist *Internet
radio* and plays it; *Add to playlist* uses the current one. What is searched
for goes to that service, and which station is played, as it asks for that to count listeners.

*File > Add location...* (Ctrl+U) takes the address of a station (`http://` or `https://`), of its `.pls`
or `.m3u` file, or of a file on a web server. Addresses can also be dropped, given on the command
line, or be in playlist files.

- The song that a station announces is shown when it is heard, in the window title, the playlist and
  the properties panel. The station's name then takes the place of the album.
  Some stations announce none.
- "Buffering" in the status bar means that the server is slow. A broken connection is made again, for
  about a minute; the status bar then says "Connection lost, trying again", and *View > Console* why.
- A station cannot be sought in. After a long pause, it goes on where it was and then skips ahead.
- MP3, AAC, Ogg (Vorbis, Opus, FLAC) and HLS.
- *Preferences > Networking* sets a proxy, and whether certificates of `https://` servers are checked, which they are at first.
  A server with a certificate that it made itself is refused until this is turned off or the system trusts its certificate.
  The password for a proxy is kept in the desktop's password store (KWallet, GNOME Keyring or another with the Secret Service).
  Without one, it is only kept until the player is closed. One that an older version wrote into the settings file is moved
  to the store. *Saved Passwords*, below that page, lists what is there and removes it, at once.

## Music servers in the library

If a component gives access to a server as a folder, its music can be in the library like that of any
other folder: in the album list, filters, searches and autoplaylists. The list is kept here, so
looking through it does not wait for the server. For foo_navidrome:

1. Set the server in *Preferences > Tools > Navidrome*.
2. In *Preferences > Media Library > Library viewers*, select its viewer and press *Add to Media Library*, then
   *OK*. The same by hand: *+ Network* in *Preferences > Media Library*, with `navidrome://` and any name.

The list is fetched with each scan: at the start if *Autoscan* is on, and by *Rescan folders*. While the
server cannot be reached, everything stays as it was.

## Large libraries

The window opens first and the library is read after that. During a long scan, what has been found
shows up in the album list every now and then. *Autoscan library for changes* in *Preferences > Media
Library* covers the start as well as while the program runs. Without it, *Rescan folders* finds them, or
*Rescan* on that page, which takes only the selected folders if there are any. A scan cut short by
closing the program goes on at the next start. Adding a
folder scans only that folder, and editing tags reads only the files that were edited.

## Adding files

Added files are listed at once, by name. Their tags are read afterwards, eight files at a time, and
appear as they come in; playing need not wait for them. A file that turns out to hold several tracks
becomes those, and one that cannot be read
stays, with a message in the console. It is read again when it is played, as its decoder may have been set up since, and
when a component is installed that plays such files. Pictures and texts that are dropped along with music do not stay.

## Playlist styles

The plain list is the default. Quick setup, or a right-click on the column headers, offers:

- **Group by album**: a header above each run of tracks from one album. The pattern can be changed
  under *Preferences > Display > Default User Interface > Playlist View*, which also has the columns. Clicking a header selects its tracks.
- **Album cover**: a column with the cover beside each album. The column takes the room that the others leave free, wherever
  it stands, and at least the width that it was given. *Album cover fills free space*, with a right-click on the column headers, turns that off.
  The cover fills the width of the column and keeps its shape, but is no higher than the album's tracks. Beside a short album it may be
  as high as the column was made wide, and empty rows make room for that. They are like the space below the list: a click there selects nothing, and what is dropped there goes to the end of the album. Albums without a cover take no extra room.
  *Fit covers into a square*, in the same menu, gives wide covers as much room as the others.
  In the column settings its pattern is `%album_cover%`.

Right-click the column headers for more:

- *Columns* has a tick for each column that is shown. The one clicked can be aligned to the left, the centre or the right under *Alignment*.
- *Grouping* chooses what the headers go by. By album or by folder, covers are shown as well, and with *None* they go; other groupings
  leave them as they are. Once you turn *Album cover* on or off yourself, it stays that way, until you choose one of the
  playlist styles or the defaults of the page. Under *More...* one can add columns and groupings with patterns of one's own; they are
  listed with the others, and stay when they are hidden.
- *Fit columns to the window* keeps the columns together as wide as the playlist. Widening one takes the room from those to its right,
  and from the album cover if there is nothing else.

In the pattern of a column, `<text>` is dimmed and `>text<` is highlighted; `<<` and `<<<`, or `>>` and `>>>`, make it stronger. Put
these characters in quotes, `'<'`, to show them. In tags they are only text. `$rgb(255,128,0)` and the other
[colour functions](titleformat.md#colours) work, too.

Headers and covers only show the playlist's order and never change it, so an album whose tracks are apart appears
more than once. Clicking a column's header then sorts within each album, or whatever the headers go by: the groups keep their order, and
tracks that were apart come together where the group first appears. *Edit > Sort* always sorts the whole playlist.

## Properties

Alt+Enter shows the tags of the selected tracks. A value that is typed is for all of them; *Apply* writes the changes, which are
bold until then, and *Library > Undo file changes...* takes them back. *Tools*, or a right-click on a field, has more:

- *Edit...*, or a double-click on a field's name, opens its value in a window: one for all tracks, or one for each.
- *Copy fields* and *Paste fields* go through the clipboard, a line such as `album: Letters` for each. Other text is pasted into the selected fields.
- *Auto track number* numbers the tracks in the order in which they were selected, anew in each folder, and says how many there are.
- *Automatically fill values...* reads fields out of the names of the files, or of anything else that title formatting gives,
  by a pattern such as `%tracknumber% - %title%`.
- *Discard changes* goes back to what was last read or written.

The *ReplayGain* tab has the gains and peaks of each track. A double-click changes a value; *Set value...* and *Remove values*, or
*Delete*, are for all that are selected. Tracks of a cue sheet are only shown, and Opus files hold no peaks.

## Album list and Facets

*Preferences > Media Library > Album List* and *Facets* change what these show and do:

- The views of the album list, and the columns of Facets, as names with patterns. In a view, `|` separates the levels of
  the tree, and `%folder_structure%` as the whole pattern stands for the folders on the disk.
- *Additional Sections*, lists of albums above *All Music*: *Starred*, *Recently Added*, *Most Played*, *Recently Played* and *Random Albums*, each with up
  to 100 albums, except *Starred*, which has all. They are all on at first. Their tracks are
  not counted again in *All Music*, and adding *All Music* adds each track once. A list with nothing in it is not shown. *Starred*
  has the songs that are starred on a Navidrome server, as of the last scan. The others go by what this player knows: when a track came
  into the library, and what was played here, not in other programs. A right-click on *Random Albums* chooses others.
- What a double-click (or *Enter*) and a middle click do: add to the current playlist, replace it, replace and play it, or make a new one.
- A playlist that always holds what is selected, *Library selection* for Facets. The album list has one too, off at first.

## The command line

`luvar1000 [OPTIONS] [FILE...]` opens files, folders, playlists and addresses. If the player runs already, that one does what is
asked for, so options such as these can be bound to keys of the desktop or used in scripts:

| Option | Does |
|---|---|
| `--play`, `--pause`, `--play-pause`, `--stop`, `--next`, `--previous`, `--random` | as the buttons |
| `--add` | only adds the files to the current playlist |
| `--show`, `--hide` | the window. It goes to the notification area, or is minimised if there is none |
| `--quit` | ends the player. If it does not run, nothing happens |
| `--command NAME` | something from the main menu: `--command "Edit / Sort / Reverse"` |
| `--playlist-command NAME` | something from the menu of tracks, for the selected ones: `"Convert / Phone"`, with a preset of that name |
| `--playing-command NAME` | the same for the track that plays: `"Playback Statistics / Rating / 4"` |
| `--track-command NAME` | the same for the files given, which are then not opened |
| `--list-commands` | the names of all of them. A component's are there, too |

Upper and lower case, the dots at the end and spaces around the slashes do not matter. An unknown command is an error, with exit code 1;
one that asks something first, such as for a folder, opens its window. If the player does not run, it is started, and then does it.

## Files from other programs

A file opened with the player from the file manager or the command line plays at once, in a playlist of its own, *Opened files*; the
next one takes its place there. *Preferences > Shell Integration* changes that: they can also replace what is in the
current playlist, or only be added to it. *File types that
open with* the player are written to `~/.config/mimeapps.list`, where all desktops look; a type that is turned off
goes back to the program that had it before. That needs an installed player, and does not work in the Flatpak: there, use the desktop's settings.

## Reset

*Reset page*, at the bottom of *Preferences*, sets the page that is shown back to how it was at first, and *Reset all* does so with all
of them. It counts after *Apply* or *OK*. Music folders, playlists, presets, components and their settings, and the desktop's file types stay.

## Colours and fonts

*Preferences > Display > Default User Interface > Colours and fonts* has the theme (the system's, light or dark), and on top of it
a colour of one's own for text, background and selection. These three are for lists and panels; the rest of the window
keeps the theme's. The playlist, the album list with Facets, the playlist tabs and everything else can each have a font.
*Default* takes a choice back. Quick setup offers the three themes too, and choosing one there removes the colours, not the fonts.

## Themes

*Import...* and *Export...* in *Preferences > Display > Default User Interface* read and write a file with the layout, the toolbar, colours and fonts,
and the columns and grouping of playlists. When importing, one chooses which of them to use. Files from *View > Layout > Export
layout* have all but colours and fonts, and *Import layout* there takes only these from a theme. Themes of foobar2000 (`.fth`) go through *Import layout*, see below.

## Advanced options

*Preferences > Advanced* lists what few people need: how much is read ahead, how long to wait for servers, which
files are covers, which kinds of tags new MP3 files get, and whether a ReplayGain scan looks for peaks between the samples. Click a value to change it. What differs from the default is bold.

## Layout

Everything between the toolbar and the status bar can be rearranged. With *View > Layout > Enable
layout editing mode* on, a right-click on any part offers to replace, add, cut, copy, paste, remove
or move it, and *Parent* does the same for what is around it. *Undo layout change* takes back any of it.

*Split left/right* and *Split top/bottom* make room beside or below any part: it stays as the first half, and the other half is empty until
an element is chosen there with *Replace UI element*. *Put into tabs* does the same with tabs. *Change to*, on a splitter or tabs, turns it
into another kind with the same parts.

Toolbars and playlist tabs are attached to a panel: *Toolbar above* and *Playlist tabs above*, in the menu of the panel and in theirs, put
them there and take them away. The panel stays. *Remove Toolbar, keep Playlist view* does the same, and *Remove this toolbar* in the
toolbar's own menu works without the editing mode. The frame around what was clicked leaves out the panel below.

A coloured bar above the layout shows that the mode is on. Panels do not react to clicks meanwhile;
splitters and tabs do. *Done* in the bar or Escape ends it.

| Element | |
|---|---|
| Splitter, left/right or top/bottom | Holds any number of others. *Lock width* or *Lock height*, for a part of it, keeps that size when the window changes, and its edge from being dragged. |
| Tabs | Holds any number of others, one shown at a time. |
| Playlist tabs | One tab per playlist, above one other element. |
| Toolbar | A toolbar above one other element, such as a playlist switcher over the playlist, as wide as that. A right-click chooses its parts, which are those of the main toolbar but for the menus; they can be dragged, and are locked together with the main one. Its buttons are its own: *Customize buttons* starts with none, and shows those that are added. Without any part it stays as an empty strip. |
| Playlist view, playlist manager, album list, Facets | |
| Library search | The same as *Library > Search*. It keeps what was found, also in another layout, and follows changes of the library. |
| Artwork | Embedded pictures, else front, cover, folder or album (.jpg, .png, .gif, .bmp) next to the file; *Preferences > Advanced* changes names and order. For tracks of a music server, what its component provides. A right-click chooses the front, the back, the disc or the artist instead; each panel remembers its own. |
| Item details | A text about the same track, by a pattern of your own with fonts and colours. Right-click to edit or align it. |
| Selection properties | Tags and details. Double-click a tag, or press F2, to change it. The files only change with *Apply*, which appears below then, beside *Discard*; until one of them is chosen the panel stays with its tracks. *Library > Undo file changes...* takes it back. The parts are *Metadata*, *Location*, *General*, *ReplayGain* and *Playback Statistics*; a right-click hides or shows each. For several tracks they say what these have in common, and sums. This and artwork prefer the selection, or the playing track if so set; right-click them. |
| Waveform seekbar | The whole playing track: how far its samples reach, and darker how loud it is. Click, or drag and let go, to go there; the right button calls it off. The panel reads each track once when it is first played, and keeps the result in `~/.cache` (in a Flatpak, its own) until the file changes. If you go far ahead in a track that is slow to decode, it continues from there and fills in the rest afterwards. For a track from a server it fills in as the track arrives, without asking the server for it again; radio stations have none. |
| Spectrum | What is being heard, 50 Hz to 20 kHz, 0 to -60 dB, with falling peaks. |
| Spectrogram | The same notes over time, low ones at the bottom, the brighter the louder (down to -90 dB). It moves to the left, and stands still while nothing plays. |
| Oscilloscope | The waveform, 25 ms of it, one line per channel. |
| VU meter | Loudness of each channel over 300 ms, and the highest sample as a line that falls slowly. A full-scale sine is 0 dB in both. |
| Peak meter | The highest sample of each channel, at once. A line stays at the highest of the last second, then falls. |
| Equalizer | The player's own, as in *View > DSP > Equalizer*. It changes the first one among the active DSPs. Where it does not fit, it scrolls. |
| Playlist Manager | The playlists, as in *View > Playlist Manager*. A click shows one, a double-click or F2 renames it, Enter plays it, Delete removes it, dragging reorders them. The one that plays is bold. *Columns* in its right-click menu puts the number of tracks, the duration and the size beside the names, and *Edit own columns...* there makes others by a pattern, see below. Tracks and files can be dropped on it as on the tabs. |
| Console | As *View > Console*. Right-click to copy or clear what is shown. |
| Scratchbox | Room for notes. The text is kept with the settings, not in the layout, so it is not part of an exported theme, and every Scratchbox shows the same. |
| Scripted panel | Drawn and run by a JavaScript program, in the way of the Spider Monkey Panel component. See [scripted panels](scripted-panels.md). |
| Those of components | Visualisations of installed components, by their names, after ours, and at the end their other panels, such as one with lyrics. |

Own columns of the playlist manager are [title formatting](titleformat.md) with fields of the playlist: `%name%`, `%tracks%`, `%duration%`,
`%duration_seconds%`, `%size%`, `%size_bytes%`, `%index%`, `%is_active%`, `%is_playing%` and `%is_automatic%`. For example,
`$if(%is_automatic%,auto,)` marks autoplaylists.

A right-click on the spectrum chooses the number of bars, the range, bars, an area or a line, whether peaks and scales are shown, and how fast
it falls; on the spectrum and the spectrogram how finely notes are told apart (less detail follows the music faster), whether frequencies are spaced by
octaves or evenly, and the lowest one; on the oscilloscope how long a piece it shows, and on
the spectrogram its speed and range. Each panel remembers its own.

A double-click shows a visualisation on the whole screen, until another double-click or Escape. The cursor hides there after three seconds without a move. That
also works in the toolbar and in the windows from *View > Visualizations*. All show the sound
before the volume slider, and nothing for DSD sent as DoP.

### Visualisations and panels of components

Visualisations are in *View > Visualizations*, below ours, and among the elements of a layout. Other panels, such as one with lyrics,
are in *View* itself, and come last among the elements. Those of a component that has DSPs are not listed: they are
the settings of its DSPs, which the DSP manager opens. Each panel or window has a worker of its
own, which draws where nobody sees it and sends pictures, so this works under Wayland, too. While a panel cannot be seen, its worker rests.
Mouse and keys go to the component, but the player's shortcuts stay the player's. F11 shows it on the whole screen, as does
the last entry of the component's own menu; F11 or Escape leaves it.
Each panel keeps its own settings, in the layout; windows keep theirs apart from those. If a worker stops, the panel says so and offers to try
again. A panel whose component is not installed keeps its place and says what is missing. Some components
open a window themselves instead; those are only in the menu.

*Export layout* writes JSON. `toolbar` has the main toolbar: its `bars`, its `buttons`, and in `state` where each part is. Importing such a file replaces
the toolbar, too, but does not hide the menu, and *Undo layout change* brings both back. A file without it, as up to version 0.1.9, leaves the toolbar alone.
`playlist` has the columns and grouping of playlists in the same way; files up to version 0.3.0 do not have it, and leave them alone.
In `layout`, each element has a `type`, containers have `children`, and `sizes`,
`titles` or `locked` for them. Elements this version does not know are kept and shown by name:

    {"version": 1, "layout": {"type": "horizontal", "sizes": [280, 820], "children": [
        {"type": "album_list"},
        {"type": "playlist_tabs", "children": [{"type": "playlist"}]}]}}

## The Columns interface

*Preferences > Display > Interface* offers a second interface, for people used to layouts of captioned panels. It is made of the same panels and
adds a few things. Each of the two has a layout, toolbars, playlist columns and groups, colours, fonts and Facets columns of its own; changing back brings
everything back as it was.

- **Captions**: a click on the caption of a panel in a splitter hides the panel but for its caption, and another one brings it back as large as it was.
  A right-click on it also locks the panel's size, or removes the caption. In the layout editing mode, *Caption*, *Locked size* and *Rename caption...* do this for any
  panel in a splitter. If all panels of a splitter are locked, the last one fills what is left.
- **Groups in several levels**: *Preferences > Display > Columns User Interface > Playlist View* takes one pattern for each line, the outermost first. A track for which a
  level is empty has no header there. A click on a header selects all that is below it.
- **Item details** understands `$rgb(200,80,0)`, `$set_format(font-size: 14; font-weight: bold)`, `$reset_format()`, `$set_font(Sans,14,bold;italic)` and
  `$reset_font()` in its pattern, and `%default_font_size%` and `%default_font_face%`. Columns of the playlist know them, too; their rows stay as high as they are.
- **Colours of rows**: *Playlist View > Colours* takes a script that is asked for each row and header, and a column can go on from there with its own. See
  [Colours of rows and cells](titleformat.md#colours-of-rows-and-cells).
- **Playlists**: a column can be *Only in* or *Not in* some playlists, by their names with `;` between them. `*` stands for any text, as in `Radio*`.
- **Caption at the side**, in the same menus: the caption takes a strip of the width instead of the height.
- **Colours and fonts of single panels**: *Preferences > Display > Columns User Interface > Colours and fonts*. *Colours of* chooses a kind of panel; what is not set there is as
  for everything. All panels of a kind look the same.
- **Pinned columns**: a right-click on the header of a column > *Pin to this menu* puts it into that menu itself, where one click shows or hides it, instead of below *Columns*.
- **Facets in several places**: a right-click on a header in a Facets panel > *Own columns, linked with other such panels*. Each of them shows what is left by those before it in
  the layout, and the playlist "Library selection" has what is chosen in all. *Filter box* hides the line for typing above the first of them.
- **Hide by itself**, in the menu of a caption: the panel is open only while the mouse is on it or its caption.
- **Sorted by**: a column can have another pattern for a click on its header, such as one that shows a rating as stars and sorts by its number.

### Themes of the original's default interface

*View > Layout > Import layout* and *Preferences > Display* take the `.fth` files that foobar2000 exports from its Default User Interface. Before anything changes, a
list says what is taken over and what is not. It goes into the Default interface; *Undo the last import* in *Preferences > Display* brings back how that was before.

| Of the file | Becomes |
|---|---|
| Splitters, with locked sizes; tabs with their titles; playlist tabs | The same. Splitters in splitters of the same direction become one |
| Playlist view | Ours, with the columns: those that every playlist has, and those of one's own with name, pattern and width. Groups are turned off if the file has none; others are not read |
| Album list, artwork | Our panels, with the view and the kind of picture (front, back, disc, artist) |
| Selection properties, library search, console, equalizer, spectrum, spectrogram, oscilloscope, peak and VU meter | Our panels, with our options, and the number of bars of the spectrum |
| Panels of components | The panel, with its settings, if an installed component has it. If not, a place with its name, which is filled when such a component is installed later |
| Colours | Text, background and selection, with the light or dark theme, if any was chosen |
| Fonts | Those of the playlist, of lists, of the playlist tabs, and the general one |
| Status bar text | The same, unless it is what a new installation has |
| Toolbars | Order, and which are shown. Buttons for commands that both programs have, with icons of our own. Those within the layout stay above their panel, but for menus. Not: widths, rows, and the switchers and meters, whose numbers are not known; the list names those |

It is written from [notes about four real files](fth-format.md), which all open. The notes were checked against pictures of two of them in the original.

### Layouts from Columns UI

*View > Layout > Import layout* and *Preferences > Display* also take the `.fcl` files that Columns UI exports. The reader was written from
[notes about them](fcl-format.md). Five real ones open, but their themes are made of components that are missing here, so little of their look arrives.

Before anything changes, a list says what is taken over and what is not. A file may hold several layouts, of which one is chosen. All of it goes into the
Columns interface; *Undo the last import* in *Preferences > Display* brings back how that was before.

| Of the file | Becomes |
|---|---|
| Splitters, tabs, captions, hidden and locked panels | The same, also captions at the side |
| Playlist view, playlist tabs, switcher, artwork, item details, item properties, spectrum, album list | Our panels |
| Filter panels | Columns of a Facets panel. In several places, or with captions, a panel each, which are linked in the order of the layout |
| Buttons, seekbar, volume, playback order, filter search and output device within the layout | Toolbars there, as high as they need. Those in a row, or one above the other, become one. Menus stay at the top of the window |
| Panels of components | The component's, once it is installed, but not with the settings in the file. Until then, ours for spectrums, meters and waveforms, and else an empty place with the panel's name |
| Toolbars | Order, rows, widths and which are shown, and the buttons for commands that both programs have. Filter search searches the library |
| Artwork beside the groups | A column with covers, also if a file of an older version does not say so |
| Columns that share the width | The same |
| Columns and groups | Name, pattern, width and side; each level of groups. Colours in their text, patterns for sorting, and scripts for colours. Columns that are only for some playlists, too. Hidden ones can be chosen with a right-click on the headers, where pinned ones come first. Fonts in the text of columns, but not in that of groups |
| Variables of the playlist view | Are put into the patterns that use them |
| Colours | Text, background and selection, with the light or dark theme; also those of the playlist, filters, playlist switcher, item properties, item details and artwork. Not: those of the album list, as its number in the files is not known |
| Fonts | Those of the same panels and of the playlist tabs. Not: those of headers and groups. A font that is not installed is reported |
| Window title, status bar text | The same |

A file that is cut off or damaged is refused. If only one part of it is damaged, the others can be taken over, and the list says so.

In a layout file, a panel in a splitter can have `caption`, `beside` (the caption is at the side), `hidden`, `locked`, `hides` (by itself; each `true`) and `title`. A Facets panel can have `columns`, a list of titles with patterns such as
`[["Genre", "%genre%"]]`, and `filter` (`false`: without the line for typing).

## Components

*Preferences > Components* installs Windows components (`.fb2k-component`, `.zip` or `.dll`) into
`~/.local/share/luvar1000/components/`. DSPs, decoders, library viewers, panels (visualisations and others) and commands for tracks are supported; others are listed as unsupported.
This needs Wine and the workers from `tools/build-worker.sh`, which are looked for in
`$LUVAR_WORKERS`, then `../lib/luvar1000/worker`, then `../worker/build`, from the program's folder.
A component's 64-bit version is used if it has one, else its 32-bit one. Both kinds can be mixed.

- What a component offers is asked once and remembered. *Check again* asks anew.
- A component that wants to know what is played, such as foo_navidrome for scrobbling, has a worker for that from the first
  track on, which takes memory. One that has nothing but visualisations only gets one while a panel or window of it is open.
  *Tell it what is played in the background* in its right-click menu changes that for either kind, at once.
- The pages of a component are in the tree of *Preferences* where its instructions say, such as below
  *Tools* or *Media Library*; what it adds to the advanced ones is below *Advanced*. They are shown in place, also under
  Wayland: the component draws them out of sight, and the player shows the picture and passes on clicks and keys. *OK* and
  *Apply* hold for them, too. *Open in a window...* is for what does not work that way, such as controls that
  look for the mouse pointer themselves; menus of a page appear at the edge of the screen. Pages and windows of components
  have the colours of the player, and change with them; what a component paints in colours of its own stays. *Settings...* on *Components*, or a double-click, opens the same window. What changes is heard at once:
  a track that the component decodes is opened again where it is. A stream is not, as connecting takes a while; there it holds the next time. They are kept in
  `~/.local/share/luvar1000/component-settings/`.
- Files that decoders play are added to the library and can be opened like any other. A component is
  preferred over the built-in decoder for the same kind of file, unless *Preferences > Playback > Decoding* has another
  order. If it fails there, the built-in one plays the file, and the console says so once for each kind of file.
- *Preferences > Playback > Decoding* lists all decoders: those of components, and the built-in ones for each kind of
  file. The first one that is on and knows a file plays it; dragging a row changes the order. A component with several
  decoders is one row. Files whose decoders are all off stay in the library, but do not play. Tags are read
  regardless, and internet radio always uses the built-in decoder. *FFmpeg* below it has what the built-in decoders can be told;
  what plays is opened again if that matters to it.
- *Preferences > Media Library > Library viewers* lists the libraries that components show, such as a browser for
  a music server, and *Activate* opens one. They are in the *Library* menu, too. Each opens in a
  window of its own, in the colours of the player. What is chosen there goes into ordinary playlists. The
  component finds the track, and the built-in decoder plays it from the server, so DSPs, ReplayGain
  and seeking work as usual. If the component's settings change, its open library opens anew.
- Such tracks are not files here: moving, renaming and editing tags are not available for them. They can be converted, and
  *File Operations > Copy to...* saves the original files, see [below](#converting-and-moving-files).
- Components that want to know what is played are told, for example to report it to a music server.
  *Preferences > Components* says which do. Such a component has a worker from the first track until the
  player is closed. Whether and when it reports something is up to its own settings; after they
  changed, that starts with the next track.
- Each component has a window of its own. Asking for one that is open already brings it to the front.
- Sliders of components go to where one clicks, and can be dragged on from there. The wheel moves them by a hundredth of
  their range, and with Ctrl by the smallest step, as do the arrow keys.
- *Playback > DSP Manager*: the box before an active DSP switches it off, so that sound passes it by, and on again. Some components
  have such a switch in their own window, which does the same. `+` adds, `✕` removes, `…` opens the component's own window, dragging
  changes the order. Everything is heard at once, and *Cancel* takes it back. Chains can be saved
  under a name.
- *Equalizer* is the player's own and needs neither Wine nor a component. *View > DSP > Equalizer* opens it, too. It has 18
  bands from 55 Hz to 20 kHz, 20 dB up and down; a double-click on a band sets it to 0. With
  *Drag across bands* one can draw a curve over all of them with the mouse. *Auto level* moves all of them so
  that nothing is made louder, which cannot distort. Presets are `.feq` files with a number per line. While all bands
  are at 0 the audio is not touched, and it never adds a delay.
- *Resampler (SoX)* is the player's own as well, with libsoxr at its best quality: a fixed rate, or two or four times the
  file's, except for rates that are to stay as they are. Without it nothing is resampled that the output can play as it is.
- *Crossfader* fades the end of each track into the next one, 5 s long at first. That is also done within albums that
  would play without a gap, but not between tracks of different sample rates or channels. It holds back that much audio,
  so a radio station starts later by as much.
- *Skip silence* shortens silences to 1 s, or as set, within tracks and between them.
- *Advanced limiter* turns the volume down just before peaks above 0 dB and leaves everything else untouched. *Hard -6dB
  limiter* bends whatever is above -6 dB, which is simpler and changes loud music.
- *Convert mono to stereo*, *stereo to mono*, *stereo to 4 channels*, *5.1 to stereo* (any number above two) and *Reverse
  stereo channels* do what they say, and nothing to audio with other channels.
- *Preferences > Components* lists components by name, version and module, which is the file: one may hold several.
  Right-click for *About*, which shows what the component says of its author and license, and *Remove*. Those of our
  own come last, in grey and marked *(Native)*, and stay.
- The check mark before a component turns it off and on. One that is off stays installed with its settings, but nothing of it runs, so it
  takes no memory, and its pages, panels, menus, DSPs and files that only it plays are away. Music that it added to the library stays listed.
  A component that comes with the player, such as foo_navidrome, also runs only once its settings were applied for the first time.
- *Parametric equalizer* is for headphone corrections: *Load file...* takes the `ParametricEQ.txt` that
  [AutoEq](https://autoeq.app) has for a model, and applies it exactly, with its preamp. To hear what the filters do without the change in volume, compare with a
  text that has only the line `Preamp:`. The text can also be written by hand, in the format of
  Equalizer APO: `Filter 1: ON PK Fc 105 Hz Gain -3.2 dB Q 0.70`, with the types PK, LSC, HSC, LP, HP, NO and BP. A line that
  is not understood is pointed out rather than skipped.
- Playing with DSPs right after the start waits until Wine is ready.
- While the player uses a sound card directly through ALSA, PipeWire does not have it. Its devices on that card stay in the
  list, marked "in use directly", and can be chosen: the player lets go of the card and waits up to 4 s until PipeWire has it
  again. The list follows what is plugged in and out while *Preferences* is open.
- *Playback > Output > Devices* lists all devices. Unchecked ones cannot be chosen on *Output*, but for the one in use. *DSP* is a
  chain preset that becomes active on switching to that device; "Off" is always there and has no DSPs. *Bits* limits what ALSA devices get, with dither; PipeWire
  and JACK take floating point and choose what the device gets.
- *Playback > Output* chooses the sound server, PipeWire, ALSA or JACK, and one of its devices. *System default* is what the desktop
  uses. ALSA goes straight to the device, which other programs cannot use meanwhile. *DSD* chooses what happens to DSD files there:
  they are converted to PCM, or sent as they are, raw or as DoP. The player reads `.dsf` and `.dff` by itself; SACD images need
  a component, see [components.md](components.md). Where DSD cannot go, such as to PipeWire or a DAC without that rate, it is converted.
- *Fading*, on the same page, sets how long the sound fades out and in at pausing and stopping, seeking, and changing tracks
  by hand, 100 ms each at first. Between tracks that follow by themselves there is none until it is set there, as it would
  break up albums that play without a gap. Everything outside a fade stays bit-perfect; DSD sent as DoP never fades.
- *Attempt bit-perfect output (exclusive mode)* leaves out DSPs, the equalizer, ReplayGain, fading and the volume control, which is
  grey meanwhile, and asks PipeWire for the device alone. **Everything plays at full volume then**, and other programs
  are silent on that device. If one uses it already, it stays shared. The status bar tells whether it worked, and if not, why.
  Below it, with the option on or off: whether what plays now is bit-perfect, the reason if not, and what that needs, each met (✓) or not (✗, in red); a tooltip tells more.
  Some of it is known only while something plays (?), such as whether PipeWire gives exclusive access. MP3 and other
  lossy formats never are, since they hold no exact samples.

## The menu of tracks

A right-click on tracks has the original's order: *Play*, what changes the playlist, the clipboard, and what can be done with the tracks.
*Edit > Selection* has only what changes the playlist: *Remove*, *Crop* and *Sort*.
*Preferences > Display > Context Menu* chooses among the latter, for lists and for *Now Playing* in the notification area.
Holding Shift while right-clicking shows all of it. *Copy names* and *Send to new playlist* are
hidden at first.

Components can add commands of their own, such as those of foo_bpm, in the menus where they want them. They are under *Commands of
components* on that page, once there are any. The player decodes the tracks for them, and writes the tags that they change, so
*Library > Undo file changes...* takes that back. Some components have submenus that depend on the tracks. They are filled when they open, which
takes a moment the first time, while the component starts.

*Cut*, *Copy* and *Paste* (Ctrl+X, C, V) move tracks within and between playlists. Pasting goes after what is selected, and also takes files
copied in a file manager. *Sort* sorts only what is selected.

*Utilities* has:

- *Verify integrity* decodes the files and says which are damaged or cut short, and from where on. Checksums that a format has for its
  parts, as FLAC, are compared; the MD5 sum of a whole FLAC file is not. MP3 files hardly ever have any, so small damage in them can go unnoticed. Nothing is changed. `luvar-library verify FILE...` does the same.
- *Save as playlist...* writes the tracks to an `.m3u8` file.
- *Decoding speed test* decodes them one by one as fast as possible, and tells how much faster than playing that was.

## Converting and moving files

A right-click on tracks offers both; the album list and Facets only converting and ReplayGain.

- *Convert > Choose format and folder...* chooses format, destination, names, ReplayGain and whether the active DSPs apply,
  and can save that under a name. It can also join tracks into one file, such as albums, or have another program encode, see [converter.md](converter.md). Saved ones, and the last used, are then in the menu.
- *File Operations* copies, moves or renames by tags. For copying and moving, *Only the files* puts them
  straight into the folder under their own names. Settings can be saved under a name here, too. Those are in the menu
  then, and open the window with them. The preview shows every file first. Nothing is
  overwritten: if a file with that name exists, or two would get the same one, the preview says *Conflict* and *Run* stays off. Playlists and the library follow files that move.
- *File Operations > Delete file...* moves the files to the desktop's trash, after asking, and takes them out of all playlists. *Edit > Undo* brings back
  only the entries; the files come back from the trash. Where there is none, as on some network drives, the file stays and that is said.

*Copy to...* also works for tracks that a component plays from a server, such as those of `foo_navidrome`:

- What is saved is what the server sends, byte for byte, with the tags and pictures that are in it. If the component is set to have the
  server transcode, that is the result of it.
- The names are made from the tags that the component gives. With *Only the files* they are track number and title. What kind of file it is
  shows when it arrives, so the name may end differently from what the preview says.
- The cover that the server has goes along as `cover.jpg`, into each folder that gets tracks of one album only. One that is there stays. In the
  destination folder itself there is none if other music is in it already.
- If the connection breaks, it goes on where it was. If that fails, or when cancelled, no incomplete file is left.
- They stay on the server, so *Move to...* and *Rename to...* are not available. Radio stations cannot be copied.

Name patterns are described in [converter.md](converter.md). Closing the progress window cancels.

## Playback statistics

The player notes how often each track was played, when first and last, and the rating you give it, 1 to 5 stars. *Playback Statistics* in the menu
of tracks sets ratings. *Properties* shows it all, and columns, searches, autoplaylists and views of the library can use it:

- A column with the pattern `[%rating_stars%]` (empty without a rating) or `%play_count%`, under *Preferences > Display > Default User Interface > Playlist View*
- An autoplaylist such as `%play_count% GREATER 9 SORT DESCENDING BY %play_count%`, or `NOT %last_played% DURING LAST 4 WEEKS`

A track counts as played after 60 seconds of listening, or at its end if it is shorter. *Preferences > Advanced > Playback > Statistics* changes the time.
Jumping ahead does not count as listening, and radio stations are not counted.

- The statistics are in `statistics.db` beside the library's database, not in the files. They belong to artist, album, disc, number and title, so the
  same track in another format or place shares them. Files without such tags go by their path.
- They stay with a track whose tags are changed, or which is moved, in the player. Changes by other programs are not followed.
- *Write to file tags* puts them into the tags `play_count`, `first_played`, `last_played` and `rating`; *Read from file tags* takes them from
  there, where they are higher, earlier or later. *Reset...* forgets them. The dates that foobar2000 writes,
  `first_played_timestamp` and `last_played_timestamp`, are read as well, and left as they are. Its `added_timestamp` is not used.

## Undoing file changes

*Library > Undo file changes...* takes back the last edit of tags or pictures, change of ReplayGain values, move or rename, after asking; *Redo file changes...*
does it again. The last 20 steps are kept, also after a restart, in `undo` beside the library's database. They hold old tags and paths,
and the pictures that were there before and after, each once however many files have it. Pictures go when no step needs them.

- A file that was changed since stays as it is and is reported. The rest goes back.
- If nothing could be done, as when a network share is away, or it was cancelled, the step stays and can be tried again.
  *Forget it* in the question drops it, so that the one before can be undone.
- Tag values and pictures go back, not the file's exact bytes or date.
- Not covered: *MP3 tag types*, which can lose values and pictures, copying, converting and deleting, and changes by `luvar-library`.
- *Edit > Undo* is about playlists only.

## Notification area and quitting

*Preferences > Display > Default User Interface > Background and Notifications* has the choices.

- The icon's menu shows or hides the window, and has *Now Playing* while there is a track, with
  what can be done with that (queue, play from the start, folder, tags, files, converting, ReplayGain, properties), *Stop*, *Pause* and *Play*, with a mark at what goes on, *Previous*, *Next*, *Random*,
  *Preferences* and *Exit*. A click shows or hides the window, a middle click pauses. The icon is always there, or only while
  the window is hidden, and may be a picture of one's own.
- The window's close button ends the program, or only hides it. *File > Exit* always ends it. So does closing where the desktop
  shows no such icons, such as GNOME without an extension.
- Minimizing can hide the window too, but only under X11: Wayland does not tell a program that it is minimized.
- The desktop can show a message when a song begins, and when playback is paused, resumed or stopped or the volume changes.
  Both are off at first. Each message takes the place of the one before.
- Starting the program while it runs shows the window of the first, and adds files given to it to the active playlist.

## ReplayGain

A right-click on tracks > *ReplayGain* measures how loud they are, one by one, as a single album, or as the albums
their tags say (album artist, date and album). A window shows the result, and only *Update file tags* saves it.
Scanning tracks one by one leaves album values that are there already. Values can also be removed again.
Tracks of a cue sheet are left out, as they have no tags of their own. *Preferences > Playback* says which gain
is applied.

`luvar-library replaygain` does the same on the command line.

## Tagging

*Alt+Return* on tracks edits their tags. What an MP3 file already has, ID3v1, ID3v2.3, ID3v2.4 or APEv2, it keeps. *Preferences >
Advanced > Tagging* is for files without tags. A right-click on tracks > *Tagging > MP3 tag types...* puts the tags of files into other
kinds and removes the rest; pictures go along. `luvar-library mp3-tags` does the same on the command line.

*Tagging > Attach pictures* puts a front cover, back cover, disc or artist into all the chosen files, in place of one of that kind, *Remove pictures*
takes one kind out, and *Remove all pictures...* all of them, after asking. The *Artwork* tab of *Properties* shows what the files have, and adds, replaces, removes or saves
single pictures; nothing is written before *OK* or *Apply*. *Library > Undo file changes...* brings the old ones back.

- Pictures go in as they are, neither made smaller nor converted. 16 MB is the most.
- MP4 files hold front covers only, and files with APE tags, such as WavPack, a front and a back cover. TTA files get none, and
  neither do tracks of a cue sheet. This is said, and the file stays as it was.
- An MP3 file that has only ID3v1, or a WAV file, gets ID3v2 for them, with its other tags.
- `luvar-library pictures` and `luvar-library picture` do it on the command line, without a way back.

## Which track is next

The queue goes first. Then, with *Playback > Playback follows cursor*, the track that the cursor was moved to since the
current one began, also in another playlist. Otherwise the playback order decides. *Cursor follows playback* moves the
cursor to each track that begins. Both are also in *Preferences > Playback*.

The same page has more: going on at the next start where the player was closed, paused if it was; whether *Stop after
current* turns itself off once playback stops; and keeping the screen on while something plays. For the last, the player asks
the desktop, which KDE Plasma and GNOME understand; the console says if yours does not. It ends when playback is paused.

## Always on top

*View > Always on Top* keeps the window above others, also after a restart. Under Wayland only the desktop can do that. KDE
Plasma does it for the player (through a script for KWin); a test does this with a real KWin 6. On other Wayland
desktops, the entry says where the desktop has it.

The Flatpak may not ask KWin for it, as such a script could do anything. If you want it anyway, allow it and restart the player:

```bash
flatpak override --user --talk-name=org.kde.KWin io.github.iotku.luvar1000
```

The same with `--no-talk-name` takes it back. Without it, Alt+F3 > *More Actions > Keep Above Others* does the same for the window.

## Console

*View > Console* lists problems, and what goes on: which track plays, how it is decoded and put out and whether that is
bit-perfect, waits for servers, workers of components that start or fail, DSPs, and scans of the library. Names, passwords
and keys in addresses are left out. The names of files are not.

## Keyboard shortcuts

The standard keys are those of the original: Ctrl+O, U, N, S, W, P and F, Alt+A (always on top) and Alt+Enter
(properties). Ctrl+W removes the playlist; *Restore removed playlist* in the menu of its tab brings it back.
*Preferences > Keyboard Shortcuts* changes the key of anything in the main menu. A key that is
already taken moves to the new action. Keys inside the playlist (Enter, Delete, Q) are fixed.
The list also has some without a menu entry: play or pause, volume, mute, showing or
hiding the window, removing, restoring and renaming the playlist, and what can be done with the selected tracks.

What is ticked under *In all programs* also works while another program has the focus. The player asks
the desktop for this (the GlobalShortcuts portal), as programs cannot see each other's keys under Wayland. The
desktop may ask first, and has the last word on which key it is. The player proposes the key from the list, unless
it is one that people type with, such as a letter alone. Desktops without this portal can bind their
own keys to [commands](#the-command-line), such as `luvar1000 --next`. Tried with a stand-in for a desktop only.

## Help

*Help > Title formatting help* and *Search query syntax* show [these](titleformat.md) [two](query.md) pages, without a connection. The question mark in
fields for searches opens the second one, too.

## How far it is

Menus are compared with `parity/menus.yaml` by a test. That list was compared with screenshots of all menus of the original, version 2.26.5, and its
standard shortcuts, except for what is in *View > Visualizations*, *DSP* and *Layout*. It says what differs, and why. Published screenshots
confirm the button order, default columns, window title and status bar. `parity/default-ui.md`
lists what else the original has.

Missing: some visualisations, and in the preferences a page of our own under Tools. UPnP is left out unless somebody asks for it.

## Structure

`Controller` holds the library, playlists, player and settings, and is used from the main thread
only. Scans, tag changes and reading added files run on its thread pool and hand back results as
events. It tells the player one track ahead what comes next, so gapless playback works while
playlists, order and queue can still change.

`ui-test speed 50000` times the interface with a large library, `ui-test scan FOLDER` a scan and
the starts after it, `ui-test memory 50000 [FOLDER]` measures memory with a library of that size over
repeated scans, or while reading the files in a folder, `ui-test memory 194000 server ./fake-worker` with as many
tracks of a server, played with a component that listens, `ui-test picture OUT FOLDER` writes
pictures of the windows, and `ui-test wine OUT MUSIC COMPONENT...` tries real components.
