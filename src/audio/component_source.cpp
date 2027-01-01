#include "source.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>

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

TrackInfo describe(const bridge::OpenedInput& o) {
    TrackInfo i;
    i.length = o.length;
    i.subsongs = std::max(1u, o.subsongs);
    i.tech = o.tech;
    i.canSeek = o.canSeek;
    i.tags = o.tags;
    i.gain.read(i.tags);
    for (auto [from, to] : {std::pair{o.trackGain, &i.gain.trackGain}, {o.albumGain, &i.gain.albumGain},
                            {o.trackPeak, &i.gain.trackPeak}, {o.albumPeak, &i.gain.albumPeak}})
        if (!std::isnan(from)) *to = from;
    return i;
}

// Addresses may contain keys, which are not to be shown
template <class F> auto unnamed(const std::string& where, F f) {
    try { return f(); }
    catch (const std::exception& e) {
        std::string what = e.what();
        for (size_t at; (at = what.find(where)) != what.npos;) what.replace(at, where.size(), isStream(where) ? "the stream" : "the file");
        throw Error(what);
    }
}

// What a component only knows the way to: it told where, and what is there is played like any other file.
class ElsewhereSource : public Source {
    const std::string where_;
    std::unique_ptr<Source> source_;
    TrackInfo info_;

