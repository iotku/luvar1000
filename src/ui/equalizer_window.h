// The player's own equalizer, as a window or a panel. What is changed is heard at once.
#pragma once
#include "audio/equalizer.h"
#include "controller.h"

#include <QDialog>
#include <QTimer>

class QCheckBox;
class QHBoxLayout;
class QLabel;
class QSlider;

namespace lv::ui {

class EqualizerPanel : public QWidget {
    Q_OBJECT

public:
    explicit EqualizerPanel(Controller* controller, QWidget* parent = nullptr);
    ~EqualizerPanel() override;
    static QWidget* scrolling(Controller* controller); // one for places that may be too small for it
    void edit(std::optional<size_t> dsp); // which of the active ones; none: the first, if there is one
    void stayQuick() { quick_.stop(); attend(true); } // as long as it exists

    audio::EqualizerBands bands() const { return bands_; }
    void setBands(const audio::EqualizerBands& bands); // as if the user had
    QHBoxLayout* buttons() const { return buttons_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // of the sliders
    void enterEvent(QEnterEvent* e) override;

private:
    void draw(const QPoint& at); // sets the bands that the mouse passed since the last time
    void find(); // the one that is edited, after the active DSPs changed
    void display();
    void changed();
    void load();
    void save();
    void attend(bool on); // to changes, which are to be heard soon then

    Controller* c_;
    std::optional<size_t> at_; // in Controller::dsps(). None: it is not in use
    audio::EqualizerBands bands_;
    bool own_ = false; // the change comes from here
    bool attending_ = false;
    QTimer quick_; // since the mouse was here, or something was changed
    QCheckBox *enabled_, *across_; // across_: dragging changes all bands that the mouse passes, not only one
    std::optional<std::pair<int, int>> drawn_; // band and gain where the mouse was
    std::vector<QSlider*> sliders_;
    std::vector<QLabel*> values_;
    QHBoxLayout* buttons_;
};

class EqualizerWindow : public QDialog {
    Q_OBJECT

public:
    explicit EqualizerWindow(Controller* controller, QWidget* parent = nullptr);
    void show(std::optional<size_t> dsp);
    static void open(Controller* controller, QWidget* parent, std::optional<size_t> dsp = {}); // there is only one
    audio::EqualizerBands bands() const { return panel_->bands(); }
    void setBands(const audio::EqualizerBands& bands) { panel_->setBands(bands); }

private:
    EqualizerPanel* panel_;
};

void configureDsp(Controller* controller, size_t index, QWidget* parent); // whatever kind it is

} // namespace lv::ui
