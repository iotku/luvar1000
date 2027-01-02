# Tested components

What has been tried with real foobar2000 components, and how far. A component that is not here is not known to fail:
nobody has written down how it went. As of 2026-12-28, with the current source; older releases may do less.

Components are not part of this project and are not distributed with it. Get them from their authors.

## Overview

- **Desktop**: used and heard on a real Linux desktop, with real music.
- **Automated testing**: run by scripts under Wine in a VM or container, with generated files, and the result measured or
  looked at.
- **-**: not tried, or not reported.

| Component | Version | Kind | Desktop | Automated testing in a VM |
|---|---|---|---|---|
| [MIDI Player](#midi-player) (`foo_midi`) | 3.3.0 | Decoder | Plays | 64-bit, 32-bit |
| [DSD Decoder](#dsd-decoder) (`foo_input_dsd`) | 3.0.6 | Decoder | Plays | 64-bit, 32-bit |
| [Super Audio CD Decoder](#super-audio-cd-decoder) (`foo_input_sacd`) | 2.0.30 | Decoder | - | 64-bit, 32-bit |
| [USF decoder](#usf-decoder) (`foo_input_usf`) | not noted | Decoder | Plays | - |
| [SNES Decoder](#snes-decoder) (`foo_input_snes`) | 1.0.2 | Decoder | Plays well | 64-bit |
| [Graphic Equalizer](#graphic-equalizer) (`foo_dsp_xgeq`) | 0.4.8 | DSP | Works | 64-bit; 32-bit window only |
| [MathAudio Headphone EQ](#mathaudio-headphone-eq) (`foo_headphone_eq`) | not noted | DSP | Works, see below | 64-bit |
| [Amplify](#amplify) | not noted | DSP | Works | - |
| [Effect DSP](#effect-dsp) (`foo_dsp_effect`) | not noted | DSP | Works | - |
| [Dehum](#dehum) (`foo_dsp_dehum`) | 1.1.3 | DSP | - | 64-bit, 32-bit |
| [Declick](#declick) (`foo_dsp_declick`) | 1.1.4 | DSP | - | 64-bit, 32-bit |
| [Crossmix](#crossmix) (`foo_dsp_crossmix`) | 0.6.1 | DSP | - | 64-bit; 32-bit without mixing |
| [Geiss](#geiss) (`foo_vis_geiss`) | 0.0.6 | Visualisation | Works | 64-bit |
| [Matrix](#matrix) (`foo_vis_matrix`) | 0.0.7 | Visualisation | Works | 64-bit |
| [MilkDrop 2](#milkdrop-2) (`foo_vis_milk2`) | 0.10.5 | Visualisation | - | 64-bit |
| [Shpeck](#shpeck) (`foo_vis_shpeck`) | 0.3.7 | Visualisation: runs those of Winamp | - | 32-bit, with AVS and a test plugin |
| [AVS](#avs) (`foo_vis_avs`) | 0.0.20 | Visualisation | Works well | 64-bit, 32-bit |
| [OpenLyrics](#openlyrics) (`foo_openlyrics`) | 1.14 | Panel: lyrics | - | 64-bit |
| [TagBox](#tagbox) (`foo_tagbox`) | 0.222 | Panel: tags | - | 64-bit, 32-bit |
| [BPM Analyser](#bpm-analyser) (`foo_bpm`) | 0.2.4.10 | Commands for tracks | - | 64-bit |
| [Navidrome](#navidrome) (`foo_navidrome`) | 1.50.0 | Music server | Works very well | In part, without a real server |

If a component comes with both a 64-bit and a 32-bit version, the player uses the 64-bit one.

## Decoders

### MIDI Player

- Desktop: `.mid` files play with LibADLMIDI, its built-in synthesizer.
- Automated testing: a generated file has the right length, and its information is read. All five settings pages are drawn.
- Needs version 0.0.8 of the player or later. Before, every file failed with "Service not found".
- Not tried: SoundFonts with BASS MIDI or FluidSynth, MT-32 ROMs, VSTi and CLAP plug-ins, and formats other than `.mid`.
- Not tried either: its menu commands for single tracks.

### DSD Decoder

- Desktop: `.dsf` files convert to WAV, and play at 88.2 and 176.4 kHz.
- Automated testing, with DSD64 stereo as DSF and DFF:
  - As DoP, every bit matches the source, also after seeking.
  - As PCM at 44.1 kHz, test tones have the right level, with noise at least 62 dB below them.
  - 48, 88.2, 96 and 192 kHz play, too. 48, 96 and 192 kHz need version 0.0.8 of the player or later.
  - ID3v2 tags of DSF files are read.
- Not tried: a DAC that plays DSD, SACD images, DST compression, WavPack DSD, more than two channels, rates above DSD64.

### Super Audio CD Decoder

- Automated testing: the same files as for DSD Decoder, with the same results for DoP, 44.1 kHz and tags.
- Not tried: SACD images, which are its main purpose, other PCM rates, and what is listed for DSD Decoder.

### USF decoder

- Desktop: `.miniusf` files play perfectly fine, and convert to WAV.
- The `.usflib` file that a `.miniusf` names has to be in the same folder. If it is not, the message says which one is missing.

### SNES Decoder

- Desktop: `.spc` files play well. Up to 0.0.10 of the player, there were audible faults through PipeWire on a sound card that ran at
  44.1 kHz, and none with the decoder's own sample rate set to that. The music is at 32 kHz, which many cards lack. The player
  now converts it to the card's rate itself, which ended the faults.
- Automated testing: a `.spc` file converts to WAV with its length, at 32 kHz.

## DSPs

### Graphic Equalizer

- Desktop: it loads, its window opens, and the bands can be set.
- Automated testing: with 1 kHz raised by 12 dB and its automatic volume on, a 100 Hz tone fell by 11.8 dB, and a 1 kHz tone
  stayed the same.

### MathAudio Headphone EQ

- Automated testing: its window opens, *Import* reads AutoEq's `ParametricEQ.txt`, and presets are kept. With ten filters, at 44.1, 48
  and 96 kHz, it gives the same sound as the player's own *Parametric equalizer*: the difference is at -152 dB, which is the
  rounding to 32 bits. Only the volume differs, by less than 0.1 dB, as it chooses its own instead of the file's preamp.
- Desktop: up to version 0.1.9 of the player, switching any DSP on or off while it was active ended in error messages: it cannot run
  twice at a time, and the player started a second worker for each change. Now the worker goes on, which is confirmed.
- Converting has a worker of its own, which up to 0.1.9 failed while this one was active for playback: it writes a DLL into the Wine
  prefix each time it starts, which the other worker has loaded. Now the player puts a copy in its place first. Automated testing: two
  conversions at once during playback give exactly the sound that one alone does, and playback is not disturbed. Desktop: converting works.
- Desktop: "AppData Error!" also came whenever a setting of another component, such as MilkDrop, was changed, and the DSP was gone. The
  player then asks all components again what they offer, and some versions of this one write their DLL for that, too. Automated testing,
  with a copy that was changed to do so: the error came, and does not any more, which is confirmed on the desktop. The same goes for opening its window in a worker that
  has not played anything yet.

### Amplify

- Desktop: it changes the volume, and its settings are heard while music plays.

### Effect DSP

- Desktop: its sliders are easy to use with a worker of version 0.1.0 or later. Before, a click only moved them by a step, and the
  wheel did nothing. Which of its effects were tried is not noted.

### Dehum

- Automated testing: hum at 50 Hz fell from -20.0 to -70.5 dB, and a tone at 1 kHz did not change. Its window opens, and presets
  are kept.

### Declick

- Automated testing: clicks became about 45 times smaller, and tones did not change. Its window opens, and presets are kept.
- It holds back up to 7 seconds of sound, so changes to it can take a while to be heard.

### Crossmix

- Automated testing: a 20 s fade-out and a 40 s fade-in were mixed, 60 s in all, and became 50.55 s. Its window opens.
- It only mixes what is quieter than its threshold. Tracks that end louder pass through as they are.
- With the 32-bit version, only a single track was passed through, which does not mix anything.

## Panels

### OpenLyrics

- Automated testing: as the only panel of a layout, it shows the timed lyrics from a FLAC file's tags and moves with the music.
  Its right-click menu has all its entries, and *Edit lyrics* there opens its editor.
- Needs version 0.1.2 of the player or a later one. Before, it was not offered, and its worker would have stopped.
- Its editor and its messages keep the keyboard while they are open (tried with KWin on Wayland). Opened from the menu of a track, the
  editor takes a moment to appear, and what is typed until then goes to the playlist.
- From version 0.1.3 on: *Preferences* in its menu opens its page, and Japanese, Chinese and Korean show if the
  system has fonts for them, such as Noto Sans CJK. Tried with lyrics. Typing them with an input method in its search is not tried.
- From version 0.1.3 on: *Open external window* shows the lyrics. Before, the window stayed white. It begins with the next
  track, as OpenLyrics itself does it, and until then it has the artist and title. Its background cannot be see-through, as Wine
  lacks what that takes, so its setting for that is always on when the worker starts.
- Up to version 0.1.4, *Search sources* in its preferences was empty, and *Apply* on any of its pages saved it like that. From then on,
  OpenLyrics no longer searched by itself, only when asked to. With version 0.1.5 or later (and its worker), *Reset page* there and
  *Apply* bring the usual sources back.
- From version 0.1.5 on: *Syntax help* under *Searching* in its preferences shows our own help on title formatting. Before, it ended the worker.
- Without lyrics in the file, it found them online, showed them, and saved them to
  `~/.local/share/luvar1000/component-settings/profile/lyrics/`.
- Not tried: sources that are off at first, uploading lyrics, saving from its editor, and the menu commands for tracks.
- Among the sources that it asks at first are two online services. It sends them what they need to find a song, such as its artist and title;
  which sources it asks is in its settings.

### TagBox

- Automated testing: its panel shows the tags of what is selected in the playlist. A title typed there and *Apply Changes* gave
  the player just that change for that file. The player asks before it writes, as with every component.
- Needs version 0.1.6 of the player or later, and its worker. Before, the panel ended its worker.
- While one of its fields has the focus, Delete, Ctrl+A and other keys for text are for the field, not for the player.
- From version 0.1.7 on, it also shows tags that change elsewhere while the track stays selected. Automated testing.
- From version 0.1.7 of the player (and its worker) on, the arrows beside its fields open their lists there, as wide as the text. Before, they
  opened in the middle of the screen and were cut off. Tried in a VM: choosing *Clear* or a genre, and closing the list without a choice.
- It follows the active playlist, not the selection in the library or in filters. If more than 5000 tracks are selected, it shows none.
- Its fields suggest no values from the library while you type.
- With a very long playlist of tracks from a server its worker takes more memory, as it goes through the whole playlist.
- Not tried: several tracks at once, its settings, its menu command, ratings, and tracks on a server.

## Visualisations

### Geiss

- Desktop: it works well, also in its own full screen after a double-click.
- Automated testing: as a panel it kept drawing for 15 seconds of music, at 17 to 36 pictures a second on two slow cores
  without a graphics card.
- Needs version 0.1.0 of the player or later. Before, its worker stopped after a few pictures, and the console said
  "presets_first_run failed: Invalid path".
- Automated testing: a double-click opens its full screen, Escape ends it, and the panel goes on.
- Its settings are in its own right-click menu, under *Configure*.
- Up to 0.0.10 of the player it can freeze in a panel that is much higher than wide. This is a fault of Geiss: one of its movements
  never ends then. The player now gives it a wider place and shows the middle of its picture. Automated testing: it went
  on in each of the runs with panels up to 1738 pixels high, where it froze in some of them before.
- Not tried: changing its settings, and saving and loading presets.

### Matrix

- Desktop: it works well with a real graphics card, also in its own full screen after a double-click.
- Automated testing: it draws as a panel and in its own full screen, which a double-click opens and ends. That was with
  Vulkan done by the processor, on two slow cores, at about 7 pictures a second.
- It draws with Vulkan, so it needs a Vulkan driver for the graphics card.
- Needs version 0.1.0 of the player or later. Before, it stayed blank.
- Automated testing: it gets the cover of the playing track, in version 0.1.0 of the player or later. Not tried: showing it as the
  background, which is a setting of its own and off at first.
- Its *Tuning...* window opens. Not tried: changing something there, presets, lyrics and terminal effects.

### MilkDrop 2

- Automated testing: as a panel it kept drawing, also while the window changed its size, at about 20 to 30 pictures a second on
  two slow cores without a graphics card.
- Needs version 0.1.0 of the player or later. Before, it could not be loaded.
- Presets whose path has 260 characters or more no longer end it, from version 0.1.5 on. That happened now and then, when
  *Scan for presets recursively* is on and its turn came to such a preset. Tried in a VM: it draws on, and the console names the mistake.
- From version 0.1.7 on, a preset whose shaders Wine cannot compile no longer freezes it. For some loops Wine's compiler would take
  practically for ever, and all of MilkDrop waited for it. A second MilkDrop that came to such a preset stood still, too. Now each shader
  gets 3 seconds of computing time. After that it is left out, the console says so, and MilkDrop goes on without it. Tried in a VM with
  made-up presets.
- Now and then it may fail to start with "Error compiling vs_4_0_level_9_1 warp shader", and crash after *OK* (seen in the Flatpak, 2027-01-01).
  Automated testing: this is what comes if the process that compiles shaders ends too early. Now each shader is tried twice, and then
  without that process, and MilkDrop starts also if it is ended each time. Why it ends on the desktop is not known. The console says so.
- On its first start it moves its shaders to the profile folder. Workers that start at the same time now wait for that.
- Up to version 0.1.9 it froze for minutes when the selection or the playlist changed while a very long playlist was shown.
- Should it freeze again, the console (*View > Console*) says "a visualisation stands still at the preset ..." after 5 seconds without a
  picture during playback, and in the lines below where it is. These lines are what a report needs. The preset is the one that was shown,
  which need not be the reason.
- It brings no presets. Until there are some it shows a plain wave and its list of presets, whose first line says in which
  folder it looks.
- It gets the cover of the playing track. Not tried: presets that show it, its settings and its own full screen.
- Scroll Lock keeps the preset in a panel, and lets it go again, from version 0.1.1 of the player on. Tried in a VM with four small
  presets. Its menu has *Lock Preset*, too; after that, the key may need a second press. Without presets it always says that it is locked.

### Shpeck

- It runs visualisations made for Winamp and brings none. Its preferences, under *Display > Visualisations > Shpeck*, name a Winamp
  folder: whatever is there as `Plugins\vis_*.dll` can be used. Restart the player after changing that.
- Automated testing: with a small test plugin, the panel draws and the plugin gets the sound. Right-click it > *Autostart Plugin*
  chooses which one runs. Without any plugin the panel is black and says "[ SHPECK ]".
- Needs version 0.1.6 of the player or later, and its worker. Before, it said "worker closed its pipe".
- AVS (`vis_avs.dll`, 2.81d tried) in it: put its presets in a folder `avs` beside `vis_avs.dll`, so `Plugins\avs`. Folders in there
  are fine, too. Right-click the picture for its menu with all presets, or press Space for one by chance, U and Y for the next and
  the one before. A double-click opens its full screen, and Escape ends it.
- Automated testing: AVS draws in the panel and in its full screen, goes on in the panel afterwards, and its menu and Space work.
  That needs version 0.1.6 of the player or later. Before, the panel was blank and full screen stopped after one picture.
- Not tried: other plugins of Winamp, the editor of AVS, the buttons above the picture, and plugins in windows of their own.

### AVS

- It is AVS as a component of its own, with presets, and needs neither Shpeck nor Winamp. The menu for a right-click on it has them all.
- Desktop: it works well. The panel was blank up to version 0.1.5 of the player.
- Automated testing: it draws in the panel, its menu chooses presets, and its full screen opens from there and
  ends with Escape.
- Not tried: its editor.

## Commands for tracks

### BPM Analyser

- Automated testing, in the player: it analysed two files with made-up beats of 120 and 96 a minute and said 119 and 95. *Update files*
  in its window wrote that, and *Double* and *Halve* changed it. The window for tapping opens while a track plays.
- Songs of a server, such as Navidrome, can be analysed, too, but *Update files* cannot change them. Tried with made-up sound, without
  a server.
- Needs version 0.1.0 of the player or later. Before, it was listed as unsupported.

## Music servers

### Navidrome

This is about the version for Windows. The player comes with one that needs no Wine, see [Native components](native-components.md).

- Desktop: it works very well with a real server. Its library window shows the server's music. As a network location in
  the library, the server's songs are in the album list, and looking through them does not wait for the server.
- Automated testing, without a real server: a library of 20,000 made-up songs loads, and the window follows light and dark colours.
- Checked one by one only with a test component that makes the same calls: covers, scrobbling, and playing from its window.
- From 1.53 on, its window lets tracks be dragged out. They go where the mouse is let go: into a playlist, or onto its tab. The component only
  fetches them once the drag has begun, so it asks to drag again if that was too quick.
- A click in its window took seconds with a large library, as the component goes through all rows of its tree each time and Wine was slow
  at that. With 15,000 made-up artists a click now takes 0.2 instead of more than 8 seconds.
- From 1.52 on it can look for updates every day. The player turns that off: foobar2000 would install what it downloads when it restarts, and
  the player does not. Install a new version yourself, as the first one. *Check for updates...* in its settings still says whether there is one.
- Its sections for starred and recent music are in the album list, too: see [Album list](interface.md#album-list-and-facets).

## Other components

What to expect:

- **DSPs and decoders** have a good chance. Decoders are preferred over the built-in ones for the same kind of file.
- **Settings pages** are shown inside Preferences, or in a window of their own.
- **Visualisations** are supported as panels, in windows and on the whole screen. How well one works depends on what it needs.
  Many need a Wine that can use the graphics card. The one from `nix develop` cannot outside NixOS; use that of your distribution.
- **Other panels** for the main window and other parts of the user interface do not work.
- **Tags** are only changed if you allow it, from version 0.1.3 on. When a component wants to change some, a window lists the files, the tags and the new
  values: *Allow once*, *Always allow*, *Don't allow* or *Never allow*. The last answers for a component can be changed under *Preferences > Components*,
  in its right-click menu. This covers what components ask the player to do, which is the usual way; Wine does not keep one from
  writing to files by itself.
- **Commands in the menu of tracks** are supported, with the sound of the tracks and changes to their tags, also in
  submenus that a component fills for the tracks when they open (from version 0.1.1 on). Those were tried with a test component only.

To report how a component went, [open an issue](https://github.com/iotku/luvar1000/issues) with its name and version, what you
tried, and the messages in *View > Console*. When a component misses something in the player, this names it:

    LUVAR_TRACE_SERVICES=1 build/bridge-cli --worker wine worker/build/x64/luvar-worker64.exe -- decode component.dll song.ext out.wav

How the measurements were made is in `docs/bridge-findings.md`.
