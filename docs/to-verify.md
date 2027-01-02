# To verify on real hardware

Automated tests run in a virtual machine with virtual sound devices. Nothing below is confirmed
until someone has tried it on a real system. Tick an item, or note what happened instead.

Replace `hw:CARD=X,DEV=0` with a name from `build/luvar-play -l`. Start with the volume low: `hw:`
bypasses the desktop volume.

## foo_navidrome without Wine

Build also `tools/build-worker.sh`, as the protocol has changed since 0.2.1: it is version 30 now. Then *Preferences > Components*, right-click
foo_navidrome, *Version to use > Native, without Wine*. The same place leads back to the version for Windows, whose settings stay.

- [ ] The server, user name and other settings are there without typing them again, and *Test Connection* says "Connected!"
- [ ] The library has all songs after *Rescan*, and playlists with songs from Navidrome play as before. Note the time and the memory of `luvar-host`
- [ ] An album plays without gaps, with covers and seeking
- [ ] Each song is counted once on the server, also after the server could not be reached for a while
- [ ] Ratings and stars from the context menu arrive on the server
- [ ] *Library > Navidrome* has *Save Play Queue to Navidrome*, *Restore Play Queue from Navidrome* and *Bookmark Current Position*, and they work. They can have a key
      under *Keyboard Shortcuts*. Nothing of Navidrome is in *File* any more. The version for Windows still has them there
- [ ] Above each of Navidrome's pages in *Preferences* is a notice to report problems to us first, and its link opens the browser, also in the Flatpak
- [ ] *Copy Diagnostics* on Navidrome's page: the text can be pasted into another program
- [ ] *Library > Navidrome Browser*: sections open quickly, search, double-click, and dragging songs into a playlist
- [ ] There: the line at the bottom says how many artists there are, and what an action did (*Star*, *Add to Navidrome Playlist*, a download).
      A search shows what it found opened. Closed and opened again, it is where you were. *F5* reads again, *Ctrl+F* goes to the
      search, *Shift+Enter* adds to the playlist, and *Download Original Files* has a button to pick the folder
- [ ] The lyrics panel, from *View* and in the layout: the line that is due is marked, and a click goes there
- [ ] Offline copies, if you use them: a song plays without the server
- [ ] The memory of `luvar-host` and of the player with the whole library in a playlist, after playing for a while and after *All Songs* in
      the browser. Several covers and songs at once still load (after the changes for less memory, 2027-01-01)
- [ ] *Preferences > Components*: take away the check mark of foo_navidrome. Its `luvar-host` (or Wine worker) is gone from btop, its pages and menus
      too, also after a restart. With the check mark back, all of it works as before, with the same settings
- [ ] The same with a visualisation or OpenLyrics in the layout: its place says that it is turned off, and it comes back
- [ ] A build with `-DWINDOWS_COMPONENTS=OFF`: starts, plays, and has Navidrome. Components for Windows are not listed
- [ ] After `tools/build-worker.sh`: OpenLyrics and MilkDrop show the title of what plays, also when their window is opened in the middle of it
- [x] (2027-01-01) With Preferences open, change foo_navidrome between *Native* and *For Windows* a few times and open its pages each time, also *Media Library >
      Navidrome*: they show, instead of "..." or the player ending. A window of the version that was in use closes
- [ ] In the Flatpak, with Wine and foo_navidrome's version for Windows installed beside it: changing between the two versions, and playing with
      each. Automated testing in a container: all of it without Wine, on ARM (2027-01-01)
- [ ] A day of use: `luvar-host` keeps running, and nothing appears in the console that worries you
- [ ] The other components still work with the new worker (OpenLyrics, MilkDrop, AVS)
- [x] A component whose page is described in a file (`native/recipes/`, both can be built as its README says): its page in the preferences looks right, and *Apply* and *Reset page* work (2026-12-31, with foo_input_pmd)
- [ ] The example DSP (`native/component/example`): in its dialog, *Measure* listens for three seconds of music, then changes the gain and says how loud it was. Without music it says so
- [x] There, foo_input_pmd: the button in *drum samples* opens the folder dialog of the desktop, on Wayland (2026-12-31)

## For 0.2.0

The ones that decide whether the Default User Interface counts as finished. What is further below can wait, unless something
fails. Columns UI, scripted panels, DSD and JACK are not part of this release.

Changes to files (on a copied album):

- [x] Properties: change a title and the cover, *Apply*. Another program shows both. *Library > Undo file changes...* brings the old ones back (2026-12-30)
- [x] *File Operations > Rename and Move*: all selected files are listed (those that keep their name as "Unchanged"), the names are as in the preview,
       and the files still play from their playlist (2026-12-30)
- [ ] *ReplayGain > Scan as albums*, *Update file tags*: with ReplayGain on, a loud and a quiet album are about equally loud
       (2026-12-30: seems to work, to be tested more later; does not hold up 0.2.0)
- [x] *Convert* to MP3 works (2026-12-30)
- [x] There: tags and cover are right (2026-12-30)
- [x] There: the tracks join without a gap (2026-12-30)
- [x] *Convert* with *Apply the active DSPs*: several files at once, up to 8 with a component among the DSPs, without errors from it (2026-12-30)
- [x] *Move to...* and *Copy to...* list all selected files, also before a folder is chosen (2026-12-30)
- [x] *Copy to...* with tracks from Navidrome: the files are the originals, with their tags, and play. The album has its `cover.jpg` (2026-12-30)
- [x] Copying the same files to the same place again: *Run* is off, and the window says that there are file conflicts (2026-12-30)
- [x] After copying, moving, renaming or converting: *Open folder* shows the new files in the file manager (2026-12-30)
- [x] A component that changes tags asks first, and after *Don't allow* the file is as it was (2026-12-30)

Playing:

- [ ] Pause, seek, next track, and tracks of different rates one after the other: no clicks
- [ ] A browser and Discord sound normal while music plays, and after it
- [ ] Change between PipeWire and ALSA while something plays: it goes on, and the switcher in the toolbar shows the new device
- [ ] *Attempt bit-perfect output* on: the status bar says so and the volume is grey. Off again: volume and other programs are as before
- [ ] Quit while something plays, start again: the same track goes on at the same place
- [ ] Media keys and the player widget of the desktop

The interface:

- [ ] Import a theme (`.fth`) from foobar2000: panels, columns, colours and fonts are where and as they were
- [ ] Layout editing: split, replace and remove panels, restart, export the layout, choose another, import it again
- [ ] The toolbar: *Customize buttons*, drag parts, lock, reset. The same with a toolbar above the playlist. All is kept after a restart
- [ ] Colours and fonts: change, *Apply*, restart, back to *Default*
- [ ] Playlists: drag tracks and files into the list and onto tabs, cut, copy and paste, move and hide columns, sort a grouped one by a column
- [x] Dragging from an empty place in the playlist (right of the columns, below the tracks, below a cover) draws a rectangle that selects
      the tracks it touches; with Ctrl or Shift those are added. Held above or below the list, it scrolls (2026-12-30)
- [ ] Album list and Facets with the whole library: filtering and choosing follow without a wait
- [ ] Ctrl+W and *Restore removed playlist*, a key of your own for *Selection / Properties*, and one that works in all programs
- [ ] The options of the spectrum, oscilloscope and spectrogram, and a double-click for the full screen of the right monitor
- [ ] The icon in the notification area: a click hides and shows the window, and *Play*, *Pause* and *Stop* do what they say

Library and components:

- [ ] Add, rename and delete files in a music folder: the library follows by itself. *Rescan* and *Exclude* work
- [ ] An album with a `.cue` file, once *Exclude* in Preferences > Media Library is emptied: each track once, with the right title and length, and without gaps
- [ ] The page of a component in Preferences: *OK* keeps a change, *Cancel* does not
- [ ] OpenLyrics finds lyrics for a new song by itself
- [ ] Navidrome: an album plays without gaps, with covers and seeking, and each song is counted once

The Flatpak (that of 0.3.1):

- [ ] Media keys, a key for all programs, a component, and *Open containing folder*

