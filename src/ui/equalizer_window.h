// The window of the player's own equalizer. What is changed is heard at once.
#pragma once
#include "controller.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QSlider;

namespace lv::ui {

class EqualizerWindow : public QDialog {
    Q_OBJECT

public:
    explicit EqualizerWindow(Controller* controller, QWidget* parent = nullptr);
    ~EqualizerWindow() override;
    void show(std::optional<size_t> dsp); // which of the active ones; none: the first, if there is one
    static void open(Controller* controller, QWidget* parent, std::optional<size_t> dsp = {}); // there is only one

    audio::EqualizerBands bands() const;
    void setBands(const audio::EqualizerBands& bands); // as if the user had

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // of the sliders

private:
    void draw(const QPoint& at); // sets the bands that the mouse passed since the last time
    void find(); // the one that is edited, after the active DSPs changed
    void display();
    void changed();
    void load();
    void save();

    Controller* c_;
    std::optional<size_t> at_; // in Controller::dsps(). None: it is not in use
    audio::EqualizerBands bands_;
    bool own_ = false; // the change comes from here
    QCheckBox *enabled_, *across_; // across_: dragging changes all bands that the mouse passes, not only one
    std::optional<std::pair<int, int>> drawn_; // band and gain where the mouse was
    std::vector<QSlider*> sliders_;
    std::vector<QLabel*> values_;
};

void configureDsp(Controller* controller, size_t index, QWidget* parent); // whatever kind it is

} // namespace lv::ui
