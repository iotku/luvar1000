#include "spectrum.h"

#include <QEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace lv::ui {

namespace {
constexpr double kFloor = -60;

void transform(std::vector<std::complex<float>>& x) {
    const size_t n = x.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(x[i], x[j]);
    }
    static const std::vector<std::complex<float>> turns = [] {
        std::vector<std::complex<float>> t(kSpectrumFrames / 2);
        for (size_t i = 0; i < t.size(); ++i) t[i] = std::polar(1.0f, float(-2 * std::numbers::pi * double(i) / kSpectrumFrames));
        return t;
    }();
    for (size_t size = 2; size <= n; size *= 2)
        for (size_t from = 0; from < n; from += size)
            for (size_t i = 0; i < size / 2; ++i) {
                const auto a = x[from + i], b = x[from + i + size / 2] * turns[i * (kSpectrumFrames / size)];
                x[from + i] = a + b;
                x[from + i + size / 2] = a - b;
            }
}
double edge(int i, int count) { return kLowest * std::pow(kHighest / kLowest, double(i) / count); }
QString hertz(double f) {
    if (f < 1000) return QString::number(std::lround(f));
    return QString::number(f / 1000, 'f', f < 9950 ? 1 : 0) + "K";
}
} // namespace

std::vector<double> spectrum(const std::vector<float>& samples, uint32_t rate, int count) {
    std::vector<double> out(size_t(count), -200);
    if (samples.size() != kSpectrumFrames || !rate) return out;
    std::vector<std::complex<float>> x(kSpectrumFrames);
    for (size_t i = 0; i < x.size(); ++i) x[i] = samples[i] * float(0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(i) / kSpectrumFrames));
    transform(x);
    // A full-scale tone gives 0 dB: half of it is in this half, and the window halves it again
    const auto level = [&](size_t bin) { return 20 * std::log10(std::max(1e-10, double(std::abs(x[bin])) * 4 / kSpectrumFrames)); };
    const double bins = double(kSpectrumFrames) / rate;
    for (int b = 0; b < count; ++b) {
        const double low = edge(b, count) * bins, high = edge(b + 1, count) * bins;
        if (low >= kSpectrumFrames / 2 - 1) break; // above what this rate has
        const size_t first = size_t(std::ceil(low)), last = std::min(size_t(high), kSpectrumFrames / 2 - 1);
        if (first > last) { // narrower than a bin: between its neighbours
            const double at = (low + high) / 2;
            const size_t i = size_t(at);
            out[size_t(b)] = level(i) + (level(i + 1) - level(i)) * (at - double(i));
            continue;
        }
        for (size_t i = first; i <= last; ++i) out[size_t(b)] = std::max(out[size_t(b)], level(i));
    }
    return out;
}

Spectrum::Spectrum(Hearing* from, QWidget* parent) : Visualisation("spectrum", from, parent) { setMinimumSize(60, 40); }

QRectF Spectrum::area() const {
    if (little_) return QRectF(rect()).adjusted(1, 1, -1, -1);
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
    if (const int wanted = little_ ? 0 : option("bars")) return std::min(wanted, std::max(4, width() / 4));
    return little_ ? std::clamp(width() / 4, 4, 22) : std::clamp(int(width() / 16 / std::sqrt(unit())), 4, 80);
}

bool Spectrum::step() {
    const double lowest = floor();
    const size_t count = size_t(bars());
    if (levels_.size() != count) { levels_.assign(count, lowest); peaks_ = levels_; }
    uint32_t rate = 0;
    std::vector<double> now(count, -200);
    if (playing()) { const auto samples = from_->heard(kSpectrumFrames, rate); now = spectrum(samples, rate, int(count)); }
    bool still = !playing();
    for (size_t i = 0; i < count; ++i) {
        const double level = std::clamp(now[i], lowest, 0.0);
        levels_[i] = std::max(level, levels_[i] - 2.5 * steps()); // rises at once, falls gently
        peaks_[i] = std::max(levels_[i], peaks_[i] - 0.4 * steps());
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
    if (!little_) {
        p.setFont(small());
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
    const QString end = hertz(kHighest);
    const double last = a.right() - p.fontMetrics().horizontalAdvance(end);
    const bool peaks = !little_ && option("peaks");
    double labelled = -100;
    for (int i = 0; i < count; ++i) {
        p.fillRect(bar(i, levels_[size_t(i)]), colours);
        if (little_) continue;
        QRectF peak = bar(i, peaks_[size_t(i)]);
        peak.setHeight(unit());
        if (peaks && peaks_[size_t(i)] > lowest) p.fillRect(peak, text);
        const QString name = hertz(edge(i, count));
        const double x = peak.left(), after = x + p.fontMetrics().horizontalAdvance(name) + 3;
        if (x > labelled && after < last) {
            p.setPen(text);
            p.drawText(QPointF(x + 1, height() - 3 * unit()), name);
            labelled = after;
        }
    }
    if (!little_) p.drawText(QPointF(last, height() - 3 * unit()), end); // where the last bar ends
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
    const auto samples = from_->heard(kSpectrumFrames, rate);
    const auto now = spectrum(samples, rate, rows);
    if (last_.size() != now.size()) last_ = now;
    for (int y = 0; y < rows; ++y) {
        auto* line = reinterpret_cast<QRgb*>(ring_.scanLine(y));
        const size_t band = size_t(rows - 1 - y);
        const double from = std::clamp(last_[band], kQuiet, 0.0), to = std::clamp(now[band], kQuiet, 0.0);
        for (int i = 1; i <= columns; ++i) // evenly from the last picture to this one
            line[(next_ + i - 1) % ring_.width()] = colours_[size_t((from + (to - from) * i / columns - kQuiet) / -kQuiet * 255)];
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
    for (const int f : {50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000}) {
        const double y = a.bottom() + 1 - std::log(f / kLowest) / std::log(kHighest / kLowest) * a.height(), top = std::clamp(y - tall / 2, 0.0, std::max(0.0, height() - tall));
        if (top + tall > above) continue; // no room
        above = top;
        p.fillRect(QRectF(a.right() + 1, std::clamp(y - unit() / 2, 0.0, height() - unit()), 3 * unit(), unit()), text);
        p.drawText(QRectF(a.right() + 1, top, width() - a.right() - 1 - unit(), tall), Qt::AlignRight | Qt::AlignVCenter, f < 1000 ? QString::number(f) : QString("%1K").arg(f / 1000));
    }
    pace(double(clock.nsecsElapsed()) / 1e6);
}

} // namespace lv::ui
