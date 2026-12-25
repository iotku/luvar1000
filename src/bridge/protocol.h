// Bridge protocol v4. Compiled by both the native client and the Wine worker,
// so it must stay plain C++17 with no platform headers. See docs/bridge-protocol.md.
#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace lv::bridge {

static_assert(sizeof(float) == 4 && sizeof(double) == 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "The bridge protocol assumes a little-endian host"
#endif

constexpr uint32_t kMagic = 0x3252564C; // "LVR2"
constexpr uint32_t kVersion = 4;
constexpr uint32_t kMaxPayload = 64u << 20;
constexpr uint32_t kMaxChannels = 32;
constexpr size_t kGuidSize = 16;

enum class Msg : uint32_t {
    Hello = 1, ListDsps, SetChain, Process, Reset, GetPreset, SetPreset, Configure, Quit,
    ListInputs = 20, OpenInput, ReadInput, SeekInput, CloseInput,
    ListSettings = 30, OpenSettings, RaiseWindow,
    Ok = 100, Error, DspList, Audio, Preset, InputList, InputOpened, SettingsList, SettingsClosed,
    PresetChanged = 200,
};

enum ProcessFlags : uint32_t { kEndOfTrack = 1, kFlush = 2 };
enum InputFlags : uint32_t { kNoSeeking = 1, kNoLooping = 2, kPlayback = 4, kDop = 64 }; // the SDK's values
// The SACD decoders send PCM whenever kPlayback is set, and older ones ignore kDop. This asks
// them for DSD as DoP. The second bit is private to those decoders.
constexpr uint32_t kDsd = kDop | 1u << 17;

struct Header {
    uint32_t magic, type, id, size;
};
static_assert(sizeof(Header) == 16);

using Bytes = std::vector<uint8_t>;

// Interleaved samples. f64 on the wire: it holds 32-bit integer sources exactly and
// is the native sample type of 64-bit components.
struct Chunk {
    uint32_t rate = 0, channels = 0, channelMask = 0;
    std::vector<double> samples;
    size_t frames() const { return channels ? samples.size() / channels : 0; }
};

struct ProtocolError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Writer {
public:
    Bytes data;
    void raw(const void* p, size_t n) {
        auto b = static_cast<const uint8_t*>(p);
        data.insert(data.end(), b, b + n);
    }
    void u32(uint32_t v) { raw(&v, 4); }
    void f64(double v) { raw(&v, 8); }
    void str(const std::string& s) { u32(uint32_t(s.size())); raw(s.data(), s.size()); }
    void blob(const Bytes& b) { u32(uint32_t(b.size())); raw(b.data(), b.size()); }
    void chunks(const std::vector<Chunk>& list) {
        u32(uint32_t(list.size()));
        for (const auto& c : list) {
            u32(c.rate); u32(c.channels); u32(c.channelMask); u32(uint32_t(c.frames()));
            raw(c.samples.data(), c.frames() * c.channels * sizeof(double));
        }
    }
};

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), left_(n) {}
    explicit Reader(const Bytes& b) : Reader(b.data(), b.size()) {}
    size_t left() const { return left_; }
    void raw(void* out, size_t n) {
        if (n > left_) throw ProtocolError("payload is truncated");
        if (n) std::memcpy(out, p_, n);
        p_ += n; left_ -= n;
    }
    uint32_t u32() { uint32_t v; raw(&v, 4); return v; }
    double f64() { double v; raw(&v, 8); return v; }
    // A count of items that each take at least minSize bytes; bounds allocations.
    uint32_t count(size_t minSize) {
        uint32_t n = u32();
        if (n > left_ / minSize) throw ProtocolError("item count exceeds payload");
        return n;
    }
    std::string str() { std::string s(count(1), '\0'); raw(s.data(), s.size()); return s; }
    Bytes blob() { Bytes b(count(1)); raw(b.data(), b.size()); return b; }
    std::vector<Chunk> chunks() {
        std::vector<Chunk> list(count(16));
        for (auto& c : list) {
            c.rate = u32(); c.channels = u32(); c.channelMask = u32();
            uint32_t frames = u32();
            if (!c.rate || !c.channels || c.channels > kMaxChannels) throw ProtocolError("bad chunk format");
            uint64_t n = uint64_t(frames) * c.channels;
            if (n > left_ / sizeof(double)) throw ProtocolError("chunk exceeds payload");
            c.samples.resize(size_t(n));
            raw(c.samples.data(), size_t(n) * sizeof(double));
        }
        return list;
    }
    void end() const { if (left_) throw ProtocolError("unexpected trailing bytes"); }

private:
    const uint8_t* p_;
    size_t left_;
};

inline Header makeHeader(Msg t, uint32_t id, size_t size) {
    if (size > kMaxPayload) throw ProtocolError("message too large");
    return {kMagic, uint32_t(t), id, uint32_t(size)};
}
inline void checkHeader(const Header& h) {
    if (h.magic != kMagic) throw ProtocolError("bad frame magic");
    if (h.size > kMaxPayload) throw ProtocolError("frame too large");
}

} // namespace lv::bridge
