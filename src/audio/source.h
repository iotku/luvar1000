// Where audio comes from: files decoded natively, or through a Windows component.
#pragma once
#include "bridge/worker_client.h"
#include "replaygain.h"

#include <chrono>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lv::audio {

struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

struct Format {
    uint32_t rate = 0, channels = 0;
    uint32_t mask = 0; // WAVEFORMATEXTENSIBLE speaker bits; samples are in that order
    uint32_t bits = 0; // integer precision of the samples; 0 means floating point
    bool dop = false;  // DSD packed as DoP: 24-bit, and any change to a sample destroys it
    bool operator==(const Format&) const = default;
    // Whether a device can go from one to the other without being reopened.
    bool sameStream(const Format& o) const { return rate == o.rate && channels == o.channels && mask == o.mask && dop == o.dop; }
};

// Samples are doubles in -1..1, which hold integers of up to 32 bits exactly.
struct Block {
    Format format;
    std::vector<double> samples; // interleaved
    size_t frames() const { return format.channels ? samples.size() / format.channels : 0; }
    double seconds() const { return format.rate ? double(frames()) / format.rate : 0; }
};

struct TrackInfo {
    Format format; // of the first block; bits may be refined once decoding starts
    double length = 0; // seconds; 0 if unknown
    bool canSeek = false;
    std::string codec;
    Fields tags{};
    ReplayGain gain{};
    uint32_t subsongs = 1; // in the file
    Fields tech{};         // from components: what they say about the audio
    std::string component{}; // the file of the one that decodes; empty for the built-in decoder
    bool divided = false;    // FLAC: has a CUESHEET block with several tracks, see blockTracks()
    bool kept = false;       // comes from a server, and is copied here while it plays; see Track::onlyKept
    std::vector<std::string> streams{}; // what to call each, by describe(). None: the decoder does not say
    int stream = 0;                     // the one that is read
};

std::string codecName(std::string codec); // as people know it: MP3, PCM, DSD
const char* lossyName(const std::string& codec); // of a lossy format, by what FFmpeg or a component calls it; else null
// Such as "MP3 / CBR, 128 kbps, 44100Hz, 2ch", without what is empty or 0
std::string describe(const std::string& codec, const std::string& profile, double kbps, uint32_t rate, uint32_t channels);

class Source {
public:
    virtual ~Source() = default;
    virtual const TrackInfo& info() const = 0;
    virtual bool read(Block& out) = 0;       // false at the end; blocks are never empty
    virtual std::shared_ptr<const Fields> song() const { return nullptr; } // what a radio station plays now, if it says so
    virtual void seek(double seconds) = 0;   // native files: exact to the sample; works after the end too
};

struct Track {
    std::string path;
    uint32_t subsong = 0;
    double start = 0, end = 0; // part of the file, in seconds; end 0 means all of the rest
    Fields tags{};             // replace the file's own
    std::function<bool()> cancelled{}; // asked while waiting for a server
    std::string headers{};     // to send to it, each ending in a line break
    bool onlyKept = false;     // what plays from a server is read along, at its pace; it is not asked for anything. Throws Error if there is none
    int stream = -1;           // which of TrackInfo::streams; -1 leaves that to the decoder
    bool dsd = false;          // DSD is to be kept, as DoP, where the file has it. For openNative() and openFfmpeg()
    bool pcm = false;          // from the player: the output does not take this file's DSD, so whoever opens it is to convert it
    std::function<void(const std::string& why)> lost{}; // told before each attempt to connect again, and with "" once that worked. By the thread that reads
    bool strict = false;       // to check the file: read() throws at the end if parts of it were damaged, and FFmpeg compares checksums
};

inline uint32_t defaultMask(uint32_t channels) { // the usual speakers for that many channels
    constexpr uint32_t masks[] = {0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F};
    return channels < std::size(masks) ? masks[channels] : 0;
}

std::unique_ptr<Source> openNative(const Track& track); // a decoder in native/ if one is for such files, else FFmpeg
std::unique_ptr<Source> openFfmpeg(const Track& track); // always that

void setFfmpegOptions(std::set<std::string> on); // those of ffmpegOptions(), from the next file on. Thread-safe

// How to reach servers, from the next connection on. Not for what components do themselves.
struct Network {
    std::optional<std::string> proxy{}; // as "server:port", perhaps with "user:password@" before; empty: none. Not set: as the environment has it
    bool checkCertificates = true;
    int patience = 15; // seconds without any answer
    int attempts = 10; // to connect again, in a row
};
void setNetwork(Network network); // thread-safe

bool isStream(const std::string& path);  // an address on the web, not a file
bool isAddress(const std::string& path); // that, or one that only a component understands
// The text of the playlist at an address; empty if that is something else, such as audio. Throws Error.
std::string fetchPlaylist(const std::string& address, std::function<bool()> cancelled = {});
std::string fetchText(const std::string& address, std::function<bool()> cancelled = {}); // whatever is there, up to 16 MB. Throws Error

// Writes what is at an address on the web to a file that is there, as it is. Connects again where it broke off. Throws Error, and then the
// file is incomplete. tell: bytes so far and of all, or 0
using Tell = std::function<void(int64_t done, int64_t size)>;
void fetchFile(const std::string& address, const std::string& headers, const std::string& to, const std::function<bool()>& cancelled, const Tell& tell);

// Decoder components, tried in order for the file types they claim. Thread-safe.
class ComponentDecoders {
public:
    using Start = std::function<std::shared_ptr<bridge::WorkerClient>()>;
    ComponentDecoders(bridge::WorkerOptions options, std::vector<std::string> paths);
    ComponentDecoders(Start start, std::vector<std::string> paths); // start: the one to use now, which may do more than this
    bool handles(const std::string& path);
    std::unique_ptr<Source> open(const Track& track, bool dsd); // dsd: keep DSD as DoP
    // The cover of an address, as the bytes of a picture, or empty; see WorkerClient. Does not hold up open()
    bridge::Bytes artwork(const std::string& address, const std::function<bool()>& unwanted);
    void fetch(const std::string& address, const std::string& to, const std::function<bool()>& cancelled, const Tell& tell); // the file that is played for it; see fetchFile()
    TrackInfo about(const Track& track); // without connecting to what the component leaves to the player

private:
    struct Component { std::string path, file; std::vector<std::string> extensions; };
    std::shared_ptr<bridge::WorkerClient> worker(); // starts a new one if the last died
    const Component* find(const std::string& path);
    std::optional<bridge::OpenedInput> known(const Track& track);
    std::unique_ptr<Source> tryOpen(const Track& track, bool dsd, bridge::OpenedInput& opened); // null if it is to be opened elsewhere
    std::unique_ptr<Source> tryOnce(const Track& track, bool dsd, bridge::OpenedInput& opened);

    const Start start_;
    const std::vector<std::string> paths_;
    std::mutex mutex_;
    std::shared_ptr<bridge::WorkerClient> worker_;
    std::vector<Component> components_;
    struct Known { std::string path; uint32_t subsong; bridge::OpenedInput opened; std::chrono::steady_clock::time_point used; };
    std::deque<Known> known_; // where the latest ones were, as each question gets another address
    std::map<std::string, const Component*> schemes_; // which one understands addresses of a kind; null: none
};

} // namespace lv::audio
