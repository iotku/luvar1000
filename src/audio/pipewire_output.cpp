#include "ring_output.h"

#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace lv::audio {
namespace {

void initialise() { static const bool done = (pw_init(nullptr, nullptr), true); (void)done; }

struct Speaker { uint32_t bit, position; };
constexpr Speaker kSpeakers[] = {
    {0x1, SPA_AUDIO_CHANNEL_FL}, {0x2, SPA_AUDIO_CHANNEL_FR}, {0x4, SPA_AUDIO_CHANNEL_FC}, {0x8, SPA_AUDIO_CHANNEL_LFE},
    {0x10, SPA_AUDIO_CHANNEL_RL}, {0x20, SPA_AUDIO_CHANNEL_RR}, {0x40, SPA_AUDIO_CHANNEL_FLC}, {0x80, SPA_AUDIO_CHANNEL_FRC},
    {0x100, SPA_AUDIO_CHANNEL_RC}, {0x200, SPA_AUDIO_CHANNEL_SL}, {0x400, SPA_AUDIO_CHANNEL_SR}};

// The largest cycle the server allows, in samples at its usual rate, and that rate. Zeros if unknown.
struct Limit { uint32_t frames = 0, rate = 0; };
Limit serverLimit();

// The cycle to insist on, or 0 where asking is enough. A server scales its limit to our rate and rounds down to a
// power of two, so one set to 128 at 48 kHz goes down to 64 at 44.1 kHz. Then it is told to keep its 128. Nothing
// above the limit is ever insisted on: other programs may fall silent if their buffers are made for less.
uint32_t insist(uint32_t wanted, uint32_t rate, Limit limit) {
    if (!limit.frames || !limit.rate) return 0;
    const double most = double(limit.frames) * rate / limit.rate;
    uint32_t down = 1;
    while (down * 2 <= most) down *= 2;
    return down >= wanted || down > most * 0.99 ? 0 : down * 2 <= most * 1.1 ? down * 2 : 0;
}

class PipewireOutput : public RingOutput {
    const std::string target_; // empty: the default sink
    const int buffer_;         // as for openOutput()
    pw_thread_loop* loop_ = nullptr;
    pw_stream* stream_ = nullptr;
    std::string error_;   // guarded by the loop's lock, as is state_
    pw_stream_state state_ = PW_STREAM_STATE_UNCONNECTED;
    uint32_t graphRate_ = 0;
    std::atomic<float> volume_{1}; // ours in the system's mixer
    std::atomic<uint32_t> cycle_{0}; // samples the server asks for at a time, whatever we wished for

    struct Lock {
        pw_thread_loop* loop;
        explicit Lock(pw_thread_loop* l) : loop(l) { pw_thread_loop_lock(loop); }
        ~Lock() { pw_thread_loop_unlock(loop); }
    };

    static void onState(void* self, pw_stream_state, pw_stream_state now, const char* error) {
        auto& o = *static_cast<PipewireOutput*>(self);
        o.state_ = now;
        if (now == PW_STREAM_STATE_ERROR || now == PW_STREAM_STATE_UNCONNECTED) {
            if (error) o.error_ = error;
            else if (o.error_.empty()) o.error_ = "disconnected";
            o.fail();
        }
        pw_thread_loop_signal(o.loop_, false);
    }
    static void onControl(void* self, uint32_t id, const pw_stream_control* control) {
        auto& o = *static_cast<PipewireOutput*>(self);
        if (id == SPA_PROP_channelVolumes && control->n_values) o.volume_ = *std::min_element(control->values, control->values + control->n_values);
        if (id == SPA_PROP_mute && control->n_values && control->values[0] != 0) o.volume_ = 0;
    }
    static void onProcess(void* self) { // real-time thread
        auto& o = *static_cast<PipewireOutput*>(self);
        pw_buffer* b = pw_stream_dequeue_buffer(o.stream_);
        if (!b) return;
        spa_data& d = b->buffer->datas[0];
        const uint32_t channels = o.format_.channels, stride = channels * uint32_t(sizeof(float));
        size_t frames = d.data ? d.maxsize / stride : 0;
        if (b->requested) {
            frames = std::min<size_t>(frames, b->requested);
            o.cycle_.store(uint32_t(b->requested), std::memory_order_relaxed);
        }
        auto out = static_cast<float*>(d.data);
        const size_t got = o.take(frames, [&](size_t i, const float* in) { std::copy_n(in, channels, out + i * channels); });
        std::fill(out + got * channels, out + frames * channels, 0.0f);
        d.chunk->offset = 0;
        d.chunk->stride = int32_t(stride);
        d.chunk->size = uint32_t(frames) * stride;
        b->size = frames;
        pw_stream_queue_buffer(o.stream_, b);
    }

