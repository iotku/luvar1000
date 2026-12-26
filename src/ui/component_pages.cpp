#include "component_pages.h"
#include "equalizer_window.h"
#include "steady.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDropEvent>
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
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace lv::ui {

constexpr int kModule = Qt::UserRole + 1, kDetails = Qt::UserRole + 2, kAbout = Qt::UserRole + 3; // of the list of components
static QString shown(const components::Component& component, const std::string& dsp) { return qt(dsp) + (components::isBuiltIn(component) ? " (Native)" : ""); }

// Components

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
        c_->installComponents(QFileDialog::getOpenFileNames(this, "Install components", {}, "Components (*.fb2k-component *.zip *.dll);;All files (*)"));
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
        const QString name = i->text(0), about = i->data(0, kAbout).toString();
        QMenu m;
        m.addAction("About", this, [=, this] { showAbout(this, "About " + name, about); });
        QAction* gone = m.addAction("Remove");
        gone->setEnabled(!i->isDisabled());
        if (m.exec(list_->viewport()->mapToGlobal(at)) == gone && list_->itemAt(at) == i) removeIt(i);
    });
    connect(again, &QPushButton::clicked, c_, [this] { c_->examineComponents(); });
    connect(settings_, &QPushButton::clicked, this, [this] { if (const auto* i = list_->currentItem()) c_->openComponentSettings(i->data(0, kModule).toString()); });
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) { if (i->data(0, Qt::UserRole).toBool()) c_->openComponentSettings(i->data(0, kModule).toString()); });
    connect(list_, &QTreeWidget::currentItemChanged, remove, [this, remove](QTreeWidgetItem* i) { remove->setEnabled(i); settings_->setEnabled(i && i->data(0, Qt::UserRole).toBool()); explain(); });
    remove->setEnabled(false);
    settings_->setEnabled(false);
    connect(c_, &Controller::componentsChanged, this, &ComponentsPage::reload);
    reload();
}

