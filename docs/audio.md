# Audio engine

```
Source (FFmpeg or component) -> decoded sound -> ReplayGain, DSP chain -> processed sound -> Output (ALSA, PipeWire, JACK)
        decode thread                                  DSP thread                            output thread
```

- Together the two buffers hold 2 s, or 10 s from a server. While a DSP's window is open only 0.3 s of that is
  processed, so that a change is heard after those and what the device holds (0.4 s with `hw:`). Otherwise up to
  2 s are, as Wine may be held up.
- Other DSPs, or another ReplayGain, process again what is not heard yet. The source is not read or opened again,
  and the device does not stop.

- Samples are `double` everywhere. That holds 32-bit integers exactly, so a file that no DSP,
  volume or conversion touches reaches the device bit for bit. `Format::bits` records the integer
  precision; 0 means floating point, which cannot be called bit-perfect.
- `hw:` devices get the file's own rate if they support it. If not, soxr resamples (its "very high"
  quality) to the closest rate: a multiple first, then a divisor, then the next higher. The status
  says so and why. DoP is never resampled; it fails instead. Any other ALSA name (`default`,
  `pipewire`) may lead to a server that converts by itself.
- soxr is the only resampler here; FFmpeg only decodes, and none of our code calls its resampler (its Opus decoder has to, inside, for speech parts). Audio is converted once at
  most: if the *Resampler* DSP makes a rate that the device, or the encoder when converting, does not take, it is told
  so and converts straight from the file's rate to one that fits. Only a component that resamples can still lead to a
  second conversion. ALSA's converter is turned off for all devices; a sound server behind a name such as `default` may
  still have one.
- Mono plays on both sides of a stereo device, and devices with more channels than the file get
  silence on the rest. More channels than the device has is an error: nothing is mixed down.
- The most precise sample format the device offers is used, normally 32-bit, with the samples
  left-justified. Dither is added only when precision is lost, and never to DoP.
- Tracks of the same rate and layout join without a gap or reopening the device. A change of
  precision alone does not interrupt it either.
- ReplayGain (off, track or album) is applied before the DSPs, lowered where the stored peak would
  clip. A file without values stays untouched, and so bit-perfect. Opus R128 values count too.
- Cue sheets, as `.cue` files, in a file's tags or in FLAC's own CUESHEET block, become ordinary tracks with a start and an end.
  Consecutive tracks of one lossless file join exactly. Names are matched without regard to case,
  and `album.wav` finds `album.flac`. Sheets may be UTF-8 or UTF-16; others are read as Windows-1252.
  The block of FLAC holds no titles, so the others come before it. One with a single track is ignored.
- Scanning files for ReplayGain values measures loudness as ITU-R BS.1770-4 does and aims at -18 LUFS
  (ReplayGain 2.0). Tests compare it with the signals of EBU Tech 3341 and with FFmpeg's meter. An album is
  measured as if its tracks were one. Peaks are those of the samples. *Preferences > Advanced > Tools > ReplayGain scan* also
  finds those of the wave between them ("true peak"), at four times the rate, or twice from 96 kHz on. Opus files get the fields of that format (`R128_TRACK_GAIN`), which hold no peak.
- AC-3 and E-AC-3 files can say how loud and quiet parts are to be brought together. That is ignored, so they keep their full dynamics,
  unless *Preferences > Playback > Decoding > FFmpeg* has it on. *Mix down to stereo* there is for AC-3 and E-AC-3, and takes the stereo mix that
  some DTS and TrueHD files bring. Both also count for converting. Another option is a line in `ffmpegOptions()` (`src/audio/file_formats.h`), and its use.
- `.dsf` and `.dff` files are read by FFmpeg, which has the DSD as it is in the file. If it is to be kept, we pack it as DoP before FFmpeg's decoder
  would convert it. SACD images need a component. DST, the compressed kind, is always converted.
- DSD that is kept travels through the player as DoP. The ALSA output takes it apart if a `hw:` device lists a raw DSD format at the
  right rate (`DSD_U32_BE` first, then `U32_LE`, `U16_BE`, `U16_LE`, `U8`), and sends DoP otherwise, or if told to. The kernel
  lists such formats for USB DACs that it knows to take them. Whether a device understands DoP cannot be asked.
- An output that refuses DoP, such as PipeWire, or a DAC without that rate, gets the same track as PCM, and later ones of that rate too.
- DoP bypasses the DSP chain, ReplayGain and volume, since any change turns it into noise.
- When a stream ends, silence follows the last samples until they have played. `snd_pcm_drain`
  is avoided: with snd-aloop it blanks about 1 ms near the end (`aplay` shows the same).
- For a `hw:` device the player reserves the card over D-Bus (`org.freedesktop.ReserveDevice1`),
  so PipeWire or PulseAudio lets go of its outputs and inputs, and takes it back afterwards.
  This matters when both share one clock: while anything records at 48 kHz, only 48 kHz can be
  played. A program that ignores the convention is waited for. If after 2 s it still keeps the
  clock, playback is resampled and the status names it; if it has the output open, playback fails after 6 s.
- Many DACs use 24 bits of a 32-bit container. The player asks ALSA how many, and for USB devices
  reads `/proc/asound/cardN/streamN`, as ALSA does not tell there. It calls output
  bit-perfect only if the file fits. A 32-bit file is dithered to what the DAC uses.
