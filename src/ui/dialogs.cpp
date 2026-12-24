#include "dialogs.h"
#include "playlist_view.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>
#include <map>
#include <set>

namespace lv::ui {

// Properties

namespace {
constexpr const char* kCommon[] = {"artist", "title", "album", "date", "genre", "composer", "performer", "album artist", "tracknumber", "totaltracks", "discnumber", "totaldiscs", "comment"};
const QString kMixed = "«multiple values»";
QString joined(const core::Track& t, const std::string& name) {
    QStringList all;
    for (auto& v : t.values(name)) all.append(qt(v));
    return all.join("; ");
}
} // namespace

PropertiesDialog::PropertiesDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(std::move(tracks)), table_(new QTableWidget(0, 2)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("properties");
    setWindowTitle(tracks_.size() == 1 ? "Properties" : QString("Properties of %1 tracks").arg(tracks_.size()));
    resize(560, 520);
    table_->setObjectName("tags");
    table_->setHorizontalHeaderLabels({"Name", "Value"});
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setColumnWidth(0, 160);
    table_->verticalHeader()->hide();

    std::vector<std::string> names(std::begin(kCommon), std::end(kCommon));
    for (auto& t : tracks_) for (auto& [name, value] : t->tags) if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    for (auto& name : names) {
        const QString value = joined(*tracks_[0], name);
        const bool mixed = std::any_of(tracks_.begin(), tracks_.end(), [&](auto& t) { return joined(*t, name) != value; });
        addRow(qt(name), mixed ? kMixed : value, mixed);
    }

    auto* details = new QTableWidget(0, 2);
    details->setHorizontalHeaderLabels({"Name", "Value"});
    details->horizontalHeader()->setStretchLastSection(true);
    details->setColumnWidth(0, 160);
    details->verticalHeader()->hide();
    details->setEditTriggers(QAbstractItemView::NoEditTriggers);
    const auto detail = [&](const QString& name, const QString& value) {
        const int r = details->rowCount();
        details->insertRow(r);
        details->setItem(r, 0, new QTableWidgetItem(name));
        details->setItem(r, 1, new QTableWidgetItem(value));
    };
    double length = 0;
    int64_t size = 0;
    for (auto& t : tracks_) { length += t->length; size += std::max<int64_t>(0, t->size); }
    if (tracks_.size() == 1) {
        const core::Track& t = *tracks_[0];
        for (auto& [name, format] : std::initializer_list<std::pair<const char*, const char*>>{{"File name", "%filename_ext%"}, {"Folder", "$directory_path(%path%)"}, {"Path", "%path%"},
                                    {"Subsong", "%subsong%"}, {"Size", "%filesize_natural% (%filesize% bytes)"}, {"Modified", "%last_modified%"}, {"Added", "%added%"}})
            detail(name, qt(core::TitleFormat(format)(t)));
        if (!t.sheet.empty()) detail("Cue sheet", qt(t.sheet));
        detail("Duration", qt(core::formatTime(t.length, true)));
        for (auto& [name, value] : t.info) detail(qt(name), qt(value));
    } else {
        detail("Tracks", QString::number(tracks_.size()));
        detail("Duration", qt(core::formatTime(length)));
        detail("Size", QString::number(size) + " bytes");
    }

    auto* metadata = new QWidget;
    auto* column = new QVBoxLayout(metadata);
    column->addWidget(table_);
    auto* add = new QPushButton("Add field");
    connect(add, &QPushButton::clicked, this, [this] { addRow("", "", false); table_->editItem(table_->item(table_->rowCount() - 1, 0)); });
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Several values are separated by “; ”. An empty value removes a field."), 1);
    row->addWidget(add);
    column->addLayout(row);
    auto* tabs = new QTabWidget;
    tabs->addTab(metadata, "Metadata");
    tabs->addTab(details, "Details");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { apply(); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(tabs);
    layout->addWidget(buttons);
}

void PropertiesDialog::addRow(const QString& name, const QString& value, bool mixed) {
    const int r = table_->rowCount();
    table_->insertRow(r);
    auto* n = new QTableWidgetItem(name);
    if (!name.isEmpty()) n->setFlags(n->flags() & ~Qt::ItemIsEditable);
    n->setData(Qt::UserRole, name);
    auto* v = new QTableWidgetItem(value);
    v->setData(Qt::UserRole, value); // as it was
    if (mixed) v->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
    table_->setItem(r, 0, n);
    table_->setItem(r, 1, v);
}

void PropertiesDialog::apply() {
    if (auto* editor = focusWidget(); editor && table_->isAncestorOf(editor)) table_->setFocus(); // finishes an open edit
    std::map<std::string, std::vector<std::string>> changes;
    for (int r = 0; r < table_->rowCount(); ++r) {
        const QString name = table_->item(r, 0)->text().trimmed().toLower(), value = table_->item(r, 1)->text();
        if (name.isEmpty() || value == table_->item(r, 1)->data(Qt::UserRole).toString()) continue;
        auto& values = changes[std8(name)];
        for (auto& v : value.split(';')) if (!v.trimmed().isEmpty()) values.push_back(std8(v.trimmed()));
        // A single-valued comment may well hold a semicolon.
        if (name == "comment") values = value.isEmpty() ? std::vector<std::string>{} : std::vector{std8(value)};
    }
    if (changes.empty()) return;
    std::vector<core::Track> tracks;
    for (auto& t : tracks_) tracks.push_back(*t);
    c_->writeTags(tracks, changes);
}

// Search

SearchDialog::SearchDialog(Controller* controller, bool playlist, QWidget* parent)
    : QDialog(parent), c_(controller), playlist_(playlist), query_(new QLineEdit), note_(new QLabel), results_(new TrackView(controller, false)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("search");
    setWindowTitle(playlist ? "Search playlist" : "Search library");
    resize(760, 480);
    query_->setPlaceholderText("Words, or a query such as: artist HAS bach AND date AFTER 1990");
    query_->setClearButtonEnabled(true);
    auto* row = new QHBoxLayout;
    row->addWidget(note_, 1);
    auto* layout = new QVBoxLayout(this);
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
    connect(wait, &QTimer::timeout, this, &SearchDialog::search);
    query_->setFocus();
}

void SearchDialog::search() {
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

// Preferences

PreferencesDialog::PreferencesDialog(Controller* controller, QWidget* parent) : QDialog(parent), c_(controller), pages_(new QTreeWidget), stack_(new QStackedWidget) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("preferences");
    setWindowTitle("Preferences");
    resize(780, 520);
    pages_->setHeaderHidden(true);
    pages_->setFixedWidth(190);
    const auto add = [this](const QString& name, QWidget* page, QTreeWidgetItem* parent = nullptr) {
        auto* item = parent ? new QTreeWidgetItem(parent, {name}) : new QTreeWidgetItem(pages_, {name});
        item->setData(0, Qt::UserRole, stack_->addWidget(page));
        return item;
    };
    add("Display", displayPage());
    add("Media Library", libraryPage());
    auto* playback = add("Playback", playbackPage());
    add("Output", outputPage(), playback);
    pages_->expandAll();
    connect(pages_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) { if (i) stack_->setCurrentIndex(i->data(0, Qt::UserRole).toInt()); });
    pages_->setCurrentItem(pages_->topLevelItem(0));
    const auto apply = [this] { for (auto& f : apply_) f(); emit displayChanged(); };
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, apply] { apply(); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, apply);
    auto* row = new QHBoxLayout;
    row->addWidget(pages_);
    row->addWidget(stack_, 1);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(row, 1);
    layout->addWidget(buttons);
}

