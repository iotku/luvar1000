#include "converter.h"
#include "program.h"
#include "audio/cue.h"
#include "audio/resampler.h"
#include "core/titleformat.h"
#include "library/file_operations.h"
#include "library/tag_file.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <unistd.h>

namespace lv::convert {

using audio::Block;
using audio::Error;
namespace fs = std::filesystem;

namespace {

bool isTrackGain(const std::string& name) { return name.rfind("replaygain_track_", 0) == 0; }

// The times at which the tracks begin in the joined file, in seconds
std::string cueSheet(const std::vector<core::Track>& tracks, const std::vector<double>& starts, const std::string& file, bool changed) {
    const auto quoted = [](std::string s) {
        for (char& c : s) c = c == '"' ? '\'' : c == '\n' || c == '\r' ? ' ' : c;
        return '"' + s + '"';
    };
    std::string out = "FILE " + quoted(fs::path(file).filename()) + " WAVE\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
        char text[64];
        std::snprintf(text, sizeof text, "  TRACK %02zu AUDIO\n", i + 1);
        out += text;
        std::map<std::string, std::string> all; // several values of a field
        for (auto& [name, value] : tracks[i].tags) all[std::string(name)] += (all.count(std::string(name)) && !all[std::string(name)].empty() ? ", " : "") + std::string(value);
        for (auto& [field, word] : {std::pair{"title", "TITLE"}, {"artist", "PERFORMER"}, {"composer", "SONGWRITER"}, {"genre", "REM GENRE"}, {"date", "REM DATE"},
                                    {"comment", "REM COMMENT"}, {"replaygain_track_gain", "REM REPLAYGAIN_TRACK_GAIN"}, {"replaygain_track_peak", "REM REPLAYGAIN_TRACK_PEAK"}})
            if (const auto at = all.find(field); at != all.end() && !(changed && isTrackGain(field))) out += std::string("    ") + word + " " + quoted(at->second) + "\n";
        const long long at = std::llround(starts[i] * 75); // the sheet's own unit
        std::snprintf(text, sizeof text, "    INDEX 01 %02lld:%02lld:%02lld\n", at / 75 / 60, at / 75 % 60, at % 75);
        out += text;
    }
    return out;
}

void copyTags(const core::Track& track, const std::string& sheet, const std::string& file, bool changed, std::vector<std::string>& warnings) {
    library::TagChanges tags;
    if (!sheet.empty()) tags["cuesheet"] = {sheet};
    for (auto& [name, value] : track.tags) {
        if (name == "encoder" || name == "cuesheet") continue;             // about the old file
        if (changed && name.rfind("replaygain_", 0) == 0) continue;        // no longer true
        tags[std::string(name)].emplace_back(value);
    }
    if (tags.empty()) return;
    try { library::writeTags(file, tags, true); return; }
    catch (const std::system_error&) { throw; } // as on a full disk: the sound may be damaged, too
    catch (const std::exception&) {} // find out which it cannot hold
    std::vector<std::string> lost;
    for (auto& tag : tags) {
        try { library::writeTags(file, {tag}, true); }
        catch (const std::system_error&) { throw; }
        catch (const std::exception&) { lost.push_back("could not keep the tag \"" + tag.first + "\""); }
    }
    if (lost.size() == tags.size() && lost.size() > 1) lost = {"could not keep the tags"}; // such as in a format of another program
    warnings.insert(warnings.end(), lost.begin(), lost.end());
}

} // namespace

core::Track joined(const std::vector<core::Track>& tracks) {
    core::Track out = tracks.at(0);
    if (tracks.size() == 1) return out;
    using Values = std::map<std::string, std::vector<std::string>>;
    const auto values = [](const core::Track& t) { Values v; for (auto& [name, value] : t.tags) v[std::string(name)].emplace_back(value); return v; };
    Values shared = values(out);
    for (size_t i = 1; i < tracks.size() && !shared.empty(); ++i) {
        const Values other = values(tracks[i]);
        std::erase_if(shared, [&](auto& tag) { const auto at = other.find(tag.first); return at == other.end() || at->second != tag.second; });
    }
    std::erase_if(shared, [](auto& tag) { return tag.first == "title" || tag.first == "tracknumber" || isTrackGain(tag.first); });
    if (const auto album = shared.find("album"); album != shared.end()) { const auto name = album->second; shared["title"] = name; }
    core::Fields::List tags;
    for (auto& [name, all] : shared) for (auto& value : all) tags.emplace_back(name, value);
    out.tags = tags;
    out.length = 0;
    for (auto& t : tracks) out.length += t.length;
    return out;
}

