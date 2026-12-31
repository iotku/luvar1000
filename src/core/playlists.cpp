#include "playlists.h"
#include "text.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace lv::core {
namespace {

constexpr size_t kUndoEntries = 500000; // that all steps of a playlist changed, 24 bytes each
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
    removed_.push_back({std::move(*p), at, nextRemoval_++, std::chrono::steady_clock::now()});
    if (removed_.size() > kRemoved) { history_.erase(removed_.front().list.id); removed_.erase(removed_.begin()); }
    lists_.erase(lists_.begin() + long(at));
}
uint64_t Playlists::restore() {
    if (removed_.empty() || removed_.back().state == Removed::Away) return 0;
    if (removed_.back().leaving) returned(removed_.back(), removed_.back().leaving->front().items);
    Playlist p = std::move(removed_.back().list);
    const size_t at = removed_.back().at;
    removed_.pop_back();
    const uint64_t id = p.id;
    p.revision = nextRevision_++;
    lists_.insert(lists_.begin() + long(std::min(at, lists_.size())), std::move(p));
    return id;
}
size_t Playlists::removedSize(const Removed& r) const {
    size_t out = r.list.items.size();
    if (const auto h = history_.find(r.list.id); h != history_.end()) for (auto* steps : {&h->second.undo, &h->second.redo}) for (auto& s : *steps) out += s.items.size();
    return out;
}
static auto byKey(uint64_t key) { return [key](const Playlists::Removed& r) { return r.key == key; }; }
void Playlists::returned(Removed& r, std::vector<Item> items) {
    for (auto& change : r.missed) for (auto& i : items) change(i.track);
    r.list.items = std::move(items);
    r.missed.clear();
    r.leaving.reset();
    r.state = Removed::Here;
}
std::shared_ptr<const std::vector<Playlist>> Playlists::leave(uint64_t key) {
    const auto r = std::find_if(removed_.begin(), removed_.end(), byKey(key));
    if (r == removed_.end() || r->state != Removed::Here) return {};
    auto all = std::make_shared<std::vector<Playlist>>(1);
    std::swap(all->front().items, r->list.items);
    Playlist& p = all->front(); // the rest of it is little
    std::tie(p.id, p.name, p.query, p.keepSorted, p.revision) = std::tie(r->list.id, r->list.name, r->list.query, r->list.keepSorted, r->list.revision);
    r->state = Removed::Leaving;
    return r->leaving = all;
}
std::shared_ptr<void> Playlists::left(uint64_t key, bool stored) {
    const auto r = std::find_if(removed_.begin(), removed_.end(), byKey(key));
    if (r == removed_.end() || r->state != Removed::Leaving) return nullptr; // it was brought back meanwhile
    if (!stored) {
        returned(*r, r->leaving->front().items);
        r->when = std::chrono::steady_clock::now();
        return nullptr;
    }
    r->state = Removed::Away;
    auto out = std::make_shared<std::pair<std::shared_ptr<const std::vector<Playlist>>, History>>();
    out->first.swap(r->leaving);
    if (const auto h = history_.find(r->list.id); h != history_.end()) { out->second = std::move(h->second); history_.erase(h); }
    return out;
}
bool Playlists::comeBack(uint64_t key, std::vector<Item> items) {
    const auto r = std::find_if(removed_.begin(), removed_.end(), byKey(key));
    if (r == removed_.end() || r->state != Removed::Away) return false;
    returned(*r, std::move(items));
    return true;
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

// Only the entries that change are touched, as going through all of a large playlist can be seen.
Playlists::Step Playlists::apply(Playlist& p, Step step) {
    const long from = long(step.at), to = long(step.at + step.count), grown = long(step.items.size()) - long(step.count);
    if (p.id == list_) { // playback goes on from where its entry is, or was
        const auto playing = [this](auto& i) { return i.id == item_; };
        const long at = std::find_if(p.items.begin(), p.items.end(), playing) - p.items.begin();
        const bool there = at < long(p.items.size());
        if ((!there || (at >= from && at < to)) && std::none_of(step.items.begin(), step.items.end(), playing)) {
            long before = there ? at : std::min(after_, long(p.items.size()) - 1);
            if (before >= to) before += grown;
            else if (before >= from) {
                std::unordered_map<uint64_t, long> now;
                for (size_t i = 0; i < step.items.size(); ++i) now.emplace(step.items[i].id, from + long(i));
                for (; before >= from; --before)
                    if (const auto i = now.find(p.items[size_t(before)].id); i != now.end()) { before = i->second; break; }
            }
            after_ = before;
        }
    }
    const auto old = p.items.begin() + from;
    const auto common = long(std::min(step.count, step.items.size()));
    std::swap_ranges(old, old + common, step.items.begin());
    if (grown > 0) {
        p.items.insert(old + common, std::make_move_iterator(step.items.begin() + common), std::make_move_iterator(step.items.end()));
        step.items.resize(size_t(common));
    } else {
        step.items.insert(step.items.end(), std::make_move_iterator(old + common), std::make_move_iterator(p.items.begin() + to));
        p.items.erase(old + common, p.items.begin() + to);
    }
    p.revision = nextRevision_++;
    return {step.at, size_t(to - from + grown), std::move(step.items)};
}

bool Playlists::change(uint64_t list, Step step) {
    Playlist* p = get(list);
    if (!p || p->automatic()) return false;
    History& h = history_[list];
    h.redo.clear();
    h.undo.push_back(apply(*p, std::move(step)));
    size_t entries = 0;
    for (auto& s : h.undo) entries += s.items.size();
    while (h.undo.size() > kUndo || (entries > kUndoEntries && h.undo.size() > 1)) { entries -= h.undo.front().items.size(); h.undo.erase(h.undo.begin()); }
    return true;
}
bool Playlists::undo(uint64_t list) {
    Playlist* p = get(list);
    History& h = history_[list];
    if (!p || p->automatic() || h.undo.empty()) return false;
    h.redo.push_back(apply(*p, std::move(h.undo.back())));
    h.undo.pop_back();
    return true;
}
bool Playlists::redo(uint64_t list) {
    Playlist* p = get(list);
    History& h = history_[list];
    if (!p || p->automatic() || h.redo.empty()) return false;
    h.undo.push_back(apply(*p, std::move(h.redo.back())));
    h.redo.pop_back();
    return true;
}

bool Playlists::insert(uint64_t list, size_t at, const std::vector<TrackRef>& tracks) {
    const Playlist* p = find(list);
    if (!p || p->automatic()) return false;
    if (tracks.empty()) return true;
    std::vector<Item> added;
    for (auto& t : tracks) added.push_back({nextId_++, t});
    return change(list, {std::min(at, p->items.size()), 0, std::move(added)});
}
bool Playlists::replace(uint64_t list, const std::vector<TrackRef>& tracks) {
    const Playlist* p = find(list);
    if (!p) return false;
    std::vector<Item> items;
    for (auto& t : tracks) items.push_back({nextId_++, t});
    return change(list, {0, p->items.size(), std::move(items)});
}
bool Playlists::erase(uint64_t list, std::vector<size_t> which) {
    const Playlist* p = find(list);
    if (!p || p->automatic() || !tidy(which, p->items.size())) return false;
    if (which.empty()) return true;
    const size_t from = which.front(), to = which.back() + 1;
    std::vector<Item> kept;
    for (size_t i = from, w = 0; i < to; ++i) {
        if (which[w] == i) ++w;
        else kept.push_back(p->items[i]);
    }
    return change(list, {from, to - from, std::move(kept)});
}
bool Playlists::moveItems(uint64_t list, std::vector<size_t> which, size_t before) {
    const Playlist* p = find(list);
    if (!p || p->automatic() || !tidy(which, p->items.size())) return false;
    if (which.empty()) return true;
    before = std::min(before, p->items.size());
    const size_t from = std::min(which.front(), before), to = std::max(which.back() + 1, before);
    std::vector<Item> head, moved, tail;
    for (size_t i = from; i < to; ++i)
        (std::binary_search(which.begin(), which.end(), i) ? moved : i < before ? head : tail).push_back(p->items[i]);
    head.insert(head.end(), moved.begin(), moved.end());
    head.insert(head.end(), tail.begin(), tail.end());
    return change(list, {from, to - from, std::move(head)});
}

template <class F> bool Playlists::rearrange(uint64_t list, std::vector<size_t> which, F order) {
    const Playlist* p = find(list);
    if (!p || p->automatic() || !tidy(which, p->items.size())) return false;
    if (which.empty()) { which.resize(p->items.size()); std::iota(which.begin(), which.end(), 0); }
    std::vector<Item> part;
    for (const size_t i : which) part.push_back(p->items[i]);
    order(part);
    if (which.empty()) return change(list, {0, 0, {}});
    const size_t from = which.front(), to = which.back() + 1;
    std::vector<Item> items(p->items.begin() + long(from), p->items.begin() + long(to));
    for (size_t i = 0; i < which.size(); ++i) items[which[i] - from] = std::move(part[i]);
    return change(list, {from, to - from, std::move(items)});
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
    for (auto& r : removed_) for (auto& item : r.list.items) renew(item.track); // those that are away or leaving need this once they are back
    for (auto& [id, h] : history_) for (auto* steps : {&h.undo, &h.redo}) for (auto& step : *steps) for (auto& item : step.items) renew(item.track);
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
    for (auto& r : removed_) { all(r.list.items); if (r.state != Removed::Here) r.missed.push_back(change); }
    for (auto& [id, h] : history_) for (auto* steps : {&h.undo, &h.redo}) for (auto& step : *steps) all(step.items);
    for (auto& q : queue_) change(q.track);
}

void Playlists::moved(const std::map<std::string, std::string>& paths) {
    eachTrack([known = std::make_shared<const std::map<std::string, std::string>>(paths)](TrackRef& track) {
        const auto file = known->find(track->path), sheet = known->find(track->sheet);
        if (file == known->end() && sheet == known->end()) return false;
        Track t = *track;
        if (file != known->end()) t.path = file->second;
        if (sheet != known->end()) t.sheet = sheet->second;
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
    // The steps of undo are for places in the playlist as it is after the ones before them, which move if an entry becomes none or several.
    const bool moves = std::any_of(read.begin(), read.end(), [](auto& r) { return r.second.size() != 1; });
    const auto history = [&](const Playlist& p) {
        const auto h = history_.find(p.id);
        if (h == history_.end()) return;
        const auto sizes = [&](const std::vector<Item>& items) {
            std::vector<uint32_t> out;
            out.reserve(items.size());
            for (auto& i : items) { const auto found = read.find(i.track.get()); out.push_back(found == read.end() ? 1 : uint32_t(found->second.size())); }
            return out;
        };
        const std::vector<uint32_t> now = moves ? sizes(p.items) : std::vector<uint32_t>{};
        for (auto* steps : {&h->second.undo, &h->second.redo}) {
            auto each = now;
            for (auto step = steps->rbegin(); step != steps->rend(); ++step) {
                if (moves) {
                    const auto from = each.begin() + long(step->at), to = from + long(step->count);
                    const size_t at = std::accumulate(each.begin(), from, size_t(0)), count = std::accumulate(from, to, size_t(0));
                    const auto put = sizes(step->items);
                    each.insert(each.erase(from, to), put.begin(), put.end());
                    step->at = at;
                    step->count = count;
                }
                if (std::vector<Item> all; filled(step->items, all)) step->items = std::move(all);
            }
        }
    };
    for (auto& p : lists_) { history(p); if (std::vector<Item> all; filled(p.items, all)) replace(p, std::move(all)); }
    for (auto& r : removed_) { history(r.list); if (std::vector<Item> all; filled(r.list.items, all)) r.list.items = std::move(all); }
    std::deque<Queued> queue;
    for (auto& q : queue_) {
        const auto found = read.find(q.track.get());
        if (found == read.end()) queue.push_back(q);
        else if (!found->second.empty()) queue.push_back({q.list, q.item, found->second[0]});
    }
    queue_ = std::move(queue);
}

void Playlists::update(const std::vector<Track>& tracks, const std::vector<TrackRef*>& others) {
    const auto fresh = std::make_shared<std::unordered_map<std::string, TrackRef>>();
    for (auto& t : tracks) fresh->emplace(identity(t), std::make_shared<const Track>(t));
    const auto renew = [fresh](TrackRef& track) {
        const auto found = fresh->find(identity(*track));
        if (found == fresh->end()) return false;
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
