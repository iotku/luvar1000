#include "dialogs.h"
#include "columns/interface.h"
#include "advanced.h"
#include "component_pages.h"
#include "context_menu.h"
#include "layout.h"
#include "notifications.h"
#include "look.h"
#include "playlist_view.h"
#include "global_keys.h"
#include "shortcuts.h"
#include "steady.h"
#include "tray.h"
#include "places.h"
#include "preference_pages.h"

#include <QThreadPool>
#include <QPointer>
#include <QUrl>
#include <QFile>
#include <QDesktopServices>
#include <QTextBrowser>
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QPainter>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFontDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QImageReader>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <set>

namespace lv::ui {

// A window with one of our documents, beside that window; one of each is enough
static void showDocument(QWidget* window, const QString& name) {
    static std::map<QString, QPointer<QDialog>> all;
    auto& open = all[name];
    window = window->window();
    if (open && open->parentWidget() != window) delete open; // it could be behind one that blocks it
    if (!open) {
        open = new QDialog(window);
        open->setAttribute(Qt::WA_DeleteOnClose);
        open->setObjectName(name == "query" ? "query_help" : "format_help");
        open->setWindowTitle(name == "query" ? "Search query syntax" : "Title formatting");
        open->resize(760, 620);
        QFile file(":/" + name + ".md");
        QString text;
        if (file.open(QIODevice::ReadOnly)) text = QString::fromUtf8(file.readAll());
        auto* view = new QTextBrowser;
        view->setOpenLinks(false); // only these two are here, the others are on the web
        QObject::connect(view, &QTextBrowser::anchorClicked, view, [window = QPointer(window)](const QUrl& to) {
            for (const char* here : {"titleformat", "query"}) if (window && to.path() == QString(here) + ".md") return showDocument(window, here);
            QDesktopServices::openUrl(QUrl("https://github.com/iotku/luvar1000/blob/main/docs/").resolved(to));
        });
        view->setMarkdown(text);
        (new QVBoxLayout(open))->addWidget(view);
    }
    open->show();
    open->raise();
    open->activateWindow();
}
void showFormatHelp(QWidget* window) { showDocument(window, "titleformat"); }
void showQueryHelp(QWidget* window) { showDocument(window, "query"); }

// Search

SearchDialog::SearchDialog(Controller* controller, bool playlist, QWidget* parent) : QDialog(parent), view_(new SearchView(controller, playlist)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("search");
    setWindowTitle(playlist ? "Search playlist" : "Search library");
    resize(760, 480);
    (new QVBoxLayout(this))->addWidget(view_);
    view_->setFocus();
}
void SearchDialog::search(const QString& query) { view_->setQuery(query); }

SearchView::SearchView(Controller* controller, bool playlist, QWidget* parent)
    : QWidget(parent), c_(controller), playlist_(playlist), query_(new QLineEdit), note_(new QLabel), results_(new TrackView(controller, false)) {
    setObjectName("search_view");
    setFocusProxy(query_);
    query_->setPlaceholderText("Words, or a query such as: artist HAS bach AND date AFTER 1990");
    query_->setClearButtonEnabled(true);
    connect(query_->addAction(helpIcon(), QLineEdit::TrailingPosition), &QAction::triggered, this, [this] { showQueryHelp(this); });
    auto* row = new QHBoxLayout;
    row->addWidget(note_, 1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(query_);
    layout->addWidget(results_, 1);
    layout->addLayout(row);
    if (playlist) {
        auto* select = new QPushButton("Remove from playlist");
        connect(select, &QPushButton::clicked, this, [this] {
            std::vector<size_t> rows;
            for (const size_t r : results_->selection()) if (r < rows_.size()) rows.push_back(rows_[r]);
            if (c_->lists().erase(c_->active(), rows)) { c_->edited(); search(); }
        });
        row->addWidget(select);
    } else {
        auto* autoplaylist = new QPushButton("Create autoplaylist");
        connect(autoplaylist, &QPushButton::clicked, this, [this] {
            const uint64_t list = c_->lists().create(std8(query_->text()));
            try {
                c_->lists().setQuery(list, std8(query_->text()), core::Query(std8(query_->text())).sorted());
            } catch (const std::exception& e) {
                c_->lists().remove(list);
                note_->setText(qt(e.what()));
                return;
            }
            c_->lists().refresh(c_->library().tracks(), int64_t(time(nullptr)));
            c_->edited();
            c_->setActive(list);
        });
        row->addWidget(autoplaylist);
    }
    auto* wait = new QTimer(this);
    wait->setSingleShot(true);
    wait->setInterval(150);
    connect(query_, &QLineEdit::textChanged, wait, qOverload<>(&QTimer::start));
    connect(wait, &QTimer::timeout, this, &SearchView::search);
    // What was found belongs to the library as it was, and would keep all of that in memory
    if (!playlist) for (auto signal : {&Controller::libraryChanged, &Controller::libraryGrew})
        connect(c_, signal, wait, [this, wait] { if (!query_->text().isEmpty() && !wait->isActive()) wait->start(); });
}

void SearchView::setQuery(const QString& query) { query_->setText(query); }
void SearchView::search() {
    std::vector<core::Item> items;
    rows_.clear();
    try {
        const core::Query query(std8(query_->text()));
        const int64_t now = int64_t(time(nullptr));
        if (playlist_) {
            const core::Playlist* p = c_->lists().find(c_->active());
            std::vector<core::Track> tracks;
            for (auto& i : p->items) tracks.push_back(*i.track);
            rows_ = query.select(tracks, now);
            for (const size_t i : rows_) items.push_back(p->items[i]);
        } else {
            const auto tracks = c_->library().tracks();
            for (const size_t i : query.select(*tracks, now)) items.push_back({i + 1, {tracks, &(*tracks)[i]}});
        }
        note_->setText(query_->text().isEmpty() ? "" : QString("%1 tracks").arg(items.size()));
    } catch (const core::QueryError& e) { note_->setText(qt(e.what())); }
    results_->model()->setItems(std::move(items), 0);
}

// Quick setup

QuickSetup::QuickSetup(Controller* c, LayoutView* view, QWidget* parent) : QDialog(parent) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("quick_setup");
    setWindowTitle("Quick setup");
    auto *layouts = new QListWidget, *colours = new QListWidget, *styles = new QListWidget;
    styles->setObjectName("styles");
    for (auto& s : playlistStyles()) styles->addItem(s.name);
    layouts->setObjectName("layouts");
    colours->setObjectName("colours");
    for (auto& p : presets()) layouts->addItem(p.name);
    const QStringList names{"", "light", "dark"};
    colours->addItems({"System", "Light", "Dark"});
    const Look before = loadLook(c->settings());
    if (!before.colours.isEmpty()) colours->addItem("Your current colours");
    colours->setCurrentRow(before.colours.isEmpty() ? std::max(0, int(names.indexOf(before.theme))) : int(names.size()));
    const auto chosen = [=] { const int i = colours->currentRow(); return i >= 0 && i < names.size() ? Look{names[i], {}, before.fonts} : before; };
    auto* row = new QHBoxLayout;
    auto *left = new QVBoxLayout, *right = new QVBoxLayout;
    row->addLayout(left, 3);
    row->addLayout(right, 2);
    for (auto& [title, list] : std::initializer_list<std::pair<const char*, QListWidget*>>{{"Main layout", layouts}, {"Colours", colours}, {"Playlist layout", styles}}) {
        auto* column = list == layouts ? left : right;
        column->addWidget(new QLabel(title));
        column->addWidget(list, list == styles ? 3 : 2);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* all = new QVBoxLayout(this);
    all->addLayout(row);
    all->addWidget(buttons);
    resize(600, 330);
    // What there is now is chosen, and stays until something else is. Without a choice, a list would take its first entry
    // as soon as it has the focus. Coming back to it brings back its sizes, too
    const QJsonObject old = view->layout();
    const std::vector<Column> columns = loadColumns(c->settings());
    const QString group = c->settings().value("playlist_group").toString();
    const auto choose = [](QListWidget* list, int which, const char* own) {
        if (which == list->count()) list->addItem(own);
        list->setCurrentRow(which);
        return which;
    };
    const int layout = choose(layouts, int(std::find_if(presets().begin(), presets().end(), [&](auto& p) { return sameLayout(p.layout, old); }) - presets().begin()), "Your current layout");
    const int style = choose(styles, int(std::find_if(playlistStyles().begin(), playlistStyles().end(), [&](auto& s) {
        return s.group == group && std::equal(s.columns.begin(), s.columns.end(), columns.begin(), columns.end(), [](auto& a, auto& b) { return a.title == b.title && a.format == b.format; });
    }) - playlistStyles().begin()), "Your current playlist layout");
    connect(layouts, &QListWidget::currentRowChanged, view, [=](int i) { if (i >= 0) view->setLayout(i == layout ? old : presets()[size_t(i)].layout); });
    connect(colours, &QListWidget::currentRowChanged, this, [chosen] { applyLook(chosen()); });
    const auto keepStyle = [c, columns, group, cover = c->settings().value("playlist_cover")] {
        if (cover.isValid()) c->settings().setValue("playlist_cover", cover);
        else c->settings().remove("playlist_cover");
        setPlaylistStyle(c, columns, group);
    };
    connect(styles, &QListWidget::currentRowChanged, c, [=](int i) {
        if (i == style) keepStyle();
        else if (i >= 0) setPlaylistStyle(c, playlistStyles()[size_t(i)]);
    });
    connect(buttons, &QDialogButtonBox::accepted, this, [this, c, chosen] { saveLook(c->settings(), chosen()); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::rejected, view, [=] {
        if (styles->currentRow() != style) keepStyle();
        if (layouts->currentRow() != layout) view->setLayout(old);
        applyLook(before);
    });
}

// Help with searches

QIcon helpIcon() {
    QPixmap picture(48, 48);
    picture.fill(Qt::transparent);
    QPainter p(&picture);
    QFont f = QApplication::font();
    f.setPixelSize(38);
    p.setFont(f);
    p.setPen(QColor(128, 128, 128)); // on light and dark
    p.drawText(picture.rect(), Qt::AlignCenter, "?");
    p.end();
    return QIcon(picture);
}

// Preferences

// What an item of the tree holds, beside the number of its page
enum { kAdded = Qt::UserRole + 1, // shown for a component
       kComponent, kPage };       // whose settings it opens, and where

PreferencesDialog::PreferencesDialog(Controller* controller, QWidget* parent) : QDialog(parent), c_(controller), pages_(new QTreeWidget), stack_(new QStackedWidget), componentPage_(new ComponentPage(controller)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("preferences");
    setWindowTitle("Preferences");
    resize(960, 620);
    pages_->setHeaderHidden(true);
    pages_->setFixedWidth(270);
    const auto add = [this](const QString& name, QWidget* page, QTreeWidgetItem* parent = nullptr) {
        auto* item = parent ? new QTreeWidgetItem(parent, {name}) : new QTreeWidgetItem(pages_, {name});
        item->setData(0, Qt::UserRole, stack_->addWidget(page));
        return item;
    };
    add("Components", new ComponentsPage(c_));
    auto* display = add("Display", displayPage());
    auto* context = new ContextMenuPage(c_);
    add("Context Menu", context, display);
    const auto known = [this](auto* p) { apply_.push_back([p] { p->apply(); }); reset_[p] = [p] { p->reset(); }; };
    known(context);
    auto* standard = add(columns::active(c_->settings()) ? "Columns User Interface" : "Default User Interface", standardPage(), display);
    add("Background and Notifications", backgroundPage(), standard);
    add("Colours and fonts", lookPage(), standard);
    auto* playlist = new PlaylistViewPage(c_);
    add("Playlist View", playlist, standard);
    known(playlist);
    auto* keys = new ShortcutsPage(c_, parent ? parent : this, parent ? parent->findChild<GlobalKeys*>() : nullptr);
    add("Keyboard Shortcuts", keys);
    known(keys);
    auto* library = add("Media Library", libraryPage());
    for (auto& [name, kind] : {std::pair{"Album List", LibraryViewPage::Kind::AlbumList}, {"Facets", LibraryViewPage::Kind::Facets}}) {
        auto* view = new LibraryViewPage(c_, kind);
        add(name, view, library);
        known(view);
    }
    auto* viewers = new LibraryViewersPage(c_);
    add("Library viewers", viewers, library);
    connect(viewers, &LibraryViewersPage::albumListWanted, this, &PreferencesDialog::albumListWanted);
    connect(viewers, &LibraryViewersPage::folderWanted, this, [this](const QString& address) {
        auto* folders = stack_->findChild<QListWidget*>("folders");
        const QString scheme = address.left(address.indexOf("://") + 3);
        if (folders->findItems(scheme, Qt::MatchStartsWith).isEmpty()) folders->addItem(address);
        folders->clearSelection();
        folders->setCurrentItem(folders->findItems(scheme, Qt::MatchStartsWith)[0]);
        showPage("Media Library");
    });
    add("Saved Passwords", new SavedPasswordsPage(c_), add("Networking", networkPage()));
    auto* playback = add("Playback", playbackPage());
    auto* decoding = new DecodingPage(c_); // the pages of decoders go below it
    auto* decoders = add("Decoding", decoding, playback);
    known(decoding);
    DecoderOptionsPage::Values told;
    for (auto& o : audio::ffmpegOptions()) told[o.id] = c_->ffmpegOption(o);
    auto* ffmpeg = new DecoderOptionsPage(audio::ffmpegOptions(), told, [this](auto& now) { c_->setFfmpegOptions(now); });
    add("FFmpeg", ffmpeg, decoders);
    known(ffmpeg);
    connect(decoding, &DecodingPage::settingsWanted, this, [this](const QString& component) {
        if (component.startsWith("ffmpeg:")) return showPage("FFmpeg");
        for (QTreeWidgetItemIterator i(pages_); *i; ++i) if ((*i)->data(0, kComponent).toString() == component) return pages_->setCurrentItem(*i);
        c_->openComponentSettings(component);
    });
    auto* dsp = new DspPage(c_);
    add("DSP Manager", dsp, playback);
    connect(this, &QDialog::rejected, dsp, &DspPage::revert);
    reset_[dsp] = [dsp] { dsp->reset(); };
    std::vector<audio::Device> found;
    try { found = c_->devices(audio::listDevices()); } catch (const std::exception&) {}
    found_ = found;
    auto* devices = devices_ = new DevicesPage(c_, found);
    known(devices);
    add("Devices", devices, add("Output", outputPage(found, devices), playback));
    apply_.push_back([dsp] { dsp->keep(); }); // with those that came with the device
    auto* shell = new ShellPage(c_);
    add("Shell Integration", shell);
    known(shell);
    auto* advanced = new AdvancedPage(c_);
    add("Advanced", advanced); // last, see showComponentPages()
    known(advanced);
    stack_->addWidget(componentPage_);
    apply_.push_back([this] { componentPage_->apply(); });
    reset_[componentPage_] = [this] { componentPage_->reset(); };
    branch_ = new QLabel("Its pages are below it.");
    branch_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    stack_->addWidget(branch_);
    showComponentPages();
    connect(pages_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) {
        if (!i) return;
        if (const QString component = i->data(0, kComponent).toString(); !component.isEmpty()) componentPage_->show(component, i->data(0, kPage).toUInt());
        stack_->setCurrentIndex(i->data(0, Qt::UserRole).toInt());
    });
    connect(c_, &Controller::componentsChanged, this, &PreferencesDialog::showComponentPages);
    connect(&look_, &QTimer::timeout, this, &PreferencesDialog::lookForDevices);
    auto *all = new QPushButton("Reset all"), *one = new QPushButton("Reset page");
    all->setObjectName("reset_all");
    one->setObjectName("reset_page");
    one->setToolTip("Back to how this page was at first. It counts once you press Apply or OK");
    connect(all, &QPushButton::clicked, this, &PreferencesDialog::resetAll);
    connect(one, &QPushButton::clicked, this, [this] { if (const auto r = reset_.find(stack_->currentWidget()); r != reset_.end()) r->second(); });
    const auto usable = [this, one] { one->setEnabled(reset_.count(stack_->currentWidget())); };
    connect(stack_, &QStackedWidget::currentChanged, this, usable);
    usable();
    pages_->setCurrentItem(pages_->topLevelItem(0));
    const auto apply = [this] { for (auto& f : apply_) f(); emit displayChanged(); emit interfaceWanted(findChild<QRadioButton*>("interface_columns")->isChecked()); };
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, apply] { apply(); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, apply);
    auto* row = new QHBoxLayout;
    row->addWidget(pages_);
    row->addWidget(stack_, 1);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(row, 1);
    auto* bottom = new QHBoxLayout;
    for (auto* b : {all, one}) { b->setAutoDefault(false); bottom->addWidget(b); }
    bottom->addWidget(buttons, 1);
    layout->addLayout(bottom);
}

void PreferencesDialog::resetAll() {
    QMessageBox ask(QMessageBox::Question, "Reset all", "Set all pages back to how they were at first?", QMessageBox::Yes | QMessageBox::Cancel, this);
    ask.setObjectName("ask_reset");
    ask.setInformativeText("Music folders, playlists, saved presets, components and their own settings stay. The new settings count once you press Apply or OK; Cancel brings back the old ones.");
    if (ask.exec() != QMessageBox::Yes) return;
    for (auto& [page, reset] : reset_) if (page != componentPage_) reset();
}

void PreferencesDialog::showEvent(QShowEvent* e) {
    QDialog::showEvent(e);
    look_.start(1500);
}
void PreferencesDialog::hideEvent(QHideEvent* e) {
    look_.stop();
    QDialog::hideEvent(e);
}
void PreferencesDialog::lookForDevices() {
    if (looking_ || QApplication::activePopupWidget()) return;
    looking_ = true;
    QThreadPool::globalInstance()->start([self = QPointer(this)] {
        std::vector<audio::Device> found;
        bool good = true;
        try { found = audio::listDevices(); } catch (const std::exception&) { good = false; }
        QMetaObject::invokeMethod(qApp, [self, good, found = std::move(found)] {
            if (!self) return;
            self->looking_ = false;
            if (!good || QApplication::activePopupWidget()) return; // a list that is open must not change
            auto now = self->c_->devices(found);
            if (now == self->found_) return;
            self->found_ = now;
            self->device_->setDevices(now);
            self->devices_->setDevices(now);
        });
    });
}

void PreferencesDialog::showPage(const QString& name) {
    if (const QStringList place = name.split('\n'); place.size() > 1) { // of a component
        for (QTreeWidgetItemIterator i(pages_); *i; ++i) {
            QStringList at;
            for (const QTreeWidgetItem* up = *i; up; up = up->parent()) at.prepend(up->text(0));
            if (at != place || (*i)->data(0, kComponent).toString().isEmpty()) continue;
            auto* top = *i; // the component's first page: all that it has is to be seen
            while (top->parent() && !top->parent()->data(0, kComponent).toString().isEmpty()) top = top->parent();
            const std::function<void(QTreeWidgetItem*)> expand = [&](QTreeWidgetItem* at) {
                at->setExpanded(true);
                for (int n = 0; n < at->childCount(); ++n) expand(at->child(n));
            };
            expand(top);
            pages_->setCurrentItem(*i);
            return pages_->scrollToItem(*i);
        }
        return;
    }
    for (auto* i : pages_->findItems(name, Qt::MatchExactly | Qt::MatchRecursive))
        if (!i->data(0, kAdded).toBool()) return pages_->setCurrentItem(i);
}

void PreferencesDialog::showComponentPages() {
    const auto path = [](const QTreeWidgetItem* i) { QStringList out; for (; i; i = i->parent()) out.prepend(i->text(0)); return out; };
    const auto* selected = pages_->currentItem();
    const QStringList before = path(selected);
    const bool restore = selected && selected->data(0, kAdded).toBool();
    // Of the last time. What is below them goes with them
    std::vector<QTreeWidgetItem*> old;
    std::set<QStringList> open; // stay so
    for (QTreeWidgetItemIterator i(pages_); *i; ++i) if ((*i)->isExpanded() && !(*i)->data(0, kComponent).toString().isEmpty()) open.insert(path(*i));
    for (QTreeWidgetItemIterator i(pages_); *i; ++i) if ((*i)->data(0, kAdded).toBool() && !((*i)->parent() && (*i)->parent()->data(0, kAdded).toBool())) old.push_back(*i);
    if (restore) pages_->setCurrentItem(pages_->topLevelItem(0));
    for (auto* i : old) delete i;

    const auto child = [this](QTreeWidgetItem* parent, const QString& name) {
        auto* in = parent ? parent : pages_->invisibleRootItem();
        for (int i = 0; i < in->childCount(); ++i) if (in->child(i)->text(0) == name) return in->child(i);
        auto* made = new QTreeWidgetItem(in, {name});
        made->setData(0, Qt::UserRole, stack_->indexOf(branch_));
        made->setData(0, kAdded, true);
        return made;
    };
    for (auto& o : c_->offers())
        for (size_t n = 0; n < o.settings.size(); ++n) {
            const auto& place = o.settings[n];
            if (place.empty()) continue;
            QTreeWidgetItem* at = nullptr;
            for (size_t i = 0; i + 1 < place.size(); ++i) at = child(at, qt(place[i]));
            auto* item = child(at, qt(place.back()));
            // Its name may be taken, by one of ours or by one of another component
            if (!item->data(0, kAdded).toBool() || !item->data(0, kComponent).toString().isEmpty()) {
                item = new QTreeWidgetItem(at ? at : pages_->invisibleRootItem(), {qt(place.back())});
                item->setData(0, kAdded, true);
            }
            item->setData(0, Qt::UserRole, stack_->indexOf(componentPage_));
            item->setData(0, kComponent, qt(o.component.name));
            item->setData(0, kPage, uint(n));
        }
    for (int i = 0; i + 1 < pages_->topLevelItemCount(); ++i) // where one looks for it
        if (pages_->topLevelItem(i)->text(0) == "Advanced") { pages_->addTopLevelItem(pages_->takeTopLevelItem(i)); break; }
    for (QTreeWidgetItemIterator i(pages_); *i; ++i) {
        (*i)->setExpanded((*i)->data(0, kComponent).toString().isEmpty() || open.count(path(*i))); // those of a component are often many
        if (restore && path(*i) == before) pages_->setCurrentItem(*i);
    }
}

QWidget* PreferencesDialog::displayPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    auto* interfaces = new QGroupBox("Interface");
    auto* choices = new QVBoxLayout(interfaces);
    auto *standard = new QRadioButton("Default"), *columns = new QRadioButton("Columns: captions on panels, groups in several levels, item details");
    standard->setObjectName("interface_default");
    columns->setObjectName("interface_columns");
    (columns::active(c_->settings()) ? columns : standard)->setChecked(true);
    auto* each = new QLabel("Each has a layout, playlist columns, colours and fonts of its own, and keeps them while the other one is in use.");
    each->setWordWrap(true);
    for (QWidget* w : std::initializer_list<QWidget*>{standard, columns, each}) choices->addWidget(w);
    auto *import = new QPushButton("Import a layout..."), *undo = new QPushButton("Undo the last import");
    import->setObjectName("import_layout");
    import->setToolTip("From this player (.json), or from the original: its Default User Interface (.fth) or Columns UI (.fcl). Shows first what such a file brings");
    undo->setObjectName("undo_import");
    undo->setToolTip("Brings back how this interface was before a file of the original was imported");
    undo->setEnabled(columns::canUndo(c_->settings()));
    connect(import, &QPushButton::clicked, this, &PreferencesDialog::importWanted);
    connect(undo, &QPushButton::clicked, this, &PreferencesDialog::undoImportWanted);
    auto* row = new QHBoxLayout;
    for (auto* b : {import, undo}) { b->setAutoDefault(false); row->addWidget(b); }
    row->addStretch();
    choices->addLayout(row);
    layout->addWidget(interfaces);
    auto* box = new QGroupBox("Selection viewers");
    auto* in = new QVBoxLayout(box);
    auto* text = new QLabel("Panels such as Artwork and Selection properties show:");
    auto *selection = new QRadioButton("What is selected, else the playing track"), *playing = new QRadioButton("The playing track, else what is selected");
    selection->setObjectName("viewers_selection");
    playing->setObjectName("viewers_playing");
    (c_->settings().value("viewers_follow_playback", false).toBool() ? playing : selection)->setChecked(true);
    for (QWidget* w : std::initializer_list<QWidget*>{text, selection, playing}) in->addWidget(w);
    layout->addWidget(box);
    layout->addStretch();
    reset_[page] = [selection] { selection->setChecked(true); };
    apply_.push_back([this, playing] { c_->settings().setValue("viewers_follow_playback", playing->isChecked()); });
    return page;
}

