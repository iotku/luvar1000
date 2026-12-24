// Moves, renames and copies music files by their tags.
#pragma once
#include "library.h"

namespace lv::library {

// Beside the target, hidden from scans, with its extension. Creates the file. Throws Error.
std::string makeTemporary(const std::string& target, const char* kind);
// Gives a file its final name, never replacing another unless told to. Throws Error.
void moveInto(const std::string& temporary, const std::string& target, bool replace = false);

struct FileMove { std::string from, to, problem; }; // problem: why it will not be done; empty if it will

// What would happen, without doing it. Files already in place are left out.
// library: everything known, to find the files that .cue sheets need where they are.
// others: when all music in a folder goes to one new folder, its other files, such as covers, go too.
std::vector<FileMove> planMoves(const std::vector<core::Track>& tracks, const std::vector<core::Track>& library, const std::string& folder,
                                const core::TitleFormat& pattern, bool others, bool portable = false);

struct MoveResult { std::map<std::string, std::string> done; std::vector<std::string> errors; }; // old and new paths
// Skips those with problems. After a move, source folders that became empty are removed, except keep
// and what is above them.
MoveResult runMoves(const std::vector<FileMove>& moves, bool copy, const std::vector<std::string>& keep = {},
                    const std::function<void(size_t, size_t)>& progress = {}, const std::atomic<bool>* cancel = nullptr);

} // namespace lv::library
