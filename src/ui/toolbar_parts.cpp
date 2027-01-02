#include "toolbar_parts.h"
#include "icons.h"
#include "dialogs.h"
#include "main_window.h"
#include "shortcuts.h"
#include "visualisation.h"

#include <QActionEvent>
#include <QApplication>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

namespace lv::ui {

Switcher::Switcher(const QString& none, std::function<What()> look, std::function<void(const QVariant&)> choose) : look_(std::move(look)) {
    setPlaceholderText(none);
    setFocusPolicy(Qt::ClickFocus);
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); // a long name does not widen the toolbar
    setMinimumContentsLength(16);
    setMinimumWidth(80);
    connect(this, &QComboBox::activated, this, [this, choose = std::move(choose)](int i) {
        if (i >= 0 && size_t(i) < shown_.size()) choose(QVariant(shown_[size_t(i)].value)); // a copy, as this may change the list
        refresh(); // what is in use now, whether that worked or not
    });
    view()->installEventFilter(this);
    refresh();
}
void Switcher::refresh() {
    if (isOpen()) return; // a list that is open must not change
    What now = look_();
    const QSignalBlocker quiet(this);
    if (now.entries != shown_) {
        clear();
        int widest = 0;
        for (auto& e : now.entries) {
            addItem(e.text);
            setItemData(count() - 1, e.text, Qt::ToolTipRole);
            widest = std::max(widest, fontMetrics().horizontalAdvance(e.text));
        }
        view()->setMinimumWidth(std::min(widest + 40, 900)); // names are shown in full there
        shown_ = std::move(now.entries);
    }
    int at = -1;
    for (size_t i = 0; i < shown_.size() && at < 0; ++i) if (shown_[i].value == now.now) at = int(i);
    setCurrentIndex(at);
    setToolTip(at < 0 || currentText().isEmpty() ? placeholderText() : placeholderText() + ": " + currentText());
}
void Switcher::open() {
    refresh();
    if (!count()) return;
    QComboBox::showPopup();
}
void Switcher::showPopup() {
    if (!prepare) return open();
    prepare([self = QPointer(this)] { if (self && self->isVisible() && !self->isOpen()) self->open(); });
}
bool Switcher::eventFilter(QObject* o, QEvent* e) {
    if (o == view() && e->type() == QEvent::Hide) QTimer::singleShot(0, this, &Switcher::refresh); // after what was chosen is reported
    return QComboBox::eventFilter(o, e);
}
void Switcher::showEvent(QShowEvent* e) {
    QComboBox::showEvent(e);
    if (prepare && !std::exchange(prepared_, true)) prepare([self = QPointer(this)] { if (self) self->refresh(); });
}

QSize SizedBar::sizeHint() const {
    QSize s = QToolBar::sizeHint();
    if (wanted_) s.setWidth(std::max(wanted_, minimumSizeHint().width()));
    return s;
}
void SizedBar::setWanted(int width) {
    if (width == wanted_) return;
    wanted_ = width;
    spread();
    updateGeometry();
}
void SizedBar::spread() { // what was there before is kept, for when it has no width any more
    for (auto* a : actions()) {
        QWidget* w = widgetForAction(a);
        if (!w || qobject_cast<QToolButton*>(w) || qobject_cast<QMenuBar*>(w)) continue;
        const QVariant before = w->property("lv_before");
        if (wanted_ && !before.isValid()) {
            w->setProperty("lv_before", QSize(int(w->sizePolicy().horizontalPolicy()), w->maximumWidth()));
            w->setMaximumWidth(QWIDGETSIZE_MAX);
            w->setSizePolicy(QSizePolicy::Expanding, w->sizePolicy().verticalPolicy());
        } else if (!wanted_ && before.isValid()) {
            w->setMaximumWidth(before.toSize().height());
            w->setSizePolicy(QSizePolicy::Policy(before.toSize().width()), w->sizePolicy().verticalPolicy());
            w->setProperty("lv_before", {});
        }
    }
}
void SizedBar::actionEvent(QActionEvent* e) {
    QToolBar::actionEvent(e);
    if (wanted_ && e->type() == QEvent::ActionAdded) spread();
}
void setWidths(const std::vector<QToolBar*>& bars, const QJsonObject& widths, const std::function<QString(const QToolBar*)>& name) {
    for (auto* b : bars) if (auto* s = dynamic_cast<SizedBar*>(b)) s->setWanted(std::clamp(widths[name(b)].toInt(), 0, 5000));
}

