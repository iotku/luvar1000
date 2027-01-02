#include "preference_pages.h"
#include "columns/interface.h"
#include "album_list.h"
#include "facets.h"
#include "file_types.h"
#include "library_actions.h"
#include "playlist_columns.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace lv::ui {

namespace {
constexpr int kSort = Qt::UserRole, kStyle = Qt::UserRole + 1, kLists = Qt::UserRole + 2, kExcept = Qt::UserRole + 3, kPinned = Qt::UserRole + 4; // of the name
constexpr const char* kSides[] = {"Left", "Centre", "Right"};
struct SideDelegate : QStyledItemDelegate { // a list of those three
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override {
        auto* box = new QComboBox(parent);
        for (auto* s : kSides) box->addItem(s);
        return box;
    }
};

void store(QSettings& s, const QString& key, const QVariant& value, const QVariant& usual) { if (value == usual) s.remove(key); else s.setValue(key, value); }
QLabel* note(const QString& text) { auto* l = new QLabel(text); l->setWordWrap(true); return l; }

std::vector<PatternTable::Row> rowsOf(const std::vector<Column>& columns) {
    std::vector<PatternTable::Row> out;
    for (auto& c : columns) out.push_back({c.title, c.format, c.width, c.right, c.centre, true, c.sort, c.style, c.lists, c.except, c.pinned});
    return out;
}
std::vector<PatternTable::Row> rowsOf(const std::vector<Pattern>& patterns) {
    std::vector<PatternTable::Row> out;
    for (auto& p : patterns) out.push_back({p.title, p.format});
    return out;
}
} // namespace

// A table of patterns

