#include "library_actions.h"
#include "context_menu.h"
#include "file_dialogs.h"
#include "playlist_view.h"

#include <QMenu>
#include <QUrl>

#include <algorithm>

namespace lv::ui {

void sendToCurrent(Controller* c, const Tracks& tracks, const QString& name) {
    if (!c->lists().replace(c->active(), tracks)) return sendToNew(c, tracks, name);
    c->edited();
}
void addToCurrent(Controller* c, const Tracks& tracks, const QString& name) {
    if (!c->lists().insert(c->active(), SIZE_MAX, tracks)) return sendToNew(c, tracks, name);
    c->edited();
}
void sendToNew(Controller* c, const Tracks& tracks, const QString& name) {
    if (tracks.empty()) return;
    const uint64_t list = c->lists().create(std8(name));
    c->lists().insert(list, 0, tracks);
    c->edited();
    c->setActive(list);
}

void fillLibraryMenu(QMenu* menu, Controller* c, const Tracks& tracks, const QString& name, QWidget* window) {
    menu->addAction("Send to current playlist", c, [=] { sendToCurrent(c, tracks, name); });
    menu->addAction("Add to current playlist", c, [=] { addToCurrent(c, tracks, name); });
    menu->addAction("Send to new playlist", c, [=] { sendToNew(c, tracks, name); });
    menu->addSeparator();
    for (auto* part : {"tagging", "convert", "replaygain"}) addContextPart(menu, c, tracks, part, window);
}

QMimeData* dragged(const Tracks& tracks) {
    auto* m = new TrackMime;
    m->tracks = tracks;
    QList<QUrl> urls;
    for (auto& t : tracks) if (const QUrl u = QUrl::fromLocalFile(qt(t->path)); urls.isEmpty() || urls.back() != u) urls.append(u);
    m->setUrls(urls);
    return m;
}

} // namespace lv::ui
