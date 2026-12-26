#include "equalizer_window.h"
#include "dsp_windows.h"
#include "native_dsp_window.h"
#include "resampler_window.h"

#include <QCheckBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScopedValueRollback>
#include <QSlider>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace lv::ui {

namespace {
using audio::EqualizerBands;

bool isEqualizer(const components::Dsp& d) { return components::isBuiltIn(d.component) && d.guid == components::equalizer().guid; }

class Band : public QSlider { // a double-click brings it back to the middle
public:
    Band() : QSlider(Qt::Vertical) {
        setRange(-EqualizerBands::kMost, EqualizerBands::kMost);
        setPageStep(3);
        setTickPosition(QSlider::TicksBothSides);
        setTickInterval(10);
        setMinimumHeight(60);
    }
    QSize sizeHint() const override { return {QSlider::sizeHint().width(), 170}; }

protected:
    void mouseDoubleClickEvent(QMouseEvent*) override { setValue(0); }
};

QString frequency(double f) { return f < 1000 ? QString::number(f) : QString::number(f / 1000) + "K"; }
QString decibels(int g) { return (g > 0 ? "+" : "") + QString::number(g); }
} // namespace

EqualizerPanel::EqualizerPanel(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), enabled_(new QCheckBox("Enable equalizer")), across_(new QCheckBox("Drag across bands")) {
    enabled_->setObjectName("enabled");
    across_->setObjectName("across");
    across_->setToolTip("Hold the mouse button and draw a curve: each band goes to where the mouse passes it");
    across_->setChecked(c_->settings().value("equalizer_across", false).toBool());
    connect(across_, &QCheckBox::toggled, this, [this](bool on) { c_->settings().setValue("equalizer_across", on); });
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(4);
    const auto scale = new QVBoxLayout;
    for (int g : {EqualizerBands::kMost, 0, -EqualizerBands::kMost}) {
        auto* l = new QLabel(decibels(g) + " dB");
        l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (g != EqualizerBands::kMost) scale->addStretch(1);
        scale->addWidget(l);
    }
    grid->addLayout(scale, 1, 0);
    const int width = fontMetrics().horizontalAdvance("+20") + 10;
    for (size_t i = 0; i < EqualizerBands::kCount; ++i) {
        auto* slider = new Band;
        auto *top = new QLabel, *bottom = new QLabel(frequency(EqualizerBands::kFrequencies[i]));
        for (auto* l : {top, bottom}) { l->setAlignment(Qt::AlignCenter); l->setMinimumWidth(width); }
        slider->setAccessibleName(bottom->text() + "Hz");
        const int column = int(i) + 1;
        grid->addWidget(top, 0, column);
        grid->addWidget(slider, 1, column, Qt::AlignHCenter);
        grid->addWidget(bottom, 2, column);
        grid->setColumnStretch(column, 1);
        slider->installEventFilter(this);
        sliders_.push_back(slider);
        values_.push_back(top);
        connect(slider, &QSlider::valueChanged, this, [this, i](int g) { bands_.gains[i] = g; changed(); });
    }
    grid->setRowStretch(1, 1);
    auto *zero = new QPushButton("Zero all"), *level = new QPushButton("Auto level"), *load = new QPushButton("Load preset..."), *save = new QPushButton("Save preset...");
    level->setToolTip("Moves all of it so that the highest is at 0 dB, which cannot distort");
    buttons_ = new QHBoxLayout;
    buttons_->addWidget(enabled_);
    buttons_->addWidget(across_);
    buttons_->addStretch(1);
    for (auto* b : {zero, level, load, save}) { b->setAutoDefault(false); buttons_->addWidget(b); }
    auto* all = new QVBoxLayout(this);
    all->addLayout(grid, 1);
    all->addLayout(buttons_);

    connect(zero, &QPushButton::clicked, this, [this] { setBands({}); });
    connect(level, &QPushButton::clicked, this, [this] {
        auto b = bands_;
        const int most = *std::max_element(b.gains.begin(), b.gains.end());
        for (int& g : b.gains) g = std::max(g - most, -EqualizerBands::kMost);
        setBands(b);
    });
    connect(load, &QPushButton::clicked, this, &EqualizerPanel::load);
    connect(save, &QPushButton::clicked, this, &EqualizerPanel::save);
    connect(enabled_, &QCheckBox::clicked, this, [this](bool on) {
        auto now = c_->dsps();
        QScopedValueRollback own(own_, true);
        if (on && !at_) {
            const auto& e = components::equalizer();
            now.insert(now.begin(), {components::builtIn().component, e.guid, e.name, e.hasConfig, bands_.preset()});
            at_ = 0;
        } else if (on) {
            now[*at_].off = false;
        } else if (at_) {
            now.erase(now.begin() + long(*at_));
            at_.reset();
            c_->settings().setValue("equalizer", QByteArray::fromStdString(bands_.text())); // for when it is wanted again
        }
        c_->setDsps(std::move(now));
        display();
    });
    connect(c_, &Controller::dspsChanged, this, [this] { if (!own_) { find(); display(); } });
    connect(c_, &Controller::dspPresetChanged, this, [this](size_t dsp) { if (!own_ && at_ == dsp) edit(dsp); }); // in another one of these
    try { bands_ = EqualizerBands::read(c_->settings().value("equalizer").toByteArray().toStdString()); } catch (const std::exception&) {} // flat
    quick_.setSingleShot(true);
    quick_.setInterval(5000);
    connect(&quick_, &QTimer::timeout, this, [this] { if (underMouse() && isVisible()) quick_.start(); else attend(false); });
    find();
    display();
}
EqualizerPanel::~EqualizerPanel() { attend(false); }

