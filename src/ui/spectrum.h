// What is being heard, as bars from low to high notes.
#pragma once
#include "controller.h"

#include <QWidget>

namespace lv::ui {

constexpr double kLowest = 50, kHighest = 20000; // hertz
constexpr size_t kSpectrumFrames = 8192;         // a power of two

// The loudest note in each of count bands, in decibels below full scale. samples: kSpectrumFrames of them.
std::vector<double> spectrum(const std::vector<float>& samples, uint32_t rate, int count);

class Spectrum : public QWidget {
    Q_OBJECT

public:
    Spectrum(Controller* controller, bool small, QWidget* parent = nullptr); // small: for the toolbar, without a scale
    const std::vector<double>& levels() const { return levels_; }

protected:
    void paintEvent(QPaintEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    void step();
    void restart();
    int bars() const;
    QRectF area() const; // of the bars
    Controller* c_;
    const bool small_;
    std::vector<double> levels_, peaks_;
    QTimer timer_;
};

} // namespace lv::ui
