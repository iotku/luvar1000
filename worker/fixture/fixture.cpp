// A real component with small, predictable DSPs, one per behaviour the bridge must handle,
// a decoder for a trivial file format, and a library of tracks that are elsewhere.
#include <cmath>
#include <fstream>
#include <set>
#include <string>
#include <SDK/foobar2000.h>
#include <SDK/album_art.h>
#include <SDK/album_art_helpers.h>
#include <SDK/component.h>
#include <SDK/config_object.h>
#include <SDK/configStore.h>
#include <SDK/advconfig_impl.h>
#include <SDK/cfg_var.h>
#include <SDK/preferences_page.h>
#include <SDK/filesystem.h>
#include <SDK/input_file_type.h>
#include <SDK/hasher_md5.h>
#include <SDK/input_impl.h>
#include <SDK/completion_notify.h>
#include <SDK/contextmenu.h>
#include <SDK/menu_helpers.h>
#include <SDK/coreversion.h>
#include <SDK/file_info_filter.h>
#include <SDK/http_client.h>
#include <SDK/initquit.h>
#include <SDK/metadb.h>
#include <SDK/metadb_index.h>
#include <SDK/play_callback.h>
#include <SDK/playback_control.h>
#include <SDK/playlist.h>
#include <SDK/popup_message.h>
#include <SDK/threaded_process.h>
#include <SDK/ui_element.h>
#include <SDK/output.h>
#include <SDK/tag_processor.h>
#ifdef _WIN32
#include <SDK/message_loop.h>
#include <SDK/modeless_dialog.h>
#include <SDK/ole_interaction.h>
#include <windows.h>
#include <ole2.h>
#include <commctrl.h>
#else
#include <SDK/timer.h>
#include <SDK/ui.h>
#include <luvar_ui.h>
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

DECLARE_COMPONENT_VERSION("Bridge test fixture", "1", "Test DSPs for the component bridge.");

namespace {

GUID id(unsigned char n) { return {0x9f1c02ad, 0x51b7, 0x4c0e, {0x8d, 0x33, 0x6a, 0x10, 0x5e, 0xc4, 0x77, n}}; }

// What is called differently on Linux, where the same source is compiled, too
#ifdef _WIN32
#define FILES "Z:\\tmp\\"
#define SLASH "\\"
#define PAGE_SHOWN 115
bool asked(const char* name) { return GetEnvironmentVariableA(name, nullptr, 0) != 0; }
std::string environment(const char* name) { char value[MAX_PATH]; const DWORD n = GetEnvironmentVariableA(name, value, MAX_PATH); return n < MAX_PATH ? std::string(value, n) : ""; }
#else
#define FILES "/tmp/"
#define SLASH "/"
#define PAGE_SHOWN 113
bool asked(const char* name) { return std::getenv(name) != nullptr; }
std::string environment(const char* name) { const char* value = std::getenv(name); return value ? value : ""; }
#endif

void sleepFor(int milliseconds) { std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds)); }

struct Base : dsp_impl_base {
    void on_endoftrack(abort_callback&) override {}
    void on_endofplayback(abort_callback&) override {}
    void flush() override {}
    double get_latency() override { return 0; }
    bool need_track_change_mark() override { return false; }
};

struct Gain : Base {
    static GUID g_get_guid() { return id(1); }
    static void g_get_name(pfc::string_base& o) { o = "Fixture: Gain"; }
    bool on_chunk(audio_chunk* c, abort_callback&) override {
        audio_sample* d = c->get_data();
        for (size_t i = 0, n = c->get_sample_count() * c->get_channels(); i < n; ++i) d[i] *= audio_sample(0.5);
        // Must not corrupt the protocol. Once is enough to prove it.
        static bool printed = false;
        if (!printed) { printed = true; puts("components may print to stdout"); fflush(stdout); }
        return true;
    }
};

struct HalfRate : Base {
    size_t phase = 0;
    static GUID g_get_guid() { return id(2); }
    static void g_get_name(pfc::string_base& o) { o = "Fixture: Half Rate"; }
    void flush() override { phase = 0; }
    bool on_chunk(audio_chunk* c, abort_callback&) override {
        audio_sample* d = c->get_data();
        size_t out = 0, ch = c->get_channels();
        for (size_t f = 0; f < c->get_sample_count(); ++f) {
            if (phase++ & 1) continue;
            for (size_t k = 0; k < ch; ++k) d[out * ch + k] = d[f * ch + k];
            ++out;
        }
        c->set_sample_count(out);
        c->set_srate(c->get_srate() / 2);
        return out != 0;
    }
};

// Holds back everything until playback ends, like a look-ahead limiter does with its tail.
struct Hold : Base {
    std::vector<audio_sample> held;
    unsigned rate = 0, channels = 0, mask = 0;
    static GUID g_get_guid() { return id(3); }
    static void g_get_name(pfc::string_base& o) { o = "Fixture: Hold"; }
    void flush() override { held.clear(); }
    double get_latency() override { return rate ? double(held.size() / channels) / rate : 0; }
    bool on_chunk(audio_chunk* c, abort_callback&) override {
        rate = c->get_srate(); channels = c->get_channels(); mask = c->get_channel_config();
        held.insert(held.end(), c->get_data(), c->get_data() + c->get_sample_count() * channels);
        return false;
    }
    void on_endofplayback(abort_callback&) override {
        if (held.empty()) return;
        insert_chunk(held.size())->set_data(held.data(), held.size() / channels, channels, rate, mask);
        held.clear();
    }
};

struct Throws : Base {
    static GUID g_get_guid() { return id(4); }
    static void g_get_name(pfc::string_base& o) { o = "Fixture: Throws"; }
    bool on_chunk(audio_chunk*, abort_callback&) override { throw exception_io_data("fixture failure"); }
};

struct Crashes : Base {
    static GUID g_get_guid() { return id(5); }
    static void g_get_name(pfc::string_base& o) { o = "Fixture: Crashes"; }
#ifdef __GNUC__
    __attribute__((no_sanitize("undefined"))) // which would stop at it before it happens
#endif
    bool on_chunk(audio_chunk*, abort_callback&) override {
#ifdef _WIN32
        if (asked("LUVAR_FIXTURE_LONG")) { // a text for which there is no room
            wchar_t room[4] = L"abc";
            return wcscpy_s(room, 4, L"longer") != 0 && !room[0];
        }
#endif
        if (asked("LUVAR_FIXTURE_ABORT")) std::terminate();
        *(volatile int*)nullptr = 1;
        return true;
    }
};

// Gain stored in the preset. Its dialog applies x0.25 at once, then waits for OK.
struct PresetGain : Base {
    float gain = 1;
    explicit PresetGain(const dsp_preset& p) { if (p.get_data_size() == 4) memcpy(&gain, p.get_data(), 4); }
    static GUID g_get_guid() { return id(6); }
    static void g_get_name(pfc::string_base& o) { o = "Fixture: Preset Gain"; }
    static void make(dsp_preset& p, float g) { p.set_owner(g_get_guid()); p.set_data(&g, 4); }
    static bool g_get_default_preset(dsp_preset& p) { make(p, 1); return true; }
    static bool g_have_config_popup() { return true; }
#ifndef _WIN32
    static service_ptr g_show_config_popup(fb2k::hwnd_t, dsp_preset_edit_callback_v2::ptr cb); // see below
#else
    static void g_show_config_popup(const dsp_preset&, HWND parent, dsp_preset_edit_callback& cb) {
        dsp_preset_impl p;
        if (!dsp_config_manager::get()->core_query_dsp(g_get_guid(), p)) throw exception_io_data("not among the active DSPs");
        HWND slider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | TBS_VERT, 0, 0, 20, 200, parent, nullptr, nullptr, nullptr);
        if (!slider) throw exception_io_data("no slider");
        RECT channel = {};
        SendMessageW(slider, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
        DestroyWindow(slider);
        if (channel.right - channel.left <= channel.bottom - channel.top) throw exception_io_data("the slider's channel is not reported as Windows does");
        HWND list = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 80, 14, parent, nullptr, nullptr, nullptr);
        const LRESULT lines = SendMessageW(list, CB_GETMINVISIBLE, 0, 0); // only the newer controls know this message
        DestroyWindow(list);
        if (lines < 2) throw exception_io_data("drop-down lists would show a single line");
        make(p, 0.25f);
        cb.on_preset_changed(p);
        MessageBoxW(parent, L"Press OK", L"Fixture settings", MB_OK);
    }
#endif
    bool on_chunk(audio_chunk* c, abort_callback&) override {
        audio_sample* d = c->get_data();
        for (size_t i = 0, n = c->get_sample_count() * c->get_channels(); i < n; ++i) d[i] *= gain;
        return true;
    }
};

