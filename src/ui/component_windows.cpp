// Windows that components open: their preferences, and libraries that they show. Each has a worker of
// its own, which gets a copy of what the playlists and the player do, and sends commands for them.
#include "component_visual.h"
#include "core/fields.h"
#include "core/text.h"
#include "covers.h"
#include "described_page.h"
#include "described_view.h"
#include "web.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QApplication>
#include <QEvent>
#include <QPalette>
#include <QScreen>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>

namespace lv::ui {

using Clock = std::chrono::steady_clock;

void Controller::openComponentSettings(const QString& name, uint32_t page) {
    const auto offer = std::find_if(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.name == std8(name); });
    if (offer == offers_.end() || offer->settings.empty()) return report(name + " has no settings");
    if (offer->describedPage(0)) { // only there
        const auto& all = offer->settings; // the main one is above the others, which come in any order
        QStringList place;
        for (auto& p : page < all.size() ? all[page] : *std::min_element(all.begin(), all.end(), [](auto& a, auto& b) { return a.size() < b.size(); })) place.append(qt(p));
        return emit preferencesWanted(place.join('\n'));
    }
    openWindow(offer->component, "", page);
}
void Controller::openViewer(const QString& component, const QString& viewer) {
    for (auto& o : offers_) if (o.component.name == std8(component))
        for (auto& d : o.described) if (d.kind == bridge::Described::Tree && d.name == std8(viewer)) return emit describedWanted(component, qt(d.id));
    for (auto& o : offers_)
        if (o.component.name == std8(component) && std::find(o.viewers.begin(), o.viewers.end(), std8(viewer)) != o.viewers.end()) return openWindow(o.component, std8(viewer));
    report(component + " has no library " + viewer);
}

void Controller::openWindow(const components::Component& component, const std::string& viewer, uint32_t page) {
    const WindowKey key{component.path, viewer, ""};
    if (const auto open = windows_.find(key); open != windows_.end()) { // it may be hidden behind others
        if (const auto host = open->second.host.lock()) componentPool_.start([host, page] { try { host->raise(page); } catch (const std::exception&) {} }); // gone just now
        return; // otherwise it is about to appear
    }
    const bool listens = !viewer.empty() && std::any_of(offers_.begin(), offers_.end(), [&](auto& o) { return toldInBackground(o) && o.component.path == component.path; });
    // Each worker shows one library
    const bool busy = std::any_of(windows_.begin(), windows_.end(), [&](auto& w) { return w.first.path == component.path && !w.first.viewer.empty(); });
    if (!listens || busy) return openWindow(component, key, nullptr, page == bridge::kEnd ? 0 : page);
    Listener& l = listeners_[component.path];
    if (l.host && l.host->alive()) return openWindow(component, key, l.host);
    l.host.reset();
    if (std::find(l.waiting.begin(), l.waiting.end(), viewer) == l.waiting.end()) l.waiting.push_back(viewer);
    listen(component);
}

Controller::HostRef Controller::makeHost(const components::Component& component, bridge::PageCallbacks pages) {
    const uint64_t id = nextFollower_++;
    QMetaObject::invokeMethod(this, [this, name = qt(component.name), kind = component.kind] { log(QString("Starting a worker for %1 (%2)").arg(name, components::nameOf(kind))); });
    const auto given = std::make_shared<components::Given>();
    std::shared_ptr<DescribedLink> link;
    if (component.kind == components::Kind::Native) {
        link = {new DescribedLink, [](DescribedLink* l) { l->deleteLater(); }};
        link->moveToThread(thread());
    }
    auto host = std::make_shared<components::Host>(component, [this, id, given, name = qt(component.name)](bridge::PlayerCommand command) {
        QMetaObject::invokeMethod(this, [this, id, given, name, command = std::move(command)] { obey(id, name, command, given); });
    }, std::move(pages), components::Supply{[this](const audio::Track& t) { return opener()(t); },
        [this](const core::Track& t, uint32_t which, const std::function<bool()>& unwanted) { return artworkFile(t, decoders().get(), unwanted, which); }, askServer,
        [](auto answer) { return [parts = std::make_shared<WebParts>(std::move(answer))](const bridge::SourceQuestion& q) { return parts->ask(q); }; }}, given, link ? link->handler() : bridge::WorkerClient::ViewCallback{});
    host->id = id;
    if (link) QMetaObject::invokeMethod(this, [this, name = qt(component.name), link = std::move(link), h = std::weak_ptr(host)]() mutable { if (const auto host = h.lock()) addLink(host, name, std::move(link)); });
    std::lock_guard lock(hostsMutex_);
    if (quit_) return nullptr;
    std::erase_if(hosts_, [](auto& h) { return h.expired(); });
    hosts_.push_back(host);
    return host;
}

// What a component describes

void Controller::addLink(const HostRef& host, const QString& component, std::shared_ptr<DescribedLink> link) {
    std::erase_if(links_, [this](auto& l) {
        std::lock_guard lock(hostsMutex_);
        return std::none_of(hosts_.begin(), hosts_.end(), [&](auto& h) { const auto host = h.lock(); return host && host->id == l.first; });
    });
    const std::weak_ptr<components::Host> weak = host;
    link->onShow = [this, component](const std::string& id) { emit describedWanted(component, qt(id)); };
    link->onDialog = [this, weak](std::unique_ptr<DescribedView> view, const QString& title) {
        auto* d = new DescribedDialog(std::move(view), title, QApplication::activeWindow());
        // Its worker stays until it is closed
        connect(d, &QObject::destroyed, this, [this, host = weak.lock()]() mutable { if (host) closePages(std::move(host), nullptr, true); });
    };
    const auto worker = [weak] {
        auto host = weak.lock();
        if (!host) throw std::runtime_error("its worker has ended");
        return host;
    };
    link->start({[worker](const std::string& id) { return worker()->openDescribed(id); }, [worker](const bridge::ViewInput& input) { worker()->send(input); }, [weak]() -> std::shared_ptr<const void> { return weak.lock(); }});
    links_[host->id] = std::move(link);
}

