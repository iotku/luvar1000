#include "render.h"

#include "visualisation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>
#include <variant>

namespace lv::ui {

namespace {

using Clock = std::chrono::steady_clock;
double since(Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); }

class FileHearing : public Hearing { // the sound up to a moment of our choice
    static constexpr double kKept = 1; // seconds, more than any of them looks back
    audio::Format format_;
    std::vector<float> samples_; // interleaved
    size_t first_ = 0, end_ = 0; // frames of the file: the first one in samples_, and the one after the last heard
    const double apart_;

public:
    FileHearing(const audio::Format& format, double apart) : format_(format), apart_(apart) {}
    bool isPlaying() const override { return true; }
    double apart() const override { return apart_; }
    size_t have() const { return first_ + samples_.size() / format_.channels; }
    void add(const audio::Block& b) { samples_.insert(samples_.end(), b.samples.begin(), b.samples.end()); }
    void hear(size_t end) {
        end_ = end;
        const size_t kept = size_t(kKept * format_.rate);
        if (end_ < first_ + 4 * kept) return; // not each time
        const size_t gone = std::min(have(), end_ - kept) - first_;
        samples_.erase(samples_.begin(), samples_.begin() + long(gone * format_.channels));
        first_ += gone;
    }
    audio::Player::Sound sound(size_t frames) const override { // silence before the beginning and after the end
        audio::Player::Sound out{format_.rate, format_.channels, format_.mask, std::vector<float>(frames * format_.channels)};
        const size_t from = std::max(first_, end_ - std::min(end_, frames)), to = std::min(have(), end_);
        if (from < to) std::copy(samples_.begin() + long((from - first_) * format_.channels), samples_.begin() + long((to - first_) * format_.channels), out.samples.end() - long((end_ - from) * format_.channels));
        return out;
    }
};

class Encoding { // in a thread of its own
    using Item = std::variant<QImage, audio::Block>;
    static constexpr size_t kMost = 12; // pictures that wait
    convert::VideoFile& file_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Item> waiting_;
    size_t pictures_ = 0; // among them
    bool ended_ = false, stopped_ = false;
    std::exception_ptr error_;
    double busy_ = 0;
    std::vector<QImage> spare_; // to be drawn on again, as fresh memory takes time
    std::thread thread_;

    void run() try {
        for (;;) {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [this] { return stopped_ || ended_ || !waiting_.empty(); });
            if (stopped_) return;
            const bool last = waiting_.empty();
            Item item;
            if (!last) {
                item = std::move(waiting_.front());
                waiting_.pop_front();
                if (item.index() == 0) --pictures_;
            }
            lock.unlock();
            changed_.notify_all();
            const auto began = Clock::now();
            if (last) file_.finish();
            else if (auto* p = std::get_if<QImage>(&item)) file_.picture(reinterpret_cast<const uint32_t*>(p->constBits()), size_t(p->bytesPerLine()) / 4);
            else file_.sound(std::get<audio::Block>(item));
            busy_ += since(began);
            if (auto* p = std::get_if<QImage>(&item)) { lock.lock(); spare_.push_back(std::move(*p)); lock.unlock(); }
            if (last) return;
        }
    } catch (...) {
        std::lock_guard lock(mutex_);
        error_ = std::current_exception();
        changed_.notify_all();
    }

public:
    explicit Encoding(convert::VideoFile& file) : file_(file), thread_([this] { run(); }) {}
    ~Encoding() {
        { std::lock_guard lock(mutex_); stopped_ = true; }
        changed_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    QImage empty(QSize size) {
        std::lock_guard lock(mutex_);
        if (spare_.empty()) return QImage(size, QImage::Format_RGB32);
        QImage out = std::move(spare_.back());
        spare_.pop_back();
        return out;
    }
    void add(Item item) {
        std::unique_lock lock(mutex_);
        const bool picture = item.index() == 0;
        if (picture) changed_.wait(lock, [this] { return error_ || pictures_ < kMost; });
        if (error_) std::rethrow_exception(error_);
        waiting_.push_back(std::move(item));
        pictures_ += picture;
        changed_.notify_all();
    }
    double finish() { // how long it was busy
        { std::lock_guard lock(mutex_); ended_ = true; }
        changed_.notify_all();
        thread_.join();
        if (error_) std::rethrow_exception(error_);
        return busy_;
    }
};

} // namespace

Rendered renderVideo(audio::Source& from, const std::string& path, const RenderSettings& settings, const std::function<bool(double)>& progress) {
    const auto began = Clock::now();
    const audio::Format format = from.info().format;
    const size_t dot = path.rfind('.');
    if (dot == path.npos) throw audio::Error("not .mp4 or .mkv: " + path);
    const std::string unfinished = path.substr(0, dot) + ".unfinished" + path.substr(dot);
    struct Remover { const std::string& path; ~Remover() { std::remove(path.c_str()); } }; // does nothing once it has its name

    Rendered out;
    convert::VideoFile file(unfinished, settings.video, format);
    const Remover remover{unfinished};
    out.encoder = file.encoder();
    out.refused = file.refused();
    FileHearing hearing(format, 1.0 / settings.video.rate);
    const std::unique_ptr<Visualisation> picture(Visualisation::make(settings.kind, &hearing));
    if (!picture) throw audio::Error("no such visualisation: " + settings.kind.toStdString());
    picture->setOptions(settings.options);
    const QSize size(settings.video.width, settings.video.height);

    Encoding encoding(file);
    audio::Block block;
    for (bool more = true;;) {
        const size_t end = size_t(std::llround(double(out.pictures + 1) * format.rate / settings.video.rate));
        while (more && hearing.have() < end) {
            if (!(more = from.read(block))) break;
            if (!block.format.sameStream(format)) throw audio::Error("the audio changes format midway");
            hearing.add(block);
            encoding.add(std::move(block));
        }
        if (!more && size_t(std::llround(double(out.pictures) * format.rate / settings.video.rate)) >= hearing.have()) break;
        hearing.hear(end);
        const auto drawing = Clock::now();
        QImage made = encoding.empty(size);
        picture->next(made);
        out.drawing += since(drawing);
        encoding.add(std::move(made));
        ++out.pictures;
        if (progress && out.pictures % size_t(settings.video.rate) == 0 && !progress(double(end) / format.rate)) throw audio::Error("stopped");
    }
    if (!out.pictures) throw audio::Error("there is no sound in it");
    out.encoding = encoding.finish();
    out.music = double(hearing.have()) / format.rate;
    if (std::rename(unfinished.c_str(), path.c_str())) throw audio::Error("cannot write " + path);
    out.took = since(began);
    return out;
}

} // namespace lv::ui