QWidget* PreferencesDialog::standardPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    auto* texts = new QGroupBox("Texts (title formatting)");
    auto* form = new QFormLayout(texts);
    std::vector<QLineEdit*> all;
    for (auto& [label, key] : {std::pair{"Window title", "window_title"}, {"Status bar", "status_bar"}}) {
        auto* e = new QLineEdit(c_->settings().value(key).toString());
        e->setObjectName(key);
        e->setPlaceholderText("built in");
        e->setClearButtonEnabled(true);
        form->addRow(label, e);
        all.push_back(e);
    }
    auto* about = new QLabel("The buttons work at once, without Apply. The pages below this one have the rest.");
    about->setWordWrap(true);
    auto* themes = new QGroupBox("Theme");
    auto* row = new QHBoxLayout(themes);
    const auto button = [&](const char* text, const char* name, const char* tip, auto action) {
        auto* b = new QPushButton(text);
        b->setObjectName(name);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, action);
        row->addWidget(b);
    };
    button("Quick setup...", "quick_setup_button", "Whole layouts, colours and playlist styles to choose from", [this] { emit quickSetupWanted(); });
    button("Import...", "import_theme", "Of a file, the layout, toolbar, colours, fonts and playlist columns that you want of it", [this] { emit themeWanted(true); });
    button("Export...", "export_theme", "Writes the layout, toolbar, colours, fonts and playlist columns into a file", [this] { emit themeWanted(false); });
    button("Edit layout", "edit_layout", "Layout editing mode, as in View > Layout", [this] { emit editingWanted(); });
    row->addStretch();
    layout->addWidget(themes);
    layout->addWidget(texts);
    layout->addWidget(about);
    layout->addStretch();
    reset_[page] = [all] { for (auto* e : all) e->clear(); };
    apply_.push_back([this, all] { for (auto* e : all) c_->settings().setValue(e->objectName(), e->text()); });
    return page;
}

