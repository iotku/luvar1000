#include "facets.h"
#include "columns/interface.h"
#include "dialogs.h"
#include "library_actions.h"
#include "look.h"
#include "core/text.h"
#include "steady.h"

#include <QAbstractListModel>
#include <QContextMenuEvent>
#include <QDrag>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>
#include <numeric>
#include <unordered_map>

namespace lv::ui {

namespace {
const std::vector<Facets::Field> kFields = {
    {"Genre", "%genre%"}, {"Album artist", "%album artist%"}, {"Artist", "%artist%"}, {"Album", "%album%"}, {"Year", "$left(%date%,4)"},
    {"Composer", "%composer%"}, {"Performer", "%performer%"}, {"Codec", "%codec%"}, {"Folder", "$directory(%path%)"}};
const std::vector<Facets::Field> kUsual = {kFields[0], kFields[1], kFields[3]};
constexpr char kOrder[] = "%album artist%\x01%date%\x01%album%\x01%discnumber%\x01%tracknumber%\x01%title%";
// Sorts texts as names. Those that differ only in case or accents get the same rank.
std::pair<std::vector<uint32_t>, std::vector<uint32_t>> sorted(const std::vector<std::string>& texts) {
    std::vector<std::string> folded;
    folded.reserve(texts.size());
    for (auto& t : texts) folded.push_back(core::fold(t));
    std::vector<uint32_t> order(texts.size()), rank(texts.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { const int by = core::compareFolded(folded[a], folded[b]); return by ? by < 0 : a < b; });
    for (size_t i = 1; i < order.size(); ++i) rank[order[i]] = rank[order[i - 1]] + (core::compareFolded(folded[order[i - 1]], folded[order[i]]) != 0);
    return {std::move(order), std::move(rank)};
}
} // namespace

const std::vector<Facets::Field>& Facets::usual() { return kUsual; }
std::vector<Facets::Field> Facets::stored(const QSettings& s) { return loadPatterns(s, "facets/columns", kUsual, kMost); }
void Facets::store(QSettings& s, const std::vector<Field>& fields) {
    if (fields.size() != stored(s).size()) s.remove("facets/widths");
    storePatterns(s, "facets/columns", fields, kUsual);
}

class Facets::Model : public QAbstractListModel {
public:
    struct Row { uint32_t id, count; };
    using QAbstractListModel::QAbstractListModel;
    void fill(ValuesRef values, std::vector<Row> rows, const QString& all) {
        beginResetModel();
        values_ = std::move(values);
        rows_ = std::move(rows);
        all_ = all;
        endResetModel();
    }
    void setTitle(const QString& title) { title_ = title; }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(rows_.size()) + 1; }
    QVariant data(const QModelIndex& i, int role) const override {
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole) return {};
        return i.row() ? name(i.row()) + QString(" (%1)").arg(rows_[size_t(i.row()) - 1].count) : all_;
    }
    QVariant headerData(int, Qt::Orientation, int role) const override { return role == Qt::DisplayRole ? QVariant(title_) : QVariant(); }
    QString name(int row) const { return qt(values_->name(id(row))); }
    uint32_t id(int row) const { return rows_[size_t(row) - 1].id; }

private:
    ValuesRef values_;
    std::vector<Row> rows_; // after the one for all
    QString all_, title_;
};

