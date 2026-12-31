#include "download.h"

extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
}

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

#include <fcntl.h>
#include <unistd.h>

namespace lv::audio {
namespace {

using Clock = std::chrono::steady_clock;
constexpr int64_t kNear = 256 << 10; // bytes that are rather waited for than asked for
constexpr auto kIdle = std::chrono::seconds(30); // that a connection is kept though nobody reads
constexpr size_t kKept = 3; // the one that plays, the next, and one to go back to

int makeFile() { // without a name, so that it is gone with us
    const char* wanted = std::getenv("TMPDIR");
    for (std::string folder : {std::string(wanted ? wanted : ""), std::string("/var/tmp"), std::string("/tmp")}) { // /tmp is often in memory
        if (folder.empty()) continue;
        folder += "/" APP_NAME "-XXXXXX";
        if (const int f = mkostemp(folder.data(), O_CLOEXEC); f >= 0) { unlink(folder.c_str()); return f; }
    }
    return -1;
}

} // namespace

int64_t sizeOf(Web& web) { return std::max<int64_t>(0, avio_size(web.io.get())); }
bool goTo(Web& web, int64_t at) { return (web.io->seekable & AVIO_SEEKABLE_NORMAL) && avio_seek(web.io.get(), at, SEEK_SET) == at; }
int readSome(Web& web, uint8_t* out, int size) {
    const int n = avio_read_partial(web.io.get(), out, size);
    if (n == AVERROR_EOF || n == 0) return 0;
    if (n > 0) return n;
    char why[AV_ERROR_MAX_STRING_SIZE] = "";
    av_strerror(n, why, sizeof why);
    throw Error(why);
}

struct Download::State {
    const std::string address, headers;
    const int64_t size;
    const bool seekable;
    const int file = makeFile();

    std::mutex connecting; // one at a time
    std::mutex mutex;      // for what follows
    std::condition_variable changed;
    std::vector<std::pair<int64_t, int64_t>> held{}; // from and to; sorted, and none touches another
    int64_t wanted = -1;   // a place that somebody waits for
    int readers = 0;
    bool connected = true, quit = false, full = false;

    State(std::string a, std::string h, int64_t s, bool k) : address(std::move(a)), headers(std::move(h)), size(s), seekable(k), full(file < 0) {}
    ~State() { if (file >= 0) close(file); }