PatternTable::PatternTable(const char* name, bool columns, int most, int least, QWidget* parent) : QWidget(parent), table_(new QTableWidget(0, columns ? 4 : 2)), columns_(columns), fresh_(columns ? "%title%" : "%genre%") {
    table_->setObjectName(name);
    table_->setHorizontalHeaderLabels({"Name", "Pattern", "Width", "Alignment"});
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->setColumnWidth(0, 150);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
    if (columns) table_->setItemDelegateForColumn(3, new SideDelegate(table_));
    connect(table_, &QTableWidget::itemChanged, this, &PatternTable::changed);
    auto* row = new QHBoxLayout;
    std::vector<QPushButton*> all;
    const auto button = [&](const QString& text, auto action) { auto* b = new QPushButton(text); connect(b, &QPushButton::clicked, this, action); row->addWidget(b); all.push_back(b); };
    button("Add", [this] { add({columns_ ? "New column" : "New", fresh_}); emit changed(); table_->setCurrentCell(table_->rowCount() - 1, 0); table_->editItem(table_->currentItem()); });
    button("Remove", [this] { table_->removeRow(table_->currentRow()); emit changed(); });
    button("Up", [this] { move(-1); });
    button("Down", [this] { move(1); });
    row->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(table_, 1);
    layout->addLayout(row);
    const auto usable = [this, all, most, least] { all[0]->setEnabled(table_->rowCount() < most); all[1]->setEnabled(table_->rowCount() > least); };
    usable();
    connect(table_->model(), &QAbstractItemModel::rowsInserted, this, usable);
    connect(table_->model(), &QAbstractItemModel::rowsRemoved, this, usable);
}
void PatternTable::add(const Row& row) {
    const QSignalBlocker quiet(table_); // until the row is whole
    const int r = table_->rowCount();
    table_->insertRow(r);
    auto* name = new QTableWidgetItem(row.name);
    if (columns_) name->setCheckState(row.shown ? Qt::Checked : Qt::Unchecked);
    name->setData(kSort, row.sort);
    name->setData(kStyle, row.style);
    name->setData(kLists, row.lists);
    name->setData(kExcept, row.except);
    name->setData(kPinned, row.pinned);
    table_->setItem(r, 0, name);
    table_->setItem(r, 1, new QTableWidgetItem(row.pattern));
    if (!columns_) return;
    table_->setItem(r, 2, new QTableWidgetItem(QString::number(row.width)));
    table_->setItem(r, 3, new QTableWidgetItem(kSides[row.right ? 2 : row.centre ? 1 : 0]));
}
PatternTable::~PatternTable() { table_->disconnect(this); table_->model()->disconnect(this); } // they still tell of rows while they go
void PatternTable::addScripts() {
    auto *sort = new QLineEdit, *style = new QLineEdit, *lists = new QLineEdit;
    auto* except = new QComboBox;
    auto* pinned = new QCheckBox("Pin to the menu of the headers");
    pinned->setObjectName("column_pinned");
    lists->setObjectName("column_lists");
    lists->setPlaceholderText("all");
    lists->setToolTip("Names of playlists with ; between them. * stands for any text");
    except->setObjectName("column_except");
    except->addItems({"Only in", "Not in"});
    sort->setObjectName("column_sort");
    sort->setPlaceholderText("as it is shown");
    style->setObjectName("column_style");
    style->setPlaceholderText("as all columns");
    auto* form = new QFormLayout;
    form->addRow("Sorted by", sort);
    form->addRow("Colours", style);
    auto* where = new QHBoxLayout;
    where->addWidget(except);
    where->addWidget(lists, 1);
    form->addRow("Playlists", where);
    form->addRow("", pinned);
    static_cast<QVBoxLayout*>(layout())->addLayout(form);
    const auto show = [=, this] {
        auto* i = table_->currentRow() < 0 ? nullptr : table_->item(table_->currentRow(), 0);
        except->setEnabled(i);
        pinned->setEnabled(i);
        pinned->setChecked(i && i->data(kPinned).toBool());
        except->setCurrentIndex(i && i->data(kExcept).toBool());
        for (auto [edit, role] : {std::pair{sort, kSort}, {style, kStyle}, {lists, kLists}}) { edit->setEnabled(i); edit->setText(i ? i->data(role).toString() : ""); }
    };
    connect(table_, &QTableWidget::currentCellChanged, this, show);
    connect(table_->model(), &QAbstractItemModel::modelReset, this, show);
    connect(except, &QComboBox::activated, this, [this](int i) { if (table_->currentRow() >= 0) table_->item(table_->currentRow(), 0)->setData(kExcept, i == 1); });
    connect(pinned, &QCheckBox::clicked, this, [this](bool on) { if (table_->currentRow() >= 0) table_->item(table_->currentRow(), 0)->setData(kPinned, on); });
    for (auto [edit, role] : {std::pair{sort, kSort}, {style, kStyle}, {lists, kLists}})
        connect(edit, &QLineEdit::textEdited, this, [this, role = role](const QString& text) { if (table_->currentRow() >= 0) table_->item(table_->currentRow(), 0)->setData(role, text); });
    show();
}
void PatternTable::move(int by) {
    const int r = table_->currentRow(), to = r + by;
    if (r < 0 || to < 0 || to >= table_->rowCount()) return;
    const QSignalBlocker quiet(table_);
    for (int c = 0; c < table_->columnCount(); ++c) { auto *a = table_->takeItem(r, c), *b = table_->takeItem(to, c); table_->setItem(r, c, b); table_->setItem(to, c, a); }
    table_->setCurrentCell(to, table_->currentColumn());
}
void PatternTable::setRows(const std::vector<Row>& rows) { table_->setRowCount(0); for (auto& r : rows) add(r); }
std::vector<PatternTable::Row> PatternTable::rows() const {
    std::vector<Row> out;
    for (int r = 0; r < table_->rowCount(); ++r) {
        Row row{table_->item(r, 0)->text(), table_->item(r, 1)->text()};
        if (columns_) { row.width = std::max(20, table_->item(r, 2)->text().toInt()); row.right = table_->item(r, 3)->text() == kSides[2]; row.centre = table_->item(r, 3)->text() == kSides[1]; row.shown = table_->item(r, 0)->checkState() == Qt::Checked; row.sort = table_->item(r, 0)->data(kSort).toString(); row.style = table_->item(r, 0)->data(kStyle).toString(); row.lists = table_->item(r, 0)->data(kLists).toString(); row.except = table_->item(r, 0)->data(kExcept).toBool(); row.pinned = table_->item(r, 0)->data(kPinned).toBool(); }
        if (columns_ || !row.pattern.trimmed().isEmpty()) out.push_back(row);
    }
    return out;
}

