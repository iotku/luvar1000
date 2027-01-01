// The player's library. Its folders are always known here. Its tracks can be many, and few components care, so the player sends
// them once one does, and from then on what changes. Main thread, except where it says so.
#include "host.h"

#include <SDK/initquit.h>
#include <SDK/library_callbacks.h>

#include <condition_variable>
#include <mutex>
#include <set>
#include <unordered_map>

using namespace lv::bridge;

namespace {

std::mutex g_mutex; // for these two
std::vector<Bytes> g_arrived;
std::condition_variable g_arrival;

bool g_asked = false, g_whole = false; // whole: all of it was here once
std::unordered_map<uint64_t, metadb_handle_ptr> g_tracks; // by trackKey()
std::vector<library_callback_dynamic*> g_callbacks;
std::vector<library_callback_v2_dynamic*> g_callbacks2;

using Sorted = std::set<metadb_handle_ptr>; // by address, as components expect it
metadb_handle_list listOf(const Sorted& tracks) {
    metadb_handle_list out;
    for (auto& t : tracks) out.add_item(t);
    return out;
}
template <class F> void guarded(F f) { try { f(); } catch (std::exception const& e) { fprintf(stderr, "listener for the library: %s\n", e.what()); } }
template <class T, class F> void each(const std::vector<T*>& list, F f) {
    const auto now = list; // they may come and go meanwhile
    for (auto* c : now) if (std::find(list.begin(), list.end(), c) != list.end()) guarded([&] { f(*c); });
}
template <class F> void tellEach(F f) { // of what all kinds have
    for (auto c : library_callback::enumerate()) guarded([&] { f(*c); });
    each(g_callbacks, f);
    each(g_callbacks2, f);
}
void tellModified(metadb_handle_list_cref tracks) {
    struct Records : metadb_io_callback_v2_data {
        metadb_handle_list_cref all;
        explicit Records(metadb_handle_list_cref a) : all(a) {}
        metadb_v2_rec_t get(size_t i) override { metadb_v2_rec_t r; r.info = all[i]->get_info_ref(); return r; }
    } records(tracks);
    for (auto c : library_callback::enumerate())
        guarded([&] { if (library_callback_v2::ptr v2; v2 &= c) v2->on_items_modified_v2(tracks, records); else c->on_items_modified(tracks); });
    each(g_callbacks, [&](auto& c) { c.on_items_modified(tracks); });
    each(g_callbacks2, [&](auto& c) { c.on_items_modified_v2(tracks, records); });
}

Sorted g_added, g_removed, g_modified; // until the last part of a change
std::vector<std::pair<metadb_handle_ptr, file_info_impl>> g_news; // for g_modified
void use(const Bytes& bytes) {
    LibraryPart part;
    Reader r(bytes);
    get(r, part);
    r.end();
    for (const uint64_t key : part.gone)
        if (const auto at = g_tracks.find(key); at != g_tracks.end()) { g_removed.insert(at->second); g_tracks.erase(at); }
    for (auto& t : part.tracks) {
        const auto track = trackAt(t.path.c_str(), t.subsong);
        file_info_impl info;
        fill(info, t);
        if (g_tracks.emplace(trackKey(t.path, t.subsong), track).second) { learn(track, info); g_added.insert(track); }
        else { g_modified.insert(track); g_news.emplace_back(track, std::move(info)); }
    }
    if (!part.last) return;
    const auto added = listOf(std::exchange(g_added, {})), removed = listOf(std::exchange(g_removed, {})), modified = listOf(std::exchange(g_modified, {}));
    relearn(std::exchange(g_news, {}));
    if (!std::exchange(g_whole, true)) { // later, as this may be in the middle of a question of the component
        fb2k::inMainThread([] {
            for (auto c : library_callback::enumerate()) if (library_callback_v2::ptr v2; v2 &= c) guarded([&] { v2->on_library_initialized(); });
            each(g_callbacks2, [](auto& c) { c.on_library_initialized(); });
        });
        return;
    }
    if (removed.get_count()) tellEach([&](auto& c) { c.on_items_removed(removed); });
    if (added.get_count()) tellEach([&](auto& c) { c.on_items_added(added); });
    if (modified.get_count()) tellModified(modified);
}
bool useNext() { // whether there was one
    Bytes next;
    {
        std::lock_guard lock(g_mutex);
        if (g_arrived.empty()) return false;
        next = std::move(g_arrived.front());
        g_arrived.erase(g_arrived.begin());
    }
    try { use(next); } catch (std::exception const& e) { fprintf(stderr, "library: %s\n", e.what()); }
    return true;
}
void ask() {
    if (std::exchange(g_asked, true)) return;
    PlayerCommand c;
    c.kind = PlayerCommand::Library;
    sendCommand(c); // which is not counted
}
void need() { // waits for all of it
    static bool given_up = false;
    if (g_whole || given_up || !core_api::is_main_thread()) return;
    ask();
    while (!g_whole) {
        if (useNext()) continue;
        std::unique_lock lock(g_mutex);
        if (g_arrival.wait_for(lock, std::chrono::seconds(10), [] { return !g_arrived.empty(); })) continue;
        fprintf(stderr, "the player did not say what is in its library\n");
        given_up = true; // it may do so later
        return;
    }
}

class Start : public init_stage_callback { // for those that are registered as a service, and never ask
    void on_init_stage(t_uint32 stage) override {
        if (stage == init_stages::after_library_init) for (auto c : library_callback::enumerate()) { (void)c; return ask(); }
    }
};
service_factory_single_t<Start> g_start;

class Library : public library_manager_v6 {
    using Tracks = const pfc::list_base_const_t<metadb_handle_ptr>&;

