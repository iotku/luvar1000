#include "source.h"

#include <algorithm>
#include <cstdlib>

namespace lv::audio {
namespace {

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

std::string extension(const std::string& path) {
    const size_t dot = path.find_last_of("./");
    return dot == std::string::npos || path[dot] == '/' ? "" : lower(path.substr(dot + 1));
}

class ComponentSource : public Source {
    std::shared_ptr<bridge::WorkerClient> worker_;
    uint32_t handle_;
    TrackInfo info_;
    std::vector<bridge::Chunk> chunks_; // read but not yet returned, in reverse
    bool dop_;

    void close() {
        try { worker_->closeInput(handle_); } catch (const std::exception&) {} // a dead worker has closed it already
    }
    void fill() {
        chunks_ = worker_->readInput(handle_, 8192);
        std::reverse(chunks_.begin(), chunks_.end());
    }
    Format format(const bridge::Chunk& c) const { return {c.rate, c.channels, c.channelMask, info_.format.bits, dop_}; }

public:
    ComponentSource(std::shared_ptr<bridge::WorkerClient> worker, const std::string& component, const Track& track, bool dsd)
        : worker_(std::move(worker)), dop_(dsd) {
        auto o = worker_->openInput(component, bridge::toWinePath(track.path), track.subsong,
                                    (dsd ? bridge::kDsd : bridge::kPlayback) | bridge::kNoLooping);
        handle_ = o.handle;
        info_.length = o.length;
        info_.subsongs = std::max(1u, o.subsongs);
        info_.tech = o.tech;
        info_.canSeek = o.canSeek;
        info_.tags = std::move(o.tags);
        info_.gain.read(info_.tags);
        for (auto [from, to] : {std::pair{o.trackGain, &info_.gain.trackGain}, {o.albumGain, &info_.gain.albumGain},
                                {o.trackPeak, &info_.gain.trackPeak}, {o.albumPeak, &info_.gain.albumPeak}})
            if (!std::isnan(from)) *to = from;
        std::string bits, extra;
        for (auto& [name, value] : o.tech) {
            if (name == "codec") info_.codec = value;
            if (name == "bitspersample") bits = value;
            if (name == "bitspersample_extra") extra = value;
        }
        const long n = std::strtol(bits.c_str(), nullptr, 10);
        if (extra != "floating-point" && n > 0 && n <= 32) info_.format.bits = uint32_t(n);
        try {
            fill(); // the first block tells the format, and whether we really got DoP
        } catch (...) {
            close();
            throw;
        }
        if (chunks_.empty()) return;
        dop_ = dsd && isDop(chunks_.back());
        if (dop_) info_.format.bits = 24;
        info_.format = format(chunks_.back());
    }
    ~ComponentSource() override { close(); }

    static bool isDop(const bridge::Chunk& c) {
        if (c.frames() < 32) return false;
        for (size_t i = 0; i < 32; ++i) {
            for (uint32_t ch = 0; ch < c.channels; ++ch) {
                const auto marker = uint32_t(int32_t(c.samples[i * c.channels + ch] * 8388608.0)) >> 16 & 0xFF;
                if (marker != 0x05 && marker != 0xFA) return false;
                if (i && marker == (uint32_t(int32_t(c.samples[(i - 1) * c.channels] * 8388608.0)) >> 16 & 0xFF)) return false;
            }
        }
        return true;
    }

    void cameFrom(const std::string& file) { info_.component = file; }
    const TrackInfo& info() const override { return info_; }
    bool read(Block& out) override {
        while (!chunks_.empty() || (fill(), !chunks_.empty())) {
            bridge::Chunk c = std::move(chunks_.back());
            chunks_.pop_back();
            if (!c.frames()) continue;
            out.format = format(c);
            if (!out.format.mask) out.format.mask = defaultMask(c.channels);
            out.samples = std::move(c.samples);
            return true;
        }
        return false;
    }
    void seek(double seconds) override {
        worker_->seekInput(handle_, seconds);
        chunks_.clear();
    }
};

} // namespace

ComponentDecoders::ComponentDecoders(bridge::WorkerOptions options, std::vector<std::string> paths)
    : options_(std::move(options)), paths_(std::move(paths)) {}

std::shared_ptr<bridge::WorkerClient> ComponentDecoders::worker() {
    if (!worker_ || !worker_->alive()) worker_ = std::make_shared<bridge::WorkerClient>(options_);
    return worker_;
}

const ComponentDecoders::Component* ComponentDecoders::find(const std::string& path) {
    if (components_.empty()) {
        for (auto& p : paths_) {
            Component c{bridge::toWinePath(p), p, {}};
            for (auto& mask : worker()->listInputs(c.path).masks)
                for (size_t at = 0; at < mask.size();) {
                    const size_t end = std::min(mask.find(';', at), mask.size());
                    c.extensions.push_back(extension(mask.substr(at, end - at)));
                    at = end + 1;
                }
            components_.push_back(std::move(c));
        }
    }
    const std::string ext = extension(path);
    for (auto& c : components_)
        if (std::find(c.extensions.begin(), c.extensions.end(), ext) != c.extensions.end()) return &c;
    return nullptr;
}

bool ComponentDecoders::handles(const std::string& path) {
    std::lock_guard lock(mutex_);
    return !paths_.empty() && find(path);
}

std::unique_ptr<Source> ComponentDecoders::open(const Track& track, bool dsd) {
    std::lock_guard lock(mutex_);
    const Component* c = find(track.path);
    if (!c) throw Error("no component plays " + track.path);
    auto source = std::make_unique<ComponentSource>(worker(), c->path, track, dsd);
    if (dsd && !source->info().format.dop) source = std::make_unique<ComponentSource>(worker(), c->path, track, false);
    source->cameFrom(c->file);
    return source;
}

} // namespace lv::audio