// Playlist View

PlaylistViewPage::PlaylistViewPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), columns_(new PatternTable("columns", true)), schemes_(new PatternTable("schemes", false, 100, 0)), grouping_(new QComboBox), group_(new QLineEdit) {
    grouping_->setObjectName("grouping");
    group_->setObjectName("group");
    group_->setPlaceholderText("no headers");
    connect(group_, &QLineEdit::textChanged, this, &PlaylistViewPage::showGroupings);
    connect(schemes_, &PatternTable::changed, this, &PlaylistViewPage::showGroupings);
    connect(grouping_, &QComboBox::activated, this, [this](int i) { if (i < grouping_->count() - 1) chooseGrouping(grouping_->itemData(i).toString()); else group_->setFocus(); });
    auto* columns = new QGroupBox("Columns");
    auto* in = new QVBoxLayout(columns);
    in->addWidget(columns_);
    in->addWidget(note("Those with a tick are shown. <b>&lt;</b>text<b>&gt;</b> in a pattern is dimmed and <b>&gt;</b>text<b>&lt;</b> highlighted, more so with two or three of them. <b>$rgb(255,128,0)</b> gives what follows a colour, and <b>$rgb()</b> ends that. " + QString(kCover) + " shows album covers."));
    auto* headers = new QGroupBox("Grouping");
    auto* form = new QFormLayout(headers);
    form->addRow("Headers", grouping_);
    form->addRow("Pattern", group_);
    if (columns::active(c_->settings())) {
        for (QWidget* w : std::initializer_list<QWidget*>{grouping_, group_}) form->setRowVisible(w, false);
        levels_ = new QPlainTextEdit;
        levels_->setObjectName("group_levels");
        levels_->setPlaceholderText("no headers");
        levels_->setLineWrapMode(QPlainTextEdit::NoWrap);
        form->addRow("Patterns", levels_);
        form->addRow(note("One line for each level, the outermost first."));
        columns_->addScripts();
        script_ = new QPlainTextEdit;
        script_->setObjectName("playlist_style");
        script_->setLineWrapMode(QPlainTextEdit::NoWrap);
    }
    auto* colours = new QGroupBox("Colours of rows");
    if (script_) {
        auto* inside = new QVBoxLayout(colours);
        inside->addWidget(script_);
        inside->addWidget(note("For all columns; each can go on from there with a script of its own, below the list of columns. <b>$set_style(back,$rgb(40,40,60))</b> colours the background, <b>text</b> the text, both with a second colour for selected rows. "
                               "<b>$set_style(frame-bottom,1,$rgb(90,90,90))</b> draws a line, and <b>$if(%_is_group%,...)</b> is for the headers of groups."));
    }
    auto* own = new QGroupBox("Your own groupings");
    auto* below = new QVBoxLayout(own);
    schemes_->setMaximumHeight(150);
    below->addWidget(schemes_);
    below->addWidget(note("They can be chosen above, and with a right-click on the headers of a playlist."));
    auto* layout = new QVBoxLayout(this);
    if (levels_) { // more than fits below each other
        auto* tabs = new QTabWidget;
        for (auto& [box, name] : {std::pair{columns, "Columns"}, {headers, "Groups"}, {colours, "Colours"}}) {
            box->setTitle("");
            box->setFlat(true);
            tabs->addTab(box, name);
        }
        layout->addWidget(tabs);
        own->setParent(this);
        own->hide();
    } else {
        delete colours;
        layout->addWidget(columns, 5);
        layout->addWidget(headers);
        layout->addWidget(own, 2);
    }
    load();
    // Headers of the playlist, Quick setup or a theme may change it, too
    connect(c_, &Controller::styleChanged, this, [this] { if (state() == loaded_) load(); });
}
QStringList PlaylistViewPage::state() const {
    QStringList out{levels_ ? levels_->toPlainText() : group_->text(), script_ ? script_->toPlainText() : ""};
    for (auto& r : columns_->rows()) out << r.name << r.pattern << QString::number(r.width) << QString::number(r.right + 2 * r.centre + 4 * r.shown) << r.sort << r.style << r.lists << QString::number(r.except + 2 * r.pinned);
    for (auto& r : schemes_->rows()) out << r.name << r.pattern;
    return out;
}
void PlaylistViewPage::load() {
    auto rows = rowsOf(loadColumns(c_->settings()));
    for (auto& c : ownColumns(c_->settings()))
        if (std::none_of(rows.begin(), rows.end(), [&](auto& r) { return r.name == c.title && r.pattern == c.format; })) rows.push_back({c.title, c.format, c.width, c.right, c.centre, false, c.sort, c.style, c.lists, c.except, c.pinned});
    columns_->setRows(rows);
    schemes_->setRows(rowsOf(ownGroupings(c_->settings())));
    group_->setText(c_->settings().value("playlist_group").toString());
    if (levels_) levels_->setPlainText(c_->settings().value("playlist_group").toString());
    if (script_) script_->setPlainText(c_->settings().value("playlist_style").toString());
    showGroupings();
    covered_ = covers();
    byDefault_ = !c_->settings().contains("playlist_cover");
    loaded_ = state();
}
bool PlaylistViewPage::covers() const {
    const auto rows = columns_->rows();
    return std::any_of(rows.begin(), rows.end(), [](auto& r) { return r.shown && r.pattern == kCover; });
}
void PlaylistViewPage::chooseGrouping(const QString& pattern) {
    if (byDefault_ && covers() == covered_ && pattern != group_->text()) { // as in the menu of the headers
        std::vector<Column> shown;
        auto rows = columns_->rows();
        for (auto& r : rows) if (r.shown) shown.push_back({r.name, r.pattern, r.width});
        const auto wanted = withCoverFor(pattern, shown, std::clamp(c_->settings().value("playlist_cover_width", 200).toInt(), 20, 1000));
        if (wanted.size() < shown.size()) std::erase_if(rows, [](auto& r) { return r.pattern == kCover; });
        else if (wanted.size() > shown.size()) {
            std::erase_if(rows, [](auto& r) { return r.pattern == kCover; });
            const auto at = std::find_if(rows.begin(), rows.end(), [](auto& r) { return !r.shown; });
            rows.insert(at, {wanted.back().title, kCover, wanted.back().width});
        }
        if (wanted.size() != shown.size()) columns_->setRows(rows);
        covered_ = covers();
    }
    group_->setText(pattern);
}
void PlaylistViewPage::showGroupings() {
    grouping_->clear();
    for (auto& g : builtInGroupings()) grouping_->addItem(g.title, g.format);
    for (auto& g : schemes_->rows()) grouping_->addItem(g.name, g.pattern);
    grouping_->addItem("Custom");
    const int at = grouping_->findData(group_->text());
    grouping_->setCurrentIndex(at < 0 ? grouping_->count() - 1 : at);
}
void PlaylistViewPage::reset() { // what the user made stays, hidden
    auto rows = rowsOf(defaultColumns());
    for (auto& r : columns_->rows()) if (!isBuiltIn({r.name, r.pattern, r.width})) { rows.push_back(r); rows.back().shown = false; }
    columns_->setRows(rows);
    group_->clear();
    if (levels_) levels_->clear();
    if (script_) script_->clear();
    covered_ = false;
    byDefault_ = true;
}
void PlaylistViewPage::apply() {
    if (covers() != covered_) c_->settings().setValue("playlist_cover", covers());
    else if (byDefault_) c_->settings().remove("playlist_cover");
    byDefault_ = !c_->settings().contains("playlist_cover");
    covered_ = covers();
    if (state() == loaded_) return;
    loaded_ = state();
    std::vector<Column> columns, own;
    for (auto& r : columns_->rows()) {
        const Column c{r.name, r.pattern, r.width, r.right, r.centre, r.sort.trimmed(), r.style.trimmed(), r.lists.trimmed(), r.except && !r.lists.trimmed().isEmpty(), r.pinned};
        if (r.shown) columns.push_back(c);
        if (!isBuiltIn(c) || c.pinned) own.push_back(c);
    }
    saveColumns(c_->settings(), columns);
    c_->settings().setValue("playlist_group", levels_ ? levels_->toPlainText().trimmed() : group_->text());
    if (script_) store(c_->settings(), "playlist_style", script_->toPlainText().trimmed(), "");
    storeOwnColumns(c_->settings(), own);
    std::vector<Pattern> schemes;
    for (auto& r : schemes_->rows()) schemes.push_back({r.name.trimmed().isEmpty() ? r.pattern : r.name, r.pattern});
    storeOwnGroupings(c_->settings(), schemes);
}