class Facets::View : public Calm<QTreeView> {
public:
    View(Facets* owner, size_t column) : model(new Model(this)), owner_(owner), column_(column) {
        model->setTitle(owner->fields_[column].title);
        setModel(model);
        setObjectName("facet");
        setRootIsDecorated(false);
        setUniformRowHeights(true);
        setSelectionMode(ExtendedSelection);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setDragEnabled(true);
        setDragDropMode(DragOnly);
        setMinimumWidth(40);
        header()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(header(), &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
            const QPointer<QMenu> menu = new QMenu(this); // not on the stack: if the layout changes while it is open, it goes with us
            owner_->fillColumnMenu(menu, column_);
            menu->exec(header()->mapToGlobal(at));
            delete menu;
        });
        connect(selectionModel(), &QItemSelectionModel::selectionChanged, owner, [this] { owner_->chosen(column_); });
        connect(this, &QTreeView::doubleClicked, owner, &Facets::activate);
    }
    QStringList names() const { // that are chosen; none for all
        QStringList out;
        for (auto& i : selectionModel()->selectedRows()) { if (!i.row()) return {}; out.append(model->name(i.row())); }
        return out;
    }
    void choose(const QStringList& names) { // those that are there, or all
        QItemSelection rows;
        int first = 0;
        if (!names.isEmpty()) {
            const QSet<QString> wanted(names.begin(), names.end());
            for (int i = 1; i < model->rowCount(); ++i)
                if (wanted.contains(model->name(i))) { rows.select(model->index(i), model->index(i)); if (!first) first = i; }
        }
        if (!first) rows.select(model->index(0), model->index(0));
        selectionModel()->setCurrentIndex(model->index(first), QItemSelectionModel::NoUpdate);
        selectionModel()->select(rows, QItemSelectionModel::ClearAndSelect);
        if (first) scrollTo(model->index(first));
    }

    Model* const model;

protected:
    void startDrag(Qt::DropActions) override {
        auto* drag = new QDrag(this);
        drag->setMimeData(dragged(owner_->selectedTracks()));
        drag->exec(Qt::CopyAction);
    }
    void contextMenuEvent(QContextMenuEvent* e) override {
        const QPointer<QMenu> menu = new QMenu(this); // not on the stack: if the layout changes while it is open, it goes with us
        fillLibraryMenu(menu, owner_->c_, owner_->selectedTracks(), owner_->title(), window());
        menu->exec(e->globalPos());
        delete menu;
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::MiddleButton) return QTreeView::mousePressEvent(e);
        const QModelIndex at = indexAt(e->position().toPoint());
        const QString action = owner_->c_->settings().value("facets/middle_click").toString();
        if (!at.isValid() || action.isEmpty()) return;
        if (!selectionModel()->isSelected(at)) selectionModel()->setCurrentIndex(at, QItemSelectionModel::ClearAndSelect);
        if (owner_->send_.isActive()) owner_->send();
        act(owner_->c_, action, owner_->selectedTracks(), owner_->title());
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) owner_->activate();
        else QTreeView::keyPressEvent(e);
    }

private:
    Facets* owner_;
    const size_t column_;
};

