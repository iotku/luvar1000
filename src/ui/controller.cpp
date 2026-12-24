#include "controller.h"
#include "audio/cue.h"
#include "library/tag_file.h"

#include <QCoreApplication>
#include <QDateTime>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <random>
#include <set>

namespace lv::ui {

namespace fs = std::filesystem;
using core::Track;
using core::TrackRef;
using core::Value;

Controller::Controller(const std::string& libraryPath, const std::string& playlistsPath, QSettings* settings)
    : settings_(settings), library_(libraryPath), store_(playlistsPath) {
    lists_.load(store_.load());
    if (lists_.all().empty()) lists_.create("Default");
    active_ = settings_->value("playlist").toULongLong();
    if (!lists_.find(active_)) active_ = lists_.all()[0].id;
    lists_.order = core::Order(std::clamp(settings_->value("order", 0).toInt(), 0, 6));
    volume_ = std::clamp(settings_->value("volume", 0).toDouble(), -100.0, 0.0);
    pool_.setMaxThreadCount(2);
    connect(&tick_, &QTimer::timeout, this, &Controller::tick);
    save_.setSingleShot(true);
    save_.setInterval(3000);
    connect(&save_, &QTimer::timeout, this, &Controller::save);
    lists_.refresh(library_.tracks(), int64_t(time(nullptr)));
    watchFolders();
}

Controller::~Controller() {
    quit_ = true;
    watcher_.reset();
    player_.reset();
    pool_.waitForDone();
    save();
}

void Controller::later(std::function<void()> work) { pool_.start(std::move(work)); }

void Controller::report(const QString& text) {
    messages_.append(QDateTime::currentDateTime().toString("HH:mm:ss  ") + text);
    if (messages_.size() > 1000) messages_.removeFirst();
    emit message(text);
}

void Controller::save() {
    save_.stop();
    settings_->setValue("playlist", qulonglong(active_));
    settings_->setValue("order", int(lists_.order));
    settings_->setValue("volume", volume_);
    try { store_.save(lists_.all()); }
    catch (const std::exception& e) { report("Cannot save the playlists: " + qt(e.what())); }
}

// Playlists

void Controller::setActive(uint64_t list) {
    if (list == active_ || !lists_.find(list)) return;
    active_ = list;
    cursor_ = 0;
    emit activeChanged();
}

void Controller::edited() {
    if (lists_.all().empty()) lists_.create("Default");
    const bool gone = !lists_.find(active_);
    if (gone) active_ = lists_.all()[0].id;
    emit listsChanged();
    if (gone) emit activeChanged();
    if (playing_) chooseNext();
    save_.start();
}

void Controller::addFiles(const QStringList& paths, uint64_t list, size_t at) {
    if (paths.isEmpty()) return;
    const uint64_t revision = lists_.find(list) ? lists_.find(list)->revision : 0;
    std::vector<std::string> files;
    for (auto& p : paths) files.push_back(std8(p));
    later([this, files, list, at, revision] {
        // Known tracks need no reading.
        const auto known = library_.tracks();
        std::multimap<std::string, size_t> where;
        for (size_t i = 0; i < known->size(); ++i) where.emplace((*known)[i].sheet.empty() ? (*known)[i].path : (*known)[i].sheet, i);
        std::vector<TrackRef> tracks;
        QStringList problems;
        const std::function<void(const std::string&, bool)> add = [&](const std::string& path, bool chosen) {
            if (quit_) return;
            const std::string extension = fs::path(path).extension().string();
            try {
                if (fs::is_directory(path)) {
                    std::vector<std::string> inside;
                    for (auto& e : fs::directory_iterator(path)) if (e.path().filename().string()[0] != '.') inside.push_back(e.path().string());
                    std::sort(inside.begin(), inside.end(), [](auto& a, auto& b) { return core::compareNatural(a, b) < 0; });
                    for (auto& i : inside) if (fs::is_directory(i) || library::isAudioFile(i)) add(i, false);
                } else if (chosen && (extension == ".m3u" || extension == ".m3u8" || extension == ".pls")) {
                    for (auto& t : core::readPlaylistFile(path)) {
                        const auto before = tracks.size();
                        add(t.path, false);
                        if (tracks.size() == before) tracks.push_back(std::make_shared<const Track>(t)); // shown even if missing
                    }
                } else if (const auto [from, to] = where.equal_range(path); from != to) {
                    for (auto i = from; i != to; ++i) tracks.push_back({known, &(*known)[i->second]});
                } else {
                    for (auto& t : library::readTracks(path)) tracks.push_back(std::make_shared<const Track>(std::move(t)));
                }
            } catch (const std::exception& e) { problems.append(qt(e.what())); }
        };
        for (auto& f : files) add(f, true);
        QMetaObject::invokeMethod(this, [this, tracks, problems, list, at, revision] {
            for (auto& p : problems) report(p);
            const core::Playlist* p = lists_.find(list);
            if (!p || tracks.empty()) return;
            if (!lists_.insert(list, p->revision == revision ? at : SIZE_MAX, tracks)) report("This playlist fills itself and cannot be changed");
            edited();
        });
    });
}

// Library

void Controller::watchFolders() {
    watcher_.reset();
    const auto folders = library_.folders();
    if (folders.empty()) return;
    try {
        watcher_ = std::make_unique<library::Watcher>(folders, [this] { QMetaObject::invokeMethod(this, &Controller::rescan); });
        if (!watcher_->complete()) report("Too many folders to watch them all; raise fs.inotify.max_user_watches");
    } catch (const std::exception& e) { report(qt(e.what())); }
}

void Controller::rescan() {
    if (scanning_) { scanAgain_ = true; return; }
    scanning_ = true;
    later([this] {
        library::ScanResult r;
        QString problem;
        try {
            r = library_.scan(library::readTracks, [this](size_t done, size_t total) {
                if (done % 25 == 0) QMetaObject::invokeMethod(this, [this, done, total] { emit scanProgress(done, total); });
            }, &quit_);
        } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, r, problem] {
            scanning_ = false;
            if (!problem.isEmpty()) report(problem);
            for (auto& e : r.errors) report("Skipped " + qt(e));
            emit scanProgress(0, 0);
            if (r.added || r.updated || r.removed) {
                lists_.refresh(library_.tracks(), int64_t(time(nullptr)));
                emit libraryChanged();
                edited();
            }
            if (std::exchange(scanAgain_, false)) rescan();
        });
    });
}

