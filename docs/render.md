# Videos of visualisations

The player turns tracks into videos of its own visualisations, faster than they play: right-click them, then *Convert > Video of
a visualisation...*. The colours are the player's own. Several tracks are done one after the other, and playback goes on meanwhile.

`luvar-render` does the same on the command line:

```
build/luvar-render -v spectrogram song.flac song.mp4
```

- `-v`: `spectrum`, `spectrogram`, `oscilloscope`, `vu_meter` or `peak_meter`. `--option bars=80` sets what their right-click
  menus have. `--size`, `--fps`, `--light`; 1920x1080 with 60 pictures a second is the default.
- `.mp4` has the music as AAC, `.mkv` as FLAC.
- The graphics card's encoder is used if FFmpeg has it and it works: NVENC, VA-API, then Quick Sync. Otherwise the computer
  encodes with x264. It says what was used, and why others were not. `--encoder` chooses one.
- `--codec av1` makes AV1 instead of H.264: smaller files, but fewer programs and devices play them. Newer cards encode it,
  such as AMD's from the RX 7000 on, through VA-API; otherwise SVT-AV1 does.
- Each picture is drawn for its own moment of the music, so a slow computer takes longer but loses none.
- Components' visualisations, such as MilkDrop, cannot be used yet.
