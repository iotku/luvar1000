# Scripted panels

A panel that a JavaScript program draws and runs. The names and calls are those of the *Spider Monkey Panel* component
for foobar2000, so that scripts made for it have a chance to work here.

**Whether real scripts and themes by others work is UNVERIFIED.** None were at hand. All that was tried are samples and
tests of our own, written from the component's public documentation.

## The engine

The panels need [QuickJS](https://bellard.org/quickjs/) (MIT licence) when the player is built; on Debian and Ubuntu that is the
package `libquickjs`. It has to be from 2025 or later, since older ones cannot stop a regular expression that never ends, which
would freeze the player. **The one of Ubuntu 24.04 is too old.** This builds one:

    tools/build-quickjs.sh build-quickjs
    cmake -S . -B build -DCMAKE_PREFIX_PATH="$PWD/build-quickjs"

CMake looks for it and says what it found. Without it everything else works, scripts can be written
and kept, and the panels say that they cannot run. `-DSCRIPTS=OFF` leaves it out on purpose.

QuickJS was chosen because it can limit the memory of each script and stop one that does not end, in the player's own thread, and
knows current JavaScript. The engine that comes with Qt has no limit for memory.

The tests use QuickJS (tried: 2025-04-26 on ARM64, 2026-06-04 on x86-64), else `gjs`, GNOME's JavaScript, as a separate program, which tries everything
but the engine. Without both they are skipped. CI has QuickJS 2026-06-04, and so
has the Flatpak from the next version on.

## Using one

Add the element "Scripted panel" with *View > Layout > Enable layout editing mode*, and leave that mode. Then right-click the
panel and pick *Choose or write a script...*. The window that opens has samples to start with (now playing with cover, a seekbar, buttons), the text of the script, and its properties.
*Save and run* (Ctrl+S) starts it anew.

Each script has a folder of its own, `~/.local/share/luvar1000/scripts/NAME/`, with `main.js` in it. To use a script that you have,
make such a folder and copy it there with its pictures. A layout only has the name of the script and the properties, so a layout
from someone else brings no script with it.

If a script makes a mistake that it does not catch, it stops. The panel shows what went wrong and in which line, and so does the
console. *Reload* in the panel's menu starts it again. If a script has a menu of its own there, hold Ctrl and Shift while
right-clicking for ours.

## What a script may do

| | |
|---|---|
| Read files | Only in its own folder. Links that lead out of it are refused, too. |
| Write files | Only in `data` inside that folder, 100 MB at most. |
| Network | Refused, unless you allow it for this script in its window. Then: fetching with `XMLHttpRequest`, adding web addresses to playlists, and opening them in the browser. |
| Programs | Refused, unless you allow it for this script in its window. Such a program can do all that you can. |
| Playlists, playback, ratings | Allowed. Changes to the contents of playlists can be undone. |
| Tags and files of tracks | Not by itself. Entries of the player's menu that change files only run if you picked them in a menu the script showed. |
| Clipboard | Not available. |
| Time | 5 seconds to start and 2 for each call, not counting open menus. A script that is busy more than 90 % of the time for 10 seconds is stopped. |
| Memory | 256 MB for JavaScript (by the engine), 512 MB for pictures, 500 timers. |

Whatever is refused throws an error with the reason; nothing fails silently. Scripts run inside the player, so an error in the engine
itself could get around these limits. Only use scripts that you trust.

## What there is

`window`, `fb`, `plman`, `gdi`, `utils`, `console.log`, `include()`, timers, promises, and the objects that these give. Differences:

- The active playlist is the only one with a selection and a focus. Setting them in others is an error.
- `window.InstanceType` is 1, and `GetColourDUI` and `GetFontDUI` give the player's colours and fonts.
- Only front covers are known; other kinds give `null`. For tracks of music servers, use the `Async` functions.
- `on_library_items_added` and `on_library_items_removed` come with an empty list, as the player does not say which ones.
- `on_playback_stop` tells apart a stop (0) and another track (2).
- `utils.IsKeyPressed` only knows other keys than Shift, Ctrl and Alt while the panel has the focus. The player's shortcuts come first.
- `include('docs/Flags.js')` and `Helpers.js` give versions of our own if the script does not bring them. They have the usual numbers and
  small functions, not everything.
- `new ActiveXObject()` knows `Scripting.FileSystemObject` (within the folder), `WScript.Shell` (only `Run`) and
  `Microsoft.XMLHTTP` (only `GET`, not waiting). All other names fail.
- Not there, and an error when called: HTML dialogs, drag and drop, themes of Windows, packages, changing tags or attached pictures,
  choosing devices and DSP presets, locking playlists, commands in the main menu.

## Drawing

The calls of GDI and GDI+ are drawn by Qt. `src/ui/script/graphics.h` has them, and needs no JavaScript engine.

| | |
|---|---|
| Colours | `0xAARRGGBB`, also as the negative numbers that bit operations give. All calls mix half-transparent colours. |
| Shapes | Rectangles, rounded ones, ellipses, polygons, lines and gradients. `SetSmoothingMode` 2 and 4 smooth the edges. |
| Text | `GdiDrawText` with the `DT_` flags, `DrawString` with those of GDI+. Both use the same renderer, so they look alike. |
| Pictures | `DrawImage` with angle and transparency. `SetInterpolationMode` 5 shows the pixels, all others are smooth. |

What differs from Windows:

- Letters have other widths, and fonts such as *Segoe UI* are replaced by the system's if they are not installed.
- On screens with high resolution the panel counts in the desktop's units, and text and lines stay sharp.
- `StackBlur` and `GetColourScheme` use methods of our own; results are similar, not the same.
- The pictures of one panel may take 512 MB, and each side 16384 pixels.
