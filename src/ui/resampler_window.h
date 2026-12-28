// The settings of the player's own resampler. What is changed is heard at once; Cancel takes it back.
#pragma once
#include "audio/resampler_dsp.h"
#include "controller.h"

#include <QDialog>

class QCheckBox;
class QComboBox;

namespace lv::ui {

class ResamplerWindow : public QDialog {
    Q_OBJECT

public:
    ResamplerWindow(Controller* controller, size_t dsp, QWidget* parent = nullptr);
    audio::ResamplerSettings settings() const;

private:
    void changed();
    Controller* c_;
    const size_t dsp_; // in Controller::dsps(), which does not change while this is open
    QComboBox *target_, *phase_;
    std::vector<std::pair<uint32_t, QCheckBox*>> untouched_;
    std::vector<uint32_t> others_; // left alone, though there is no box for them
};

} // namespace lv::ui
