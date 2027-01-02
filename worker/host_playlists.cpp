// Playlists and playback control for components. Both live in the player, while components expect
// answers at once. So here is a copy: a component's changes go to it and, as commands, to the player,
// which sends its own state whenever that changes.

#include "host.h"

#include <SDK/play_callback.h>
#include <SDK/output.h>
#include <SDK/playback_control.h>
#include <SDK/playlist.h>
#include <SDK/ui.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>

using lv::bridge::kEnd;
using lv::bridge::PlayerCommand;
using lv::bridge::PlayerState;
using lv::bridge::TrackData;

namespace {

struct Slot {
    uint32_t dirOff = UINT32_MAX, nameOff = 0, subsong = 0; // dirOff == UINT32_MAX: none; dirOff == nameOff: full path at nameOff
    metadb_handle_ptr handle; // kept for component-inserted or selected tracks; player entries create handles lazily
};

struct List {
    uint32_t key = 0;
    std::string name;
    std::string pool; // NUL-terminated directory prefixes and filenames shared by packed slots
    std::vector<Slot> items; // empty slot for files, which the player does not tell about
    bool partial = false; // some that the player does tell about are missing
    size_t focus = SIZE_MAX;
    // What components noted about it. The player does not keep these, so they last until the worker ends.
    std::vector<std::pair<GUID, std::vector<uint8_t>>> notes;
    std::vector<std::pair<GUID, service_ptr>> objects;

