// Finds what a playlist from another computer lists, such as C:\Music\Album\Song.flac
#pragma once
#include "track.h"

#include <functional>
#include <map>
#include <unordered_map>

namespace lv::core {

bool isWindowsPath(std::string_view path); // C:\..., C:/... or \\server\...

class MovedFiles {
public:
    // folder: where the playlist is. exists: whether there is such a file.
    MovedFiles(const std::vector<Track>& library, std::string folder, std::function<bool(const std::string&)> exists);
    // Where a file is now, or empty. In the library by its last folders and name, whatever their case, and its length
    // or size, if these are known; otherwise in the playlist's folder or one above, by a part of its path.
    std::string find(const Track& listed);

private:
    const std::vector<Track>& library_;
    std::string folder_;
    std::function<bool(const std::string&)> exists_;
    std::unordered_multimap<std::string, size_t> byName_;
    std::vector<std::pair<std::string, std::string>> places_; // folders there, and here
    std::map<std::string, bool> missing_; // folders there that are not here
};

// Which of the tracks in a file is listed; null if that is not known or means all of them.
const Track* choose(const std::vector<const Track*>& inFile, const Track& listed);

} // namespace lv::core