void ComponentsPage::explain() {
    const auto* i = list_->currentItem();
    note_->setText(c_->examining() ? "Starting Wine to look at the components. The first time takes a minute."
                   : i ? i->data(0, kDetails).toString()
                       : "Windows components run under Wine, in processes of their own. If one crashes, the player goes on.");
}
void ComponentsPage::reload() {
    const auto* before = list_->currentItem();
    const QString current = before ? before->text(0) : "", module = before ? before->data(0, kModule).toString() : "";
    list_->clear();
    for (auto& o : c_->offers()) {
        QStringList what;
        for (auto& d : o.dsps) what.append("DSP: " + qt(d.name));
        for (auto& d : o.decoders) what.append("Decoder: " + qt(d));
        for (auto& v : o.viewers) what.append("Library viewer: " + qt(v));
        if (o.listens) what.append("Is told what is played");
        if (!o.problem.empty()) what = {"Cannot be used: " + qt(o.problem).simplified()};
        else if (what.isEmpty()) what = {"Nothing that is supported (DSPs, decoders and library viewers are)"};
        QStringList files;
        for (auto& e : o.extensions) files.append(qt(e));
        const QString kind = o.component.wide ? "64-bit" : "32-bit", name = qt(o.component.name);
        auto versions = o.versions;
        if (versions.empty()) versions.push_back({}); // it does not say, or could not be asked
        for (auto& v : versions) {
            auto* i = new QTreeWidgetItem(list_, {(v.name.empty() ? name : qt(v.name).simplified()) + (o.problem.empty() ? "" : " (cannot be used)"), qt(v.version).simplified(), name});
            i->setData(0, Qt::UserRole, !o.settings.empty());
            i->setData(0, kModule, name);
            i->setData(0, kAbout, i->text(0) + (v.version.empty() ? "" : " " + i->text(1)) + "\n" + name + ", " + kind + "\n\n" + (v.about.empty() ? "The component says nothing about itself." : qt(v.about)));
            i->setData(0, kDetails, name + ", " + kind + ". " + what.join(", "));
            for (int k = 0; k < 3; ++k) i->setToolTip(k, (kind + "\n" + what.join("\n") + (files.isEmpty() ? "" : "\nFiles: " + files.join(", "))).toHtmlEscaped().replace("\n", "<br>"));
        }
    }
    for (auto& d : components::builtIn().dsps) { // grey, as they cannot be removed
        auto* i = new QTreeWidgetItem(list_, {shown(components::builtIn().component, d.name), APP_VERSION, APP_NAME});
        i->setDisabled(true);
        i->setData(0, kAbout, qt(d.name) + " " APP_VERSION "\nPart of " APP_NAME ", which is under the MIT license.\n\n"
                              + (d.guid == components::resampler().guid ? "Converts sample rates with libsoxr, the SoX Resampler library, by Rob Sykes. License: LGPL 2.1 or later.\nhttps://sourceforge.net/projects/soxr/"
                                                                       : "An 18-band graphic equalizer without delay. It uses no other library."));
        for (int k = 0; k < 3; ++k) i->setToolTip(k, "Part of " APP_NAME ", without Wine. The page DSP Manager adds it");
    }
    for (auto* i : list_->findItems(current, Qt::MatchExactly)) if (i->data(0, kModule) == module) list_->setCurrentItem(i);
    explain();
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

// Rows in the order audio goes through them. Dragging changes it.
class DspPage::ActiveList : public QTreeWidget {
public:
    explicit ActiveList(DspPage* page) : page_(page) {
        setDragDropMode(InternalMove);
        setDefaultDropAction(Qt::MoveAction);
    }

protected:
    void dropEvent(QDropEvent* e) override {
        QTreeWidget::dropEvent(e);
        std::vector<components::Dsp> now;
        for (int i = 0; i < topLevelItemCount(); ++i) now.push_back(page_->c_->dsps()[topLevelItem(i)->data(0, Qt::UserRole).toUInt()]);
        // After the drop has finished, as this rebuilds the list
        if (now.size() == page_->c_->dsps().size()) QMetaObject::invokeMethod(page_, [page = page_, now] { page->change(now); }, Qt::QueuedConnection);
        else QMetaObject::invokeMethod(page_, [page = page_] { page->reload(); }, Qt::QueuedConnection);
    }

private:
    DspPage* page_;
};

DspPage::DspPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), active_(new ActiveList(this)), available_(new QTreeWidget), presets_(new QComboBox), note_(new QLabel), before_(Controller::writeDsps(c_->dsps())) {
    active_->setObjectName("active_dsps");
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
    auto *load = new QPushButton("Load"), *save = new QPushButton("Save"), *remove = new QPushButton("Delete");
    presets_->setEditable(true);
    presets_->lineEdit()->setPlaceholderText("name");
    auto* layout = new QGridLayout(this);
    layout->addWidget(new QLabel("Active DSPs"), 0, 0);
    layout->addWidget(new QLabel("Available DSPs"), 0, 1);
    layout->addWidget(active_, 1, 0);
    layout->addWidget(available_, 1, 1);
    layout->addWidget(note_, 2, 0, 1, 2);
    layout->addWidget(new QLabel("DSP chain presets"), 3, 0, 1, 2);
    auto* row = new QHBoxLayout;
    row->addWidget(presets_, 1);
    for (auto* b : {load, save, remove}) row->addWidget(b);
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

    const auto all = [this] { return QJsonDocument::fromJson(c_->settings().value("dsp_presets").toByteArray()).object(); };
    const auto store = [this](const QJsonObject& o) { c_->settings().setValue("dsp_presets", QJsonDocument(o).toJson(QJsonDocument::Compact)); };
    presets_->addItems(all().keys());
    presets_->setCurrentIndex(-1);
    connect(load, &QPushButton::clicked, this, [this, all] { if (const auto o = all(); o.contains(presets_->currentText())) change(c_->readDsps(o[presets_->currentText()].toArray())); });
    connect(save, &QPushButton::clicked, this, [this, all, store] {
        const QString name = presets_->currentText().trimmed();
        if (name.isEmpty()) return;
        auto o = all();
        o[name] = Controller::writeDsps(c_->dsps());
        store(o);
        if (presets_->findText(name) < 0) presets_->addItem(name);
        presets_->setCurrentText(name);
    });
    connect(remove, &QPushButton::clicked, this, [this, all, store] {
        const QString name = presets_->currentText();
        auto o = all();
        if (!o.contains(name)) return;
        o.remove(name);
        store(o);
        presets_->removeItem(presets_->findText(name));
        presets_->setCurrentIndex(-1);
    });
    reload();
}

void DspPage::reload() {
    active_->clear();
    for (size_t n = 0; n < c_->dsps().size(); ++n) {
        const auto& d = c_->dsps()[n];
        const bool usable = !d.component.path.empty();
        auto* i = new QTreeWidgetItem(active_, {shown(d.component, d.name) + (usable ? "" : " (not installed)"), usable && d.hasConfig ? "…" : "", "✕"});
        i->setData(0, Qt::UserRole, uint(n));
        i->setFlags(i->flags() & ~Qt::ItemIsDropEnabled); // between rows only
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
    note_->setText(offers.size() > 1 ? "Changes are heard at once. Drag to change the order." : "Changes are heard at once. Components, which have a page of their own here, can bring more DSPs.");
}
void DspPage::change(std::vector<components::Dsp> dsps) { c_->setDsps(std::move(dsps)); }
void DspPage::keep() { before_ = Controller::writeDsps(c_->dsps()); }
void DspPage::revert() { if (Controller::writeDsps(c_->dsps()) != before_) c_->setDsps(c_->readDsps(before_)); } // also what their own windows changed

} // namespace lv::ui
