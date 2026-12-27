// What the readers of layout files are made of.
#pragma once
#include "fcl.h"

#include <algorithm>
#include <stdexcept>

namespace lv::fcl {

struct Damaged : std::runtime_error { using std::runtime_error::runtime_error; };

// Hands out what is there, and throws instead of going past the end
class Reader {
    std::span<const uint8_t> left_;

public:
    explicit Reader(std::span<const uint8_t> data) : left_(data) {}
    size_t left() const { return left_.size(); }
    std::span<const uint8_t> take(size_t n) {
        if (n > left_.size()) throw Damaged("it ends too early");
        const auto out = left_.first(n);
        left_ = left_.subspan(n);
        return out;
    }
    uint32_t u32() { const auto b = take(4); return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24; }
    bool yes() { return take(1)[0]; }
    Guid guid() { Guid g; std::ranges::copy(take(16), g.bytes.begin()); return g; }
    std::span<const uint8_t> sized() { return take(u32()); }
    std::string text() { const auto b = sized(); return {b.begin(), b.end()}; }
    uint32_t count(size_t least) { // of things that take so many bytes at least
        const uint32_t n = u32();
        if (n > left() / least) throw Damaged("it ends too early");
        return n;
    }
    void version(uint32_t newest) { if (u32() > newest) throw Damaged("it is from a newer version"); }
};

} // namespace lv::fcl
