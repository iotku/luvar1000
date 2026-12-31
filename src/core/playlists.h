// Playlists, the playback queue, and which track comes next. Use from one thread.
#pragma once
#include "query.h"

#include <chrono>
#include <deque>
#include <functional>
#include <random>
#include <set>
#include <unordered_map>
#include <utility>

namespace lv::core {

using TrackRef = std::shared_ptr<const Track>;

struct Item { uint64_t id; TrackRef track; }; // the id stays with the entry when it moves

enum class Order { Default, RepeatPlaylist, RepeatTrack, Random, ShuffleTracks, ShuffleAlbums, ShuffleFolders };

struct Playlist {
    uint64_t id = 0;
    std::string name;
    std::vector<Item> items;
    std::string query;       // of an autoplaylist: its contents follow the library and cannot be edited
    bool keepSorted = false; // autoplaylist: always in the query's order, instead of adding new tracks at the end
    uint64_t revision = 0;   // changes with every edit
    bool automatic() const { return !query.empty(); }
};

class Playlists {
public:
    explicit Playlists(uint32_t seed = std::random_device{}()) : random_(seed) {}

    const std::vector<Playlist>& all() const { return lists_; }
    const Playlist* find(uint64_t id) const;

    // The playlists themselves
    uint64_t create(const std::string& name, size_t at = SIZE_MAX);
    void rename(uint64_t id, const std::string& name);
    void move(uint64_t id, size_t to); // to: its index afterwards
    void remove(uint64_t id);
    uint64_t restore();                // brings back the playlist removed last; 0 if there is none
    void load(std::vector<Playlist> lists); // from storage, replacing everything

    // Entries, by index. These return false, changing nothing, for an autoplaylist or a bad index.
    bool insert(uint64_t list, size_t at, const std::vector<TrackRef>& tracks); // at may be past the end
    bool replace(uint64_t list, const std::vector<TrackRef>& tracks);           // everything in it
    bool erase(uint64_t list, std::vector<size_t> which);
    bool moveItems(uint64_t list, std::vector<size_t> which, size_t before); // as by dragging; before: an index as it is now
    bool sort(uint64_t list, const TitleFormat& by, bool descending = false, std::vector<size_t> which = {}, const std::vector<TitleFormat>& within = {}); // which: only these, in their places. within: each group of tracks that are the same by these (the outermost first), which comes together where its first track is
    bool shuffle(uint64_t list, std::vector<size_t> which = {});
    bool reverse(uint64_t list, std::vector<size_t> which = {});
    bool undo(uint64_t list);
    bool redo(uint64_t list);

    // What only restore(), undo() and redo() need can be kept elsewhere, such as on disk: removed playlists, and the entries of a step.
    // Each has a key. Those of at least so many entries that waited for so long, and hold tracks that would go from memory with them:
    std::vector<uint64_t> unused(size_t least, std::chrono::steady_clock::duration age);
    // To be stored: a single one, which is not copied, as that can be seen. Not while entries of it are still to be filled in
    std::shared_ptr<const std::vector<Playlist>> leave(uint64_t key);
    std::shared_ptr<void> left(uint64_t key, bool stored); // it was, or could not be. What it returns may take a while to delete
    std::set<uint64_t> away() const;                       // that left, or are about to
    std::function<bool(uint64_t key, std::vector<Item>& items)> fetch; // reads one again. If it cannot, nothing is restored or undone
    bool cameBack() { return std::exchange(cameBack_, false); } // since the last call: their tracks should be refreshed

    // An empty query makes it an ordinary playlist again, keeping its contents. Throws QueryError.
    void setQuery(uint64_t list, const std::string& query, bool keepSorted);
    // Updates tracks from the library, and the contents of autoplaylists.
    // others: tracks kept elsewhere. No entry holds on to the library as it was, which would keep all of it in memory.
    void refresh(const std::shared_ptr<const std::vector<Track>>& library, int64_t now, const std::vector<TrackRef*>& others = {});

    void update(const std::vector<Track>& tracks, const std::vector<TrackRef*>& others = {}); // the same tracks, read again
    // Entries that were added before their files were read become what is in those: one track or several, or
    // none, which removes them. By the track they were added with; also in what undo brings back.
    void fill(const std::unordered_map<const Track*, std::vector<TrackRef>>& read);
    void moved(const std::map<std::string, std::string>& paths); // files, by old path

