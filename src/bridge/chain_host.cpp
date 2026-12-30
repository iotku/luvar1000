#include "chain_host.h"

#include <algorithm>

namespace lv::bridge {

ChainHost::ChainHost(WorkerOptions options, std::vector<Stage> stages, WorkerClient::SwitchCallback onSwitched)
    : opt_(std::move(options)), onSwitched_(std::move(onSwitched)), stages_(std::move(stages)), given_(stages_) {
    worker_ = start(opt_);
}

ChainHost::~ChainHost() {
    if (restarter_.joinable()) restarter_.join();
}

std::shared_ptr<WorkerClient> ChainHost::start(const WorkerOptions& options) {
    auto w = std::make_shared<WorkerClient>(options, [this](uint32_t stage, const Bytes& preset) {
        std::lock_guard lock(mutex_);
        if (stage < stages_.size()) stages_[stage].preset = preset;
    }, WorkerClient::CommandCallback{}, PageCallbacks{}, [this](uint32_t stage, bool off) {
        WorkerClient::SwitchCallback tell;
        {
            std::lock_guard lock(mutex_);
            if (stage >= stages_.size()) return;
            stages_[stage].off = off;
            tell = onSwitched_;
        }
        if (tell) tell(stage, off);
    });
    w->setChain(stages());
    return w;
}

static bool same(const std::vector<Stage>& a, const std::vector<Stage>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](auto& x, auto& y) { return x.path == y.path && x.preset == y.preset && x.off == y.off; });
}
bool ChainHost::use(const std::vector<Stage>& stages, WorkerClient::SwitchCallback onSwitched) {
    while (state_ == State::Restarting) std::this_thread::sleep_for(std::chrono::milliseconds(10)); // which has a limit
    std::shared_ptr<WorkerClient> w;
    {
        std::lock_guard lock(mutex_);
        onSwitched_ = std::move(onSwitched);
        w = worker_;
        if (!w || !w->alive()) return false;
        if (same(stages, stages_) || (open_ && same(stages, given_))) return true; // an open window goes on, with what was changed there
    }
    if (open_) return false;
    try { w->setChain(stages); }
    catch (const std::exception&) { return false; }
    std::lock_guard lock(mutex_);
    stages_ = given_ = stages;
    return worker_ == w;
}
void ChainHost::end() {
    std::shared_ptr<WorkerClient> dying; // destroyed after the lock is released
    {
        std::lock_guard lock(mutex_);
        ended_ = true;
        dying = std::move(worker_);
        worker_.reset();
        state_ = State::GaveUp;
        error_.clear();
    }
    if (dying) dying->kill(); // another thread may be waiting for it
}

std::vector<Stage> ChainHost::stages() const { std::lock_guard l(mutex_); return stages_; }
std::string ChainHost::lastError() const { std::lock_guard l(mutex_); return error_; }
std::shared_ptr<WorkerClient> ChainHost::current() const { std::lock_guard l(mutex_); return worker_; }
pid_t ChainHost::pid() const { auto w = current(); return w ? w->pid() : -1; }

ProcessResult ChainHost::process(const std::vector<Chunk>& in, uint32_t flags) {
    if (auto w = current()) {
        try {
            return w->process(in, flags);
        } catch (const WorkerGone& e) {
            lost(w, e.what());
        } catch (const WorkerError& e) {
            std::lock_guard lock(mutex_);
            error_ = e.what();
        } catch (const ProtocolError& e) { // such as sound with too many channels
            std::lock_guard lock(mutex_);
            error_ = e.what();
        }
    }
    return {0, in};
}

void ChainHost::reset() {
    auto w = current();
    if (!w) return;
    try {
        w->reset();
    } catch (const WorkerGone& e) {
        lost(w, e.what());
    }
}

Bytes ChainHost::configure(uint32_t stage) {
    auto w = current();
    if (!w) throw WorkerGone("the component worker is restarting");
    struct Open { std::atomic<int>& n; explicit Open(std::atomic<int>& all) : n(all) { ++n; } ~Open() { --n; } } open(open_);
    Bytes b = w->configure(stage);
    std::lock_guard lock(mutex_);
    if (stage < stages_.size()) { stages_[stage].preset = b; given_ = stages_; }
    return b;
}

void ChainHost::lost(const std::shared_ptr<WorkerClient>& which, const std::string& why) {
    std::thread old;
    std::shared_ptr<WorkerClient> dying; // destroyed after the lock is released
    {
        std::lock_guard lock(mutex_);
        if (worker_ != which) return; // already handled
        dying = std::move(worker_);
        worker_.reset();
        error_ = why;
        auto now = std::chrono::steady_clock::now();
        restarts_.erase(std::remove_if(restarts_.begin(), restarts_.end(),
                                       [&](auto t) { return now - t > kWindow; }), restarts_.end());
        if (restarts_.size() >= size_t(kMaxRestarts)) {
            state_ = State::GaveUp;
            return;
        }
        restarts_.push_back(now);
        state_ = State::Restarting;
        old = std::move(restarter_);
    }
    // The previous restart has finished: it is what installed the worker that just died.
    if (old.joinable()) old.join();
    restarter_ = std::thread([this] {
        try {
            WorkerOptions again = opt_;
            again.startTimeout = std::min<std::chrono::milliseconds>(again.startTimeout, std::chrono::seconds(30)); // the Wine prefix is there, and whoever ends this waits for it
            auto w = start(again);
            std::lock_guard lock(mutex_); // before w goes
            if (ended_) return;
            worker_ = std::move(w);
            state_ = State::Running;
        } catch (const std::exception& e) {
            std::lock_guard lock(mutex_);
            error_ = e.what();
            state_ = State::GaveUp;
        }
    });
}

} // namespace lv::bridge
