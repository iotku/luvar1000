#include "visualisation.h"

#include "spectrum.h"

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QCursor>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace lv::ui {

const std::vector<Visualisation::Kind>& Visualisation::kinds() {
    static const std::vector<Kind> all{{"spectrum", "Spectrum"}, {"spectrogram", "Spectrogram"}, {"oscilloscope", "Oscilloscope"}, {"vu_meter", "VU meter"}, {"peak_meter", "Peak meter"}};
    return all;
}
Visualisation* Visualisation::make(const QString& id, Hearing* from, QWidget* parent) {
    if (id == "spectrum") return new Spectrum(from, parent);
    if (id == "spectrogram") return new Spectrogram(from, parent);
    if (id == "oscilloscope") return new Oscilloscope(from, parent);
    if (id == "vu_meter" || id == "peak_meter") return new VuMeter(from, id == "peak_meter", parent);
    return nullptr;
}

Visualisation::Visualisation(const char* id, Hearing* from, QWidget* parent) : QWidget(parent), from_(from) {
    setObjectName(id);
    setAttribute(Qt::WA_OpaquePaintEvent); // each fills all of itself, so what is below need not be drawn for every picture
    timer_.setInterval(33);
    connect(&timer_, &QTimer::timeout, this, [this] { if (!step()) timer_.stop(); update(); });
    connect(from_, &Hearing::playingChanged, this, &Visualisation::restart);
}
void Visualisation::showEvent(QShowEvent*) { restart(); }
void Visualisation::hideEvent(QHideEvent*) { timer_.stop(); }
void Visualisation::restart() { if (isVisible() && !covered_) timer_.start(); }

void Visualisation::beSmall() {
    little_ = true;
    values_.clear();
    setMinimumSize(20, 22);
    setMaximumSize(92, 22);
}

void Visualisation::next(QImage& onto) {
    if (size() != onto.size()) resize(onto.size());
    step();
    render(&onto, {}, {}, {});
}

Visualisation* Visualisation::showFullScreen() {
    Visualisation* v = make(objectName(), from_, window()); // on top of that window, and closed with it
    v->full_ = true;
    v->setOptions(options_);
    connect(v, &Visualisation::optionsChanged, this, [this, v] { setOptions(v->options()); emit optionsChanged(); });
    v->setWindowFlag(Qt::Window);
    v->setAttribute(Qt::WA_DeleteOnClose);
    v->setWindowTitle(QString(APP_NAME));
    v->setMouseTracking(true);
    v->mouse_ = QCursor::pos();
    v->resting_.setSingleShot(true);
    v->resting_.setInterval(kCursorMs);
    connect(&v->resting_, &QTimer::timeout, v, [v] { v->setCursor(Qt::BlankCursor); });
    v->resting_.start();
    v->setScreen(screen());
    v->setGeometry(screen()->geometry());
    v->QWidget::showFullScreen();
    covered_ = true;
    timer_.stop();
    connect(v, &QObject::destroyed, this, [this] { covered_ = false; restart(); });
    v->activateWindow();
    v->setFocus();
    return v;
}
bool Visualisation::event(QEvent* e) {
    if (full_ && (e->type() == QEvent::MouseMove || e->type() == QEvent::MouseButtonPress)) {
        const QPointF at = static_cast<QMouseEvent*>(e)->globalPosition();
        if (e->type() != QEvent::MouseMove || at != mouse_) { // some systems report moves when only the picture changed
            unsetCursor();
            resting_.start();
        }
        mouse_ = at;
    }
    return QWidget::event(e);
}
void Visualisation::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return QWidget::mouseDoubleClickEvent(e);
    if (full_) close();
    else showFullScreen();
}
void Visualisation::keyPressEvent(QKeyEvent* e) {
    if (full_ && e->key() == Qt::Key_Escape) close();
    else QWidget::keyPressEvent(e);
}

