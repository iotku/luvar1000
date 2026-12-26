// All DSPs and decoders of our own that are in this build. For the player; plugins need only native.h.
#pragma once
#include "native.h"

namespace lv::native {

const std::vector<DspPlugin>& dsps(); // by name
const DspPlugin* findDsp(const std::string& id);
std::unique_ptr<Dsp> makeDsp(const DspPlugin& plugin, const bridge::Bytes& preset);

std::vector<DecoderPlugin> decoders();
std::vector<std::string> decoderExtensions(); // of all of them
std::unique_ptr<audio::Source> openDecoder(const audio::Track& track); // null if none is for such a file. Throws if it cannot be played
void addDecoder(DecoderPlugin plugin); // for tests. Not while files are opened

} // namespace lv::native