void PreferencesDialog::showPage(const QString& name) {
    const auto found = pages_->findItems(name, Qt::MatchExactly | Qt::MatchRecursive);
    if (!found.isEmpty()) pages_->setCurrentItem(found[0]);
}

QWidget* PreferencesDialog::displayPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(new QLabel("Playlist columns (title formatting)"));
    auto* table = new QTableWidget(0, 4);
    table->setObjectName("columns");
    table->setHorizontalHeaderLabels({"Name", "Pattern", "Width", "Align right"});
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    const auto row = [table](const Column& c) {
        const int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem(c.title));
        table->setItem(r, 1, new QTableWidgetItem(c.format));
        table->setItem(r, 2, new QTableWidgetItem(QString::number(c.width)));
        auto* right = new QTableWidgetItem;
        right->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        right->setCheckState(c.right ? Qt::Checked : Qt::Unchecked);
        table->setItem(r, 3, right);
    };
    const auto fill = [table, row](const std::vector<Column>& columns) { table->setRowCount(0); for (auto& c : columns) row(c); };
    fill(loadColumns(c_->settings()));
    layout->addWidget(table, 1);
    auto* buttons = new QHBoxLayout;
    const auto button = [&](const QString& name, auto action) { auto* b = new QPushButton(name); connect(b, &QPushButton::clicked, page, action); buttons->addWidget(b); };
    button("Add", [row] { row({"New column", "%title%", 100, false}); });
    button("Remove", [table] { table->removeRow(table->currentRow()); });
    const auto move = [table](int by) {
        const int r = table->currentRow(), to = r + by;
        if (r < 0 || to < 0 || to >= table->rowCount()) return;
        for (int c = 0; c < 4; ++c) { auto *a = table->takeItem(r, c), *b = table->takeItem(to, c); table->setItem(r, c, b); table->setItem(to, c, a); }
        table->setCurrentCell(to, table->currentColumn());
    };
    button("Up", [move] { move(-1); });
    button("Down", [move] { move(1); });
    button("Defaults", [fill] { fill(defaultColumns()); });
    layout->addLayout(buttons);
    auto* form = new QFormLayout;
    auto* title = new QLineEdit(c_->settings().value("window_title").toString()), *status = new QLineEdit(c_->settings().value("status_bar").toString());
    title->setPlaceholderText("built in");
    status->setPlaceholderText("built in");
    form->addRow("Window title", title);
    form->addRow("Status bar", status);
    layout->addLayout(form);
    apply_.push_back([this, table, title, status] {
        std::vector<Column> columns;
        for (int r = 0; r < table->rowCount(); ++r)
            columns.push_back({table->item(r, 0)->text(), table->item(r, 1)->text(), std::max(20, table->item(r, 2)->text().toInt()), table->item(r, 3)->checkState() == Qt::Checked});
        saveColumns(c_->settings(), columns);
        c_->settings().setValue("window_title", title->text());
        c_->settings().setValue("status_bar", status->text());
    });
    return page;
}

