// foobar2000 components: installing them, what they offer, and using them for playback.
// Those for Windows and those compiled for Linux need different workers; everything here hides that.
#pragma once
#include "audio/source.h"
#include "core/track.h"
#include "sources.h"

#include <utility>
#include <mutex>
#include <memory>
#include <functional>
#include <atomic>
#include <optional>
#include <map>
#include <set>
#include <filesystem>

namespace lv::bridge { class ChainHost; }

namespace lv::components {

bool usesWindows(); // whether those for Windows can be used: the build option WINDOWS_COMPONENTS
enum class Kind { Wine64, Wine32, Native }; // which worker it needs. Native: compiled for Linux, without Wine
const char* nameOf(Kind kind);              // such as "64-bit"

struct Component {
    std::string name; // of its folder and .dll or .so, such as foo_dsp_example
    std::string path; // the .dll or .so that is used
    Kind kind = Kind::Wine64;
    bool included = false; // comes with the player, so it cannot be removed
    bool both = false;     // there is a version for Windows and a native one
};

// The installed ones, a folder each.
class Store {
public:
    static std::string defaultFolder(); // <APP_NAME>/components in the user's data directory
    static std::vector<std::string> includedFolders(); // where those that come with the player may be. $LUVAR_INCLUDED_COMPONENTS replaces them, for tests
    explicit Store(std::string folder, std::vector<std::string> included = includedFolders()) : folder_(std::move(folder)), included_(std::move(included)) {}