    // Where in the library: after the name of the folder. Null if it is in none
    static const char* within(const std::string& path) {
        for (auto& f : playersLibrary()) {
            if (f.empty() || path.compare(0, f.size(), f)) continue;
            const char* rest = path.c_str() + f.size();
            if (f.back() == '/' || *rest == '/' || !*rest) return *rest == '/' ? rest + 1 : rest;
        }
        return nullptr;
    }

public:
    // As long as its tracks are not here, this also says yes to a file there that the player leaves out of it
    bool is_item_in_library(const metadb_handle_ptr& t) override { return g_whole ? g_tracks.count(trackKey(playerPath(t->get_path()), t->get_subsong_index())) : within(playerPath(t->get_path())) != nullptr; }
    bool is_item_addable(const metadb_handle_ptr&) override { return false; }
    bool is_path_addable(const char*) override { return false; }
    bool get_relative_path(const metadb_handle_ptr& t, pfc::string_base& out) override {
        const std::string path = playerPath(t->get_path());
        const char* const rest = within(path);
        if (rest) out = rest;
        return rest;
    }
    void enum_items(enum_callback& to) override {
        metadb_handle_list all;
        get_all_items(all);
        for (size_t i = 0; i < all.get_count() && to.on_item(all[i]); ++i) {}
    }
    void add_items(Tracks) override {}
    void remove_items(Tracks) override {}
    void add_items_async(Tracks) override {}
    void on_files_deleted_sorted(const pfc::list_base_const_t<const char*>&) override {}
    void get_all_items(pfc::list_base_t<metadb_handle_ptr>& out) override {
        need();
        out.remove_all();
        if (!core_api::is_main_thread()) return; // nor does the original allow that
        for (auto& [key, track] : g_tracks) out.add_item(track);
    }
    bool is_library_enabled() override { return !playersLibrary().empty(); }
    void show_preferences() override { ui_control::get()->show_preferences(preferences_page::guid_media_library); }
    void rescan() override {}
    void check_dead_entries(const pfc::list_base_t<metadb_handle_ptr>&) override {}
    bool is_rescan_running() override { return false; }
    void rescan_async(fb2k::hwnd_t, completion_notify_ptr n) override { completion_notify::g_signal_completion_async(n, 0); }
    void check_dead_entries_async(Tracks, fb2k::hwnd_t, completion_notify_ptr n) override { completion_notify::g_signal_completion_async(n, 0); }
    bool get_new_file_pattern_tracks(pfc::string_base&, pfc::string_base&) override { return false; }
    bool get_new_file_pattern_images(pfc::string_base&, pfc::string_base&) override { return false; }
    void register_callback(library_callback_dynamic* c) override { add(g_callbacks, c); }
    void unregister_callback(library_callback_dynamic* c) override { std::erase(g_callbacks, c); }
    void register_callback_v2(library_callback_v2_dynamic* c) override { add(g_callbacks2, c); }
    void unregister_callback_v2(library_callback_v2_dynamic* c) override { std::erase(g_callbacks2, c); }
    template <class T> static void add(std::vector<T*>& to, T* c) { std::erase(to, c); to.push_back(c); ask(); }
    bool is_initialized() override { return true; } // whoever asks gets all of it
    size_t library_status(const GUID&, size_t, void*, size_t) override { return 0; }
    void set_callback_merit(library_callback_v2_dynamic*, fb2k::callback_merit_t) override {}
};
service_factory_single_t<Library> g_library;

} // namespace

void takeLibrary(Bytes part) {
    { std::lock_guard lock(g_mutex); g_arrived.push_back(std::move(part)); }
    g_arrival.notify_all();
    fb2k::inMainThread([] { useNext(); });
}