namespace {
// Jumps to where it is clicked, instead of moving a page at a time. A thin line, or a wedge for loudness.
class Slider : public QSlider {
public:
    Slider(bool wedge, int width, int least) : QSlider(Qt::Horizontal), wedge_(wedge), width_(width), least_(least) {}
    QSize sizeHint() const override { return {width_, QSlider::sizeHint().height()}; }
    QSize minimumSizeHint() const override { return {least_, QSlider::minimumSizeHint().height()}; }
    // Without drawing it again while its handle stays at the same pixel, such as in a long track
    void follow(int value) {
        if (QStyle::sliderPositionFromValue(minimum(), maximum(), value, 4 * width()) != QStyle::sliderPositionFromValue(minimum(), maximum(), this->value(), 4 * width())) setValue(value);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QStyleOptionSlider o;
        initStyleOption(&o);
        const QRectF groove = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderGroove, this);
        const QRectF handle = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderHandle, this);
        const double left = groove.left() + handle.width() / 2, right = groove.right() - handle.width() / 2, middle = height() / 2.0, x = handle.center().x();
        QPainter p(this);
        QColor line = palette().color(QPalette::WindowText);
        line.setAlpha(90);
        p.setPen(Qt::NoPen);
        p.setBrush(line);
        if (wedge_) {
            p.setRenderHint(QPainter::Antialiasing);
            p.drawPolygon(QPolygonF({{left, middle + 6}, {right, middle - 7}, {right, middle + 6}}));
            p.setRenderHint(QPainter::Antialiasing, false);
        } else p.drawRect(QRectF(left, middle - 1, right - left, 2));
        if (isEnabled()) p.fillRect(QRectF(std::round(x) - 4, std::round(middle) - 8, 8, 16), palette().color(QPalette::Highlight));
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && isEnabled()) {
            QStyleOptionSlider o;
            initStyleOption(&o);
            const QRect groove = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderGroove, this);
            const QRect handle = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderHandle, this);
            if (!handle.contains(e->pos()))
                setSliderPosition(QStyle::sliderValueFromPosition(minimum(), maximum(), int(e->position().x()) - groove.x() - handle.width() / 2, groove.width() - handle.width()));
        }
        QSlider::mousePressEvent(e); // on the handle now, so it can be dragged on
    }

private:
    const bool wedge_;
    const int width_, least_;
};