QWidget* PreferencesDialog::networkPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    auto& s = c_->settings();
    auto* proxies = new QGroupBox("Proxy server");
    auto* in = new QVBoxLayout(proxies);
    const QString mode = s.value("proxy").toString();
    const auto choice = [&](const QString& text, const char* name, bool on) { auto* b = new QRadioButton(text); b->setObjectName(name); b->setChecked(on); in->addWidget(b); return b; };
    auto* system = choice("As set for all programs (http_proxy in the environment)", "proxy_system", mode != "none" && mode != "http");
    auto* none = choice("None", "proxy_none", mode == "none");
    auto* own = choice("This HTTP proxy:", "proxy_http", mode == "http");
    const auto proxy = c_->proxy();
    auto* server = new QLineEdit(proxy.server);
    server->setObjectName("proxy_server");
    server->setPlaceholderText("server");
    server->setValidator(new QRegularExpressionValidator(QRegularExpression("[^/\\s@]*"), server));
    auto* port = new QSpinBox;
    port->setObjectName("proxy_port");
    port->setRange(1, 65535);
    port->setValue(proxy.port);
    auto* row = new QHBoxLayout;
    row->addWidget(server, 1);
    row->addWidget(new QLabel("Port"));
    row->addWidget(port);
    in->addLayout(row);
    auto *user = new QLineEdit(proxy.user), *password = new QLineEdit(proxy.password);
    user->setObjectName("proxy_user");
    password->setObjectName("proxy_password");
    password->setEchoMode(QLineEdit::Password);
    auto* login = new QHBoxLayout;
    login->addWidget(new QLabel("User name"));
    login->addWidget(user, 1);
    login->addWidget(new QLabel("Password"));
    login->addWidget(password, 1);
    in->addLayout(login);
    auto* where = new QLabel;
    where->setObjectName("proxy_note");
    where->setWordWrap(true);
    in->addWidget(where);
    const auto shown = std::make_shared<QString>(proxy.password); // so that one that is not known yet does not count as none
    const auto show = [this, password, where, shown] {
        const QString now = c_->proxy().password, note = c_->proxyNote();
        if (password->text() == *shown) password->setText(now);
        *shown = now;
        where->setText(note);
        where->setVisible(!note.isEmpty());
    };
    where->hide(); // a layout shows the rest
    show();
    connect(c_, &Controller::proxyChanged, page, show);
    for (QWidget* w : std::initializer_list<QWidget*>{server, port, user, password}) { w->setEnabled(own->isChecked()); connect(own, &QRadioButton::toggled, w, &QWidget::setEnabled); }
    layout->addWidget(proxies);
    auto* safety = new QGroupBox("Secure connections");
    auto* below = new QVBoxLayout(safety);
    auto* check = new QCheckBox("Check the certificates of https:// servers");
    check->setObjectName("check_certificates");
    check->setChecked(s.value("check_certificates", true).toBool());
    below->addWidget(check);
    auto* why = new QLabel("Without it, somebody between you and the server could pretend to be it. A server of your own with a certificate that it made itself needs this off, "
                           "or its certificate among those that the system trusts.");
    why->setWordWrap(true);
    below->addWidget(why);
    layout->addWidget(safety);
    auto* note = new QLabel("This is for stations and files that " APP_NAME " opens itself, from the next connection on. Components have settings of their own for what they fetch.");
    note->setWordWrap(true);
    layout->addWidget(note);
    layout->addStretch();
    reset_[page] = [system, server, port, user, password, check] { system->setChecked(true); for (auto* e : {server, user, password}) e->clear(); port->setValue(8080); check->setChecked(true); };
    apply_.push_back([this, system, none, server, port, user, password, shown, check] {
        auto& s = c_->settings();
        s.setValue("proxy", system->isChecked() ? "" : none->isChecked() ? "none" : "http");
        c_->setProxy({server->text(), port->value(), user->text(), password->text()}, password->text() != *shown);
        s.setValue("check_certificates", check->isChecked());
        c_->findProxyPassword();
        c_->applyNetwork();
    });
    return page;
}

