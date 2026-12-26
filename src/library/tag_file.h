// Reads and edits the tags inside music files, through TagLib.
#pragma once
#include "library.h"

#include <memory>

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

constexpr int kFront = 3, kBack = 4, kDisc = 6, kArtist = 8; // what a picture shows, by the numbers of ID3v2
struct PictureData {
    std::string bytes;
    int type = 0;
    std::string description, mime; // mime may be empty for one that is to be written
    bool front() const { return type == kFront; }
    bool operator==(const PictureData&) const = default;
};
std::vector<PictureData> readPictures(const std::string& path);
// Puts these in place of all pictures in the file, in the same careful way as writeTags. Throws Error, also if this kind of file
// cannot hold them all, leaving the file as it was.
void writePictures(const std::string& path, const std::vector<PictureData>& all);

struct PictureChange {
    int type = kFront;                        // artists of all kinds are one; -1: every picture
    std::shared_ptr<const std::string> bytes; // the new one, or none
};
bool sameType(int a, int b);
bool samePictures(const std::vector<PictureData>& a, const std::vector<PictureData>& b); // in any order, as WMA files have their own
std::vector<PictureData> changed(std::vector<PictureData> all, const std::vector<PictureChange>& changes);

// Adds the pictures in one file to another, which is still being made. Does nothing for formats
// that hold none.
void copyPictures(const std::string& from, const std::string& to);

} // namespace lv::library
