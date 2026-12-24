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
// direct: change the file itself, for one that is still being made.
void writeTags(const std::string& path, const TagChanges& changes, bool direct = false);

struct PictureData { std::string bytes; bool front = false; };
std::vector<PictureData> readPictures(const std::string& path);

// Adds the pictures in one file to another, which is still being made. Does nothing for formats
// that hold none.
void copyPictures(const std::string& from, const std::string& to);

} // namespace lv::library
