// The pages in the preferences: the same settings, names, order and defaults as upstream's pages for Windows
#include "page.h"
#include "system.h"
#include "LastFm.h"
#include "LibraryFilter.h"
#include "LibraryIndex.h"
#include "LocalPaths.h"
#include "MediaEnrichmentLogic.h"
#include "NavidromeAudioMuse.h"
#include "NavidromeDiagnostics.h"
#include "NavidromeGuids.h"
#include "NavidromeLibraryPlatform.h"
#include "NavidromeSettings.h"

namespace core = navidrome;
using luvar::control_kind;

namespace lv::navidrome {
namespace {

std::string text_of(cfg_var_modern::cfg_string& setting) { return setting.get().c_str(); }

template <class Options, class Is> std::string index_of(const Options& options, Is is) {
    for (size_t i = 0; i < options.size(); ++i)
        if (is(options[i])) return std::to_string(i);
    return "0";
}
template <class Options> std::vector<std::string> labels(const Options& options) {
    std::vector<std::string> out;
    for (const auto& o : options) out.push_back(tr(o.label));
    return out;
}
template <class Options> auto& chosen(const Options& options, int index) { return options[index < 0 || size_t(index) >= options.size() ? 0 : size_t(index)]; }

std::string folder_link(const std::string& file) {
    std::string out = "file://";
    for (size_t at = 0; at < file.rfind('/');) {
        const size_t end = file.find('/', at + 1);
        out += "/" + core::percentEncode(file.substr(at + 1, end - at - 1));
        at = end;
    }
    return out;
}

void new_connection() { // other settings for the same server
    core::CoverCache::instance().clear();
    core::libraryCore().refreshMusicFolders();
}

// ---- Headers that every request gets ----

class headers_dialog : public form {
public:
    explicit headers_dialog(luvar::window_host::ptr host) : form(std::move(host)) { load({{"headers", text_of(core::cfg_custom_headers)}}); }
    void draw() override {
        field(control_kind::lines, "headers", tr("One header per line, as  Name: Value  (e.g. for a Cloudflare Zero Trust tunnel)."));
        button("cloudflare", tr("Cloudflare headers"));
    }
    void pressed(const char*) override {
        std::string& text = values_["headers"];
        for (const char* name : {"CF-Access-Client-Id", "CF-Access-Client-Secret"}) {
            if (strcasestr(text.c_str(), name)) continue;
            if (!text.empty() && text.back() != '\n') text += '\n';
            text += std::string(name) + ": \n";
        }
        host_->refresh();
    }
    void apply() override {
        core::cfg_custom_headers.set(value("headers").c_str());
        saved();
        new_connection();
    }
};

// ---- Navidrome ----

class main_page : public form {
public:
    explicit main_page(luvar::window_host::ptr host) : form(std::move(host)) { reload(); }

