#include "component_pages.h"
#include "equalizer_window.h"
#include "registry.h"
#include "steady.h"

#include <QGroupBox>
#include <QCheckBox>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace lv::ui {

constexpr int kModule = Qt::UserRole + 1, kDetails = Qt::UserRole + 2, kAbout = Qt::UserRole + 3, kStays = Qt::UserRole + 4; // of the list of components
static QString shown(const components::Component& component, const std::string& dsp) { return qt(dsp) + (components::isBuiltIn(component) ? " (Native)" : ""); }

// Components

bool reportedToUs(const components::Component& component) { return component.kind == components::Kind::Native && component.name.starts_with("foo_"); }

static void showAbout(QWidget* parent, const QString& title, const QString& text) {
    auto* d = new QDialog(parent);
    d->setObjectName("about_component");
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    auto* t = new QPlainTextEdit(text);
    t->setReadOnly(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::close);
    auto* l = new QVBoxLayout(d);
    l->addWidget(t);
    l->addWidget(buttons);
    d->resize(480, 300);
    d->show();
}

ComponentsPage::ComponentsPage(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), list_(new Steady<QTreeWidget>), note_(new QLabel) {
    list_->setObjectName("components");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setHeaderLabels({"Name", "Version", "Module"});
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    note_->setWordWrap(true);
    note_->setTextFormat(Qt::PlainText);
    note_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    note_->setMinimumHeight(fontMetrics().lineSpacing() * 3); // so that nothing moves
    auto *install = new QPushButton("Install..."), *remove = new QPushButton("Remove"), *again = new QPushButton("Check again");
    settings_ = new QPushButton("Settings...");
    settings_->setObjectName("component_settings");
    auto* row = new QHBoxLayout;
    for (auto* b : {install, settings_, remove, again}) row->addWidget(b);
    row->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Installed components"));
    layout->addWidget(list_, 1);
    layout->addLayout(row);
    layout->addWidget(note_);
    connect(install, &QPushButton::clicked, this, [this] {
        c_->installComponents(QFileDialog::getOpenFileNames(this, "Install components", {}, components::usesWindows() ? "Components (*.fb2k-component *.zip *.dll *.so);;All files (*)" : "Components (*.fb2k-component *.zip *.so);;All files (*)"));
    });
    const auto removeIt = [this](const QTreeWidgetItem* i) {
        if (!i) return;
        const QString module = i->data(0, kModule).toString();
        QStringList names; // all of them go with it
        for (int k = 0; k < list_->topLevelItemCount(); ++k) if (list_->topLevelItem(k)->data(0, kModule) == module) names.append(list_->topLevelItem(k)->text(0));
        if (QMessageBox::question(this, "Remove component", "Remove " + module + (names == QStringList(module) ? "" : " (" + names.join(", ") + ")") + "?") == QMessageBox::Yes) c_->removeComponent(module);
    };
    connect(remove, &QPushButton::clicked, this, [this, removeIt] { removeIt(list_->currentItem()); });
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QWidget::customContextMenuRequested, this, [this, removeIt](const QPoint& at) {
        const auto* i = list_->itemAt(at);
        if (!i) return;
        const QString name = i->text(0), about = i->data(0, kAbout).toString(), module = i->data(0, kModule).toString();
        QMenu m;
        m.addAction("About", this, [=, this] { showAbout(this, "About " + name, about); });
        QAction* gone = m.addAction("Remove");
        gone->setEnabled(!i->isDisabled() && !i->data(0, kStays).toBool());
        for (auto& o : c_->offers()) {
            if (i->isDisabled() || !o.listens || qt(o.component.name) != module) continue;
            m.addSeparator();
            QAction* told = m.addAction("Tell it what is played in the background");
            told->setCheckable(true);
            told->setChecked(c_->toldInBackground(o));
            connect(told, &QAction::triggered, this, [this, module](bool on) { c_->setToldInBackground(module, on); reload(); });
            break;
        }
        for (auto& o : c_->offers()) {
            if (i->isDisabled() || !o.component.both || qt(o.component.name) != module) continue;
            m.addSeparator();
            auto* which = m.addMenu("Version to use");
            auto* group = new QActionGroup(which);
            for (const bool native : {false, true}) {
                auto* a = which->addAction(native ? "Native, without Wine" : "For Windows, with Wine", this, [this, module, native] { c_->setNative(module, native); });
                a->setCheckable(true);
                a->setActionGroup(group);
                a->setChecked((o.component.kind == components::Kind::Native) == native);
            }
            break;
        }
        if (!i->isDisabled()) {
            using Rule = Controller::TagRule;
            m.addSeparator();
            auto* rules = m.addMenu("When it wants to change tags");
            auto* group = new QActionGroup(rules);
            for (auto& [text, rule] : {std::pair{"Ask me", Rule::Ask}, {"Always allow", Rule::Always}, {"Never allow", Rule::Never}}) {
                auto* a = rules->addAction(text, this, [this, module, rule = rule] { c_->setTagRule(module, rule); reload(); });
                a->setCheckable(true);
                a->setActionGroup(group);
                a->setChecked(c_->tagRule(module) == rule);
            }
        }
        if (m.exec(list_->viewport()->mapToGlobal(at)) == gone && list_->itemAt(at) == i) removeIt(i);
    });
    connect(again, &QPushButton::clicked, c_, [this] { c_->examineComponents(); });
    connect(settings_, &QPushButton::clicked, this, [this] { if (const auto* i = list_->currentItem()) c_->openComponentSettings(i->data(0, kModule).toString()); });
    connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* i, int column) { // later, as the list is made anew then
        if (column == 0) QMetaObject::invokeMethod(this, [this, module = i->data(0, kModule).toString(), off = i->checkState(0) != Qt::Checked] { c_->setTurnedOff(module, off); }, Qt::QueuedConnection);
    });
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) { if (i->data(0, Qt::UserRole).toBool()) c_->openComponentSettings(i->data(0, kModule).toString()); });
    connect(list_, &QTreeWidget::currentItemChanged, remove, [this, remove](QTreeWidgetItem* i) { remove->setEnabled(i && !i->data(0, kStays).toBool()); settings_->setEnabled(i && i->data(0, Qt::UserRole).toBool()); explain(); });
    remove->setEnabled(false);
    settings_->setEnabled(false);
    connect(c_, &Controller::componentsChanged, this, &ComponentsPage::reload);
    reload();
}

