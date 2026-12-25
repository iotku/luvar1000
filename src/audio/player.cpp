#include "player.h"
#include "cue.h"

#include <algorithm>
#include <cmath>

namespace lv::audio {

Player::Player(Open open, std::unique_ptr<Output> output, std::shared_ptr<bridge::Processor> chain)
    : open_(std::move(open)), output_(std::move(output)), chain_(std::move(chain)) {
    decoder_ = std::thread([this] { decodeLoop(); });
    writer_ = std::thread([this] { outputLoop(); });
}

Player::~Player() {
    { std::lock_guard lock(mutex_); quit_ = true; }
    changed_.notify_all();
    decoder_.join();
    writer_.join();
}

void Player::jump(size_t track, double position) {
    ++epoch_;
    status_.waiting = false;
    buffer_.clear();
    buffered_ = 0;
    heard_.clear();
    tap_.samples.clear();
    flush_ = true;
    status_.song.reset();
    fill_ = streams(track) ? kFirstFill : 0;
    if (track >= queue_.size()) {
        jump_.reset();
        decoded_ = true;
        status_.state = State::Stopped;
        status_.position = 0;
    } else {
        jump_ = Jump{track, std::max(0.0, position)};
        decoded_ = false;
        status_.track = track;
        status_.position = jump_->position;
        status_.decoding = track;
    }
    changed_.notify_all();
}

void Player::play(std::vector<Track> queue, size_t first, double start, bool more) {
    std::lock_guard lock(mutex_);
    queue_ = std::move(queue);
    more_ = more;
    infos_.clear();
    status_.errors.clear();
    status_.outputError.clear();
    status_.state = State::Playing;
    jump(first, start);
}
bool Player::setNext(const std::optional<Track>& next) {
    std::lock_guard lock(mutex_);
    if (status_.state == State::Stopped || decoded_ || (status_.decoding > status_.track && !status_.waiting)) return false;
    queue_.resize(status_.decoding + 1);
    if (next) queue_.push_back(*next);
    more_ = next.has_value();
    changed_.notify_all();
    return true;
}
void Player::stop() { std::lock_guard lock(mutex_); jump(queue_.size(), 0); }
void Player::skipTo(size_t track) { std::lock_guard lock(mutex_); if (status_.state != State::Stopped) jump(track, 0); }
void Player::seek(double seconds) {
    std::lock_guard lock(mutex_);
    if (status_.state == State::Stopped) return;
    if (const auto i = infos_.find(status_.track); streams(status_.track) && i != infos_.end() && !i->second.canSeek) return; // would only connect again
    jump(status_.track, seconds);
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
    std::swap(chain_, chain); // the old one goes after the lock, unless the decode thread still has it
    if (status_.state != State::Stopped) jump(status_.track, status_.position);
}
void Player::setReplayGain(const ReplayGainMode& mode) {
    std::lock_guard lock(mutex_);
    replayGain_ = mode;
    if (status_.state != State::Stopped) jump(status_.track, status_.position); // what is buffered has the old gain
}

Player::Status Player::status() const {
    std::lock_guard lock(mutex_);
    Status s = status_;
    s.buffered = buffered_;
    s.buffering = s.state == State::Playing && fill_ > 0;
    if (auto i = infos_.find(s.track); i != infos_.end()) s.info = i->second;
    return s;
}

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

void Player::push(std::unique_lock<std::mutex>& lock, uint64_t epoch, Item item) {
    const double most = streams(item.track) ? kStreamBuffer : kBuffer;
    changed_.wait(lock, [&] { return quit_ || epoch != epoch_ || buffered_ < std::max(most, fill_ + 1); });
    if (quit_ || epoch != epoch_) return;
    const double length = item.block.seconds();
    buffered_ += length;
    item.position -= length; // it came with the end
    buffer_.push_back(std::move(item));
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
        const auto chain = chain_; // changing it jumps
        const auto current = [&] { return !quit_ && epoch == epoch_; };

        // Audio for the device, and how far into the track it reaches.
        bool scaled = false; // by ReplayGain, in the current track
        std::shared_ptr<const Fields> song;
        const auto deliver = [&](Block b, size_t track, double end) {
            if (!b.frames()) return;
            lock.lock();
            push(lock, epoch, {std::move(b), track, end, scaled, song});
            lock.unlock();
        };
        const auto processed = [&](std::vector<bridge::Chunk> in, uint32_t flags, size_t track, double position) {
            auto r = chain->process(in, flags);
            double end = position - r.latency; // before zero: still the previous track's audio
            double later = 0;
            for (auto& c : r.chunks) later += c.rate ? double(c.frames()) / c.rate : 0;
            for (auto& c : r.chunks) {
                Block b{{c.rate, c.channels, c.channelMask, 0, false}, std::move(c.samples)};
                later -= b.seconds();
                deliver(std::move(b), track, end - later);
            }
        };

        lock.unlock();
        if (chain) chain->reset();
        lock.lock();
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
            song.reset();
            const ReplayGainMode mode = replayGain_;
            lock.unlock();
            try {
                auto source = isAddress(which.path) ? open_(which) : cutToTrack(open_(which), which);
                const double scale = source->info().format.dop ? 1 : mode.scale(source->info().gain);
                scaled = scale != 1;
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
                    if (scaled) {
                        for (double& s : b.samples) s *= scale;
                        b.format.bits = 0;
                    }
                    if (chain && !b.format.dop) processed({{b.format.rate, b.format.channels, b.format.mask, std::move(b.samples)}}, 0, track, position);
                    else deliver(std::move(b), track, position);
                    b = {};
                }
                lastTrack = track;
                lastEnd = position;
                if (chain && !source->info().format.dop) processed({}, bridge::kEndOfTrack, track, position);
            } catch (const std::exception& e) {
                std::lock_guard l(mutex_);
                if (current()) status_.errors.push_back(which.path + ": " + e.what());
            }
            lock.lock();
        }
        if (chain && current()) {
            lock.unlock();
            processed({}, bridge::kFlush, lastTrack, lastEnd);
            lock.lock();
        }
        if (current()) {
            decoded_ = true;
            changed_.notify_all();
        }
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
}