// Settings of each kind. The page presses OK the first time and Cancel from then on.
cfg_var_modern::cfg_int g_setting(id(110), 0);
cfg_var_legacy::cfg_int_t<int> g_older(id(111), 0), g_olderToo(id(117), 0); // files with these names change them: older3.lvt, too5.lvt
advconfig_checkbox_factory g_advanced("Fixture: Check", id(112), advconfig_entry::guid_branch_decoding, 0, true);
advconfig_string_factory g_text("Fixture: Text", id(114), advconfig_entry::guid_branch_decoding, 1, "some text");
#ifndef _WIN32
advconfig_branch_factory g_branch("Fixture: Branch", id(122), advconfig_entry::guid_branch_decoding, 2);
advconfig_signed_integer_factory g_number("Fixture: Number", "fixture.number", id(123), id(122), 0, 5, -3, 12);
advconfig_radio_factory g_firstChoice("First", id(124), id(122), 1, false), g_secondChoice("Second", id(125), id(122), 2, true);
#endif

bool g_started = false; // the player says so before anything is seen of a component, and some only then know what to show
void needStart() { if (!g_started) throw exception_io_data("the player has not started yet"); }

#ifdef _WIN32
struct Page : preferences_page_v3 {
    struct Instance : preferences_page_instance {
        HWND window;
        explicit Instance(HWND parent) : window(CreateWindowExW(0, WC_STATICW, L"A page", WS_CHILD, 0, 0, 300, 150, parent, nullptr, nullptr, nullptr)) {
            SetTimer(window, 1, 300, [](HWND w, UINT, UINT_PTR t, DWORD) {
                KillTimer(w, t);
                SendMessageW(GetParent(w), WM_COMMAND, g_setting.get() ? IDCANCEL : IDOK, 0);
            });
        }
        t_uint32 get_state() override { return preferences_state::changed | preferences_state::resettable; }
        fb2k::hwnd_t get_wnd() override { return window; }
        void apply() override { g_setting = g_setting.get() + 7; g_older = 9; g_advanced.set(false); }
        void reset() override {}
    };
    const char* get_name() override { return "Fixture page"; }
    GUID get_guid() override { return id(113); }
    GUID get_parent_guid() override { return guid_input; }
    preferences_page_instance::ptr instantiate(fb2k::hwnd_t parent, preferences_page_callback::ptr) override { needStart(); return new service_impl_t<Instance>(HWND(parent)); }
};
preferences_page_factory_t<Page> g_page;

// Below the other one. Counts how often it was the page in sight
int g_belowSeen = 0;
struct PageBelow : preferences_page_v3 {
    struct Instance : preferences_page_instance {
        HWND window;
        explicit Instance(HWND parent) : window(CreateWindowExW(0, WC_STATICW, L"A page below", WS_CHILD, 0, 0, 300, 150, parent, nullptr, nullptr, nullptr)) {
            SetTimer(window, 1, 100, [](HWND w, UINT, UINT_PTR t, DWORD) { KillTimer(w, t); g_belowSeen += IsWindowVisible(w) != 0; });
        }
        t_uint32 get_state() override { return 0; }
        fb2k::hwnd_t get_wnd() override { return window; }
        void apply() override {}
        void reset() override {}
    };
    const char* get_name() override { return "Fixture below"; }
    GUID get_guid() override { return id(115); }
    GUID get_parent_guid() override { return id(113); }
    preferences_page_instance::ptr instantiate(fb2k::hwnd_t parent, preferences_page_callback::ptr) override { needStart(); return new service_impl_t<Instance>(HWND(parent)); }
};
preferences_page_factory_t<PageBelow> g_pageBelow;
#else
int g_belowSeen = 0;
#endif

// Has one of each common control. Applying writes down what they hold
pfc::string8 g_controls = "nothing";
#ifdef _WIN32
struct PageControls : preferences_page_v3 {
    struct Instance : preferences_page_instance {
        HWND window, check, edit, list, slider, upright;
        HWND add(const wchar_t* kind, const wchar_t* text, DWORD style, int y, int height) { return CreateWindowExW(0, kind, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 10, y, 200, height, window, nullptr, nullptr, nullptr); }
        explicit Instance(HWND parent) : window(CreateWindowExW(0, L"FixtureControls", L"", WS_CHILD | WS_VISIBLE, 0, 0, 300, 200, parent, nullptr, nullptr, nullptr)) {
            check = add(L"BUTTON", L"Check", BS_AUTOCHECKBOX, 10, 20);
            edit = add(L"EDIT", L"", ES_AUTOHSCROLL, 40, 20);
            list = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 70, 200);
            for (auto* s : {L"One", L"Two", L"Three"}) SendMessageW(list, CB_ADDSTRING, 0, LPARAM(s));
            SendMessageW(list, CB_SETCURSEL, 0, 0);
            slider = add(TRACKBAR_CLASSW, L"", 0, 100, 30);
            upright = add(TRACKBAR_CLASSW, L"", TBS_VERT, 0, 0);
            SetWindowPos(upright, nullptr, 250, 0, 30, 200, SWP_NOZORDER);
            SendMessageW(upright, TBM_SETRANGE, TRUE, MAKELPARAM(0, 10000));
        }
        t_uint32 get_state() override { return preferences_state::changed; }
        fb2k::hwnd_t get_wnd() override { return window; }
        void apply() override {
            wchar_t text[100] = {};
            GetWindowTextW(edit, text, 100);
            g_controls = pfc::format(SendMessageW(check, BM_GETCHECK, 0, 0) ? 1 : 0, "|", pfc::stringcvt::string_utf8_from_wide(text).get_ptr(), "|", int(SendMessageW(list, CB_GETCURSEL, 0, 0)), "|", int(SendMessageW(slider, TBM_GETPOS, 0, 0)), "|", int(SendMessageW(upright, TBM_GETPOS, 0, 0)));
        }
        void reset() override { SetWindowTextW(edit, L"reset"); }
    };
    const char* get_name() override { return "Fixture controls"; }
    GUID get_guid() override { return id(116); }
    GUID get_parent_guid() override { return guid_tools; }
    preferences_page_instance::ptr instantiate(fb2k::hwnd_t parent, preferences_page_callback::ptr) override {
        WNDCLASSW c = {};
        c.lpfnWndProc = DefWindowProcW;
        c.lpszClassName = L"FixtureControls";
        c.hbrBackground = CreateSolidBrush(RGB(10, 200, 30));
        RegisterClassW(&c);
        return new service_impl_t<Instance>(HWND(parent));
    }
};
preferences_page_factory_t<PageControls> g_pageControls;
#endif

// "LVT1", then u32 rate, channels, frames, subsongs, then s32 interleaved samples per subsong.
class Decoder : public input_stubs {
    file::ptr file_;
    uint32_t rate_ = 0, channels_ = 0, frames_ = 0, subsongs_ = 0, subsong_ = 0, position_ = 0;
    bool ended_ = false; // like real decoders, only decode_initialize gets out of this
    static constexpr uint32_t kHeader = 20, kBlock = 1000;

public:
    static bool g_is_our_content_type(const char*) { return false; }
    static bool g_is_our_path(const char*, const char* ext) { return !pfc::stricmp_ascii(ext, "lvt"); }
    static GUID g_get_guid() { return id(100); }
    static const char* g_get_name() { return "Fixture: Decoder"; }