int Visualisation::option(const char* key) const {
    if (values_.empty()) for (auto& c : choices()) values_.push_back({c.key, options_[c.key].toInt(c.usual)});
    for (auto& [name, value] : values_) if (name == key) return value;
    return 0;
}
void Visualisation::setOptions(const QJsonObject& options) {
    options_ = {};
    values_.clear();
    for (auto& c : choices()) // only what there is
        for (auto& [name, value] : c.values) if (value != c.usual && options[c.key].toInt(c.usual) == value) options_[c.key] = value;
    restart();
    update();
}
void Visualisation::fillMenu(QMenu* menu) {
    for (auto& c : choices()) {
        auto* sub = menu->addMenu(c.name);
        auto* group = new QActionGroup(sub);
        for (auto& [name, value] : c.values) {
            auto* a = group->addAction(sub->addAction(name, this, [this, key = QString(c.key), value] {
                QJsonObject o = options_;
                o[key] = value;
                setOptions(o);
                emit optionsChanged();
            }));
            a->setCheckable(true);
            a->setChecked(option(c.key) == value);
        }
    }
    if (!menu->isEmpty()) menu->addSeparator();
    menu->addAction(full_ ? "Leave full screen" : "Full screen", this, [this] { if (full_) close(); else showFullScreen(); });
}
void Visualisation::contextMenuEvent(QContextMenuEvent* e) {
    if (choices().empty() && !full_) return QWidget::contextMenuEvent(e); // the toolbar has a menu of its own
    QMenu menu;
    fillMenu(&menu);
    menu.exec(e->globalPos());
}

void Visualisation::pace(double ms) {
    const int now = timer_.interval(), next = ms < 5 ? 16 : ms > 9 ? 33 : now;
    if (next == now) return;
    timer_.setTimerType(next < 20 ? Qt::PreciseTimer : Qt::CoarseTimer);
    timer_.setInterval(next);
}
double Visualisation::unit() const { return full_ || from_->apart() ? std::max(1.0, height() / 500.0) : 1; }
QFont Visualisation::small() const {
    QFont f = font();
    f.setPointSizeF(std::max(6.0, QFontInfo(f).pointSizeF() * 0.7) * unit());
    return f;
}

QColor accentColour(const QPalette& palette) {
    const QColor c = palette.color(QPalette::Highlight);
    return palette.color(QPalette::Base).lightness() < 128 ? QColor::fromHsl(c.hslHue(), c.hslSaturation(), std::max(c.lightness(), 165)) : c;
}

// Oscilloscope

size_t steadyStart(const audio::Player::Sound& s, size_t count) {
    const size_t frames = s.channels ? s.samples.size() / s.channels : 0;
    if (frames <= count) return 0;
    const auto at = [&](size_t i) { float sum = 0; for (uint32_t c = 0; c < s.channels; ++c) sum += s.samples[i * s.channels + c]; return sum; };
    // After the lowest point, as smaller waves on top of the main one cross zero more often
    const size_t last = frames - count;
    size_t lowest = 0;
    float low = at(0);
    for (size_t i = 1; i <= last; ++i) if (const float v = at(i); v < low) { low = v; lowest = i; }
    for (size_t i = lowest; i < last; ++i) if (at(i) < 0 && at(i + 1) >= 0) return i + 1;
    return last;
}

