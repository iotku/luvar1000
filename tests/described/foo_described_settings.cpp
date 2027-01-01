// A component for the test "described": settings of each kind and a DSP. The file beside it describes the windows, and only what its
// buttons do is here.
#include <SDK/foobar2000.h>
#include <luvar_ui.h>

#include <atomic>
#include <fstream>
#include <map>

namespace {

constexpr GUID id(uint8_t n) { return {0x5e771265, 0, 0x4000, {0x80, 0, 0, 0, 0, 0, 0, n}}; }

cfg_var_modern::cfg_bool g_on(id(1), true);
cfg_var_modern::cfg_int g_count(id(2), 3), g_rate(id(5), 44100);
cfg_var_modern::cfg_string g_words(id(3), "some words"), g_mode(id(6), "slow");
cfg_var_modern::cfg_string g_server(id(7), "first"), g_library(id(8), "gone");
cfg_var_modern::cfg_float g_level(id(4), 0.25);
cfg_var_legacy::cfg_bool g_olderOn(id(0x11), false);
cfg_var_legacy::cfg_int_t<int> g_olderCount(id(0x12), 7), g_olderShort(id(0x15), 1);
cfg_var_legacy::cfg_string g_olderWords(id(0x13), "older words");
cfg_var_legacy::cfg_int_t<double> g_olderLevel(id(0x14), 0.5);

std::atomic<int> g_applied{0}, g_aborted{0};

luvar::button g_test(id(0x30), "test", [](luvar::button_run& run) { return std::string("kept ") + g_server.get().c_str() + ", shown " + run.value("server"); });
luvar::button g_broken(id(0x30), "broken", [](luvar::button_run&) -> std::string { throw std::runtime_error("It is broken"); });
luvar::button g_slow(id(0x30), "slow", [](luvar::button_run& run) -> std::string { // until it is stopped
    run.say("Working");
    try { run.abort().sleep(60); }
    catch (exception_aborted const&) {
        ++g_aborted;
        if (const std::string mark = run.value("server"); mark[0] == '/') std::ofstream(mark) << "stopped";
        throw;
    }
    return "Nobody stopped it";
});
luvar::button g_change(id(0x30), "change", [](luvar::button_run& run) -> std::string {
    run.set("server", "second");
    run.set("times", "1000");
    const std::string now = run.value("server");
    bool main = false;
    fb2k::inMainThreadSynchronous([&] { main = core_api::is_main_thread(); }, run.abort());
    run.set("gone", main && !core_api::is_main_thread() ? now.c_str() : "");
    return "";
});
luvar::after_apply g_afterApply(id(0x30), [] {
    ++g_applied;
    if (g_server.get() == "refused") throw std::runtime_error("This server is refused");
});
luvar::button g_louder(id(0x20), "louder", [](luvar::button_run& run) -> std::string { run.set("gain", "2"); return "Louder"; });
luvar::button g_unused(id(0x30), "unused", [](luvar::button_run&) -> std::string { return ""; }), g_twice(id(0x30), "unused", [](luvar::button_run&) -> std::string { return ""; });
luvar::after_apply g_nowhere(id(0x31), [] {});

// Lists. What is there depends on how often it was asked
std::atomic<int> g_asked{0};
std::atomic<bool> g_german{false};
luvar::choices g_libraries(id(0x40), "library", [](luvar::button_run& run) -> std::vector<luvar::choice> {
    const int n = ++g_asked;
    run.say("Looking");
    if (n == 2) { try { run.abort().sleep(60); } catch (exception_aborted const&) { ++g_aborted; throw; } } // until another takes its place
    if (n == 4) throw std::runtime_error("No answer");
    return {{"All", "all"}, {"None", "none"}, {"Number " + std::to_string(n), "x"}, {run.value("library"), "y"}};
});
luvar::choices g_devices(id(0x40), "device", [](luvar::button_run&) -> std::vector<luvar::choice> { return {{"One", "1"}, {"Three", "3.0"}}; });
luvar::button g_makeGerman(id(0x40), "german", [](luvar::button_run&) -> std::string { g_german = true; return ""; });
luvar::button g_again(id(0x40), "again", [](luvar::button_run& run) -> std::string { run.reload("library"); run.reload("size"); return ""; });
luvar::translation g_translation([](const std::string& english) -> std::string {
    static const std::map<std::string, std::string> all{{"Lists", "Listen"}, {"Library:", "Bibliothek:"}, {"Which one", "Welche"}, {"Large", "Groß"}, {"In German", "Auf Deutsch"}, {"Really?", "Wirklich?"}};
    if (english == "Again") throw std::runtime_error("No such word"); // it stays as it is
    const auto at = all.find(english);
    return g_german && at != all.end() ? at->second : english;
});

#ifdef __SANITIZE_THREAD__
// How the host finds out a default needs std::call_once() to go on after an exception, and with this sanitizer it hangs. So these are
// asked for before, as the host reads the older settings
struct Early : cfg_var_legacy::cfg_var {
    Early() : cfg_var(id(0x1f)) {}
    void get_data_raw(stream_writer*, abort_callback&) override { g_on.get(); g_count.get(); g_rate.get(); g_words.get(); g_mode.get(); g_server.get(); g_library.get(); g_level.get(); }
    void set_data_raw(stream_reader*, t_size, abort_callback&) override {}
} g_early;
#endif

#pragma pack(push, 1)
struct Settings { float gain = 1; uint8_t off = 0; int32_t channel = -1; };
#pragma pack(pop)

class Dsp : public dsp_impl_base {
    Settings s_;

public:
    explicit Dsp(const dsp_preset& p) { if (p.get_data_size() == sizeof s_) memcpy(&s_, p.get_data(), sizeof s_); }
    static GUID g_get_guid() { return id(0x20); }
    static void g_get_name(pfc::string_base& out) { // tells what the component knows
        out = pfc::format(g_on.get() ? 1 : 0, " ", g_count.get(), " ", g_words.get(), " ", pfc::format_float(g_level.get(), 0, 2), " ", g_rate.get(), " ", g_mode.get());
        out += pfc::format(" | ", g_olderOn.get() ? 1 : 0, " ", g_olderCount.get_value(), " ", g_olderWords.get_ptr(), " ", pfc::format_float(g_olderLevel.get_value(), 0, 2));
        out += pfc::format(" | ", g_server.get(), " ", g_library.get(), " applied ", g_applied.load(), " aborted ", g_aborted.load());
    }
    static bool g_get_default_preset(dsp_preset& p) {
        const Settings s;
        p.set_owner(g_get_guid());
        p.set_data(&s, sizeof s);
        return true;
    }
    static bool g_have_config_popup() { return false; }
    static service_ptr g_show_config_popup(fb2k::hwnd_t, dsp_preset_edit_callback_v2::ptr) { return nullptr; }
    bool on_chunk(audio_chunk* c, abort_callback&) override {
        const size_t channels = c->get_channels();
        for (size_t i = 0, n = c->get_sample_count() * channels; i < n && !s_.off; ++i)
            if (s_.channel < 0 || i % channels == size_t(s_.channel)) c->get_data()[i] *= audio_sample(s_.gain);
        return true;
    }
    void on_endoftrack(abort_callback&) override {}
    void on_endofplayback(abort_callback&) override {}
    void flush() override {}
    double get_latency() override { return 0; }
    bool need_track_change_mark() override { return false; }
};
dsp_factory_t<Dsp> g_dsp;

} // namespace
DECLARE_COMPONENT_VERSION("Described settings", "1", "")