QComboBox* orders(Controller* c) {
    auto* b = new QComboBox;
    b->addItems(orderNames());
    b->setObjectName("order");
    b->setFocusPolicy(Qt::ClickFocus);
    b->setMinimumWidth(50);
    QObject::connect(b, &QComboBox::activated, c, [c](int i) { c->setOrder(i); });
    const auto show = [c, b] { b->setCurrentIndex(int(c->lists().order)); };
    QObject::connect(c, &Controller::optionsChanged, b, show);
    show();
    return b;
}
Slider* seeking(Controller* c) {
    auto* s = new Slider(false, 200, 60);
    s->setObjectName("seek");
    s->setFocusPolicy(Qt::NoFocus);
    QObject::connect(s, &QSlider::sliderMoved, s, [s](int v) { QToolTip::showText(QCursor::pos(), qt(core::formatTime(v / 1000.0)), s); });
    QObject::connect(s, &QSlider::sliderReleased, c, [c, s] { c->seek(s->value() / 1000.0); });
    const auto show = [c, s] {
        const double length = c->state() != Controller::State::Stopped && c->track() ? c->track()->length : 0;
        s->setEnabled(length > 0);
        s->setMaximum(std::max(1, int(length * 1000)));
        if (!s->isSliderDown()) s->follow(int(c->status().position * 1000));
    };
    for (auto signal : {&Controller::trackChanged, &Controller::stateChanged, &Controller::positionChanged}) QObject::connect(c, signal, s, show);
    show();
    return s;
}
Slider* volume(Controller* c) {
    auto* s = new Slider(true, 110, 50);
    s->setObjectName("volume");
    s->setFocusPolicy(Qt::NoFocus);
    s->setRange(0, 1000);
    s->setMaximumWidth(110);
    QObject::connect(s, &QSlider::valueChanged, c, [c, s](int v) {
        c->setVolume(toDecibels(v));
        if (s->isSliderDown()) QToolTip::showText(QCursor::pos(), s->toolTip(), s);
    });
    const auto show = [c, s] {
        const QSignalBlocker quiet(s);
        if (!s->isSliderDown()) s->setValue(fromDecibels(c->volume()));
        s->setEnabled(!c->bitPerfect());
        s->setToolTip(c->bitPerfect() ? "The volume control is off because \"Attempt bit-perfect output (exclusive mode)\" is on.\nIt can be turned off under Preferences > Playback > Output"
                      : c->volume() <= -100 ? "Volume: mute" : QString("Volume: %1 dB").arg(c->volume(), 0, 'f', 2));
    };
    QObject::connect(c, &Controller::optionsChanged, s, show);
    show();
    return s;
}
QLineEdit* search(Controller* c) { // Enter shows what the library has
    auto* e = new QLineEdit;
    e->setObjectName("toolbar_search");
    e->setPlaceholderText("Search library");
    e->setClearButtonEnabled(true);
    e->setMinimumWidth(80);
    QObject::connect(e, &QLineEdit::returnPressed, e, [c, e, open = QPointer<SearchDialog>()]() mutable {
        if (e->text().trimmed().isEmpty()) return;
        if (!open) open = new SearchDialog(c, false, e->window());
        open->search(e->text());
        open->show();
        open->raise();
        open->activateWindow();
    });
    return e;
}
Switcher* dsps(Controller* c) {
    static const QVariant kManager = -1;
    auto* s = new Switcher("DSP preset",
        [c] {
            Switcher::What out;
            for (auto& name : c->dspPresetNames()) out.entries.push_back({name, name});
            out.entries.push_back({"DSP Manager...", kManager});
            const QString now = c->bitPerfect() ? Controller::kNoDsps : c->dspPresetNow(); // the chain stays for later
            if (!now.isEmpty()) out.now = now;
            return out;
        },
        [c](const QVariant& v) { if (v == kManager) emit c->preferencesWanted("DSP Manager"); else c->chooseDspPreset(v.toString()); });
    const auto show = [c, s] {
        s->refresh();
        s->setEnabled(!c->bitPerfect());
        if (c->bitPerfect()) s->setToolTip("DSPs are not used because \"Attempt bit-perfect output (exclusive mode)\" is on.\nIt can be turned off under Preferences > Playback > Output");
    };
    for (auto signal : {&Controller::dspsChanged, &Controller::componentsChanged, &Controller::dspPresetsChanged, &Controller::optionsChanged}) QObject::connect(c, signal, s, show);
    QObject::connect(c, &Controller::dspPresetChanged, s, show);
    show();
    return s;
}