void Player::outputLoop() {
    Format format; // what the device is open for; rate 0 if it is not
    bool paused = false;
    bool holding = false; // the device has audio it was given
    const auto drain = [this] {
        if (resampler_)
            if (const Block rest = resampler_->finish(); rest.frames()) output_->write(rest);
        output_->drain();
    };
    std::unique_lock lock(mutex_);
    while (!quit_) {
        if (flush_) {
            flush_ = false;
            lock.unlock();
            output_->drop();
            if (resampler_) resampler_->reset();
            paused = holding = false;
            lock.lock();
            continue;
        }
        if (status_.state == State::Paused) {
            if (!paused) {
                lock.unlock();
                updatePosition();
                const bool held = !holding || output_->pause(true);
                lock.lock();
                paused = true;
                // Without help from the device, forget what it holds and decode it again later.
                if (!held && status_.state == State::Paused && !flush_) jump(status_.track, status_.position);
                continue;
            }
            changed_.wait(lock, [this] { return quit_ || flush_ || status_.state != State::Paused; });
            continue;
        }
        if (paused) {
            paused = false;
            lock.unlock();
            output_->pause(false);
            lock.lock();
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
                    status_.state = State::Stopped;
                    status_.position = 0;
                    changed_.notify_all();
                }
                continue;
            }
            if (!decoded_ && !status_.waiting && streams(status_.decoding)) fill_ = std::max(fill_, holding ? kRefill : kFirstFill);
            changed_.wait(lock, [this] { return quit_ || flush_ || !buffer_.empty() || (decoded_ && status_.state == State::Playing) || status_.state == State::Paused; });
            continue;
        }

        if (fill_ > 0) { // rather than a little sound at a time
            const auto enough = [this] { return decoded_ || status_.waiting || buffered_ >= fill_; };
            changed_.wait(lock, [&] { return quit_ || flush_ || status_.state == State::Paused || enough(); });
            if (quit_ || flush_ || status_.state == State::Paused) continue;
            fill_ = 0;
        }

        Item item = std::move(buffer_.front());
        buffer_.pop_front();
        // Hand over a small piece at a time, so that a jump does not wait for a long block.
        if (item.block.frames() > kSlice) {
            Item rest{{item.block.format, {}}, item.track, item.position + double(kSlice) / item.block.format.rate, item.replayGain, item.song};
            const auto cut = item.block.samples.begin() + long(kSlice * item.block.format.channels);
            rest.block.samples.assign(cut, item.block.samples.end());
            item.block.samples.erase(cut, item.block.samples.end());
            buffer_.push_front(std::move(rest));
        }
        const double length = item.block.seconds(), gain = gain_;
        buffered_ = buffer_.empty() ? 0 : std::max(0.0, buffered_ - length);
        const bool outputScales = outputScales_;
        const uint64_t epoch = epoch_;
        lock.unlock();
        changed_.notify_all();

        std::vector<float> plain; // for visualisations
        if (!item.block.format.dop) plain.assign(item.block.samples.begin(), item.block.samples.end());

        std::string problem;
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
                if (device.rate != item.block.format.rate) resampler_ = std::make_unique<Resampler>(item.block.format, device.rate);
                format = item.block.format;
            }
            if (scaled && !outputScales) {
                for (double& s : item.block.samples) s *= gain;
                item.block.format.bits = 0;
            }
            if (!resampler_) output_->write(item.block);
            else if (const Block b = resampler_->process(item.block); b.frames()) output_->write(b);
            holding = true;
        } catch (const std::exception& e) {
            problem = e.what();
            dead = !dynamic_cast<const CannotPlay*>(&e);
            format = {};
            resampler_.reset();
        }

        const bool open = format.rate != 0;
        const bool exact = open && !resampler_ && !scaled && output_->exact(item.block.format);
        const std::string resampled = resampler_ ? "resampled, as " + output_->rateReason() : "";
        const std::string description = open ? output_->description() : "";
        lock.lock();
        if (!problem.empty() && !dead) status_.errors.push_back(problem);
        if (epoch != epoch_) continue;
        if (dead) { // no track would fare better
            status_.outputError = problem;
            status_.state = State::Paused;
            if (opening || heard_.empty()) jump(item.track, item.position);
            else jump(status_.track, status_.position);
            continue;
        }
        if (!open) { // skip this track; the next may have a format the device takes
            jump(item.track + 1, 0);
            continue;
        }
        heard_.push_back({item.track, item.position + length, length, item.song});
        if (item.block.format.dop) tap_.samples.clear();
        else {
            const Format& f = item.block.format;
            if (tap_.rate != f.rate || tap_.channels != f.channels || tap_.mask != f.mask) {
                tap_.samples.clear();
                tap_.rate = f.rate; tap_.channels = f.channels; tap_.mask = f.mask;
            }
            tap_.samples.insert(tap_.samples.end(), plain.begin(), plain.end());
            tap_.late += length; // until the next look at the delay
            if (const size_t most = size_t(tap_.rate) * tap_.channels * 2; tap_.samples.size() > most) tap_.samples.erase(tap_.samples.begin(), tap_.samples.end() - long(most));
        }
        status_.output = description;
        status_.bitPerfect = exact;
        status_.why = exact ? "" : scaled ? "volume is applied" : item.replayGain ? "ReplayGain is applied"
                    : chain_ && !item.block.format.dop ? "DSPs are active" : resampler_ ? resampled
                    : !item.block.format.bits ? "the decoder outputs floating point" : output_->whyInexact();
        lock.unlock();
        updatePosition();
        lock.lock();
    }
    lock.unlock();
    output_->drop();
}

} // namespace lv::audio