Menus as in the original (after 0.2.0):

- [ ] Shortcuts and toolbar buttons that you had chosen are still there, also those for *Always on Top* and *Internet Radio*
- [ ] *Playback*: *Play* is ticked while something plays, and *Pause*, too, while it is paused. As buttons in the toolbar they look pressed then
- [ ] Right-click > *File Operations > Delete file...* (on a copy): the file is in the trash of the desktop, and gone from the playlists. The same
      in the Flatpak, and with a file on the NAS, where it may say that there is no trash
- [ ] *Convert* an MP3 to a lossy format, also by *Quick convert*: it warns first, and *Cancel* does nothing. FLAC to MP3 does not ask
- [ ] *Utilities > Verify integrity* finds nothing in albums that are fine, also MP3 files from different sources

## Confirmed

- [x] 16-bit 44.1 kHz FLAC through `hw:` on a USB interface (2026-12-24)
- [x] Gapless playback in the graphical interface (2026-12-24)
- [x] DSF to WAV with a DSD component, and .miniusf with a USF component (2026-12-24)
- [x] In the interface: installing a USF decoder and playing with it, a DSP, converting, copying files,
      and a keyboard shortcut that stays after a restart (2026-12-24)

## Direct output (`-d hw:CARD=X,DEV=0`)

- [x] The Flatpak: installs from the file, starts from the menu with its icon, opens music from the
      file manager and from a network share, and runs components (the first one takes longer)
      (2026-12-24)
- [x] The Flatpak plays bit-perfectly on the real device, and PipeWire lets go of it (2026-12-30)
- [ ] The tooltip of the output in the status bar says `32-bit container (24 used)` on a 24-bit interface.
- [x] A 96 or 192 kHz file plays and is called bit-perfect. If the interface shows its rate, it follows. (2026-12-30)
- [x] A mono file plays on both sides. (2026-12-30)
- [x] Desktop sound and recording come back after the player exits. (2026-12-30)
- [ ] While a program records through ALSA directly (not the sound server) at 48 kHz, a 44.1 kHz file
      plays resampled and the status names that program.
- [x] With JACK chosen and no server running, or the interface unplugged while playing: a message appears,
      the track stays paused, and "Try again" goes on once the output is back. (2026-12-24)
- [ ] No clicks at the start, the end, pause, seek, or between tracks of different rates.
- [ ] `dropouts` stays absent for a whole album while the computer is busy.
- [ ] With a DAC that supports DoP: `--dsd` makes it show DSD, without noise at track changes.

## PipeWire (no `-d`)

- [ ] Muting the player in the system's mixer and unmuting it: the status bar no longer says "muted"
- [x] An `.spc` file on the onboard sound card, with the SNES Decoder's sample rate back at its default: no artifacts, and the
      status bar shows 44.1 or 48 kHz. The tooltip says that the device does not take the file's rate (2026-12-26)
- [ ] The status bar says `PipeWire: ` and the name of the device, and its tooltip `44.1 kHz` for a CD-quality file, and it sounds right.
- [ ] A track that begins without silence is heard from its very beginning, also after going back to the start with a seek.
      Measured with virtual devices only, not with a real sound card
- [ ] With your sound card chosen by name under Preferences > Output (through PipeWire), files of 44.1 and 96 kHz play
- [ ] Another program playing at the same time (a browser) still sounds normal, and so does its video.
- [ ] After playback, `pw-top` shows the device back at its usual rate and buffer size (QUANT).
- [ ] With the buffer size on "Automatic", other programs (Discord) stay audible while music plays, also when
      they start or stop during it, and `pw-top` shows the server's usual size and no new errors (ERR)
      with whatever caused dropouts before
- [ ] Other low-latency programs cope with that size while music plays. "As PipeWire decides" is there if not
- [ ] Lowering the player's own volume in the system mixer shows as `turned to N% in the system mixer`.
- [ ] Unplugging the interface, or changing the default output while playing: music moves over or stops
      with an error, and the player still answers to `q`.

## JACK (`-d jack`, or `pw-jack build/luvar-play -d jack` with PipeWire)

- [ ] Plays, and connects to the right outputs. Automated testing in a VM: the 0.1.3 Flatpak plays through the JACK of PipeWire
      and is connected to the default output (2026-12-27); not tried with a JACK server of its own

## ReplayGain, cue sheets, resampling

- [ ] `--replaygain album` evens out loudness between albums.
- [ ] A real `.cue` album: titles are right, and tracks join without a gap.
- [ ] A 352.8 or 384 kHz file, if the interface lacks that rate, plays resampled.

## Library

- [ ] `build/luvar-library add` on your real music folder. Note the time, and any `skipped` files that
      other players can play.
- [ ] A second `scan` right after is quick and says everything is unchanged.
- [ ] `search` finds what you expect, including names with accents or in other scripts.
- [ ] With music on a removable or network drive: a scan while it is disconnected keeps its tracks.
- [ ] With *Exclude* emptied, an album with a separate `.cue` file shows its tracks with the right titles and lengths, and each
      only once: in the album list, and when added from there or as a folder.
- [ ] `build/luvar-library watch`: copying an album in, renaming a folder and deleting a file each show
      up a few seconds later, on the drive your music is really on.

## Tags (try on copies of your files first)

- [ ] Adding covers and editing tags works as before, also on the network share
- [ ] Change a title and add a second artist with `build/luvar-library tag`, on files from your own
      collection. Other players, and foobar2000 if you have it at hand, show the new tags, the cover
      and everything else as before.

## Converter and moving files (try on copies first)

- [ ] Convert an album to what your phone or car plays. Names, tags and cover look right there, and
      tracks still join without a gap.
- [ ] `build/luvar-convert --worker ... --dsp ...` with one of your DSP components sounds as it does in
      `luvar-play`.
- [ ] `build/luvar-library move` without `--go` on part of your library: do the names look as you expect?
- [ ] The same with `--go` on a copied album, once within a drive and once to another drive.

## Interface (`build/luvar1000`)

- [x] Under Plasma, View > Visualizations no longer runs into its arrow (2026-12-24)
- [ ] The icon in the notification area: *Play* while it plays starts the track again and keeps its mark, which is a dot now. *Pause* and *Stop* too
- [x] It starts under your desktop (Wayland or X11), and text and icons look right (2026-12-24)
- [x] Preferences > Media Library: add your music folder; the album list fills (2026-12-24)
- [x] With the large library: choosing layouts in Quick setup is quick, and the album list stays filled (2026-12-24)
- [ ] Preferences > Media Library > Exclude has `*.cue` at first. Albums with a cue sheet show as their audio files,
      and clearing it brings the sheets back
- [ ] Removing a large music folder in the preferences empties the album list as soon as you press Apply
- [ ] The number next to "All Music" is that of your music files, `.cue` files not included
- [x] With the library on the NAS: the window opens at once, also right after a reboot, and stays usable
      while a scan runs. Note how long adding the folder and a later start take until the scan ends (2026-12-24; times not noted)
- [ ] A second scan of it reads nothing again: the status bar only says "looking for files"
- [ ] Closing the program during the first scan of the NAS, then starting it again: it goes on with the rest
- [ ] Preferences > Media Library: Rescan takes the selected folders, or all after clicking beside them
- [ ] With "Autoscan library for changes" off, nothing is scanned until a Rescan
- [ ] Playing through the default output, then with `hw:CARD=U192k,DEV=0` under Preferences > Output;
      the status bar says "bit-perfect" at full volume
- [ ] The volume follows the slider while dragging it, without crackling, through PipeWire and with `hw:`
- [ ] The album list's filter with the whole Navidrome library: does it follow the typing now, and is it back at once when cleared?
- [ ] Edit the tags of a few files (copies, at first), then Library > Undo file changes... and Redo. The same with a
      rename, and with files on the NAS
- [ ] Preferences > Playback > Output: PipeWire, ALSA and JACK as buttons, with the devices of each in the drop-down under
      their full names. Changing between PipeWire and ALSA while something plays goes on playing
