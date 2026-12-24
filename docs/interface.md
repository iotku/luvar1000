# The graphical interface

`build/luvar1000` starts it. Files, folders and playlists on the command line are added to the
active playlist. `cmake -DUI=OFF` builds without it, and then without Qt.

| Part | Does |
|---|---|
| Toolbar | Playback buttons, order, seeking and volume. The parts can be dragged around. |
| Quick setup | On the first start, and under View > Layout: whole layouts and colours to choose from. |
| Album list | The library as a tree, in one of six views. The filter takes the same queries as the search. Double-click a track to add it; right-click or drag anything. |
| Tabs | One per playlist. Drag to reorder, double-click to rename, right-click for the rest. |
| Playlist | Double-click plays. Drag to reorder, or drop files on it. Clicking a column's header sorts the playlist, which Undo reverts. |
| Status bar | The track, and what the device is given. Without "bit-perfect", its tooltip tells the reason. |

Keys in the playlist: Enter plays, Delete removes, Q adds to the playback queue, Alt+Enter shows
properties. Media keys work while the window has the focus.

Settings are in `~/.config/luvar1000/luvar1000.ini`; the library and playlists are in
`~/.local/share/luvar1000/`, shared with `luvar-library`. Columns, window title and status bar use
[title formatting](titleformat.md), which here also knows about playback:

`%isplaying%`, `%ispaused%`, `%playback_time%`, `%playback_time_remaining%`, both with `_seconds`,
`%list_index%`, `%list_total%`, `%playlist_name%`, `%queue_index%`, `%queue_indexes%`

## Layout

Everything between the toolbar and the status bar can be rearranged. With *View > Layout > Enable
layout editing mode* on, a right-click on any part offers to replace, add, cut, copy, paste, remove
or move it, and *Parent* does the same for what is around it. Panels do not react to clicks
meanwhile; splitters and tabs do. *Undo layout change* takes back any of it.

| Element | |
|---|---|
| Splitter, left/right or top/bottom | Holds any number of others. Replacing a panel with one keeps the panel as its first part. |
| Tabs | Holds any number of others, one shown at a time. |
| Playlist tabs | One tab per playlist, around one other element. |
| Playlist view, playlist manager, album list | |
| Artwork | Embedded pictures, else cover, front, folder or album (.jpg, .png, .gif, .bmp) next to the file. |
| Selection properties | Tags and details. This and artwork can follow the playing track or the cursor; right-click them. |

*Export layout* writes JSON. Each element has a `type`, containers have `children`, and `sizes` or
`titles` for them. Elements this version does not know are kept and shown by name:

    {"version": 1, "layout": {"type": "horizontal", "sizes": [280, 820], "children": [
        {"type": "album_list"},
        {"type": "playlist_tabs", "children": [{"type": "playlist"}]}]}}

## How far it is

Menus are compared with `parity/menus.yaml` by a test. That list has **not** been checked against the
original yet; neither have the default columns, patterns and shortcuts.

Missing: visualisations, grouping, most preferences
pages, custom shortcuts, DSP and decoder components, converting and moving files from the menus,
the system tray and desktop media controls.

## Structure

`Controller` holds the library, playlists, player and settings, and is used from the main thread
only. Scans, tag changes and reading added files run on its thread pool and hand back results as
events. It tells the player one track ahead what comes next, so gapless playback works while
playlists, order and queue can still change.

`ui-test speed 50000` times the interface with a large library, and `ui-test picture OUT FOLDER`
writes pictures of the windows.