    void close() {
        if (!stream_) return;
        Lock lock(loop_);
        pw_stream_destroy(stream_);
        stream_ = nullptr;
    }

    // Returns the rate the whole server runs at.
    uint32_t connect(const Format& f) {
        close();
        allocate(f);
        const Limit limit = buffer_ ? Limit{} : serverLimit();
        static const pw_stream_events events = [] {
            pw_stream_events e{};
            e.version = PW_VERSION_STREAM_EVENTS;
            e.state_changed = onState;
            e.process = onProcess;
            e.control_info = onControl;
            return e;
        }();
        Lock lock(loop_);
        const std::string rate = std::to_string(f.rate);
        // No media.role: session managers then share one remembered volume among all programs with it.
        pw_properties* p = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                                             PW_KEY_APP_NAME, APP_NAME, PW_KEY_NODE_NAME, APP_NAME, nullptr);
        pw_properties_set(p, PW_KEY_NODE_RATE, ("1/" + rate).c_str());
        pw_properties_set(p, PW_KEY_NODE_FORCE_RATE, rate.c_str()); // servers otherwise stay at 48 kHz
        if (buffer_ >= 0) {
            uint32_t frames = uint32_t(buffer_);
            if (!frames) for (frames = 1024; frames < 8192 && f.rate > 50000 * (frames / 1024); ) frames *= 2;
            if (const uint32_t n = buffer_ ? frames : insist(frames, f.rate, limit)) pw_properties_set(p, "node.force-quantum", std::to_string(n).c_str());
            pw_properties_set(p, PW_KEY_NODE_LATENCY, (std::to_string(frames) + "/" + rate).c_str());
        } else pw_properties_set(p, PW_KEY_NODE_LATENCY, (std::to_string(f.rate / 20) + "/" + rate).c_str());
        if (!target_.empty()) {
            pw_properties_set(p, PW_KEY_TARGET_OBJECT, target_.c_str());
            pw_properties_set(p, "node.dont-fallback", "true"); // an error rather than some other device
        }
        state_ = PW_STREAM_STATE_UNCONNECTED;
        cycle_ = 0;
        error_.clear();
        stream_ = pw_stream_new_simple(pw_thread_loop_get_loop(loop_), APP_NAME, p, &events, this);
        if (!stream_) throw Error("cannot create a PipeWire stream");

        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = f.rate;
        info.channels = f.channels;
        uint32_t n = 0;
        if (f.channels == 1) info.position[n++] = SPA_AUDIO_CHANNEL_MONO;
        else for (auto& s : kSpeakers) if (f.mask & s.bit && n < f.channels) info.position[n++] = s.position;
        for (; n < f.channels && n < SPA_AUDIO_MAX_CHANNELS; ++n) info.position[n] = SPA_AUDIO_CHANNEL_AUX0 + n;
        uint8_t space[1024];
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(space, sizeof space);
        const spa_pod* format = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);
        const auto flags = pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS);
        if (pw_stream_connect(stream_, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, &format, 1) < 0) throw Error("cannot connect to PipeWire");
        timespec until;
        pw_thread_loop_get_time(loop_, &until, 5 * SPA_NSEC_PER_SEC);
        while (state_ != PW_STREAM_STATE_STREAMING) {
            if (failed_) throw Error("PipeWire: " + (target_.empty() ? "" : target_ + ": ") + error_);
            if (pw_thread_loop_timed_wait_full(loop_, &until) < 0) throw Error("PipeWire has no output that plays this");
        }
        // The rate is known once the first cycles have run.
        for (int i = 0; i < 100; ++i) {
            pw_time t{};
            if (pw_stream_get_time_n(stream_, &t, sizeof t) == 0 && t.rate.denom && t.ticks) return t.rate.denom / std::max(1u, t.rate.num);
            pw_thread_loop_unlock(loop_);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            pw_thread_loop_lock(loop_);
        }
        return f.rate;
    }

