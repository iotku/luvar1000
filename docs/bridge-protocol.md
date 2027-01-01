# Bridge protocol, version 30

Framed messages over the worker's stdin (requests) and stdout (replies, events).
stderr is free-form diagnostics. The single source of truth for constants is
`src/bridge/protocol.h`, which both the native client and the worker compile.

Version 1 is the protocol of the MIT-licensed `foobar-dsp-host`, from which the
worker is derived. Later versions are not compatible with it. Version 3 added decoding,
version 4 the settings of components, version 5 windows that show a library,
version 6 the places of preferences pages,
version 7 pages inside the player's own window, version 8 its colours,
version 9 covers, version 10 names and versions, version 11 visualisations, menus and switching DSPs off,
version 12 the player's screen, version 13 commands on tracks, version 14 covers for components, version 15 menus that components make for tracks,
version 16 requests to servers, version 17 entries of playlists only on request,
version 18 what became of changed tags, version 19 help on title formatting, version 20 what is selected and whether a panel takes text. Version 23 lets
both have a file in memory for the pictures of a video, see `FilmPicture` in `src/bridge/protocol.h`, version 24 room for more of them, and version 25 a file for
those of a panel, see `PagePicture` there. Version 26 tells workers whether the player is being used, see SetScreen.
Version 28 adds windows that a component describes and the player draws, see `Described` in `src/bridge/protocol.h`, and answers of servers in parts, see `SourceQuestion::More`.

## Frame

| Field | Type | Notes |
|---|---|---|
| magic | u32 | `0x3252564C` ("LVR2") |
| type | u32 | message type |
| id | u32 | chosen by the client; a reply repeats it; 0 marks an event |
| size | u32 | payload bytes, at most 64 MiB |
| payload | bytes | |

All integers and floats are little-endian. Strings are a u32 byte length followed by
UTF-8. Blobs have the same shape. A receiver must check every length against
the bytes left in the payload. A bad magic or an oversized frame is fatal; a malformed
payload gets an `Error` reply and the stream carries on.

## Requests

