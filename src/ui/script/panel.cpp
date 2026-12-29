#include "panel.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFontDatabase>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace lv::ui::script {

const std::vector<Sample>& samples() {
    static const std::vector<Sample> all{{"now_playing.js", "Now playing, with cover"}, {"seekbar.js", "Seekbar"}, {"buttons.js", "Playback buttons"}};
    return all;
}
static QString readFile(const QString& path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? Files::text(f.read(Files::kLargest)) : QString(); }
QString sampleText(const Sample& s) { return readFile(QString(":/script/samples/") + s.file); }
bool haveEngine() { try { return bool(makeEngine()); } catch (const std::exception&) { return false; } }

QString scriptsFolder() { return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/" APP_NAME "/scripts"; }
bool validName(const QString& name) {
    static const QRegularExpression good("^[\\w][\\w .()-]{0,79}$", QRegularExpression::UseUnicodePropertiesOption);
    return good.match(name).hasMatch() && !name.endsWith('.') && !name.endsWith(' ');
}
QStringList scriptNames() {
    QStringList out;
    for (auto& n : QDir(scriptsFolder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase)) if (validName(n)) out.append(n);
    return out;
}
static QString key(const QString& name) { return "scripts/" + QString::fromLatin1(QUrl::toPercentEncoding(name)) + "/"; }
Rights rightsOf(const QSettings& s, const QString& name) { return {s.value(key(name) + "network", false).toBool(), s.value(key(name) + "programs", false).toBool()}; }
void setRights(QSettings& s, const QString& name, const Rights& r) {
    const auto set = [&](const char* what, bool on) { if (on) s.setValue(key(name) + what, true); else s.remove(key(name) + what); };
    set("network", r.network);
    set("programs", r.programs);
}

// The panel

ScriptPanel::ScriptPanel(Controller* controller, const QString& name, const QJsonObject& properties, QWidget* parent) : QWidget(parent), c_(controller), name_(validName(name) ? name : QString()), properties_(properties) {
    setObjectName("script_panel");
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(20, 20);
}
ScriptPanel::~ScriptPanel() {
    delete window_;
    end();
}

void ScriptPanel::end() {
    if (!host_) return;
    properties_ = host_->properties();
    host_->unload();
    properties_ = host_->properties(); // it may have saved something at the end
    disconnect(host_.get(), nullptr, this, nullptr);
    host_.reset(); // it stays while the script is still in a call
}
void ScriptPanel::start() {
    started_ = true;
    problem_.clear();
    unsetCursor();
    setMinimumSize(20, 20);
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    told_ = {};
    update();
    if (name_.isEmpty()) return;
    const QString folder = scriptsFolder() + "/" + name_, file = folder + "/main.js";
    if (!QFileInfo::exists(file)) { problem_ = QString("The script \"%1\" is not here. It would be %2").arg(name_, QDir::toNativeSeparators(file)); return; }
    host_ = std::make_shared<Host>(Host::Setup{c_, this, name_, folder, properties_, rightsOf(c_->settings(), name_)});
    connect(host_.get(), &Host::stopped, this, [this](const QString& why) { problem_ = why; unsetCursor(); update(); });
    connect(host_.get(), &Host::propertiesChanged, this, [this] { emit changed(); });
    connect(host_.get(), &Host::reloadWanted, this, &ScriptPanel::reload, Qt::QueuedConnection); // not in the middle of it
    connect(host_.get(), &Host::editWanted, this, [this] { edit(); }, Qt::QueuedConnection);
    connect(host_.get(), &Host::propertiesWanted, this, [this] { edit()->showProperties(); }, Qt::QueuedConnection);
    const auto host = host_;
    if (!host->start(readFile(file), "main.js") || host != host_) return;
    told_ = size();
    tell("on_size", {width(), height()});
}
void ScriptPanel::reload() {
    end();
    start();
}
void ScriptPanel::setName(const QString& name) {
    if (name == name_) return;
    end();
    name_ = name;
    properties_ = {};
    const QPointer<ScriptPanel> self = this; // the script may open a dialog, and the layout change meanwhile
    start();
    if (self) emit changed();
}
void ScriptPanel::setProperties(const QJsonObject& properties) {
    end();
    properties_ = properties;
    const QPointer<ScriptPanel> self = this;
    start();
    if (self) emit changed();
}
Value ScriptPanel::tell(const QString& callback, const List& args) { return host_ && host_->running() ? host_->send(callback, args) : Value(); }

void ScriptPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    // Once its size is known. One in a hidden tab waits until it is seen
    if (!started_) QTimer::singleShot(0, this, [this] { if (!started_ && isVisible()) start(); });
}
void ScriptPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    if (host_ && size() != std::exchange(told_, size())) tell("on_size", {width(), height()});
}
void ScriptPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    if (host_ && host_->running() && !host_->painting()) {
        host_->paint(p);
        if (problem_.isEmpty()) return;
        p.resetTransform();
        p.setClipping(false);
        p.fillRect(rect(), palette().color(QPalette::Base));
    }
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(palette().color(problem_.isEmpty() ? QPalette::Disabled : QPalette::Active, QPalette::Text));
    p.setFont(font());
    p.drawText(rect().adjusted(8, 6, -8, -6), (problem_.isEmpty() ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignTop) | Qt::TextWordWrap,
               name_.isEmpty() ? "Scripted panel\nRight-click to choose or write a script" : problem_.isEmpty() ? QString() : name_ + " has stopped\n\n" + problem_);
}
void ScriptPanel::changeEvent(QEvent* e) {
    const QPointer<ScriptPanel> self = this;
    if (e->type() == QEvent::PaletteChange) tell("on_colours_changed");
    if (e->type() == QEvent::FontChange) tell("on_font_changed");
    if (self) QWidget::changeEvent(e);
}

