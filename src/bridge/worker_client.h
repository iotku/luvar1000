// Runs audio components in a separate worker process, under Wine or not, and talks to it over pipes.
#pragma once
#include "processor.h"
#include "protocol.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sys/types.h>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace lv::bridge {

// The process died, hung, or broke the protocol. The client object is finished.
struct WorkerGone : std::runtime_error { using std::runtime_error::runtime_error; };
// The worker refused one request and is still usable.
struct WorkerError : std::runtime_error { using std::runtime_error::runtime_error; };

struct DspInfo {
    std::string path; // component that provides it
    std::string guid; // 32 hex digits, in wire order
    std::string name;
    bool hasConfig = false;
    Bytes defaultPreset;
};
struct Stage { std::string path; Bytes preset; bool off = false; }; // off: sound passes it by, but its settings can be open

// Our own prefix, so that the user's ~/.wine (which may be 32-bit only) is never touched:
// $LUVAR_WINEPREFIX, else <APP_NAME>/wine in the user's data directory.
std::string defaultWinePrefix();

struct InputInfo {
    std::string path; // component that provides it
    std::string guid; // 32 hex digits, in wire order
    std::string name;
};
struct InputList {
    std::vector<InputInfo> inputs;
    std::vector<std::string> masks; // e.g. "*.FLAC;*.OGA"
};
struct OpenedInput {
    uint32_t handle = 0;
    uint32_t subsongs = 0;
    bool canSeek = false;
    double length = 0; // seconds; 0 if unknown
    // Decibels and linear peaks; NaN if absent.
    double trackGain = 0, albumGain = 0, trackPeak = 0, albumPeak = 0;
    using Fields = bridge::Fields;
    Fields tech, tags;
    // Set if the component leaves this to a decoder of the player: a file, or an address on the web with
    // the headers to send, each ending in a line break. Then there is no handle.
    std::string elsewhere, headers;
};

// Where a page is in a tree of preferences, itself included, such as {"Tools", "Name"}
using SettingsPage = std::vector<std::string>;
// folder: how addresses begin that listFolder() takes, such as "scheme://"; empty if that is not known
struct ComponentVersion { std::string name, version, about; bool operator==(const ComponentVersion&) const = default; }; // what it says of itself; about: such as its author and license
struct VisualInfo {
    std::string id;     // 32 hex digits
    std::string name;
    bool panel = true; // for a window of ours; otherwise it opens one itself
    bool visual = true; // a visualisation; a panel may also show something else, such as lyrics
};
struct ViewerList { std::vector<std::string> names; std::string folder; };

struct PageCallbacks { // in a thread of the client
    std::function<void(PagePicture)> picture;
    std::function<void(PageChoices)> choices;
    std::function<void(std::string)> copied; // for the clipboard
    std::function<void(PageMenu)> menu;
    std::function<void(Bytes)> changed;      // the settings of a panel, to be kept for the next time
    std::function<void(bool)> typing;        // whether what has the focus in a panel takes text
    std::function<void(FilmPicture)> film;   // after filmStep()
};

// Sets an environment variable, or removes it (null). Workers are started in any thread and copy the environment, so nothing else may change it meanwhile
void setEnvironment(const char* name, const char* value);

struct WorkerOptions {
    std::vector<std::string> command; // e.g. {"wine", "/path/luvar-worker64.exe"}
    std::string workingDir;
    std::string settingsFolder;       // where components keep their settings; empty: not at all
    std::string winePrefix;           // empty: defaultWinePrefix()
    std::chrono::milliseconds startTimeout{180000}; // first run creates the Wine prefix; stopping it midway breaks 32-bit
    std::chrono::milliseconds callTimeout{10000};
    bool native = false;              // a program for Linux. It gets paths as they are, and there is no Wine prefix for it
};

// For the windows of all workers, those that run and those that start later. May wait for them, but not for long
void setColours(const Colours& colours);
void setScreen(const Screen& screen); // likewise

// Thread-safe. Any number of threads may have requests in flight.
class WorkerClient : public Processor {
public:
    using PresetCallback = std::function<void(uint32_t stage, const Bytes& preset)>;
    using CommandCallback = std::function<void(PlayerCommand command)>; // of a component to the player; in a thread of the client

    using SwitchCallback = std::function<void(uint32_t stage, bool off)>; // a component switched a DSP of the chain

    using QuestionCallback = std::function<void(SourceQuestion question)>; // wants an answer(), but not in this thread, which is one of the client

    using ViewCallback = std::function<void(ViewEvent event)>; // about a window that a component describes; the same. If the worker ends, each that is open gets Closed, with the reason as its problem

