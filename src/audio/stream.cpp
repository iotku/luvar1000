#include "stream.h"
#include "download.h"
#include "core/text.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <strings.h>
#include <thread>
#include <unistd.h>

namespace lv::audio {
namespace {

using Clock = std::chrono::steady_clock;

struct Cancelled : Error { Cancelled() : Error("stopped") {} };

// When to stop waiting. Shared with a thread that may outlive whoever started it.
struct Limits {
    std::atomic<bool> abandoned{false};
    std::atomic<Clock::rep> until{0};
    std::function<bool()> cancelled; // set once that thread is done
    const int patience;
    explicit Limits(bool patient) : patience(patient ? 1 << 24 : networkNow().patience) { again(); }
    void again() { until = (Clock::now() + std::chrono::seconds(patience)).time_since_epoch().count(); }
    bool late() const { return Clock::now().time_since_epoch().count() > until; }
    bool over() const { return abandoned || late() || (cancelled && cancelled()); }
};
using LimitsRef = std::shared_ptr<Limits>;

// Looking up a name cannot be interrupted, so whatever may do that runs in a thread that can be left behind.
template <class T> T apart(std::function<T(const LimitsRef&)> work, const std::function<bool()>& cancelled, bool patient = false) {
    struct Shared { std::mutex mutex; std::condition_variable done; std::optional<T> result; std::string problem; bool over = false; LimitsRef limits; };
    const auto shared = std::make_shared<Shared>();
    shared->limits = std::make_shared<Limits>(patient);
    std::thread([shared, work = std::move(work)] {
        std::optional<T> result;
        std::string problem;
        try { result.emplace(work(shared->limits)); } catch (const std::exception& e) { problem = e.what(); }
        std::unique_lock lock(shared->mutex);
        if (shared->limits->abandoned) { lock.unlock(); return; } // the result closes its connection here
        shared->result = std::move(result);
        shared->problem = problem;
        shared->over = true;
        shared->done.notify_all();
    }).detach();
    std::unique_lock lock(shared->mutex);
    while (!shared->done.wait_for(lock, std::chrono::milliseconds(50), [&] { return shared->over; })) {
        const bool stop = cancelled && cancelled();
        if (!stop && !shared->limits->late()) continue;
        shared->limits->abandoned = true;
        if (stop) throw Cancelled();
        throw Error("the server does not answer");
    }
    if (!shared->result) throw Error(shared->limits->late() ? "the server does not answer" : shared->problem);
    return std::move(*shared->result);
}

class StreamSource : public Source {
    const Track track_;
    const std::function<bool()> cancelled_;
    const std::function<void(const std::string&)> lost_;
    LimitsRef limits_;
    std::unique_ptr<Connection> connection_;
    TrackInfo info_;
    std::shared_ptr<const Fields> song_;
    double position_ = 0, since_ = 0; // seconds; since: of audio from this connection
    int failures_ = 0;
    bool live_ = false; // the last connection. It has no end, and goes on where the station is

