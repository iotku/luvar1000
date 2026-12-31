# The converter

`luvar-convert` turns files, or the tracks of a cue sheet, into:

| Format | Kind | Default |
|---|---|---|
| `flac` | lossless, 16 or 24 bits | bits of the source, compression level 8 |
| `alac` | lossless, 16 or 24 bits | bits of the source |
| `wavpack`, `wav` | lossless, up to 32 bits; `wav` also floating point | bits of the source |
| `mp3` | lossy | variable bitrate, quality 0 |
| `opus` | lossy | 160 kbit/s |
| `vorbis` | lossy | quality 6 |
| `aac` | lossy | 256 kbit/s |

- Converting a lossy file, such as an MP3, to a lossy format again makes it sound worse, even at a higher bitrate, and that cannot be undone. The
  converter window says so, and the player asks before it starts, also from the menu. If only some of the tracks are lossy, those can be left
  out. Keep such files as they are, or convert from a lossless original. `luvar-convert` does not ask.
- Whole samples stay bit-identical. Dither is added only where precision is lost.
- FLAC's compression level, 0 (fastest) to 8 (smallest), is a setting in the converter window and part of its presets, and
  `--quality` for `luvar-convert`. The sound is the same with all of them.
- *Profile* in the converter window has MP3's usual choices: V0 (the best, about 245 kbit/s) to V6 with variable bitrate, 320
  to 96 kbit/s with a constant one, and any *Other bitrate*. It is part of the presets, and *Quick convert* names it. For
  `luvar-convert` that is `--quality 0` to `9`, or `--bitrate`. Below 32 kHz, MP3 itself allows no more than 160 kbit/s.
- *Same folder as the original files* in the converter window puts each new file right beside its original, without the folders of
  the name pattern. Presets keep that, too. An original is never replaced, not even with *Replace existing files*.
- The sample rate changes only if asked for or if the format needs it.
- Tags and pictures come along. ReplayGain values are dropped if the loudness was changed.
- WMA pictures are not copied. WavPack holds only a front and a back cover.
- A file gets its name only once it is complete. Existing files are kept unless `--overwrite` is
  given, and an original is never replaced.
- A source that ends early or is damaged is an error, not a shorter file. If a DSP component crashes,
  the file fails instead of going on without it.

As many files as the processor has threads are converted at once. With *Apply the active DSPs*, too, but no more than eight if components are among them, as each file
then has a worker with Wine of its own. The
window shows each with its progress and speed: 20x realtime means that 20 seconds of sound take one. Below is the speed of all
together, and the time left. `luvar-convert` shows the latter in a terminal. With a program as the encoder, the first half of a
file's progress is reading it, and the second is the program's work.

## Tracks from a server

Tracks that a component plays from a server, such as those of `foo_navidrome`, can be converted in the player like files.

- They have no folder here, so they go to the *Destination*, also with *Same folder as the original files*. Without a name
  pattern they are called by track number and title.
- Tags are those that the component gives. The cover is asked for from the server, too.
- What is converted is what the server sends. If the component is set to have the server transcode, that is the source.
- At most four are fetched at the same time. If the connection breaks, no file is made.
- Radio stations have no end, so there is nothing to convert.

## FFmpeg and other programs

Encoding is done by FFmpeg, so no separate encoder programs are needed. They can be used all the same:

## The official encoders

*Encoder* in the converter window, or `--official`, has the program of the format's own authors do it, with the same settings
and profiles: `lame`, `flac`, `wavpack`, `opusenc` or `oggenc`. FFmpeg stays the default.

- The sound data is bit for bit what the program makes of the same WAV file elsewhere, and the file names it as its encoder, not
  FFmpeg. Without tags and pictures, a file of `lame`, `flac` or `wavpack` is identical as a whole. The other two put a
  random number into each file.
- What decides that is also the version of the program. `flac` and the lossy ones get at most 24 bits, and less stays as it is.
- They change the sample rate themselves where the format needs it, such as `lame` with 96 kHz.
- The program has to be installed, which *Encoder* tells. The Flatpak has `lame`, `flac` and `wavpack`, but not the others.
- For other options than these, see below.

## Other programs as the encoder

*Output format > Command line* in the converter window takes any program that makes a file from a WAV file, such as
`mpcenc --silent --overwrite --standard - %d` for Musepack. *Examples* fills in the usual ones. On the command line:

```
luvar-convert --encoder 'mpcenc --silent --overwrite --standard - %d' --extension mpc --bits 16 FILE...
```

- `%d` is the name of the new file and has to be there. `%s` is the name of the WAV file to read; without it, the program
  gets that file as its standard input. `%%` is a percent sign.
- The command is not run by a shell. Quotes and `\` work as in one, but pipes and variables need `sh -c '...'`.
- *Most bits per sample*, or `--bits`, is what the program can take: more is reduced, with dither, and less stays as it is.
  *As the source* also passes floating point on, which not all can read.
- The WAV file is complete before the program starts, and lies beside the new file until it is done. It can have up to 4 GB.
- Tags and pictures are written afterwards by the player, if it knows the format. If not, a warning says so.
- If the program fails, or makes no file, the message has the last lines of what it said.
- The Flatpak can only run what is inside its sandbox. Of these programs, that has `flac`, `lame` and `wavpack`.

Tried in automated testing: `flac`, `lame`, `mpcenc`, `oggenc`, `opusenc` and `wavpack`.

## Joining tracks

*Files* in the converter window, or `--join`, makes one file from several tracks: from all of them (`all`), or from those
that get the same name (`name`). With the name pattern `%album artist%/%album%`, the latter gives a file for each album.

- The tracks follow each other without a gap, in the order given. The player still shows them one by one, as the file
  has a cue sheet in its tags. It holds title, artist, composer, genre, date, comment and ReplayGain of each track.
- The file's own tags are those that all tracks share, and its title is the album. The picture is the first one found.
- A sheet counts in 1/75 seconds. If a track does not begin on such a step, the place where the file is divided is off by up
  to 7 ms; no sound is lost. Tracks from CDs always do.
- The file has the sample rate of the first track, and enough bits for all. Tracks with different channels cannot be joined.
- If one track fails, no file is made.

The player itself converts with a preset that was saved in it: `luvar1000 --track-command "Convert / NAME" FILE...`, see
[its command line](interface.md#the-command-line).
