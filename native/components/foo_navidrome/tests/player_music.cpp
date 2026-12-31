// The parts of the stand-in that have to do with tracks: handles, what plays, and settings of DSPs
#include "player.h"
#include <SDK/dsp_manager.h>
#include <SDK/metadb.h>
#include <SDK/play_callback.h>
#include <SDK/playback_control.h>
#include <SDK/playlist.h>
#include <algorithm>

namespace stand_in {
std::vector<std::string> hinted;
namespace {
class handle : public metadb_handle {
public:
    explicit handle(const playable_location& where) : where_(where) {}
    const playable_location& get_location() const override { return where_; }
    const playable_location_impl where_;

    // Not needed
    bool format_title(titleformat_hook *, pfc::string_base &, const service_ptr_t<titleformat_object> &, titleformat_text_filter *) override { return {}; }
    void metadb_lock() override {}
    void metadb_unlock() override {}
    t_filestats get_filestats() const override { return {}; }
    bool is_info_loaded() const override { return {}; }
    bool get_info(file_info &) const override { return {}; }
    bool get_info_locked(const file_info * &) const override { return {}; }
    bool is_info_loaded_async() const override { return {}; }
    bool get_info_async(file_info &) const override { return {}; }
    bool get_info_async_locked(const file_info * &) const override { return {}; }
    void format_title_from_external_info(const file_info &, titleformat_hook *, pfc::string_base &, const service_ptr_t<titleformat_object> &, titleformat_text_filter *) override {}
    bool format_title_nonlocking(titleformat_hook *, pfc::string_base &, const service_ptr_t<titleformat_object> &, titleformat_text_filter *) override { return {}; }
    void format_title_from_external_info_nonlocking(const file_info &, titleformat_hook *, pfc::string_base &, const service_ptr_t<titleformat_object> &, titleformat_text_filter *) override {}
    bool get_browse_info(file_info &, t_filetimestamp &) const override { return {}; }
    bool get_browse_info_locked(const file_info * &, t_filetimestamp &) const override { return {}; }
    bool get_info_ref(metadb_info_container::ptr &) const override { return {}; }
    bool get_async_info_ref(metadb_info_container::ptr &) const override { return {}; }
    void get_browse_info_ref(metadb_info_container::ptr &, metadb_info_container::ptr &) const override {}
    metadb_info_container::ptr get_info_ref() const override { return {}; }
    metadb_info_container::ptr get_async_info_ref() const override { return {}; }
};
class handles : public metadb {
    void database_lock() override {}
    void database_unlock() override {}
    void handle_create(metadb_handle_ptr& out, const playable_location& where) override { out = fb2k::service_new<handle>(where); }
};
class hints : public metadb_hint_list_v3 {
    void add_hint(metadb_handle_ptr const&, const file_info& info, const t_filestats&, bool) override {
        const char* title = info.meta_get("title", 0);
        list_.push_back(title ? title : "");
    }
    void add_hint_reader(const char*, service_ptr_t<input_info_reader> const&, abort_callback&) override {}
    void on_done() override {
        CHECK(core_api::is_main_thread());
        hinted = list_;
    }
    void add_hint_browse(metadb_handle_ptr const&, const file_info&, t_filetimestamp) override {}
    void add_hint_v3(metadb_handle_ptr const&, metadb_info_container::ptr, bool) override {}
    void add_hint_browse_v3(metadb_handle_ptr const&, metadb_info_container::ptr) override {}
    void add_hint_forced(metadb_handle_ptr const&, const file_info&, const t_filestats&, bool) override {}
    void add_hint_forced_v3(metadb_handle_ptr const&, metadb_info_container::ptr, bool) override {}
    void add_hint_forced_reader(const char*, service_ptr_t<input_info_reader> const&, abort_callback&) override {}
    std::vector<std::string> list_;
};
class infos : public metadb_io_v2 {
public:
    service_ptr_t<metadb_hint_list> create_hint_list() override { return fb2k::service_new<hints>(); }

