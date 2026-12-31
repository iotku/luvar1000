# Installable native plugins (design, not built)

**Since 2026-12-31 there is another way: components compiled for Linux with the foobar2000 SDK itself, see
[Native components](native-components.md).** It asks less of authors than what follows, which stays here until that has proved itself.

Status: an idea for later, written on 2026-12-27. Nothing here exists yet, and no decision has been made to build more than
the proof of concept at the end.

## Why

- **A way over for authors.** Whoever has worked for years on a component for foobar2000 should be able to bring that work
  here without starting again, and without giving it to this project: in their own repository, under their own license.
- **For users:** no Wine for that plugin, a faster start, less memory, and plugins on ARM.
- **For this project:** decoders whose licenses or size keep them out of the player can still be had.

Wine stays the general answer, as it runs many components unchanged. This is for authors who want more than that.

## What there is today

[Native plugins](native-plugins.md) are compiled into the player. `native/sdk/native.h` covers DSPs and decoders, and the player
makes their settings windows from a list of settings. Nothing is loaded at runtime. The interface passes C++ classes and
types of the standard library, so a plugin from another compiler or for another version of the player could crash.

## What carries over from a component

| Part | How |
|---|---|
| Engine: decoding, signal processing | Mostly as it is, if it is portable C or C++ |
| Glue to the SDK of decoders and DSPs | Rewritten, usually small. Perhaps an adapter later, see below |
| Settings | Described as a list; the player draws them |
| Win32 windows, panels, DirectX | Not at all. Rewritten, or left to Wine |

## Design

### 1. A stable C interface

One header, `luvar_plugin.h`, plain C, under the MIT license, with nothing else of the player in it.

- One exported function returns a table of functions with a version and its own size, so that later versions can add to its end.
- Only integers, doubles, pointers with sizes, and UTF-8 strings cross it. Whoever allocates something also frees it.
- Errors are return values with a text. No exceptions cross it.
- Decoder: open, info, read, seek, close. It reads files through functions that the player passes in, not by path alone, so that
  files next to the song (such as Script700 for SPC) and later servers can work.
- DSP: make, set, process, reset, latency, free.
- Settings: the kinds that `native.h` has (number, choice, switch, text).
- First version: DSPs and decoders only. Panels, library viewers and commands for tracks need designs of their own.

Until the first two or three plugins by different people work, it is marked as unstable and may change.

### 2. A process for each plugin

A small native host program loads the plugin and speaks the [bridge protocol](bridge-protocol.md), as the Wine worker
does. The player then treats both alike: bypassing after a crash, starting again, chains, the converter.

- A crash or a leak in a plugin does not reach the player.
- It keeps plugins under other licenses further apart from the player.
- It costs a process per plugin and copying the audio. The Wine worker shows that this is fast enough.
- This is not a sandbox: a plugin can do whatever the user can, like any program. The installer has to say so.

### 3. The file to install

A zip file with an ending of its own, installed from *Preferences > Components* by hand, listed there with the others:

    plugin.json              id, name, version, authors, license, address of the source, version of the interface
    x86_64/plugin.so
    aarch64/plugin.so        optional
    licenses/                texts of all licenses

- No store and no downloads by the player at first. The user picks a file.
- The list shows the license and the address of the source. A plugin without a license is refused.
- If a Windows component and a plugin play the same files, the order in *Preferences > Decoding* decides, as now.

### 4. Flatpak

The Flatpak is the only way the player is distributed, so plugins have to load in its runtime. They should need only the
C and C++ libraries and bring the rest themselves, linked in or in their folder. The runtime's versions change with its
yearly releases; a build recipe or CI template for authors should build against the oldest that we support. To be tried early,
as this is the most likely thing to go wrong.

### 5. Later, perhaps: an adapter for the SDK

The SDK's 2.x license is of the BSD kind and does not limit its use to one player. A library that implements the interfaces
of its decoders and DSPs on Linux could let authors compile that part of their code nearly unchanged. `pfc` already has code for
Linux and macOS; the rest was written for Windows. The Wine worker shows how much a real component asks for, which is a lot. Only
worth it if authors ask, and never for windows.

## Licenses

Not legal advice. To be looked at again before anything is published.

- The header is MIT, so plugins may have any license, also the GPL or a closed one.
- Plugins under the GPL are never part of the player, its repository or its Flatpak. Their authors distribute them.
- A process of its own helps to keep the two apart, but does not settle the question by itself.
- Authors must have the rights to all of their component, including engines by others.

## First example: SNES music

What was found on 2026-12-27 about `foo_input_snes` 1.0.2:

- The component names SNESAPU, from [spcplay](https://github.com/dgrfactory/spcplay), as its engine, under the GPL v2. The engine's
  own files say "version 2 or later". No source of the component itself was found: its page links to none, and a search on GitHub
  found none. The forum thread that the page links to was not read.
- SNESAPU is mostly x86 assembly, about 740 KB. An old readme says that it ran on Linux, but the 64-bit part is written for the
  calling convention of Windows. It cannot run on ARM.
- [Game Music Emu](https://github.com/libgme/game-music-emu) also plays SPC files: portable C++, LGPL 2.1. It is another engine, so
  it sounds different and has other options. Script700 is a feature of SNESAPU.

So the example uses Game Music Emu. It shows the interface, and does not replace the component.

## Proof of concept

1. `luvar_plugin.h` with decoders only.
2. The host program, with the parts of the protocol that decoding needs.
3. An SPC decoder in a repository of its own, built without the player's source.
4. Installing it by hand, from a folder at first.

It is a success if:

- [ ] `.spc` files play, seek and convert with it, and its settings show in the player
- [ ] the player goes on when the plugin is killed while it plays
- [ ] one build of it runs on the desktop, in the Flatpak, and with a player from another compiler
- [ ] memory and start are clearly better than with the component under Wine, measured
- [ ] someone who did not write it can build a plugin from the instructions alone

If the third fails, the design has to change before anything else is built on it.

## Open questions

- Is anybody interested? Asking two or three authors is cheaper than building, and should come before the interface is declared stable.
- Should the plugins in `native/` move to this interface, or stay compiled in? Staying is simpler, but gives two ways to write one.
- One process for each plugin, or one for all that the user trusts?
- Who keeps the interface stable, and for how long is an old version supported?