    void open(file::ptr hint, const char* path, t_input_open_reason why, abort_callback& a) {
        if (why == input_open_info_write) throw exception_tagging_unsupported();
        file_ = hint;
        if (file_.is_empty()) filesystem::g_open_read(file_, path, a);
        char magic[4];
        file_->read_object(magic, 4, a);
        if (strstr(path, "older3.lvt")) g_older = 3;
        if (strstr(path, "too5.lvt")) g_olderToo = 5;
        if (!memcmp(magic, "LVTR", 4)) { // refers to a shared file beside it, like .miniusf
            pfc::string8 shared = path;
            shared.truncate(shared.scan_filename());
            shared += "Shared.LVTLIB";
            try { file_.release(); filesystem::g_open_read(file_, shared, a); }
            catch (std::exception const&) { throw exception_io_data("fixture could not load"); } // hides the reason
            file_->read_object(magic, 4, a);
        }
        if (memcmp(magic, "LVT1", 4)) throw exception_io_unsupported_format();
        for (uint32_t* v : {&rate_, &channels_, &frames_, &subsongs_}) file_->read_lendian_t(*v, a);
        if (!rate_ || !channels_ || channels_ > 8) throw exception_io_data();
    }
    // Uses the player services that real decoders rely on.
    static void checkPlayer(file_info& info) {
        auto& a = fb2k::noAbort;
        info.info_set("md5", hasher_md5::get()->process_single("abc", 3).asString());
        // The fixture imports it from the C++ runtime, as real components do. volatile: not worked out by the compiler
        const metadb_index_hash note = 7;
        const GUID notes = {0x5a7c1e02, 0x31d4, 0x4c55, {0x8f, 0x10, 0x2b, 0x6e, 0x90, 0x44, 0xa1, 0x3c}};
        metadb_index_manager::get()->set_user_data(notes, note, "kept", 4);
        char back[8] = {};
        info.info_set("track_note", metadb_index_manager::get()->get_user_data_here(notes, note, back, sizeof back) == 4 && metadb_index_manager::get()->get_user_data_here(notes, 8, back + 4, 4) == 0 ? back : "wrong");
        volatile double x = 9;
        info.info_set("bessel", pfc::format_float(std::cyl_bessel_i(0.0, x), 0, 9));
        info.info_set("bessel_2.5", pfc::format_float(std::cyl_bessel_i(2.5, x / 3), 0, 9));
        info.info_set_int("output_bits", output_manager_v2::get()->getCoreConfig().m_bitDepth);
        auto track = [](t_uint32 n) { return metadb::get()->handle_create("file://C:\\x.lvt", n); };
        metadb_info_container::ptr none;
        info.info_set("track_handles", track(1) == track(1) && track(1) != track(2) && !track(1)->get_info_ref(none) ? "ok" : "wrong");
        file::ptr f;
        filesystem::g_open_tempmem(f, a);
        const char tag[] = "ID3\x04\0\0\0\0\0\x0FTIT2\0\0\0\x05\0\0\x03Test";
        f->write(tag, sizeof tag - 1, a);
        file_info_impl read;
        tag_processor::read_id3v2(f, read, a);
        info.info_set("id3_title", read.meta_get("title", 0));
        try { tag_processor::read_trailing(f, read, a); } catch (exception_tag_not_found const&) { info.info_set("trailing", "none"); }
    }
    // Numbers start at 1 here, so the worker must not confuse them with positions.
    t_uint32 get_subsong_count() { return subsongs_; }
    t_uint32 get_subsong(t_uint32 i) { return i + 1; }
    t_filestats get_file_stats(abort_callback& a) { return file_->get_stats(a); }
    t_filestats2 get_stats2(uint32_t f, abort_callback& a) { return file_->get_stats2_(f, a); }
    void get_info(t_uint32 subsong, file_info& info, abort_callback&) {
        info.set_length(double(frames_) / rate_);
        info.info_set_int("samplerate", rate_);
        info.info_set_int("channels", channels_);
        info.meta_set("title", pfc::format("\xC3\x9C" "bung ", subsong)); // UTF-8
        info.meta_add("artist", "First");
        info.meta_add("artist", "Second");
        replaygain_info g = replaygain_info_invalid;
        g.m_track_gain = -6.5f;
        info.set_replaygain(g);
        info.info_set("controls", g_controls);
        info.info_set_int("below", g_belowSeen);
        info.info_set("settings", pfc::format(g_setting.get(), " ", g_older.get_value(), " ", g_advanced.get() ? 1 : 0));
        info.info_set_int("older_too", g_olderToo.get_value());
        checkPlayer(info);
    }
    void decode_initialize(t_uint32 subsong, unsigned, abort_callback& a) { subsong_ = subsong - 1; ended_ = false; decode_seek(0, a); }
    bool decode_can_seek() { return true; }
    void decode_seek(double seconds, abort_callback& a) {
        position_ = uint32_t(pfc::min_t<t_uint64>(audio_math::time_to_samples(seconds, rate_), frames_));
        file_->seek(kHeader + (t_filesize(subsong_) * frames_ + position_) * channels_ * 4, a);
    }
    bool decode_run(audio_chunk& chunk, abort_callback& a) {
        const uint32_t n = ended_ ? 0 : pfc::min_t<uint32_t>(kBlock, frames_ - position_);
        if (!n) { ended_ = true; return false; }
        std::vector<int32_t> raw(size_t(n) * channels_);
        file_->read_object(raw.data(), raw.size() * 4, a);
        std::vector<audio_sample> out(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) out[i] = audio_sample(raw[i] / 2147483648.0);
        chunk.set_data(out.data(), n, channels_, rate_);
        position_ += n;
        return true;
    }
    void retag_set_info(t_uint32, const file_info&, abort_callback&) { throw exception_tagging_unsupported(); }
    void retag_commit(abort_callback&) { throw exception_tagging_unsupported(); }
    void remove_tags(abort_callback&) { throw exception_tagging_unsupported(); }
};
input_factory_t<Decoder> g_decoder;
DECLARE_FILE_TYPE("Bridge test files", "*.LVT");

// Tracks that are elsewhere, as those of music servers are. "fixture://web/x": on the web, with a header;
// "fixture://local/x": the file Z:\x (or /x) if it is there, otherwise plainly on the web.
class Redirect : public input_stubs {
    pfc::string8 rest_;
    input_decoder::ptr there_;

public:
    static bool g_is_our_content_type(const char*) { return false; }
    static bool g_is_our_path(const char* path, const char*) { return !pfc::strcmp_partial(path, "fixture://"); }
    static GUID g_get_guid() { return id(101); }
    static const char* g_get_name() { return "Fixture: Redirect"; }
    void open(file::ptr, const char* path, t_input_open_reason, abort_callback&) { rest_ = path + 10; }
    void get_info(file_info& info, abort_callback&) { info.set_length(7); info.meta_set("title", rest_); }
    t_filestats2 get_stats2(uint32_t, abort_callback&) { return filestats2_invalid; }
    void start(file::ptr hint, const char* path, unsigned flags, abort_callback& a) {
        input_entry::g_open_for_decoding(there_, hint, path, a, true);
        there_->initialize(there_->get_subsong(0), flags, a);
        file_info_impl info;
        there_->get_info(there_->get_subsong(0), info, a);
        if (!there_->can_seek()) throw exception_io_data("cannot seek there");
    }
    void decode_initialize(unsigned flags, abort_callback& a) {
        if (rest_.startsWith("local/")) {
            try { return start(nullptr, pfc::format(pfc::string8("file://" FILES).subString(0, strlen("file://" FILES) - 4), rest_.c_str() + 6), flags, a); } catch (exception_io const&) {}
            return start(nullptr, "http://host/plain", flags, a);
        }
        auto request = http_client::get()->create_request("GET");
        request->add_header("X-Key", "abc");
        start(request->run("http://host/stream?id=1", a), "track.flac", flags, a);
    }
    bool decode_run(audio_chunk& c, abort_callback& a) { return there_->run(c, a); }
    void decode_seek(double s, abort_callback& a) { there_->seek(s, a); }
    bool decode_can_seek() { return there_->can_seek(); }
    void retag(const file_info&, abort_callback&) { throw exception_tagging_unsupported(); }
    void remove_tags(abort_callback&) { throw exception_tagging_unsupported(); }
};
input_singletrack_factory_t<Redirect, input_entry::flag_redirect> g_redirect;

// Their covers: the bytes are the rest of the address
class Cover : public album_art_extractor_instance {
    std::string rest_;

public:
    explicit Cover(const char* rest) : rest_(rest) {}
    album_art_data_ptr query(const GUID& what, abort_callback& a) override {
        if (what != album_art_ids::cover_front || rest_.rfind("none", 0) == 0) throw exception_album_art_not_found();
        if (rest_.rfind("slow", 0) == 0) { a.sleep(60); a.check(); }
        if (rest_.rfind("broken", 0) == 0) throw exception_io_data("broken");
        return album_art_data_impl::g_create(rest_.data(), rest_.size());
    }
};
class Covers : public album_art_extractor_v2 {
public:
    bool is_our_path(const char* path, const char*) override { return !pfc::strcmp_partial(path, "fixture://"); }
    album_art_extractor_instance_ptr open(file_ptr, const char* path, abort_callback&) override { return fb2k::service_new<Cover>(path + 10); }
    GUID get_guid() override { return id(101); }
};
service_factory_single_t<Covers> g_covers;

// A library that is shown in a window, and there does what a user might: plays two of its tracks in a new
// playlist, seeks, works in the background, and closes. Each step has a reason to wait.
class Init : public initquit {
#ifdef _WIN32
    // As MilkDrop does: what came along is moved on the first start, and then read. What it read goes into a file of this process
    static void move(const std::string& to) {
        wchar_t dll[MAX_PATH] = {};
        GetModuleFileNameW(core_api::get_my_instance(), dll, MAX_PATH - 1);
        const std::wstring folder = std::wstring(dll).substr(0, std::wstring(dll).rfind(L'\\')) + L"\\data", from = folder + L"\\moved.txt";
        if (GetFileAttributesW(from.c_str()) != INVALID_FILE_ATTRIBUTES) {
            {
                std::ofstream out(to);
                sleepFor(700);
                out << "whole";
            }
            sleepFor(700);
            DeleteFileW(from.c_str());
            RemoveDirectoryW(folder.c_str());
        }
        std::string read;
        std::ifstream(to) >> read;
        std::ofstream(to + "." + std::to_string(GetCurrentProcessId())) << (read.empty() ? "nothing" : read);
    }
#endif
    void on_init() override {
        g_started = true;
#ifdef _WIN32
        if (asked("LUVAR_FIXTURE_MOVE")) move(environment("LUVAR_FIXTURE_MOVE"));
#endif
        if (!asked("LUVAR_FIXTURE_END")) return; // a file that a task writes after it was asked to stop
        fb2k::splitTask([to = environment("LUVAR_FIXTURE_END")] {
            while (!fb2k::mainAborter().is_aborting()) sleepFor(5);
            sleepFor(asked("LUVAR_FIXTURE_HANG") ? 1000000 : 200);
            std::ofstream(to) << "finished";
        });
    }
};
initquit_factory_t<Init> g_init;