    // Not needed
    bool is_busy() override { return {}; }
    bool is_updating_disabled() override { return {}; }
    bool is_file_updating_blocked() override { return {}; }
    void highlight_running_process() override {}
    t_load_info_state load_info_multi(metadb_handle_list_cref, t_load_info_type, fb2k::hwnd_t, bool) override { return {}; }
    t_update_info_state update_info_multi(metadb_handle_list_cref, const pfc::list_base_const_t<file_info*> &, fb2k::hwnd_t, bool) override { return {}; }
    t_update_info_state rewrite_info_multi(metadb_handle_list_cref, fb2k::hwnd_t, bool) override { return {}; }
    t_update_info_state remove_info_multi(metadb_handle_list_cref, fb2k::hwnd_t, bool) override { return {}; }
    void hint_multi(metadb_handle_list_cref, const pfc::list_base_const_t<const file_info*> &, const pfc::list_base_const_t<t_filestats> &, const bit_array &) override {}
    void hint_multi_async(metadb_handle_list_cref, const pfc::list_base_const_t<const file_info*> &, const pfc::list_base_const_t<t_filestats> &, const bit_array &) override {}
    void hint_reader(service_ptr_t<class input_info_reader>, const char *, abort_callback &) override {}
    void path_to_handles_simple(const char *, metadb_handle_list_ref) override {}
    void dispatch_refresh(metadb_handle_list_cref) override {}
    void load_info_async(metadb_handle_list_cref, t_load_info_type, fb2k::hwnd_t, t_uint32, completion_notify_ptr) override {}
    void update_info_async(metadb_handle_list_cref, service_ptr_t<file_info_filter>, fb2k::hwnd_t, t_uint32, completion_notify_ptr) override {}
    void rewrite_info_async(metadb_handle_list_cref, fb2k::hwnd_t, t_uint32, completion_notify_ptr) override {}
    void remove_info_async(metadb_handle_list_cref, fb2k::hwnd_t, t_uint32, completion_notify_ptr) override {}
};
std::vector<play_callback*> g_callbacks;
metadb_handle_ptr g_playing;
class callbacks : public play_callback_manager {
    void register_callback(play_callback* what, unsigned, bool) override { g_callbacks.push_back(what); }
    void unregister_callback(play_callback* what) override {
        CHECK(core_api::is_main_thread());
        std::erase(g_callbacks, what);
    }
};
class control : public playback_control {
public:
    bool get_now_playing(metadb_handle_ptr& out) override {
        out = g_playing;
        return out.is_valid();
    }

    // Not needed
    void start(t_track_command, bool) override {}
    void stop() override {}
    bool is_playing() override { return {}; }
    bool is_paused() override { return {}; }
    void pause(bool) override {}
    bool get_stop_after_current() override { return {}; }
    void set_stop_after_current(bool) override {}
    void set_volume(float) override {}
    float get_volume() override { return {}; }
    void volume_up() override {}
    void volume_down() override {}
    void volume_mute_toggle() override {}
    void playback_seek(double) override {}
    void playback_seek_delta(double) override {}
    bool playback_can_seek() override { return {}; }
    double playback_get_position() override { return {}; }
    bool playback_format_title(titleformat_hook *, pfc::string_base &, const service_ptr_t<class titleformat_object> &, titleformat_text_filter *, t_display_level) override { return {}; }
};
class dsps : public dsp_config_manager {
public:
    void get_core_settings(dsp_chain_config& out) override { out.remove_all(); }

