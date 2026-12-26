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
// What makes tags that are like the first be like the second.
TagChanges difference(const Tags& from, const Tags& to);
// direct: change the file itself, for one that is still being made.
void writeTags(const std::string& path, const TagChanges& changes, bool direct = false);

// The tags of an MP3 file may have several forms, also at once. Editing keeps those that are there.
enum TagKind : unsigned { kId3v1 = 1, kId3v2 = 2, kApe = 4 };
struct Mp3Tags {
    unsigned kinds = 0; // of TagKind
    int version = 4;    // of ID3v2: 3 or 4
    bool operator==(const Mp3Tags&) const = default;
};
void setNewTags(Mp3Tags style); // for files that have none yet. At first ID3v2.4 and ID3v1
Mp3Tags mp3Tags(const std::string& path);
// Puts all tags into these forms, and removes the others. Of ID3v1 alone, only what fits stays. Throws
// Error, leaving the file as it was, also if ID3v2.3 cannot hold something.
void setMp3Tags(const std::string& path, Mp3Tags want);

struct PictureData { std::string bytes; bool front = false; int type = 0; }; // type: what it shows, by the numbers of ID3v2, such as 3 for the front
std::vector<PictureData> readPictures(const std::string& path);

// Adds the pictures in one file to another, which is still being made. Does nothing for formats
// that hold none.
void copyPictures(const std::string& from, const std::string& to);

} // namespace lv::library