void ComponentsPage::explain() {
    const auto* i = list_->currentItem();
    note_->setText(c_->examining() ? (components::usesWindows() ? "Looking at the components. Starting Wine for the first time takes a minute." : "Looking at the components.")
                   : i ? i->data(0, kDetails).toString()
                   : components::usesWindows() ? "Windows components run under Wine, in processes of their own. If one crashes, the player goes on. Those without a check mark are turned off, and nothing of them runs."
                       : "Components run in processes of their own. If one crashes, the player goes on. Those without a check mark are turned off, and nothing of them runs. This " APP_NAME " was built without Wine, so it uses only components for Linux.");
}
void ComponentsPage::reload() {
    const auto* before = list_->currentItem();
    const QString current = before ? before->text(0) : "", module = before ? before->data(0, kModule).toString() : "";
    QSignalBlocker quiet(list_); // what is set here is no wish of the user
    list_->clear();
    for (auto& o : c_->offers()) {
        QStringList what;
        for (auto& d : o.dsps) what.append("DSP: " + qt(d.name));
        for (auto& d : o.decoders) what.append("Decoder: " + qt(d));
        for (auto& v : o.viewers) what.append("Library viewer: " + qt(v));
        for (auto& v : o.visuals) what.append((v.visual ? "Visualization: " : "Panel: ") + qt(v.name));
        for (auto& c : o.commands) what.append("Command for tracks: " + qt(c.name));
        for (auto& c : o.main) what.append("Menu command: " + qt(c.menu.empty() ? "" : c.menu[0] + " > ") + qt(c.name));
        if (o.listens) what.append(c_->toldInBackground(o) ? "Is told what is played" : "Is told what is played only while it is open");
        if (const auto rule = c_->tagRule(qt(o.component.name)); rule != Controller::TagRule::Ask) what.append(rule == Controller::TagRule::Always ? "May change tags without asking" : "May not change tags");
        const bool off = c_->turnedOff(o.component);
        if (off) what = {"Turned off, so nothing of it runs. Its pages, panels, menus and DSPs come back with the check mark"};
        else if (!o.problem.empty()) what = {"Cannot be used: " + qt(o.problem).simplified()};
        else if (c_->rests(o.component)) what = {"Does nothing until its settings are applied for the first time"};
        else if (what.isEmpty()) what = {"Nothing that is supported (DSPs, decoders, library viewers, panels and commands for tracks are)"};
        QStringList files;
        for (auto& e : o.extensions) files.append(qt(e));
        const bool native = o.component.kind == components::Kind::Native;
        const QString kind = components::nameOf(o.component.kind), name = qt(o.component.name);
        auto versions = o.versions;
        if (versions.empty()) versions.push_back({}); // it does not say, or could not be asked
        for (auto& v : versions) {
            auto* i = new QTreeWidgetItem(list_, {(v.name.empty() ? name : qt(v.name).simplified()) + (native ? " (Native)" : "") + (off ? " (turned off)" : o.problem.empty() ? "" : " (cannot be used)"), qt(v.version).simplified(), name});
            i->setCheckState(0, off ? Qt::Unchecked : Qt::Checked);
            i->setData(0, Qt::UserRole, !o.settings.empty());
            i->setData(0, kModule, name);
            i->setData(0, kStays, o.component.included && !o.component.both);
            i->setData(0, kAbout, i->text(0) + (v.version.empty() ? "" : " " + i->text(1)) + "\n" + name + ", " + kind + "\n\n" + (v.about.empty() ? "The component says nothing about itself." : qt(v.about)) +
                (reportedToUs(o.component) ? "\n\nIf something does not work in this version without Wine, please report it to " APP_NAME " first, not to the author of the component:\n" + QString(kIssues) : ""));
            i->setData(0, kDetails, name + ", " + kind + ". " + what.join(", "));
            for (int k = 0; k < 3; ++k) i->setToolTip(k, (kind + "\n" + what.join("\n") + (files.isEmpty() ? "" : "\nFiles: " + files.join(", "))).toHtmlEscaped().replace("\n", "<br>"));
        }
    }
    const auto ours = [&](const std::string& name, const QString& about, const char* tip) { // grey, as they cannot be removed
        auto* i = new QTreeWidgetItem(list_, {shown(components::builtIn().component, name), APP_VERSION, APP_NAME});
        i->setDisabled(true);
        i->setCheckState(0, Qt::Checked);
        i->setData(0, kAbout, qt(name) + " " APP_VERSION "\nPart of " APP_NAME ", which is under the MIT license.\n\n" + about);
        for (int k = 0; k < 3; ++k) i->setToolTip(k, tip);
    };
    for (auto& d : components::builtIn().dsps) ours(d.name, qt(components::aboutBuiltIn(d.guid)), "Part of " APP_NAME ", without Wine. The page DSP Manager adds it");
    for (auto& d : native::decoders()) ours(d.name, qt(d.about), "Part of " APP_NAME ", without Wine. Used for its files unless a component is");
    quiet.unblock();
    if (!list_->currentItem()) emit list_->currentItemChanged(nullptr, nullptr); // for the buttons
    for (auto* i : list_->findItems(current, Qt::MatchExactly)) if (i->data(0, kModule) == module) list_->setCurrentItem(i);
    explain();
}

