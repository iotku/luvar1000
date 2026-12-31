// plman: the playlists and the queue
#include "host.h"
#include "../playlist_view.h"

#include <QItemSelectionModel>

#include <algorithm>
#include <numeric>
#include <optional>
#include <unordered_set>

namespace lv::ui::script {

static void check(bool worked) { if (!worked) throw Error("this playlist fills itself, so its contents cannot be changed"); }
static size_t place(const Args& a, size_t i, size_t most) { const double n = a.number(i); return n >= 0 && n < double(most) ? size_t(n) : most; } // most: at the end

// All in one go, as each step takes longer the more ranges are selected already
static void choose(TrackView* v, std::vector<size_t> items, bool on) {
    std::vector<int> rows;
    for (const size_t i : items) if (i < v->model()->items().size()) rows.push_back(v->model()->row(i));
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    QItemSelection all;
    for (size_t from = 0, to; from < rows.size(); from = to) {
        for (to = from + 1; to < rows.size() && rows[to] == rows[to - 1] + 1;) ++to;
        all.append(QItemSelectionRange(v->model()->index(rows[from], 0), v->model()->index(rows[to - 1], 0)));
    }
    v->selectionModel()->select(all, (on ? QItemSelectionModel::Select : QItemSelectionModel::Deselect) | QItemSelectionModel::Rows);
}
static size_t entry(double n) { return n >= 0 && n < 1e9 ? size_t(n) : SIZE_MAX; }

void Host::addPlaylists(Members m) {
    const auto lists = [this]() -> core::Playlists& { return c_->lists(); };
    m.get("plman", "PlaylistCount", [lists] { return Value(lists().all().size()); });
    m.get("plman", "ActivePlaylist", [this] { return Value(numberOf(c_->active())); });
    m.set("plman", "ActivePlaylist", [this](const Args& a) { c_->setActive(listAt(a).id); return Value(); });
    m.get("plman", "PlayingPlaylist", [this, lists] { return Value(c_->state() == Controller::State::Stopped ? -1 : numberOf(lists().playingItem().list)); });
    m.get("plman", "PlaybackOrder", [lists] { return Value(int(lists().order)); });
    m.set("plman", "PlaybackOrder", [this](const Args& a) { c_->setOrder(a.whole(0)); return Value(); });
    m.method("plman", "GetPlaylistName", [this](const Args& a) { return Value(qt(listAt(a).name)); });
    m.method("plman", "PlaylistItemCount", [this](const Args& a) { return Value(listAt(a).items.size()); });
    m.method("plman", "GetPlaylistItems", [this](const Args& a) { std::vector<core::TrackRef> t; for (auto& i : listAt(a).items) t.push_back(i.track); return Value(tracks_->list(t)); });
    m.method("plman", "IsAutoPlaylist", [this](const Args& a) { return Value(listAt(a).automatic()); });
    m.method("plman", "IsPlaylistLocked", [this](const Args& a) { return Value(listAt(a).automatic()); });
    m.method("plman", "GetPlaylistLockedActions", [this](const Args& a) { return Value(listAt(a).automatic() ? List{"AddItems", "RemoveItems", "ReorderItems", "ReplaceItems"} : List{}); });
    m.method("plman", "GetPlaylistLockName", [this](const Args& a) { return listAt(a).automatic() ? Value("autoplaylist") : Value(nullptr); });
    m.method("plman", "FindPlaylist", [lists](const Args& a) {
        const QString name = a.text(0);
        const auto& all = lists().all();
        for (size_t i = 0; i < all.size(); ++i) if (!qt(all[i].name).compare(name, Qt::CaseInsensitive)) return Value(i);
        return Value(-1);
    });
    const auto create = [this, lists](const QString& name, size_t at) {
        const uint64_t id = lists().create(std8(name.isEmpty() ? QString("New playlist") : name), at);
        c_->edited();
        return id;
    };
    m.method("plman", "CreatePlaylist", [this, create, lists](const Args& a) { return Value(numberOf(create(a.text(1, ""), place(a, 0, lists().all().size())))); });
    m.method("plman", "FindOrCreatePlaylist", [this, create, lists](const Args& a) {
        const QString name = a.text(0);
        for (auto& p : lists().all()) if (!qt(p.name).compare(name, Qt::CaseInsensitive) && !(a.flag(1) && p.automatic())) return Value(numberOf(p.id));
        return Value(numberOf(create(name, SIZE_MAX)));
    });
    m.method("plman", "CreateAutoPlaylist", [this, create, lists](const Args& a) {
        const QString sort = a.text(3, "");
        const std::string query = std8(a.text(2) + (sort.isEmpty() ? "" : " SORT BY " + sort));
        try { core::Query{query}; } catch (const core::QueryError& e) { throw Error(QString::fromUtf8(e.what())); }
        const uint64_t id = create(a.text(1), place(a, 0, lists().all().size()));
        lists().setQuery(id, query, a.whole(4, 0) & 1);
        c_->refreshLists();
        return Value(numberOf(id));
    });
    m.method("plman", "DuplicatePlaylist", [this, create, lists](const Args& a) {
        const auto& from = listAt(a);
        std::vector<core::TrackRef> t;
        for (auto& i : from.items) t.push_back(i.track);
        const QString name = a.text(1, "");
        const uint64_t id = create(name.isEmpty() ? qt(from.name) : name, size_t(a.number(0)) + 1); // from is not valid after this
        lists().insert(id, 0, t);
        c_->edited();
        return Value(numberOf(id));
    });
    const auto remove = [this, lists](const Args& a) {
        const auto& all = lists().all();
        const double n = a.number(0);
        if (!(n >= 0 && n < double(all.size()))) return Value(false);
        const uint64_t id = all[size_t(n)].id, next = all.size() < 2 ? 0 : all[size_t(n) + 1 < all.size() ? size_t(n) + 1 : size_t(n) - 1].id;
        if (id == c_->active() && next) c_->setActive(next); // there always is an active one
        lists().remove(id);
        c_->edited();
        return Value(true);
    };
    m.method("plman", "RemovePlaylist", remove);
    m.method("plman", "RemovePlaylistSwitch", remove);
    m.method("plman", "RenamePlaylist", [this, lists](const Args& a) { const uint64_t id = listAt(a).id; if (a.text(1).trimmed().isEmpty()) return Value(false); lists().rename(id, std8(a.text(1))); c_->edited(); return Value(true); });
    m.method("plman", "MovePlaylist", [this, lists](const Args& a) {
        const uint64_t id = listAt(a).id;
        if (!(a.number(1) >= 0 && a.number(1) < double(lists().all().size()))) return Value(false);
        lists().move(id, size_t(a.number(1)));
        c_->edited();
        return Value(true);
    });
    m.method("plman", "SortPlaylistsByName", [this, lists](const Args& a) {
        std::vector<std::pair<std::string, uint64_t>> all;
        for (auto& p : lists().all()) all.emplace_back(p.name, p.id);
        const bool up = a.number(0, 1) >= 0;
        std::stable_sort(all.begin(), all.end(), [up](auto& x, auto& y) { const int c = core::compareNatural(x.first, y.first); return up ? c < 0 : c > 0; });
        for (size_t i = 0; i < all.size(); ++i) lists().move(all[i].second, i);
        c_->edited();
        return Value();
    });

    // Contents
    const auto done = [this](bool worked) { check(worked); c_->edited(); return Value(); };
    m.method("plman", "ClearPlaylist", [this, lists, done](const Args& a) { return done(lists().replace(listAt(a).id, {})); });
    m.method("fb", "ClearPlaylist", [this, lists, done](const Args&) { return done(lists().replace(c_->active(), {})); });
    const auto insert = [this, lists, done](const Args& a, bool once) {
        const auto& p = listAt(a);
        const uint64_t id = p.id;
        const size_t at = place(a, 1, p.items.size());
        std::vector<core::TrackRef> t;
        std::set<Handle*> seen;
        for (auto& h : a.object<HandleList>(2)->items) if (!once || seen.insert(h.get()).second) t.push_back(h->track);
        done(lists().insert(id, at, t));
        if (a.flag(3) && id == c_->active() && !t.empty()) {
            auto* v = playlistView();
            v->selectionModel()->clearSelection();
            std::vector<size_t> all(t.size());
            std::iota(all.begin(), all.end(), at);
            choose(v, std::move(all), true);
        }
        return Value();
    };
    m.method("plman", "InsertPlaylistItems", [insert](const Args& a) { return insert(a, false); });
    m.method("plman", "InsertPlaylistItemsFilter", [insert](const Args& a) { return insert(a, true); });
    m.method("plman", "AddLocations", [this](const Args& a) {
        const uint64_t id = listAt(a).id;
        QStringList paths;
        std::optional<std::unordered_set<std::string>> all;
        const auto known = [&](const std::string& path) {
            if (!all) { all.emplace(); for (auto& t : *c_->library().tracks()) all->insert(t.path); }
            return all->count(path) > 0;
        };
        for (auto& p : a.list(1)) {
            const QString path = toText(p);
            const std::string plain = std8(path.startsWith("file://") ? path.mid(7) : path);
            if (audio::isAddress(core::Path(plain))) {
                if (!setup_.rights.network && !known(plain)) throw Error("this panel may not use the network, so it cannot add " + path.left(200));
                paths.append(qt(plain));
            } else if (known(plain)) paths.append(qt(plain));
            else paths.append(files_.find(path)); // no looking around in other folders
        }
        c_->addFiles(paths, id, SIZE_MAX);
        return Value();
    });
    m.method("plman", "Undo", [this, lists](const Args& a) { if (lists().undo(listAt(a).id)) c_->edited(); return Value(); });
    m.method("plman", "Redo", [this, lists](const Args& a) { if (lists().redo(listAt(a).id)) c_->edited(); return Value(); });
    m.method("plman", "UndoBackup", [this](const Args& a) { listAt(a); return Value(); }); // all changes can be undone anyway
    m.missing("plman", {"IsUndoAvailable", "IsRedoAvailable", "SetPlaylistLockedActions", "ShowAutoPlaylistUI"});
    m.method("plman", "SortByFormat", [this, lists](const Args& a) {
        const uint64_t id = listAt(a).id;
        const auto which = a.flag(2) && id == c_->active() ? playlistView()->selection() : std::vector<size_t>{};
        if (a.flag(2) && which.empty()) return Value(false);
        const bool worked = a.text(1).isEmpty() ? lists().shuffle(id, which) : lists().sort(id, core::TitleFormat(std8(a.text(1))), false, which);
        if (worked) c_->edited();
        return Value(worked);
    });
    m.method("plman", "SortByFormatV2", [this, lists](const Args& a) {
        const bool worked = lists().sort(listAt(a).id, core::TitleFormat(std8(a.text(1))), a.number(2, 1) < 0);
        if (worked) c_->edited();
        return Value(worked);
    });

    // What is selected is only known of the playlist that is shown
    const auto shown = [this](const Args& a) { // null for another one
        return listAt(a).id == c_->active() ? playlistView() : nullptr;
    };
    const auto wanted = [shown](const Args& a) {
        auto* v = shown(a);
        if (!v) throw Error("only the active playlist has a selection here. Set plman.ActivePlaylist first");
        return v;
    };
    m.method("plman", "ClearPlaylistSelection", [shown](const Args& a) { if (auto* v = shown(a)) v->selectionModel()->clearSelection(); return Value(); });
    m.method("plman", "SetPlaylistSelection", [wanted](const Args& a) { auto* v = wanted(a); std::vector<size_t> all; for (auto& i : a.list(1)) if (const auto* n = i.get<double>()) all.push_back(entry(*n)); choose(v, std::move(all), a.flag(2)); return Value(); });
    m.method("plman", "SetPlaylistSelectionSingle", [wanted](const Args& a) { choose(wanted(a), {entry(a.number(1))}, a.flag(2)); return Value(); });
    m.method("plman", "IsPlaylistItemSelected", [shown](const Args& a) { auto* v = shown(a); const auto s = v ? v->selection() : std::vector<size_t>{}; return Value(std::find(s.begin(), s.end(), size_t(std::max(0.0, a.number(1)))) != s.end()); });
    m.method("plman", "GetPlaylistSelectedItems", [this, shown](const Args& a) { auto* v = shown(a); return Value(tracks_->list(v ? v->selectedTracks() : std::vector<core::TrackRef>{})); });
    m.method("plman", "RemovePlaylistSelection", [wanted, lists, done](const Args& a) {
        auto* v = wanted(a);
        auto which = v->selection();
        if (a.flag(1)) {
            const std::set<size_t> keep(which.begin(), which.end());
            which.clear();
            for (size_t i = 0; i < v->model()->items().size(); ++i) if (!keep.count(i)) which.push_back(i);
        }
        return which.empty() ? Value() : done(lists().erase(v->model()->list(), which));
    });
    m.method("plman", "MovePlaylistSelection", [this, wanted, lists](const Args& a) {
        auto* v = wanted(a);
        const auto which = v->selection();
        const long by = a.whole(1), count = long(v->model()->items().size());
        if (which.empty() || !by || long(which.front()) + by < 0 || long(which.back()) + by >= count) return Value(false);
        // Each takes the place that is so far away, and the others fill what is left
        const uint64_t id = v->model()->list();
        for (size_t n = 0; n < which.size(); ++n) {
            const size_t from = by > 0 ? which[which.size() - 1 - n] : which[n], to = size_t(long(from) + by);
            if (!lists().moveItems(id, {from}, by > 0 ? to + 1 : to)) return Value(false);
        }
        c_->edited();
        return Value(true);
    });
    m.method("plman", "GetPlaylistFocusItemIndex", [shown](const Args& a) {
        auto* v = shown(a);
        const size_t i = v && v->currentIndex().isValid() ? v->model()->item(v->currentIndex().row()) : SIZE_MAX;
        return Value(i == SIZE_MAX ? -1.0 : double(i));
    });
    const auto focus = [](TrackView* v, double item) {
        if (item >= 0 && item < double(v->model()->items().size())) v->selectionModel()->setCurrentIndex(v->model()->index(v->model()->row(size_t(item)), 0), QItemSelectionModel::NoUpdate);
    };
    m.method("plman", "SetPlaylistFocusItem", [wanted, focus](const Args& a) { focus(wanted(a), a.number(1)); return Value(); });
    m.method("plman", "SetPlaylistFocusItemByHandle", [this, wanted, focus](const Args& a) {
        auto* v = wanted(a);
        const auto h = a.object<Handle>(1);
        const auto& items = v->model()->items();
        for (size_t i = 0; i < items.size(); ++i) if (tracks_->handle(items[i].track) == h) { focus(v, double(i)); break; }
        return Value();
    });
    m.method("plman", "EnsurePlaylistItemVisible", [shown](const Args& a) {
        if (auto* v = shown(a); v && a.number(1) >= 0 && a.number(1) < double(v->model()->items().size())) v->scrollTo(v->model()->index(v->model()->row(size_t(a.number(1))), 0));
        return Value();
    });
    m.method("plman", "SetActivePlaylistContext", [](const Args&) { return Value(); }); // the menus always act on the active one
    m.method("plman", "ExecutePlaylistDefaultAction", [this](const Args& a) {
        const auto& p = listAt(a);
        if (!(a.number(1) >= 0 && a.number(1) < double(p.items.size()))) return Value(false);
        c_->playItem(p.id, size_t(a.number(1)));
        return Value(true);
    });

    // The queue
    m.method("plman", "AddItemToPlaybackQueue", [this, lists](const Args& a) { lists().enqueue(a.object<Handle>(0)->track); c_->edited(); return Value(); });
    m.method("plman", "AddPlaylistItemToPlaybackQueue", [this, lists](const Args& a) {
        const auto& p = listAt(a);
        if (!lists().enqueue(p.id, place(a, 1, p.items.size()))) throw Error("there is no such track");
        c_->edited();
        return Value();
    });
    m.method("plman", "FlushPlaybackQueue", [this, lists](const Args&) { lists().clearQueue(); c_->edited(); return Value(); });
    const auto itemOf = [lists](const core::Playlists::Queued& q) {
        if (const auto* p = lists().find(q.list)) for (size_t i = 0; i < p->items.size(); ++i) if (p->items[i].id == q.item) return double(i);
        return -1.0;
    };
    m.method("plman", "GetPlaybackQueueContents", [this, lists, itemOf](const Args&) {
        List out;
        for (auto& q : lists().queue()) out.push_back(Map{{"Handle", tracks_->handle(q.track)}, {"PlaylistIndex", numberOf(q.list)}, {"PlaylistItemIndex", itemOf(q)}});
        return Value(out);
    });
    m.method("plman", "GetPlaybackQueueHandles", [this, lists](const Args&) { std::vector<core::TrackRef> t; for (auto& q : lists().queue()) t.push_back(q.track); return Value(tracks_->list(t)); });
    m.method("plman", "FindPlaybackQueueItemIndex", [this, lists, itemOf](const Args& a) {
        const auto h = a.object<Handle>(0);
        const auto& all = lists().queue();
        for (size_t i = 0; i < all.size(); ++i) if (tracks_->handle(all[i].track) == h && numberOf(all[i].list) == a.number(1) && itemOf(all[i]) == a.number(2)) return Value(i);
        return Value(-1);
    });
    m.method("plman", "RemoveItemFromPlaybackQueue", [this, lists](const Args& a) { if (a.number(0) >= 0) lists().unqueue(size_t(a.number(0))); c_->edited(); return Value(); });
    m.method("plman", "RemoveItemsFromPlaybackQueue", [this, lists](const Args& a) {
        std::set<size_t, std::greater<>> which; // from the end, so that the numbers stay right
        for (auto& i : a.list(0)) if (const auto* n = i.get<double>(); n && *n >= 0) which.insert(size_t(*n));
        for (const size_t i : which) lists().unqueue(i);
        c_->edited();
        return Value();
    });
    m.method("plman", "GetPlayingItemLocation", [this, lists](const Args&) {
        const auto p = lists().playing();
        const bool valid = c_->state() != Controller::State::Stopped && p.index != SIZE_MAX;
        return Value(Map{{"IsValid", valid}, {"PlaylistIndex", valid ? numberOf(p.list) : -1}, {"PlaylistItemIndex", valid ? double(p.index) : -1}});
    });
    // There is one step back, without a list of what was removed
    m.method("__host", "restorePlaylist", [this, lists](const Args&) { const bool any = lists().restore(); if (any) c_->edited(); return Value(any); });
}

} // namespace lv::ui::script
