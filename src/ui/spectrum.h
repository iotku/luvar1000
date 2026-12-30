// What is being heard, from low to high notes: as bars, and over time.
#pragma once
#include "visualisation.h"

#include <QElapsedTimer>

#include <cmath>

namespace lv::ui {

constexpr double kLowest = 50, kHighest = 20000; // hertz
constexpr size_t kSpectrumFrames = 8192, kMostFrames = 32768; // powers of two

struct Notes { // the range that is shown
    double low = kLowest;
    bool even = false; // as many hertz everywhere, rather than as many octaves
    double hertz(double at) const { return even ? low + (kHighest - low) * at : low * std::pow(kHighest / low, at); } // at: 0 to 1
    double at(double hertz) const { return even ? (hertz - low) / (kHighest - low) : std::log(hertz / low) / std::log(kHighest / low); }
    bool operator==(const Notes&) const = default;
};
// The loudest note in each of count bands, in decibels below full scale. samples: a power of two of them, kMostFrames at most. More
// tell notes apart better, fewer follow the music faster.
std::vector<double> spectrum(const std::vector<float>& samples, uint32_t rate, int count, const Notes& notes = {});

// Options that both have
inline const Visualisation::Choice kDetail{"detail", "Detail", kSpectrumFrames, {{"Fastest (2048 samples)", 2048}, {"4096 samples", 4096}, {"8192 samples", 8192}, {"16384 samples", 16384}, {"Finest (32768 samples)", 32768}}},
    kScale{"even", "Frequencies", 0, {{"By octaves", 0}, {"Evenly", 1}}}, kFrom{"from", "Lowest frequency", int(kLowest), {{"20 Hz", 20}, {"50 Hz", 50}, {"100 Hz", 100}}};

class Spectrum : public Visualisation {
    Q_OBJECT

public:
    enum Style { Bars, Area, Line };
    explicit Spectrum(Hearing* from, QWidget* parent = nullptr);
    std::vector<Choice> choices() const override {
        if (little_) return {};
        return {{"bars", "Bars", 0, {{"Automatic", 0}, {"10", 10}, {"20", 20}, {"40", 40}, {"80", 80}}}, {"range", "Range", 60, {{"60 dB", 60}, {"80 dB", 80}, {"100 dB", 100}}},
                {"style", "Style", Bars, {{"Bars", Bars}, {"Area", Area}, {"Line", Line}}}, {"peaks", "Peaks", 1, {{"Shown", 1}, {"Hidden", 0}}},
                {"fall", "Falling", 4, {{"Slow", 2}, {"Normal", 4}, {"Fast", 10}}}, kDetail, kScale, kFrom, {"scales", "Scales", 1, {{"Shown", 1}, {"Hidden", 0}}}};
    }
    const std::vector<double>& levels() const { return levels_; }
    QRectF bar(int i, double level) const; // where it is drawn
    QRectF area() const; // of the bars

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;

private:
    int bars() const;
    double floor() const { return little_ ? -60 : -option("range"); }
    Notes notes() const { return little_ ? Notes{} : Notes{double(option("from")), option("even") != 0}; }
    bool scales() const { return !little_ && option("scales"); }
    std::vector<double> levels_, peaks_;
    QImage colours_; // of the bars, from top to bottom
};

// Notes from bottom to top, the brighter the louder, moving to the left. It stands still while nothing plays.
class Spectrogram : public Visualisation {
    Q_OBJECT

public:
    static constexpr double kQuiet = -90; // decibels; this and less is the background, unless another range is chosen
    static constexpr int kSpeed = 50;     // pixels a second, more on a full screen

    std::vector<Choice> choices() const override { return {{"speed", "Speed", kSpeed, {{"Slow", 20}, {"Normal", kSpeed}, {"Fast", 100}}}, {"range", "Range", int(-kQuiet), {{"60 dB", 60}, {"90 dB", 90}, {"120 dB", 120}}}, kDetail, kScale, kFrom}; }
    explicit Spectrogram(Hearing* from, QWidget* parent = nullptr);
    QRect area() const;     // of the picture
    QImage picture() const; // the newest at its right, in pixels of the screen

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    void fit(); // the picture to the size, colours and frequencies of now
    Notes notes() const { return {double(option("from")), option("even") != 0}; }
    Notes shown_;  // those of the picture
    QImage ring_;  // each new column replaces the oldest
    int next_ = 0; // that one
    std::vector<QRgb> colours_; // from quiet to loud
    std::vector<double> last_;  // the levels of the newest column
    QElapsedTimer clock_;
    double due_ = 0; // columns, of which the whole ones are drawn
};

} // namespace lv::ui
