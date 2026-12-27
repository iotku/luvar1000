# Theme files of the Default User Interface (`.fth`)

foobar2000 can export the look of its Default User Interface as an `.fth` file. These notes describe such files, so that this
player can import them. They are facts only, in our own words; the reader (`src/ui/fth.cpp`) is written from them.

**Sources:** four files from public themes, looked at in December 2026, and the public SDK (BSD-style license) for the numbers of colours and
fonts, and for how a font is described. Only files were examined, never the program. Those files are not in this repository, and the tests make their own.

**Confirmed** with pictures of two of the files in foobar2000 2.26.5: the order of a splitter's parts, their shares and locked sizes, which tab is in front, the
columns, the toolbars, and the colours that the user chose. One left/right splitter was 19 pixels off, perhaps as its left side cannot be narrower.

## Basics

As in [`.fcl` files](fcl-format.md#basics): little-endian numbers, a GUID is 16 bytes, a **string** is `u32` length and UTF-8.

## The file

GUID `ADA0BA98-36D4-4A16-8E14-415F73B4CB21`, `u32` count of parts, and for each: GUID, `u32` size, another GUID that differs between files, and so many bytes.

| Part | Contents |
|---|---|
| `16691D51-440B-4E55-A459-F1AFA3EBF343` | Layout: `u32` count, each: GUID, `u32` size, bytes. See below |
| `3670C62D-2CC8-4762-97A0-2440ABE8518D` | Status bar: two `u32` that are not understood, string with its pattern |
| `4F958346-B4D5-484C-AACA-2EB6FE004A49` | Toolbars: `u32`, `u32` count, each: GUID, `u32` width, `u32` (0 in all four files, but 1 for the first one in a toolbar header; perhaps a new row), `u32` size, settings. Those of the buttons are `u32` count, each: GUID, `u32` (4 in all), GUID. In these files both GUIDs are the same: those of the commands in the menus, which the public SDK lists. `857CD487-…` is a box to search with |
| `598CEE8C-8A8D-488D-AA95-CA5BDA02622D` | Colours: `u32` count, each: GUID, red, green, blue, and a byte: 0 if the user chose it. With 128 the colour that is stored is not used, but the system's |
| `779E8557-2F11-4099-A04D-527D1B61742A` | Fonts: `u32` count, each: GUID, `u32` height in pixels at 480 DPI, `u32` weight, a byte for italic, a byte for the character set, string with the family |

Of the layout, `6872CAFD-F704-4A1F-9223-B1249C4EE2F5` is the outermost element: its GUID, and its settings up to the end.
`9CF8150D-F2E6-420C-85EE-13256771D0DD` has the names of the elements that are used: `u32` count, each: GUID, string.

## Settings of elements

They may be empty, for an element that is as it was at first.

| Element | Settings |
|---|---|
| Splitter, left/right (`6A6C6E86-…`) and top/bottom (`2E898E90-…`) | GUIDs of the first (left or upper) and the second part, `u32` size of the settings of each, `u32` share of the first in ten-thousandths, both settings, `u32` DPI, for each part the size that is locked, or -1. Newer files have one more `u32`. Always two parts: more beside each other are splitters in splitters |
| Tabs (`84758751-…`) | `u32` count, `u32` the active one, each: GUID, string with the title, `u32` size, settings |
| Playlist tabs (`807F853B-…`) | GUID of the element in them, and its settings up to the end |
| Toolbar header (`2BFEBB3E-…`), toolbars above one element | `u32` size of what describes the toolbars, that (as in the part for the toolbars at the top), GUID of the element, `u32` size, its settings, one more `u32` |
| Playlist view (`B0C1C629-…`) | `u32` count of columns, `u32`, each: GUID, strings with name and pattern, `u32` width, `u32` DPI, `u32` that is 0 in most (perhaps the side). A column of the user's own has a GUID of zeros; the others have no name or pattern. `A7FAA27E-…` is the place in the playlist. Then something that is not understood: 12 bytes of zeros where nothing is grouped |
| Artwork (`9D84E85C-…`) | `u32` that is not understood (0 and 1 were seen), GUID of the kind of picture, as in the public SDK |
| Album list (`510E4C96-…`) | `u32` (1), string with the name of the view |
| Spectrum (`A66E6BA8-…`) | `u32`, which is probably the number of bars: 40 in the only file that has it |
| Library search (`C13D5322-…`) | GUID of a playlist view, and the settings of that. Not read |
| Empty | A GUID of zeros |

All GUIDs that the reader knows are in `src/ui/fth.h` and `src/ui/fth_import.cpp`. The settings of other elements are not understood. Those of components are kept as they are.