void Controller::openDescribed(const components::Component& component, bool own, DescribedReady ready) {
    const auto linkOf = [this](const HostRef& host) { const auto l = links_.find(host->id); return l == links_.end() ? nullptr : l->second.get(); };
    if (!own && std::any_of(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.path == component.path && toldInBackground(o); })) {
        Listener& l = listeners_[component.path];
        if (l.host && l.host->alive()) return ready(l.host, linkOf(l.host), "");
        l.host.reset();
        l.asked.push_back(std::move(ready));
        return listen(component);
    }
    componentPool_.start([this, component, linkOf, ready = std::move(ready)] {
        HostRef host;
        QString problem;
        try {
            if (!(host = makeHost(component))) return;
        } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, problem, ready, linkOf, host = std::move(host)] {
            if (host) follow(host->id, host, 0);
            ready(host, host ? linkOf(host) : nullptr, problem);
        });
    });
}

void Controller::openVisual(const QString& component, const QString& id) {
    for (auto& o : offers_) {
        if (o.component.name != std8(component) || std::none_of(o.visuals.begin(), o.visuals.end(), [&](auto& v) { return v.id == std8(id) && !v.panel; })) continue;
        const WindowKey key{o.component.path, "", std8(id)};
        const auto open = windows_.find(key);
        if (open == windows_.end()) return openWindow(o.component, key, nullptr);
        if (const auto host = open->second.host.lock()) componentPool_.start([host] { try { host->raise(bridge::kEnd); } catch (const std::exception&) {} });
        return;
    }
    report(component + " has no such visualization");
}

void Controller::closeVisuals(const std::function<bool(const std::string& path)>& which, bool again) {
    for (auto& [key, w] : windows_) {
        if (key.visual.empty() || !which(key.path)) continue;
        const auto host = w.host.lock();
        if (!host) continue;
        w.again = again;
        componentPool_.start([host] { try { host->close(); } catch (const std::exception&) {} });
    }
}

void Controller::openWindow(const components::Component& component, const WindowKey& key, HostRef in, uint32_t page) {
    windows_[key].host = in;
    windowPool_.start([this, key, component, page, host = std::move(in)]() mutable {
        bool changed = false;
        QString problem;
        try {
            if (!host) {
                if (!(host = makeHost(component))) return;
                QMetaObject::invokeMethod(this, [this, key, id = host->id, w = std::weak_ptr(host)] {
                    windows_[key].host = w;
                    const auto host = w.lock();
                    if (!host) return;
                    follow(id, host, 0); // pages of preferences can show a library, too
                    if (!key.visual.empty()) (windows_[key].sound = std::make_shared<SoundFeed>(this, host, std::make_shared<QThreadPool>()))->start();
                });
            }
            if (!key.visual.empty()) host->openVisual(key.visual);
            else if (key.viewer.empty()) changed = host->openSettings(page);
            else host->openViewer(key.viewer);
        } catch (const std::exception& e) { problem = qt(e.what()); }
        host.reset(); // before what follows, so that its commands have all come
        QMetaObject::invokeMethod(this, [this, key, component, changed, problem] {
            const bool again = windows_[key].again;
            windows_.erase(key);
            if (!problem.isEmpty()) report((!key.visual.empty() ? "Visualization: " : key.viewer.empty() ? "Component settings: " : qt(key.viewer) + ": ") + problem);
            if (again && !key.visual.empty()) openVisual(qt(component.name), qt(key.visual));
            else if (again) openWindow(component, key.viewer);
            settingsApplied(component.path, changed, "");
        });
    });
}

void Controller::settingsApplied(const std::string& path, bool changed, const QString& problem) {
    if (!problem.isEmpty()) report("Component settings: " + problem);
    if (!changed) return;
    for (auto& o : offers_) if (o.component.path == path) use(qt(o.component.name));
    // Its other workers have the old settings
    restartListeners(path);
    for (auto& [other, w] : windows_) {
        if (other.path != path) continue;
        const auto host = w.host.lock();
        if (!host) continue;
        w.again = true;
        componentPool_.start([host] { try { host->close(); } catch (const std::exception&) {} });
    }
    dropCommanders(path);
    emit componentSettingsChanged(qt(path));
    reload_ = path;
    examineComponents(); // it may play other files now. This also replaces the workers for that
    if (automatic()) rescanAddresses();
}

// What components do with tracks

