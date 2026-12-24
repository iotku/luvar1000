# Audio engine

```
Source (FFmpeg or component) -> DSP chain -> 2 s buffer -> Output (ALSA)
        decode thread                                    output thread
```

- Samples are `double` everywhere. That holds 32-bit integers exactly, so a file that no DSP,
  volume or conversion touches reaches the device bit for bit. `Format::bits` records the integer
  precision; 0 means floating point, which cannot be called bit-perfect.
- `hw:` devices get the file's own rate, never a resampled one. If the device lacks it, the track
  fails with a message. Any other ALSA name (`default`, `pipewire`) may convert.
- The most precise sample format the device offers is used, normally 32-bit, with the samples
  left-justified. Dither is added only when precision is lost, and never to DoP.
- Tracks of the same rate and layout join without a gap or reopening the device. A change of
  precision alone does not interrupt it either.
- DoP bypasses the DSP chain and volume, since any change turns it into noise.
- When a stream ends, silence follows the last samples until they have played. `snd_pcm_drain`
  is avoided: with snd-aloop it blanks about 1 ms near the end (`aplay` shows the same).
- Decoder and DSP components run in separate workers, so one crashing leaves the other running.

## Tests

- `ctest -R audio` needs no sound device. It records what a device would get.
- `tests/loopback_test.py` plays through ALSA's loopback card and compares every bit. It needs
  `sudo modprobe snd-aloop`.

## Results, 2026-12-24

On the Ubuntu VM, captured from the loopback card: FLAC at 16-bit 44.1 kHz and 24-bit 96 and
192 kHz, a two-track gapless join, a start inside a track, pause and resume, and DSD64 as DoP
through DSD Decoder 3.0.6 were all bit-exact.

## Not done yet

- No test on a real sound card or DAC, or with more than two channels.
- PipeWire is reached through its ALSA plugin, not natively. No JACK output.
- A busy `hw:` device is retried for 6 s, not requested from the sound server over D-Bus.
- No resampler, ReplayGain, cue sheets, or raw DSD output.