QWidget* EqualizerPanel::scrolling(Controller* controller) {
    auto* area = new QScrollArea;
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->setWidget(new EqualizerPanel(controller));
    return area;
}
void EqualizerPanel::edit(std::optional<size_t> dsp) {
    if (dsp && *dsp < c_->dsps().size()) {
        at_ = dsp;
        bands_ = EqualizerBands::from(c_->dsps()[*dsp].preset);
    }
    find();
    display();
}
void EqualizerPanel::attend(bool on) { if (std::exchange(attending_, on) != on) c_->setEqualizing(on); }
void EqualizerPanel::enterEvent(QEnterEvent* e) {
    QWidget::enterEvent(e);
    if (attending_ && !quick_.isActive()) return; // stays so anyway
    attend(true);
    quick_.start();
}

EqualizerWindow::EqualizerWindow(Controller* controller, QWidget* parent) : QDialog(parent), panel_(new EqualizerPanel(controller)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("equalizer");
    setWindowTitle("Equalizer");
    panel_->stayQuick();
    auto* close = new QPushButton("Close");
    close->setAutoDefault(false);
    panel_->buttons()->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QWidget::close);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->addWidget(panel_);
}
void EqualizerWindow::open(Controller* controller, QWidget* parent, std::optional<size_t> dsp) {
    while (parent && parent->parentWidget()) parent = parent->parentWidget(); // it stays when the preferences are closed
    auto* w = parent ? parent->findChild<EqualizerWindow*>() : nullptr;
    if (!w) w = new EqualizerWindow(controller, parent);
    w->show(dsp);
}
void EqualizerWindow::show(std::optional<size_t> dsp) {
    panel_->edit(dsp);
    QDialog::show();
    raise();
    activateWindow();
}

bool EqualizerPanel::eventFilter(QObject* watched, QEvent* event) {
    const auto type = event->type();
    if (type == QEvent::MouseButtonRelease) drawn_.reset();
    if (!across_->isChecked() || (type != QEvent::MouseButtonPress && type != QEvent::MouseMove)) return QWidget::eventFilter(watched, event);
    const auto* e = static_cast<QMouseEvent*>(event);
    if (type == QEvent::MouseButtonPress ? e->button() != Qt::LeftButton : !drawn_ || !(e->buttons() & Qt::LeftButton)) return QWidget::eventFilter(watched, event);
    draw(static_cast<QWidget*>(watched)->mapTo(this, e->position().toPoint())); // the slider that was pressed hears of all moves
    return true;
}
void EqualizerPanel::draw(const QPoint& at) {
    int band = 0;
    const auto far = [&](int i) { return std::abs(sliders_[size_t(i)]->geometry().center().x() - at.x()); };
    for (int i = 1; i < int(sliders_.size()); ++i) if (far(i) < far(band)) band = i;
    const auto* s = sliders_[size_t(band)];
    const int handle = s->style()->pixelMetric(QStyle::PM_SliderLength, nullptr, s), y = at.y() - s->geometry().top() - handle / 2;
    const int gain = QStyle::sliderValueFromPosition(s->minimum(), s->maximum(), y, std::max(1, s->height() - handle), true);
    const auto from = drawn_.value_or(std::pair{band, gain});
    auto b = bands_;
    const int step = band < from.first ? -1 : 1;
    for (int i = from.first; i != band; i += step) // a fast mouse skips some
        if (i != from.first) b.gains[size_t(i)] = from.second + int(std::lround(double(gain - from.second) * (i - from.first) / (band - from.first)));
    b.gains[size_t(band)] = gain;
    drawn_ = {band, gain};
    if (!(b == bands_)) setBands(b);
}

