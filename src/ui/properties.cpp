#include "properties.h"
#include "core/statistics.h"
#include "convert/gain_scan.h"
#include "file_pictures.h"
#include "gain_page.h"

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <set>

namespace lv::ui {

namespace {
constexpr const char* kCommon[] = {"artist", "title", "album", "date", "genre", "composer", "performer", "album artist", "tracknumber", "totaltracks", "discnumber", "totaldiscs", "comment"};
const QString kMixed = "«multiple values»";
QString joined(const core::Track& t, const std::string& name) {
    QStringList all;
    for (auto& v : t.values(name)) all.append(qt(v));
    return all.join("; ");
}
} // namespace

std::vector<Property> metadata(const std::vector<core::TrackRef>& tracks) {
    std::vector<std::string> names(std::begin(kCommon), std::end(kCommon));
    std::set<std::string> known(names.begin(), names.end());
    for (auto& t : tracks) for (auto& [name, value] : t->tags) if (known.insert(std::string(name)).second) names.emplace_back(name);
    std::vector<Property> out;
    for (auto& name : names) {
        const QString value = joined(*tracks[0], name);
        const bool mixed = std::any_of(tracks.begin(), tracks.end(), [&](auto& t) { return joined(*t, name) != value; });
        out.push_back({qt(name), mixed ? kMixed : value, mixed});
    }
    return out;
}

std::vector<Section> details(const std::vector<core::TrackRef>& tracks) {
    if (tracks.empty()) return {};
    const core::Track& first = *tracks[0];
    const bool several = tracks.size() > 1;
    std::vector<Section> out;
    // What all have in common. Looks no further than to the first that differs
    const auto add = [&](const QString& name, auto value, bool alsoMixed) {
        const auto is = value(first);
        if (!several && is == "?") return; // unknown
        const bool mixed = std::any_of(tracks.begin() + 1, tracks.end(), [&](auto& t) { return value(*t) != is; });
        if (!mixed && !is.empty()) out.back().all.push_back({name, qt(is)});
        else if (mixed && alsoMixed) out.back().all.push_back({name, kMixed, true});
    };
    const auto field = [&](const char* name, const char* format, bool alsoMixed = false) { add(name, [f = core::TitleFormat(format)](const core::Track& t) { return f(t); }, alsoMixed); };
    const auto put = [&](const QString& name, const QString& value) { out.back().all.push_back({name, value}); };

    out.push_back({"Location", {}});
    field("File name", "%filename_ext%");
    field("Folder", "$directory_path(%path%)", true);
    field("Path", "%path%");
    if (!several) field("Subsong", "%subsong%");
    add("Cue sheet", [](const core::Track& t) { return std::string(t.sheet()); }, false);
    if (several) {
        std::set<std::string> files; // tracks may share one
        int64_t size = 0;
        for (auto& t : tracks) if (files.emplace(t->path).second) size += std::max<int64_t>(0, t->size);
        put("Size", QString("%1 (%2 bytes)").arg(qt(core::formatSize(size))).arg(size));
    } else field("Size", "%filesize_natural% (%filesize% bytes)");
    field("Modified", "%last_modified%");
    field("Added", "%added%");

    out.push_back({"General", {}});
    double length = 0;
    for (auto& t : tracks) length += t->length;
    if (several) put("Tracks", QString::number(tracks.size()));
    put("Duration", qt(core::formatTime(length, !several)));
    std::vector<std::string> names;
    for (auto& t : tracks) for (auto& [name, value] : t->info) if (std::find(names.begin(), names.end(), std::string_view(name)) == names.end()) names.emplace_back(name);
    for (auto& n : names) add(qt(n), [&](const core::Track& t) { return std::string(t.information(n).value_or("")); }, true);

    out.push_back({"ReplayGain", {}});
    for (auto& [name, tag] : std::initializer_list<std::pair<const char*, const char*>>{{"Track gain", "replaygain_track_gain"}, {"Album gain", "replaygain_album_gain"}, {"Track peak", "replaygain_track_peak"}, {"Album peak", "replaygain_album_peak"}})
        add(name, [tag = tag](const core::Track& t) { const auto v = t.values(tag); return v.empty() ? std::string() : v[0]; }, true);

    out.push_back({"Playback Statistics", {}});
    int64_t plays = 0, earliest = 0, latest = 0;
    for (auto& t : tracks)
        if (const auto s = core::statistics().get(*t); s.plays) {
            plays += s.plays;
            if (!earliest || s.first < earliest) earliest = s.first;
            latest = std::max<int64_t>(latest, s.last);
        }
    if (plays) {
        put("Played", plays == 1 ? "once" : QString("%1 times").arg(plays));
        put("First played", qt(core::formatDate(earliest)));
        put("Last played", qt(core::formatDate(latest)));
    }
    add("Rating", [](const core::Track& t) { const auto stars = core::trackField(t, "rating_stars"); return stars.truth ? stars.text : std::string(); }, true);
    std::erase_if(out, [](auto& s) { return s.all.empty(); });
    return out;
}

std::vector<std::string> splitValues(const std::string& name, const QString& text) {
    // A single-valued comment may well hold a semicolon.
    if (name == "comment") return text.isEmpty() ? std::vector<std::string>{} : std::vector{std8(text)};
    std::vector<std::string> out;
    for (auto& v : text.split(';')) if (!v.trimmed().isEmpty()) out.push_back(std8(v.trimmed()));
    return out;
}
std::optional<std::map<QString, QString>> readFields(const QString& pattern, const QString& text) {
    static const QRegularExpression field("%([^%]*)%");
    QString expression = "^";
    QStringList names;
    qsizetype at = 0;
    for (auto i = field.globalMatch(pattern); i.hasNext();) {
        const auto m = i.next();
        expression += QRegularExpression::escape(pattern.mid(at, m.capturedStart() - at));
        const QString name = m.captured(1).trimmed().toLower();
        expression += name == "tracknumber" || name == "discnumber" || name == "date" ? "(\\d.*?)" : "(.+?)"; // they begin with a digit
        names.append(name);
        at = m.capturedEnd();
    }
    expression += QRegularExpression::escape(pattern.mid(at)) + "$";
    const auto m = QRegularExpression(expression).match(text);
    if (names.isEmpty() || !m.hasMatch()) return {};
    std::map<QString, QString> out;
    for (qsizetype i = 0; i < names.size(); ++i) if (!names[i].isEmpty()) out[names[i]] = m.captured(int(i) + 1).trimmed();
    return out;
}
std::vector<std::pair<int, int>> numbered(const std::vector<core::TrackRef>& tracks) {
    std::map<std::string, int> counts;
    std::vector<std::pair<int, int>> out;
    const auto folder = [](auto& t) { const std::string p = t->path; return p.substr(0, p.rfind('/') + 1); };
    for (auto& t : tracks) out.push_back({++counts[folder(t)], 0});
    for (size_t i = 0; i < tracks.size(); ++i) out[i].second = counts[folder(tracks[i])];
    return out;
}

PropertiesDialog::PropertiesDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(std::move(tracks)), table_(new QTableWidget(0, 2)), pictures_(new PicturesPage(tracks_)), gains_(new GainPage(tracks_)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("properties");
    setWindowTitle(tracks_.size() == 1 ? "Properties" : QString("Properties of %1 tracks").arg(tracks_.size()));
    resize(560, 520);
    std::set<std::string> files;
    for (auto& t : tracks_) files.insert(t->path);
    files_ = files.size();
    table_->setObjectName("tags");
    table_->setHorizontalHeaderLabels({"Name", "Value"});
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setColumnWidth(0, 160);
    table_->verticalHeader()->hide();
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    for (auto& p : ui::metadata(tracks_)) {
        if (convert::isGainTag(std8(p.name))) continue; // on a page of its own
        Field f{p.name, {}, {}};
        for (auto& t : tracks_) f.before.append(joined(*t, std8(p.name)));
        f.now = f.before;
        addRow(f);
    }
    connect(table_, &QTableWidget::cellChanged, this, &PropertiesDialog::edited);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int r, int column) { if (!column && !fields_[size_t(r)].name.isEmpty()) edit(r); });
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        QMenu menu;
        fillTools(&menu);
        menu.exec(table_->viewport()->mapToGlobal(at));
    });
    const auto key = [this](QKeySequence keys, auto action) {
        auto* a = new QAction(table_);
        a->setShortcut(keys);
        a->setShortcutContext(Qt::WidgetShortcut);
        connect(a, &QAction::triggered, this, action);
        table_->addAction(a);
    };
    key(QKeySequence::Copy, &PropertiesDialog::copy);
    key(QKeySequence::Paste, &PropertiesDialog::paste);
    key(QKeySequence::Delete, &PropertiesDialog::clearChosen);

    auto* details = new QTableWidget(0, 2);
    details->setHorizontalHeaderLabels({"Name", "Value"});
    details->horizontalHeader()->setStretchLastSection(true);
    details->setColumnWidth(0, 160);
    details->verticalHeader()->hide();
    details->setEditTriggers(QAbstractItemView::NoEditTriggers);
    details->setObjectName("details");
    const auto line = [details](const QString& name, const QString& value) {
        const int r = details->rowCount();
        details->insertRow(r);
        details->setItem(r, 0, new QTableWidgetItem(name));
        details->setItem(r, 1, new QTableWidgetItem(value));
        return details->item(r, 0);
    };
    for (auto& s : ui::details(tracks_)) {
        if (QString(s.name) == "ReplayGain") continue; // has its own tab
        auto* heading = line(s.name, "");
        QFont f = details->font();
        f.setBold(true);
        heading->setFont(f);
        for (auto& p : s.all) line(p.name, p.value);
    }

    auto* metadata = new QWidget;
    auto* column = new QVBoxLayout(metadata);
    column->addWidget(table_);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Several values are separated by “; ”. An empty value removes a field."), 1);
    column->addLayout(row);
    auto* tabs = new QTabWidget;
    tabs->addTab(metadata, "Metadata");
    tabs->addTab(details, "Details");
    tabs->addTab(gains_, "ReplayGain");
    tabs->addTab(pictures_, "Artwork");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
    auto* tools = new QPushButton("Tools");
    tools->setObjectName("tools");
    tools->setAutoDefault(false);
    auto* menu = new QMenu(tools);
    tools->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] { menu->clear(); fillTools(menu); });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { apply(); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &PropertiesDialog::apply);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(tabs);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(tools);
    bottom->addWidget(buttons, 1);
    layout->addLayout(bottom);
}