protected:
    void activate(bool on) override {
        if (!stream_) return;
        Lock lock(loop_);
        pw_stream_set_active(stream_, on);
    }
    double deviceDelay() override {
        if (!stream_) return 0;
        Lock lock(loop_);
        pw_time t{};
        if (pw_stream_get_time_n(stream_, &t, sizeof t) < 0 || !t.rate.denom) return 0;
        return double(t.delay) * t.rate.num / t.rate.denom + double(t.queued + t.buffered) / format_.rate;
    }
    std::string failure() override { Lock lock(loop_); return "PipeWire: " + error_; }

public:
    PipewireOutput(std::string target, int buffer) : target_(std::move(target)), buffer_(std::min(buffer, 8192)) {
        initialise();
        loop_ = pw_thread_loop_new(APP_NAME, nullptr);
        if (!loop_ || pw_thread_loop_start(loop_) < 0) throw Error("cannot start PipeWire");
    }
    ~PipewireOutput() override {
        close();
        pw_thread_loop_stop(loop_);
        pw_thread_loop_destroy(loop_);
    }

    Format open(const Format& f) override {
        if (f.dop) throw CannotPlay("DSD needs direct access to the device: choose a hw: one");
        graphRate_ = connect(f);
        if (graphRate_ == f.rate) return f;
        // Something keeps the server at another rate. Our resampler is better than the server's.
        Format other = f;
        other.rate = graphRate_;
        other.bits = 0;
        connect(other);
        return other;
    }
    std::string rateReason() const override { return "PipeWire runs at " + rateName(graphRate_); }
    bool exact(const Format&) const override { return false; }
    std::string whyInexact() const override {
        const float v = volume_;
        if (v == 0) return "muted in the system mixer";
        if (v != 1) return "turned to " + std::to_string(std::lround(std::cbrt(v) * 100)) + "% in the system mixer"; // as mixers show it
        return "PipeWire may mix in other sound or change the volume";
    }
    std::string description() const override {
        const uint32_t cycle = cycle_;
        return "PipeWire" + (target_.empty() ? "" : " " + target_) + ", " + rateName(format_.rate) + (cycle ? ", buffer " + std::to_string(cycle) : "");
    }
};

Limit serverLimit() {
    initialise();
    struct State { pw_main_loop* loop; pw_registry* registry = nullptr; pw_metadata* metadata = nullptr; spa_hook hook{}; int pending = 0; uint32_t most = 0, rate = 0, force = 0; } state{pw_main_loop_new(nullptr)};
    pw_context* context = pw_context_new(pw_main_loop_get_loop(state.loop), nullptr, 0);
    if (pw_core* core = context ? pw_context_connect(context, nullptr, 0) : nullptr) {
        state.registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        pw_core_events coreEvents{};
        coreEvents.version = PW_VERSION_CORE_EVENTS;
        coreEvents.done = [](void* p, uint32_t, int seq) { auto& s = *static_cast<State*>(p); if (seq == s.pending) pw_main_loop_quit(s.loop); };
        coreEvents.error = [](void* p, uint32_t id, int, int, const char*) { if (id == PW_ID_CORE) pw_main_loop_quit(static_cast<State*>(p)->loop); };
        static const pw_metadata_events metadataEvents = [] {
            pw_metadata_events e{};
            e.version = PW_VERSION_METADATA_EVENTS;
            e.property = [](void* p, uint32_t, const char* key, const char*, const char* value) {
                auto& s = *static_cast<State*>(p);
                if (!key || !value) return 0;
                const auto n = uint32_t(std::strtoul(value, nullptr, 10));
                if (!strcmp(key, "clock.max-quantum")) s.most = n;
                if (!strcmp(key, "clock.rate")) s.rate = n;
                if (!strcmp(key, "clock.force-quantum")) s.force = n;
                return 0;
            };
            return e;
        }();
        pw_registry_events registryEvents{};
        registryEvents.version = PW_VERSION_REGISTRY_EVENTS;
        registryEvents.global = [](void* p, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* props) {
            auto& s = *static_cast<State*>(p);
            const char* name = props ? spa_dict_lookup(props, PW_KEY_METADATA_NAME) : nullptr;
            if (s.metadata || strcmp(type, PW_TYPE_INTERFACE_Metadata) || !name || strcmp(name, "settings")) return;
            s.metadata = static_cast<pw_metadata*>(pw_registry_bind(s.registry, id, type, PW_VERSION_METADATA, 0));
            if (s.metadata) pw_metadata_add_listener(s.metadata, &s.hook, &metadataEvents, &s);
        };
        spa_hook coreHook{}, registryHook{};
        pw_core_add_listener(core, &coreHook, &coreEvents, &state);
        pw_registry_add_listener(state.registry, &registryHook, &registryEvents, &state);
        for (int round = 0; round < 2; ++round) { // finds the settings, then hears them
            state.pending = pw_core_sync(core, PW_ID_CORE, 0);
            pw_main_loop_run(state.loop);
        }
        if (state.metadata) { spa_hook_remove(&state.hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(state.metadata)); }
        spa_hook_remove(&registryHook);
        spa_hook_remove(&coreHook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(state.registry));
        pw_core_disconnect(core);
    }
    if (context) pw_context_destroy(context);
    pw_main_loop_destroy(state.loop);
    return state.force ? Limit{} : Limit{state.most, state.rate}; // a size that the user fixed is left alone
}

