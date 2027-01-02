#include "player.h"
#include "cue.h"

#include <algorithm>
#include <cmath>

namespace lv::audio {

namespace {
std::string lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return s; }
std::string whyNoSamples(const std::string& codec) {
    if (const char* name = lossyName(codec)) return "the " + std::string(name) + " format is lossy: it does not store exact samples, so it cannot be bit-perfect";
    const std::string c = lower(codec);
    if (c.rfind("dsd", 0) == 0 || c == "dst") return "DSD is converted to PCM";
    if (c.rfind("pcm", 0) == 0) return "the file holds floating-point samples, which devices do not take as they are";
    return "the decoder gives floating-point samples instead of the exact ones of a lossless file";
}
} // namespace
const char* lossyName(const std::string& codec) {
    static constexpr std::pair<const char*, const char*> kNames[] = {{"mp3", "MP3"}, {"mpeg layer 3", "MP3"}, {"mp2", "MP2"}, {"mp1", "MP1"}, {"aac", "AAC"}, {"vorbis", "Vorbis"},
        {"opus", "Opus"}, {"eac3", "E-AC-3"}, {"ac3", "AC-3"}, {"dts", "DTS"}, {"dca", "DTS"}, {"wma", "WMA"}, {"musepack", "Musepack"}, {"atrac", "ATRAC"}, {"speex", "Speex"}};
    const std::string c = lower(codec);
    if (c.find("lossless") != std::string::npos) return nullptr;
    for (auto& [part, name] : kNames) if (c.find(part) != std::string::npos) return name;
    return nullptr;
}

Player::Player(Open open, std::unique_ptr<Output> output, std::shared_ptr<bridge::Processor> chain)
    : open_(std::move(open)), output_(std::move(output)), chain_(std::move(chain)) {
    output_->unwanted = [this] { std::lock_guard lock(mutex_); return quit_ || flush_; }; // it only asks in open(), where nothing is locked
    decoder_ = std::thread([this] { decodeLoop(); });
    processor_ = std::thread([this] { processLoop(); });
    writer_ = std::thread([this] { outputLoop(); });
}

Player::~Player() {
    { std::lock_guard lock(mutex_); quit_ = true; }
    changed_.notify_all();
    decoder_.join();
    processor_.join();
    writer_.join();
}

void Player::jump(size_t track, double position, const Fades::One* fade) {
    if (!fade) {
        fadeOut_ = fadeIn_ = 0;
        leaving_.clear();
    } else if (sounding_) { // else what was to be faded still is
        fadeOut_ = fade->out;
        fadeIn_ = fade->in;
        leaving_.clear();
        double seconds = 0;
        while (fadeOut_ > 0 && !buffer_.empty() && seconds < fadeOut_ + 0.5) {
            seconds += buffer_.front().block.seconds();
            leaving_.push_back(std::move(buffer_.front()));
            buffer_.pop_front();
        }
    }
    sounding_ = false;
    began_ = track;
    ++epoch_;
    ++batch_;
    status_.waiting = false;
    status_.lost.clear();
    buffer_.clear();
    raw_.clear();
    done_.clear();
    given_ = 0;
    buffered_ = rawBuffered_ = 0;
    heard_.clear();
    tap_.samples.clear();
    flush_ = true;
    status_.song.reset();
    fill_ = streams(track) ? kFirstFill : 0;
    if (track >= queue_.size()) {
        jump_.reset();
        ended_ = decoded_ = true;
        status_.state = State::Stopped;
        status_.position = 0;
    } else {
        jump_ = Jump{track, std::max(0.0, position)};
        ended_ = decoded_ = false;
        status_.track = track;
        status_.position = jump_->position;
        status_.decoding = track;
    }
    changed_.notify_all();
}