QWidget* PreferencesDialog::libraryPage() {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(new QLabel("Music folders. Changes in them are noticed by themselves."));
    auto* list = new QListWidget;
    list->setObjectName("folders");
    for (auto& f : c_->library().folders()) list->addItem(qt(f));
    layout->addWidget(list, 1);
    auto* row = new QHBoxLayout;
    auto *add = new QPushButton("Add..."), *remove = new QPushButton("Remove"), *scan = new QPushButton("Rescan");
    for (auto* b : {add, remove, scan}) row->addWidget(b);
    row->addStretch();
    layout->addLayout(row);
    auto* note = new QLabel(QString("%1 tracks").arg(c_->library().tracks()->size()));
    layout->addWidget(note);
    connect(add, &QPushButton::clicked, page, [this, list] {
        const QString f = QFileDialog::getExistingDirectory(this, "Add music folder");
        if (!f.isEmpty() && list->findItems(f, Qt::MatchExactly).isEmpty()) list->addItem(f);
    });
    connect(remove, &QPushButton::clicked, page, [list] { delete list->currentItem(); });
    connect(scan, &QPushButton::clicked, c_, &Controller::rescan);
    connect(c_, &Controller::scanProgress, note, [this, note](qulonglong done, qulonglong total) {
        note->setText(total ? QString("Reading %1 of %2 files").arg(done).arg(total) : QString("%1 tracks").arg(c_->library().tracks()->size()));
    });
    apply_.push_back([this, list] {
        std::vector<std::string> now;
        for (int i = 0; i < list->count(); ++i) now.push_back(std8(list->item(i)->text()));
        const auto before = c_->library().folders();
        bool changed = false;
        try {
            for (auto& f : before) if (std::find(now.begin(), now.end(), f) == now.end()) { c_->library().removeFolder(f); changed = true; }
            for (auto& f : now) if (std::find(before.begin(), before.end(), f) == before.end()) { c_->library().addFolder(f); changed = true; }
        } catch (const std::exception& e) { QMessageBox::warning(this, "Media Library", qt(e.what())); }
        if (changed) { c_->watchFolders(); c_->rescan(); }
    });
    return page;
}

