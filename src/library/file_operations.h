// Moves, renames and copies music files by their tags.
#pragma once
#include "library.h"

namespace lv::library {

// Beside the target, hidden from scans, with its extension. Creates the file. Throws Error.
std::string makeTemporary(const std::string& target, const char* kind);
// Gives a file its final name, never replacing another unless told to. Throws Error.
void moveInto(const std::string& temporary, const std::string& target, bool replace = false);

// problem: why it will not be done; empty if it will. ending: of a track on a server, how the name ends as far as that is known before, such as
// ".flac", or empty. What is fetched decides. cover: not the track at that address is meant, but its picture.
// conflict: that is because of another file with that name
struct FileMove { std::string from, to, problem; std::string ending{}; bool cover = false, conflict = false; };

// What would happen, without doing it. Files already in place are left out.
// sheets: those of the library, as the files that they name are needed where they are.
// others: when all music in a folder goes to one new folder, its other files, such as covers, go too.
// A folder that gets the tracks of one album from a server gets its cover, too, as cover.jpg.
std::vector<FileMove> planMoves(const std::vector<core::Track>& tracks, const Sheets& sheets, const std::string& folder,
                                const core::TitleFormat& pattern, bool others, bool portable = false, const core::TitleFormat* afar = nullptr); // afar: the pattern for tracks on a server, if theirs is another

struct MoveResult { std::map<std::string, std::string> done; std::vector<std::string> errors; }; // old and new paths. Covers are only there under their new one
// Writes what is at an address, or its cover, to a file that is there. Returns how the name ends, or an empty string to leave that. Throws std::exception.
using Fetch = std::function<std::string(const FileMove& move, const std::string& to)>;
// Skips those with problems. Tracks on servers can only be copied, with fetch. After a move, source folders that became empty are removed, except keep
// and what is above them.
MoveResult runMoves(const std::vector<FileMove>& moves, bool copy, const std::vector<std::string>& keep = {},
                    const std::function<void(size_t, size_t)>& progress = {}, const std::atomic<bool>* cancel = nullptr, const Fetch& fetch = {});

} // namespace lv::library
