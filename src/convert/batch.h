// Converts many tracks at once.
#pragma once
#include "converter.h"
#include "core/titleformat.h"

namespace lv::convert {

struct Job { std::vector<core::Track> tracks; std::string out; }; // several are joined

enum class Join { None, SameName, All };

// folder: empty puts each file beside its source. pattern: empty keeps names, and numbers the tracks of
// files that hold several. Throws audio::Error if two would get the same name, unless that is what joins them.
std::vector<Job> plan(const std::vector<core::Track>& tracks, const std::string& folder, const std::string& pattern,
                      const std::string& format, bool portable, Join join = Join::None);

struct Progress { size_t done, total; std::string file; std::vector<std::string> warnings; std::string error; bool written = true; }; // of tracks; file: just written, or being joined
// progress comes from other threads, one call at a time. With a DSP chain, one file is done after the other.
// False if any failed, or it was cancelled.
bool run(const std::vector<Job>& jobs, const Settings& settings, const Open& open, bridge::Processor* dsp, size_t threads,
         const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel);

} // namespace lv::convert
