# Your component on Linux, without Wine

*This is new, and only on the branch `native-components`. Until a release has it, things may still change.*

Most components run in this player under Wine as they are, and nothing has to be done for that. If you have the source of one, you can
also compile it for Linux, with the same foobar2000 SDK. It then starts faster, takes less memory, and works on ARM.
It stays yours: in your repository, under your license.

## What carries over

| Part | Work |
|---|---|
| Decoders, DSPs, tag readers, services such as a scrobbler | Mostly none but what GCC or Clang finds |
| Settings in `cfg_var` and `advconfig` | None. Advanced settings appear in *Preferences > Advanced* |
| `http_client`, `playback_control`, `playlist_manager`, `metadb`, title formatting, menus of tracks | None |
| Settings pages and dialogs made with Win32, WTL or ATL | Described in a file, without code, see *Windows without code* |
| Lists and trees, such as a browser for a server | Made anew in C++, see *Windows* |
| Panels that draw themselves, visualisations, DirectX | Not possible. They stay with Wine |

## Start

You need CMake 3.22, GCC 13 or newer, and the source of this player, for the SDK and `native/component`.

```
cp -r luvar1000/native/component/example foo_dsp_mine
cd foo_dsp_mine
cmake -B build -DLUVAR1000=/path/to/luvar1000
cmake --build build -j$(nproc) --target foo_dsp_example-package
```

`build/foo_dsp_example.fb2k-component` is the file to install, under *Preferences > Components*. The example is a DSP in one file,
with its dialog in another. For a component of your own:

```cmake
add_component(foo_mine main.cpp decoder.cpp)
target_link_libraries(foo_mine PRIVATE something)
add_component_package(foo_mine release/foo_mine.fb2k-component)
```

The last line takes along what is in your package for Windows or the Mac, so that one file serves all systems:

    foo_mine.dll                  Windows, 32 bits
    x64/foo_mine.dll              Windows, 64 bits
    mac/foo_mine.component        macOS
    linux-x86_64/foo_mine.so      Linux
    linux-aarch64/foo_mine.so     Linux on ARM, if you build it there

If a file has both, the player uses the one for Windows until the user picks *Version to use > Native, without Wine* in the list
of components. Settings are not taken over between the two.

## What compilers find

- Include `<SDK/foobar2000.h>` and single files of `<helpers/...>`. `foobar2000+atl.h` has no ATL here, and there is no libPPUI.
- `#ifdef _WIN32` around what is for Windows. What is not Windows is not always a Mac: ask for `__APPLE__` or `__linux__`.
- Names of files: small and capital letters differ, and folders are separated by `/`. Paths and all texts are UTF-8.
- `#include <sdk\cfg_var.h>` needs `/`, and the same letters as the file: `<SDK/cfg_var.h>`. This was the most frequent change in a
  component we tried.
- `wchar_t` has 4 bytes, `long` has 8.
- A `static const` member whose address is taken needs `constexpr`. Names such as `M_PI` are macros.
- If settings are made with the `cfg_var` from before foobar2000 2.0 (`get_data_raw()`, or `cfg_string::get_ptr()`):
  `target_compile_definitions(foo_mine PRIVATE LUVAR_CFG_VAR_LEGACY)`.
- Texts that are not UTF-8, such as Shift-JIS in old formats, go through `iconv`.
- A component exports nothing but its entry point; `add_component` sees to that. Do not rely on finding symbols of another component.
- Link libraries of your own into it. Only the C and C++ libraries are sure to be there. Build on a system no newer than
  Ubuntu 24.04, so that it also loads in the Flatpak.

## Windows without code

Most settings pages only show settings. Such a page is a file, `add_component_description(foo_mine page.qml)`, which goes beside the `.so`:

```qml
import luvar 1.0

Page {
    name: "Mine"; guid: "{01234567-89ab-cdef-0123-456789abcdef}"; parent: "tools"

    Toggle { id: on; label: "Use it"; setting: "{...}" }
    Number { label: "For:"; setting: "{...}"; from: 1; to: 60; suffix: "seconds"; enabled: on.checked }
}
```