| Type | Payload | Reply |
|---|---|---|
| Hello | u32 version | Hello: u32 version, u32 pointer bits, string ident |
| ListDsps | string path | DspList: u32 n, n × { guid[16], string name, u32 hasConfig, blob preset } |
| SetChain | u32 n, n × { string path, blob preset, u32 off } | Ok. A DSP that is off changes nothing, but its settings can be open |
| Process | u32 flags, chunks | Audio: f64 latency seconds, chunks |
| Reset | – | Ok (drops DSP state, keeps the chain) |
| GetPreset | u32 stage | Preset: u32 stage, blob |
| SetPreset | u32 stage, blob | Ok |
| Configure | u32 stage | Preset, once the dialog closes |
| ListInputs | string component | InputList: u32 n, n × { guid[16], string name }, u32 m, m × string file mask |
| OpenInput | string component, string file, u32 subsong, u32 flags | InputOpened, below |
| ReadInput | u32 handle, u32 minFrames | Audio: f64 0, chunks. No chunks means the end |
| SeekInput | u32 handle, f64 seconds | Ok |
| CloseInput | u32 handle | Ok |
| ListSettings | string component | SettingsList: u32 n, n × (u32 k, k × string): where each page is in a tree of preferences, itself included. None if the component has no preferences |
| OpenSettings | string component, string window title, u32 page to start with | SettingsClosed: u32 1 if something changed, once the window closes |
| RaiseWindow | stage, u32 page of OpenSettings to turn to, or 0xFFFFFFFF | Ok. Brings the window of that stage's Configure, or of OpenSettings or OpenViewer (stage 0), to the front; Error if there is none |
| CloseWindow | u32 stage | Ok. Asks the same window to close |
| ShowPage | string component, u32 page, u32 width, u32 height | PageShown: u32 width, u32 height that it needs at least. Pictures of the page follow until another one is shown or it is hidden |
| PageInput | u32 kind, i32 x, y, u32 what is held, i32 code, string text (see `PageInput` in protocol.h) | none |
| ApplyPages | | SettingsClosed: u32 1 if something changed. Applies all pages shown so far |
| ResetPage | | Ok. Sets the page shown to its defaults, not applied yet |
| SetLibrary | u32 n, n × { u64 number of a track that is gone }, u32 m, m × track with its tags, u32 1 if this is the last part | none. Answers the command Library |
| SetColours | u32 1 if dark, u32 count, count times: u32 number of a Windows colour (COLOR_...), u32 0xRRGGBB | none. For all windows of components, also those that are open |
| SetScreen | u32 x, u32 y: the middle of the screen that the player is on, in 65536ths of all screens together; u32 used: 1 while a window of the player has the focus | none. Where windows of components open, and whether they stay above others |
| ListCommands | string component | CommandList: u32 n, n × (string id, string name, string description, u32 k, k × string: the menus that it is in, from the outside, u32 1 if it is to be shown at first, u32 1 if it is a menu that depends on the tracks, or may be one) |
| ListEntries | string component, string id, u32 n, n × track (`TrackData`) | EntryList: what is in that menu for these tracks, as in Menu; nothing if it is not offered. Entries with the flag Hidden only count |
| RunCommand | string component, string id, u32 n, n × track (`TrackData`), u32 k, k × (u32 number, string name): the way to an entry of a menu, from the outside; 0 for a command | Ok, once its windows are closed and its work in the background is done. Others may run meanwhile |
| ListMain | string component | MainList: u32 n, n × (string id, string name, string description, string text as the menu has it now, u32 flags as in Menu: Checked, Radio, and Hidden if it is only for keys, u32 k, k × string: the menus that it is in, from the outside. The first is File, Edit, View, Playback, Library or Help) |
| RunMain | string component, string id | MainList, as all of them are then. Comes when that of RunCommand would |
| Answer | u32 number of the Question, string problem (empty if it went well), u32 1 if it can seek, track, chunks, blob picture, string status, string headers, blob body (`SourceAnswer`). No chunks after a Read means the end | none |
| TagsAnswered | u32 number, the index of the Command of kind Tag, u32 result: 0 written, 1 refused by the user, 2 failed | none |
| ListViewers | string component | ViewerList: u32 n, n × string name of a library it can show, string how addresses begin that ListFolder takes (empty if unknown) |
| ListVisuals | string component | VisualList: u32 n, n × (string id, string name, u32 kind: 0 opens a window itself, 1 a visualisation as a panel, 2 another panel) |
| OpenVisual | string component, string id | Ok, once the window closes |
| ShowPanel | string component, string id, blob settings (empty: the usual ones), u32 width, u32 height, string file for its pictures or nothing, u32 its number | PageShown: as with ShowPage. The worker shows this panel from then on. Its page is 0. It sends one picture, and the next that differs only after PageInput Drawn. After a change of size the whole picture comes, also without that. PageInput Size has another file as its text and its number as the code. After Hide, or if Drawn does not come for two seconds, the component is told that nobody sees it, until the next Drawn |
| Sound | f64 now, u32 running, f64 from, chunks (see `SoundData`) | none. What visualisations show; also sound that is not heard yet |
| ListVersions | string component | VersionList: u32 n, n × (string name, string version, string about), as the component describes itself. One .dll may hold several |
| OpenViewer | string component, string name, string window title | Ok, once the window closes |
| SetPlayer | the player's state, below | – |
| Listens | string component | Ok if the component wants to know what is played; else Error |
| Listen | string component | Ok. From then on it hears of what SetPlayer says |
| ListFolder | string component, string address, u32 from | FolderList: u32 total, u32 n, n × track. All tracks below the address, from that one on; ask again for the rest. A total of 0xFFFFFFFF means that the component does not know the address |
| FindArtwork | string component, string address | Artwork: blob, the bytes of a picture, empty if the track has none. The worker asks for one at a time, apart from everything else, and gives up after 15 seconds |
| Plays | string component, string file or address | Ok if the component would open that, going by the name; else Error |
| Quit | – | none; the worker exits |
| ListDescribed | string component | DescribedList: u32 n, n × Described |
| OpenDescribed | string component, string id | ViewOpened: u32 view |
| ViewInput | a ViewInput | none. `ViewEvent`s answer |

`chunks` is u32 n, then n × { u32 rate, u32 channels, u32 channelMask, u32 frames,
f64 interleaved samples }. Every chunk states its own format, because a DSP may resample
or change the channel layout. f64 holds 32-bit integer sources exactly and is the native
sample type of 64-bit components; 32-bit components work in f32 internally.

A preset blob is the 16-byte GUID of the DSP followed by its opaque data.

Process flags: 1 = end of track, 2 = flush. These match the SDK's `dsp::run` flags.

InputOpened is u32 handle, u32 subsong count, u32 can seek, f64 length in seconds, f64 track
gain, album gain, track peak and album peak (NaN if absent), then two field lists: technical
info and tags, then string elsewhere, string headers. If elsewhere is not empty, the component leaves
the audio to the player: it is a Linux path, or an address on the web that wants those HTTP headers.
Then the handle is 0 and nothing has to be closed. A field list is u32 n, n × { string name, string value }; a tag with several
values appears several times.

Subsongs count from 0. Input flags: 1 = no seeking, 2 = no looping, 4 = playback, 64 = DSD
as DoP. These match the SDK. Other bits reach the decoder unchanged. ReadInput returns whole decoder blocks, so it may return more
frames than asked for.

## Events (id 0)