std::vector<std::string> convert(const std::vector<core::Track>& tracks, const std::string& out, const Settings& settings, const Open& open,
                                 bridge::Processor* dsp, const std::atomic<bool>* cancel, const std::function<void(size_t)>& read, const std::function<void(double)>& tell) {
    if (tracks.empty()) throw Error("nothing to convert");
    const bool join = tracks.size() > 1;
    std::error_code error;
    if (fs::exists(out, error)) {
        for (auto& t : tracks) if (fs::equivalent(out, t.path.str(), error)) throw Error("this would replace the original: " + out);
        if (!settings.replace) throw Error("already exists: " + out);
    }
    const auto start = [&](const core::Track& t) {
        const audio::Track what{t.path, t.subsong, t.start, t.end, t.tags, [cancel] { return cancel && *cancel; }};
        auto source = audio::cutToTrack(open(what), what);
        if (source->info().format.dop) throw Error("cannot convert DSD that is kept as DoP");
        return source;
    };
    auto source = start(tracks[0]); // the next to be read, if it is open already
    uint32_t bits = source->info().format.bits; // enough for all of them; 0 is floating point
    bool changed = dsp || settings.replayGain.scale(source->info().gain) != 1;
    for (size_t i = 1; i < tracks.size(); ++i) {
        const auto info = start(tracks[i])->info();
        bits = bits && info.format.bits ? std::max(bits, info.format.bits) : 0;
        changed |= settings.replayGain.scale(info.gain) != 1;
    }

    fs::create_directories(fs::path(out).parent_path(), error);
    if (error) throw Error("cannot create " + fs::path(out).parent_path().string() + ": " + error.message());
    const Encoding chosen = byProgram(settings.encoding);
    const bool custom = chosen.format == kCustom;
    if (custom) extension(chosen); // or it is of no use
    const std::string temporary = library::makeTemporary(out, "converting");
    // Programs get a finished WAV file, as they want to know the length at the start
    struct Wav { std::string path; ~Wav() { if (!path.empty()) unlink(path.c_str()); } } wav;
    try {
        if (custom) wav.path = library::makeTemporary(out + ".wav", "converting");
        const std::string& encoded = custom ? wav.path : temporary;
        std::unique_ptr<Encoder> encoder;
        std::unique_ptr<audio::Resampler> resampler;
        audio::Format input; // of the encoder or the resampler before it
        uint32_t rate = 0;   // of the encoder
        Encoding encoding = chosen;
        const uint32_t most = encoding.bits;
        if (custom) { encoding.format = "wav"; encoding.bits = 0; encoding.plain = true; }
        if (!encoding.bits) encoding.bits = bits ? (bits <= 16 ? 16 : bits <= 24 ? 24 : 32) : 0;
        if (custom && most && (!encoding.bits || encoding.bits > most)) encoding.bits = most;
        size_t at = 0;       // the track being read
        double given = 0;    // seconds, to the encoder
        bool again = false;  // from the start, as a DSP gives another rate now
        const auto finishResampler = [&] { if (resampler) if (const Block last = resampler->finish(); last.frames()) encoder->write(last); };
        const auto encode = [&](Block b) {
            if (!b.frames() || again) return;
            if (!encoder) {
                input = b.format;
                const auto& rates = formatInfo(encoding.format).rates;
                rate = settings.rate ? settings.rate : input.rate;
                if (!rates.empty()) rate = audio::closestRate(rate, rates);
                audio::Format to = input;
                if (rate != input.rate && dsp && dsp->redirect(input.rate, rate)) { again = true; return; } // rather than convert twice
                if (rate != input.rate) {
                    resampler = std::make_unique<audio::Resampler>(input, rate);
                    to.rate = rate;
                    to.bits = 0;
                }
                if (join && !bits) to.bits = 0; // whatever the first one has
                encoder = std::make_unique<Encoder>(encoded, encoding, to);
            }
            if (join && b.format.channels == input.channels && b.format.channels <= 2) b.format.mask = input.mask;
            if (!b.format.sameStream(input)) {
                if (!join) throw Error("the audio changes format midway in " + tracks[at].path);
                if (b.format.channels != input.channels || b.format.mask != input.mask) throw Error("cannot join tracks with different channels: " + tracks[at].path);
                finishResampler();
                input = b.format;
                resampler = input.rate == rate ? nullptr : std::make_unique<audio::Resampler>(input, rate);
            }
            given += b.seconds();
            if (resampler) b = resampler->process(b);
            if (b.frames()) encoder->write(b);
        };
        const auto process = [&](std::vector<bridge::Chunk> in, uint32_t flags) {
            for (auto& c : dsp->process(in, flags).chunks) encode({{c.rate, c.channels, c.channelMask, 0, false}, std::move(c.samples)});
        };
        std::vector<double> starts;
        double all = 0; // seconds that were read
        do {
            again = false;
            all = 0;
            if (dsp) dsp->reset();
            given = 0;
            starts.clear();
            for (at = 0; at < tracks.size() && !again; ++at) {
                if (!source) source = start(tracks[at]);
                const audio::TrackInfo info = source->info();
                const double scale = settings.replayGain.scale(info.gain);
                starts.push_back(given);
                double seconds = 0;
                for (Block b; !again && source->read(b); b = {}) {
                    if (cancel && *cancel) throw Error("stopped");
                    seconds += b.seconds();
                    if (tell) tell((all + seconds) * (custom ? 0.5 : 1));
                    if (scale != 1) {
                        for (double& v : b.samples) v *= scale;
                        b.format.bits = 0;
                    }
                    if (dsp) process({{b.format.rate, b.format.channels, b.format.mask, std::move(b.samples)}}, 0);
                    else encode(std::move(b));
                }
                source.reset();
                if (again) break;
                all += seconds;
                if (dsp) process({}, at + 1 == tracks.size() ? bridge::kEndOfTrack | bridge::kFlush : uint32_t(bridge::kEndOfTrack));
                // Decoders skip damaged parts, which is right for playing but must not pass for a good copy.
                if (seconds < info.length * 0.99 - 0.5) throw Error(tracks[at].path + " is damaged or cut short: only " + core::formatTime(seconds) + " of " + core::formatTime(info.length) + " could be read");
                if (!again && read) read(at + 1);
            }
        } while (again);
        if (!encoder) throw Error("no audio in " + tracks[0].path);
        finishResampler();
        encoder->finish();
        encoder.reset();
        if (custom) {
            if (fs::file_size(wav.path) > 0xffffffffu) throw Error("more than 4 GB of sound, which is too long for a program as the encoder");
            unlink(temporary.c_str()); // some ask before they replace a file
            runProgram(chosen.command, wav.path, temporary, cancel, [&](double part) { if (tell) tell(all * (1 + part) / 2); });
            if (tell) tell(all);
        }

        std::vector<std::string> warnings;
        copyTags(joined(tracks), join ? cueSheet(tracks, starts, out, changed) : "", temporary, changed, warnings);
        try {
            for (auto& t : tracks) { // the first that has any
                if (audio::isAddress(t.path)) {
                    const auto pictures = settings.pictures ? settings.pictures(t) : std::vector<library::PictureData>{};
                    if (pictures.empty()) continue;
                    library::writePictures(temporary, pictures);
                } else if (join && library::readPictures(t.path).empty()) continue;
                else library::copyPictures(t.path, temporary);
                break;
            }
        } catch (const std::system_error&) { throw; // see copyTags()
        } catch (const std::exception& e) { warnings.push_back(std::string("could not keep the pictures: ") + e.what()); }
        library::moveInto(temporary, out, settings.replace);
        return warnings;
    } catch (...) {
        unlink(temporary.c_str());
        throw;
    }
}

} // namespace lv::convert
