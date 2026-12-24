#include "batch.h"
#include "core/file_names.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace lv::convert {

std::vector<Job> plan(const std::vector<core::Track>& tracks, const std::string& folder, const std::string& pattern, const std::string& format, bool portable) {
    const std::string extension = formatInfo(format).extension;
    std::map<std::string, size_t> inFile;
    for (auto& t : tracks) ++inFile[t.path];
    const core::TitleFormat whole(pattern.empty() ? "%filename%" : pattern), part(pattern.empty() ? "%tracknumber%. %title%" : pattern);
    std::vector<Job> out;
    std::set<std::string> taken;
    for (auto& t : tracks) {
        const std::string base = folder.empty() ? t.path.substr(0, t.path.rfind('/')) : folder;
        const std::string name = core::fileName(inFile[t.path] > 1 ? part : whole, t, portable) + extension;
        Job j{t, std::filesystem::absolute(base + "/" + name).lexically_normal().string()};
        if (!taken.insert(j.out).second) throw audio::Error("two tracks would be written to " + j.out);
        out.push_back(std::move(j));
    }
    return out;
}

bool run(const std::vector<Job>& jobs, const Settings& settings, const Open& open, bridge::Processor* dsp, size_t threads,
         const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel) {
    if (dsp) threads = 1;
    if (!threads) threads = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<size_t> next{0};
    std::mutex mutex;
    size_t done = 0;
    bool good = true;
    const auto stopped = [&] { return cancel && *cancel; };
    std::vector<std::thread> all;
    for (size_t i = 0; i < std::min(threads, jobs.size()); ++i)
        all.emplace_back([&] {
            for (size_t n; !stopped() && (n = next++) < jobs.size();) {
                Progress p{0, jobs.size(), jobs[n].out, {}, {}};
                try { p.warnings = convert(jobs[n].track, jobs[n].out, settings, open, dsp, cancel); }
                catch (const std::exception& e) { p.error = e.what(); }
                std::lock_guard lock(mutex);
                p.done = ++done;
                good &= p.error.empty();
                if (progress && !(stopped() && !p.error.empty())) progress(p);
            }
        });
    for (auto& t : all) t.join();
    return good && !stopped();
}

} // namespace lv::convert
