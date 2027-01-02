// fb: playback, the library and title formatting. And what the script is told about them
#include "host.h"
#include "../playlist_view.h"
#include "core/statistics.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace lv::ui::script {

using State = Controller::State;

namespace {
class Format : public HostObject {
public:
    static constexpr char kKind[] = "FbTitleFormat";
    explicit Format(const QString& text) : format(std8(text)) {}
    const char* kind() const override { return kKind; }
    core::TitleFormat format;
};
class FileInfo : public HostObject {
public:
    static constexpr char kKind[] = "FbFileInfo";
    const char* kind() const override { return kKind; }
    std::vector<std::pair<QString, QStringList>> meta, info;
    static int find(const std::vector<std::pair<QString, QStringList>>& in, const QString& name) {
        for (size_t i = 0; i < in.size(); ++i) if (!in[i].first.compare(name, Qt::CaseInsensitive)) return int(i);
        return -1;
    }
};
class SelectionHolder : public HostObject {
public:
    static constexpr char kKind[] = "FbUiSelectionHolder";
    const char* kind() const override { return kKind; }
};

double seconds(const Controller& c) { // of the track that plays
    const auto t = c.track();
    return t ? t->length : 0;
}
} // namespace

void Host::addPlayer(Members m) {
    const auto does = [&m, c = c_](const char* name, auto what) { m.method("fb", name, [c, what](const Args&) { (c->*what)(); return Value(); }); }; // not with this, about which GCC 13's sanitizer is wrong here
    does("Play", &Controller::play);
    does("PlayOrPause", &Controller::playOrPause);
    does("Stop", &Controller::stop);
    does("Next", &Controller::next);
    does("Prev", &Controller::previous);
    does("Random", &Controller::playRandom);
    m.method("fb", "Pause", [this](const Args&) { if (c_->state() != State::Stopped) c_->playOrPause(); return Value(); });
    const auto louder = [this](double by) { return [this, by](const Args&) { c_->setVolume(c_->volume() + by); return Value(); }; };
    m.method("fb", "VolumeUp", louder(1));
    m.method("fb", "VolumeDown", louder(-1));
    m.method("fb", "VolumeMute", [this, before = std::make_shared<double>(0)](const Args&) {
        if (c_->volume() > -100) { *before = c_->volume(); c_->setVolume(-100); }
        else c_->setVolume(*before);
        return Value();
    });
    m.get("fb", "IsPlaying", [this] { return Value(c_->state() != State::Stopped); });
    m.get("fb", "IsPaused", [this] { return Value(c_->state() == State::Paused); });
    m.get("fb", "PlaybackTime", [this] { return Value(c_->state() == State::Stopped ? 0 : c_->status().position); });
    m.set("fb", "PlaybackTime", [this](const Args& a) { c_->seek(a.number(0)); return Value(); });
    m.get("fb", "PlaybackLength", [this] { return Value(seconds(*c_)); });
    m.get("fb", "Volume", [this] { return Value(c_->volume()); });
    m.set("fb", "Volume", [this](const Args& a) { c_->setVolume(a.number(0)); return Value(); });
    m.get("fb", "StopAfterCurrent", [this] { return Value(c_->stopAfter()); });
    m.set("fb", "StopAfterCurrent", [this](const Args& a) { c_->setStopAfter(a.flag(0)); return Value(); });
    m.get("fb", "PlaybackFollowCursor", [this] { return Value(c_->settings().value("playback_follows_cursor", false).toBool()); });
    m.set("fb", "PlaybackFollowCursor", [this](const Args& a) { c_->setPlaybackFollowsCursor(a.flag(0)); return Value(); });
    m.get("fb", "CursorFollowPlayback", [this] { return Value(c_->settings().value("cursor_follows_playback", true).toBool()); });
    m.set("fb", "CursorFollowPlayback", [this](const Args& a) { c_->setOption("cursor_follows_playback", a.flag(0)); return Value(); });
    m.get("fb", "ReplaygainMode", [this] { return Value(c_->settings().value("replaygain/mode", 0).toInt()); });
    m.set("fb", "ReplaygainMode", [this](const Args& a) {
        const int mode = a.whole(0);
        if (mode < 0 || mode > 2) throw Error("the modes here are 0, none, 1, track, and 2, album");
        c_->settings().setValue("replaygain/mode", mode);
        c_->changeReplayGain();
        return Value();
    });
    // Scripts look at these to find out what they can use
    m.get("fb", "Version", [] { return Value("2.0"); });
    m.get("fb", "ComponentPath", [] { return Value(Files::kRoot); });
    m.get("fb", "FoobarPath", [] { return Value(Files::kRoot); });
    m.get("fb", "ProfilePath", [] { return Value(Files::kData); });

    m.method("fb", "GetNowPlaying", [this](const Args&) { return Value(c_->state() == State::Stopped ? nullptr : tracks_->handle(c_->track())); });
    m.method("fb", "GetFocusItem", [this](const Args& a) {
        auto* v = playlistView();
        const auto& items = v->model()->items();
        const size_t at = v->currentIndex().isValid() ? v->model()->item(v->currentIndex().row()) : SIZE_MAX;
        if (at < items.size()) return Value(tracks_->handle(items[at].track));
        return Value(a.flag(0, true) && !items.empty() ? tracks_->handle(items[0].track) : nullptr);
    });
    m.method("fb", "GetSelection", [this](const Args&) { return Value(tracks_->handle(c_->viewed())); });
    m.method("fb", "GetSelections", [this](const Args& a) {
        auto all = c_->selection();
        if (all.empty() && !(a.whole(0, 0) & 1) && c_->track()) all = {c_->track()};
        return Value(tracks_->list(all));
    });
    m.method("fb", "GetSelectionType", [this](const Args&) { return Value(c_->selection().empty() ? c_->track() ? 4 : 0 : 1); });
    m.method("fb", "AcquireUiSelectionHolder", [](const Args&) { return Value(std::make_shared<SelectionHolder>()); });
    m.method<SelectionHolder>("SetSelection", [this](SelectionHolder&, const Args& a) { c_->setSelection(a.object<HandleList>(0)->tracks()); return Value(); });
    m.method<SelectionHolder>("SetPlaylistSelectionTracking", [this](SelectionHolder&, const Args&) { c_->setSelection(playlistView()->selectedTracks()); return Value(); });
    m.method<SelectionHolder>("SetPlaylistTracking", [this](SelectionHolder&, const Args&) { std::vector<core::TrackRef> t; for (auto& i : playlistView()->model()->items()) t.push_back(i.track); c_->setSelection(std::move(t)); return Value(); });

    // The library
    m.method("fb", "IsLibraryEnabled", [this](const Args&) { return Value(!c_->library().folders().empty()); });
    m.method("fb", "GetLibraryItems", [this](const Args&) {
        const auto all = c_->library().tracks();
        std::vector<core::TrackRef> t;
        t.reserve(all->size());
        for (auto& i : *all) t.push_back({all, &i});
        return Value(tracks_->list(t));
    });
    m.method("fb", "GetQueryItems", [](const Args& a) {
        const auto from = a.object<HandleList>(0);
        try {
            const core::Query query(std8(a.text(1)));
            const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            auto out = std::make_shared<HandleList>();
            for (auto& i : from->items) if (query.matches(*i->track, now)) out->items.push_back(i);
            return Value(out);
        } catch (const core::QueryError& e) { throw Error(QString::fromUtf8(e.what())); }
    });
    m.method("fb", "IsMetadbInMediaLibrary", [](const Args& a) { return Value(a.object<Handle>(0)->track->added > 0); });

    m.method("fb", "TitleFormat", [](const Args& a) { return Value(std::make_shared<Format>(a.text(0))); });
    const auto evaluate = [this](const Format& f, const core::TrackRef& t) {
        const auto playing = c_->state() == State::Stopped ? nullptr : c_->track();
        const bool same = playing && (playing == t || (playing->path == t->path && playing->subsong() == t->subsong()));
        return Value(qt(same ? f.format(*playing, c_->extra()) : f.format(*t)));
    };
    m.method<Format>("Eval", [this, evaluate](Format& f, const Args&) {
        if (c_->state() == State::Stopped || !c_->track()) { static const core::Track none; return Value(qt(f.format(none))); }
        return evaluate(f, c_->track());
    });
    m.method<Format>("EvalWithMetadb", [evaluate](Format& f, const Args& a) { return evaluate(f, a.object<Handle>(0)->track); });
    m.method<Format>("EvalWithMetadbs", [evaluate](Format& f, const Args& a) { List out; for (auto& i : a.object<HandleList>(0)->items) out.push_back(evaluate(f, i->track)); return Value(out); });

    m.method("fb", "GetOutputDevices", [this](const Args&) { // only the one that is used: looking for others takes a while
        return Value(QString::fromUtf8(QJsonDocument(QJsonArray{QJsonObject{{"active", true}, {"name", c_->settings().value("device").toString()}, {"device_id", ""}, {"output_id", ""}}}).toJson(QJsonDocument::Compact)));
    });
    m.missing("fb", {"SetOutputDevice", "GetDSPPresets", "SetDSPPreset"}, "devices and DSPs are chosen in Preferences");
    m.missing("fb", {"DoDragDrop"}, "tracks cannot be dragged out of scripted panels yet");
    m.missing("fb", {"GetClipboardContents", "CopyHandleListToClipboard"}, "scripts cannot see the clipboard");
    m.method("fb", "CheckClipboardContents", [](const Args&) { return Value(false); });
    m.missing("fb", {"RegisterMainMenuCommand", "UnregisterMainMenuCommand", "Restart"});
}

