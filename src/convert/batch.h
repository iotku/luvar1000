// Converts many tracks at once.
#pragma once
#include "converter.h"
#include "core/titleformat.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

namespace lv::convert {

struct Job { std::vector<core::Track> tracks; std::string out; }; // several are joined

enum class Join { None, SameName, All };

// folder: empty puts each file beside its source. pattern: empty keeps names, and numbers the tracks of
// files that hold several. beside: right next to its source, whatever folder and the folders in the pattern say. A track that is an address
// has neither a folder nor a name of its own: it needs folder, also with beside, and is named by its tags without a pattern. Throws audio::Error if two would get the same name, unless that is what joins them.
std::vector<Job> plan(const std::vector<core::Track>& tracks, const std::string& folder, const std::string& pattern,
                      const Encoding& encoding, bool portable, Join join = Join::None, bool beside = false);

struct Progress { size_t done, total; std::string file; std::vector<std::string> warnings; std::string error; bool written = true; }; // of tracks; file: just written, or being joined
// What is being done at the moment, to look at from any thread. All times are in seconds, and "done" and "length" those of the sound
class Activity {
public:
    struct File { std::string path; double done = 0, length = 0, seconds = 0; }; // seconds: since it began. No path: nothing now
    struct Now {
        std::vector<File> files; // those at the same time, each in a place of its own
        size_t jobs = 0, tracks = 0, allTracks = 0;
        double done = 0, length = 0, worked = 0, seconds = 0; // worked: without what was left out, such as files that exist
        double speed() const { return seconds > 0 ? worked / seconds : 0; }
        double left() const { return speed() > 0 ? (length - done) / speed() : 0; }
    };
    static double speed(const File& f) { return f.seconds > 0 ? f.done / f.seconds : 0; }
    Now now() const;

private:
    friend struct Watcher; // run()
    using Clock = std::chrono::steady_clock;
    mutable std::mutex mutex_;
    Now now_;
    std::vector<Clock::time_point> began_;
    Clock::time_point start_, end_{};
};
std::string speedText(double speed); // such as "20x realtime"; empty if there is none yet

// DSPs for the files. Each that is converted at the same time as others has its own, as they remember what they heard before.
struct Dsps {
    std::function<std::unique_ptr<bridge::Processor>()> make{}; // none if empty. In other threads, one call at a time. It may throw: if the first
                                                                // does, so does run(); otherwise it goes on with those that there are
    size_t most = SIZE_MAX;                                     // at once, unless a number of threads is given
};
constexpr size_t kWorkers = 8; // enough of these for components, each of which is a process with Wine

// progress comes from other threads, one call at a time. From servers a few files are done at a time.
// None of the files that are read is ever replaced, whatever the settings. False if any failed, or it was cancelled.
bool run(const std::vector<Job>& jobs, const Settings& settings, const Open& open, const Dsps& dsps, size_t threads,
         const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel, Activity* activity = nullptr);

} // namespace lv::convert