QWidget* PreferencesDialog::backgroundPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    const auto box = [&](const QString& title) { auto* b = new QGroupBox(title); layout->addWidget(b); return new QVBoxLayout(b); };
    const auto option = [](QVBoxLayout* in, auto* button, const char* name, bool on) { button->setObjectName(name); button->setChecked(on); in->addWidget(button); return button; };
    const auto note = [](QVBoxLayout* in, const QString& text) { auto* l = new QLabel(text); l->setWordWrap(true); in->addWidget(l); };

    auto* window = box("Window minimize and close");
    const QString hiding = Tray::hiding(c_->settings());
    auto* never = option(window, new QRadioButton("Default: close exits " APP_NAME), "hide_never", hiding.isEmpty());
    auto* minimize = option(window, new QRadioButton("Minimize hides, close exits"), "hide_minimize", hiding == "minimize");
    auto* close = option(window, new QRadioButton("Close hides"), "hide_close", hiding == "close");
    if (QGuiApplication::platformName().startsWith("wayland")) {
        minimize->setEnabled(false);
        note(window, "Wayland does not tell programs that they are minimized, so that choice works under X11 only.");
    }
    if (!Tray::available()) note(window, "This desktop shows no notification area icons now, so nothing hides the window until it does.");

    auto* area = box("Notification area icon");
    option(area, new QRadioButton("Show only when " APP_NAME " is hidden"), "tray_hidden", !Tray::always(c_->settings()));
    auto* always = option(area, new QRadioButton("Show always"), "tray_always", Tray::always(c_->settings()));
    area->addWidget(new QLabel("Customize icon"));
    auto* icon = new QLineEdit(c_->settings().value("tray_icon").toString());
    icon->setObjectName("tray_icon");
    icon->setPlaceholderText("built in");
    icon->setClearButtonEnabled(true);
    auto* browse = new QPushButton("...");
    auto* row = new QHBoxLayout;
    row->addWidget(icon, 1);
    row->addWidget(browse);
    area->addLayout(row);
    connect(browse, &QPushButton::clicked, page, [page, icon] {
        QStringList kinds;
        for (auto& k : QImageReader::supportedImageFormats()) kinds.append("*." + QString::fromLatin1(k));
        if (const QString f = QFileDialog::getOpenFileName(page, "Icon", icon->text(), "Pictures (" + kinds.join(' ') + ")"); !f.isEmpty()) icon->setText(f);
    });

    auto* messages = box("Notifications");
    auto* songs = option(messages, new QCheckBox("Show on song change"), "notify_song", Notifications::songs(c_->settings()));
    auto* controls = option(messages, new QCheckBox("Show on playback control (pause, stop and volume)"), "notify_controls", Notifications::controls(c_->settings()));
    layout->addStretch();
    reset_[page] = [never, always, icon, songs, controls] {
        for (auto* b : {never, always}) b->setChecked(true);
        icon->clear();
        for (auto* b : {songs, controls}) b->setChecked(false);
    };
    apply_.push_back([this, minimize, close, always, icon, songs, controls] {
        auto& s = c_->settings();
        s.setValue("hide_on", close->isChecked() ? "close" : minimize->isChecked() ? "minimize" : "");
        s.setValue("tray", always->isChecked());
        s.setValue("tray_icon", icon->text());
        s.setValue("notify_song", songs->isChecked());
        s.setValue("notify_controls", controls->isChecked());
    });
    return page;
}