Switcher* outputs(Controller* c) {
    auto found = std::make_shared<std::vector<audio::Device>>();
    auto* s = new Switcher("Output device",
        [c, found] {
            Switcher::What out;
            const QString now = c->settings().value("device").toString();
            const auto options = c->deviceOptions();
            const auto add = [&](const QString& text, const QString& name) {
                const auto o = options.find(name);
                if (name == now || o == options.end() || !o->second.hidden) out.entries.push_back({text, name});
            };
            add("System default", "");
            for (auto& d : *found) add((d.name.rfind("pipewire", 0) == 0 ? "" : "ALSA: ") + DevicePicker::label(d), qt(d.name));
            if (audio::hasJack()) add("JACK server", "jack");
            std::map<QString, int> count; // two of the same kind can be told apart by their names
            for (auto& e : out.entries) ++count[e.text];
            for (auto& e : out.entries) if (count[e.text] > 1) e.text += " (" + e.value.toString() + ")";
            if (std::none_of(out.entries.begin(), out.entries.end(), [&](auto& e) { return e.value == now; })) out.entries.push_back({now, now}); // not found, or not looked for yet
            out.now = now;
            return out;
        },
        [c](const QVariant& v) { if (c->setDevice(v.toString(), c->settings().value("pipewire_buffer", 0).toInt())) c->restartOutput(); });
    s->prepare = [c, s, found, waiting = std::make_shared<std::vector<std::function<void()>>>()](std::function<void()> then) {
        waiting->push_back(std::move(then));
        if (waiting->size() > 1) return; // it is under way
        QThreadPool::globalInstance()->start([self = QPointer<Switcher>(s), c, found, waiting] { // it can take a moment
            std::vector<audio::Device> now;
            bool good = true;
            try { now = audio::listDevices(); } catch (const std::exception&) { good = false; }
            QMetaObject::invokeMethod(qApp, [self, c, found, waiting, good, now = std::move(now)] {
                const auto all = std::exchange(*waiting, {});
                if (!self) return;
                if (good) *found = c->devices(now);
                for (auto& f : all) f();
            });
        });
    };
    QObject::connect(c, &Controller::optionsChanged, s, [c, s, found] {
        s->refresh();
        const std::string now = std8(c->settings().value("device").toString()); // may have come since we looked
        if (s->isVisible() && !now.empty() && now != "jack" && std::none_of(found->begin(), found->end(), [&](auto& d) { return d.name == now; })) s->prepare([self = QPointer(s)] { if (self) self->refresh(); });
    });
    return s;
}

Switcher* playlists(Controller* c) {
    auto* s = new Switcher("Playlist",
        [c] {
            Switcher::What out;
            for (auto& l : c->lists().all()) out.entries.push_back({qt(l.name), qulonglong(l.id)});
            out.now = qulonglong(c->active());
            return out;
        },
        [c](const QVariant& v) { if (c->lists().find(v.toULongLong())) c->setActive(v.toULongLong()); });
    for (auto signal : {&Controller::listsChanged, &Controller::activeChanged}) QObject::connect(c, signal, s, &Switcher::refresh);
    return s;
}

Switcher* gains(Controller* c) {
    auto* s = new Switcher("ReplayGain",
        [c] { return Switcher::What{{{"No ReplayGain", 0}, {"Track gain", 1}, {"Album gain", 2}}, c->bitPerfect() ? 0 : c->settings().value("replaygain/mode", 0).toInt()}; }, // the setting stays for later
        [c](const QVariant& v) {
            if (v.toInt() == c->settings().value("replaygain/mode", 0).toInt()) return; // applying it interrupts playback for a moment
            c->settings().setValue("replaygain/mode", v.toInt());
            c->changeReplayGain();
        });
    s->setMinimumContentsLength(11);
    const auto show = [c, s] {
        s->refresh();
        s->setEnabled(!c->bitPerfect());
        if (c->bitPerfect()) s->setToolTip("ReplayGain is not used because \"Attempt bit-perfect output (exclusive mode)\" is on.\nIt can be turned off under Preferences > Playback > Output");
    };
    QObject::connect(c, &Controller::optionsChanged, s, show);
    show();
    return s;
}