    metadb_handle_ptr item(size_t n) const {
        if (n >= items.size()) return {};
        const Slot& s = items[n];
        if (s.handle.is_valid()) return s.handle;
        if (s.dirOff == UINT32_MAX) return {};
        if (s.dirOff == s.nameOff) return trackAt(pool.c_str() + s.nameOff, s.subsong);
        std::string full(pool.c_str() + s.dirOff);
        full += pool.c_str() + s.nameOff;
        return trackAt(full.c_str(), s.subsong);
    }
};
std::vector<List> g_lists;
size_t g_active = SIZE_MAX, g_start = SIZE_MAX; // start: where Play begins, if a component chose
uint32_t g_sent = 0, g_nextKey = lv::bridge::kWorkerKeys;
PlayerState g_now;       // its lists are not used
metadb_handle_ptr g_nowTrack; // held, as its tags are only told once
uint64_t g_nowTime = 0; // when it was told

void tell(const PlayerCommand& c) { ++g_sent; sendCommand(c); }
void tell(PlayerCommand::Kind kind, uint32_t list = 0, uint32_t index = kEnd, double seconds = 0) {
    PlayerCommand c;
    c.kind = kind; c.list = list; c.index = index; c.seconds = seconds;
    tell(c);
}
} // namespace
TrackData asTold(const metadb_handle_ptr& track) {
    TrackData t;
    t.path = playerPath(track->get_path());
    t.subsong = track->get_subsong_index();
    if (const auto info = track->get_info_ref(); info.is_valid()) describe(t, info->info());
    return t;
}
namespace {
size_t indexOf(uint32_t key) {
    for (size_t i = 0; i < g_lists.size(); ++i) if (g_lists[i].key == key) return i;
    return SIZE_MAX;
}
List* at(size_t i) { return i < g_lists.size() ? &g_lists[i] : nullptr; }

// What is in the playlists can be much, and few components care. The player sends it once one does, which waits meanwhile
Monitor g_arrival; // for these two
bool g_waiting = false;
std::vector<lv::bridge::Bytes> g_arrived;
using EntriesLock = std::lock_guard<Monitor>;
uint32_t g_number = 0; // of the player's state that was used last
void fillItems(List& to, const PlayerState::List& from) {
    if (from.addresses.empty()) return;
    uint32_t lastDirOff = UINT32_MAX;
    size_t lastDirLen = 0;
    for (auto& [i, t] : from.addresses) {
        if (i >= to.items.size()) continue;
        if (const auto& held = to.items[i].handle; held.is_valid() && held == trackAt(t.path.c_str(), t.subsong)) continue; // otherwise another one is there now
        const size_t slash = t.path.rfind('/');
        if (slash != std::string::npos) {
            const size_t dirLen = slash + 1;
            if (lastDirOff == UINT32_MAX || lastDirLen != dirLen || memcmp(to.pool.data() + lastDirOff, t.path.data(), dirLen) != 0) {
                lastDirOff = uint32_t(to.pool.size());
                lastDirLen = dirLen;
                to.pool.append(t.path.data(), dirLen);
                to.pool.push_back('\0');
            }
            const uint32_t nameOff = uint32_t(to.pool.size());
            to.pool.append(t.path.data() + dirLen, t.path.size() - dirLen);
            to.pool.push_back('\0');
            to.items[i] = {lastDirOff, nameOff, t.subsong, {}};
        } else {
            const uint32_t nameOff = uint32_t(to.pool.size());
            to.pool.append(t.path);
            to.pool.push_back('\0');
            to.items[i] = {nameOff, nameOff, t.subsong, {}};
        }
    }
}
void needEntries(size_t list) {
    static bool given_up = false;
    if (!at(list) || !at(list)->partial || given_up || !core_api::is_main_thread()) return;
    { const EntriesLock lock(g_arrival); g_arrived.clear(); g_waiting = true; }
    PlayerCommand c;
    c.kind = PlayerCommand::Entries;
    sendCommand(c); // which is not counted
    size_t arrived = 0;
    {
        const EntriesLock lock(g_arrival);
        const uint64_t begun = ticks();
        for (bool done = false; !done;) {
            for (uint64_t gone; g_arrived.empty() && (gone = ticks() - begun) < 10000;) g_arrival.wait(10000 - gone);
            if (g_arrived.empty()) {
                fprintf(stderr, "worker: the player did not say what is in its playlists\n");
                given_up = true; // it will, whenever something changes
                break;
            }
            auto all = std::exchange(g_arrived, {});
            for (auto& bytes : all) {
                PlayerState s;
                try { lv::bridge::Reader r(bytes); get(r, s); } catch (std::exception const& e) { fprintf(stderr, "worker: %s\n", e.what()); continue; }
                bytes = {};
                if (s.commands != g_sent && s.commands != lv::bridge::kEnd) continue; // it writes again once it has done all that was asked here
                for (auto& l : s.lists) {
                    arrived += l.addresses.size();
                    const size_t i = indexOf(l.key);
                    if (i == SIZE_MAX) continue;
                    List& here = g_lists[i];
                    fillItems(here, l);
                    here.partial = here.items.size() != l.count; // it was changed there, so what is used later has the rest
                    if (!here.partial) { l.changed = false; l.addresses = {}; }
                }
                g_number = s.number;
                postState(s); // for all else in it, as components may be told of that, which must not happen here
                done = true;
            }
        }
        g_waiting = false;
    }
    if (arrived > 1000) tidyMemory();
}

// What is selected in the active playlist, by index, and who wants to know. The player tells once one does.
struct Chosen {
    uint32_t index;
    TrackData data;
    metadb_handle_ptr track; // held, as its tags are only told once
};
std::vector<Chosen> g_chosen;
void wantSelection() {
    static bool asked = false;
    if (std::exchange(asked, true)) return;
    PlayerCommand c;
    c.kind = PlayerCommand::Selection;
    sendCommand(c); // which is not counted
}
bool isChosen(size_t index) {
    const auto at = std::lower_bound(g_chosen.begin(), g_chosen.end(), index, [](auto& e, size_t i) { return e.index < i; });
    return at != g_chosen.end() && at->index == index;
}
template <class T> struct Registered {
    std::vector<std::pair<T*, unsigned>> all;
    void add(T* c, unsigned flags) { remove(c); all.emplace_back(c, flags); }
    void remove(T* c) { all.erase(std::remove_if(all.begin(), all.end(), [&](auto& e) { return e.first == c; }), all.end()); }
    template <class F> void tell(unsigned flags, F f) {
        const auto now = all; // they may come and go meanwhile
        for (auto& [c, wanted] : now) {
            const T* const each = c;
            if (!(wanted & flags) || std::none_of(all.begin(), all.end(), [&](auto& e) { return e.first == each; })) continue;
            try { f(*c); } catch (std::exception const& e) { fprintf(stderr, "playlist listener: %s\n", e.what()); }
        }
    }
};
Registered<playlist_callback> g_ofPlaylists;
Registered<playlist_callback_single> g_ofActive;
Registered<ui_selection_callback> g_ofSelection; // flags: 1, and 2 for those that want no played track instead of none

template <class T> T* find(std::vector<std::pair<GUID, T>>& all, const GUID& id) {
    for (auto& [key, value] : all) if (key == id) return &value;
    return nullptr;
}
template <class T> void put(std::vector<std::pair<GUID, T>>& all, const GUID& id, T value) {
    if (T* there = find(all, id)) *there = std::move(value);
    else all.emplace_back(id, std::move(value));
}
template <class T> bool drop(std::vector<std::pair<GUID, T>>& all, const GUID& id) {
    const auto gone = std::remove_if(all.begin(), all.end(), [&](auto& e) { return e.first == id; });
    const bool any = gone != all.end();
    all.erase(gone, all.end());
    return any;
}
// A playlist's id for components: its key is the first part. Good for as long as the player runs.
GUID idOf(uint32_t key) { return {key, 0x5b1e, 0x4c7a, {0x9d, 0x42, 0x61, 0x0f, 0xe3, 0x8b, 0x27, 0xc4}}; }
void play(size_t list, size_t index) {
    g_start = SIZE_MAX;
    g_now.on = false; // until the player says what became of it
    tell(PlayerCommand::Play, at(list)->key, uint32_t(index));
}
template <class T> void keep(std::vector<T>& items, const bit_array& remove) {
    size_t to = 0;
    for (size_t i = 0; i < items.size(); ++i) if (!remove[i]) { if (to != i) items[to] = std::move(items[i]); ++to; }
    items.resize(to);
}

class PlaylistManager : public playlist_manager_v6 {
    using Script = service_ptr_t<titleformat_object>;
    using Lock = service_ptr_t<playlist_lock>;
    using Paths = pfc::list_base_const_t<const char*>;

public:
    t_size get_playlist_count() override { return g_lists.size(); }
    t_size get_active_playlist() override { return g_active; }
    void set_active_playlist(t_size i) override {
        if (!at(i) || i == g_active) return;
        g_active = i;
        g_chosen.clear();
        tell(PlayerCommand::Activate, at(i)->key);
    }
    t_size get_playing_playlist() override { return g_start != SIZE_MAX ? g_start : g_now.on ? indexOf(g_now.playing) : SIZE_MAX; }
    void set_playing_playlist(t_size i) override { g_start = at(i) ? i : SIZE_MAX; }
    bool remove_playlists(const bit_array& mask) override {
        const uint32_t active = at(g_active) ? at(g_active)->key : 0;
        size_t droppedPool = 0;
        for (size_t i = 0; i < g_lists.size(); ++i) if (mask[i]) { droppedPool += g_lists[i].pool.size(); tell(PlayerCommand::Remove, g_lists[i].key); }
        const size_t before = g_lists.size();
        keep(g_lists, mask);
        g_active = indexOf(active);
        if (g_active == SIZE_MAX) g_chosen.clear();
        g_start = SIZE_MAX;
        if (droppedPool > (1u << 20)) tidyMemory();
        return g_lists.size() != before;
    }
    t_size create_playlist(const char* name, t_size length, t_size index) override {
        index = std::min<size_t>(index, g_lists.size());
        PlayerCommand c;
        c.kind = PlayerCommand::Create;
        c.list = g_nextKey++;
        c.index = uint32_t(index);
        c.name.assign(name, pfc::strlen_max(name, length));
        g_lists.insert(g_lists.begin() + ptrdiff_t(index), List{c.list, c.name, {}, {}, false, SIZE_MAX, {}, {}});
        for (size_t* i : {&g_active, &g_start}) if (*i != SIZE_MAX && *i >= index) ++*i;
        tell(c);
        return index;
    }
    bool reorder(const t_size*, t_size) override { return false; }

