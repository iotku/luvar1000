#include "check.h"

namespace lv::native {

DecoderPlugin decoder_template();

void ownTests() {
    std::string file = "TMPL";
    const auto number = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) file += char(v >> (8 * i)); };
    number(44100, 4);
    number(2, 4);
    Samples samples = noise(30000 * 2);
    for (double& s : samples) { s = std::round(s * 32768) / 32768; number(uint32_t(int32_t(s * 32768)), 2); }
    checkDecoder(decoder_template(), temporary("a.tmpl", file), {44100, 2, 3, 16, false}, samples);
}

} // namespace lv::native
