#include "output.h"
#include "reservation.h"
#include "resampler.h"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unistd.h>

namespace lv::audio {
namespace {

struct Encoding { snd_pcm_format_t format; uint32_t bits, bytes; };
// Most precise first. All are little endian.
constexpr Encoding kEncodings[] = {
    {SND_PCM_FORMAT_S32_LE, 32, 4}, {SND_PCM_FORMAT_S24_LE, 24, 4},
    {SND_PCM_FORMAT_S24_3LE, 24, 3}, {SND_PCM_FORMAT_S16_LE, 16, 2}};

// Raw DSD, eight of its bits to a byte. The most common first
constexpr Encoding kDsd[] = {
    {SND_PCM_FORMAT_DSD_U32_BE, 24, 4}, {SND_PCM_FORMAT_DSD_U32_LE, 24, 4}, {SND_PCM_FORMAT_DSD_U16_BE, 24, 2},
    {SND_PCM_FORMAT_DSD_U16_LE, 24, 2}, {SND_PCM_FORMAT_DSD_U8, 24, 1}}; // the 24 are those of DoP, all of which are used

struct Speaker { uint32_t bit; unsigned alsa; };
constexpr Speaker kSpeakers[] = {
    {0x1, SND_CHMAP_FL}, {0x2, SND_CHMAP_FR}, {0x4, SND_CHMAP_FC}, {0x8, SND_CHMAP_LFE}, {0x10, SND_CHMAP_RL}, {0x20, SND_CHMAP_RR},
    {0x40, SND_CHMAP_FLC}, {0x80, SND_CHMAP_FRC}, {0x100, SND_CHMAP_RC}, {0x200, SND_CHMAP_SL}, {0x400, SND_CHMAP_SR}};

// Which other program has a stream of this card open, as "name (pid)" if known; empty if none.
std::string cardUser(int card) {
    std::error_code ignored;
    for (auto& pcm : std::filesystem::directory_iterator("/proc/asound/card" + std::to_string(card), ignored)) {
        if (pcm.path().filename().string().rfind("pcm", 0) != 0) continue;
        for (auto& sub : std::filesystem::directory_iterator(pcm, ignored)) {
            std::ifstream status(sub.path() / "status");
            for (std::string line; std::getline(status, line);) {
                if (line.rfind("owner_pid", 0) != 0) continue;
                const std::string pid = line.substr(line.find_first_of("0123456789"));
                // The owner is a thread; its process has the name people know.
                std::string group = pid, name;
                std::ifstream info("/proc/" + pid + "/status");
                for (std::string l; std::getline(info, l);) if (l.rfind("Tgid:", 0) == 0) group = l.substr(l.find_first_of("0123456789"));
                if (group == std::to_string(getpid())) continue; // our own stream
                std::getline(std::ifstream("/proc/" + group + "/comm") >> std::ws, name);
                return name.empty() ? "another program" : name + " (" + group + ")"; // a sandbox hides the others
            }
        }
    }
    return "";
}

class AlsaOutput : public Output {
    static constexpr double kSoon = 0.04; // seconds of what is queued that are too close to be taken back
    struct Locked : Error { using Error::Error; };

    const std::string device_;
    const uint32_t most_; // bits to use; 0: all
    const bool dopOnly_;
    snd_pcm_t* pcm_ = nullptr;
    Format format_;
    std::unique_ptr<Reservation> reservation_; // held until the player is done with the device
    const Encoding* encoding_ = nullptr;
    bool raw_ = false;             // DoP is taken apart for the device, so that its frames hold more or less of DSD than ours
    std::vector<uint16_t> words_;  // of DSD, that wait until a frame of the device is full
    uint32_t bits_ = 0; // that the device uses, which may be fewer than the encoding has
    snd_pcm_uframes_t period_ = 0;
    uint32_t channels_ = 0;  // of the device; more than the file has if it takes no fewer
    std::vector<int> order_; // device channel -> our channel, or -1 for silence; empty if the same
    std::string rateReason_;
    bool canPause_ = false;
    unsigned underruns_ = 0;
    Quantiser quantiser_;
    std::vector<int32_t> integers_;
    std::vector<uint8_t> bytes_;
    std::atomic<double> gain_{1};     // wanted
    double fade_ = 1;                 // on top of that
    double level_ = 1, target_ = 1;   // applied, and where it is heading
    size_t ramp_ = 0;                 // frames until it is there
    std::vector<double> history_;     // what the device may still hold, unscaled, to do it again
    uint32_t historyBits_ = 0;
    size_t size_ = 0;                 // of the device's buffer, in frames
    Block last_; // final frame written, to continue DoP markers