size_t Controller::commandsRunning() const {
    size_t n = 0;
    for (auto& [id, c] : commanders_) n += size_t(c.second.running);
    return n;
}
bool Controller::withCommander(const QString& component, const QString& id, std::function<void(components::Host&)> work, std::function<void(const QString&)> done) {
    const auto offer = std::find_if(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.name == std8(component); });
    if (offer == offers_.end()) return done(component + " is not installed any more"), false;
    const auto is = [id = std8(id)](auto& c) { return c.id == id; };
    if (std::none_of(offer->commands.begin(), offer->commands.end(), is) && std::none_of(offer->main.begin(), offer->main.end(), is)) return done(component + " has no such command"), false;
    HostRef host;
    for (auto& [n, c] : commanders_) if (c.first == offer->component.path && !c.second.old && c.second.host->alive()) host = c.second.host;
    // One that talks to a server does so from a single worker
    if (const auto l = listeners_.find(offer->component.path); !host && l != listeners_.end() && l->second.host && l->second.host->alive()) host = l->second.host;
    const auto started = [this, path = offer->component.path](const HostRef& h) {
        auto& [component, c] = commanders_[h->id];
        component = path;
        c.host = h;
        ++c.running;
    };
    const bool runs = host != nullptr;
    if (runs) started(host);
    windowPool_.start([this, started, component = offer->component, work = std::move(work), done = std::move(done), host]() mutable {
        QString problem;
        try {
            if (!host) {
                if (!(host = makeHost(component))) return;
                QMetaObject::invokeMethod(this, [this, started, host] {
                    follow(host->id, host, 0);
                    started(host);
                });
            }
            work(*host);
        } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, done, problem, id = host ? host->id : 0] {
            done(problem);
            const auto at = commanders_.find(id);
            if (at == commanders_.end()) return;
            --at->second.second.running;
            if (at->second.second.old || !at->second.second.host->alive()) dropCommanders(at->second.first);
            resting_.start();
        });
        host.reset(); // not the last one, as commanders_ has it
    });
    return runs;
}
void Controller::runCommand(const QString& component, const QString& id, const std::vector<core::TrackRef>& tracks, const bridge::MenuWay& way) {
    QString name = way.empty() ? QString() : qt(way.back().name);
    if (way.empty()) for (auto& o : offers_) if (o.component.name == std8(component)) for (auto& c : o.commands) if (c.id == std8(id)) name = qt(c.name);
    withCommander(component, id, [id = std8(id), tracks, way](components::Host& h) { h.runCommand(id, tracks, way); },
                  [this, name](const QString& problem) { if (!problem.isEmpty()) report(name.isEmpty() ? problem : name + ": " + problem); });
}
void Controller::runMain(const QString& component, const QString& id) {
    QString name;
    for (auto& o : offers_) if (o.component.name == std8(component)) for (auto& c : o.main) if (c.id == std8(id)) name = qt(c.name);
    const auto now = std::make_shared<std::vector<bridge::MainCommand>>();
    withCommander(component, id, [now, id = std8(id)](components::Host& h) { *now = h.runMain(id); }, [this, component, name, now](const QString& problem) {
        if (!problem.isEmpty()) report(name.isEmpty() ? problem : name + ": " + problem);
        else for (auto& o : offers_) if (o.component.name == std8(component) && o.main != *now) { o.main = *now; keepMainCommands(o); }
        emit mainCommandsChanged(); // in any case, as the click has changed the tick
    });
}
void Controller::listEntries(const QString& component, const QString& id, const std::vector<core::TrackRef>& tracks, std::function<void(const std::vector<bridge::MenuEntry>&, const QString&)> ready) {
    struct Asked {
        std::mutex mutex;
        std::condition_variable answered;
        bool there = false, given = false; // to ready()
        std::vector<bridge::MenuEntry> entries;
    };
    const auto asked = std::make_shared<Asked>();
    const auto give = [asked, ready](const QString& problem) { if (!std::exchange(asked->given, true)) ready(asked->entries, problem); }; // in this thread
    const bool runs = withCommander(component, id, [asked, id = std8(id), tracks](components::Host& h) {
        auto entries = h.listEntries(id, tracks);
        std::lock_guard l(asked->mutex);
        asked->entries = std::move(entries);
        asked->there = true;
        asked->answered.notify_all();
    }, give);
    if (!runs) return;
    std::unique_lock l(asked->mutex);
    if (!asked->answered.wait_for(l, std::chrono::milliseconds(150), [&] { return asked->there; })) return;
    l.unlock();
    give("");
}
void Controller::dropCommanders(const std::string& path) {
    for (auto i = commanders_.begin(); i != commanders_.end();) {
        auto& [component, c] = i->second;
        if (!path.empty() && component != path) { ++i; continue; }
        c.old = true;
        if (c.running) { ++i; continue; }
        componentPool_.start([old = std::move(c.host)]() mutable { old.reset(); }); // may take a moment
        i = commanders_.erase(i);
    }
}
void Controller::changeTags(uint64_t from, const QString& component, const bridge::PlayerCommand& c, const components::Given& given) {
    TagRequest asked{component, {}, {{from, c.index}}};
    auto& work = asked.work;
    for (auto& t : c.tracks) {
        auto track = given.find(t.path, t.subsong);
        if (!track && track_ && track_->path == t.path && track_->subsong() == t.subsong) track = *track_; // it asked what is played
        if (!track) {
            track.emplace();
            track->path = t.path;
            track->setSubsong(t.subsong);
        }
        TagChanges changes;
        for (auto& [name, value] : t.tags) {
            auto& values = changes[core::lower(name)];
            if (!value.empty()) values.push_back(value);
        }
        if (!changes.empty()) work.emplace_back(std::move(*track), std::move(changes));
    }
    const TagRule rule = tagRule(component);
    // There is nothing to agree to if all of it is on servers, where we change nothing
    if (rule == TagRule::Always || std::all_of(work.begin(), work.end(), [](auto& w) { return audio::isAddress(w.first.path); })) return settle(std::move(asked), true);
    if (rule == TagRule::Never) return settle(std::move(asked), false);
    // One that is played again may be asked for again
    const auto same = [](const TagRequest& a, const TagRequest& b) {
        return a.component == b.component && std::equal(a.work.begin(), a.work.end(), b.work.begin(), b.work.end(), [](auto& x, auto& y) { return x.first.path == y.first.path && x.first.subsong() == y.first.subsong() && x.second == y.second; });
    };
    if (const auto before = std::find_if(tagRequests_.begin(), tagRequests_.end(), [&](auto& r) { return same(r, asked); }); before != tagRequests_.end()) {
        before->from.push_back(asked.from[0]);
        return;
    }
    tagRequests_.push_back(std::move(asked));
    emit tagsAsked(component);
}
void Controller::settle(TagRequest request, bool allowed) {
    const auto tell = [this, from = std::move(request.from)](bridge::TagResult result) {
        std::lock_guard lock(hostsMutex_);
        for (auto& [id, number] : from)
            for (auto& h : hosts_)
                if (auto host = h.lock(); host && host->id == id) componentPool_.start([host = std::move(host), number = number, result] { host->answerTags(number, result); });
    };
    if (allowed) return writeEach(std::move(request.work), {}, [tell](bool good) { tell(good ? bridge::TagResult::Written : bridge::TagResult::Failed); });
    log(QString("%1 was not allowed to change the tags of %2").arg(request.component, request.work.size() == 1 ? qt(request.work[0].first.path) : QString("%1 tracks").arg(request.work.size())));
    tell(bridge::TagResult::Refused);
}
std::vector<const Controller::TagRequest*> Controller::tagRequests(const QString& component) const {
    std::vector<const TagRequest*> out;
    for (auto& r : tagRequests_) if (r.component == component) out.push_back(&r);
    return out;
}
QStringList Controller::componentsAsking() const {
    QStringList out;
    for (auto& r : tagRequests_) if (!out.contains(r.component)) out.append(r.component);
    return out;
}
void Controller::answerTags(const QString& component, TagAnswer answer) {
    if (answer == TagAnswer::Always || answer == TagAnswer::Never) settings_->setValue("tag_changes/" + component, answer == TagAnswer::Always ? "always" : "never");
    std::vector<TagRequest> now;
    for (auto& r : tagRequests_) if (r.component == component) now.push_back(std::move(r));
    if (now.empty()) return;
    std::erase_if(tagRequests_, [&](auto& r) { return r.component == component || r.work.empty(); });
    for (auto& r : now) settle(std::move(r), answer == TagAnswer::Once || answer == TagAnswer::Always);
    emit tagsAsked(component);
}
Controller::TagRule Controller::tagRule(const QString& component) const {
    const QString rule = settings_->value("tag_changes/" + component).toString();
    return rule == "always" ? TagRule::Always : rule == "never" ? TagRule::Never : TagRule::Ask;
}
void Controller::setTagRule(const QString& component, TagRule rule) {
    if (rule == TagRule::Ask) settings_->remove("tag_changes/" + component);
    else answerTags(component, rule == TagRule::Always ? TagAnswer::Always : TagAnswer::Never);
}
QString Controller::componentTitle(const QString& component) const {
    for (auto& o : offers_) if (qt(o.component.name) == component && o.versions.size() == 1 && !o.versions[0].name.empty()) return qt(o.versions[0].name).simplified() + " (" + component + ")";
    return component;
}