    void draw() override {
        const bool key = has_key();
        heading(tr("Navidrome Server Connection"));
        const auto servers = core::currentServerProfiles();
        std::vector<std::string> names;
        for (const auto& s : servers.profiles) names.push_back(s.name);
        choice("server", tr("Server:"), names, index_of(servers.profiles, [&](auto& s) { return s.name == servers.active; }));
        button("server_add", tr("Add…"), luvar::control_same_row);
        button("server_remove", tr("Remove"), luvar::control_same_row | off(names.size() < 2));
        field(control_kind::text, "url", tr("Server URL:"));
        field(control_kind::text, "user", tr("Username:"), off(key));
        field(control_kind::password, "password", tr("Password:"), off(key));
        field(control_kind::password, "key", tr("API key:"));
        note(tr("Optional. A revocable key from Navidrome 0.65+ (your account › Players), used instead of the user name and password."));
        button("test", tr("Test Connection"));
        status("test_status", test_status_, luvar::control_same_row | (test_failed_ ? uint32_t(luvar::control_warning) : 0));
        button("headers", tr("Custom Headers…"));
        field(control_kind::toggle, "scrobble", tr("Report plays to Navidrome (scrobbling)"));
        field(control_kind::toggle, "lyrics", tr("Add Navidrome lyrics to the track's metadata"));
        note(tr("Lyrics panels and scripts that read %syncedlyrics% or %lyrics% can show them. Nothing is written to the audio file."));
        choice("translations", tr("Translations:"), labels(core::lyricsTranslationLayoutOptions()));
        choice("format", tr("Stream as:"), labels(core::streamFormatOptions()));
        std::vector<std::string> rates;
        for (const int rate : core::maxBitrateOptions()) rates.push_back(rate ? std::to_string(rate) + " kbps" : tr("Unlimited"));
        choice("bitrate", tr("Max bitrate:"), rates);
        choice("language", tr("Language:"), labels(core::i18n::languageOptions()));
        { // upstream's text, with the name of this player
            std::string text = tr("Restart foobar2000 to apply.");
            if (const size_t at = text.find("foobar2000"); at != text.npos) text.replace(at, 10, APP_NAME);
            note(text);
        }
        field(control_kind::password, "lastfm", tr("Last.fm API key:"));
        note(tr("Optional. Fills in artist biographies the server has none for."));
        choice("paths", tr("Library paths:"), labels(core::libraryPathStyleOptions()));
        note(tr("File names in the navidrome:// Media Library folder. Applies at its next rescan."));

        heading(tr("Rescan Navidrome Library"));
        button("rescan", tr("Rescan"), off(scanning_));
        status("scan_status", scan_status_, luvar::control_same_row);

        heading(tr("Logs and Troubleshooting"));
        field(control_kind::toggle, "verbose", tr("Verbose logging (for bug reports)"));
        button("diagnostics", tr("Copy Diagnostics"), off(collecting_));
        status("diagnostics_status", collecting_ ? tr("Collecting…") : copied_ ? tr("Copied to the clipboard") : "", luvar::control_same_row);
        const std::string log = core::componentLogPath();
        if (log.empty()) note(tr("No log file yet"));
        else add(control_kind::note, "log", tr("Open Log Folder"), luvar::control_link, folder_link(log));

        note(std::string(tr(core::kPrefsAuthorLine)) + "\n" + core::prefsVersionLine(core::componentVersion()));
        add(control_kind::note, "source", core::kSourceCodeUrl, luvar::control_link, core::kSourceCodeUrl);
    }

    void changed(const char* id, const char* value) override {
        const std::string name = id;
        if (name == "server") {
            const auto servers = core::currentServerProfiles();
            const auto index = size_t(std::max(0, std::atoi(value)));
            if (index >= servers.profiles.size()) return;
            commit();
            if (core::selectServerProfile(servers.profiles[index].name)) other_server();
            host_->refresh();
            return;
        }
        const bool key = has_key();
        form::changed(id, value);
        if (has_key() != key) host_->refresh(); // name and password turn grey, or not
    }

    void pressed(const char* id) override {
        const std::string name = id;
        if (name == "server_add") {
            ask_text(tr("Add Server"), tr("Name of the new server:"), "", [self = self(), this](const std::string& name) {
                if (name.empty()) return;
                commit();
                core::addNewServerProfile(name);
                other_server();
                host_->refresh();
            });
        } else if (name == "server_remove") {
            const auto servers = core::currentServerProfiles();
            if (servers.profiles.size() < 2) return;
            ask_yes(tr("Remove server"), trf("Remove the server \"{0}\" and its saved login?", {servers.active}), [self = self(), this, was = servers.active] {
                if (core::currentServerProfiles().active != was) return; // another one was chosen meanwhile
                commit();
                if (core::removeCurrentServerProfile()) other_server();
                host_->refresh();
            });
        } else if (name == "test") {
            apply();
            test_status_ = tr("Testing…");
            test_failed_ = false;
            in_background(self(), "connection test", [] {
                std::string error;
                if (core::libraryCore().ping(error)) return std::string();
                return error.empty() ? std::string(tr("Failed")) : error;
            }, [this, test = ++test_](const std::string& error) {
                if (test != test_) return; // of the server before
                test_failed_ = !error.empty();
                test_status_ = test_failed_ ? error : tr("Connected!");
                host_->refresh();
            });
            host_->refresh();
        } else if (name == "headers") {
            luvar::player_windows::ptr windows;
            if (luvar::player_windows::tryGet(windows))
                windows->show_dialog(tr("Navidrome — Custom HTTP Headers"), [](luvar::window_host::ptr host) -> luvar::page_instance::ptr {
                    return fb2k::service_new<headers_dialog>(std::move(host));
                });
        } else if (name == "rescan") {
            rescan();
        } else if (name == "diagnostics") {
            collecting_ = true;
            copied_ = false;
            in_background(self(), "copy diagnostics", [] { return core::collectDiagnostics(); }, [this](const std::string& text) {
                collecting_ = false;
                copied_ = uSetClipboardString(text.c_str());
                if (!copied_) show_text(tr("Copy Diagnostics"), "", text); // to be copied from there
                host_->refresh();
            });
            host_->refresh();
        }
    }

