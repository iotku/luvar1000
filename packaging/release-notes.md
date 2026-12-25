An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Fits in with your desktop

- **An icon in the notification area**, with playback in its menu. The player can go on playing there when you close its window. *Preferences > Display > Default User Interface > Background and Notifications* sets this up, and also turns on the desktop's messages on a change of song.
- **Global shortcuts**, also under Wayland. Tick a command in *Preferences > Keyboard Shortcuts*. Your desktop needs the GlobalShortcuts portal, as KDE Plasma has.
- **Your own colours and fonts**, light or dark, in *Colours and fonts* beside it.
- **A new icon**: a fish with headphones.

## Playlists and files

- **`.fpl` playlists can be opened.** Files listed with Windows paths, also in `.m3u` and `.pls`, are looked for in your library and near the playlist.
- **ReplayGain can be measured** and saved in the tags, for tracks or albums. Right-click on tracks.
- **MP3 tags keep their kinds when edited.** ID3v2.3, ID3v2.4, ID3v1 and APEv2 stay as they are; before, every edit wrote ID3v2.4 and ID3v1. *Tagging > MP3 tag types* changes them.
- **Copy, move and rename have saved presets**, which are also in the menu of a track.

## Also new since 0.0.5

- **A spectrogram**, in *View > Visualisations* or as a panel.
- **Certificates of `https://` servers are now checked.** This includes songs from your own Navidrome server: if its certificate is self-made, they will not play until your system trusts it or you turn the check off in *Preferences > Networking*. A proxy can be set there, too.
- *Preferences > Advanced* has rarer options, such as how much is read ahead and which files are covers.
- The library window of a component, such as that of [foo_navidrome](https://github.com/santiagorod92/foo_navidrome), opens in dark colours, too.

If you build from source, build the workers again with `tools/build-worker.sh`.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
