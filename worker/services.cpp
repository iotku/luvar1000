// Small services of the player that components take for granted: without them they end the process.
#include "host.h"

#include <SDK/album_art.h>
#include <SDK/album_art_helpers.h>
#include <SDK/app_close_blocker.h>
#include <SDK/config_object.h>
#include <SDK/genrand.h>
#include <SDK/library_manager.h>
#include <SDK/playback_control.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <utility>

using lv::bridge::SourceQuestion;

namespace {

// Settings of the player that components can ask for. They have the player's defaults. What a component sets lasts as long as the process.
class Option : public config_object {
    const GUID id_;
    std::vector<uint8_t> value_;

public:
    Option(const GUID& id, std::vector<uint8_t> value) : id_(id), value_(std::move(value)) {}
    GUID get_guid() const override { return id_; }
    void get_data(stream_writer* to, abort_callback& a) const override { to->write_object(value_.data(), value_.size(), a); }
    void set_data(stream_reader* from, abort_callback& a, bool) override {
        std::vector<uint8_t> now;
        uint8_t some[256];
        while (const t_size n = from->read(some, sizeof some, a)) now.insert(now.end(), some, some + n);
        value_ = std::move(now);
    }
};
using Options = standard_config_objects;
service_factory_single_t<Option> g_options[] = {
    {Options::bool_remember_window_positions, std::vector<uint8_t>{1}},
    {Options::bool_ui_always_on_top, std::vector<uint8_t>{0}},
    {Options::bool_playlist_stop_after_current, std::vector<uint8_t>{0}},
    {Options::bool_playback_follows_cursor, std::vector<uint8_t>{0}},
    {Options::bool_cursor_follows_playback, std::vector<uint8_t>{0}},
    {Options::bool_show_keyboard_shortcuts_in_menus, std::vector<uint8_t>{1}},
    {Options::string_gui_last_directory_media, std::vector<uint8_t>{}},
    {Options::string_gui_last_directory_playlists, std::vector<uint8_t>{}},
    {Options::int32_dynamic_bitrate_display_rate, std::vector<uint8_t>{1, 0, 0, 0}},
};

// Covers are the player's. It is asked in the background, so that nothing stands still while a server is slow
album_art_data::ptr picture(const std::vector<uint8_t>& bytes) { return bytes.empty() ? album_art_data::ptr() : album_art_data_impl::g_create(bytes.data(), bytes.size()); }

std::vector<now_playing_album_art_notify*> g_coverListeners;
album_art_data::ptr g_cover;
bool g_coverWanted = false; // by anybody so far
std::shared_ptr<abort_callback_impl> g_coverSearch;
void findCover() {
    if (!g_coverWanted) return;
    metadb_handle_ptr track;
    if (!playback_control::get()->get_now_playing(track)) return;
    const auto search = g_coverSearch = std::make_shared<abort_callback_impl>();
    std::thread([track, search] {
        album_art_data::ptr found;
        try { found = picture(playersCover(track, SourceQuestion::Front, *search)); }
        catch (std::exception const&) { return; } // another track plays by now, or it cannot be read
        if (found.is_valid()) fb2k::inMainThread([found, search] {
            if (search->is_aborting()) return;
            g_cover = found;
            for (auto* l : std::vector(g_coverListeners)) // one may remove itself, or others
                if (std::find(g_coverListeners.begin(), g_coverListeners.end(), l) != g_coverListeners.end()) l->on_album_art(found);
        });
    }).detach();
}
class PlayingCover : public now_playing_album_art_notify_manager_v2 {
    static void want() { if (!std::exchange(g_coverWanted, true)) findCover(); }

public:
    void add(now_playing_album_art_notify* l) override { g_coverListeners.push_back(l); want(); }
    void remove(now_playing_album_art_notify* l) override { g_coverListeners.erase(std::remove(g_coverListeners.begin(), g_coverListeners.end(), l), g_coverListeners.end()); }
    album_art_data::ptr current() override { want(); return g_cover; }
    info_t current_v2() override { info_t i; i.data = current(); return i; }
};
class NoCovers : public album_art_extractor_instance_v2 {
public:
    album_art_data::ptr query(const GUID&, abort_callback&) override { throw exception_album_art_not_found(); }
    album_art_path_list::ptr query_paths(const GUID&, abort_callback&) override { throw exception_album_art_not_found(); }
};
class TrackCovers : public album_art_extractor_instance_v2 {
    const metadb_handle_list tracks_;
    std::mutex mutex_;
    std::map<uint32_t, album_art_data::ptr> found_;

public:
    explicit TrackCovers(metadb_handle_list_cref tracks) : tracks_(tracks) {}
    album_art_data::ptr query(const GUID& what, abort_callback& abort) override {
        uint32_t which = 0;
        for (auto& id : {album_art_ids::cover_front, album_art_ids::cover_back, album_art_ids::disc, album_art_ids::artist}) { if (id == what) break; ++which; }
        if (which > SourceQuestion::Artist) throw exception_album_art_not_found();
        std::lock_guard<std::mutex> lock(mutex_);
        auto at = found_.find(which);
        if (at == found_.end()) {
            album_art_data::ptr found;
            for (t_size i = 0; i < tracks_.get_count() && i < 10 && found.is_empty(); ++i) found = picture(playersCover(tracks_[i], which, abort)); // of the first that has one
            at = found_.emplace(which, found).first;
        }
        if (at->second.is_empty()) throw exception_album_art_not_found();
        return at->second;
    }
    album_art_path_list::ptr query_paths(const GUID&, abort_callback&) override { throw exception_album_art_not_found(); }
};
class Covers : public album_art_manager_v3 {
    using Kinds = pfc::list_base_const_t<GUID>;

public:
    album_art_extractor_instance_v2::ptr open(metadb_handle_list_cref t, Kinds const&, abort_callback&) override { return new service_impl_t<TrackCovers>(t); }
    album_art_extractor_instance_v2::ptr open_v3(metadb_handle_list_cref t, Kinds const&, album_art_manager_config::ptr, abort_callback&) override { return new service_impl_t<TrackCovers>(t); }
    album_art_extractor_instance_v2::ptr open_stub(abort_callback&) override { return new service_impl_t<NoCovers>(); }
};

// Work in the background that should not be cut off when the program ends
class Tasks : public async_task_manager {
    struct Task : service_base {
        Tasks& all;
        explicit Task(Tasks& t) : all(t) { ++all.count_; }
        ~Task() { --all.count_; }
    };
    static abort_callback_impl& ending() { static abort_callback_impl e; return e; } // it asks for a service, which there is none yet when this object is made
    std::atomic<int> count_{0};

public:
    abort_callback& get_aborter() override { return ending(); }
    service_ptr acquire() override { return fb2k::service_new<Task>(*this); }
    void end() {
        ending().abort();
        for (const uint64_t until = ticks() + 1000; count_ && ticks() < until;) std::this_thread::sleep_for(std::chrono::milliseconds(5)); // the reader thread does not wait much longer
    }
};
service_factory_single_t<Tasks> g_tasks;

class Random : public genrand_service {
    std::mt19937 engine_{std::random_device{}()};

public:
    void seed(unsigned value) override { engine_.seed(value ? value : std::random_device{}()); }
    unsigned genrand(unsigned range) override { return range ? std::uniform_int_distribution<unsigned>(0, range - 1)(engine_) : 0; }
};
service_factory_t<Random> g_random; // everyone has one of their own

service_factory_single_t<PlayingCover> g_playingCover;
service_factory_single_t<Covers> g_covers;

} // namespace

void endTasks() { g_tasks.get_static_instance().end(); }

void coverChanged() {
    if (g_coverSearch) g_coverSearch->abort();
    g_cover.release();
    findCover();
}