    void apply() override {
        core::cfg_server_url.set(value("url").c_str());
        core::cfg_username.set(value("user").c_str());
        core::cfg_password.set(value("password").c_str());
        values_["key"] = core::lastfm::trimSpaces(value("key"));
        core::cfg_api_key.set(value("key").c_str());
        core::cfg_scrobble.set(on("scrobble"));
        core::cfg_lyrics_metadata.set(on("lyrics"));
        core::cfg_lyrics_translation_layout.set(int(chosen(core::lyricsTranslationLayoutOptions(), number("translations")).value));
        core::cfg_library_path_style.set(int(chosen(core::libraryPathStyleOptions(), number("paths")).value));
        core::setVerboseLogging(on("verbose"));
        values_["lastfm"] = core::lastfm::trimSpaces(value("lastfm"));
        core::cfg_lastfm_api_key.set(value("lastfm").c_str());
        core::cfg_stream_format.set(chosen(core::streamFormatOptions(), number("format")).value);
        core::cfg_max_bitrate.set(chosen(core::maxBitrateOptions(), number("bitrate")));
        const char* language = chosen(core::i18n::languageOptions(), number("language")).value;
        if (text_of(core::cfg_ui_language) != language)
            NAVIDROME_NOTE("Env", std::string("UI language set to \"") + language + "\" (applies after restart)");
        core::cfg_ui_language.set(language);
        saved();
        new_connection();
    }

private:
    service_ptr_t<service_base> self() { return this; }
    bool has_key() const { return !core::lastfm::trimSpaces(value("key")).empty(); }
    void commit() { if (has_changes()) apply(); } // what was typed belongs to the server that was chosen until now

    values defaults() override {
        return {{"url", core::kDefaultServerUrl}, {"user", ""}, {"password", ""}, {"key", ""}, {"scrobble", "1"}, {"lyrics", "0"},
            {"translations", "0"}, {"paths", "0"}, {"verbose", "0"}, {"format", "0"}, {"bitrate", "0"}, {"language", "0"}, {"lastfm", ""}};
    }
    void reload() {
        const std::string format = text_of(core::cfg_stream_format);
        const auto rate = core::cfg_max_bitrate.get();
        load({{"url", text_of(core::cfg_server_url)}, {"user", text_of(core::cfg_username)}, {"password", text_of(core::cfg_password)},
            {"key", text_of(core::cfg_api_key)}, {"scrobble", flag(core::cfg_scrobble.get())}, {"lyrics", flag(core::cfg_lyrics_metadata.get())},
            {"translations", std::to_string(int(core::lyricsTranslationLayoutFromInt(core::cfg_lyrics_translation_layout.get())))},
            {"paths", std::to_string(int(core::libraryPathStyleFromInt(core::cfg_library_path_style.get())))},
            {"verbose", flag(core::verboseLoggingEnabled())},
            {"format", index_of(core::streamFormatOptions(), [&](auto& o) { return format == o.value; })},
            {"bitrate", index_of(core::maxBitrateOptions(), [&](int o) { return o == rate; })},
            {"language", std::to_string(core::i18n::languageOptionIndex(text_of(core::cfg_ui_language)))},
            {"lastfm", text_of(core::cfg_lastfm_api_key)}});
    }
    void other_server() {
        reload();
        test_status_.clear();
        test_failed_ = false;
        ++test_;
    }
    void rescan() {
        scanning_ = true;
        scan_status_ = tr("Starting scan…");
        struct result { long long count; std::string error; };
        in_background(self(), "library rescan poll", [this, self = self()] {
            result out{0, {}};
            out.count = core::libraryCore().runLibraryScan([this, self](const core::ScanStatus& now) {
                fb2k::inMainThread([this, self, count = now.count] {
                    if (!scanning_) return;
                    scan_status_ = core::scanProgressText(count);
                    host_->refresh();
                });
            }, out.error).count;
            return out;
        }, [this](const result& r) {
            scanning_ = false;
            scan_status_ = r.error.empty() ? core::scanCompleteText(r.count) : core::scanFailedText(r.error);
            host_->refresh();
        });
        host_->refresh();
    }