void drawWave(QImage& onto, int top, int height, const std::vector<float>& values, double thick, QColor colour) {
    constexpr size_t kBlock = 16;
    constexpr int kParts = 4, kFull = 256 / kParts; // each column of pixels is made of that many, each as opaque as this
    if (values.size() < 2 || height <= 0) return;
    const size_t width = size_t(onto.width()), count = width * kParts;
    const double middle = height / 2.0, tall = height * 0.48, apart = double(count) / double(values.size() - 1), radius = std::max(0.5, thick / 2) * kParts;
    const auto y = [&](size_t i) { return middle - std::clamp(double(values[i]), -1.0, 1.0) * tall; };
    // The highest and lowest point of the line itself in each part
    std::vector<double> high(count, HUGE_VAL), low(count, -HUGE_VAL);
    const auto add = [&](size_t k, double v) { high[k] = std::min(high[k], v); low[k] = std::max(low[k], v); };
    for (size_t i = 0; i < values.size(); ++i) add(std::min(count - 1, size_t(double(i) * apart)), y(i));
    for (size_t k = 0; k <= count; ++k) { // where one part meets the next
        const double at = std::min(double(k) / apart, double(values.size() - 1));
        const size_t i = std::min(size_t(at), values.size() - 2);
        const double v = y(i) + (y(i + 1) - y(i)) * (at - double(i));
        if (k) add(k - 1, v);
        if (k < count) add(k, v);
    }
    // The pen reaches this far above and below, by the distance to its middle
    std::vector<double> pen;
    for (double d = 0.25; d <= radius; ++d) pen.push_back(std::sqrt(radius * radius - d * d) / kParts);
    // How much more opaque each pixel is than the one above
    const size_t across = (width + kBlock - 1) / kBlock * kBlock;
    std::vector<int16_t> more(across * size_t(height + 2));
    int first = height, last = -1;
    for (size_t k = 0; k < count; ++k) {
        double a = high[k] - pen[0], b = low[k] + pen[0];
        for (size_t d = 1; d < pen.size(); ++d) {
            if (k >= d) { a = std::min(a, high[k - d] - pen[d]); b = std::max(b, low[k - d] + pen[d]); }
            if (k + d < count) { a = std::min(a, high[k + d] - pen[d]); b = std::max(b, low[k + d] + pen[d]); }
        }
        a = std::clamp(a, 0.0, double(height));
        b = std::clamp(b, 0.0, double(height));
        const int from = int(a), to = int(b), above = int(std::lround((from + 1 - a) * kFull)), below = int(std::lround((b - to) * kFull));
        const auto change = [&](int row, int by) { int16_t& m = more[size_t(row) * across + k / kParts]; m = int16_t(m + by); };
        change(from, above);
        change(from + 1, kFull - above);
        change(to, below - kFull);
        change(to + 1, -below);
        first = std::min(first, from);
        last = std::max(last, std::min(height - 1, to));
    }
    std::vector<int16_t> opaque(across);
    const uint32_t pixel = colour.rgb(), redBlue = pixel & 0xFF00FF, green = pixel & 0xFF00;
    for (int row = first; row <= last; ++row) {
        auto* line = reinterpret_cast<uint32_t*>(onto.scanLine(top + row));
        const int16_t* by = &more[size_t(row) * across];
        for (size_t x = 0; x < width; x += kBlock) { // in blocks, which compilers turn into vector instructions
            int16_t* o = &opaque[x];
            int any = 0;
            for (size_t i = 0; i < kBlock; ++i) { o[i] = int16_t(o[i] + by[x + i]); any |= o[i]; }
            if (!any) continue;
            uint32_t mixed[kBlock] = {};
            const size_t here = std::min(kBlock, width - x);
            std::copy(line + x, line + x + here, mixed);
            for (size_t i = 0; i < kBlock; ++i) {
                const uint32_t part = uint32_t(o[i]), p = mixed[i];
                mixed[i] = 0xFF000000 | (((p & 0xFF00FF) * (256 - part) + redBlue * part) >> 8 & 0xFF00FF) | (((p & 0xFF00) * (256 - part) + green * part) >> 8 & 0xFF00);
            }
            std::copy(mixed, mixed + here, line + x);
        }
    }
}

Oscilloscope::Oscilloscope(Hearing* from, QWidget* parent) : Visualisation("oscilloscope", from, parent) { setMinimumSize(60, 40); }

bool Oscilloscope::step() {
    lines_.clear();
    if (!playing()) return false;
    const uint32_t rate = from_->sound(0).rate;
    const size_t count = rate * uint32_t(little_ ? 10 : option("ms")) / 1000;
    const auto sound = from_->sound(count * 2);
    if (!sound.channels || sound.rate != rate) return true;
    const size_t from = steadyStart(sound, count);
    if (little_) { // too low for more than one: all channels together
        lines_.assign(1, std::vector<float>(count));
        for (size_t i = 0; i < count; ++i) {
            for (uint32_t c = 0; c < sound.channels; ++c) lines_[0][i] += sound.samples[(from + i) * sound.channels + c];
            lines_[0][i] /= float(sound.channels);
        }
        return true;
    }
    lines_.assign(sound.channels, std::vector<float>(count));
    for (size_t i = 0; i < count; ++i)
        for (uint32_t c = 0; c < sound.channels; ++c) lines_[c][i] = sound.samples[(from + i) * sound.channels + c];
    return true;
}

