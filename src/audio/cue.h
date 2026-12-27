// Cue sheets: one file, or a few, holding the tracks of an album.
#pragma once
#include "source.h"

namespace lv::audio {

// Tracks of a .cue file, or of an audio file with a cue sheet in its tags, or in FLAC's own block. Empty if path is neither.
// Throws Error if a .cue file has no playable tracks.
std::vector<Track> cueTracks(const std::string& path);

// path is the sheet's own. An embedded sheet always means the file it is in.
std::vector<Track> parseCue(std::string text, const std::string& path, bool embedded);

// Of FLAC's CUESHEET block, which holds numbers and places, but no names. Empty if there is none, or only one track.
std::vector<Track> blockTracks(const std::string& path);

// Limits a source to the track's part of the file, and applies the track's tags.
std::unique_ptr<Source> cutToTrack(std::unique_ptr<Source> source, const Track& track);

} // namespace lv::audio
