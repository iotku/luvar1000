#include "components.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <future>

namespace lv::components {

namespace {
constexpr size_t kMostGiven = 512;
} // namespace

// Tracks of a cue sheet are known by the sheet, as they share a file. Where they start tells them apart
bridge::TrackData Given::add(const core::Track& t) {
    const bool part = !t.sheet().empty() || t.start() > 0 || t.end() > 0;
    const std::string path = part && !t.sheet().empty() ? std::string(t.sheet()) : std::string(t.path);
    const uint32_t subsong = part ? uint32_t(std::lround(t.start() * 75)) + 1 : t.subsong();
    bridge::TrackData out = fromTrack(t);
    out.path = path;
    out.subsong = subsong;
    core::Track copy = t.detached();
    const std::pair<std::string, uint32_t> key{path, subsong};
    std::lock_guard lock(mutex_);
    const bool known = !tracks_.insert_or_assign(key, std::move(copy)).second;
    if (known) std::erase(order_, key);
    if (part) return out; // never forgotten, as its number says nothing to anybody else
    order_.push_back(key);
    while (order_.size() > kMostGiven) {
        tracks_.erase(order_.front());
        order_.pop_front();
    }
    return out;
}
std::optional<core::Track> Given::find(const std::string& path, uint32_t subsong) const {
    std::lock_guard lock(mutex_);
    const auto found = tracks_.find({path, subsong});
    if (found != tracks_.end()) return found->second;
    return playing_ && playing_->path == path && playing_->subsong() == subsong ? playing_ : std::nullopt;
}
void Given::play(const core::Track& track) {
    core::Track copy = track.detached();
    std::lock_guard lock(mutex_);
    playing_ = std::move(copy);
}

struct Sources::State {
    Supply supply;
    std::shared_ptr<const Given> given;
    Answer answer;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<bridge::SourceQuestion> questions;
    Taker parts; // from the first question that has them
    std::atomic<bool> over{false};
    std::mutex answering; // for what is answered beside the thread, so that none is once it is over. Not the one above: ask() needs that meanwhile
};

Sources::Sources(Supply supply, std::shared_ptr<const Given> given, Answer answer) : state_(std::make_shared<State>()) {
    state_->supply = std::move(supply);
    state_->given = std::move(given);
    state_->answer = std::move(answer);
}
void Sources::stop() {
    Taker parts;
    { const std::scoped_lock lock(state_->answering, state_->mutex); state_->over = true; parts = std::exchange(state_->parts, {}); }
    parts = {}; // without the locks, as it waits
    state_->ready.notify_one();
    if (!thread_.joinable()) return;
    if (thread_.get_id() == std::this_thread::get_id()) thread_.detach(); // what it closed was the last to need this worker
    else thread_.join();
}
void Sources::ask(bridge::SourceQuestion question) {
    std::lock_guard lock(state_->mutex);
    if (state_->over) return;
    if (question.parts && !state_->parts && state_->supply.parts) state_->parts = state_->supply.parts(state_->answer);
    if (state_->parts && state_->parts(question)) return;
    state_->questions.push_back(std::move(question));
    if (!thread_.joinable()) thread_ = std::thread([state = state_] { run(state); });
    state_->ready.notify_one();
}

static std::vector<bridge::Chunk> read(audio::Source& source, double seconds) {
    constexpr size_t kMost = bridge::kMaxPayload / sizeof(double) / 4; // samples; a block more still fits
    std::vector<bridge::Chunk> out;
    size_t samples = 0;
    audio::Block b;
    for (double done = 0; done < seconds && samples < kMost && source.read(b);) {
        done += b.seconds();
        samples += b.samples.size();
        out.push_back({b.format.rate, b.format.channels, b.format.mask, std::move(b.samples)});
        b = {};
    }
    return out;
}

void Sources::run(const std::shared_ptr<State>& s) {
    std::map<uint32_t, std::unique_ptr<audio::Source>> open;
    struct Request { std::shared_ptr<std::atomic<bool>> unwanted; std::future<void> done; };
    std::map<uint32_t, Request> requests; // to servers, which may take long, so the rest does not wait for them. The end of this does
    const auto failed = [](bridge::SourceAnswer& a, const std::exception& e) {
        const uint32_t number = a.number;
        a = {};
        a.number = number;
        a.problem = *e.what() ? e.what() : "it did not work";
    };
    for (;;) {
        bridge::SourceQuestion q;
        {
            std::unique_lock lock(s->mutex);
            s->ready.wait(lock, [&] { return s->over || !s->questions.empty(); });
            if (s->over) return;
            q = std::move(s->questions.front());
            s->questions.pop_front();
        }
        using Kind = bridge::SourceQuestion;
        std::erase_if(requests, [](auto& r) { return r.second.done.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        if (q.kind == Kind::Close) {
            open.erase(q.source);
            if (const auto r = requests.find(q.source); r != requests.end()) *r->second.unwanted = true;
            continue;
        }
        if (q.kind == Kind::Web) {
            const auto unwanted = std::make_shared<std::atomic<bool>>(false);
            const uint32_t number = q.number;
            requests[number] = {unwanted, std::async(std::launch::async, [s, unwanted, failed, q = std::move(q)] {
                bridge::SourceAnswer a;
                a.number = q.number;
                try {
                    if (!s->supply.web) throw audio::Error("the player asks no servers here");
                    s->supply.web(q, a, [&] { return s->over || *unwanted; });
                } catch (const std::exception& e) { failed(a, e); }
                const std::lock_guard lock(s->answering);
                if (!s->over && !*unwanted) s->answer(a);
            })};
            continue;
        }
        bridge::SourceAnswer a;
        a.number = q.number;
        try {
            if (q.kind == Kind::Open) {
                if (!s->supply.open) throw audio::Error("the player gives no sound here");
                const auto known = s->given ? s->given->find(q.path, q.subsong) : std::nullopt;
                audio::Track t;
                t.path = q.path;
                t.subsong = q.subsong;
                if (known) { t.path = known->path; t.subsong = known->subsong(); t.start = known->start(); t.end = known->end(); }
                t.cancelled = [s] { return bool(s->over); };
                auto source = s->supply.open(t);
                const audio::TrackInfo& info = source->info();
                a.canSeek = info.canSeek;
                a.track.path = q.path;
                a.track.subsong = q.subsong;
                a.track.known = true;
                a.track.length = info.length;
                a.track.tech = info.tech;
                a.track.tags = info.tags;
                if (known) { a.track = fromTrack(*known); if (info.length > 0) a.track.length = info.length; }
                a.track.tech.emplace_back("samplerate", std::to_string(info.format.rate));
                a.track.tech.emplace_back("channels", std::to_string(info.format.channels));
                open[q.number] = std::move(source);
            } else if (q.kind == Kind::Cover) {
                auto t = s->given ? s->given->find(q.path, q.subsong) : std::nullopt;
                if (!t) { t.emplace(); t->path = q.path; t->setSubsong(q.subsong); }
                if (s->supply.cover) a.picture = s->supply.cover(*t, q.source, [s] { return bool(s->over); });
            } else {
                const auto at = open.find(q.source);
                if (at == open.end()) throw audio::Error("this is not open");
                if (q.kind == Kind::Seek) at->second->seek(std::isfinite(q.seconds) ? std::max(q.seconds, 0.0) : 0);
                else a.chunks = read(*at->second, std::clamp(q.seconds, 0.01, 10.0));
            }
        } catch (const std::exception& e) {
            a.problem = *e.what() ? e.what() : "the player cannot decode this";
            a.chunks.clear();
            a.picture.clear();
        }
        if (s->over) return;
        s->answer(a);
    }
}

} // namespace lv::components
