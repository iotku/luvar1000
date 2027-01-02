#include "controller.h"
#include "components/take_over.h"
#include "audio/file_formats.h"
#include "registry.h"
#include "advanced.h"
#include "covers.h"
#include "core/moved_files.h"
#include "core/text.h"
#include "places.h"
#include "audio/cue.h"
#include "library/tag_file.h"

#include <malloc.h>
#include <QImage>
#include <QBuffer>
#include <QPainter>
#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSysInfo>
#include <QUrl>
#include <QWindow>
#include <QMimeDatabase>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <random>
#include <fstream>
#include <set>
#include <thread>

namespace lv::ui {

namespace fs = std::filesystem;
using core::Track;
using core::TrackRef;
using core::Value;

Controller::Controller(const std::string& libraryPath, const std::string& playlistsPath, QSettings* settings)
    : settings_(settings), library_(libraryPath, false), store_(playlistsPath), componentStore_((fs::path(libraryPath).parent_path() / "components").string()), history_((fs::path(libraryPath).parent_path() / "undo").string()), run_(std::to_string(QDateTime::currentMSecsSinceEpoch())) {
    left_.setSingleShot(true);
    connect(&left_, &QTimer::timeout, this, [this] { leaving_.reset(); giveBackMemory(); });
#ifdef __GLIBC__
    mallopt(M_ARENA_MAX, 2); // each thread would get its own store of memory, most of it unused
    mallopt(M_MMAP_THRESHOLD, 128 * 1024); // large pieces, as of pictures, always go back to the system when freed
#endif
    library_.setTypes(std8(settings_->value("library/restrict").toString()), std8(excludedTypes()));
    try {
        statistics_ = std::make_unique<library::StatisticsStore>((fs::path(playlistsPath).parent_path() / "statistics.db").string());
        core::statistics().load(statistics_->load());
    } catch (const std::exception& e) {
        statistics_.reset();
        core::statistics().load({});
        report("Playback statistics are not kept: " + qt(e.what()));
    }
    storePool_.setMaxThreadCount(1);
    statisticsPool_.setMaxThreadCount(1);
    counted_.setSingleShot(true);
    counted_.setInterval(200);
    connect(&counted_, &QTimer::timeout, this, [this] {
        // During a scan, the library may not have what was just written into tags, which playlists do. They follow at its end
        if (loaded_ && !scanning() && std::any_of(lists_.all().begin(), lists_.all().end(), [](auto& p) { return p.automatic() && core::usesStatistics(p.query); })) {
            refreshLists();
            edited();
        }
        emit statisticsChanged();
    });
    lists_.load(store_.load());
    unusedFolder_ = (fs::path(playlistsPath).parent_path() / "removed-entries").string();
    clearUnused(); // if the program was not ended properly
    lists_.fetch = [this](uint64_t key, std::vector<core::Item>& items) { return fetchUnused(key, items); };
    unusedTimer_.setInterval(15000);
    connect(&unusedTimer_, &QTimer::timeout, this, [this] { storeUnused(std::chrono::seconds(60)); });
    unusedTimer_.start();
    if (lists_.all().empty()) lists_.create("Default");
    active_ = settings_->value("playlist").toULongLong();
    if (!lists_.find(active_)) active_ = lists_.all()[0].id;
    lists_.order = core::Order(std::clamp(settings_->value("order", 0).toInt(), 0, 6));
    volume_ = std::clamp(settings_->value("volume", 0).toDouble(), -100.0, 0.0);
    pool_.setMaxThreadCount(4);
    componentPool_.setMaxThreadCount(4);
    chainPool_.setMaxThreadCount(1); // each chain takes over what the one before has
    windowPool_.setMaxThreadCount(1000);
    resting_.setSingleShot(true);
    resting_.setInterval(60000);
    connect(&resting_, &QTimer::timeout, this, [this] { dropCommanders(); });
    connect(this, &Controller::libraryChanged, this, &Controller::tellLibrary);
    tellPool_.setMaxThreadCount(1);
    tell_.setSingleShot(true);
    connect(&tell_, &QTimer::timeout, this, &Controller::tellFollowers);
    emptied_.setSingleShot(true);
    emptied_.setInterval(1000);
    connect(&emptied_, &QTimer::timeout, this, &Controller::giveBackMemory);
    share_.setSingleShot(true);
    share_.setInterval(1000); // it may send them in many parts
    connect(&share_, &QTimer::timeout, this, [this] {
        inserted_ = 0;
        refreshLists();
        edited();
    });
    connect(this, &Controller::stateChanged, this, &Hearing::playingChanged);
    for (auto changed : {&Controller::listsChanged, &Controller::activeChanged, &Controller::trackChanged, &Controller::songChanged, &Controller::stateChanged}) connect(this, changed, &tell_, qOverload<>(&QTimer::start));
    connect(this, &Controller::positionChanged, this, &Controller::followPlayback);
    stopAfter_ = settings_->value("stop_after_current", false).toBool();
    dop_ = settings_->value("dop", false).toBool();
    dopOnly_ = settings_->value("dop_only", false).toBool();
    log(QString(APP_NAME " " APP_VERSION ", Qt %1, %2, %3").arg(qVersion(), QGuiApplication::platformName(), QSysInfo::prettyProductName()));
    moveProxyPassword();
    applyAdvanced();
    applyFfmpeg();
    connect(&secrets_, &Secrets::removed, this, [this](const SecretKey& key) {
        if (!proxyPassword_ || key != proxy().key()) return;
        proxyPassword_.reset();
        applyNetwork();
        emit proxyChanged();
    });
    findProxyPassword();
    qApp->installEventFilter(this);
    showColours();
    connect(qApp, &QGuiApplication::focusWindowChanged, this, &Controller::showScreen);
    away_.setSingleShot(true);
    away_.setInterval(200); // between two of ours there may be none for a moment
    connect(&away_, &QTimer::timeout, this, [this] { screen_.used = false; tellScreen(); });
    loadComponents();
    connect(&tick_, &QTimer::timeout, this, &Controller::tick);
    moved_.setSingleShot(true);
    connect(&moved_, &QTimer::timeout, this, &Controller::chooseNext);
    save_.setSingleShot(true);
    save_.setInterval(3000);
    connect(&save_, &QTimer::timeout, this, [this] {
        saveSettings();
        // A large playlist takes a third of a second or more to write, for which nothing here may wait
        storePool_.start([this, lists = lists_.all()] {
            if (const QString problem = store(lists); !problem.isEmpty()) QMetaObject::invokeMethod(this, [this, problem] { report(problem); });
        });
    });
    loadLibrary();
    fill_.setSingleShot(true);
    connect(&fill_, &QTimer::timeout, this, &Controller::fill);
    readPool_.setMaxThreadCount(8);
    std::vector<Unread> left; // from last time
    for (auto& p : lists_.all()) for (auto& i : p.items) if (i.track->info.empty() && !i.track->modified && !audio::isAddress(i.track->path)) left.push_back({i.track, true, i.track->subsong() > 0});
    read(left);
}

Controller::~Controller() {
    keepPlace();
    left_.stop();
    leaving_.reset();
    quit_ = true;
    watcher_.reset();
    player_.reset();
    ++chainVersion_;
    chainPool_.clear();
    chainPool_.waitForDone();
    if (chain_) chain_->closeAllBut(nullptr); // its windows would be waited for
    if (built_) built_->closeAllBut(nullptr);
    closeWindows();
    readPool_.clear();
    windowPool_.waitForDone();
    componentPool_.waitForDone();
    pool_.waitForDone();
    readPool_.waitForDone();
    webPool_.waitForDone();
    statisticsPool_.waitForDone();
    save();
    clearUnused();
}

void Controller::later(std::function<void()> work) { pool_.start(std::move(work)); }

QString withoutSecrets(const QString& text) {
    static const QRegularExpression address(R"(\b[A-Za-z][\w+.-]*://\S+)"), login("(://)[^/?#]*@"), value("([?&;][^=&;#]*=)[^&;#]*");
    QString out;
    qsizetype done = 0;
    for (auto i = address.globalMatch(text); i.hasNext();) {
        const auto m = i.next();
        out += QStringView(text).mid(done, m.capturedStart() - done);
        out += m.captured().replace(login, "\\1...@").replace(value, "\\1...");
        done = m.capturedEnd();
    }
    return out += QStringView(text).mid(done);
}
void Controller::log(const QString& text) {
    console_.append(QDateTime::currentDateTime().toString("HH:mm:ss.zzz  ") + withoutSecrets(text));
    if (console_.size() > kConsole) console_.removeFirst();
    emit logged(console_.back());
}
void Controller::report(const QString& text) {
    messages_.append(QDateTime::currentDateTime().toString("HH:mm:ss  ") + withoutSecrets(text));
    if (messages_.size() > 1000) messages_.removeFirst();
    log(text);
    emit message(withoutSecrets(text));
}

// What changed since the last look, a few times a second
void Controller::logPlayback(const audio::Player::Status& before) {
    if (status_.state == State::Stopped) return;
    if (!status_.output.empty()) {
        const auto& i = status_.info;
        const QString sound = QString("%1, decoded by %2; output: %3, %4").arg(i.codec.empty() ? "Unknown format" : qt(i.codec), i.component.empty() ? "the player" : qt(i.component), qt(status_.output),
            status_.bitPerfect ? QString("bit-perfect") : "not bit-perfect" + (status_.why.empty() ? QString() : " (" + qt(status_.why) + ")"));
        if (std::exchange(sound_, sound) != sound) log(sound);
    }
    if (status_.underruns > before.underruns) log(QString("The output ran out of sound, %1 times so far. Read ahead: %2 s").arg(status_.underruns).arg(status_.buffered, 0, 'f', 1));
    if (status_.lost != before.lost) log(status_.lost.empty() ? QString("Connected again") : "The connection was lost, trying again: " + qt(status_.lost));
    if (std::exchange(buffering_, status_.buffering) != status_.buffering) {
        if (buffering_) { waited_.start(); log("Waiting for the server"); }
        else log(QString("The server goes on, after %1 s").arg(double(waited_.elapsed()) / 1000, 0, 'f', 1));
    }
    if (chain_)
        if (const QString e = qt(chain_->lastError()); std::exchange(chainError_, e) != e && !e.isEmpty()) log("DSPs: " + e);
}

QString Controller::store(const std::vector<core::Playlist>& lists) {
    try { store_.save(lists); return ""; }
    catch (const std::exception& e) { return "Cannot save the playlists: " + qt(e.what()); }
}

// Removed playlists and what can be undone in others go to disk after a while if they are large, as they may take a lot of memory.
// They are gone with the program
static constexpr size_t kLargeUnused = 5000; // entries
std::string Controller::unusedFile(uint64_t key) const { return (fs::path(unusedFolder_) / (std::to_string(key) + ".db")).string(); }
void Controller::clearUnused() {
    std::error_code error;
    for (fs::directory_iterator i(unusedFolder_, error), end; !error && i != end; i.increment(error))
        if (const std::string name = i->path().filename().string(); name.find(".db") != name.npos) { std::error_code one; fs::remove(i->path(), one); }
    fs::remove(unusedFolder_, error); // if there is nothing else in it
}
void Controller::forgetUnused(uint64_t key) {
    storePool_.start([file = unusedFile(key)] { std::error_code error; for (const char* end : {"", "-wal", "-shm"}) fs::remove(file + end, error); });
}
void Controller::storeUnused(std::chrono::seconds age) {
    const auto away = lists_.away();
    for (const uint64_t key : std::exchange(unusedFiles_, away)) if (!away.count(key)) forgetUnused(key); // needed again, or too long ago
    if (unread()) return;
    for (const uint64_t key : lists_.unused(kLargeUnused, age)) {
        auto list = lists_.leave(key);
        if (!list) continue;
        unusedFiles_.insert(key);
        storePool_.start([this, key, file = unusedFile(key), list = std::move(list)]() mutable {
            QString problem;
            try { library::PlaylistStore(file).save(*list); }
            catch (const std::exception& e) { problem = qt(e.what()); }
            list.reset();
            QMetaObject::invokeMethod(this, [this, key, problem] {
                if (!problem.isEmpty()) {
                    log("Removed entries stay in memory: " + problem);
                    unusedTimer_.stop(); // it would go wrong again
                    forgetUnused(key);
                }
                later([this, old = lists_.left(key, problem.isEmpty())]() mutable {
                    old.reset();
                    QMetaObject::invokeMethod(this, &Controller::giveBackMemory);
                });
            });
        });
    }
}
bool Controller::fetchUnused(uint64_t key, std::vector<core::Item>& items) {
    try {
        auto stored = library::PlaylistStore(unusedFile(key)).load();
        if (stored.empty()) throw std::runtime_error("it is not in " + unusedFile(key));
        items = std::move(stored[0].items);
        return true;
    } catch (const std::exception& e) {
        report("Cannot bring the entries back: " + qt(e.what()));
        return false;
    }
}

void Controller::save() {
    save_.stop();
    saveSettings();
    storePool_.waitForDone();
    if (const QString problem = store(lists_.all()); !problem.isEmpty()) report(problem);
}
void Controller::saveSettings() {
    settings_->setValue("playlist", qulonglong(active_));
    settings_->setValue("order", int(lists_.order));
    settings_->setValue("volume", volume_);
}

// Playlists

void Controller::setActive(uint64_t list) {
    if (list == active_ || !lists_.find(list)) return;
    active_ = list;
    cursor_ = 0;
    emit activeChanged();
}

void Controller::setCursor(size_t index) {
    cursor_ = index;
    const core::Playlist* p = lists_.find(active_);
    if (!p || index >= p->items.size()) return;
    const std::pair now{active_, p->items[index].id};
    if (std::exchange(at_, now) == now) return; // shown anew, not moved
    const auto playing = lists_.playing();
    const auto before = std::exchange(wanted_, now == std::pair{playing.list, playing.item} ? std::pair<uint64_t, uint64_t>{} : now);
    if (before != wanted_ && settings_->value("playback_follows_cursor", false).toBool()) moved_.start(150);
}

core::Playlists::Choice Controller::choose(bool byUser) {
    if (lists_.queue().empty() && settings_->value("playback_follows_cursor", false).toBool())
        if (const core::Playlist* p = lists_.find(wanted_.first))
            for (auto& i : p->items) if (i.id == wanted_.second) return {p->id, i.id, i.track, false};
    return lists_.choose(byUser);
}

void Controller::edited() {
    if (lists_.cameBack() && loaded_ && !scanning()) refreshLists(); // the library may have changed. Otherwise that is still to come
    if (lists_.all().empty()) lists_.create("Default");
    const bool gone = !lists_.find(active_);
    if (gone) active_ = lists_.all()[0].id;
    emit listsChanged();
    if (gone) emit activeChanged();
    if (playing_) chooseNext();
    save_.start();
    size_t entries = 0;
    for (auto& p : lists_.all()) entries += p.items.size();
    if (std::exchange(entries_, entries) > entries + 10000) emptied_.start();
}

QString Controller::fileTypes() {
    QStringList all;
    for (auto& e : library::audioExtensions()) all.append("*." + qt(e));
    return "Audio and playlists (" + all.join(' ') + " *.m3u *.m3u8 *.pls *.fpl);;All files (*)";
}

void Controller::addFiles(const QStringList& paths, uint64_t list, size_t at) {
    const core::Playlist* target = lists_.find(list);
    const uint64_t before = target && at < target->items.size() ? target->items[at].id : 0; // where it goes even if the list changes
    find(paths, [this, list, before](auto& tracks, auto& unread) {
        const core::Playlist* p = lists_.find(list);
        if (!p) return;
        const auto at = std::find_if(p->items.begin(), p->items.end(), [&](auto& i) { return i.id == before; });
        if (!lists_.insert(list, size_t(at - p->items.begin()), tracks)) return report("This playlist fills itself and cannot be changed");
        edited();
        read(unread);
    });
}
uint64_t Controller::listNamed(const QString& name) {
    const std::string wanted = std8(name);
    for (auto& p : lists_.all()) if (p.name == wanted && !p.automatic()) return p.id;
    return lists_.create(wanted);
}
bool Controller::openFromOutside(const QStringList& paths) {
    const QString how = settings_->value("shell/open").toString();
    if (paths.isEmpty()) return false;
    if (how == "replace") return openFiles(paths), true;
    if (how == "add") return addFiles(paths, active_, SIZE_MAX), false;
    const QString name = settings_->value("shell/playlist").toString();
    return openFiles(paths, name.isEmpty() ? kOpened : name), true;
}
void Controller::openFiles(const QStringList& paths, const QString& name) {
    find(paths, [this, name, active = active_](auto& tracks, auto& unread) {
        if (tracks.empty()) return; // as with a folder without music
        const uint64_t list = name.isEmpty() ? active : listNamed(name);
        if (!lists_.find(list)) return;
        if (!lists_.replace(list, tracks)) return report("This playlist fills itself and cannot be changed");
        edited();
        if (!name.isEmpty()) setActive(list);
        playItem(list, 0);
        read(unread);
    });
}

// Whether some component may play it, going by its name. Pictures and texts often lie beside music and are dropped with it
static bool mayBeAudio(const std::string& path) {
    if (audio::isAddress(path)) return false;
    if (library::isAudioFile(path)) return true;
    if (fs::path(path).extension().empty()) return false;
    const auto kinds = QMimeDatabase().mimeTypesForFileName(QFileInfo(qt(path)).fileName()); // some endings have several
    return kinds.isEmpty() || !std::all_of(kinds.begin(), kinds.end(), [](auto& k) { return k.name().startsWith("image/") || k.name() == "application/pdf" || k.inherits("text/plain"); });
}
void Controller::find(const QStringList& paths, std::function<void(const std::vector<TrackRef>&, const std::vector<Unread>&)> found) {
    if (paths.isEmpty()) return;
    std::vector<std::string> files;
    bool slow = false; // waits for servers
    for (auto& p : paths) {
        files.push_back(core::normalAddress(std8(p)));
        slow |= audio::isAddress(files.back());
    }
    (slow ? readPool_ : pool_).start([this, files, found = std::move(found)] {
        // Known tracks need no reading, and the others are read after they are shown.
        const auto known = library_.tracks();
        std::unordered_multimap<std::string, size_t> where;
        for (size_t i = 0; i < known->size(); ++i) where.emplace(((*known)[i].sheet().empty() ? (*known)[i].path : (*known)[i].sheet()).str(), i);
        std::vector<TrackRef> tracks;
        std::vector<Unread> unread;
        std::set<const Track*> chosen; // by a playlist file, which knows what it wants
        QStringList problems;
        std::map<std::string, std::vector<Track>> sheets; // as each of their tracks may be listed
        const auto placeholder = [&](Track t, bool keep, bool one) {
            tracks.push_back(std::make_shared<const Track>(std::move(t)));
            unread.push_back({tracks.back(), keep || mayBeAudio(tracks.back()->path), one, !keep});
        };
        // listed: what a playlist file says of it. one: that is one track, even if there are several in the file
        const auto addFile = [&](const std::string& path, const Track* listed, bool one = false) {
            const auto wanted = [&](const std::vector<const Track*>& all) { return one ? core::choose(all, *listed) : nullptr; };
            const std::string extension = core::lower(fs::path(path).extension().string());
            if (const auto [from, to] = where.equal_range(path); from != to) {
                std::vector<size_t> all;
                for (auto i = from; i != to; ++i) all.push_back(i->second);
                std::sort(all.begin(), all.end());
                std::vector<const Track*> inFile;
                for (const size_t i : all) inFile.push_back(&(*known)[i]);
                if (const Track* t = wanted(inFile)) inFile = {t};
                for (const Track* t : inFile) tracks.push_back({known, t});
            } else if (extension == ".cue") {
                auto i = sheets.find(path);
                if (i == sheets.end()) i = sheets.emplace(path, readTracks(path)).first;
                std::vector<const Track*> inFile;
                for (auto& t : i->second) inFile.push_back(&t);
                if (const Track* t = wanted(inFile)) inFile = {t};
                for (const Track* t : inFile) tracks.push_back(std::make_shared<const Track>(*t));
            } else {
                Track t = listed ? *listed : Track{};
                t.path = path;
                if (audio::isStream(path) && t.has("title")) return tracks.push_back(std::make_shared<const Track>(std::move(t))); // a long list of stations is not to connect to all
                placeholder(std::move(t), listed, one);
            }
        };
        const std::function<void(const std::string&)> addFolder = [&](const std::string& path) {
            // What the folder's list already tells is not asked again, as each question is slow on a network
            std::vector<std::pair<std::string, bool>> inside; // and whether it is a folder
            for (auto& e : fs::directory_iterator(path)) {
                if (e.path().filename().string()[0] == '.') continue;
                std::error_code error;
                const std::string p = e.path().string();
                const bool folder = !library::isAudioFile(p) && e.is_directory(error);
                if (folder || library::isAudioFile(p)) inside.emplace_back(p, folder);
            }
            std::sort(inside.begin(), inside.end(), [](auto& a, auto& b) { return core::compareNatural(a.first, b.first) < 0; });
            for (auto& [p, folder] : inside) {
                if (quit_) return;
                try { if (folder) addFolder(p); else addFile(p, nullptr); }
                catch (const std::exception& e) { problems.append(qt(e.what())); }
            }
        };
        const auto exists = [](const std::string& p) { std::error_code error; return fs::exists(p, error); };
        const auto addAll = [&](const std::vector<Track>& listed, const std::string& from = {}) { // from: the playlist file, if it is one
            const size_t first = tracks.size();
            const bool each = core::lower(fs::path(from).extension().string()) == ".fpl"; // lists the tracks of a file one by one
            std::optional<core::MovedFiles> moved;
            for (auto& t : listed) {
                if (quit_) return;
                try {
                    std::string path = t.path;
                    if (!from.empty() && !where.count(path) && (core::isWindowsPath(path) || (path[0] == '/' && !exists(path)))) {
                        if (!moved) moved.emplace(*known, fs::absolute(from).parent_path().lexically_normal().string(), exists);
                        if (const std::string here = moved->find(t); !here.empty()) path = here;
                    }
                    addFile(path, &t, each);
                }
                catch (const std::exception&) { tracks.push_back(std::make_shared<const Track>(t)); } // shown even if missing
            }
            for (size_t i = first; i < tracks.size(); ++i) chosen.insert(tracks[i].get());
        };
        for (auto& f : files) {
            if (audio::isStream(f)) {
                Track t;
                t.path = f;
                try {
                    awaitProxy();
                    if (const std::string text = audio::fetchPlaylist(f, [this] { return bool(quit_); }); !text.empty()) {
                        const auto all = core::readWebPlaylist(text, f);
                        if (all.empty()) throw std::runtime_error("There is nothing to play in " + f);
                        addAll(all);
                    } else addFile(f, &t);
                } catch (const std::exception& e) { problems.append(qt(e.what())); }
                continue;
            }
            const QUrl address = f.find("://") != f.npos ? QUrl(qt(f)) : QUrl();
            std::string path = address.isValid() ? std8(localPath(address)) : std8(lasting(qt(f)));
            if (path.empty() && decoders()->plays(f)) path = f; // only a component knows what it is
            const std::string extension = core::lower(fs::path(path).extension().string());
            try {
                if (path.empty()) throw std::runtime_error("Not reachable as a file: " + std8(address.toDisplayString()) + ". Network shares have to be mounted, which file managers do if gvfs-fuse (GNOME) or kio-fuse (KDE) is installed.");
                if (audio::isAddress(path)) { addFile(path, nullptr); continue; }
                if (const QString why = whyNotLasting(qt(path)); !why.isEmpty()) problems.append(why);
                bringBack(qt(path), [this] { return bool(quit_); });
                const auto status = fs::status(path);
                if (!fs::exists(status)) throw std::runtime_error("There is no file " + path);
                if (fs::is_directory(status)) addFolder(path);
                else if (extension == ".m3u" || extension == ".m3u8" || extension == ".pls" || extension == ".fpl") addAll(core::readPlaylistFile(path), path);
                else addFile(path, nullptr);
            } catch (const std::exception& e) { problems.append(qt(e.what())); }
        }
        std::vector<const Track*> each; // a folder may hold a cue sheet and the file it divides
        for (auto& t : tracks) if (!chosen.count(t.get())) each.push_back(t.get());
        const auto doubles = library::findDoubles(each);
        std::set<const Track*> out;
        for (size_t i = 0; i < each.size(); ++i) if (doubles[i]) out.insert(each[i]);
        std::erase_if(tracks, [&](auto& t) { return out.count(t.get()); });
        std::erase_if(unread, [&](auto& u) { return out.count(u.track.get()); });
        QMetaObject::invokeMethod(this, [this, tracks, unread, problems, found] {
            for (auto& p : problems) report(p);
            if (!tracks.empty()) found(tracks, unread);
        });
    });
}

void Controller::gather(const QStringList& paths, std::function<void(const std::vector<TrackRef>&)> found) {
    find(paths, [this, found = std::move(found)](auto& tracks, auto& unread) {
        if (unread.empty()) return found(tracks);
        readPool_.start([this, tracks, unread, found] {
            std::vector<TrackRef> all;
            QStringList problems;
            for (auto& t : tracks) {
                const auto u = std::find_if(unread.begin(), unread.end(), [&](auto& x) { return x.track == t; });
                if (u == unread.end()) { all.push_back(t); continue; }
                if (quit_) return;
                try {
                    const auto read = readTracks(t->path);
                    std::vector<const Track*> inFile;
                    for (auto& r : read) inFile.push_back(&r);
                    if (const Track* one = u->one ? core::choose(inFile, *t) : nullptr) inFile = {one};
                    for (const Track* r : inFile) all.push_back(std::make_shared<const Track>(*r));
                } catch (const std::exception& e) { problems.append(qt(e.what())); }
            }
            QMetaObject::invokeMethod(this, [this, all, problems, found] {
                for (auto& p : problems) report(p);
                if (!all.empty()) found(all);
            });
        });
    });
}

// Several at a time, as most of it is waiting. What is found shows up a few times a second.
void Controller::read(const std::vector<Unread>& tracks) {
    unread_ += tracks.size();
    for (auto& u : tracks)
        readPool_.start([this, u] {
            if (quit_) return;
            std::vector<TrackRef> found;
            QString problem;
            try {
                const auto all = readTracks(u.track->path);
                std::vector<const Track*> inFile;
                for (auto& t : all) inFile.push_back(&t);
                if (const Track* t = u.one ? core::choose(inFile, *u.track) : nullptr) inFile = {t};
                for (const Track* t : inFile) found.push_back(std::make_shared<const Track>(*t));
            }
            catch (const std::exception& e) { problem = qt(e.what()); }
            if (found.empty() && u.keep) {
                Track t = *u.track;
                if (std::error_code error; library::isReadable(t.path)) { // not to be tried again at each start
                    t.size = int64_t(fs::file_size(t.path.str(), error));
                    t.modified = std::max<int64_t>(1, QFileInfo(qt(t.path)).lastModified().toSecsSinceEpoch());
                }
                found.push_back(std::make_shared<const Track>(std::move(t)));
            }
            if (!problem.isEmpty() && u.keep && u.tell && !library::isAudioFile(u.track->path)) problem = "Nothing here plays " + QFileInfo(qt(u.track->path)).fileName() + " yet. It stays in the playlist, for when a component does (" + problem + ")";
            std::lock_guard lock(readMutex_);
            if (!problem.isEmpty() && (!u.keep || u.tell || audio::isAddress(u.track->path))) readProblems_.append(problem);
            read_.emplace(u.track.get(), std::move(found));
            readFrom_.push_back(u.track);
            if (readFrom_.size() == 1) QMetaObject::invokeMethod(this, [this] { if (!fill_.isActive()) fill_.start(); });
        });
}

// A decoder may have been installed or set up since
void Controller::readAgain() {
    if (track_ && track_->info.empty() && !audio::isAddress(track_->path)) read({{track_, true, track_->subsong() > 0}});
}

void Controller::fill() {
    QElapsedTimer clock;
    clock.start();
    decltype(read_) now;
    decltype(readFrom_) from;
    QStringList problems;
    {
        std::lock_guard lock(readMutex_);
        now.swap(read_);
        from.swap(readFrom_);
        problems.swap(readProblems_);
    }
    unread_ -= from.size();
    for (auto& p : problems) report(p);
    lists_.fill(now);
    const auto newer = [&](TrackRef& t) { const auto i = now.find(t.get()); return i != now.end() && !i->second.empty() && i->second[0] != t && (t = i->second[0], true); };
    newer(choice_.track);
    if (pending_) newer(pending_->track);
    if (newer(track_)) { hear(); emit trackChanged(); }
    edited();
    fill_.setInterval(std::max(200, int(clock.elapsed()) * 5)); // a long playlist takes a while to show
}

// Library

static QJsonArray strings(const std::vector<std::string>& v) { QJsonArray a; for (auto& s : v) a.append(qt(s)); return a; }
static std::vector<std::string> strings(const QJsonValue& v) { std::vector<std::string> out; for (auto s : v.toArray()) out.push_back(std8(s.toString())); return out; }

void Controller::loadLibrary() {
    if (const auto left = QJsonDocument::fromJson(settings_->value("library/unfinished").toByteArray()).object(); !left.isEmpty()) {
        nextScan_ = Scope{left["all"].toBool(), strings(left["folders"]), strings(left["files"])};
    }
    later([this] {
        QString problem;
        try { library_.load(); }
        catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, problem] {
            if (!problem.isEmpty()) report("Cannot read the library: " + problem);
            loaded_ = true;
            if (problem.isEmpty()) refreshLists();
            emit libraryGrew();
            emit listsChanged();
            if (nextScan_) scan(*std::exchange(nextScan_, {}));
        });
    });
}