void Oscilloscope::paintEvent(QPaintEvent*) {
    QElapsedTimer clock;
    clock.start();
    const double scale = devicePixelRatioF();
    const QSize size(int(std::ceil(width() * scale)), int(std::ceil(height() * scale)));
    if (picture_.size() != size) picture_ = QImage(size, QImage::Format_RGB32);
    picture_.setDevicePixelRatio(1);
    picture_.fill(palette().color(QPalette::Base));
    QColor faint = palette().color(QPalette::Text);
    faint.setAlpha(45);
    const int count = std::max(1, int(lines_.size()));
    for (int c = 0; c < count; ++c) {
        const int top = size.height() * c / count, tall = size.height() * (c + 1) / count - top, thin = std::max(1, int(scale));
        QPainter p(&picture_);
        p.fillRect(0, top + (tall - thin) / 2, size.width(), thin, faint);
        if (c) p.fillRect(0, top, size.width(), thin, faint);
        p.end();
        if (!lines_.empty()) drawWave(picture_, top, tall, lines_[size_t(c)], 1.3 * unit() * scale, accent());
    }
    picture_.setDevicePixelRatio(scale);
    QPainter(this).drawImage(0, 0, picture_);
    pace(double(clock.nsecsElapsed()) / 1e6);
}

// VU meter

std::vector<VuMeter::Level> measure(const audio::Player::Sound& s) {
    std::vector<VuMeter::Level> out(s.channels);
    const auto decibels = [](double v) { return std::max(VuMeter::kSilent, 20 * std::log10(std::max(1e-10, v))); };
    for (uint32_t c = 0; c < s.channels; ++c) {
        double sum = 0, peak = 0;
        size_t n = 0;
        for (size_t i = c; i < s.samples.size(); i += s.channels, ++n) {
            const double v = s.samples[i];
            sum += v * v;
            peak = std::max(peak, std::fabs(v));
        }
        out[c] = {decibels(n ? std::sqrt(2 * sum / double(n)) : 0), decibels(peak)};
    }
    return out;
}

QStringList channelNames(uint32_t channels, uint32_t mask) {
    static constexpr const char* kNames[] = {"L", "R", "C", "LFE", "BL", "BR", "FLC", "FRC", "BC", "SL", "SR"};
    if (channels == 1) return {"M"};
    QStringList out;
    for (size_t i = 0; i < std::size(kNames); ++i) if (mask >> i & 1) out.append(kNames[i]);
    if (out.size() == int(channels)) return out;
    if (channels == 2) return {"L", "R"};
    out.clear();
    for (uint32_t c = 1; c <= channels; ++c) out.append(QString::number(c));
    return out;
}

VuMeter::VuMeter(Hearing* from, bool peaks, QWidget* parent) : Visualisation(peaks ? "peak_meter" : "vu_meter", from, parent), peaks_(peaks) { setMinimumSize(60, 40); }

bool VuMeter::step() {
    std::vector<Level> now;
    if (playing()) {
        const auto sound = from_->sound(from_->sound(0).rate * (peaks_ ? 5 : 30) / 100); // 300 ms, as VU meters have it; for peaks, a little more than between two pictures
        mask_ = sound.mask;
        now = measure(sound);
        if (peaks_) for (auto& l : now) l.loud = l.peak;
        if (levels_.size() != now.size()) { levels_.assign(now.size(), {}); held_.assign(now.size(), 0); }
    }
    bool moving = playing();
    for (size_t c = 0; c < levels_.size(); ++c) {
        Level& l = levels_[c];
        const Level to = c < now.size() ? now[c] : Level{};
        l.loud = std::max(to.loud, l.loud - 1.5 * steps());
        if (to.peak >= l.peak) { l.peak = to.peak; held_[c] = peaks_ ? 30 : 0; } // a second
        else if (held_[c] > 0) held_[c] -= steps();
        else l.peak = std::max(to.peak, l.peak - 0.4 * steps());
        if (std::max(l.loud, l.peak) <= kFloor) l = {};
        else moving = true;
    }
    return moving;
}