void Player::play(std::vector<Track> queue, size_t first, double start, bool more, bool paused) {
    std::lock_guard lock(mutex_);
    queue_ = std::move(queue);
    pruned_ = 0;
    streamingQueue_ = more;
    more_ = more;
    infos_.clear();
    status_.errors.clear();
    status_.outputError.clear();
    status_.state = paused ? State::Paused : State::Playing;
    if (chain_) chain_->redirect(0, 0); // the output may take other rates by now
    jump(first, start, &fades_.manual);
}
bool Player::setNext(const std::optional<Track>& next) {
    std::lock_guard lock(mutex_);
    if (status_.state == State::Stopped || ended_ || (status_.decoding > status_.track && !status_.waiting)) return false;
    queue_.resize(status_.decoding + 1);
    if (next) queue_.push_back(*next);
    more_ = next.has_value();
    status_.waiting = false; // at once: who asks again before the decoder wakes would answer for the track after
    changed_.notify_all();
    return true;
}
void Player::stop() { std::lock_guard lock(mutex_); jump(queue_.size(), 0, &fades_.pause); }
void Player::skipTo(size_t track) { std::lock_guard lock(mutex_); if (status_.state != State::Stopped) jump(track, 0, &fades_.manual); }
void Player::seek(double seconds) {
    std::lock_guard lock(mutex_);
    if (status_.state == State::Stopped) return;
    if (const auto i = infos_.find(status_.track); streams(status_.track) && i != infos_.end() && !i->second.canSeek) return; // would only connect again
    jump(status_.track, seconds, &fades_.seek);
}
void Player::pause(bool on) {
    std::lock_guard lock(mutex_);
    if (status_.state == State::Stopped) return;
    status_.state = on ? State::Paused : State::Playing;
    if (!on) status_.outputError.clear();
    changed_.notify_all();
}
void Player::setGain(double decibels) { std::lock_guard lock(mutex_); gain_ = decibels == 0 ? 1 : std::pow(10, decibels / 20); outputScales_ = output_->setGain(gain_); }
void Player::setChain(std::shared_ptr<bridge::Processor> chain) {
    std::lock_guard lock(mutex_);
    std::swap(chain_, chain); // the old one goes after the lock, unless the DSP thread still has it
    processAgain();
}
void Player::setAdjusting(bool on) { std::lock_guard lock(mutex_); adjusting_ = on; changed_.notify_all(); }
void Player::setFades(const Fades& fades) { std::lock_guard lock(mutex_); fades_ = fades; }
void Player::setAhead(double files, double servers) { std::lock_guard lock(mutex_); aheadFiles_ = files; aheadServers_ = servers; changed_.notify_all(); }
void Player::setReplayGain(const ReplayGainMode& mode) {
    std::lock_guard lock(mutex_);
    replayGain_ = mode;
    processAgain();
}

Player::Status Player::status() const {
    std::lock_guard lock(mutex_);
    Status s = status_;
    s.buffered = buffered_ + rawBuffered_;
    s.buffering = s.state == State::Playing && fill_ > 0;
    if (auto i = infos_.find(s.track); i != infos_.end()) s.info = i->second;
    return s;
}
size_t Player::infoCount() const { std::lock_guard lock(mutex_); return infos_.size(); }

Player::Sound Player::sound(size_t frames) const {
    std::lock_guard lock(mutex_);
    Sound out{tap_.rate, tap_.channels, tap_.mask, std::vector<float>(frames * tap_.channels)};
    if (!tap_.channels) return out;
    const double since = status_.state == State::Playing ? std::chrono::duration<double>(std::chrono::steady_clock::now() - tap_.at).count() : 0;
    const size_t late = size_t(std::max(0.0, tap_.late - since) * tap_.rate), have = tap_.samples.size() / tap_.channels;
    const size_t end = have - std::min(have, late), count = std::min(end, frames);
    std::copy(tap_.samples.begin() + long((end - count) * tap_.channels), tap_.samples.begin() + long(end * tap_.channels), out.samples.end() - long(count * tap_.channels));
    return out;
}

Player::Stretch Player::soundAfter(double time) const {
    std::lock_guard lock(mutex_);
    Stretch out;
    out.running = status_.state == State::Playing;
    const double since = out.running ? std::chrono::duration<double>(std::chrono::steady_clock::now() - tap_.at).count() : 0;
    out.now = tap_.end - std::max(0.0, tap_.late - since);
    out.from = tap_.end;
    if (!tap_.channels) return out;
    const size_t have = tap_.samples.size() / tap_.channels, count = std::min(have, size_t(std::llround(std::max(0.0, tap_.end - time) * tap_.rate)));
    out.from -= double(count) / tap_.rate;
    out.sound = {tap_.rate, tap_.channels, tap_.mask, {tap_.samples.end() - long(count * tap_.channels), tap_.samples.end()}};
    return out;
}

