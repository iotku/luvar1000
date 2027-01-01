// A component for the test "described": settings of each kind and a DSP, with nothing about windows. The file beside it describes those.
#include <SDK/foobar2000.h>

namespace {

constexpr GUID id(uint8_t n) { return {0x5e771265, 0, 0x4000, {0x80, 0, 0, 0, 0, 0, 0, n}}; }

cfg_var_modern::cfg_bool g_on(id(1), true);
cfg_var_modern::cfg_int g_count(id(2), 3), g_rate(id(5), 44100);
cfg_var_modern::cfg_string g_words(id(3), "some words"), g_mode(id(6), "slow");
cfg_var_modern::cfg_float g_level(id(4), 0.25);
cfg_var_legacy::cfg_bool g_olderOn(id(0x11), false);
cfg_var_legacy::cfg_int_t<int> g_olderCount(id(0x12), 7), g_olderShort(id(0x15), 1);
cfg_var_legacy::cfg_string g_olderWords(id(0x13), "older words");
cfg_var_legacy::cfg_int_t<double> g_olderLevel(id(0x14), 0.5);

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
