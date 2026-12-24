// A real component with small, predictable DSPs, one per behaviour the bridge must handle.
#include <SDK/foobar2000.h>
#include <SDK/component.h>
#include <windows.h>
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

dsp_factory_nopreset_t<Gain> f1;
dsp_factory_nopreset_t<HalfRate> f2;
dsp_factory_nopreset_t<Hold> f3;
dsp_factory_nopreset_t<Throws> f4;
dsp_factory_nopreset_t<Crashes> f5;
dsp_factory_t<PresetGain> f6;

} // namespace
