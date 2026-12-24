// File names made from tags, for converting, moving and copying.
#pragma once
#include "titleformat.h"

namespace lv::core {

// The pattern's own "/" separate folders; those in tags become "-". The result is relative, has no
// extension, and never leaves the folder it is used in. Throws std::runtime_error if nothing is left.
// portable: also replaces what Windows does not allow, for FAT drives and network shares.
std::string fileName(const TitleFormat& pattern, const Track& track, bool portable = false);

} // namespace lv::core
