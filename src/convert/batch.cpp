#include "batch.h"
#include "core/file_names.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace lv::convert {

std::vector<Job> plan(const std::vector<core::Track>& tracks, const std::string& folder, const std::string& pattern, const std::string& format, bool portable, Join join) {
    if (tracks.empty()) return {};
    const std::string extension = formatInfo(format).extension;
    std::map<std::string, size_t> inFile;
    if (join == Join::None) for (auto& t : tracks) ++inFile[t.path];
    const core::TitleFormat whole(pattern.empty() ? "%filename%" : pattern), part(pattern.empty() ? "%tracknumber%. %title%" : pattern);
    const auto name = [&](const core::Track& t) {
        const std::string base = folder.empty() ? t.path.substr(0, t.path.rfind('/')) : folder;
        return std::filesystem::absolute(base + "/" + core::fileName(inFile[t.path] > 1 ? part : whole, t, portable) + extension).lexically_normal().string();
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

bool run(const std::vector<Job>& jobs, const Settings& settings, const Open& open, bridge::Processor* dsp, size_t threads,
         const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel) {
    if (dsp) threads = 1;
    if (!threads) threads = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<size_t> next{0};
    std::mutex mutex;
    size_t done = 0, total = 0;
    for (auto& j : jobs) total += j.tracks.size();
    bool good = true;
    const auto stopped = [&] { return cancel && *cancel; };
    std::vector<std::thread> all;
    for (size_t i = 0; i < std::min(threads, jobs.size()); ++i)
        all.emplace_back([&] {
            for (size_t n; !stopped() && (n = next++) < jobs.size();) {
                const Job& job = jobs[n];
                Progress p{0, total, job.out, {}, {}};
                size_t counted = 0; // of this file; a DSP may have it read again from the start
                const auto read = [&](size_t now) {
                    if (now <= counted || now == job.tracks.size()) return;
                    std::lock_guard lock(mutex);
                    done += now - std::exchange(counted, now);
                    if (progress) progress({done, total, job.out, {}, {}, false});
                };
                try { p.warnings = convert(job.tracks, job.out, settings, open, dsp, cancel, read); }
                catch (const std::exception& e) { p.error = e.what(); }
                std::lock_guard lock(mutex);
                p.done = done += job.tracks.size() - counted;
                good &= p.error.empty();
                if (progress && !(stopped() && !p.error.empty())) progress(p);
            }
        });
    for (auto& t : all) t.join();
    return good && !stopped();
}

} // namespace lv::convert
