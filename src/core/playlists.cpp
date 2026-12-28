#include "playlists.h"
#include "text.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <unordered_map>
#include <unordered_set>

namespace lv::core {
namespace {

constexpr size_t kUndoEntries = 500000; // in all steps of a playlist, 24 bytes each
constexpr size_t kUndo = 100, kPlayed = 1000, kRemoved = 20;

uint64_t mix(uint64_t x) { // splitmix64
    x += 0x9E3779B97F4A7C15u;
    x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9u;
    x = (x ^ x >> 27) * 0x94D049BB133111EBu;
    return x ^ x >> 31;
}
uint64_t hash(const std::string& s) {
    uint64_t h = 0xCBF29CE484222325u;
    for (const char c : s) h = (h ^ uint8_t(c)) * 0x100000001B3u;
    return h;
}

// Sorted, without repeats; false if any is out of range.
bool tidy(std::vector<size_t>& which, size_t size) {
    std::sort(which.begin(), which.end());
    which.erase(std::unique(which.begin(), which.end()), which.end());
    return which.empty() || which.back() < size;
}

std::string identity(const Track& t) { return t.path.str() + '\0' + t.sheet.str() + '\0' + std::to_string(t.subsong) + '\0' + std::to_string(t.start); }

} // namespace

Playlist* Playlists::get(uint64_t id) {
    const auto i = std::find_if(lists_.begin(), lists_.end(), [id](auto& p) { return p.id == id; });
    return i == lists_.end() ? nullptr : &*i;
}
const Playlist* Playlists::find(uint64_t id) const { return const_cast<Playlists*>(this)->get(id); }

uint64_t Playlists::create(const std::string& name, size_t at) {
    Playlist p;
    p.id = nextId_++;
    p.name = name;
    p.revision = nextRevision_++;
    lists_.insert(lists_.begin() + long(std::min(at, lists_.size())), p);
    return p.id;
}
void Playlists::rename(uint64_t id, const std::string& name) {
    if (Playlist* p = get(id)) { p->name = name; p->revision = nextRevision_++; }
}
void Playlists::move(uint64_t id, size_t to) {
    Playlist* p = get(id);
    if (!p) return;
    Playlist moved = std::move(*p);
    lists_.erase(lists_.begin() + (p - lists_.data()));
    lists_.insert(lists_.begin() + long(std::min(to, lists_.size())), std::move(moved));
}
void Playlists::remove(uint64_t id) {
    Playlist* p = get(id);
    if (!p) return;
    const size_t at = size_t(p - lists_.data());
    removed_.emplace_back(std::move(*p), at);
    if (removed_.size() > kRemoved) { history_.erase(removed_.front().first.id); removed_.erase(removed_.begin()); }
    lists_.erase(lists_.begin() + long(at));
}
uint64_t Playlists::restore() {
    if (removed_.empty()) return 0;
    auto [p, at] = std::move(removed_.back());
    removed_.pop_back();
    const uint64_t id = p.id;
    p.revision = nextRevision_++;
    lists_.insert(lists_.begin() + long(std::min(at, lists_.size())), std::move(p));
    return id;
}
void Playlists::load(std::vector<Playlist> lists) {
    lists_ = std::move(lists);
    removed_.clear();
    history_.clear();
    queue_.clear();
    played_.clear();
    list_ = item_ = 0;
    after_ = -1;
    nextId_ = 1;
    for (auto& p : lists_) {
        nextId_ = std::max(nextId_, p.id + 1);
        nextRevision_ = std::max(nextRevision_, p.revision + 1);
        for (auto& i : p.items) nextId_ = std::max(nextId_, i.id + 1);
    }
}

// Editing

void Playlists::replace(Playlist& p, std::vector<Item> items) {
    if (p.id == list_) { // playback goes on from where its entry is, or was
        const auto at = std::find_if(p.items.begin(), p.items.end(), [this](auto& i) { return i.id == item_; });
        std::unordered_map<uint64_t, long> now;
        for (size_t i = 0; i < items.size(); ++i) now.emplace(items[i].id, long(i));
        if (!now.count(item_)) {
            long before = at != p.items.end() ? at - p.items.begin() : std::min(after_, long(p.items.size()) - 1);
            while (before >= 0 && !now.count(p.items[size_t(before)].id)) --before;
            after_ = before < 0 ? -1 : now[p.items[size_t(before)].id];
        }
    }
    p.items = std::move(items);
    p.revision = nextRevision_++;
}

bool Playlists::change(uint64_t list, std::vector<Item> items) {
    Playlist* p = get(list);
    if (!p || p->automatic()) return false;
    History& h = history_[list];
    h.redo.clear();
    h.undo.push_back(p->items);
    size_t entries = 0;
    for (auto& step : h.undo) entries += step.size();
    while (h.undo.size() > kUndo || (entries > kUndoEntries && h.undo.size() > 1)) { entries -= h.undo.front().size(); h.undo.erase(h.undo.begin()); }
    replace(*p, std::move(items));
    return true;
}
bool Playlists::undo(uint64_t list) {
    Playlist* p = get(list);
    History& h = history_[list];
    if (!p || p->automatic() || h.undo.empty()) return false;
    h.redo.push_back(p->items);
    replace(*p, std::move(h.undo.back()));
    h.undo.pop_back();
    return true;
}
bool Playlists::redo(uint64_t list) {
    Playlist* p = get(list);
    History& h = history_[list];
    if (!p || p->automatic() || h.redo.empty()) return false;
    h.undo.push_back(p->items);
    replace(*p, std::move(h.redo.back()));
    h.redo.pop_back();
    return true;
}

bool Playlists::insert(uint64_t list, size_t at, const std::vector<TrackRef>& tracks) {
    const Playlist* p = find(list);
    if (!p || p->automatic()) return false;
    if (tracks.empty()) return true;
    std::vector<Item> added;
    for (auto& t : tracks) added.push_back({nextId_++, t});
    auto items = p->items;
    items.insert(items.begin() + long(std::min(at, items.size())), added.begin(), added.end());
    return change(list, std::move(items));
}
bool Playlists::replace(uint64_t list, const std::vector<TrackRef>& tracks) {
    std::vector<Item> items;
    for (auto& t : tracks) items.push_back({nextId_++, t});
    return change(list, std::move(items));
}
bool Playlists::erase(uint64_t list, std::vector<size_t> which) {
    const Playlist* p = find(list);
    if (!p || p->automatic() || !tidy(which, p->items.size())) return false;
    if (which.empty()) return true;
    std::vector<Item> items;
    for (size_t i = 0, w = 0; i < p->items.size(); ++i) {
        if (w < which.size() && which[w] == i) ++w;
        else items.push_back(p->items[i]);
    }
    return change(list, std::move(items));
}
bool Playlists::moveItems(uint64_t list, std::vector<size_t> which, size_t before) {
    const Playlist* p = find(list);
    if (!p || p->automatic() || !tidy(which, p->items.size())) return false;
    if (which.empty()) return true;
    before = std::min(before, p->items.size());
    std::vector<Item> head, moved, tail;
    for (size_t i = 0; i < p->items.size(); ++i)
        (std::binary_search(which.begin(), which.end(), i) ? moved : i < before ? head : tail).push_back(p->items[i]);
    head.insert(head.end(), moved.begin(), moved.end());
    head.insert(head.end(), tail.begin(), tail.end());
    return change(list, std::move(head));
}

template <class F> bool Playlists::rearrange(uint64_t list, std::vector<size_t> which, F order) {
    const Playlist* p = find(list);
    if (!p || p->automatic() || !tidy(which, p->items.size())) return false;
    if (which.empty()) { which.resize(p->items.size()); std::iota(which.begin(), which.end(), 0); }
    std::vector<Item> part;
    for (const size_t i : which) part.push_back(p->items[i]);
    order(part);
    auto items = p->items;
    for (size_t i = 0; i < which.size(); ++i) items[which[i]] = part[i];
    return change(list, std::move(items));
}
bool Playlists::sort(uint64_t list, const TitleFormat& by, bool descending, std::vector<size_t> which, const std::vector<TitleFormat>& within) {
    return rearrange(list, std::move(which), [&](std::vector<Item>& items) {
        struct Keyed { std::string key; std::vector<size_t> groups; Item item; };
        std::vector<Keyed> keyed;
        keyed.reserve(items.size());
        std::map<std::pair<size_t, std::string>, size_t> first; // of each group: where it begins, by that of the one around it
        for (auto& i : items) {
            std::vector<size_t> groups;
            for (auto& level : within) groups.push_back(first.try_emplace({groups.empty() ? 0 : groups.back(), std::to_string(groups.size()) + ' ' + level(*i.track)}, keyed.size()).first->second);
            keyed.push_back({by(*i.track), std::move(groups), i});
        }
        std::stable_sort(keyed.begin(), keyed.end(), [descending](auto& a, auto& b) {
            if (a.groups != b.groups) return a.groups < b.groups;
            const int c = compareNatural(a.key, b.key);
            return descending ? c > 0 : c < 0;
        });
        for (size_t i = 0; i < items.size(); ++i) items[i] = keyed[i].item;
    });
}
bool Playlists::shuffle(uint64_t list, std::vector<size_t> which) {
    return rearrange(list, std::move(which), [&](auto& items) { std::shuffle(items.begin(), items.end(), random_); });
}
bool Playlists::reverse(uint64_t list, std::vector<size_t> which) {
    return rearrange(list, std::move(which), [](auto& items) { std::reverse(items.begin(), items.end()); });
}

void Playlists::setQuery(uint64_t list, const std::string& query, bool keepSorted) {
    if (!query.empty()) Query{query}; // throws if it is wrong
    Playlist* p = get(list);
    if (!p) return;
    p->query = query;
    p->keepSorted = keepSorted;
    p->revision = nextRevision_++;
    history_.erase(list);
}

void Playlists::refresh(const std::shared_ptr<const std::vector<Track>>& library, int64_t now, const std::vector<TrackRef*>& others) {
    // By hash, as the names of all tracks once more would take a lot of memory for a moment
    std::vector<std::pair<size_t, uint32_t>> known(library->size());
    for (size_t i = 0; i < library->size(); ++i) known[i] = {std::hash<std::string>()(identity((*library)[i])), uint32_t(i)};
    std::sort(known.begin(), known.end());
    const auto place = [&](const Track& t) { // SIZE_MAX if it is not in the library
        const std::string id = identity(t);
        const size_t key = std::hash<std::string>()(id);
        for (auto k = std::lower_bound(known.begin(), known.end(), std::pair{key, uint32_t(0)}); k != known.end() && k->first == key; ++k)
            if (identity((*library)[k->second]) == id) return size_t(k->second);
        return SIZE_MAX;
    };
    const auto ref = [&](size_t i) { return TrackRef(library, &(*library)[i]); };
    const auto same = [](const Track& a, const Track& b) {
        return a.tags == b.tags && a.info == b.info && a.length == b.length && a.size == b.size && a.modified == b.modified && a.added == b.added && a.end == b.end;
    };
    std::unordered_map<const Track*, std::pair<TrackRef, bool>> renewed; // by what they were, and whether they differ
    std::vector<TrackRef> held;                                          // keeps those keys from being used again
    const auto renew = [&](TrackRef& track) {
        if (!track) return false;
        const auto [at, fresh] = renewed.try_emplace(track.get());
        if (fresh) {
            held.push_back(track);
            if (const size_t k = place(*track); k != SIZE_MAX) at->second = {ref(k), !same(*track, (*library)[k])};
            else at->second = {track->added ? std::make_shared<const Track>(*track) : track, false}; // files outside the library are fine
        }
        track = at->second.first;
        return at->second.second;
    };
    for (auto& [p, at] : removed_) for (auto& item : p.items) renew(item.track);
    for (auto& [id, h] : history_) for (auto* steps : {&h.undo, &h.redo}) for (auto& items : *steps) for (auto& item : items) renew(item.track);
    for (auto& q : queue_) renew(q.track);
    for (auto* track : others) renew(*track);
    for (auto& p : lists_) {
        if (!p.automatic()) {
            bool changed = false;
            for (auto& item : p.items) changed |= renew(item.track);
            if (changed) p.revision = nextRevision_++;
            continue;
        }
        const Query query(p.query);
        const auto found = query.select(*library, now);
        std::unordered_map<std::string, uint64_t> ids; // entries keep theirs
        for (auto& item : p.items) ids.emplace(identity(*item.track), item.id);
        std::vector<Item> items;
        std::unordered_set<size_t> placed;
        if (!p.keepSorted) {
            const std::unordered_set<size_t> matching(found.begin(), found.end());
            for (auto& item : p.items) {
                const size_t k = place(*item.track);
                if (matching.count(k) && placed.insert(k).second) items.push_back({item.id, ref(k)});
            }
        }
        for (const size_t i : found) {
            if (placed.count(i)) continue;
            const auto id = ids.find(identity((*library)[i]));
            items.push_back({id == ids.end() ? nextId_++ : id->second, ref(i)});
        }
        const bool equal = std::equal(items.begin(), items.end(), p.items.begin(), p.items.end(), [&](auto& a, auto& b) { return a.id == b.id && same(*a.track, *b.track); });
        if (equal) p.items = std::move(items); // lets go of the old snapshot
        else replace(p, std::move(items));
    }
}

template <class F> void Playlists::eachTrack(F change) {
    const auto all = [&](std::vector<Item>& items) {
        bool changed = false;
        for (auto& item : items) changed |= change(item.track);
        return changed;
    };
    for (auto& p : lists_) if (all(p.items)) p.revision = nextRevision_++;
    for (auto& [p, at] : removed_) all(p.items);
    for (auto& [id, h] : history_) for (auto* steps : {&h.undo, &h.redo}) for (auto& items : *steps) all(items);
    for (auto& q : queue_) change(q.track);
}

void Playlists::moved(const std::map<std::string, std::string>& paths) {
    eachTrack([&](TrackRef& track) {
        const auto file = paths.find(track->path), sheet = paths.find(track->sheet);
        if (file == paths.end() && sheet == paths.end()) return false;
        Track t = *track;
        if (file != paths.end()) t.path = file->second;
        if (sheet != paths.end()) t.sheet = sheet->second;
        track = std::make_shared<const Track>(std::move(t));
        return true;
    });
}

void Playlists::fill(const std::unordered_map<const Track*, std::vector<TrackRef>>& read) {
    std::unordered_map<uint64_t, std::vector<uint64_t>> more; // ids for the further tracks of an entry, the same in every step
    const auto filled = [&](const std::vector<Item>& items, std::vector<Item>& out) {
        if (std::none_of(items.begin(), items.end(), [&](auto& i) { return read.count(i.track.get()); })) return false;
        out.reserve(items.size());
        for (auto& i : items) {
            const auto found = read.find(i.track.get());
            if (found == read.end()) { out.push_back(i); continue; }
            auto& ids = more[i.id];
            for (size_t n = 0; n < found->second.size(); ++n) {
                if (n > ids.size()) ids.push_back(nextId_++);
                out.push_back({n ? ids[n - 1] : i.id, found->second[n]});
            }
        }
        return true;
    };
    for (auto& p : lists_) if (std::vector<Item> now; filled(p.items, now)) replace(p, std::move(now));
    for (auto& [p, at] : removed_) if (std::vector<Item> now; filled(p.items, now)) p.items = std::move(now);
    for (auto& [id, h] : history_) for (auto* steps : {&h.undo, &h.redo}) for (auto& items : *steps) if (std::vector<Item> now; filled(items, now)) items = std::move(now);
    std::deque<Queued> queue;
    for (auto& q : queue_) {
        const auto found = read.find(q.track.get());
        if (found == read.end()) queue.push_back(q);
        else if (!found->second.empty()) queue.push_back({q.list, q.item, found->second[0]});
    }
    queue_ = std::move(queue);
}

void Playlists::update(const std::vector<Track>& tracks, const std::vector<TrackRef*>& others) {
    std::unordered_map<std::string, TrackRef> fresh;
    for (auto& t : tracks) fresh.emplace(identity(t), std::make_shared<const Track>(t));
    const auto renew = [&](TrackRef& track) {
        const auto found = fresh.find(identity(*track));
        if (found == fresh.end()) return false;
        track = found->second;
        return true;
    };
    eachTrack(renew);
    for (TrackRef* t : others) if (*t) renew(*t);
}

// Playback

bool Playlists::enqueue(uint64_t list, size_t index) {
    const Playlist* p = find(list);
    if (!p || index >= p->items.size()) return false;
    queue_.push_back({list, p->items[index].id, p->items[index].track});
    return true;
}

TrackRef Playlists::go(const Playlist& p, size_t index, bool remember) {
    if (remember && item_) {
        played_.emplace_back(list_, item_);
        if (played_.size() > kPlayed) played_.erase(played_.begin());
    }
    list_ = p.id;
    item_ = p.items[index].id;
    after_ = -1;
    return p.items[index].track;
}

TrackRef Playlists::play(uint64_t list, size_t index) {
    const Playlist* p = find(list);
    return p && index < p->items.size() ? go(*p, index) : nullptr;
}

Playlists::Position Playlists::playing() const {
    Position out{list_, item_, SIZE_MAX};
    if (const Playlist* p = find(list_))
        for (size_t i = 0; i < p->items.size(); ++i) if (p->items[i].id == item_) out.index = i;
    return out;
}

// A random order that stays the same while the program runs, so that going back works.
std::vector<size_t> Playlists::playOrder(const Playlist& p) const {
    std::vector<size_t> order(p.items.size());
    std::iota(order.begin(), order.end(), 0);
    if (this->order != Order::ShuffleTracks && this->order != Order::ShuffleAlbums && this->order != Order::ShuffleFolders) return order;
    static const TitleFormat album("%album artist%|%date%|%album%");
    std::vector<uint64_t> keys;
    for (auto& item : p.items) {
        const Track& t = *item.track;
        const uint64_t group = this->order == Order::ShuffleTracks ? item.id : hash(this->order == Order::ShuffleAlbums ? album(t) : t.path.substr(0, t.path.rfind('/')));
        keys.push_back(mix(group ^ shuffleSeed_));
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return keys[a] < keys[b]; });
    return order;
}