    // Files, components and folders are Unix paths everywhere, also in tracks. A worker under Wine is told toWinePath() of them. What
    // is no such path stays as it is: addresses, and what toWinePath() has made already
    explicit WorkerClient(WorkerOptions options, PresetCallback onPresetChanged = {}, CommandCallback onCommand = {}, PageCallbacks pages = {}, SwitchCallback onSwitched = {}, QuestionCallback onQuestion = {}, ViewCallback onView = {});
    ~WorkerClient() override;
    WorkerClient(const WorkerClient&) = delete;
    WorkerClient& operator=(const WorkerClient&) = delete;

    std::vector<DspInfo> listDsps(const std::string& component);
    void setChain(const std::vector<Stage>& stages);
    ProcessResult process(const std::vector<Chunk>& in, uint32_t flags = 0) override;
    void reset() override;
    Bytes preset(uint32_t stage);
    void setPreset(uint32_t stage, const Bytes& preset);
    Bytes configure(uint32_t stage); // blocks until the user closes the dialog
    void raiseWindow(uint32_t stage = 0, uint32_t page = kEnd); // brings its open dialog, or that of openSettings() (at that page) or openViewer(), to the front; throws if there is none
    void closeWindow(uint32_t stage = 0); // asks the same window to close

    // Preferences of a component. Workers that already run do not see changes.
    std::vector<SettingsPage> listSettings(const std::string& component);
    bool openSettings(const std::string& component, const std::string& title, uint32_t page = 0); // starts at that page, and blocks until the user closes the window; whether something changed

    // The same pages, for a window of ours. Those shown before keep what was changed there until it is applied.
    std::pair<uint32_t, uint32_t> showPage(const std::string& component, uint32_t page, uint32_t width, uint32_t height); // the least size that it needs
    void pageInput(const PageInput& input); // does not wait for the worker
    bool applyPages();                      // may ask the user something, so may take long; whether something changed
    void resetPage();                       // the one shown

    // Windows in which a component shows a library of its own.
    ViewerList listViewers(const std::string& component);
    std::vector<ComponentVersion> listVersions(const std::string& component); // one .dll may hold several
    void openViewer(const std::string& component, const std::string& viewer, const std::string& title); // blocks until the user closes it
    // Visualisations. A worker shows one panel, from then on. Pictures and input are as with pages, being page 0,
    // but the next picture only comes after PageInput::Drawn
    std::vector<VisualInfo> listVisuals(const std::string& component);
    void openVisual(const std::string& component, const std::string& id); // its own window; blocks until the user closes it
    std::pair<uint32_t, uint32_t> showPanel(const std::string& component, const std::string& id, const Bytes& settings, uint32_t width, uint32_t height); // the least size it needs. No settings: the usual ones
    void sound(const SoundData& sound); // does not wait for the worker
    // For a video: film() before showPanel(). Until filmFrom(), once, it is a panel as any other. Then each filmStep() gets one
    // picture, in this order. Several may be asked for ahead
    void film();
    void filmFrom(uint32_t rate, uint32_t width, uint32_t height);
    void filmStep(uint32_t number, const SoundData& sound); // does not wait
    // What components do with tracks
    std::vector<TrackCommand> listCommands(const std::string& component);
    std::vector<MainCommand> listMain(const std::string& component); // in the menus of the player's window
    std::vector<MainCommand> runMain(const std::string& component, const std::string& id); // as runCommand(). All of them as they are then
    std::vector<MenuEntry> listEntries(const std::string& component, const std::string& id, const std::vector<TrackData>& tracks); // of a command that is a group, for these tracks. The text has no letters to press
    void runCommand(const std::string& component, const std::string& id, const std::vector<TrackData>& tracks, const MenuWay& way = {}); // way: to an entry of a group. Blocks until that is done, and its windows are closed.
    // Windows that a component describes and we draw, see Described. What is in one comes to the ViewCallback, perhaps before openDescribed() returns
    std::vector<Described> listDescribed(const std::string& component);
    uint32_t openDescribed(const std::string& component, const std::string& id); // the number of the new view
    void send(const ViewInput& input); // does not wait for the worker
    void answer(const SourceAnswer& answer); // does not wait for the worker
    void answerTags(uint32_t number, TagResult result); // PlayerCommand::Tag, by its index. The same
    // Components that want to know what is played, such as those that report it to a server
    bool listens(const std::string& component);
    void setLibrary(const LibraryPart& part); // for a PlayerCommand::Library
    void listen(const std::string& component); // from now on it is told
    void setPlayer(const PlayerState& state); // does not wait for the worker