Facets::Facets(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), fields_(stored(controller->settings())), stored_(fields_), filter_(new QLineEdit), splitter_(new QSplitter) {
    filter_->setObjectName("facets_filter");
    filter_->setPlaceholderText("Filter");
    filter_->setClearButtonEnabled(true);
    connect(filter_->addAction(helpIcon(), QLineEdit::TrailingPosition), &QAction::triggered, this, [this] { showQueryHelp(this); });
    splitter_->setChildrenCollapsible(false);
    connect(splitter_, &QSplitter::splitterMoved, this, [this] {
        if (own_) { widths_ = splitter_->sizes(); return; }
        QVariantList widths;
        for (const int w : splitter_->sizes()) widths.append(w);
        c_->settings().setValue("facets/widths", widths);
    });
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(filter_);
    layout->addWidget(splitter_, 1);
    const auto font = [this] { for (auto* v : views_) v->setFont(lookFont("facets")); };
    connect(c_, &Controller::styleChanged, splitter_, font);
    connect(c_, &Controller::styleChanged, this, [this] { if (auto now = stored(c_->settings()); !own_ && now != stored_) { stored_ = now; setFields(std::move(now)); } });
    wait_.setSingleShot(true);
    wait_.setInterval(100);
    send_.setSingleShot(true);
    send_.setInterval(100);
    connect(filter_, &QLineEdit::textChanged, this, [this] { typed_ = true; wait_.start(); });
    connect(&wait_, &QTimer::timeout, this, &Facets::rebuild);
    connect(&send_, &QTimer::timeout, this, &Facets::send);
    pool_.setMaxThreadCount(1);
    const auto dropHidden = [this] {
        if (stop_) *stop_ = true;
        ++version_; // what is under way is not to be shown, as it would bring the old library back
        send_.stop();
        if (savedNames_.empty() && built_.common) {
            savedNames_.reserve(views_.size());
            for (auto* v : views_) savedNames_.push_back(v->names());
        }
        built_ = {};
        left_.clear();
        filling_ = true;
        for (auto* v : views_) v->model->fill({}, {}, {});
        filling_ = false;
        dirty_ = true;
    };
    const auto onLibrary = [this, dropHidden] {
        if (wasShown_ && !isVisible()) return dropHidden();
        rebuild();
    };
    connect(c_, &Controller::libraryChanged, this, onLibrary);
    connect(c_, &Controller::libraryGrew, this, onLibrary);
    connect(c_, &Controller::statisticsChanged, this, [this, dropHidden] {
        if (!core::usesStatistics(std8(filter_->text())) && std::none_of(fields_.begin(), fields_.end(), [](auto& f) { return core::usesStatistics(std8(f.format)); })) return;
        built_.columns.clear();
        if (wasShown_ && !isVisible()) return dropHidden();
        rebuild();
    });
    makeColumns();
    rebuild();
}

void Facets::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    wasShown_ = true;
    if (std::exchange(dirty_, false)) rebuild();
}

QTreeView* Facets::column(size_t i) const { return views_[i]; }

void Facets::makeColumns() {
    for (auto* v : views_) { v->hide(); v->setParent(this); v->deleteLater(); } // its menu may be what asked for this
    views_.clear();
    for (size_t i = 0; i < fields_.size(); ++i) {
        views_.push_back(new View(this, i));
        views_[i]->setFont(lookFont("facets"));
        splitter_->addWidget(views_[i]);
        splitter_->setStretchFactor(int(i), 1);
    }
    splitter_->setSizes(widths());
}
QList<int> Facets::widths() const {
    QList<int> all = widths_;
    if (!own_) { all.clear(); for (auto& w : c_->settings().value("facets/widths").toList()) all.append(std::max(1, w.toInt())); }
    return all.size() == qsizetype(views_.size()) ? all : QList<int>(qsizetype(views_.size()), 1000);
}

void Facets::restore(const QJsonObject& node) {
    std::vector<Field> fields;
    for (const QJsonValue v : node["columns"].toArray())
        if (const Field f{v[0].toString(), v[1].toString()}; !f.format.isEmpty() && fields.size() < kMost) fields.push_back(f);
    const bool was = std::exchange(own_, !fields.empty());
    widths_.clear();
    box_ = !own_ || node["filter"].toBool(true);
    if (own_) for (const QJsonValue v : node["widths"].toArray()) widths_.append(std::clamp(v.toInt(), 1, 32767));
    if (!own_) fields = stored_ = stored(c_->settings());
    if (fields != fields_) setFields(std::move(fields));
    else if (own_ || was) splitter_->setSizes(widths());
}
void Facets::save(QJsonObject& node) const {
    node.remove("columns");
    node.remove("widths");
    node.remove("filter");
    if (!own_) return;
    QJsonArray columns, widths;
    for (auto& f : fields_) columns.append(QJsonArray{f.title, f.format});
    for (const int w : widths_) widths.append(w);
    node["columns"] = columns;
    if (!box_) node["filter"] = false;
    if (!widths.isEmpty() && widths.size() == columns.size()) node["widths"] = widths;
}
void Facets::follow(Facets* before) {
    const bool box = box_ && !before; // that of the first one is for all
    filter_->setVisible(box);
    if (!box) filter_->clear();
    if (before == before_ && (!before || before->after_ == this)) return;
    if (before_ && before_->after_ == this) before_->after_ = nullptr;
    before_ = before;
    if (before) before->after_ = this;
    if (shown_ == version_) narrow(0);
}
void Facets::passOn() { if (after_ && after_->shown_ == after_->version_) after_->narrow(0); }

