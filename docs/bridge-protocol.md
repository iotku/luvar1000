# Bridge protocol, version 2

Framed messages over the worker's stdin (requests) and stdout (replies, events).
stderr is free-form diagnostics. The single source of truth for constants is
`src/bridge/protocol.h`, which both the native client and the worker compile.

Version 1 is the protocol of the MIT-licensed `foobar-dsp-host`, from which the
worker is derived. Version 2 is not compatible with it.

## Frame

| Field | Type | Notes |
|---|---|---|
| magic | u32 | `0x3252564C` ("LVR2") |
| type | u32 | message type |
| id | u32 | chosen by the client; a reply repeats it; 0 marks an event |
| size | u32 | payload bytes, at most 64 MiB |
| payload | bytes | |

All integers and floats are little-endian. Strings are a u32 byte length followed by
UTF-8. Blobs have the same shape. A receiver must check every length against
the bytes left in the payload. A bad magic or an oversized frame is fatal; a malformed
payload gets an `Error` reply and the stream carries on.

## Requests

| Type | Payload | Reply |
|---|---|---|
| Hello | u32 version | Hello: u32 version, u32 pointer bits, string ident |
| ListDsps | string path | DspList: u32 n, n × { guid[16], string name, u32 hasConfig, blob preset } |
| SetChain | u32 n, n × { string path, blob preset } | Ok |
| Process | u32 flags, chunks | Audio: f64 latency seconds, chunks |
| Reset | – | Ok (drops DSP state, keeps the chain) |
| GetPreset | u32 stage | Preset: u32 stage, blob |
| SetPreset | u32 stage, blob | Ok |
| Configure | u32 stage | Preset, once the dialog closes |
| Decode | string path, u32 subsong, f64 start, u32 maxFrames | Audio |
| Quit | – | none; the worker exits |

`chunks` is u32 n, then n × { u32 rate, u32 channels, u32 channelMask, u32 frames,
f64 interleaved samples }. Every chunk states its own format, because a DSP may resample
or change the channel layout. f64 holds 32-bit integer sources exactly and is the native
sample type of 64-bit components; 32-bit components work in f32 internally.

A preset blob is the 16-byte GUID of the DSP followed by its opaque data.

Process flags: 1 = end of track, 2 = flush. These match the SDK's `dsp::run` flags.

## Events (id 0)

| Type | Payload |
|---|---|
| PresetChanged | u32 stage, blob. Sent while a dialog is open and the user changes something |

## Ordering

Audio requests (Process, Reset) are answered in order. Everything else runs on the
worker's main thread, also in order, except that Configure replies only when its dialog
closes. Audio therefore keeps flowing while a dialog is open.
Clients match replies by id, not by position.