    // All tracks in a folder that only the component knows, such as "scheme://name"; false if it does not know it.
    // May take minutes. each() and progress(done) come from this thread.
    bool listFolder(const std::string& component, const std::string& address, const std::function<void(TrackData&&)>& each, const std::function<void(size_t)>& progress = {});

    // The front cover of a track that only the component knows, as the bytes of a picture; empty if it has none.
    // This may wait for a server. Once unwanted() says so, it returns empty, and the worker goes on as before.
    Bytes findArtwork(const std::string& component, const std::string& address, const std::function<bool()>& unwanted = {});

    // Decoding. file is a path or an address; subsong counts from 0.
    bool plays(const std::string& component, const std::string& file); // goes by the name only
    InputList listInputs(const std::string& component);
    OpenedInput openInput(const std::string& component, const std::string& file, uint32_t subsong = 0, uint32_t flags = kPlayback);
    std::vector<Chunk> readInput(uint32_t handle, uint32_t minFrames); // empty at the end
    void seekInput(uint32_t handle, double seconds);
    void closeInput(uint32_t handle);

    void kill() { fail("stopped"); } // ends the process at once; whoever waits for it gets WorkerGone
    bool alive() const;
    std::chrono::steady_clock::time_point ended() const; // when that was noticed
    const std::string& ident() const { return ident_; }
    uint32_t pointerBits() const { return bits_; }
    pid_t pid() const { return pid_; }

private:
    struct Reply { Msg type; Bytes payload; };
    struct Pending { std::condition_variable cv; std::unique_ptr<Reply> reply; };

    friend void setColours(const Colours& colours);
    friend void setScreen(const Screen& screen);
    std::string path(const std::string& given) const; // as this worker is told it
    TrackData path(TrackData track) const;
    Writer onTracks(const std::string& component, const std::string& id, const std::vector<TrackData>& tracks) const;
    void sendColours(const Colours& colours);
    void sendScreen(const Screen& screen);
    void spawn();
    void readLoop();
    void fail(const std::string& why);
    void shutdown();
    std::unique_lock<std::mutex> freeFiles(); // see loaded_files.h
    std::string write(Msg type, uint32_t id, const Bytes& payload); // what went wrong, if so
    Bytes call(Msg type, const Bytes& payload, Msg expected, std::chrono::milliseconds timeout, const std::function<bool()>& unwanted = {});

    WorkerOptions opt_;
    PresetCallback onPreset_;
    CommandCallback onCommand_;
    PageCallbacks pages_;
    SwitchCallback onSwitched_;
    QuestionCallback onQuestion_;
    ViewCallback onView_;
    pid_t pid_ = -1;
    int in_ = -1, out_ = -1;
    std::string ident_;
    uint32_t bits_ = 0;
    std::atomic<bool> startsDsps_{false}; // the next block may, see loaded_files.h
    std::atomic<bool> closing_{false}; // by us
    std::thread reader_;
    std::mutex writeMutex_;
    mutable std::mutex mutex_; // guards everything below
    std::map<uint32_t, Pending*> pending_;
    std::set<uint32_t> unwanted_; // requests that nobody waits for any more
    std::set<uint32_t> views_; // that are open
    uint32_t nextId_ = 1;
    std::string dead_; // reason; empty while the worker is usable
    std::chrono::steady_clock::time_point ended_;
    std::mutex filmMutex_; // for these
    std::shared_ptr<const uint8_t> filmPlaces_; // the file for its pictures, if any
    uint32_t filmWidth_ = 0, filmHeight_ = 0;
    struct SharedFile { // that both have open
        std::shared_ptr<const uint8_t> data; // null: there is no room
        std::string name; // until the worker has it open, too. Empty: it is gone
        SharedFile() = default;
        SharedFile(const char* kind, size_t size);
        SharedFile(SharedFile&& o) noexcept { *this = std::move(o); }
        SharedFile& operator=(SharedFile&& o) noexcept { std::swap(data, o.data); std::swap(name, o.name); return *this; }
        ~SharedFile() { remove(); }
        void remove();
    };
    std::string newPanelFile(uint32_t width, uint32_t height); // what the worker is told
    SharedFile panel_; // for the pictures of a panel
    uint32_t panelFile_ = 0, panelWidth_ = 0, panelHeight_ = 0; // its number
    bool panelShown_ = false;
};

// Z:\ path for a Unix path, which every default Wine prefix maps to /. Addresses stay as they are.
std::string toWinePath(const std::string& unixPath);

} // namespace lv::bridge
