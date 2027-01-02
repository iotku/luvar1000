#include "waveform.h"
#include "visualisation.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QMouseEvent>
#include <QPainter>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace lv::ui {

// The waveform

Waveform::Point Waveform::over(double from, double to) const {
    Point out;
    if (step <= 0 || points.empty() || from >= seconds()) return out;
    const size_t first = std::min(points.size() - 1, size_t(std::max(0.0, from) / step)), last = std::clamp(size_t(std::ceil(std::max(0.0, to) / step)), first + 1, points.size());
    double sum = 0;
    out = points[first];
    for (size_t i = first; i < last; ++i) {
        out.low = std::min(out.low, points[i].low);
        out.high = std::max(out.high, points[i].high);
        sum += double(points[i].loud) * points[i].loud;
    }
    out.loud = uint8_t(std::lround(std::sqrt(sum / double(last - first))));
    return out;
}

void WaveformBuilder::add(const audio::Block& b) {
    const uint32_t channels = b.format.channels;
    if (!channels || !b.format.rate) return;
    const double each = 1.0 / b.format.rate;
    if (made_.points.empty() && !count_) made_.step = std::max(made_.step, each); // a short one has fewer
    for (size_t i = 0; i + channels <= b.samples.size(); i += channels) {
        for (size_t c = 0; c < channels; ++c) {
            const double v = b.samples[i + c];
            low_ = count_ ? std::min(low_, v) : v;
            high_ = count_ ? std::max(high_, v) : v;
            sum_ += v * v;
            ++count_;
        }
        filled_ += each;
        if (filled_ >= made_.step - each / 2) close();
    }
}
static Waveform::Point point(double low, double high, double sum, size_t count) {
    const auto part = [](double v) { return std::lround(std::clamp(v, -1.0, 1.0) * 127); }; // NaN gives something, but in range
    if (!count || !std::isfinite(low + high + sum)) return {};
    return {int8_t(part(low)), int8_t(part(high)), uint8_t(part(std::sqrt(sum / double(count))))};
}
void WaveformBuilder::close() {
    auto& all = made_.points;
    all.push_back(point(low_, high_, sum_, count_));
    filled_ -= made_.step; // so that nothing adds up over a long track
    low_ = high_ = sum_ = 0;
    count_ = 0;
    if (all.size() < 2 * Waveform::kPoints) return;
    for (size_t i = 0; i < all.size() / 2; ++i) { // longer than expected
        const auto a = all[2 * i], b = all[2 * i + 1];
        all[i] = {std::min(a.low, b.low), std::max(a.high, b.high), uint8_t(std::lround(std::sqrt((a.loud * a.loud + b.loud * b.loud) / 2.0)))};
    }
    all.resize(all.size() / 2);
    made_.step *= 2;
}
Waveform WaveformBuilder::now() const {
    Waveform out = made_;
    if (count_ && filled_ > made_.step / 2) out.points.push_back(point(low_, high_, sum_, count_));
    return out;
}

// In parts

void WaveformParts::add(const audio::Block& b, bool second) {
    WaveformBuilder& from = second ? *second_ : first_;
    from.add(b);
    take(from, second ? start_ : 0);
}
void WaveformParts::take(const WaveformBuilder& from, size_t start) {
    if (!regular()) return; // then only the first one counts
    const auto& points = from.made().points;
    size_t& taken = &from == &first_ ? takenFirst_ : takenSecond_;
    for (; taken < points.size(); ++taken) {
        const size_t at = start + taken;
        if (at >= all_.size()) { all_.resize(at + 1); have_.resize(at + 1); }
        all_[at] = points[taken];
        have_[at] = true;
    }
}
void WaveformParts::startAt(size_t point) {
    second_.emplace(length_);
    start_ = point;
    takenSecond_ = 0;
}
std::optional<size_t> WaveformParts::gap(double seconds) const {
    for (size_t i = size_t(std::max(0.0, seconds) / step_); i < end_; ++i) if (i >= have_.size() || !have_[i]) return i;
    return {};
}
bool WaveformParts::secondEnds() {
    const size_t at = *second();
    if (double(at) * step_ < length_ * 0.99 - 0.5) return false;
    end_ = std::min(end_, at);
    return true;
}
Waveform WaveformParts::now() const {
    if (finished_ || !start_ || !regular()) return first_.now();
    return {step_, all_};
}

// On disk

static constexpr quint32 kMark = 0x4c565731; // the first bytes of each file; changes with what is in it