    void check(long code, const std::string& what) const {
        if (code < 0) throw Error(device_ + ": " + what + ": " + snd_strerror(int(code)));
    }
    bool direct() const { return device_.rfind("hw:", 0) == 0; }

    void close() {
        if (pcm_) snd_pcm_close(pcm_);
        pcm_ = nullptr;
    }

    int card() const { // -1 if unknown
        snd_pcm_info_t* info;
        snd_pcm_info_alloca(&info);
        return pcm_ && snd_pcm_info(pcm_, info) >= 0 ? snd_pcm_info_get_card(info) : -1;
    }
    int cardByName() const { // before opening: "hw:2,0" or "hw:CARD=Name,DEV=0"
        std::string id = device_.substr(3, device_.find(',') - 3);
        if (id.rfind("CARD=", 0) == 0) id.erase(0, 5);
        return snd_card_get_index(id.c_str());
    }

    // Sets the file's rate, or the closest one unless it is DoP. Input and output of a device often
    // share one clock: while something else has the other side open, only that rate is offered.
    // The sound server may need a moment to let go, so wait first.
    uint32_t setRate(snd_pcm_hw_params_t* hw, const Format& f, bool wait) {
        rateReason_.clear();
        if (snd_pcm_hw_params_set_rate(pcm_, hw, f.rate, 0) >= 0) return f.rate;
        unsigned low = 0, high = 0;
        snd_pcm_hw_params_get_rate_min(hw, &low, nullptr);
        snd_pcm_hw_params_get_rate_max(hw, &high, nullptr);
        const std::string user = low == high && direct() ? cardUser(card()) : "";
        if (!user.empty() && wait) throw Locked("");
        rateReason_ = user.empty() ? "the device does not support " + rateName(f.rate)
                                   : user + " keeps the device at " + rateName(low) + ", perhaps to record";
        std::vector<uint32_t> supported;
        for (uint32_t r : {low, high, 44100u, 48000u, 88200u, 96000u, 176400u, 192000u, 352800u, 384000u})
            if (snd_pcm_hw_params_test_rate(pcm_, hw, r, 0) >= 0) supported.push_back(r);
        const uint32_t rate = closestRate(f.rate, supported);
        if (f.dop || !rate) throw CannotPlay(device_ + ": cannot play at " + rateName(f.rate) + ": " + rateReason_);
        check(snd_pcm_hw_params_set_rate(pcm_, hw, rate, 0), "cannot set the rate");
        return rate;
    }

    void setChannels(snd_pcm_hw_params_t* hw, uint32_t wanted) {
        channels_ = wanted;
        if (snd_pcm_hw_params_set_channels(pcm_, hw, wanted) >= 0) return;
        unsigned least = 0;
        snd_pcm_hw_params_get_channels_min(hw, &least);
        if (least <= wanted || snd_pcm_hw_params_set_channels(pcm_, hw, least) < 0)
            throw CannotPlay(device_ + ": does not support " + std::to_string(wanted) + " channels");
        channels_ = least;
    }

    // Our frames in so many of the device's
    snd_pcm_sframes_t ours(snd_pcm_sframes_t frames) const { return raw_ ? frames * long(encoding_->bytes) / 2 : frames; }

    bool chooseRaw(snd_pcm_hw_params_t* hw, const Format& f) {
        if (!f.dop || dopOnly_ || !direct()) return false;
        snd_pcm_hw_params_t* trial;
        snd_pcm_hw_params_alloca(&trial);
        for (auto& e : kDsd) {
            snd_pcm_hw_params_copy(trial, hw);
            if (snd_pcm_hw_params_set_format(pcm_, trial, e.format) < 0 || snd_pcm_hw_params_set_rate(pcm_, trial, f.rate * 2 / e.bytes, 0) < 0) continue;
            snd_pcm_hw_params_copy(hw, trial);
            encoding_ = &e;
            return true;
        }
        return false;
    }

