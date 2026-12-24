#include "output.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace lv::audio {

std::string rateName(uint32_t rate) {
    char text[32];
    std::snprintf(text, sizeof text, "%g kHz", rate / 1000.0);
    return text;
}

uint32_t usbBits(std::istream& in, const std::string& format, uint32_t channels, uint32_t rate) {
    struct { std::string format; uint32_t channels = 0, bits = 0; bool rate = false; } now; // one alternate setting
    uint32_t least = 0;
    bool playback = false;
    const auto finish = [&] {
        if (playback && now.format == format && now.channels == channels && now.rate && now.bits) least = least ? std::min(least, now.bits) : now.bits;
        now = {};
    };
    for (std::string line; std::getline(in, line);) {
        const size_t at = line.find_first_not_of(' ');
        if (at == std::string::npos) continue;
        if (at == 0 || line.compare(at, 7, "Altset ") == 0) finish();
        if (at == 0) playback = line.rfind("Playback", 0) == 0;
        const size_t colon = line.find(": ", at);
        if (colon == std::string::npos) continue;
        const std::string name = line.substr(at, colon - at), value = line.substr(colon + 2);
        if (name == "Format") now.format = value;
        if (name == "Channels") now.channels = uint32_t(std::atoi(value.c_str()));
        if (name == "Bits") now.bits = uint32_t(std::atoi(value.c_str()));
        if (name == "Rates") {
            now.rate = value.find("continuous") != std::string::npos;
            std::istringstream list(value);
            for (std::string r; std::getline(list, r, ',');) now.rate |= uint32_t(std::atoi(r.c_str())) == rate;
        }
    }
    finish();
    return least;
}

double Quantiser::uniform() { // xorshift; 0..1
    random_ ^= random_ << 13;
    random_ ^= random_ >> 7;
    random_ ^= random_ << 17;
    return double(random_ >> 11) * 0x1p-53;
}

void Quantiser::convert(const Block& in, uint32_t bits, std::vector<int32_t>& out) {
    const double scale = std::ldexp(1.0, int(bits) - 1), top = scale - 1;
    const bool dither = !in.format.dop && bits <= 24 && (in.format.bits == 0 || in.format.bits > bits);
    out.resize(in.samples.size());
    for (size_t i = 0; i < out.size(); ++i) {
        double v = in.samples[i] * scale;
        if (dither) v += uniform() - uniform(); // triangular, 2 LSB wide
        v = std::isnan(v) ? 0 : std::clamp(std::nearbyint(v), -scale, top);
        out[i] = int32_t(uint32_t(int32_t(v)) << (32 - bits));
    }
}

Block silence(const Format& format, size_t frames, const Block& after) {
    Block b{format, std::vector<double>(frames * format.channels)};
    if (!format.dop) return b;
    bool high = true; // next marker is 0xFA
    if (after.frames()) high = int32_t(after.samples.back() * 8388608.0) >= 0;
    for (size_t i = 0; i < frames; ++i, high = !high)
        for (uint32_t c = 0; c < format.channels; ++c)
            b.samples[i * format.channels + c] = double(int32_t(high ? 0xFFFA6969 : 0x00056969)) / 8388608.0;
    return b;
}

} // namespace lv::audio
