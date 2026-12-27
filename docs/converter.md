# The converter

`luvar-convert` turns files, or the tracks of a cue sheet, into:

| Format | Kind | Default |
|---|---|---|
| `flac`, `alac` | lossless, 16 or 24 bits | bits of the source |
| `wavpack`, `wav` | lossless, up to 32 bits; `wav` also floating point | bits of the source |
| `mp3` | lossy | variable bitrate, quality 0 |
| `opus` | lossy | 160 kbit/s |
| `vorbis` | lossy | quality 6 |
| `aac` | lossy | 256 kbit/s |

- Whole samples stay bit-identical. Dither is added only where precision is lost.
- The sample rate changes only if asked for or if the format needs it.
- Tags and pictures come along. ReplayGain values are dropped if the loudness was changed.
- WMA pictures are not copied. WavPack holds only a front and a back cover.
- A file gets its name only once it is complete. Existing files are kept unless `--overwrite` is
  given, and an original is never replaced.
- A source that ends early or is damaged is an error, not a shorter file. If a DSP component crashes,
  the file fails instead of going on without it.

Encoding is done by FFmpeg, so no separate encoder programs are needed.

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

Not done yet: separate command-line encoders.
