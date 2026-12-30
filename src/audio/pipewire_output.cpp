#include "ring_output.h"

#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>
#include <spa/pod/iter.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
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
struct Sink { std::string name, description, card; }; // card: its number, only if asked for
std::optional<std::vector<Sink>> findSinks(bool cards); // none if there is no server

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
    const std::string sink_; // empty: the default one
    std::string target_; // what it is called now. Written with the loop's lock
    const int buffer_;         // as for openOutput()
    const bool wanted_;        // exclusive access
    bool exclusive_ = false;   // had it when it connected
    pw_thread_loop* loop_ = nullptr;
    pw_stream* stream_ = nullptr;
    std::string error_;   // guarded by the loop's lock, as is state_
    pw_stream_state state_ = PW_STREAM_STATE_UNCONNECTED;
    uint32_t graphRate_ = 0;
    bool unsupported_ = false; // the device cannot run at the file's rate
    std::atomic<float> volume_{1}; // ours in the system's mixer
    std::atomic<bool> muted_{false};
    // Until it is connected again. Callback only
    bool settled_ = false;
    uint32_t cycles_ = 0, frames_ = 0; // of silence so far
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
        if (id == SPA_PROP_mute && control->n_values) o.muted_ = control->values[0] != 0;
    }

    // Where the audio ends up. Guarded by the loop's lock.
    struct Watch {
        pw_registry* registry = nullptr;
        pw_node* node = nullptr;
        uint32_t id = SPA_ID_INVALID; // of the sink we are linked to
        uint32_t chosen = SPA_ID_INVALID; // the one the user named
        spa_hook registryHook{}, nodeHook{};
        std::string name, device; // device: without what the sink is, such as "Analog Stereo"
        bool hardware = false;
        std::map<uint32_t, std::pair<uint32_t, uint32_t>> links; // from and to which node
        float volume = -1; // negative: unknown
        uint32_t bits = 0, rate = 0, channels = 0;
    } watch_;

    static uint32_t number(const spa_dict* props, const char* key) {
        const char* v = props ? spa_dict_lookup(props, key) : nullptr;
        return v ? uint32_t(std::strtoul(v, nullptr, 10)) : SPA_ID_INVALID;
    }
    static void onSinkInfo(void* self, const pw_node_info* info) {
        Watch& w = static_cast<PipewireOutput*>(self)->watch_;
        if (!info || !(info->change_mask & PW_NODE_CHANGE_MASK_PROPS) || !info->props) return;
        const char *name = spa_dict_lookup(info->props, PW_KEY_NODE_DESCRIPTION), *api = spa_dict_lookup(info->props, PW_KEY_DEVICE_API);
        if (!name) name = spa_dict_lookup(info->props, PW_KEY_NODE_NAME);
        w.name = w.device = name ? name : "";
        if (const char* profile = spa_dict_lookup(info->props, "device.profile.description"))
            if (const std::string end = " " + std::string(profile); w.device.size() > end.size() && w.device.ends_with(end)) w.device.resize(w.device.size() - end.size());
        w.hardware = api && !strcmp(api, "alsa");
    }
    static void onSinkParam(void* self, int, uint32_t id, uint32_t, uint32_t, const spa_pod* param) {
        Watch& w = static_cast<PipewireOutput*>(self)->watch_;
        if (!param) return;
        if (id == SPA_PARAM_Props) {
            float volumes[SPA_AUDIO_MAX_CHANNELS];
            bool mute = false;
            if (const auto* p = spa_pod_find_prop(param, nullptr, SPA_PROP_channelVolumes))
                if (const uint32_t n = spa_pod_copy_array(&p->value, SPA_TYPE_Float, volumes, SPA_AUDIO_MAX_CHANNELS)) w.volume = *std::min_element(volumes, volumes + n);
            if (const auto* p = spa_pod_find_prop(param, nullptr, SPA_PROP_mute); p && spa_pod_get_bool(&p->value, &mute) >= 0 && mute) w.volume = 0;
        } else if (id == SPA_PARAM_Format) {
            spa_audio_info_raw info{};
            uint32_t type = 0, subtype = 0;
            if (spa_format_parse(param, &type, &subtype) < 0 || type != SPA_MEDIA_TYPE_audio || subtype != SPA_MEDIA_SUBTYPE_raw || spa_format_audio_raw_parse(param, &info) < 0) return;
            w.rate = info.rate;
            w.channels = info.channels;
            switch (info.format) {
                case SPA_AUDIO_FORMAT_S16_LE: case SPA_AUDIO_FORMAT_S16_BE: case SPA_AUDIO_FORMAT_S16P: w.bits = 16; break;
                case SPA_AUDIO_FORMAT_S24_LE: case SPA_AUDIO_FORMAT_S24_BE: case SPA_AUDIO_FORMAT_S24_32_LE: case SPA_AUDIO_FORMAT_S24_32_BE: case SPA_AUDIO_FORMAT_S24P: case SPA_AUDIO_FORMAT_S24_32P:
                case SPA_AUDIO_FORMAT_S32_LE: case SPA_AUDIO_FORMAT_S32_BE: case SPA_AUDIO_FORMAT_S32P:
                case SPA_AUDIO_FORMAT_F32_LE: case SPA_AUDIO_FORMAT_F32_BE: case SPA_AUDIO_FORMAT_F32P: w.bits = 24; break; // on the way there it is a float
                default: w.bits = 0;
            }
        }
    }
    void leaveSink() {
        if (!watch_.node) return;
        spa_hook_remove(&watch_.nodeHook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(watch_.node));
        watch_.node = nullptr;
        watch_.id = SPA_ID_INVALID;
        watch_.volume = -1;
        watch_.hardware = false;
        watch_.name.clear();
        watch_.device.clear();
        watch_.bits = watch_.rate = watch_.channels = 0;
    }
    void findSink() {
        const uint32_t ours = pw_stream_get_node_id(stream_);
        for (auto& [id, link] : watch_.links) {
            if (link.first != ours || link.second == watch_.id) continue;
            leaveSink();
            watch_.node = static_cast<pw_node*>(pw_registry_bind(watch_.registry, link.second, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0));
            if (!watch_.node) return;
            watch_.id = link.second;
            static const pw_node_events events = [] { pw_node_events e{}; e.version = PW_VERSION_NODE_EVENTS; e.info = onSinkInfo; e.param = onSinkParam; return e; }();
            pw_node_add_listener(watch_.node, &watch_.nodeHook, &events, this);
            uint32_t params[] = {SPA_PARAM_Props, SPA_PARAM_Format};
            pw_node_subscribe_params(watch_.node, params, 2);
            return;
        }
    }
    static void onGlobal(void* self, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* props) {
        auto& o = *static_cast<PipewireOutput*>(self);
        if (!strcmp(type, PW_TYPE_INTERFACE_Node)) {
            const char* name = props ? spa_dict_lookup(props, PW_KEY_NODE_NAME) : nullptr;
            if (name && !o.target_.empty() && o.target_ == name) o.watch_.chosen = id;
        }
        if (strcmp(type, PW_TYPE_INTERFACE_Link)) return;
        o.watch_.links[id] = {number(props, PW_KEY_LINK_OUTPUT_NODE), number(props, PW_KEY_LINK_INPUT_NODE)};
        o.findSink();
    }
    static void onGone(void* self, uint32_t id) {
        auto& o = *static_cast<PipewireOutput*>(self);
        if (id == o.watch_.chosen) { // we would wait for its return, in silence
            o.error_ = o.target_ + " is gone";
            o.fail();
        }
        o.watch_.links.erase(id);
        if (id == o.watch_.id) o.leaveSink();
    }
    bool shared() const { // with the loop's lock
        const uint32_t ours = pw_stream_get_node_id(stream_);
        return std::any_of(watch_.links.begin(), watch_.links.end(), [&](auto& l) { return watch_.id != SPA_ID_INVALID && l.second.second == watch_.id && l.second.first != ours; });
    }
    void watch() { // with the loop's lock, as is unwatch()
        static const pw_registry_events events = [] { pw_registry_events e{}; e.version = PW_VERSION_REGISTRY_EVENTS; e.global = onGlobal; e.global_remove = onGone; return e; }();
        pw_core* core = pw_stream_get_core(stream_);
        watch_.registry = core ? pw_core_get_registry(core, PW_VERSION_REGISTRY, 0) : nullptr;
        if (watch_.registry) pw_registry_add_listener(watch_.registry, &watch_.registryHook, &events, this);
    }
    void unwatch() {
        if (!watch_.registry) return;
        leaveSink();
        spa_hook_remove(&watch_.registryHook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(watch_.registry));
        watch_ = {};
    }

    static std::string percent(float volume) { return std::to_string(std::lround(std::cbrt(volume) * 100)) + "%"; } // as mixers show it
    // A server that changes its rate for us loses the second cycle after that. Silence goes first, so that it is no music.
    bool settled(size_t frames) {
        if (settled_) return true;
        if (cycles_ >= 2 && frames_ >= format_.rate * 3 / 50) return settled_ = true;
        pw_time t{};
        const bool ours = pw_stream_get_time_n(stream_, &t, sizeof t) < 0 || t.rate.denom == format_.rate;
        frames_ += uint32_t(frames);
        if (ours || frames_ > format_.rate / 2) ++cycles_; // it may never come to our rate
        return false;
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
        const size_t got = o.settled(frames) ? o.take(frames, [&](size_t i, const float* in) { std::copy_n(in, channels, out + i * channels); }) : 0;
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
        unwatch();
        pw_stream_destroy(stream_);
        stream_ = nullptr;
    }

    // Returns the rate the whole server runs at.
    uint32_t connect(const Format& f) {
        if (wanted_) {
            try { return connect(f, true); }
            catch (const Error&) {} // refused if another program uses the device
        }
        return connect(f, false);
    }
    uint32_t connect(const Format& f, bool exclusive) {
        close();
        exclusive_ = false;
        volume_ = 1;
        muted_ = false;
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
            pw_properties_set(p, "node.dont-fallback", "true"); // rather nothing than some other device
            pw_properties_set(p, "node.linger", "true"); // a sink that changes its rate for us is gone for a moment, and we would be removed
        }
        if (exclusive) pw_properties_set(p, PW_KEY_NODE_EXCLUSIVE, "true");
        if (wanted_) {
            pw_properties_set(p, "channelmix.lock-volumes", "true"); // mixers cannot turn us down
            pw_properties_set(p, "state.restore-props", "false");    // nor is what they had set before used
        }
        state_ = PW_STREAM_STATE_UNCONNECTED;
        cycle_ = 0;
        settled_ = false;
        cycles_ = frames_ = 0;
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
        watch();
        timespec until;
        pw_thread_loop_get_time(loop_, &until, 5 * SPA_NSEC_PER_SEC);
        while (state_ != PW_STREAM_STATE_STREAMING) {
            if (failed_) throw Error("PipeWire: " + (target_.empty() ? "" : target_ + ": ") + error_);
            if (pw_thread_loop_timed_wait_full(loop_, &until) < 0) throw Error("PipeWire has no output that plays this");
        }
        if (exclusive) { // a session manager may let us in although the device is in use
            for (int i = 0; i < 50 && watch_.id == SPA_ID_INVALID; ++i) {
                pw_thread_loop_unlock(loop_);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                pw_thread_loop_lock(loop_);
            }
            if (shared()) throw Error("another program plays on the same device");
        }
        exclusive_ = exclusive;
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

    // What the device runs at, though the server may be at another rate. 0 if that is not told. It may still be about to
    // change to that of the server, so another one only counts if it stays.
    uint32_t settledDeviceRate() {
        uint32_t rate = 0;
        for (int i = 0; i < 40 && !unwanted(); ++i) {
            { Lock lock(loop_); rate = watch_.rate; }
            if (rate == graphRate_ || (!rate && i >= 10)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return rate;
    }

protected:
    double deviceDelay() override {
        if (!stream_) return 0;
        Lock lock(loop_);
        pw_time t{};
        if (pw_stream_get_time_n(stream_, &t, sizeof t) < 0 || !t.rate.denom) return 0;
        return double(t.delay) * t.rate.num / t.rate.denom + double(t.queued + t.buffered) / format_.rate;
    }
    std::string failure() override { Lock lock(loop_); return "PipeWire: " + error_; }

public:
    PipewireOutput(std::string target, int buffer, bool exclusive) : sink_(std::move(target)), target_(sink_), buffer_(std::min(buffer, 8192)), wanted_(exclusive) {
        initialise();
        loop_ = pw_thread_loop_new(APP_NAME, nullptr);
        if (loop_ && pw_thread_loop_start(loop_) >= 0) return;
        if (loop_) pw_thread_loop_destroy(loop_);
        throw Error("cannot start PipeWire");
    }
    ~PipewireOutput() override {
        close();
        pw_thread_loop_stop(loop_);
        pw_thread_loop_destroy(loop_);
    }

    Format open(const Format& f) override {
        if (f.dop) throw CannotPlay("DSD needs direct access to the device: choose a hw: one");
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(4); !target_.empty();) {
            const auto sinks = findSinks(false);
            if (!sinks) break;
            std::vector<std::string> names;
            for (auto& s : *sinks) names.push_back(s.name);
            if (const std::string now = matchingSink(sink_, names); !now.empty()) {
                Lock lock(loop_);
                target_ = now;
                break;
            }
            // It comes back a moment after whoever used its card directly, such as we, let go of that
            if (std::chrono::steady_clock::now() > until || unwanted()) throw Error("PipeWire has no output called " + sink_);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        unsupported_ = false;
        graphRate_ = connect(f);
        if (graphRate_ == f.rate) {
            const uint32_t device = settledDeviceRate();
            if (!device || device == f.rate) return f;
            unsupported_ = true; // the server follows us, and converts for its device
            graphRate_ = device;
        } // or else something keeps the server at another rate
        // Our resampler is better than the server's.
        Format other = f;
        other.rate = graphRate_;
        other.bits = 0;
        connect(other);
        return other;
    }
    std::string rateReason() const override { return unsupported_ ? "the device does not take the file's rate and runs at " + rateName(graphRate_) : "PipeWire runs at " + rateName(graphRate_); }
    std::vector<Condition> conditions(const Format& f) const override {
        const float v = muted_ ? 0 : volume_.load();
        const auto turned = [](float to) { return to == 0 ? std::string("muted") : "turned to " + percent(to); };
        std::vector<Condition> out{{"Player at 100% in mixer", v == 1, turned(v) + " in the system mixer"},
                                   {"Exclusive access", exclusive_, wanted_ ? "PipeWire did not give exclusive access to the device, perhaps as another program uses it"
                                                                                             : "PipeWire may mix in other sound or change the volume"}};
        if (!exclusive_) return out; // the rest is not watched
        Lock lock(loop_);
        const auto& w = watch_;
        if (!w.node || w.volume < 0 || !w.bits) { out.push_back({"PipeWire tells what it does", false, "PipeWire does not tell what it does with the sound"}); return out; }
        out.push_back({"No other program", !shared(), "another program plays on the same device"});
        out.push_back({"Is a sound card", w.hardware, w.name + " is not a sound card, but may pass the sound on to one"});
        out.push_back({"Device at 100% in mixer", w.volume == 1, "the device is " + turned(w.volume) + " in the system mixer"});
        out.push_back({"File's sample rate", w.rate == f.rate, "PipeWire resamples to " + rateName(w.rate)});
        out.push_back({"File's channels", w.channels == f.channels, "PipeWire mixes " + std::to_string(f.channels) + " channels to " + std::to_string(w.channels)});
        if (f.bits) out.push_back({"All " + std::to_string(f.bits) + " bits passed on", f.bits <= w.bits, "PipeWire passes on " + std::to_string(w.bits) + " bits"});
        return out;
    }
    std::string brief() const override {
        std::string device;
        if (stream_) { Lock lock(loop_); device = watch_.device; }
        if (device.empty()) device = sink_;
        return "PipeWire" + (device.empty() ? "" : ": " + device) + (exclusive_ ? ", exclusive" : "");
    }
    uint32_t deviceRate() const override { // the device's own word, or else that of the server
        if (!stream_) return 0;
        Lock lock(loop_);
        return watch_.rate ? watch_.rate : graphRate_;
    }
    std::string description() const override {
        const uint32_t cycle = cycle_;
        return brief() + ", " + rateName(format_.rate) + (cycle ? ", buffer " + std::to_string(cycle) : "");
    }
};

// To ask something. Without the module that asks the desktop for priority, which may keep us waiting
pw_context* briefContext(pw_main_loop* loop) {
    return pw_context_new(pw_main_loop_get_loop(loop), pw_properties_new("module.rt", "false", nullptr), 0);
}

// Until something quits the loop. ended: the server went away, or did not answer
void runBriefly(pw_main_loop* loop, bool& ended) {
    struct Late { pw_main_loop* loop; bool& ended; } late{loop, ended};
    pw_loop* const l = pw_main_loop_get_loop(loop);
    spa_source* const timer = pw_loop_add_timer(l, [](void* p, uint64_t) { auto& t = *static_cast<Late*>(p); t.ended = true; pw_main_loop_quit(t.loop); }, &late);
    timespec in{5, 0};
    if (timer) pw_loop_update_timer(l, timer, &in, nullptr, false);
    pw_main_loop_run(loop);
    if (timer) pw_loop_destroy_source(l, timer);
}

Limit serverLimit() {
    initialise();
    struct State { pw_main_loop* loop; pw_registry* registry = nullptr; pw_metadata* metadata = nullptr; spa_hook hook{}; int pending = 0; uint32_t most = 0, rate = 0, force = 0; bool ended = false; } state{pw_main_loop_new(nullptr)};
    pw_context* context = briefContext(state.loop);
    if (pw_core* core = context ? pw_context_connect(context, nullptr, 0) : nullptr) {
        state.registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        pw_core_events coreEvents{};
        coreEvents.version = PW_VERSION_CORE_EVENTS;
        coreEvents.done = [](void* p, uint32_t, int seq) { auto& s = *static_cast<State*>(p); if (seq == s.pending) pw_main_loop_quit(s.loop); };
        coreEvents.error = [](void* p, uint32_t id, int, int, const char*) { if (id == PW_ID_CORE) { static_cast<State*>(p)->ended = true; pw_main_loop_quit(static_cast<State*>(p)->loop); } };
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
        for (int round = 0; round < 2 && !state.ended; ++round) { // finds the settings, then hears them
            state.pending = pw_core_sync(core, PW_ID_CORE, 0);
            runBriefly(state.loop, state.ended);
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

std::optional<std::vector<Sink>> findSinks(bool cards) {
    initialise();
    struct Found { Sink sink; pw_node* node = nullptr; spa_hook hook{}; };
    struct State { pw_main_loop* loop; bool cards; pw_registry* registry = nullptr; int pending = 0; bool ended = false; std::vector<std::unique_ptr<Found>> found{}; } state{pw_main_loop_new(nullptr), cards};
    pw_context* context = briefContext(state.loop);
    pw_core* core = context ? pw_context_connect(context, nullptr, 0) : nullptr; // no context without its configuration files
    if (core) {
        state.registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        pw_core_events coreEvents{};
        coreEvents.version = PW_VERSION_CORE_EVENTS;
        coreEvents.done = [](void* p, uint32_t, int seq) { auto& s = *static_cast<State*>(p); if (seq == s.pending) pw_main_loop_quit(s.loop); };
        coreEvents.error = [](void* p, uint32_t id, int, int, const char*) { if (id == PW_ID_CORE) { static_cast<State*>(p)->ended = true; pw_main_loop_quit(static_cast<State*>(p)->loop); } };
        static const pw_node_events nodeEvents = [] {
            pw_node_events e{};
            e.version = PW_VERSION_NODE_EVENTS;
            e.info = [](void* p, const pw_node_info* info) {
                const char* card = info && info->props ? spa_dict_lookup(info->props, "alsa.card") : nullptr;
                if (!card && info && info->props) card = spa_dict_lookup(info->props, "api.alsa.pcm.card");
                if (card) static_cast<Found*>(p)->sink.card = card;
            };
            return e;
        }();
        pw_registry_events registryEvents{};
        registryEvents.version = PW_VERSION_REGISTRY_EVENTS;
        registryEvents.global = [](void* p, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* props) {
            auto& s = *static_cast<State*>(p);
            const char* kind = props ? spa_dict_lookup(props, PW_KEY_MEDIA_CLASS) : nullptr;
            const char* name = props ? spa_dict_lookup(props, PW_KEY_NODE_NAME) : nullptr;
            const char* text = props ? spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION) : nullptr;
            if (!kind || !name || strcmp(kind, "Audio/Sink")) return;
            s.found.push_back(std::make_unique<Found>(Found{{name, text ? text : "", ""}}));
            Found& f = *s.found.back();
            if (s.cards && !strcmp(type, PW_TYPE_INTERFACE_Node)) f.node = static_cast<pw_node*>(pw_registry_bind(s.registry, id, type, PW_VERSION_NODE, 0));
            if (f.node) pw_node_add_listener(f.node, &f.hook, &nodeEvents, &f);
        };
        spa_hook coreHook{}, registryHook{};
        pw_core_add_listener(core, &coreHook, &coreEvents, &state);
        pw_registry_add_listener(state.registry, &registryHook, &registryEvents, &state);
        for (int round = 0; round < (cards ? 2 : 1) && !state.ended; ++round) { // finds them, then hears about their cards
            state.pending = pw_core_sync(core, PW_ID_CORE, 0);
            runBriefly(state.loop, state.ended);
        }
        for (auto& f : state.found) if (f->node) { spa_hook_remove(&f->hook); pw_proxy_destroy(reinterpret_cast<pw_proxy*>(f->node)); }
        spa_hook_remove(&registryHook);
        spa_hook_remove(&coreHook);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(state.registry));
        pw_core_disconnect(core);
    }
    if (context) pw_context_destroy(context);
    pw_main_loop_destroy(state.loop);
    if (!core) return {};
    std::vector<Sink> out;
    for (auto& f : state.found) out.push_back(std::move(f->sink));
    return out;
}

} // namespace

std::unique_ptr<Output> openPipewire(const std::string& target, int buffer, bool exclusive) { return std::make_unique<PipewireOutput>(target, buffer, exclusive); }
bool pipewireRuns() { return findSinks(false).has_value(); }
std::vector<Device> listPipewireDevices() { // card is a number
    std::vector<Device> out;
    if (auto sinks = findSinks(true)) for (auto& s : *sinks) if (s.name != "auto_null") out.push_back({"pipewire:" + s.name, s.description, s.card}); // that stands in while there is no other
    return out;
}

} // namespace lv::audio