// A server's music as a folder: "fixture://<any name>/". 1500 files in two folders, one of them within the other
class Shelf : public filesystem_v3 {
    static bool isFolder(const char* path) { return pfc::string_extension(path).length() == 0; }
    static t_filestats2 stats(const char* path) {
        t_filestats2 s;
        if (isFolder(path)) s.set_folder(); else { s.set_file(); s.m_size = 5; }
        return s;
    }

public:
    bool is_our_path(const char* path) override { return !pfc::strcmp_partial(path, "fixture://"); }
    bool get_canonical_path(const char* path, pfc::string_base& out) override { if (!is_our_path(path)) return false; out = path; return true; }
    bool get_display_path(const char* path, pfc::string_base& out) override { out = path; return true; }
    bool supports_content_types() override { return false; }
    bool is_remote(const char*) override { return true; }
    char pathSeparator() override { return '/'; }
    bool relative_path_create(const char*, const char*, pfc::string_base&) override { return false; }
    bool relative_path_parse(const char*, const char*, pfc::string_base&) override { return false; }
    void remove(const char*, abort_callback&) override { throw exception_io_denied(); }
    void move(const char*, const char*, abort_callback&) override { throw exception_io_denied(); }
    void move_overwrite(const char*, const char*, abort_callback&) override { throw exception_io_denied(); }
    void create_directory(const char*, abort_callback&) override { throw exception_io_denied(); }
    void make_directory(const char*, abort_callback&, bool*) override { throw exception_io_denied(); }
    void open(file::ptr&, const char*, t_open_mode, abort_callback&) override { throw exception_io_not_found(); }
    t_filestats2 get_stats2(const char* path, uint32_t, abort_callback&) override { return stats(path); }
    void list_directory_v3(const char* path, directory_callback_v3& out, unsigned, abort_callback& a) override {
        const pfc::string8 at = path;
        if (at.contains("closed")) throw exception_io_data("the server is closed");
        const bool inner = at.contains("More");
        for (int i = 0; i < (inner ? 1499 : 1); ++i) {
            const pfc::string8 file = pfc::format(at, "/", i + 1, ".mp3");
            if (!out.on_entry(this, file, stats(file), a)) return;
        }
        const pfc::string8 more = at + "/More";
        if (!inner) out.on_entry(this, more, stats(more), a);
    }
};
service_factory_single_t<Shelf> g_shelf;

// Writes down what it hears of playback, in the folder for such files
class Listener : public play_callback_static {
    double last_ = -1;
    static void note(const char* what) {
        std::ofstream(filesystem::g_get_native_path(core_api::pathInProfile("heard.txt")).c_str(), std::ios::app) << what << "\n";
    }
public:
    unsigned get_flags() override { return flag_on_playback_all; }
    void on_playback_starting(play_control::t_track_command, bool) override { note("starting"); }
    void on_playback_new_track(metadb_handle_ptr t) override {
        file_info_impl info;
        const bool known = t->get_info(info);
        last_ = -1;
        note(pfc::format("new ", t->get_path(), "|", known && info.meta_get_count_by_name("title") ? info.meta_get("title", 0) : "?", "|", int(t->get_length() + 0.5)));
        if (library_manager::ptr l; library_manager::tryGet(l) && l->is_item_in_library(t)) {
            pfc::string8 place;
            note(pfc::format("in the library: ", l->get_relative_path(t, place) ? place.c_str() : "?"));
        }
    }
    void on_playback_stop(play_control::t_stop_reason) override { note("stop"); }
    void on_playback_seek(double t) override { note(pfc::format("seek ", int(t + 0.5))); }
    void on_playback_pause(bool on) override { note(on ? "pause" : "go on"); }
    void on_playback_edited(metadb_handle_ptr) override {}
    void on_playback_dynamic_info(const file_info&) override {}
    void on_playback_dynamic_info_track(const file_info& info) override { note(pfc::format("song ", info.meta_get("title", 0))); }
    void on_playback_time(double t) override { if (last_ < 5 && t >= 5) note("half"); last_ = t; }
    void on_volume_change(float) override {}
};
play_callback_static_factory_t<Listener> g_listener;

// Whether titles can be formatted, also with fields of our own
bool formats(const metadb_handle_ptr& track) {
    struct Hook : titleformat_hook {
        bool process_field(titleformat_text_out* out, const char* name, t_size length, bool& found) override {
            if (pfc::stricmp_ascii_ex(name, length, "own", SIZE_MAX)) return found = false;
            out->write(titleformat_inputtypes::unknown, "mine");
            return found = true;
        }
        bool process_function(titleformat_text_out*, const char*, t_size, titleformat_hook_function_params*, bool& found) override { return found = false; }
    } hook;
    titleformat_object::ptr script;
    titleformat_compiler::get()->compile_force(script, "%own%|$upper(%title%)|%length%[|%artist%]|%isplaying%");
    pfc::string8 out, played;
    track->format_title(&hook, out, script, nullptr);
    if (!playback_control::get()->is_playing()) return out == "mine|TITLE OF FIXTURE://WEB/A|0:07|?";
    playback_control::get()->playback_format_title(&hook, played, script, nullptr, playback_control::display_level_all);
    return out == "mine|PLAYED|0:07|Someone|?" && played == "mine|PLAYED|0:07|Someone|1";
}

// Whether components look for updates by themselves only if the user wants that
bool updatesAreOff() {
    const auto store = fb2k::configStore::get();
    const char* const name = "santiagorod92.updates.auto";
    if (store->getConfigBool(name, true) || !store->getConfigBool("fixture.not_set", true)) return false;
    store->setConfigBool(name, true);
    const bool kept = store->getConfigBool(name, true);
    store->deleteConfigBool(name);
    return kept;
}

// Whether there are settings of the player and, though always empty, covers
bool asks() {
    using Settings = standard_config_objects;
    auto& a = fb2k::noAbort;
    if (!updatesAreOff()) return false;
    if (config_object::g_get_data_bool_simple(Settings::bool_ui_always_on_top, true) || !config_object::g_get_data_bool_simple(Settings::bool_remember_window_positions, false)) return false;
    config_object::g_set_data_bool(Settings::bool_ui_always_on_top, true);
    if (!config_object::g_get_data_bool_simple(Settings::bool_ui_always_on_top, false)) return false;
    config_object::g_set_data_bool(Settings::bool_ui_always_on_top, false);
    if (now_playing_album_art_notify_manager::get()->current().is_valid()) return false;
#ifdef _WIN32
    modeless_dialog_manager::g_add(GetDesktopWindow());
    modeless_dialog_manager::g_remove(GetDesktopWindow());
#endif
    if (!ui_control::get()->is_visible()) return false;
    metadb_handle_list none;
    pfc::list_t<GUID> kinds;
    kinds.add_item(album_art_ids::cover_front);
    try { album_art_manager_v2::get()->open(none, kinds, a)->query(album_art_ids::cover_front, a); return false; } catch (const exception_album_art_not_found&) { return true; }
}

