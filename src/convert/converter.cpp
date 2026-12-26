#include "converter.h"
#include "audio/cue.h"
#include "audio/resampler.h"
#include "core/titleformat.h"
#include "library/file_operations.h"
#include "library/tag_file.h"

#include <filesystem>
#include <unistd.h>

namespace lv::convert {

using audio::Block;
using audio::Error;
namespace fs = std::filesystem;

namespace {

void copyTags(const core::Track& track, const std::string& file, bool changed, std::vector<std::string>& warnings) {
    library::TagChanges tags;
    for (auto& [name, value] : track.tags) {
        if (name == "encoder" || name == "cuesheet") continue;             // about the old file
        if (changed && name.rfind("replaygain_", 0) == 0) continue;        // no longer true
        tags[std::string(name)].emplace_back(value);
    }
    if (tags.empty()) return;
    try { library::writeTags(file, tags, true); return; }
    catch (const std::exception&) {} // find out which it cannot hold
    for (auto& tag : tags) {
        try { library::writeTags(file, {tag}, true); }
        catch (const std::exception&) { warnings.push_back("could not keep the tag \"" + tag.first + "\""); }
    }
}

} // namespace

std::vector<std::string> convert(const core::Track& track, const std::string& out, const Settings& settings, const Open& open,
                                 bridge::Processor* dsp, const std::atomic<bool>* cancel) {
    std::error_code error;
    if (fs::exists(out, error)) {
        if (fs::equivalent(out, track.path.str(), error)) throw Error("this would replace the original: " + out);
        if (!settings.replace) throw Error("already exists: " + out);
    }
    const audio::Track what{track.path, track.subsong, track.start, track.end, track.tags};
    auto source = audio::cutToTrack(open(what), what);
    const audio::TrackInfo info = source->info();
    if (info.format.dop) throw Error("cannot convert DSD that is kept as DoP");
    const double scale = settings.replayGain.scale(info.gain);
    const bool changed = scale != 1 || dsp;

    fs::create_directories(fs::path(out).parent_path(), error);
    if (error) throw Error("cannot create " + fs::path(out).parent_path().string() + ": " + error.message());
    const std::string temporary = library::makeTemporary(out, "converting");
    try {
        std::unique_ptr<Encoder> encoder;
        std::unique_ptr<audio::Resampler> resampler;
        audio::Format input; // of the encoder or the resampler before it
        Encoding encoding = settings.encoding;
        if (!encoding.bits) encoding.bits = info.format.bits ? (info.format.bits <= 16 ? 16 : info.format.bits <= 24 ? 24 : 32) : 0;
        bool again = false; // from the start, as a DSP gives another rate now
        const auto encode = [&](Block b) {
            if (!b.frames() || again) return;
            if (!encoder) {
                input = b.format;
                const auto& rates = formatInfo(encoding.format).rates;
                uint32_t rate = settings.rate ? settings.rate : input.rate;
                if (!rates.empty()) rate = audio::closestRate(rate, rates);
                audio::Format to = input;
                if (rate != input.rate && dsp && dsp->redirect(input.rate, rate)) { again = true; return; } // rather than convert twice
                if (rate != input.rate) {
                    resampler = std::make_unique<audio::Resampler>(input, rate);
                    to.rate = rate;
                    to.bits = 0;
                }
                encoder = std::make_unique<Encoder>(temporary, encoding, to);
            }
            if (!b.format.sameStream(input)) throw Error("the audio changes format midway in " + track.path);
            if (resampler) b = resampler->process(b);
            if (b.frames()) encoder->write(b);
        };
        const auto process = [&](std::vector<bridge::Chunk> in, uint32_t flags) {
            for (auto& c : dsp->process(in, flags).chunks) encode({{c.rate, c.channels, c.channelMask, 0, false}, std::move(c.samples)});
        };
        double seconds = 0;
        for (;;) {
            if (dsp) dsp->reset();
            seconds = 0;
            for (Block b; !again && source->read(b); b = {}) {
                if (cancel && *cancel) throw Error("stopped");
                seconds += b.seconds();
                if (scale != 1) {
                    for (double& v : b.samples) v *= scale;
                    b.format.bits = 0;
                }
                if (dsp) process({{b.format.rate, b.format.channels, b.format.mask, std::move(b.samples)}}, 0);
                else encode(std::move(b));
            }
            if (dsp && !again) process({}, bridge::kEndOfTrack | bridge::kFlush);
            if (!again) break;
            again = false;
            source = audio::cutToTrack(open(what), what);
        }
        // Decoders skip damaged parts, which is right for playing but must not pass for a good copy.
        if (seconds < info.length * 0.99 - 0.5) throw Error(track.path + " is damaged or cut short: only " + core::formatTime(seconds) + " of " + core::formatTime(info.length) + " could be read");
        if (!encoder) throw Error("no audio in " + track.path);
        if (resampler) if (const Block last = resampler->finish(); last.frames()) encoder->write(last);
        encoder->finish();
        encoder.reset();

        std::vector<std::string> warnings;
        copyTags(track, temporary, changed, warnings);
        try { library::copyPictures(track.path, temporary); }
        catch (const std::exception& e) { warnings.push_back(std::string("could not keep the pictures: ") + e.what()); }
        library::moveInto(temporary, out, settings.replace);
        return warnings;
    } catch (...) {
        unlink(temporary.c_str());
        throw;
    }
}

} // namespace lv::convert