// Connects, and calls found(name, description) for each sink. False if there is no server.
template <class F> bool eachSink(F found) {
    initialise();
    struct State { pw_main_loop* loop; F& found; int pending; } state{pw_main_loop_new(nullptr), found, 0};
    pw_context* context = pw_context_new(pw_main_loop_get_loop(state.loop), nullptr, 0);
    pw_core* core = context ? pw_context_connect(context, nullptr, 0) : nullptr; // no context without its configuration files
    if (core) {
        pw_registry* registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        pw_core_events coreEvents{};
        coreEvents.version = PW_VERSION_CORE_EVENTS;
        coreEvents.done = [](void* p, uint32_t, int seq) { auto& s = *static_cast<State*>(p); if (seq == s.pending) pw_main_loop_quit(s.loop); };
        coreEvents.error = [](void* p, uint32_t id, int, int, const char*) { if (id == PW_ID_CORE) pw_main_loop_quit(static_cast<State*>(p)->loop); };
        pw_registry_events registryEvents{};
        registryEvents.version = PW_VERSION_REGISTRY_EVENTS;
        registryEvents.global = [](void* p, uint32_t, uint32_t, const char*, uint32_t, const spa_dict* props) {
            const char* kind = props ? spa_dict_lookup(props, PW_KEY_MEDIA_CLASS) : nullptr;
            const char* name = props ? spa_dict_lookup(props, PW_KEY_NODE_NAME) : nullptr;
            const char* text = props ? spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION) : nullptr;
            if (kind && name && !strcmp(kind, "Audio/Sink")) static_cast<State*>(p)->found(name, text ? text : "");
        };
        spa_hook coreHook{}, registryHook{};
        pw_core_add_listener(core, &coreHook, &coreEvents, &state);
        pw_registry_add_listener(registry, &registryHook, &registryEvents, &state);
        state.pending = pw_core_sync(core, PW_ID_CORE, 0);
        pw_main_loop_run(state.loop);
        spa_hook_remove(&registryHook);
        spa_hook_remove(&coreHook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry));
        pw_core_disconnect(core);
    }
    if (context) pw_context_destroy(context);
    pw_main_loop_destroy(state.loop);
    return core != nullptr;
}

} // namespace

std::unique_ptr<Output> openPipewire(const std::string& target, int buffer) { return std::make_unique<PipewireOutput>(target, buffer); }
bool pipewireRuns() { return eachSink([](const char*, const char*) {}); }
std::vector<Device> listPipewireDevices() {
    std::vector<Device> out;
    eachSink([&](const char* name, const char* text) { out.push_back({"pipewire:" + std::string(name), text}); });
    return out;
}

} // namespace lv::audio