// Pages of preferences inside our window

bool Controller::settingsOpen(const QString& component) const {
    return std::any_of(windows_.begin(), windows_.end(), [&](auto& w) {
        return w.first.viewer.empty() && w.first.visual.empty() && std::any_of(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.path == w.first.path && qt(o.component.name) == component; });
    });
}

void Controller::openPages(const components::Component& component, bridge::PageCallbacks callbacks, std::function<void(HostRef, QString)> ready) {
    // The callbacks belong to this thread
    const auto shared = std::make_shared<const bridge::PageCallbacks>(std::move(callbacks));
    bridge::PageCallbacks here;
    here.picture = [this, shared](bridge::PagePicture p) { QMetaObject::invokeMethod(this, [shared, p = std::move(p)] { shared->picture(p); }); };
    here.choices = [this, shared](bridge::PageChoices c) { QMetaObject::invokeMethod(this, [shared, c = std::move(c)] { shared->choices(c); }); };
    here.copied = [this, shared](std::string s) { QMetaObject::invokeMethod(this, [shared, s = std::move(s)] { shared->copied(s); }); };
    if (shared->menu) here.menu = [this, shared](bridge::PageMenu m) { QMetaObject::invokeMethod(this, [shared, m = std::move(m)] { shared->menu(m); }); };
    if (shared->changed) here.changed = [this, shared](bridge::Bytes b) { QMetaObject::invokeMethod(this, [shared, b = std::move(b)] { shared->changed(b); }); };
    if (shared->typing) here.typing = [this, shared](bool on) { QMetaObject::invokeMethod(this, [shared, on] { shared->typing(on); }); };
    here.film = shared->film; // not in this one
    componentPool_.start([this, component, here = std::move(here), ready = std::move(ready)] {
        HostRef host;
        QString problem;
        try {
            if (!(host = makeHost(component, here))) return;
        } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, problem, ready, host = std::move(host)] {
            if (host) follow(host->id, host, 0);
            ready(host, problem);
        });
    });
}

