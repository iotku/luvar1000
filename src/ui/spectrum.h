// What is being heard, from low to high notes: as bars, and over time.
#pragma once
#include "visualisation.h"

#include <QElapsedTimer>

namespace lv::ui {

constexpr double kLowest = 50, kHighest = 20000; // hertz
constexpr size_t kSpectrumFrames = 8192;         // a power of two

// The loudest note in each of count bands, in decibels below full scale. samples: kSpectrumFrames of them.
std::vector<double> spectrum(const std::vector<float>& samples, uint32_t rate, int count);

class Spectrum : public Visualisation {
    Q_OBJECT

public:
    Spectrum(Controller* controller, bool small, QWidget* parent = nullptr); // small: for the toolbar, without a scale
    std::vector<Choice> choices() const override {
        if (small_) return {};
        return {{"bars", "Bars", 0, {{"Automatic", 0}, {"10", 10}, {"20", 20}, {"40", 40}, {"80", 80}}}, {"range", "Range", 60, {{"60 dB", 60}, {"80 dB", 80}, {"100 dB", 100}}},
                {"peaks", "Peaks", 1, {{"Shown", 1}, {"Hidden", 0}}}};
    }
    const std::vector<double>& levels() const { return levels_; }
    QRectF bar(int i, double level) const; // where it is drawn
    QRectF area() const; // of the bars
    QSize sizeHint() const override { return small_ ? QSize(92, 22) : Visualisation::sizeHint(); }

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;

private:
    int bars() const;
    double floor() const { return small_ ? -60 : -option("range"); }
    const bool small_;
    std::vector<double> levels_, peaks_;
};

// Notes from bottom to top, the brighter the louder, moving to the left. It stands still while nothing plays.
class Spectrogram : public Visualisation {
    Q_OBJECT

public:
    static constexpr double kQuiet = -90; // decibels; this and less is the background
    static constexpr int kSpeed = 50;     // pixels a second, more on a full screen

    std::vector<Choice> choices() const override { return {{"speed", "Speed", kSpeed, {{"Slow", 20}, {"Normal", kSpeed}, {"Fast", 100}}}}; }
    explicit Spectrogram(Controller* controller, QWidget* parent = nullptr);
    QRect area() const;     // of the picture
    QImage picture() const; // the newest at its right, in pixels of the screen

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    void fit(); // the picture to the size and colours of now
    QImage ring_;  // each new column replaces the oldest
    int next_ = 0; // that one
    std::vector<QRgb> colours_; // from quiet to loud
    std::vector<double> last_;  // the levels of the newest column
    QElapsedTimer clock_;
    double due_ = 0; // columns, of which the whole ones are drawn
};

} // namespace lv::ui