    void openDevice() {
        // The sound server lets go of an idle device after a few seconds.
        for (int tries = 0;; ++tries) {
            const int code = snd_pcm_open(&pcm_, device_.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
            if (code >= 0) return;
            pcm_ = nullptr;
            if (code != -EBUSY) check(code, "cannot open");
            if (tries == 20) throw Error(device_ + ": in use by another program, probably the sound server");
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
    }

    void findChannelOrder() {
        order_.clear();
        if (channels_ == format_.channels && channels_ <= 2) return;
        std::vector<int> plain(channels_, -1);
        for (uint32_t i = 0; i < std::min(channels_, format_.channels); ++i) plain[i] = int(i);
        if (format_.channels == 1) plain[1] = 0; // mono on both sides
        order_ = plain;
        if (format_.channels == 1) return;
        std::unique_ptr<snd_pcm_chmap_t, decltype(&free)> map(snd_pcm_get_chmap(pcm_), free);
        if (!map || map->channels != channels_) return;
        uint32_t placed = 0;
        for (unsigned i = 0; i < channels_; ++i) {
            order_[i] = -1;
            int ours = 0;
            for (auto& s : kSpeakers) {
                if (!(format_.mask & s.bit)) continue;
                unsigned alsa = s.alsa;
                // "side" and "rear" name the same pair in 5.1.
                if (format_.channels <= 6) {
                    if (alsa == SND_CHMAP_SL && map->pos[i] == SND_CHMAP_RL) alsa = SND_CHMAP_RL;
                    if (alsa == SND_CHMAP_SR && map->pos[i] == SND_CHMAP_RR) alsa = SND_CHMAP_RR;
                }
                if (alsa == map->pos[i]) { order_[i] = ours; ++placed; break; }
                ++ours;
            }
        }
        if (placed != format_.channels) order_ = plain; // the device names its channels differently
    }

    void send(const Block& block) {
        const uint32_t channels = channels_, width = encoding_->bytes;
        quantiser_.convert(block, bits_, integers_);
        const size_t count = block.frames() * channels;
        if (raw_) takeApart(block.frames());
        else bytes_.resize(count * width);
        for (size_t i = 0; i < count && !raw_; ++i) {
            const int ours = order_.empty() ? int(i % channels) : order_[i % channels];
            int32_t v = ours < 0 ? 0 : integers_[i / channels * format_.channels + size_t(ours)];
            if (encoding_->format == SND_PCM_FORMAT_S24_LE) v >>= 8;
            else if (width < 4) v >>= 8 * (4 - width);
            memcpy(&bytes_[i * width], &v, width);
        }
        const uint8_t* p = bytes_.data();
        for (size_t left = bytes_.size() / (channels * width); left;) {
            const snd_pcm_sframes_t n = snd_pcm_writei(pcm_, p, left);
            if (n < 0) {
                if (n == -EPIPE) ++underruns_;
                check(snd_pcm_recover(pcm_, int(n), 1), "playback failed");
                continue;
            }
            p += size_t(n) * width * channels;
            left -= size_t(n);
        }
    }

    // The DSD in DoP: the 16 bits below the marker, the oldest first
    void takeApart(size_t frames) {
        const size_t channels = channels_, width = encoding_->bytes;
        for (size_t i = 0; i < frames; ++i)
            for (size_t c = 0; c < channels; ++c) {
                const int from = order_.empty() ? int(c) : order_[c];
                words_.push_back(from < 0 ? 0x6969 : uint16_t(uint32_t(integers_[i * format_.channels + size_t(from)]) >> 8));
            }
        const size_t full = words_.size() / channels * 2 / width;
        const bool little = encoding_->format == SND_PCM_FORMAT_DSD_U32_LE || encoding_->format == SND_PCM_FORMAT_DSD_U16_LE;
        bytes_.resize(full * channels * width);
        for (size_t i = 0; i < full; ++i)
            for (size_t c = 0; c < channels; ++c)
                for (size_t b = 0; b < width; ++b) {
                    const size_t at = i * width + b; // of the channel's bytes
                    const uint16_t word = words_[at / 2 * channels + c];
                    bytes_[(i * channels + c) * width + (little ? width - 1 - b : b)] = uint8_t(at % 2 ? word : word >> 8);
                }
        words_.erase(words_.begin(), words_.begin() + long(full * width / 2 * channels));
    }

public:
    AlsaOutput(std::string device, uint32_t most, bool dopOnly) : device_(std::move(device)), most_(most), dopOnly_(dopOnly) {}
    ~AlsaOutput() override { close(); }

    Format open(const Format& f) override {
        if (direct() && !reservation_)
            if (const int n = cardByName(); n >= 0) {
                try { reservation_ = std::make_unique<Reservation>(n); }
                catch (const Error& e) { throw Error(device_ + ": " + e.what()); }
            }
        for (int tries = 0;; ++tries) {
            try {
                configure(f, tries < 20);
                return format_;
            } catch (const Locked&) {
                close();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }

private:
    void forget() { // nothing is queued, so the volume can change at once
        history_.clear();
        historyBits_ = 1;
        level_ = target_ = gain_ * fade_;
        ramp_ = 0;
    }
    void configure(const Format& f, bool wait) {
        close();
        openDevice();
        format_ = f;
        encoding_ = nullptr;
        words_.clear();
        last_ = {};
        forget();

        snd_pcm_hw_params_t* hw;
        snd_pcm_hw_params_alloca(&hw);
        check(snd_pcm_hw_params_any(pcm_, hw), "no usable settings");
        // ALSA's own resampler is worse than ours. Sound servers behind other names may still convert
        if (const int off = snd_pcm_hw_params_set_rate_resample(pcm_, hw, 0); direct()) check(off, "cannot turn off resampling");
        check(snd_pcm_hw_params_set_access(pcm_, hw, SND_PCM_ACCESS_RW_INTERLEAVED), "no interleaved access");
        setChannels(hw, f.channels);
        rateReason_.clear();
        raw_ = chooseRaw(hw, f);
        if (!raw_) format_.rate = setRate(hw, f, wait);
        if (format_.rate != f.rate) format_.bits = 0;
        for (const bool exact : {true, false}) // one of just that size first, if one is wanted
            for (auto& e : kEncodings) {
                if (encoding_ || (f.dop && e.bits < 24) || (exact && (f.dop || e.bits != most_))) continue;
                if (snd_pcm_hw_params_set_format(pcm_, hw, e.format) >= 0) encoding_ = &e;
            }
        if (!encoding_) throw CannotPlay(device_ + ": no suitable sample format" + (f.dop ? " for DSD" : ""));
        // Microseconds. Through a server the volume cannot reach what is queued, so that is less.
        unsigned buffer = direct() ? 400000 : 200000, period = direct() ? 50000 : 25000;
        check(snd_pcm_hw_params_set_buffer_time_near(pcm_, hw, &buffer, nullptr), "cannot set the buffer size");
        check(snd_pcm_hw_params_set_period_time_near(pcm_, hw, &period, nullptr), "cannot set the period size");
        check(snd_pcm_hw_params(pcm_, hw), "refused the settings");
        const int used = snd_pcm_hw_params_get_sbits(hw); // many DACs use 24 bits of 32
        bits_ = used >= 16 ? std::min(uint32_t(used), encoding_->bits) : encoding_->bits;
        if (raw_) bits_ = encoding_->bits;
        else if (direct()) {
            snd_pcm_info_t* info;
            snd_pcm_info_alloca(&info);
            snd_pcm_info(pcm_, info);
            std::ifstream usb("/proc/asound/card" + std::to_string(card()) + "/stream" + std::to_string(snd_pcm_info_get_device(info)));
            if (const uint32_t n = usbBits(usb, snd_pcm_format_name(encoding_->format), channels_, format_.rate); n >= 16) bits_ = std::min(bits_, n);
        }
        if (most_ && !f.dop) bits_ = std::min(bits_, most_);
        snd_pcm_uframes_t size = 0;
        check(snd_pcm_get_params(pcm_, &size, &period_), "cannot read the settings");
        size_ = size;
        canPause_ = snd_pcm_hw_params_can_pause(hw) == 1;

        snd_pcm_sw_params_t* sw;
        snd_pcm_sw_params_alloca(&sw);
        check(snd_pcm_sw_params_current(pcm_, sw), "cannot read the settings");
        check(snd_pcm_sw_params_set_start_threshold(pcm_, sw, size / period_ * period_), "cannot set the start threshold");
        check(snd_pcm_sw_params(pcm_, sw), "cannot apply the settings");
        period_ = snd_pcm_uframes_t(ours(snd_pcm_sframes_t(period_)));
        findChannelOrder();
    }

    void sendScaled(Block block) {
        if (level_ != 1 || ramp_) {
            for (size_t i = 0; i < block.samples.size(); i += format_.channels) {
                if (ramp_) level_ = --ramp_ ? level_ + (target_ - level_) / double(ramp_ + 1) : target_;
                for (uint32_t c = 0; c < format_.channels; ++c) block.samples[i + c] *= level_;
            }
            block.format.bits = 0;
        }
        send(block);
    }

    // Takes back what is queued, except for the next moment, and sends it again at the new level.
    void changeLevel(double to, double seconds = 0.02) {
        target_ = to;
        ramp_ = std::max<size_t>(1, size_t(seconds * format_.rate));
        if (!direct()) return; // sound servers may have passed it on already
        const size_t frames = history_.size() / format_.channels;
        const auto queued = snd_pcm_rewindable(pcm_);
        const auto state = snd_pcm_state(pcm_);
        const auto keep = snd_pcm_sframes_t(state == SND_PCM_STATE_RUNNING ? format_.rate * kSoon : state == SND_PCM_STATE_PAUSED ? format_.rate / 100 : 0);
        if (queued <= keep || !frames) return;
        const auto back = snd_pcm_rewind(pcm_, std::min(snd_pcm_uframes_t(queued - keep), snd_pcm_uframes_t(frames)));
        if (back <= 0) return;
        Block again;
        again.format = format_;
        again.format.bits = historyBits_;
        again.samples.assign(history_.end() - long(size_t(back) * format_.channels), history_.end());
        sendScaled(std::move(again));
    }

public:
    bool setGain(double factor) override { gain_ = factor; return true; }
    double fade(double to, double seconds) override {
        const bool running = pcm_ && snd_pcm_state(pcm_) == SND_PCM_STATE_RUNNING;
        if (!to && seconds > 0 && !running) return 0; // nothing is heard
        fade_ = to;
        if (!pcm_ || !format_.rate) return 0;
        if (seconds <= 0) { level_ = target_ = gain_ * fade_; ramp_ = 0; return 0; }
        const double before = direct() ? kSoon : delay(); // that much comes out as it is
        try { changeLevel(gain_ * fade_, seconds); }
        catch (const Error&) { // the device has gone, which the next write() tells
            fade_ = 1;
            return 0;
        }
        return running ? before + seconds : 0;
    }

    void write(const Block& block) override {
        if (block.format.dop) send(block);
        else {
            if (const double wanted = gain_ * fade_; wanted != target_) changeLevel(wanted);
            sendScaled(block);
            history_.insert(history_.end(), block.samples.begin(), block.samples.end());
            historyBits_ = historyBits_ && block.format.bits ? std::max(historyBits_, block.format.bits) : 0;
            if (const size_t most = size_ * format_.channels; history_.size() > 2 * most) history_.erase(history_.begin(), history_.end() - long(most));
        }
        last_.format = block.format;
        last_.samples.assign(block.samples.end() - long(format_.channels), block.samples.end());
    }

    void drain() override {
        if (!pcm_) return;
        // Not snd_pcm_drain: some drivers damage the last samples (snd-aloop blanks 1 ms of them).
        // Follow them with silence instead, and stop once only silence is left.
        if (last_.frames()) {
            const size_t tail = std::max<size_t>(2 * period_, format_.rate / 10); // periods can be tiny
            send(silence(format_, tail, last_));
            if (snd_pcm_state(pcm_) == SND_PCM_STATE_PREPARED) snd_pcm_start(pcm_);
            snd_pcm_sframes_t left = 0;
            while (snd_pcm_state(pcm_) == SND_PCM_STATE_RUNNING && snd_pcm_delay(pcm_, &left) >= 0 && ours(left) > snd_pcm_sframes_t(tail))
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (!direct()) snd_pcm_drain(pcm_); // a sound server reports the delay less precisely
        }
        drop();
    }
    void drop() override {
        if (!pcm_) return;
        snd_pcm_drop(pcm_);
        snd_pcm_prepare(pcm_);
        words_.clear();
        last_ = {};
        forget();
    }
    bool pause(bool on) override {
        if (!pcm_ || !canPause_) return false;
        const auto state = snd_pcm_state(pcm_);
        if (state != (on ? SND_PCM_STATE_RUNNING : SND_PCM_STATE_PAUSED)) return false;
        return snd_pcm_pause(pcm_, on) >= 0;
    }
    double delay() override {
        snd_pcm_sframes_t frames = 0;
        if (!pcm_ || snd_pcm_delay(pcm_, &frames) < 0 || frames < 0) return 0;
        return double(ours(frames)) / format_.rate;
    }
    std::string rateReason() const override { return rateReason_; }
    std::vector<Condition> conditions(const Format& f) const override {
        std::vector<Condition> out{{"Direct access to the device", direct(), "\"" + device_ + "\" may convert the sound"}};
        if (direct() && f.bits) out.push_back({"All " + std::to_string(f.bits) + " bits used", encoding_ && f.bits <= bits_, (bits_ == most_ ? "limited to " : "the device uses ") + std::to_string(bits_) + " bits"});
        return out;
    }
    std::string brief() const override {
        char* name = nullptr;
        const int number = direct() ? card() : -1;
        std::string out = "ALSA: " + (number >= 0 && snd_card_get_name(number, &name) >= 0 && name ? std::string(name) : device_);
        std::free(name);
        return out + (direct() ? ", direct" : "");
    }
    std::string description() const override {
        if (!encoding_) return device_;
        if (format_.dop) return brief() + ", " + (direct() ? device_ + ", " : "") + "DSD" + std::to_string(format_.rate * 16 / 44100) + (raw_ ? std::string(", raw (") + snd_pcm_format_name(encoding_->format) + ")" : " as DoP, " + rateName(format_.rate));
        const std::string container = std::to_string(encoding_->bits) + "-bit container";
        return brief() + ", " + (direct() ? device_ + ", " : "") + rateName(format_.rate) + ", " + container + (bits_ < encoding_->bits ? " (" + std::to_string(bits_) + " used)" : "");
    }
    uint32_t deviceRate() const override { return direct() && encoding_ ? format_.rate * (raw_ ? 16 : 1) : 0; } // whatever is behind another name may convert
    unsigned underruns() const override { return underruns_; }
};

} // namespace

std::unique_ptr<Output> openAlsa(const std::string& device, uint32_t bits, bool dopOnly);
std::vector<Device> listAlsaDevices();
std::string alsaCard(int number); // its name; empty if there is none

std::unique_ptr<Output> openAlsa(const std::string& device, uint32_t bits, bool dopOnly) { return std::make_unique<AlsaOutput>(device, bits, dopOnly); }

std::string alsaCard(int number) {
    snd_ctl_t* control = nullptr;
    if (snd_ctl_open(&control, ("hw:" + std::to_string(number)).c_str(), 0) < 0) return "";
    snd_ctl_card_info_t* info;
    snd_ctl_card_info_alloca(&info);
    const std::string id = snd_ctl_card_info(control, info) >= 0 ? snd_ctl_card_info_get_id(info) : "";
    snd_ctl_close(control);
    return id;
}

std::vector<Device> listAlsaDevices() { // direct hardware devices only
    std::vector<Device> out;
    for (int card = -1; snd_card_next(&card) >= 0 && card >= 0;) {
        snd_ctl_t* control = nullptr;
        if (snd_ctl_open(&control, ("hw:" + std::to_string(card)).c_str(), 0) < 0) continue;
        snd_ctl_card_info_t* info;
        snd_ctl_card_info_alloca(&info);
        snd_ctl_card_info(control, info);
        for (int device = -1; snd_ctl_pcm_next_device(control, &device) >= 0 && device >= 0;) {
            snd_pcm_info_t* pcm;
            snd_pcm_info_alloca(&pcm);
            snd_pcm_info_set_device(pcm, unsigned(device));
            snd_pcm_info_set_stream(pcm, SND_PCM_STREAM_PLAYBACK);
            if (snd_ctl_pcm_info(control, pcm) < 0) continue;
            out.push_back({"hw:CARD=" + std::string(snd_ctl_card_info_get_id(info)) + ",DEV=" + std::to_string(device),
                           std::string(snd_ctl_card_info_get_name(info)) + ": " + snd_pcm_info_get_name(pcm), snd_ctl_card_info_get_id(info)});
        }
        snd_ctl_close(control);
    }
    return out;
}

} // namespace lv::audio
