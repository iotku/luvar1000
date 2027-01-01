# Porting a component with an AI

*New, and only on the branch `native-components`.*

What an AI needs to make a foobar2000 component for Windows run natively in this player. Give it this file, this repository and the source of the component.
It writes two files and changes nothing in the component: a **recipe** (`CMakeLists.txt`) and a **description** of its settings (`page.qml`).

Examples: [`native/recipes/`](../native/recipes). More about what works and what does not: [component-authors.md](component-authors.md).

## First: is it worth trying?

Yes for decoders, DSPs, tag readers and services. No for what draws by itself: visualisations, panels, anything with DirectX. Such a component stays with Wine.

## 1. The recipe

Begin with a copy of [`native/recipes/foo_input_pmd/CMakeLists.txt`](../native/recipes/foo_input_pmd/CMakeLists.txt). The comment above `port_component` in
[`component.cmake`](../native/component/component.cmake) explains each part. Includes with `\` or the wrong letters are put right without your help.

1. Build without the settings pages: `WITHOUT_FILES` if they have a file of their own, else `WITHOUT_CLASSES` with the names of the
   dialog's class and the page's class. What registers them, such as `preferences_page_factory_t<page> g_page;`, goes with them. What keeps settings (`cfg_var`) has to stay.
2. Read what the compiler says. It names the lines of the original.
   - `cfg_string` has no `get_ptr`, `cfg_int` has no `get_value`: add `OLDER_SETTINGS`.
   - Undefined reference to a `static const` member: define it in a file of your own, and name that after `EXTRA`.
   - Something of Windows is missing: add it to `native/component/windows/windows.h`, if it has nothing to do with windows on the screen.
   - For anything else, a small patch after `PATCHES`.
3. Never invent what a missing function does. If it cannot be done properly here, say so to the person who asked you.

## 2. The description

```qml
import luvar 1.0

Page {
    name: "Example"; guid: "{01234567-89ab-cdef-0123-456789abcdef}"; parent: "input"

    Toggle { id: loop; label: "Loop"; setting: "{...}" }
    Group {
        title: "Ending"
        enabled: loop.checked
        Number { label: "Times:"; setting: "{...}"; from: 1; to: 99 }
        Choice { id: mode; label: "Then:"; setting: "{...}"; options: ["Stop", "Fade out"] }
        Number { label: "Fade out for:"; setting: "{...}"; suffix: "ms"; enabled: mode.value == 1 }
    }
}
```

The syntax is that of QML. The elements are not those of Qt Quick, and there is no JavaScript.

**Where to find things in the source**

| For | Look at |
|---|---|
| `setting` | The GUID of each `cfg_int`, `cfg_bool`, `cfg_string` and so on. Write it as `"{01234567-89ab-...}"`, or copy it as it is in C: `"{0x1234567, 0x89ab, ...}"`. A short part such as `0x7` has a zero before it in the first form: `07` |
| `guid`, `name`, `parent` of the page | `get_guid()`, `get_name()`, `get_parent_guid()`. Keep the GUID |
| Labels, and what belongs to a group | The dialog in the `.rc` file |
| Options of a list, and what is kept for each | `AddString` in `OnInitDialog`, and what `apply()` writes. If it keeps the number of the entry, leave `values` out. If it keeps something else, such as 44100, name that in `values` |
| `from`, `to`, `enabled` | `SetRange`, `EnableWindow`, and checks in `apply()` |

**Elements**

| Element | Of its own |
|---|---|
| `Page` | `name`, `guid`, `parent`: `"tools"`, `"input"`, `"output"`, `"display"`, `"playback"`, `"dsp"`, `"library"`, `"tagging"`, `"visualisations"`, `"root"`, or the GUID of a page |
| `Dialog` | `title`, `dsp`: the GUID of a DSP, whose settings these are |
| `Windows` | Holds several of these two, if there is more than one |
| `Group` | `title`. Holds elements. Those in no group come first |
| `Row` | Holds elements that are beside each other |
| `Note` | `text`, `warning: true` |
| `Link` | `text`, `url` |
| `Toggle` | On or off |
| `Text`, `Lines`, `Password`, `Folder` | A text. `Folder` has a button to pick one |
| `Number` | `from`, `to`, `stepSize`, `suffix`. Whole numbers unless `stepSize` is less than 1 |
| `Choice` | `options`, `values`. Without them, an `id` and a function in C++, see below |
| `Button` | `label`, `help`, `saves: true`, `question`. Needs `id`, and a function in C++, see below |

- All but `Row` may have `id`, `enabled` and `visible`. Those for values also have `label`, `help` and `setting`.
- `enabled` and `visible` may use `id.checked` of a `Toggle` and `id.value` of the others, with `==`, `!=`, `<`, `>`, `<=`, `>=`, `&&`, `||`, `!` and brackets. The value of a `Choice` is
  what is kept, or the number of the entry, from 0 on.
- Defaults are not written down: the component has them.
- `type` is only needed for older settings that are no whole numbers: `"float"`, `"double"`, `"bool"`, `"uint8"`, `"int32"`, `"int64"`.
- In a `Dialog`, elements have `at` and `type` instead of `setting`: the byte in the preset where the value begins, and how it is kept. This is only possible
  if presets always have the same layout. Changes are heard at once.

**Buttons** (`BN_CLICKED`, `COMMAND_HANDLER_EX`)

- One that only opens a dialog to pick a folder is part of `Folder`, and needs nothing. Leave out *OK*, *Cancel*, *Apply* and *Reset*: the player has them.
- Any other is a `Button` and a `luvar::button` in a file after `EXTRA`. See *Buttons* in [component-authors.md](component-authors.md#buttons), and do there what the
  handler in the source does. If the source asks with `MessageBox` first, that is `question`. If it reads settings that it saved just before, `saves: true`.
- If `apply()` does more than keep settings, such as starting something anew, do that in `luvar::after_apply`.
- It runs in a thread of its own. Put calls of services of the SDK into `fb2k::inMainThreadSynchronous([&] { ... }, run.abort())`.

**Choices that are only known as the page opens** (`CB_ADDSTRING` in a loop over devices, servers and the like): leave out `options`, and write a `luvar::choices`
in a file after `EXTRA`. See [component-authors.md](component-authors.md#choices-that-are-only-known-as-the-page-opens). Fixed entries stay `options`.

**Translations**: write the English texts into the description. If the source has a function that translates, give it to one `luvar::translation`. Do not translate anything yourself.

**What a description cannot do**: tables, lists where several entries can be chosen, and elements that come and go. Tell the person, and use `luvar::page` in C++ for those
(see `native/component/luvar_ui.h`), in a file after `EXTRA`. Both can be used side by side.

## 3. Check it

```
build/bridge-cli --worker build/native/component/luvar-host -- describe build-example/foo_example.so page.qml
```

It names each mistake with its line, and ends with 1 if there are any. Go on until there are none. Then compare what it prints with the source,
as these mistakes cannot be found for you:

- [ ] Each value is the default from the source. A wrong one means that `setting` is the GUID of something else
- [ ] Each label says what its setting does
- [ ] The options of a list are in the order of their numbers
- [ ] No setting of the original page is missing. Those that the original does not show either stay away

Then run what the component does, such as `-- decode foo_example.so song.ext out.wav`, and tell the person what you tried and what not.