Switcher* streams(Controller* c) {
    auto* s = new Switcher("Stream",
        [c] {
            Switcher::What out;
            const auto& i = c->status().info;
            if (c->state() == Controller::State::Stopped) return out;
            if (i.streams.empty() && i.format.rate) { // a component decodes
                const auto said = [&](const char* name) { for (auto& [key, value] : i.tech) if (key == name) return value; return std::string(); };
                out.entries.push_back({qt(audio::describe(audio::codecName(i.codec), said("codec_profile"), qt(said("bitrate")).toDouble(), i.format.rate, i.format.channels)), 0});
            }
            for (size_t n = 0; n < i.streams.size(); ++n) out.entries.push_back({qt(i.streams[n]), int(n)});
            out.now = i.stream;
            return out;
        },
        [c](const QVariant& v) { if (v.toInt() != c->status().info.stream) c->chooseStream(v.toInt()); });
    const auto show = [s] { s->refresh(); s->setEnabled(s->count() > 0); };
    for (auto signal : {&Controller::trackChanged, &Controller::stateChanged, &Controller::positionChanged}) QObject::connect(c, signal, s, show);
    show();
    return s;
}
} // namespace

const std::vector<BarKind>& barKinds() {
    static const auto small = [](const char* id) { return [id](Controller* c) -> QWidget* { auto* v = Visualisation::make(id, c); v->beSmall(); return v; }; };
    static const std::vector<BarKind> all{{"Playback order", "Playback order", orders}, {"Spectrum", "Visualization: Spectrum", small("spectrum")}, {"Volume", "Volume", volume}, {"Seekbar", "Seekbar", seeking},
        {"DSP switcher", "DSP switcher", dsps}, {"Output switcher", "Output switcher", outputs}, {"Playlist switcher", "Playlist switcher", playlists}, {"ReplayGain mode", "ReplayGain mode", gains},
        {"Stream selector", "Stream selector", streams}, {"Search", "Search", search}, {"Oscilloscope", "Visualization: Oscilloscope", small("oscilloscope")},
        {"Peak meter", "Visualization: Peak meter", small("peak_meter")}, {"VU meter", "Visualization: VU meter", small("vu_meter")}};
    return all;
}
const QStringList& orderNames() {
    static const QStringList all{"Default", "Repeat (playlist)", "Repeat (track)", "Random", "Shuffle (tracks)", "Shuffle (albums)", "Shuffle (folders)"};
    return all;
}

namespace buttons {
const QStringList& standard() {
    static const QStringList all{"Playback / Stop", "Playback / Play", "Playback / Pause", "Playback / Previous", "Playback / Next", "Playback / Random"};
    return all;
}
QStringList load(const QSettings& s) {
    QStringList all = s.value("window/buttons").toStringList();
    for (auto& name : all) name = commandNow(name);
    return all.isEmpty() ? standard() : all;
}
void store(QSettings& s, const QStringList& names) {
    if (names.isEmpty() || names == standard()) s.remove("window/buttons");
    else s.setValue("window/buttons", names);
}
void fill(QToolBar* bar, QWidget* window, const QStringList& names) {
    bar->clear();
    const auto all = commands(window);
    for (auto& name : names) {
        if (name.isEmpty()) { bar->addSeparator(); continue; }
        const auto i = std::find_if(all.begin(), all.end(), [&](auto& c) { return c.name == name; });
        if (i == all.end()) continue; // of another version
        bar->addAction(i->action);
    }
}
} // namespace buttons