// Rows in an order that matters. A dragged one follows the mouse, and changes places with a neighbour as
// soon as it covers more than half of it. Not Qt's dragging, which goes by the cursor and not by what is seen.
class MovingList final : public QTreeWidget {
public:
    std::function<void()> moved; // after a row was dropped
    std::function<void()> back;  // to show the rows as they were
    MovingList() : floating_(new QLabel(viewport())) {
        setVerticalScrollMode(ScrollPerPixel);
        floating_->setObjectName("floating");
        floating_->setAttribute(Qt::WA_TransparentForMouseEvents);
        floating_->hide();
        scroll_.setInterval(30);
        connect(&scroll_, &QTimer::timeout, this, [this] {
            const int beyond = mouse_ < 0 ? mouse_ : std::max(0, mouse_ - viewport()->height());
            if (!beyond) return;
            verticalScrollBar()->setValue(verticalScrollBar()->value() + std::clamp(beyond / 2, -12, 12));
            place();
        });
    }
    void drop() { // where it is; nothing changes
        row_ = -1;
        dragging_ = false;
        scroll_.stop();
        floating_->hide();
        viewport()->update();
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        QTreeWidget::mousePressEvent(e);
        auto* i = itemAt(e->position().toPoint());
        row_ = e->button() == Qt::LeftButton && i ? indexOfTopLevelItem(i) : -1;
        if (row_ < 0) return;
        pressed_ = e->position().toPoint();
        within_ = pressed_.y() - visualItemRect(i).top();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!(e->buttons() & Qt::LeftButton)) { QTreeWidget::mouseMoveEvent(e); return; }
        if (row_ < 0) return;
        mouse_ = e->position().toPoint().y();
        if (!dragging_) {
            if ((e->position().toPoint() - pressed_).manhattanLength() < QApplication::startDragDistance()) return;
            const QRect r = rowRect(row_);
            floating_->setPixmap(viewport()->grab(r));
            floating_->resize(r.size());
            dragging_ = true;
            floating_->show();
            floating_->raise();
            scroll_.start();
        }
        place();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!dragging_) { row_ = -1; QTreeWidget::mouseReleaseEvent(e); return; }
        drop();
        if (moved) moved();
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (dragging_ && e->key() == Qt::Key_Escape) back(); // back to how it was
        else QTreeWidget::keyPressEvent(e);
    }
    void hideEvent(QHideEvent* e) override {
        if (dragging_) back();
        QTreeWidget::hideEvent(e);
    }
    void drawRow(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& index) const override {
        if (!dragging_ || index.row() != row_) QTreeWidget::drawRow(p, o, index); // else a gap, where it will go
    }