    t_size playlist_get_item_count(t_size i) override { return at(i) ? at(i)->items.size() : 0; }
    void playlist_enum_items(t_size i, enum_items_callback& callback, const bit_array& mask) override {
        if (!at(i)) return;
        needEntries(i);
        if (i == g_active) wantSelection();
        // MilkDrop asks for each entry on its own, of all there are. So nothing here may take longer the more there are
        const uint32_t key = at(i)->key;
        const size_t count = at(i)->items.size();
        for (size_t n = mask.find_first(true, 0, count); n < count; n = mask.find_next(true, n, count)) {
            if (!at(i) || at(i)->key != key || n >= at(i)->items.size()) return; // the callback changed something
            const metadb_handle_ptr item = at(i)->item(n);
            if (item.is_valid() && !callback.on_item(n, item, i == g_active && isChosen(n))) return;
        }
    }
    t_size playlist_get_focus_item(t_size i) override { return at(i) && at(i)->focus < at(i)->items.size() ? at(i)->focus : SIZE_MAX; }
    bool playlist_get_name(t_size i, pfc::string_base& out) override { if (at(i)) out = at(i)->name.c_str(); return at(i) != nullptr; }
    bool playlist_reorder_items(t_size, const t_size*, t_size) override { return false; }
    void playlist_set_selection(t_size, const bit_array&, const bit_array&) override {} // is the player's window's
    bool playlist_remove_items(t_size i, const bit_array& mask) override {
        if (!at(i)) return false;
        PlayerCommand c;
        c.kind = PlayerCommand::Erase;
        c.list = at(i)->key;
        for (size_t n = 0; n < at(i)->items.size(); ++n) if (mask[n]) c.entries.push_back(uint32_t(n));
        if (c.entries.empty()) return false;
        keep(at(i)->items, mask);
        if (at(i)->items.empty() && !at(i)->pool.empty()) {
            const bool large = at(i)->pool.size() > (1u << 20);
            at(i)->pool.clear();
            at(i)->pool.shrink_to_fit();
            if (large) tidyMemory();
        }
        if (i == g_active) g_chosen.clear(); // the player will tell
        at(i)->focus = SIZE_MAX;
        tell(c);
        return true;
    }
    bool playlist_replace_item(t_size i, t_size n, const metadb_handle_ptr& track) override {
        if (!at(i) || n >= at(i)->items.size() || !playlist_remove_items(i, pfc::bit_array_one(n))) return false;
        return playlist_insert_items(i, n, pfc::list_single_ref_t<metadb_handle_ptr>(track), pfc::bit_array_false()) != SIZE_MAX;
    }
    void playlist_set_focus_item(t_size i, t_size n) override {
        if (!at(i)) return;
        at(i)->focus = n;
        if (n < at(i)->items.size()) tell(PlayerCommand::Focus, at(i)->key, uint32_t(n));
    }
    t_size playlist_insert_items(t_size i, t_size base, const pfc::list_base_const_t<metadb_handle_ptr>& tracks, const bit_array&) override {
        if (!at(i)) return SIZE_MAX;
        auto& items = at(i)->items;
        base = std::min<size_t>(base, items.size());
        PlayerCommand c;
        c.kind = PlayerCommand::Insert;
        c.list = at(i)->key;
        c.index = uint32_t(base);
        std::vector<Slot> fresh;
        fresh.reserve(tracks.get_count());
        for (size_t n = 0; n < tracks.get_count(); ++n) {
            c.tracks.push_back(asTold(tracks[n]));
            fresh.push_back({UINT32_MAX, 0, 0, tracks[n]});
        }
        items.insert(items.begin() + ptrdiff_t(base), fresh.begin(), fresh.end());
        if (i == g_active) g_chosen.clear();
        if (!fresh.empty()) tell(c);
        return base;
    }
    void playlist_ensure_visible(t_size, t_size) override {}
    bool playlist_rename(t_size i, const char* name, t_size length) override {
        if (!at(i)) return false;
        PlayerCommand c;
        c.kind = PlayerCommand::Rename;
        c.list = at(i)->key;
        c.name = at(i)->name = std::string(name, pfc::strlen_max(name, length));
        tell(c);
        return true;
    }
    void playlist_undo_backup(t_size) override {} // the player keeps each change
    bool playlist_undo_restore(t_size) override { return false; }
    bool playlist_redo_restore(t_size) override { return false; }
    bool playlist_is_undo_available(t_size) override { return false; }
    bool playlist_is_redo_available(t_size) override { return false; }
    void playlist_item_format_title(t_size list, t_size item, titleformat_hook* hook, pfc::string_base& out, const Script& script, titleformat_text_filter* filter, playback_control::t_display_level) override {
        out.reset();
        needEntries(list);
        if (const metadb_handle_ptr track = at(list) ? at(list)->item(item) : metadb_handle_ptr(); track.is_valid()) track->format_title(hook, out, script, filter);
    }
    bool get_playing_item_location(t_size* list, t_size* index) override {
        const size_t i = g_now.on ? indexOf(g_now.playing) : SIZE_MAX;
        if (i == SIZE_MAX || g_now.index == kEnd) return false;
        *list = i;
        *index = g_now.index;
        return true;
    }
    bool playlist_sort_by_format(t_size, const char*, bool) override { return false; }
    void on_files_deleted_sorted(const Paths&) override {}
    void on_files_moved_sorted(const Paths&, const Paths&) override {}
    bool playlist_lock_install(t_size, const Lock&) override { return false; }
    bool playlist_lock_uninstall(t_size, const Lock&) override { return false; }
    bool playlist_lock_is_present(t_size) override { return false; }
    bool playlist_lock_query_name(t_size, pfc::string_base&) override { return false; }
    bool playlist_lock_show_ui(t_size) override { return false; }
    t_uint32 playlist_lock_get_filter_mask(t_size) override { return 0; }
    t_size playback_order_get_count() override { return 1; }
    const char* playback_order_get_name(t_size) override { return "Default"; }
    GUID playback_order_get_guid(t_size) override { return pfc::guid_null; }
    t_size playback_order_get_active() override { return 0; }
    void playback_order_set_active(t_size) override {}
    void queue_remove_mask(const bit_array&) override {}
    void queue_add_item_playlist(t_size, t_size) override {}
    void queue_add_item(metadb_handle_ptr) override {}
    t_size queue_get_count() override { return 0; }
    void queue_get_contents(pfc::list_base_t<t_playback_queue_item>& out) override { out.remove_all(); }
    t_size queue_find_index(const t_playback_queue_item&) override { return SIZE_MAX; }
    // TODO: of all that they may listen for, only what is selected and which playlist is active is reported
    void register_callback(playlist_callback* c, unsigned flags) override { wantSelection(); g_ofPlaylists.add(c, flags); }
    void register_callback(playlist_callback_single* c, unsigned flags) override { wantSelection(); g_ofActive.add(c, flags); }
    void unregister_callback(playlist_callback* c) override { g_ofPlaylists.remove(c); }
    void unregister_callback(playlist_callback_single* c) override { g_ofActive.remove(c); }
    void modify_callback(playlist_callback* c, unsigned flags) override { g_ofPlaylists.add(c, flags); }
    void modify_callback(playlist_callback_single* c, unsigned flags) override { g_ofActive.add(c, flags); }
    bool playlist_execute_default_action(t_size i, t_size n) override {
        if (!at(i) || n >= at(i)->items.size()) return false;
        play(i, n);
        return true;
    }