- [ ] The output in the status bar is short: the sound server, the device's name, "exclusive" or "direct", and "bit-perfect" when it is. The rate there, such as "44.1 kHz", is that of your interface, and follows with files of other rates
- [ ] View > Playlist Manager opens the list of playlists in a window: a click shows one, a double-click renames it, dragging reorders them
- [ ] Right-click on tracks: the order is that of the original. Cut, copy and paste work between playlists (also Ctrl+X, C, V),
      and pasting files copied in the file manager adds them. Preferences > Display > Context Menu chooses what is there
- [x] Notification area > Now Playing: the arrow no longer covers the end of a long title (2026-12-27)
- [ ] There, *Stop*, *Pause* and *Play* are separate, with a mark at what goes on, and the space before the arrow is smaller but still enough
- [ ] Playback statistics: a track listened to for a minute has a count in Properties. Rating one in its menu shows in a `[%rating_stars%]` column at once,
      and an autoplaylist `%rating% GREATER 3` gets it. Both are still there after a restart
- [ ] Converter: *Compression level* shows for FLAC only, starts at 8, and comes back with a saved preset
- [ ] Converter: *Profile* shows for MP3 only, with V0 at first. V0, V2 and 320 CBR give files of about the size that they should,
      your player for them (phone, car) takes them, and a saved preset and *Quick convert (MP3 V2)* keep the choice
- [ ] Converter: with several files, each has a line with its progress and speed (`20x realtime`), and below are the speed of all and the time left
- [ ] Converter: tracks of your Navidrome server convert, alone and a whole album. Sound, tags and cover are right, and playing goes on meanwhile
- [ ] Converter: *Encoder* has `lame (official program)` for MP3 and `flac` for FLAC, also in the Flatpak. A file made with it plays,
      and tools that look for LAME's own header are content with it
- [ ] Converter: *Same folder as the original files* puts the new files beside the originals, and comes back with *Quick convert* and presets
- [ ] Converter: *Files > Join tracks that get the same name* turns an album into one file, which the library shows as its tracks,
      and which plays without a break between them
- [ ] Right-click the OpenLyrics panel > Preferences: all pages below OpenLyrics are to be seen, and stay so after Apply
- [ ] Preferences: *Reset page* on the page of a component, such as foo_navidrome, sets it back
- [ ] Preferences: Playlist View is below Default User Interface, Album List and Facets below Media Library, and Reset all and Reset page
      at the bottom of the window. A view added under Album List shows up in the album list's drop-down after Apply; middle clicks
      and double-clicks do what is chosen there
- [ ] Preferences > Shell Integration, with an installed player (`cmake --install`): turn on FLAC, and a double-click on such a file in Dolphin
      opens it here. Turned off again, the program from before has it. The file plays at once,
      in the playlist "Opened files", also if the player was not running
- [ ] Preferences > Playback > Decoding > FFmpeg: with a surround file playing, *Mix down to stereo* and Apply is heard at once. Tried
      with AC-3 that FFmpeg wrote; not with E-AC-3, DTS or TrueHD
- [ ] Preferences > Playback: Decoding is the first page, with the pages of components below it. Turning a decoder off or
      dragging it changes what plays the current file, which the status bar names
- [ ] Preferences > Playback > Output: the buffer size is below the device, and only there for PipeWire
- [ ] The waveform seekbar (View > Layout > Enable layout editing mode, then right-click a panel): it appears soon after a track
      starts, also for large files on the network share, and playback does not stutter meanwhile. The same with .miniusf files,
      which the component then decodes twice at once
- [x] The waveform seekbar with a PSF file (foo_input_psf) that was not played before: it fills in sooner than it did
      (2026-12-28: five minutes in a couple of seconds)
- [ ] The same right after such a track starts, with a click far ahead: it goes on from there, then fills in what was left out,
      and playback does not stutter
- [ ] With *Save playback state when closing* on, close the player during a Navidrome playlist and start it again: it goes on with the
      same track, once Navidrome is connected, instead of a few further on
- [ ] A Navidrome track: small jumps in it are heard at once, also back to its start, and one far ahead after a moment.
      The waveform seekbar fills in from the left while the track loads, and is there at once the next time
- [ ] Play with your sound card under ALSA, then choose the same one under PipeWire, where it says "in use directly": it goes on
      there after a moment. Also after Stop. Tried so far on a virtual sound card (`LV_CARD=hw:... ui-test card_switch`)
- [ ] Preferences > Playback > Output > Devices: an unchecked device is gone from the drop-down; a DSP preset becomes active
      on switching to its device; with a sound card under ALSA and 16 bits, the tooltip of the output says "16 used" or "16-bit"
- [ ] New panels (View > Layout > Enable layout editing mode, then right-click): console, equalizer, library search and peak
      meter. The peak meter moves with the music, and the equalizer's sliders are heard within a second
- [ ] Library > Facets, or "Facets" in Quick setup, with your whole library: choosing genres, artists and albums is quick, the
      playlist "Library selection" follows, and a double-click plays. Do the columns behave as you know them from the original?
- [ ] While a song from Navidrome plays, change something in a DSP's window: it is heard within a second. Adding, removing
      and reordering DSPs does not interrupt the music
- [ ] The oscilloscope moves smoothly on the whole screen
- [ ] The spectrogram (View > Visualizations, or as a panel) moves smoothly, also on the whole screen, and its colours suit your theme
- [ ] Seeking and pausing while playing
- [ ] File > Open... replaces the playlist and plays at once, also while something plays; Edit > Undo brings the old
      one back. Add files... and Add folder... only add
- [ ] The desktop's player widget shows title, artist, cover and position, and its buttons, seek bar and volume work;
      media keys work while another window has the focus. Also in the Flatpak
- [ ] Preferences > Display > Default User Interface > Colours and fonts: colours and fonts change after Apply, with the system's
      theme as well as light and dark, stay after a restart, and "Default" brings the desktop's back
- [ ] Preferences > Keyboard Shortcuts: give "Playback / Play or pause" a key such as Ctrl+Alt+P, tick "In all programs" and
      apply. The desktop may ask; then the key works in another program, the last column shows it, and it still works
      after a restart without another question. Also "View / Show or hide the window", and in the Flatpak
- [ ] The fish with headphones is the icon of the window, in the task bar, the menu and the notification area, and is clear enough there
- [ ] The icon in the notification area: a click hides the window and brings it back, a middle click pauses, its menu works
- [ ] *Now Playing* in that menu opens under Plasma, follows the track, and its windows also open while the main window is hidden
- [ ] Preferences > Display > Default User Interface > Background and Notifications: with "Close hides" music plays on, and
      File > Exit ends it. With "Show only when hidden" the icon comes and goes with the window. An own icon is shown
- [ ] DSP Manager > Resampler (SoX) (Native): with 96000 Hz on an interface that has it, the status shows 96 kHz; on one
      without, playback works and is not converted twice
- [ ] After `tools/build-worker.sh`: Preferences > Components shows names, versions and modules as the original does, the
      equalizer and the resampler at the end in grey, and right-click > About the text of each component
- [ ] DSP Manager: a dragged active DSP follows the mouse, and its neighbours make room once it covers half of them. Escape
      puts it back
- [ ] DSP Manager > Crossfader: tracks blend into each other, without a dropout, also from the NAS and with a long
      crossfade. The title changes when the next track begins to be heard
- [ ] DSP Manager > Skip silence, Advanced limiter and the channel conversions sound as expected
- [ ] Right-click on the toolbar (also on the menus): "Lock the toolbar" keeps the parts in place, also after a restart, and
      "Reset toolbar" puts them back
- [ ] Right-click on the toolbar: the DSP, output, playlist and ReplayGain switchers do what they say while something
      plays. They seemed to on 2026-12-27, but the DSP Manager page, if open, did not show the new preset. With the fix it does,
      and has a preset "Off". While bit-perfect output is attempted, the DSP switcher is locked, too. "Stream selector" changes the language of a file with several
