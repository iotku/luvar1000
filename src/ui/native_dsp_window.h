// The settings of a DSP from native/, made from what it says of them. What is changed is heard at once; Cancel takes it back.
#pragma once
#include "controller.h"
#include "registry.h"

#include <QDialog>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace lv::ui {

class NativeDspWindow : public QDialog {
    Q_OBJECT

public:
    static bool covers(const components::Dsp& dsp); // whether it is one of those
    NativeDspWindow(Controller* controller, size_t dsp, QWidget* parent = nullptr);

private:
    void change(const native::Setting& setting, const std::string& value);
    QWidget* editor(const native::Setting& setting);
    Controller* c_;
    const size_t dsp_; // in Controller::dsps(), which does not change while this is open
    const native::DspPlugin& plugin_;
    native::Settings now_;
    QLabel* problem_;
    QPushButton* ok_ = nullptr;
};

} // namespace lv::ui