// Album List and Facets

LibraryViewPage::LibraryViewPage(Controller* controller, Kind kind, QWidget* parent)
    : QWidget(parent), c_(controller), kind_(kind), patterns_(new PatternTable(kind == Kind::Facets ? "facet_columns" : "album_views", false, kind == Kind::Facets ? int(Facets::kMost) : 100)),
      double_(new QComboBox), middle_(new QComboBox), send_(new QCheckBox("Send what is selected to the playlist")), activate_(new QCheckBox("Switch to that playlist")), list_(new QLineEdit) {
    const bool facets = kind == Kind::Facets;
    QSettings& s = c_->settings();
    auto* what = new QGroupBox(facets ? "Columns" : "Views");
    auto* in = new QVBoxLayout(what);
    in->addWidget(patterns_);
    in->addWidget(note(facets ? "A pattern that is only a field, such as %genre%, gives each of its values a row."
                              : "| separates the levels of the tree. The pattern " + QString(AlbumList::kFolders) + " stands for the folders on the disk."));
    QGroupBox* more = nullptr;
    if (!facets) {
        counts_ = new QCheckBox("Show how many files are inside");
        counts_->setObjectName("album_counts");
        counts_->setChecked(s.value(key("counts"), true).toBool());
        in->addWidget(counts_);
        more = new QGroupBox("Additional Sections");
        auto* around = new QVBoxLayout(more);
        auto* above = new QHBoxLayout;
        const QStringList shown = AlbumList::sections(s);
        for (auto& one : AlbumList::usualSections()) {
            auto* b = new QCheckBox(one.title);
            b->setObjectName(QString("album_section_") + one.id);
            b->setToolTip(one.note);
            b->setChecked(shown.contains(one.id));
            above->addWidget(b);
            sections_.push_back({one.id, b});
        }
        above->addStretch();
        around->addLayout(above);
        around->addWidget(note("Lists of albums above All Music. One with nothing in it is not shown."));
    }
    auto* clicks = new QGroupBox("Actions");
    auto* form = new QFormLayout(clicks);
    const auto choices = [&](QComboBox* box, const char* name, const QString& first, const QString& label) {
        box->setObjectName(key(name));
        box->addItem(first, "");
        for (auto& a : libraryActions()) box->addItem(a.title, a.id);
        box->setCurrentIndex(std::max(0, box->findData(s.value(key(name)).toString())));
        form->addRow(label, box);
    };
    choices(double_, "double_click", facets ? "Play" : "Open and close, or add a track to the current playlist", "Double-click, Enter");
    choices(middle_, "middle_click", "Nothing", "Middle click");
    double_->setItemData(0, "Plays the playlist below. Without it, tracks are added to the current playlist", Qt::ToolTipRole);
    auto* selection = new QGroupBox("Selection");
    auto* below = new QVBoxLayout(selection);
    auto* row = new QHBoxLayout;
    row->addWidget(send_);
    row->addWidget(list_, 1);
    below->addLayout(row);
    below->addWidget(activate_);
    send_->setObjectName(key("playlist"));
    list_->setObjectName(key("playlist_name"));
    activate_->setObjectName(key("playlist_show"));
    list_->setPlaceholderText(selectionPlaylist(facets).standard);
    send_->setChecked(s.value(key("playlist"), facets).toBool());
    list_->setText(s.value(key("playlist_name")).toString());
    activate_->setChecked(s.value(key("playlist_show"), true).toBool());
    for (QWidget* w : std::initializer_list<QWidget*>{list_, activate_}) { w->setEnabled(send_->isChecked()); connect(send_, &QCheckBox::toggled, w, &QWidget::setEnabled); }
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(what, 1);
    if (more) layout->addWidget(more);
    layout->addWidget(clicks);
    layout->addWidget(selection);
    patterns_->setRows(rowsOf(facets ? Facets::stored(s) : AlbumList::views(s)));
}
QString LibraryViewPage::key(const char* name) const { return QString(kind_ == Kind::Facets ? "facets/" : "album_list/") + name; }
void LibraryViewPage::reset() {
    const bool facets = kind_ == Kind::Facets;
    patterns_->setRows(rowsOf(facets ? Facets::usual() : AlbumList::usualViews()));
    double_->setCurrentIndex(0);
    middle_->setCurrentIndex(0);
    send_->setChecked(facets);
    list_->clear();
    activate_->setChecked(true);
    if (counts_) counts_->setChecked(true);
    for (auto& [id, b] : sections_) b->setChecked(true);
}
void LibraryViewPage::apply() {
    QSettings& s = c_->settings();
    std::vector<Pattern> patterns;
    for (auto& r : patterns_->rows()) patterns.push_back({r.name.trimmed().isEmpty() ? r.pattern : r.name, r.pattern});
    if (kind_ == Kind::Facets) Facets::store(s, patterns);
    else AlbumList::storeViews(s, patterns);
    store(s, key("double_click"), double_->currentData().toString(), "");
    store(s, key("middle_click"), middle_->currentData().toString(), "");
    store(s, key("playlist"), send_->isChecked(), kind_ == Kind::Facets);
    store(s, key("playlist_name"), list_->text().trimmed(), "");
    store(s, key("playlist_show"), activate_->isChecked(), true);
    if (counts_) store(s, key("counts"), counts_->isChecked(), true);
    if (sections_.empty()) return;
    QStringList shown;
    for (auto& [id, b] : sections_) if (b->isChecked()) shown.append(id);
    AlbumList::storeSections(s, shown);
}