void Controller::writeTags(const std::vector<Track>& tracks, const std::map<std::string, std::vector<std::string>>& changes) {
    later([this, tracks, changes] {
        std::vector<Track> fresh;
        QStringList problems;
        std::set<std::string> done;
        for (auto& t : tracks) {
            if (!done.insert(t.path).second) continue;
            try {
                if (!t.sheet.empty() || t.start > 0 || t.end > 0) throw library::Error("tags of cue sheet tracks cannot be edited: " + t.path);
                library::writeTags(t.path, changes);
                for (auto& again : library::readTracks(t.path)) { again.added = t.added; fresh.push_back(std::move(again)); }
            } catch (const std::exception& e) { problems.append(qt(e.what())); }
        }
        QMetaObject::invokeMethod(this, [this, fresh, problems] {
            for (auto& p : problems) report(p);
            lists_.update(fresh);
            edited();
            if (!library_.folders().empty()) rescan();
        });
    });
}

// Playback

core::TrackRef Controller::viewed() const {
    const TrackRef selected = selection_.empty() ? nullptr : selection_[0];
    const bool playing = settings_->value("viewers_follow_playback", false).toBool();
    return playing ? (track_ ? track_ : selected) : selected ? selected : track_;
}

audio::Player* Controller::player() {
    if (!player_) {
        try {
            player_ = std::make_unique<audio::Player>([](const audio::Track& t) { return audio::openNative(t); }, audio::openOutput(std8(settings_->value("device").toString())));
        } catch (const std::exception& e) { report("Cannot open the output: " + qt(e.what())); return nullptr; }
        errors_ = 0;
        player_->setGain(volume_);
        applyReplayGain();
    }
    return player_.get();
}

void Controller::applyReplayGain() {
    if (!player_) return;
    audio::ReplayGainMode m;
    m.use = audio::ReplayGainMode::Use(std::clamp(settings_->value("replaygain/mode", 0).toInt(), 0, 2));
    m.preamp = settings_->value("replaygain/preamp", 0).toDouble();
    m.preampWithout = settings_->value("replaygain/preamp_without", 0).toDouble();
    m.preventClipping = settings_->value("replaygain/prevent_clipping", true).toBool();
    player_->setReplayGain(m);
}

void Controller::restartOutput() {
    const bool was = playing_;
    const TrackRef track = track_;
    const double position = status_.position;
    player_.reset();
    if (was && track) start(track, position);
}

static audio::Track forPlayer(const Track& t) { return {t.path, t.subsong, t.start, t.end, t.tags}; }

void Controller::start(const TrackRef& track, double position) {
    if (!track) return ended();
    audio::Player* p = player();
    if (!p) return ended();
    p->play({forPlayer(*track)}, 0, position, true);
    errors_ = 0;
    queued_ = 0;
    playing_ = true;
    track_ = track;
    status_ = p->status();
    chooseNext();
    tick_.start(100);
    emit trackChanged();
    emit stateChanged();
}

void Controller::chooseNext() {
    if (!player_ || !playing_) return;
    const auto c = stopAfter_ ? core::Playlists::Choice{} : lists_.choose(false);
    if (player_->setNext(c.track ? std::optional(forPlayer(*c.track)) : std::nullopt)) choice_ = c;
}

void Controller::ended() {
    playing_ = false;
    failures_ = 0;
    tick_.stop();
    player_.reset(); // lets other programs have the device
    status_ = {};
    track_ = nullptr;
    choice_ = {};
    emit trackChanged();
    emit stateChanged();
    emit positionChanged();
}

