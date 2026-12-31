#include "spectrum.h"

#include <QEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <utility>

namespace lv::ui {

namespace {
constexpr double kFloor = -60;

const std::vector<std::complex<float>>& turns() {
    static const std::vector<std::complex<float>> all = [] {
        std::vector<std::complex<float>> t(kMostFrames); // for each size those of its own beside each other, from half of it on
        for (size_t half = 1; half < kMostFrames; half *= 2) for (size_t i = 0; i < half; ++i) t[half + i] = std::polar(1.0f, float(-std::numbers::pi * double(i) / double(half)));
        return t;
    }();
    return all;
}
void transform(std::vector<std::complex<float>>& x) {
    const size_t n = x.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(x[i], x[j]);
    }
    const auto& turn = turns();
    for (size_t size = 2; size <= n; size *= 2)
        for (size_t from = 0; from < n; from += size)
            for (size_t i = 0; i < size / 2; ++i) {
                const auto a = x[from + i], b = x[from + i + size / 2] * turn[size / 2 + i];
                x[from + i] = a + b;
                x[from + i + size / 2] = a - b;
            }
}
QString hertz(double f) {
    if (f < 1000) return QString::number(std::lround(f));
    return QString::number(f / 1000, 'f', f < 9950 ? 1 : 0) + "K";
}
} // namespace

std::vector<double> spectrum(const std::vector<float>& samples, uint32_t rate, int count, const Notes& notes) {
    std::vector<double> out(size_t(count), -200);
    const size_t n = samples.size();
    if (n < 4 || n > kMostFrames || (n & (n - 1)) || !rate) return out;
    static const std::vector<float> window = [] { // for smaller sizes every second one, every fourth and so on
        std::vector<float> w(kMostFrames);
        for (size_t i = 0; i < w.size(); ++i) w[i] = float(0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(i) / double(w.size())));
        return w;
    }();
    // As sound has no imaginary part, two samples go into each number, and half the size will do
    const size_t half = n / 2, apart = kMostFrames / n;
    std::vector<std::complex<float>> x(half);
    for (size_t i = 0; i < half; ++i) x[i] = {samples[2 * i] * window[2 * i * apart], samples[2 * i + 1] * window[(2 * i + 1) * apart]};
    transform(x);
    const auto power = [&](size_t bin) {
        const auto one = x[bin], other = std::conj(x[(half - bin) % half]);
        const auto odd = (one - other) * turns()[half + bin];
        return std::norm(one + other + std::complex<float>(odd.imag(), -odd.real())) / 4;
    };
    // A full-scale tone gives 0 dB: half of it is in this half, and the window halves it again
    const auto level = [&](float p) { return 10 * std::log10(std::max(1e-20, double(p) * 16 / (double(n) * double(n)))); };
    const double bins = double(n) / rate;
    double high = notes.hertz(0) * bins;
    for (int b = 0; b < count; ++b) {
        const double low = std::exchange(high, notes.hertz(double(b + 1) / count) * bins);
        if (low >= double(half - 1)) break; // above what this rate has
        const size_t first = size_t(std::ceil(low)), last = std::min(size_t(high), half - 1);
        if (first > last) { // narrower than a bin: between its neighbours
            const double at = (low + high) / 2;
            const size_t i = size_t(at);
            const double before = level(power(i));
            out[size_t(b)] = before + (level(power(i + 1)) - before) * (at - double(i));
            continue;
        }
        float most = 0;
        for (size_t i = first; i <= last; ++i) most = std::max(most, power(i));
        out[size_t(b)] = level(most);
    }
    return out;
}

Spectrum::Spectrum(Hearing* from, QWidget* parent) : Visualisation("spectrum", from, parent) { setMinimumSize(60, 40); }

QRectF Spectrum::area() const {
    if (little_) return QRectF(rect()).adjusted(1, 1, -1, -1);
    if (!scales()) return rect();
    const QFontMetrics m(small());
    return QRectF(rect()).adjusted(0, m.height() * 0.7, -m.horizontalAdvance(floor() <= -100 ? "-100dB" : "-60dB") - 5 * unit(), -m.height() * 1.4);
}
// On whole pixels of the screen, as gaps would look uneven otherwise
QRectF Spectrum::bar(int i, double level) const {
    const QRectF a = area();
    const double lowest = floor(), scale = devicePixelRatioF(), count = double(levels_.size());
    const double gap = std::max(1.0, std::round((little_ ? 1 : 1.5 * unit()) * scale));
    const auto left = [&](int n) { return std::round(a.left() * scale) + (little_ ? n * std::floor(a.width() * scale / count) : std::round(n * a.width() * scale / count)); };
    const double top = a.bottom() - (level - lowest) / -lowest * a.height();
    return {left(i) / scale, top, std::max(1.0, left(i + 1) - left(i) - gap) / scale, a.bottom() - top};
}
int Spectrum::bars() const {
    const int style = option("style"); // 0 if there are no options
    if (const int wanted = little_ ? 0 : option("bars")) return std::min(wanted, std::max(4, width() / 4));
    if (style != Bars) return std::clamp(int(width() / 5 / std::sqrt(unit())), 8, 240); // without bars there may be more
    return little_ ? std::clamp(width() / 4, 4, 22) : std::clamp(int(width() / 16 / std::sqrt(unit())), 4, 80);
}

