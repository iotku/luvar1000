// Keeps a component chain running. If the worker dies, audio passes through
// unprocessed while a replacement starts in the background.
#pragma once
#include "worker_client.h"

#include <atomic>

namespace lv::bridge {

class ChainHost : public Processor {
public:
    enum class State { Running, Restarting, GaveUp };

    ChainHost(WorkerOptions options, std::vector<Stage> stages, WorkerClient::SwitchCallback onSwitched = {}); // of a DSP, in any thread
    ~ChainHost() override;

    // The same worker with another chain, so that no two of them have the same component, which not each of them can stand.
    // It waits for the worker, and is for one thread at a time. False if a new one is needed: a window is open for what
    // changes, or the worker is gone or refuses. Then end() this one first
    bool use(const std::vector<Stage>& stages, WorkerClient::SwitchCallback onSwitched);
    void end();                              // for good: its windows are closed, and sound passes through from now on
    bool open() const { return open_ > 0; }  // a window

    // Call from the audio-ahead thread, never from a real-time callback.
    ProcessResult process(const std::vector<Chunk>& in, uint32_t flags = 0) override;
    void reset() override; // forgets audio the chain is holding; same thread as process

    Bytes configure(uint32_t stage); // blocks; run it off the audio thread
    void raiseWindow(uint32_t stage) { if (auto w = current()) w->raiseWindow(stage); else throw WorkerGone("the component worker is restarting"); }
    void kill() { if (auto w = current()) w->kill(); } // see WorkerClient
    std::vector<Stage> stages() const;
    State state() const { return state_; }
    std::string lastError() const;
    pid_t pid() const;

private:
    std::shared_ptr<WorkerClient> start(const WorkerOptions& options);
    std::shared_ptr<WorkerClient> current() const;
    void lost(const std::shared_ptr<WorkerClient>& which, const std::string& why);

    static constexpr int kMaxRestarts = 3; // within kWindow, then stay bypassed
    static constexpr std::chrono::seconds kWindow{60};

    const WorkerOptions opt_;
    mutable std::mutex mutex_;
    WorkerClient::SwitchCallback onSwitched_;
    std::vector<Stage> stages_, given_; // given_: before its windows changed something
    std::atomic<int> open_{0};
    bool ended_ = false;
    std::shared_ptr<WorkerClient> worker_;
    std::string error_;
    std::vector<std::chrono::steady_clock::time_point> restarts_;
    std::atomic<State> state_{State::Running};
    std::thread restarter_;
};

} // namespace lv::bridge
