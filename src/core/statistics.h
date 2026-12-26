// How often and when tracks were played, and how the user rates them. Kept apart from files and tags, by what
// a track is: tracks with the same artist, album, disc, number and title share it, also in other formats or places.
#pragma once
#include "track.h"

#include <map>
#include <shared_mutex>

namespace lv::core {

struct Statistic {
    int64_t plays = 0, first = 0, last = 0; // times: seconds since 1970; 0 if never
    int rating = 0;                         // 1 to 5; 0 if none
    bool operator==(const Statistic&) const = default;
    bool empty() const { return *this == Statistic{}; }
};

// From any thread
class Statistics {
public:
    using Entries = std::map<std::string, Statistic>;
    static std::string key(const Track& track); // by its path, if its tags do not tell it apart
    void load(Entries all);                     // replaces everything
    Statistic get(const Track& track) const;
    // These return what is to be saved. An empty one was removed
    Entries set(const Track& track, const Statistic& now);
    Entries retagged(const Track& before, const Track& after); // which has the same from now on, if it has nothing yet
    Entries moved(const std::map<std::string, std::string>& paths); // files, by old path

private:
    mutable std::shared_mutex mutex_;
    Entries all_;
};
Statistics& statistics(); // those that %play_count%, %first_played%, %last_played%, %rating% and %rating_stars% show

bool usesStatistics(std::string_view text); // whether a query or title formatting may depend on them

} // namespace lv::core