// What the user changes is seen after Apply
QWidget* PreferencesDialog::lookPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    const auto before = std::make_shared<Look>(loadLook(c_->settings())), now = std::make_shared<Look>(*before);
    const auto show = std::make_shared<std::vector<std::function<void()>>>(); // one per row

    auto* colours = new QGroupBox("Colours");
    auto* grid = new QGridLayout(colours);
    auto* theme = new QComboBox;
    theme->setObjectName("theme");
    for (auto& [title, name] : {std::pair{"System", ""}, {"Light", "light"}, {"Dark", "dark"}}) theme->addItem(title, name);
    theme->setCurrentIndex(std::max(0, theme->findData(now->theme)));
    connect(theme, &QComboBox::currentIndexChanged, page, [=] { now->theme = theme->currentData().toString(); for (auto& f : *show) f(); });
    grid->addWidget(new QLabel("Theme"), 0, 0);
    grid->addWidget(theme, 0, 1);
    auto* fonts = new QGroupBox("Fonts");
    const bool single = columns::active(c_->settings()); // panels have some of their own
    const auto of = std::make_shared<QString>(); // "playlist/", or empty for all
    const auto row = [=](QGridLayout* grid, const LookPart& part, std::function<QString()> key, QMap<QString, QString> Look::*which, std::function<void(QPushButton*)> look, std::function<QString()> ask) {
        auto *button = new QPushButton, *reset = new QPushButton("Default");
        button->setObjectName(part.name);
        reset->setObjectName(QString("no_") + part.name);
        const int r = grid->rowCount();
        grid->addWidget(new QLabel(part.title), r, 0);
        grid->addWidget(button, r, 1);
        grid->addWidget(reset, r, 2);
        grid->setColumnStretch(1, 1);
        show->push_back([=] { reset->setEnabled((*now.*which).contains(key())); look(button); });
        connect(button, &QPushButton::clicked, page, [=] { if (const QString s = ask(); !s.isEmpty()) { (*now.*which)[key()] = s; for (auto& f : *show) f(); } });
        connect(reset, &QPushButton::clicked, page, [=] { (*now.*which).remove(key()); for (auto& f : *show) f(); });
    };
    if (single) {
        auto* whose = new QComboBox;
        whose->setObjectName("colours_of");
        whose->addItem("Everything", "");
        for (auto& panel : kLookPanels) whose->addItem(panel.title, QString(panel.name) + '/');
        connect(whose, &QComboBox::currentIndexChanged, page, [=] { *of = whose->currentData().toString(); for (auto& f : *show) f(); });
        grid->addWidget(new QLabel("Colours of"), 1, 0);
        grid->addWidget(whose, 1, 1);
    }
    for (auto& part : kColours) {
        const auto key = [=] { return *of + part.name; };
        const auto colour = [=] { // invalid if it is up to a theme that is not applied yet
            if (const QColor its = QColor::fromString(now->colours.value(key())); its.isValid()) return its;
            const QColor own = QColor::fromString(now->colours.value(part.name));
            return own.isValid() || now->theme != before->theme || before->colours.contains(part.name) ? own : lookColour(part.name);
        };
        row(grid, part, key, &Look::colours, [=](QPushButton* b) {
            const QColor c = colour();
            QPixmap swatch(32, 16);
            swatch.fill(c.isValid() ? c : Qt::transparent);
            b->setIcon(c.isValid() ? QIcon(swatch) : QIcon());
            b->setIconSize(swatch.size());
            b->setText(now->colours.contains(key()) ? c.name() : of->isEmpty() ? "The theme's" : "As everything");
        }, [=]() -> QString {
            const QColor c = QColorDialog::getColor(colour().isValid() ? colour() : lookColour(part.name), page, part.title);
            return c.isValid() ? c.name() : "";
        });
    }
    auto* fontGrid = new QGridLayout(fonts);
    std::vector<LookPart> parts(std::begin(kFonts), std::end(kFonts));
    if (single) parts.insert(parts.end(), std::begin(kPanelFonts), std::end(kPanelFonts));
    for (auto& part : parts) {
        const QString other = part.name == std::string("facets") ? "album_list" : "general"; // whose it has without one of its own
        const auto font = [=] { // the one it would have: its own, else the general one
            QFont f;
            for (const QString& name : {QString(part.name), other, QString("general")}) if (now->fonts.contains(name) && f.fromString(now->fonts[name])) return f;
            return before->fonts.contains(part.name) || before->fonts.contains("general") ? QFontDatabase::systemFont(QFontDatabase::GeneralFont) : lookFont(part.name);
        };
        row(fontGrid, part, [=] { return QString(part.name); }, &Look::fonts, [=](QPushButton* b) {
            const QFont f = font();
            b->setFont(f);
            b->setText(now->fonts.contains(part.name) ? QString("%1, %2 pt").arg(f.family()).arg(QFontInfo(f).pointSizeF(), 0, 'g', 3) : part.name == std::string("general") ? "The system's" : other == "album_list" ? "Same as the album list" : "Same as everything else");
        }, [=]() -> QString {
            bool ok = false;
            const QFont f = QFontDialog::getFont(&ok, font(), page, part.title);
            return ok ? f.toString() : "";
        });
    }
    for (auto& f : *show) f();
    layout->addWidget(colours);
    layout->addWidget(fonts);
    layout->addStretch();
    reset_[page] = [theme, now, show] { *now = Look{}; theme->setCurrentIndex(0); for (auto& f : *show) f(); };
    apply_.push_back([this, before, now, show] {
        if (*now == *before) return; // Quick setup may have chosen something else meanwhile
        saveLook(c_->settings(), *now);
        applyLook(*now);
        *before = *now;
        for (auto& f : *show) f();
    });
    return page;
}

namespace {
struct Page : QWidget { // tells of clicks beside its widgets
    std::function<void()> clicked;
    void mousePressEvent(QMouseEvent*) override { if (clicked) clicked(); }
};
} // namespace

QWidget* PreferencesDialog::libraryPage() {
    auto* page = new Page;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(new QLabel("Music folders"));
    auto* list = new QListWidget;
    list->setObjectName("folders");
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    page->clicked = [list] { list->clearSelection(); };
    for (auto& f : c_->library().folders()) list->addItem(qt(f));
    layout->addWidget(list, 1);
    auto* row = new QHBoxLayout;
    auto *add = new QPushButton("Add..."), *network = new QPushButton("+ Network"), *remove = new QPushButton("Remove"), *scan = new QPushButton("Rescan");
    scan->setObjectName("rescan");
    scan->setToolTip("The selected folders, or all if none is selected");
    network->setObjectName("network");
    network->setToolTip("Add a network location: music that an installed component reaches, such as one for a music server");
    for (auto* b : {add, network, remove, scan}) row->addWidget(b);
    row->addStretch();
    layout->addLayout(row);
    auto* note = new QLabel(QString("%1 files").arg(library::countFiles(*c_->library().tracks())));
    layout->addWidget(note);
    const auto types = [&](const QString& label, const char* name, const QString& now, const QString& tip) {
        auto* edit = new QLineEdit(now);
        edit->setObjectName(name);
        edit->setPlaceholderText(name == std::string("restrict") ? "*" : "such as *.cue;*.ogg");
        edit->setToolTip(tip);
        auto* line = new QHBoxLayout;
        auto* text = new QLabel(label);
        text->setMinimumWidth(fontMetrics().horizontalAdvance("Restrict to:  "));
        line->addWidget(text);
        line->addWidget(edit);
        layout->addLayout(line);
        return edit;
    };
    layout->addWidget(new QLabel("File types"));
    auto* restrict = types("Restrict to:", "restrict", c_->settings().value("library/restrict").toString(), "Only these files are in the library. Several patterns are separated by ;");
    auto* exclude = types("Exclude:", "exclude", c_->excludedTypes(), "These files are not in the library. Several patterns are separated by ;\nWithout *.cue, albums that are one file with a cue sheet beside it are listed as tracks");
    auto* automatic = new QCheckBox("Autoscan library for changes");
    automatic->setObjectName("automatic");
    automatic->setChecked(c_->automatic());
    automatic->setToolTip("When the program starts and while it runs. Without this, new and changed files are found by Rescan");
    layout->addWidget(automatic);
    auto* hint = new QLabel("Network shares likely need manual Rescans, as the OS won't report changes");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    connect(add, &QPushButton::clicked, page, [this, list] {
        const QString f = lasting(QFileDialog::getExistingDirectory(this, "Add music folder"));
        if (const QString why = whyNotLasting(f); !why.isEmpty()) { QMessageBox::warning(this, "Media Library", why); return; }
        if (!f.isEmpty() && list->findItems(f, Qt::MatchExactly).isEmpty()) list->addItem(f);
    });
    connect(network, &QPushButton::clicked, page, [this, list] {
        QInputDialog ask(this);
        ask.setObjectName("address");
        ask.setWindowTitle("Add network location");
        ask.setLabelText("Address, as the component for it describes. For foo_navidrome: navidrome://\nand any name; the server is the one in its settings.\n\nFor shares, mount them and add their folder.");
        QStringList known; // to start from
        for (auto& o : c_->offers()) if (!o.folder.empty()) known.append(qt(o.folder) + "server");
        if (!known.isEmpty()) { ask.setComboBoxEditable(true); ask.setComboBoxItems(known); }
        if (!ask.exec()) return;
        const QString f = ask.textValue().trimmed();
        if (!library::isAddress(std8(f))) QMessageBox::warning(this, "Media Library", "This is no address that a component could know: " + f);
        else if (list->findItems(f, Qt::MatchExactly).isEmpty()) list->addItem(f);
    });
    connect(remove, &QPushButton::clicked, page, [list] { qDeleteAll(list->selectedItems()); });
    connect(scan, &QPushButton::clicked, c_, [this, list, note] {
        const auto selected = list->selectedItems();
        if (selected.isEmpty()) return c_->rescan();
        const auto known = c_->library().folders();
        Controller::Scope scope{false, {}, {}};
        for (auto* i : selected) if (std::find(known.begin(), known.end(), std8(i->text())) != known.end()) scope.folders.push_back(std8(i->text()));
        if (scope.folders.empty()) return note->setText("New folders are scanned once you press Apply or OK");
        c_->rescan(scope);
    });
    connect(c_, &Controller::scanProgress, note, [this, note](qulonglong done, qulonglong total) {
        note->setText(done && !total ? QString("Looking for files, %1 so far").arg(done) : total ? QString("Reading %1 of %2 files").arg(done).arg(total) : QString("%1 files").arg(library::countFiles(*c_->library().tracks())));
    });
    connect(c_, &Controller::libraryChanged, note, [this, note] { note->setText(QString("%1 files").arg(library::countFiles(*c_->library().tracks()))); });
    reset_[page] = [automatic, restrict, exclude] { automatic->setChecked(true); restrict->clear(); exclude->setText(Controller::kExcluded); }; // the folders stay
    apply_.push_back([this, list, automatic, restrict, exclude] {
        std::vector<std::string> now;
        for (int i = 0; i < list->count(); ++i) now.push_back(std8(list->item(i)->text()));
        const auto before = c_->library().folders();
        const bool wasAutomatic = c_->automatic();
        c_->settings().setValue("library/automatic", automatic->isChecked());
        bool changed = false;
        std::vector<std::string> fresh; // as the library writes them
        try {
            for (auto& f : before) if (std::find(now.begin(), now.end(), f) == now.end()) { c_->library().removeFolder(f); changed = true; }
            for (auto& f : now) if (std::find(before.begin(), before.end(), f) == before.end()) { c_->library().addFolder(f); changed = true; }
        } catch (const std::exception& e) { QMessageBox::warning(this, "Media Library", qt(e.what())); }
        for (auto& f : c_->library().folders()) if (std::find(before.begin(), before.end(), f) == before.end()) fresh.push_back(f);
        if (changed) { // as the library has them
            list->clear();
            for (auto& f : c_->library().folders()) list->addItem(qt(f));
            c_->showFolders();
        }
        if (restrict->text() != c_->settings().value("library/restrict").toString() || exclude->text() != c_->excludedTypes()) c_->setFileTypes(restrict->text(), exclude->text());
        if (wasAutomatic != c_->automatic()) { c_->watchFolders(); if (c_->automatic()) return c_->rescan(); }
        if (changed) { c_->watchFolders(); c_->rescan({false, fresh, {}}); }
    });
    return page;
}