| Type | Payload |
|---|---|
| PresetChanged | u32 stage, blob. Sent while a dialog is open and the user changes something |
| Command | what a component wants the player to do, below |
| Picture | u32 page, u32 width, u32 height of the page, u32 x, y, w, h of the part that follows, its pixels as BGRX, u32 place, u32 file. With a place, from 1 on, there are no pixels: the whole picture is there in that file. The first one after ShowPage is the whole page |
| Choices | u32 page, i32 x, y, width, current, u32 count, count strings: a drop-down list was opened, also one of a component's own kind. The player answers with PageInput Choose, -1 for none |
| Menu | u32 page, i32 x, y, entries (see `PageMenu`): the page opened a menu. The player answers with PageInput Choose and the number of the entry, -1 for none |
| PanelChanged | blob, the settings of the panel, to be given to ShowPanel the next time |
| Question | u32 number, u32 kind, u32 source, string path, u32 subsong, f64 seconds, string method, string headers, blob body (`SourceQuestion`): a component wants the sound of a track that only the player can decode, or its cover, or the answer of a server. The player replies with Answer, except to Close |
| StageSwitched | u32 stage, u32 off: a component switched one of its DSPs of the chain off or on |
| Copied | string text that the page put on the clipboard |
| Typing | u32 1 if what has the focus in the panel takes text now, 0 if no longer. Keys for text are no shortcuts of the player then |
| View | a ViewEvent: something new about a window that a component describes |

## Commands on tracks

RunCommand gives the tracks with their tags. If the component changes tags, a Command of kind Tag has the files, each with
only the tags that change and all their values; a single empty value removes a tag. The player
asks the user, writes them if that is allowed, and says how it went with TagsAnswered. The component hears of it only then, and
a RunCommand waits for that, too.

A component makes its menus anew each time they are asked for, so RunCommand does not rely on the number of an entry alone: if
another name stands there now, the first entry with the right name is taken, and none is an error.

A component may decode the tracks to look at their sound. What no loaded component decodes comes from the player: Question
Open with the path, then Read, Seek and Close with the number of that Open as `source`. The worker names files as the
player does, with a Unix path. Tracks of a cue sheet are named by the sheet and a number that is only good for that worker.

Question Cover asks for a picture of a track; `source` says which: 0 front, 1 back, 2 disc, 3 artist. The answer has it as a JPEG
or PNG file of at most 1500 pixels a side, or nothing. The worker asks for that of the playing track once a component wanted it.

Question Web asks a server, with GET or POST, and the Answer has its status, headers and body of up to 16 MB, also if the server
refuses. So the proxy and the check of certificates that are set for the player count for components that use its web
client; those that connect by themselves go their own way. Each request has a thread, as it may take long, and Close
gives it up. What a component gets with GET may be music that it hands on to the player, so the worker only asks once the
component reads it.


Components expect answers at once, so the worker holds a copy of the playlists. What a component
changes there is also sent as a Command, and the player sends SetPlayer whenever something changed.
`PlayerState` and `PlayerCommand` in `protocol.h` are the layout of both.

Playlists go by keys. The player chooses those below 2³¹, the worker the others, for playlists that a
component creates. The state counts the commands carried out so far. The worker ignores a state that
does not know of all it sent, so the player has to repeat, after a command, what it told since the one
before. The command Preferences, for a page of a component's settings, has the page's place in the tree as its
name, one part on each line; without a name it is any page. Help shows the player's help on title formatting. A playlist's entries are only given if it changed, and only those that are addresses: files
count, but components do not see them.

Most components never look into playlists, and a long one takes much memory in the worker. So the player
only says that a playlist has such entries (`more`) until a component wants to see them. The worker then
sends the command Entries, which is not counted, and waits up to 10 seconds. The player answers with a state that has all
of them (`entries`), and includes them from then on. States are numbered, so that one from before the
answer is not used after it.

The same goes for what is selected in the active playlist: once a component wants to know, the worker sends the command
Selection, which is not counted either, and from then on a state says so whenever that changed (`chooses`, `chosen`), with the
tracks and their tags. If more than 5000 are selected, it says that none are, as some of them would pass for all.

The library is only sent to components for Linux. Once one wants to know what is in it, the worker sends the command Library, which is not counted
either. The player answers with SetLibrary, in several parts of about 4 MiB, and sends what is different whenever the library changed: the numbers of
tracks that are gone (`trackKey` in protocol.h), and new or changed tracks with all their tags. Components hear of a change once its last part is there.

Copy puts text on the clipboard. It is not counted.

Playback time goes on in the worker by itself.

The worker derives what components are told of playback from one state to the next. `started` counts the
tracks, so that a repeated one is new. If `reported` is set, another worker heard of this track already,
and components are told nothing up to the next one. On Quit, components that were told of the start
get up to 1.5 seconds to end.

## Settings of components

`LUVAR_COMPONENT_SETTINGS` names the folder where workers keep them, as a Unix path. `settings` holds
the values of all components of SDK 2: "LVC1", u32 n, n × { string type and name, blob }. The type is a
letter: i for 64-bit integers, f for f64, s for text, b for data. `NAME.cfg` is what an older component
writes itself. A worker reads both when it starts, so changes reach only workers started afterwards.
Several may write: each changes only the values it was told to. Without the folder nothing is kept. Files
that components write to their profile folder go into `profile` in there. Besides, they may only write to Wine's folder for
temporary files, as some do first.

## Ordering

Audio requests (Process, Reset) are answered in order. So are decoder requests, on a thread
of their own. Everything else runs on the
worker's main thread, also in order, except that Configure, OpenSettings and OpenViewer reply only when
their window closes. Audio therefore keeps flowing while a dialog is open.
Clients match replies by id, not by position.