- [ ] The stream selector says what plays, such as "MP3 / CBR, 128 kbps, 44100Hz, 2ch", also with a track from a component and with
      one from Navidrome. A file with several streams lists them all in that form
- [ ] The toolbar's output switcher shows the new device right after it was changed under Preferences > Output, opens on each
      click, and changes the device from there
- [ ] Switch a few times between your sound card under ALSA and under PipeWire, then restart the player: the device is still
      found, without "(not found now)" (its name in PipeWire gets another number each time)
- [ ] Right-click on the toolbar > "Customize buttons...": buttons can be added, removed and dragged into another order
- [ ] DSP Manager > Parametric equalizer (Native): "Load file..." reads a `ParametricEQ.txt` from AutoEq, and it sounds
      as that headphone's correction does elsewhere
- [x] With a component's DSP active, such as MathAudio Headphone EQ: checking and unchecking other DSPs while something plays
      gives no errors (2026-12-29)
- [ ] The window of a component's DSP stays open while other DSPs are checked, unchecked or moved
- [x] With MathAudio Headphone EQ active and something playing, a conversion with DSPs works (2026-12-29)
- [x] With MathAudio Headphone EQ active, changing a setting of another component, such as MilkDrop's "Suppress all errors and
      warnings", gives no "AppData Error!", and the DSPs go on (2026-12-29)
- [ ] Opening the window of MathAudio Headphone EQ while a conversion runs gives no error either
- [ ] Equalizer, "Drag across bands": holding the mouse button and moving sideways sets each band it passes. Off, one at a time
- [ ] View > DSP > Equalizer: moving a band is heard within half a second, without clicks. "Load preset..." reads a
      `.feq` file saved by the original (written from what is known of the format, not tried with a real one)
- [ ] View > Internet Radio: stations are found and play, with their names; "Known stations" has them after a restart,
      and is then the first page. Typing "germ" or "uk" as the country suggests the right one, by mouse and by keyboard
- [ ] View > Always on Top works under Plasma with Wayland, also after hiding the window in the notification area and after a restart
- [ ] The Flatpak under Plasma: View > Always on Top shows a command to allow it, which "Copy command" copies. After running it and
      restarting the player, the entry works
- [ ] Preferences > Playback, "Save playback state": quit while something plays, start again, and it goes on there. The same
      when logging out with the player open
- [ ] "Prevent screensaver and monitor standby": the screen stays on while playing, not while paused. In the Flatpak, too
- [ ] Playback > Playback follows cursor: a click on another track makes it the next one, once
- [ ] File Operations: a saved preset is in the menu of a track, and opens the window with its settings and the right preview
- [ ] Tagging > MP3 tag types, in the menu of a track: on a copy of a real album, other programs or devices still show all tags
      and the cover after changing the kind, and after editing a title
- [ ] Library > Navidrome opens in dark colours with a dark theme, and changes with the theme while it is open
- [ ] The same page: messages on song change, with the cover, and on pause and volume. Also in the Flatpak
- [ ] Stations and Navidrome over https:// still play, now that certificates are checked. If one is refused, the console says why, and
      Preferences > Networking can turn the check off. Also in the Flatpak
- [ ] Preferences > Networking with a proxy that wants a password, on KDE and on GNOME, also in the Flatpak. Automated testing in a VM:
      the 0.1.3 Flatpak moves the password into GNOME Keyring and has it again after a restart (2026-12-27). Not tried with KWallet
  - [ ] After Apply the password is in KWallet or GNOME Keyring, not in `luvar1000.ini`, and Saved Passwords lists it
  - [ ] After a restart a station plays through the proxy. With the store locked, the desktop asks to unlock it, the window is
        there meanwhile, and the station begins afterwards
  - [ ] Refusing that says so on the page; Remove takes the entry out of the store
- [ ] Preferences > Advanced: with more seconds under "Read ahead / Files", music from the NAS plays on through a short break of the
      network
- [ ] Starting the player from the menu while it runs brings its window to the front, also when that was hidden
- [ ] The icon in the Flatpak, too
- [ ] View > Layout > Quick setup opens with your present layout selected and changes nothing by itself
- [ ] Tracks added from Navidrome: no "CD1" after the album unless there are several discs
- [ ] View > Layout: Quick setup, then layout editing mode; right-click to replace, add and remove things
- [ ] The bar while the layout is edited is easy to notice in your colours, its text can be read, a left click on a
      panel tells what is going on, and Done and Escape end it
- [ ] Artwork shows for files with embedded pictures and for folders with cover.jpg
- [ ] While the player runs, in a terminal: `luvar1000 --play-pause`, `--next`, `--hide` and `--show`, and
      `luvar1000 --playing-command "Properties"`. Does `--show` bring the window to the front under Plasma?
- [ ] A column of your own with `$rgb(255,128,0)%title%$rgb()`, or `$transition(%title%,$rgb(0,160,0),$rgb(0,0,255))`, is in these
      colours, can be read when selected, and sorts and copies as before. Is `$rgb` drawn as you know it from the original?
- [ ] Right-click the playlist's column headers: "Group by album" and "Album cover" on your own albums.
      Are the headers right, and do covers appear quickly while scrolling?
      Tracks without a cover should leave no gap
- [ ] A double-click fills the right screen with a visualisation, also with two screens, and Escape or
      another double-click ends it. The oscilloscope and VU meter move smoothly there
- [ ] On the full screen, the cursor hides after three seconds and is back with the next move, also under Wayland
- [ ] The gaps between the spectrum's bars are all the same, also with a scaled desktop (125%, 150%)
- [ ] The spectrum moves in time with the music, through PipeWire and with `hw:`
- [ ] Preferences > Output lists your devices with their full names
- [ ] The toolbar's parts are in one row, menus included, and can be dragged around
- [x] Making the window as narrow as it goes, or tiling it: all playback buttons stay (2026-12-24)
- [ ] Dragging tracks, dropping files from your file manager, dragging from the album list
- [ ] After quitting and starting again, playlists and window size are as before
- [x] Editing tags in Properties (on a copy) (2026-12-30)

## Panels of components

- [ ] OpenLyrics searches by itself again: Preferences > Tools > OpenLyrics > Search sources lists sources; if the active ones are empty,
      *Reset page* and *Apply*. The next song without lyrics is then searched for. Needs the worker built again
- [ ] *Help > Title formatting help* and *Search query syntax* open a window each, and a link between the two opens the other one here
- [ ] OpenLyrics: Preferences > Tools > OpenLyrics > Searching > *Syntax help* opens a window on title formatting. Needs the worker built again
- [ ] foo_openlyrics: layout editing > *Replace UI element* or *Add UI element* > *OpenLyrics Panel* (at the end), and *View > OpenLyrics Panel* for a window. Needs the new worker
- [ ] There: lyrics follow the music, also for tracks of a server; editing and saving them; colours in a dark theme
- [x] There, with the new worker: a song without lyrics gets some from the web instead of "Feature not implemented" (2026-12-27)
- [ ] There, after `tools/build-worker.sh`: Japanese, Chinese and Korean lyrics, and the same in its search window, also typed with
      an input method. The first start of a worker after the update takes a moment longer
- [ ] The same in the Flatpak, which sees the fonts of the system
- [ ] There: *Preferences* in its menu opens its page, and *Open external window* shows lyrics from the next track on
- [ ] Two monitors: *Custom font* on its *Display* page opens the font window on the monitor of the player. With that open, a click on the page
      brings it to the front
- [ ] The same in the Columns interface
- [ ] With foo_dsp_effect installed, *View* no longer has an entry for each effect, and the DSP manager still opens their settings

## Typing in a long playlist

A key typed in the playlist looks for a title that begins with it. In a playlist with a whole server in it, that searched the whole
playlist again for each of its tracks: about 25 seconds for one key with 200,000 tracks, and longer with each further one, so the window
stopped responding. First seen while the offset of lyrics was being changed in foo_openlyrics.

- [x] Before the fix: typing fast in the large playlist stops the window (2026-12-27)
- [x] After it: the same finds titles at once (2026-12-27)

