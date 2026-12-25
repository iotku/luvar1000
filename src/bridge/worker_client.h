// Runs Windows audio components in a separate worker process and talks to it over pipes.
#pragma once
#include "protocol.h"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <sys/types.h>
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
struct Stage { std::string path; Bytes preset; };
struct ProcessResult { double latency = 0; std::vector<Chunk> chunks; };

// What audio can be sent through.
class Processor {
public:
    virtual ~Processor() = default;
    virtual ProcessResult process(const std::vector<Chunk>& in, uint32_t flags = 0) = 0;
    virtual void reset() = 0; // forgets audio it is holding
};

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
    using Fields = std::vector<std::pair<std::string, std::string>>; // a tag with several values repeats
    Fields tech, tags;
};

struct WorkerOptions {
    std::vector<std::string> command; // e.g. {"wine", "/path/luvar-worker64.exe"}
    std::string workingDir;
    std::string settingsFolder;       // where components keep their settings; empty: not at all
    std::string winePrefix;           // empty: defaultWinePrefix()
    std::chrono::milliseconds startTimeout{180000}; // first run creates the Wine prefix; stopping it midway breaks 32-bit
    std::chrono::milliseconds callTimeout{10000};
};

// Thread-safe. Any number of threads may have requests in flight.
class WorkerClient : public Processor {
public:
    using PresetCallback = std::function<void(uint32_t stage, const Bytes& preset)>;

    explicit WorkerClient(WorkerOptions options, PresetCallback onPresetChanged = {});
    ~WorkerClient() override;
    WorkerClient(const WorkerClient&) = delete;
    WorkerClient& operator=(const WorkerClient&) = delete;

    std::vector<DspInfo> listDsps(const std::string& path);
    void setChain(const std::vector<Stage>& stages);
    ProcessResult process(const std::vector<Chunk>& in, uint32_t flags = 0) override;
    void reset() override;
    Bytes preset(uint32_t stage);
    void setPreset(uint32_t stage, const Bytes& preset);
    Bytes configure(uint32_t stage); // blocks until the user closes the dialog
    void raiseWindow(uint32_t stage = 0); // brings its open dialog, or that of openSettings(), to the front; throws if there is none

    // Preferences of a component. Workers that already run do not see changes.
    std::vector<std::string> listSettings(const std::string& component); // the names of its pages
    bool openSettings(const std::string& component, const std::string& title); // blocks until the user closes the window; whether something changed

    // Decoding. file is a Windows path (see toWinePath); subsong counts from 0.
    InputList listInputs(const std::string& component);
    OpenedInput openInput(const std::string& component, const std::string& file, uint32_t subsong = 0, uint32_t flags = kPlayback);
    std::vector<Chunk> readInput(uint32_t handle, uint32_t minFrames); // empty at the end
    void seekInput(uint32_t handle, double seconds);
    void closeInput(uint32_t handle);

    void kill() { fail("stopped"); } // ends the process at once; whoever waits for it gets WorkerGone
    bool alive() const;
    const std::string& ident() const { return ident_; }
    uint32_t pointerBits() const { return bits_; }
    pid_t pid() const { return pid_; }

private:
    struct Reply { Msg type; Bytes payload; };
    struct Pending { std::condition_variable cv; std::unique_ptr<Reply> reply; };

    void spawn();
    void readLoop();
    void fail(const std::string& why);
    void shutdown();
    Bytes call(Msg type, const Bytes& payload, Msg expected, std::chrono::milliseconds timeout);

    WorkerOptions opt_;
    PresetCallback onPreset_;
    pid_t pid_ = -1;
    int in_ = -1, out_ = -1;
    std::string ident_;
    uint32_t bits_ = 0;
    std::thread reader_;
    std::mutex writeMutex_;
    mutable std::mutex mutex_; // guards everything below
    std::map<uint32_t, Pending*> pending_;
    uint32_t nextId_ = 1;
    std::string dead_; // reason; empty while the worker is usable
};

// Z:\ path for a Unix path, which every default Wine prefix maps to /.
std::string toWinePath(const std::string& unixPath);

} // namespace lv::bridge
