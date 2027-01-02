# Layout files of Columns UI (`.fcl`)

People who used foobar2000 with the Columns UI component can export their layout as an `.fcl` file. These notes describe
such files, so that this player can import them. They are facts only, written down here in our own words; the
reader (`src/ui/columns/fcl.cpp`) is written from these notes.

**Checked with five real files** from public themes in December 2026: all open without a damaged part. None was compared with the original's
window. The files in the tests are made by the tests themselves, from these notes. Trying more is in [to-verify.md](to-verify.md).

Sources, read in December 2026: the public repositories of [Columns UI](https://github.com/reupen/columns_ui) (LGPL, for
field orders, sizes and numbers only) and of [its SDK](https://github.com/reupen/columns_ui-sdk) (0BSD, for the GUIDs), and its
[manual](https://columns-ui.readthedocs.io). No code or text is taken from them.

## Basics

All numbers are little-endian. In the tables, `u32` is four bytes, `bool` is one byte.

- **GUID**: 16 bytes, `u32`, `u16`, `u16`, then eight single bytes.
- **string**: `u32` with the number of bytes, then so many bytes of UTF-8, without a zero at the end.
- **items**: records of `u32` id, `u32` size and that many bytes, until the space they are in is used up. Unknown ids are
  skipped. A text in an item is just its bytes: the size is its length. Numbers are read by their size, as a yes or no is
  written with one byte in some places and with four in others.
- **colour**: `u32`, red in the lowest byte, then green and blue.
- **scaled number**: `u32` value and `u32` DPI of the screen it was made for (96 is 100 %).

## The file

| Field | |
|---|---|
| GUID | `9FAADFF3-E51A-4A8B-B4A3-D209A36AB301` |
| `u32` version | 2 is the newest known. A higher one is refused |
| `u32` mode | From version 1 on. 0: made for others ("public"), 1: for oneself ("private") |
| `u32` count, then each | Panels that the file needs: GUID, string with its name |
| `u32` count, then each | Data sets, see below |

A data set is: GUID, string with its name, `u32` count and as many `u32` (which of the panels above it needs), `u32` size, and
that many bytes.

The two modes differ in what panels store as their own settings. Splitters, tabs and playlist tabs are written the same way in both.
What version 2 changed over 1 is unconfirmed; the reader treats them alike.

## Data sets

| GUID | Has | Form |
|---|---|---|
| `2CF00365-F2D7-4E78-9FCA-C1D56E2707D8` | Layout | below |
| `78AA8894-4B2C-477D-B233-E7A7A7663D24` | More of the layout | items: 0 status bar, 1 status pane, 2 locked panels can be resized, 3 lock the window's size, 4 older way of sharing out space |
| `2F802663-0BD1-4D3D-AE7E-0663007A9C2B` | Toolbars | below |
| `2415AAE7-7F5E-4AD8-94E2-1E730A2139EF` | Columns | below |
| `A89F68C6-B40A-4200-BA2A-68999F704FFD` | Groups | below |
| `190F4811-899A-4366-A181-FF5161FC1C77` | Playlist view | items: 0 script for variables, 1 script for styles, 2 show the header, 3 fit the columns to the width, 4 variables also when sorting, 5 dates, 6 use the variables |
| `9AF6A28B-3EFF-4D1A-AD81-FA1759F1D66C` | Texts | items: 0 window title, 1 status bar, 2 tooltip of the tray icon, 5 status pane |
| `165946E7-6165-4680-A08E-84B5768458E8` | Colours | below |
| `A806A9CD-4117-43DA-805E-FE4EB348C90C` | Fonts | below |
| `1D5291B1-392D-4469-B905-91202B80EB7B` | Look of the playlist view | items: 1 to 6 colours and 7, 8 fonts of old versions, 10 and 11 height added to rows, 12 indent groups, 15 show artwork, 18 width of the artwork. Files of older versions have neither; pictures of two such layouts show artwork beside the groups, 21 group titles stay in sight; the rest are not used here |
| `1DE0CF38-5E8E-439C-8F01-B8999975AC0D` | Look of the playlist switcher | not used here |
| `0A297BE7-DE43-49DA-8D8E-C8D888CF1014` | Fonts of old versions | not used here |
| `AB22BBED-68AB-4AF8-B73E-7CF57196F621` | The window's place | not used here |
| `4C440D22-CDD6-41CD-899E-782A3526AF14` | Fields of the filter panels | below |
| `2880447D-E58E-4A44-B9E0-2CDF737145E3`, `FF1E26F7-FDD0-4D89-B4C7-83500C208CA2` | Settings and saved searches of the filter panels | not used here |

Other components can add their own.

### Layout

`u32` version (0), `u32` which preset is active, `u32` count of presets. Each preset: GUID of its panel, string with its name, `u32` size
and that many bytes of the panel's settings. A GUID of zeros is an empty preset.

Newer files go on with one more record per preset: `u32` size and that many bytes, about the window's place. Not used here.

The settings of these panels hold other panels:

**Row** `8FA0BC24-882A-4FFF-8A3B-215EA7FBD07F` (side by side) and **Column** `77653A44-66D1-49E0-9A7A-1C71898C0441` (one above the other).
Older versions call them horizontal and vertical splitter. `u32` version (0), `u32` count, then each:

| Field | |
|---|---|
| GUID | of the panel |
| `u32` | Caption: 0 above the panel, 1 beside it |
| `bool` | Locked: keeps its size |
| `bool` | Hidden |
| `bool` | Has a caption |
| `bool` | Hides by itself |
| `u32` | Size in pixels: width in a row, height in a column |
| `bool` | Has a strip that shows it when the mouse is there |
| `u32` size, bytes | Settings of the panel |
| `bool`, string | Whether it has a title of its own, and that title |

After all of them, version 0.5.0 and later add for each: `u32` size (8) and the panel's size as a scaled number. In older files nothing follows.

**Tab stack** `5CB67C98-B77F-4926-A79F-49D9B21B9705`: `u32` version (0), `u32` active tab (all bits set: none), `u32` count, then each: GUID, `u32` size
and settings, `bool` own title, string title.

**Playlist tabs** `ABB72D0D-DBF0-4BBA-8C68-3357EBE07A4D`: GUID of the panel below the tabs (zeros: none), `u32` size and settings. No version.

**Filter** `FB059406-DDDD-4BD0-8A11-4242854CBBA5`: `u32` version (at most 1), string with the name of its field, and from version 1 `bool` search box and a
direction for sorting. The patterns of the fields are in their own data set.

**Item details** `59B4F428-26A5-4A51-89E5-3945D327B4CB`: `u32` version (0 to 3), string with the script, `u32` which track, `bool` scrolls sideways, `u32` alignment
(0 left, 1 centre, 2 right); from version 1 `bool` wraps words; from version 2 `u32` edge and `u32` vertical alignment (0 top, 1 middle, 2 bottom);
from version 3 four scaled numbers for the space around.

Panels without others in them, whose settings are not read:

| GUID | |
|---|---|
| `FB059406-5F14-4BD0-8A11-4242854CBBA5` | Playlist view |
| `C2CF9425-0540-4579-AB3F-13E217663D9B` | Playlist switcher |
| `DEEAD6EC-F0B9-4919-B16D-280AEDDE7343` | Artwork view |
| `8F6069CD-2E36-4EAD-B171-93F3DFF0073A` | Item properties |
| `D947777C-94C7-409A-B02C-9B0EB9E374FA` | Spectrum analyser |
| `F20BED8F-225B-46C3-9FC7-454CEDB6CDAD` | *Columns Playlist*, the playlist view of old versions |
| `606E9CDD-45EE-4C3B-9FD5-49381CEBE8AE` | Album list panel, a component of its own. From a community wiki of 2013, unconfirmed |

### Toolbars

`u32` version (0), `u32` count, then each: GUID, `u32` width, `bool` begins a new row, `u32` size and settings.

| GUID | |
|---|---|
| `76E6DB50-0DE3-4F30-A7E4-93FD628B1401` | Menu |
| `D8E65660-64ED-42E7-850B-31D828C25294` | Buttons |
| `ABA09E7E-9C95-443E-BDFC-049D66B324A0` | Playback order |
| `D947777C-94C7-409A-B02C-9B0EB9E374FA` | Spectrum analyser |
| `678FE380-ABBB-4C72-A0B3-72E769671125` | Seekbar |
| `B3259290-CB68-4D37-B0F1-8094862A9524` | Volume |
| `6E3B8B17-AEBD-40D2-A10F-9D3ACF74F091` | Filter search |
| `C25E4FE6-B9A0-48C3-A4C0-443D69DAD36D` | Output device |

All of them can also be panels in the layout.

The settings of **Buttons** are: GUID of the form (`AFD89390-8E1F-434C-B9C5-A4C1261BB792` with version 1, `A7D77FE1-CEE2-4FEE-A007-E9FC97DD2BC7` with version 2),
`u32` version, then items, of which the last has id 2 and the number of buttons. After it each button is `u32` size and so many bytes of items: 0 kind (0 a separator, 3 a
command of the main menu), 3 GUID of the command; the rest is about its picture and text. Learned from public files, whose commands have the numbers in the public SDK.

### Columns

`u32` count, then for each an item with id 0. In it, items:

| Id | | Id | |
|---|---|---|---|
| 0 | Name | 8 | Playlists it is for: 0 all, 1 only those in 9, 2 all but those in 9 |
| 1 | Pattern | 9 | Names of playlists |
| 2, 3 | Pattern for sorting, whether it is used | 10 | Share of the space that is left |
| 4, 5 | Script for colours, whether it is used | 11 | Shown |
| 6, 13 | Width, and its DPI | 12 | Tag that is edited in place |
| 7 | 0 left, 1 centre, 2 right | 14 | Pinned |

### Groups

Items. 1: whether to group. 0: `u32` count, then for each an item with id 0, in which 0 is the pattern, 1 and 2 are the playlists it is for as above.
The first is the outermost level, the next is inside it, and so on.

### Fields of the filter panels

`u32` count, then for each `u32` size and so many bytes of items: 1 name, 2 pattern, 3 last direction. Such a pattern is the name of a tag,
without `%`, or several with `;` between them. That the first tag a file has is the one that counts is unconfirmed.

### Colours

Items: 0 general colours for light mode, 1 those of single panels, 2 and 3 the same for dark mode, 4 mode (0 light, 1 dark, 2 the
system's). A file without item 4 is from before there was a dark mode.

The general ones are items: 0 GUID, 1 scheme (0 as the general ones, 1 the system's, 2 themed, 3 own), and for own colours 2 background, 3 selected background,
4 the same without focus, 5 text, 6 selected text, 7 the same without focus; 8 and 9 are the frame of the current item. Those of single
panels are `u32` count, and for each an item with id 0 of this form. They are:

| GUID | |
|---|---|
| `C882D3AC-C014-44DF-9C7E-2DADF37645A0` | Playlist view |
| `4D6774AF-C292-44AC-8A8F-3B0855DCBDF4` | Filter panels |
| `EB38A997-3B5F-4126-8746-262AA9C1F94B` | Playlist switcher |
| `862F8A37-16E0-4A74-B27E-2B73DB567D0F` | Item properties |
| `4E20CEED-42F6-4743-8EB3-610454457E19` | Item details |
| `E32DCBA9-A2BF-4901-AB43-228628071410` | Artwork |

### Fonts

Items: 0 general font for lists, 1 for labels, 2 those of single panels (`u32` count, for each an item with id 0), 3 to 8 how text is drawn. A font is
items: 0 GUID, 1 kind (0 as lists, 1 as labels, 2 own, 3 the system's), 2 the font as Windows describes it (`LOGFONT`, 92 bytes), 3 size in tenths of a point,
6 name of the family.

`LOGFONT`: `u32` height (negative: in pixels of the letters), three `u32` not used here, `u32` weight (400 normal, 700 bold), `u8` italic, seven more bytes, and
32 characters of UTF-16 with the name, ended by a zero.

| GUID | |
|---|---|
| `19F8E0B3-E822-4F07-B200-D4A67E4872F9` | Playlist view |
| `942C36A4-4E28-4CEA-9644-F223C9A838EC` | Playlist tabs |
| `D93F1EF3-4AEE-4632-B5BF-0220CEC76DED` | Filter panels |
| `70A5C273-67AB-4BB6-B61C-F7975A6871FD` | Playlist switcher |
| `755FBB3D-A8D4-46F3-B0BA-005B0A10A01A` | Item properties |
| `77F3FA70-E39C-46F8-8E8A-6ECC64DDE234` | Item details |
| `30FBD64C-2031-4F0B-A937-F21671A2E195`, `FB127FFA-1B35-4572-9C1A-4B96A5C5D537` | Headers and groups of the playlist view. Not used here |
| `FCA8752B-C064-41C4-9BE3-E125C7C7FC34` | Headers of filter panels. Not used here |
| `7B9DF268-4ECC-4E10-A308-E145DA9692A5`, `AF5A96A6-96ED-468F-8BA1-C22533C53491` | Headers and groups of item properties. Not used here |
