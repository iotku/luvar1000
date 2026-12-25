#include "visualisation.h"

#include "spectrum.h"

#include <QCursor>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace lv::ui {

const std::vector<Visualisation::Kind>& Visualisation::kinds() {
    static const std::vector<Kind> all{{"spectrum", "Spectrum"}, {"oscilloscope", "Oscilloscope"}, {"vu_meter", "VU meter"}};
    return all;
}
Visualisation* Visualisation::make(const QString& id, Controller* controller, QWidget* parent) {
    if (id == "spectrum") return new Spectrum(controller, false, parent);
    if (id == "oscilloscope") return new Oscilloscope(controller, parent);
    if (id == "vu_meter") return new VuMeter(controller, parent);
    return nullptr;
}

Visualisation::Visualisation(const char* id, Controller* controller, QWidget* parent) : QWidget(parent), c_(controller) {
    setObjectName(id);
    timer_.setInterval(33);
    connect(&timer_, &QTimer::timeout, this, [this] { if (!step()) timer_.stop(); update(); });
    connect(c_, &Controller::stateChanged, this, &Visualisation::restart);
}
void Visualisation::showEvent(QShowEvent*) { restart(); }
void Visualisation::hideEvent(QHideEvent*) { timer_.stop(); }
void Visualisation::restart() { if (isVisible()) timer_.start(); }

Visualisation* Visualisation::showFullScreen() {
    Visualisation* v = make(objectName(), c_, window()); // on top of that window, and closed with it
    v->full_ = true;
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

double Visualisation::unit() const { return full_ ? std::max(1.0, height() / 500.0) : 1; }
QFont Visualisation::small() const {
    QFont f = font();
    f.setPointSizeF(std::max(6.0, QFontInfo(f).pointSizeF() * 0.7) * unit());
    return f;
}

QColor Visualisation::accent() const {
    const QColor c = palette().color(QPalette::Highlight);
    return palette().color(QPalette::Base).lightness() < 128 ? QColor::fromHsl(c.hslHue(), c.hslSaturation(), std::max(c.lightness(), 165)) : c;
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

Oscilloscope::Oscilloscope(Controller* controller, QWidget* parent) : Visualisation("oscilloscope", controller, parent) { setMinimumSize(60, 40); }

bool Oscilloscope::step() {
    lines_.clear();
    if (!playing()) return false;
    const uint32_t rate = c_->sound(0).rate;
    const size_t count = rate / 40; // 25 ms
    const auto sound = c_->sound(count * 2);
    if (!sound.channels || sound.rate != rate) return true;
    const size_t from = steadyStart(sound, count);
    lines_.assign(sound.channels, std::vector<float>(count));
    for (size_t i = 0; i < count; ++i)
        for (uint32_t c = 0; c < sound.channels; ++c) lines_[c][i] = sound.samples[(from + i) * sound.channels + c];
    return true;
}

void Oscilloscope::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    QColor faint = palette().color(QPalette::Text);
    faint.setAlpha(45);
    const size_t count = std::max<size_t>(1, lines_.size());
    const double lane = double(height()) / double(count);
    for (size_t c = 0; c < count; ++c) {
        const double middle = (double(c) + 0.5) * lane, tall = lane * 0.48;
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(faint);
        p.drawLine(QPointF(0, middle), QPointF(width(), middle));
        if (c) p.drawLine(QPointF(0, double(c) * lane), QPointF(width(), double(c) * lane));
        if (lines_.empty() || lines_[c].size() < 2) continue;
        QPolygonF line;
        const auto& v = lines_[c];
        for (size_t i = 0; i < v.size(); ++i)
            line.append(QPointF(double(i) * width() / double(v.size() - 1), middle - std::clamp(double(v[i]), -1.0, 1.0) * tall));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(accent(), 1.3 * unit(), Qt::SolidLine, Qt::FlatCap, Qt::BevelJoin));
        p.drawPolyline(line);
    }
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

VuMeter::VuMeter(Controller* controller, QWidget* parent) : Visualisation("vu_meter", controller, parent) { setMinimumSize(60, 40); }

bool VuMeter::step() {
    std::vector<Level> now;
    if (playing()) {
        const auto sound = c_->sound(c_->sound(0).rate * 3 / 10); // 300 ms, as such meters have it
        mask_ = sound.mask;
        now = measure(sound);
        if (levels_.size() != now.size()) levels_.assign(now.size(), {});
    }
    bool moving = playing();
    for (size_t c = 0; c < levels_.size(); ++c) {
        Level& l = levels_[c];
        const Level to = c < now.size() ? now[c] : Level{};
        l.loud = std::max(to.loud, l.loud - 1.5);
        l.peak = std::max(to.peak, l.peak - 0.4);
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
    const QRectF area = flat ? QRectF(rect()).adjusted(margin + 8 * unit(), 4 * unit(), -m.horizontalAdvance("0"), -m.height() - 2 * unit())
                             : QRectF(rect()).adjusted(m.horizontalAdvance("-60") + 6 * unit(), m.height() / 2 + 2, -4 * unit(), -m.height() - 2 * unit());
    if (area.width() < 4 || area.height() < 4) return;
    // Not thicker than looks like a bar, and then in the middle
    const double most = (flat ? area.width() : area.height()) / 9 * double(count), spare = std::max(0.0, (flat ? area.height() : area.width()) - most) / 2;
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
        p.setPen(text);
        const QRectF whole = box(c, kFloor, 0);
        if (flat) p.drawText(QRectF(0, whole.top(), margin + 4 * unit(), whole.height()), Qt::AlignRight | Qt::AlignVCenter, names[int(c)]);
        else p.drawText(QRectF(whole.left(), area.bottom() + 2 * unit(), whole.width(), m.height()), Qt::AlignCenter, names[int(c)]);
    }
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
