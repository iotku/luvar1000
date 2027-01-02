#include "moved_files.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace lv::core {
namespace {

std::vector<std::string> parts(std::string_view path, bool windows) {
    std::vector<std::string> out;
    for (size_t at = 0; at < path.size();) {
        const size_t end = std::min(path.find_first_of(windows ? "\\/" : "/", at), path.size());
        if (end > at) out.emplace_back(path.substr(at, end - at));
        at = end + 1;
    }
    return out;
}
std::string join(const std::string& folder, const std::vector<std::string>& parts, size_t from, size_t to) {
    std::string out = folder == "/" ? "" : folder;
    for (size_t i = from; i < to; ++i) out += "/" + parts[i];
    return out;
}
const Path& fileOf(const Track& t) { return t.sheet().empty() ? t.path : t.sheet(); }

} // namespace

bool isWindowsPath(std::string_view p) {
    return (p.size() > 2 && isalpha(uint8_t(p[0])) && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) || p.substr(0, 2) == "\\\\";
}

MovedFiles::MovedFiles(const std::vector<Track>& library, std::string folder, std::function<bool(const std::string&)> exists)
    : library_(library), folder_(std::move(folder)), exists_(std::move(exists)) {
    for (size_t i = 0; i < library.size(); ++i) {
        const std::string path = fileOf(library[i]).str();
        if (i && fileOf(library[i - 1]) == fileOf(library[i])) continue; // a file with several tracks
        if (!path.empty() && path[0] == '/') byName_.emplace(lower(path.substr(path.rfind('/') + 1)), i);
    }
}

std::string MovedFiles::find(const Track& listed) {
    const std::string there = listed.path.str();
    const bool windows = isWindowsPath(there);
    const auto names = parts(there, windows);
    if (names.empty()) return {};

    // In the library
    std::vector<std::string> small;
    for (auto& n : names) small.push_back(lower(n));
    size_t most = 0;
    std::set<std::string> best;
    const auto [from, to] = byName_.equal_range(small.back());
    for (auto i = from; i != to; ++i) {
        const Track& t = library_[i->second];
        const bool whole = t.sheet().empty() && t.start() == 0 && t.end() == 0 && !listed.subsong(); // so that both mean all of the file
        const bool sameSize = whole && listed.size > 0 && listed.size == t.size;
        if (whole && !sameSize && listed.length > 0 && t.length > 0 && std::fabs(listed.length - t.length) > 2) continue;
        const std::string path = fileOf(t).str();
        const auto ours = parts(path, false);
        size_t same = 1;
        while (same < ours.size() && same < small.size() && lower(ours[ours.size() - 1 - same]) == small[small.size() - 1 - same]) ++same;
        if (same < 2 && !sameSize) continue; // a name alone says little
        const size_t score = same * 2 + sameSize;
        if (score > most) { most = score; best.clear(); }
        if (score == most) best.insert(path);
    }
    if (best.size() == 1) return *best.begin();

    // Beside the playlist. What was learned of one file is tried first for the next
    for (auto& [theirs, here] : places_)
        if (there.size() > theirs.size() && there.compare(0, theirs.size(), theirs) == 0) {
            const auto rest = parts(there.substr(theirs.size()), windows);
            const std::string path = join(here, rest, 0, rest.size());
            if (exists_(path)) return path;
        }
    const std::string parent = there.substr(0, there.size() - names.back().size());
    if (missing_.count(parent)) return {};
    for (std::string base = folder_; !base.empty();) {
        const bool first = base == folder_;
        // From the longest part of the path to the last folder and the name; in the playlist's own folder also the name alone
        for (size_t i = windows && there[0] != '\\' ? 1 : 0; i + (first ? 0 : 1) < names.size(); ++i) {
            const std::string path = join(base, names, i, names.size());
            if (!exists_(path)) continue;
            size_t length = there.size(); // up to where the two differ
            for (size_t n = names.size(); n > i; --n) length = there.rfind(names[n - 1], length - 1);
            places_.emplace_back(there.substr(0, length), base);
            return path;
        }
        if (base == "/") break;
        base.erase(std::max<size_t>(1, base.rfind('/')));
    }
    missing_[parent] = true;
    return {};
}

const Track* choose(const std::vector<const Track*>& inFile, const Track& listed) {
    if (inFile.size() == 1) return inFile[0];
    const Track* best = nullptr;
    int most = 0;
    for (const Track* t : inFile) {
        const bool part = !t->sheet().empty() || t->start() > 0 || t->end() > 0;
        if (part && !listed.subsong()) return nullptr; // the whole file
        const auto same = [&](const char* tag) { const auto v = listed.values(tag); return !v.empty() && v == t->values(tag); };
        const auto number = t->values("tracknumber");
        // Decoders may number tracks from 0 or 1, so what is known of them says more
        const int score = 4 * same("title") + 2 * same("tracknumber") + 2 * (listed.length > 0 && std::fabs(listed.length - t->length) < 1)
                        + (part ? !number.empty() && toInteger(number[0]) == listed.subsong() : t->subsong() == listed.subsong());
        if (score > most) { most = score; best = t; }
    }
    return best;
}

} // namespace lv::core