void EqualizerPanel::find() {
    const auto& all = c_->dsps();
    const auto same = [&](size_t i) { return i < all.size() && isEqualizer(all[i]); };
    std::optional<size_t> found;
    if (at_ && same(*at_)) found = at_;
    for (size_t i = 0; i < all.size(); ++i) // it may have been moved
        if (same(i) && (!found || (EqualizerBands::from(all[i].preset) == bands_ && EqualizerBands::from(all[*found].preset) != bands_))) found = i;
    at_ = found;
    if (at_) bands_ = EqualizerBands::from(all[*at_].preset);
}
void EqualizerPanel::display() {
    enabled_->setChecked(at_ && !c_->dsps()[*at_].off);
    for (size_t i = 0; i < sliders_.size(); ++i) {
        const QSignalBlocker quiet(sliders_[i]);
        sliders_[i]->setValue(bands_.gains[i]);
        values_[i]->setText(decibels(bands_.gains[i]));
    }
}
void EqualizerPanel::changed() {
    if (!attending_ || quick_.isActive()) { attend(true); quick_.start(); } // by the keyboard, too
    for (size_t i = 0; i < values_.size(); ++i) values_[i]->setText(decibels(bands_.gains[i]));
    QScopedValueRollback own(own_, true);
    if (at_) c_->setDspPreset(*at_, bands_.preset());
    else c_->settings().setValue("equalizer", QByteArray::fromStdString(bands_.text()));
}
void EqualizerPanel::setBands(const EqualizerBands& bands) { bands_ = bands; display(); changed(); }

void EqualizerPanel::load() {
    const QString file = QFileDialog::getOpenFileName(this, "Load preset", c_->settings().value("equalizer_folder").toString(), "Equalizer presets (*.feq);;All files (*)");
    if (file.isEmpty()) return;
    c_->settings().setValue("equalizer_folder", QFileInfo(file).path());
    QFile f(file);
    try {
        if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(std8(f.errorString()));
        setBands(EqualizerBands::read(f.read(10000).toStdString()));
    } catch (const std::exception& e) { QMessageBox::warning(this, "Equalizer", QFileInfo(file).fileName() + ": " + qt(e.what())); }
}
void EqualizerPanel::save() {
    QFileDialog d(this, "Save preset", c_->settings().value("equalizer_folder").toString(), "Equalizer presets (*.feq)");
    d.setAcceptMode(QFileDialog::AcceptSave);
    d.setDefaultSuffix("feq");
    if (d.exec() != QDialog::Accepted) return;
    const QString file = d.selectedFiles().value(0);
    c_->settings().setValue("equalizer_folder", QFileInfo(file).path());
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly) || f.write(QByteArray::fromStdString(bands_.text())) < 0 || !f.commit()) QMessageBox::warning(this, "Equalizer", QFileInfo(file).fileName() + ": " + f.errorString());
}

void configureDsp(Controller* c, size_t index, QWidget* parent) {
    if (index < c->dsps().size() && isEqualizer(c->dsps()[index])) EqualizerWindow::open(c, parent, index);
    else if (index < c->dsps().size() && components::isBuiltIn(c->dsps()[index].component)) {
        c->setEqualizing(true);
        if (DspWindow::covers(c->dsps()[index])) DspWindow(c, index, parent).exec();
        else if (NativeDspWindow::covers(c->dsps()[index])) NativeDspWindow(c, index, parent).exec();
        else ResamplerWindow(c, index, parent).exec();
        c->setEqualizing(false);
    }
    else c->configureDsp(index);
}

} // namespace lv::ui
