#include "ring_output.h"

#include <jack/jack.h>

#include <algorithm>
#include <cstring>

namespace lv::audio {
namespace {

class JackOutput : public RingOutput {
    jack_client_t* client_ = nullptr;
    std::vector<jack_port_t*> ports_;
    std::vector<float*> buffers_; // callback only

    static int onProcess(jack_nframes_t frames, void* self) { // real-time thread
        auto& o = *static_cast<JackOutput*>(self);
        for (size_t c = 0; c < o.ports_.size(); ++c) o.buffers_[c] = static_cast<float*>(jack_port_get_buffer(o.ports_[c], frames));
        const size_t got = o.take(frames, [&](size_t i, const float* in) { for (size_t c = 0; c < o.buffers_.size(); ++c) o.buffers_[c][i] = in[c]; });
        for (float* b : o.buffers_) std::fill(b + got, b + frames, 0.0f);
        return 0;
    }

    void close() {
        if (client_) jack_client_close(client_);
        client_ = nullptr;
        ports_.clear();
    }

    void connectPorts() {
        const char** found = jack_get_ports(client_, nullptr, JACK_DEFAULT_AUDIO_TYPE, JackPortIsPhysical | JackPortIsInput);
        size_t count = 0;
        while (found && found[count]) ++count;
        for (size_t i = 0; i < count; ++i) {
            if (ports_.size() == 1 ? i < 2 : i < ports_.size()) // mono on both sides
                jack_connect(client_, jack_port_name(ports_[ports_.size() == 1 ? 0 : i]), found[i]);
        }
        jack_free(found);
    }

protected:
    double deviceDelay() override {
        if (failed_ || ports_.empty()) return 0;
        jack_latency_range_t range{};
        jack_port_get_latency_range(ports_[0], JackPlaybackLatency, &range);
        return double(range.max) / format_.rate;
    }
    std::string failure() override { return "the JACK server stopped or changed its rate"; }

public:
    ~JackOutput() override { close(); }

    Format open(const Format& f) override {
        if (f.dop) throw CannotPlay("DSD needs direct access to the device: choose a hw: one");
        close();
        client_ = jack_client_open(APP_NAME, JackNoStartServer, nullptr);
        if (!client_) throw Error("no JACK server is running");
        Format ours = f;
        ours.rate = jack_get_sample_rate(client_);
        if (ours.rate != f.rate) ours.bits = 0;
        allocate(ours);
        for (uint32_t c = 0; c < f.channels; ++c) {
            auto port = jack_port_register(client_, ("out_" + std::to_string(c + 1)).c_str(), JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
            if (!port) throw Error("JACK refused a port");
            ports_.push_back(port);
        }
        buffers_.resize(f.channels);
        jack_set_process_callback(client_, onProcess, this);
        jack_on_shutdown(client_, [](void* self) { static_cast<JackOutput*>(self)->fail(); }, this);
        jack_set_sample_rate_callback(client_, [](jack_nframes_t rate, void* self) {
            auto& o = *static_cast<JackOutput*>(self);
            if (rate != o.format_.rate) o.fail();
            return 0;
        }, this);
        if (jack_activate(client_)) throw Error("cannot start with JACK");
        connectPorts();
        return ours;
    }
    std::string rateReason() const override { return "JACK runs at " + rateName(format_.rate); }
    std::vector<Condition> conditions(const Format&) const override { return {{"Direct access to the device", false, "JACK may mix in other sound"}}; }
    std::string brief() const override { return "JACK"; }
    uint32_t deviceRate() const override { return format_.rate; }
    std::string description() const override { return "JACK, " + rateName(format_.rate); }
};

} // namespace

std::unique_ptr<Output> openJack() { return std::make_unique<JackOutput>(); }

} // namespace lv::audio