std::vector<float> Player::heard(size_t frames, uint32_t& rate) const {
    const Sound all = sound(frames);
    rate = all.rate;
    std::vector<float> out(frames);
    for (size_t i = 0; i < all.samples.size(); ++i) out[i / all.channels] += all.samples[i];
    if (all.channels) for (float& v : out) v /= float(all.channels);
    return out;
}

void Player::wait() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return quit_ || status_.state == State::Stopped; });
}

void Player::fail(const std::string& message) { std::lock_guard lock(mutex_); status_.errors.push_back(message); }

static constexpr double kExact = 1e-7; // seconds; less than a sample, more than what sums are off by

void Player::forget() {
    while (!done_.empty() && !(done_.front().flags & bridge::kFlush) && done_.front().clock <= given_ + kExact) done_.pop_front();
}

void Player::processAgain() {
    if (status_.state == State::Stopped || (decoded_ && buffer_.empty())) return;
    ++batch_; // the DSP thread may be busy with the last of done_
    for (; !done_.empty(); done_.pop_back()) {
        Raw& r = done_.back();
        if (!(r.flags & bridge::kFlush) && r.clock <= given_ + kExact) continue;
        if (r.block.frames()) {
            const double skip = given_ - (r.clock - r.block.seconds());
            if (skip > 0) {
                const auto frames = std::min(r.block.frames(), size_t(std::llround(skip * r.block.format.rate)));
                r.block.samples.erase(r.block.samples.begin(), r.block.samples.begin() + long(frames * r.block.format.channels));
            }
        }
        raw_.push_front(std::move(r));
    }
    buffer_.clear();
    buffered_ = rawBuffered_ = 0;
    for (auto& r : raw_) if (r.block.frames()) rawBuffered_ += r.block.seconds();
    decoded_ = false;
    changed_.notify_all();
}

void Player::decodeLoop() {
    std::unique_lock lock(mutex_);
    while (!quit_) {
        changed_.wait(lock, [this] { return quit_ || jump_; });
        if (quit_) return;
        Jump at = *jump_;
        jump_.reset();
        const uint64_t epoch = epoch_;
        const auto current = [&] { return !quit_ && epoch == epoch_; };

        // Audio for the device, and how far into the track it reaches.
        std::shared_ptr<const Fields> song;
        double clock = 0; // runs through all tracks
        const auto deliver = [&](Block b, uint32_t flags, size_t track, double end, const ReplayGain& gain) {
            if (!b.frames() && !flags) return;
            clock += b.frames() ? b.seconds() : 0;
            lock.lock();
            changed_.wait(lock, [&] { return !current() || flags || rawBuffered_ + buffered_ < ahead(track); });
            if (current()) {
                rawBuffered_ += b.frames() ? b.seconds() : 0;
                raw_.push_back({std::move(b), flags, track, end, gain, song, clock});
                changed_.notify_all();
            }
            lock.unlock();
        };

        size_t lastTrack = at.track;
        double lastEnd = 0;
        for (size_t track = at.track;; ++track) {
            if (current() && track >= queue_.size() && more_) {
                status_.waiting = true;
                changed_.notify_all();
                changed_.wait(lock, [&] { return !current() || track < queue_.size() || !more_; });
                if (current()) status_.waiting = false;
            }
            if (!current() || track >= queue_.size()) break;
            status_.decoding = track;
            Track which = queue_[track];
            which.cancelled = [this, epoch] { std::lock_guard l(mutex_); return quit_ || epoch != epoch_; };
            which.lost = [this, epoch](const std::string& why) { std::lock_guard l(mutex_); if (epoch == epoch_) status_.lost = why; };
            song.reset();
            lock.unlock();
            try {
                const auto begin = [&] { return isAddress(which.path) ? open_(which) : cutToTrack(open_(which), which); };
                auto source = begin();
                if (const Format f = source->info().format; f.dop && [&] { std::lock_guard l(mutex_); return refusedDsd_.count(f.rate) > 0; }()) {
                    which.pcm = true;
                    source.reset();
                    source = begin();
                }
                const ReplayGain gain = source->info().gain;
                double position = 0;
                if (track == at.track && at.position > 0 && source->info().canSeek) {
                    position = source->info().length > 0 ? std::min(at.position, source->info().length) : at.position;
                    source->seek(position);
                }
                { std::lock_guard l(mutex_); if (epoch == epoch_) infos_[track] = source->info(); }
                Block b;
                for (;;) {
                    { std::lock_guard l(mutex_); if (!current()) break; }
                    if (!source->read(b)) break;
                    position += b.seconds();
                    song = source->song();
                    deliver(std::move(b), 0, track, position, gain);
                    b = {};
                }
                lastTrack = track;
                lastEnd = position;
                if (!source->info().format.dop) deliver({}, bridge::kEndOfTrack, track, position, gain);
            } catch (const std::exception& e) {
                std::lock_guard l(mutex_);
                const std::string what = e.what();
                if (current()) {
                    status_.errors.push_back(isStream(which.path) && what.find(which.path) != what.npos ? what : which.path + ": " + what);
                    status_.lost.clear();
                }
            }
            lock.lock();
        }
        if (current()) {
            ended_ = true;
            raw_.push_back({{}, bridge::kFlush, lastTrack, lastEnd, {}, song, clock});
            changed_.notify_all();
        }
    }
}

