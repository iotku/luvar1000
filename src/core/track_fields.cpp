#include "statistics.h"
#include "text.h"
#include "titleformat.h"

#include <cmath>
#include <cstdio>
#include <ctime>

namespace lv::core {

std::vector<std::string> Track::values(std::string_view tag) const {
    std::vector<std::string> out;
    for (auto& [name, value] : tags) if (name == tag) out.emplace_back(value);
    return out;
}
std::optional<std::string_view> Track::information(std::string_view name) const {
    for (auto& [n, value] : info) if (n == name) return value;
    return std::nullopt;
}
bool Track::has(std::string_view tag) const {
    for (auto& [name, value] : tags) if (name == tag) return true;
    return false;
}

std::string formatTime(double seconds, bool milliseconds) {
    const bool negative = seconds < 0;
    const long long total = std::llround(std::fabs(seconds) * (milliseconds ? 1000 : 1));
    const long long s = milliseconds ? total / 1000 : total;
    char text[64];
    int n = s >= 86400 ? std::snprintf(text, sizeof text, "%lldd %lld:%02lld:%02lld", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60)
          : s >= 3600  ? std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60)
                       : std::snprintf(text, sizeof text, "%lld:%02lld", s / 60, s % 60);
    if (milliseconds) std::snprintf(text + n, sizeof text - size_t(n), ".%03lld", total % 1000);
    return (negative && total ? "-" : "") + std::string(text);
}