Playlists::Choice Playlists::choose(bool byUser) {
    if (!queue_.empty()) return {queue_.front().list, queue_.front().item, queue_.front().track, true};
    const Playlist* p = find(list_);
    if (!p || p->items.empty()) return {};
    const auto choice = [&](size_t i) { return Choice{p->id, p->items[i].id, p->items[i].track, false}; };
    const size_t at = playing().index, count = p->items.size();
    if (order == Order::RepeatTrack && !byUser && at != SIZE_MAX) return choice(at);
    if (order == Order::Random) {
        size_t i = size_t(random_() % (at == SIZE_MAX || count == 1 ? count : count - 1));
        if (at != SIZE_MAX && count > 1 && i >= at) ++i; // never the same twice in a row
        return choice(i);
    }
    const auto sequence = playOrder(*p);
    size_t place = 0;
    if (at == SIZE_MAX) {
        if (order == Order::Default || order == Order::RepeatPlaylist || order == Order::RepeatTrack) place = size_t(after_ + 1);
    } else {
        place = size_t(std::find(sequence.begin(), sequence.end(), at) - sequence.begin()) + 1;
    }
    if (place >= count) {
        if (order == Order::Default || order == Order::RepeatTrack) return {};
        place = 0;
    }
    return choice(sequence[place]);
}

