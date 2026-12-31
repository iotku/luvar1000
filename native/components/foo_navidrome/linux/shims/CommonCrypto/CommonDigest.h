// MD5 under the name that Apple's library has for it: the core asks for that wherever it is not Windows. The Subsonic
// protocol wants it for its tokens; it is good for nothing else. Written from RFC 1321, whose test values tests/md5_test.cpp has.
#pragma once
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

using CC_LONG = uint32_t;
#define CC_MD5_DIGEST_LENGTH 16

namespace lv::md5 {
// floor(2^32 * abs(sin(i + 1)))
inline constexpr std::array<uint32_t, 64> kSines = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
inline constexpr int kTurns[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};

inline void block(std::array<uint32_t, 4>& state, const unsigned char* from) {
    uint32_t words[16];
    for (size_t i = 0; i < 16; ++i)
        words[i] = uint32_t(from[i * 4]) | uint32_t(from[i * 4 + 1]) << 8 | uint32_t(from[i * 4 + 2]) << 16 | uint32_t(from[i * 4 + 3]) << 24;
    auto [a, b, c, d] = state;
    for (size_t i = 0; i < 64; ++i) {
        uint32_t mix = 0;
        size_t word = 0;
        switch (i / 16) {
        case 0: mix = (b & c) | (~b & d); word = i; break;
        case 1: mix = (d & b) | (~d & c); word = (5 * i + 1) % 16; break;
        case 2: mix = b ^ c ^ d; word = (3 * i + 5) % 16; break;
        default: mix = c ^ (b | ~d); word = (7 * i) % 16; break;
        }
        const uint32_t next = b + std::rotl(a + mix + kSines[i] + words[word], kTurns[i / 16][i % 4]);
        a = d; d = c; c = b; b = next;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}
} // namespace lv::md5

inline unsigned char* CC_MD5(const void* data, CC_LONG size, unsigned char* digest) {
    std::array<uint32_t, 4> state = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    const auto* from = static_cast<const unsigned char*>(data);
    size_t left = size;
    for (; left >= 64; left -= 64, from += 64) lv::md5::block(state, from);
    unsigned char end[128] = {}; // the rest, a 1 bit, zeros, and the length in bits
    if (left) std::memcpy(end, from, left);
    end[left] = 0x80;
    const size_t total = left < 56 ? 64 : 128;
    for (size_t i = 0; i < 8; ++i) end[total - 8 + i] = static_cast<unsigned char>(uint64_t(size) * 8 >> (8 * i));
    for (size_t at = 0; at < total; at += 64) lv::md5::block(state, end + at);
    for (size_t i = 0; i < 16; ++i) digest[i] = static_cast<unsigned char>(state[i / 4] >> (8 * (i % 4)));
    return digest;
}
