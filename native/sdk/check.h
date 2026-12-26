// For the test.cpp of a plugin, which defines ownTests(). The checks that all plugins share have run before that.
#pragma once
#include "native.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

namespace lv::native {

using Samples = std::vector<double>;

Samples noise(size_t count, unsigned seed = 1);                 // within -0.5..0.5
Samples sine(double frequency, uint32_t rate, uint32_t channels, double seconds, double level = 0.1);
double loudness(const Samples& samples, size_t from = 0);       // mean square, in dB
// Everything that comes out, at once or in pieces of all sizes
Samples run(Dsp& dsp, const Samples& in, uint32_t rate, uint32_t channels, bool pieces = false, uint32_t flags = bridge::kEndOfTrack | bridge::kFlush);

// Checks a decoder with a file of which the samples are known: what comes out, seeking to the sample, and that damaged
// copies of it do no harm. allowed: how far samples may be off, for lossy formats
void checkDecoder(const DecoderPlugin& plugin, const std::string& path, const audio::Format& format, const Samples& samples, double allowed = 0);
std::string temporary(const std::string& name, const std::string& content); // a file in a folder of this test's own; its path

void ownTests(); // yours

} // namespace lv::native
