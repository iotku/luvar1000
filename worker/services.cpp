// Small services of the player that components take for granted: without them they end the process.
#include "host.h"

#include <SDK/album_art.h>
#include <SDK/config_object.h>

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

// Covers are not passed on, so there never is one
class PlayingCover : public now_playing_album_art_notify_manager_v2 {
public:
    void add(now_playing_album_art_notify*) override {}
    void remove(now_playing_album_art_notify*) override {}
    album_art_data::ptr current() override { return nullptr; }
    info_t current_v2() override { return {}; }
};
class NoCovers : public album_art_extractor_instance_v2 {
public:
    album_art_data::ptr query(const GUID&, abort_callback&) override { throw exception_album_art_not_found(); }
    album_art_path_list::ptr query_paths(const GUID&, abort_callback&) override { throw exception_album_art_not_found(); }
};
class Covers : public album_art_manager_v3 {
public:
    album_art_extractor_instance_v2::ptr open(metadb_handle_list_cref, pfc::list_base_const_t<GUID> const&, abort_callback&) override { return new service_impl_t<NoCovers>(); }
    album_art_extractor_instance_v2::ptr open_v3(metadb_handle_list_cref, pfc::list_base_const_t<GUID> const&, album_art_manager_config::ptr, abort_callback&) override { return new service_impl_t<NoCovers>(); }
    album_art_extractor_instance_v2::ptr open_stub(abort_callback&) override { return new service_impl_t<NoCovers>(); }
};
service_factory_single_t<PlayingCover> g_playingCover;
service_factory_single_t<Covers> g_covers;

} // namespace