void Facets::setFields(std::vector<Field> fields) {
    if (fields.empty() || fields.size() > kMost || fields == fields_) return;
    if (own_) {
        if (fields.size() != fields_.size() && widths_.size() != qsizetype(fields.size())) widths_.clear();
    } else {
        store(c_->settings(), fields);
        stored_ = fields;
    }
    fields_ = std::move(fields);
    built_ = Built{built_.common, built_.columns, nullptr}; // what stays is of use; its columns are found by format
    left_.clear();
    savedNames_.clear();
    makeColumns();
    rebuild();
}

void Facets::fillColumnMenu(QMenu* menu, size_t column) {
    const auto with = [this](size_t at, bool instead, const Field& f) {
        auto now = fields_;
        if (instead) now[at] = f;
        else now.insert(now.begin() + long(at) + 1, f);
        setFields(std::move(now));
    };
    const auto choices = [=, this](QMenu* m, bool instead) {
        for (auto& f : kFields) {
            auto* a = m->addAction(f.title, this, [=] { with(column, instead, f); });
            if (instead) { a->setCheckable(true); a->setChecked(fields_[column] == f); }
        }
        m->addSeparator();
        m->addAction("Custom...", this, [=, this] {
            const QString now = instead ? fields_[column].format : "%genre%";
            const QString f = QInputDialog::getText(this, "Column", "Pattern, such as %label% or $upper($left(%artist%,1)):", QLineEdit::Normal, now).trimmed();
            if (f.isEmpty()) return;
            const auto known = std::find_if(kFields.begin(), kFields.end(), [&](auto& k) { return k.format == f; });
            with(column, instead, known != kFields.end() ? *known : Field{f, f});
        });
    };
    choices(menu->addMenu("Show"), true);
    auto* add = menu->addMenu("Add column");
    choices(add, false);
    add->setEnabled(fields_.size() < kMost);
    menu->addAction("Remove column", this, [this, column] { auto now = fields_; now.erase(now.begin() + long(column)); setFields(std::move(now)); })->setEnabled(fields_.size() > 1);
    menu->addAction("Reset columns", this, [this] { setFields(kUsual); });
    menu->addSeparator();
    if (inLayout_ && (own_ || columns::active(c_->settings()))) {
        auto* own = menu->addAction("Own columns, linked with other such panels", this, [this](bool on) {
            own_ = on;
            box_ = true;
            if (on) widths_ = splitter_->sizes(); // those that it has
            else if (auto usual = stored(c_->settings()); usual != fields_) setFields(std::move(usual));
            emit chainChanged();
        });
        own->setCheckable(true);
        own->setChecked(own_);
        if (own_ && !before_) {
            auto* box = menu->addAction("Filter box", this, [this](bool on) { box_ = on; emit chainChanged(); });
            box->setCheckable(true);
            box->setChecked(box_);
        }
    }
    auto* list = menu->addAction(QString("Show what is selected in the playlist \"%1\"").arg(selectionPlaylist(true).name(c_->settings())), this, [this](bool on) { c_->settings().setValue("facets/playlist", on); });
    list->setCheckable(true);
    list->setChecked(selectionPlaylist(true).on(c_->settings()));
}