// The mouse. Windows says which buttons and keys are down with each
static int held(const QInputEvent& e, Qt::MouseButtons b) {
    const auto m = e.modifiers();
    return (b & Qt::LeftButton ? 1 : 0) | (b & Qt::RightButton ? 2 : 0) | (m & Qt::ShiftModifier ? 4 : 0) | (m & Qt::ControlModifier ? 8 : 0) | (b & Qt::MiddleButton ? 0x10 : 0);
}
static const char* nameOf(Qt::MouseButton b) { return b == Qt::LeftButton ? "l" : b == Qt::RightButton ? "r" : b == Qt::MiddleButton ? "m" : nullptr; }

void ScriptPanel::mousePressEvent(QMouseEvent* e) {
    if (!host_ || !host_->running()) return;
    const QPoint at = host_->mouse = e->position().toPoint();
    if (host_->grabsFocus) setFocus(Qt::MouseFocusReason);
    if (const char* b = nameOf(e->button())) tell(QString("on_mouse_%1btn_down").arg(b), {at.x(), at.y(), held(*e, e->buttons())});
}
void ScriptPanel::mouseDoubleClickEvent(QMouseEvent* e) {
    if (!host_ || !host_->running()) return;
    const QPoint at = host_->mouse = e->position().toPoint();
    doubled_ = e->button();
    if (const char* b = nameOf(e->button())) tell(QString("on_mouse_%1btn_dblclk").arg(b), {at.x(), at.y(), held(*e, e->buttons())});
}
void ScriptPanel::mouseReleaseEvent(QMouseEvent* e) {
    const QPoint at = e->position().toPoint();
    const bool ours = !host_ || !host_->running() || (e->modifiers() & Qt::ControlModifier && e->modifiers() & Qt::ShiftModifier); // whatever the script does, there is a way to the menu
    doubled_ = Qt::NoButton;
    bool handled = false;
    if (!ours) {
        const QPointer<ScriptPanel> self = this; // a script opens its menu here, and the layout may change before that closes
        host_->mouse = at;
        if (const char* b = nameOf(e->button())) { const Value v = tell(QString("on_mouse_%1btn_up").arg(b), {at.x(), at.y(), held(*e, e->buttons())}); handled = v.get<bool>() && *v.get<bool>(); }
        if (!self) return;
    }
    if (e->button() == Qt::RightButton && !handled) menu(e->globalPosition().toPoint());
}
void ScriptPanel::mouseMoveEvent(QMouseEvent* e) {
    if (!host_) return;
    const QPoint at = e->position().toPoint();
    if (at == std::exchange(host_->mouse, at)) return;
    tell("on_mouse_move", {at.x(), at.y(), held(*e, e->buttons())});
}
void ScriptPanel::leaveEvent(QEvent*) { tell("on_mouse_leave"); }
void ScriptPanel::wheelEvent(QWheelEvent* e) {
    if (!host_ || !host_->running()) return e->ignore();
    const QPointer<ScriptPanel> self = this;
    const auto turn = [&](int& sum, int by, const char* callback) { // touchpads send many small steps
        if ((sum < 0) != (by < 0) && by) sum = 0;
        sum += by;
        while (std::abs(sum) >= 120) {
            const int way = sum > 0 ? 1 : -1;
            sum -= 120 * way;
            tell(callback, {way});
            if (!self) return;
        }
    };
    turn(wheel_, e->angleDelta().y(), "on_mouse_wheel");
    if (self) turn(wheelAcross_, e->angleDelta().x(), "on_mouse_wheel_h");
}
void ScriptPanel::contextMenuEvent(QContextMenuEvent* e) { // of the mouse, it comes when the button is pressed; the script wants it released
    if (e->reason() != QContextMenuEvent::Mouse) menu(e->globalPos());
}
void ScriptPanel::menu(const QPoint& at) {
    auto* m = new QMenu(this);
    m->setAttribute(Qt::WA_DeleteOnClose);
    m->addAction(name_.isEmpty() ? "Scripted panel" : name_)->setEnabled(false);
    m->addSeparator();
    m->addAction("Reload", this, &ScriptPanel::reload)->setEnabled(!name_.isEmpty());
    m->addAction(name_.isEmpty() ? "Choose or write a script..." : "Edit script...", this, [this] { edit(); });
    m->addAction("Properties...", this, [this] { edit()->showProperties(); })->setEnabled(!name_.isEmpty());
    m->popup(at);
}