    // By name. Of those for Windows, 64-bit versions are preferred. native: names of those that are to be used without Wine
    // although there is a version for Windows, too
    std::vector<Component> list(const std::set<std::string>& native = {}) const;
    // A .fb2k-component or .zip archive, a .dll or a .so. Replaces an older version. Throws std::runtime_error.
    Component install(const std::string& file);
    void remove(const std::string& name);

private:
    const std::string folder_;
    const std::vector<std::string> included_;
};

// How to start a worker. $LUVAR_WORKER replaces the whole command, for tests.
bridge::WorkerOptions workerOptions(Kind kind); // throws std::runtime_error if there is no worker

// What a component provides. Asking may start Wine, so the answer is worth keeping.
struct Offer {
    Component component;
    std::vector<bridge::ComponentVersion> versions; // what it calls itself; a .dll may hold several components
    std::vector<bridge::DspInfo> dsps;
    std::vector<std::string> decoders;   // names
    std::vector<bridge::SettingsPage> settings; // its preferences
    std::vector<std::string> viewers;    // names of the libraries it can show
    std::vector<bridge::VisualInfo> visuals; // visualisations and other panels
    std::vector<bridge::TrackCommand> commands; // for the menu of tracks
    std::vector<bridge::MainCommand> main;      // in the menus of the window
    std::string folder;                  // how addresses of its own folders begin, for the library; empty if unknown
    bool listens = false;                // wants to know what is played
    std::vector<std::string> extensions; // that these play, in lower case
    std::vector<bridge::Described> described; // of a native one: windows that we draw. The pages are also in settings, in this order, the trees in viewers, and trees and texts in visuals
    std::string problem;                 // why it cannot be used, if so
    const bridge::Described* describedAs(const std::string& id) const; // null if there is none
    const bridge::Described* describedPage(size_t n) const;            // of settings
    // Whether menus have it. Some have a panel for each of their DSPs, whose settings are in the DSP manager
    bool lists(const bridge::VisualInfo& v) const { return v.visual || dsps.empty() || describedAs(v.id); }
    bool onlyVisual() const; // there is no use for it while none of its visualisations is open
};
// A worker for one component, to show its windows, to tell it what is played, and to decode with it.
class Host {
public:
    // What the user does in a library may add to playlists or play something. onCommand is told, in any thread.
    // supply: what decodes the tracks that a component works on, and has their covers; given: gets to know those of runCommand()
    explicit Host(const Component& component, bridge::WorkerClient::CommandCallback onCommand = {}, bridge::PageCallbacks pages = {}, Supply supply = {}, std::shared_ptr<Given> given = {}, bridge::WorkerClient::ViewCallback onView = {});
    ~Host() { sources_.stop(); } // it answers through the worker
    bool openSettings(uint32_t page);             // until they are closed; whether something changed, which workers started from then on see
    // The same pages inside a window of ours, see WorkerClient
    void showPage(uint32_t page, uint32_t width, uint32_t height);
    void pageInput(const bridge::PageInput& input) { worker_.pageInput(input); }
    bool applyPages() { return worker_.applyPages(); }
    void resetPage() { worker_.resetPage(); }
    void openViewer(const std::string& viewer);   // a library, until its window is closed
    void openVisual(const std::string& id);       // a visualisation with a window of its own, until that is closed
    void play(const core::Track& track) { given_->play(track); } // before tell() says so
    std::vector<bridge::MenuEntry> listEntries(const std::string& id, const std::vector<std::shared_ptr<const core::Track>>& tracks); // of a command that is a group
    void runCommand(const std::string& id, const std::vector<std::shared_ptr<const core::Track>>& tracks, const bridge::MenuWay& way = {}); // until its windows are closed and its work is done
    std::vector<bridge::MainCommand> runMain(const std::string& id); // the same for one of the menus of the window. All of them as they are then
    void showPanel(const std::string& id, const bridge::Bytes& settings, uint32_t width, uint32_t height); // any other, inside a window of ours
    void sound(const bridge::SoundData& sound) { worker_.sound(sound); }
    // Windows that it describes, see WorkerClient
    uint32_t openDescribed(const std::string& id) { return worker_.openDescribed(component_.path, id); }
    void send(const bridge::ViewInput& input) { worker_.send(input); }
    void film() { worker_.film(); } // for a video, before showPanel(). See WorkerClient
    void filmFrom(uint32_t rate, uint32_t width, uint32_t height) { worker_.filmFrom(rate, width, height); }
    void filmStep(uint32_t number, const bridge::SoundData& sound) { worker_.filmStep(number, sound); }
    // The tracks in a folder that only this component knows; none if it does not. May take minutes
    bool listFolder(const std::string& address, const std::function<void(core::Track&&)>& take, const std::function<void(size_t)>& progress);
    std::optional<std::vector<core::Track>> listFolder(const std::string& address, const std::function<void(size_t)>& progress);
    void listen();                                // what tell() says of playback goes to the component from now on
    void answerTags(uint32_t number, bridge::TagResult result) { worker_.answerTags(number, result); }
    void tell(const bridge::PlayerState& state) { worker_.setPlayer(state); }
    // What is in the library, or what is different since the last time. One after the other
    void tellLibrary(const std::shared_ptr<const std::vector<core::Track>>& tracks);
    void raise(uint32_t page) { worker_.raiseWindow(0, page); }     // the open window, to the front
    void close() { worker_.closeWindow(); }       // it, as the user does, so what it remembers is kept
    void kill() { worker_.kill(); }               // an open window then throws
    bool alive() const { return worker_.alive(); }
    std::chrono::steady_clock::time_point ended() const { return worker_.ended(); }
    pid_t pid() const { return worker_.pid(); }
    uint64_t id = 0; // for whoever makes it
private:
    friend class Decoders;
    std::vector<bridge::TrackData> give(const std::vector<std::shared_ptr<const core::Track>>& tracks);
    const Component component_;
    std::vector<std::pair<uint64_t, uint64_t>> toldLibrary_; // the trackKey() of each track, sorted, and a number for all that is known of it
    const std::shared_ptr<Given> given_;
    Sources sources_;
    bridge::WorkerClient worker_;
};
bridge::TrackData fromTrack(const core::Track& track); // for tell()
core::Track toTrack(const bridge::TrackData& data);
core::Track toTrack(const bridge::TrackData& data, core::Packer& packer); // for many: what they have in common is kept once
std::vector<Offer> examine(const std::vector<Component>& which);

struct Dsp {
    Component component;
    std::string guid, name;
    bool hasConfig = false;
    bridge::Bytes preset;
    bool off = false; // it stays in its place, but changes nothing
};

// What the player itself has, without Wine. It looks like a component that is always there.
const Offer& builtIn();
bool isBuiltIn(const Component& component);
std::string aboutBuiltIn(const std::string& guid); // what one of its DSPs does
const bridge::DspInfo& builtIn(const std::string& guid);
const bridge::DspInfo& equalizer(); // among them; its preset is that of audio::EqualizerBands
const bridge::DspInfo& resampler(); // and of audio::ResamplerSettings

// DSPs in a row, in as few workers as their order allows.
class Chain : public bridge::Processor {
public:
    // strict: a worker that dies throws from process(), as a file must not silently lack an effect.
    // Otherwise audio passes unchanged while it restarts.
    // onSwitched: a component switched one of these, in any thread; not if strict
    // before: what this replaces. Its workers go on in this one, so it sounds like this one from now on. Some components refuse to
    // run twice at a time. Those that have one of the components changed, which are paths, are replaced. One of these at a time; not if strict
    explicit Chain(const std::vector<Dsp>& dsps, bool strict = false, const std::function<void(size_t dsp, bool off)>& onSwitched = {}, const Chain* before = nullptr, const std::set<std::string>& changed = {});
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags = 0) override;
    void reset() override;
    bool redirect(uint32_t from, uint32_t to) override;
    bridge::Bytes configure(size_t dsp); // opens its window and waits until it is closed; not if strict or built in
    void raiseWindow(size_t dsp);        // to the front; throws if it is not open
    void set(size_t dsp, const bridge::Bytes& preset); // at once, for those built in
    void kill();                         // ends the workers at once, and so configure()
    std::string lastError() const;       // of the workers
    std::optional<size_t> find(const Chain& other, size_t dsp) const; // where a component's DSP of another one is here, in the same worker
    void closeAllBut(const Chain* next); // the windows of workers that next does not have

private:
    struct Worker { std::shared_ptr<bridge::ChainHost> host; Kind kind; std::map<std::string, std::filesystem::file_time_type> loaded; }; // loaded: components it has had, and how old their files were
    std::vector<std::unique_ptr<bridge::Processor>> parts_;
    std::vector<Worker> workers_; // the same, unless strict
    struct Place { bridge::ChainHost* host = nullptr; uint32_t index = 0; std::function<void(const bridge::Bytes&)> set{}; }; // set: of our own
    std::vector<Place> where_; // of each DSP
};

