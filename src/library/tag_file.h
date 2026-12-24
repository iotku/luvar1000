// Reads and edits the tags inside music files, through TagLib.
#pragma once
#include "library.h"

namespace lv::library {

using Tags = std::vector<std::pair<std::string, std::string>>; // lower-case names; several values repeat the name

std::optional<Tags> readTags(const std::string& path); // nothing if TagLib does not know the format

// Sets each named field to the given values; no values removes it. Everything else in the file, such
// as pictures, stays. The change is made to a copy that then takes the file's place, so a crash or a
// full disk cannot damage the file. Throws Error, leaving the file as it was.
using TagChanges = std::map<std::string, std::vector<std::string>>;
void writeTags(const std::string& path, const TagChanges& changes);

} // namespace lv::library