// The keyboard. The player's shortcuts come first
void ScriptPanel::keyPressEvent(QKeyEvent* e) {
    if (!host_ || !host_->running() || !host_->grabsFocus) return QWidget::keyPressEvent(e);
    const QPointer<ScriptPanel> self = this;
    const auto host = host_;
    if (const int k = windowsKey(e->key())) { host->keys.insert(k); tell("on_key_down", {k}); }
    for (const QChar ch : e->text()) if (self) tell("on_char", {int(ch.unicode())});
}
void ScriptPanel::keyReleaseEvent(QKeyEvent* e) {
    if (!host_ || e->isAutoRepeat()) return;
    if (const int k = windowsKey(e->key())) { host_->keys.remove(k); tell("on_key_up", {k}); }
}
bool ScriptPanel::focusNextPrevChild(bool next) { return host_ && host_->running() && host_->wantedKeys & 6 ? false : QWidget::focusNextPrevChild(next); } // Tab is for the script, if it wants that
void ScriptPanel::focusInEvent(QFocusEvent* e) { QWidget::focusInEvent(e); tell("on_focus", {true}); }
void ScriptPanel::focusOutEvent(QFocusEvent* e) { QWidget::focusOutEvent(e); if (host_) host_->keys.clear(); tell("on_focus", {false}); }

ScriptWindow* ScriptPanel::edit() {
    if (!window_) window_ = new ScriptWindow(c_, this);
    window_->show();
    window_->raise();
    window_->activateWindow();
    return window_;
}

// Its window

static constexpr char kEmpty[] = R"(// Draws the panel. See docs/scripted-panels.md for what there is.
const font = window.GetFontDUI(0);
const title = fb.TitleFormat('[%artist% - ]%title%');

function on_paint(gr) {
    const text = fb.IsPlaying ? title.Eval() : 'Nothing plays';
    gr.GdiDrawText(text, font, window.GetColourDUI(0), 0, 0, window.Width, window.Height, 0x25);
}
function on_size() {}
function on_playback_new_track() { window.Repaint(); }
function on_playback_stop() { window.Repaint(); }
)";

