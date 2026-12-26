#include "resampler_window.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>

#include <algorithm>

namespace lv::ui {

static constexpr uint32_t kRates[] = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
static QString hertz(uint32_t rate) { return QString::number(rate) + " Hz"; }

ResamplerWindow::ResamplerWindow(Controller* controller, size_t dsp, QWidget* parent) : QDialog(parent), c_(controller), dsp_(dsp), target_(new QComboBox), phase_(new QComboBox) {
    const auto before = c_->dsps().at(dsp).preset;
    const auto now = audio::ResamplerSettings::from(before);
    setWindowTitle("Resampler (SoX)");
    target_->setObjectName("target");
    phase_->setObjectName("phase");
    for (uint32_t r : kRates) target_->addItem(hertz(r), r);
    if (target_->findData(now.rate) < 0) target_->addItem(hertz(now.rate), now.rate);
    target_->addItem("Twice the file's rate", 2);
    target_->addItem("Four times the file's rate", 4);
    target_->setCurrentIndex(target_->findData(now.times ? now.times : now.rate));
    phase_->addItems({"Linear (recommended)", "Intermediate", "Minimum"});
    phase_->setCurrentIndex(int(now.phase));
    phase_->setToolTip("Linear keeps the timing of all frequencies. The others ring less before a sharp sound, and more after it");
    auto* boxes = new QGridLayout;
    for (size_t i = 0; i < std::size(kRates); ++i) {
        auto* b = new QCheckBox(hertz(kRates[i]));
        b->setChecked(std::find(now.untouched.begin(), now.untouched.end(), kRates[i]) != now.untouched.end());
        boxes->addWidget(b, int(i) / 4, int(i) % 4);
        untouched_.emplace_back(kRates[i], b);
        connect(b, &QCheckBox::toggled, this, &ResamplerWindow::changed);
    }
    for (uint32_t r : now.untouched) if (std::find(std::begin(kRates), std::end(kRates), r) == std::end(kRates)) others_.push_back(r);
    auto* note = new QLabel("Files that have the target rate already are not touched. If the output lacks that rate, audio is converted straight to one that it has, and never twice.");
    note->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* form = new QFormLayout(this);
    form->addRow("Target sample rate", target_);
    form->addRow("Do not resample", boxes);
    form->addRow("Phase response", phase_);
    form->addRow(note);
    form->addRow(buttons);
    for (auto* b : {target_, phase_}) connect(b, &QComboBox::currentIndexChanged, this, &ResamplerWindow::changed);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::rejected, this, [this, before] { c_->setDspPreset(dsp_, before); });
}

audio::ResamplerSettings ResamplerWindow::settings() const {
    audio::ResamplerSettings s;
    const uint32_t target = target_->currentData().toUInt();
    if (target <= 4) s.times = target; else s.rate = target;
    for (auto& [rate, box] : untouched_) if (box->isChecked()) s.untouched.push_back(rate);
    s.untouched.insert(s.untouched.end(), others_.begin(), others_.end());
    s.phase = audio::Resampler::Phase(phase_->currentIndex());
    return s;
}
void ResamplerWindow::changed() { c_->setDspPreset(dsp_, settings().preset()); }

} // namespace lv::ui
