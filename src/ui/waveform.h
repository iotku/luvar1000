// The playing track as a waveform, in which a click goes to that place.
#pragma once
#include "controller.h"

#include <QWidget>

#include <atomic>

namespace lv::ui {

// How far the samples reach in each part of a track, and how loud they are
struct Waveform {
    struct Point { int8_t low = 0, high = 0; uint8_t loud = 0; bool operator==(const Point&) const = default; }; // of 127
    static constexpr size_t kPoints = 2048; // of a track of known length; up to twice that otherwise
    double step = 0; // seconds in each
    std::vector<Point> points{};
    double seconds() const { return step * double(points.size()); }
    Point over(double from, double to) const; // seconds; nothing where there is none
};

class WaveformBuilder { // from the audio, in order
public:
    explicit WaveformBuilder(double length) { made_.step = length > 0 ? length / double(Waveform::kPoints) : 0.01; } // 0: not known
    void add(const audio::Block& block);
    Waveform now() const; // so far
    const Waveform& made() const { return made_; } // without the point that is being made

private:
    void close();
    Waveform made_;
    double low_ = 0, high_ = 0, sum_ = 0, filled_ = 0; // of the point that is being made; filled_: seconds
    size_t count_ = 0;
};

// Read by one from the start, and by a second one that begins anywhere. Points are counted from the start of the track
class WaveformParts {
public:
    explicit WaveformParts(double length) : first_(length), length_(length), step_(first_.made().step) {}
    void add(const audio::Block& block, bool second);
    void startAt(size_t point); // the second one goes on from there
    double step() const { return step_; }
    size_t first() const { return first_.made().points.size(); } // where each is
    std::optional<size_t> second() const { return second_ ? std::optional(start_ + second_->made().points.size()) : std::nullopt; }
    std::optional<size_t> gap(double seconds) const; // the first point from there on that is not known yet
    bool secondEnds(); // the track ends where the second one is. False if that is too early
    void finish() { finished_ = true; } // the first one is at the end
    bool regular() const { return first_.made().step == step_ && (!second_ || second_->made().step == step_); } // both have the same points
    bool whole() const { return finished_ || (length_ > 0 && second_ && regular() && !gap(0)); }
    Waveform now() const;

private:
    void take(const WaveformBuilder& from, size_t start);
    WaveformBuilder first_;
    std::optional<WaveformBuilder> second_{};
    double length_, step_;
    size_t start_ = 0, end_ = Waveform::kPoints, takenFirst_ = 0, takenSecond_ = 0;
    std::vector<Waveform::Point> all_{};
    std::vector<bool> have_{};
    bool finished_ = false;
};

// Keeps them on disk, for each track until its file changes. In any thread; without a folder it keeps nothing
class WaveformStore {
public:
    static constexpr int kMost = 10000; // the oldest go first
    explicit WaveformStore(QString folder = usual()) : folder_(std::move(folder)) {}
    static QString usual();
    // length: seconds, which tells versions of tracks from servers apart
    std::optional<Waveform> find(const audio::Track& track, double length = 0) const;
    void keep(const audio::Track& track, const std::string& version, const Waveform& waveform) const;
    static std::string version(const audio::Track& track, double length = 0); // of the file; empty if it cannot be read

private:
    QString file(const audio::Track& track) const;
    QString folder_;
};

class WaveformSeekbar : public QWidget {
    Q_OBJECT

public:
    explicit WaveformSeekbar(Controller* controller, QWidget* parent = nullptr);
    ~WaveformSeekbar() override { ++wanted_; }
    const Waveform& waveform() const { return waveform_; }
    bool whole() const { return whole_; } // otherwise there is none, or more to come
    QSize sizeHint() const override { return {400, 60}; }

protected:
    void paintEvent(QPaintEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent* e) override;

private:
    void load();
    void start(); // reading it, or finding what was kept
    void scan(const audio::Track& track, double length, unsigned mine, const std::function<std::unique_ptr<audio::Source>(const audio::Track&)>& open);
    void show(unsigned mine, Waveform waveform, bool whole); // from any thread
    double length() const; // seconds; 0 if there is nowhere to go to
    double timeAt(double x) const;
    Controller* c_;
    std::optional<audio::Track> track_; // shown. Not a TrackRef, which would keep the library as it was then
    double known_ = 0; // its length, by its tags
    Waveform waveform_;
    bool whole_ = false, dragging_ = false;
    bool waiting_ = false; // for the player to have connected to its server
    double mouse_ = -1; // where it is; -1: elsewhere
    int drawn_ = -1;    // the position, in pixels
    std::atomic<unsigned> wanted_{0}; // counts up with each track
    std::atomic<double> playing_{0}; // the position, for the thread that reads
    QThreadPool pool_;  // last, so that it finishes before the rest goes
};

} // namespace lv::ui
