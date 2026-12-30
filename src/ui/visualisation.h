// Moving pictures of what is being heard. A double-click shows any of them on the whole screen.
#pragma once
#include "hearing.h"

#include <QImage>
#include <QPointF>
#include <QTimer>
#include <QJsonObject>
#include <QWidget>

#include <string_view>
#include <utility>
#include <vector>

class QMenu;

namespace lv::ui {

QColor accentColour(const QPalette& palette); // the highlight colour, bright enough for thin lines

class Visualisation : public QWidget {
    Q_OBJECT

public:
    struct Kind { const char *id, *name; }; // id: as in layouts
    static const std::vector<Kind>& kinds();
    static Visualisation* make(const QString& id, Hearing* from, QWidget* parent = nullptr); // null if there is none

    Visualisation* showFullScreen(); // a second one like this, until a double-click or Escape
    bool isFull() const { return full_; }
    void next(QImage& onto); // for a video: goes on by from->apart() and draws that
    void beSmall(); // for the toolbar: without options and a scale
    QSize sizeHint() const override { return little_ ? QSize(92, 22) : QWidget::sizeHint(); }
    // What a right-click offers. Those that are as usual are not in options()
    struct Choice { const char *key, *name; int usual; std::vector<std::pair<const char*, int>> values; };
    virtual std::vector<Choice> choices() const { return {}; }
    const QJsonObject& options() const { return options_; }
    void setOptions(const QJsonObject& options);
    void fillMenu(QMenu* menu);
    static constexpr int kCursorMs = 3000; // on a full screen it hides when the mouse rests that long

signals:
    void optionsChanged(); // by the user

protected:
    int option(const char* key) const;
    void contextMenuEvent(QContextMenuEvent* e) override;
    Visualisation(const char* id, Hearing* from, QWidget* parent);
    virtual bool step() = 0;   // to the next picture; false once nothing moves any more
    QFont small() const;       // for scales: grows with a full screen
    void pace(double ms);      // how long drawing took: 60 pictures a second if that is little, otherwise 30
    double unit() const;       // a pixel, or more on a full screen and in a video
    double steps() const { return from_->apart() ? from_->apart() * 30 : 1; } // how far bars and lines fall for one picture, of 30 a second
    QColor accent() const { return accentColour(palette()); }
    bool playing() const { return from_->isPlaying(); }
    bool event(QEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    Hearing* from_;
    bool little_ = false;

private:
    void restart();
    QJsonObject options_;
    mutable std::vector<std::pair<std::string_view, int>> values_; // all of them as they are now, once one was asked for
    QTimer timer_, resting_;
    bool covered_ = false; // by the one on the whole screen
    QPointF mouse_; // where it was last, on the screen
    bool full_ = false;
};

// The waveform, one line per channel.
class Oscilloscope : public Visualisation {
    Q_OBJECT

public:
    std::vector<Choice> choices() const override {
        if (little_) return {};
        return {{"ms", "Duration", 25, {{"10 ms", 10}, {"25 ms", 25}, {"50 ms", 50}, {"100 ms", 100}}}};
    }
    explicit Oscilloscope(Hearing* from, QWidget* parent = nullptr);

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;

private:
    std::vector<std::vector<float>> lines_;
    QImage picture_;
};

// Draws a line through values, evenly spaced from left to right and at most 1, into the rows of a 32-bit image from
// top on. As with a round pen that is thick wide, but many times faster than Qt where the line is steep.
void drawWave(QImage& onto, int top, int height, const std::vector<float>& values, double thick, QColor colour);
// Where to start drawing count frames, so that a steady tone stands still: at a rise through zero.
size_t steadyStart(const audio::Player::Sound& sound, size_t count);

// How loud each channel is, or how high its samples go, with the highest one as a line that falls slowly.
class VuMeter : public Visualisation {
    Q_OBJECT

public:
    struct Level { double loud = kSilent, peak = kSilent; }; // decibels; a full-scale sine is 0 in both
    static constexpr double kSilent = -200, kFloor = -60;

    explicit VuMeter(Hearing* from, bool peaks = false, QWidget* parent = nullptr); // peaks: of samples, not of loudness
    const std::vector<Level>& levels() const { return levels_; }

protected:
    bool step() override;
    void paintEvent(QPaintEvent* e) override;

private:
    const bool peaks_;
    std::vector<Level> levels_;
    std::vector<double> held_; // for how many more steps each line stays, among peaks
    uint32_t mask_ = 0;
};
std::vector<VuMeter::Level> measure(const audio::Player::Sound& sound);
QStringList channelNames(uint32_t channels, uint32_t mask); // short, such as L and R

} // namespace lv::ui