    int64_t until(int64_t at) const { // the end of what is there from that place on; at itself if nothing is
        for (auto& [from, to] : held) if (at >= from && at < to) return to;
        return at;
    }
    int64_t missing(int64_t at) const { // the next place that is, from there on and then from the start; size if none is
        const int64_t next = until(at);
        return next < size ? next : until(0);
    }
    void add(int64_t from, int64_t to) {
        auto i = held.begin();
        while (i != held.end() && i->second < from) ++i;
        while (i != held.end() && i->first <= to) {
            from = std::min(from, i->first);
            to = std::max(to, i->second);
            i = held.erase(i);
        }
        held.insert(i, {from, to});
    }
};

static std::mutex keptMutex;
static std::deque<std::shared_ptr<Download>>& kept = *new std::deque<std::shared_ptr<Download>>; // the latest first. Stays to the very end

std::shared_ptr<Download> Download::find(const std::string& address, const std::string& headers) {
    std::lock_guard lock(keptMutex);
    for (size_t i = 0; i < kept.size(); ++i) {
        if (kept[i]->state_->address != address || kept[i]->state_->headers != headers) continue;
        std::rotate(kept.begin(), kept.begin() + long(i), kept.begin() + long(i) + 1);
        return kept.front();
    }
    return nullptr;
}

std::shared_ptr<Download> Download::begin(const std::string& address, const std::string& headers, Web web, int64_t size, bool seekable) {
    const auto state = std::make_shared<State>(address, headers, size, seekable);
    std::shared_ptr<Download> made(new Download(state));
    std::deque<std::shared_ptr<Download>> old; // goes after the lock
    {
        std::lock_guard lock(keptMutex);
        for (auto i = kept.begin(); i != kept.end();) {
            if ((*i)->state_->address == address && (*i)->state_->headers == headers) { old.push_back(*i); i = kept.erase(i); } else ++i;
        }
        kept.push_front(made);
        while (kept.size() > kKept) { old.push_back(kept.back()); kept.pop_back(); }
    }
    std::thread(fetch, state, std::move(web)).detach(); // looking up a name cannot be interrupted
    return made;
}

Download::~Download() {
    std::lock_guard lock(state_->mutex);
    state_->quit = true;
    state_->changed.notify_all();
}

int64_t Download::size() const { return state_->size; }
bool Download::seekable() const { return state_->seekable; }
bool Download::usable() const { std::lock_guard lock(state_->mutex); return !state_->full; }
void Download::enter() { std::lock_guard lock(state_->mutex); ++state_->readers; state_->changed.notify_all(); }
void Download::leave() { std::lock_guard lock(state_->mutex); --state_->readers; }

void Download::resume(const Stop& stop) {
    State& s = *state_;
    std::lock_guard once(s.connecting);
    {
        std::lock_guard lock(s.mutex);
        if (s.connected || s.full || s.until(0) == s.size) return;
    }
    Web web = openWeb(s.address, s.headers, stop);
    if (avio_size(web.io.get()) != s.size) { // another file by now
        std::shared_ptr<Download> old; // goes after the lock
        std::lock_guard lock(keptMutex);
        for (auto i = kept.begin(); i != kept.end(); ++i) if (i->get() == this) { old = *i; kept.erase(i); break; }
        throw Error("the file on the server has changed");
    }
    std::lock_guard lock(s.mutex);
    s.connected = true;
    std::thread(fetch, state_, std::move(web)).detach();
}

int Download::read(int64_t at, uint8_t* out, int size, const Stop& stop, bool leads) {
    State& s = *state_;
    if (at >= s.size) return AVERROR_EOF;
    for (;;) {
        int64_t end;
        {
            std::unique_lock lock(s.mutex);
            end = s.until(at);
            if (end == at) {
                if (s.full) return AVERROR(ENOSPC);
                if (leads && !s.connected) return AVERROR(EIO);
                if (leads && s.wanted != at) { s.wanted = at; s.changed.notify_all(); }
                s.changed.wait_for(lock, std::chrono::milliseconds(50));
            }
        }
        if (end > at) {
            const auto n = pread(s.file, out, size_t(std::min<int64_t>(size, end - at)), at);
            return n > 0 ? int(n) : AVERROR(EIO);
        }
        if (stop && stop()) return AVERROR_EXIT;
    }
}

void Download::fetch(std::shared_ptr<State> state, Web web) {
    State& s = *state;
    AVIOContext* io = web.io.get();
    std::atomic<Clock::rep> late{0};
    const auto patience = std::chrono::seconds(networkNow().patience);
    int64_t at = avio_tell(io);
    bool reading = false; // which ends if something further away is wanted by now
    const auto far = [&] { return s.seekable && s.wanted >= 0 && s.until(s.wanted) == s.wanted && (s.wanted < at || s.wanted > at + kNear); };
    setStop(web, [&] {
        { std::lock_guard lock(s.mutex); if (s.quit || (reading && far())) return true; }
        return Clock::now().time_since_epoch().count() > late;
    });
    const auto patient = [&] { late = (Clock::now() + patience).time_since_epoch().count(); };
    std::vector<uint8_t> part(64 << 10);
    std::unique_lock lock(s.mutex);
    auto idle = Clock::now();
    while (!s.quit && !s.full && s.until(0) < s.size) {
        if (!s.readers) {
            if (Clock::now() - idle > kIdle) break;
            s.changed.wait_for(lock, std::chrono::seconds(1));
            continue;
        }
        idle = Clock::now();
        if (s.wanted >= 0 && s.until(s.wanted) > s.wanted) s.wanted = -1;
        if (s.seekable) {
            int64_t next = s.missing(at);
            if (far()) next = s.wanted;
            if (next != at) {
                lock.unlock();
                patient();
                const int64_t reached = avio_seek(io, next, SEEK_SET);
                lock.lock();
                if (reached != next) break;
                at = next;
                continue; // something else may be wanted by now
            }
        }
        lock.unlock();
        patient();
        reading = true;
        const int n = avio_read_partial(io, part.data(), int(part.size()));
        reading = false;
        const int64_t count = std::min<int64_t>(n, s.size - at);
        const bool written = count > 0 && pwrite(s.file, part.data(), size_t(count), at) == count;
        lock.lock();
        if (count <= 0 && far()) { io->error = 0; continue; }
        if (count <= 0) break; // it ended early. Whoever needs more connects again
        if (!written) { s.full = true; break; }
        s.add(at, at + count);
        at += count;
        s.changed.notify_all();
    }
    s.connected = false;
    s.changed.notify_all();
    lock.unlock();
    web.io.reset(); // while what it may ask is still there
}

} // namespace lv::audio