private:
    QRect rowRect(int row) const {
        const QRect r = visualItemRect(topLevelItem(row));
        return {0, r.top(), viewport()->width(), r.height()};
    }
    void place() {
        const int height = floating_->height(), last = topLevelItemCount() - 1;
        const int top = std::clamp(mouse_ - within_, rowRect(0).top(), rowRect(last).top()); // not beyond the rows
        floating_->move(0, top);
        const int before = row_;
        while (row_ > 0) { // how much of the row above is covered
            const QRect r = rowRect(row_ - 1);
            if (2 * (r.top() + r.height() - top) <= r.height()) break;
            swapWith(row_ - 1);
        }
        while (row_ < last) {
            const QRect r = rowRect(row_ + 1);
            if (2 * (top + height - r.top()) <= r.height()) break;
            swapWith(row_ + 1);
        }
        if (row_ != before) setCurrentItem(topLevelItem(row_));
        viewport()->update();
    }
    void swapWith(int row) {
        auto* other = takeTopLevelItem(row); // the neighbour moves, by one
        insertTopLevelItem(row_, other);
        row_ = row;
    }

    QLabel* floating_; // looks like the row that is dragged
    QTimer scroll_;
    int row_ = -1, within_ = 0, mouse_ = 0; // that was pressed or is dragged; where in it, and where the mouse is now
    QPoint pressed_;
    bool dragging_ = false;
};