// Shell Integration

ShellPage::ShellPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), add_(new QRadioButton("Add them to the current playlist")), replace_(new QRadioButton("Play them, instead of what is in the current playlist")),
      send_(new QRadioButton("Play them in the playlist")), list_(new QLineEdit), front_(new QCheckBox("Bring the window to the front")), types_(new QTreeWidget) {
    auto* open = new QGroupBox("When files are opened from the file manager or another program");
    auto* in = new QVBoxLayout(open);
    const QString how = c_->settings().value("shell/open").toString();
    add_->setObjectName("open_add");
    replace_->setObjectName("open_replace");
    send_->setObjectName("open_playlist");
    list_->setObjectName("open_name");
    front_->setObjectName("open_front");
    list_->setPlaceholderText(Controller::kOpened);
    list_->setText(c_->settings().value("shell/playlist").toString());
    (how == "replace" ? replace_ : how == "add" ? add_ : send_)->setChecked(true);
    front_->setChecked(c_->settings().value("shell/front", true).toBool());
    auto* row = new QHBoxLayout;
    row->addWidget(send_);
    row->addWidget(list_, 1);
    in->addLayout(row);
    in->addWidget(replace_);
    in->addWidget(add_);
    in->addWidget(front_);
    list_->setEnabled(send_->isChecked());
    connect(send_, &QRadioButton::toggled, list_, &QWidget::setEnabled);
    auto* kinds = new QGroupBox("File types that open with " APP_NAME);
    auto* below = new QVBoxLayout(kinds);
    types_->setObjectName("file_types");
    types_->setHeaderHidden(true);
    types_->setRootIsDecorated(false);
    types_->setAlternatingRowColors(true);
    const QString why = whyNoFileTypes();
    canChange_ = why.isEmpty();
    if (!canChange_) below->addWidget(note(why));
    below->addWidget(types_, 1);
    if (!canChange_) types_->hide();
    auto* buttons = new QHBoxLayout;
    for (const bool on : {true, false}) {
        auto* b = new QPushButton(on ? "All" : "None");
                connect(b, &QPushButton::clicked, this, [this, on] { for (int i = 0; i < types_->topLevelItemCount(); ++i) types_->topLevelItem(i)->setCheckState(0, on ? Qt::Checked : Qt::Unchecked); });
        buttons->addWidget(b);
        if (!canChange_) b->hide();
    }
    buttons->addStretch();
    below->addLayout(buttons);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(open);
    layout->addWidget(kinds, canChange_ ? 1 : 0);
    if (!canChange_) layout->addStretch();
    showTypes();
}
void ShellPage::showTypes() {
    types_->clear();
    if (!canChange_) return;
    for (auto& t : fileTypes()) {
        auto* i = new QTreeWidgetItem(types_, {t.title});
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        i->setCheckState(0, t.ours ? Qt::Checked : Qt::Unchecked);
        i->setData(0, Qt::UserRole, t.names);
        i->setData(0, Qt::UserRole + 1, t.ours);
        i->setToolTip(0, t.names.join('\n'));
    }
}
void ShellPage::reset() { send_->setChecked(true); list_->clear(); front_->setChecked(true); } // the file types are the desktop's
void ShellPage::apply() {
    QSettings& s = c_->settings();
    store(s, "shell/open", replace_->isChecked() ? "replace" : add_->isChecked() ? "add" : "", "");
    store(s, "shell/playlist", list_->text().trimmed(), "");
    store(s, "shell/front", front_->isChecked(), true);
    QStringList ours, others;
    for (int n = 0; n < types_->topLevelItemCount(); ++n) {
        auto* i = types_->topLevelItem(n);
        const bool on = i->checkState(0) == Qt::Checked;
        if (on != i->data(0, Qt::UserRole + 1).toBool()) (on ? ours : others) += i->data(0, Qt::UserRole).toStringList();
    }
    if (ours.isEmpty() && others.isEmpty()) return;
    try { setFileTypes(ours, others); } catch (const std::exception& e) { QMessageBox::warning(this, "Shell Integration", qt(e.what())); }
    showTypes(); // as it is now
}

