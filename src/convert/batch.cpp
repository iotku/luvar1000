#include "batch.h"
#include "core/file_names.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <sys/stat.h>
#include <thread>

namespace lv::convert {

std::vector<Job> plan(const std::vector<core::Track>& tracks, const std::string& folder, const std::string& pattern, const Encoding& encoding, bool portable, Join join, bool beside) {
    if (tracks.empty()) return {};
    const std::string extension = convert::extension(encoding);
    std::map<std::string, size_t> inFile;
    if (join == Join::None) for (auto& t : tracks) ++inFile[t.path];
    const core::TitleFormat whole(pattern.empty() ? "%filename%" : pattern), part(pattern.empty() ? "%tracknumber%. %title%" : pattern);
    const auto name = [&](const core::Track& t) {
        const bool afar = audio::isAddress(t.path);
        if (afar && folder.empty()) throw audio::Error("Tracks from a server have no folder of their own. Choose one for them");
        const std::string base = !afar && (folder.empty() || beside) ? t.path.substr(0, t.path.rfind('/')) : folder;
        std::string file = core::fileName(inFile[t.path] > 1 || (afar && pattern.empty()) ? part : whole, t, portable);
        if (beside && !afar) file.erase(0, file.rfind('/') + 1); // all of it if there is none
        return std::filesystem::absolute(base + "/" + file + extension).lexically_normal().string();
    };
    if (join == Join::All) return {{tracks, name(tracks.size() > 1 ? joined(tracks) : tracks[0])}};
    std::vector<Job> out;
    std::map<std::string, size_t> taken;
    for (auto& t : tracks) {
        std::string to = name(t);
        const auto [at, fresh] = taken.emplace(to, out.size());
        if (fresh) out.push_back({{t}, std::move(to)});
        else if (join == Join::SameName) out[at->second].tracks.push_back(t);
        else throw audio::Error("two tracks would be written to " + to);
    }
    return out;
}

Activity::Now Activity::now() const {
    std::lock_guard lock(mutex_);
    Now out = now_;
    const auto time = end_ == Clock::time_point{} ? Clock::now() : end_;
    const auto since = [&](Clock::time_point from) { return from == Clock::time_point{} ? 0 : std::chrono::duration<double>(time - from).count(); };
    out.seconds = since(start_);
    for (size_t i = 0; i < out.files.size(); ++i) {
        File& f = out.files[i];
        if (f.path.empty()) continue;
        f.seconds = since(began_[i]);
        out.done += f.length > 0 ? std::min(f.done, f.length) : 0;
        out.worked += f.done;
    }
    return out;
}
std::string speedText(double speed) {
    if (!(speed > 0)) return "";
    const double shown = speed < 9.95 ? std::round(speed * 10) / 10 : std::round(speed);
    const auto whole = std::to_string((long long)shown);
    const int tenth = int(std::lround(shown * 10)) % 10;
    return whole + (speed < 9.95 && tenth ? "." + std::to_string(tenth) : "") + "x realtime";
}

struct Watcher { // tells an Activity, if there is one
    Activity* a;
    void with(const auto& what) { if (!a) return; std::lock_guard lock(a->mutex_); what(*a); }
    static double length(const Job& j) { double all = 0; for (auto& t : j.tracks) all += std::max(0.0, t.length); return all; }
    void open(const std::vector<Job>& jobs, size_t threads) {
        with([&](Activity& a) {
            a.now_ = {};
            a.now_.files.resize(threads);
            a.began_.assign(threads, {});
            a.now_.jobs = jobs.size();
            for (auto& j : jobs) { a.now_.length += length(j); a.now_.allTracks += j.tracks.size(); }
            a.start_ = Activity::Clock::now();
            a.end_ = {};
        });
    }
    void begin(size_t place, const Job& j) { with([&](Activity& a) { a.now_.files[place] = {j.out, 0, length(j), 0}; a.began_[place] = Activity::Clock::now(); }); }
    void at(size_t place, double done) { with([&](Activity& a) { a.now_.files[place].done = done; }); }
    void end(size_t place, const Job& j) {
        with([&](Activity& a) {
            auto& f = a.now_.files[place];
            a.now_.done += f.length;
            a.now_.worked += f.done;
            a.now_.tracks += j.tracks.size();
            f = {};
        });
    }
    void close() { with([](Activity& a) { a.end_ = Activity::Clock::now(); }); }
};

bool run(const std::vector<Job>& jobs, const Settings& settings, const Open& open, const Dsps& dsps, size_t threads,
         const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel, Activity* activity) {
    if (!threads) {
        threads = std::max(1u, std::thread::hardware_concurrency());
        const auto afar = [](const Job& j) { return std::any_of(j.tracks.begin(), j.tracks.end(), [](auto& t) { return audio::isAddress(t.path); }); };
        if (std::any_of(jobs.begin(), jobs.end(), afar)) threads = std::min<size_t>(threads, 4); // it may have others to serve
        if (dsps.make) threads = std::min(threads, std::max<size_t>(dsps.most, 1));
    }
    std::atomic<size_t> next{0};
    std::mutex mutex;
    size_t done = 0, total = 0;
    for (auto& j : jobs) total += j.tracks.size();
    bool good = true;
    const auto stopped = [&] { return cancel && *cancel; };
    std::set<std::pair<dev_t, ino_t>> originals; // however they are called
    const auto which = [](const std::string& path) { struct stat s{}; return stat(path.c_str(), &s) ? std::pair<dev_t, ino_t>{} : std::pair<dev_t, ino_t>{s.st_dev, s.st_ino}; };
    for (auto& j : jobs) for (auto& t : j.tracks) for (const std::string& path : {t.path.str(), t.sheet().str()}) if (!path.empty()) originals.insert(which(path));
    originals.erase(std::pair<dev_t, ino_t>{}); // those that are gone
    std::mutex making;
    bool made = false;
    std::exception_ptr failed; // the first chain did
    std::vector<std::thread> all;
    Watcher watch{activity};
    threads = std::min(threads, jobs.size());
    watch.open(jobs, threads);
    for (size_t i = 0; i < threads; ++i)
        all.emplace_back([&, i] {
            std::unique_ptr<bridge::Processor> dsp;
            if (dsps.make) {
                std::lock_guard lock(making);
                if (failed || stopped() || next >= jobs.size()) return; // the others were faster
                try { dsp = dsps.make(); made = true; }
                catch (...) { if (!made) failed = std::current_exception(); return; }
            }
            for (size_t n; !stopped() && (n = next++) < jobs.size();) {
                const Job& job = jobs[n];
                watch.begin(i, job);
                Progress p{0, total, job.out, {}, {}};
                size_t counted = 0; // of this file; a DSP may have it read again from the start
                const auto read = [&](size_t now) {
                    if (now <= counted || now == job.tracks.size()) return;
                    std::lock_guard lock(mutex);
                    done += now - std::exchange(counted, now);
                    if (progress) progress({done, total, job.out, {}, {}, false});
                };
                try {
                    if (originals.count(which(job.out))) throw audio::Error("this would replace an original: " + job.out + ". Choose another folder or name pattern");
                    p.warnings = convert(job.tracks, job.out, settings, open, dsp.get(), cancel, read, [&](double seconds) { watch.at(i, seconds); });
                }
                catch (const std::exception& e) { p.error = e.what(); }
                watch.end(i, job);
                std::lock_guard lock(mutex);
                p.done = done += job.tracks.size() - counted;
                good &= p.error.empty();
                if (progress && !(stopped() && !p.error.empty())) progress(p);
            }
        });
    for (auto& t : all) t.join();
    watch.close();
    if (failed) std::rethrow_exception(failed);
    return good && !stopped();
}

} // namespace lv::convert
