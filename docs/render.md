# Videos of visualisations

The player turns tracks into videos of visualisations, mostly faster than they play: right-click them, then *Convert > Video of
a visualisation...*. Its own ones have the player's colours. Several tracks are done one after the other, and playback goes on meanwhile.

The window shows a preview, in the shape of the video, which moves with what is played. While a video is
made, you see how far it is, how fast it goes, and about how long it still takes, with all that come after it.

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

## Those of components

Visualisations of installed components, such as MilkDrop, are in the same list. The preview works as their panel does: right-click it,
or use its keys, to choose a preset or to change its settings. *Make video* goes on with that very one, so the video begins with the
preset that is shown, and several videos continue from one to the next. Whether the preset changes later on is up to the component:
MilkDrop has *Lock Preset* in its menu. What it keeps as its settings is there again the next time; at first it has those from the
player.

For `luvar-render`, which has no preview and uses the component's settings, `--component` is the name of the component's folder; without `-v` it lists what there is:

```
build/luvar-render --component foo_vis_milk2
build/luvar-render --component foo_vis_milk2 -v MilkDrop song.flac song.mp4
```

- They get a clock that goes on by one picture at a time, so they too draw each picture for its moment of the music.
- Pictures come from Wine through a file in `/dev/shm`. If there is no room for eight of them (64 MB at 1920x1080), they go through a pipe, which is slower.
- After each video, the player says in the terminal how long its pictures waited for the visualisation, and how long for the encoder.
  Started with `LUVAR_TRACE_FILM=1`, it also says after each 120 pictures what the visualisation did in that time.
- Many limit how often they draw. MilkDrop and Matrix begin with 30 pictures a second, so that at 60 each is in the video
  twice: raise it in their settings, or make a video with 30. In MilkDrop that is *Max. frame rate*.
- What they write over the picture, such as a title or a hint, is in the video as well. Their settings turn most of it off.
- Tried in the VM, without a graphics card: MilkDrop, Geiss and Matrix. Shpeck starts, but was only tried without a plugin.