If the window ever stops for good again, this saves what each thread is doing (needs `gdb`, perhaps with `sudo`):

```sh
gdb -p "$(pgrep -n luvar1000)" -batch -ex 'thread apply all bt' > lockup.txt 2>&1
```

## Memory

- [x] Far less than the 1 GB it was: 323 MB with a large library (2026-12-24)
- [ ] Less again since tracks are packed: after the start, after a rescan, and after an evening of
      listening. It should not keep growing. Wine's own processes are listed separately
- [ ] After `tools/build-worker.sh`: with only foo_navidrome in use, a single luvar-worker64.exe while playing, instead of
      two large and two small ones. Another while Preferences shows a component's page. How much does it take?
- [ ] After `tools/build-worker.sh`: the worker with foo_openlyrics takes far less than before (it was up to 200 MB), and so does the one with
      foo_navidrome. Visualisations still draw: Geiss, Matrix and MilkDrop 2
- [ ] The artwork panel stays sharp when it is made larger

## Network shares

- [ ] A track added from a share that was opened in the file manager (`smb://`, not `/etc/fstab`) plays after a reboot, without
      opening the share again. Not in the Flatpak on KDE, which says so when adding. Tried with a guest share on KDE's and
      GNOME's services, not with a password, nor after a real reboot (`LV_SHARE=smb://... ui-test shares`)
- [ ] Once KDE has a kio-fuse after 5.1.1 (`pacman -Q kio-fuse` or alike): tracks added before still play, and the Flatpak plays from
      `smb://` shares, also after a reboot. Tried with KDE's code of 2026-11-29, but not as a Flatpak. Then close
      https://github.com/iotku/luvar1000/issues/6
- [ ] *Open containing folder* opens the file manager with the file marked: for a local file, and for one from `smb://`, in the
      Flatpak, too (there it opened the file itself). In the Flatpak on KDE, does it come to the front?
- [x] Files from the NAS can be added and play (2026-12-24)
- [ ] They are listed at once now, and tags follow within seconds; also for a folder with many albums
- [ ] With a decoder component installed, the file dialog shows its files without "All files"

## Internet radio

- [x] Network streams work well in general (2026-12-24)
- [ ] File > Add location... with a station you like, and with its .pls or .m3u address. The song shows
      in the playlist and the window title, and changes about when you hear it change
- [ ] Unplug the network for some seconds while it plays: it goes on by itself
- [ ] Stopping, or playing something else, works at once, also while it says "Buffering"
- [ ] The same in the Flatpak, which now has access to the network

## Components in the interface (needs Wine and `tools/build-worker.sh`)

- [ ] Settings of an older component changed in a panel and in the preferences at the same time: both are kept after a restart
- [ ] Preferences > Components: install your own `.fb2k-component` files. Is each listed with what it offers?
- [ ] After `tools/build-worker.sh`: select a decoder there and press Settings... Its pages open, a
      change is heard at once in the track that plays, and is still there after a restart
- [ ] After `tools/build-worker.sh`: a DSD component set to 48, 96 or 192 kHz plays (it used to stop there). Changing the
      rate while a track plays or is paused opens it again at the same place
- [ ] After `tools/build-worker.sh`: foo_midi:
  - [x] `.mid` files play with LibADLMIDI (2026-12-25)
  - [ ] Its five pages are below Playback > Decoding, and work
  - [ ] They play with a SoundFont set under Paths, and BASS MIDI or FluidSynth as the player
- [ ] While a file of that decoder plays, click its name at the bottom right: the same window opens.
      Click the output next to it: the output preferences open. With PipeWire, does the buffer size
      agree with `pw-top` (QUANT)?
- [ ] With a component's window hidden behind another one, or minimized, press its button again: it
      comes to the front. The same for Preferences and for the windows of DSPs
- [ ] After `tools/build-worker.sh`: the pages below Preferences > Playback > Decoding are shown in place, under
      Wayland. Tried so far in a bare Wayland session with one real decoder, not with your desktop:
  - [ ] Clicking, typing, drop-down lists, Tab and the wheel work, and nothing else appears on the screen
  - [ ] OK and Apply keep the changes, Cancel does not; they are heard at once
  - [ ] Copying and pasting in text fields
  - [ ] With a display scale other than 100 % they are readable, if less sharp than the rest
  - [ ] They have the colours of the player, with a dark theme of the desktop and with Quick setup's Light and Dark,
        and follow at once when that changes. The same for DSP windows and the settings in a window
  - [ ] "Open in a window..." shows the same page in a window, and it is back in place once that is closed
- [ ] Settings... on a second component opens that one's window beside the first
- [x] DSP Manager: add one while music plays. It is heard within a moment; `…` opens its window, and
      changes there are heard while it is open (2026-12-24)
- [x] After `tools/build-worker.sh`: the sliders of foo_dsp_effect are easier to use: a click goes where the mouse is and can
      be dragged on, the wheel moves them, and Ctrl with the wheel does so finely (2026-12-26)
- [x] Geiss and foo_vis_matrix draw and work well (2026-12-26)
- [x] Geiss and foo_vis_matrix: a double-click fills a screen (2026-12-26)
- [ ] After building the player and `tools/build-worker.sh`, with two monitors and the player on the one that is not the first:
  - [x] Geiss and foo_vis_matrix: the right-click menu opens where you clicked, not at the right edge of the player (2026-12-30)
  - [x] A double-click fills the monitor that the player is on (2026-12-26)
  - [ ] It is in front of the player, and Escape or another double-click ends it
  - [x] Geiss: right-click > Configure, and foo_vis_matrix: right-click > Tuning... (which stopped it before) open on that monitor,
        in front of the player. So do the settings of components in a window, and library windows (2026-12-30)
  - [ ] After `tools/build-worker.sh`: they stay in front of the player after a click on it, and go behind another program as
        soon as that is used. Geiss does (2026-12-30)
  - [x] The editor of AVS in Shpeck has a title bar as others, and is not marked as important in the taskbar (2026-12-30)
  - [ ] It shows its last line whole, and is in Alt+Tab
  - Known, set aside on 2026-12-30: on the desktop it still opens below the player, also without *Always on top*. In a VM with
    KWin 6.8.4 it does not. To go on: start with `LUVAR_TRACE_WINDOWS=1`, and ask KWin with `queryWindowInfo` for its layer
  - [ ] With *View > Always on Top* enabled, too: the editor of AVS opens above the player, and stays there after a click on it
        (Plasma 6 only)
  - [ ] The same after moving the player to the other monitor
  - [ ] Geiss can save a preset, and still has it after a restart
- [ ] After `tools/build-worker.sh`:
  - [ ] Geiss goes on for some minutes in a panel that is much higher than wide, and while a splitter is dragged
  - [ ] foo_vis_matrix: with the album art as background in its settings, the cover shows, and changes with the track
  - [ ] foo_vis_milk2 starts and draws; with some presets in the folder that its list names, it shows them; its settings open;
        a double-click fills the screen
- [ ] After `tools/build-worker.sh`, foo_bpm with a Navidrome track: it gives a number instead of "Invalid path". How long does it take?
      *Update files* says that the song is on a server
- [ ] After `tools/build-worker.sh`, if you have a component with a submenu of its own in the menu of tracks: it says "Loading..." for
      a moment the first time, then has its entries, and is drawn in full under Wayland, also near the bottom of the screen
- [ ] After `tools/build-worker.sh`, foo_bpm: right-click tracks > BPM Analyser. So far tried in a VM with made-up beats
  - [ ] *Automatically analyse BPMs* gives believable values for real music, and *Update files* writes them
  - [ ] *Double* and *Halve* change them, and *Library > Undo file changes...* takes it back
  - [ ] *Manually tap BPM for current track* counts clicks and writes the result while that track plays
  - [ ] Its windows open on the monitor of the player
- [x] After `tools/build-worker.sh`: MilkDrop 2 no longer stops now and then with `worker crashed: 0xC0000417`. When a preset with a very
      long path comes, the console says "a component made a mistake, such as with a very long path, and goes on", and it draws on (2026-12-27)