// Decoding

// What a row holds
enum { kDecoderId = Qt::UserRole, kDecoderComponent };

DecodingPage::DecodingPage(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), list_(new MovingList) {
    list_->setObjectName("decoders");
    list_->setRootIsDecorated(false);
    list_->setHeaderHidden(true);
    list_->setAlternatingRowColors(true);
    list_->setColumnCount(2);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    auto* note = new QLabel("The first one that is on and knows a kind of file plays it. If it fails, the others may try. Drag items to change their precedence.");
    note->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(note);
    layout->addWidget(list_, 1);
    list_->moved = [this] {
        order_.clear();
        for (int i = 0; i < list_->topLevelItemCount(); ++i) order_.append(list_->topLevelItem(i)->data(0, kDecoderId).toString());
    };
    list_->back = [this] { show(); };
    connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* i) {
        const QString id = i->data(0, kDecoderId).toString();
        off_.removeAll(id);
        if (i->checkState(0) != Qt::Checked) off_.append(id);
    });
    connect(list_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* i, int column) { if (column == 1 && !i->text(1).isEmpty()) {
        const QString component = i->data(0, kDecoderComponent).toString();
        emit settingsWanted(component.isEmpty() ? i->data(0, kDecoderId).toString() : component);
    } });
    connect(c_, &Controller::componentsChanged, this, &DecodingPage::show);
    for (auto& d : c_->decoding()) { order_.append(d.id); if (!d.on) off_.append(d.id); }
    show();
}
void DecodingPage::reset() { order_.clear(); off_.clear(); show(); }
void DecodingPage::show() {
    const auto all = c_->decoding(order_, off_);
    const QSignalBlocker quiet(list_);
    list_->drop();
    list_->clear();
    for (auto& d : all) {
        auto* i = new QTreeWidgetItem(list_, {d.name, d.settings ? "configure" : ""});
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        i->setCheckState(0, d.on ? Qt::Checked : Qt::Unchecked);
        i->setData(0, kDecoderId, d.id);
        i->setData(0, kDecoderComponent, d.component);
        i->setForeground(1, palette().link());
        QStringList files;
        for (auto& e : d.extensions) files.append(qt(e));
        i->setToolTip(0, ((d.component.isEmpty() ? QString("Part of " APP_NAME) : "Component " + d.component) + "\nFiles: " + files.join(", ")).toHtmlEscaped().replace("\n", "<br>"));
    }
}
void DecodingPage::apply() { c_->setDecoding(order_, off_); }

DecoderOptionsPage::DecoderOptionsPage(const std::vector<audio::DecoderOption>& options, const Values& now, std::function<void(const Values&)> use) : use_(std::move(use)) {
    auto* layout = new QVBoxLayout(this);
    std::map<std::string, QVBoxLayout*> groups;
    for (auto& o : options) {
        auto*& in = groups[o.group];
        if (!in) {
            auto* group = new QGroupBox(o.group);
            in = new QVBoxLayout(group);
            layout->addWidget(group);
        }
        auto* box = new QCheckBox(o.name);
        box->setObjectName(QString("decoder_") + o.id);
        const auto value = now.find(o.id);
        box->setChecked(value == now.end() ? o.usual : value->second);
        auto* note = new QLabel(o.note);
        note->setWordWrap(true);
        in->addWidget(box);
        in->addWidget(note);
        boxes_.emplace_back(&o, box);
    }
    layout->addStretch(1);
}
void DecoderOptionsPage::reset() { for (auto& [o, box] : boxes_) box->setChecked(o->usual); }
void DecoderOptionsPage::apply() {
    Values now;
    for (auto& [o, box] : boxes_) now[o->id] = box->isChecked();
    use_(now);
}