std::vector<TrackRef*> Controller::ownTracks() {
    std::vector<TrackRef*> ours{&track_, &choice_.track};
    if (pending_) ours.push_back(&pending_->track);
    for (auto& t : selection_) ours.push_back(&t);
    return ours;
}
void Controller::refreshLists() {
    const TrackRef before = track_;
    lists_.refresh(library_.tracks(), int64_t(time(nullptr)), ownTracks());
    if (before && !(before->tags == track_->tags)) { hear(); emit tagsChanged(); } // by another program
    giveBackMemory();
}

void Controller::giveBackMemory() {
#ifdef __GLIBC__
    later([] { malloc_trim(0); }); // otherwise what a scan took stays with the program
#endif
}

void Controller::watchFolders() {
    ++watchVersion_;
    watcher_.reset();
    watch_ = true;
}

std::string Controller::readers(const std::string& path) const {
    if (library::isNativeAudioFile(path)) return APP_VERSION;
    std::lock_guard lock(decodersMutex_);
    return run_ + decoderNames_; // a component may fail for reasons that pass
}

void Controller::showFolders() {
    refreshLists();
    emit libraryChanged();
    edited();
}
void Controller::setFileTypes(const QString& restrict, const QString& exclude) {
    settings_->setValue("library/restrict", restrict);
    if (exclude == kExcluded) settings_->remove("library/exclude");
    else settings_->setValue("library/exclude", exclude); // also if it is empty: then sheets are wanted
    library_.setTypes(std8(restrict), std8(exclude));
    later([this] { // what is left out goes before the scan, which may take long
        QString problem;
        try { library_.load(); } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, problem] { if (!problem.isEmpty()) report(problem); showFolders(); });
    });
    rescan();
}
void Controller::rescan(const Scope& scope) {
    if (loaded_ && !scanning_) return scan(scope);
    join(nextScan_, scope);
    rememberScan();
}

