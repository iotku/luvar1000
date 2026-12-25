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

Not done yet: joining tracks into one file, separate command-line encoders, and saved presets on the command line (the player has them).