    std::string test_status_, scan_status_;
    unsigned test_ = 0;
    bool test_failed_ = false, scanning_ = false, collecting_ = false, copied_ = false;
};

// ---- Local Playback ----

class local_page : public form {
public:
    explicit local_page(luvar::window_host::ptr host) : form(std::move(host)) {
        load({{"on", flag(core::cfg_local_playback.get())}, {"paths", text_of(core::cfg_local_paths)}});
    }
    void draw() override {
        note(tr("Play the files on this computer instead of streaming them. Navidrome still provides the metadata, ratings and play counts."));
        field(control_kind::toggle, "on", tr("Play from local files when available"));
        field(control_kind::lines, "paths", tr("Path mappings (server path=local path, one per line):"));
        std::string example = tr("e.g. /music=/Volumes/Music"); // the Mac's, translated
        if (const size_t at = example.find("/Volumes/"); at != std::string::npos) example.replace(at, 9, "/mnt/");
        note(example);
        note(tr("On Navidrome, turn on Report Real Path. For a server that sends paths relative to its music folder (LMS, gonic), add a line that "
                "starts with = followed by that folder on this computer. A track whose file exists plays from it; everything else streams. "
                "Longest server prefix wins."));
    }
    values defaults() override { return {{"on", "0"}, {"paths", ""}}; }
    void apply() override {
        core::cfg_local_playback.set(on("on"));
        core::cfg_local_paths.set(value("paths").c_str());
        NAVIDROME_LOG("UI", std::string("local playback ") + (on("on") ? "on" : "off") + ", " +
                                std::to_string(core::parsePathMappings(value("paths")).size()) + " path mapping(s)");
        saved();
    }
};

// ---- Libraries ----

class libraries_page : public form {
public:
    explicit libraries_page(luvar::window_host::ptr host) : form(std::move(host)) {
        load({{"on", flag(core::cfg_library_filter.get())}, {"ids", text_of(core::cfg_library_ids)}});
    }
    void opened() override {
        if (!core::libraryCore().isConfigured()) {
            status_ = tr("Not configured");
            return;
        }
        status_ = tr("Loading…");
        struct result { std::vector<core::MusicFolder> folders; bool failed; };
        in_background(this, "libraries", [] {
            std::string error;
            auto folders = core::libraryCore().getMusicFolders(error);
            return result{std::move(folders), !error.empty()};
        }, [this](result r) {
            folders_ = std::move(r.folders);
            status_ = r.failed ? tr("Failed to load libraries") : folders_.size() < 2 ? tr("This server reports a single library — nothing to filter.") : "";
            host_->refresh();
        });
    }
    void draw() override {
        const bool several = folders_.size() >= 2;
        field(control_kind::toggle, "on", tr("Only include selected libraries"), off(!several));
        const auto ids = core::parseMusicFolderIds(value("ids"));
        std::vector<std::string> names;
        std::vector<char> checks;
        for (const auto& f : folders_) {
            names.push_back(f.name.empty() ? f.id : f.name);
            checks.push_back(std::find(ids.begin(), ids.end(), f.id) != ids.end());
        }
        table("libraries", luvar::control_checks | off(!several || !on("on")), {tr("Library")}, names, checks);
        status("status", status_);
    }
    void changed(const char* id, const char* value) override {
        if (std::strcmp(id, "on")) return;
        form::changed(id, value);
        if (!on("on")) values_["ids"].clear();
        host_->refresh();
    }
    void checked(const char*, size_t row, bool check) override {
        if (row >= folders_.size()) return;
        const auto before = core::parseMusicFolderIds(value("ids"));
        std::vector<std::string> ids; // in the order of the list, and without libraries that are gone
        for (size_t i = 0; i < folders_.size(); ++i)
            if (i == row ? check : std::find(before.begin(), before.end(), folders_[i].id) != before.end()) ids.push_back(folders_[i].id);
        values_["ids"] = core::joinMusicFolderIds(ids);
    }
    values defaults() override { return {{"on", "0"}, {"ids", ""}}; }
    void apply() override {
        core::cfg_library_filter.set(on("on"));
        core::cfg_library_ids.set(value("ids").c_str());
        core::libraryCore().refreshMusicFolders();
        saved();
    }

private:
    std::vector<core::MusicFolder> folders_;
    std::string status_;
};

// ---- Browser Sections ----

class sections_page : public form {
public:
    explicit sections_page(luvar::window_host::ptr host) : form(std::move(host)) {
        const auto hidden = core::parseHiddenCategories(text_of(core::cfg_browser_hidden_categories));
        values now;
        for (const auto& c : core::browserCategories()) now[c.key] = flag(!core::containsCategory(hidden, c.kind));
        load(std::move(now));
    }
    void draw() override {
        note(tr("Show these sections in the browser tree:"));
        for (const auto& c : core::browserCategories()) field(control_kind::toggle, c.key, tr(c.title));
        note(tr("Artists (and libraries, on a multi-library server) are always shown."));
    }
    values defaults() override {
        values all;
        for (const auto& c : core::browserCategories()) all[c.key] = "1";
        return all;
    }
    void apply() override {
        core::CategoryKindList hidden;
        for (const auto& c : core::browserCategories())
            if (!on(c.key)) hidden.push_back(c.kind);
        const std::string text = core::joinHiddenCategories(hidden);
        core::cfg_browser_hidden_categories.set(text.c_str());
        NAVIDROME_LOG("UI", "browser sections: hidden = [" + text + "]");
        saved();
        reload_browsers();
    }
};

// ---- Radio Stations ----

class station_dialog : public form {
public:
    station_dialog(luvar::window_host::ptr host, const core::RadioStation& station, std::function<void(core::RadioStation)> then)
        : form(std::move(host)), station_(station), then_(std::move(then)) {
        load({{"name", station.name}, {"stream", station.streamUrl}, {"home", station.homePageUrl}});
    }
    void draw() override {
        field(control_kind::text, "name", tr("Name"));
        field(control_kind::text, "stream", tr("Stream URL"));
        field(control_kind::text, "home", tr("Home Page"));
    }
    bool has_changes() override { return true; }
    void apply() override {
        if (value("name").empty() || value("stream").empty()) throw std::runtime_error(tr("Name and stream URL are required"));
        station_.name = value("name");
        station_.streamUrl = value("stream");
        station_.homePageUrl = value("home");
        then_(station_);
    }

private:
    core::RadioStation station_;
    const std::function<void(core::RadioStation)> then_;
};

class radio_page : public form {
public:
    explicit radio_page(luvar::window_host::ptr host) : form(std::move(host)) {}
    void opened() override { list(); }
    void draw() override {
        std::vector<std::string> cells;
        for (const auto& s : stations_) cells.insert(cells.end(), {s.name, s.streamUrl, s.homePageUrl});
        table("stations", 0, {tr("Name"), tr("Stream URL"), tr("Home Page")}, cells);
        button("new", tr("New…"));
        button("edit", tr("Edit…"), luvar::control_same_row);
        button("delete", tr("Delete…"), luvar::control_same_row);
        status("status", status_);
    }
    void changed(const char* id, const char* value) override {
        if (!std::strcmp(id, "stations")) selected_ = *value ? std::atoi(value) : -1;
    }
    void pressed(const char* id) override {
        const std::string name = id;
        if (name == "new") {
            edit(tr("New Radio Station"), {}, tr("Creating…"), "create", [](const core::RadioStation& s, std::string& error) {
                core::libraryCore().createRadioStation(s.streamUrl, s.name, s.homePageUrl, error);
            });
            return;
        }
        if (selected_ < 0 || size_t(selected_) >= stations_.size()) {
            say(tr("Select a station"));
            return;
        }
        const core::RadioStation station = stations_[size_t(selected_)];
        if (name == "edit") {
            edit(tr("Edit Radio Station"), station, tr("Updating…"), "update", [](const core::RadioStation& s, std::string& error) {
                core::libraryCore().updateRadioStation(s.id, s.streamUrl, s.name, s.homePageUrl, error);
            });
        } else if (name == "delete") {
            ask_yes(tr("Delete radio station"), trf("Delete \"{0}\" from the server?\r\n\r\nThe station is removed for every client.", {station.name}),
                [self = service_ptr_t<service_base>(this), this, station] {
                    send(station, tr("Deleting…"), "delete", [](const core::RadioStation& s, std::string& error) { core::libraryCore().deleteRadioStation(s.id, error); });
                });
        }
    }

private:
    using action = void (*)(const core::RadioStation&, std::string& error);
    void say(const std::string& text) {
        status_ = text;
        host_->refresh();
    }
    void edit(const char* title, const core::RadioStation& station, const char* doing, const char* what, action how) {
        ask_station(title, station, [self = service_ptr_t<service_base>(this), this, doing, what, how](const core::RadioStation& s) { send(s, doing, what, how); });
    }
    void send(const core::RadioStation& station, const char* doing, const char* what, action how) {
        say(doing);
        in_background(this, "radio stations", [station, what, how] {
            std::string error;
            how(station, error);
            if (!error.empty()) NAVIDROME_WARN("UI", std::string(what) + " radio station \"" + station.name + "\": " + error);
            return error;
        }, [this](const std::string& error) {
            if (error.empty()) list();
            else say(trf("Failed: {0}", {error}));
        });
    }
    void list() {
        if (!core::libraryCore().isConfigured()) {
            say(tr("Not configured"));
            return;
        }
        say(tr("Loading…"));
        struct result { std::vector<core::RadioStation> stations; bool failed; };
        in_background(this, "radio stations", [] {
            std::string error;
            auto stations = core::libraryCore().getRadioStations(error);
            return result{std::move(stations), !error.empty()};
        }, [this](result r) {
            if (!r.failed) {
                stations_ = std::move(r.stations);
                selected_ = -1;
            }
            say(r.failed ? tr("Failed to load radio stations") : stations_.empty() ? tr("No radio stations") : "");
        });
    }

