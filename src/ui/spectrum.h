// What is being heard, as bars from low to high notes.
#pragma once
#include "visualisation.h"

namespace lv::ui {

constexpr double kLowest = 50, kHighest = 20000; // hertz
constexpr size_t kSpectrumFrames = 8192;         // a power of two

// The loudest note in each of count bands, in decibels below full scale. samples: kSpectrumFrames of them.
std::vector<double> spectrum(const std::vector<float>& samples, uint32_t rate, int count);

class Spectrum : public Visualisation {
    Q_OBJECT

public:
    Spectrum(Controller* controller, bool small, QWidget* parent = nullptr); // small: for the toolbar, without a scale
    const std::vector<double>& levels() const { return levels_; }
    QRectF bar(int i, double level) const; // where it is drawn
    QRectF area() const; // of the bars
    QSize sizeHint() const override { return small_ ? QSize(92, 22) : Visualisation::sizeHint(); }

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;

private:
    int bars() const;
    const bool small_;
    std::vector<double> levels_, peaks_;
};

} // namespace lv::ui