bool Spectrum::step() {
    const double lowest = floor();
    const size_t count = size_t(bars());
    if (levels_.size() != count) { levels_.assign(count, lowest); peaks_ = levels_; }
    uint32_t rate = 0;
    std::vector<double> now(count, -200);
    if (playing()) { const auto samples = from_->heard(little_ ? kSpectrumFrames : size_t(option("detail")), rate); now = spectrum(samples, rate, int(count), notes()); }
    const double fall = little_ ? 1 : option("fall") / 4.0;
    bool still = !playing();
    for (size_t i = 0; i < count; ++i) {
        const double level = std::clamp(now[i], lowest, 0.0);
        levels_[i] = std::max(level, levels_[i] - 2.5 * fall * steps()); // rises at once, falls gently
        peaks_[i] = std::max(levels_[i], peaks_[i] - 0.4 * fall * steps());
        still &= peaks_[i] <= lowest;
    }
    return !still;
}

void Spectrum::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    const QRectF a = area();
    const double lowest = floor();
    const auto y = [&](double level) { return a.bottom() - (level - lowest) / -lowest * a.height(); };
    const QColor text = palette().color(QPalette::Text);
    QColor faint = text;
    faint.setAlpha(45);
    p.setFont(small());
    if (scales()) {
        const double tall = p.fontMetrics().height();
        for (int level = 0; level >= int(lowest); level -= lowest < -60 ? 20 : 10) {
            p.setPen(faint);
            p.drawLine(QPointF(a.left(), y(level)), QPointF(a.right(), y(level)));
            p.setPen(text);
            p.drawText(QRectF(a.right(), y(level) - tall / 2, width() - a.right() - 2 * unit(), tall), Qt::AlignRight | Qt::AlignVCenter, QString("%1dB").arg(level));
        }
    }
    const int count = int(levels_.size());
    if (!count) return;
    QLinearGradient gradient(a.topLeft(), a.bottomLeft());
    gradient.setColorAt(0, palette().color(QPalette::Highlight));
    gradient.setColorAt(1, QColor(190, 190, 190));
    QBrush colours(gradient);
    if (from_->apart()) { // many times faster as a picture, which matters if it is large
        if (colours_.height() != height()) {
            colours_ = QImage(256, height(), QImage::Format_RGB32);
            QPainter(&colours_).fillRect(colours_.rect(), gradient);
        }
        colours = QBrush(colours_);
    }
    const bool peaks = !little_ && option("peaks");
    if (const int style = little_ ? Bars : option("style"); style == Bars) {
        for (int i = 0; i < count; ++i) {
            p.fillRect(bar(i, levels_[size_t(i)]), colours);
            QRectF peak = bar(i, peaks_[size_t(i)]);
            peak.setHeight(unit());
            if (peaks && peaks_[size_t(i)] > lowest) p.fillRect(peak, text);
        }
    } else {
        const auto curve = [&](const std::vector<double>& levels) { // through the middle of where the bars would be, from edge to edge
            QPolygonF out;
            for (int i = 0; i < count; ++i) out << QPointF(a.left() + (i + 0.5) * a.width() / count, y(levels[size_t(i)]));
            out.prepend(QPointF(a.left(), out.first().y()));
            out << QPointF(a.right(), out.last().y());
            return out;
        };
        QPolygonF line = curve(levels_);
        p.setRenderHint(QPainter::Antialiasing);
        if (peaks && std::any_of(peaks_.begin(), peaks_.end(), [&](double v) { return v > lowest; })) {
            QColor thin = text;
            thin.setAlpha(110);
            p.setPen(QPen(thin, unit()));
            p.drawPolyline(curve(peaks_));
        }
        if (style == Line) {
            p.setPen(QPen(accent(), 1.6 * unit(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(line);
        } else {
            line << a.bottomRight() << a.bottomLeft();
            p.setPen(Qt::NoPen);
            p.setBrush(colours);
            p.drawPolygon(line);
        }
        p.setRenderHint(QPainter::Antialiasing, false);
    }
    if (!scales()) return;
    const Notes range = notes();
    const QString end = hertz(kHighest);
    const double last = a.right() - p.fontMetrics().horizontalAdvance(end);
    double labelled = -100;
    p.setPen(text);
    for (int i = 0; i < count; ++i) {
        const QString name = hertz(range.hertz(double(i) / count));
        const double x = bar(i, 0).left(), after = x + p.fontMetrics().horizontalAdvance(name) + 3;
        if (x <= labelled || after >= last) continue;
        p.drawText(QPointF(x + 1, height() - 3 * unit()), name);
        labelled = after;
    }
    p.drawText(QPointF(last, height() - 3 * unit()), end); // where the last bar ends
}

// Spectrogram

Spectrogram::Spectrogram(Hearing* from, QWidget* parent) : Visualisation("spectrogram", from, parent) { setMinimumSize(60, 40); }

QRect Spectrogram::area() const { return rect().adjusted(0, 0, -int(std::ceil(QFontMetricsF(small()).horizontalAdvance("500") + 7 * unit())), 0); }

QImage Spectrogram::picture() const {
    if (ring_.isNull()) return {};
    QImage out(ring_.size(), ring_.format());
    QPainter p(&out);
    p.drawImage(-next_, 0, ring_);
    p.drawImage(ring_.width() - next_, 0, ring_);
    return out;
}

void Spectrogram::fit() {
    if (colours_.empty()) {
        const QColor stops[] = {palette().color(QPalette::Base), palette().color(QPalette::Highlight), palette().color(QPalette::Text)};
        for (int i = 0; i < 256; ++i) {
            const double at = std::pow(i / 255.0, 1.5) * 2, part = at - std::min(1, int(at));
            const QColor &a = stops[std::min(1, int(at))], &b = stops[std::min(1, int(at)) + 1];
            const auto mix = [&](int x, int y) { return int(std::lround(x + (y - x) * part)); };
            colours_.push_back(qRgb(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue())));
        }
        ring_ = {};
    }
    if (const Notes now = notes(); !(now == shown_)) { shown_ = now; ring_ = {}; } // what was drawn is at other heights
    const double scale = devicePixelRatioF();
    const QSize size = QSize(int(std::ceil(area().width() * scale)), int(std::ceil(area().height() * scale))).expandedTo({1, 1});
    if (ring_.size() == size) return;
    const QImage before = picture();
    ring_ = QImage(size, QImage::Format_RGB32);
    ring_.fill(colours_[0]);
    if (!before.isNull()) QPainter(&ring_).drawImage(QRect(size.width() - before.width(), 0, before.width(), size.height()), before);
    next_ = 0;
    last_.clear();
}

bool Spectrogram::step() {
    fit();
    if (!playing()) { clock_.invalidate(); return false; }
    // By the clock, so that it moves as fast however often it is drawn
    const double passed = from_->apart() ? from_->apart() : clock_.isValid() ? std::min(0.25, double(clock_.nsecsElapsed()) / 1e9) : 0;
    clock_.start();
    due_ += passed * option("speed") * unit() * devicePixelRatioF();
    const int columns = std::min(int(due_), ring_.width()), rows = ring_.height();
    due_ -= int(due_);
    if (!columns) return true;
    uint32_t rate = 0;
    const auto samples = from_->heard(size_t(option("detail")), rate);
    const auto now = spectrum(samples, rate, rows, shown_);
    const double quiet = -option("range");
    if (last_.size() != now.size()) last_ = now;
    for (int y = 0; y < rows; ++y) {
        auto* line = reinterpret_cast<QRgb*>(ring_.scanLine(y));
        const size_t band = size_t(rows - 1 - y);
        const double from = std::clamp(last_[band], quiet, 0.0), to = std::clamp(now[band], quiet, 0.0);
        for (int i = 1; i <= columns; ++i) // evenly from the last picture to this one
            line[(next_ + i - 1) % ring_.width()] = colours_[size_t((from + (to - from) * i / columns - quiet) / -quiet * 255)];
    }
    next_ = (next_ + columns) % ring_.width();
    last_ = now;
    return true;
}

void Spectrogram::changeEvent(QEvent* e) {
    if (e->type() == QEvent::PaletteChange) { colours_.clear(); update(); }
    Visualisation::changeEvent(e);
}

void Spectrogram::paintEvent(QPaintEvent*) {
    QElapsedTimer clock;
    clock.start();
    fit();
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    p.save();
    p.scale(1 / devicePixelRatioF(), 1 / devicePixelRatioF());
    p.drawImage(0, 0, ring_, next_, 0, ring_.width() - next_, ring_.height());
    if (next_) p.drawImage(ring_.width() - next_, 0, ring_, 0, 0, next_, ring_.height());
    p.restore();
    const QRect a = area();
    const QColor text = palette().color(QPalette::Text);
    p.setFont(small());
    p.setPen(text);
    const double tall = p.fontMetrics().height();
    double above = height() + tall;
    std::vector<int> marks{20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    if (shown_.even) { marks.clear(); for (int f = 1000; f <= int(kHighest); f += 1000) if (height() > 25 * tall || f % 5000 == 0) marks.push_back(f); }
    for (const int f : marks) {
        if (f < shown_.low) continue;
        const double y = a.bottom() + 1 - shown_.at(f) * a.height(), top = std::clamp(y - tall / 2, 0.0, std::max(0.0, height() - tall));
        if (top + tall > above) continue; // no room
        above = top;
        p.fillRect(QRectF(a.right() + 1, std::clamp(y - unit() / 2, 0.0, height() - unit()), 3 * unit(), unit()), text);
        p.drawText(QRectF(a.right() + 1, top, width() - a.right() - 1 - unit(), tall), Qt::AlignRight | Qt::AlignVCenter, f < 1000 ? QString::number(f) : QString("%1K").arg(f / 1000));
    }
    pace(double(clock.nsecsElapsed()) / 1e6);
}

} // namespace lv::ui