void Player::processLoop() {
    uint64_t ready = 0; // the batch that the chain was made ready for
    std::unique_lock lock(mutex_);
    while (!quit_) {
        changed_.wait(lock, [this] { return quit_ || !raw_.empty(); });
        if (quit_) return;
        const uint64_t batch = batch_;
        auto chain = chain_; // the same for the whole batch
        done_.push_back(std::move(raw_.front()));
        raw_.pop_front();
        Raw raw = done_.back(); // a copy, as it may be needed again
        const double length = raw.block.frames() ? raw.block.seconds() : 0;
        const double scale = raw.block.format.dop ? 1 : replayGain_.scale(raw.gain);
        lock.unlock();

        const auto deliver = [&](Block b, double before) { // that long before the end of what went in
            if (!b.frames()) return;
            const double seconds = b.seconds();
            lock.lock();
            changed_.wait(lock, [&] { return quit_ || batch != batch_ || buffered_ < (adjusting_ && chain ? kAdjusting : kBuffer); });
            if (!quit_ && batch == batch_) {
                buffered_ += seconds;
                buffer_.push_back({std::move(b), raw.track, raw.position - before - seconds, scale != 1, raw.song, raw.clock - before - seconds});
                changed_.notify_all();
            }
            lock.unlock();
        };
        if (scale != 1) {
            for (double& s : raw.block.samples) s *= scale;
            raw.block.format.bits = 0;
        }
        if (!chain || raw.block.format.dop) deliver(std::move(raw.block), 0);
        else try {
            if (std::exchange(ready, batch) != batch) chain->reset();
            std::vector<bridge::Chunk> in;
            if (length > 0) in.push_back({raw.block.format.rate, raw.block.format.channels, raw.block.format.mask, std::move(raw.block.samples)});
            auto r = chain->process(in, raw.flags);
            double later = r.latency; // positions before zero are still the previous track's audio
            for (auto& c : r.chunks) later += c.rate ? double(c.frames()) / c.rate : 0;
            for (auto& c : r.chunks) {
                Block b{{c.rate, c.channels, c.channelMask, 0, false}, std::move(c.samples)};
                later -= b.seconds();
                deliver(std::move(b), later);
            }
        } catch (const std::exception& e) { fail(e.what()); }
        chain.reset(); // which may wait for its worker
        lock.lock();
        if (batch != batch_) continue;
        rawBuffered_ = raw_.empty() ? 0 : std::max(0.0, rawBuffered_ - length);
        if (raw.flags & bridge::kFlush) decoded_ = true;
        changed_.notify_all();
    }
}

void Player::updatePosition() {
    double late = output_->delay() + (resampler_ ? resampler_->delay() : 0);
    std::lock_guard lock(mutex_);
    tap_.late = late;
    tap_.at = std::chrono::steady_clock::now();
    if (flush_ || heard_.empty()) return;
    size_t i = heard_.size() - 1;
    while (i > 0 && late > heard_[i].length) late -= heard_[i--].length;
    double position = heard_[i].end - late;
    size_t track = heard_[i].track;
    if (position < 0 && track > 0) { // held back by the DSP chain since the track before
        const auto previous = infos_.find(track - 1);
        if (previous != infos_.end() && previous->second.length > 0) { --track; position += previous->second.length; }
    }
    status_.track = track;
    status_.position = std::max(0.0, position);
    status_.song = heard_[i].song;
    status_.underruns = output_->underruns();
    heard_.erase(heard_.begin(), heard_.begin() + long(i));
    const size_t keep = track > 0 ? track - 1 : 0;
    infos_.erase(infos_.begin(), infos_.lower_bound(keep));
    if (streamingQueue_) for (; pruned_ < keep && pruned_ < queue_.size(); ++pruned_) queue_[pruned_] = {};
}