SavedPasswordsPage::SavedPasswordsPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), list_(new QTreeWidget), remove_(new QPushButton("Remove")), unlock_(new QPushButton("Unlock...")), note_(new QLabel) {
    list_->setObjectName("saved_passwords");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setHeaderLabels({"Password for", "User name"});
    list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    remove_->setObjectName("remove_password");
    remove_->setToolTip("At once, not only after Apply");
    remove_->setEnabled(false);
    unlock_->setObjectName("unlock_passwords");
    unlock_->hide();
    note_->setObjectName("passwords_note");
    note_->setWordWrap(true);
    auto* row = new QHBoxLayout;
    row->addWidget(remove_);
    row->addWidget(unlock_);
    row->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Saved passwords"));
    layout->addWidget(list_, 1);
    layout->addLayout(row);
    layout->addWidget(note_);
    connect(list_, &QTreeWidget::currentItemChanged, this, [this](auto* i) { remove_->setEnabled(i); });
    connect(remove_, &QPushButton::clicked, this, [this] {
        const int i = list_->indexOfTopLevelItem(list_->currentItem());
        if (i < 0) return;
        c_->secrets().remove(keys_[size_t(i)], [self = QPointer(this)](Secrets::Result r) { if (self && r != Secrets::Result::Good) self->reload(); });
    });
    connect(unlock_, &QPushButton::clicked, this, [this] {
        c_->secrets().unlock([self = QPointer(this), c = c_](Secrets::Result r) {
            if (r == Secrets::Result::Good) c->findProxyPassword(true);
            if (self) self->reload();
        });
    });
    connect(&c_->secrets(), &Secrets::changed, this, [this] { if (isVisible()) reload(); });
}
void SavedPasswordsPage::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    reload();
}
void SavedPasswordsPage::reload() {
    c_->secrets().list([self = QPointer(this)](Secrets::Result r, const std::vector<SecretKey>& keys) { if (self) self->show(r, keys); });
}
void SavedPasswordsPage::show(Secrets::Result result, const std::vector<SecretKey>& keys) {
    keys_ = keys;
    list_->clear();
    for (auto& k : keys) new QTreeWidgetItem(list_, {k.shown(), k.user});
    remove_->setEnabled(list_->currentItem());
    unlock_->setVisible(result == Secrets::Result::Locked);
    note_->setText(result == Secrets::Result::Missing ? "There is no password store here, such as KWallet or GNOME Keyring."
                   : result == Secrets::Result::Locked ? "The password store is locked and does not tell what is in it."
                   : keys.empty() ? "No passwords are saved." : "They are in the password store of the desktop.");
}

} // namespace lv::ui