    // Not needed
    void set_core_settings(const dsp_chain_config &) override {}
};
class playlists : public playlist_manager { // there are none
    t_size get_playlist_count() override { return {}; }
    t_size get_active_playlist() override { return ~size_t(0); }
    void set_active_playlist(t_size) override {}
    t_size get_playing_playlist() override { return ~size_t(0); }
    void set_playing_playlist(t_size) override {}
    bool remove_playlists(const bit_array &) override { return {}; }
    t_size create_playlist(const char *, t_size, t_size) override { return {}; }
    bool reorder(const t_size *, t_size) override { return {}; }
    t_size playlist_get_item_count(t_size) override { return {}; }
    void playlist_enum_items(t_size, enum_items_callback &, const bit_array &) override {}
    t_size playlist_get_focus_item(t_size) override { return {}; }
    bool playlist_get_name(t_size, pfc::string_base &) override { return {}; }
    bool playlist_reorder_items(t_size, const t_size *, t_size) override { return {}; }
    void playlist_set_selection(t_size, const bit_array &, const bit_array &) override {}
    bool playlist_remove_items(t_size, const bit_array &) override { return {}; }
    bool playlist_replace_item(t_size, t_size, const metadb_handle_ptr &) override { return {}; }
    void playlist_set_focus_item(t_size, t_size) override {}
    t_size playlist_insert_items(t_size, t_size, const pfc::list_base_const_t<metadb_handle_ptr> &, const bit_array &) override { return {}; }
    void playlist_ensure_visible(t_size, t_size) override {}
    bool playlist_rename(t_size, const char *, t_size) override { return {}; }
    void playlist_undo_backup(t_size) override {}
    bool playlist_undo_restore(t_size) override { return {}; }
    bool playlist_redo_restore(t_size) override { return {}; }
    bool playlist_is_undo_available(t_size) override { return {}; }
    bool playlist_is_redo_available(t_size) override { return {}; }
    void playlist_item_format_title(t_size, t_size, titleformat_hook *, pfc::string_base &, const service_ptr_t<titleformat_object> &, titleformat_text_filter *, playback_control::t_display_level) override {}
    bool get_playing_item_location(t_size *, t_size *) override { return {}; }
    bool playlist_sort_by_format(t_size, const char *, bool) override { return {}; }
    void on_files_deleted_sorted(const pfc::list_base_const_t<const char *> &) override {}
    void on_files_moved_sorted(const pfc::list_base_const_t<const char *> &, const pfc::list_base_const_t<const char *> &) override {}
    bool playlist_lock_install(t_size, const service_ptr_t<playlist_lock> &) override { return {}; }
    bool playlist_lock_uninstall(t_size, const service_ptr_t<playlist_lock> &) override { return {}; }
    bool playlist_lock_is_present(t_size) override { return {}; }
    bool playlist_lock_query_name(t_size, pfc::string_base &) override { return {}; }
    bool playlist_lock_show_ui(t_size) override { return {}; }
    t_uint32 playlist_lock_get_filter_mask(t_size) override { return {}; }
    t_size playback_order_get_count() override { return {}; }
    const char * playback_order_get_name(t_size) override { return {}; }
    GUID playback_order_get_guid(t_size) override { return {}; }
    t_size playback_order_get_active() override { return {}; }
    void playback_order_set_active(t_size) override {}
    void queue_remove_mask(bit_array const &) override {}
    void queue_add_item_playlist(t_size, t_size) override {}
    void queue_add_item(metadb_handle_ptr) override {}
    t_size queue_get_count() override { return {}; }
    void queue_get_contents(pfc::list_base_t<t_playback_queue_item> &) override {}
    t_size queue_find_index(t_playback_queue_item const &) override { return {}; }
    void register_callback(class playlist_callback *, unsigned) override {}
    void register_callback(class playlist_callback_single *, unsigned) override {}
    void unregister_callback(class playlist_callback *) override {}
    void unregister_callback(class playlist_callback_single *) override {}
    void modify_callback(class playlist_callback *, unsigned) override {}
    void modify_callback(class playlist_callback_single *, unsigned) override {}
    bool playlist_execute_default_action(t_size, t_size) override { return {}; }
};
service_factory_single_t<playlists> g_playlists;
service_factory_single_t<handles> g_handles;
service_factory_single_t<infos> g_infos;
service_factory_single_t<callbacks> g_callbacks_service;
service_factory_single_t<control> g_control;
service_factory_single_t<dsps> g_dsps;
} // namespace

void play(const std::string& path) {
    g_playing.release();
    if (!path.empty()) metadb::get()->handle_create(g_playing, make_playable_location(path.c_str(), 0));
    for (auto* c : std::vector<play_callback*>(g_callbacks)) {
        if (g_playing.is_valid()) c->on_playback_new_track(g_playing);
        else c->on_playback_stop(play_control::stop_reason_user);
    }
}
} // namespace stand_in