`setting` is the GUID of a `cfg_var`. The component needs nothing else for this: defaults, *Apply* and *Reset page* work by themselves, and the running
component has the new values at once. `Dialog` does the same for the preset of a DSP. All elements are in
[Porting a component with an AI](porting-with-ai.md#2-the-description), which is also the text to give to one that writes the file for you. The syntax is that of QML, but
this is not Qt Quick, and there is no JavaScript.

```
build/bridge-cli --worker build/native/component/luvar-host -- describe foo_mine.so page.qml
```

prints what is in the page, and names mistakes with their lines. The player shows the same mistakes as a page of their own.

### Buttons

`Button { id: test; label: "Test"; saves: true }` needs a function with the same id, and the GUID of the page or the DSP. It can be in any file of the component:

```cpp
#include <luvar_ui.h>

static luvar::button g_test(kPageGuid, "test", [](luvar::button_run& run) -> std::string {
    run.say("Testing...");
    if (!server_answers(run.value("server"), run.abort())) throw std::runtime_error("The server does not answer");
    return "Connected";
});
```

- What it returns is shown beside the button, and what it throws, too. The button is grey meanwhile. Buttons in one `Row` share that place.
- It runs in a thread of its own and may wait. Give `run.abort()` to whatever waits: it says that the window was closed, or that the player ends.
- **Most services of the SDK belong to the main thread**, and do not always notice. Reach them with `fb2k::inMainThreadSynchronous([&] { ... }, run.abort());`
- `run.value(id)` is what an element had when the button was pressed. `run.set(id, text)` changes it as the user would: in a page it still needs *Apply*.
- `saves: true` applies the page first, for functions that read the settings. `question: "Really?"` asks first, with *OK* and *Cancel*.
- `static luvar::after_apply g_applied(kPageGuid, [] { ... });` runs in the main thread after *Apply*, for pages that do more than keep settings.

A button without a function, and a function without a button, are among the mistakes that `describe` names. The example has a button that measures how loud the music is.

### Choices that are only known as the page opens

A `Choice` with an `id` and without `options` is filled by a function:

```cpp
static luvar::choices g_devices(kPageGuid, "device", [](luvar::button_run& run) -> std::vector<luvar::choice> {
    return {{"Default", ""}, {"Speakers", "hw:0"}}; // what is shown, and what is kept
});
```

- It runs as the function of a button does: in a thread of its own, with `run.abort()`, `run.say()`, `run.value()` and `run.set()`. What it throws is shown beside the element.
- It runs as the window opens, after an *Apply* that changed something, and when a button calls `run.reload("device")`. What was there before stays until it is done.
- If what is kept is none of its entries, such as a device that is not connected, it is shown after them and stays.
- The setting may be a number. Its values are texts here all the same: `{"Three", "3"}`. In `enabled` and `visible` they are numbers.

### Other languages

If the component has translations, one function is enough for all of its descriptions:

```cpp
static luvar::translation g_translation([](const std::string& english) -> std::string { return tr(english); });
```

Names of pages, labels, help, suffixes, notes, options and questions of the description go through it each time they are shown, in the main thread, so another
language is there at once. It gives back what it does not know. What functions of buttons and choices say, they translate themselves.

## Windows

`#include <luvar_ui.h>`. A component says what is in a window, and the player draws it in its own colours. There are no window handles.

| Service | For |
|---|---|
| `luvar::page` | A page of the preferences with lists or other parts that change: text, password, number, switch, choice, list, button, table |
| `luvar::player_windows::show_dialog` | A dialog with the same parts, also for the settings of a DSP (`show_config_popup`) |
| `luvar::tree` | Rows that are loaded when somebody opens them, with a search, a menu, a line below for how things are, and dragging tracks out. The player goes back to the row where the user was, by its `id`, so ids have to stay the same |
| `luvar::text_panel` | Lines that may have times, such as lyrics |

The header explains each. Examples of all of them: `native/components/foo_navidrome/linux`.

## What differs from foobar2000

- A component runs in a process of its own, and is started again after a crash. It may run more than once at a time: for playback,
  while the library is read, and for a page of the preferences. Settings are shared and saved when a page is applied.
- Only `luvar_ui.h` shows windows. `popup_message` is shown by the player. Dialogs for files are not available, except for `Folder` and `control_kind::folder`, a text with a button to pick a folder.
- `uSetClipboardString` copies text. `uGetClipboardString` always fails: what is on the clipboard may come from any program, and components do not see it.
- These services are missing: `contextmenu_manager`, `mainmenu_manager`, `playlist_incoming_item_filter`, `search_index_manager`,
  `library_search_ui`, `fileDialog`, `imageLoader`, `imageViewer`, `replaygain_scanner`, `resampler_manager` and `progress_meter`. Autoplaylists are
  refused. `X::get()` of a service that is missing ends the process, as in foobar2000; `X::tryGet()` does not.
- The library is only sent to a component once it asks for it, with `get_all_items`, `enum_items` or a callback. The first call waits for that, and a large
  library takes memory in the component's process, so do not ask without need. From then on `library_callback` and its dynamic versions say what changes.
- Commands of the main menu are in the same menu as in foobar2000, in groups and submenus of the component as well, and can have keys. Left out are
  commands that change while the player runs (`mainmenu_commands_v2`) and those in groups that the player does not know. A command that is disabled is still
  shown, and refused when it is used.

## Porting a component of somebody else

If its license allows it, its source can stay as it is, so that an update is only a new checkout. `port_component` takes the place of `add_component`:

```cmake
port_component(foo_example
  SOURCE ${SOURCE}                  # only read
  WITHOUT_CLASSES example_page      # what shows windows
  DESCRIPTION page.qml)
add_component_package(foo_example)
```

It compiles a copy in the build folder, in which includes have `/` and the right letters, and from which the classes you name are gone. Lines keep their
numbers, and errors name the original files. Headers of Windows that are about files, paths and texts have stand-ins in
[`native/component/windows`](../native/component/windows). If a class is not found, or a patch does not fit, it stops and says so. Python 3 is needed. All parts are explained above
`port_component` in [`component.cmake`](../native/component/component.cmake).

What needs code goes into a file of yours, after `EXTRA`: what buttons do, what fills a `Choice`, the translations, and a `luvar::page` for a page with a table.

Two examples are in [`native/recipes`](../native/recipes). We compiled and tried both here, not their authors. They are not part of the player, and nothing of them is in this repository.

| | Their source | Ours |
|---|---|---|
| A scrobbler, [foo_listenbrainz2](https://github.com/phw/foo_listenbrainz2) | Unchanged | The recipe, and a page of 30 lines |
| A decoder, [foo_input_pmd](https://github.com/stuerp/foo_input_pmd), 15,000 lines | Unchanged | The recipe, a page of 24 lines, and one line of C++ |

## Trying it

`luvar-host` is the program that runs it. To see what it says, start the player in a terminal. To try one without the player:

```
build/bridge-cli --worker build/native/component/luvar-host -- run in.wav out.wav foo_dsp_mine.so
build/bridge-cli --worker build/native/component/luvar-host -- decode foo_input_mine.so song.ext out.wav
```

If something of the SDK is missing that you need, please open an issue with the name of the service.