    void connect() {
        connection_.reset();
        limits_.reset();
        auto [c, l] = apart<std::pair<std::unique_ptr<Connection>, LimitsRef>>([track = track_](const LimitsRef& limits) {
            return std::pair{connectTo(track, [limits] { return limits->over(); }), limits};
        }, cancelled_, track_.onlyKept);
        connection_ = std::move(c);
        limits_ = std::move(l);
        limits_->cancelled = cancelled_;
        live_ = connection_->live();
        since_ = 0;
    }
    void pause(int seconds) const {
        for (int i = 0; i < seconds * 20; ++i) {
            if (cancelled_ && cancelled_()) throw Cancelled();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    std::string plain(std::string what) const { // without the address, which whoever shows it has said
        for (const char* begins : {"cannot open ", "cannot read "})
            for (const std::string& address : {track_.path, core::normalAddress(track_.path)})
                if (const std::string all = begins + address + ": "; what.starts_with(all)) return what.substr(all.size());
        return what;
    }
    void reconnect(std::string why) {
        const bool resume = !live_;
        why = plain(std::move(why));
        if (track_.onlyKept) throw Error(why);
        while (failures_ < networkNow().attempts) {
            if (lost_) lost_(why);
            pause(std::min(10, failures_ ? 1 << std::min(failures_ - 1, 4) : 0)); // the first time at once
            ++failures_;
            try {
                connect();
                if (resume) connection_->seek(position_);
                if (lost_) lost_("");
                return;
            } catch (const Cancelled&) { throw; } catch (const Error& e) { why = plain(e.what()); }
        }
        throw Error("the connection was lost: " + why);
    }

public:
    explicit StreamSource(const Track& track) : track_{track.path, 0, 0, 0, {}, {}, track.headers, track.onlyKept, track.stream, track.dsd}, cancelled_(track.cancelled), lost_(track.lost) {
        connect();
        info_ = connection_->info();
        song_ = connection_->song();
    }
    const TrackInfo& info() const override { return info_; }
    std::shared_ptr<const Fields> song() const override { return song_; }
    bool read(Block& out) override {
        for (;;) {
            std::string why = "the server ended it";
            bool cut = false;
            if (!connection_) reconnect("the server does not answer"); // it failed before, and somebody tries again
            limits_->again();
            try {
                if (connection_->read(out)) {
                    position_ += out.seconds();
                    if ((since_ += out.seconds()) > 10) failures_ = 0;
                    if (auto now = connection_->song()) song_ = std::move(now);
                    return true;
                }
            } catch (const Error& e) { cut = true; why = limits_->late() ? "the server does not answer" : plain(e.what()); }
            if (cancelled_ && cancelled_()) throw Cancelled();
            if (!connection_->live() && !cut) return false;
            if (!connection_->live() && !info_.canSeek) throw Error("the connection was lost: " + why);
            reconnect(why);
        }
    }
    void seek(double seconds) override {
        if (!info_.canSeek) return;
        position_ = seconds;
        if (!connection_) return reconnect("the server does not answer");
        try { limits_->again(); connection_->seek(seconds); }
        catch (const Error& e) { reconnect(e.what()); }
    }
};

} // namespace

std::unique_ptr<Source> openStream(const Track& track) { return std::make_unique<StreamSource>(track); }

std::string codecName(std::string codec) {
    for (char& c : codec) if (c >= 'a' && c <= 'z') c = char(c - 32);
    for (const char* kind : {"PCM", "DSD"}) if (codec.starts_with(std::string(kind) + '_')) return kind;
    return codec;
}
std::string describe(const std::string& codec, const std::string& profile, double kbps, uint32_t rate, uint32_t channels) {
    std::string out = codec + (profile.empty() ? "" : (codec.empty() ? "" : " / ") + profile);
    const auto add = [&](const std::string& what) { out += (out.empty() ? "" : ", ") + what; };
    if (kbps >= 0.5) add(std::to_string(std::llround(kbps)) + " kbps");
    if (rate) add(std::to_string(rate) + "Hz");
    if (channels) add(std::to_string(channels) + "ch");
    return out;
}
bool isStream(const std::string& path) { return !strncasecmp(path.c_str(), "http://", 7) || !strncasecmp(path.c_str(), "https://", 8); }
bool isAddress(const std::string& path) {
    const size_t end = path.find("://");
    return end && end != path.npos && std::all_of(path.begin(), path.begin() + long(end), [](unsigned char c) { return std::isalnum(c) || c == '+' || c == '-' || c == '.' || c == '_'; });
}

std::string fetchPlaylist(const std::string& address, std::function<bool()> cancelled) {
    return apart<std::string>([address](const LimitsRef& limits) { return playlistAt(address, [limits] { return limits->over(); }); }, cancelled);
}
void fetchFile(const std::string& address, const std::string& headers, const std::string& to, const std::function<bool()>& cancelled, const Tell& tell) {
    struct File {
        const int fd;
        ~File() { if (fd >= 0) close(fd); }
    } file{open(to.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC)};
    if (file.fd < 0) throw Error("cannot write " + to + ": " + std::strerror(errno));
    int64_t done = 0, size = 0;
    std::vector<uint8_t> some(256 << 10);
    for (int failures = 0;;) {
        std::string why = "the server ended it";
        try {
            auto [web, limits] = apart<std::pair<Web, LimitsRef>>([address, headers](const LimitsRef& l) { return std::pair{openWeb(address, headers, [l] { return l->over(); }), l}; }, cancelled);
            limits->cancelled = cancelled;
            const int64_t now = sizeOf(web);
            if (done && (now != size || !goTo(web, done))) { failures = networkNow().attempts; throw Error("the connection was lost"); }
            size = now;
            for (;;) {
                limits->again();
                int n = 0;
                try { n = readSome(web, some.data(), int(some.size())); }
                catch (const Error&) { if (limits->late()) throw Error("the server does not answer"); throw; }
                if (!n) break;
                for (int at = 0; at < n;) {
                    const ssize_t written = write(file.fd, some.data() + at, size_t(n - at));
                    if (written < 0 && errno == EINTR) continue;
                    if (written <= 0) { failures = networkNow().attempts; throw Error("cannot write " + to + ": " + std::strerror(errno)); }
                    at += int(written);
                }
                done += n;
                if (tell) tell(done, size);
            }
            if (!size || done == size) return;
        } catch (const Cancelled&) { throw; } catch (const Error& e) { why = e.what(); }
        if (cancelled && cancelled()) throw Cancelled();
        if (!done || !size || ++failures > networkNow().attempts) throw Error(why);
        for (int i = 0; i < 20; ++i) { // before the next attempt
            if (cancelled && cancelled()) throw Cancelled();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
}
std::string fetchText(const std::string& address, std::function<bool()> cancelled) {
    return apart<std::string>([address](const LimitsRef& limits) { return textAt(address, [limits] { return limits->over(); }); }, cancelled);
}

} // namespace lv::audio
