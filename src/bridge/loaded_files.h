// Some components write a DLL of their own into the Wine prefix, then load it, when the first of their DSPs in a process starts,
// shows its window, or is asked for its default preset. Windows allows no writing to a DLL that is loaded, so they fail as soon as another process has it, such as the
// one of playback during a conversion.
// With a copy in its place, the other process keeps the file that it has, and there is one that can be written.
#pragma once
#include <string>
#include <sys/types.h>

namespace lv::bridge {

// Does this for all DLLs among the prefix's user files that workers have loaded, other than those in the process group `own`.
// Workers are known by a part of their command line. Returns how many there were; what cannot be replaced stays
size_t freeLoadedFiles(const std::string& winePrefix, pid_t own, const std::string& worker = "luvar-worker");

} // namespace lv::bridge
