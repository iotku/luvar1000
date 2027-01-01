# The copy of the foobar2000 SDK

`worker/sdk` has the parts of the SDK that we use. The Wine worker and the components for Linux are both built with it.

| File | What it is |
|---|---|
| `worker/sdk/luvar.patch` | Everything that we changed in its sources. Each file has a comment with `luvar:` that says why |
| `worker/sdk/originals.sha256` | Which archive it came from, and the checksum of each original file, with the line breaks of Unix |
| `tools/update-sdk.py` | Brings in another version, and keeps the two files above right |

The test `sdk.patch` fails if something in `worker/sdk` was changed and not recorded.

## Changing something in it

Only if it cannot be solved outside. Say why in a comment with `luvar:`, then run this with the archive that the copy came from:

```bash
tools/update-sdk.py --record SDK-2026-12-03.7z
```

## Another version

1. Download the archive from https://www.foobar2000.org/SDK, and only from there. Note its SHA-256: `shasum -a 256 SDK-….7z`.
2. Run `tools/update-sdk.py SDK-….7z SHA256`. It takes over what we use, applies `luvar.patch`, changes the version in `THIRD-PARTY-NOTICES.md`,
   and lists what is left to do.
3. **Changes that do not fit any more** are in `.rej` files beside the source. Make them by hand, or leave them out if the SDK has them now. Delete the `.rej` files.
4. **Projects for Visual Studio**: see below.
5. Run `tools/update-sdk.py --record SDK-….7z`, and look at the difference of `luvar.patch`: only places should have changed, apart from step 3.
6. Build both workers (`tools/build-worker.sh`) and the player, and run all tests, also those with Wine. CI builds the worker with Visual Studio.
7. Look for what is new: services that components may now ask for (`FB2K_MAKE_SERVICE_COREAPI` in the difference of `foobar2000/SDK`), and
   `FOOBAR2000_TARGET_VERSION` in `foobar2000-winver.h`.

## The projects for Visual Studio

These four are not in the patch, and the script leaves them as they are: `foobar2000_SDK.vcxproj`, `shared.vcxproj`, `pfc.vcxproj` and
`foobar2000_component_client.vcxproj`. They come from an earlier version of the SDK. CI builds the worker with them, everything else uses `worker/CMakeLists.txt`.
They differ from those in the archive in this:

- The runtime is the DLL (`MultiThreadedDLL`), as in `worker.vcxproj`.
- No optimization of the whole program and no debug information, so that CI is faster.
- Without the configuration `Release-Static`.

So for another version only the list of source files matters, and the script says which are new or gone. Take over other changes of theirs if the build asks for them.
