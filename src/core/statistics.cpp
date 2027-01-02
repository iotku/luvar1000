#include "statistics.h"
#include "text.h"

#include <mutex>

namespace lv::core {

static constexpr char kSplit = '\x1f', kPath = '\x02'; // kPath: begins those that go by path

static std::string byPath(const std::string& path) { return kPath + path + kSplit; }

std::string Statistics::key(const Track& t) {
    std::string out;
    bool title = false, more = false;
    for (const char* name : {"artist", "album", "discnumber", "tracknumber", "title"}) {
        std::string value;
        for (auto& [n, v] : t.tags) if (n == name) (value += value.empty() ? "" : ", ") += v;
        const std::string_view which = name;
        if (which == "discnumber" || which == "tracknumber") { // 03 and 3/12 are the same
            const auto n = toInteger(value);
            value = n > 0 ? std::to_string(n) : "";
        } else if (!value.empty()) (which == "title" ? title : more) = true;
        (out += value) += kSplit;
    }
    if (title && more) return out;
    return byPath(t.path) + std::to_string(t.subsong()) + kSplit + std::to_string(int64_t(t.start() * 1000));
}

void Statistics::load(Entries all) {
    std::unique_lock lock(mutex_);
    all_ = std::move(all);
}
Statistic Statistics::get(const Track& t) const {
    std::shared_lock lock(mutex_);
    if (all_.empty()) return {};
    const auto at = all_.find(key(t));
    return at == all_.end() ? Statistic{} : at->second;
}
Statistics::Entries Statistics::set(const Track& t, const Statistic& now) {
    const std::string k = key(t);
    std::unique_lock lock(mutex_);
    const auto at = all_.find(k);
    if ((at == all_.end() ? Statistic{} : at->second) == now) return {};
    if (now.empty()) all_.erase(at);
    else all_[k] = now;
    return {{k, now}};
}
Statistics::Entries Statistics::retagged(const Track& before, const Track& after) {
    const std::string from = key(before), to = key(after);
    std::unique_lock lock(mutex_);
    const auto at = all_.find(from);
    if (at == all_.end() || !all_.emplace(to, at->second).second) return {}; // the old one stays, as other files may have those tags
    return {{to, at->second}};
}
Statistics::Entries Statistics::moved(const std::map<std::string, std::string>& paths) {
    Entries out;
    std::unique_lock lock(mutex_);
    for (auto& [old, now] : paths) {
        const std::string from = byPath(old);
        for (auto at = all_.lower_bound(from); at != all_.end() && at->first.rfind(from, 0) == 0; at = all_.erase(at)) {
            out[byPath(now) + at->first.substr(from.size())] = at->second;
            out.try_emplace(at->first); // two files may have changed places
        }
    }
    for (auto& [k, s] : out) if (!s.empty()) all_[k] = s;
    return out;
}

Statistics& statistics() {
    static Statistics all;
    return all;
}

bool usesStatistics(std::string_view text) {
    const std::string s = fold(text);
    for (const char* name : {"play_count", "_played", "rating"}) if (s.find(name) != s.npos) return true;
    return false;
}

} // namespace lv::core