- [x] After `tools/build-worker.sh`: MilkDrop 2 no longer freezes for good while going through many presets, in a panel and in the window of
      *View > Visualizations*. It may stand still for some seconds at a preset that Wine cannot compile; the console then says "a shader of a
      component takes too long to compile, and is left out" (2026-12-28: three
      such shaders, a long pause, and it went on)
- [ ] MilkDrop 2 starts each time, without "Error compiling vs_4_0_level_9_1 warp shader", in the Flatpak, too. If it comes again, *View > Console*
      has lines with "a shader that a component needs" or "the compiler for shaders", which say why. They are of use also if it starts.
      Only the Flatpak had this, never the build without it, which had presets; the Flatpak had none. In a VM it starts without presets, too
- [ ] Flatpak: Wine starts about as fast as without the Flatpak. It was slow on the desktop (2027-01-01), the reason is not known. In a VM it
      took 0.9 s, and 3.5 s the first time. If it is slow again: is it so at each start, and also with a new Wine folder (move
      `~/.var/app/io.github.iotku.luvar1000/data/luvar1000/wine` away, without deleting it)?
- [ ] After `tools/build-worker.sh`: MilkDrop 2 in a panel: Scroll Lock keeps the preset, and lets it go again. Also in our full screen (F11)
      and in its own, which are not tried yet
- [ ] After `tools/build-worker.sh`: Shpeck can be installed and is no longer "Cannot be used". So far tried in a VM with a test plugin:
  - [ ] Its preferences open, and take the folder of a Winamp installation (one with `Plugins/vis_*.dll`)
  - [ ] After a restart, the plugins are in *View > Visualizations*, and in the panel under right-click > *Autostart Plugin*
  - [ ] A real plugin draws in the panel, in time with the music. The buttons above it work
- [x] AVS works well on the desktop (2026-12-28). These were not reported one by one:
  - [ ] It draws in the panel, in time with the music, and smoothly with a large panel
  - [ ] A double-click opens full screen on the monitor of the player, it keeps moving there, and Escape brings the panel back
  - [ ] Right-click opens its own menu, and presets can be chosen there. Space takes another one
  - [ ] Its editor opens, and what is changed there shows in the panel
- [ ] After `tools/build-worker.sh`: TagBox. So far tried in a VM with one file (try it on copies):
  - [ ] Its panel shows the tags of what is selected in the playlist, also after another playlist is chosen, and with several tracks
  - [ ] Typing there, also Delete, Ctrl+A and letters that are shortcuts, does nothing to the playlist
  - [ ] *Apply Changes*: the player asks, then the tags are in the file, and the playlist shows them
  - [ ] Its settings (the gear) open
  - [ ] The arrow beside a field, such as Title or Genre: the list opens there and nothing is cut off, on the monitor of the player.
        A click takes the entry; Escape or a click elsewhere closes it, and the next arrow opens at once
- [ ] After `tools/build-worker.sh`: allow a component to change the tags of the track that plays. The new title is at once in the title bar,
      the tooltip of the tray icon and the playlist, playback goes on, and open panels of components show it, too
- [ ] After `tools/build-worker.sh`: a component with a visualisation. So far tried with test components, and Geiss as a panel:
  - [ ] It is in View > Visualizations, and moves smoothly and in time with the music
  - [ ] As a panel (View > Layout > Enable layout editing mode, right-click > Replace UI element): it fills its place, also after moving a
        splitter, without flicker
  - [ ] Its right-click menu opens where you clicked, submenus work, and what you choose there is kept after a restart; two panels can differ
  - [ ] F11 fills the right screen, Escape or F11 ends it
  - [ ] Space, Ctrl+P and other shortcuts of the player after a click on the panel
  - [ ] It rests behind another tab (`top` shows its worker idle), and goes on when it is shown
- [ ] DSP Manager: the box before a DSP switches it off and on while music plays; "Enabled" in Graphic Equalizer's window does the same,
      and the box follows
- [ ] After `tools/build-worker.sh`: drop-down lists in Graphic Equalizer's window show all their
      lines, and the windows of other components still look right
- [ ] Cancel in Preferences brings the old sound back; OK keeps it after a restart
- [ ] Quitting while a component's window is open
- [ ] A `.mid` that foo_midi cannot play stays in the playlist, the reason is at the bottom left without other text
      over it, and it plays once the component is set up
- [ ] Files that only a component plays (.dsf, .miniusf) appear in the library
- [ ] Changing tags leaves the creation date of a file as it was (`stat FILE`, "Birth"), and changes the modification date. Try a file
      on the network drive, too, where that may not be possible for every edit
- [ ] After `tools/build-worker.sh`: a component that changes tags, such as foo_bpm, or OpenLyrics set to save to tags, asks first.
      Nothing is in the file before *Allow once*; after *Don't allow* the component goes on as before. While music plays and
      OpenLyrics saves by itself, there is one window that collects the files. The window appears on the player's screen and
      does not take the keyboard from another program
- [ ] After `tools/build-worker.sh`: a component with a library of its own, such as foo_navidrome. Where not
      ticked, it has only been tried with a test component:
  - [x] It is in the *Library* menu, and its window shows the server's music (2026-12-24)
  - [ ] Searching in that window
  - [x] With `navidrome://home` as a network location, the server's songs are in the album list after the
        scan, and clicking there does not wait (2026-12-25)
  - [ ] How long does that scan take, and does a song added on the server appear after a rescan?
  - [ ] After `tools/build-worker.sh`: its pages are in Preferences where its instructions say (Tools > Navidrome
        and what is below it, Media Library > Navidrome, Advanced > Tools > Navidrome), and work in place
  - [ ] Preferences > Media Library > Library viewers lists it. Activate opens its window; Add to Media
        Library selects your network location, or adds one if there is none
  - [ ] After `tools/build-worker.sh`: covers of the server's songs in the artwork panel, beside albums in the playlist,
        and in the desktop's player widget. Music plays on while many of them load
  - [ ] Playing something from Media Library > Navidrome, which shows the browser in the settings window
  - [ ] Playing or adding an album puts it into a playlist with titles and lengths, and it plays
  - [ ] After `tools/build-worker.sh`, with foo_navidrome 1.53 or newer, on Wayland: drag a track, and then an album, from its window into a
        playlist, and onto a playlist's tab. They land where the mouse was let go, and play. Let go elsewhere, nothing is added
        (2026-12-31: did not work. Perhaps as each click took seconds then; try again with the worker built after that)
  - [ ] After `tools/build-worker.sh`: a click on something in its window selects it at once, instead of after 2 to 3 seconds
  - [ ] The album list has *Starred*, *Recently Added*, *Most Played*, *Recently Played* and *Random Albums* above *All Music*. *Starred* is
        there after a scan and has what is starred on the server. The number at *All Music* is as before, and adding it adds each
        track once. With the whole server, the list is still quick
  - [ ] Preferences > Album List has a group *Additional Sections*, with all of them on, also in the Flatpak where they were off
  - [ ] *All Music* in the album list, once closed, stays closed when the library is updated from the server
  - [ ] Seeking, the next track without a gap, and the playlist after a restart
  - [ ] With scrobbling on in the component's settings: the server shows a song as now playing, and counts
        it once after about half of it, also with the library's window closed. With last.fm or ListenBrainz
        linked there, it arrives there once too
  - [ ] Songs heard while the server cannot be reached are reported later
  - [ ] The window comes back where it was, and changing the component's settings opens it anew
- [ ] Without a DSD component, and *DSD* under Preferences > Output set to send it as it is: `.dsf` files still play through PipeWire, as PCM
- [ ] With a DAC that supports DSD, over a `hw:` device, also without a DSD component: *DSD* under Preferences > Output, as raw and as DoP. The status says which it is,
      and there is no noise at the start, at track changes, when seeking or when pausing
- [ ] Pausing, stopping, seeking and next track fade shortly instead of cutting off, without a click, through PipeWire and
      with `hw:`; try longer times under Preferences > Output > Fading. An album without gaps still has none
