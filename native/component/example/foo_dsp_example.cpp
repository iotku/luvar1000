// A DSP with settings, as a start for a component of your own. Everything but the dialog is what the SDK has on all systems.
// To the extent possible, this file is in the public domain: take what you need, without a notice.
#include <SDK/foobar2000.h>
#include <helpers/helpers.h>

#include <cmath>
#include <memory>
#ifdef __linux__
#include <luvar_ui.h>
#endif

DECLARE_COMPONENT_VERSION("Example gain", "1.0", "Makes music louder or quieter.");
VALIDATE_COMPONENT_FILENAME("foo_dsp_example.dll");

namespace {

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
    static bool g_have_config_popup() { return true; }

    bool on_chunk(audio_chunk* c, abort_callback&) override {
        c->scale(audio_sample(factor_));
        return true;
    }
    void on_endofplayback(abort_callback&) override {}
    void on_endoftrack(abort_callback&) override {}
    void flush() override {}
    double get_latency() override { return 0; }
    bool need_track_change_mark() override { return false; }

#ifdef __linux__
    // The player draws it. What is changed is heard at once, and taken back by Cancel
    static service_ptr g_show_config_popup(fb2k::hwnd_t, dsp_preset_edit_callback_v2::ptr callback) {
        struct Dialog : luvar::page_instance {
            const dsp_preset_edit_callback_v2::ptr callback;
            double db = 0;
            bool ok = false;
            explicit Dialog(dsp_preset_edit_callback_v2::ptr c) : callback(std::move(c)) {
                dsp_preset_impl p;
                callback->get_preset(p);
                db = decibels(p);
            }
            ~Dialog() { callback->dsp_dialog_done(ok); }
            void set(double to) {
                db = pfc::clip_t<double>(to, -20, 20);
                dsp_preset_impl p;
                store(p, db);
                callback->set_preset(p);
            }
            void describe(luvar::control_sink& to) override {
                const pfc::string8 value = pfc::format_float(db, 0, 1);
                luvar::control c;
                c.kind = luvar::control_kind::number;
                c.id = "gain";
                c.label = "Gain:";
                c.value = value;
                c.suffix = "dB";
                c.least = -20;
                c.most = 20;
                c.step = 0.1;
                to.add(c);
            }
            void changed(const char* id, const char* value) override { if (!strcmp(id, "gain")) set(pfc::string_to_float(value)); }
            void pressed(const char*) override {}
            bool has_changes() override { return true; }
            void apply() override { ok = true; }
            void reset() override { set(0); }
        };
        luvar::player_windows::get()->show_dialog("Example gain", [callback](luvar::window_host::ptr) { return fb2k::service_new<Dialog>(callback); });
        return nullptr;
    }
#elif defined(_WIN32)
    static void g_show_config_popup(const dsp_preset&, HWND, dsp_preset_edit_callback&) {} // your dialog for Windows
#endif
};
dsp_factory_t<Gain> g_gain;

} // namespace
