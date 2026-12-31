// Files that are not on this computer: what desktops call smb://nas/music/song.flac, as a path.
#pragma once
#include <QByteArray>
#include <QUrl>

#include <functional>

namespace lv::ui {

// Before QApplication. The desktop's own file dialog, which knows network places, if it can be used.
void useDesktopFileDialog();

// Where the share is mounted: by the system, by GNOME (gvfs), or by KDE (kio-fuse), which is asked to if
// needed. That can take a while. Empty if it is nowhere.
QString localPath(const QUrl& url);

// The first two alone. gvfs: folder of its mounts. mounts: as in /proc/self/mounts.
QString mountedPath(const QUrl& url, const QString& gvfs, const QByteArray& mounts);

// The path to remember for a file or folder. KDE puts shares into a folder with another name each time, so
// that such a path is led through a link of ours, which lasts. Others stay as they are.
QString lasting(const QString& path);

// Mounts the share that a path is on, if it is one of KDE (through such a link) or GNOME and is not mounted.
// Quick for all other paths. Waits for the desktop otherwise, until cancelled says so. False if it is not there.
bool bringBack(const QString& path, const std::function<bool()>& cancelled = {});

// Why a path cannot last or be used, as in a Flatpak, which does not see the shares of KDE. Empty if it can.
QString whyNotLasting(const QString& path);

// Opens the file manager with this file marked, without waiting for it.
void showInFileManager(const QString& path);
// The same at once, in any thread; false if nobody could. sandboxed: as in a Flatpak
// Moves a file to the trash, from which the desktop can put it back. What went wrong, or empty. In any thread; the desktop may be slow
QString moveToTrash(const QString& path);
bool askFileManager(const QString& path, bool sandboxed);

} // namespace lv::ui
