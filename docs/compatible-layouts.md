# Compatible layouts (design, partly built)

Written on 2026-12-27. Both kinds of files can be imported since then, from nine real ones. The numbers of two `.fth` files
were compared with pictures of the original's window.

## Goal

Someone moves their layout file from foobar2000 to this player and gets **effectively the same layout**, for both interfaces:

| Interface | File | Today |
|---|---|---|
| Default User Interface | `.fth` | [Read](fth-format.md), with [losses](interface.md#themes-of-the-originals-default-interface) |
| Columns UI | `.fcl` | [Read](fcl-format.md), with [losses](interface.md#layouts-from-columns-ui) |

"The same" means:

- **Must match:** which panels there are and how they are nested, their shares of the window, tabs and their titles, captions, locked and hidden
  parts, columns with their order, widths, sides and patterns, groups, colours, and fonts where they are installed.
- **Should match:** row heights, spacing, toolbars and their rows, sorting patterns, colours from scripts, options of single panels.
- **Will not match:** icons, the exact drawing of controls and letters, and the frame of the window.

**Nothing is lost in silence.** What cannot be taken over is listed before the import, keeps its place in the layout, and says there what is missing.

## What stands in the way

| | Gap | Affects |
|---|---|---|
| 1 | Imports of two `.fth` files were compared with pictures of the original: the panels of one and the toolbars of the other are in their places. Five `.fcl` files were compared, too, see below. The others were not | both |
| 2 | In `.fth`, groups, sorting, and the settings of most panels are not understood. Seven kinds of toolbars are, and all buttons for standard commands; the numbers of the other toolbars are not known yet | `.fth` |
| 3 | Panels of components become empty places. In `.fth`, those of installed ones are filled | `.fcl` |
| 4 | Many elaborate themes are mostly scripts. Ours follows Spider Monkey Panel; many newer themes use JScript Panel 3 or JSplitter, and some use web views | both |
| 5 | Things that our interfaces cannot do yet, see below | both |

Gap 5, from what the import reports as lost today: side captions, panels that hide by themselves, filter panels in several places,
columns that are hidden or only for some playlists, centred text, patterns for sorting, pinned columns, scripts for colours,
colours and fonts of single panels, and the widths and buttons of toolbars.

## What nine real files showed

From public themes, four `.fth` and five `.fcl`, all small. A small sample: it says what is possible, not how common something is.

- **`.fth`:** all have the same structure, described in [the notes](fth-format.md). Two of them are mostly made of elements that we have, one is
  only a playlist, and one is a single script panel.
- **`.fcl`:** all five open without a damaged part, and columns, groups, colours and fonts have sensible values. But of the four that have a layout, **none is
  usable here**: two hold everything in a *Panel Stack Splitter*, a component for free placement, and two consist of a single script panel.

## Columns UI layouts against pictures of the original

In December 2026 we looked at 58 `.fcl` files from 39 public repositories. All of them open without a damaged part. In 37 everything is within one or two panels
for scripts or free placement (mostly *Panel Stack Splitter* and *JSplitter*), so little of those can arrive. The other 21 mix those with ordinary panels.

Five of the latter have a picture of the original that fits the file, and were imported and compared:

| Layout | Ordinary panels | What arrives | What differs most |
|---|---|---|---|
| `metal2050/foo_fooqux` (`COLUMNSUI2022.fcl`) | all 7 | panels, filters, columns, groups | no covers beside the groups, no filter search, columns do not fill the width |
| `segfo/foobar2kUICustomizeFile` | 4 of 6 | panels, columns, groups | no covers beside the groups; buttons and seekbar below the artwork are empty places |
| `trampoholic/FooBurn` | 5 of 9 | tabs, spectrum, details, properties | the old *Columns Playlist* is an empty place, and so are the buttons |
| `letsconfuse/foobar2000-64bit-column-ui-theme` | 5 of 11 | playlist, album list, artwork, dark colours | buttons in the layout, the output device, OpenLyrics |
| `GemedetAdept/violet_exoplanet` | 3 of 7 | playlist and its colours | colours of the rest of the window, panels that hide by themselves |

What to do, by how much it would help:

1. Covers beside the groups if the file does not say: both pictures of such files show them. We take that for no
2. Buttons, seekbar, order and menus as panels in the layout: they can be toolbars there now, as for `.fth`
3. *Columns Playlist* as the playlist
4. The toolbars *Filter search* and *Output device*, which we have by now
5. Panels of installed components, such as OpenLyrics, as for `.fth`
6. Columns that share the width of the playlist
7. Centred text, and each toolbar's own buttons and width
8. Colours for more than the lists

## Design

### 1. Real files first

Public themes on GitHub have real files of both kinds: `.fcl` from 1 KB to 900 KB, `.fth` from 1 KB to 1.3 MB. Those with a picture of how they
look in the original are worth the most. Layouts of everyday users would be better still, as published themes lean on scripts.

- Files by others stay out of this repository unless their license allows it. A script fetches them for local tests.
- For exact questions, **pairs** are needed: export, change one thing, export again. Someone with the original has to make those.
  About ten pairs should settle most of a format: one splitter moved, one tab added, one colour changed, and so on.

### 2. Reading `.fth`

Built, from [notes of facts](fth-format.md) in our own words. The settings of the original's own elements are in no public source, and can only be learned from pairs.

- Only files are examined, never the program: no disassembly.
- The reader treats a file as hostile: every size is checked, and unknown blocks are skipped and named.
- If the settings of a panel are not understood, the panel appears with our defaults. That alone gives most of a layout.

### 3. One model for both

Both readers fill the same `Plan` that the `.fcl` import has today (layout, columns, groups, look, toolbars, taken, missing). The preview, *Undo the last
import* and the report are then shared. `.fth` goes into the default interface, `.fcl` into the Columns interface.

What was not understood is kept in our layout as it came, with its GUID and bytes. When a later version understands it, or the component is
installed, the place fills in without a new import.

### 4. Panels

In this order, for each GUID in a file:

1. **Ours**, with the settings that we can read.
2. **An installed component's.** Panels for the default interface already run in a Wine worker. The bytes from the file are what
   such a component wrote itself, so they can be handed to it unchanged. Panels made only for Columns UI need its own interface in the worker, which does
   not exist yet.
3. **Free placement**: a *Panel Stack Splitter* becomes splitters where its parts lie side by side. Whether that is often possible, or needs an element of its own, is open.
4. **A scripted panel**, if the GUID is that of a script component: the script and its properties go into ours.
5. **A labelled place**, which names the component. If it is one that is known to work, the place says that installing it helps.

### 5. Scripts

A matter of its own, and the largest. The import should carry the script over in any case, and say which functions are missing. How far to go
beyond Spider Monkey Panel is decided by counting what real themes call, not by completing an interface for its own sake. Themes on web views are out of scope.

### 6. Sizes

Sizes in files are in pixels, for a certain DPI and window. They are converted to shares of the window, except for locked parts, which keep
their size, scaled to the screen here.

## How we know that it works

A set of real files, at least five of each kind, and for each:

- **Structure, automatic:** the tree of panels, columns, groups and colours equals a list written down from the original.
- **Report, automatic:** everything in the file is either taken over or named as missing.
- **Look, by eye:** pictures of both side by side at the same window size. No comparison of pixels.
- **Damage, automatic:** cut and altered copies never crash it.

The number to improve is the share of panels in the set that arrive as working panels.

## Steps

| | Step | Done when |
|---|---|---|
| 1 | Import `.fth`: structure, tabs, titles, columns, colours, fonts, status bar, toolbars | Built. Two of the four files compared with pictures of the original. Open: the others |
| 2 | Keep what is not understood, and fill the places of installed components | Built for `.fth`: a place keeps the number and the settings, and is filled as soon as a component has that panel |
| 3 | The other toolbars in `.fth`. Then groups, sorting and settings of single panels, by pairs, the most used first | Set aside on 2026-12-27: what is known of the format is enough for now, and no more pairs are being made |
| 4 | Compare imported `.fcl` files with the original | Each report is right |
| 5 | Close the gaps in our interfaces, the most frequent in the set first | |
| 6 | Free placement and scripts, by what the set uses | |

Steps 1 to 3 concern the default interface, which comes first in the plan. Steps 4 and 6 can wait for the Columns interface near the end.

## Open questions

- Should we also **write** `.fth` or `.fcl`? Not planned. Moving here matters more, and a file that the original reads wrongly could harm
  someone's setup. Our own themes stay JSON.
- Import straight from a profile folder of the original, for those who never exported? Its settings files hold more, but their form is
  another unknown. Later, if at all.
- Who can make pairs of files with the original?
