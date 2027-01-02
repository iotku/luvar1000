// Plays a queue of tracks without gaps.
//
//   decode thread   source -> what waits to be processed; may be slow (disk, network)
//   DSP thread      that -> ReplayGain -> DSP chain -> buffer; may be slow (Wine)
//   output thread   buffer -> device; never decodes
#pragma once
#include "bridge/processor.h"
#include "output.h"
#include "resampler.h"

#include <deque>
#include <optional>
#include <set>

namespace lv::audio {

class Player {
public:
    using Open = std::function<std::unique_ptr<Source>(const Track&)>;
    enum class State { Stopped, Playing, Paused };

    struct Status {
        State state = State::Stopped;
        size_t track = 0;    // the one being heard
        double position = 0; // seconds, as heard
        TrackInfo info;
        std::string output;  // device and format
        std::string device;  // shorter: where it goes
        uint32_t rate = 0;   // that the device runs at, or 0 if that is not known
        bool bitPerfect = false;
        std::string why;     // why not, if so
        std::vector<Condition> conditions; // of the file and the output, met or not; not those that the user sets here, such as the volume
        double buffered = 0; // seconds
        unsigned underruns = 0;
        std::vector<std::string> errors; // tracks that failed, in order
        std::string outputError; // why the output does not work. Paused then, where it failed; pause(false) tries again
        size_t decoding = 0;  // the track being decoded, at or after the one being heard
        std::shared_ptr<const Fields> song; // what a radio station says of the music being heard, or null
        bool buffering = false; // silent, waiting for a server
        bool waiting = false; // that one is decoded, and setNext() has yet to say what follows
        std::string lost; // why the connection to the server broke, while it is tried again. What was read ahead may still be heard
    };

    // chain may be null. All calls are thread-safe and return without waiting for audio.
    Player(Open open, std::unique_ptr<Output> output, std::shared_ptr<bridge::Processor> chain = nullptr);
    ~Player();

    // more: at the end of the queue, wait for setNext() instead of ending.
    void play(std::vector<Track> queue, size_t first = 0, double start = 0, bool more = false, bool paused = false);
    // Replaces what follows the track being decoded; null ends playback there. False if it is too late:
    // the track after the one being heard is being decoded already, or playback is ending.
    bool setNext(const std::optional<Track>& next);
    void stop();
    void pause(bool on);
    void seek(double seconds);  // within the track being heard
    void skipTo(size_t track);  // past the end stops
    void setGain(double decibels); // 0 leaves samples untouched; never applied to DoP
    void setReplayGain(const ReplayGainMode& mode); // applied before the DSPs; never to DoP. Heard at once
    void setChain(std::shared_ptr<bridge::Processor> chain); // null for none; heard at once
    // While settings of the DSPs may change: processes only shortly ahead, so that they are heard soon.
    // Otherwise more is ready, in case Wine is held up.
    void setAdjusting(bool on);
    // Seconds of fading at what the user does, and between tracks that follow by themselves (which ends playing them without a gap).
    // Only what is heard meanwhile is changed; DoP never is, and stops at once.
    struct Fades {
        struct One { double in = 0, out = 0; bool operator==(const One&) const = default; };
        One pause, seek, manual, automatic; // pause: and stop
    };
    void setFades(const Fades& fades);
    void setAhead(double files, double servers); // seconds to decode ahead; from servers more than what it waits for at first
    Status status() const;
    size_t infoCount() const;
    // For visualisations: the latest frames that reached the ear, before the volume. Zeros where there are none.
    struct Sound { uint32_t rate = 0, channels = 0, mask = 0; std::vector<float> samples; }; // interleaved
    Sound sound(size_t frames) const;
    std::vector<float> heard(size_t frames, uint32_t& rate) const; // mixed to mono
    // For visualisations that want all of it, also what is not heard yet: the sound after that time. Seconds are of a
    // clock that runs while something is heard, for this player. After a jump it leaves out what is not heard any more.
    struct Stretch { double now = 0; bool running = false; double from = 0; Sound sound; };
    Stretch soundAfter(double time) const;
    void wait(); // until stopped

private:
    struct Item { Block block; size_t track; double position; bool replayGain; std::shared_ptr<const Fields> song; double clock; }; // both at the block's start; clock: see Raw
    struct Raw { Block block; uint32_t flags; size_t track; double position; ReplayGain gain; std::shared_ptr<const Fields> song; double clock; }; // position in the track and seconds since the last jump, at the block's end. Flags for the DSPs come without a block
    struct Heard { size_t track; double end, length; std::shared_ptr<const Fields> song; }; // written to the device, newest last
    struct Jump { size_t track; double position; };