void Controller::closePages(HostRef host, std::shared_ptr<QThreadPool> work, bool patient) {
    componentPool_.start([this, host = std::move(host), work = std::move(work), patient]() mutable {
        for (int i = 0; work && !work->waitForDone(200); ++i) if (host && (quit_ || (!patient && i > 5))) host->kill();
        work.reset();
        host.reset();
    });
}

// Components that are told what is played

static std::string fileExtension(const std::string& path) {
    const size_t dot = path.rfind('.');
    return dot == path.npos ? "" : path.substr(dot + 1);
}
bool Controller::toldInBackground(const components::Offer& o) const {
    return o.listens && settings_->value("told_in_background/" + qt(o.component.name), !o.onlyVisual()).toBool();
}
void Controller::setToldInBackground(const QString& component, bool on) {
    settings_->setValue("told_in_background/" + component, on);
    for (auto& o : offers_) if (qt(o.component.name) == component) restartListeners(o.component.path); // ends it, unless a window or a decoder has it
    if (on) listenAll();
}
void Controller::listenAll() {
    if (!playing_) return;
    for (auto& o : offers_) {
        if (!toldInBackground(o)) continue;
        Listener& l = listeners_[o.component.path];
        const bool decoderOnly = !o.decoders.empty() && o.viewers.empty() && o.folder.empty();
        const auto itsOwn = [&] { return track_ && !audio::isAddress(track_->path) && std::find(o.extensions.begin(), o.extensions.end(), std8(qt(fileExtension(track_->path)).toLower())) != o.extensions.end(); };
        if (decoderOnly && !l.host && !itsOwn()) continue;
        if (std::exchange(l.renew, false) && l.host) componentPool_.start([old = std::exchange(l.host, nullptr)]() mutable { old.reset(); }), emit listenerReplaced(qt(o.component.path));
        if (l.host && l.host->alive()) continue;
        if (l.host) { // it crashed
            if (l.missed()) l.reported = 0;
            l.host.reset();
            if (++l.failures == 3) report(qt(o.component.name) + " stopped working several times, so it is not told any more what is played");
        }
        if (l.failures < 3) listen(o.component);
    }
}

void Controller::listen(const components::Component& component) {
    Listener& now = listeners_[component.path];
    if (std::exchange(now.starting, true)) return;
    if (now.missed()) now.reported = 0;
    componentPool_.start([this, component, decoders = decoders()] {
        HostRef host;
        QString problem;
        try {
            host = decoders->host(component);
            host->listen();
        } catch (const std::exception& e) { problem = qt(e.what()); host.reset(); }
        QMetaObject::invokeMethod(this, [this, component, problem, host = std::move(host)] {
            Listener& l = listeners_[component.path];
            l.starting = false;
            if (std::exchange(l.stale, false)) {
                if (host) componentPool_.start([old = host]() mutable { old.reset(); });
                if (std::any_of(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.path == component.path && toldInBackground(o); })) return listen(component);
                for (auto& viewer : std::exchange(l.waiting, {})) openWindow(component, viewer); // with a worker of its own now
                for (auto& ready : std::exchange(l.asked, {})) openDescribed(component, false, std::move(ready));
                return;
            }
            const auto waiting = std::exchange(l.waiting, {});
            const auto asked = std::exchange(l.asked, {});
            if (host) {
                l.host = host;
                follow(host->id, host, l.reported, component.path);
            } else {
                l.failures = 3; // it would be no better with the next track
                report(qt(component.name) + " cannot be told what is played: " + problem);
            }
            for (size_t i = 0; i < waiting.size(); ++i) openWindow(component, {component.path, waiting[i], ""}, i ? nullptr : l.host); // a worker shows one
            const auto link = host ? links_.find(host->id) : links_.end();
            for (auto& ready : asked) ready(host, link == links_.end() ? nullptr : link->second.get(), problem);
        });
    });
}

void Controller::restartListeners(const std::string& path) {
    if (const auto d = decoders()) {
        d->renew(path);
        componentPool_.start([d] { d->tidy(); });
    }
    for (auto& [component, l] : listeners_) {
        if (!path.empty() && component != path) continue;
        l.failures = 0;
        l.stale = l.starting;
        if (!l.host) continue;
        componentPool_.start([old = std::exchange(l.host, nullptr)]() mutable { old.reset(); }); // may take a moment. An open library keeps it
        emit listenerReplaced(qt(component));
    }
    // Others start once the components have been looked at
}

// When the program ends. What a library's window remembers is worth a moment; preferences are like cancelled.
void Controller::closeWindows() {
    std::vector<HostRef> all;
    {
        std::lock_guard lock(hostsMutex_);
        quit_ = true; // so no more are added
        for (auto& h : hosts_) if (auto host = h.lock()) all.push_back(std::move(host));
        if (const auto h = lister_.lock()) h->kill(); // a server may be slow
    }
    tellPool_.clear();
    tellPool_.waitForDone();
    for (auto& [key, w] : windows_)
        if (const auto host = w.host.lock()) {
            if (key.viewer.empty() && key.visual.empty()) host->kill();
            else componentPool_.start([host] { try { host->close(); } catch (const std::exception&) {} });
        }
    for (auto& [id, c] : commanders_) if (c.second.running) c.second.host->kill(); // what it has not done yet is lost, as when it is cancelled
    commanders_.clear();
    if (!windows_.empty() && !windowPool_.waitForDone(3000)) for (auto& h : all) h->kill();
    listeners_.clear();
    {
        auto none = std::make_shared<components::Decoders>(std::vector<components::Offer>{});
        std::lock_guard lock(decodersMutex_);
        std::swap(decoders_, none);
        componentPool_.start([old = std::move(none)]() mutable { old.reset(); });
    }
    for (auto& h : all) componentPool_.start([old = std::move(h)]() mutable { old.reset(); }); // each ends its worker
}