void VuMeter::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    p.setFont(small());
    const QFontMetricsF m(p.font());
    const QColor text = palette().color(QPalette::Text);
    QColor faint = text;
    faint.setAlpha(28);
    const size_t count = std::max<size_t>(1, levels_.size());
    const QStringList names = channelNames(uint32_t(levels_.size()), mask_);
    const bool flat = width() > height(); // bars go along the longer side
    double margin = 0;
    for (auto& n : names) margin = std::max(margin, m.horizontalAdvance(n));
    QRectF area = flat ? QRectF(rect()).adjusted(margin + 8 * unit(), 4 * unit(), -m.horizontalAdvance("0"), -m.height() - 2 * unit())
                             : QRectF(rect()).adjusted(m.horizontalAdvance("-60") + 6 * unit(), m.height() / 2 + 2, -4 * unit(), -m.height() - 2 * unit());
    if (little_) area = QRectF(rect()).adjusted(2, 2, -2, -2);
    if (area.width() < 4 || area.height() < 4) return;
    // Not thicker than looks like a bar, and then in the middle
    const double most = (flat ? area.width() : area.height()) / 9 * double(count), spare = std::max(0.0, (flat ? area.height() : area.width()) - (little_ ? HUGE_VAL : most)) / 2;
    const QRectF bars = flat ? area.adjusted(0, spare, 0, -spare) : area.adjusted(spare, 0, -spare, 0);
    const auto along = [&](double level) { // from the quiet end
        const double part = (std::clamp(level, kFloor, 0.0) - kFloor) / -kFloor;
        return flat ? area.left() + part * area.width() : area.bottom() - part * area.height();
    };
    const auto box = [&](size_t c, double from, double to) {
        const double lane = (flat ? bars.height() : bars.width()) / double(count), gap = std::min(4 * unit(), lane / 5), side = (flat ? bars.top() : bars.left()) + double(c) * lane + gap / 2;
        return flat ? QRectF(QPointF(along(from), side), QPointF(along(to), side + lane - gap)) : QRectF(QPointF(side, along(to)), QPointF(side + lane - gap, along(from)));
    };
    struct Zone { double from, to; QColor colour; };
    const Zone zones[] = {{kFloor, -9, accent()}, {-9, -3, QColor(232, 170, 40)}, {-3, 0, QColor(214, 60, 50)}};
    for (size_t c = 0; c < count; ++c) {
        for (auto z : zones) {
            p.fillRect(box(c, z.from, z.to), faint);
            z.colour.setAlpha(40);
            if (z.from > kFloor) p.fillRect(box(c, z.from, z.to), z.colour);
        }
        if (c >= levels_.size()) continue;
        for (auto& z : zones) if (levels_[c].loud > z.from) p.fillRect(box(c, z.from, std::min(z.to, levels_[c].loud)), z.colour);
        if (const double peak = std::min(0.0, levels_[c].peak); peak > kFloor) {
            const QRectF line = box(c, peak, peak);
            p.fillRect(flat ? line.adjusted(-2 * unit(), 0, 0, 0) : line.adjusted(0, 0, 0, 2 * unit()), text);
        }
        if (little_) continue;
        p.setPen(text);
        const QRectF whole = box(c, kFloor, 0);
        if (flat) p.drawText(QRectF(0, whole.top(), margin + 4 * unit(), whole.height()), Qt::AlignRight | Qt::AlignVCenter, names[int(c)]);
        else p.drawText(QRectF(whole.left(), area.bottom() + 2 * unit(), whole.width(), m.height()), Qt::AlignCenter, names[int(c)]);
    }
    if (little_) return;
    // The scale, as close as its numbers fit
    p.setPen(text);
    const double room = (flat ? area.width() : area.height()) / 60, needed = flat ? m.horizontalAdvance("-60") * 1.4 : m.height() * 1.2;
    const int each = room * 5 > needed ? 5 : room * 10 > needed ? 10 : 20;
    for (int level = 0; level >= int(kFloor); level -= each) {
        const double at = along(level);
        if (flat) p.drawText(QRectF(at - 40 * unit(), area.bottom() + 2 * unit(), 80 * unit(), m.height()), Qt::AlignCenter, QString::number(level));
        else p.drawText(QRectF(0, at - m.height() / 2, area.left() - 4 * unit(), m.height()), Qt::AlignRight | Qt::AlignVCenter, QString::number(level));
    }
}

} // namespace lv::ui