void Facets::rebuild() {
    dirty_ = false;
    const uint64_t version = ++version_;
    if (stop_) *stop_ = true;
    stop_ = std::make_shared<std::atomic<bool>>(false);
    const auto library = c_->library().tracks();
    std::vector<std::string> formats;
    for (auto& f : fields_) formats.push_back(std8(f.format));
    const auto work = [library, last = built_.common && built_.common->library == library ? built_ : Built{}, formats, stop = stop_, filter = std8(filter_->text().trimmed())] {
        Built out;
        out.common = last.common && last.common->library == library ? last.common : arrange(library);
        for (auto& f : formats) {
            if (*stop) return out;
            const auto same = [&](const ValuesRef& v) { return v->library == library && v->format == f; };
            const auto known = std::find_if(last.columns.begin(), last.columns.end(), same);
            const auto twice = std::find_if(out.columns.begin(), out.columns.end(), same);
            out.columns.push_back(known != last.columns.end() ? *known : twice != out.columns.end() ? *twice : read(library, f));
        }
        if (filter.empty()) return out;
        std::vector<char> found(library->size());
        try { for (const size_t i : core::Query(filter).select(*library, int64_t(time(nullptr)), stop.get())) found[i] = true; }
        catch (const core::QueryError&) {} // half typed
        out.found = std::make_shared<const std::vector<char>>(std::move(found));
        return out;
    };
    const auto done = [this, version](Built built) { if (version == version_) show(std::move(built)); };
    if (library->size() < 3000) return done(work()); // takes a moment only
    pool_.clear();
    pool_.start([this, work, done] { QMetaObject::invokeMethod(this, [done, built = work()] { done(built); }); });
}

Facets::ValuesRef Facets::read(std::shared_ptr<const std::vector<core::Track>> library, const std::string& source) {
    const core::TitleFormat format(source);
    const bool field = source.size() > 2 && source.front() == '%' && source.find('%', 1) == source.size() - 1;
    const std::string tag = field ? core::fold(source.substr(1, source.size() - 2)) : "";
    std::unordered_map<std::string, uint32_t> known;
    std::vector<std::string> names;
    Values out;
    out.format = source;
    out.first.reserve(library->size() + 1);
    out.ids.reserve(library->size());
    for (auto& t : *library) {
        out.first.push_back(uint32_t(out.ids.size()));
        std::vector<std::string> values;
        if (field) values = t.values(tag);
        if (values.empty() && tag == "album artist") values = t.values("artist");
        std::erase(values, "");
        if (values.empty()) values.push_back(format(t));
        if (values[0].empty()) values[0] = "?";
        for (auto& v : values) {
            const auto [at, fresh] = known.emplace(std::move(v), uint32_t(names.size()));
            if (fresh) names.push_back(at->first);
            out.ids.push_back(at->second);
        }
    }
    out.first.push_back(uint32_t(out.ids.size()));
    const auto [order, rank] = sorted(names);
    for (const uint32_t n : order) {
        if (rank[n] < out.names.size()) continue; // the first of those that differ only in case names them all
        out.names.push_back(uint32_t(out.text.size()));
        out.text.insert(out.text.end(), names[n].c_str(), names[n].c_str() + names[n].size() + 1);
    }
    for (auto& id : out.ids) id = rank[id];
    out.text.shrink_to_fit();
    out.ids.shrink_to_fit();
    out.library = std::move(library);
    return std::make_shared<const Values>(std::move(out));
}

std::shared_ptr<const Facets::Common> Facets::arrange(std::shared_ptr<const std::vector<core::Track>> library) {
    const core::TitleFormat format(kOrder);
    std::vector<std::string> keys;
    keys.reserve(library->size());
    for (auto& t : *library) keys.push_back(format(t));
    return std::make_shared<const Common>(Common{library, sorted(keys).first, library::fileNumbers(*library)});
}

void Facets::show(Built built) {
    shown_ = version_;
    built_ = std::move(built);
    narrow(0);
    c_->giveBackMemory();
    if (std::exchange(typed_, false)) send_.start();
}