void Player::give(Block block, double gain, bool outputScales) {
    if (gain != 1 && !outputScales && !block.format.dop) {
        for (double& v : block.samples) v *= gain;
        block.format.bits = 0;
    }
    if (!resampler_) output_->write(block);
    else if (const Block b = resampler_->process(block); b.frames()) output_->write(b);
}

void Player::fadeAway(std::deque<Item> rest, double seconds, double gain, bool outputScales) {
    double have = output_->delay() - 0.05;
    for (auto& i : rest) have += i.block.seconds();
    seconds = std::min(seconds, have);
    if (seconds < 0.005) return;
    const double until = output_->fade(0, seconds);
    if (until <= 0) return;
    const auto end = Clock::now() + std::chrono::duration<double>(until + 0.01);
    try {
        for (;;) {
            const double left = std::chrono::duration<double>(end - Clock::now()).count();
            { std::lock_guard lock(mutex_); if (quit_ || left <= 0) return; }
            if (rest.empty() || output_->delay() > left + 0.05) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue; }
            Block& b = rest.front().block;
            const size_t some = std::min(b.samples.size(), kSlice * b.format.channels);
            give({b.format, {b.samples.begin(), b.samples.begin() + long(some)}}, gain, outputScales);
            b.samples.erase(b.samples.begin(), b.samples.begin() + long(some));
            if (b.samples.empty()) rest.pop_front();
        }
    } catch (const std::exception&) {} // whatever comes next will tell
}