- [ ] **Turn the amplifier down first.** "Attempt bit-perfect output (exclusive mode)" there: the volume slider is grey and its tooltip
      says why; through PipeWire the status bar says "exclusive" and "bit-perfect" with the device at 100% in the system mixer
  - [ ] The list below that option fits what plays: try a FLAC and an MP3, with the option on and off, through PipeWire and `hw:`
  - [ ] Other programs are silent meanwhile, and work again after stopping
  - [ ] With a browser playing first: both are heard, and the status bar's tooltip says why it is not bit-perfect
  - [ ] Turned off again, the volume is what it was

## Converting, moving and keys in the interface (on copies first)

- [ ] Right-click > Convert on an album; then again with "Apply the active DSPs"
- [ ] The same with "Output format: Command line" and an encoder that you have, such as one of the examples
- [ ] Right-click > File Operations > Rename and Move: the preview is what you expect, and the files
      still play from their playlists afterwards
- [ ] Copying with "Only the files" on
- [ ] *Preferences > Advanced > Tools > ReplayGain scan*, true peak: a loud album gets peaks a little higher than before, often above 1,
      and the scan of an album is still quick
- [ ] Right-click > ReplayGain > "Scan as albums (by tags)" on a copied album: the values look right, "Update
      file tags" saves them, and with ReplayGain on (Preferences > Playback) albums are about equally loud
- [ ] What feels out of place compared with the original: menus, keys, columns
- [ ] File > Load playlist... with an `.fpl` saved by the original, best by version 2: the same tracks in the same order,
      and files that have a different path here are found if they are in the library

## A theme from the Default User Interface

- [ ] Export a theme in foobar2000 (Preferences > Display > Default User Interface), and import the `.fth` file here with View > Layout > Import layout.
      Beside the original: is every panel on the same side, with about the same share of the window? Columns, colours and fonts?
- [ ] The names of the columns can be read in full right after the import, in the playlist and in the library search
- [ ] With a panel of a component in it, such as OpenLyrics: it is in its place with the settings it had in foobar2000. If the component
      is installed only after the import, its place is filled then
- [ ] Buttons that were added to the toolbar in foobar2000, such as Preferences or Stop after current, are there
- [ ] Preferences > Display > Undo the last import
- [ ] Layout editing mode, right-click the playlist > Toolbar above: a playlist switcher as wide as the playlist is above it, and works.
      Its right-click menu adds other parts, they can be dragged (on Wayland, too), and all is still there after a restart
- [ ] Taking a toolbar or playlist tabs away again, by the same entry or by a right-click on them: the playlist stays
- [ ] Hiding the last part of a toolbar above a panel: a strip stays, and a right-click on it adds parts again
- [ ] *Customize buttons* on a toolbar above a panel: the list starts empty, and what is added appears in that toolbar only, also after a restart
- [ ] The search box, from the right-click menu of either toolbar

## A layout from Columns UI

- [ ] Only tried with files from public themes: export your layout in Columns UI (its preferences can do that), and
      import the `.fcl` file with View > Layout > Import layout. Does it open, and does the list of what is taken over fit? If it is refused, or
      something is wrong in it, that file helps to correct [the notes](fcl-format.md)
- [ ] A layout with buttons, a seekbar or other toolbars among its panels: they are toolbars there, as high as they need, and can be moved and
      customized. Covers are beside the groups, and columns fill the width if they did before
- [ ] With OpenLyrics installed, a layout that has its panel shows it in that place. No component has been tried with this yet
- [ ] The imported layout beside the original: sizes, captions, columns, groups, colours, fonts and toolbars
- [ ] Preferences > Display > Undo the last import

## The Columns interface

- [ ] Preferences > Display > Interface > Columns: the window changes, Preferences opens again, and with Default everything is as before
- [ ] Clicks on captions hide and show panels without a jump of the others, also after the window was made smaller; a panel in a left/right splitter
      becomes a narrow strip with its title turned
- [ ] Artist and album headers: scrolling, dragging tracks and covers beside the innermost groups
- [ ] Right-click on a column's header > *Pin to this menu*: it is at the top of that menu, also after it was hidden and the player started again
- [ ] A column with `$set_format(font-size: 14; font-weight: bold)%title%$reset_format() %artist%`: readable, and cut off with dots when narrow
- [ ] Two Facets panels with *Own columns, linked with other such panels*, also with the whole library: a click in the first narrows the second without a wait
- [ ] An imported layout with several toolbars: their widths, also after the player started again and after one was dragged
- [ ] A right-click on a caption > *Caption at the side*: does it look and fold as in the original, also above another panel?
- [ ] Preferences > Display > Columns User Interface > Colours and fonts > *Colours of*: a background for the playlist and another for Selection properties, also with the theme *System* on Plasma
- [ ] Preferences > Display > Columns User Interface > Playlist View > Colours, with the example from `docs/titleformat.md`: the rows are striped, selected ones
      are still easy to see, also in dark colours, and scrolling a long playlist is as fast as before
- [ ] A caption's right-click menu > Hide by itself: the panel opens when the mouse rests on it and closes afterwards, but not while a menu of it is
      open or while dragging. Under Wayland, also when the mouse leaves the window there
- [ ] A column with *Only in* and a playlist's name comes and goes when switching playlists
- [ ] An imported `.fcl` with scripts for colours beside the original: are the same rows light and dark?
- [ ] Item details: a long text can be scrolled, and the text stays aligned while the panel changes its size

## The default interface (tags on copies first)

- [ ] After logging out, or Ctrl+C in the terminal, with the player open, the layout and window are as they were
- [ ] With Grouping by album or folder, a click on a column's header sorts within each album, a second one turns that round, and albums
      that were broken apart before come together again
- [ ] A dropped file that nothing plays yet stays in the playlist, with a message that says so. After its component is installed, its
      length and tags appear by themselves, and it plays
- [ ] A FLAC file that holds an album with a cue sheet in its own block, if there is one: its tracks are listed, and join without a gap
- [ ] Playlist: dragging a column's header moves it, its right-click menu aligns, hides and groups, and all is so after a restart
- [ ] Dragging tracks, and files from the file manager, onto a playlist tab, beside the tabs, and into the playlist manager;
      resting on a tab opens its playlist, under Wayland too
- [ ] Properties: Apply, automatic track numbers and filling from file names on a copied album, then undoing them
- [ ] The properties panel: a double-click edits a tag, which is written with *Apply* only, and not at all with *Discard*
- [ ] Right-click a playlist's tab > Convert to autoplaylist, and back
- [ ] A double-click on the status bar shows the playing track; its right-click menu adds the selection's length and the volume
- [ ] Preferences > Display > Default User Interface: export a theme, change the look, layout and toolbar, import it again
- [ ] View > Layout: export a layout, change the columns of the playlist and import the file: they are back, and *Undo layout change* returns to the changed ones
- [ ] View > Layout: export a layout, change the main toolbar (parts, rows, buttons) and import the file: the toolbar is back as it was
- [ ] In layout editing, lock a part of a splitter: it keeps its size when the window changes
- [ ] On copies: change and remove values in the ReplayGain tab of Properties, then undo it
- [ ] On copies: Tagging > Attach picture for an album, and the Artwork tab of Properties. The panels show the new picture at once,
      other programs show it too, and Library > Undo file changes... brings the old one back
- [ ] With music playing, moving the mouse quickly between the playlist and the panels beside it no longer slows down visualisations
- [ ] With the album cover as the last column: making the one before it narrower or wider lets the cover grow and shrink, without a gap at the
      right, with *Fit columns to the window* on and off; also when the window is resized
- [ ] Right-click the column headers > Grouping: By album and By folder bring the covers, None takes them away. After turning Album cover
      on or off by hand it stays so
- [ ] Album covers in the playlist, grouped by album: large beside long albums, but no higher than the tracks; still useful beside a single
      track, without a large empty space below it. Scrolling past albums that were not seen yet does not jump
