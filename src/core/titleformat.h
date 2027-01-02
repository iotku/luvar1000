// The formatting language for titles, columns, sorting and file names:
//
//   %field%  'literal'  $function(a,b)  [shown only if a field inside exists]
//
// See docs/titleformat.md.
#pragma once
#include "track.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace lv::core {

// Text, and whether it counts as true: for a field, whether it exists.
struct Value { std::string text; bool truth = false; };

class TitleFormat {
public:
    // Fields that depend on more than the track, such as %playback_time% or %list_index%.
    // Asked first; nullopt passes the field on to the track.
    using Extra = std::function<std::optional<Value>(std::string_view name)>;

    TitleFormat() : TitleFormat("") {}
    explicit TitleFormat(std::string_view source); // never throws: mistakes show up in the output
    std::string operator()(const Track& track, const Extra& extra = {}) const { return evaluate(track, extra).text; }
    Value evaluate(const Track& track, const Extra& extra = {}) const;

    // An Extra that has this gets the colours of $rgb() and the like within the text. Elsewhere, as in the names of files,
    // these functions give nothing. A colour holds up to the next one: \3BBGGRR\3, or \3BBGGRR|BBGGRR\3 with another
    // for selected text, in hexadecimal digits. \3\3 is the usual one.
    static constexpr char kColours[] = "\3";
    // And one that has this gets what $set_style() says about a cell: \4, its arguments with \5 between them, \4.
    static constexpr char kStyles[] = "\4";
    // And one that has this gets the fonts of $set_font() and $set_format(): \6, f or s, the arguments with \5 between them, \6.
    // Each holds on top of those before it, up to \6r\6.
    static constexpr char kFonts[] = "\6";

    struct Node;
    struct Context { const Track& track; const Extra& extra; std::map<std::string, std::string> variables; };

private:
    std::shared_ptr<const Node> root_;
};

// %name% of a track, such as "artist" with its fallbacks, "length" or "filename". No value: text "?".
Value trackField(const Track& track, std::string_view name);

std::string formatTime(double seconds, bool milliseconds = false); // 3:07, 1:02:03, 3:07.250
std::string formatSize(int64_t bytes); // as %filesize_natural%
std::string formatDate(int64_t seconds);                           // local time, 2026-12-24 18:30:00

} // namespace lv::core