// Folders that only components know

void Controller::listFolderEach(const std::vector<components::Offer>& offers, const std::string& address, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& looking) {
    std::string problem;
    bool started = false;
    const auto forward = [&](core::Track&& t) { started = true; take(std::move(t)); };
    for (auto& o : offers) {
        if (o.decoders.empty()) continue;
        try {
            const HostRef host = makeHost(o.component);
            if (!host) break;
            {
                std::lock_guard lock(hostsMutex_);
                if (quit_) break;
                lister_ = host;
            }
            if (host->listFolder(address, forward, looking)) return;
        } catch (const std::exception& e) {
            problem = o.component.name + ": " + e.what();
            if (started) break;
        }
    }
    throw library::Error(problem.empty() ? "no installed component knows this address" : problem);
}

void Controller::rescanAddresses() {
    Scope scope{false, {}, {}};
    for (auto& f : library_.folders()) if (library::isAddress(f)) scope.folders.push_back(f);
    if (!scope.folders.empty()) rescan(scope);
}

std::vector<core::TrackRef> Controller::resolveTracks(const std::vector<bridge::TrackData>& data) const {
    std::vector<core::TrackRef> tracks;
    const auto lib = library_.tracks();
    const bool sorted = !lib->empty() && library_.sheets()->empty();
    core::Packer packer(data.size() <= 1 ? 0 : std::min<uint32_t>(64 * 1024, uint32_t(data.size()) * 512));
    tracks.reserve(data.size());
    for (auto& t : data) {
        if (sorted) {
            auto it = std::lower_bound(lib->begin(), lib->end(), t.path, [](const core::Track& a, const std::string& p) { return a.path.str() < p; });
            for (; it != lib->end() && it->path == t.path; ++it) {
                if (it->subsong() == t.subsong && it->sheet().empty() && it->start() == 0) {
                    tracks.push_back(core::TrackRef(lib, &*it));
                    goto matched;
                }
            }
        }
        tracks.push_back(std::make_shared<const core::Track>(components::toTrack(t, packer)));
    matched:;
    }
    return tracks;
}

// Commands from a library's window

void Controller::obey(uint64_t from, const QString& component, const bridge::PlayerCommand& c, const std::shared_ptr<const components::Given>& given) {
    using Kind = bridge::PlayerCommand;
    Follower& w = followers_[from]; // the first command may be faster than follow()
    if (c.kind == Kind::Entries) { // it waits for them
        w.entries = true;
        w.told.clear();
        w.chosen = 0;
        return tellFollowers();
    }
    if (c.kind == Kind::Copy) return QGuiApplication::clipboard()->setText(qt(c.name));
    if (c.kind == Kind::Library) {
        w.library = true;
        return tellLibrary();
    }
    if (c.kind == Kind::Selection) {
        w.selection = true;
        w.chosen = 0;
        return tell_.start();
    }
    // Its worker ignores what was written before we knew of this, so that has to be told again
    ++w.commands;
    for (const uint64_t id : w.unsure) w.told.erase(id);
    w.unsure.clear();
    w.chosen = 0;
    tell_.start();

    std::vector<core::TrackRef> tracks;
    std::vector<Unread> unread;
    size_t freshTracks = 0;
    const auto unpack = [&] {
        const auto lib = library_.tracks();
        const bool sorted = !lib->empty() && library_.sheets()->empty();
        core::Packer packer(c.tracks.size() <= 1 ? 0 : std::min<uint32_t>(64 * 1024, uint32_t(c.tracks.size()) * 512));
        tracks.reserve(c.tracks.size());
        for (auto& t : c.tracks) {
            if (sorted) {
                auto it = std::lower_bound(lib->begin(), lib->end(), t.path, [](const core::Track& a, const std::string& p) { return a.path.str() < p; });
                for (; it != lib->end() && it->path == t.path; ++it) {
                    if (it->subsong() == t.subsong && it->sheet().empty() && it->start() == 0) {
                        tracks.push_back(core::TrackRef(lib, &*it));
                        goto matched;
                    }
                }
            }
            tracks.push_back(std::make_shared<const core::Track>(components::toTrack(t, packer)));
            ++freshTracks;
            if (!t.known || !audio::isAddress(t.path)) unread.push_back({tracks.back(), true}); // files are better read here
        matched:;
        }
    };
    const auto known = std::find_if(w.keys.begin(), w.keys.end(), [&](auto& k) { return k.second == c.list; });
    const uint64_t list = known != w.keys.end() ? known->first : 0;
    const auto change = [&](bool done) {
        if (done) return edited();
        w.told.erase(list); // it believes that this worked
        report("This playlist fills itself and cannot be changed");
    };
    const bool aboutList = c.kind >= Kind::Remove && c.kind <= Kind::Play;
    if (aboutList && !lists_.find(list)) return; // removed here in the meantime
    switch (c.kind) {
    case Kind::Create:
        if (c.list < bridge::kWorkerKeys || list) return;
        w.keys[lists_.create(c.name, c.index == bridge::kEnd ? SIZE_MAX : c.index)] = c.list;
        return edited();
    case Kind::Remove: lists_.remove(list); return edited();
    case Kind::Rename: lists_.rename(list, c.name); return edited();
    case Kind::Erase: return change(lists_.erase(list, {c.entries.begin(), c.entries.end()}));
    case Kind::Insert: {
        unpack();
        const bool done = lists_.insert(list, c.index == bridge::kEnd ? SIZE_MAX : c.index, tracks);
        change(done);
        if (done) read(unread);
        if (done && freshTracks && (inserted_ += freshTracks) >= 1000) share_.start();
        return;
    }
    case Kind::Activate: return setActive(list);
    case Kind::Focus: if (list == active_) setCursor(c.index); return;
    case Kind::Play: return playItem(list, c.index);
    case Kind::Resume: return play();
    case Kind::Stop: return stop();
    case Kind::Pause: if (playing_ && (status_.state == State::Paused) != (c.index != 0)) playOrPause(); return;
    case Kind::Next: return next();
    case Kind::Previous: return previous();
    case Kind::Random: return playRandom();
    case Kind::Tag: return changeTags(from, component, c, *given);
    case Kind::Seek: if (std::isfinite(c.seconds)) seek(c.seconds); return;
    case Kind::Preferences: emit preferencesWanted(qt(c.name)); return;
    case Kind::Help: emit helpWanted(); return;
    case Kind::Dropped:
        unpack();
        if (!tracks.empty()) emit tracksDropped(tracks, [this, unread = std::move(unread)] { read(unread); });
        return;
    case Kind::Entries: case Kind::Selection: case Kind::Library: case Kind::Copy: return; // above
    }
}