ScriptWindow::ScriptWindow(Controller* controller, ScriptPanel* panel) : QDialog(panel->window()), c_(controller), panel_(panel), text_(new QPlainTextEdit), where_(new QLabel), state_(new QLabel), network_(new QCheckBox("Let it use the network")),
      programs_(new QCheckBox("Let it start programs")), properties_(new QTableWidget(0, 2)), tabs_(new QTabWidget) {
    setWindowTitle("Scripted panel");
    setAttribute(Qt::WA_DeleteOnClose);
    resize(820, 620);
    auto* choose = new QPushButton("Choose script");
    choose->setObjectName("script_choose");
    auto* menu = new QMenu(choose);
    choose->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        const auto use = [this](const QString& name, const QString& text) { // text: of a new one
            if (!panel_ || !mayClose()) return;
            QString free = name;
            if (!text.isEmpty()) {
                for (int i = 2; QFileInfo::exists(scriptsFolder() + "/" + free); ++i) free = QString("%1 %2").arg(name).arg(i);
                QSaveFile f(scriptsFolder() + "/" + free + "/main.js");
                if (!QDir().mkpath(scriptsFolder() + "/" + free) || !f.open(QIODevice::WriteOnly) || f.write(text.toUtf8()) < 0 || !f.commit()) return void(QMessageBox::warning(this, windowTitle(), "The script cannot be saved: " + f.errorString()));
            }
            loaded_.clear();
            text_->clear();
            panel_->setName(free);
            load();
        };
        menu->addAction("New...", this, [this, use] {
            bool ok = false;
            const QString name = QInputDialog::getText(this, "New script", "Name", QLineEdit::Normal, "My panel", &ok).trimmed();
            if (!ok) return;
            if (!validName(name)) return void(QMessageBox::warning(this, windowTitle(), "Names can have letters, digits, spaces and . - _ ( )"));
            use(name, kEmpty);
        });
        auto* made = menu->addMenu("Samples");
        for (auto& s : samples()) made->addAction(s.name, this, [use, s] { use(QString(s.name).remove(','), sampleText(s)); });
        menu->addSeparator();
        for (auto& n : scriptNames()) {
            auto* a = menu->addAction(QString(n).replace('&', "&&"), this, [use, n] { use(n, {}); });
            a->setCheckable(true);
            a->setChecked(panel_ && panel_->name() == n);
        }
        menu->addSeparator();
        menu->addAction("Open the folder of scripts", this, [] { QDir().mkpath(scriptsFolder()); QDesktopServices::openUrl(QUrl::fromLocalFile(scriptsFolder())); });
    });
    text_->setObjectName("script_text");
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    text_->setFont(mono);
    text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    text_->setTabStopDistance(4 * QFontMetricsF(mono).horizontalAdvance(' '));
    where_->setTextFormat(Qt::PlainText);
    where_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    state_->setObjectName("script_state");
    state_->setTextFormat(Qt::PlainText);
    state_->setWordWrap(true);
    state_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    state_->setMaximumHeight(120);
    network_->setObjectName("script_network");
    network_->setToolTip("Fetching from web addresses, opening them in the browser, and adding them to playlists.\nThe script can then also send out what it knows, such as what you listen to");
    programs_->setObjectName("script_programs");
    programs_->setToolTip("Such a program can do all that you can. Only for scripts that you trust completely");
    properties_->setObjectName("script_properties");
    properties_->setHorizontalHeaderLabels({"Property", "Value"});
    properties_->horizontalHeader()->setStretchLastSection(true);
    properties_->setColumnWidth(0, 300);
    properties_->verticalHeader()->hide();
    auto* values = new QWidget;
    auto* column = new QVBoxLayout(values);
    column->addWidget(new QLabel("What the script keeps for this panel. An empty value goes back to the script's own."));
    column->addWidget(properties_, 1);
    tabs_->addTab(text_, "main.js");
    tabs_->addTab(values, "Properties");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Apply)->setText("Save and run");
    buttons->button(QDialogButtonBox::Apply)->setObjectName("script_apply");
    buttons->button(QDialogButtonBox::Apply)->setToolTip("Ctrl+S");
    buttons->button(QDialogButtonBox::Apply)->setShortcut(QKeySequence::Save);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &ScriptWindow::apply);
    connect(buttons, &QDialogButtonBox::rejected, this, &ScriptWindow::reject);
    auto* top = new QHBoxLayout;
    top->addWidget(choose);
    top->addWidget(where_, 1);
    auto* rights = new QHBoxLayout;
    rights->addWidget(network_);
    rights->addWidget(programs_);
    rights->addStretch();
    auto* all = new QVBoxLayout(this);
    all->addLayout(top);
    all->addWidget(tabs_, 1);
    all->addWidget(state_);
    all->addLayout(rights);
    all->addWidget(buttons);
    connect(panel, &ScriptPanel::changed, this, [this] { fillProperties(false); });
    connect(c_, &Controller::logged, this, &ScriptWindow::showState);
    load();
}
void ScriptWindow::load() {
    if (!panel_) return;
    const QString file = scriptsFolder() + "/" + panel_->name() + "/main.js";
    const bool any = !panel_->name().isEmpty();
    loaded_ = any ? readFile(file).replace("\r\n", "\n") : QString();
    text_->setPlainText(loaded_);
    text_->document()->setModified(false);
    where_->setText(any ? QDir::toNativeSeparators(file) : "None is chosen yet");
    for (QWidget* w : std::initializer_list<QWidget*>{text_, network_, programs_, properties_, findChild<QPushButton*>("script_apply")}) w->setEnabled(any);
    const Rights r = rightsOf(c_->settings(), panel_->name());
    network_->setChecked(r.network);
    programs_->setChecked(r.programs);
    fillProperties(true);
    showState();
}
void ScriptWindow::showState() {
    if (!panel_) return;
    static const bool able = haveEngine();
    if (!able) return state_->setText("This version of the player was built without a JavaScript engine, so scripts can be written, but do not run");
    const QString p = panel_->problem();
    state_->setText(!p.isEmpty() ? p : panel_->host() && panel_->host()->running() ? QString("It runs, and takes %1 MB for pictures").arg(double(panel_->host()->pictures()->used) / (1 << 20), 0, 'f', 1) : QString());
}
void ScriptWindow::fillProperties(bool anyway) {
    if (!panel_ || (!anyway && properties_->isAncestorOf(focusWidget()))) return; // something is being typed
    const QJsonObject all = panel_->properties();
    properties_->setRowCount(int(all.size()));
    int row = 0;
    for (auto i = all.begin(); i != all.end(); ++i, ++row) {
        auto* name = new QTableWidgetItem(i.key());
        name->setFlags(Qt::ItemIsEnabled);
        auto* value = new QTableWidgetItem(i->isString() ? i->toString() : i->isBool() ? (i->toBool() ? "true" : "false") : QString::number(i->toDouble(), 'g', 15));
        properties_->setItem(row, 0, name);
        properties_->setItem(row, 1, value);
    }
}
void ScriptWindow::showProperties() { tabs_->setCurrentIndex(1); }

