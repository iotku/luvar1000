#include "native_dsp_window.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

#include <cmath>

namespace lv::ui {

using native::Setting;

bool NativeDspWindow::covers(const components::Dsp& dsp) { return components::isBuiltIn(dsp.component) && native::findDsp(dsp.guid); }

NativeDspWindow::NativeDspWindow(Controller* controller, size_t dsp, QWidget* parent)
    : QDialog(parent), c_(controller), dsp_(dsp), plugin_(*native::findDsp(c_->dsps().at(dsp).guid)), now_(native::Settings::from(c_->dsps()[dsp].preset, plugin_.settings)), problem_(new QLabel) {
    const auto before = c_->dsps()[dsp].preset;
    setWindowTitle(qt(plugin_.name));
    auto* form = new QFormLayout(this);
    for (auto& s : plugin_.settings) {
        auto* e = editor(s);
        if (s.kind == Setting::Kind::Switch || s.kind == Setting::Kind::Text) form->addRow(e);
        else form->addRow(qt(s.label), e);
    }
    problem_->setObjectName("problem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    if (plugin_.problem) form->addRow(problem_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::rejected, this, [this, before] { c_->setDspPreset(dsp_, before); });
}
void NativeDspWindow::change(const Setting& s, const std::string& value) {
    now_.set(s, value);
    const QString problem = plugin_.problem ? qt(plugin_.problem(now_)) : QString();
    problem_->setText(problem);
    ok_->setEnabled(problem.isEmpty());
    if (problem.isEmpty()) c_->setDspPreset(dsp_, now_.preset()); // else the last that made sense goes on
}
QWidget* NativeDspWindow::editor(const Setting& s) {
    const QString now = qt(now_.text(s.id));
    if (s.kind == Setting::Kind::Switch) {
        auto* box = new QCheckBox(qt(s.label));
        box->setObjectName(qt(s.id));
        box->setChecked(now_.on(s.id));
        connect(box, &QCheckBox::toggled, this, [this, &s](bool on) { change(s, on ? "1" : "0"); });
        return box;
    }
    if (s.kind == Setting::Kind::Choice) {
        auto* box = new QComboBox;
        box->setObjectName(qt(s.id));
        for (auto& c : s.choices) box->addItem(qt(c));
        box->setCurrentText(now);
        connect(box, &QComboBox::currentTextChanged, this, [this, &s](const QString& t) { change(s, std8(t)); });
        return box;
    }
    auto* all = new QWidget;
    if (s.kind == Setting::Kind::Number) {
        auto* row = new QHBoxLayout(all);
        row->setContentsMargins({});
        auto* slider = new QSlider(Qt::Horizontal);
        auto* box = new QDoubleSpinBox;
        box->setObjectName(qt(s.id));
        int digits = 0;
        for (double step = s.step; digits < 6 && std::abs(step - std::round(step)) > 1e-9; step *= 10) ++digits;
        box->setDecimals(digits);
        box->setRange(s.least, s.most);
        box->setSingleStep(s.step);
        box->setSuffix(qt(s.unit));
        box->setValue(now_.number(s.id));
        slider->setRange(0, int(std::lround((s.most - s.least) / s.step)));
        slider->setPageStep(std::max(1, slider->maximum() / 10));
        slider->setMinimumWidth(260);
        const auto place = [&s](double v) { return int(std::lround((v - s.least) / s.step)); };
        slider->setValue(place(box->value()));
        row->addWidget(slider, 1);
        row->addWidget(box);
        connect(slider, &QSlider::valueChanged, box, [&s, box, place](int v) { if (place(box->value()) != v) box->setValue(s.least + v * s.step); });
        connect(box, &QDoubleSpinBox::valueChanged, this, [this, &s, slider, place](double v) {
            slider->setValue(place(v));
            change(s, std8(QString::number(v, 'g', 15)));
        });
        return all;
    }
    auto* column = new QVBoxLayout(all);
    column->setContentsMargins({});
    auto* text = new QPlainTextEdit(now);
    text->setObjectName(qt(s.id));
    text->setPlaceholderText(qt(s.hint));
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setMinimumSize(text->fontMetrics().averageCharWidth() * 62, text->fontMetrics().lineSpacing() * 13);
    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel(qt(s.label)));
    top->addStretch();
    column->addLayout(top);
    column->addWidget(text, 1);
    connect(text, &QPlainTextEdit::textChanged, this, [this, &s, text] { change(s, std8(text->toPlainText())); });
    if (!s.files.empty()) {
        auto* load = new QPushButton("Load file...");
        load->setAutoDefault(false);
        top->addWidget(load);
        connect(load, &QPushButton::clicked, this, [this, &s, text] {
            const QString path = QFileDialog::getOpenFileName(this, "Load file", c_->settings().value("native_dsp_folder").toString(), QString("Files (%1);;All files (*)").arg(qt(s.files)));
            if (path.isEmpty()) return;
            c_->settings().setValue("native_dsp_folder", QFileInfo(path).path());
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly) || f.size() > 1 << 20) { QMessageBox::warning(this, "Load file", "Cannot read " + path + (f.isOpen() ? ": it is too large" : ": " + f.errorString())); return; }
            text->setPlainText(QString::fromUtf8(f.readAll()));
        });
    }
    return all;
}

} // namespace lv::ui