    void decodeLoop();
    void processLoop();
    void outputLoop();
    void jump(size_t track, double position, const Fades::One* fade = nullptr); // with mutex_ held; without fade it ends abruptly
    void processAgain();                    // what is not heard yet, without the source; with mutex_ held
    void forget();                          // of done_, what is heard
    double ahead(size_t track) const {
        const auto i = infos_.find(track);
        const bool kept = i != infos_.end() && i->second.kept;
        return std::max(!kept && streams(track) ? aheadServers_ : aheadFiles_, fill_ + 1);
    }
    bool streams(size_t track) const { return track < queue_.size() && isAddress(queue_[track].path); }
    void updatePosition();
    void fail(const std::string& message);

    using Clock = std::chrono::steady_clock;
    void fadeAway(std::deque<Item> rest, double seconds, double gain, bool outputScales); // output thread
    void give(Block block, double gain, bool outputScales);                               // the same; to the device

    static constexpr double kBuffer = 2.0; // seconds ahead that have been through the DSPs
    static constexpr double kAdjusting = 0.3; // of that, through the DSPs while their settings may change
    static constexpr double kFirstFill = 1.0, kRefill = 3.0; // of that, before it is heard, and after it ran out
    static constexpr size_t kSlice = 2048; // frames per device write, so commands act quickly

    const Open open_;
    const std::unique_ptr<Output> output_; // output thread only, but for setGain()
    std::unique_ptr<Resampler> resampler_; // output thread only; null if the device takes the rate

    mutable std::mutex mutex_; // guards everything below
    std::condition_variable changed_;
    std::shared_ptr<bridge::Processor> chain_;
    std::vector<Track> queue_;
    size_t pruned_ = 0; // entries before this in queue_ have been cleared (when streamingQueue_ is true)
    bool streamingQueue_ = false; // play() was called with more = true, so skipTo() will not jump backwards
    std::map<size_t, TrackInfo> infos_;
    std::deque<Item> buffer_;
    double buffered_ = 0;
    double aheadFiles_ = 2, aheadServers_ = 10;
    std::deque<Raw> raw_, done_; // to be processed; processed, but not all of it given to the device
    double given_ = 0;           // how far the device was given audio, by the clock in Raw
    uint64_t batch_ = 0;         // changes with every jump and whenever audio is processed again
    double rawBuffered_ = 0;
    bool adjusting_ = false;
    double fill_ = 0; // seconds to gather before going on
    std::deque<Heard> heard_;
    std::optional<Jump> jump_;
    uint64_t epoch_ = 0;     // changes with every jump; older audio is discarded
    bool flush_ = false;     // the device holds audio from an older epoch
    bool ended_ = true;      // the decode thread is done with this epoch
    bool decoded_ = true;    // and nothing more will be buffered in it
    bool quit_ = false;
    bool more_ = false;
    Fades fades_;
    bool sounding_ = false;    // the device plays, and not DoP
    std::deque<Item> leaving_; // of an older epoch, to fade out
    double fadeOut_ = 0, fadeIn_ = 0; // of leaving_, and of what is written next
    size_t began_ = 0;         // the track that this epoch began with
    std::set<uint32_t> refusedDsd_; // rates of DoP that the output does not take
    double gain_ = 1;
    bool outputScales_ = false; // the output applies gain_
    ReplayGainMode replayGain_;
    Status status_;
    struct { std::deque<float> samples; uint32_t rate = 0, channels = 0, mask = 0; double late = 0, end = 0; std::chrono::steady_clock::time_point at; } tap_; // written lately, how late it was heard then, and seconds written since the program started
    std::thread decoder_, processor_, writer_;
};

} // namespace lv::audio
