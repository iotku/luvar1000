#include "spectrum.h"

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

Spectrum::Spectrum(Controller* controller, bool small, QWidget* parent) : QWidget(parent), c_(controller), small_(small) {
    setObjectName("spectrum");
    if (small) setFixedSize(92, 22);
    else setMinimumSize(60, 40);
    timer_.setInterval(33);
    connect(&timer_, &QTimer::timeout, this, &Spectrum::step);
    connect(c_, &Controller::stateChanged, this, &Spectrum::restart);
}
void Spectrum::showEvent(QShowEvent*) { restart(); }
void Spectrum::hideEvent(QHideEvent*) { timer_.stop(); }
void Spectrum::restart() { if (isVisible()) timer_.start(); }

QRectF Spectrum::area() const {
    if (small_) return QRectF(rect()).adjusted(1, 1, -1, -1);
    const QFontMetrics m(font());
    return QRectF(rect()).adjusted(0, m.height() / 2.0, 0, -m.height());
}
int Spectrum::bars() const { return small_ ? 22 : std::clamp(width() / 16, 4, 80); }

void Spectrum::step() {
    const size_t count = size_t(bars());
    if (levels_.size() != count) { levels_.assign(count, kFloor); peaks_ = levels_; }
    uint32_t rate = 0;
    const bool playing = c_->state() == Controller::State::Playing;
    std::vector<double> now(count, -200);
    if (playing) { const auto samples = c_->heard(kSpectrumFrames, rate); now = spectrum(samples, rate, int(count)); }
    bool still = !playing;
    for (size_t i = 0; i < count; ++i) {
        const double level = std::clamp(now[i], kFloor, 0.0);
        levels_[i] = std::max(level, levels_[i] - 2.5); // rises at once, falls gently
        peaks_[i] = std::max(levels_[i], peaks_[i] - 0.4);
        still &= peaks_[i] <= kFloor;
    }
    if (still) timer_.stop();
    update();
}

void Spectrum::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    const QRectF a = area();
    const auto y = [&](double level) { return a.bottom() - (level - kFloor) / -kFloor * a.height(); };
    const QColor text = palette().color(QPalette::Text);
    QColor faint = text;
    faint.setAlpha(45);
    if (!small_) {
        QFont f = font();
        f.setPointSizeF(std::max(6.0, f.pointSizeF() * 0.7));
        p.setFont(f);
        for (int level = 0; level >= int(kFloor); level -= 10) {
            p.setPen(faint);
            p.drawLine(QPointF(a.left(), y(level)), QPointF(a.right(), y(level)));
            p.setPen(text);
            p.drawText(QRectF(a.left(), y(level) - 8, a.width() - 2, 16), Qt::AlignRight | Qt::AlignVCenter, QString("%1dB").arg(level));
        }
    }
    const int count = int(levels_.size());
    if (!count) return;
    QLinearGradient colours(a.topLeft(), a.bottomLeft());
    colours.setColorAt(0, palette().color(QPalette::Highlight));
    colours.setColorAt(1, QColor(190, 190, 190));
    const double width = a.width() / count;
    double labelled = -100;
    for (int i = 0; i < count; ++i) {
        const double x = a.left() + i * width, gap = small_ ? 1 : 1.5;
        p.fillRect(QRectF(x, y(levels_[size_t(i)]), width - gap, a.bottom() - y(levels_[size_t(i)])), colours);
        if (small_) continue;
        if (peaks_[size_t(i)] > kFloor) p.fillRect(QRectF(x, y(peaks_[size_t(i)]), width - gap, 1), text);
        const QString name = hertz(edge(i, count));
        if (x > labelled) {
            p.setPen(text);
            p.drawText(QPointF(x + 1, height() - 3), name);
            labelled = x + p.fontMetrics().horizontalAdvance(name) + 3;
        }
    }
}

} // namespace lv::ui