- [ ] The artwork panel with another picture chosen, for files that have a back cover
- [ ] With music playing: the options in the right-click menus of the spectrum, oscilloscope and spectrogram look right
- [ ] Playlist manager: right-click > Columns; the figures line up at the right, also in a narrow panel and in dark colours
- [ ] There, "Edit own columns..." with a pattern such as `$if(%is_automatic%,auto,)`
- [ ] Layout editing > Scratchbox: typing works, also letters that are shortcuts, and the text is there after a restart
- [ ] Selection properties: the new parts (Location, ReplayGain, Playback Statistics), and selecting a very long playlist stays quick

## Memory

- [ ] With the whole server in a playlist and foo_navidrome listening: `grep RssAnon /proc/$(pgrep -n luvar1000)/status` while a track plays; it was 234 MB with 194,000 tracks
- [x] The same after foo_navidrome's browser has put the whole server into a playlist: 237 MB instead of 465 MB (2026-12-27)
- [ ] Beside a cover that is taller than its tracks: dragging in the empty rows moves nothing, and a track held over them shows
      the line right below the album's last track, where it then goes
- [ ] Removing everything from a large playlist: the memory goes down after a second, and undo brings the tracks back
- [ ] With Geiss installed but nothing of it open, no worker for it while music plays; one while its panel or window is open.
      *Tell it what is played in the background* (right-click in *Preferences > Components*) is off for it, and on for foo_navidrome
- [ ] There, foo_navidrome still scrobbles and shows what is playing
- [ ] With the changes for large libraries of 2027-01-02: the same figure again, after the start, with the whole server in a playlist, and after an evening
- [ ] The playlist, which is drawn by another part of Qt since then: the arrow keys, Page up and down, Home and End go from track to track over the
      headers of groups, Tab goes to the next panel, and the row under the mouse and the chosen one look right in your desktop's style
- [ ] Dragging tracks within a playlist, from the album list and to a file manager still works, and so does moving and resizing columns
- [ ] The album list: open artists and albums stay open when Navidrome updates it, also while it is in a tab that is not shown, and *All Music*
      stays closed if you closed it. The same for what is chosen in the facets
- [ ] A rescan of the Navidrome library finds all songs, and the second one right after it changes none
- [ ] Covers in the playlist are sharp enough in a wide cover column. They are kept at up to 768 pixels now, where it was 1200
- [ ] A track from Navidrome goes on over a short loss of the network. Only 2 seconds are decoded ahead once it is being copied to the disk, where it was 10

## Scripted panels

- [x] In the Flatpak, a scripted panel shows one of the samples. Automated testing in a VM: all three do in 0.1.3 (2026-12-27). Confirmed (2026-12-30)
- [ ] With QuickJS installed (Debian and Ubuntu: `libquickjs`), the player builds on your system and CMake says "with QuickJS".
      Checked in a VM, with QuickJS 2025-04-26
- [ ] The three samples work with it: cover and text, dragging in the seekbar, buttons with tooltips and the menu for the order
- [ ] A script with `for (;;);` stops after a few seconds, and one that fills an array without an end is stopped, too; the player goes on
- [ ] Under Wayland: menus of scripts open at the mouse, and tooltips follow it
- [ ] Scripts and themes by others, made for Spider Monkey Panel: which run, and what the console says about the rest
- [ ] With "Let it use the network" on, a script that fetches something gets it

## Videos of visualisations

- [x] `build/luvar-render song.flac song.mp4`: says that it used the graphics card's encoder (`h264_nvenc`, `h264_vaapi` or `h264_qsv`), how
      many times faster than playing it was, and the video looks and sounds right, with both in step (2026-12-28, `h264_vaapi`)
- [x] The same with `--codec av1`, which should say `av1_nvenc`, `av1_vaapi` or `av1_qsv` (2026-12-28, `av1_vaapi`)
- [x] *Convert > Video of a visualisation...* in the menu of a track: makes the video, the player stays usable meanwhile, and playback
      has no gaps. *Cancel* leaves no file behind (2026-12-30)
- [ ] The same with MilkDrop, Geiss and Matrix: the video moves evenly, fits the music, and has the settings they have in the player.
      How many times faster than playing is it, at 1920x1080?
- [x] While videos are made: the time that is left is about right, also with several tracks and with MilkDrop (2026-12-30)
- [x] AVS at 1080p and 60 pictures a second is made fast enough (2026-12-29)
- [x] MilkDrop at 1080p and 60 pictures a second is made fast enough: about 6.7 times realtime, with the encoder of the graphics card nearly fully used (2026-12-29)
- [ ] With MilkDrop the pictures of the video move evenly, none is torn or out of order, and with *Max. frame rate* at 60
      or more each of 60 a second is a new one. `LUVAR_TRACE_FILM=1` says where the time goes

- [ ] After `tools/build-worker.sh`: MilkDrop 2 in a panel draws on while tracks are selected and playlists are switched, with the whole
      Navidrome library in a playlist. It stood still for minutes then, whatever the preset was
- [ ] After `tools/build-worker.sh`: when MilkDrop 2 still freezes during playback, *View > Console* says after 5 seconds "a visualisation stands
      still at the preset ...", and where its threads are; "goes on" once it does. It says nothing of the kind while all is well.
      What is wanted: these lines from a real freeze, whether it went on by itself, and the preset
- [ ] MilkDrop, Geiss, Matrix and AVS in panels and full screen look right and move at least as evenly as before 2026-12-29, also while
      their size changes
- [x] With the window minimised for some seconds, their workers use little of the CPU and the graphics card (2026-12-29)
- [ ] The same in a tab that is not shown, and on another virtual desktop. The picture goes on at once when they are seen again
- [ ] With the seekbar and the spectrum in the toolbar, `btop` at 200 ms shows 10 % less often than in 0.2.0. It counts in steps of 5 %
      there. In a VM the player went from 7.4 to 5.6 %, and none of the parts explains every peak
- [ ] The preview in that window: MilkDrop, Geiss and Matrix move in it with the music, their right-click menus and keys work, and the
      video begins with the preset that was shown. With *Lock Preset*, MilkDrop keeps it to the end. The same with two tracks at once
- [ ] Shpeck with a plugin: the video shows it
- [ ] With the network switched off during a radio station: the status bar says "Connection lost, trying again", *View > Console* says why in
      words instead of "Input/output error", and the station goes on once the network is back within about a minute. The same with a track of
      a component, such as from Navidrome
- [x] Buttons of the toolbar, such as *Preferences* or *Volume up* from *Customize buttons*, show an icon that is clear at that size, and their
      name as a tip. Buttons that you had there before with their names show icons now, too (2026-12-29)
- [ ] With a very large playlist nothing stands still any more 3 seconds after a change, such as removing a track, and the change is there after a restart
- [x] Adding, removing and moving tracks in a playlist of nearly 200,000: still a little hitch, but acceptable for now (2026-12-30)
- [ ] The new options in the right-click menus of the spectrum (style, falling, detail, frequencies, lowest one, scales) and the spectrogram (range, detail,
      frequencies, lowest one) do what they say with music, and are kept after a restart. *Fastest* follows drums better, *Finest* shows bass notes apart
- [x] In layout editing, *Split left/right*, *Split top/bottom* and *Put into tabs* are in the right-click menu itself, and keep the panel (2026-12-30)
- [ ] Ctrl+W removes the playlist, and *Restore removed playlist* in the right-click menu of the tabs brings it back. Alt+A keeps the window on top
- [ ] Removing a very large playlist frees its memory after about a minute (the player's figure in btop falls), and *Restore removed playlist* still brings
      all of it back, perhaps after a moment. If the same tracks are in another playlist, little is freed
- [ ] The same after *Edit > Clear* in a very large playlist from a server, and Ctrl+Z brings all of it back
- [ ] With the same large server library in two playlists, the player takes hardly more memory after a restart than with one
- [ ] Preferences > Keyboard Shortcuts: a key given to one of the *Selection* commands, such as Properties, works in the playlist
- [ ] Right-click on several tracks > *Sort* sorts only those, *Edit > Sort* the whole playlist
