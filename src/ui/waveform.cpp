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
    pool_.setMaxThreadCount(1);
    connect(c_, &Controller::trackChanged, this, &WaveformSeekbar::load);
    connect(c_, &Controller::stateChanged, this, &WaveformSeekbar::load);
    connect(c_, &Controller::componentsChanged, this, [this] { if (waveform_.points.empty()) { track_.reset(); load(); } }); // it may be readable now
    connect(c_, &Controller::positionChanged, this, [this] {
        if (waiting_ && c_->status().info.kept) start();
        const double all = length();
        if (const int x = all > 0 ? int(c_->status().position / all * width() * devicePixelRatioF()) : -1; x != drawn_) update();
    });
}
void WaveformSeekbar::showEvent(QShowEvent*) { load(); }

void WaveformSeekbar::load() {
    if (!isVisible()) return; // it is not read for nothing
    const core::TrackRef t = c_->state() == Controller::State::Stopped ? nullptr : c_->track();
    if (t ? track_ && t->path == track_->path && t->subsong == track_->subsong && t->start == track_->start && t->end == track_->end : !track_) return;
    track_.reset();
    if (t) track_ = audio::Track{t->path.str(), t->subsong, t->start, t->end};
    known_ = t ? t->length : 0;
    const unsigned mine = ++wanted_; // ends what is under way
    pool_.clear();
    waveform_ = {};
    whole_ = dragging_ = waiting_ = false;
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
    std::optional<WaveformBuilder> made;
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
    double seconds = 0;
    auto before = Clock::now();
    for (audio::Block b; !unwanted() && source->read(b); b = {}) {
        made->add(b);
        more = true;
        seconds += b.seconds();
        if (seconds > 24 * 3600) return; // it has no end
        tell();
        if (!source->info().component.empty()) rest(Clock::now() - before); // which may be playing it, too
        before = Clock::now();
    }
    if (unwanted()) return;
    show(mine, made->now(), true);
    if (seconds >= length * 0.99 - 0.5 && version == WaveformStore::version(track, expected)) store.keep(track, version, made->now()); // otherwise something went wrong
}

double WaveformSeekbar::length() const {
    const auto& s = c_->status();
    if (!track_ || c_->state() == Controller::State::Stopped) return 0;
    return s.info.length > 0 ? s.info.length : known_;
}
double WaveformSeekbar::timeAt(double x) const { return std::clamp(x / std::max(1, width()), 0.0, 1.0) * length(); }

void WaveformSeekbar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    const double all = length(), ratio = devicePixelRatioF();
    drawn_ = -1;
    if (all <= 0) return;
    p.scale(1 / ratio, 1 / ratio); // in pixels of the screen
    const int across = std::max(1, int(std::lround(width() * ratio))), high = std::max(1, int(std::lround(height() * ratio))), thin = std::max(1, int(ratio));
    const double middle = high / 2.0, tall = high * 0.47 / 127;
    drawn_ = int(c_->status().position / all * width() * ratio);
    const int played = dragging_ ? int(std::clamp(mouse_, 0.0, double(width())) * ratio) : drawn_;
    const QColor gone = accentColour(palette()), ahead = palette().color(QPalette::Text);
    const auto fill = [&](int x, double from, double to, QColor colour, int opaque) {
        colour.setAlpha(opaque);
        const int top = int(std::floor(from)), bottom = std::max(top + thin, int(std::ceil(to)));
        p.fillRect(x, top, 1, bottom - top, colour);
    };
    for (int x = 0; x < across; ++x) {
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
