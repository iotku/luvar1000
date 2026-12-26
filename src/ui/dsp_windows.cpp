#include "dsp_windows.h"
#include "audio/standard_dsps.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QSlider>
#include <QSpinBox>

namespace lv::ui {

using audio::CrossfaderSettings, audio::SkipSilenceSettings;

bool DspWindow::covers(const components::Dsp& dsp) { return components::isBuiltIn(dsp.component) && (dsp.guid == "crossfader" || dsp.guid == "skip-silence"); }

DspWindow::DspWindow(Controller* controller, size_t dsp, QWidget* parent) : QDialog(parent), c_(controller), dsp_(dsp), guid_(c_->dsps().at(dsp).guid) {
    const auto before = c_->dsps()[dsp].preset;
    setWindowTitle(qt(c_->dsps()[dsp].name));
    std::vector<std::pair<Value, int>> values;
    QString text;
    if (guid_ == "crossfader") {
        values = {{{"length", "Crossfade length", " ms", 0, int(CrossfaderSettings::kMost), 100}, int(CrossfaderSettings::from(before).length)}};
        text = "The end of each track fades out while the next one fades in, also within albums that would play without a gap. "
               "Loud music can go above full scale meanwhile; an Advanced limiter after this keeps it below.";
    } else {
        const auto s = SkipSilenceSettings::from(before);
        values = {{{"length", "Longest silence", " ms", 0, 10000, 100}, int(s.length)}, {{"level", "Silent up to", " dB", -100, -20, 1}, s.level}};
        text = "What is left of a longer silence is this long, within tracks as well as between them.";
    }
    auto* form = new QFormLayout(this);
    for (auto& [v, now] : values) {
        auto* slider = new QSlider(Qt::Horizontal);
        auto* box = new QSpinBox;
        slider->setObjectName(v.name);
        slider->setRange(v.least, v.most);
        slider->setPageStep(v.step * 10);
        slider->setSingleStep(v.step);
        slider->setMinimumWidth(260);
        box->setRange(v.least, v.most);
        box->setSingleStep(v.step);
        box->setSuffix(v.unit);
        slider->setValue(now);
        box->setValue(now);
        auto* row = new QHBoxLayout;
        row->addWidget(slider, 1);
        row->addWidget(box);
        form->addRow(v.label, row);
        sliders_.push_back(slider);
        connect(slider, &QSlider::valueChanged, box, &QSpinBox::setValue);
        connect(box, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    }
    for (auto* s : sliders_) connect(s, &QSlider::valueChanged, this, [this] { c_->setDspPreset(dsp_, preset()); });
    auto* note = new QLabel(text);
    note->setWordWrap(true);
    form->addRow(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::rejected, this, [this, before] { c_->setDspPreset(dsp_, before); });
}
bridge::Bytes DspWindow::preset() const {
    if (guid_ == "crossfader") return CrossfaderSettings{uint32_t(sliders_[0]->value())}.preset();
    return SkipSilenceSettings{uint32_t(sliders_[0]->value()), sliders_[1]->value()}.preset();
}

} // namespace lv::ui
