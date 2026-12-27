// Converts many tracks at once.
#pragma once
#include "converter.h"
#include "core/titleformat.h"

namespace lv::convert {

struct Job { std::vector<core::Track> tracks; std::string out; }; // several are joined

enum class Join { None, SameName, All };

// folder: empty puts each file beside its source. pattern: empty keeps names, and numbers the tracks of
// files that hold several. beside: right next to its source, whatever folder and the folders in the pattern say. Throws audio::Error if two would get the same name, unless that is what joins them.
std::vector<Job> plan(const std::vector<core::Track>& tracks, const std::string& folder, const std::string& pattern,
                      const Encoding& encoding, bool portable, Join join = Join::None, bool beside = false);

struct Progress { size_t done, total; std::string file; std::vector<std::string> warnings; std::string error; bool written = true; }; // of tracks; file: just written, or being joined
// progress comes from other threads, one call at a time. With a DSP chain, one file is done after the other.
// None of the files that are read is ever replaced, whatever the settings. False if any failed, or it was cancelled.
bool run(const std::vector<Job>& jobs, const Settings& settings, const Open& open, bridge::Processor* dsp, size_t threads,
         const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel);

} // namespace lv::convert