// Whether files of our own can be kept in the profile and nowhere else, also by plain Windows paths
bool keepsFiles() {
    try {
        auto& a = fb2k::noAbort;
        const pfc::string8 folder = core_api::pathInProfile("own"), plain = filesystem::g_get_native_path(folder);
#ifdef _WIN32
        if (plain[1] != ':') return false;
#endif
        if (!filesystem::g_is_valid_directory(FILES, a)) return false;
        auto fs = filesystem::get(plain);
        fs->make_directory(core_api::get_profile_path(), a); // which is there
        if (!fs->directory_exists(plain, a)) fs->make_directory(plain, a);
        const pfc::string8 one = pfc::format(plain, SLASH "one.txt"), two = pfc::format(folder, SLASH "two.txt");
        { file::ptr f; filesystem::g_open_write_new(f, one, a); f->write("12345", 5, a); f->resize(3, a); }
        fs->move_overwrite(one, two, a);
        pfc::string8 passing; // some write there first
        uGetTempPath(passing);
        passing.add_filename("");
        const pfc::string8 three = pfc::format(passing, "luvar-three.txt");
        { file::ptr f; filesystem::g_open_write_new(f, three, a); f->write("123", 3, a); }
        fs->move_overwrite(three, two, a);
        if (filesystem::g_exists(three, a)) return false;
        { file::ptr f; filesystem::g_open_read(f, two, a); if (f->get_size(a) != 3) return false; }
        if (filesystem::g_exists(one, a)) return false;
        fs->remove(two, a);
        fs->remove(folder, a);
        if (filesystem::g_exists(folder, a)) return false;
        #ifdef _WIN32 // where the temporary folder is another one
        for (const char* other : {"Z:\\tmp\\luvar-not-allowed", "file://Z:\\tmp\\luvar-not-allowed"}) {
#else
        for (const char* other : {"/luvar-not-allowed", "file:///luvar-not-allowed"}) {
#endif
            try { file::ptr f; filesystem::g_open_write_new(f, other, a); return false; } catch (const exception_io_denied&) {}
        }
        try { file::ptr f; filesystem::g_open_write_new(f, pfc::format(core_api::get_profile_path(), SLASH ".." SLASH "luvar-not-allowed"), a); return false; } catch (const exception_io_denied&) {}
        return true;
    } catch (const std::exception& e) { console::error(e.what()); return false; }
}

#ifdef _WIN32
class Library : public ui_element_instance {
    HWND window_;
#else
class Library : public luvar::tree_instance {
    const luvar::tree_host::ptr window_;
    fb2k::objRef timer_;
    std::string selected_;
    static bool drags() { return true; }
    static bool walks() { return true; }
    static bool writes() { return true; }
#endif
    int step_ = 0;
    static Library*& current() { static Library* l = nullptr; return l; }

    struct Work : threaded_process_callback {
        int ran = 0;
        void run(threaded_process_status& status, abort_callback&) override { status.set_item("something"); status.set_progress(1, 2); sleepFor(50); ran = 1; }
        void on_done(ctx_t, bool aborted) override {
            auto lists = playlist_manager::get();
            // Commands of menus by their ids: the player's own, one of ours, and one that nobody has
            if (!standard_commands::main_titleformat_help() || !menu_helpers::test_command_context(id(111)) || standard_commands::run_main(id(250)) || menu_helpers::test_command_context(id(250))) return;
            ui_control::get()->show_preferences(id(PAGE_SHOWN));
            if (!drags() || !walks()) return;
            if (ran && !aborted) lists->playlist_rename(lists->get_active_playlist(), "Worked", SIZE_MAX);
#ifdef _WIN32
            PostMessageW(GetAncestor(current()->window_, GA_ROOT), WM_CLOSE, 0, 0);
#else
            current()->window_->close();
#endif
        }
    };
#ifdef _WIN32
    struct Letting : IDropSource { // go at the second look, or giving up
        const bool gives_up;
        int looks = 0;
        explicit Letting(bool up) : gives_up(up) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
            *out = id == IID_IUnknown || id == IID_IDropSource ? this : nullptr;
            return *out ? S_OK : E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
        ULONG STDMETHODCALLTYPE Release() override { return 1; }
        HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL, DWORD) override { return ++looks < 2 ? S_OK : gives_up ? DRAGDROP_S_CANCEL : DRAGDROP_S_DROP; }
        HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
    };
    // Asks a large tree about each of its rows, as some do at every click
    static bool walks() {
        constexpr int kRows = 20000;
        const HWND tree = CreateWindowExW(0, WC_TREEVIEWW, L"", 0, 0, 0, 100, 100, nullptr, nullptr, nullptr, nullptr);
        SendMessageW(tree, WM_SETREDRAW, FALSE, 0);
        TVINSERTSTRUCTW row = {TVI_ROOT, TVI_LAST};
        row.item.mask = TVIF_PARAM;
        for (; row.item.lParam < kRows; ++row.item.lParam) if (!TreeView_InsertItem(tree, &row)) return false;
        const HTREEITEM first = TreeView_GetRoot(tree);
        TreeView_DeleteItem(tree, TreeView_GetNextSibling(tree, first));
        const ULONGLONG begun = GetTickCount64();
        int rows = 0;
        for (HTREEITEM i = first; i; i = TreeView_GetNextVisible(tree, i)) {
            TVITEMW about = {TVIF_PARAM, i};
            if (!TreeView_GetItem(tree, &about) || about.lParam != (rows ? rows + 1 : 0)) return false;
            ++rows;
        }
        const ULONGLONG took = GetTickCount64() - begun;
        printf("fixture walked %d rows in %d ms\n", rows, int(took));
        DestroyWindow(tree);
        return rows == kRows - 1 && took < 3000;
    }
    // Tracks are dragged to where no window of Windows takes them, once until that is given up
    static bool drags() {
        metadb_handle_list tracks, back;
        tracks += metadb::get()->handle_create("fixture://web/a", 0);
        tracks += metadb::get()->handle_create("file://Z:\\tmp\\b.lvt", 0);
        const auto ole = ole_interaction_v2::get();
        const auto data = ole_interaction::get()->create_dataobject(tracks); // which the newer one hides
        DWORD effect = 0;
        bool native = false;
        if (ole->check_dataobject(data, effect, native) != S_OK || !native || ole->parse_dataobject_immediate(data, back) != S_OK || back.get_count() != 2 || back[1] != tracks[1]) return false;
        if (ole->check_dataobject_playlists(data) == S_OK) return false;
        playlist_dataobject_desc_impl lists, again;
        lists.set_entry_count(1);
        lists.set_entry_name(0, "Named");
        lists.set_entry_content(0, tracks);
        pfc::string8 name;
        if (ole->parse_dataobject_playlists(ole->create_dataobject(static_cast<const playlist_dataobject_desc_v2&>(lists)), static_cast<playlist_dataobject_desc_v2&>(again)) != S_OK) return false;
        again.get_entry_name(0, name);
        if (again.get_entry_count() != 1 || name != "Named") return false;
        Letting never(true), go(false);
        if (DoDragDrop(data.get_ptr(), &never, DROPEFFECT_COPY, &effect) != DRAGDROP_S_CANCEL) return false;
        return DoDragDrop(data.get_ptr(), &go, DROPEFFECT_COPY | DROPEFFECT_MOVE, &effect) == DRAGDROP_S_DROP && effect == DROPEFFECT_COPY;
    }
    // Japanese is no box where the system has a font for it
    static bool writes() {
        const HDC dc = CreateCompatibleDC(nullptr);
        LOGFONTW any = {};
        any.lfCharSet = SHIFTJIS_CHARSET;
        bool there = false;
        EnumFontFamiliesExW(dc, &any, [](const LOGFONTW*, const TEXTMETRICW*, DWORD type, LPARAM to) { if (type != RASTER_FONTTYPE) *reinterpret_cast<bool*>(to) = true; return 1; }, LPARAM(&there), 0);
        const HFONT font = CreateFontW(-24, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");
        SelectObject(dc, font);
        const auto draw = [&](wchar_t c) {
            BITMAPINFO info = {};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), 40, -40, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            void* pixels = nullptr;
            const HBITMAP b = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            const HGDIOBJ before = SelectObject(dc, b);
            TextOutW(dc, 2, 2, &c, 1);
            GdiFlush();
            std::vector<uint32_t> out(static_cast<uint32_t*>(pixels), static_cast<uint32_t*>(pixels) + 1600);
            SelectObject(dc, before);
            DeleteObject(b);
            return out;
        };
        const bool good = !there || draw(0x3042) != draw(0xE123); // which no font has
        fprintf(stderr, "fixture: %s\n", there ? good ? "Japanese is shown" : "Japanese is boxes" : "no Japanese font to test");
        DeleteDC(dc);
        DeleteObject(font);
        return good;
    }
#endif
    void next() {
        auto lists = playlist_manager::get();
        auto player = playback_control::get();
        pfc::string8 name;
        if (step_ == 0) {
            if (!g_started || lists->get_playlist_count() != 2) return;
            // One entry is ours, the other one a file
            metadb_handle_list items;
            lists->playlist_get_all_items(1, items);
            lists->playlist_get_name(1, name);
            if (name != "Second" || lists->playlist_get_item_count(1) != 2 || items.get_count() != 1 || strcmp(items[0]->get_path(), "fixture://old")) return;
            if (!*core_version_info::g_get_version_string()) return;
            metadb_handle_list tracks;
            auto hints = metadb_io_v2::get()->create_hint_list();
            for (const char* path : {"fixture://web/a", "file://" FILES "b.lvt"}) {
                tracks += metadb::get()->handle_create(path, 0);
                file_info_impl info;
                info.set_length(7);
                info.meta_set("title", pfc::format("Title of ", path));
                hints->add_hint(tracks[tracks.get_count() - 1], info, filestats_invalid, true);
            }
            hints->on_done();
            file_info_impl back;
            if (!tracks[0]->get_info(back) || strcmp(back.meta_get("title", 0), "Title of fixture://web/a")) return;
            file_info_impl noted_info; // looked at in the next step, without a handle in between
            noted_info.meta_set("title", "Remembered");
            metadb_io_v2::get()->hint_async(metadb::get()->handle_create("fixture://noted", 0), noted_info, filestats_invalid, true);
            if (!formats(tracks[0]) || !keepsFiles() || !asks() || !writes()) return;
            const t_size list = lists->create_playlist("Old", SIZE_MAX, SIZE_MAX);
            playlist_manager_v6::ptr newest; // MilkDrop asks for this one when it is loaded
            if (!(newest &= lists)) return;
            int noted = 0;
            newest->playlist_set_property_int(list, id(1), 42);
            if (!newest->playlist_get_property_int(list, id(1), noted) || noted != 42 || newest->playlist_have_property(1, id(1)) || !newest->playlist_remove_property(list, id(1)) || newest->playlist_have_property(list, id(1))) return;
            if (newest->find_playlist_by_guid(newest->playlist_get_guid(list)) != list || newest->find_playlist_by_guid(id(1)) != SIZE_MAX) return;
            lists->playlist_add_items(list, tracks, pfc::bit_array_false());
            lists->playlist_clear(list);
            lists->playlist_add_items(list, tracks, pfc::bit_array_false());
            lists->playlist_rename(list, "New", SIZE_MAX);
            lists->set_active_playlist(list);
            lists->set_playing_playlist(list);
            lists->playlist_set_focus_item(list, 1);
            if (lists->playlist_get_item_count(list) != 2 || !lists->playlist_execute_default_action(list, 1)) return;
        } else if (step_ == 1) {
            if (!player->is_playing() || !player->playback_can_seek()) return;
            t_size list = 0, index = 0;
            metadb_handle_ptr now;
            file_info_impl noted;
            if (!metadb::get()->handle_create("fixture://noted", 0)->get_info(noted) || strcmp(noted.meta_get("title", 0), "Remembered")) return;
            if (!lists->get_playing_item_location(&list, &index) || list != 2 || index != 1 || !player->get_now_playing(now) || !formats(now)) return;
            player->playback_seek(3);
            popup_message_v3::query_t question;
            question.title = "Fixture question"; question.msg = "Sure?"; question.buttons = popup_message_v3::buttonOK;
            question.reply = fb2k::makeCompletionNotify([](unsigned) { threaded_process::g_run_modeless(new service_impl_t<Work>(), threaded_process::flag_show_progress | threaded_process::flag_show_abort, core_api::get_main_window(), "Fixture work"); });
#ifdef _WIN32
            SetTimer(window_, 2, 300, [](HWND w, UINT, UINT_PTR, DWORD) {
                if (HWND box = FindWindowW(nullptr, L"Fixture question")) { KillTimer(w, 2); PostMessageW(box, WM_COMMAND, IDOK, 0); }
            });
#endif
            popup_message_v3::get()->show_query(question);
        } else return;
        ++step_;
    }

#ifdef _WIN32
public:
    explicit Library(HWND parent) : window_(CreateWindowExW(0, WC_STATICW, L"A library", WS_CHILD, 0, 0, 300, 150, parent, nullptr, nullptr, nullptr)) {
        current() = this;
        SetTimer(window_, 1, 50, [](HWND, UINT, UINT_PTR, DWORD) { if (current()) current()->next(); });
    }
    ~Library() { current() = nullptr; }
    fb2k::hwnd_t get_wnd() override { return window_; }
    void set_configuration(ui_element_config::ptr) override {}
    ui_element_config::ptr get_configuration() override { return ui_element_config::g_create(id(102), "x", 1); }
    GUID get_guid() override { return id(102); }
    GUID get_subclass() override { return ui_element_subclass_media_library_viewers; }
    void notify(const GUID&, t_size, const void*, t_size) override {}
};
class LibraryElement : public ui_element {
public:
    GUID get_guid() override { return id(102); }
    GUID get_subclass() override { return ui_element_subclass_media_library_viewers; }
    void get_name(pfc::string_base& out) override { out = "Fixture library"; }
    ui_element_instance_ptr instantiate(fb2k::hwnd_t parent, ui_element_config::ptr, ui_element_instance_callback_ptr) override { return new service_impl_t<Library>(HWND(parent)); }
    ui_element_config::ptr get_default_configuration() override { return ui_element_config::g_create_empty(id(102)); }
    ui_element_children_enumerator_ptr enumerate_children(ui_element_config::ptr) override { return nullptr; }
};
service_factory_single_t<LibraryElement> g_library;
#else
public: // What is in it says who asks: "abort" waits until it is given up, "throw" is not there, and "tracks" has two
    explicit Library(luvar::tree_host::ptr host) : window_(host) {
        current() = this;
        timer_ = fb2k::timerManager::get()->addTimer(0.05, fb2k::makeCompletionNotify([](unsigned) { if (current()) current()->next(); }));
    }
    ~Library() { current() = nullptr; if (!core_api::is_main_thread()) std::terminate(); }
    void get_rows(const char* below, const char* search, luvar::row_sink& to, abort_callback& abort) override {
        if (core_api::is_main_thread()) std::terminate();
        const std::string at = below;
        if (at == "abort") { abort.sleep(60); return; }
        if (at == "throw") throw exception_io_data("the server is closed");
        for (const char* name : {"abort", "throw", "tracks"}) {
            if (!at.empty() || !strstr(name, search)) continue;
            luvar::row r;
            r.id = r.text = name;
            r.detail = "detail";
            r.picture = name;
            r.flags = luvar::row_opens | (strcmp(name, "tracks") ? 0u : uint32_t(luvar::row_plays));
            to.add(r);
        }
    }
    void get_tracks(const char* const* ids, size_t count, metadb_handle_list_ref out, abort_callback& abort) override {
        for (size_t i = 0; i < count; ++i) {
            if (!strcmp(ids[i], "abort")) abort.sleep(60);
            out += metadb::get()->handle_create("fixture://web/a", 0);
            out += metadb::get()->handle_create("file://" FILES "b.lvt", 0);
        }
    }
    album_art_data::ptr get_picture(const char* picture, uint32_t pixels, abort_callback&) override {
        if (!strcmp(picture, "throw")) return nullptr;
        const std::string data = std::string(picture) + std::to_string(pixels);
        return album_art_data_impl::g_create(data.data(), data.size());
    }
    void get_menu(const char* const* ids, size_t count, luvar::menu_sink& to) override {
        to.add("first", count ? ids[0] : "nothing", luvar::menu_checked);
        to.begin("More");
        to.add("second", selected_.c_str());
        to.end();
        to.add("", "", luvar::menu_separator);
        to.add("fails", "Fails", 0);
    }
    void menu_command(const char* command, const char* const*, size_t) override {
        if (!strcmp(command, "fails")) throw exception_io_data("this fails");
        window_->status("Done <that>", true);
        window_->refresh_row(command);
    }
    void selected(const char* const* ids, size_t count) override { selected_ = count ? ids[count - 1] : ""; }
};
struct LibraryTree : luvar::tree {
    const char* get_name() override { return "Fixture library"; }
    GUID get_guid() override { return id(102); }
    luvar::tree_instance::ptr open(luvar::tree_host::ptr host) override { return fb2k::service_new<Library>(host); }
};
service_factory_single_t<LibraryTree> g_library;