    // Version 2: notes of components about a playlist
    void playlist_set_property(t_size i, const GUID& id, stream_reader* in, t_size, abort_callback& abort) override {
        if (!at(i)) return;
        std::vector<uint8_t> data;
        uint8_t part[4096];
        while (const size_t got = in->read(part, sizeof part, abort)) data.insert(data.end(), part, part + got);
        if (at(i)) put(at(i)->notes, id, std::move(data));
    }
    bool playlist_get_property(t_size i, const GUID& id, stream_writer* out, abort_callback& abort) override {
        const auto* there = at(i) ? find(at(i)->notes, id) : nullptr;
        if (!there) return false;
        const auto data = *there;
        out->write_object(data.data(), data.size(), abort);
        return true;
    }
    bool playlist_have_property(t_size i, const GUID& id) override { return at(i) && find(at(i)->notes, id); }
    bool playlist_remove_property(t_size i, const GUID& id) override { return at(i) && drop(at(i)->notes, id); }
    void playlist_set_runtime_property(t_size i, const GUID& id, service_ptr object) override { if (at(i)) put(at(i)->objects, id, std::move(object)); }
    bool playlist_get_runtime_property(t_size i, const GUID& id, service_ptr& out) override {
        const auto* there = at(i) ? find(at(i)->objects, id) : nullptr;
        if (there) out = *there;
        return there != nullptr;
    }
    bool playlist_have_runtime_property(t_size i, const GUID& id) override { return at(i) && find(at(i)->objects, id); }
    bool playlist_remove_runtime_property(t_size i, const GUID& id) override { return at(i) && drop(at(i)->objects, id); }

