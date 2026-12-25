An early version. It works, but expect rough edges, and keep backups of files you move or convert with it.

## Your Navidrome server, as if it were a local library

This version works closely with [foo_navidrome](https://github.com/santiagorod92/foo_navidrome), the Windows component for [Navidrome](https://www.navidrome.org) servers:

- **The whole server is in your library.** Its songs are in the album list, filters, searches and autoplaylists beside your own files. The list is kept here, so looking through it does not wait for the server.
- **Its own browser works too**, from the *Library* menu, and what you play or add there goes into your playlists.
- **Covers** from the server are shown in the artwork panel, beside albums in playlists, and in your desktop's player widget.
- **Scrobbling**: the server can be told what you listen to, if you turn that on in the component's settings.
- **Its settings are where its instructions say**, inside Preferences and in the player's colours, also under Wayland.

To set it up, install the component under *Preferences > Components*, enter your server in *Preferences > Tools > Navidrome*, then select its viewer in *Preferences > Media Library > Library viewers* and press *Add to Media Library*.

None of this is made for that one component alone: others that bring a library, covers or scrobbling can use the same.

## Also new since 0.0.3

- Media keys work while other windows have the focus, and the desktop's player widget, the lock screen and `playerctl` show and control what is played (MPRIS).
- The preferences of components are shown inside Preferences instead of in windows of their own, and follow light and dark colours.
- Quick setup starts from your present layout and changes only what you pick.
- Albums with one disc no longer have "CD1" after their name.
- Clicking in a list no longer moves it sideways, and a full-screen visualisation hides the cursor only while the mouse rests.
- Fixed a rare crash when several files are converted or get tags at once.

If you build from source, build the workers again with `tools/build-worker.sh`.

## Install

With [Flatpak](https://flatpak.org/setup/) on x86-64 Linux:

```sh
curl -LO https://github.com/iotku/luvar1000/releases/latest/download/io.github.iotku.luvar1000.flatpak
flatpak install --user ./io.github.iotku.luvar1000.flatpak
```

Then start it from the menu. Wine is included. To update, do the same with a newer version; your settings stay.

This project is independent. It is not affiliated with, endorsed by, or derived from foobar2000 or its author.