// A page with one of each kind of control. It says what it was told of
struct Page : luvar::page {
    struct Instance : luvar::page_instance {
        const luvar::window_host::ptr host;
        pfc::string8 heard = "nothing";
        bool changes = false;
        explicit Instance(luvar::window_host::ptr h) : host(h) {}
        void describe(luvar::control_sink& to) override {
            static const char* const options[] = {"One", "Two"};
            static const char* const cells[] = {"a", "b", "c", "d", "e", "f"};
            static const bool checks[] = {true, false, true};
            for (uint32_t kind = uint32_t(luvar::control_kind::group); kind <= uint32_t(luvar::control_kind::table); ++kind) {
                luvar::control c;
                const std::string name = "control " + std::to_string(kind);
                c.kind = luvar::control_kind(kind);
                c.id = c.label = name.c_str();
                c.value = c.kind == luvar::control_kind::status ? heard.c_str() : "1";
                c.help = "help";
                c.suffix = "MB";
                c.most = 10;
                if (c.kind == luvar::control_kind::choice || c.kind == luvar::control_kind::table) { c.options = options; c.option_count = 2; }
                if (c.kind == luvar::control_kind::table) { c.cells = cells; c.row_count = 3; c.checked_rows = checks; c.flags = luvar::control_checks | luvar::control_edits; }
                to.add(c);
            }
        }
        void hear(const pfc::string8& what) { heard = what; changes = true; }
        void changed(const char* id, const char* value) override { hear(pfc::format("changed ", id, " ", value)); }
        void pressed(const char* id) override {
            hear(pfc::format("pressed ", id));
            luvar::player_windows::get()->show(::id(102));
            fb2k::splitTask([h = host] { for (int i = 0; i < 100; ++i) h->refresh(); }); // once for several
        }
        void checked(const char* id, size_t row, bool on) override { hear(pfc::format("checked ", id, " ", row, on ? " on" : " off")); }
        void edited(const char* id, size_t row, size_t column, const char* value) override { hear(pfc::format("edited ", id, " ", row, " ", column, " ", value)); }
        bool has_changes() override { return changes; }
        void apply() override {
            if (heard.contains("refuse")) throw exception_io_data("not like this");
            changes = false;
            g_setting = g_setting.get() + 7;
            g_older = 9;
            g_advanced.set(false);
        }
        void reset() override { hear("reset"); }
    };
    const char* get_name() override { return "Fixture page"; }
    GUID get_guid() override { return id(113); }
    GUID get_parent_guid() override { return preferences_page::guid_input; }
    luvar::page_instance::ptr open(luvar::window_host::ptr host) override { needStart(); return fb2k::service_new<Instance>(host); }
};
service_factory_single_t<Page> g_page;

// Says what plays
struct Lyrics : luvar::text_panel {
    struct Instance : luvar::text_instance, play_callback_impl_base {
        const luvar::window_host::ptr host;
        std::string title = "nothing";
        explicit Instance(luvar::window_host::ptr h) : play_callback_impl_base(flag_on_playback_new_track), host(h) {}
        void on_playback_new_track(metadb_handle_ptr t) override { title = t->get_path(); host->refresh(); }
        void describe(luvar::text_sink& to) override {
            metadb_handle_ptr now; // asked for anew, as components do that only keep what they show
            file_info_impl info;
            const bool tagged = playback_control::get()->get_now_playing(now) && now->get_info(info) && info.meta_exists("title");
            to.title(tagged ? (title + ": " + info.meta_get("title", 0)).c_str() : title.c_str());
            for (int i = 0; i < 2; ++i) { luvar::text_line l; l.from = i - 1; l.text = i ? "second" : "first"; l.below = "below"; to.add(l); }
        }
        void get_menu(luvar::menu_sink& to) override { to.add("close", "Close"); }
        void menu_command(const char* command) override {
            if (strcmp(command, "entries")) return host->close();
            metadb_handle_list all; // of the first playlist
            playlist_manager::get()->playlist_get_all_items(0, all);
            title.clear();
            for (size_t i = 0; i < all.get_count(); ++i) title += std::string(all[i]->get_path()) + ";";
            host->refresh();
        }
    };
    const char* get_name() override { return "Fixture lyrics"; }
    GUID get_guid() override { return id(120); }
    luvar::text_instance::ptr open(luvar::window_host::ptr host) override { return fb2k::service_new<Instance>(host); }
};
service_factory_single_t<Lyrics> g_lyrics;