QWidget* PreferencesDialog::playbackPage() {
    QSettings& s = c_->settings();
    auto* page = new QWidget;
    auto* form = new QFormLayout(page);
    form->addRow(new BypassNote(c_, "ReplayGain is not used"));
    auto* mode = new QComboBox;
    mode->addItems({"None", "Track gain", "Album gain"});
    mode->setCurrentIndex(s.value("replaygain/mode", 0).toInt());
    connect(c_, &Controller::optionsChanged, mode, [this, mode, last = mode->currentIndex()]() mutable { if (const int now = c_->settings().value("replaygain/mode", 0).toInt(); std::exchange(last, now) != now) mode->setCurrentIndex(now); }); // by the toolbar
    const auto level = [&](const char* key) {
        auto* b = new QDoubleSpinBox;
        b->setRange(-20, 20);
        b->setDecimals(1);
        b->setSuffix(" dB");
        b->setValue(s.value(key, 0).toDouble());
        return b;
    };
    auto *with = level("replaygain/preamp"), *without = level("replaygain/preamp_without");
    auto* clipping = new QCheckBox("Prevent clipping according to peak");
    clipping->setChecked(s.value("replaygain/prevent_clipping", true).toBool());
    auto* playbackFollows = new QCheckBox("Playback follows cursor");
    playbackFollows->setChecked(s.value("playback_follows_cursor", false).toBool());
    auto* follow = new QCheckBox("Cursor follows playback");
    follow->setChecked(s.value("cursor_follows_playback", true).toBool());
    form->addRow("ReplayGain", mode);
    form->addRow("Preamp with ReplayGain info", with);
    form->addRow("Preamp without", without);
    form->addRow(clipping);
    const auto option = [&](const char* name, const QString& text, bool on) {
        auto* b = new QCheckBox(text);
        b->setObjectName(name);
        b->setChecked(on);
        return b;
    };
    auto* resume = option("save_playback_state", "Save playback state when closing " APP_NAME " and resume on next startup", s.value("save_playback_state", false).toBool());
    auto* stop = option("stop_after_current", "Stop playback after the current track", c_->stopAfter());
    auto* reset = option("reset_stop_after", "Reset the above when stopping", s.value("reset_stop_after", true).toBool());
    auto* awake = option("keep_awake", "Prevent screensaver and monitor standby when playing", s.value("keep_awake", false).toBool());
    connect(c_, &Controller::optionsChanged, stop, [this, stop, last = c_->stopAfter()]() mutable { if (std::exchange(last, c_->stopAfter()) != c_->stopAfter()) stop->setChecked(c_->stopAfter()); }); // as when it has just stopped
    auto* others = new QGroupBox("Other");
    auto* column = new QVBoxLayout(others);
    for (auto* b : {resume, follow, playbackFollows, stop}) column->addWidget(b);
    auto* below = new QHBoxLayout;
    below->addSpacing(20);
    below->addWidget(reset);
    column->addLayout(below);
    column->addWidget(awake);
    form->addRow(others);
    reset_[page] = [=] {
        mode->setCurrentIndex(0);
        for (auto* b : {with, without}) b->setValue(0);
        for (auto* b : {clipping, follow, reset}) b->setChecked(true);
        for (auto* b : {playbackFollows, resume, stop, awake}) b->setChecked(false);
    };
    apply_.push_back([this, mode, with, without, clipping, playbackFollows, follow, resume, stop, reset, awake] {
        for (auto* b : {resume, reset, awake}) if (c_->settings().value(b->objectName(), b == reset).toBool() != b->isChecked()) c_->setOption(b->objectName(), b->isChecked());
        if (stop->isChecked() != c_->stopAfter()) c_->setStopAfter(stop->isChecked());
        QSettings& now = c_->settings();
        const QVariantList before{now.value("replaygain/mode", 0).toInt(), now.value("replaygain/preamp", 0).toDouble(), now.value("replaygain/preamp_without", 0).toDouble(), now.value("replaygain/prevent_clipping", true).toBool()};
        const QVariantList after{mode->currentIndex(), with->value(), without->value(), clipping->isChecked()};
        now.setValue("cursor_follows_playback", follow->isChecked());
        if (now.value("playback_follows_cursor", false).toBool() != playbackFollows->isChecked()) c_->setPlaybackFollowsCursor(playbackFollows->isChecked());
        if (before == after) return; // applying it interrupts playback for a moment
        now.setValue("replaygain/mode", after[0]);
        now.setValue("replaygain/preamp", after[1]);
        now.setValue("replaygain/preamp_without", after[2]);
        now.setValue("replaygain/prevent_clipping", after[3]);
        c_->changeReplayGain();
    });
    return page;
}

