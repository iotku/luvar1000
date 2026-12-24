// Files that are not on this computer: what desktops call smb://nas/music/song.flac, as a path.
#pragma once
#include <QByteArray>
#include <QUrl>

namespace lv::ui {

// Before QApplication. The desktop's own file dialog, which knows network places, if it can be used.
void useDesktopFileDialog();

// Where the share is mounted: by the system, by GNOME (gvfs), or by KDE (kio-fuse), which is asked to if
// needed. That can take a while. Empty if it is nowhere.
QString localPath(const QUrl& url);

// The first two alone. gvfs: folder of its mounts. mounts: as in /proc/self/mounts.
QString mountedPath(const QUrl& url, const QString& gvfs, const QByteArray& mounts);

} // namespace lv::ui