void Controller::join(std::optional<Scope>& scope, const Scope& more) {
    if (!scope) { scope = more; return; }
    scope->all |= more.all;
    const auto add = [](auto& to, auto& from) { for (auto& f : from) if (std::find(to.begin(), to.end(), f) == to.end()) to.push_back(f); };
    add(scope->folders, more.folders);
    add(scope->files, more.files);
}

void Controller::rememberScan() {
    auto left = thisScan_;
    if (nextScan_) join(left, *nextScan_);
    if (!left) return settings_->remove("library/unfinished");
    settings_->setValue("library/unfinished", QJsonDocument(QJsonObject{{"all", left->all}, {"folders", strings(left->folders)}, {"files", strings(left->files)}}).toJson(QJsonDocument::Compact));
}

void Controller::scan(const Scope& scope) {
    scanning_ = true;
    scanned_.start();
    if (scope.all) log(QString("Media library: looking through %1 folders").arg(library_.folders().size()));
    else {
        QStringList where;
        for (auto* part : {&scope.folders, &scope.files}) for (auto& p : *part) if (where.size() < 5) where.append(qt(p));
        if (const auto more = qsizetype(scope.folders.size() + scope.files.size()) - where.size(); more > 0) where.append(QString("and %1 more").arg(more));
        log("Media library: looking at " + where.join(", "));
    }
    thisScan_ = scope;
    rememberScan();
    const bool watch = std::exchange(watch_, false) && automatic();
    later([this, scope, watch, version = watchVersion_, offers = offers_] {
        for (auto& f : scope.all ? library_.folders() : scope.folders) bringBack(qt(f), [this] { return bool(quit_); });
        if (watch) { // before the scan, so that nothing falls between
            std::vector<std::string> local; // the system does not tell of changes that others make on a network
            for (auto& f : library_.folders()) if (!library::isAddress(f) && !library::onNetwork(f)) local.push_back(f);
            std::shared_ptr<library::Watcher> watcher;
            QString problem;
            try {
                if (!local.empty()) watcher = std::make_shared<library::Watcher>(local, [this, local] { QMetaObject::invokeMethod(this, [this, local] { rescan({false, local, {}}); }); }, 2000, &quit_);
                if (watcher && !watcher->complete()) problem = "Too many folders to watch them all; raise fs.inotify.max_user_watches";
            } catch (const std::exception& e) { problem = qt(e.what()); }
            QMetaObject::invokeMethod(this, [this, watcher = std::move(watcher), problem, version] {
                if (!problem.isEmpty()) report(problem);
                if (version == watchVersion_) watcher_ = watcher;
            });
        }
        std::atomic<qint64> told{0};
        const auto due = [&told] { // a few times a second
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            qint64 last = told;
            return now - last > 200 && told.compare_exchange_strong(last, now);
        };
        library::ScanOptions options;
        options.all = scope.all;
        options.folders = scope.folders;
        options.files = scope.files;
        options.readers = [this](const std::string& path) { return readers(path); };
        options.listEach = [&](const std::string& address, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& looking) {
            listFolderEach(offers, address, take, looking);
        };
        options.looking = [&](size_t found) { if (due()) QMetaObject::invokeMethod(this, [this, found] { emit scanProgress(found, 0); }); };
        options.partly = [this] { QMetaObject::invokeMethod(this, [this] { emit libraryGrew(); }); };
        library::ScanResult r;
        QString problem;
        try {
            r = library_.scan([this](const std::string& path) { return readTracks(path); }, [&](size_t done, size_t total) {
                if (due()) QMetaObject::invokeMethod(this, [this, done, total] { emit scanProgress(done, total); });
            }, &quit_, options);
        } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, r, problem] {
            scanning_ = false;
            thisScan_.reset();
            rememberScan();
            if (!problem.isEmpty()) report(problem);
            else log(QString("Media library: %1 added, %2 updated, %3 removed, %4 unchanged, in %5 s").arg(r.added).arg(r.updated).arg(r.removed).arg(r.unchanged).arg(double(scanned_.elapsed()) / 1000, 0, 'f', 1));
            constexpr size_t kShown = 50;
            for (size_t i = 0; i < std::min(kShown, r.errors.size()); ++i) report("Skipped " + qt(r.errors[i]));
            if (r.errors.size() > kShown) report(QString("Skipped %1 more files").arg(r.errors.size() - kShown));
            emit scanProgress(0, 0);
            if (r.added || r.updated || r.removed || r.returned) {
                const auto folders = library_.folders();
                if (std::any_of(folders.begin(), folders.end(), library::isAddress)) { // components noted what they listed; those that run have older notes
                    renewDecoders();
                    for (auto& [component, l] : listeners_) l.renew = true;
                }
                refreshLists();
                emit libraryChanged();
                edited();
            }
            giveBackMemory();
            if (nextScan_) scan(*std::exchange(nextScan_, {}));
        });
    });
}

std::vector<Track> Controller::changeNow(const Track& t, const std::function<void(const std::string&)>& change) const {
    if (!t.sheet().empty() || t.start() > 0 || t.end() > 0) throw library::Error("tags of cue sheet tracks cannot be edited: " + t.path);
    change(t.path);
    auto fresh = readTracks(t.path);
    for (auto& f : fresh) {
        f.added = t.added;
        if (f.subsong() == t.subsong()) keep(core::statistics().retagged(t, f));
    }
    return fresh;
}
void Controller::tagsWritten(const std::vector<Track>& fresh) {
    if (fresh.empty()) return;
    std::set<std::string> files;
    for (auto& t : fresh) files.insert(t.path);
    lists_.update(fresh, ownTracks());
    hear();
    emit tagsChanged();
    edited();
    rescan({false, {}, {files.begin(), files.end()}});
}
void Controller::writeTags(const std::vector<Track>& tracks, const TagChanges& changes) {
    std::vector<std::pair<Track, TagChanges>> work;
    for (auto& t : tracks) work.push_back({t, changes});
    writeEach(std::move(work));
}
void Controller::writeEach(std::vector<std::pair<Track, TagChanges>> work, std::vector<library::PictureChange> pictures, std::function<void(bool)> after) {
    const bool tags = std::any_of(work.begin(), work.end(), [](auto& w) { return !w.second.empty(); });
    later([this, work = std::move(work), pictures = std::move(pictures), after = std::move(after), step = history_.begin(tags ? "Edit tags" : "Change pictures")]() mutable {
        std::vector<Track> fresh;
        QStringList problems, afar;
        std::set<std::string> done;
        for (auto& [track, changes] : work) {
            const Track& t = track;
            if (!done.insert(t.path).second) continue;
            if (audio::isAddress(t.path)) { afar.append(qt(t.path)); continue; }
            const auto write = [&](const std::string& path) {
                if (!pictures.empty()) library::writePictures(path, library::changed(library::readPictures(path), pictures)); // first, as not every kind of file has room for them
                if (!changes.empty()) library::writeTags(path, changes);
            };
            try { step->change(t, [&] { for (auto& again : changeNow(t, write)) fresh.push_back(std::move(again)); }, !pictures.empty()); }
            catch (const std::exception& e) { problems.append(qt(e.what())); }
        }
        if (!step->problem().empty()) problems.append(qt(step->problem()));
        if (!afar.isEmpty()) problems.append("Not changed, as it is no file here but on a server: " + afar[0] + (afar.size() > 1 ? QString(" and %1 more").arg(afar.size() - 1) : ""));
        step.reset();
        QMetaObject::invokeMethod(this, [this, fresh, problems, after = std::move(after), shown = !pictures.empty()] {
            for (auto& p : problems) report(p);
            tagsWritten(fresh);
            if (shown) emit artworkChanged();
            if (after) after(problems.isEmpty());
        });
    });
}

void Controller::keep(const core::Statistics::Entries& changed) const {
    if (!statistics_ || changed.empty()) return;
    try { statistics_->save(changed); }
    catch (const std::exception& e) {
        QMetaObject::invokeMethod(const_cast<Controller*>(this), [self = const_cast<Controller*>(this), text = qt(e.what())] { self->report("Cannot save the playback statistics: " + text); });
    }
}
void Controller::changeStatistics(const std::vector<TrackRef>& tracks, const std::function<void(core::Statistic&, const Track&)>& change) {
    core::Statistics::Entries changed;
    std::set<std::string> done; // the same track may be there twice
    for (auto& t : tracks) {
        if (!t || !done.insert(core::Statistics::key(*t)).second) continue;
        auto s = core::statistics().get(*t);
        change(s, *t);
        changed.merge(core::statistics().set(*t, s));
    }
    if (changed.empty()) return;
    statisticsPool_.start([this, changed] { keep(changed); });
    counted_.start();
}