DevicePicker::DevicePicker(const std::vector<audio::Device>& devices, const QString& current, QWidget* parent) : QWidget(parent), devices_(new QComboBox) {
    devices_->setObjectName("devices");
    devices_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); // a long name does not widen the window
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Output device"));
    row->addSpacing(12);
    for (auto* server : {"PipeWire", "ALSA", "JACK"}) {
        auto* b = new QRadioButton(server);
        servers_.push_back({b, {}});
        row->addWidget(b);
        connect(b, &QRadioButton::clicked, this, [this, at = servers_.size() - 1] { if (at != at_) { list(at); emit changed(); } });
    }
    row->addStretch(1);
    connect(devices_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i < 0) return;
        servers_[at_].chosen = devices_->itemData(i).toInt();
        devices_->setToolTip(devices_->itemData(i, Qt::ToolTipRole).toString());
        emit changed();
    });
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(row);
    layout->addWidget(devices_);
    at_ = serverOf(""); // which has something in any case
    setDevices(devices);
    choose(current);
    for (auto& s : servers_) s.button->setEnabled(!s.items.empty());
}
void DevicePicker::setDevices(const std::vector<audio::Device>& devices) {
    std::vector<std::optional<QString>> before;
    for (auto& s : servers_) { before.push_back(s.items.empty() ? std::nullopt : std::optional(s.items[size_t(s.chosen)].name)); s.items.clear(); }
    servers_[serverOf("")].items.push_back({"System default", ""});
    for (auto& d : devices) servers_[serverOf(qt(d.name))].items.push_back({label(d), qt(d.name)});
    if (audio::hasJack()) servers_[2].items.push_back({"JACK server", "jack"});
    static constexpr const char* tips[] = {"Shares the device with other programs", "Straight to the device, which other programs cannot use while something plays", "For setups with a JACK server"};
    for (size_t n = 0; n < servers_.size(); ++n) {
        auto& s = servers_[n];
        std::map<QString, int> count; // two of the same kind can be told apart by their names
        for (auto& i : s.items) ++count[i.text];
        for (auto& i : s.items) if (count[i.text] > 1) i.text += " (" + i.name + ")";
        s.chosen = 0;
        const auto at = std::find_if(s.items.begin(), s.items.end(), [&](auto& i) { return before[n] == i.name; });
        if (at != s.items.end()) s.chosen = int(at - s.items.begin());
        else if (before[n] && n == at_) { s.chosen = int(s.items.size()); s.items.push_back({*before[n] + " (not found now)", *before[n]}); }
        s.button->setEnabled(!s.items.empty());
        s.button->setToolTip(s.items.empty() ? n == 1 ? "No sound cards were found" : "This build has no support for it" : tips[n]);
    }
    setHidden(hidden_);
}
size_t DevicePicker::serverOf(const QString& name) const {
    return name == "jack" ? 2 : name.isEmpty() ? (audio::hasPipewire() ? 0 : 1) : name.startsWith("pipewire") ? 0 : 1;
}
QString DevicePicker::name() const { const auto& s = servers_[at_]; return s.items[size_t(s.chosen)].name; }
void DevicePicker::choose(const QString& name) {
    const size_t at = serverOf(name);
    auto& s = servers_[at];
    const auto found = std::find_if(s.items.begin(), s.items.end(), [&](auto& i) { return i.name == name; });
    s.chosen = int(found - s.items.begin());
    if (found == s.items.end()) s.items.push_back({name + " (not found now)", name});
    list(at);
    emit changed();
}
void DevicePicker::list(size_t server) {
    at_ = server;
    auto& s = servers_[server];
    s.button->setChecked(true);
    const QSignalBlocker quiet(devices_);
    devices_->clear();
    int widest = 0;
    for (size_t i = 0; i < s.items.size(); ++i) {
        const auto& item = s.items[i];
        if (int(i) != s.chosen && hidden_.contains(item.name)) continue;
        devices_->addItem(item.text, int(i));
        devices_->setItemData(devices_->count() - 1, item.name.isEmpty() ? QString("What the desktop uses. Without PipeWire, that of ALSA") : item.text + '\n' + item.name, Qt::ToolTipRole);
        widest = std::max(widest, devices_->fontMetrics().horizontalAdvance(item.text));
    }
    devices_->view()->setMinimumWidth(widest + 40); // names are shown in full there
    devices_->setCurrentIndex(devices_->findData(s.chosen));
    devices_->setToolTip(devices_->currentData(Qt::ToolTipRole).toString());
}
void DevicePicker::setHidden(const QStringList& names) {
    hidden_ = names;
    for (size_t n = 0; n < servers_.size(); ++n) { // what another server would begin with
        auto& s = servers_[n];
        if (n == at_ || s.items.empty() || !names.contains(s.items[size_t(s.chosen)].name)) continue;
        for (size_t i = 0; i < s.items.size(); ++i) if (!names.contains(s.items[i].name)) { s.chosen = int(i); break; }
    }
    list(at_);
}
QString DevicePicker::label(const audio::Device& d) { return qt(d.description.empty() ? d.name : d.description).simplified(); }

// Output > Devices

DevicesPage::DevicesPage(Controller* controller, const std::vector<audio::Device>& devices, QWidget* parent) : QWidget(parent), c_(controller), list_(new QTreeWidget) {
    list_->setObjectName("output_devices");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setHeaderLabels({"Device", "DSP", "Bits"});
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column : {1, 2}) list_->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    auto* note = new QLabel("Uncheck devices that you do not want to choose from on the page Output.\n"
                            "DSP is a chain preset, saved on the page DSP Manager, that becomes active when you switch to the device.\n"
                            "Bits limits what is sent to the device. Only for ALSA: PipeWire and JACK choose it themselves.");
    note->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(list_, 1);
    layout->addWidget(note);
    fill(devices, c_->deviceOptions());
}
void DevicesPage::setDevices(std::vector<audio::Device> devices) { fill(std::move(devices), chosen()); }
void DevicesPage::fill(std::vector<audio::Device> devices, const std::map<QString, Controller::DeviceOptions>& options) {
    devices_ = std::move(devices);
    devices_.insert(devices_.begin(), {"", "System default"});
    if (audio::hasJack()) devices_.push_back({"jack", "JACK server"});
    auto set = c_->deviceOptions(); // also what is not connected now
    set.insert(options.begin(), options.end());
    for (auto& [name, o] : set)
        if (std::none_of(devices_.begin(), devices_.end(), [&](auto& d) { return qt(d.name) == name; })) devices_.push_back({std8(name), std8(name) + " (not found now)"});
    show(options);
}
void DevicesPage::show(const std::map<QString, Controller::DeviceOptions>& options) {
    const QString current = list_->currentItem() ? list_->currentItem()->data(0, Qt::UserRole).toString() : QString("\n");
    list_->clear();
    const QStringList presets = c_->dspPresetNames();
    for (auto& d : devices_) {
        const QString name = qt(d.name);
        const auto found = options.find(name);
        const auto o = found == options.end() ? Controller::DeviceOptions() : found->second;
        auto* i = new QTreeWidgetItem(list_, {DevicePicker::label(d)});
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        i->setCheckState(0, o.hidden ? Qt::Unchecked : Qt::Checked);
        i->setData(0, Qt::UserRole, name);
        i->setToolTip(0, i->text(0) + (name.isEmpty() ? "" : "\n" + name));
        auto *dsps = new QComboBox, *bits = new QComboBox;
        dsps->addItem("<not set>");
        for (auto& p : presets) dsps->addItem(p, p);
        if (!o.dsps.isEmpty() && !presets.contains(o.dsps)) dsps->addItem(o.dsps + " (deleted)", o.dsps);
        dsps->setCurrentIndex(o.dsps.isEmpty() ? 0 : dsps->findData(o.dsps));
        bits->addItem("<auto>", 0);
        for (int n : {16, 24, 32}) bits->addItem(QString::number(n), n);
        bits->setCurrentIndex(bits->findData(int(o.bits)));
        const bool alsa = name.isEmpty() ? !audio::hasPipewire() : name != "jack" && !name.startsWith("pipewire");
        bits->setEnabled(alsa);
        list_->setItemWidget(i, 1, dsps);
        list_->setItemWidget(i, 2, bits);
        if (name == current) list_->setCurrentItem(i);
    }
}
std::map<QString, Controller::DeviceOptions> DevicesPage::chosen() const {
    std::map<QString, Controller::DeviceOptions> options;
    for (int n = 0; n < list_->topLevelItemCount(); ++n) {
        auto* i = list_->topLevelItem(n);
        const QString name = i->data(0, Qt::UserRole).toString();
        const auto data = [&](int column) { return static_cast<QComboBox*>(list_->itemWidget(i, column))->currentData(); };
        const Controller::DeviceOptions o{i->checkState(0) != Qt::Checked, data(1).toString(), data(2).toUInt()};
        if (o != Controller::DeviceOptions()) options[name] = o;
    }
    return options;
}
void DevicesPage::showEvent(QShowEvent* e) {
    show(chosen()); // presets may have been saved since
    QWidget::showEvent(e);
}
void DevicesPage::apply() {
    const auto options = chosen();
    QStringList off;
    for (auto& [name, o] : options) if (o.hidden) off.append(name);
    c_->setDeviceOptions(options);
    emit hidden(off);
}

NeedsView::NeedsView(QWidget* parent) : QWidget(parent) {
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(1);
    for (int column : {0, 1}) grid->setColumnStretch(column, 1);
}
void NeedsView::show(const std::vector<Controller::Need>& needs) {
    while (labels_.size() < needs.size()) {
        auto* l = new QLabel;
        l->setTextFormat(Qt::PlainText);
        static_cast<QGridLayout*>(layout())->addWidget(l, int(labels_.size() / 2), int(labels_.size() % 2));
        labels_.push_back(l);
    }
    const QPalette usual = palette();
    QPalette red = usual, faint = usual;
    red.setColor(QPalette::WindowText, usual.color(QPalette::Window).lightness() < 128 ? QColor(255, 110, 100) : QColor(190, 20, 20));
    faint.setColor(QPalette::WindowText, usual.color(QPalette::Disabled, QPalette::WindowText));
    for (size_t i = 0; i < labels_.size(); ++i) {
        QLabel* l = labels_[i];
        l->setVisible(i < needs.size());
        if (i >= needs.size()) continue;
        const auto& n = needs[i];
        const QString text = QString::fromUtf8(!n.met ? "?  " : *n.met ? "✓  " : "✗  ") + n.what;
        if (text != l->text()) l->setText(text);
        l->setToolTip(n.met.value_or(false) ? "" : n.why); // which says what is wrong
        if (const QPalette& p = !n.met ? faint : *n.met ? usual : red; p != l->palette()) l->setPalette(p);
    }
}

