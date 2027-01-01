// Lyrics of the track that plays
#include "page.h"
#include "system.h"
#include "LyricsPanel.h"
#include "NavidromeBrowserModel.h"
#include "NavidromeGuids.h"
#include "NavidromeLibraryPlatform.h"
#include <SDK/playback_control.h>
#include <SDK/play_callback.h>

namespace core = navidrome;

namespace lv::navidrome {
namespace {
using core::LyricsPanelStatus;

class lyrics : public luvar::text_instance, private play_callback_impl_base {
public:
    explicit lyrics(luvar::window_host::ptr host) : play_callback_impl_base(flag_on_playback_new_track | flag_on_playback_stop), host_(std::move(host)) {}
    void opened() {
        metadb_handle_ptr track;
        if (playback_control::get()->get_now_playing(track)) on_playback_new_track(track);
    }
    void describe(luvar::text_sink& to) override {
        to.title(core::lyricsPanelMessage(status_));
        if (status_ != LyricsPanelStatus::Showing) return;
        for (size_t i = 0; i < lyrics_.lines.size(); ++i) {
            const auto& from = lyrics_.lines[i];
            luvar::text_line line;
            line.text = from.text.c_str();
            if (lyrics_.synced && from.startMs >= 0) line.from = double(from.startMs) / 1000;
            if (lyrics_.synced) {
                for (const auto& t : lyrics_.translation) if (t.startMs == from.startMs) line.below = t.text.c_str();
            } else if (lyrics_.translation.size() == lyrics_.lines.size()) line.below = lyrics_.translation[i].text.c_str();
            to.add(line);
        }
    }
    void get_menu(luvar::menu_sink& to) override { to.add("refresh", tr("Refresh"), uri_.empty() ? uint32_t(luvar::menu_off) : 0u); } // the player adds what copies
    void menu_command(const char* command) override {
        if (std::strcmp(command, "refresh")) return;
        core::lyricsCache().clear(); // or it would be the same again
        load();
    }

private:
    void on_playback_new_track(metadb_handle_ptr track) override {
        const std::string uri = track->get_path();
        if (uri == uri_) return;
        uri_ = uri;
        load();
    }
    void load() {
        show(core::lyricsPanelStatusForTrack(uri_, core::libraryCore().isConfigured()));
        if (status_ != LyricsPanelStatus::Loading) return;
        struct result { core::Lyrics lyrics; std::string error; };
        in_background(ref(), "lyrics", [uri = uri_] {
            result r;
            core::dbg::runGuarded("Lyrics", "panel fetch", [&] {
                r.error = "failed"; // unless it comes back
                std::string error;
                r.lyrics = core::lyricsForTrackURI(core::libraryClient(), uri, error);
                r.error = error;
            });
            if (!r.error.empty()) NAVIDROME_WARN("Lyrics", "panel fetch failed: " + r.error);
            return r;
        }, [this, uri = uri_](result r) {
            if (uri != uri_) return; // another one plays by now
            lyrics_ = std::move(r.lyrics);
            show(core::lyricsPanelStatusForResult(lyrics_, r.error));
        });
    }
    void on_playback_stop(play_control::t_stop_reason reason) override {
        if (reason == play_control::stop_reason_starting_another) return;
        uri_.clear();
        show(LyricsPanelStatus::NothingPlaying);
    }
    service_ptr_t<service_base> ref() { return static_cast<luvar::text_instance*>(this); }
    void show(LyricsPanelStatus status) {
        status_ = status;
        host_->refresh();
    }

    const luvar::window_host::ptr host_;
    std::string uri_;
    core::Lyrics lyrics_;
    LyricsPanelStatus status_ = LyricsPanelStatus::NothingPlaying;
};

class lyrics_panel : public luvar::text_panel {
public:
    const char* get_name() override { return tr("Navidrome Lyrics"); }
    GUID get_guid() override { return core::guids::winUiElementLyrics; }
    luvar::text_instance::ptr open(luvar::window_host::ptr host) override {
        auto panel = fb2k::service_new<lyrics>(std::move(host));
        panel->opened();
        return panel;
    }
};
service_factory_single_t<lyrics_panel> g_lyrics;
} // namespace
} // namespace lv::navidrome