// Opens a window as visualisations do, and switches the first DSP off, or on again
struct Switch : mainmenu_commands {
    dsp_chain_config_impl before;
    t_uint32 get_command_count() override { return 1; }
    GUID get_command(t_uint32) override { return id(121); }
    void get_name(t_uint32, pfc::string_base& out) override { out = "Fixture switch"; }
    bool get_description(t_uint32, pfc::string_base&) override { return false; }
    GUID get_parent() override { return mainmenu_groups::view_visualisations; }
    void execute(t_uint32, service_ptr_t<service_base>) override {
        const auto manager = dsp_config_manager::get();
        dsp_chain_config_impl now;
        manager->get_core_settings(now);
        if (now.get_count() < 2) return manager->set_core_settings(before);
        before.copy(now);
        now.remove_item(0);
        manager->set_core_settings(now);
    }
};
mainmenu_commands_factory_t<Switch> g_switch;

// Writes down what is in the library, and what it hears of it from then on
struct AsksLibrary : mainmenu_commands {
    static void note(const std::string& what) { std::ofstream(environment("LUVAR_FIXTURE_LIBRARY"), std::ios::app) << what << "\n"; }
    static std::string names(metadb_handle_list_cref tracks) { // in order, as far as they are few
        std::set<std::string> all;
        for (size_t i = 0; i < tracks.get_count() && i < 5; ++i) { const auto info = tracks[i]->get_info_ref(); all.insert(info.is_valid() && info->info().meta_get("title", 0) ? info->info().meta_get("title", 0) : "?"); }
        std::string out = std::to_string(tracks.get_count());
        for (auto& n : all) out += " " + n;
        return out;
    }
    struct Hears : library_callback_v2_dynamic {
        void on_items_added(metadb_handle_list_cref t) override { note("added " + names(t)); }
        void on_items_removed(metadb_handle_list_cref t) override { note("removed " + names(t)); }
        void on_items_modified_v2(metadb_handle_list_cref t, metadb_io_callback_v2_data& data) override { note("modified " + names(t) + (data.get(0).info.is_valid() ? "" : " without tags")); }
        void on_library_initialized() override { note("ready"); }
    } hears;
    t_uint32 get_command_count() override { return 1; }
    GUID get_command(t_uint32) override { return id(122); }
    void get_name(t_uint32, pfc::string_base& out) override { out = "Fixture library"; }
    bool get_description(t_uint32, pfc::string_base&) override { return false; }
    GUID get_parent() override { return mainmenu_groups::view_visualisations; }
    void execute(t_uint32, service_ptr_t<service_base>) override {
        const auto library = library_manager_v4::get();
        metadb_handle_list all;
        library->get_all_items(all);
        note("all " + names(all) + (all.get_count() && library->is_item_in_library(all[0]) ? " in it" : ""));
        library->register_callback_v2(&hears);
        if (!uSetClipboardString(("Räume: " + std::to_string(all.get_count())).c_str())) note("no clipboard");
    }
};
mainmenu_commands_factory_t<AsksLibrary> g_asksLibrary;
#endif

// In the menus of the window: one that is on or off, one only for keys, one that works only once the component was started, and one of a DSP
mainmenu_group_popup_factory g_mainGroup(id(130), mainmenu_groups::playback, mainmenu_commands::sort_priority_dontcare, "Fixture tools");
struct MainCommands : mainmenu_commands {
    bool on = false;
    t_uint32 get_command_count() override { return 3; }
    GUID get_command(t_uint32 i) override { return id(uint8_t(131 + i)); }
    void get_name(t_uint32 i, pfc::string_base& out) override { out = i == 0 ? "Fixture toggle" : i == 1 ? "Fixture for keys" : "Fixture later"; }
    bool get_description(t_uint32 i, pfc::string_base& out) override { out = "Turns something on and off"; return i == 0; }
    GUID get_parent() override { return id(130); }
    bool get_display(t_uint32 i, pfc::string_base& text, t_uint32& flags) override {
        if (i == 0) { text = on ? "Turn it off" : "Turn it on"; flags = on ? flag_checked : 0; return true; }
        get_name(i, text);
        flags = i == 1 ? flag_defaulthidden : on ? 0 : flag_disabled;
        return true;
    }
    void execute(t_uint32 i, service_ptr_t<service_base>) override { if (i == 0) on = !on; else if (i == 2) popup_message::g_show("used", "Fixture later"); }
};
mainmenu_commands_factory_t<MainCommands> g_mainCommands;
struct DspCommand : mainmenu_commands {
    t_uint32 get_command_count() override { return 1; }
    GUID get_command(t_uint32) override { return id(135); }
    void get_name(t_uint32, pfc::string_base& out) override { out = "Fixture gain"; }
    bool get_description(t_uint32, pfc::string_base&) override { return false; }
    GUID get_parent() override { return mainmenu_groups::view_dsp; }
    void execute(t_uint32, service_ptr_t<service_base>) override {}
};
mainmenu_commands_factory_t<DspCommand> g_dspCommand;

// Asks a server in each way there is, and says what came of it
std::string askServer(abort_callback& abort) {
    std::string out;
    const auto text = [&](const file::ptr& f) { pfc::string8 s; f->read_string_raw(s, abort); out += std::string(s.c_str()) + "|"; };
    const auto web = http_client::get();
    auto get = web->create_request("GET");
    get->add_header("X-Key", "abc");
    const auto page = get->run("http://web/page", abort);
    text(page);
    page->reopen(abort);
    text(page);
    try { text(web->create_request("GET")->run("http://web/missing", abort)); } catch (const std::exception& e) { out += std::string(e.what()) + "|"; }
    text(web->create_request("GET")->run_ex("http://web/missing", abort));
    try { text(web->create_request("POST")->run("http://web/missing", abort)); } catch (const std::exception& e) { out += std::string(e.what()) + "|"; }
    try { text(web->create_request("GET")->run("http://web/down", abort)); } catch (const std::exception& e) { out += std::string(e.what()) + "|"; }
    http_request_post_v2::ptr post;
    web->create_request("POST")->cast(post);
    post->add_post_data("a b", "1&2");
    post->add_post_data("c", "~");
    const auto reply = post->run("http://web/form", abort);
    text(reply);
    http_reply::ptr about;
    pfc::string8 status, type, cookies;
    if (about &= reply) { about->get_status(status); about->get_http_header("content-TYPE", type); about->get_http_header_multi("Set-Cookie", cookies); }
    out += std::string(status.c_str()) + "|" + type.c_str() + "|" + std::to_string(cookies.length()) + "|";
    web->create_request("POST")->cast(post);
    post->set_post_data("{}", 2, "application/json");
    text(post->run("http://web/json", abort));
    return out;
}

// Measures tracks in the background, writes down how loud and long they are, and shows a window for a moment
struct Measure : threaded_process_callback {
    metadb_handle_list tracks;
    std::vector<std::string> results;
    std::string asked;
    explicit Measure(metadb_handle_list_cref t) : tracks(t), results(t.get_count()) {}

