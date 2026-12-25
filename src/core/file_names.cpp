#include "file_names.h"
#include "text.h"

#include <algorithm>
#include <stdexcept>

namespace lv::core {

std::string fileName(const TitleFormat& pattern, const Track& track, bool portable) {
    Track safe = track;
    for (auto* fields : {&safe.tags, &safe.info}) {
        Fields::List all = *fields;
        for (auto& [name, value] : all) std::replace(value.begin(), value.end(), '/', '-');
        *fields = all;
    }
    const std::string text = pattern(safe) + "/";
    std::string out;
    bool named = false;
    for (size_t at = 0, end; (end = text.find('/', at)) != text.npos; at = end + 1) {
        std::u32string part = decode(std::string_view(text).substr(at, end - at));
        for (char32_t& c : part)
            if (c < 32 || c == 127 || (portable && std::u32string_view(U"\\:*?\"<>|").find(c) != std::u32string_view::npos)) c = '_';
        const auto trim = [&](std::u32string_view what) {
            while (!part.empty() && what.find(part.back()) != what.npos) part.pop_back();
        };
        part.erase(0, std::min(part.find_first_not_of(U' '), part.size()));
        trim(U" ");
        while (encode(part).size() > 230) part.pop_back(); // file systems allow 255 bytes, some for the extension
        trim(portable ? U" ." : U" ");
        if (portable) { // names of devices, whatever follows the dot
            const std::string stem = lower(encode(part.substr(0, part.find('.'))));
            const bool numbered = stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) && stem[3] >= '1' && stem[3] <= '9';
            if (numbered || stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") part.insert(0, U"_");
        }
        if (!part.empty() && part[0] == '.') part[0] = '_'; // hidden, or "..": the library would not see it
        named = !part.empty(); // of the last one, which is the file
        if (named) out += (out.empty() ? "" : "/") + encode(part);
    }
    if (!named) throw std::runtime_error("the pattern gives no file name for " + track.path);
    return out;
}

} // namespace lv::core