void Controller::filesMoved(const std::map<std::string, std::string>& paths) {
    if (auto changed = core::statistics().moved(paths); !changed.empty()) statisticsPool_.start([this, changed = std::move(changed)] { keep(changed); });
    lists_.moved(paths);
    edited();
    later([this, paths] {
        try { if (!paths.empty()) library_.moved(paths); }
        catch (const std::exception& e) { QMetaObject::invokeMethod(this, [this, text = qt(e.what())] { report(text); }); }
        QMetaObject::invokeMethod(this, [this] {
            if (automatic() && !library_.folders().empty()) rescan();
            else emit libraryChanged();
        });
    });
}

// Components

static QByteArray base64(const bridge::Bytes& b) { return QByteArray(reinterpret_cast<const char*>(b.data()), qsizetype(b.size())).toBase64(); }
static bridge::Bytes bytes(const QJsonValue& v) { const QByteArray b = QByteArray::fromBase64(v.toString().toLatin1()); return {b.begin(), b.end()}; }
static qint64 stamp(const components::Component& c) { // another one if the file was replaced
    const qint64 date = QFileInfo(qt(c.path)).lastModified().toMSecsSinceEpoch();
    if (date > 1000) return date;
    // All files of a Flatpak are from 1970, also after an update
    static QHash<QString, qint64> known; // what comes with the player stays as it is while it runs
    auto i = known.find(qt(c.path));
    if (i == known.end()) {
        QFile file(qt(c.path));
        const QByteArray all = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        i = known.insert(qt(c.path), all.size() * 65536 + qChecksum(all));
    }
    return *i;
}

static QJsonArray mainCommands(const std::vector<bridge::MainCommand>& all) {
    QJsonArray out;
    for (auto& c : all) out.append(QJsonObject{{"id", qt(c.id)}, {"name", qt(c.name)}, {"about", qt(c.about)}, {"text", qt(c.text)}, {"menu", strings(c.menu)}, {"flags", int(c.flags)}});
    return out;
}
void Controller::keepMainCommands(const components::Offer& offer) {
    QJsonArray saved = QJsonDocument::fromJson(settings_->value("components").toByteArray()).array();
    for (auto v : saved) {
        QJsonObject o = v.toObject();
        if (o["path"].toString() != qt(offer.component.path)) continue;
        o["main"] = mainCommands(offer.main);
        v = o;
    }
    settings_->setValue("components", QJsonDocument(saved).toJson(QJsonDocument::Compact));
}

void Controller::loadComponents() {
    const auto installed = componentStore_.list(nativeComponents());
    std::vector<components::Offer> known;
    const QJsonArray saved = QJsonDocument::fromJson(settings_->value("components").toByteArray()).array();
    for (auto& c : installed) {
        for (auto v : saved) {
            const QJsonObject o = v.toObject();
            if (o["path"].toString() != qt(c.path) || qint64(o["changed"].toDouble()) != stamp(c)) continue;
            components::Offer offer;
            offer.component = c;
            for (auto d : o["dsps"].toArray()) offer.dsps.push_back({c.path, std8(d.toObject()["guid"].toString()), std8(d.toObject()["name"].toString()), d.toObject()["config"].toBool(), bytes(d.toObject()["preset"])});
            offer.decoders = strings(o["decoders"]);
            offer.extensions = strings(o["extensions"]);
            for (auto v : o["versions"].toArray()) offer.versions.push_back({std8(v.toObject()["name"].toString()), std8(v.toObject()["version"].toString()), std8(v.toObject()["about"].toString())});
            for (auto v : o["visuals"].toArray()) offer.visuals.push_back({std8(v.toObject()["id"].toString()), std8(v.toObject()["name"].toString()), v.toObject()["panel"].toBool(), v.toObject()["visual"].toBool()});
            for (auto v : o["commands"].toArray()) offer.commands.push_back({std8(v.toObject()["id"].toString()), std8(v.toObject()["name"].toString()), std8(v.toObject()["about"].toString()), strings(v.toObject()["menu"]), v.toObject()["usual"].toBool(), v.toObject()["group"].toBool()});
            const auto commands = o["commands"].toArray();
            if (!o.contains("versions") || !o.contains("panels") || !o.contains("commands") || !o.contains("main") || std::any_of(commands.begin(), commands.end(), [](const auto& c) { return !c.toObject().contains("group"); })) continue; // from an older version, which did not ask
            for (auto p : o["settings"].toArray()) offer.settings.push_back(strings(p));
            for (auto v : o["main"].toArray()) offer.main.push_back({std8(v.toObject()["id"].toString()), std8(v.toObject()["name"].toString()), std8(v.toObject()["about"].toString()), std8(v.toObject()["text"].toString()), strings(v.toObject()["menu"]), uint32_t(v.toObject()["flags"].toInt())});
            offer.folder = std8(o["folder"].toString());
            offer.viewers = strings(o["viewers"]);
            offer.listens = o["listens"].toBool();
            if (c.kind == components::Kind::Native && !o.contains("described")) continue;
            for (auto v : o["described"].toArray()) offer.described.push_back({uint32_t(v.toObject()["kind"].toInt()), std8(v.toObject()["id"].toString()), std8(v.toObject()["name"].toString()), strings(v.toObject()["place"])});
            known.push_back(std::move(offer));
            break;
        }
        if (turnedOff(c) && (known.empty() || known.back().component.path != c.path)) known.emplace_back().component = c; // asked once it is on
    }
    const bool complete = known.size() == installed.size();
    offers_ = std::move(known);
    dsps_ = readDsps(QJsonDocument::fromJson(settings_->value("dsps").toByteArray()).array());
    useOffers(std::move(offers_));
    if (!complete) examineComponents();
}

void Controller::examineComponents() {
    ++examining_;
    emit componentsChanged();
    log("Asking the components what they offer");
    const QStringList off = settings_->value("components_off").toStringList();
    componentPool_.start([this, off, look = ++look_, native = nativeComponents(), before = settings_->value("components_taken_over").toStringList()] {
        const auto all = componentStore_.list(native);
        for (auto& c : all) { // the first time that a native one is used: it goes on with the settings of the version for Windows
            const QString name = qt(c.name);
            if (c.kind != components::Kind::Native || before.contains(name) || !qEnvironmentVariableIsEmpty("LUVAR_WORKER")) continue;
            components::TakenOver taken;
            QString problem;
            try { taken = components::takeOver(c.name, components::workerOptions(c.kind).settingsFolder, bridge::defaultWinePrefix()); }
            catch (const std::exception& e) { problem = qt(e.what()); }
            QMetaObject::invokeMethod(this, [this, name, taken, problem] {
                if (!problem.isEmpty()) return report(name + ": " + problem); // tried again the next time
                settings_->setValue("components_taken_over", settings_->value("components_taken_over").toStringList() << name);
                if (!taken.any) return;
                use(name);
                log(name + " has the settings of its version for Windows now");
                for (auto& line : taken.unclear) report(name + ": this folder is not known here, so set it anew: " + qt(line));
            });
        }
        std::vector<components::Component> on, left; // those that are off are not even loaded
        for (auto& c : all) (off.contains(qt(c.name)) ? left : on).push_back(c);
        auto offers = components::examine(on);
        for (auto& c : left) offers.emplace_back().component = c;
        std::sort(offers.begin(), offers.end(), [](auto& a, auto& b) { return core::compareNatural(a.component.name, b.component.name) < 0; });
        QMetaObject::invokeMethod(this, [this, look, off, offers = std::move(offers)]() mutable {
            --examining_;
            if (look != look_) { // there is a later one, which may have ended before
                if (!examining_) emit componentsChanged();
                return;
            }
            QJsonArray all;
            const QJsonArray saved = QJsonDocument::fromJson(settings_->value("components").toByteArray()).array();
            for (auto& o : offers) {
                if (off.contains(qt(o.component.name))) { // what it said before is good for when it is on again
                    for (const auto& s : saved) if (s.toObject()["path"].toString() == qt(o.component.path)) all.append(s);
                    for (auto& b : offers_) if (b.component.path == o.component.path) o.versions = b.versions;
                    continue;
                }
                if (!o.problem.empty()) {
                    report("Component " + qt(o.component.name) + ": " + qt(o.problem));
                    // What it offered before stays of use if it is still the same file, so that a DSP that is heard goes on
                    const auto before = std::find_if(offers_.begin(), offers_.end(), [&](auto& b) { return b.component.path == o.component.path && b.problem.empty(); });
                    if (before == offers_.end() || std::none_of(saved.begin(), saved.end(), [&](const auto& s) { const QJsonObject b = s.toObject(); return b["path"].toString() == qt(o.component.path) && qint64(b["changed"].toDouble()) == stamp(o.component); })) continue; // tried again next time
                    o = *before;
                }
                log(QString("Component %1 (%2): %3 DSPs, %4 decoders, %5 pages of settings, %6 library viewers, %7 visualizations and other panels, %8 commands for tracks, %9 in menus").arg(qt(o.component.name)).arg(components::nameOf(o.component.kind)).arg(o.dsps.size()).arg(o.decoders.size()).arg(o.settings.size()).arg(o.viewers.size()).arg(o.visuals.size()).arg(o.commands.size()).arg(o.main.size()));
                QJsonArray dsps;
                for (auto& d : o.dsps) dsps.append(QJsonObject{{"guid", qt(d.guid)}, {"name", qt(d.name)}, {"config", d.hasConfig}, {"preset", QString(base64(d.defaultPreset))}});
                QJsonArray versions;
                for (auto& v : o.versions) versions.append(QJsonObject{{"name", qt(v.name)}, {"version", qt(v.version)}, {"about", qt(v.about)}});
                QJsonArray visuals;
                for (auto& v : o.visuals) visuals.append(QJsonObject{{"id", qt(v.id)}, {"name", qt(v.name)}, {"panel", v.panel}, {"visual", v.visual}});
                QJsonArray commands;
                for (auto& c : o.commands) commands.append(QJsonObject{{"id", qt(c.id)}, {"name", qt(c.name)}, {"about", qt(c.about)}, {"menu", strings(c.menu)}, {"usual", c.usual}, {"group", c.group}});
                QJsonArray described;
                for (auto& d : o.described) described.append(QJsonObject{{"kind", int(d.kind)}, {"id", qt(d.id)}, {"name", qt(d.name)}, {"place", strings(d.place)}});
                QJsonArray pages;
                for (auto& p : o.settings) pages.append(strings(p));
                all.append(QJsonObject{{"path", qt(o.component.path)}, {"changed", double(stamp(o.component))}, {"versions", versions}, {"dsps", dsps}, {"decoders", strings(o.decoders)}, {"extensions", strings(o.extensions)}, {"settings", pages}, {"folder", qt(o.folder)}, {"viewers", strings(o.viewers)}, {"visuals", visuals}, {"panels", true}, {"commands", commands}, {"main", mainCommands(o.main)}, {"listens", o.listens}, {"described", described}});
            }
            settings_->setValue("components", QJsonDocument(all).toJson(QJsonDocument::Compact));
            useOffers(offers);
        });
    });
}

std::vector<Controller::Decoder> Controller::decoding(const QStringList& order, const QStringList& off) const {
    std::vector<Decoder> all;
    for (auto& o : offers_) {
        if (o.decoders.empty()) continue;
        QStringList names;
        for (auto& d : o.decoders) names.append(qt(d).simplified());
        const QString name = qt(o.component.name);
        all.push_back({"component:" + name, names.join(", ") + " (" + name + ")", name, o.extensions, !o.settings.empty()});
    }
    for (auto& d : native::decoders()) all.push_back({"native:" + qt(d.id), qt(d.name) + " (Native)", "", d.extensions});
    const size_t fresh = all.size(); // these go first when they are new
    for (auto& f : audio::ffmpegFormats()) {
        const auto& options = audio::ffmpegOptions();
        const bool any = std::any_of(options.begin(), options.end(), [&](auto& o) { return std::any_of(o.formats.begin(), o.formats.end(), [&](auto* id) { return !std::strcmp(id, f.id); }); });
        all.push_back({QString("ffmpeg:") + f.id, QString(f.name) + " (FFmpeg)", "", {f.extensions.begin(), f.extensions.end()}, any});
    }
    std::vector<std::pair<qsizetype, Decoder>> placed;
    for (size_t i = 0; i < all.size(); ++i) {
        all[i].on = !off.contains(all[i].id);
        const auto at = order.indexOf(all[i].id);
        placed.emplace_back(at >= 0 ? at : i < fresh ? -1 : order.size(), std::move(all[i]));
    }
    std::stable_sort(placed.begin(), placed.end(), [](auto& a, auto& b) { return a.first < b.first; });
    all.clear();
    for (auto& p : placed) all.push_back(std::move(p.second));
    return all;
}
static QString playerOf(const std::vector<Controller::Decoder>& all, const std::string& extension) {
    for (auto& d : all) if (d.on && std::find(d.extensions.begin(), d.extensions.end(), extension) != d.extensions.end()) return d.id;
    return {};
}
void Controller::setDecoding(const QStringList& order, const QStringList& off) {
    const auto before = decoding(), now = decoding(order, off);
    if (std::equal(before.begin(), before.end(), now.begin(), now.end(), [](auto& a, auto& b) { return a.id == b.id && a.on == b.on; })) return;
    if (order.isEmpty()) settings_->remove("decoding/order"); else settings_->setValue("decoding/order", order);
    if (off.isEmpty()) settings_->remove("decoding/off"); else settings_->setValue("decoding/off", off);
    refused_.clear();
    useDecoders(decoders().get());
    log("Decoders are used in another order, or others are");
    tick(); // what is heard may have changed since
    if (!track_ || audio::isAddress(track_->path)) return;
    const std::string kind = std8(QFileInfo(qt(track_->path)).suffix().toLower());
    if (const QString by = playerOf(now, kind); !by.isEmpty() && by != playerOf(before, kind)) reloadTrack();
}