// Library viewers

LibraryViewersPage::LibraryViewersPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), list_(new Steady<QTreeWidget>), activate_(new QPushButton("Activate")), add_(new QPushButton("Add to Media Library")), note_(new QLabel) {
    list_->setObjectName("library_viewers");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setHeaderLabels({"Library viewer", "Component"});
    list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    activate_->setObjectName("activate");
    add_->setObjectName("add_folder");
    note_->setWordWrap(true);
    note_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    note_->setMinimumHeight(fontMetrics().lineSpacing() * 3); // the longest text, so that nothing moves
    auto* row = new QHBoxLayout;
    row->addWidget(activate_);
    row->addWidget(add_);
    row->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Library viewers"));
    layout->addWidget(list_, 1);
    layout->addLayout(row);
    layout->addWidget(note_);
    const auto activate = [this] {
        const auto* i = list_->currentItem();
        if (!i) return;
        if (offer()) c_->openViewer(i->text(1), i->text(0));
        else emit albumListWanted();
    };
    connect(activate_, &QPushButton::clicked, this, activate);
    connect(list_, &QTreeWidget::itemDoubleClicked, this, activate);
    connect(add_, &QPushButton::clicked, this, [this] { if (const auto* o = offer()) emit folderWanted(qt(o->folder) + "server"); });
    connect(list_, &QTreeWidget::currentItemChanged, this, &LibraryViewersPage::choose);
    connect(c_, &Controller::componentsChanged, this, &LibraryViewersPage::reload);
    reload();
}
const components::Offer* LibraryViewersPage::offer() const {
    const auto* i = list_->currentItem();
    if (i) for (auto& o : c_->offers()) if (qt(o.component.name) == i->text(1)) return &o;
    return nullptr;
}
void LibraryViewersPage::reload() {
    const auto* before = list_->currentItem();
    const QString name = before ? before->text(0) : "", component = before ? before->text(1) : "";
    list_->clear();
    list_->setCurrentItem(new QTreeWidgetItem(list_, {"Album List", ""}));
    for (auto& o : c_->offers())
        for (auto& v : o.viewers) {
            auto* i = new QTreeWidgetItem(list_, {qt(v), qt(o.component.name)});
            if (i->text(0) == name && i->text(1) == component) list_->setCurrentItem(i);
        }
    choose();
}
void LibraryViewersPage::choose() {
    const auto* o = offer();
    activate_->setEnabled(list_->currentItem());
    add_->setVisible(o && !o->folder.empty());
    note_->setText(!o ? "Activate opens a window with the viewer. Those of components are also in the Library menu."
        : o->folder.empty() ? "Activate opens the component's own window."
                            : "Activate opens the component's own window. Add to Media Library puts what it reaches, such as the music of a server, among your music folders, so that Album List and the search find it too.");
}

// DSPs