bool ScriptWindow::apply() {
    if (!panel_ || panel_->name().isEmpty()) return false;
    const QString folder = scriptsFolder() + "/" + panel_->name();
    if (text_->toPlainText() != loaded_) {
        QDir().mkpath(folder);
        QSaveFile f(folder + "/main.js");
        const QByteArray bytes = text_->toPlainText().toUtf8();
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) { QMessageBox::warning(this, windowTitle(), "The script cannot be saved: " + f.errorString()); return false; }
        loaded_ = text_->toPlainText();
        text_->document()->setModified(false);
    }
    setRights(c_->settings(), panel_->name(), {network_->isChecked(), programs_->isChecked()});
    properties_->setCurrentItem(nullptr); // ends what is being typed
    const QJsonObject before = panel_->properties();
    QJsonObject now;
    for (int i = 0; i < properties_->rowCount(); ++i) {
        const QString name = properties_->item(i, 0)->text(), text = properties_->item(i, 1)->text();
        const QJsonValue old = before[name];
        bool number = false;
        const double n = text.toDouble(&number);
        if (text.isEmpty() && !(old.isString() && old.toString().isEmpty())) continue; // back to the script's own
        now[name] = old.isBool() ? QJsonValue(text != "false" && text != "0") : old.isDouble() && number ? QJsonValue(n) : old.isDouble() ? old : QJsonValue(text);
    }
    panel_->setProperties(now);
    fillProperties(true);
    if (network_->isChecked() || programs_->isChecked()) c_->log(QString("%1 may %2").arg(panel_->name(), network_->isChecked() ? programs_->isChecked() ? "use the network and start programs" : "use the network" : "start programs"));
    showState();
    return true;
}
bool ScriptWindow::mayClose() {
    if (!panel_ || !text_->document()->isModified()) return true;
    const auto answer = QMessageBox::question(this, windowTitle(), "The script was changed. Save it?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && apply());
}
void ScriptWindow::reject() { close(); }
void ScriptWindow::closeEvent(QCloseEvent* e) { e->setAccepted(mayClose()); } // that of QDialog would ask reject()

} // namespace lv::ui::script