QString WaveformStore::usual() {
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return cache.isEmpty() ? cache : cache + "/waveforms";
}
std::string WaveformStore::version(const audio::Track& t, double length) {
    if (audio::isAddress(t.path)) return "from a server, " + std::to_string(std::lround(length));
    std::error_code e, f;
    const auto size = std::filesystem::file_size(t.path, e);
    const auto time = std::filesystem::last_write_time(t.path, f);
    return e || f ? "" : std::to_string(size) + " " + std::to_string(time.time_since_epoch().count());
}
QString WaveformStore::file(const audio::Track& t) const {
    const std::string key = t.path + "\n" + std::to_string(t.subsong) + "\n" + std::to_string(t.start) + "\n" + std::to_string(t.end);
    return folder_ + "/" + QCryptographicHash::hash(QByteArrayView(key.data(), qsizetype(key.size())), QCryptographicHash::Sha1).toHex();
}
std::optional<Waveform> WaveformStore::find(const audio::Track& t, double length) const {
    if (folder_.isEmpty()) return {};
    QFile f(file(t));
    if (!f.open(QIODevice::ReadOnly)) return {};
    QDataStream in(&f);
    quint32 mark = 0;
    QByteArray version, points;
    Waveform w;
    in >> mark;
    if (mark != kMark) return {};
    in >> version >> w.step >> points;
    if (in.status() != QDataStream::Ok || version.isEmpty() || version.toStdString() != WaveformStore::version(t, length) || !(w.step > 0) || points.isEmpty() || points.size() % 3) return {};
    for (qsizetype i = 0; i < points.size(); i += 3) w.points.push_back({int8_t(points[i]), int8_t(points[i + 1]), uint8_t(points[i + 2])});
    return w;
}
void WaveformStore::keep(const audio::Track& t, const std::string& version, const Waveform& w) const {
    if (folder_.isEmpty() || version.empty() || w.points.empty() || !QDir().mkpath(folder_)) return;
    QByteArray points;
    points.reserve(qsizetype(w.points.size() * 3));
    for (auto& p : w.points) points.append(char(p.low)).append(char(p.high)).append(char(p.loud));
    QSaveFile f(file(t));
    if (!f.open(QIODevice::WriteOnly)) return;
    QDataStream(&f) << kMark << QByteArray::fromStdString(version) << w.step << points;
    f.commit();
    const auto all = QDir(folder_).entryInfoList(QDir::Files, QDir::Time); // the newest first
    for (qsizetype i = kMost; i < all.size(); ++i) QFile::remove(all[i].filePath());
}

// The seekbar

WaveformSeekbar::WaveformSeekbar(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller) {
    setObjectName("waveform");
    setMinimumSize(60, 24);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent); // it fills all of itself
    pool_.setMaxThreadCount(1);
    connect(c_, &Controller::trackChanged, this, &WaveformSeekbar::load);
    connect(c_, &Controller::stateChanged, this, &WaveformSeekbar::load);
    connect(c_, &Controller::componentsChanged, this, [this] { if (waveform_.points.empty()) { track_.reset(); load(); } }); // it may be readable now
    connect(c_, &Controller::positionChanged, this, [this] {
        playing_ = c_->status().position;
        if (waiting_ && c_->status().info.kept) start();
        const double all = length();
        const double ratio = devicePixelRatioF();
        const int x = all > 0 ? int(c_->status().position / all * width() * ratio) : -1;
        if (x == drawn_) return;
        if (x < 0 || drawn_ < 0) return update();
        // Only what is between them looks different, and all of it takes long to draw
        const int from = int(std::min(x, drawn_) / ratio) - 1, to = int(std::ceil((std::max(x, drawn_) + ratio) / ratio)) + 1;
        drawn_ = x;
        update(from, 0, to - from, height());
    });
}
void WaveformSeekbar::showEvent(QShowEvent*) { load(); }

