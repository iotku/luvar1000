// The rate conversion of resampler.h as a DSP that the user can choose.
#pragma once
#include "bridge/worker_client.h"
#include "resampler.h"

#include <map>
#include <memory>
#include <mutex>

namespace lv::audio {

struct ResamplerSettings {
    uint32_t rate = 48000;           // to convert to,
    uint32_t times = 0;              // unless this is 2 or 4: so many times the file's rate
    std::vector<uint32_t> untouched; // rates to leave as they are
    Resampler::Phase phase = Resampler::Phase::Linear;

    uint32_t wanted(uint32_t from) const; // from itself if it is left alone
    bool operator==(const ResamplerSettings&) const = default;
    bridge::Bytes preset() const;
    static ResamplerSettings from(const bridge::Bytes& preset); // the usual ones if it makes no sense
};

// What has the wanted rate already goes through untouched.
class ResamplerDsp : public bridge::Processor {
public:
    explicit ResamplerDsp(const ResamplerSettings& settings = {}) : settings_(settings) {}
    void set(const ResamplerSettings& settings); // from any thread, while it runs
    bridge::ProcessResult process(const std::vector<bridge::Chunk>& in, uint32_t flags = 0) override;
    void reset() override;
    bool redirect(uint32_t from, uint32_t to) override;

private:
    uint32_t target(uint32_t rate) const; // with mutex_ held
    void finish(std::vector<bridge::Chunk>& out);

    std::mutex mutex_;
    ResamplerSettings settings_;
    std::map<uint32_t, uint32_t> instead_; // of a wanted rate, one that whatever follows can take
    uint32_t last_ = 0; // what came out, if it was converted
    // Of the thread that calls process():
    std::unique_ptr<Resampler> resampler_; // null while audio goes through
    Format in_;
    uint32_t out_ = 0;
    Resampler::Phase phase_ = Resampler::Phase::Linear;
};

} // namespace lv::audio