// Their windows look like ours

bool Controller::eventFilter(QObject* watched, QEvent* event) {
    if (watched == qApp && event->type() == QEvent::ApplicationPaletteChange) showColours();
    return QObject::eventFilter(watched, event);
}

void Controller::showColours() {
    const QPalette p = QApplication::palette();
    const QColor window = p.color(QPalette::Window), text = p.color(QPalette::WindowText);
    const auto number = [](const QColor& c) { return uint32_t(c.rgb() & 0xFFFFFF); };
    const auto over = [&](const QColor& c, double part) { // so much of it on the background
        const auto mix = [&](int a, int b) { return int(std::lround(a + (b - a) * part)); };
        return number(QColor(mix(window.red(), c.red()), mix(window.green(), c.green()), mix(window.blue(), c.blue())));
    };
    const auto of = [&](QPalette::ColorRole role) { return number(p.color(role)); };
    const QColor faint = p.color(QPalette::Disabled, QPalette::WindowText);
    bridge::Colours c;
    c.dark = window.lightness() < 128;
    // Edges are lines a little apart from the background, as those with light and shade look out of place in the dark
    const uint32_t bright = c.dark ? over(text, 0.15) : of(QPalette::Base), shade = over(text, c.dark ? 0.25 : 0.3), outline = over(text, c.dark ? 0.4 : 0.5);
    const uint32_t back = number(window), front = number(text), chosen = of(QPalette::Highlight), onChosen = of(QPalette::HighlightedText);
    c.system = {
        {0, over(text, 0.05)}, // scroll bar
        {2, chosen}, {27, chosen}, {9, onChosen}, {3, back}, {28, back}, {19, front}, {10, back}, {11, back}, // title bars and borders
        {4, back}, {30, back}, {7, front}, {29, chosen}, // menus
        {5, of(QPalette::Base)}, {8, of(QPalette::Text)}, {6, outline}, {12, back}, // fields and lists
        {13, chosen}, {14, onChosen}, {17, over(faint, faint.alphaF())}, {26, of(QPalette::Link)},
        {15, back}, {18, front}, {20, bright}, {22, c.dark ? over(text, 0.1) : back}, {16, shade}, {21, outline}, // dialogs and buttons
        {24, of(QPalette::ToolTipBase)}, {23, of(QPalette::ToolTipText)},
    };
    tellPool_.start([c = std::move(c)] { bridge::setColours(c); });
}

void Controller::showScreen() { // the one that the user works on
    const QWindow* window = QGuiApplication::focusWindow();
    if (!window || !window->screen()) return away_.start(); // they keep to the last one
    away_.stop();
    disconnect(screenChanges_);
    screenChanges_ = connect(window, &QWindow::screenChanged, this, &Controller::showScreen);
    const QRect all = window->screen()->virtualGeometry(), one = window->screen()->geometry();
    if (all.isEmpty()) return;
    const auto part = [](double at, double of) { return uint32_t(std::clamp(at / of, 0.0, 1.0) * 65536); };
    screen_ = {part(one.x() + one.width() / 2.0 - all.x(), all.width()), part(one.y() + one.height() / 2.0 - all.y(), all.height()), true};
    tellScreen();
}
void Controller::tellScreen() { tellPool_.start([s = screen_] { bridge::setScreen(s); }); }

// What the workers know of us

void Controller::follow(uint64_t id, const HostRef& host, uint32_t skip, const std::string& listensFor) {
    Follower& f = followers_[id];
    f.host = host;
    f.known = true;
    f.skip = skip;
    f.listensFor = listensFor;
    tell_.start();
    if (f.library) tellLibrary(); // it asked before we knew of it
}