    // Version 3: removed playlists, which the player keeps to itself
    t_size recycler_get_count() override { return 0; }
    void recycler_get_content(t_size, metadb_handle_list_ref out) override { out.remove_all(); }
    void recycler_get_name(t_size, pfc::string_base& out) override { out.reset(); }
    t_uint32 recycler_get_id(t_size) override { return 0; }
    void recycler_purge(const bit_array&) override {}
    void recycler_restore(t_size) override {}

    // Version 4: moving a playlist elsewhere together with its notes, which are left out
    void playlist_get_sideinfo(t_size, stream_writer*, abort_callback&) override {}
    t_size create_playlist_ex(const char* name, t_size length, t_size index, metadb_handle_list_cref content, stream_reader*, abort_callback&) override {
        index = create_playlist(name, length, index);
        playlist_insert_items(index, 0, content, pfc::bit_array_false());
        return index;
    }

    // Versions 5 and 6
    GUID playlist_get_guid(size_t i) override { return at(i) ? idOf(at(i)->key) : pfc::guid_null; }
    size_t find_playlist_by_guid(const GUID& id) override { return id == idOf(id.Data1) ? indexOf(id.Data1) : SIZE_MAX; }
    void set_callback_merit(playlist_callback*, fb2k::callback_merit_t) override {}
    void set_callback_merit(playlist_callback_single*, fb2k::callback_merit_t) override {}
};

class Playback : public playback_control_v4 {
public:
    bool get_now_playing(metadb_handle_ptr& out) override {
        if (g_now.on) out = g_nowTrack;
        return g_now.on;
    }
    void start(t_track_command command, bool) override {
        const size_t list = g_start != SIZE_MAX ? g_start : g_active;
        g_start = SIZE_MAX;
        switch (command) {
        case track_command_next: return tell(PlayerCommand::Next);
        case track_command_prev: return tell(PlayerCommand::Previous);
        case track_command_rand: return tell(PlayerCommand::Random);
        case track_command_resume: return tell(PlayerCommand::Pause, 0, 0);
        default:
            if (at(list) && !at(list)->items.empty()) return play(list, at(list)->focus < at(list)->items.size() ? at(list)->focus : 0);
            tell(PlayerCommand::Resume);
        }
    }
    void stop() override { tell(PlayerCommand::Stop); }
    bool is_playing() override { return g_now.on; }
    bool is_paused() override { return g_now.on && g_now.paused; }
    void pause(bool on) override { tell(PlayerCommand::Pause, 0, on); }
    bool get_stop_after_current() override { return false; }
    void set_stop_after_current(bool) override {}
    void set_volume(float) override {} // the user's
    float get_volume() override { return 0; }
    void volume_up() override {}
    void volume_down() override {}
    void volume_mute_toggle() override {}
    void playback_seek(double seconds) override { tell(PlayerCommand::Seek, 0, kEnd, seconds); }
    void playback_seek_delta(double by) override { playback_seek(std::max(0.0, playback_get_position() + by)); }
    bool playback_can_seek() override { return g_now.on && g_now.canSeek; }
    double playback_get_position() override { return g_now.on ? g_now.position + (g_now.paused ? 0 : double(ticks() - g_nowTime) / 1000) : 0; }
    bool playback_format_title(titleformat_hook* hook, pfc::string_base& out, const service_ptr_t<titleformat_object>& script, titleformat_text_filter* filter, t_display_level) override {
        out.reset();
        metadb_handle_ptr track;
        if (!get_now_playing(track)) return false;
        PlayingFields fields(hook, g_now.paused, playback_get_position(), g_now.track.length);
        track->format_title(&fields, out, script, filter);
        return true;
    }
    float get_volume_step() override { return 1; }
    bool custom_volume_is_active() override { return false; }
    int custom_volume_get() override { return 0; }
    void custom_volume_set(int) override {}
    int custom_volume_min() override { return 0; }
    int custom_volume_max() override { return 0; }
    void restart() override {}
    service_ptr_t<volume_control> get_volume_interface() override { return nullptr; }
};

// Who wants to know what is played: what components registered, and their static ones once they listen
struct Listener { play_callback* callback; unsigned flags; };
std::vector<Listener> g_listeners;

template <class F> void tellEach(unsigned flag, F f) {
    const auto now = g_listeners; // they may come and go meanwhile
    for (auto& l : now) {
        const bool there = std::any_of(g_listeners.begin(), g_listeners.end(), [&](auto& other) { return other.callback == l.callback; });
        if (!there || !(l.flags & flag)) continue;
        try { f(*l.callback); } catch (std::exception const& e) { fprintf(stderr, "playback listener: %s\n", e.what()); }
    }
}

class PlaybackCallbacks : public play_callback_manager_v2 {
public:
    void set_callback_merit(play_callback*, fb2k::callback_merit_t) override {}
    void register_callback(play_callback* c, unsigned flags, bool now) override {
        unregister_callback(c);
        g_listeners.push_back({c, flags});
        metadb_handle_ptr track;
        if (!now || !playback_control::get()->get_now_playing(track)) return;
        if (flags & play_callback::flag_on_playback_new_track) c->on_playback_new_track(track);
        if ((flags & play_callback::flag_on_playback_pause) && g_now.paused) c->on_playback_pause(true);
    }
    void unregister_callback(play_callback* c) override {
        g_listeners.erase(std::remove_if(g_listeners.begin(), g_listeners.end(), [&](auto& l) { return l.callback == c; }), g_listeners.end());
    }
};

// What they were told last
struct {
    bool on = false, paused = false, reported = false;
    uint32_t started = 0;
    lv::bridge::Fields tags;
} g_told;

} // namespace
void tellPlayer(const PlayerCommand& c) { tell(c); }
void dropOnPlayer(metadb_handle_list_cref tracks) {
    PlayerCommand c;
    c.kind = PlayerCommand::Dropped;
    for (size_t i = 0; i < tracks.get_count(); ++i) c.tracks.push_back(asTold(tracks[i]));
    tell(c);
}
void fill(file_info& info, const TrackData& t) {
    info.set_length(t.length);
    for (auto& [name, value] : t.tech) info.info_set(name.c_str(), value.c_str());
    for (auto& [name, value] : t.tags) if (!info.info_set_replaygain(name.c_str(), value.c_str())) info.meta_add(name.c_str(), value.c_str());
}
namespace {

void tellTime() {
    if (!g_told.on || g_told.reported || !g_now.on || g_now.paused) return;
    const double at = playback_control::get()->playback_get_position();
    tellEach(play_callback::flag_on_playback_time, [&](play_callback& c) { c.on_playback_time(at); });
}

void stopped() {
    if (!std::exchange(g_told.on, false)) return;
    coverChanged();
    if (g_told.reported) return;
    tellEach(play_callback::flag_on_playback_stop, [](play_callback& c) { c.on_playback_stop(playback_control::stop_reason_user); });
}

// expected: where playback would be if nobody had moved it
void report(double expected) {
    using Callback = play_callback;
    if (!g_now.on) return stopped();
    const bool fresh = !g_told.on || g_told.started != g_now.started, first = !g_told.on;
    const metadb_handle_ptr track = g_nowTrack;
    const bool otherTags = g_told.tags != g_now.track.tags;
    file_info_impl info;
    if (g_now.track.known && (fresh || otherTags)) { fill(info, g_now.track); relearn({{track, info}}); }
    const bool wasPaused = g_told.paused;
    g_told = {true, g_now.paused, g_now.reported, g_now.started, g_now.track.tags};
    if (fresh) coverChanged();
    if (g_now.reported) return; // up to the next track
    if (fresh) {
        const bool paused = g_now.paused;
        if (first) tellEach(Callback::flag_on_playback_starting, [&](Callback& c) { c.on_playback_starting(playback_control::track_command_play, paused); });
        tellEach(Callback::flag_on_playback_new_track, [&](Callback& c) { c.on_playback_new_track(track); });
        if (paused) tellEach(Callback::flag_on_playback_pause, [](Callback& c) { c.on_playback_pause(true); });
        return;
    }
    if (g_told.paused != wasPaused) tellEach(Callback::flag_on_playback_pause, [on = g_told.paused](Callback& c) { c.on_playback_pause(on); });
    const double at = g_now.position;
    if (at - expected > 1.5 || expected - at > 1.5) tellEach(Callback::flag_on_playback_seek, [&](Callback& c) { c.on_playback_seek(at); });
    if (otherTags && g_now.track.known) tellEach(Callback::flag_on_playback_dynamic_info_track, [&](Callback& c) { c.on_playback_dynamic_info_track(info); });
}

// The same for panels that show whatever is selected. Without that it is the track that plays
class Selection : public ui_selection_manager_v3 {
    class Holder : public ui_selection_holder { // of a component that selects something itself, which the player does not take up
        void set_selection(metadb_handle_list_cref) override {}
        void set_playlist_selection_tracking() override {}
        void set_playlist_tracking() override {}
        void set_selection_ex(metadb_handle_list_cref, const GUID&) override {}
    };

public:
    void get_selection(metadb_handle_list_ref out) override { get_selection(out, 0); }
    void get_selection(metadb_handle_list_ref out, t_uint32 flags) override {
        wantSelection();
        out.remove_all();
        for (auto& c : g_chosen) out.add_item(c.track);
        metadb_handle_ptr track;
        if (g_chosen.empty() && !(flags & flag_no_now_playing) && playback_control::get()->get_now_playing(track)) out.add_item(track);
    }
    GUID get_selection_type() override { return get_selection_type(0); }
    GUID get_selection_type(t_uint32 flags) override {
        return !g_chosen.empty() ? contextmenu_item::caller_active_playlist_selection : g_now.on && !(flags & flag_no_now_playing) ? contextmenu_item::caller_now_playing : contextmenu_item::caller_undefined;
    }
    void register_callback(ui_selection_callback* c) override { register_callback(c, 0); }
    void register_callback(ui_selection_callback* c, t_uint32 flags) override { wantSelection(); g_ofSelection.add(c, flags & flag_no_now_playing ? 2 : 1); }
    void unregister_callback(ui_selection_callback* c) override { g_ofSelection.remove(c); }
    ui_selection_holder::ptr acquire() override { return fb2k::service_new<Holder>(); }
    void add_callback_scope(ui_selection_callback*, const GUID&) override {}
    bool is_scope_watched(const GUID&) override { return false; }
};
service_factory_single_t<Selection> g_selection;

void tellSelection(bool playedOnly) {
    for (const unsigned flags : {1u, 2u}) {
        if (playedOnly && flags == 2) continue;
        metadb_handle_list tracks;
        ui_selection_manager_v2::get()->get_selection(tracks, flags == 2 ? ui_selection_manager_v2::flag_no_now_playing : 0);
        g_ofSelection.tell(flags, [&](ui_selection_callback& c) { c.on_selection_changed(tracks); });
    }
}

// before: the playlist that was active. Returns whether it is anything new
bool choose(std::vector<std::pair<uint32_t, TrackData>> now, size_t before) {
    const bool switched = before != g_active;
    std::vector<Chosen> fresh;
    fresh.reserve(now.size());
    for (auto& [i, t] : now) {
        const metadb_handle_ptr track = trackAt(t.path.c_str(), t.subsong);
        fresh.push_back({i, std::move(t), track});
    }
    if (List* l = at(g_active)) for (auto& c : fresh) if (c.index < l->items.size()) l->items[c.index] = {UINT32_MAX, 0, 0, c.track};
    const auto same = [](auto& a, auto& b) { return a.index == b.index && a.track == b.track; };
    const bool stays = !switched && fresh.size() == g_chosen.size() && std::equal(fresh.begin(), fresh.end(), g_chosen.begin(), same);
    g_chosen = std::move(fresh);
    std::vector<std::pair<metadb_handle_ptr, file_info_impl>> known;
    for (auto& c : g_chosen) {
        if (!c.data.known) continue;
        known.emplace_back(c.track, file_info_impl());
        fill(known.back().second, c.data);
    }
    relearn(known, stays);
    if (stays) return false; // who types in a panel is not to lose it
    const size_t active = g_active;
    if (switched) {
        g_ofPlaylists.tell(playlist_callback::flag_on_playlist_activate, [&](playlist_callback& c) { c.on_playlist_activate(before, active); });
        g_ofActive.tell(playlist_callback_single::flag_on_playlist_switch, [](playlist_callback_single& c) { c.on_playlist_switch(); });
    }
    if (const List* l = at(active)) {
        pfc::bit_array_bittable state(l->items.size());
        for (auto& c : g_chosen) if (c.index < l->items.size()) state.set(c.index, true);
        const pfc::bit_array_true all;
        g_ofPlaylists.tell(playlist_callback::flag_on_items_selection_change, [&](playlist_callback& c) { c.on_items_selection_change(active, all, state); });
        g_ofActive.tell(playlist_callback_single::flag_on_items_selection_change, [&](playlist_callback_single& c) { c.on_items_selection_change(all, state); });
    }
    tellSelection(false);
    return true;
}

service_factory_single_t<PlaylistManager> g_playlistManager;
service_factory_single_t<Playback> g_playback;
service_factory_single_t<PlaybackCallbacks> g_playbackCallbacks;

} // namespace