std::string formatDate(int64_t seconds) {
    const time_t t = time_t(seconds);
    tm parts{};
    char text[64];
#ifdef _WIN32 // for components
    const bool good = !localtime_s(&parts, &t);
#else
    const bool good = localtime_r(&t, &parts);
#endif
    if (!good || !std::strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", &parts)) return "?";
    return text;
}

std::string formatSize(int64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = double(bytes);
    size_t u = 0;
    for (; v >= 1024 && u + 1 < std::size(units); ++u) v /= 1024;
    char text[32];
    std::snprintf(text, sizeof text, u == 0 ? "%.0f %s" : v < 10 ? "%.2f %s" : v < 100 ? "%.1f %s" : "%.0f %s", v, units[u]);
    return text;
}

namespace {

const Value kMissing{"?", false};

Value yes(std::string text) { return {std::move(text), true}; }

Value joined(const Track& t, std::string_view name) {
    std::string out;
    bool any = false;
    for (auto& [n, value] : t.tags) {
        if (n != name) continue;
        (out += any ? ", " : "") += value;
        any = true;
    }
    return any ? yes(out) : kMissing;
}

Value first(const Track& t, std::initializer_list<const char*> names) {
    for (const char* n : names) if (Value v = joined(t, n); v.truth) return v;
    return kMissing;
}

Value information(const Track& t, std::string_view name) {
    const auto s = t.information(name);
    return s ? yes(std::string(*s)) : kMissing;
}

// "3/12" holds both a number and a total.
Value number(const Track& t, const char* tag, size_t digits) {
    Value v = joined(t, tag);
    if (!v.truth) return v;
    v.text = v.text.substr(0, v.text.find('/'));
    if (v.text.find_first_not_of("0123456789") == std::string::npos && !v.text.empty()) {
        v.text = std::to_string(toInteger(v.text));
        if (v.text.size() < digits) v.text.insert(0, digits - v.text.size(), '0');
    }
    return v;
}
Value total(const Track& t, std::initializer_list<const char*> names, const char* number) {
    if (Value v = first(t, names); v.truth) return v;
    const Value both = joined(t, number);
    const size_t slash = both.text.find('/');
    return both.truth && slash != std::string::npos ? yes(both.text.substr(slash + 1)) : kMissing;
}

} // namespace

Value trackField(const Track& t, std::string_view name) {
    const std::string path = t.path;
    const auto slash = path.rfind('/');
    const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    const std::string folder = slash == std::string::npos ? "" : path.substr(0, slash);
    const std::string stem = file.substr(0, file.rfind('.') == 0 ? std::string::npos : file.rfind('.'));

    if (name.rfind("__", 0) == 0) return information(t, name.substr(2));
    if (name == "artist") return first(t, {"artist", "album artist", "composer", "performer"});
    if (name == "album artist") return first(t, {"album artist", "artist", "composer", "performer"});
    if (name == "album") return first(t, {"album", "venue"});
    if (name == "title") { const Value v = joined(t, "title"); return v.truth ? v : yes(stem); }
    if (name == "track artist") {
        const Value a = joined(t, "artist"), b = joined(t, "album artist");
        return a.truth && b.truth && a.text != b.text ? a : kMissing;
    }
    if (name == "tracknumber" || name == "track") return number(t, "tracknumber", 2);
    if (name == "track number") return number(t, "tracknumber", 1);
    if (name == "discnumber" || name == "disc" || name == "disc number") return number(t, "discnumber", 1);
    if (name == "totaltracks") return total(t, {"totaltracks", "tracktotal"}, "tracknumber");
    if (name == "totaldiscs") return total(t, {"totaldiscs", "disctotal"}, "discnumber");

    if (name == "codec" || name == "codec_profile" || name == "bitrate" || name == "samplerate") return information(t, name);
    if (name == "channels") {
        const Value v = information(t, "channels");
        return v.text == "1" ? yes("mono") : v.text == "2" ? yes("stereo") : v.truth ? yes(v.text + "ch") : v;
    }
    if (name == "length") return t.length > 0 ? yes(formatTime(t.length)) : kMissing;
    if (name == "length_ex") return t.length > 0 ? yes(formatTime(t.length, true)) : kMissing;
    if (name == "length_seconds") return t.length > 0 ? yes(std::to_string(std::llround(t.length))) : kMissing;
    if (name == "length_seconds_fp") {
        char text[64];
        std::snprintf(text, sizeof text, "%.6f", t.length);
        for (char* c = text; *c; ++c) if (*c == ',') *c = '.';
        return t.length > 0 ? yes(text) : kMissing;
    }
    if (name == "length_samples") {
        const auto rate = t.information("samplerate");
        return rate && t.length > 0 ? yes(std::to_string(std::llround(t.length * double(toInteger(*rate))))) : kMissing;
    }

    if (name == "filename") return yes(stem);
    if (name == "filename_ext") return yes(file);
    if (name == "directoryname") return folder.empty() ? kMissing : yes(folder.substr(folder.rfind('/') + 1));
    if (name == "path" || name == "_path_raw") return yes(t.path);
    if (name == "subsong") return yes(std::to_string(t.subsong));
    if (name == "filesize") return t.size >= 0 ? yes(std::to_string(t.size)) : kMissing;
    if (name == "filesize_natural") return t.size >= 0 ? yes(formatSize(t.size)) : kMissing;
    if (name == "last_modified") return t.modified ? yes(formatDate(t.modified)) : kMissing;
    if (name == "added") return t.added ? yes(formatDate(t.added)) : kMissing;
    if (name == "play_count") return yes(std::to_string(statistics().get(t).plays));
    if (name == "first_played" || name == "last_played") {
        const Statistic s = statistics().get(t);
        const int64_t at = name == "first_played" ? s.first : s.last;
        return at ? yes(formatDate(at)) : kMissing;
    }
    if (name == "rating" || name == "rating_stars") {
        const int n = statistics().get(t).rating;
        const Value v = n ? yes(std::to_string(n)) : joined(t, "rating"); // the file's own, as long as there is none here
        if (name == "rating") return v;
        const auto stars = v.truth ? toInteger(v.text) : 0;
        if (stars < 1 || stars > 5) return kMissing;
        std::string out;
        for (int i = 1; i <= 5; ++i) out += i <= stars ? "\u2605" : "\u2606";
        return yes(out);
    }
    return joined(t, name);
}

} // namespace lv::core