void Controller::applyFfmpeg() {
    std::set<std::string> on;
    for (auto& o : audio::ffmpegOptions()) if (ffmpegOption(o)) on.insert(o.id);
    audio::setFfmpegOptions(std::move(on));
}
void Controller::setFfmpegOptions(const std::map<std::string, bool>& now) {
    std::set<std::string> codecs; // for which something is new
    for (auto& o : audio::ffmpegOptions()) {
        const auto wanted = now.find(o.id);
        if (wanted == now.end() || wanted->second == ffmpegOption(o)) continue;
        const QString key = QString("decoder_ffmpeg/") + o.id;
        if (wanted->second == o.usual) settings_->remove(key); else settings_->setValue(key, wanted->second);
        codecs.insert(o.codecs.begin(), o.codecs.end());
        log(QString("FFmpeg: ") + o.name + (wanted->second ? " is on" : " is off"));
    }
    if (codecs.empty()) return;
    applyFfmpeg();
    tick(); // what is heard may have changed since
    if (track_ && !audio::isAddress(track_->path) && codecs.count(status_.info.codec)) reloadTrack();
}

void Controller::useDecoders(const components::Decoders* before) {
    std::vector<components::Offer> offers; // in this order, and those that are off without what they decode
    auto own = std::make_shared<Own>();
    std::set<std::string> known, ours, byComponent, byPlugin;
    std::string names;
    for (auto& d : decoding()) {
        const bool native = d.component.isEmpty(), ffmpeg = d.id.startsWith("ffmpeg:");
        for (auto& e : d.extensions) {
            known.insert(e);
            if (!d.on) continue;
            if (native && !byComponent.count(e)) own->first.insert(e);
            if (ffmpeg && !byPlugin.count(e)) own->ffmpeg.insert(e);
            (!native ? byComponent : ours).insert(e);
            if (native && !ffmpeg) byPlugin.insert(e);
        }
        if (!native) for (auto& o : offers_) if (qt(o.component.name) == d.component) {
            offers.push_back(o);
            if (!d.on) { offers.back().decoders.clear(); offers.back().extensions.clear(); }
            names += o.component.path + " " + std::to_string(stamp(o.component)) + (d.on ? "\n" : " off\n");
        }
    }
    for (auto& e : known) if (!ours.count(e)) own->off.insert(e);
    for (auto& o : offers_) if (o.decoders.empty()) { offers.push_back(o); names += o.component.path + " " + std::to_string(stamp(o.component)) + "\n"; } // they may listen
    auto fresh = std::make_shared<components::Decoders>(offers, [this](const components::Component& c) { return makeHost(c); }, before);
    { std::lock_guard lock(decodersMutex_); std::swap(decoders_, fresh); decoderNames_ = names; own_ = std::move(own); }
    if (fresh) componentPool_.start([old = std::move(fresh)]() mutable { old.reset(); }); // may take a while
}
void Controller::renewDecoders() { useDecoders(nullptr); }

void Controller::useOffers(std::vector<components::Offer> offers) {
    for (auto& o : offers) {
        const bool off = turnedOff(o.component);
        if (!off && !rests(o.component)) continue;
        components::Offer less; // so nothing starts it
        less.component = o.component;
        less.versions = o.versions;
        if (off) { o = std::move(less); continue; }
        less.settings = o.settings;
        less.described = o.described;
        less.problem = o.problem;
        o = std::move(less);
    }
    std::vector<std::string> had;
    for (auto& o : std::exchange(offers_, std::move(offers))) had.push_back(o.component.path);
    const bool first = !decoders();
    const auto before = std::exchange(componentTypes_, {});
    useDecoders(decoders().get());
    componentTypes_ = decoders()->extensions();
    for (auto& d : decoding()) if (!d.on && !d.component.isEmpty()) componentTypes_.insert(componentTypes_.end(), d.extensions.begin(), d.extensions.end()); // the library keeps its files
    std::sort(componentTypes_.begin(), componentTypes_.end());
    componentTypes_.erase(std::unique(componentTypes_.begin(), componentTypes_.end()), componentTypes_.end());
    const auto& now = componentTypes_;
    library::setMoreAudioFiles(now);
    dsps_ = readDsps(writeDsps(dsps_)); // finds the components again
    const std::string changed = std::exchange(reload_, {});
    if (!changed.empty())
        for (auto& o : offers_) {
            if (o.component.path != changed || o.decoders.empty()) continue;
            for (auto& e : o.extensions) refused_.removeAll(qt(e)); // it may play them now
            tick(); // what is heard may have changed since
            if (!track_ || audio::isStream(track_->path)) break; // connecting anew takes a while, and some stations greet each time
            const QString path = qt(track_->path);
            const bool its = audio::isAddress(track_->path) ? !o.folder.empty() && path.startsWith(qt(o.folder), Qt::CaseInsensitive)
                                                            : std::find(o.extensions.begin(), o.extensions.end(), std8(QFileInfo(path).suffix().toLower())) != o.extensions.end();
            if (its) reloadTrack();
            break;
        }
    if (!first) { // what waited in playlists for one that plays it
        std::vector<Unread> waiting;
        std::set<const Track*> seen;
        for (auto& p : lists_.all())
            for (auto& i : p.items) {
                if (!i.track->info.empty() || audio::isAddress(i.track->path)) continue;
                const std::string kind = std8(QFileInfo(qt(i.track->path)).suffix().toLower());
                if (std::binary_search(now.begin(), now.end(), kind) && !std::binary_search(before.begin(), before.end(), kind) && seen.insert(i.track.get()).second) waiting.push_back({i.track, true, i.track->subsong() > 0});
            }
        if (!waiting.empty()) read(waiting);
    }
    startChain(changed);
    listenAll();
    dropCommanders();
    closeVisuals([this](auto& path) { return std::none_of(offers_.begin(), offers_.end(), [&](auto& o) { return o.component.path == path; }); }, false);
    emit componentsChanged();
    emit dspsChanged();
    const bool more = std::any_of(offers_.begin(), offers_.end(), [&](auto& o) { return !o.decoders.empty() && std::find(had.begin(), had.end(), o.component.path) == had.end(); });
    if (!first && more && now == before && automatic()) rescanAddresses(); // it may know them
    if (!first && now != before && automatic() && !library_.folders().empty()) QMetaObject::invokeMethod(this, [this] { rescan(); }, Qt::QueuedConnection);
}

void Controller::installComponents(const QStringList& files) {
    if (files.isEmpty()) return;
    ++examining_;
    emit componentsChanged();
    componentPool_.start([this, files] {
        QStringList problems;
        std::set<std::string> fresh;
        for (auto& f : files) try { fresh.insert(componentStore_.install(std8(f)).path); } catch (const std::exception& e) { problems.append(qt(e.what())); }
        QMetaObject::invokeMethod(this, [this, problems, fresh] {
            for (auto& p : problems) report(p);
            --examining_;
            restartListeners(); // they may be older versions
            closeVisuals([&](auto& path) { return fresh.count(path) > 0; }, true);
            examineComponents();
        });
    });
}
bool Controller::rests(const components::Component& c) const { return c.included && !settings_->value("components_used").toStringList().contains(qt(c.name)); }
void Controller::use(const QString& component) {
    if (const QStringList all = settings_->value("components_used").toStringList(); !all.contains(component)) settings_->setValue("components_used", all + QStringList(component));
}
std::set<std::string> Controller::nativeComponents() const {
    std::set<std::string> out;
    for (auto& name : settings_->value("native_components").toStringList()) out.insert(std8(name));
    return out;
}
void Controller::setNative(const QString& name, bool on) {
    QStringList all = settings_->value("native_components").toStringList();
    if (all.contains(name) == on) return;
    if (on) all.append(name); else all.removeAll(name);
    settings_->setValue("native_components", all);
    for (auto& o : offers_) if (qt(o.component.name) == name) endComponent(o.component.path); // both at once would report each track twice
    examineComponents();
}
void Controller::endComponent(const std::string& path) {
    restartListeners(path);
    for (auto& [key, w] : windows_)
        if (key.path == path) if (const auto host = w.host.lock()) componentPool_.start([host] { try { host->close(); } catch (const std::exception&) {} });
}
bool Controller::turnedOff(const components::Component& c) const { return settings_->value("components_off").toStringList().contains(qt(c.name)); }
void Controller::setTurnedOff(const QString& name, bool off) {
    QStringList all = settings_->value("components_off").toStringList();
    if (all.contains(name) == off) return;
    if (off) all.append(name); else all.removeAll(name);
    if (all.isEmpty()) settings_->remove("components_off"); else settings_->setValue("components_off", all);
    log(name + (off ? " is turned off" : " is turned on"));
    if (!off) return examineComponents();
    for (auto& o : offers_) if (qt(o.component.name) == name) endComponent(o.component.path);
    useOffers(offers_); // without what it has
}
void Controller::removeComponent(const QString& name) {
    for (auto& o : offers_) if (o.component.name == std8(name)) restartListeners(o.component.path);
    try { componentStore_.remove(std8(name)); }
    catch (const std::exception& e) { report(qt(e.what())); }
    auto left = offers_;
    std::erase_if(left, [&](auto& o) { return o.component.name == std8(name); });
    useOffers(std::move(left));
    answerTags(name, TagAnswer::Refuse);
    settings_->remove("tag_changes/" + name); // if it ever comes back, it asks
    QStringList off = settings_->value("components_off").toStringList(); // and is on
    if (off.removeAll(name)) settings_->setValue("components_off", off);
    const auto now = componentStore_.list(nativeComponents());
    if (std::any_of(now.begin(), now.end(), [&](auto& c) { return c.name == std8(name); })) examineComponents(); // the player has one of its own
}

std::unique_ptr<audio::Source> Controller::open(const audio::Track& t, bool dsd, components::Decoders& components, const Own& own, const std::function<void(const std::string&)>& failed) {
    if (audio::isStream(t.path)) return audio::openNative(t);
    bringBack(qt(t.path), t.cancelled);
    const std::string kind = std8(QFileInfo(qt(t.path)).suffix().toLower());
    const bool theirs = components.handles(t.path), address = audio::isAddress(t.path);
    const auto native = [&] { return own.ffmpeg.count(kind) ? audio::openFfmpeg(t) : audio::openNative(t); };
    if (!theirs) {
        if (!address && own.off.count(kind)) throw audio::Error("no decoder for ." + kind + " files is on, see Preferences > Playback > Decoding: " + t.path);
        return native();
    }
    const bool both = !address && library::isNativeAudioFile(t.path) && !own.off.count(kind), first = both && own.first.count(kind);
    if (first) try { return native(); } catch (const std::exception&) {}
    try { return components.open(t, dsd); }
    catch (const std::exception& e) {
        std::unique_ptr<audio::Source> source;
        if (both && !first) try { source = native(); } catch (const std::exception&) {}
        if (!source) throw;
        failed(e.what());
        return source;
    }
}
std::unique_ptr<audio::Source> Controller::openTrack(const audio::Track& wanted) {
    audio::Track t = wanted;
    t.dsd = dop_ && !t.pcm;
    if (audio::isAddress(t.path)) awaitProxy(t.cancelled);
    return open(t, t.dsd, *decoders(), *own(), [&](const std::string& why) {
        // Once for each kind: some components claim .wv, but only play a few of those
        QMetaObject::invokeMethod(this, [this, why = qt(why), name = qt(t.path)] {
            const QString kind = QFileInfo(name).suffix().toLower();
            if (refused_.contains(kind)) return;
            refused_.append(kind);
            report("Played without its component, which failed (" + why + "): " + name);
        });
    });
}
std::vector<Track> Controller::readTracks(const std::string& path) const {
    if (audio::isAddress(path)) awaitProxy();
    if (audio::isStream(path)) return library::readAddress(path, [this] { return bool(quit_); });
    bringBack(qt(path), [this] { return bool(quit_); });
    const auto d = decoders();
    return !audio::isAddress(path) && (library::isNativeAudioFile(path) || !d->handles(path)) ? library::readTracks(path) : d->read(path);
}
std::function<std::unique_ptr<audio::Source>(const audio::Track&)> Controller::opener() const {
    return [this, d = decoders(), own = own()](const audio::Track& t) {
        if (audio::isAddress(t.path)) awaitProxy(t.cancelled);
        return open(t, false, *d, *own, [](auto&) {});
    };
}
std::string Controller::fetch(const std::string& address, const std::string& to, const std::function<bool()>& cancelled, const audio::Tell& tell) const {
    awaitProxy(cancelled);
    decoders()->fetch(address, to, cancelled, tell);
    std::ifstream in(to, std::ios::binary);
    std::string head(64, 0);
    in.read(head.data(), std::streamsize(head.size()));
    head.resize(size_t(in.gcount()));
    const std::string ending = audio::endingOf(head);
    const size_t text = head.find_first_not_of(" \t\r\n");
    if (ending.empty() && (text == head.npos || head[text] == '<' || head[text] == '{')) throw audio::Error("the server sent no audio"); // but what is wrong
    return ending;
}
void Controller::fetchCover(const std::string& address, const std::string& to, const std::function<bool()>& cancelled) const {
    awaitProxy(cancelled);
    const auto bytes = decoders()->artwork(address, cancelled);
    if (cancelled && cancelled()) throw audio::Error("stopped");
    if (bytes.empty()) throw audio::Error("the server has none for this album");
    QByteArray all(reinterpret_cast<const char*>(bytes.data()), qsizetype(bytes.size()));
    if (!all.startsWith("\xFF\xD8\xFF")) { // another kind of picture
        const QImage from = QImage::fromData(all);
        if (from.isNull()) throw audio::Error("what the server sent is no picture");
        QImage solid(from.size(), QImage::Format_RGB32);
        solid.fill(Qt::white);
        QPainter(&solid).drawImage(QRect(QPoint(), solid.size()), from);
        QBuffer out(&all);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || !solid.save(&out, "JPG", 95)) throw audio::Error("cannot make a JPEG file of it");
    }
    QFile file(qt(to));
    if (!file.open(QIODevice::WriteOnly) || file.write(all) != all.size() || !file.flush()) throw audio::Error("cannot write it: " + std8(file.errorString()));
}
void Controller::applyDop() {
    const bool now = settings_->value("dop", false).toBool();
    const bool only = settings_->value("dop_only", false).toBool();
    const bool other = dop_.exchange(now) != now;
    if (std::exchange(dopOnly_, only) == only && !other) return;
    log(!now ? "DSD is converted to PCM" : only ? "DSD is sent as DoP" : "DSD is sent raw, or as DoP");
    restartOutput();
}