QWidget* PreferencesDialog::outputPage(const std::vector<audio::Device>& found, DevicesPage* devices) {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    auto* device = device_ = new DevicePicker(found, c_->settings().value("device").toString());
    layout->addWidget(device);
    connect(c_, &Controller::optionsChanged, device, [this, device, last = device->name()]() mutable { if (const QString now = c_->settings().value("device").toString(); std::exchange(last, now) != now && now != device->name()) device->choose(now); }); // by the toolbar
    QStringList hidden;
    for (auto& [name, o] : c_->deviceOptions()) if (o.hidden) hidden.append(name);
    device->setHidden(hidden);
    connect(devices, &DevicesPage::hidden, device, &DevicePicker::setHidden);
    auto* buffer = new QComboBox;
    buffer->setObjectName("pipewire_buffer");
    buffer->addItem("Automatic", 0);
    buffer->addItem("As PipeWire decides", -1);
    for (int n = 64; n <= 8192; n *= 2) buffer->addItem(QString("%1 samples (%2 ms at 48 kHz)").arg(n).arg(n / 48.0, 0, 'f', n < 480 ? 1 : 0), n);
    buffer->setCurrentIndex(std::max(0, buffer->findData(c_->settings().value("pipewire_buffer", 0).toInt())));
    buffer->setToolTip("Larger is safer against dropouts. Automatic asks for 1024 samples, but keeps to what the server and other programs allow.\nA chosen size is forced on the whole server while something plays: other programs may fall silent if it is larger than they are used to.");
    auto* bufferRow = new QWidget;
    auto* sizes = new QHBoxLayout(bufferRow);
    sizes->setContentsMargins(0, 0, 0, 0);
    sizes->addWidget(new QLabel("PipeWire buffer size"));
    sizes->addWidget(buffer);
    sizes->addStretch();
    layout->addWidget(bufferRow);
    const auto usesPipewire = [device, bufferRow] { bufferRow->setVisible(device->pipewire()); };
    connect(device, &DevicePicker::changed, bufferRow, usesPipewire);
    usesPipewire();
    auto* dsd = new QComboBox;
    dsd->setObjectName("dsd");
    dsd->addItems({"Convert to PCM", "Send as it is: raw if the device takes that, else as DoP", "Send as it is: as DoP"});
    dsd->setCurrentIndex(!c_->settings().value("dop", false).toBool() ? 0 : c_->settings().value("dop_only", false).toBool() ? 2 : 1);
    dsd->setToolTip("DSD files (.dsf, .dff) can only go to the device as they are through ALSA, and are converted elsewhere. Whether it takes raw DSD is known, but not whether it understands DoP:\n"
                    "one that does not plays noise, so turn it down first. Volume, DSPs and ReplayGain have no effect on DSD that is sent as it is.");
    auto* dsdRow = new QHBoxLayout;
    dsdRow->addWidget(new QLabel("DSD"));
    dsdRow->addWidget(dsd);
    dsdRow->addStretch();
    layout->addLayout(dsdRow);
    auto* exact = new QCheckBox("Attempt bit-perfect output (exclusive mode)");
    exact->setObjectName("bit_perfect");
    exact->setChecked(c_->bitPerfect());
    exact->setToolTip("Leaves the samples of a file alone. While this is on:\n"
                      "- Everything plays at full volume, and the volume control is off: turn down your amplifier first\n"
                      "- DSPs, the equalizer, ReplayGain and fading are not used\n"
                      "- PipeWire is asked for exclusive access: other programs are silent on that device or may report errors.\n"
                      "  If one uses it already, it stays shared\n"
                      "- What the device cannot play as it is, such as an unsupported sample rate, is still converted\n"
                      "- JACK and other sound servers may still change the sound\n"
                      "Below is what is met and what is not.");
    layout->addWidget(exact);
    auto* state = new QLabel;
    auto* needs = new NeedsView;
    state->setObjectName("bit_perfect_state");
    state->setTextFormat(Qt::PlainText);
    state->setWordWrap(true);
    state->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    state->setMinimumHeight(2 * state->fontMetrics().lineSpacing()); // so that the longest reason fits, and nothing moves
    auto* below = new QVBoxLayout;
    below->setContentsMargins(20, 0, 0, 0);
    below->addWidget(state);
    below->addWidget(needs);
    layout->addLayout(below);
    const auto showState = [this, device, exact, state, needs] {
        const QString name = device->name();
        const bool forced = exact->isChecked(), now = c_->hears(name, forced), changed = name != c_->settings().value("device").toString() || forced != c_->bitPerfect();
        const QString text = now ? c_->status().bitPerfect ? "What plays now is bit-perfect." : "Not bit-perfect: " + qt(c_->status().why) + "."
                                 : changed ? "After Apply (? is known once something plays):" : "Nothing plays now (? is known once something does):";
        if (text != state->text()) state->setText(text);
        needs->show(c_->bitPerfectNeeds(name, forced));
    };
    for (auto signal : {&Controller::positionChanged, &Controller::stateChanged, &Controller::trackChanged, &Controller::optionsChanged, &Controller::dspsChanged}) connect(c_, signal, state, showState);
    connect(exact, &QCheckBox::toggled, state, showState);
    connect(device, &DevicePicker::changed, state, showState);
    showState();
    auto* fading = new QGroupBox("Fading");
    auto* in = new QVBoxLayout(fading);
    auto* enabled = new QCheckBox("Fade when pausing, stopping, seeking and changing tracks");
    enabled->setObjectName("fading");
    enabled->setChecked(c_->settings().value("fading/enabled", true).toBool());
    auto* events = new QTreeWidget;
    events->setObjectName("fades");
    events->setRootIsDecorated(false);
    events->setAlternatingRowColors(true);
    events->setHeaderLabels({"Event", "Fade in", "Fade out"});
    events->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    const auto show = [](QTreeWidgetItem* i, int column, int ms) { i->setData(column, Qt::UserRole, ms); i->setText(column, QString("%1 ms").arg(ms)); };
    for (auto& f : kFades) {
        auto* i = new QTreeWidgetItem(events, {f.shown});
        show(i, 1, c_->settings().value(QString("fading/%1_in").arg(f.name), f.usual).toInt());
        show(i, 2, c_->settings().value(QString("fading/%1_out").arg(f.name), f.usual).toInt());
    }
    events->topLevelItem(3)->setToolTip(0, "With 0 ms, tracks that belong together play without a gap");
    events->setFixedHeight(events->header()->sizeHint().height() + 4 * std::max(events->sizeHintForRow(0), 1) + 2 * events->frameWidth() + 2);
    in->addWidget(enabled);
    in->addWidget(events);
    auto* sliders = new QFormLayout;
    std::vector<QSlider*> both;
    for (int column : {1, 2}) {
        auto* s = new QSlider(Qt::Horizontal);
        s->setObjectName(column == 1 ? "fade_in" : "fade_out");
        s->setRange(0, kLongestFade / 10); // in steps of 10 ms
        s->setPageStep(10);
        sliders->addRow(column == 1 ? "Fade in:" : "Fade out:", s);
        both.push_back(s);
        connect(s, &QSlider::valueChanged, events, [events, column, show](int v) { if (auto* i = events->currentItem(); i && i->data(column, Qt::UserRole).toInt() / 10 != v) show(i, column, v * 10); });
    }
    in->addLayout(sliders);
    connect(events, &QTreeWidget::currentItemChanged, this, [both](QTreeWidgetItem* i) { if (i) for (int column : {1, 2}) both[size_t(column - 1)]->setValue(i->data(column, Qt::UserRole).toInt() / 10); });
    events->setCurrentItem(events->topLevelItem(0));
    const auto usable = [events, both](bool on) { events->setEnabled(on); for (auto* s : both) s->setEnabled(on); };
    connect(enabled, &QCheckBox::toggled, this, usable);
    usable(enabled->isChecked());
    layout->addWidget(fading);
    layout->addStretch(1);
    fading->setDisabled(exact->isChecked());
    connect(exact, &QCheckBox::toggled, fading, &QWidget::setDisabled);
    reset_[page] = [=] {
        device->choose("");
        buffer->setCurrentIndex(0);
        dsd->setCurrentIndex(0);
        exact->setChecked(false);
        enabled->setChecked(true);
        for (int i = 0; i < events->topLevelItemCount(); ++i) for (int column : {1, 2}) show(events->topLevelItem(i), column, kFades[i].usual);
        events->setCurrentItem(events->topLevelItem(1));
        events->setCurrentItem(events->topLevelItem(0)); // so that the sliders follow
    };
    apply_.push_back([this, enabled, events] {
        c_->settings().setValue("fading/enabled", enabled->isChecked());
        for (int i = 0; i < events->topLevelItemCount(); ++i) {
            c_->settings().setValue(QString("fading/%1_in").arg(kFades[i].name), events->topLevelItem(i)->data(1, Qt::UserRole).toInt());
            c_->settings().setValue(QString("fading/%1_out").arg(kFades[i].name), events->topLevelItem(i)->data(2, Qt::UserRole).toInt());
        }
        c_->applyFades();
    });
    apply_.push_back([this, device, dsd, buffer, exact, showState] {
        c_->settings().setValue("dop", dsd->currentIndex() > 0);
        c_->settings().setValue("dop_only", dsd->currentIndex() == 2);
        c_->applyDop();
        const QString now = device->name();
        const int size = buffer->currentData().toInt();
        const bool other = c_->setDevice(now, size);
        if (!c_->setBitPerfect(exact->isChecked()) && other) c_->restartOutput();
        showState();
    });
    return page;
}

} // namespace lv::ui