    void run(threaded_process_status&, abort_callback& abort) override {
        for (size_t i = 0; i < results.size(); ++i) try {
            input_decoder::ptr in;
            file::ptr f;
            if (strncmp(tracks[i]->get_path(), "file://", 7)) filesystem::g_open_read(f, tracks[i]->get_path(), abort); // as some do first
            input_entry::g_open_for_decoding(in, f, tracks[i]->get_path(), abort);
            in->initialize(tracks[i]->get_subsong_index(), input_flag_no_looping, abort);
            file_info_impl info;
            in->get_info(tracks[i]->get_subsong_index(), info, abort);
            if (in->can_seek()) in->seek(1, abort);
            audio_chunk_impl c;
            double seconds = 0, peak = 0;
            while (in->run(c, abort)) { seconds += c.get_duration(); peak = std::max(peak, double(c.get_peak())); }
            results[i] = pfc::format(pfc::format_float(seconds, 0, 1), " of ", pfc::format_float(info.get_length(), 0, 1), " at ", pfc::format_float(peak, 0, 2)).c_str();
            pfc::list_t<GUID> kinds;
            kinds.add_item(album_art_ids::cover_front);
            const auto art = album_art_manager_v2::get()->open(pfc::list_single_ref_t<metadb_handle_ptr>(tracks[i]), kinds, abort);
            for (auto& kind : {album_art_ids::cover_front, album_art_ids::artist}) {
                try { results[i] += pfc::format(", ", art->query(kind, abort)->get_size(), " bytes").c_str(); }
                catch (const exception_album_art_not_found&) { results[i] += ", none"; }
            }
        } catch (const std::exception& e) { results[i] = e.what(); }
        try { asked = askServer(abort); } catch (const std::exception& e) { asked = std::string("failed: ") + e.what(); }
    }
    struct Filter : file_info_filter {
        metadb_handle_list tracks;
        std::vector<std::string> results;
        std::string asked;
        bool apply_filter(metadb_handle_ptr t, t_filestats, file_info& info) override {
            const size_t at = tracks.find_item(t); // the same pointer as before
            if (at == SIZE_MAX) return false;
            info.meta_set("measured", results[at].c_str());
            info.meta_set("asked", asked.c_str());
            info.meta_add("artist", "Second");
            info.meta_remove_field("comment");
            replaygain_info gain = info.get_replaygain();
            gain.m_track_gain = -6.5f;
            info.set_replaygain(gain);
            return true;
        }
    };
#ifdef _WIN32
    struct Window : message_filter_impl_base {
        HWND window = CreateWindowExW(0, L"STATIC", L"Fixture result", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 60, nullptr, nullptr, nullptr, nullptr);
        Window() : message_filter_impl_base(WM_APP + 7, WM_APP + 7) { PostMessageW(window, WM_APP + 7, 0, 0); }
        bool pretranslate_message(MSG* m) override {
            if (m->hwnd != window) return false;
            DestroyWindow(window);
            fb2k::inMainThread([this] { delete this; });
            return true;
        }
    };
#else
    struct Window {}; // a dialog would wait for the user
#endif
    void on_done(ctx_t, bool aborted) override {
        if (aborted) return;
        auto filter = fb2k::service_new<Filter>();
        filter->tracks = tracks;
        filter->results = results;
        filter->asked = asked;
        metadb_io_v2::get()->update_info_async(tracks, filter, core_api::get_main_window(), 0, fb2k::makeCompletionNotify([](unsigned code) { if (code == metadb_io::update_info_success) new Window; if (code == metadb_io::update_info_aborted) playback_control::get()->stop(); }));
    }
};
contextmenu_group_popup_factory g_menu(id(110), contextmenu_groups::root, "Fixture tools");
struct TrackCommands : contextmenu_item_simple {
    GUID get_parent() override { return id(110); }
    unsigned get_num_items() override { return 2; }
    t_enabled_state get_enabled_state(unsigned i) override { return i ? DEFAULT_OFF : DEFAULT_ON; }
    void get_item_name(unsigned i, pfc::string_base& out) override { out = i ? "Not now" : "Measure"; }
    bool get_item_description(unsigned i, pfc::string_base& out) override { if (!i) out = "Measures tracks."; return !i; }
    GUID get_item_guid(unsigned i) override { return id((unsigned char)(111 + i)); }
    bool context_get_display(unsigned i, metadb_handle_list_cref, pfc::string_base& out, unsigned&, const GUID&) override { get_item_name(i, out); return !i; }
    void context_command(unsigned, metadb_handle_list_cref t, const GUID&) override { threaded_process::g_run_modeless(new service_impl_t<Measure>(t), threaded_process::flag_show_abort, core_api::get_main_window(), "Fixture measures"); }
};
contextmenu_item_factory_t<TrackCommands> g_trackCommands;

// Menus that depend on the tracks
struct Entry : contextmenu_item_node_root {
    std::string name;
    t_type type = type_command;
    unsigned flags = 0;
    bool hidden = false;
    std::vector<std::unique_ptr<Entry>> children;
    Entry(std::string n, t_type t = type_command, unsigned f = 0, bool h = false) : name(std::move(n)), type(t), flags(f), hidden(h) {}
    Entry* add(std::string n, t_type t = type_command, unsigned f = 0, bool h = false) { children.push_back(std::make_unique<Entry>(std::move(n), t, f, h)); return children.back().get(); }
    bool get_display_data(pfc::string_base& out, unsigned& f, metadb_handle_list_cref, const GUID&) override { out = name.c_str(); f = flags; return !hidden; }
    t_type get_type() override { return type; }
    t_size get_children_count() override { return children.size(); }
    contextmenu_item_node* get_child(t_size i) override { return children[i].get(); }
    bool get_description(pfc::string_base&) override { return false; }
    GUID get_guid() override { return pfc::guid_null; }
    bool is_mappable_shortcut() override { return false; }
    void execute(metadb_handle_list_cref tracks, const GUID&) override {
        struct Filter : file_info_filter {
            std::string name;
            bool apply_filter(metadb_handle_ptr, t_filestats, file_info& info) override { info.meta_set("chosen", name.c_str()); return true; }
        };
        auto filter = fb2k::service_new<Filter>();
        filter->name = name;
        if (name != "2 tracks") return metadb_io_v2::get()->update_info_async(tracks, filter, core_api::get_main_window(), 0, nullptr);
        std::vector<file_info_impl> infos(tracks.get_count()); // and the old way, which waits
        pfc::list_t<file_info*> all;
        for (size_t i = 0; i < infos.size(); ++i) { tracks[i]->get_info(infos[i]); infos[i].meta_set("chosen", name.c_str()); all.add_item(&infos[i]); }
#ifndef _MSC_VER
#pragma GCC diagnostic ignored "-Wdeprecated-declarations" // older components do this
#elif defined(__clang__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#else
#pragma warning(suppress : 4996)
#endif
        if (metadb_io::get()->update_info_multi(tracks, all, core_api::get_main_window(), false) == metadb_io::update_info_aborted) playback_control::get()->stop();
    }
};
struct TrackMenus : contextmenu_item_v2 {
    GUID get_parent() override { return id(110); }
    unsigned get_num_items() override { return 2; }
    t_enabled_state get_enabled_state(unsigned) override { return DEFAULT_ON; }
    void get_item_name(unsigned i, pfc::string_base& out) override { out = i ? "Careless" : "Choose"; }
    bool get_item_description(unsigned, pfc::string_base&) override { return false; }
    GUID get_item_guid(unsigned i) override { return id((unsigned char)(113 + i)); }
    void item_execute_simple(unsigned, const GUID&, metadb_handle_list_cref, const GUID&) override {}
    contextmenu_item_node_root* instantiate_item(unsigned i, metadb_handle_list_cref tracks, const GUID&) override {
        if (i) { // expects tracks, and is no menu
            if (!tracks.get_count()) {
#ifdef _WIN32
                if (asked("LUVAR_NO_FAULTS")) throw pfc::exception_invalid_params(); // some emulators end at the other
                *static_cast<volatile int*>(nullptr) = 1;
#else
                throw pfc::exception_invalid_params(); // the other ends the program here
#endif
            }
            return new Entry("Careless");
        }
        auto* all = new Entry("Choose", Entry::type_group);
        if (tracks.get_count() > 2) { all->hidden = true; return all; }
        static int made = 0; // what comes first changes each time
        if (++made % 2) all->add("Now and then");
        all->add("Not seen", Entry::type_command, 0, true);
        all->add("A & B", Entry::type_command, Entry::FLAG_CHECKED | Entry::FLAG_RADIOCHECKED);
        all->add("", Entry::type_separator);
        all->add("Not now", Entry::type_command, Entry::FLAG_DISABLED_GRAYED);
        auto* more = all->add("More", Entry::type_group);
        more->add(pfc::format(tracks.get_count(), " tracks").c_str(), Entry::type_command, Entry::FLAG_CHECKED);
        all->add("None", Entry::type_group);
        return all;
    }
};
contextmenu_item_factory_t<TrackMenus> g_trackMenus;

#ifndef _WIN32
// The same dialog: x0.25 at once, and OK or Cancel
service_ptr PresetGain::g_show_config_popup(fb2k::hwnd_t, dsp_preset_edit_callback_v2::ptr cb) {
    struct Dialog : luvar::page_instance {
        const dsp_preset_edit_callback_v2::ptr cb;
        bool ok = false;
        explicit Dialog(dsp_preset_edit_callback_v2::ptr c) : cb(c) {}
        ~Dialog() { cb->dsp_dialog_done(ok); }
        void describe(luvar::control_sink& to) override { luvar::control c; c.label = "Press OK"; to.add(c); }
        void changed(const char*, const char*) override {}
        void pressed(const char*) override {}
        bool has_changes() override { return true; }
        void apply() override { ok = true; }
        void reset() override {}
    };
    dsp_preset_impl p;
    if (!dsp_config_manager::get()->core_query_dsp(g_get_guid(), p)) throw exception_io_data("not among the active DSPs");
    make(p, 0.25f);
    cb->set_preset(p);
    luvar::player_windows::get()->show_dialog("Fixture settings", [cb](luvar::window_host::ptr) { return fb2k::service_new<Dialog>(cb); });
    return nullptr;
}
#endif

dsp_factory_nopreset_t<Gain> f1;
dsp_factory_nopreset_t<HalfRate> f2;
dsp_factory_nopreset_t<Hold> f3;
dsp_factory_nopreset_t<Throws> f4;
dsp_factory_nopreset_t<Crashes> f5;
dsp_factory_t<PresetGain> f6;

} // namespace
