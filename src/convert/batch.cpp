#include "batch.h"
#include "core/file_names.h"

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
        const std::string base = folder.empty() || beside ? t.path.substr(0, t.path.rfind('/')) : folder;
        std::string file = core::fileName(inFile[t.path] > 1 ? part : whole, t, portable);
        if (beside) file.erase(0, file.rfind('/') + 1); // all of it if there is none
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
    std::set<std::pair<dev_t, ino_t>> originals; // however they are called
    const auto which = [](const std::string& path) { struct stat s{}; return stat(path.c_str(), &s) ? std::pair<dev_t, ino_t>{} : std::pair<dev_t, ino_t>{s.st_dev, s.st_ino}; };
    for (auto& j : jobs) for (auto& t : j.tracks) for (const std::string& path : {t.path.str(), t.sheet.str()}) if (!path.empty()) originals.insert(which(path));
    originals.erase(std::pair<dev_t, ino_t>{}); // those that are gone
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
                try {
                    if (originals.count(which(job.out))) throw audio::Error("this would replace an original: " + job.out + ". Choose another folder or name pattern");
                    p.warnings = convert(job.tracks, job.out, settings, open, dsp, cancel, read);
                }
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
