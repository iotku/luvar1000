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

std::span<const LibraryAction> libraryActions() {
    static constexpr LibraryAction all[] = {{"add", "Add to the current playlist"}, {"send", "Send to the current playlist"}, {"play", "Send to the current playlist and play"}, {"new", "Send to a new playlist"}};
    return all;
}
void act(Controller* c, const QString& id, const Tracks& tracks, const QString& name) {
    if (tracks.empty()) return;
    if (id == "add") addToCurrent(c, tracks, name);
    else if (id == "send") sendToCurrent(c, tracks, name);
    else if (id == "new") sendToNew(c, tracks, name);
    else if (id == "play") { sendToCurrent(c, tracks, name); c->playItem(c->active(), 0); }
}

const SelectionPlaylist& selectionPlaylist(bool facets) {
    static constexpr SelectionPlaylist all[] = {{"album_list", "Library view", false}, {"facets", "Library selection", true}};
    return all[facets];
}
QString SelectionPlaylist::name(const QSettings& s) const {
    const QString own = s.value(QString(group) + "/playlist_name").toString();
    return own.isEmpty() ? standard : own;
}
uint64_t SelectionPlaylist::send(Controller* c, const Tracks& tracks) const {
    const uint64_t list = c->listNamed(name(c->settings()));
    c->lists().replace(list, tracks);
    c->edited();
    if (c->settings().value(QString(group) + "/playlist_show", true).toBool()) c->setActive(list);
    return list;
}

std::vector<Pattern> loadPatterns(const QSettings& s, const QString& key, const std::vector<Pattern>& usual, size_t most) {
    const QStringList l = s.value(key).toStringList();
    std::vector<Pattern> out;
    for (int i = 0; i + 1 < l.size() && out.size() < most; i += 2) if (!l[i + 1].isEmpty()) out.push_back({l[i], l[i + 1]});
    return out.empty() ? usual : out;
}
void storePatterns(QSettings& s, const QString& key, const std::vector<Pattern>& patterns, const std::vector<Pattern>& usual) {
    if (patterns.empty() || patterns == usual) return s.remove(key);
    QStringList l;
    for (auto& p : patterns) l << p.title << p.format;
    s.setValue(key, l);
}

void fillLibraryMenu(QMenu* menu, Controller* c, const Tracks& tracks, const QString& name, QWidget* window) {
    menu->addAction("Send to current playlist", c, [=] { sendToCurrent(c, tracks, name); });
    menu->addAction("Add to current playlist", c, [=] { addToCurrent(c, tracks, name); });
    menu->addAction("Send to new playlist", c, [=] { sendToNew(c, tracks, name); });
    menu->addSeparator();
    for (auto* part : {"tagging", "convert", "replaygain", "statistics", "components"}) addContextPart(menu, c, tracks, part, window);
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