void Playlists::advance(const Choice& c) {
    if (c.queued && !queue_.empty() && queue_.front().item == c.item && queue_.front().list == c.list) queue_.pop_front();
    if (const Playlist* p = find(c.list))
        for (size_t i = 0; i < p->items.size(); ++i)
            if (p->items[i].id == c.item) { go(*p, i, list_ != c.list || item_ != c.item); return; }
    // No longer in a playlist: afterwards playback goes on from where it was.
}

TrackRef Playlists::previous() {
    if (order == Order::Random)
        while (!played_.empty()) {
            const auto [list, item] = played_.back();
            played_.pop_back();
            if (const Playlist* p = find(list))
                for (size_t i = 0; i < p->items.size(); ++i) if (p->items[i].id == item) return go(*p, i, false);
        }
    const Playlist* p = find(list_);
    if (!p || p->items.empty()) return nullptr;
    const size_t at = playing().index;
    const auto sequence = playOrder(*p);
    size_t place;
    if (at == SIZE_MAX) place = size_t(std::max(after_, 0L));
    else {
        place = size_t(std::find(sequence.begin(), sequence.end(), at) - sequence.begin());
        if (place == 0) {
            if (order == Order::Default || order == Order::RepeatTrack || order == Order::Random) return nullptr;
            place = p->items.size();
        }
        --place;
    }
    return go(*p, sequence[place], false);
}

} // namespace lv::core
