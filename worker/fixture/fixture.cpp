// A real component with small, predictable DSPs, one per behaviour the bridge must handle,
// and a decoder for a trivial file format.
#include <SDK/foobar2000.h>
#include <SDK/component.h>
#include <SDK/advconfig_impl.h>
#include <SDK/cfg_var.h>
#include <SDK/preferences_page.h>
#include <SDK/filesystem.h>
#include <SDK/input_file_type.h>
#include <SDK/hasher_md5.h>
#include <SDK/input_impl.h>
#include <SDK/metadb.h>
#include <SDK/output.h>
#include <SDK/tag_processor.h>
#include <windows.h>
#include <commctrl.h>
#include <cstdio>
#include <vector>

DECLARE_COMPONENT_VERSION("Bridge test fixture", "1", "Test DSPs for the component bridge.");

namespace {

GUID id(unsigned char n) { return {0x9f1c02ad, 0x51b7, 0x4c0e, {0x8d, 0x33, 0x6a, 0x10, 0x5e, 0xc4, 0x77, n}}; }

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
    bool on_chunk(audio_chunk*, abort_callback&) override { *(volatile int*)nullptr = 1; return true; }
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
    bool on_chunk(audio_chunk* c, abort_callback&) override {
        audio_sample* d = c->get_data();
        for (size_t i = 0, n = c->get_sample_count() * c->get_channels(); i < n; ++i) d[i] *= gain;
        return true;
    }
};

// Settings of each kind. The page presses OK the first time and Cancel from then on.
cfg_var_modern::cfg_int g_setting(id(110), 0);
cfg_var_legacy::cfg_int_t<int> g_older(id(111), 0);
advconfig_checkbox_factory g_advanced("Fixture: Check", id(112), advconfig_entry::guid_branch_decoding, 0, true);
advconfig_string_factory g_text("Fixture: Text", id(114), advconfig_entry::guid_branch_decoding, 1, "some text");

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
    preferences_page_instance::ptr instantiate(fb2k::hwnd_t parent, preferences_page_callback::ptr) override { return new service_impl_t<Instance>(HWND(parent)); }
};
preferences_page_factory_t<Page> g_page;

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
        info.info_set("settings", pfc::format(g_setting.get(), " ", g_older.get_value(), " ", g_advanced.get() ? 1 : 0));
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

dsp_factory_nopreset_t<Gain> f1;
dsp_factory_nopreset_t<HalfRate> f2;
dsp_factory_nopreset_t<Hold> f3;
dsp_factory_nopreset_t<Throws> f4;
dsp_factory_nopreset_t<Crashes> f5;
dsp_factory_t<PresetGain> f6;

} // namespace
