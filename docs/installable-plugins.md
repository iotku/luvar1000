# Installable native plugins

**Decided on 2026-12-31: a native plugin is a foobar2000 component compiled for Linux.** How it works is in [Native components](native-components.md),
and how to make one in [Your component on Linux](component-authors.md).

## What was planned before

On 2026-12-27 this document described a C interface of our own, with a program to run plugins and a file format of its own. An adapter for
the SDK was to come last, as it looked like the most work. It turned out to be the least: 94 of the 98 files of the SDK compiled on
Linux unchanged, and the services that the Wine worker offers to components were already mostly free of Windows.

| | Interface of our own | The SDK |
|---|---|---|
| Work for authors | New glue code for each component | Little, except for windows |
| What it covers | DSPs and decoders at first | Also servers, tags, covers, menus, playlists |
| Who keeps it stable | We | It has been for twenty years |
| Languages | Any that can speak C | C++ |

So the interface of our own is dropped, unless somebody needs plugins in another language.

## What stays true

- **Wine is the general answer.** It runs components unchanged, also those without source and those that draw themselves.
- **A process for each plugin.** A crash does not reach the player. This is no sandbox: a plugin can do whatever the user can.
- **No store and no downloads by the player.** The user picks a file.
- **Licenses.** The SDK's is of the BSD kind and `luvar_ui.h` is MIT, so a component may have any license. Those under the GPL are never part of
  the player, its repository or its Flatpak; their authors distribute them. Not legal advice.
- `native/` keeps the plugins that are compiled into the player, see [Native plugins](native-plugins.md). That is the simplest way for what
  belongs to the player itself.

## Open

- [x] Two components by other people, compiled with little change: 7 and 35 lines, and their settings pages anew (2026-12-31, see
      [the examples](component-authors.md#porting-a-component-of-somebody-else))
- [x] The same two without any change to their source, and their pages described in a file instead of C++ (2026-12-31)
- [x] One build that runs outside and inside the Flatpak, with a player from another compiler: the example, built on Ubuntu 24.04 (GCC 13), in
      the Flatpak (GCC 15). Both on ARM, in containers (2027-01-01)
- [ ] Somebody who did not write this makes a component from the guide alone