void Controller::followPlayback() { // between other events, time goes on there by itself
    if (followers_.empty()) return;
    if (std::any_of(listeners_.begin(), listeners_.end(), [this](auto& l) { return !l.second.starting && l.second.reported == started_ && l.second.missed(); })) listenAll();
    const double passed = status_.state == State::Playing ? std::chrono::duration<double>(Clock::now() - told_.at).count() : 0;
    if (told_.canSeek != status_.info.canSeek || std::abs(told_.position + passed - status_.position) > 1) tell_.start();
}

void Controller::setChosen(uint64_t list, std::vector<uint32_t> entries) {
    const auto* p = lists_.find(list);
    if (!p || (chosen_.list == list && chosen_.revision == p->revision && chosen_.entries == entries)) return;
    chosen_ = {list, p->revision, chosen_.number + 1, std::move(entries)};
    if (std::any_of(followers_.begin(), followers_.end(), [](auto& f) { return f.second.selection; })) tell_.start();
}

void Controller::tellLibrary() {
    for (auto& [id, f] : followers_) {
        if (!f.library) continue;
        tellPool_.start([this, host = f.host, tracks = library_.tracks()]() mutable {
            const auto h = host.lock();
            if (!h) return;
            try { h->tellLibrary(tracks); } catch (const std::exception&) {} // it ended
            tracks.reset();
            giveBackMemory();
        });
    }
}

void Controller::tellFollowers() {
    told_ = {status_.info.canSeek, status_.position, Clock::now()};
    std::erase_if(followers_, [](auto& f) { return f.second.known && f.second.host.expired(); });
    for (auto& [id, f] : followers_) {
        if (f.host.expired()) continue;
        std::erase_if(f.keys, [&](auto& k) { return !lists_.find(k.first); });
        const auto keyOf = [&f = f](uint64_t list) { const auto i = f.keys.find(list); return i == f.keys.end() ? 0 : i->second; };
        bridge::PlayerState s;
        s.entries = f.entries;
        s.number = ++f.number;
        s.commands = f.commands;
        s.library = library_.folders();
        std::vector<std::pair<size_t, std::vector<core::Item>>> changed; // of s.lists: what is in them. Told from there on in the background, as they may be large
        for (auto& p : lists_.all()) {
            if (!f.keys.count(p.id)) f.keys[p.id] = f.nextKey++;
            bridge::PlayerState::List l;
            l.key = keyOf(p.id);
            l.name = p.name;
            l.count = uint32_t(p.items.size());
            const auto before = f.told.find(p.id);
            if (before == f.told.end() || before->second != p.revision) {
                l.changed = true;
                f.told[p.id] = p.revision;
                if (p.id == active_) f.chosen = 0;
                f.unsure.insert(p.id);
                changed.emplace_back(s.lists.size(), p.items);
            }
            s.lists.push_back(std::move(l));
        }
        s.active = keyOf(active_);
        if (playing_ && track_) {
            const auto at = lists_.playing();
            s.on = true;
            s.playing = keyOf(at.list);
            s.index = at.index == SIZE_MAX ? bridge::kEnd : uint32_t(at.index);
            s.paused = status_.state == State::Paused;
            s.canSeek = status_.info.canSeek && status_.info.format.rate;
            s.position = status_.position;
            s.started = started_;
            const auto l = listeners_.find(f.listensFor);
            const bool replaced = !f.listensFor.empty() && (l == listeners_.end() || l->second.host != f.host.lock()); // it only stays for its window
            s.reported = replaced || f.skip == started_;
            if (!replaced && l != listeners_.end() && std::exchange(l->second.reported, started_) != started_) l->second.at = Clock::now();
            s.track = components::fromTrack(*track());
        }
        std::vector<std::pair<uint32_t, core::TrackRef>> chosen;
        // If the playlist changed after that, what is selected now is about to be known
        if (const auto* p = lists_.find(active_); p && f.selection && f.chosen != chosen_.number && chosen_.list == active_ && chosen_.revision == p->revision) {
            constexpr size_t kMost = 5000; // of more, none is told: some of them would pass for all
            s.chooses = true;
            f.chosen = chosen_.number;
            if (chosen_.entries.size() <= kMost) for (const uint32_t i : chosen_.entries) if (i < p->items.size()) chosen.emplace_back(i, p->items[i].track);
        }
        tellPool_.start([this, host = f.host, s = std::move(s), changed = std::move(changed), chosen = std::move(chosen), now = s.on ? track_ : nullptr]() mutable {
            const auto h = host.lock();
            if (!h) return;
            if (now) h->play(*now);
            size_t size = 0;
            for (auto& [at, items] : changed) {
                auto& l = s.lists[at];
                for (size_t i = 0; i < items.size() && (s.entries || !l.more); ++i) {
                    const core::Track& t = *items[i].track;
                    const std::string path = t.path;
                    if (!audio::isAddress(path)) continue;
                    l.more = true;
                    if (s.entries) l.add(uint32_t(i), path, t.subsong());
                }
                size += l.packed.size();
            }
            changed.clear();
            const bool much = size > (1u << 20);
            for (auto& [i, t] : chosen) s.chosen.emplace_back(i, components::fromTrack(*t));
            try { h->tell(s); } catch (const std::exception&) {} // it ended
            s = {};
            if (much) giveBackMemory();
        });
    }
}

} // namespace lv::ui