void Controller::fetch(const QStringList& servers, const QString& what, std::shared_ptr<std::atomic<bool>> stop, std::function<void(const QByteArray&, const QString&)> then) {
    webPool_.start([=, this] {
        QByteArray text;
        QString problem;
        awaitProxy([&] { return bool(*stop); });
        for (auto& s : servers) {
            if (quit_ || *stop) return; // it may have waited for others
            problem.clear();
            try { text = QByteArray::fromStdString(audio::fetchText(std8(s + what), [this, stop] { return quit_ || *stop; })); }
            catch (const std::exception& e) { problem = qt(e.what()); }
            if (quit_ || *stop) return;
            if (problem.isEmpty()) break;
        }
        QMetaObject::invokeMethod(this, [=] { then(text, problem); });
    });
}

void Controller::applyNetwork() {
    audio::Network n;
    const QString mode = settings_->value("proxy").toString();
    const Proxy own = proxy();
    const auto coded = [](const QString& text) { return QUrl::toPercentEncoding(text).toStdString(); };
    if (mode == "none") n.proxy = "";
    if (mode == "http") n.proxy = own.server.isEmpty() ? "" : (own.login ? coded(own.user) + ":" + coded(own.password) + "@" : "") + std8(own.server) + ":" + std::to_string(own.port);
    n.checkCertificates = settings_->value("check_certificates", true).toBool();
    n.patience = advanced(*settings_, "patience").toInt();
    n.attempts = advanced(*settings_, "attempts").toInt();
    audio::setNetwork(n);
    const QString proxy = mode == "http" && !own.server.isEmpty() ? "http://" + own.server : mode.isEmpty() ? "as the system says" : "none";
    if (const QString now = "Network: proxy " + proxy + ", certificates " + (n.checkCertificates ? "checked" : "not checked"); std::exchange(network_, now) != now) log(now);
}

Controller::Proxy Controller::proxy() const {
    Proxy p{settings_->value("proxy_server").toString(), settings_->value("proxy_port", 8080).toInt(), settings_->value("proxy_user").toString(), proxyPassword_.value_or(""), settings_->contains("proxy_user")};
    if (const auto at = p.server.lastIndexOf('@'); at >= 0) { // user:password@server, as older versions had it
        p.user = QUrl::fromPercentEncoding(p.server.left(at).section(':', 0, 0).toUtf8());
        p.server.remove(0, at + 1);
        p.login = true;
    }
    return p;
}
void Controller::moveProxyPassword() {
    const QString old = settings_->value("proxy_server").toString();
    const auto at = old.lastIndexOf('@');
    if (at < 0) return;
    const Proxy now = proxy();
    const auto moved = [this, old, now] {
        if (settings_->value("proxy_server").toString() != old) return; // set anew meanwhile
        settings_->setValue("proxy_user", now.user);
        settings_->setValue("proxy_server", now.server);
    };
    const QString password = QUrl::fromPercentEncoding(old.left(at).section(':', 1).toUtf8());
    if (password.isEmpty()) return moved();
    proxyPassword_ = password;
    saveProxyPassword(now.key(), password, moved);
}
void Controller::saveProxyPassword(const SecretKey& key, const QString& password, std::function<void()> then) {
    secrets_.save(key, password, [this, key, then = std::move(then)](Secrets::Result r) {
        if (r == Secrets::Result::Good) then();
        if (key != proxy().key()) return;
        proxyStore_ = r;
        if (r != Secrets::Result::Good) report(proxyNote());
        emit proxyChanged();
    });
}
void Controller::setProxy(const Proxy& wanted, bool typed) {
    const Proxy before = proxy();
    if (wanted.key() == before.key() && !typed) return;
    const bool login = !wanted.server.isEmpty() && (!wanted.user.isEmpty() || !wanted.password.isEmpty()), known = typed || proxyPassword_;
    settings_->setValue("proxy_server", wanted.server);
    settings_->setValue("proxy_port", wanted.port);
    if (login) settings_->setValue("proxy_user", wanted.user);
    else settings_->remove("proxy_user");
    proxyStore_ = Secrets::Result::Good;
    proxyPassword_.reset();
    proxyAsked_.reset();
    const auto forget = [this, before] { if (before.login) secrets_.remove(before.key(), {}); };
    if (login && !wanted.password.isEmpty()) {
        proxyPassword_ = wanted.password;
        saveProxyPassword(wanted.key(), wanted.password, [forget, other = wanted.key() != before.key()] { if (other) forget(); });
    } else if (known) forget();
    emit proxyChanged();
}
void Controller::findProxyPassword(bool again) {
    const Proxy p = proxy();
    if (settings_->value("proxy").toString() != "http" || !p.login || proxyPassword_ || proxyAwaited_ || (!again && proxyAsked_ == p.key())) return;
    proxyAsked_ = p.key();
    proxyAwaited_ = true;
    secrets_.read(p.key(), [this, key = p.key()](Secrets::Result r, const QString& password) {
        const bool current = key == proxy().key() && !proxyPassword_;
        if (current && r == Secrets::Result::Good) proxyPassword_ = password;
        if (current) proxyStore_ = r;
        applyNetwork();
        proxyAwaited_ = false;
        if (!current) return findProxyPassword();
        if (const QString note = proxyNote(); !note.isEmpty()) report(note);
        emit proxyChanged();
    });
}
void Controller::awaitProxy(const std::function<bool()>& stop) const {
    while (proxyAwaited_ && !quit_ && !(stop && stop())) std::this_thread::sleep_for(std::chrono::milliseconds(20));
}
QString Controller::proxyNote() const {
    if (proxyStore_ != Secrets::Result::Missing && proxyStore_ != Secrets::Result::Locked) return "";
    const QString why = proxyStore_ == Secrets::Result::Missing ? "There is no password store here" : "The password store stayed locked";
    if (settings_->value("proxy_server").toString().contains('@')) return why + ", so the proxy's password is still in the settings file.";
    if (!proxyPassword_ && proxyStore_ == Secrets::Result::Locked) return why + ", so the proxy's password is not known.";
    return why + ", so the proxy's password is only kept until " APP_NAME " is closed.";
}
void Controller::applyAdvanced() {
    applyNetwork();
    if (player_) player_->setAhead(advanced(*settings_, "ahead_files").toDouble(), advanced(*settings_, "ahead_servers").toDouble());
    if (setArtworkFiles(advanced(*settings_, "cover_names").toString(), advanced(*settings_, "cover_files_first").toBool())) emit artworkChanged();
    constexpr unsigned kinds[] = {library::kId3v2 | library::kId3v1, library::kId3v2, library::kApe, library::kApe | library::kId3v1};
    library::setNewTags({kinds[advanced(*settings_, "mp3_tags").toInt()], advanced(*settings_, "mp3_old_id3v2").toBool() ? 3 : 4});
}

// DSPs

QJsonArray Controller::writeDsps(const std::vector<components::Dsp>& dsps) {
    QJsonArray out;
    for (auto& d : dsps) {
        QJsonObject o{{"component", qt(d.component.name)}, {"guid", qt(d.guid)}, {"name", qt(d.name)}, {"config", d.hasConfig}, {"preset", QString(base64(d.preset))}};
        if (d.off) o["off"] = true;
        out.append(o);
    }
    return out;
}
std::vector<components::Dsp> Controller::readDsps(const QJsonArray& saved) const {
    std::vector<components::Dsp> out;
    for (auto v : saved) {
        const QJsonObject o = v.toObject();
        components::Dsp d{{std8(o["component"].toString()), ""}, std8(o["guid"].toString()), std8(o["name"].toString()), o["config"].toBool(), bytes(o["preset"]), o["off"].toBool()};
        for (auto& offer : dspOffers())
            if (offer.component.name == d.component.name) for (auto& known : offer.dsps) if (known.guid == d.guid) d.component = offer.component;
        out.push_back(std::move(d));
    }
    return out;
}
void Controller::setDsps(std::vector<components::Dsp> dsps) {
    dsps_ = std::move(dsps);
    settings_->setValue("dsps", QJsonDocument(writeDsps(dsps_)).toJson(QJsonDocument::Compact));
    startChain();
    emit dspsChanged();
}

void Controller::setDspPreset(size_t index, const bridge::Bytes& preset) {
    if (index >= dsps_.size()) return;
    dsps_[index].preset = preset;
    settings_->setValue("dsps", QJsonDocument(writeDsps(dsps_)).toJson(QJsonDocument::Compact));
    if (const auto at = std::find(inChain_.begin(), inChain_.end(), index); chain_ && !chainStarting_ && at != inChain_.end()) chain_->set(size_t(at - inChain_.begin()), preset);
    emit dspPresetChanged(index);
}
QJsonObject Controller::dspPresets() const {
    auto all = QJsonDocument::fromJson(settings_->value("dsp_presets").toByteArray()).object();
    if (!all.contains(kNoDsps)) all[kNoDsps] = QJsonArray(); // someone may have saved their own by that name before
    return all;
}
QStringList Controller::dspPresetNames() const {
    QStringList names = dspPresets().keys();
    names.removeAll(kNoDsps);
    names.prepend(kNoDsps);
    return names;
}
QString Controller::dspPresetNow() const {
    const auto all = dspPresets();
    const auto now = writeDsps(dsps_);
    for (auto& name : dspPresetNames()) if (all[name].toArray() == now) return name;
    return {};
}
bool Controller::chooseDspPreset(const QString& name) {
    const auto all = dspPresets();
    if (!all.contains(name)) return false;
    setDsps(readDsps(all[name].toArray()));
    emit dspPresetChosen();
    return true;
}
void Controller::storeDspPreset(const QString& name) {
    auto all = QJsonDocument::fromJson(settings_->value("dsp_presets").toByteArray()).object();
    all[name] = writeDsps(dsps_);
    settings_->setValue("dsp_presets", QJsonDocument(all).toJson(QJsonDocument::Compact));
    emit dspPresetsChanged();
}
void Controller::removeDspPreset(const QString& name) {
    auto all = QJsonDocument::fromJson(settings_->value("dsp_presets").toByteArray()).object();
    all.remove(name);
    settings_->setValue("dsp_presets", QJsonDocument(all).toJson(QJsonDocument::Compact));
    emit dspPresetsChanged();
}
std::vector<components::Offer> Controller::dspOffers() const {
    std::vector<components::Offer> all{components::builtIn()};
    all.insert(all.end(), offers_.begin(), offers_.end());
    return all;
}
void Controller::setEqualizing(bool on) { equalizing_ += on ? 1 : -1; adjust(); }