QWidget* PreferencesDialog::playbackPage() {
    QSettings& s = c_->settings();
    auto* page = new QWidget;
    auto* form = new QFormLayout(page);
    auto* mode = new QComboBox;
    mode->addItems({"None", "Track gain", "Album gain"});
    mode->setCurrentIndex(s.value("replaygain/mode", 0).toInt());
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
    auto* follow = new QCheckBox("Cursor follows playback");
    follow->setChecked(s.value("cursor_follows_playback", true).toBool());
    form->addRow("ReplayGain", mode);
    form->addRow("Preamp with ReplayGain info", with);
    form->addRow("Preamp without", without);
    form->addRow(clipping);
    form->addRow(follow);
    apply_.push_back([this, mode, with, without, clipping, follow] {
        QSettings& now = c_->settings();
        const QVariantList before{now.value("replaygain/mode", 0).toInt(), now.value("replaygain/preamp", 0).toDouble(), now.value("replaygain/preamp_without", 0).toDouble(), now.value("replaygain/prevent_clipping", true).toBool()};
        const QVariantList after{mode->currentIndex(), with->value(), without->value(), clipping->isChecked()};
        now.setValue("cursor_follows_playback", follow->isChecked());
        if (before == after) return; // applying it interrupts playback for a moment
        now.setValue("replaygain/mode", after[0]);
        now.setValue("replaygain/preamp", after[1]);
        now.setValue("replaygain/preamp_without", after[2]);
        now.setValue("replaygain/prevent_clipping", after[3]);
        c_->applyReplayGain();
    });
    return page;
}

QWidget* PreferencesDialog::outputPage() {
    auto* page = new QWidget;
    auto* form = new QFormLayout(page);
    auto* device = new QComboBox;
    device->setObjectName("device");
    device->addItem("Default", "");
    try {
        for (auto& d : audio::listDevices()) device->addItem(qt(d.description.empty() ? d.name : d.name + " (" + d.description + ")"), qt(d.name));
    } catch (const std::exception&) {}
    device->addItem("JACK", "jack");
    const QString current = c_->settings().value("device").toString();
    if (device->findData(current) < 0) device->addItem(current, current);
    device->setCurrentIndex(device->findData(current));
    device->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    form->addRow("Device", device);
    auto* note = new QLabel("Devices whose name starts with hw: get the samples of a file unchanged, as long as\n"
                            "the volume is at 0 dB and ReplayGain is off. Other programs cannot use them meanwhile.");
    note->setWordWrap(true);
    form->addRow(note);
    apply_.push_back([this, device] {
        const QString now = device->currentData().toString();
        if (now == c_->settings().value("device").toString()) return;
        c_->settings().setValue("device", now);
        c_->restartOutput();
    });
    return page;
}

} // namespace lv::ui