void Host::addTracks(Members m) {
    using H = Handle;
    m.get<H>("Path", [](H& h) { return Value(qt(h.track->path)); });
    m.get<H>("RawPath", [](H& h) { return Value(audio::isAddress(h.track->path) ? qt(h.track->path) : "file://" + qt(h.track->path)); });
    m.get<H>("SubSong", [](H& h) { return Value(h.track->subsong()); });
    m.get<H>("FileSize", [](H& h) { return Value(h.track->size); });
    m.get<H>("Length", [](H& h) { return Value(h.track->length); });
    m.method<H>("Compare", [](H& h, const Args& a) { return Value(a.object<H>(0).get() == &h); });
    m.method<H>("GetFileInfo", [](H& h, const Args&) {
        auto f = std::make_shared<FileInfo>();
        const auto fill = [](auto& to, const core::Fields& from) {
            for (auto& [name, value] : from.list()) {
                const int at = FileInfo::find(to, qt(name));
                if (at < 0) to.push_back({qt(name), {qt(value)}});
                else to[size_t(at)].second.append(qt(value));
            }
        };
        fill(f->meta, h.track->tags);
        fill(f->info, h.track->info);
        return Value(f);
    });
    const auto count = [this](const char* name, std::function<void(core::Statistic&, const Args&)> change) {
        Members(members_).method<H>(name, [this, change](H& h, const Args& a) {
            c_->changeStatistics({h.track}, [&](core::Statistic& s, const core::Track&) { change(s, a); });
            return Value();
        });
    };
    count("SetRating", [](auto& s, const Args& a) { s.rating = std::clamp(a.whole(0), 0, 5); });
    count("SetPlaycount", [](auto& s, const Args& a) { s.plays = std::max(0, a.whole(0)); });
    count("SetPlayCount", [](auto& s, const Args& a) { s.plays = std::max(0, a.whole(0)); });
    count("ClearStats", [](auto& s, const Args&) { s = {}; });
    const auto time = [](const Args& a) {
        const auto t = QDateTime::fromString(a.text(0).left(19), "yyyy-MM-dd HH:mm:ss");
        if (!t.isValid()) throw Error("the time has to be written as 2026-12-31 23:59:59");
        return int64_t(t.toSecsSinceEpoch());
    };
    count("SetFirstPlayed", [time](auto& s, const Args& a) { s.first = time(a); });
    count("SetLastPlayed", [time](auto& s, const Args& a) { s.last = time(a); });
    m.method<H>("RefreshStats", [this](H& h, const Args&) { emit tracks_->changed({tracks_->handle(h.track)}); return Value(); });
    m.missing(H::kKind, {"SetLoved"});

    using F = FileInfo;
    m.get<F>("MetaCount", [](F& f) { return Value(f.meta.size()); });
    m.get<F>("InfoCount", [](F& f) { return Value(f.info.size()); });
    const auto entry = [](auto& all, const Args& a) -> auto& {
        const double i = a.number(0);
        if (!(i >= 0 && i < double(all.size()))) throw Error("there is no entry with this number");
        return all[size_t(i)];
    };
    m.method<F>("MetaFind", [](F& f, const Args& a) { return Value(F::find(f.meta, a.text(0))); });
    m.method<F>("InfoFind", [](F& f, const Args& a) { return Value(F::find(f.info, a.text(0))); });
    m.method<F>("MetaName", [entry](F& f, const Args& a) { return Value(entry(f.meta, a).first); });
    m.method<F>("InfoName", [entry](F& f, const Args& a) { return Value(entry(f.info, a).first); });
    m.method<F>("MetaValueCount", [entry](F& f, const Args& a) { return Value(entry(f.meta, a).second.size()); });
    m.method<F>("MetaValue", [entry](F& f, const Args& a) { return Value(entry(f.meta, a).second.value(a.whole(1, 0))); });
    m.method<F>("InfoValue", [entry](F& f, const Args& a) { return Value(entry(f.info, a).second.value(0)); });

    // Lists
    using L = HandleList;
    const auto of = [](const Args& a, size_t i) { return a.object<L>(i); };
    const auto at = [](const L& l, const Args& a, size_t i, bool end) {
        const double n = a.number(i);
        if (!(n >= 0 && n < double(l.items.size()) + end)) throw Error(QString("there is no track with the number %1").arg(n));
        return long(n);
    };
    const auto relative = [this](const core::Track& t) {
        const std::string path = t.path.str();
        for (auto& f : c_->library().folders()) if (path.starts_with(f)) return qt(std::string_view(path).substr(f.size())).remove(QRegularExpression("^/")).replace('/', '\\');
        return QString();
    };
    m.method("__host", "handleList", [](const Args& a) {
        if (!a.has(0)) return Value(std::make_shared<L>());
        if (const auto* l = a[0].get<List>()) { std::vector<HandleRef> t; for (size_t i = 0; i < l->size(); ++i) t.push_back(Args(*l).object<H>(i)); return Value(std::make_shared<L>(t)); }
        if (a[0].object<H>()) return Value(std::make_shared<L>(std::vector{a.object<H>(0)}));
        return Value(std::make_shared<L>(a.object<L>(0)->items));
    });
    m.get<L>("Count", [](L& l) { return Value(l.items.size()); });
    // What list[i] becomes, see prelude.js
    m.method<L>("__at", [](L& l, const Args& a) { const double i = a.number(0); return i >= 0 && i < double(l.items.size()) ? Value(l.items[size_t(i)]) : Value(); });
    m.method<L>("__set", [at](L& l, const Args& a) { l.items[size_t(at(l, a, 0, false))] = a.object<H>(1); return Value(); });
    m.method<L>("Add", [](L& l, const Args& a) { l.items.push_back(a.object<H>(0)); return Value(l.items.size() - 1); });
    m.method<L>("AddRange", [of](L& l, const Args& a) { const auto more = of(a, 0)->items; l.items.insert(l.items.end(), more.begin(), more.end()); return Value(); });
    m.method<L>("Insert", [at](L& l, const Args& a) { l.items.insert(l.items.begin() + at(l, a, 0, true), a.object<H>(1)); return Value(); });
    m.method<L>("InsertRange", [at, of](L& l, const Args& a) { const auto more = of(a, 1)->items; l.items.insert(l.items.begin() + at(l, a, 0, true), more.begin(), more.end()); return Value(); });
    m.method<L>("Remove", [](L& l, const Args& a) { std::erase(l.items, a.object<H>(0)); return Value(); });
    m.method<L>("RemoveById", [at](L& l, const Args& a) { l.items.erase(l.items.begin() + at(l, a, 0, false)); return Value(); });
    m.method<L>("RemoveRange", [at](L& l, const Args& a) {
        const long from = at(l, a, 0, true), n = std::clamp<long>(a.whole(1), 0, long(l.items.size()) - from);
        l.items.erase(l.items.begin() + from, l.items.begin() + from + n);
        return Value();
    });
    m.method<L>("RemoveAll", [](L& l, const Args&) { l.items.clear(); return Value(); });
    m.method<L>("Clone", [](L& l, const Args&) { return Value(std::make_shared<L>(l.items)); });
    m.method<L>("Convert", [](L& l, const Args&) { List out; for (auto& i : l.items) out.push_back(i); return Value(out); });
    const auto search = [](L& l, const Args& a) { const auto i = std::find(l.items.begin(), l.items.end(), a.object<H>(0)); return Value(i == l.items.end() ? -1 : int(i - l.items.begin())); };
    m.method<L>("Find", search);
    m.method<L>("BSearch", search); // sorted or not
    m.method<L>("CalcTotalDuration", [](L& l, const Args&) { double s = 0; for (auto& i : l.items) s += i->track->length; return Value(s); });
    m.method<L>("CalcTotalSize", [](L& l, const Args&) { double s = 0; for (auto& i : l.items) s += double(std::max<int64_t>(0, i->track->size)); return Value(s); });
    m.method<L>("GetLibraryRelativePaths", [relative](L& l, const Args&) { List out; for (auto& i : l.items) out.push_back(relative(*i->track)); return Value(out); });
    m.method("fb", "GetLibraryRelativePath", [relative](const Args& a) { return Value(relative(*a.object<H>(0)->track)); });
    // Sort() is only for these, so any order does that stays the same
    m.method<L>("Sort", [](L& l, const Args&) { std::sort(l.items.begin(), l.items.end()); l.items.erase(std::unique(l.items.begin(), l.items.end()), l.items.end()); return Value(); });
    const auto both = [of](L& l, const Args& a, auto how) {
        const auto other = of(a, 0)->items;
        const std::set<HandleRef> mine(l.items.begin(), l.items.end()), theirs(other.begin(), other.end());
        std::vector<HandleRef> out;
        how(mine, theirs, std::back_inserter(out));
        l.items = std::move(out);
        return Value();
    };
    m.method<L>("MakeUnion", [both](L& l, const Args& a) { return both(l, a, [](auto& x, auto& y, auto to) { std::set_union(x.begin(), x.end(), y.begin(), y.end(), to); }); });
    m.method<L>("MakeIntersection", [both](L& l, const Args& a) { return both(l, a, [](auto& x, auto& y, auto to) { std::set_intersection(x.begin(), x.end(), y.begin(), y.end(), to); }); });
    m.method<L>("MakeDifference", [both](L& l, const Args& a) { return both(l, a, [](auto& x, auto& y, auto to) { std::set_difference(x.begin(), x.end(), y.begin(), y.end(), to); }); });
    const auto order = [](L& l, auto textOf, bool up) {
        std::vector<std::pair<std::string, HandleRef>> all;
        for (auto& i : l.items) all.emplace_back(textOf(*i->track), i);
        std::stable_sort(all.begin(), all.end(), [up](auto& x, auto& y) { const int c = core::compareNatural(x.first, y.first); return up ? c < 0 : c > 0; });
        for (size_t i = 0; i < all.size(); ++i) l.items[i] = std::move(all[i].second);
        return Value();
    };
    m.method<L>("OrderByFormat", [order](L& l, const Args& a) { const auto f = a.object<Format>(0); return order(l, [&](auto& t) { return f->format(t); }, a.number(1, 1) >= 0); });
    m.method<L>("OrderByPath", [order](L& l, const Args&) { return order(l, [](auto& t) { return t.path.str(); }, true); });
    m.method<L>("OrderByRelativePath", [order, relative](L& l, const Args&) { return order(l, [&](auto& t) { return std8(relative(t)); }, true); });
    m.method<L>("RefreshStats", [this](L& l, const Args&) { emit tracks_->changed(l.items); return Value(); });
    m.missing(L::kKind, {"AttachImage", "RemoveAttachedImage", "RemoveAttachedImages", "UpdateFileInfoFromJSON"}, "scripts cannot change the files of tracks");
}

