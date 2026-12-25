// Searches, as typed in the search box and stored in autoplaylists:
//
//   abba waterloo
//   artist HAS bach AND NOT genre IS jazz
//   %date% AFTER 1999 SORT BY %album artist%|%date%
//
// See docs/query.md.
#pragma once
#include "titleformat.h"

#include <atomic>
#include <stdexcept>

namespace lv::core {

struct QueryError : std::runtime_error { using std::runtime_error::runtime_error; };

class Query {
public:
    explicit Query(std::string_view text); // throws QueryError. Empty text matches nothing, ALL everything.
    bool matches(const Track& track, int64_t now) const; // now: seconds since 1970, for DURING LAST
    bool sorted() const { return sort_.has_value(); }
    // Indices of the matching tracks, sorted if the query says so and in their own order otherwise.
    // On several threads if there are many. Once stop is set the result is of no use.
    std::vector<size_t> select(const std::vector<Track>& tracks, int64_t now, const std::atomic<bool>* stop = nullptr) const;

    struct Node;

private:
    std::shared_ptr<const Node> root_;
    std::optional<TitleFormat> sort_;
    bool descending_ = false;
};

// Order for lists of names: no case or accents, and numbers by value, so "Track 2" comes before "Track 10".
int compareNatural(std::string_view a, std::string_view b);
int compareFolded(std::string_view a, std::string_view b); // the same, of what fold() returned: to compare the same names often

} // namespace lv::core