void Controller::startChain(const std::string& changed) {
    const uint64_t version = ++chainVersion_;
    std::vector<components::Dsp> usable;
    std::vector<size_t> where;
    for (size_t i = 0; i < dsps_.size(); ++i) if (!dsps_[i].component.path.empty()) { usable.push_back(dsps_[i]); where.push_back(i); }
    const auto use = [this, where](std::shared_ptr<components::Chain> chain) {
        chainStarting_ = false;
        inChain_ = where;
        std::swap(chain_, chain);
        for (size_t i = 0; chain_ && i < where.size(); ++i) chain_->set(i, dsps_[where[i]].preset); // may have changed while it started
        if (player_ && !bitPerfect()) player_->setChain(audible());
        if (chain) chain->closeAllBut(chain_.get()); // they belong to what is not there any more
        chainPool_.start([this, old = std::move(chain), none = !chain_]() mutable { if (none) built_.reset(); old.reset(); }); // waits for its worker, before the next chain starts one with the same component
        for (auto& w : std::exchange(closed_, {})) w();
        if (pending_ && !pending_->given) {
            const TrackRef track = pending_->track;
            start(track, pending_->position, pending_->paused);
        }
    };
    if (usable.empty()) { if (chain_ || chainStarting_) { log("No DSPs any more"); use(nullptr); } return; }
    chainStarting_ = true; // what is active stays so until the new ones are ready
    QStringList names;
    for (auto& d : usable) names.append(qt(d.name));
    log("Starting DSPs: " + names.join(", "));
    QElapsedTimer clock;
    clock.start();
    const auto onSwitched = [this, version, where](size_t dsp, bool off) {
        QMetaObject::invokeMethod(this, [this, version, index = where[dsp], off] { if (version == chainVersion_) switched(index, off); });
    };
    if (!changed.empty()) chainChanged_.insert(changed);
    chainPool_.start([this, usable, version, use, clock, onSwitched, changed = chainChanged_] {
        if (version != chainVersion_) return; // the next one waits already
        std::shared_ptr<components::Chain> chain;
        QString problem;
        try { chain = std::make_shared<components::Chain>(usable, false, onSwitched, built_.get(), changed); }
        catch (const std::exception& e) { problem = qt(e.what()); }
        built_ = chain;
        QMetaObject::invokeMethod(this, [this, chain = std::move(chain), problem, version, use, clock]() mutable {
            if (version != chainVersion_) { chainPool_.start([old = std::move(chain)]() mutable { old.reset(); }); return; }
            chainChanged_.clear();
            if (!problem.isEmpty()) report("The DSPs are off: " + problem);
            else log(QString("The DSPs are ready, after %1 s").arg(double(clock.elapsed()) / 1000, 0, 'f', 1));
            use(std::move(chain));
        });
    });
}

std::shared_ptr<components::Chain> Controller::audible() const {
    const bool any = std::any_of(inChain_.begin(), inChain_.end(), [this](size_t i) { return i < dsps_.size() && !dsps_[i].off; });
    return any && !bitPerfect() ? chain_ : nullptr;
}
void Controller::switched(size_t index, bool off) { // the chain knows, and its window is open
    if (index >= dsps_.size() || dsps_[index].off == off) return;
    const auto before = audible();
    dsps_[index].off = off;
    settings_->setValue("dsps", QJsonDocument(writeDsps(dsps_)).toJson(QJsonDocument::Compact));
    if (const auto now = audible(); player_ && now != before) player_->setChain(now);
    emit dspsChanged();
}

void Controller::configureDsp(size_t index) {
    const auto at = std::find(inChain_.begin(), inChain_.end(), index);
    if (chainStarting_ || !chain_ || at == inChain_.end()) return report("The DSPs are not ready yet");
    const size_t n = size_t(at - inChain_.begin());
    ++configuring_;
    adjust();
    windowPool_.start([this, chain = chain_, n]() mutable {
        std::optional<bridge::Bytes> preset;
        QString problem;
        bool raised = false;
        try { chain->raiseWindow(n); raised = true; } catch (const std::exception&) {} // it may be open, but hidden behind others
        if (!raised) try { preset = chain->configure(n); }
        catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, chain = std::move(chain), n, raised, preset, problem]() mutable {
            --configuring_;
            adjust();
            auto done = [this, chain = std::move(chain), n, raised, preset, problem](bool late) mutable {
                const auto now = chain_ ? chain_->find(*chain, n) : std::nullopt; // the list may be another by now
                chainPool_.start([old = std::move(chain)]() mutable { old.reset(); });
                if (raised || !now) return;
                if (!preset) return report("Cannot configure the DSP: " + problem);
                dsps_[inChain_[*now]].preset = *preset; // the chain has it already, unless it was replaced meanwhile
                settings_->setValue("dsps", QJsonDocument(writeDsps(dsps_)).toJson(QJsonDocument::Compact));
                if (late) startChain();
                emit dspsChanged();
            };
            if (chainStarting_) closed_.push_back([done = std::move(done)]() mutable { done(true); });
            else done(false);
        });
    });
}

const components::Offer* Controller::decoder() const {
    if (!status_.info.component.empty()) for (auto& o : offers_) if (o.component.path == status_.info.component) return &o;
    return nullptr;
}

// Playback

core::TrackRef Controller::viewed() const {
    const TrackRef selected = selection_.empty() ? nullptr : selection_[0];
    const bool playing = settings_->value("viewers_follow_playback", false).toBool();
    if (!selected || (playing && track_)) return track();
    return selected == track_ ? track() : selected;
}

audio::Player* Controller::player() {
    if (!player_) {
        left_.stop();
        leaving_.reset(); // it may have the device
        std::unique_ptr<audio::Output> output;
        const auto options = deviceOptions();
        const auto o = options.find(settings_->value("device").toString());
        openedBits_ = o == options.end() ? 0 : o->second.bits;
        try { output = audio::openOutput(std8(settings_->value("device").toString()), settings_->value("pipewire_buffer", 0).toInt(), bitPerfect(), openedBits_, dopOnly_); }
        catch (const std::exception& e) { output = audio::brokenOutput(e.what()); }
        player_ = std::make_unique<audio::Player>([this](const audio::Track& t) { return openTrack(t); }, std::move(output), audible());
        errors_ = 0;
        player_->setGain(volume());
        player_->setAhead(advanced(*settings_, "ahead_files").toDouble(), advanced(*settings_, "ahead_servers").toDouble());
        player_->setAdjusting(configuring_ > 0 || equalizing_ > 0);
        applyReplayGain();
        applyFades();
    }
    return player_.get();
}

audio::Player::Fades fades(const QSettings& s) {
    audio::Player::Fades f;
    if (!s.value("fading/enabled", true).toBool() || s.value("bit_perfect", false).toBool()) return f;
    for (size_t i = 0; i < std::size(kFades); ++i) {
        const auto seconds = [&](const char* way) { return std::clamp(s.value(QString("fading/%1_%2").arg(kFades[i].name, way), kFades[i].usual).toInt(), 0, kLongestFade) / 1000.0; };
        f.*kFades[i].which = {seconds("in"), seconds("out")};
    }
    return f;
}
void Controller::applyFades() { if (player_) player_->setFades(fades(*settings_)); }

void Controller::applyReplayGain() {
    if (!player_) return;
    audio::ReplayGainMode m;
    if (bitPerfect()) return player_->setReplayGain(m);
    m.use = audio::ReplayGainMode::Use(std::clamp(settings_->value("replaygain/mode", 0).toInt(), 0, 2));
    m.preamp = settings_->value("replaygain/preamp", 0).toDouble();
    m.preampWithout = settings_->value("replaygain/preamp_without", 0).toDouble();
    m.preventClipping = settings_->value("replaygain/prevent_clipping", true).toBool();
    player_->setReplayGain(m);
}
void Controller::changeReplayGain() {
    applyReplayGain();
    emit optionsChanged();
}

void Controller::keepPlace() {
    if (std::exchange(placeKept_, true)) return;
    settings_->remove("resume");
    if (!settings_->value("save_playback_state", false).toBool()) {
        if (playing_ && stopAfter_ && settings_->value("reset_stop_after", true).toBool()) settings_->setValue("stop_after_current", false); // this stops it, too
        return;
    }
    const TrackRef track = pending_ ? pending_->track : playing_ ? track_ : nullptr;
    if (!track) return;
    const auto at = lists_.playing();
    if (player_) status_ = player_->status();
    const QJsonObject o{{"list", QString::number(at.list)}, {"index", double(at.index == SIZE_MAX ? 0 : at.index)}, {"path", QString(QByteArray::fromStdString(track->path.str()).toBase64())}, {"subsong", double(track->subsong())}, {"start", track->start()},
                        {"position", pending_ ? pending_->position : status_.position}, {"paused", pending_ ? pending_->paused : status_.state == State::Paused}};
    settings_->setValue("resume", QJsonDocument(o).toJson(QJsonDocument::Compact));
}
void Controller::leave() {
    keepPlace(); // while there is one
    const QVariant stopAfter = settings_->value("stop_after_current");
    stop();
    if (settings_->contains("resume")) settings_->setValue("stop_after_current", stopAfter); // the track goes on, so it still holds
    save();
    settings_->sync(); // the program may be started again before this one is quite gone
}
audio::Track Controller::forPlayer(const Track& t) const {
    audio::Track out{t.path, t.subsong(), t.start(), t.end(), t.tags};
    if (const auto s = streams_.find(t.path); s != streams_.end()) out.stream = s->second;
    return out;
}
void Controller::chooseStream(int stream) {
    if (!playing_ || !track_) return;
    streams_[track_->path] = stream;
    reloadTrack();
}

void Controller::resume() {
    const QJsonObject o = QJsonDocument::fromJson(settings_->value("resume").toByteArray()).object();
    settings_->remove("resume"); // not again and again, should it be what ends the program
    if (o.isEmpty() || !settings_->value("save_playback_state", false).toBool()) return;
    const auto* list = lists_.find(o["list"].toString().toULongLong());
    if (!list) return;
    const std::string path = QByteArray::fromBase64(o["path"].toString().toLatin1()).toStdString();
    const auto same = [&](size_t i) { const auto& t = *list->items[i].track; return t.path == path && t.subsong() == uint32_t(o["subsong"].toInt()) && t.start() == o["start"].toDouble(); };
    size_t index = size_t(std::max(0.0, o["index"].toDouble()));
    if (index >= list->items.size() || !same(index)) for (index = 0; index < list->items.size() && !same(index);) ++index;
    if (index == list->items.size()) return;
    const double position = audio::isStream(path) && list->items[index].track->length <= 0 ? 0 : std::max(0.0, o["position"].toDouble());
    const TrackRef t = lists_.play(list->id, index);
    if (audio::isAddress(path) && !audio::isStream(path)) return await(t, position, o["paused"].toBool());
    if (position > 0) ++started_; // which start() leaves out, as it takes it for the same track with another output
    start(t, position, o["paused"].toBool());
}

// A component may still have to connect to its server, and until then knows none of its songs. To the player that would be
// a file that does not play, and it would go on with the next.
void Controller::await(const TrackRef& track, double position, bool paused) {
    pending_ = std::make_unique<Pending>(track, position, paused);
    pending_->given = std::make_shared<std::atomic<bool>>(false);
    pending_->until = std::chrono::steady_clock::now() + std::chrono::minutes(1);
    log("Waiting until its component can play " + qt(track->path));
    tryPending();
}
void Controller::tryPending() {
    audio::Track t = forPlayer(*pending_->track);
    t.cancelled = [this, given = pending_->given] { return quit_ || *given; };
    webPool_.start([this, t = std::move(t), given = pending_->given] {
        QString problem;
        try { openTrack(t); } catch (const std::exception& e) { problem = qt(e.what()); }
        QMetaObject::invokeMethod(this, [this, given, problem] {
            if (*given) return; // something else plays, or nothing is to
            if (problem.isEmpty()) {
                const TrackRef track = pending_->track;
                if (pending_->position > 0) ++started_; // as in resume()
                return start(track, pending_->position, pending_->paused);
            }
            if (!examining() && std::chrono::steady_clock::now() > pending_->until) return report("Playback could not go on with " + qt(pending_->track->path) + ": " + problem); // play() tries again
            QTimer::singleShot(500, this, [this, given] { if (!*given) tryPending(); });
        });
    });
}

void Controller::restartOutput() {
    const bool was = playing_;
    const TrackRef track = track_;
    const double position = status_.position;
    const bool paused = status_.state == State::Paused && status_.outputError.empty();
    player_.reset();
    if (was && track) start(track, position, paused);
}

void Controller::reloadTrack() {
    if (!playing_ || !track_ || !player_) return;
    log("Opening the track again");
    const auto next = choice_;
    start(track_, std::max(status_.position, 1e-6), status_.state == State::Paused); // from zero it would count as played once more
    // The same track follows, even in random order
    if (!stopAfter_ && next.track && player_->setNext(forPlayer(*next.track))) choice_ = next;
}

bool Controller::hears(const QString& device, bool forced) const {
    return playing_ && player_ && !status_.output.empty() && status_.outputError.empty() && device == settings_->value("device").toString() && forced == bitPerfect();
}
std::vector<Controller::Need> Controller::bitPerfectNeeds(const QString& device, bool forced) const {
    const bool now = hears(device, forced);
    std::vector<Need> out;
    const auto ours = [&](const QString& what, bool met, const QString& why) {
        if (met || !(now && status_.bitPerfect)) out.push_back({what, met, met ? "" : why}); // DSD as DoP is left alone by all of these
    };
    ours("Volume at 100%", forced || volume_ == 0, QString("it is at %1 dB").arg(volume_, 0, 'f', 1));
    ours("ReplayGain off", forced || !settings_->value("replaygain/mode", 0).toInt(), "it is on, under Preferences > Playback");
    QStringList dsps;
    for (auto& d : dsps_) if (!d.off) dsps.append(qt(d.name));
    ours("No active DSPs", forced || dsps.empty(), dsps.size() == 1 ? "there is one: " + dsps[0] : QString("there are %1").arg(dsps.size()));
    const Need unasked{"Exclusive access (needs the option above)", false, "PipeWire is only asked for it with \"Attempt bit-perfect output (exclusive mode)\". Without, it may mix in other sound or change the volume"};
    if (now) {
        for (auto& c : status_.conditions) {
            const bool ask = c.what == "Exclusive access" && !c.met && !forced;
            out.push_back(ask ? unasked : Need{qt(c.what), c.met, qt(c.why)});
        }
        return out;
    }
    if (device == "jack") out.push_back({"Direct access to the device", false, "JACK may mix in other sound"});
    else if (device.startsWith("hw:")) out.push_back({"Direct access to the device", true, ""});
    else if (!device.isEmpty() && !device.startsWith("pipewire")) out.push_back({"Direct access to the device", false, '"' + device + "\" may convert the sound"});
    else if (forced) out.push_back({"Exclusive access", std::nullopt, "PipeWire decides that when something plays"});
    else out.push_back(unasked);
    out.push_back({"Lossless file", std::nullopt, "that depends on what plays"});
    out.push_back({"No resampling", std::nullopt, "that depends on what plays: the device may not support its sample rate"});
    return out;
}