DspPage::DspPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), active_(new MovingList), available_(new QTreeWidget), presets_(new QComboBox), save_(new QPushButton("Save")), remove_(new QPushButton("Delete")), note_(new QLabel), before_(Controller::writeDsps(c_->dsps())) {
    active_->setObjectName("active_dsps"); // in the order audio goes through them
    active_->moved = [this] {
        std::vector<components::Dsp> now;
        bool other = false;
        for (int i = 0; i < active_->topLevelItemCount(); ++i) {
            const size_t n = active_->topLevelItem(i)->data(0, Qt::UserRole).toUInt();
            now.push_back(c_->dsps().at(n));
            other = other || n != size_t(i);
        }
        if (other) change(std::move(now)); // which makes the rows anew
    };
    active_->back = [this] { reload(); };
    available_->setObjectName("available_dsps");
    for (QTreeWidget* list : {static_cast<QTreeWidget*>(active_), available_}) {
        list->setRootIsDecorated(false);
        list->setHeaderHidden(true);
        list->setAlternatingRowColors(true);
        list->setColumnCount(list == active_ ? 3 : 2);
        list->header()->setStretchLastSection(false);
        list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
        list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    }
    auto* load = new QPushButton("Load");
    presets_->setObjectName("dsp_presets");
    presets_->setInsertPolicy(QComboBox::NoInsert);
    presets_->setEditable(true);
    presets_->lineEdit()->setPlaceholderText("name");
    auto* layout = new QGridLayout(this);
    layout->addWidget(new BypassNote(c_, "DSPs are not used"), 5, 0, 1, 2);
    layout->addWidget(new QLabel("Active DSPs"), 0, 0);
    layout->addWidget(new QLabel("Available DSPs"), 0, 1);
    layout->addWidget(active_, 1, 0);
    layout->addWidget(available_, 1, 1);
    layout->addWidget(note_, 2, 0, 1, 2);
    layout->addWidget(new QLabel("DSP chain presets"), 3, 0, 1, 2);
    auto* row = new QHBoxLayout;
    row->addWidget(presets_, 1);
    for (auto* b : {load, save_, remove_}) row->addWidget(b);
    layout->addLayout(row, 4, 0, 1, 2);
    layout->setRowStretch(1, 1);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    note_->setWordWrap(true);

    connect(active_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* i, int column) {
        const size_t n = i->data(0, Qt::UserRole).toUInt();
        if (column == 1 && !i->text(1).isEmpty()) ui::configureDsp(c_, n, this);
        if (column == 2) { auto now = c_->dsps(); now.erase(now.begin() + long(n)); change(std::move(now)); }
    });
    connect(active_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i, int column) { if (column == 0 && !i->text(1).isEmpty()) ui::configureDsp(c_, i->data(0, Qt::UserRole).toUInt(), this); });
    connect(active_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* i, int column) {
        if (column) return;
        QMetaObject::invokeMethod(this, [this, n = i->data(0, Qt::UserRole).toUInt(), off = i->checkState(0) != Qt::Checked] { // later, as this makes the rows anew
            auto now = c_->dsps();
            if (n >= now.size() || now[n].off == off) return;
            now[n].off = off;
            change(std::move(now));
            active_->setCurrentItem(active_->topLevelItem(int(n))); // for the keyboard
        }, Qt::QueuedConnection);
    });
    const auto add = [this](QTreeWidgetItem* i) {
        const auto o = c_->dspOffers();
        const size_t component = i->data(0, Qt::UserRole).toUInt(), n = i->data(0, Qt::UserRole + 1).toUInt();
        if (component >= o.size() || n >= o[component].dsps.size()) return;
        auto now = c_->dsps();
        const auto& d = o[component].dsps[n];
        now.push_back({o[component].component, d.guid, d.name, d.hasConfig, d.defaultPreset});
        change(std::move(now));
    };
    connect(available_, &QTreeWidget::itemClicked, this, [add](QTreeWidgetItem* i, int column) { if (column == 1) add(i); });
    connect(available_, &QTreeWidget::itemDoubleClicked, this, [add](QTreeWidgetItem* i, int column) { if (column == 0) add(i); });
    connect(c_, &Controller::componentsChanged, this, &DspPage::reload);
    connect(c_, &Controller::dspsChanged, this, &DspPage::reload);
    connect(c_, &Controller::message, note_, &QLabel::setText); // such as why a window did not open

    connect(c_, &Controller::dspPresetChanged, this, &DspPage::showPreset);
    connect(c_, &Controller::dspPresetsChanged, this, &DspPage::showPreset);
    connect(c_, &Controller::dspPresetChosen, this, &DspPage::keep); // elsewhere, such as in the toolbar, which Cancel does not take back

    connect(load, &QPushButton::clicked, this, [this] { if (const auto all = c_->dspPresets(); all.contains(presets_->currentText())) change(c_->readDsps(all[presets_->currentText()].toArray())); });
    connect(save_, &QPushButton::clicked, this, [this] { if (const QString name = presets_->currentText().trimmed(); !name.isEmpty()) c_->storeDspPreset(name); });
    connect(remove_, &QPushButton::clicked, this, [this] {
        const QString name = presets_->currentText();
        if (!c_->dspPresets().contains(name)) return;
        presets_->clearEditText();
        c_->removeDspPreset(name);
    });
    connect(presets_, &QComboBox::editTextChanged, this, [this](const QString& name) { // that one is always there
        const bool fixed = name.trimmed() == Controller::kNoDsps && c_->dspPresets()[Controller::kNoDsps].toArray().isEmpty();
        for (auto* b : {save_, remove_}) { b->setEnabled(!fixed); b->setToolTip(fixed ? "\"Off\" is always there, without DSPs" : ""); }
    });
    reload();
}