- *Preferences > Playback > Output* lists what bit-perfect output needs, each met or not, and `Output::conditions()` is what an
  output says about itself. The first one that is not met is the reason in the status bar. With MP3 and other lossy formats
  that is always the format, as they hold no exact samples.
- PipeWire is asked to run at the file's rate (`node.force-rate`), as it otherwise stays at 48 kHz
  and converts with a lesser resampler. If something keeps it at another rate, soxr converts here.
  So it does if the device lacks the file's rate, as many do with the 32 kHz of SNES music: PipeWire would follow the file and
  convert for the device, so it is told to run at the device's rate instead.
  Samples up to 24 bits arrive unchanged as long as its mixer is at 100% and nothing else plays, but
  since neither can be promised the status never says bit-perfect. It does say when the mixer is lower.
- After it changed its rate for us, PipeWire loses the second cycle it gets, 23 ms at 44.1 kHz. So playback begins with
  at least two cycles and 60 ms of silence, and the stream then runs on through seeking and skipping, as it would lose that again.
- A sink that changes its rate is gone for a moment for WirePlumber 0.5, which removed streams meant for just that sink. They
  now wait for it (`node.linger`), and the player itself looks whether the sink still exists.
- PipeWire is asked for 1024 samples per cycle, more above 48 kHz, but the server's limit and programs that
  want less win. One case is forced (`node.force-quantum`): a server limited to 128 at 48 kHz would go down
  to 64 at 44.1 kHz, as it scales the limit and rounds down to a power of two, so it is told to stay at 128.
  Forcing more than the limit can silence other programs. *Preferences > Playback > Output* or `--buffer` still can:
  a size chosen there holds for the whole server while something plays. -1 leaves all of it to PipeWire.
- An output that does not work (no JACK server, a device in use or unplugged) pauses playback at the
  track and tells why, as no other track would fare better. Playing on tries again. A track the output
  cannot take, such as one with more channels than the device has, is skipped.
- JACK sets the rate, so other rates are resampled. Ports connect to the first physical outputs.
- PipeWire's session manager numbers a card's name when it makes its output anew, up to
  `alsa_output.X.analog-stereo.99`. Any number is taken for the same device, unless two of a kind are there.
- Neither takes DoP, so DSD is converted: choose a `hw:` device to keep it.
- Without `-d`, PipeWire is used if it runs, and ALSA's `default` otherwise.
- Decoder and DSP components run in separate workers, so one crashing leaves the other running.

## Tests

- `ctest -R audio` needs no sound device. It records what a device would get.
- `tests/loopback_test.py` plays through ALSA's loopback card and compares every bit. It needs
  `sudo modprobe snd-aloop`.

- `tests/radio_test.py`, part of `ctest`, plays from a small radio station of its own: songs, broken
  connections, silence and old servers.
- `tests/server_test.py` compares what arrives at a virtual PipeWire sink and at a JACK server
  without hardware (needs `jackd` and `jack_rec`).

## Results, 2026-12-24

On the Ubuntu VM, captured from the loopback card: FLAC at 16-bit 44.1 kHz and 24-bit 96 and
192 kHz, a two-track gapless join, a start inside a track, pause and resume, and DSD64 as DoP
through DSD Decoder 3.0.6 were all bit-exact.

## Not done yet

- On real hardware only 16-bit 44.1 kHz stereo has been tried (a 24-bit USB interface). DoP on a
  DAC and more than two channels are untested.
- Raw DSD has only been tried with the loopback card, in all five formats. Recent kernels let it take them.

## Volume

Up to 0.4 s of audio is queued ahead, so volume is applied after that queue where possible.
PipeWire and JACK outputs scale samples when the server fetches them. For a `hw:` device, all but
the next 40 ms is taken back and written again at the new level. Both glide to the new level instead
of stepping. ALSA devices that lead to a sound server allow neither, so they queue 0.2 s at most.
At 0 dB nothing is scaled. `tests/loopback_test.py` measures the delay: 43 ms in automated testing in a VM.

## Fades

`Output::fade()` moves the level of what is queued, too, by the same means as the volume, so that a pause is heard at once
and not after the queue. At a jump (seeking, skipping, stopping) the output thread keeps feeding the device the old audio
until the fade is over, and only then drops the rest. After a pause the audio goes on right after what was heard of the fade.
Stopping hands the device back once the fade was heard. Fades between tracks that follow by themselves are put into the samples.
`luvar-play --fade 100` has the first kind.
On the Ubuntu VM's loopback card no step is heard when pausing, seeking, skipping or quitting (`tests/loopback_test.py`).

## PipeWire on its own

With *Attempt bit-perfect output (exclusive mode)* or `luvar-play --exclusive`, the stream sets `node.exclusive`, which the session
manager grants if nothing else is linked to the device; otherwise the stream is opened again without it. PipeWire always
mixes 32-bit floats, which hold 24-bit samples exactly. So the output only counts as bit-perfect if all of this is true, which is watched
on the server while playing: the device is an ALSA one, runs at the file's rate and channels, takes at least the file's bits,
is at 100% in the mixer, and gets nothing from others. What a device's driver or hardware does after that is out of sight.
