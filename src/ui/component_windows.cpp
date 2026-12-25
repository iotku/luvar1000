// Windows that components open: their preferences, and libraries that they show. Each has a worker of
// its own, which gets a copy of what the playlists and the player do, and sends commands for them.
#include "controller.h"

#include <algorithm>
#include <cmath>

namespace lv::ui {

using Clock = std::chrono::steady_clock;

void Controller::openComponentSettings(const QString& name) {
    const auto offer = std::find_if(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.name == std8(name); });
    if (offer == offers_.end() || offer->settings.empty()) return report(name + " has no settings");
    openWindow(offer->component, "");
}
void Controller::openViewer(const QString& component, const QString& viewer) {
    for (auto& o : offers_)
        if (o.component.name == std8(component) && std::find(o.viewers.begin(), o.viewers.end(), std8(viewer)) != o.viewers.end()) return openWindow(o.component, std8(viewer));
    report(component + " has no library " + viewer);
}

void Controller::openWindow(const components::Component& component, const std::string& viewer) {
    const WindowKey key{component.path, viewer};
    if (const auto open = windows_.find(key); open != windows_.end()) { // it may be hidden behind others
        if (const auto window = open->second.window.lock()) componentPool_.start([window] { try { window->raise(); } catch (const std::exception&) {} }); // gone just now
        return; // otherwise it is about to appear
    }
    windows_[key];
    windowPool_.start([this, key, component, viewer] {
        bool changed = false;
        QString problem;
        try {
            const auto window = std::make_shared<components::Window>(component, viewer, [this, key](bridge::PlayerCommand command) {
                QMetaObject::invokeMethod(this, [this, key, command = std::move(command)] { obey(key, command); });
            });
            {
                std::lock_guard lock(workersMutex_);
                if (quit_) return;
                std::erase_if(workers_, [](auto& w) { return w.expired(); });
                workers_.push_back(window);
            }
            QMetaObject::invokeMethod(this, [this, key, w = std::weak_ptr(window)] { windows_[key].window = w; tell_.start(); });
            changed = window->open();
        } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, key, component, viewer, changed, problem] {
            const bool again = windows_[key].again;
            windows_.erase(key);
            if (!problem.isEmpty()) report((viewer.empty() ? "Component settings: " : qt(viewer) + ": ") + problem);
            if (again) openWindow(component, viewer);
            if (!changed) return;
            for (auto& [other, w] : windows_) { // libraries of the same component have the old settings
                if (other.first != key.first) continue;
                const auto window = w.window.lock();
                if (!window) continue;
                w.again = true;
                componentPool_.start([window] { try { window->close(); } catch (const std::exception&) {} });
            }
            examineComponents(); // it may play other files now. This also replaces the workers, which have the old settings
        });
    });
}

// When the program ends. What a library's window remembers is worth a moment; preferences are like cancelled.
void Controller::closeWindows() {
    std::vector<std::shared_ptr<components::Window>> all;
    {
        std::lock_guard lock(workersMutex_);
        quit_ = true; // so no more are added
        for (auto& w : workers_) if (auto window = w.lock()) all.push_back(std::move(window));
    }
    tellPool_.clear();
    for (auto& w : all) {
        const bool viewer = std::any_of(windows_.begin(), windows_.end(), [&](auto& known) { return !known.first.second.empty() && known.second.window.lock() == w; });
        if (viewer) componentPool_.start([w] { try { w->close(); } catch (const std::exception&) {} });
        else w->kill();
    }
    if (!all.empty() && !windowPool_.waitForDone(3000)) for (auto& w : all) w->kill();
    tellPool_.waitForDone();
}

// Commands from a library's window

void Controller::obey(const WindowKey& from, const bridge::PlayerCommand& c) {
    using Kind = bridge::PlayerCommand;
    const auto found = windows_.find(from);
    if (found == windows_.end()) return;
    ComponentWindow& w = found->second;
    // Its worker ignores what was written before we knew of this, so that has to be told again
    ++w.commands;
    for (const uint64_t id : w.unsure) w.told.erase(id);
    w.unsure.clear();
    tell_.start();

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
        std::vector<core::TrackRef> tracks;
        std::vector<Unread> unread;
        for (auto& t : c.tracks) {
            tracks.push_back(std::make_shared<const core::Track>(components::toTrack(t)));
            if (!t.known || !audio::isAddress(t.path)) unread.push_back({tracks.back(), true}); // files are better read here
        }
        const bool done = lists_.insert(list, c.index == bridge::kEnd ? SIZE_MAX : c.index, tracks);
        change(done);
        if (done) read(unread);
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
    case Kind::Seek: if (std::isfinite(c.seconds)) seek(c.seconds); return;
    }
}

// What the libraries' windows know of us

void Controller::followPlayback() { // between other events, time goes on there by itself
    if (windows_.empty()) return;
    const double passed = status_.state == State::Playing ? std::chrono::duration<double>(Clock::now() - told_.at).count() : 0;
    if (told_.canSeek != status_.info.canSeek || std::abs(told_.position + passed - status_.position) > 1) tell_.start();
}

void Controller::tellViewers() {
    told_ = {status_.info.canSeek, status_.position, Clock::now()};
    for (auto& [key, w] : windows_) {
        if (key.second.empty() || w.window.expired()) continue;
        std::erase_if(w.keys, [&](auto& k) { return !lists_.find(k.first); });
        const auto keyOf = [&w = w](uint64_t id) { const auto i = w.keys.find(id); return i == w.keys.end() ? 0 : i->second; };
        bridge::PlayerState s;
        s.commands = w.commands;
        for (auto& p : lists_.all()) {
            if (!w.keys.count(p.id)) w.keys[p.id] = w.nextKey++;
            bridge::PlayerState::List l;
            l.key = keyOf(p.id);
            l.name = p.name;
            l.count = uint32_t(p.items.size());
            const auto before = w.told.find(p.id);
            if (before == w.told.end() || before->second != p.revision) {
                l.changed = true;
                w.told[p.id] = p.revision;
                w.unsure.insert(p.id);
                for (size_t i = 0; i < p.items.size(); ++i) {
                    const core::Track& t = *p.items[i].track;
                    if (!audio::isAddress(t.path)) continue;
                    bridge::TrackData about;
                    about.path = t.path;
                    about.subsong = t.subsong;
                    l.addresses.emplace_back(uint32_t(i), std::move(about));
                }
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
            s.track.path = track_->path;
            s.track.subsong = track_->subsong;
        }
        tellPool_.start([window = w.window, s = std::move(s)] {
            const auto w = window.lock();
            if (!w) return;
            try { w->tell(s); } catch (const std::exception&) {} // it ended
        });
    }
}

} // namespace lv::ui
