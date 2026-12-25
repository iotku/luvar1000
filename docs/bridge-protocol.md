# Bridge protocol, version 3

Framed messages over the worker's stdin (requests) and stdout (replies, events).
stderr is free-form diagnostics. The single source of truth for constants is
`src/bridge/protocol.h`, which both the native client and the worker compile.

Version 1 is the protocol of the MIT-licensed `foobar-dsp-host`, from which the
worker is derived. Later versions are not compatible with it. Version 3 added decoding.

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
| ListInputs | string component | InputList: u32 n, n × { guid[16], string name }, u32 m, m × string file mask |
| OpenInput | string component, string file, u32 subsong, u32 flags | InputOpened, below |
| ReadInput | u32 handle, u32 minFrames | Audio: f64 0, chunks. No chunks means the end |
| SeekInput | u32 handle, f64 seconds | Ok |
| CloseInput | u32 handle | Ok |
| ListSettings | string component | SettingsList: u32 n, n × string page name. None if the component has no preferences |
| OpenSettings | string component, string window title | SettingsClosed: u32 1 if something changed, once the window closes |
| RaiseWindow | stage | Ok. Brings the window of that stage's Configure, or of OpenSettings (stage 0), to the front; Error if there is none |
| Quit | – | none; the worker exits |

`chunks` is u32 n, then n × { u32 rate, u32 channels, u32 channelMask, u32 frames,
f64 interleaved samples }. Every chunk states its own format, because a DSP may resample
or change the channel layout. f64 holds 32-bit integer sources exactly and is the native
sample type of 64-bit components; 32-bit components work in f32 internally.

A preset blob is the 16-byte GUID of the DSP followed by its opaque data.

Process flags: 1 = end of track, 2 = flush. These match the SDK's `dsp::run` flags.

InputOpened is u32 handle, u32 subsong count, u32 can seek, f64 length in seconds, f64 track
gain, album gain, track peak and album peak (NaN if absent), then two field lists: technical
info and tags. A field list is u32 n, n × { string name, string value }; a tag with several
values appears several times.

Subsongs count from 0. Input flags: 1 = no seeking, 2 = no looping, 4 = playback, 64 = DSD
as DoP. These match the SDK. Other bits reach the decoder unchanged. ReadInput returns whole decoder blocks, so it may return more
frames than asked for.

## Events (id 0)

| Type | Payload |
|---|---|
| PresetChanged | u32 stage, blob. Sent while a dialog is open and the user changes something |

## Settings of components

`LUVAR_COMPONENT_SETTINGS` names the folder where workers keep them, as a Unix path. `settings` holds
the values of all components of SDK 2: "LVC1", u32 n, n × { string type and name, blob }. The type is a
letter: i for 64-bit integers, f for f64, s for text, b for data. `NAME.cfg` is what an older component
writes itself. A worker reads both when it starts, so changes reach only workers started afterwards.
Several may write: each changes only the values it was told to. Without the folder nothing is kept.

## Ordering

Audio requests (Process, Reset) are answered in order. So are decoder requests, on a thread
of their own. Everything else runs on the
worker's main thread, also in order, except that Configure and OpenSettings reply only when
their window closes. Audio therefore keeps flowing while a dialog is open.
Clients match replies by id, not by position.