static QIcon pictureOf(const QString& command, const QPalette& palette) { // an empty one if there is none, so that all names begin at the same place
    if (const QIcon i = commandIcon(command, palette.color(QPalette::Text)); !i.isNull()) return i;
    QPixmap none(16, 16);
    none.fill(Qt::transparent);
    return none;
}
ButtonsDialog::ButtonsDialog(const QStringList& commands, const QStringList& now, QWidget* parent) : QDialog(parent), all_(new QListWidget), chosen_(new QListWidget) {
    setWindowTitle("Customize buttons");
    all_->setObjectName("commands");
    chosen_->setObjectName("chosen");
    auto* filter = new QLineEdit;
    filter->setPlaceholderText("Filter");
    filter->setClearButtonEnabled(true);
    for (auto& c : commands) new QListWidgetItem(pictureOf(c, palette()), c, all_);
    for (auto* l : {all_, chosen_}) l->setIconSize({16, 16});
    chosen_->setDragDropMode(QAbstractItemView::InternalMove);
    show(now);
    const auto button = [](const char* name, const char* id) { auto* b = new QPushButton(name); b->setObjectName(id); b->setAutoDefault(false); return b; };
    auto *in = button("Add >", "add"), *out = button("< Remove", "remove"), *up = button("Move up", "up"), *down = button("Move down", "down"), *line = button("Add separator", "separator");
    auto* left = new QVBoxLayout;
    left->addWidget(new QLabel("Available"));
    left->addWidget(filter);
    left->addWidget(all_);
    auto* middle = new QVBoxLayout;
    middle->addStretch(1);
    for (auto* b : {in, out, up, down, line}) middle->addWidget(b);
    middle->addStretch(1);
    auto* right = new QVBoxLayout;
    right->addWidget(new QLabel("In the toolbar, from left to right"));
    right->addWidget(chosen_);
    auto* columns = new QHBoxLayout;
    columns->addLayout(left, 1);
    columns->addLayout(middle);
    columns->addLayout(right, 1);
    auto* ends = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(columns);
    layout->addWidget(ends);
    resize(640, 460);
    connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) { for (int i = 0; i < all_->count(); ++i) all_->item(i)->setHidden(!all_->item(i)->text().contains(text, Qt::CaseInsensitive)); });
    const auto take = [this] { if (auto* i = all_->currentItem(); i && !i->isHidden()) add(i->text()); };
    const auto drop = [this] { delete chosen_->takeItem(chosen_->currentRow()); };
    const auto move = [this](int by) {
        const int from = chosen_->currentRow(), to = from + by;
        if (from < 0 || to < 0 || to >= chosen_->count()) return;
        chosen_->insertItem(to, chosen_->takeItem(from));
        chosen_->setCurrentRow(to);
    };
    connect(in, &QPushButton::clicked, this, take);
    connect(all_, &QListWidget::itemDoubleClicked, this, take);
    connect(out, &QPushButton::clicked, this, drop);
    connect(chosen_, &QListWidget::itemDoubleClicked, this, drop);
    connect(up, &QPushButton::clicked, this, [move] { move(-1); });
    connect(down, &QPushButton::clicked, this, [move] { move(1); });
    connect(line, &QPushButton::clicked, this, [this] { add(""); });
    connect(ends, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(ends, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(ends->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [this] { show(buttons::standard()); });
}
void ButtonsDialog::add(const QString& name) { // after the one that is selected
    auto* i = new QListWidgetItem(name.isEmpty() ? "(separator)" : name);
    i->setData(Qt::UserRole, name);
    if (!name.isEmpty()) i->setIcon(pictureOf(name, palette()));
    i->setFlags(i->flags() & ~Qt::ItemIsDropEnabled); // between them only
    const int at = chosen_->currentRow();
    chosen_->insertItem(at < 0 ? chosen_->count() : at + 1, i);
    chosen_->setCurrentItem(i);
}
void ButtonsDialog::show(const QStringList& names) {
    chosen_->clear();
    for (auto& n : names) add(n);
}
QStringList ButtonsDialog::names() const {
    QStringList out;
    for (int i = 0; i < chosen_->count(); ++i) out << chosen_->item(i)->data(Qt::UserRole).toString();
    return out;
}

} // namespace lv::ui
