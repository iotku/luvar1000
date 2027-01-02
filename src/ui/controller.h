// The player behind the windows: library, playlists, playback and settings. Lives in the main thread;
// files are read in others.
#pragma once
#include "file_history.h"
#include "hearing.h"
#include "secrets.h"
#include "audio/file_formats.h"
#include "audio/player.h"
#include "components/components.h"
#include "core/playlists.h"
#include "core/statistics.h"
#include "library/file_operations.h"
#include "library/library.h"
#include "library/playlist_store.h"
#include "library/statistics_store.h"
#include "library/watcher.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

#include <chrono>
#include <set>

namespace lv::ui {

QString withoutSecrets(const QString& text); // the names, passwords and keys that are part of addresses

inline QString qt(std::string_view s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
template <class T> requires std::is_same_v<T, core::Path> QString qt(const T& p) { return qt(std::string_view(p.str())); }
inline std::string std8(const QString& s) { return s.toUtf8().toStdString(); }

// What can fade, as the settings fading/NAME_in and fading/NAME_out have it, in ms
struct FadeKind { const char *name, *shown; audio::Player::Fades::One audio::Player::Fades::*which; int usual; };
inline constexpr FadeKind kFades[] = {{"pause", "Pause and stop", &audio::Player::Fades::pause, 100}, {"seek", "Seek", &audio::Player::Fades::seek, 100},
                                      {"manual", "Manual track change", &audio::Player::Fades::manual, 100}, {"automatic", "Automatic track change", &audio::Player::Fades::automatic, 0}};
inline constexpr int kLongestFade = 5000;
audio::Player::Fades fades(const QSettings& settings); // zeros if it is turned off

class SoundFeed;
class DescribedLink;

class Controller : public Hearing {
    Q_OBJECT

public:
    Controller(const std::string& libraryPath, const std::string& playlistsPath, QSettings* settings); // throws library::Error
    ~Controller() override;

    QSettings& settings() { return *settings_; }

    // Playlists. Change them through lists(), then call edited().
    core::Playlists& lists() { return lists_; }
    uint64_t active() const { return active_; } // the one shown
    void setActive(uint64_t list);
    void edited();
    void storeUnused(std::chrono::seconds age); // puts on disk what was removed that long ago, if it is large
    void addFiles(const QStringList& paths, uint64_t list, size_t at); // files, folders and playlist files; read in the background
    void openFiles(const QStringList& paths, const QString& playlist = {}); // instead of what is in the active playlist, or in the one with this name, and plays them
    void gather(const QStringList& paths, std::function<void(const std::vector<core::TrackRef>&)> found); // the same files with their tags, for something else than a playlist
    bool openFromOutside(const QStringList& paths); // as chosen in the preferences; whether that plays them
    static constexpr char kOpened[] = "Opened files"; // the playlist for them, unless another was chosen
    uint64_t listNamed(const QString& name); // the first one that does not fill itself, or a new one

    // Library
    library::Library& library() { return library_; }
    struct Scope { bool all = true; std::vector<std::string> folders, files; }; // all, or only these
    std::vector<core::TrackRef*> ownTracks(); // that are kept beside the playlists
    std::vector<core::TrackRef> resolveTracks(const std::vector<bridge::TrackData>& data, const std::function<void(const core::TrackRef&, const bridge::TrackData&)>& fresh = {}) const; // those of the library if they are in it; fresh: gets the others
    void refreshLists();   // from the library
    void giveBackMemory(); // that is free, to the system
    void rescan() { rescan(Scope{}); }
    void rescan(const Scope& scope);
    bool scanning() const { return scanning_ || nextScan_; }
    bool libraryLoaded() const { return loaded_; } // it is read after the windows are shown
    bool automatic() const { return settings_->value("library/automatic", true).toBool(); } // looks for changes by itself
    void watchFolders(); // after they or the setting changed; begins with the next scan
    using TagChanges = std::map<std::string, std::vector<std::string>>;
    void writeTags(const std::vector<core::Track>& tracks, const TagChanges& changes);
    void writeEach(std::vector<std::pair<core::Track, TagChanges>> work, std::vector<library::PictureChange> pictures = {}, std::function<void(bool good)> after = {}); // different ones for each, as one step to undo; the pictures are for all
    // The same step by step, for work with a progress window: the first from any thread, giving the file's tracks as they are now
    // Changes the file of a track, and reads it again. Throws
    std::vector<core::Track> changeNow(const core::Track& track, const std::function<void(const std::string& path)>& change) const;
    void tagsWritten(const std::vector<core::Track>& fresh);
    FileHistory& fileHistory() { return history_; } // what was done to files

    // Playback statistics, see core/statistics.h
    void changeStatistics(const std::vector<core::TrackRef>& tracks, const std::function<void(core::Statistic&, const core::Track&)>& change);
    void rate(const std::vector<core::TrackRef>& tracks, int rating) { changeStatistics(tracks, [rating](auto& s, auto&) { s.rating = rating; }); }

    size_t unread() const { return unread_; } // entries whose tags are still being read
    static QString fileTypes(); // for file dialogs, with those that components play
    void filesMoved(const std::map<std::string, std::string>& paths); // by old path; looks for new files too

    // Components. What they offer is found out in the background, and remembered.
    const std::vector<components::Offer>& offers() const { return offers_; }
    bool examining() const { return examining_ > 0; }
    void examineComponents();
    void installComponents(const QStringList& files);
    void removeComponent(const QString& name);
    bool turnedOff(const components::Component& component) const; // it stays installed, but nothing of it is used, and nothing of it runs
    void setTurnedOff(const QString& component, bool off);
    void setNative(const QString& component, bool on); // whether one that is there for both Windows and Linux is used without Wine
    // What plays files, the first one that knows a kind and is on. Those that are not in order go where they are put when new
    struct Decoder {
        QString id, name, component; // component: its name; empty for ours
        std::vector<std::string> extensions;
        bool settings = false, on = true;
    };
    std::vector<Decoder> decoding(const QStringList& order, const QStringList& off) const;
    std::vector<Decoder> decoding() const { return decoding(settings_->value("decoding/order").toStringList(), settings_->value("decoding/off").toStringList()); }
    void setDecoding(const QStringList& order, const QStringList& off); // by id. The track that plays is opened again if that changes what plays it
    // What a decoder of ours is told, see audio::ffmpegOptions()
    bool ffmpegOption(const audio::DecoderOption& o) const { return settings_->value(QString("decoder_ffmpeg/") + o.id, o.usual).toBool(); }
    void setFfmpegOptions(const std::map<std::string, bool>& now); // by id. The track that plays is opened again if that changes it
    std::shared_ptr<components::Decoders> decoders() const { std::lock_guard lock(decodersMutex_); return decoders_; } // null until componentsChanged()
    std::function<std::unique_ptr<audio::Source>(const audio::Track&)> opener() const; // for converting; usable from any thread while this exists
    // Writes the file that a component plays from a server to one that is there, as the server sends it, and returns how its name ends, such as
    // "flac", or an empty string. Not in the main thread. Throws std::exception
    std::string fetch(const std::string& address, const std::string& to, const std::function<bool()>& cancelled, const audio::Tell& tell) const;
    void fetchCover(const std::string& address, const std::string& to, const std::function<bool()>& cancelled) const; // the same for its cover, as a JPEG file

    // DSPs, in order. One whose component is gone stays, without a path.
    const std::vector<components::Dsp>& dsps() const { return dsps_; }
    void setDsps(std::vector<components::Dsp> dsps);
    void configureDsp(size_t index); // opens its window, if it is a component's
    void setDspPreset(size_t index, const bridge::Bytes& preset); // at once, for those built in
    static constexpr const char* kNoDsps = "Off"; // the preset that is always there
    QJsonObject dspPresets() const;     // chains by name
    QStringList dspPresetNames() const; // "Off" first
    QString dspPresetNow() const;       // the one that the chain equals, or none
    bool chooseDspPreset(const QString& name); // false if there is none
    void storeDspPreset(const QString& name);  // the chain as it is
    void removeDspPreset(const QString& name);
    std::vector<components::Offer> dspOffers() const; // ours, then those of components
    void setEqualizing(bool on);     // while DSPs of ours are being changed, that is to be heard soon. Each one who turns it on turns it off again
    const components::Offer* decoder() const; // the component that decodes what is heard; null for the built-in decoder
    static constexpr char kExcluded[] = "*.cue"; // at first
    QString excludedTypes() const { return settings_->value("library/exclude", kExcluded).toString(); }
    void setFileTypes(const QString& restrict, const QString& exclude); // of the library, as Library::setTypes() takes them
    void showFolders(); // after folders were added or removed: what was in them goes at once
    size_t openWindows() const { return windows_.size(); } // of components: preferences and libraries
    void openComponentSettings(const QString& name, uint32_t page = bridge::kEnd); // the component's; what changes is heard at once, from streams the next time
    // The same pages for a window of ours. A worker shows them; ready(host, problem) and the callbacks come in this thread.
    using HostRef = std::shared_ptr<components::Host>;
    bool settingsOpen(const QString& component) const; // in their own window
    void openPages(const components::Component& component, bridge::PageCallbacks callbacks, std::function<void(HostRef, QString)> ready);
    HostRef makeHost(const components::Component& component, bridge::PageCallbacks pages = {}); // in another thread; null if we are quitting. It is told nothing
    // The worker for windows that a component describes. own: one for this alone, as for preferences; otherwise the one that listens, if it does.
    // ready is called in this thread, perhaps at once. Give the worker back with closePages()
    using DescribedReady = std::function<void(HostRef host, DescribedLink* link, const QString& problem)>;
    // Those that come with the player do nothing until their settings are applied for the first time, or are taken over
    bool rests(const components::Component& component) const;
    void openDescribed(const components::Component& component, bool own, DescribedReady ready);
    void waitElsewhere(std::function<void()> work) { componentPool_.start(std::move(work)); } // what may have to wait for Wine
    void leave(const HostRef& host) { followers_.erase(host->id); } // it is not told of the player any more
    void closePages(HostRef host, std::shared_ptr<QThreadPool> work, bool patient); // once that work is done, which is not waited for long unless patient
    void settingsApplied(const std::string& path, bool changed, const QString& problem);
    // Whether a component has a worker all the time, to hear what is played. Its open windows and panels do in any case
    bool toldInBackground(const components::Offer& offer) const;
    void setToldInBackground(const QString& component, bool on);
    void openViewer(const QString& component, const QString& viewer); // a library that the component shows. What is chosen there goes into playlists
    void openVisual(const QString& component, const QString& id); // a visualisation that opens a window itself
    void runCommand(const QString& component, const QString& id, const std::vector<core::TrackRef>& tracks, const bridge::MenuWay& way = {}); // of a component, from the menu of tracks
    void runMain(const QString& component, const QString& id); // one of its commands in the menus of the window
    // What is in a command that is a group, for these tracks. ready() gets that or what is wrong: before this returns if a worker runs and is
    // quick, so that menus open complete, or later in this thread
    void listEntries(const QString& component, const QString& id, const std::vector<core::TrackRef>& tracks, std::function<void(const std::vector<bridge::MenuEntry>&, const QString& problem)> ready);
    size_t commandsRunning() const; // or their windows are open
    // Components change tags only if the user agrees, each time or once and for all. Until then nothing is written
    enum class TagAnswer { Once, Always, Refuse, Never };
    enum class TagRule { Ask, Always, Never };
    struct TagRequest {
        QString component;
        std::vector<std::pair<core::Track, TagChanges>> work;
        std::vector<std::pair<uint64_t, uint32_t>> from; // hosts, and their numbers for it
    };
    std::vector<const TagRequest*> tagRequests(const QString& component) const; // that wait for an answer
    QStringList componentsAsking() const;
    void answerTags(const QString& component, TagAnswer answer); // to all of these
    TagRule tagRule(const QString& component) const;
    void setTagRule(const QString& component, TagRule rule); // this answers what waits, too
    QString componentTitle(const QString& component) const; // as it calls itself, if it is one, and its file
    std::vector<components::Dsp> readDsps(const QJsonArray& saved) const;
    static QJsonArray writeDsps(const std::vector<components::Dsp>& dsps);

    // Playback
    using State = audio::Player::State;
    State state() const { return status_.state; }
    const audio::Player::Status& status() const { return status_; }
    core::TrackRef track() const { return heard_ ? heard_ : track_; } // being played, or null; a radio station has the tags of its song
    bool isPlaying(uint64_t list, uint64_t item) const { const auto p = lists_.playingItem(); return playing_ && p.list == list && p.item == item; }
    audio::Player::Stretch soundAfter(double time) const { return player_ ? player_->soundAfter(time) : audio::Player::Stretch{}; } // see Player
    bool isPlaying() const override { return state() == State::Playing; }
    audio::Player::Sound sound(size_t frames) const override { return player_ ? player_->sound(frames) : audio::Player::Sound{}; } // each channel
    core::TrackRef viewed() const; // what artwork and properties show: the selection or the playing track, as set
    // Whether output through that device, forced to be bit-perfect or not, meets what that needs. met: not set if it only shows while something plays
    struct Need { QString what; std::optional<bool> met; QString why; };
    std::vector<Need> bitPerfectNeeds(const QString& device, bool forced) const;
    bool hears(const QString& device, bool forced) const; // something plays like that now
    double volume() const { return bitPerfect() ? 0 : volume_; }       // decibels; 0 is unchanged, -100 is silence
    bool stopAfter() const { return stopAfter_; }
    // The tracks selected last, in whichever panel
    const std::vector<core::TrackRef>& selection() const { return selection_; }
    void setSelection(std::vector<core::TrackRef> tracks) { if (tracks.empty() && selection_.empty()) return; selection_ = std::move(tracks); emit selectionChanged(); }
    void setChosen(uint64_t list, std::vector<uint32_t> entries); // the same for components, which ask what is selected in the active playlist
    void setCursor(size_t index); // where Play starts in the active playlist, and with "Playback follows cursor" what plays next
    core::TitleFormat::Extra extra(uint64_t list = 0, size_t index = SIZE_MAX); // fields such as %playback_time%
    bool bitPerfect() const { return settings_->value("bit_perfect", false).toBool(); } // is forced: no DSPs, ReplayGain, fades or volume
    bool setBitPerfect(bool on); // whether that changed it, and opened the output anew
    void applyFades();    // after their settings changed
    void restartOutput(); // after the device changed
    // The devices to choose from, from those that were found: also those of PipeWire that are only gone as we use their card directly.
    // Remembers which card they belong to
    std::vector<audio::Device> devices(std::vector<audio::Device> found);
    // What is set for a device, by its name in the settings
    struct DeviceOptions { bool hidden = false; QString dsps; uint32_t bits = 0; bool operator==(const DeviceOptions&) const = default; }; // dsps: a preset, active once this device is chosen
    std::map<QString, DeviceOptions> deviceOptions() const;
    void setDeviceOptions(const std::map<QString, DeviceOptions>& options);
    bool setDevice(const QString& name, int buffer); // both as in the settings; whether that needs restartOutput()
    void reloadTrack();   // opens it again where it is, with what its decoder is set to now
    void changeReplayGain(); // after its settings changed
    void chooseStream(int stream); // of the file that plays, see audio::TrackInfo::streams. Remembered for it until the program ends
    void applyDop();
    void applyNetwork();
    void applyFfmpeg();
    // The proxy that is chosen here. Its password is in the desktop's password store, and known once that has answered
    struct Proxy {
        QString server;
        int port = 8080;
        QString user, password;
        bool login = false; // it wants these two
        SecretKey key() const { return {"proxy", QString("%1:%2").arg(server).arg(port), user}; }
    };
    Proxy proxy() const;
    void setProxy(const Proxy& proxy, bool typed); // typed: the password, else it stays
    void findProxyPassword(bool again = false);
    QString proxyNote() const; // where its password is, if not in the store
    Secrets& secrets() { return secrets_; }
    void applyAdvanced();
    const QStringList& messages() const { return messages_; } // problems, which are also shown in the status bar
    static constexpr int kConsole = 5000; // lines that it keeps
    const QStringList& console() const { return console_; }   // these, and what goes on
    void log(const QString& text); // only for the console
    // What is behind an address on the first server that answers, from another thread; then in this one, unless this ends before
    void fetch(const QStringList& servers, const QString& what, std::shared_ptr<std::atomic<bool>> stop, std::function<void(const QByteArray& text, const QString& problem)> then);

public slots:
    void play(); // resumes, or starts from the cursor
    void playItem(uint64_t list, size_t index);
    void playOrPause();
    void stop();
    void next();
    void previous();
    void playRandom();
    void seek(double seconds);
    void setVolume(double decibels);
    void setOrder(int order);
    void setStopAfter(bool on);
    void setOption(const QString& key, bool on) { settings_->setValue(key, on); emit optionsChanged(); }
    void resume(); // once, at the start: goes on where the program was closed, if that is wanted
    void setPlaybackFollowsCursor(bool on);
    void save();
    void leave(); // before the program ends: notes the place for resume(), stops and saves

signals:
    void listsChanged();     // contents, names or which there are
    void activeChanged();
    void libraryChanged();
    void libraryGrew(); // more of it has been read; files known before are the same
    void scanProgress(qulonglong done, qulonglong total); // total 0: still looking for files, done so far; 0, 0: finished
    void trackChanged();
    void songChanged(); // what track() says, though it is the same radio station
    void tagsChanged(); // of tracks here, maybe of the one that plays, which goes on. Before listsChanged()
    void selectionChanged();
    void componentsChanged();
    void mainCommandsChanged(); // how they look in the menus
    void componentSettingsChanged(const QString& path); // of its .dll. Workers that run have the old ones
    void dspsChanged();
    void dspPresetChanged(size_t index); // by setDspPreset()
    void dspPresetsChanged(); // which there are
    void dspPresetChosen();   // by chooseDspPreset(), after dspsChanged()
    void statisticsChanged(); // some time after changeStatistics(), once for many
    void artworkChanged(); // where it is looked for, or pictures in files
    void proxyChanged(); // its password is known, or where that is kept
    void styleChanged(); // how playlists look, or what the viewers follow
    void tagsAsked(const QString& component); // tagRequests() has more or less of it
    void helpWanted(); // on title formatting
    void tracksDropped(const std::vector<core::TrackRef>& tracks, const std::function<void()>& taken); // out of a window of a component, just now. taken: call it once they are in a playlist
    void preferencesWanted(const QString& page); // one of ours by its name, a component's by all from the top, on a line each
    void describedWanted(const QString& component, const QString& id); // a tree or text that a component describes is to be seen
    void listenerReplaced(const QString& path); // the worker of this component is another one from now on: let go of the old one
    void stateChanged();
    void positionChanged();
    void optionsChanged();   // order, volume, stop after current
    void message(const QString& text);
    void logged(const QString& line);
    void outputFailed(const QString& why); // paused; play() and playOrPause() try again

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void tick();
    void applyReplayGain();
    audio::Track forPlayer(const core::Track& track) const;
    std::map<std::string, int> streams_; // chosen, by path
    void hear(); // brings heard_ up to date
    void showColours(); // to components
    void showScreen();  // the same for which one we are on
    void tellScreen();
    QMetaObject::Connection screenChanges_;
    bridge::Screen screen_;
    QTimer away_; // since none of our windows has the focus
    void chooseNext();
    void listen(double heard, double sure = 0); // counts the track as played once enough was heard. sure: seconds that will be, too
    void keep(const core::Statistics::Entries& changed) const;
    void start(const core::TrackRef& track, double position = 0, bool paused = false);
    void keepPlace(); // for resume(), once
    bool placeKept_ = false;
    void ended(bool fade = false); // fade: out, if that is wanted, while everything else is done with it
    void report(const QString& text);
    audio::Player* player();
    void later(std::function<void()> work); // in another thread
    // keep: stays even if it cannot be read. one: not all that is in the file. tell: why it cannot be read
    struct Unread { core::TrackRef track; bool keep, one = false, tell = false; };
    void find(const QStringList& paths, std::function<void(const std::vector<core::TrackRef>&, const std::vector<Unread>&)> found); // if there are any
    void read(const std::vector<Unread>& tracks);
    void readAgain(); // what plays, if it could not be read so far
    void fill();
    void loadComponents();
    std::set<std::string> nativeComponents() const; // as setNative() said
    void endComponent(const std::string& path); // what runs of it, other than what plays just now
    void useOffers(std::vector<components::Offer> offers);
    void startChain(const std::string& changed = ""); // changed: the path of a component, which has to be loaded again
    std::shared_ptr<components::Chain> audible() const; // chain_, or null if it is not to be used or all in it are off
    void switched(size_t dsp, bool off); // by its component, in chain_
    // Windows of components, and those that listen to playback: component_windows.cpp
    struct WindowKey {
        std::string path;           // of the component
        std::string viewer, visual; // name of the library, or id of the visualisation. Both are empty for preferences
        auto operator<=>(const WindowKey&) const = default;
    };
    struct ComponentWindow {
        std::weak_ptr<components::Host> host; // null until it has a worker
        bool again = false;                   // opens anew once it is closed
        std::shared_ptr<SoundFeed> sound;     // for visualisations
    };
    // What the worker of a library or listener knows of us
    struct Follower {
        std::weak_ptr<components::Host> host;
        bool known = false; // follow() was called
        std::string listensFor; // the component, if it was started for that
        uint32_t skip = 0; // the track that an earlier worker heard of
        bool entries = false;                  // a component there wants to know what is in the playlists
        uint32_t commands = 0, nextKey = 1, number = 0;
        std::map<uint64_t, uint32_t> keys; // of playlists, by id
        std::map<uint64_t, uint64_t> told; // their revisions
        std::set<uint64_t> unsure;         // told, but perhaps ignored
        bool library = false;              // a component there wants to know what is in the library
        bool selection = false;            // a component there wants to know what is selected
        uint64_t chosen = 0;               // the number of what it was told
    };
    struct Chosen {
        uint64_t list = 0, revision = 0, number = 0;
        std::vector<uint32_t> entries;
    };
    Chosen chosen_;
    // A component that wants to know what is played has a worker as long as we run, from the first track on.
    // It also shows the component's library and plays with it, see Decoders, so that there is only one that
    // talks to a server and knows what is there. A mere decoder is only started for the files that it plays.
    struct Listener {
        HostRef host;                     // null while it starts
        std::vector<std::string> waiting; // libraries to open then
        uint32_t reported = 0;            // the track it was told of last
        std::chrono::steady_clock::time_point at; // when
        bool missed() const { return host && !host->alive() && host->ended() - at < std::chrono::seconds(1); } // it ended then, or had already, which does not show at once. The next one is to hear of it
        std::vector<DescribedReady> asked; // who wants it then
        int failures = 0;
        bool renew = false;               // with the next track, as it may know of too little
        bool starting = false, stale = false; // stale: to be started once more, as something changed
    };
    // The worker for commands on tracks stays for a while after one, as more may follow
    struct Commander {
        HostRef host;
        int running = 0;
        bool old = false; // its component or the settings changed
    };
    bool withCommander(const QString& component, const QString& id, std::function<void(components::Host&)> work, std::function<void(const QString& problem)> done); // work is in another thread, done in this one; whether a worker for it runs already
    void follow(uint64_t id, const HostRef& host, uint32_t skip, const std::string& listensFor = "");
    std::map<uint64_t, std::shared_ptr<DescribedLink>> links_; // by the id of the worker
    void use(const QString& component); // so that it does not rest
    void addLink(const HostRef& host, const QString& component, std::shared_ptr<DescribedLink> link);
    void openWindow(const components::Component& component, const std::string& viewer, uint32_t page = bridge::kEnd); // page: of the preferences
    void openWindow(const components::Component& component, const WindowKey& key, HostRef in, uint32_t page = 0); // null: in a worker of its own
    void closeVisuals(const std::function<bool(const std::string& path)>& which, bool again); // those with windows of their own
    void listen(const components::Component& component);
    void listenAll();                                // those that are missing, once track_ is known
    void restartListeners(const std::string& path = ""); // of this component, or all
    void closeWindows();
    void obey(uint64_t from, const QString& component, const bridge::PlayerCommand& command, const std::shared_ptr<const components::Given>& given);
    void changeTags(uint64_t from, const QString& component, const bridge::PlayerCommand& command, const components::Given& given);
    void settle(TagRequest request, bool allowed);
    std::vector<TagRequest> tagRequests_;
    void keepMainCommands(const components::Offer& offer);
    void dropCommanders(const std::string& path = ""); // of this component, or all, once they are done
    void followPlayback();
    // Folders of the library that only components know. In the thread of a scan
    void listFolderEach(const std::vector<components::Offer>& offers, const std::string& address, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& looking);
    void rescanAddresses();
    // For kinds of files: where ours, or FFmpeg before a decoder in native/, goes first, and what ours may not play
    struct Own { std::set<std::string> first, ffmpeg, off; };
    static std::unique_ptr<audio::Source> open(const audio::Track& track, bool dsd, components::Decoders& components, const Own& own, const std::function<void(const std::string&)>& failed);
    std::shared_ptr<const Own> own() const { std::lock_guard lock(decodersMutex_); return own_; }
    void useDecoders(const components::Decoders* before); // as they are set; before: whose workers go on
    void renewDecoders();
    void tellFollowers();
    void tellLibrary();
    std::string readers(const std::string& path) const; // for the library
    void loadLibrary();
    void scan(const Scope& scope);
    static void join(std::optional<Scope>& scope, const Scope& more);
    void rememberScan(); // so that one cut short by closing the program goes on at the next start
    std::unique_ptr<audio::Source> openTrack(const audio::Track& track); // these two in any thread
    std::vector<core::Track> readTracks(const std::string& path) const;
    void awaitProxy(const std::function<bool()>& stop = {}) const; // before a server is asked, not in the main thread
    void moveProxyPassword(); // out of the settings
    void saveProxyPassword(const SecretKey& key, const QString& password, std::function<void()> then);

    std::unique_ptr<QSettings> settings_;
    library::Library library_;
    library::PlaylistStore store_; // once it was read: only in storePool_, or while that rests
    QString store(const std::vector<core::Playlist>& lists); // what went wrong
    void saveSettings();
    std::unique_ptr<library::StatisticsStore> statistics_; // null if it cannot be used
    QTimer counted_; // until statisticsChanged()
    double listened_ = 0; // seconds of the track
    bool played_ = false; // it was counted
    Secrets secrets_;
    std::optional<QString> proxyPassword_; // not set: unknown
    std::optional<SecretKey> proxyAsked_;  // whose password the store was asked for
    Secrets::Result proxyStore_ = Secrets::Result::Good; // when it was asked last
    std::atomic<bool> proxyAwaited_{false};
    core::Playlists lists_;
    uint64_t active_ = 0;
    size_t cursor_ = 0;
    std::pair<uint64_t, uint64_t> at_, wanted_; // list and item: of the cursor, and where it was moved to since the track began
    QTimer moved_; // until the cursor rests
    core::Playlists::Choice choose(bool byUser);

    components::Store componentStore_;
    FileHistory history_;
    std::vector<components::Offer> offers_;
    std::string reload_; // the component whose settings changed, until its workers know them
    std::vector<std::string> componentTypes_; // files that components play, also those that are off
    QStringList refused_; // kinds of files that a component failed to play
    int examining_ = 0;
    uint64_t look_ = 0; // the last one at the components
    uint32_t openedBits_ = 0; // what player_ has as a limit
    mutable std::mutex decodersMutex_;
    std::shared_ptr<components::Decoders> decoders_;
    std::shared_ptr<const Own> own_ = std::make_shared<Own>();
    std::string decoderNames_; // changes when they do
    std::atomic<bool> dop_{false}; // DSD goes to the device as it is, raw or as DoP
    bool dopOnly_ = false;
    std::vector<components::Dsp> dsps_;
    std::shared_ptr<components::Chain> chain_; // null while there is none
    std::vector<size_t> inChain_;              // its DSPs, as indexes of dsps_
    std::atomic<uint64_t> chainVersion_{0};
    std::shared_ptr<components::Chain> built_; // the last one that was made, for the next. Only in chainPool_
    std::vector<std::function<void()>> closed_; // windows, while chainStarting_
    bool chainStarting_ = false;
    std::set<std::string> chainChanged_; // for startChain(), until one is ready
    int configuring_ = 0; // windows of chain_ that are open
    int equalizing_ = 0; // how many want that
    void adjust() { if (player_) player_->setAdjusting(configuring_ > 0 || equalizing_ > 0); }
    std::map<WindowKey, ComponentWindow> windows_;
    std::map<std::string, Listener> listeners_; // by component
    std::map<uint64_t, Follower> followers_;
    std::map<uint64_t, std::pair<std::string, Commander>> commanders_; // by the id of the host, with the component
    QTimer resting_; // when they go
    std::atomic<uint64_t> nextFollower_{1};
    std::mutex hostsMutex_;
    std::weak_ptr<components::Host> lister_;
    std::vector<std::weak_ptr<components::Host>> hosts_; // all, at once when they start
    QTimer tell_;
    QTimer share_; // when a component has put in many tracks: the library may have them, too
    size_t inserted_ = 0;
    QTimer emptied_; // when many entries have gone: gives their memory back once all have let go of them
    size_t entries_ = 0; // of all playlists
    struct { bool canSeek = false; double position = 0; std::chrono::steady_clock::time_point at; } told_; // to the followers
    uint32_t started_ = 0; // counts the tracks
    struct Pending {
        core::TrackRef track;
        double position;
        bool paused;
        std::shared_ptr<std::atomic<bool>> given{}; // up. Only there while it waits for its component, see await()
        std::chrono::steady_clock::time_point until{};
        ~Pending() { if (given) *given = true; }
        Pending(core::TrackRef t, double p, bool b) : track(std::move(t)), position(p), paused(b) {}
        Pending(const Pending&) = delete;
    };
    std::unique_ptr<Pending> pending_; // plays once the DSPs are ready, or its component is
    void await(const core::TrackRef& track, double position, bool paused);
    void tryPending();

    std::unique_ptr<audio::Player> player_, leaving_; // leaving_: was stopped, and fades out
    QTimer left_; // when that is over
    audio::Player::Status status_;
    core::TrackRef track_, heard_;
    std::vector<core::TrackRef> selection_;
    core::Playlists::Choice choice_;
    size_t queued_ = 0;   // the player's track that lists_ is at
    size_t errors_ = 0, failures_ = 0; // seen of this player; in a row
    double volume_ = 0;
    bool playing_ = false, stopAfter_ = false, failureTold_ = false;

    std::shared_ptr<library::Watcher> watcher_;
    bool watch_ = true;         // to be started with the next scan
    uint64_t watchVersion_ = 0;
    bool loaded_ = false, scanning_ = false;
    std::optional<Scope> nextScan_, thisScan_;
    const std::string run_;     // different each time the program runs
    std::atomic<bool> quit_{false};
    std::mutex readMutex_;
    std::unordered_map<const core::Track*, std::vector<core::TrackRef>> read_; // to be shown by fill()
    std::vector<core::TrackRef> readFrom_;                                     // keeps those keys alive
    QStringList readProblems_;
    size_t unread_ = 0;
    QThreadPool pool_, chainPool_, componentPool_; // what waits for Wine has its own
    QThreadPool windowPool_;           // and each window that is open
    QThreadPool tellPool_;             // one at a time, so in order
    QThreadPool statisticsPool_, storePool_; // save one after the other
    QThreadPool webPool_;              // for fetch()
    QThreadPool readPool_;             // and what waits for disks and networks
    QTimer fill_;
    std::string unusedFolder_;
    std::set<uint64_t> unusedFiles_;
    std::string unusedFile(uint64_t key) const;
    void clearUnused();
    void forgetUnused(uint64_t key); // its file
    bool fetchUnused(uint64_t key, std::vector<core::Item>& items);
    QTimer unusedTimer_;
    QTimer tick_, save_;
    void logPlayback(const audio::Player::Status& before);
    QStringList messages_, console_;
    QString sound_, chainError_, network_; // logged last
    bool buffering_ = false;
    QElapsedTimer waited_, scanned_;
};

} // namespace lv::ui