    std::vector<core::RadioStation> stations_;
    int selected_ = -1;
    std::string status_;
};

// ---- AudioMuse-AI ----

class audiomuse_page : public form {
public:
    explicit audiomuse_page(luvar::window_host::ptr host) : form(std::move(host)) { reload(); }
    void draw() override {
        std::string about = tr("AudioMuse-AI analyses your Navidrome library for Text Search, Instant Playlist, Song Alchemy and Smart Fade (File › AudioMuse-AI, track context menu).");
        if (const auto menu = about.find(" › AudioMuse-AI"); menu != about.npos) // "File", in any language. Here they are elsewhere, and the player's menus are in English
            for (const std::string_view open : {"(", "（"})
                if (const auto at = about.rfind(open, menu); at != about.npos) { about.replace(at + open.size(), menu - at - open.size(), "Library › Navidrome"); break; }
        note(about);
        field(control_kind::text, "url", tr("Server URL:"));
        field(control_kind::password, "token", tr("API token:"));
        field(control_kind::text, "server", tr("Server name:"));
        number_field("count", tr("Tracks:"), 1, core::audiomuse::kMaxCount);
        note(tr("e.g. http://audiomuse:8000. Token only if AudioMuse-AI has auth on; server name only if it serves several media servers. \"Tracks\" also "
                "sizes Instant Mix, which works without AudioMuse-AI settings."));
        heading(tr("Smart Fade"));
        field(control_kind::toggle, "keep", tr("Keep the mix going: add songs when a Smart Fade playlist nears its end"));
        field(control_kind::toggle, "loudness", tr("Even out loudness between songs (off while ReplayGain is on)"));
        number_field("fallback", tr("Crossfade when AudioMuse-AI has no transition:"), 0, core::audiomuse::kMaxFallbackSeconds, tr("seconds (0 = leave it to the other DSPs)"));
    }
    values defaults() override {
        return {{"url", ""}, {"token", ""}, {"server", ""}, {"count", std::to_string(core::audiomuse::kDefaultCount)}, {"keep", "1"}, {"loudness", "1"},
            {"fallback", std::to_string(core::audiomuse::kDefaultFallbackSeconds)}};
    }
    void apply() override {
        core::cfg_audiomuse_url.set(value("url").c_str());
        core::cfg_audiomuse_token.set(value("token").c_str());
        core::cfg_audiomuse_server.set(value("server").c_str());
        core::cfg_audiomuse_count.set(core::audiomuse::clampCount(number("count")));
        core::cfg_smartfade_keep_going.set(on("keep"));
        core::cfg_smartfade_loudness.set(on("loudness"));
        core::cfg_smartfade_fallback.set(core::audiomuse::clampFallbackSeconds(number("fallback")));
        NAVIDROME_LOG("UI", "AudioMuse-AI settings saved");
        reload();
    }

private:
    void reload() {
        load({{"url", text_of(core::cfg_audiomuse_url)}, {"token", text_of(core::cfg_audiomuse_token)}, {"server", text_of(core::cfg_audiomuse_server)},
            {"count", std::to_string(core::audiomuse::clampCount(int(core::cfg_audiomuse_count.get())))},
            {"keep", flag(core::cfg_smartfade_keep_going.get())}, {"loudness", flag(core::cfg_smartfade_loudness.get())},
            {"fallback", std::to_string(core::audiomuse::clampFallbackSeconds(int(core::cfg_smartfade_fallback.get())))}});
    }
};

service_factory_single_t<page_of<main_page>> g_main("Navidrome", core::guids::prefsPage, preferences_page::guid_tools);
service_factory_single_t<page_of<local_page>> g_local("Local Playback", core::guids::localPrefsPage, core::guids::prefsPage);
service_factory_single_t<page_of<libraries_page>> g_libraries("Libraries", core::guids::librariesPrefsPage, core::guids::prefsPage);
service_factory_single_t<page_of<sections_page>> g_sections("Browser Sections", core::guids::sectionsPrefsPage, core::guids::prefsPage);
service_factory_single_t<page_of<radio_page>> g_radio("Radio Stations", core::guids::radioPrefsPage, core::guids::prefsPage);
service_factory_single_t<page_of<audiomuse_page>> g_audiomuse("AudioMuse-AI", core::guids::audioMusePrefsPage, core::guids::prefsPage);
} // namespace

void ask_station(const char* title, const core::RadioStation& station, std::function<void(core::RadioStation)> then) {
    luvar::player_windows::ptr windows;
    if (!luvar::player_windows::tryGet(windows)) return;
    windows->show_dialog(title, [&](luvar::window_host::ptr host) -> luvar::page_instance::ptr {
        return fb2k::service_new<station_dialog>(std::move(host), station, then);
    });
}
} // namespace lv::navidrome
