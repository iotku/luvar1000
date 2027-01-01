# The Flatpak

`packaging/flatpak/` has the manifest, and `tools/build-flatpak.sh` builds it. The KDE runtime brings
Qt, FFmpeg and most libraries. Wine is Flathub's `org.winehq.Wine`, as the base app, so that it
becomes part of the player. The worker is not compiled there: it comes from `worker/build`.

Components compiled for Linux need no Wine: `luvar-host` and foo_navidrome are built with the player. Without
the two `base` lines of the manifest, and without the worker, the Flatpak can also be built on ARM, with only these components. That is
for trying things; releases are for x86-64.

## Versions

- Runtime and base app have to share the same freedesktop base: KDE 6.11 and `wow64-25.08` do.
- The `wow64` Wine runs 32-bit components without 32-bit Linux libraries, which Flatpak would
  otherwise need two more extensions for.
- KDE 6.12 as published on 2026-12-24 contained no Qt, so it could not be used. With a repaired one,
  the base is `stable-26.08`.

## What the sandbox allows

| Permission | Why |
|---|---|
| `x11`, also under Wayland | windows of components |
| `pulseaudio` | sound, and the sound cards for ALSA |
| `xdg-run/pipewire-0` | PipeWire and JACK |
| own `ReserveDevice1.*` | asking PipeWire to let go of a card |
| `org.kde.StatusNotifierWatcher` | the icon in the notification area |
| `org.freedesktop.Notifications` | messages on song change, if wanted |
| `org.freedesktop.secrets` | the password of a proxy, in KWallet or GNOME Keyring |
| `host` files | music on any disk or mounted share; copying, moving and converting |
| `network` | internet radio |
| `xdg-run/gvfs`, `org.gtk.vfs` | network shares opened in GNOME's file manager, and mounting them again |
| `xdg-run/kio-fuse`, `KIOFuse` | the same for KDE, with a version of kio-fuse after 5.1.1, see below |
| `multiarch` | the system calls that 32-bit components need |

Shares are mounted outside.

## Differences

- Settings, library, components and the Wine prefix are in `~/.var/app/io.github.iotku.luvar1000/`,
  apart from those of a version built from source.
- KDE's network shares: up to version 5.1.1, kio-fuse has them in a folder with a random name, for which Flatpak has no
  permission. A file chosen in the file dialog plays until you log out; the player says so. Mount the share permanently
  (`/etc/fstab`). Later versions always use `kio-fuse`, for which the player is prepared but not yet tried as a Flatpak:
  see [the issue](https://github.com/iotku/luvar1000/issues/6). If kio-fuse is started anew, the player has to be, too.
- JACK means PipeWire's JACK. A separate JACK server cannot be reached.

## Releases

CI builds the Flatpak for version tags only, or when the workflow is started by hand, which keeps
the file with the run. To publish one, set the version in
`CMakeLists.txt` and its date in `packaging/app.metainfo.xml.in`, then push a tag such as `v0.0.1`.
Once everything has passed, CI makes a release with the file and `packaging/release-notes.md`.