void Facets::narrow(size_t from) {
    if (built_.columns.size() != views_.size()) return;
    filling_ = true;
    const size_t tracks = built_.common->library->size();
    left_ = built_.found ? *built_.found : std::vector<char>(tracks, true);
    if (before_ && before_->left_.size() == tracks && before_->built_.common->library == built_.common->library) // or it will tell once it has the same
        for (size_t t = 0; t < tracks; ++t) left_[t] = left_[t] && before_->left_[t];
    const auto& files = built_.common->files;
    for (size_t i = 0; i < views_.size(); ++i) {
        const Values& v = *built_.columns[i];
        View* view = views_[i];
        if (i >= from) { // Counts files, of which a cue sheet makes several tracks
            std::vector<uint32_t> count(v.names.size()), last(v.names.size(), UINT32_MAX);
            for (size_t t = 0; t < tracks; ++t)
                if (left_[t]) for (uint32_t k = v.first[t]; k < v.first[t + 1]; ++k)
                    if (const uint32_t id = v.ids[k]; last[id] != files[t]) { last[id] = files[t]; ++count[id]; }
            std::vector<Model::Row> rows;
            for (uint32_t id = 0; id < count.size(); ++id) if (count[id]) rows.push_back({id, count[id]});
            const QStringList names = from == 0 && i < savedNames_.size() ? savedNames_[i] : view->names();
            const int scrolled = view->verticalScrollBar()->value();
            const QString all = c_->libraryLoaded() ? QString("All (%1)").arg(rows.size()) : "Loading...";
            view->model->fill(built_.columns[i], std::move(rows), all);
            view->verticalScrollBar()->setValue(scrolled);
            view->choose(names);
        }
        if (view->names().isEmpty()) continue;
        std::vector<char> wanted(v.names.size());
        for (auto& r : view->selectionModel()->selectedRows()) wanted[view->model->id(r.row())] = true;
        for (size_t t = 0; t < tracks; ++t)
            if (left_[t]) left_[t] = std::any_of(v.ids.begin() + v.first[t], v.ids.begin() + v.first[t + 1], [&](uint32_t id) { return wanted[id]; });
    }
    if (from == 0) savedNames_.clear();
    filling_ = false;
    passOn();
}

void Facets::chosen(size_t column) {
    if (filling_) return;
    narrow(column + 1);
    send_.start();
}

std::vector<core::TrackRef> Facets::selectedTracks() const {
    if (after_) return last()->selectedTracks();
    std::vector<core::TrackRef> out;
    if (built_.common && left_.size() == built_.common->library->size())
        for (const uint32_t t : built_.common->order) if (left_[t]) out.push_back({built_.common->library, &(*built_.common->library)[t]});
    return out;
}

QString Facets::title() const { // what was chosen last in the row
    const Facets* first = this;
    for (const Facets* f = last(); f; f = f->before_) {
        first = f;
        for (size_t i = f->views_.size(); i--;) if (const auto names = f->views_[i]->names(); !names.isEmpty()) return names.join(", ").left(80);
    }
    const QString filter = first->filter_->text().trimmed();
    return filter.isEmpty() ? "All Music" : filter.left(80);
}

void Facets::send() {
    send_.stop();
    auto tracks = selectedTracks();
    if (selectionPlaylist(true).on(c_->settings())) selectionPlaylist(true).send(c_, tracks);
    if (!tracks.empty()) c_->setSelection(std::move(tracks));
}

void Facets::activate() {
    const QString action = c_->settings().value("facets/double_click").toString();
    const auto& playlist = selectionPlaylist(true);
    if (!action.isEmpty() || !playlist.on(c_->settings())) {
        if (send_.isActive()) send(); // first what the click chose
        return act(c_, action.isEmpty() ? "add" : action, selectedTracks(), title());
    }
    send_.stop();
    if (const auto tracks = selectedTracks(); !tracks.empty()) c_->playItem(playlist.send(c_, tracks), 0);
}

} // namespace lv::ui