    // The queue is played before anything else.
    struct Queued { uint64_t list, item; TrackRef track; };
    bool enqueue(uint64_t list, size_t index);
    void enqueue(TrackRef track) { queue_.push_back({0, 0, std::move(track)}); } // not in a playlist
    void unqueue(size_t at) { if (at < queue_.size()) queue_.erase(queue_.begin() + long(at)); }
    void clearQueue() { queue_.clear(); }
    const std::deque<Queued>& queue() const { return queue_; }

    // Playback
    Order order = Order::Default;
    TrackRef play(uint64_t list, size_t index); // null if there is no such entry
    // What comes next, so that it can be prepared; null track at the end. advance() then goes there.
    struct Choice { uint64_t list = 0, item = 0; TrackRef track; bool queued = false; };
    Choice choose(bool byUser);                 // byUser: leaves a repeated track
    void advance(const Choice& choice);
    TrackRef next(bool byUser) { const Choice c = choose(byUser); advance(c); return c.track; }
    TrackRef previous();
    struct Position { uint64_t list = 0, item = 0; size_t index = SIZE_MAX; }; // index SIZE_MAX: no longer in the list
    Position playing() const;     // goes through the whole list
    Position playingItem() const { return {list_, item_}; } // without the index, for what is asked for each row

private:
    struct Apart { // about entries that can leave
        uint64_t key = 0;
        std::chrono::steady_clock::time_point when{};
        enum { Here, Leaving, Away } state = Here;
        size_t count = 0;  // of the entries, once they are not here
        size_t since = 0;  // what they missed, in missed_
        std::shared_ptr<const std::vector<Playlist>> leaving{}; // has them until they are stored
    };
    struct Removed { Playlist list; size_t at = 0; Apart apart{}; }; // at: where it was
    struct Step { size_t at, count; std::vector<Item> items; Apart apart{}; }; // an edit: these take the place of `count` entries from `at`
    struct History { std::vector<Step> undo, redo; };
    Apart waiting() { Apart a; a.key = nextKey_++; a.when = std::chrono::steady_clock::now(); return a; }
    template <class F> void eachApart(F f); // of the entries and what is known about them, until it returns true
    void returned(std::vector<Item>& to, Apart& a, std::vector<Item> items);
    bool bring(std::vector<Item>& to, Apart& a); // whether they are here now
    bool step(uint64_t list, bool back);
    Playlist* get(uint64_t id);
    bool change(uint64_t list, Step step); // can be undone
    Step apply(Playlist& p, Step step);    // returns what takes it back
    void replace(Playlist& p, std::vector<Item> items) { apply(p, {0, p.items.size(), std::move(items)}); }
    template <class F> bool rearrange(uint64_t list, std::vector<size_t> which, F order);
    std::vector<size_t> playOrder(const Playlist& p) const;
    template <class F> void eachTrack(F change); // wherever one is kept, now or later; change returns whether it did
    TrackRef go(const Playlist& p, size_t index, bool remember = true);

    std::vector<Playlist> lists_;
    std::vector<Removed> removed_;
    std::map<uint64_t, History> history_;
    std::vector<std::function<void(TrackRef&)>> missed_; // what happened to tracks since the first of those that are not here left
    bool cameBack_ = false;
    std::deque<Queued> queue_;
    std::vector<std::pair<uint64_t, uint64_t>> played_; // list and item, for going back in random order
    uint64_t nextId_ = 1, nextRevision_ = 1, nextKey_ = 1;
    uint64_t list_ = 0, item_ = 0; // playing
    long after_ = -1; // if the playing entry is gone: the index it would follow
    std::mt19937_64 random_;
    uint64_t shuffleSeed_ = random_();
};

// .m3u, .m3u8, .pls and .fpl. Entries hold only what the file says: the path and perhaps title and length, and in .fpl
// all tags. Paths of Windows stay as they are, for MovedFiles.
std::vector<Track> readPlaylistFile(const std::string& path);                 // throws std::runtime_error
std::vector<Track> parseFpl(std::string_view data);                           // throws std::runtime_error
std::vector<Track> readWebPlaylist(const std::string& text, const std::string& address); // only what is on the web, too
void writePlaylistFile(const std::string& path, const std::vector<Item>& items); // .m3u8, relative to its folder where possible

} // namespace lv::core