void WaveformSeekbar::load() {
    if (!isVisible()) return; // it is not read for nothing
    const core::TrackRef t = c_->state() == Controller::State::Stopped ? nullptr : c_->track();
    if (t ? track_ && t->path == track_->path && t->subsong() == track_->subsong && t->start() == track_->start && t->end() == track_->end : !track_) return;
    track_.reset();
    if (t) track_ = audio::Track{t->path.str(), t->subsong(), t->start(), t->end()};
    known_ = t ? t->length : 0;
    const unsigned mine = ++wanted_; // ends what is under way
    pool_.clear();
    waveform_ = {};
    whole_ = dragging_ = waiting_ = false;
    playing_ = 0; // until the player says otherwise
    update();
    if (!t || !c_->decoders()) return;
    if (!audio::isAddress(t->path.str())) return start();
    if (auto kept = known_ > 0 ? WaveformStore().find(*track_, known_) : std::nullopt) return show(mine, std::move(*kept), true);
    waiting_ = true; // servers are not asked for everything twice, so it is read along with the player. Stations are not kept
}
void WaveformSeekbar::start() {
    waiting_ = false;
    pool_.start([this, mine = wanted_.load(), open = c_->opener(), track = *track_, length = known_] {
        try { scan(track, length, mine, open); }
        catch (const std::exception& e) { if (mine == wanted_) QMetaObject::invokeMethod(this, [this, text = "No waveform: " + qt(e.what())] { c_->log(text); }); }
    });
}
void WaveformSeekbar::show(unsigned mine, Waveform w, bool whole) {
    QMetaObject::invokeMethod(this, [this, mine, whole, w = std::move(w)] {
        if (mine != wanted_) return;
        waveform_ = w;
        whole_ = whole;
        update();
    });
}
void WaveformSeekbar::scan(const audio::Track& track, double expected, unsigned mine, const std::function<std::unique_ptr<audio::Source>(const audio::Track&)>& open) {
    using Clock = std::chrono::steady_clock;
    const auto unwanted = [&] { return mine != wanted_; };
    const auto rest = [&](Clock::duration time) { for (const auto until = Clock::now() + time; !unwanted() && Clock::now() < until;) QThread::msleep(10); };
    const bool afar = audio::isAddress(track.path);
    const WaveformStore store(afar && expected <= 0 ? QString() : WaveformStore::usual()); // nothing would tell versions apart
    if (auto known = store.find(track, expected)) return show(mine, std::move(*known), true);
    rest(std::chrono::milliseconds(300)); // playing comes first, and one may be skipping through tracks
    if (unwanted()) return;
    std::optional<WaveformParts> made;
    auto shown = Clock::now();
    bool more = false;
    const auto tell = [&] { if (more && Clock::now() - shown > std::chrono::milliseconds(150)) { more = false; shown = Clock::now(); show(mine, made->now(), false); } };
    audio::Track wanted = track;
    wanted.cancelled = [&] { tell(); return unwanted(); }; // asked while it waits for a share to be mounted, or for a server
    wanted.onlyKept = afar;
    const auto source = open(wanted);
    const std::string version = WaveformStore::version(track, expected);
    const double length = source->info().length;
    made.emplace(length);
    double seconds = 0; // read from the start on
    // The player may be using the same component, and gets a turn between any two requests. A slow one gets rests as well
    double heard = 0, busy = 0;
    const bool shared = !source->info().component.empty();
    const auto worked = [&](Clock::duration took, double audio) {
        heard += audio;
        busy += std::chrono::duration<double>(took).count();
        if (heard < 0.1 && busy < 0.05) return;
        if (shared && heard < 8 * busy) rest(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(busy)));
        heard = busy = 0;
    };

    // A second reader goes ahead to where the track plays, if the first would take long to get there. It leaves the first one
    // where it is, to fill in the rest: many components go back only by decoding from the start
    std::unique_ptr<audio::Source> second;
    bool jumps = !afar && length > 0; // what comes from a server is read in the order in which it arrives
    size_t ahead = 0;                 // where the second one is
    double readTime = 0, readAudio = 0;
    const auto speed = [&] { return readTime > 0 ? readAudio / readTime : 0; };
    const auto close = [&](size_t from, size_t to) { return from <= to && double(to - from) * made->step() <= speed(); }; // a second of reading
    const auto giveUp = [&] { jumps = false; second.reset(); };
    const auto jump = [&](size_t to) { // in steps, so that the player has its turns. False: not there, or not yet
        try {
            if (!second) { second = open(wanted); ahead = 0; }
            if (to < ahead) ahead = 0;
            double step = 2, spent = 0, passed = 0;
            const double aim = playing_;
            while (ahead < to) {
                const size_t next = std::min(to, ahead + std::max<size_t>(1, size_t(step / made->step())));
                const auto before = Clock::now();
                second->seek(double(next) * made->step());
                const auto took = Clock::now() - before;
                const double cost = std::chrono::duration<double>(took).count(), way = double(next - ahead) * made->step();
                spent += cost;
                passed += way;
                ahead = next;
                step = cost < 0.02 ? step * 2 : cost > 0.1 ? std::max(0.5, step / 2) : step;
                if (spent > 0.5 && passed < 1.5 * speed() * spent) return giveUp(), false; // it decodes all that it skips
                worked(took, way);
                tell();
                if (unwanted() || std::fabs(playing_ - aim) > 5) return false; // gone elsewhere meanwhile
            }
            made->startAt(to);
            return true;
        } catch (const std::exception&) { return giveUp(), false; } // it cannot seek
    };

    while (!unwanted()) {
        if (jumps && !made->regular()) giveUp(); // longer than it said
        bool other = false;
        if (jumps && readAudio > 1) {
            const auto gap = made->gap(playing_);
            if (gap && !close(made->first(), *gap)) {
                if (second && made->second() && close(*made->second(), *gap)) other = true;
                else if (jump(*gap)) other = true;
                else continue;
            }
        }
        const auto before = Clock::now();
        audio::Block b;
        const bool some = (other ? second : source)->read(b);
        const auto took = Clock::now() - before;
        if (!some) {
            if (!other) { made->finish(); break; }
            if (!made->secondEnds()) giveUp(); // too early, so it is not to be trusted
            continue;
        }
        readTime += std::chrono::duration<double>(took).count();
        readAudio += b.seconds();
        made->add(b, other);
        if (other) ahead = *made->second();
        else seconds += b.seconds();
        more = true;
        if (seconds > 24 * 3600) return; // it has no end
        if (made->whole()) break;
        tell();
        worked(took, b.seconds());
    }
    if (unwanted()) return;
    show(mine, made->now(), true);
    if ((made->whole() || seconds >= length * 0.99 - 0.5) && version == WaveformStore::version(track, expected)) store.keep(track, version, made->now()); // otherwise something went wrong
}