std::vector<audio::Device> Controller::devices(std::vector<audio::Device> found) {
    // Known by the names that last, also where another one was saved
    std::map<std::string, int> count;
    for (auto& d : found) ++count[audio::withoutNumber(d.name)];
    for (auto& d : found) if (const std::string name = audio::withoutNumber(d.name); count[name] == 1) d.name = name;
    const auto lasting = [&](const QString& name) {
        const std::string plain = audio::withoutNumber(std8(name));
        return count[plain] == 1 ? qt(plain) : name;
    };
    const QString saved = settings_->value("device").toString(), device = lasting(saved);
    if (device != saved) settings_->setValue("device", device);
    if (const auto options = deviceOptions(); std::any_of(options.begin(), options.end(), [&](auto& o) { return lasting(o.first) != o.first; })) {
        auto kept = options;
        for (auto& [name, o] : options) if (const QString to = lasting(name); to != name) { kept.erase(name); kept.emplace(to, o); }
        setDeviceOptions(kept);
    }
    if (device != saved) emit optionsChanged();
    const auto before = QJsonDocument::fromJson(settings_->value("pipewire_cards").toByteArray()).object();
    QJsonObject known, now;
    for (auto& d : found) if (!d.card.empty() && d.name.rfind("pipewire:", 0) == 0) { auto all = now[qt(d.card)].toArray(); all.append(QJsonObject{{"name", qt(d.name)}, {"description", qt(d.description)}}); now[qt(d.card)] = all; }
    known = before;
    for (auto i = now.begin(); i != now.end(); ++i) known[i.key()] = i.value();
    if (known != before) settings_->setValue("pipewire_cards", QJsonDocument(known).toJson(QJsonDocument::Compact));
    for (auto i = known.begin(); i != known.end(); ++i) {
        const std::string card = std8(i.key());
        const bool ours = (player_ || leaving_) && device.startsWith("hw:CARD=" + i.key() + ","), there = std::any_of(found.begin(), found.end(), [&](auto& d) { return d.card == card; });
        if (ours && there && !now.contains(i.key())) for (auto s : i.value().toArray()) found.push_back({audio::withoutNumber(std8(s.toObject()["name"].toString())), std8(s.toObject()["description"].toString()) + " (in use directly by " APP_NAME ")", card});
    }
    return found;
}

std::map<QString, Controller::DeviceOptions> Controller::deviceOptions() const {
    std::map<QString, DeviceOptions> out;
    const QJsonObject all = QJsonDocument::fromJson(settings_->value("devices").toByteArray()).object();
    for (auto i = all.begin(); i != all.end(); ++i) {
        const QJsonObject o = i.value().toObject();
        const int bits = o["bits"].toInt();
        out[i.key()] = {o["hidden"].toBool(), o["dsps"].toString(), bits == 16 || bits == 24 || bits == 32 ? uint32_t(bits) : 0};
    }
    return out;
}
void Controller::setDeviceOptions(const std::map<QString, DeviceOptions>& options) {
    if (options == deviceOptions()) return;
    QJsonObject all;
    for (auto& [name, o] : options) if (o != DeviceOptions()) all[name] = QJsonObject{{"hidden", o.hidden}, {"dsps", o.dsps}, {"bits", int(o.bits)}};
    if (all.isEmpty()) settings_->remove("devices"); else settings_->setValue("devices", QJsonDocument(all).toJson(QJsonDocument::Compact));
    const auto o = options.find(settings_->value("device").toString());
    if (player_ && (o == options.end() ? 0 : o->second.bits) != openedBits_) restartOutput();
}
bool Controller::setDevice(const QString& name, int buffer) {
    const bool other = name != settings_->value("device").toString();
    if (!other && buffer == settings_->value("pipewire_buffer", 0).toInt()) return false;
    settings_->setValue("device", name);
    settings_->setValue("pipewire_buffer", buffer);
    const auto options = deviceOptions();
    if (const auto o = options.find(name); other && o != options.end() && !o->second.dsps.isEmpty()) {
        if (chooseDspPreset(o->second.dsps)) log("DSP chain preset of this device: " + o->second.dsps);
        else report("The DSP chain preset \"" + o->second.dsps + "\" of this device does not exist any more");
    }
    emit optionsChanged();
    return true;
}
bool Controller::setBitPerfect(bool on) {
    if (on == bitPerfect()) return false;
    settings_->setValue("bit_perfect", on);
    log(on ? "Attempting bit-perfect output: no DSPs, ReplayGain, fades or volume control" : "Bit-perfect output is not attempted any more");
    if (player_) restartOutput();
    emit optionsChanged();
    return true;
}


void Controller::start(const TrackRef& track, double position, bool paused) {
    if (!track) return ended();
    pending_.reset();
    if (chainStarting_ && !chain_ && !player_ && !bitPerfect()) { // rather than play a few seconds without them
        pending_ = std::make_unique<Pending>(track, position, paused);
        report("Starting the DSP components...");
        return;
    }
    audio::Player* p = player();
    failureTold_ = false;
    p->play({forPlayer(*track)}, 0, position, true, paused);
    log("Playing " + qt(track->path) + (position > 0 ? QString(" from %1 s").arg(position, 0, 'f', 1) : QString()));
    if (position <= 0) ++started_; // otherwise it goes on, with another output
    errors_ = 0;
    queued_ = 0;
    playing_ = true;
    if (position <= 0) wanted_ = {};
    if (position <= 0 || track != track_) { listened_ = 0; played_ = false; }
    track_ = track;
    listenAll();
    status_ = p->status();
    hear();
    chooseNext();
    readAgain();
    tick_.start(100);
    emit trackChanged();
    emit stateChanged();
}

void Controller::listen(double heard, double sure) {
    if (played_ || !track_ || status_.state != State::Playing) return;
    if (heard > 0 && heard < 2) listened_ += heard; // more is a jump
    const double length = track_->length > 0 ? track_->length : status_.info.length;
    if (length <= 0 && audio::isStream(track_->path)) return; // a radio station
    const double enough = advanced(*settings_, "played_after").toInt();
    if (listened_ + sure < (length > 0 && length < enough ? length * 0.95 - 0.5 : enough)) return;
    played_ = true;
    const int64_t now = time(nullptr);
    changeStatistics({track_}, [now](core::Statistic& s, auto&) {
        ++s.plays;
        if (!s.first) s.first = now;
        s.last = now;
    });
}

void Controller::chooseNext() {
    moved_.stop();
    if (!player_ || !playing_) return;
    const auto c = stopAfter_ ? core::Playlists::Choice{} : choose(false);
    if (player_->setNext(c.track ? std::optional(forPlayer(*c.track)) : std::nullopt)) choice_ = c;
}

void Controller::ended(bool fade) {
    pending_.reset();
    const bool reset = playing_ && stopAfter_ && settings_->value("reset_stop_after", true).toBool();
    if (playing_) log("Stopped");
    sound_.clear();
    buffering_ = false;
    playing_ = false;
    failures_ = 0;
    tick_.stop();
    if (const double seconds = fade && player_ && status_.state == State::Playing ? fades(*settings_).pause.out : 0; seconds > 0) {
        player_->stop();
        leaving_ = std::move(player_);
        left_.start(int(seconds * 1000) + 700); // and what the device takes to play it
    }
    player_.reset(); // lets other programs have the device
    giveBackMemory();
    status_ = {};
    track_ = heard_ = nullptr;
    choice_ = {};
    if (reset) setStopAfter(false);
    emit trackChanged();
    emit stateChanged();
    emit positionChanged();
}

void Controller::tick() {
    if (!player_ || !playing_) return;
    const State before = status_.state;
    const auto last = std::exchange(status_, player_->status());
    logPlayback(last);
    for (; errors_ < status_.errors.size(); ++errors_) { report(qt(status_.errors[errors_])); ++failures_; }
    if (!status_.outputError.empty() && !std::exchange(failureTold_, true)) {
        const QString why = qt(status_.outputError);
        report("The audio output failed: " + why);
        emit outputFailed(why);
    }
    if (status_.position > 0.5) failures_ = 0;
    if (failures_ >= 20) { report("Stopped, as nothing could be played"); return ended(); }
    if (status_.state == State::Stopped) {
        // The end, or a track failed before the next was known.
        if (stopAfter_) return ended();
        const auto c = choose(false);
        if (!c.track) return ended();
        lists_.advance(c);
        return start(c.track);
    }
    const bool here = status_.track == queued_; // otherwise a short one before it is still to be heard
    if (here && last.track == queued_) listen(status_.position - last.position);
    const size_t at = status_.waiting ? status_.decoding : status_.track;
    if (at > queued_) {
        if (stopAfter_) return ended(); // it was asked for too late to prevent this
        if (status_.track < at && track_) listen(0, track_->length - (here ? status_.position : 0)); // it is decoded, and goes on to its end
        queued_ = at;
        ++started_;
        lists_.advance(choice_);
        track_ = choice_.track;
        if (!track_) return ended(); // it was taken away while it began
        listened_ = 0;
        played_ = false;
        if (track_) log("Playing " + qt(track_->path));
        wanted_ = {};
        listenAll();
        hear();
        chooseNext();
        readAgain();
        emit trackChanged();
    }
    else if (audio::isStream(track_->path)) {
        const TrackRef old = heard_;
        hear();
        if (old != heard_) emit songChanged();
    }
    if (before != status_.state) emit stateChanged();
    emit positionChanged();
}
void Controller::hear() {
    if (!track_ || !audio::isStream(track_->path) || !status_.info.format.rate) { heard_ = nullptr; return; }
    Track now = *track_;
    if (now.info.empty()) now.info = library::about(status_.info, 0);
    core::Fields::List tags(now.tags.begin(), now.tags.end());
    if (!now.has("title")) for (auto& [name, value] : status_.info.tags) if (name == "title") tags.emplace_back(name, value);
    if (status_.song) {
        const auto& song = *status_.song;
        const auto has = [&](const char* name) { return std::any_of(song.begin(), song.end(), [&](auto& f) { return f.first == name; }); };
        // The station stays visible, as if it were the album
        if (has("title") && !has("album")) for (auto& [name, value] : tags) if (name == "title") name = "album";
        std::erase_if(tags, [&](auto& f) { return has(f.first.c_str()); });
        tags.insert(tags.end(), song.begin(), song.end());
    }
    now.tags = tags;
    if (!heard_ || heard_->path != now.path || !(heard_->tags == now.tags) || !(heard_->info == now.info)) heard_ = std::make_shared<const Track>(std::move(now));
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
    if (pending_ && pending_->given) { // now, or after it was given up
        const TrackRef track = pending_->track;
        return await(track, pending_->position, false);
    }
    if (!lists_.queue().empty()) return next();
    const core::Playlist* p = lists_.find(active_);
    if (p && !p->items.empty()) playItem(active_, std::min(cursor_, p->items.size() - 1));
}
void Controller::playOrPause() {
    if (!playing_) return play();
    if (!status_.outputError.empty()) return restartOutput(); // which may work by now
    player_->pause(status_.state == State::Playing);
    status_ = player_->status();
    emit stateChanged();
}
void Controller::stop() { if (playing_ || pending_) ended(true); }
void Controller::next() {
    const auto c = choose(true);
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
    if (bitPerfect()) return report("The volume cannot be changed while \"Attempt bit-perfect output (exclusive mode)\" is on, under Preferences > Playback > Output");
    volume_ = std::clamp(decibels, -100.0, 0.0);
    if (player_) player_->setGain(volume_ <= -100 ? -1000 : volume_);
    emit optionsChanged();
}
void Controller::setOrder(int order) {
    lists_.order = core::Order(std::clamp(order, 0, 6));
    chooseNext();
    emit optionsChanged();
}
void Controller::setPlaybackFollowsCursor(bool on) {
    settings_->setValue("playback_follows_cursor", on);
    chooseNext();
    emit optionsChanged();
}
void Controller::setStopAfter(bool on) {
    stopAfter_ = on;
    settings_->setValue("stop_after_current", on);
    chooseNext();
    emit optionsChanged();
}

core::TitleFormat::Extra Controller::extra(uint64_t list, size_t index) {
    const auto playing = list ? lists_.playingItem() : lists_.playing();
    const core::Playlist* p = lists_.find(list ? list : playing.list);
    if (!list) index = playing.index;
    const bool here = playing_ && (!list || (list == playing.list && p && index < p->items.size() && p->items[index].id == playing.item));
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
        if (name == "queue_index" || name == "queue_indexes" || name == "queue_total") { // each only for queued tracks
            std::string all;
            if (p && index < p->items.size())
                for (size_t i = 0; i < lists_.queue().size(); ++i)
                    if (lists_.queue()[i].item == p->items[index].id && (all.empty() || name == "queue_indexes")) all += (all.empty() ? "" : ",") + std::to_string(i + 1);
            return all.empty() ? Value{"?", false} : Value{name == "queue_total" ? std::to_string(lists_.queue().size()) : all, true};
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