void PropertiesDialog::addRow(const Field& field) {
    const QSignalBlocker quiet(table_);
    const int r = table_->rowCount();
    table_->insertRow(r);
    auto* n = new QTableWidgetItem(field.name);
    if (!field.name.isEmpty()) n->setFlags(n->flags() & ~Qt::ItemIsEditable);
    table_->setItem(r, 0, n);
    table_->setItem(r, 1, new QTableWidgetItem);
    fields_.push_back(field);
    showRow(r);
}
void PropertiesDialog::showRow(int r) {
    const QSignalBlocker quiet(table_);
    const Field& f = fields_[size_t(r)];
    const bool mixed = std::any_of(f.now.begin(), f.now.end(), [&](auto& v) { return v != f.now[0]; });
    auto* v = table_->item(r, 1);
    v->setText(mixed ? kMixed : f.now[0]);
    v->setForeground(palette().color(mixed ? QPalette::Disabled : QPalette::Active, QPalette::Text));
    QFont font = table_->font();
    font.setBold(f.now != f.before); // not written yet
    v->setFont(font);
    v->setToolTip(mixed ? QStringList(f.now.mid(0, 20)).join('\n') : "");
}
void PropertiesDialog::edited(int r, int column) {
    Field& f = fields_[size_t(r)];
    if (!column) f.name = table_->item(r, 0)->text().trimmed().toLower();
    else if (const QString text = table_->item(r, 1)->text(); text != kMixed) for (auto& v : f.now) v = text;
    if (column) showRow(r);
}
int PropertiesDialog::row(const QString& name) {
    for (size_t i = 0; i < fields_.size(); ++i) if (fields_[i].name == name) return int(i);
    const QStringList none(qsizetype(tracks_.size()), "");
    addRow({name, none, none});
    return int(fields_.size()) - 1;
}
void PropertiesDialog::setValues(const QString& name, const QStringList& values) {
    const int r = row(name);
    for (qsizetype i = 0; i < values.size() && i < fields_[size_t(r)].now.size(); ++i) if (!values[i].isNull()) fields_[size_t(r)].now[i] = values[i];
    showRow(r);
}
std::vector<int> PropertiesDialog::chosen() const {
    std::vector<int> out;
    for (auto& i : table_->selectionModel()->selectedRows()) out.push_back(i.row());
    std::sort(out.begin(), out.end());
    return out;
}
void PropertiesDialog::clearChosen() { for (const int r : chosen()) { for (auto& v : fields_[size_t(r)].now) v.clear(); showRow(r); } }

