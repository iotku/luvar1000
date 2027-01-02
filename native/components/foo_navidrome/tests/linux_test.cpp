// Our part: MD5, requests, sorting, language, settings pages, dialogs and the settings of the Windows component
#include "player.h"
#include "AudioMuse.h"
#include "LibraryIndex.h"
#include "SongSnapshot.h"
#include "NavidromeAudioMuse.h"
#include "NavidromeDebugLog.h"
#include "NavidromeGuids.h"
#include "NavidromeLibraryPlatform.h"
#include "NavidromeSettings.h"
#include "SubsonicTypes.h"
#include "client.h"
#include "settings_import.h"
#include "system.h"
#include <CommonCrypto/CommonDigest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

using namespace stand_in;
using namespace lv::navidrome;
namespace core = navidrome;
using core::ErrorKind;

static std::string ok(const std::string& inside = "") { // an answer of a Subsonic server
    return R"({"subsonic-response":{"status":"ok","version":"1.16.1","type":"navidrome","serverVersion":"0.60.0","openSubsonic":true)" + (inside.empty() ? "" : "," + inside) + "}}";
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

static std::string md5(const std::string& text) {
    unsigned char out[CC_MD5_DIGEST_LENGTH];
    CC_MD5(text.data(), CC_LONG(text.size()), out);
    std::string hex;
    for (const unsigned char c : out) {
        char two[3];
        std::snprintf(two, sizeof two, "%02x", c);
        hex += two;
    }
    return hex;
}

static void test_md5() {
    // RFC 1321, A.5
    SAME(md5(""), "d41d8cd98f00b204e9800998ecf8427e");
    SAME(md5("a"), "0cc175b9c0f1b6a831c399e269772661");
    SAME(md5("abc"), "900150983cd24fb0d6963f7d28e17f72");
    SAME(md5("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
    SAME(md5("abcdefghijklmnopqrstuvwxyz"), "c3fcd3d76192e4007dfb496cca67e13b");
    SAME(md5("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"), "d174ab98d277d9f5a5611c2c9f419d9f");
    SAME(md5("12345678901234567890123456789012345678901234567890123456789012345678901234567890"), "57edf4a22be3c955ac49da2e2107b67a");
    // Around the end of a block, where the length needs another one. Values of Python's hashlib
    SAME(md5(std::string(55, 'x')), "04364420e25c512fd958a70738aa8f72");
    SAME(md5(std::string(56, 'x')), "668a72d5ba17f08e62dabcafad6db14b");
    SAME(md5(std::string(64, 'x')), "c1bb4f81d892b2d57947682aeb252456");
    SAME(core::SubsonicCore::generateToken("sesame", "c19b2d"), "26719a1196d2a940705a59634eb18eab"); // the example in the Subsonic API
}

static void test_requests() {
    core::cfg_server_url.set("http://music.test/");
    core::cfg_username.set("anna");
    core::cfg_password.set("made-up-password");
    core::cfg_custom_headers.set("CF-Access-Client-Id: some-id\nCF-Access-Client-Secret: made-up-secret\n\nnot a header\n");

    asked last;
    server = [&](const asked& a) { last = a; return reply{.body = ok()}; };
    std::string error;
    CHECK(core::libraryCore().ping(error));
    SAME(error, "");
    SAME(last.method, "GET");
    CHECK(last.url.starts_with("http://music.test/rest/ping"));
    CHECK(!has(last.url, "made-up-password"));
    CHECK(last.headers.size() >= 2 && last.headers[0] == "CF-Access-Client-Id: some-id" && last.headers[1] == "CF-Access-Client-Secret: made-up-secret");

    // What the core tries again, and what it does not
    std::atomic<int> times = 0;
    server = [&](const asked&) { return ++times < 3 ? reply{.status = 503} : reply{.body = ok()}; };
    CHECK(core::libraryCore().ping(error));
    CHECK(times == 3);
    times = 0;
    server = [&](const asked&) { ++times; return reply{.status = 401}; };
    CHECK(!core::libraryCore().ping(error));
    CHECK(times == 1);
    CHECK(core::libraryCore().lastError().kind == ErrorKind::Auth);

    // Nothing secret in what goes wrong
    server = [&](const asked& a) { return reply{.fail = [url = a.url] { pfc::throw_exception_with_message<exception_io_net>((url + " refused; made-up-secret; made-up-password").c_str()); }}; };
    request what;
    what.url = core::libraryCore().buildURL("ping");
    what.headers = core::cfg_custom_headers.get().c_str();
    answer got = send(what);
    CHECK(got.error.kind == ErrorKind::Network);
    CHECK(has(got.error.message, "music.test") && has(got.error.message, "refused"));
    for (const char* secret : {"made-up", "u=anna", "t=" "0", "s=fb2k"}) CHECK(!has(got.error.message, secret));

    server = [](const asked&) { return reply{.fail = [] { throw exception_io_net_security(); }}; };
    CHECK(send(what).error.kind == ErrorKind::Tls);
    server = [](const asked&) { return reply{.fail = [] { throw exception_io_net_timeout(); }}; };
    CHECK(send(what).error.kind == ErrorKind::Timeout);
    server = [](const asked&) { return reply{.status = 500, .body = "why"}; };
    got = send(what);
    CHECK(got.error.http == 500 && got.error.kind == ErrorKind::ServerError && got.body == "why");
    SAME(got.error.message, "HTTP 500");
    what.url = "ftp://music.test/";
    CHECK(send(what).error.kind == ErrorKind::Parse);
}

static void test_time_limits() {
    using clock = std::chrono::steady_clock;
    const auto took = [](clock::time_point since) { return std::chrono::duration<double>(clock::now() - since).count(); };
    request what;
    what.url = "http://music.test/slow";
    what.answer_ms = 200;

    server = [](const asked&) { return reply{.wait_ms = 5000}; };
    auto start = clock::now();
    answer got = send(what);
    CHECK(got.error.kind == ErrorKind::Timeout && !got.aborted);
    SAME(got.error.message, "Timeout");
    CHECK(took(start) >= 0.19 && took(start) < 2);

    // Slow, but something keeps coming: 6 x 100 ms, with a limit of 200 (400 with a sanitizer or a busy machine in mind)
    what.answer_ms = 400;
    server = [](const asked&) { return reply{.body = std::string(50, 'x'), .part_wait_ms = 100, .part = 10}; };
    start = clock::now();
    got = send(what);
    CHECK(got.error.ok() && got.body.size() == 50);
    CHECK(took(start) >= 0.45);

    // It stops in the middle
    std::atomic<int> parts = 0;
    server = [&](const asked&) { ++parts; return reply{.body = std::string(50, 'x'), .part_wait_ms = 5000, .part = 10}; };
    got = send(what);
    CHECK(got.error.kind == ErrorKind::Timeout && got.body.empty());

    // The caller gives up
    abort_callback_impl abort;
    what.answer_ms = 30000;
    what.abort = &abort;
    server = [](const asked&) { return reply{.wait_ms = 20000}; };
    std::thread stopper([&] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); abort.abort(); });
    start = clock::now();
    got = send(what);
    stopper.join();
    CHECK(got.aborted && took(start) < 5);

    time_limit limit(50);
    CHECK(!limit.is_aborting());
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    CHECK(limit.is_aborting() && limit.expired());
    limit.restart();
    CHECK(!limit.is_aborting() && !limit.expired());
}

static void test_poster() {
    asked last;
    server = [&](const asked& a) { last = a; return reply{.status = 422, .body = R"({"error":"no"})"}; };
    auto got = core::audioMusePoster().postJson("http://muse.test/api", R"({"a":1})", "made-up-token", 1000);
    SAME(last.method, "POST");
    SAME(last.body, R"({"a":1})");
    SAME(last.content_type, "application/json");
    CHECK(got.error.http == 422 && got.body == R"({"error":"no"})");
    bool bearer = false;
    for (const auto& h : last.headers) {
        bearer |= h == "Authorization: Bearer made-up-token";
        CHECK(!has(h, "CF-Access")); // these are for the music server
    }
    CHECK(bearer);
    got = core::audioMusePoster().getJson("muse.test", "", 1000);
    SAME(got.error.message, "Invalid AudioMuse-AI URL");
}

static void test_covers() {
    abort_callback_dummy abort;
    const std::string jpeg = std::string("\xff\xd8\xff\xe0\0\x10JFIF\0", 11) + std::string(100, 'x');
    std::string url;
    server = [&](const asked& a) { url = a.url; return reply{.type = "image/jpeg", .body = jpeg}; };
    CHECK(core::libraryFetchCoverFromServer("al-1", 300, abort).size() == jpeg.size());
    CHECK(has(url, "getCoverArt") && has(url, "id=al-1") && has(url, "size=300"));
    server = [](const asked&) { return reply{.body = ok()}; }; // Subsonic says 200 for its errors too
    CHECK(core::libraryFetchCoverFromServer("al-2", 0, abort).empty());
    server = [](const asked&) { return reply{.status = 404}; };
    CHECK(core::libraryFetchCoverFromServer("al-3", 0, abort).empty());
    server = [](const asked&) { return reply{.type = "image/jpeg", .body = std::string(21 << 20, 'x')}; };
    CHECK(core::libraryFetchCoverFromServer("al-4", 0, abort).empty());
    abort_callback_impl stopped;
    stopped.abort();
    bool thrown = false;
    try { core::libraryFetchCoverFromServer("al-5", 0, stopped); } catch (const exception_aborted&) { thrown = true; }
    CHECK(thrown);
}

static void test_order() {
    const auto in_order = [](const char* locale, const std::vector<std::string>& names) {
        const auto ranks = collation_ranks(names, locale);
        for (size_t i = 1; i < names.size(); ++i)
            if (ranks[i - 1] >= ranks[i]) { std::fprintf(stderr, "with %s, \"%s\" is not before \"%s\"\n", locale, names[i - 1].c_str(), names[i].c_str()); ++failures; }
    };
    for (const char* locale : {"", "C", "xx_YY.UTF-8", "en_US.UTF-8"}) { // the last one is not there on every machine
        in_order(locale, {"Abba", "Björk", "Bjorn", "Édith Piaf", "Zz Top"});
        in_order(locale, {"Disc 2", "Disc 10", "Disc 10a", "Disc 100"});
        in_order(locale, {"", "1", "2", "a", "a 1", "ab"});
    }
    in_order("", {"cafe", "café", "cafés", "Œuvre", "ofen", "Straße", "strasse b", "Ωmega", "Привет", "яблоко", "夜", "👍"});
    const auto same = collation_ranks({"Björk", "BJÖRK", "björk", "Track 007", "track 7"}, "");
    CHECK(same[0] == same[1] && same[1] == same[2] && same[3] == same[4]);
    collation_ranks({"\xff\xfe", "\xc3", "a\xe2\x82", std::string("a\0b", 3)}, ""); // not UTF-8
    CHECK(core::systemCollationRanks({"b", "a"}) == (std::vector<int>{1, 0}));
}

static void test_language() {
    const auto of = [](std::string text) { for (char& c : text) if (c == ' ') c = '\0'; return language_from(text); };
    SAME(of("A=b LANG=de_DE.UTF-8 X=y"), "de-DE");
    SAME(of("LANG=de_DE.UTF-8 LC_MESSAGES=pt_BR@euro"), "pt-BR");
    SAME(of("LANG=de_DE.UTF-8 LC_ALL=ja_JP"), "ja-JP");
    SAME(of("LANG=de_DE.UTF-8 LANGUAGE=es:en"), "es");
    SAME(of("LANG=C.UTF-8 LANGUAGE=es:en"), "");
    SAME(of("LANG= LC_ALL="), "");
    SAME(of("SLANG=de_DE"), "");
    CHECK(lv::systemVersion() != "");
}

static luvar::page_instance::ptr open(const GUID& which, service_ptr_t<window> host) {
    for (auto page : luvar::page::enumerate())
        if (page->get_guid() == which) return page->open(host);
    std::fprintf(stderr, "no such page\n");
    std::exit(1);
}

static void test_main_page() {
    int pages = 0;
    for (auto page : luvar::page::enumerate()) {
        ++pages;
        CHECK(page->get_parent_guid() == (page->get_guid() == core::guids::prefsPage ? preferences_page::guid_tools : core::guids::prefsPage));
    }
    CHECK(pages == 6);
    core::cfg_custom_headers.set("");
    auto host = fb2k::service_new<window>();
    auto page = open(core::guids::prefsPage, host);
    auto all = look(*page);
    SAME(find(all, "url").value, "http://music.test/");
    CHECK(find(all, "password").kind == luvar::control_kind::password);
    CHECK(find(all, "key").kind == luvar::control_kind::password && find(all, "lastfm").kind == luvar::control_kind::password);
    CHECK(find(all, "server_remove").flags & luvar::control_off);
    CHECK(find(all, "scrobble").value == "1" && find(all, "lyrics").value == "0");
    CHECK(!page->has_changes());

    page->changed("user", "berta");
    CHECK(page->has_changes());
    SAME(core::cfg_username.get().c_str(), "anna"); // not yet
    page->changed("user", "anna");
    CHECK(!page->has_changes());

    const int before = host->refreshes;
    page->changed("key", " made-up-key ");
    CHECK(host->refreshes > before);
    all = look(*page);
    CHECK((find(all, "user").flags & luvar::control_off) && (find(all, "password").flags & luvar::control_off));
    page->changed("format", "2");
    page->changed("bitrate", "4");
    page->changed("scrobble", "0");
    page->apply();
    CHECK(!page->has_changes());
    SAME(core::cfg_api_key.get().c_str(), "made-up-key");
    SAME(core::cfg_stream_format.get().c_str(), core::streamFormatOptions()[2].value);
    CHECK(core::cfg_max_bitrate.get() == 192 && !core::cfg_scrobble.get());
    SAME(settings["icfg_var.A1B2C3D4-1111-2222-AABB-CCDDEEFF010D"], "192"); // the name that settings_import.h goes by
    page->changed("key", "");
    page->apply();

    server = [](const asked&) { return reply{.body = ok()}; };
    page->pressed("test");
    SAME(find(look(*page), "test_status").label, "Testing…");
    run([&] { return find(look(*page), "test_status").label != "Testing…"; });
    SAME(find(look(*page), "test_status").label, "Connected!");
    server = [](const asked&) { return reply{.status = 401}; };
    page->pressed("test");
    run([&] { return find(look(*page), "test_status").label != "Testing…"; });
    CHECK(find(look(*page), "test_status").flags & luvar::control_warning);

    // Another server. What was typed for the first one is kept for that
    page->changed("user", "carla");
    page->pressed("server_add");
    CHECK(dialogs.size() == 1);
    dialogs.back().page->changed("value", "Second");
    dialogs.back().page->apply();
    dialogs.clear();
    run([&] { return find(look(*page), "server").options.size() == 2; });
    all = look(*page);
    SAME(find(all, "server").options[1], "Second");
    SAME(find(all, "server").value, "1");
    page->changed("url", "http://second.test");
    page->apply();
    page->changed("server", "0");
    SAME(find(look(*page), "user").value, "carla");
    SAME(core::cfg_server_url.get().c_str(), "http://music.test/");
    page->changed("server", "1");
    SAME(find(look(*page), "url").value, "http://second.test");
    page->pressed("server_remove");
    dialogs.back().page->apply();
    dialogs.clear();
    run([&] { return find(look(*page), "server").options.size() == 1; });
    SAME(core::cfg_username.get().c_str(), "carla");

    page->pressed("headers");
    CHECK(dialogs.size() == 1);
    dialogs.back().page->changed("headers", "X-One: 1");
    dialogs.back().page->pressed("cloudflare");
    dialogs.back().page->pressed("cloudflare"); // not twice
    dialogs.back().page->apply();
    dialogs.clear();
    SAME(core::cfg_custom_headers.get().c_str(), "X-One: 1\nCF-Access-Client-Id: \nCF-Access-Client-Secret: \n");
    core::cfg_custom_headers.set("");

    page->pressed("diagnostics");
    run([&] { return !copied.empty(); });
    CHECK(has(copied, "- OS: Linux ") && !has(copied, "macOS"));
    CHECK(!has(copied, "made-up") && !has(copied, "music.test"));
    SAME(find(look(*page), "diagnostics_status").label, "Copied to the clipboard");
    CHECK(dialogs.empty());

    std::atomic<int> asks = 0;
    server = [&](const asked& a) {
        const bool more = !has(a.url, "startScan") && ++asks > 1;
        return reply{.body = ok(more ? R"("scanStatus":{"scanning":false,"count":42})" : R"("scanStatus":{"scanning":true,"count":7})")};
    };
    page->pressed("rescan");
    CHECK(find(look(*page), "rescan").flags & luvar::control_off);
    run([&] { return !(find(look(*page), "rescan").flags & luvar::control_off); });
    SAME(find(look(*page), "scan_status").label, core::scanCompleteText(42));

    page->reset();
    SAME(find(look(*page), "url").value, "http://localhost:4533/");
    SAME(core::cfg_server_url.get().c_str(), "http://music.test/");
}

static void test_other_pages() {
    auto host = fb2k::service_new<window>();
    auto page = open(core::guids::localPrefsPage, host);
    page->changed("on", "1");
    page->changed("paths", "/music=/mnt/Music");
    page->apply();
    CHECK(core::cfg_local_playback.get());
    SAME(core::cfg_local_paths.get().c_str(), "/music=/mnt/Music");
    page->reset();
    page->apply();
    CHECK(!core::cfg_local_playback.get());

    server = [](const asked&) { return reply{.body = ok(R"("musicFolders":{"musicFolder":[{"id":1,"name":"Rock"},{"id":2,"name":"Jazz"},{"id":3,"name":""}]})")}; };
    page = open(core::guids::librariesPrefsPage, host);
    SAME(find(look(*page), "status").label, "Loading…");
    CHECK(find(look(*page), "on").flags & luvar::control_off);
    run([&] { return find(look(*page), "status").label.empty(); });
    CHECK(find(look(*page), "libraries").cells == (std::vector<std::string>{"Rock", "Jazz", "3"}));
    page->changed("on", "1");
    page->checked("libraries", 2, true);
    page->checked("libraries", 0, true);
    CHECK(find(look(*page), "libraries").checks == (std::vector<bool>{true, false, true}));
    page->apply();
    SAME(core::cfg_library_ids.get().c_str(), "1,3");
    page->changed("on", "0");
    page->apply();
    SAME(core::cfg_library_ids.get().c_str(), "");

    page = open(core::guids::sectionsPrefsPage, host);
    page->changed("radio", "0");
    page->changed("genres", "0");
    page->apply();
    SAME(core::cfg_browser_hidden_categories.get().c_str(), "genres,radio");
    CHECK(core::libraryClient().hiddenCategories().size() == 2);
    page->reset();
    page->apply();

    page = open(core::guids::audioMusePrefsPage, host);
    SAME(find(look(*page), "count").value, "50");
    page->changed("count", "9999");
    page->changed("fallback", "7");
    page->changed("token", "made-up-token");
    page->apply();
    CHECK(core::cfg_audiomuse_count.get() == 500 && core::cfg_smartfade_fallback.get() == 7);
    SAME(find(look(*page), "count").value, "500");
    page->reset();
    page->apply();
    CHECK(core::cfg_audiomuse_count.get() == 50);

    // Radio stations are on the server
    std::mutex mutex;
    std::vector<std::string> done;
    server = [&](const asked& a) {
        std::lock_guard lock(mutex);
        if (has(a.url, "getInternetRadioStations"))
            return reply{.body = ok(R"("internetRadioStations":{"internetRadioStation":[{"id":"r1","name":"One","streamUrl":"http://one.test/s","homePageUrl":"http://one.test"}]})")};
        done.push_back(a.url);
        return reply{.body = ok()};
    };
    page = open(core::guids::radioPrefsPage, host);
    run([&] { return find(look(*page), "stations").cells.size() == 3; });
    page->pressed("edit");
    SAME(find(look(*page), "status").label, "Select a station");
    page->pressed("new");
    bool refused = false;
    try { dialogs.back().page->apply(); } catch (const std::exception& e) { refused = std::string(e.what()) == "Name and stream URL are required"; }
    CHECK(refused);
    dialogs.back().page->changed("name", "Two & a half");
    dialogs.back().page->changed("stream", "http://two.test/s?a=1");
    dialogs.back().page->apply();
    dialogs.clear();
    const auto urls = [&] { std::lock_guard lock(mutex); return done; };
    run([&] { return urls().size() == 1; });
    CHECK(has(urls()[0], "createInternetRadioStation") && has(urls()[0], "name=Two%20%26%20a%20half"));
    run([&] { return find(look(*page), "status").label.empty(); });
    page->changed("stations", "0");
    page->pressed("delete");
    dialogs.back().page->apply();
    dialogs.clear();
    run([&] { return urls().size() == 2; });
    CHECK(has(urls()[1], "deleteInternetRadioStation") && has(urls()[1], "id=r1"));
    run([&] { return find(look(*page), "status").label.empty(); });

    // A page that is closed while it waits
    server = [](const asked&) { return reply{.body = ok(), .wait_ms = 200}; };
    open(core::guids::radioPrefsPage, host).release();
}

static void test_prompt() {
    core::cfg_audiomuse_url.set("http://muse.test");
    std::string text = "before";
    CHECK(!core::promptForText("AudioMuse-AI Text Search", "Describe", text)); // only shows it
    CHECK(dialogs.size() == 1);
    SAME(find(look(*dialogs.back().page), "value").value, "before");
    dialogs.clear();
    CHECK(!core::promptForText("AudioMuse-AI Text Search", "Describe", text)); // cancelled before: asks again
    dialogs.clear();
    core::showBrowserWindow();
    run([] { return !shown.empty(); });
    CHECK(shown.back() == core::guids::winUiElementBrowser);
    core::cfg_audiomuse_url.set("");
}

struct shown_row { uint32_t flags; std::string id, text, detail, picture; };
struct shown_rows final : luvar::row_sink {
    std::vector<shown_row> all;
    void add(const luvar::row& r) override { all.push_back({r.flags, r.id, r.text, r.detail, r.picture}); }
    const shown_row& find(const std::string& text) const {
        for (const auto& r : all) if (r.text == text) return r;
        std::fprintf(stderr, "there is no row \"%s\"\n", text.c_str());
        ++failures;
        static const shown_row none{};
        return none;
    }
};
struct shown_menu final : luvar::menu_sink {
    std::map<std::string, std::pair<std::string, uint32_t>> all;
    int depth = 0;
    void add(const char* id, const char* text, uint32_t flags) override { if (*id) all[id] = {text, flags}; }
    void begin(const char*) override { ++depth; }
    void end() override { --depth; }
    bool on(const std::string& id) { return all.contains(id) && !(all[id].second & luvar::menu_off); }
};

static void test_browser() {
    std::mutex mutex;
    std::vector<std::string> done; // what changes something
    server = [&](const asked& a) {
        const auto is = [&](const char* what) { return has(a.url, std::string("/rest/") + what); };
        if (is("getArtists")) return reply{.body = ok(R"("artists":{"index":[{"name":"A","artist":[{"id":"ar1","name":"Abba","coverArt":"ar-1","starred":"2026-01-01T00:00:00Z"},{"id":"ar2","name":"Björk"}]}]})")};
        if (is("getArtist")) return reply{.body = ok(R"("artist":{"id":"ar1","name":"Abba","album":[{"id":"al1","name":"Arrival","artist":"Abba","coverArt":"al-1","year":1976}]})")};
        if (is("getAlbum") && !is("getAlbumList") && !is("getAlbumInfo")) return reply{.body = ok(R"("album":{"id":"al1","name":"Arrival","song":[{"id":"s1","title":"Tiger","artist":"Abba","album":"Arrival","albumId":"al1","track":3,"duration":176,"userRating":4},{"id":"s2","title":"Fernando","artist":"Abba","album":"Arrival","albumId":"al1","track":10,"duration":250}]})")};
        if (is("getPlaylists")) return reply{.body = ok(R"("playlists":{"playlist":[{"id":"p1","name":"Party","songCount":3}]})")};
        if (is("getPlaylist")) return reply{.body = ok(R"("playlist":{"id":"p1","name":"Party","entry":[{"id":"s1","title":"Tiger","artist":"Abba"},{"id":"s2","title":"Fernando","artist":"Abba"},{"id":"s1","title":"Tiger","artist":"Abba"}]})")};
        if (is("getBookmarks")) return reply{.body = ok(R"("bookmarks":{"bookmark":[{"position":83000,"entry":{"id":"s2","title":"Fernando","artist":"Abba"}}]})")};
        if (is("getInternetRadioStations")) return reply{.body = ok(R"("internetRadioStations":{"internetRadioStation":[{"id":"r1","name":"One","streamUrl":"http://one.test/s"}]})")};
        if (is("search3")) return reply{.body = ok(R"("searchResult3":{"artist":[{"id":"ar1","name":"Abba"}],"song":[{"id":"s1","title":"Tiger","artist":"Abba"}]})")};
        if (is("getAlbumInfo")) return reply{.body = ok(R"("albumInfo":{"notes":"Their fourth.","lastFmUrl":"https://last.test/arrival"})")};
        if (is("download")) return reply{.type = "audio/flac", .body = std::string(200000, 'f')};
        if (is("get")) return reply{.body = ok()};
        std::lock_guard lock(mutex);
        done.push_back(a.url);
        return reply{.body = ok()};
    };
    const auto changes = [&] { std::lock_guard lock(mutex); return done; };

    luvar::tree::ptr tree;
    for (auto t : luvar::tree::enumerate()) tree = t;
    CHECK(tree.is_valid() && tree->get_guid() == core::guids::winUiElementBrowser);
    auto host = fb2k::service_new<window>();
    auto open = tree->open(host);
    abort_callback_impl abort;
    const auto rows = [&](const std::string& below, const char* search = "") { // in another thread, as the player does it
        shown_rows out;
        std::string error;
        std::thread([&] { try { open->get_rows(below.c_str(), search, out, abort); } catch (const std::exception& e) { error = e.what(); } }).join();
        SAME(error, "");
        return out;
    };
    const auto command = [&](const char* what, std::vector<std::string> ids) {
        std::vector<const char*> list;
        for (const auto& i : ids) list.push_back(i.c_str());
        open->menu_command(what, list.data(), list.size());
    };
    const auto menu = [&](std::vector<std::string> ids) {
        std::vector<const char*> list;
        for (const auto& i : ids) list.push_back(i.c_str());
        shown_menu out;
        open->get_menu(list.data(), list.size(), out);
        CHECK(out.depth == 0);
        return out;
    };
    const auto tracks = [&](std::vector<std::string> ids) {
        metadb_handle_list out;
        std::atomic<bool> ready = false;
        std::thread asks([&] {
            std::vector<const char*> list;
            for (const auto& i : ids) list.push_back(i.c_str());
            try { open->get_tracks(list.data(), list.size(), out, abort); } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); ++failures; }
            ready = true;
        });
        run([&] { return ready.load(); });
        asks.join();
        std::vector<std::string> paths;
        for (size_t i = 0; i < out.get_count(); ++i) paths.push_back(out[i]->get_path());
        return paths;
    };

    const auto root = rows("");
    CHECK(root.all.size() == 15); // 13 sections and two artists
    const auto abba = root.find("Abba");
    CHECK(abba.flags == (luvar::row_opens | luvar::row_plays | luvar::row_starred) && abba.picture == "ar-1");
    CHECK(!(root.find("All Songs").flags & luvar::row_opens));
    const auto says = [&](const std::string& text) { run([&] { return host->said() == text; }); SAME(host->said(), text); };
    says("2 artists");
    const auto artist = rows(abba.id);
    CHECK(artist.all.size() == 3);
    const auto arrival = artist.find("Arrival");
    const auto album = rows(arrival.id);
    CHECK(album.all.size() == 2);
    const auto tiger = album.find("3. Tiger");
    SAME(tiger.detail, "★★★★");
    CHECK(tiger.flags == luvar::row_plays);

    // Several at once, as when a tree opens again with what was open
    std::vector<std::thread> crowd;
    std::atomic<int> shown_rows_ = 0;
    for (int i = 0; i < 8; ++i)
        crowd.emplace_back([&, i] {
            shown_rows out;
            try { open->get_rows(i % 4 == 0 ? "" : i % 4 == 1 ? abba.id.c_str() : i % 4 == 2 ? arrival.id.c_str() : root.find("Playlists").id.c_str(), "", out, abort); } catch (const std::exception&) {}
            shown_rows_ += int(out.all.size());
        });
    for (auto& t : crowd) t.join();
    CHECK(shown_rows_ == 2 * (15 + 3 + 2 + 1));

    // Playing
    auto paths = tracks({arrival.id});
    CHECK(paths.size() == 2 && core::trackIdFromURI(paths[0]) == "s1" && core::trackIdFromURI(paths[1]) == "s2");
    CHECK(hinted == (std::vector<std::string>{"Tiger", "Fernando"}));
    CHECK(tracks({arrival.id, tiger.id}).size() == 2); // not twice
    const auto stations = rows(root.find("Radio").id);
    CHECK(tracks({stations.find("One").id}) == std::vector<std::string>{"http://one.test/s"});

    // Stars and ratings show at once, without asking for the rows again
    host->rows.clear();
    command("star", {tiger.id});
    run([&] { return !host->rows.empty(); });
    CHECK(host->rows == std::vector<std::string>{arrival.id});
    CHECK(changes().size() == 1 && has(changes()[0], "/star") && has(changes()[0], "id=s1"));
    says("Starred 1 item(s)");
    CHECK(rows(arrival.id).find("3. Tiger").flags & luvar::row_starred);
    CHECK(!(rows(arrival.id).find("3. Tiger").flags & luvar::row_starred)); // this time the server was asked
    host->rows.clear();
    command("rate2", {tiger.id});
    run([&] { return !host->rows.empty(); });
    SAME(rows(arrival.id).find("3. Tiger").detail, "★★");
    CHECK(has(changes()[1], "setRating") && has(changes()[1], "rating=2"));

    // Playlists, one with the same song twice
    const auto lists = rows(root.find("Playlists").id);
    const auto party = lists.find("Party");
    SAME(party.detail, "3 tracks");
    const auto entries = rows(party.id);
    CHECK(entries.all.size() == 3 && entries.all[0].id != entries.all[2].id);
    SAME(entries.all[0].detail, "Abba");
    auto shown_for = menu({entries.all[2].id});
    CHECK(shown_for.on("remove") && shown_for.on("star") && !shown_for.on("rename") && !shown_for.on("artist_info") && !shown_for.on("resume"));
    CHECK(shown_for.on("add_to:p1"));
    CHECK(!menu({tiger.id}).on("remove") && menu({party.id}).on("rename") && !menu({}).on("star") && menu({}).on("refresh"));
    host->rows.clear();
    command("remove", {entries.all[2].id});
    run([&] { return !host->rows.empty(); });
    says("Removed 1 track(s) from \"Party\"");
    CHECK(has(changes()[2], "updatePlaylist") && has(changes()[2], "songIndexToRemove=2") && host->rows == std::vector<std::string>{party.id});
    host->rows.clear();
    command("add_to:p1", {arrival.id});
    run([&] { return !host->rows.empty(); });
    says("Added 2 track(s) to \"Party\"");
    CHECK(has(changes()[3], "songIdToAdd=s1") && has(changes()[3], "songIdToAdd=s2"));
    command("rename", {party.id});
    dialogs.back().page->changed("value", "Feast");
    dialogs.back().page->apply();
    dialogs.clear();
    run([&] { return changes().size() == 5; });
    CHECK(has(changes()[4], "name=Feast"));
    says("Renamed to \"Feast\"");
    command("delete", {party.id});
    CHECK(dialogs.size() == 1 && changes().size() == 5); // asks first
    dialogs.clear();

    const auto marks = rows(root.find("Bookmarks").id);
    CHECK(menu({marks.all.at(0).id}).on("resume") && has(marks.all[0].detail, "1:23"));

    command("album_info", {tiger.id});
    run([&] { return !dialogs.empty(); });
    SAME(dialogs.back().title, "Arrival");
    CHECK(has(find(look(*dialogs.back().page), "value").value, "Their fourth.") && has(find(look(*dialogs.back().page), "value").value, "https://last.test/arrival"));
    dialogs.clear();

    // Search
    CHECK(rows("", "a").all.size() == 15); // too short
    const auto found = rows("", "abba");
    CHECK(found.all.size() == 2 && found.all[0].flags & luvar::row_open);
    says("1 artists, 0 albums, 1 songs found");
    const auto songs = rows(found.all.at(1).id);
    SAME(songs.find("Tiger").detail, "Abba");
    CHECK(tracks({songs.all[0].id}).size() == 1);
    CHECK(rows(arrival.id).all.size() == 2); // the other tree is still there

    // Giving up
    server = [](const asked&) { return reply{.wait_ms = 20000}; };
    const auto start = std::chrono::steady_clock::now();
    abort_callback_impl stop_it;
    std::string error;
    std::thread asks([&] { shown_rows out; try { open->get_rows("", "", out, stop_it); } catch (const std::exception& e) { error = e.what(); } });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    stop_it.abort();
    asks.join();
    CHECK(!error.empty() && std::chrono::steady_clock::now() - start < std::chrono::seconds(5));

    // What fails is said in place of the rows
    server = [](const asked&) { return reply{.status = 401}; };
    error.clear();
    std::thread([&] { shown_rows out; try { open->get_rows("", "", out, abort); } catch (const std::exception& e) { error = e.what(); } }).join();
    CHECK(error.starts_with("Error: "));
    says("");
    command("star", {tiger.id});
    run([&] { return host->said().starts_with("!Error: "); });

    host->rows.clear();
    reload_browsers();
    run([&] { return !host->rows.empty(); });
    CHECK(host->rows == std::vector<std::string>{""});
    open.release();
    server = [](const asked&) { return reply{.body = ok()}; };
    reload_browsers(); // none is open
}

static void test_download() {
    server = [](const asked& a) {
        if (has(a.url, "id=bad")) return reply{.body = ok()};
        if (has(a.url, "download")) return reply{.type = "audio/flac", .body = std::string(200000, 'f')};
        return reply{.body = ok(R"("randomSongs":{},"starred2":{"song":[{"id":"s1","title":"A/B","artist":"Abba","suffix":"flac","track":1},{"id":"bad","title":"Bad","artist":"Abba","suffix":"flac","track":2}]})")};
    };
    luvar::tree::ptr tree;
    for (auto t : luvar::tree::enumerate()) tree = t;
    auto host = fb2k::service_new<window>();
    auto open = tree->open(host);
    abort_callback_dummy abort;
    shown_rows root;
    std::thread([&] { try { open->get_rows("", "", root, abort); } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); ++failures; } }).join();
    const std::string starred = root.find("★ Starred").id;
    const char* id = starred.c_str();
    const std::string folder = profile + "/music";
    std::filesystem::create_directory(folder);
    for (size_t round = 1; round <= 2; ++round) {
        open->menu_command("download", &id, 1);
        CHECK(dialogs.size() == 1);
        dialogs.back().page->changed("value", folder.c_str());
        dialogs.back().page->apply();
        dialogs.clear();
        run([&] { return host->times("!Downloaded 1, 1 failed") == round; });
        CHECK(host->times("Downloading 1/2…") == round && host->times("Downloading 2/2…") == round);
        std::vector<std::string> files;
        for (const auto& f : std::filesystem::directory_iterator(folder)) {
            files.push_back(f.path().filename());
            CHECK(f.file_size() == 200000);
        }
        CHECK(files.size() == round); // one was there already, and stayed
    }
}

static void test_lyrics() {
    struct shown_text final : luvar::text_sink {
        std::string head;
        struct one { double from; std::string text; };
        std::vector<one> lines;
        void title(const char* t) override { head = t; }
        void add(const luvar::text_line& l) override { lines.push_back({l.from, l.text}); }
    };
    luvar::text_panel::ptr panel;
    for (auto p : luvar::text_panel::enumerate()) panel = p;
    CHECK(panel.is_valid() && panel->get_guid() == core::guids::winUiElementLyrics);
    auto host = fb2k::service_new<window>();
    auto open = panel->open(host);
    const auto look_at = [&] { shown_text out; open->describe(out); return out; };
    SAME(look_at().head, "Nothing playing");
    play("file:///x.flac");
    SAME(look_at().head, "Lyrics are shown for Navidrome tracks");
    server = [](const asked& a) {
        if (has(a.url, "getLyricsBySongId")) return reply{.body = ok(R"("lyricsList":{"structuredLyrics":[{"lang":"en","synced":true,"line":[{"start":1500,"value":"One"},{"start":62000,"value":"Two"}]}]})")};
        return reply{.body = ok(R"("openSubsonicExtensions":[{"name":"songLyrics","versions":[1]}])")};
    };
    core::TrackURI track;
    track.id = "ly1";
    track.title = "Song";
    play(core::buildTrackURI(track));
    SAME(look_at().head, "Loading lyrics…");
    run([&] { return look_at().head != "Loading lyrics…"; });
    const auto text = look_at();
    SAME(text.head, "");
    CHECK(text.lines.size() == 2 && text.lines[0].from == 1.5 && text.lines[1].from == 62 && text.lines[1].text == "Two");
    server = [](const asked&) { return reply{.status = 500}; };
    open->menu_command("refresh");
    SAME(look_at().head, "Loading lyrics…");
    run([&] { return look_at().head != "Loading lyrics…"; });
    CHECK(!look_at().head.empty() && look_at().lines.empty());
    play("");
    SAME(look_at().head, "Nothing playing");
    track.id = "ly2";
    play(core::buildTrackURI(track)); // closed while it loads
    open.release();
    stop_calls();
    play("");
}

static void test_import() {
    const auto bytes = [](const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); };
    const std::string own = "cfg_var.A1B2C3D4-1111-2222-AABB-CCDDEEFF";
    setting_entries windows = {
        {"s" + own + "0101", bytes("https://music.test/")}, {"s" + own + "0103", bytes("made-up-password")},
        {"i" + own + "010B", {1, 0, 0, 0, 0, 0, 0, 0}}, {"iadvconfig.unnamed.A1B2C3D4-1111-2222-AABB-CCDDEEFF0501", {1, 0, 0, 0, 0, 0, 0, 0}},
        {"ifoo_navidrome.prefetch_limit_mb", {0, 4, 0, 0, 0, 0, 0, 0}},
        {"s" + own + "0B02", bytes("/music=Z:\\home\\anna\\Music\r\n/other = D:\\Other Things\\\r\n/more=E:\\x\r\n=/already\n# a=Z:")},
        {"scfg_var.0BADCAFE-1111-2222-AABB-CCDDEEFF0101", bytes("of another component")}, {"icore.networking.proxy", {1}}, {"", {}}};
    std::vector<std::string> left;
    const auto linux_ = from_windows(windows, {{'D', "/mnt/d/"}}, &left);
    CHECK(linux_.size() == 6);
    CHECK(linux_.at("s" + own + "0103") == bytes("made-up-password"));
    const auto& paths = linux_.at("s" + own + "0B02");
    SAME(std::string(paths.begin(), paths.end()), "/music=/home/anna/Music\n/other = /mnt/d/Other Things/\n/more=E:\\x\n=/already\n# a=/");
    CHECK(left == std::vector<std::string>{"/more=E:\\x"});

    // They are the names that the component itself uses
    for (const auto& name : {own + "0101", own + "0103"}) CHECK(settings.contains("s" + name));

    std::vector<uint8_t> stream;
    const auto put = [&](uint8_t group, uint8_t item, const std::string& data) {
        for (const int b : {0xd4, 0xc3, 0xb2, 0xa1, 0x11, 0x11, 0x22, 0x22, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff}) stream.push_back(uint8_t(b));
        stream.insert(stream.end(), {group, item, uint8_t(data.size()), 0, 0, 0});
        stream.insert(stream.end(), data.begin(), data.end());
    };
    put(1, 1, "http://old.test");
    put(1, 0x0b, std::string(1, '\1'));
    put(1, 0x0d, std::string("\x40\1\0\0", 4));
    stream.insert(stream.end(), 16, 9); // of somebody else
    stream.insert(stream.end(), {1, 0, 0, 0, 7});
    put(7, 2, "2048");
    const auto old = from_stream(stream);
    CHECK(old.size() == 4);
    CHECK(old.at("s" + own + "0101") == bytes("http://old.test"));
    CHECK(old.at("i" + own + "010D") == (std::vector<uint8_t>{0x40, 1, 0, 0, 0, 0, 0, 0}));
    CHECK(old.at("ifoo_navidrome.prefetch_limit_mb") == (std::vector<uint8_t>{0, 8, 0, 0, 0, 0, 0, 0}));
    stream.resize(stream.size() - 2); // cut off
    CHECK(from_stream(stream).size() == 3);
    CHECK(from_stream({1, 2, 3}).empty());
}

static void test_library_index() {
    const std::string file = profile + "/library-index-test.tsv";
    const auto uri = [](const std::string& id) { return "navidrome://track/" + id + "?title=" + id; };

    core::LibraryIndex idx;
    idx.setFile(file);
    CHECK(idx.size() == 0 && idx.trackURI("navidrome://host/A/01.flac").empty() && idx.kind("navidrome://host/") == core::LibraryIndex::Kind::None);

    // Siblings around ASCII '/' (47): '-' (45), '.' (46), '/' (47), '0' (48), '_' (95)
    std::vector<std::pair<std::string, std::string>> entries = {
        {"navidrome://host/A_B/Album/01.flac", uri("s5")},
        {"navidrome://host/A/Album/02.flac", uri("s3b")},
        {"navidrome://host/A-B/Album/01.flac", uri("s1")},
        {"navidrome://host/A.flac", uri("s2")},
        {"navidrome://host/A/Album/01.flac", uri("old")},
        {"navidrome://host/A/Album/01.flac", uri("s3a")}, // duplicate key: last wins
        {"navidrome://host/A0/Album/01.flac", uri("s4")},
    };
    idx.replace(entries);
    CHECK(idx.size() == 6);
    SAME(idx.trackURI("navidrome://host/A/Album/01.flac"), uri("s3a"));
    SAME(idx.trackURI("navidrome://host/A.flac"), uri("s2"));
    SAME(idx.trackURI("navidrome://host/missing"), "");
    CHECK(idx.kind("navidrome://host/A/Album/01.flac") == core::LibraryIndex::Kind::Track);
    CHECK(idx.kind("navidrome://host/A") == core::LibraryIndex::Kind::Folder);
    CHECK(idx.kind("navidrome://host/A/") == core::LibraryIndex::Kind::Folder);
    CHECK(idx.kind("navidrome://host/A-") == core::LibraryIndex::Kind::None);
    CHECK(idx.kind("navidrome://host/A.flac") == core::LibraryIndex::Kind::Track);

    using Child = std::pair<std::string, bool>;
    const auto top = idx.children("navidrome://host");
    CHECK(top.size() == 5);
    CHECK(top[0] == Child("navidrome://host/A-B", true));
    CHECK(top[1] == Child("navidrome://host/A.flac", false));
    CHECK(top[2] == Child("navidrome://host/A", true));
    CHECK(top[3] == Child("navidrome://host/A0", true));
    CHECK(top[4] == Child("navidrome://host/A_B", true));

    const auto album = idx.children("navidrome://host/A/Album/");
    CHECK(album.size() == 2 && album[0] == Child("navidrome://host/A/Album/01.flac", false) && album[1] == Child("navidrome://host/A/Album/02.flac", false));

    // Reload from disk
    core::LibraryIndex reloaded;
    reloaded.setFile(file);
    CHECK(reloaded.size() == 6);
    SAME(reloaded.trackURI("navidrome://host/A0/Album/01.flac"), uri("s4"));
    CHECK(reloaded.children("navidrome://host/").size() == 5);

    // Larger library check
    std::vector<core::Song> songs;
    songs.reserve(1000);
    for (int a = 0; a < 25; ++a)
        for (int al = 0; al < 4; ++al)
            for (int tr = 1; tr <= 10; ++tr) {
                core::Song s;
                s.id = "s-" + std::to_string(a) + "-" + std::to_string(al) + "-" + std::to_string(tr);
                s.title = "Track " + std::to_string(tr);
                s.artist = "Artist " + std::to_string(a);
                s.tags.albumArtist = s.artist;
                s.album = "Album " + std::to_string(al);
                s.suffix = "flac";
                s.track = tr;
                s.tags.discNumber = al == 0 && tr > 5 ? 2 : 1;
                if (tr % 2 == 0) s.path = s.artist + "/" + s.album + "/" + std::to_string(tr) + ".flac";
                songs.push_back(std::move(s));
            }
    std::size_t fallbacks = 0;
    const auto direct = core::libraryEntriesDirect("navidrome://host/", songs, core::LibraryPathStyle::Server, &fallbacks);
    CHECK(songs.empty() && direct.size() == 1000 && fallbacks == 500);
    idx.replace(direct);
    CHECK(idx.size() == 1000 && idx.children("navidrome://host/").size() == 25);
    for (const auto& [p, u] : direct) SAME(idx.trackURI(p), u);

    // CRLF and missing trailing newline on disk
    {
        std::ofstream raw(file, std::ios::binary | std::ios::trunc);
        raw << "navidrome://host/X/1.flac\t" << uri("x1") << "\r\nnavidrome://host/Y/2.flac\t" << uri("y2");
    }
    core::LibraryIndex crlf;
    crlf.setFile(file);
    CHECK(crlf.size() == 2);
    SAME(crlf.trackURI("navidrome://host/X/1.flac"), uri("x1"));
    SAME(crlf.trackURI("navidrome://host/Y/2.flac"), uri("y2"));

    // Empty replace removes file
    crlf.replace({});
    CHECK(crlf.size() == 0 && !std::filesystem::exists(file));

    // Unset file fallback
    core::LibraryIndex unset;
    CHECK(unset.trackURI("navidrome://host/X/1.flac").empty());
    unset.replace({{"navidrome://host/M/1.flac", uri("m1")}});
    CHECK(unset.size() == 1);
    SAME(unset.trackURI("navidrome://host/M/1.flac"), uri("m1"));
}

static void test_song_snapshot() {
    const std::string snap = profile + "/songs-test.snapshot";
    const auto makePage = [](int offset, int count) {
        std::string s = R"("searchResult3":{"song":[)";
        for (int i = 0; i < count; ++i) {
            if (i) s += ",";
            const int id = offset + i;
            s += R"({"id":"s)" + std::to_string(id) + R"(","title":"Song )" + std::to_string(id) +
                 R"(","artist":"Art","album":"Alb","suffix":"flac","duration":180})";
        }
        return ok(s + "]}");
    };

    std::atomic<int> searchCalls = 0;
    std::string lastScan = "2026-01-01T00:00:00Z";
    int totalSongs = 1250; // 3 pages of 500 (parallel batch)
    server = [&](const asked& a) {
        if (has(a.url, "getScanStatus"))
            return reply{.body = ok(R"("scanStatus":{"scanning":false,"count":)" + std::to_string(totalSongs) + R"(,"lastScan":")" + lastScan + R"("})")};
        if (has(a.url, "search3")) {
            ++searchCalls;
            const auto pos = a.url.find("songOffset=");
            const int offset = pos == std::string::npos ? 0 : std::atoi(a.url.c_str() + pos + 11);
            const int count = std::max(0, std::min(500, totalSongs - offset));
            return reply{.body = makePage(offset, count)};
        }
        return reply{.body = ok()};
    };

    std::string err;
    bool fromSnapshot = false;
    auto songs = core::libraryCore().getAllSongsCached(snap, false, fromSnapshot, err);
    SAME(err, "");
    CHECK(!fromSnapshot && songs.size() == 1250 && searchCalls == 3);
    SAME(songs.front().id, "s0");
    SAME(songs.back().id, "s1249");

    // Second call with useSnapshot=true reads from disk without hitting search3 or getScanStatus
    searchCalls = 0;
    songs = core::libraryCore().getAllSongsCached(snap, true, fromSnapshot, err);
    SAME(err, "");
    CHECK(fromSnapshot && songs.size() == 1250 && searchCalls == 0);

    // Call with useSnapshot=false still hits snapshot when scanStatus stamp matches
    songs = core::libraryCore().getAllSongsCached(snap, false, fromSnapshot, err);
    SAME(err, "");
    CHECK(!fromSnapshot && songs.size() == 1250 && searchCalls == 0);

    // New server scan invalidates snapshot and fetches fresh pages
    lastScan = "2026-01-02T00:00:00Z";
    totalSongs = 600;
    songs = core::libraryCore().getAllSongsCached(snap, false, fromSnapshot, err);
    SAME(err, "");
    CHECK(!fromSnapshot && songs.size() == 600 && searchCalls == 2);

    // Corrupt / truncated snapshot is rejected cleanly
    {
        std::ofstream bad(snap, std::ios::binary | std::ios::trunc);
        bad << "NDSONGS1\n" << "key\n" << "stamp\n" << "999\n" << "short";
    }
    std::string gotStamp;
    CHECK(!core::streamSongSnapshot(snap, "key", nullptr, gotStamp, [](const std::string&) { return true; }));
}

int main() {
    start();
    test_md5();
    test_requests();
    test_time_limits();
    test_poster();
    test_covers();
    test_order();
    test_language();
    test_library_index();
    test_song_snapshot();
    test_main_page();
    test_other_pages();
    test_prompt();
    test_browser();
    test_download();
    test_lyrics();
    test_import();
    std::string log;
    for (const auto& line : core::dbg::Logger::get().recentLines()) log += line + "\n";
    CHECK(!has(log, "made-up"));
    CHECK(!has(printed, "made-up"));
    stop();
    if (!failures) std::puts("all good");
    std::fflush(stdout);
    std::_Exit(failures ? 1 : 0); // threads of the core may still wait for something, as when a player ends
}