void Controller::tick() {
    if (!player_ || !playing_) return;
    const State before = status_.state;
    status_ = player_->status();
    for (; errors_ < status_.errors.size(); ++errors_) { report(qt(status_.errors[errors_])); ++failures_; }
    if (status_.position > 0.5) failures_ = 0;
    if (failures_ >= 20) { report("Stopped, as nothing could be played"); return ended(); }
    if (status_.state == State::Stopped) {
        // The end, or a track failed before the next was known.
        if (std::exchange(stopAfter_, false)) { emit optionsChanged(); return ended(); }
        const auto c = lists_.choose(false);
        if (!c.track) return ended();
        lists_.advance(c);
        return start(c.track);
    }
    const size_t at = status_.waiting ? status_.decoding : status_.track;
    if (at > queued_) {
        if (std::exchange(stopAfter_, false)) { emit optionsChanged(); return ended(); } // it was asked for too late to prevent this
        queued_ = at;
        lists_.advance(choice_);
        track_ = choice_.track;
        chooseNext();
        emit trackChanged();
    }
    if (before != status_.state) emit stateChanged();
    emit positionChanged();
}

void Controller::playItem(uint64_t list, size_t index) {
    if (const TrackRef t = lists_.play(list, index)) { failures_ = 0; start(t); }
}
void Controller::play() {
    if (playing_) {
        if (status_.state == State::Paused) playOrPause();
        else if (track_) start(track_);
        return;
    }
    if (!lists_.queue().empty()) return next();
    const core::Playlist* p = lists_.find(active_);
    if (p && !p->items.empty()) playItem(active_, std::min(cursor_, p->items.size() - 1));
}
void Controller::playOrPause() {
    if (!playing_) return play();
    player_->pause(status_.state == State::Playing);
    status_ = player_->status();
    emit stateChanged();
}
void Controller::stop() { if (playing_) ended(); }
void Controller::next() {
    const auto c = lists_.choose(true);
    if (!c.track) return stop();
    lists_.advance(c);
    failures_ = 0;
    start(c.track);
}
void Controller::previous() { if (const TrackRef t = lists_.previous()) { failures_ = 0; start(t); } }
void Controller::playRandom() {
    const core::Playlist* p = lists_.find(active_);
    if (p && !p->items.empty()) playItem(active_, std::random_device{}() % p->items.size());
}
void Controller::seek(double seconds) {
    if (!playing_) return;
    player_->seek(std::max(0.0, seconds));
    chooseNext(); // the following track may have been under way
    status_ = player_->status();
    emit positionChanged();
}
void Controller::setVolume(double decibels) {
    volume_ = std::clamp(decibels, -100.0, 0.0);
    if (player_) player_->setGain(volume_ <= -100 ? -1000 : volume_);
    emit optionsChanged();
}
void Controller::setOrder(int order) {
    lists_.order = core::Order(std::clamp(order, 0, 6));
    chooseNext();
    emit optionsChanged();
}
void Controller::setStopAfter(bool on) {
    stopAfter_ = on;
    chooseNext();
    emit optionsChanged();
}

core::TitleFormat::Extra Controller::extra(uint64_t list, size_t index) {
    const auto playing = lists_.playing();
    const core::Playlist* p = lists_.find(list ? list : playing.list);
    if (!list) index = playing.index;
    const bool here = playing_ && (!list || (list == playing.list && index == playing.index));
    return [this, p, index, here](std::string_view name) -> std::optional<Value> {
        const auto flag = [](bool on) { return Value{on ? "1" : "?", on}; };
        if (name == "list_index" || name == "list_total") {
            if (!p || index == SIZE_MAX) return Value{"?", false};
            const std::string total = std::to_string(p->items.size());
            std::string n = std::to_string(index + 1);
            if (name == "list_total") return Value{total, true};
            return Value{std::string(total.size() - std::min(total.size(), n.size()), '0') + n, true};
        }
        if (name == "playlist_name") return p ? Value{p->name, true} : Value{"?", false};
        if (name == "queue_index" || name == "queue_indexes") {
            std::string all;
            if (p && index < p->items.size())
                for (size_t i = 0; i < lists_.queue().size(); ++i)
                    if (lists_.queue()[i].item == p->items[index].id && (all.empty() || name == "queue_indexes")) all += (all.empty() ? "" : ",") + std::to_string(i + 1);
            return all.empty() ? Value{"?", false} : Value{all, true};
        }
        if (name == "isplaying") return flag(here);
        if (name == "ispaused") return flag(here && status_.state == State::Paused);
        if (name.rfind("playback_time", 0) == 0) {
            if (!here) return Value{"?", false};
            const bool remaining = name.find("remaining") != name.npos;
            const double length = track_ ? track_->length : 0;
            if (remaining && length <= 0) return Value{"?", false};
            const double t = remaining ? std::max(0.0, length - status_.position) : status_.position;
            if (name.ends_with("_seconds")) return Value{std::to_string(std::llround(std::floor(t))), true};
            return Value{core::formatTime(std::floor(t)), true};
        }
        return std::nullopt;
    };
}

} // namespace lv::ui
