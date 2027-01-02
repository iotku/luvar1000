#include "verify.h"
#include "core/text.h"
#include "core/titleformat.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <set>
#include <thread>

namespace lv::convert {

void checkLength(double seconds, double length, const std::string& before) { // decoders skip damaged parts
    if (seconds < length * 0.99 - 0.5) throw audio::Error(before + "is damaged or cut short: only " + core::formatTime(seconds) + " of " + core::formatTime(length) + " could be read");
}

std::vector<Decoded> decodeAll(const std::vector<core::Track>& tracks, const Open& open, bool strict, size_t threads,
                               const std::function<void(size_t, size_t, const Decoded&)>& progress, const std::atomic<bool>* cancel) {
    std::vector<Decoded> all, out;
    std::set<std::pair<std::string, uint32_t>> known;
    for (auto& t : tracks) if (known.emplace(t.path, t.subsong()).second) all.push_back({t});
    if (!threads) threads = std::max(1u, std::thread::hardware_concurrency());
    const auto stopped = [&] { return cancel && *cancel; };
    std::atomic<size_t> next{0};
    std::mutex mutex;
    std::vector<std::thread> workers;
    for (size_t i = 0; i < std::min(threads, all.size()); ++i)
        workers.emplace_back([&] {
            for (size_t n; !stopped() && (n = next++) < all.size();) {
                Decoded& d = all[n];
                const auto begin = std::chrono::steady_clock::now();
                std::unique_ptr<audio::Source> source;
                try {
                    audio::Track what{d.track.path, d.track.subsong(), 0, 0, {}};
                    what.strict = strict;
                    source = open(what);
                    for (audio::Block b; !stopped() && source->read(b); b = {}) d.length += b.seconds();
                    if (stopped()) return;
                    checkLength(d.length, source->info().length);
                    if (d.length <= 0) throw audio::Error("holds no audio");
                } catch (const std::exception& e) {
                    d.error = e.what();
                    if (source) try { checkLength(d.length, source->info().length); } catch (const std::exception& more) { d.error = more.what(); } // tells how much is missing
                }
                d.worked = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
                std::lock_guard lock(mutex);
                out.push_back(d);
                if (progress) progress(out.size(), all.size(), d);
            }
        });
    for (auto& t : workers) t.join();
    return out;
}

} // namespace lv::convert
