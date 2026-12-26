// The settings of the player's own DSPs that need only a number or two. What is changed is heard at once; Cancel takes it back.
#pragma once
#include "controller.h"

#include <QDialog>

class QSlider;

namespace lv::ui {

class DspWindow : public QDialog {
    Q_OBJECT

public:
    struct Value { const char *name, *label, *unit; int least, most, step; };
    static bool covers(const components::Dsp& dsp); // whether it is one of those
    DspWindow(Controller* controller, size_t dsp, QWidget* parent = nullptr);

private:
    bridge::Bytes preset() const;
    Controller* c_;
    const size_t dsp_; // in Controller::dsps(), which does not change while this is open
    const std::string guid_;
    std::vector<QSlider*> sliders_;
};

} // namespace lv::ui