    template <class F> auto named(F f) const { return unnamed(where_, f); }

public:
    ElsewhereSource(const bridge::OpenedInput& o, const Track& track, bool dsd) : where_(o.elsewhere) {
        if (!isStream(where_) && where_[0] != '/') throw Error("the component points to something that cannot be played");
        source_ = named([&] { return openNative({where_, 0, 0, 0, {}, track.cancelled, o.headers, track.onlyKept, track.stream, dsd, false, track.lost}); });
        const TrackInfo theirs = describe(o);
        info_ = source_->info();
        if (info_.length <= 0) info_.length = theirs.length;
        if (!theirs.tags.empty()) info_.tags = theirs.tags;
        for (auto gain : {&ReplayGain::trackGain, &ReplayGain::albumGain, &ReplayGain::trackPeak, &ReplayGain::albumPeak})
            if (!std::isnan(theirs.gain.*gain)) info_.gain.*gain = theirs.gain.*gain;
    }
    const TrackInfo& info() const override { return info_; }
    bool read(Block& out) override { return named([&] { return source_->read(out); }); }
    void seek(double seconds) override { named([&] { source_->seek(seconds); }); }
};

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
    ComponentSource(std::shared_ptr<bridge::WorkerClient> worker, const bridge::OpenedInput& o, bool dsd)
        : worker_(std::move(worker)), handle_(o.handle), info_(describe(o)), dop_(dsd) {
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
    : ComponentDecoders([options = std::move(options), last = std::shared_ptr<bridge::WorkerClient>()]() mutable {
          if (!last || !last->alive()) last = std::make_shared<bridge::WorkerClient>(options);
          return last;
      }, std::move(paths)) {}
ComponentDecoders::ComponentDecoders(Start start, std::vector<std::string> paths) : start_(std::move(start)), paths_(std::move(paths)) {}

std::shared_ptr<bridge::WorkerClient> ComponentDecoders::worker() {
    return worker_ = start_();
}

const ComponentDecoders::Component* ComponentDecoders::find(const std::string& path) {
    if (components_.empty()) {
        for (auto& p : paths_) {
            Component c{p, p, {}};
            for (auto& mask : worker()->listInputs(c.path).masks)
                for (size_t at = 0; at < mask.size();) {
                    const size_t end = std::min(mask.find(';', at), mask.size());
                    c.extensions.push_back(extension(mask.substr(at, end - at)));
                    at = end + 1;
                }
            components_.push_back(std::move(c));
        }
    }
    if (isAddress(path)) {
        const std::string scheme = lower(path.substr(0, path.find("://")));
        if (const auto known = schemes_.find(scheme); known != schemes_.end()) return known->second;
        const Component* found = nullptr;
        for (auto& c : components_) if (!found && worker()->plays(c.path, path)) found = &c;
        if (found) schemes_[scheme] = found; // some know only certain addresses
        return found;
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

std::unique_ptr<Source> ComponentDecoders::tryOpen(const Track& track, bool dsd, bridge::OpenedInput& opened) {
    std::lock_guard lock(mutex_);
    const auto before = worker_;
    const auto start = std::chrono::steady_clock::now();
    try { return tryOnce(track, dsd, opened); }
    catch (const bridge::WorkerGone&) { // perhaps it was about to end anyway, for another reason than this track. A new one tells
        if (!before || worker_ != before || std::chrono::steady_clock::now() - start > std::chrono::seconds(1)) throw;
    }
    return tryOnce(track, dsd, opened);
}

std::unique_ptr<Source> ComponentDecoders::tryOnce(const Track& track, bool dsd, bridge::OpenedInput& opened) {
    const Component* c = find(track.path);
    if (!c) throw Error("no component plays " + track.path);
    std::unique_ptr<ComponentSource> source;
    for (const bool keep : {true, false}) {
        if (keep && !dsd) continue;
        source.reset();
        opened = worker()->openInput(c->path, track.path, track.subsong, (keep ? bridge::kDsd : bridge::kPlayback) | bridge::kNoLooping);
        if (!opened.elsewhere.empty()) return nullptr;
        source = std::make_unique<ComponentSource>(worker_, opened, keep);
        if (source->info().format.dop) break;
    }
    source->cameFrom(c->file);
    return source;
}

std::optional<bridge::OpenedInput> ComponentDecoders::known(const Track& track) {
    std::lock_guard lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    std::erase_if(known_, [&](auto& k) { return now - k.used > std::chrono::minutes(10); }); // some addresses expire
    for (auto& k : known_) if (k.path == track.path && k.subsong == track.subsong) { k.used = now; return k.opened; }
    return {};
}

std::unique_ptr<Source> ComponentDecoders::open(const Track& track, bool dsd) {
    const auto is = [&](const Known& k) { return k.path == track.path && k.subsong == track.subsong; };
    if (const auto before = known(track)) {
        try { return std::make_unique<ElsewhereSource>(*before, track, dsd); }
        catch (const std::exception&) {
            if (track.onlyKept || (track.cancelled && track.cancelled())) throw;
            std::lock_guard lock(mutex_);
            std::erase_if(known_, is);
        }
    } else if (track.onlyKept) throw Error("it does not play");
    bridge::OpenedInput opened;
    if (auto source = tryOpen(track, dsd, opened)) return source;
    auto source = std::make_unique<ElsewhereSource>(opened, track, dsd); // which may take a while, so without the lock
    if (isStream(opened.elsewhere)) {
        std::lock_guard lock(mutex_);
        std::erase_if(known_, is);
        known_.push_front({track.path, track.subsong, opened, std::chrono::steady_clock::now()});
        if (known_.size() > 8) known_.pop_back();
    }
    return source;
}

void ComponentDecoders::fetch(const std::string& address, const std::string& to, const std::function<bool()>& cancelled, const Tell& tell) {
    bridge::OpenedInput opened;
    if (tryOpen({address}, false, opened)) throw Error("its component does not say where the file is");
    const std::string& where = opened.elsewhere;
    unnamed(where, [&] {
        if (isStream(where)) return fetchFile(where, opened.headers, to, cancelled, tell);
        if (where[0] != '/') throw Error("the component points to something that is no file");
        std::error_code error;
        std::filesystem::copy_file(where, to, std::filesystem::copy_options::overwrite_existing, error);
        if (error) throw Error("cannot copy " + where + ": " + error.message());
    });
}

TrackInfo ComponentDecoders::about(const Track& track) {
    bridge::OpenedInput opened;
    const auto source = tryOpen(track, false, opened);
    return source ? source->info() : describe(opened);
}

bridge::Bytes ComponentDecoders::artwork(const std::string& address, const std::function<bool()>& unwanted) {
    std::shared_ptr<bridge::WorkerClient> from;
    std::string component;
    {
        std::lock_guard lock(mutex_);
        const Component* c = find(address);
        if (!c) return {};
        component = c->path;
        from = worker();
    }
    return from->findArtwork(component, address, unwanted);
}

} // namespace lv::audio