// Telling the script

void Host::followPlayer() {
    const auto listed = [this] { std::vector<Listed> all; for (auto& p : c_->lists().all()) all.push_back({p.id, p.revision, p.items.size(), p.name}); return all; };
    const auto flag = [this](const char* key, bool usual) { return c_->settings().value(key, usual).toBool(); };
    lists_ = listed();
    told_ = {c_->state() != State::Stopped, c_->state() == State::Paused, c_->stopAfter(), flag("playback_follows_cursor", false), flag("cursor_follows_playback", true), c_->status().position, c_->volume(), int(c_->lists().order),
             c_->settings().value("replaygain/mode", 0).toInt(), c_->active(), c_->lists().queue().size()};
    since_.start();

    const auto stopIfOver = [this](int reason) { if (std::exchange(told_.playing, false)) send("on_playback_stop", {reason}); };
    connect(c_, &Controller::trackChanged, this, [this, stopIfOver] {
        const auto t = c_->track();
        if (!t || c_->state() == State::Stopped) return stopIfOver(0);
        stopIfOver(2);
        told_.playing = true;
        told_.paused = c_->state() == State::Paused;
        told_.position = 0;
        since_.start();
        send("on_playback_starting", {0, told_.paused});
        send("on_playback_new_track", {tracks_->handle(t)});
    });
    connect(c_, &Controller::songChanged, this, [this] { send("on_playback_dynamic_info_track"); });
    connect(c_, &Controller::stateChanged, this, [this, stopIfOver] {
        if (c_->state() == State::Stopped) return stopIfOver(0);
        const bool paused = c_->state() == State::Paused;
        if (told_.playing && std::exchange(told_.paused, paused) != paused) send("on_playback_pause", {paused});
    });
    connect(c_, &Controller::positionChanged, this, [this] {
        if (!told_.playing || c_->state() == State::Stopped) return;
        const double now = c_->status().position, before = told_.position, passed = told_.paused ? 0 : double(since_.restart()) / 1000;
        told_.position = now;
        if (now < before - 0.5 || now > before + passed + 1.5) send("on_playback_seek", {now});
        else if (std::floor(now) != std::floor(before)) send("on_playback_time", {std::floor(now)});
    });
    connect(c_, &Controller::optionsChanged, this, [this, flag] {
        const auto tell = [this](auto& known, auto now, const char* name) { if (std::exchange(known, now) != now) send(name, {now}); };
        tell(told_.volume, c_->volume(), "on_volume_change");
        tell(told_.order, int(c_->lists().order), "on_playback_order_changed");
        tell(told_.stopAfter, c_->stopAfter(), "on_playlist_stop_after_current_changed");
        tell(told_.followCursor, flag("playback_follows_cursor", false), "on_playback_follow_cursor_changed");
        tell(told_.cursorFollows, flag("cursor_follows_playback", true), "on_cursor_follow_playback_changed");
    });
    connect(c_, &Controller::listsChanged, this, [this, listed] {
        const auto before = std::exchange(lists_, listed());
        const auto same = [](const Listed& a, const Listed& b) { return a.id == b.id && a.name == b.name; };
        if (!std::equal(before.begin(), before.end(), lists_.begin(), lists_.end(), same)) send("on_playlists_changed");
        for (size_t i = 0; i < lists_.size(); ++i) { // a copy, as the script may change them again
            const Listed now = lists_[i];
            const auto was = std::find_if(before.begin(), before.end(), [&](auto& l) { return l.id == now.id; });
            if (was == before.end() || was->revision == now.revision || was->name != now.name) continue;
            if (now.count > was->count) send("on_playlist_items_added", {i});
            else if (now.count < was->count) send("on_playlist_items_removed", {i, now.count});
            else send("on_playlist_items_reordered", {i});
        }
        const size_t queue = c_->lists().queue().size(), old = std::exchange(told_.queue, queue);
        if (queue != old) send("on_playback_queue_changed", {queue > old ? 0 : 1});
    });
    connect(c_, &Controller::activeChanged, this, [this] { if (std::exchange(told_.active, c_->active()) != c_->active()) { focus_ = -1; send("on_playlist_switch"); } });
    connect(c_, &Controller::selectionChanged, this, [this] {
        send("on_playlist_items_selection_change");
        send("on_selection_changed");
        int focus = -1;
        try { auto* v = playlistView(); if (v->currentIndex().isValid()) if (const size_t i = v->model()->item(v->currentIndex().row()); i != SIZE_MAX) focus = int(i); } catch (const Error&) {} // no such view
        if (const int from = std::exchange(focus_, focus); from != focus) send("on_item_focus_change", {numberOf(c_->active()), from, focus});
    });
    const auto changed = [this](const std::vector<HandleRef>& handles, bool hook) {
        const auto list = std::make_shared<HandleList>(handles);
        send("on_metadb_changed", {list, hook});
        const auto playing = c_->state() == State::Stopped ? nullptr : tracks_->handle(c_->track());
        if (playing && std::find(handles.begin(), handles.end(), playing) != handles.end()) send("on_playback_edited", {playing});
    };
    connect(tracks_.get(), &Tracks::changed, this, [changed](const std::vector<HandleRef>& handles) { changed(handles, false); });
    connect(c_, &Controller::statisticsChanged, this, [this, changed] { // it does not say whose, so what is in sight
        std::vector<HandleRef> handles;
        for (auto& t : c_->selection()) handles.push_back(tracks_->handle(t));
        if (const auto t = c_->state() == State::Stopped ? nullptr : tracks_->handle(c_->track()); t && std::find(handles.begin(), handles.end(), t) == handles.end()) handles.push_back(t);
        if (!handles.empty()) changed(handles, true);
    });
    connect(c_, &Controller::libraryChanged, this, [this] {
        const auto count = c_->library().tracks()->size();
        const auto empty = std::make_shared<HandleList>();
        // Which ones is not known; the lists are empty, and scripts that read the library again get all of it
        send(count ? "on_library_items_added" : "on_library_items_removed", {empty});
    });
}

} // namespace lv::ui::script