double WaveformSeekbar::length() const {
    const auto& s = c_->status();
    if (!track_ || c_->state() == Controller::State::Stopped) return 0;
    return s.info.length > 0 ? s.info.length : known_;
}
double WaveformSeekbar::timeAt(double x) const { return std::clamp(x / std::max(1, width()), 0.0, 1.0) * length(); }

void WaveformSeekbar::paintEvent(QPaintEvent* e) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    const double all = length(), ratio = devicePixelRatioF();
    if (all <= 0) { drawn_ = -1; return; }
    p.scale(1 / ratio, 1 / ratio); // in pixels of the screen
    const int across = std::max(1, int(std::lround(width() * ratio))), high = std::max(1, int(std::lround(height() * ratio))), thin = std::max(1, int(ratio));
    const double middle = high / 2.0, tall = high * 0.47 / 127;
    if (e->region() == QRegion(rect())) drawn_ = int(c_->status().position / all * width() * ratio); // otherwise the rest still shows the last one
    const int played = dragging_ ? int(std::clamp(mouse_, 0.0, double(width())) * ratio) : drawn_;
    const QColor gone = accentColour(palette()), ahead = palette().color(QPalette::Text);
    const auto fill = [&](int x, double from, double to, QColor colour, int opaque) {
        colour.setAlpha(opaque);
        const int top = int(std::floor(from)), bottom = std::max(top + thin, int(std::ceil(to)));
        p.fillRect(x, top, 1, bottom - top, colour);
    };
    const int first = std::max(0, int(std::floor(e->rect().left() * ratio))), end = std::min(across, int(std::ceil((e->rect().right() + 1) * ratio)));
    for (int x = first; x < end; ++x) {
        const auto v = waveform_.over(all * x / across, all * (x + 1) / across);
        const QColor& colour = x < played ? gone : ahead;
        fill(x, middle - v.high * tall, middle - v.low * tall, colour, x < played ? 130 : 70); // the highest samples
        if (v.loud) fill(x, middle - v.loud * tall, middle + v.loud * tall, colour, x < played ? 255 : 130);
    }
    p.fillRect(played, 0, thin, high, gone);
    if (mouse_ >= 0 && !dragging_) { QColor c = ahead; c.setAlpha(110); p.fillRect(int(mouse_ * ratio), 0, thin, high, c); }
}

void WaveformSeekbar::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) { dragging_ = false; update(); return QWidget::mousePressEvent(e); } // which calls it off
    if (length() <= 0) return;
    dragging_ = true;
    mouseMoveEvent(e);
}
void WaveformSeekbar::mouseMoveEvent(QMouseEvent* e) {
    if (length() <= 0) return;
    mouse_ = std::clamp(e->position().x(), 0.0, double(width()));
    QToolTip::showText(e->globalPosition().toPoint(), qt(core::formatTime(timeAt(mouse_))), this);
    update();
}
void WaveformSeekbar::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !std::exchange(dragging_, false)) return;
    c_->seek(timeAt(e->position().x()));
    if (!rect().contains(e->position().toPoint())) mouse_ = -1;
    update();
}
void WaveformSeekbar::leaveEvent(QEvent*) { if (!dragging_) mouse_ = -1; update(); }

} // namespace lv::ui