void PropertiesDialog::copy() const { // a line for each field that is the same in all tracks
    QStringList lines;
    for (const int r : chosen())
        if (const Field& f = fields_[size_t(r)]; !f.name.isEmpty() && table_->item(r, 1)->text() != kMixed) lines.append(f.name + ": " + QString(f.now[0]).replace('\n', ' '));
    if (!lines.isEmpty()) QGuiApplication::clipboard()->setText(lines.join('\n'));
}
void PropertiesDialog::paste() {
    static const QRegularExpression field("^([^:\\n]{1,60}): (.*)$");
    const QString text = QGuiApplication::clipboard()->text().trimmed();
    if (text.isEmpty()) return;
    std::vector<std::pair<QString, QString>> fields;
    for (auto& line : text.split('\n')) {
        const auto m = field.match(line);
        if (!m.hasMatch()) { fields.clear(); break; }
        fields.push_back({m.captured(1).trimmed().toLower(), m.captured(2).trimmed()});
    }
    if (const auto rows = chosen(); fields.empty()) // some text: into what is selected
        for (const int r : rows) { for (auto& v : fields_[size_t(r)].now) v = QString(text).replace('\n', ' '); showRow(r); }
    for (auto& [name, value] : fields) setValues(name, QStringList(qsizetype(tracks_.size()), value));
}