// Plays files through the decoders in offers, of which the first goes first. Thread-safe.
// Components can take a lot of memory, such as for a list of all the songs on a server. So one that also
// listens has a single worker for everything but preferences: that of host(). The others share one.
class Decoders {
public:
    using Start = std::function<std::shared_ptr<Host>(const Component&)>; // throws, or null if there is to be none any more
    // before: those that this replaces; workers of components that listen are kept
    explicit Decoders(const std::vector<Offer>& offers, Start start = {}, const Decoders* before = nullptr);
    ~Decoders();
    bool handles(const std::string& path) const; // without starting anything; also all addresses but those on the web, which open() may refuse
    bool plays(const std::string& path) const;   // asks the components, which may take a while
    std::unique_ptr<audio::Source> open(const audio::Track& track, bool dsd);
    std::vector<core::Track> read(const std::string& path); // for the library
    void fetch(const std::string& address, const std::string& to, const std::function<bool()>& cancelled, const audio::Tell& tell); // see audio::ComponentDecoders
    std::vector<std::string> extensions() const;
    // The cover of an address that only a component knows, as the bytes of a picture; empty if there is none or
    // unwanted() says that it is not needed any more. This may wait for a server
    bridge::Bytes artwork(const std::string& address, const std::function<bool()>& unwanted = {}) const;
    std::shared_ptr<Host> host(const Component& component) const; // of one that listens; starts it if need be
    // host() of this component, or all, is another one from now on. The old one ends when nobody uses it, but not before
    // tidy() or host(), which may take a while.
    void renew(const std::string& component = "") const;
    void tidy() const;

private:
    struct Own { // the worker of a component that listens
        std::mutex mutex;
        std::shared_ptr<Host> host;
        std::atomic<bool> old{false}; // host is
        std::shared_ptr<Host> get(const Component& component, const Start& start);
    };
    audio::ComponentDecoders* find(const std::string& path) const; // for an address, this may start a worker
    std::map<std::string, audio::ComponentDecoders*> by_; // extension
    std::vector<std::pair<std::string, std::unique_ptr<audio::ComponentDecoders>>> all_; // with the beginning of addresses that they are known for
    std::map<std::string, std::shared_ptr<Own>> own_; // by component
    const Start start_;
};

} // namespace lv::components