void usePlayer(PlayerState state) {
    if (state.number && state.number < g_number) return; // it waited here while a newer one was used
    if (state.commands != g_sent && state.commands != lv::bridge::kEnd) return; // it does not know yet what was changed here, and will write again
    const double expected = playback_control::get()->playback_get_position();
    const uint32_t wasActive = at(g_active) ? at(g_active)->key : 0, wasStarted = g_now.on ? g_now.started : 0;
    size_t beforePool = 0, arrived = 0;
    for (const auto& l : g_lists) beforePool += l.pool.size();
    std::vector<List> fresh;
    for (auto& l : state.lists) {
        arrived += l.addresses.size();
        const size_t before = indexOf(l.key);
        List now;
        if (before != SIZE_MAX) now = std::move(g_lists[before]);
        now.key = l.key;
        now.name = l.name;
        if (l.changed) {
            now.pool.clear();
            now.pool.shrink_to_fit();
            now.items.assign(l.count, Slot{});
        }
        if (l.changed || before == SIZE_MAX) now.partial = l.changed ? l.more && !state.entries : l.count > 0;
        now.items.resize(l.count);
        fillItems(now, l);
        fresh.push_back(std::move(now));
    }
    g_lists = std::move(fresh);
    size_t afterPool = 0;
    for (const auto& l : g_lists) afterPool += l.pool.size();
    g_number = state.number;
    g_active = indexOf(state.active);
    g_start = SIZE_MAX;
    state.lists.clear();
    if (arrived > 1000 || beforePool > afterPool + (1u << 20)) tidyMemory();
    const bool chooses = std::exchange(state.chooses, false), switched = wasActive != state.active;
    auto chosen = std::exchange(state.chosen, {});
    g_now = std::move(state);
    g_nowTrack = g_now.on ? trackAt(g_now.track.path.c_str(), g_now.track.subsong) : metadb_handle_ptr();
    g_nowTime = ticks();
    static std::once_flag timer;
    std::call_once(timer, everySecond, tellTime);
    report(expected);
    const bool told = (chooses || switched) && choose(std::move(chosen), switched ? indexOf(wasActive) : g_active);
    if (!told && g_chosen.empty() && wasStarted != (g_now.on ? g_now.started : 0)) tellSelection(true);
}

const std::vector<std::string>& playersLibrary() { return g_now.library; }

bool takeEntries(lv::bridge::Bytes& state) {
    const EntriesLock lock(g_arrival);
    if (!g_waiting || state.size() < 4 || !lv::bridge::Reader(state).u32()) return false; // the first number in it: whether they are there
    g_arrived.push_back(std::move(state));
    g_arrival.wakeAll();
    return true;
}
void listenToPlayer(const std::vector<play_callback_static::ptr>& listeners) {
    for (auto& l : listeners) play_callback_manager::get()->register_callback(l.get_ptr(), l->get_flags(), false); // services stay
}
void playerGone() { stopped(); }