void PropertiesDialog::edit(int r) {
    auto* d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setObjectName("edit_values");
    d->setWindowTitle("Edit " + fields_[size_t(r)].name);
    d->resize(520, 360);
    const Field& f = fields_[size_t(r)];
    auto* one = new QPlainTextEdit;
    one->setObjectName("single");
    const bool mixed = std::any_of(f.now.begin(), f.now.end(), [&](auto& v) { return v != f.now[0]; });
    if (!mixed) one->setPlainText(f.now[0]);
    else one->setPlaceholderText("The tracks have different values. What is written here replaces them");
    auto* tabs = new QTabWidget;
    tabs->addTab(one, "Single value");
    QTableWidget* all = nullptr;
    if (tracks_.size() > 1 && each()) {
        all = new QTableWidget(int(tracks_.size()), 2);
        all->setObjectName("individual");
        all->setHorizontalHeaderLabels({"Track", "Value"});
        all->horizontalHeader()->setStretchLastSection(true);
        all->setColumnWidth(0, 230);
        all->verticalHeader()->hide();
        static const core::TitleFormat name("%filename_ext%");
        for (int i = 0; i < int(tracks_.size()); ++i) {
            auto* n = new QTableWidgetItem(qt(name(*tracks_[size_t(i)])));
            n->setFlags(n->flags() & ~Qt::ItemIsEditable);
            all->setItem(i, 0, n);
            all->setItem(i, 1, new QTableWidgetItem(f.now[i]));
        }
        tabs->addTab(all, "Individual values");
        if (mixed) tabs->setCurrentIndex(1);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [=, this] {
        if (auto* editor = d->focusWidget(); editor && all && all->isAncestorOf(editor)) all->setFocus(); // finishes an open edit
        auto& now = fields_[size_t(r)].now;
        if (all && tabs->currentWidget() == all) for (int i = 0; i < all->rowCount(); ++i) now[i] = all->item(i, 1)->text();
        else if (const QString text = one->toPlainText(); !mixed || !text.isEmpty()) for (auto& v : now) v = text;
        showRow(r);
        d->accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    auto* layout = new QVBoxLayout(d);
    layout->addWidget(tabs);
    layout->addWidget(buttons);
    d->open();
}

void PropertiesDialog::fillTools(QMenu* menu) {
    const auto rows = chosen();
    const QString shared = "Some of these tracks are in one file, which has only one set of tags";
    const auto add = [&](const QString& name, bool on, auto action) { auto* a = menu->addAction(name, this, action); a->setEnabled(on); return a; };
    add("Edit...", rows.size() == 1 && !fields_[size_t(rows[0])].name.isEmpty(), [this, rows] { edit(rows[0]); });
    add("Copy fields", !rows.empty(), [this] { copy(); });
    add("Paste fields", !QGuiApplication::clipboard()->text().isEmpty(), [this] { paste(); });
    add("Remove fields", !rows.empty(), [this] { clearChosen(); });
    menu->addSeparator();
    add("Add field", true, [this] {
        const QStringList none(qsizetype(tracks_.size()), "");
        addRow({"", none, none});
        table_->editItem(table_->item(table_->rowCount() - 1, 0));
    });
    menu->setToolTipsVisible(true);
    auto* numbers = add("Auto track number", each(), [this] {
        QStringList number, total;
        for (auto& [n, of] : numbered(tracks_)) { number.append(QString::number(n)); total.append(QString::number(of)); }
        setValues("tracknumber", number);
        setValues("totaltracks", total);
    });
    auto* fill = add("Automatically fill values...", each(), [this] { fillFrom(); });
    if (!each()) for (auto* a : {numbers, fill}) a->setToolTip(shared);
    menu->addSeparator();
    add("Discard changes", std::any_of(fields_.begin(), fields_.end(), [](auto& f) { return f.now != f.before; }), [this] {
        for (size_t i = 0; i < fields_.size(); ++i) { fields_[i].now = fields_[i].before; showRow(int(i)); }
    });
}
void PropertiesDialog::fillFrom() {
    auto* d = new FillDialog(c_, tracks_, this);
    connect(d, &QDialog::accepted, this, [this, d] { for (auto& [name, values] : d->values()) setValues(name, values); });
    d->open();
}

void PropertiesDialog::apply() {
    if (auto* editor = focusWidget(); editor && table_->isAncestorOf(editor)) table_->setFocus(); // finishes an open edit
    auto pictures = pictures_->take();
    auto gains = gains_->take();
    std::vector<std::pair<core::Track, Controller::TagChanges>> work;
    for (size_t i = 0; i < tracks_.size(); ++i) {
        Controller::TagChanges changes = std::move(gains[i]);
        for (auto& f : fields_) {
            const QString& value = f.now[qsizetype(i)];
            if (f.name.isEmpty() || value == f.before[qsizetype(i)]) continue;
            changes[std8(f.name)] = splitValues(std8(f.name), value);
        }
        if (!changes.empty() || !pictures.empty()) work.push_back({*tracks_[i], std::move(changes)});
    }
    for (size_t i = 0; i < fields_.size(); ++i) if (!fields_[i].name.isEmpty()) { fields_[i].before = fields_[i].now; showRow(int(i)); }
    if (!work.empty()) c_->writeEach(std::move(work), std::move(pictures));
}

// Filling in

FillDialog::FillDialog(Controller* controller, const std::vector<core::TrackRef>& tracks, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(tracks), source_(new QComboBox), pattern_(new QComboBox), list_(new QTableWidget) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("fill_values");
    setWindowTitle("Automatically fill values");
    resize(680, 420);
    source_->setObjectName("source");
    pattern_->setObjectName("pattern");
    list_->setObjectName("found");
    auto& s = c_->settings();
    const auto box = [&](QComboBox* b, const char* key, const QStringList& usual) {
        b->setEditable(true);
        b->setInsertPolicy(QComboBox::NoInsert);
        b->addItems(usual);
        b->setCurrentText(s.value(key, usual[0]).toString());
        connect(b, &QComboBox::currentTextChanged, this, &FillDialog::preview);
    };
    box(source_, "fill/source", {"%filename%", "%directoryname%/%filename%", "%title%", "%comment%"});
    box(pattern_, "fill/pattern", {"%tracknumber% - %title%", "%tracknumber%. %title%", "%tracknumber% %title%", "%artist% - %title%", "%artist% - %tracknumber% - %title%", "%artist% - %album%/%tracknumber% - %title%"});
    list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list_->verticalHeader()->hide();
    auto* form = new QFormLayout;
    form->addRow("Read from", source_);
    form->addRow("Pattern", pattern_);
    auto* about = new QLabel("The first is title formatting. In the pattern, each %field% takes what is at its place, and %% leaves something out.");
    about->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        c_->settings().setValue("fill/source", source_->currentText());
        c_->settings().setValue("fill/pattern", pattern_->currentText());
        accept();
    });
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(about);
    layout->addWidget(list_, 1);
    layout->addWidget(buttons);
    preview();
}
void FillDialog::preview() {
    const core::TitleFormat source(std8(source_->currentText()));
    found_.clear();
    QStringList texts, names;
    for (auto& t : tracks_) {
        texts.append(qt(source(*t)));
        found_.push_back(readFields(pattern_->currentText(), texts.back()));
        if (found_.back()) for (auto& [name, value] : *found_.back()) if (!names.contains(name)) names.append(name);
    }
    list_->setRowCount(int(tracks_.size()));
    list_->setColumnCount(1 + int(names.size()));
    list_->setHorizontalHeaderLabels(QStringList{"Text"} + names);
    list_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int r = 0; r < list_->rowCount(); ++r) {
        const auto& f = found_[size_t(r)];
        auto* text = new QTableWidgetItem(texts[r]);
        if (!f) { text->setForeground(palette().color(QPalette::Disabled, QPalette::Text)); text->setToolTip("The pattern does not fit"); }
        list_->setItem(r, 0, text);
        for (int i = 0; i < names.size(); ++i) {
            const auto at = f ? f->find(names[i]) : decltype(f->find(names[i])){};
            list_->setItem(r, i + 1, new QTableWidgetItem(f && at != f->end() ? at->second : ""));
        }
    }
}
std::map<QString, QStringList> FillDialog::values() const {
    std::map<QString, QStringList> out;
    for (size_t i = 0; i < found_.size(); ++i)
        if (found_[i]) for (auto& [name, value] : *found_[i]) out.try_emplace(name, QStringList(qsizetype(found_.size()))).first->second[qsizetype(i)] = value;
    return out;
}

} // namespace lv::ui