void DspPage::showPreset() {
    const QString name = c_->dspPresetNow(), typed = presets_->currentText(); // a chain that is no preset leaves the name, to save it again
    if (const auto names = c_->dspPresetNames(); presets_->count() != names.size() || std::any_of(names.begin(), names.end(), [&](auto& n) { return presets_->findText(n, Qt::MatchExactly | Qt::MatchCaseSensitive) < 0; })) {
        const QSignalBlocker quiet(presets_);
        presets_->clear();
        presets_->addItems(names);
    }
    const QString now = name.isEmpty() ? typed : name;
    presets_->setCurrentIndex(presets_->findText(now, Qt::MatchExactly | Qt::MatchCaseSensitive));
    presets_->setEditText(now);
    emit presets_->editTextChanged(now); // also where only what is stored has changed
}
void DspPage::reload() {
    showPreset();
    const QSignalBlocker quiet(active_);
    active_->drop();
    active_->clear();
    for (size_t n = 0; n < c_->dsps().size(); ++n) {
        const auto& d = c_->dsps()[n];
        const bool usable = !d.component.path.empty();
        auto* i = new QTreeWidgetItem(active_, {shown(d.component, d.name) + (usable ? "" : c_->turnedOff(d.component) ? " (turned off)" : " (not installed)"), usable && d.hasConfig ? "…" : "", "✕"});
        i->setData(0, Qt::UserRole, uint(n));
        i->setFlags(i->flags() & ~Qt::ItemIsDropEnabled); // between rows only
        i->setCheckState(0, d.off ? Qt::Unchecked : Qt::Checked);
        if (d.off) i->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
        i->setToolTip(0, d.off ? "Off: sound passes it by" : "");
        i->setToolTip(1, "Configure");
        i->setToolTip(2, "Remove");
    }
    available_->clear();
    const auto offers = c_->dspOffers();
    for (size_t component = 0; component < offers.size(); ++component)
        for (size_t n = 0; n < offers[component].dsps.size(); ++n) {
            auto* i = new QTreeWidgetItem(available_, {shown(offers[component].component, offers[component].dsps[n].name), "+"});
            i->setData(0, Qt::UserRole, uint(component));
            i->setData(0, Qt::UserRole + 1, uint(n));
            i->setToolTip(0, qt(offers[component].component.name));
            i->setToolTip(1, "Add");
        }
    available_->sortItems(0, Qt::AscendingOrder);
    note_->setText(QString("Changes are heard at once. Drag to change the order.") + (offers.size() > 1 ? "" : " Components, which have a page of their own here, can bring more DSPs."));
}
void DspPage::change(std::vector<components::Dsp> dsps) { c_->setDsps(std::move(dsps)); }
void DspPage::keep() { before_ = Controller::writeDsps(c_->dsps()); }
void DspPage::revert() { if (Controller::writeDsps(c_->dsps()) != before_) c_->setDsps(c_->readDsps(before_)); } // also what their own windows changed

} // namespace lv::ui
