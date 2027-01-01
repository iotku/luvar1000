// A DSP with settings, as a start for a component of your own. Everything but the button is what the SDK has on all systems.
// Its dialog is described in foo_dsp_example.qml.
// To the extent possible, this file is in the public domain: take what you need, without a notice.
#include <SDK/foobar2000.h>
#include <helpers/helpers.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#ifdef __linux__
#include <luvar_ui.h>
#endif

DECLARE_COMPONENT_VERSION("Example gain", "1.0", "Makes music louder or quieter.");
VALIDATE_COMPONENT_FILENAME("foo_dsp_example.dll");

namespace {

std::atomic<double> g_peak{0}; // of what came in, since somebody asked

class Gain : public dsp_impl_base {
    double factor_;

    static double decibels(const dsp_preset& p) { // what is kept with the chain of DSPs
        float db = 0;
        try { dsp_preset_parser parser(p); parser >> db; } catch (const exception_io_data&) {} // none yet
        return pfc::clip_t<double>(db, -20, 20);
    }
    static void store(dsp_preset& out, double db) { dsp_preset_builder b; b << float(db); b.finish(g_get_guid(), out); }

public:
    explicit Gain(const dsp_preset& p) : factor_(audio_math::gain_to_scale(decibels(p))) {}

    static GUID g_get_guid() { return {0xd4e17a52, 0x6b0c, 0x4f39, {0x8a, 0x71, 0x2e, 0xc5, 0x90, 0x1f, 0xb3, 0x68}}; } // make your own
    static void g_get_name(pfc::string_base& out) { out = "Example gain"; }
    static bool g_get_default_preset(dsp_preset& out) { store(out, 0); return true; }

    bool on_chunk(audio_chunk* c, abort_callback&) override {
        g_peak = std::max<double>(g_peak, c->get_peak());
        c->scale(audio_sample(factor_));
        return true;
    }
    void on_endofplayback(abort_callback&) override {}
    void on_endoftrack(abort_callback&) override {}
    void flush() override {}
    double get_latency() override { return 0; }
    bool need_track_change_mark() override { return false; }

#ifdef _WIN32
    static bool g_have_config_popup() { return true; }
    static void g_show_config_popup(const dsp_preset&, HWND, dsp_preset_edit_callback&) {} // your dialog for Windows
#else
    static bool g_have_config_popup() { return false; } // it is described
    static service_ptr g_show_config_popup(fb2k::hwnd_t, dsp_preset_edit_callback_v2::ptr) { return nullptr; }
#endif
};
dsp_factory_t<Gain> g_gain;

#ifdef __linux__
// In a thread of its own, so it can take its time
luvar::button g_measure(Gain::g_get_guid(), "measure", [](luvar::button_run& run) -> std::string {
    run.say("Listening...");
    g_peak = 0;
    run.abort().sleep(3); // ends at once if the dialog is closed
    const double peak = g_peak;
    if (peak <= 0) throw std::runtime_error("There is nothing to hear. Play something first");
    const double db = pfc::clip_t<double>(-audio_math::scale_to_gain(peak), -20, 20);
    run.set("gain", pfc::format_float(db, 0, 1));
    return std::string("The loudest was ") + pfc::format_float(-db, 0, 1).c_str() + " dB";
});
#endif

} // namespace
