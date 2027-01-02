// What the player knows about a track.
#pragma once
#include "fields.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lv::core {

struct Track {
    // Only allocated for cue-sheet parts and multi-subsong files so normal tracks stay 64 bytes (one cache line).
    struct Part {
        std::atomic<uint32_t> users{1};
        uint32_t subsong = 0;
        Path sheet; // the .cue file this track is from, if any
        double start = 0, end = 0; // part of the file in seconds, for cue sheets; end 0 means the rest
    };
    class PartPtr {
    public:
        PartPtr() = default;
        explicit PartPtr(Part* p) noexcept : p_(p) {}
        PartPtr(const PartPtr& other) noexcept : p_(other.p_) { if (p_) p_->users.fetch_add(1, std::memory_order_relaxed); }
        PartPtr(PartPtr&& other) noexcept : p_(std::exchange(other.p_, nullptr)) {}
        PartPtr& operator=(PartPtr other) noexcept { std::swap(p_, other.p_); return *this; }
        ~PartPtr() { if (p_ && p_->users.fetch_sub(1, std::memory_order_acq_rel) == 1) delete p_; }
        const Part* get() const noexcept { return p_; }
        explicit operator bool() const noexcept { return p_ != nullptr; }
        Part* unique() {
            if (!p_) p_ = new Part;
            else if (p_->users.load(std::memory_order_acquire) != 1) {
                auto* copy = new Part;
                copy->subsong = p_->subsong;
                copy->sheet = p_->sheet;
                copy->start = p_->start;
                copy->end = p_->end;
                *this = PartPtr(copy);
            }
            return p_;
        }
        void dropIfEmpty() {
            if (p_ && p_->subsong == 0 && p_->sheet.empty() && p_->start == 0 && p_->end == 0) *this = {};
        }

    private:
        Part* p_ = nullptr;
    };

    Path path;
    Fields tags; // lower-case names; several values repeat the name
    Fields info; // about the audio: codec, bitrate, samplerate, channels...
    PartPtr part_;
    double length = 0;     // seconds; 0 if unknown
    int64_t size = -1;     // bytes; -1 if unknown
    int64_t modified = 0;  // seconds since 1970
    int64_t added = 0;     // to the library; 0 if it is not in there

    const Path& sheet() const { static const Path empty; return part_ ? part_.get()->sheet : empty; }
    uint32_t subsong() const { return part_ ? part_.get()->subsong : 0; }
    double start() const { return part_ ? part_.get()->start : 0; }
    double end() const { return part_ ? part_.get()->end : 0; }
    void setSheet(Path sheet) {
        if (!part_ && sheet.empty()) return;
        part_.unique()->sheet = std::move(sheet);
        part_.dropIfEmpty();
    }
    void setSubsong(uint32_t subsong) {
        if (!part_ && subsong == 0) return;
        part_.unique()->subsong = subsong;
        part_.dropIfEmpty();
    }
    void setStart(double start) {
        if (!part_ && start == 0) return;
        part_.unique()->start = start;
        part_.dropIfEmpty();
    }
    void setEnd(double end) {
        if (!part_ && end == 0) return;
        part_.unique()->end = end;
        part_.dropIfEmpty();
    }

    std::vector<std::string> values(std::string_view tag) const;
    std::optional<std::string_view> information(std::string_view name) const;
    bool has(std::string_view tag) const;
    Track detached() const;
    Track detached(Packer& packer) const; // for many: what they have in common is kept once
};
static_assert(sizeof(Track) <= 64);

} // namespace lv::core