void Player::outputLoop() {
    Format format; // what the device is open for; rate 0 if it is not
    bool paused = false;
    bool holding = false; // the device has audio it was given
    bool faded = false;   // on the way to a pause
    Clock::time_point silent; // when that will be heard
    const auto drain = [this] {
        if (resampler_)
            if (const Block rest = resampler_->finish(); rest.frames()) output_->write(rest);
        output_->drain();
    };
    std::unique_lock lock(mutex_);
    while (!quit_) {
        if (flush_) {
            flush_ = false;
            auto rest = std::exchange(leaving_, {});
            while (!rest.empty() && !rest.back().block.format.sameStream(format)) rest.pop_back();
            const double seconds = std::exchange(fadeOut_, 0), gain = gain_;
            const bool scales = outputScales_;
            lock.unlock();
            if (seconds > 0 && holding && !paused && !faded) fadeAway(std::move(rest), seconds, gain, scales);
            output_->drop();
            output_->fade(1, 0);
            faded = false;
            if (resampler_) resampler_->reset();
            paused = holding = false;
            lock.lock();
            continue;
        }
        if (status_.state == State::Paused) {
            if (!paused && !faded && sounding_ && fades_.pause.out > 0) {
                const double seconds = std::min(fades_.pause.out, buffered_ + output_->delay() - 0.05);
                const double until = seconds < 0.005 ? 0 : output_->fade(0, seconds);
                faded = until > 0;
                silent = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(until + 0.01));
            }
            if (!paused && faded && Clock::now() < silent) { // it goes on until then
                if (buffer_.empty() || fill_ > 0 || !buffer_.front().block.format.sameStream(format)) {
                    changed_.wait_until(lock, silent, [&] { return quit_ || flush_ || status_.state != State::Paused; });
                    continue;
                }
            } else if (!paused) {
                sounding_ = false;
                lock.unlock();
                updatePosition();
                const bool held = !holding || output_->pause(true);
                lock.lock();
                paused = true;
                // Without help from the device, forget what it holds and decode it again later.
                if (!held && status_.state == State::Paused && !flush_) jump(status_.track, status_.position);
                continue;
            } else {
                changed_.wait(lock, [this] { return quit_ || flush_ || status_.state != State::Paused; });
                continue;
            }
        } else if (paused || faded) {
            const double in = fades_.pause.in;
            const bool here = holding && !format.dop;
            if (!here) fadeIn_ = in; // of what comes
            lock.unlock();
            if (here && in > 0 && !faded) output_->fade(0, 0);
            if (here && (in > 0 || faded)) output_->fade(1, in);
            if (paused) output_->pause(false);
            lock.lock();
            sounding_ = here;
            paused = faded = false;
            continue;
        }
        if (buffer_.empty()) {
            if (decoded_ && status_.state == State::Playing) {
                const uint64_t epoch = epoch_;
                lock.unlock();
                try { drain(); } catch (const std::exception& e) { fail(e.what()); }
                holding = false;
                lock.lock();
                if (epoch == epoch_) {
                    sounding_ = false;
                    status_.state = State::Stopped;
                    status_.position = 0;
                    changed_.notify_all();
                }
                continue;
            }
            if (!decoded_ && !status_.waiting && raw_.empty() && streams(status_.decoding)) fill_ = std::max(fill_, holding ? kRefill : kFirstFill);
            changed_.wait(lock, [this] { return quit_ || flush_ || !buffer_.empty() || (decoded_ && status_.state == State::Playing) || status_.state == State::Paused; });
            continue;
        }

        if (fill_ > 0) { // rather than a little sound at a time
            const auto enough = [this] { return decoded_ || status_.waiting || buffered_ + rawBuffered_ >= fill_; };
            changed_.wait(lock, [&] { return quit_ || flush_ || status_.state == State::Paused || enough(); });
            if (quit_ || flush_ || status_.state == State::Paused) continue;
            fill_ = 0;
            if (buffer_.empty()) continue; // it is processed again
        }

        Item item = std::move(buffer_.front());
        buffer_.pop_front();
        // Hand over a small piece at a time, so that a jump does not wait for a long block.
        if (item.block.frames() > kSlice) {
            Item rest{{item.block.format, {}}, item.track, item.position + double(kSlice) / item.block.format.rate, item.replayGain, item.song, item.clock + double(kSlice) / item.block.format.rate};
            const auto cut = item.block.samples.begin() + long(kSlice * item.block.format.channels);
            rest.block.samples.assign(cut, item.block.samples.end());
            item.block.samples.erase(cut, item.block.samples.end());
            buffer_.push_front(std::move(rest));
        }
        const double length = item.block.seconds(), gain = gain_;
        buffered_ = buffer_.empty() ? 0 : std::max(0.0, buffered_ - length);
        given_ = item.clock + length;
        const bool outputScales = outputScales_;
        const uint64_t epoch = epoch_, batch = batch_;
        const double begin = item.clock;
        const auto chain = item.block.format.dop ? nullptr : chain_;
        const bool again = !(decoded_ && buffer_.empty()); // it can be processed once more
        const double in = std::exchange(fadeIn_, 0);
        const Fades::One between = fades_.automatic;
        const auto info = infos_.find(item.track);
        const double whole = info == infos_.end() ? 0 : info->second.length;
        const bool followed = item.track != began_; // the one before, by itself
        const std::string codec = info == infos_.end() ? "" : info->second.codec;
        const uint32_t before = info == infos_.end() ? 0 : info->second.format.bits;
        lock.unlock();
        changed_.notify_all();

        std::vector<float> plain; // for visualisations
        if (!item.block.format.dop) plain.assign(item.block.samples.begin(), item.block.samples.end());

        const Format original = item.block.format; // fades do not count as changes
        if (!original.dop && (between.in > 0 || between.out > 0)) {
            bool any = false;
            for (size_t i = 0; i < item.block.frames(); ++i) {
                const double at = item.position + double(i) / original.rate; // below zero it is still the track before
                double level = 1;
                if (between.in > 0 && followed && at >= 0) level = std::min(level, at / between.in);
                if (between.out > 0 && whole > 0) level = std::min(level, std::max(0.0, (at < 0 ? -at : whole - at) / between.out));
                if (level < 1) { any = true; for (uint32_t c = 0; c < original.channels; ++c) item.block.samples[i * original.channels + c] *= level; }
            }
            if (any) item.block.format.bits = 0;
        }

        std::string problem;
        bool redirected = false;
        bool dead = false, opening = false; // the output failed, not only for this track
        const bool scaled = gain != 1 && !item.block.format.dop;
        try {
            if (!format.rate || !format.sameStream(item.block.format)) {
                if (format.rate) drain();
                format = {};
                resampler_.reset();
                opening = true;
                const Format device = output_->open(item.block.format);
                opening = false;
                redirected = device.rate != item.block.format.rate && chain && again && chain->redirect(item.block.format.rate, device.rate);
                if (device.rate != item.block.format.rate && !redirected) resampler_ = std::make_unique<Resampler>(item.block.format, device.rate);
                format = item.block.format;
                if (redirected) format.rate = device.rate; // which is what comes next
            }
            if (!redirected) {
                if (in > 0 && !original.dop) { output_->fade(0, 0); output_->fade(1, in); }
                give(std::move(item.block), gain, outputScales);
                holding = true;
            }
        } catch (const std::exception& e) {
            problem = e.what();
            dead = !dynamic_cast<const CannotPlay*>(&e);
            format = {};
            resampler_.reset();
        }

        const bool open = format.rate != 0;
        std::vector<Condition> conditions;
        if (open) {
            Format file = original;
            if (!file.bits) file.bits = before; // ReplayGain and DSPs left none
            conditions = output_->conditions(file);
            conditions.insert(conditions.begin(), {{"Lossless file", file.bits != 0, file.bits ? "" : whyNoSamples(codec)},
                                                   {"No resampling", !resampler_, resampler_ ? "resampled, as " + output_->rateReason() : ""}});
        }
        const auto unmet = std::find_if(conditions.begin(), conditions.end(), [](auto& c) { return !c.met; });
        const bool exact = open && !scaled && original.bits && unmet == conditions.end();
        const std::string why = unmet == conditions.end() ? "" : unmet->why;
        const std::string description = open ? output_->description() : "", device = open ? output_->brief() : "";
        const uint32_t rate = open ? output_->deviceRate() : 0;
        lock.lock();
        const bool convert = !problem.empty() && !dead && original.dop && !refusedDsd_.count(original.rate); // it is opened once more, as PCM
        if (!problem.empty() && !dead && !convert) status_.errors.push_back(problem);
        if (epoch != epoch_) continue;
        if (redirected) { // the DSP that chose the rate converts straight to the device's instead
            if (batch == batch_) {
                given_ = begin;
                fadeIn_ = in;
                processAgain();
            }
            continue;
        }
        forget();
        if (dead) { // no track would fare better
            status_.outputError = problem;
            status_.state = State::Paused;
            if (opening || heard_.empty()) jump(item.track, item.position);
            else jump(status_.track, status_.position);
            continue;
        }
        if (convert) {
            refusedDsd_.insert(original.rate);
            jump(item.track, item.position);
            continue;
        }
        if (!open) { // skip this track; the next may have a format the device takes
            jump(item.track + 1, 0);
            continue;
        }
        sounding_ = !original.dop;
        heard_.push_back({item.track, item.position + length, length, item.song});
        tap_.end += length;
        if (original.dop) tap_.samples.clear();
        else {
            const Format& f = original;
            if (tap_.rate != f.rate || tap_.channels != f.channels || tap_.mask != f.mask) {
                tap_.samples.clear();
                tap_.rate = f.rate; tap_.channels = f.channels; tap_.mask = f.mask;
            }
            tap_.samples.insert(tap_.samples.end(), plain.begin(), plain.end());
            tap_.late += length; // until the next look at the delay
            if (const size_t most = size_t(tap_.rate) * tap_.channels * 2; tap_.samples.size() > most) tap_.samples.erase(tap_.samples.begin(), tap_.samples.end() - long(most));
        }
        status_.output = description;
        status_.device = device;
        status_.rate = rate;
        status_.bitPerfect = exact;
        // A lossy file comes first: nothing else would help
        const std::string changes = scaled ? "volume is applied" : item.replayGain ? "ReplayGain is applied" : chain_ && !original.dop ? "DSPs are active" : "";
        status_.why = status_.bitPerfect ? "" : !changes.empty() && !(open && !original.bits && lossyName(codec)) ? changes : why;
        status_.conditions = std::move(conditions);
        lock.unlock();
        updatePosition();
        lock.lock();
    }
    lock.unlock();
    output_->drop();
}

} // namespace lv::audio
