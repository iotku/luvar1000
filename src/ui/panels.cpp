#include "panels.h"
#include "covers.h"
#include "convert/gain_scan.h"
#include "core/titleformat.h"
#include "dialogs.h"
#include "library_actions.h"
#include "playlist_view.h"
#include "preference_pages.h"
#include "properties.h"

#include <QCheckBox>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextDocumentLayout>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>


namespace lv::ui {

// Playlists

void renamePlaylist(Controller* c, uint64_t list, QWidget* parent) {
    const auto* p = c->lists().find(list);
    if (!p) return;
    const QString name = QInputDialog::getText(parent, "Rename playlist", "Name", QLineEdit::Normal, qt(p->name));
    if (name.isEmpty() || !c->lists().find(list)) return;
    c->lists().rename(list, std8(name));
    c->edited();
}

static void askPlaylistFile(const QString& name, QWidget* parent, const std::function<std::vector<core::Item>()>& items);
void savePlaylist(Controller* c, uint64_t list, QWidget* parent) {
    const auto* p = c->lists().find(list);
    if (!p) return;
    askPlaylistFile(qt(p->name), parent, [c, list] { const auto* now = c->lists().find(list); return now ? now->items : std::vector<core::Item>{}; }); // it may have changed meanwhile
}
void saveTracks(const std::vector<core::TrackRef>& tracks, QWidget* parent) {
    const auto all = [&](const char* name) { // what they have in common
        const auto of = [&](const core::TrackRef& t) { const auto v = t->values(name); return v.empty() ? std::string() : v[0]; };
        const std::string first = tracks.empty() ? "" : of(tracks[0]);
        return std::all_of(tracks.begin(), tracks.end(), [&](auto& t) { return of(t) == first; }) ? qt(first) : QString();
    };
    const QString album = all("album"), artist = all("artist");
    askPlaylistFile(!album.isEmpty() ? album : !artist.isEmpty() ? artist : "Playlist", parent, [&] {
        std::vector<core::Item> items;
        for (auto& t : tracks) items.push_back({0, t});
        return items;
    });
}
static void askPlaylistFile(const QString& name, QWidget* parent, const std::function<std::vector<core::Item>()>& items) {
    QString path = QFileDialog::getSaveFileName(parent, "Save playlist", QString(name).replace('/', '-') + ".m3u8", "Playlist (*.m3u8)");
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) {
        path += ".m3u8";
        if (QFileInfo::exists(path) && QMessageBox::question(parent, "Save playlist", path + " exists. Replace it?") != QMessageBox::Yes) return;
    }
    try { core::writePlaylistFile(std8(path), items()); }
    catch (const std::exception& e) { QMessageBox::warning(parent, "Save playlist", qt(e.what())); }
}

// Onto the name of a playlist, or none: into a new one
static void dropOnto(Controller* c, uint64_t list, const QMimeData* data) {
    if (const auto* p = c->lists().find(list); p && p->automatic()) return; // it follows the library
    if (!list) {
        list = c->lists().create("New playlist");
        c->edited();
        c->setActive(list);
    }
    dropOn(c, list, SIZE_MAX, data, Qt::CopyAction);
}

void removePlaylist(Controller* c, uint64_t list) {
    // The neighbour becomes active rather than the first.
    const auto& all = c->lists().all();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == list && list == c->active() && all.size() > 1) { c->setActive(all[i + 1 < all.size() ? i + 1 : i - 1].id); break; }
    c->lists().remove(list);
    c->edited();
}

void restorePlaylist(Controller* c) { if (const uint64_t n = c->lists().restore()) { c->edited(); c->setActive(n); } }

void fillPlaylistMenu(QMenu* menu, Controller* c, uint64_t list, QWidget* parent) {
    if (list) {
        menu->addAction("Rename playlist", c, [=] { renamePlaylist(c, list, parent); });
        menu->addAction("Remove playlist", c, [=] { removePlaylist(c, list); });
    }
    menu->addAction("Add new playlist", c, [c] { const uint64_t n = c->lists().create("New playlist"); c->edited(); c->setActive(n); });
    menu->addAction("Restore removed playlist", c, [c] { restorePlaylist(c); });
    if (!list) return;
    menu->addAction("Save playlist...", c, [=] { savePlaylist(c, list, parent); });
    menu->addSeparator();
    menu->addAction("Duplicate playlist", c, [=] {
        const auto& all = c->lists().all();
        const size_t at = size_t(std::find_if(all.begin(), all.end(), [&](auto& p) { return p.id == list; }) - all.begin());
        if (at >= all.size()) return;
        std::vector<core::TrackRef> tracks;
        for (auto& i : all[at].items) tracks.push_back(i.track);
        const uint64_t copy = c->lists().create(all[at].name + " (copy)", at + 1);
        c->lists().insert(copy, 0, tracks);
        c->edited();
        c->setActive(copy);
    });
    const auto* p = c->lists().find(list);
    const bool automatic = p && p->automatic();
    menu->addAction(automatic ? "Autoplaylist properties..." : "Convert to autoplaylist...", c, [=] { if (c->lists().find(list)) (new AutoplaylistDialog(c, list, parent))->open(); });
    if (automatic) menu->addAction("Convert to normal playlist", c, [=] { c->lists().setQuery(list, "", false); c->edited(); }); // with what is in it now
}

AutoplaylistDialog::AutoplaylistDialog(Controller* controller, uint64_t list, QWidget* parent)
    : QDialog(parent), c_(controller), list_(list), query_(new QLineEdit), sorted_(new QCheckBox("Always in the order of its SORT BY")), note_(new QLabel) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("autoplaylist");
    const auto* p = c_->lists().find(list);
    setWindowTitle(p->automatic() ? "Autoplaylist properties" : "Convert to autoplaylist");
    query_->setObjectName("query");
    query_->setText(qt(p->query));
    query_->setPlaceholderText("such as: genre IS jazz AND date AFTER 1990 SORT BY %date%");
    connect(query_->addAction(helpIcon(), QLineEdit::TrailingPosition), &QAction::triggered, this, [this] { showQueryHelp(this); });
    sorted_->setObjectName("keep_sorted");
    sorted_->setChecked(p->keepSorted);
    sorted_->setToolTip("Otherwise new tracks are added at the end");
    note_->setObjectName("query_note");
    note_->setWordWrap(true);
    note_->setTextFormat(Qt::PlainText);
    note_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    note_->setMinimumHeight(2 * note_->fontMetrics().lineSpacing() + 2);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { if (apply()) accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(QString("What “%1” holds is what this search finds in the library:").arg(qt(p->name))));
    layout->addWidget(query_);
    layout->addWidget(sorted_);
    layout->addWidget(note_);
    layout->addStretch();
    layout->addWidget(buttons);
    resize(560, sizeHint().height());
    auto* wait = new QTimer(this); // for the end of typing
    wait->setSingleShot(true);
    wait->setInterval(150);
    connect(query_, &QLineEdit::textChanged, wait, qOverload<>(&QTimer::start));
    connect(wait, &QTimer::timeout, this, &AutoplaylistDialog::check);
    check();
}
void AutoplaylistDialog::check() {
    const std::string text = std8(query_->text().trimmed());
    const auto* p = c_->lists().find(list_);
    QString note = p && !p->automatic() && !p->items.empty() ? "They replace what is in the playlist now, for good, and it cannot be edited by hand then." : "The playlist cannot be edited by hand.";
    bool good = !text.empty(), sorts = false;
    try {
        const core::Query query(text);
        sorts = query.sorted();
        if (good) note = QString("%1 tracks. ").arg(query.select(*c_->library().tracks(), int64_t(time(nullptr))).size()) + note;
    } catch (const core::QueryError& e) { note = qt(e.what()); good = false; }
    note_->setText(note);
    sorted_->setEnabled(sorts);
    ok_->setEnabled(good);
}
bool AutoplaylistDialog::apply() {
    check(); // what was typed last
    if (!ok_->isEnabled() || !c_->lists().find(list_)) return false;
    c_->lists().setQuery(list_, std8(query_->text().trimmed()), sorted_->isEnabled() && sorted_->isChecked());
    c_->lists().refresh(c_->library().tracks(), int64_t(time(nullptr)));
    c_->edited();
    return true;
}

PlaylistTabs::PlaylistTabs(Controller* controller, QWidget* parent) : QTabBar(parent), c_(controller) {
    setObjectName("tabs");
    setMovable(true);
    setExpanding(false);
    setDocumentMode(true);
    setUsesScrollButtons(true);
    connect(this, &QTabBar::currentChanged, this, [this](int i) { if (i >= 0) c_->setActive(list(i)); });
    connect(this, &QTabBar::tabMoved, this, [this](int, int to) { c_->lists().move(list(to), size_t(to)); c_->edited(); });
    connect(this, &QTabBar::tabBarDoubleClicked, this, [this](int i) { if (i >= 0) renamePlaylist(c_, list(i), window()); });
    connect(c_, &Controller::listsChanged, this, &PlaylistTabs::reload);
    connect(c_, &Controller::activeChanged, this, &PlaylistTabs::reload);
    setAcceptDrops(true);
    hover_.setSingleShot(true);
    hover_.setInterval(700);
    connect(&hover_, &QTimer::timeout, this, [this] { if (hovered_ >= 0 && hovered_ < count()) c_->setActive(list(hovered_)); }); // to drop at a place in it
    reload();
}
void PlaylistTabs::dragEnterEvent(QDragEnterEvent* e) { if (canDrop(e->mimeData())) e->acceptProposedAction(); }
void PlaylistTabs::dragMoveEvent(QDragMoveEvent* e) {
    if (!canDrop(e->mimeData())) return;
    const int tab = tabAt(e->position().toPoint());
    if (tab != hovered_) { hovered_ = tab; if (tab < 0) hover_.stop(); else hover_.start(); }
    e->acceptProposedAction();
}
void PlaylistTabs::dragLeaveEvent(QDragLeaveEvent*) { hover_.stop(); hovered_ = -1; }
void PlaylistTabs::dropEvent(QDropEvent* e) {
    hover_.stop();
    hovered_ = -1;
    if (!canDrop(e->mimeData())) return;
    const int tab = tabAt(e->position().toPoint());
    dropOnto(c_, tab < 0 ? 0 : list(tab), e->mimeData());
    e->setDropAction(Qt::CopyAction);
    e->accept();
}
void PlaylistTabs::reload() {
    const QSignalBlocker quiet(this);
    const auto& lists = c_->lists().all();
    bool same = count() == int(lists.size());
    for (int i = 0; same && i < count(); ++i) same = list(i) == lists[size_t(i)].id;
    if (!same) { // while one is being dragged they stay the same
        while (count()) removeTab(0);
        for (auto& p : lists) setTabData(addTab(""), qulonglong(p.id));
    }
    for (int i = 0; i < count(); ++i) {
        const QString name = qt(lists[size_t(i)].name).replace('&', "&&");
        if (tabText(i) != name) setTabText(i, name);
        setTabToolTip(i, lists[size_t(i)].automatic() ? "Autoplaylist: " + qt(lists[size_t(i)].query) : "");
        if (lists[size_t(i)].id == c_->active()) setCurrentIndex(i);
    }
}
void PlaylistTabs::contextMenuEvent(QContextMenuEvent* e) {
    const int tab = tabAt(e->pos());
    QMenu menu;
    fillPlaylistMenu(&menu, c_, tab < 0 ? 0 : list(tab), window());
    menu.exec(e->globalPos());
}

static constexpr std::pair<const char*, const char*> kFigures[] = {{"tracks", "Tracks"}, {"duration", "Duration"}, {"size", "Size"}}; // that can stand beside names
static constexpr char kOwnFigures[] = "playlist_manager/own";
static QStringList chosenFigures(const QSettings& s) { return s.value("playlist_manager/figures").toStringList(); } // of kFigures, or "own:" and a name
static constexpr int kFigureTexts = Qt::UserRole + 1;

// Figures at the right, one below the other, and names in what is left
class PlaylistManager::Delegate : public QStyledItemDelegate {
    PlaylistManager* m_;

public:
    explicit Delegate(PlaylistManager* m) : QStyledItemDelegate(m), m_(m) {}
    void paint(QPainter* p, const QStyleOptionViewItem& given, const QModelIndex& i) const override {
        const QStringList figures = i.data(kFigureTexts).toStringList();
        if (figures.isEmpty()) return QStyledItemDelegate::paint(p, given, i);
        QStyleOptionViewItem o = given;
        initStyleOption(&o, i);
        const int gap = m_->fontMetrics().averageCharWidth() * 2; // the same in bold rows
        int right = o.rect.right() - gap / 2;
        std::vector<QRect> places(size_t(figures.size()));
        for (size_t n = places.size(); n--;) {
            const int width = n < m_->widths_.size() ? m_->widths_[n] : 0;
            places[n] = QRect(right - width, o.rect.top(), width, o.rect.height());
            right -= width + gap;
        }
        o.text = o.fontMetrics.elidedText(o.text, Qt::ElideRight, std::max(0, right - o.rect.left()));
        m_->style()->drawControl(QStyle::CE_ItemViewItem, &o, p, m_);
        const auto group = !(o.state & QStyle::State_Active) ? QPalette::Inactive : QPalette::Active;
        p->save();
        p->setFont(o.font);
        p->setPen(o.palette.color(group, o.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text));
        for (size_t n = 0; n < places.size(); ++n) p->drawText(places[n], Qt::AlignRight | Qt::AlignVCenter, figures[qsizetype(n)]);
        p->restore();
    }
};

PlaylistManager::PlaylistManager(Controller* controller, QWidget* parent) : Calm(parent), c_(controller) {
    setObjectName("playlist_manager");
    setDragDropMode(InternalMove);
    setItemDelegate(new Delegate(this));
    connect(c_, &Controller::styleChanged, this, &PlaylistManager::reload);
    connect(this, &QListWidget::currentRowChanged, this, [this](int i) { if (i >= 0) c_->setActive(item(i)->data(Qt::UserRole).toULongLong()); });
    connect(this, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* i) { renamePlaylist(c_, i->data(Qt::UserRole).toULongLong(), window()); });
    // Once the list has finished moving its own item
    connect(model(), &QAbstractItemModel::rowsMoved, this, [this] {
        for (int i = 0; i < count(); ++i) c_->lists().move(item(i)->data(Qt::UserRole).toULongLong(), size_t(i));
        c_->edited();
    }, Qt::QueuedConnection);
    connect(c_, &Controller::listsChanged, this, &PlaylistManager::reload);
    connect(c_, &Controller::activeChanged, this, &PlaylistManager::reload);
    for (auto changed : {&Controller::trackChanged, &Controller::stateChanged}) connect(c_, changed, this, &PlaylistManager::reload);
    reload();
}
void PlaylistManager::keyPressEvent(QKeyEvent* e) {
    const uint64_t p = list(currentItem());
    if (!p || (e->modifiers() & ~Qt::KeypadModifier)) return QListWidget::keyPressEvent(e);
    if (e->key() == Qt::Key_F2) renamePlaylist(c_, p, window());
    else if (e->key() == Qt::Key_Delete) removePlaylist(c_, p);
    else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) { if (!c_->lists().find(p)->items.empty()) c_->playItem(p, 0); }
    else QListWidget::keyPressEvent(e);
}
void PlaylistManager::dragEnterEvent(QDragEnterEvent* e) {
    if (e->source() != this && canDrop(e->mimeData())) e->acceptProposedAction();
    else QListWidget::dragEnterEvent(e);
}
void PlaylistManager::dragMoveEvent(QDragMoveEvent* e) {
    if (e->source() != this && canDrop(e->mimeData())) e->acceptProposedAction();
    else QListWidget::dragMoveEvent(e);
}
void PlaylistManager::dropEvent(QDropEvent* e) {
    if (e->source() == this || !canDrop(e->mimeData())) return QListWidget::dropEvent(e);
    dropOnto(c_, list(itemAt(e->position().toPoint())), e->mimeData());
    e->setDropAction(Qt::CopyAction);
    e->accept();
}
void PlaylistManager::reload() {
    const QSignalBlocker quiet(this);
    const auto& lists = c_->lists().all();
    while (count() > int(lists.size())) delete takeItem(count() - 1);
    while (count() < int(lists.size())) addItem("");
    QStringList chosen;
    std::vector<core::TitleFormat> patterns; // for those of chosen from there on
    const core::Track nothing;
    const QStringList wanted = chosenFigures(c_->settings());
    for (auto& [id, name] : kFigures) if (wanted.contains(id)) chosen.append(id);
    const qsizetype usual = chosen.size();
    for (auto& own : loadPatterns(c_->settings(), kOwnFigures, {}, 100)) if (wanted.contains("own:" + own.title)) { chosen.append("own:" + own.title); patterns.emplace_back(std8(own.format)); }
    QFont bold = font();
    bold.setBold(true);
    const QFontMetrics metrics(bold);
    widths_.assign(size_t(chosen.size()), 0);
    for (int i = 0; i < count(); ++i) {
        const auto& p = lists[size_t(i)];
        item(i)->setText(chosen.contains("tracks") ? qt(p.name) : QString("%1 (%2)").arg(qt(p.name)).arg(p.items.size()));
        QStringList figures;
        const core::TitleFormat::Extra extra = [&](std::string_view name) { return std::optional(field(*c_, p, name)); };
        for (qsizetype n = 0; n < chosen.size(); ++n) {
            figures.append(qt(n < usual ? field(*c_, p, std8(chosen[n])).text : patterns[size_t(n - usual)](nothing, extra)).simplified());
            auto& width = widths_[size_t(figures.size() - 1)];
            width = std::max(width, metrics.horizontalAdvance(figures.back()));
        }
        item(i)->setData(kFigureTexts, figures);
        item(i)->setData(Qt::UserRole, qulonglong(p.id));
        QFont f = font();
        f.setBold(c_->state() != Controller::State::Stopped && c_->lists().playingItem().list == p.id); // as the playing track in a playlist
        item(i)->setFont(f);
        if (p.id == c_->active()) setCurrentRow(i);
    }
}
core::Value PlaylistManager::field(Controller& c, const core::Playlist& p, std::string_view name) {
    const auto yes = [](bool is) { return core::Value{is ? "1" : "", is}; };
    if (name == "name") return {p.name, !p.name.empty()};
    if (name == "tracks") return {std::to_string(p.items.size()), !p.items.empty()};
    if (name == "duration" || name == "duration_seconds") {
        double seconds = 0;
        for (auto& t : p.items) seconds += t.track->length;
        return {name == "duration" ? core::formatTime(seconds) : std::to_string(int64_t(seconds)), seconds > 0};
    }
    if (name == "size" || name == "size_bytes") {
        int64_t size = 0;
        for (auto& t : p.items) size += std::max<int64_t>(0, t.track->size);
        return {name == "size" ? core::formatSize(size) : std::to_string(size), size > 0};
    }
    const auto& all = c.lists().all();
    if (name == "index") return {std::to_string(std::find_if(all.begin(), all.end(), [&](auto& x) { return x.id == p.id; }) - all.begin() + 1), true};
    if (name == "is_active") return yes(p.id == c.active());
    if (name == "is_playing") return yes(c.state() != Controller::State::Stopped && c.lists().playingItem().list == p.id);
    if (name == "is_automatic") return yes(p.automatic());
    return {"?", false};
}
void PlaylistManager::contextMenuEvent(QContextMenuEvent* e) {
    const auto* i = itemAt(viewport()->mapFromGlobal(e->globalPos()));
    QMenu menu;
    fillPlaylistMenu(&menu, c_, i ? i->data(Qt::UserRole).toULongLong() : 0, window());
    menu.addSeparator();
    fillColumns(menu.addMenu("Columns"));
    menu.exec(e->globalPos());
}
void PlaylistManager::fillColumns(QMenu* menu) {
    const auto add = [&](const QString& id, QString name) {
        auto* a = menu->addAction(name.replace('&', "&&"), this, [this, id] {
            QStringList now = chosenFigures(c_->settings()); // shown in an order of their own
            if (!now.removeOne(id)) now.append(id);
            if (now.isEmpty()) c_->settings().remove("playlist_manager/figures");
            else c_->settings().setValue("playlist_manager/figures", now);
            emit c_->styleChanged();
        });
        a->setCheckable(true);
        a->setChecked(chosenFigures(c_->settings()).contains(id));
    };
    for (auto& [id, name] : kFigures) add(id, name);
    menu->addSeparator();
    for (auto& own : loadPatterns(c_->settings(), kOwnFigures, {}, 100)) add("own:" + own.title, own.title);
    menu->addAction("Edit own columns...", this, &PlaylistManager::editColumns);
}
void PlaylistManager::editColumns() {
    auto* d = new QDialog(window());
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setObjectName("playlist_manager_columns");
    d->setWindowTitle("Columns of the playlist manager");
    d->resize(560, 320);
    auto* table = new PatternTable("own_columns", false, 100, 0);
    table->setFresh("%tracks% tracks");
    const auto before = loadPatterns(c_->settings(), kOwnFigures, {}, 100);
    std::vector<PatternTable::Row> rows;
    for (auto& p : before) rows.push_back({p.title, p.format});
    table->setRows(rows);
    auto* note = new QLabel("Fields: %name%, %tracks%, %duration%, %duration_seconds%, %size%, %size_bytes%, %index%, %is_active%, %is_playing%, %is_automatic%. "
                            "Functions are those of title formatting, such as $if(%is_automatic%,auto,).");
    note->setWordWrap(true);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* layout = new QVBoxLayout(d);
    layout->addWidget(table, 1);
    layout->addWidget(note);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, d, [c = c_, d, table, before] {
        const QStringList shown = chosenFigures(c->settings());
        QStringList now;
        for (auto& [id, name] : kFigures) if (shown.contains(id)) now.append(id);
        std::vector<Pattern> own;
        for (auto& r : table->rows()) {
            const QString name = r.name.trimmed().isEmpty() ? r.pattern : r.name.trimmed(), id = "own:" + name;
            own.push_back({name, r.pattern});
            const bool known = std::any_of(before.begin(), before.end(), [&](auto& p) { return p.title == name; });
            if ((!known || shown.contains(id)) && !now.contains(id)) now.append(id); // new ones are there to be seen
        }
        storePatterns(c->settings(), kOwnFigures, own, {});
        if (now.isEmpty()) c->settings().remove("playlist_manager/figures");
        else c->settings().setValue("playlist_manager/figures", now);
        emit c->styleChanged();
        d->accept();
    });
    d->show();
}

// Scratchbox

Scratchbox::Scratchbox(Controller* controller, QWidget* parent) : QPlainTextEdit(parent) {
    setObjectName("scratchbox");
    setPlaceholderText("Notes");
    auto* text = controller->findChild<QTextDocument*>("scratchbox_text");
    if (!text) {
        text = new QTextDocument(controller->settings().value("scratchbox").toString(), controller);
        text->setObjectName("scratchbox_text");
        text->setDocumentLayout(new QPlainTextDocumentLayout(text));
        connect(text, &QTextDocument::contentsChanged, controller, [controller, text] {
            if (text->isEmpty()) controller->settings().remove("scratchbox");
            else controller->settings().setValue("scratchbox", text->toPlainText());
        });
    }
    setDocument(text);
}

// Artwork

ArtworkPanel::ArtworkPanel(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller) {
    setObjectName("artwork");
    setMinimumSize(40, 40);
    pool_.setMaxThreadCount(1);
    connect(c_, &Controller::trackChanged, this, &ArtworkPanel::load);
    connect(c_, &Controller::selectionChanged, this, &ArtworkPanel::load);
    connect(c_, &Controller::styleChanged, this, &ArtworkPanel::load);
    connect(c_, &Controller::componentsChanged, this, [this] { if (image_.isNull()) { path_.clear(); load(); } }); // they may know more now
    connect(c_, &Controller::artworkChanged, this, [this] { path_.clear(); load(); });
    load();
}
// Some of their rows have a font made from that of the panel
void PlaylistManager::changeEvent(QEvent* e) {
    Calm::changeEvent(e);
    if (e->type() == QEvent::FontChange) QMetaObject::invokeMethod(this, &PlaylistManager::reload, Qt::QueuedConnection);
}
void PropertiesPanel::changeEvent(QEvent* e) {
    Calm::changeEvent(e);
    if (e->type() == QEvent::FontChange) QMetaObject::invokeMethod(this, &PropertiesPanel::reload, Qt::QueuedConnection);
}

void ArtworkPanel::load() {
    const core::TrackRef t = c_->viewed();
    const std::string path = t ? t->path.str() : "";
    const auto step = [this](int length) { return (int(length * devicePixelRatioF()) + 256) / 256 * 256; }; // not at each step of a resize
    const QSize room(step(width()), step(height()));
    if (path == path_ && (!reduced_ || (room.width() <= room_.width() && room.height() <= room_.height()))) return;
    if (path != path_) reduced_ = false;
    room_ = room;
    path_ = path;
    if (path.empty()) { image_ = {}; scaled_ = {}; return update(); }
    pool_.clear(); // those not begun are no longer wanted
    pool_.start([this, path, t, room, mine = ++wanted_, kind = kind_, components = c_->decoders()] {
        QImage image = findArtwork(*t, components.get(), [this] { return bool(gone_); }, kind, room);
        const bool reduced = !image.isNull() && (image.width() >= room.width() || image.height() >= room.height()); // large ones take tens of megabytes
        if (image.width() > room.width() || image.height() > room.height()) image = image.scaled(room, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(this, [this, path, image, reduced, mine] {
            if (path != path_ || mine != wanted_) return;
            reduced_ = reduced;
            image_ = image;
            scaled_ = {};
            update();
        });
    });
}
void ArtworkPanel::paintEvent(QPaintEvent*) {
    load(); // again if there is more room now
    if (image_.isNull()) return;
    const double ratio = devicePixelRatioF();
    const QSize size = image_.size().scaled(QSizeF(this->size().toSizeF() * ratio).toSize(), Qt::KeepAspectRatio);
    if (size.isEmpty()) return;
    if (scaled_.size() != size) {
        scaled_ = QPixmap::fromImage(image_.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        scaled_.setDevicePixelRatio(ratio);
    }
    const QSizeF shown = scaled_.deviceIndependentSize();
    QPainter(this).drawPixmap(QPointF((width() - shown.width()) / 2, (height() - shown.height()) / 2), scaled_);
}
static void addFollowing(QMenu& menu, Controller* c) {
    for (const bool playing : {false, true}) {
        QAction* a = menu.addAction(playing ? "Prefer currently playing track" : "Prefer current selection", c, [=] {
            c->settings().setValue("viewers_follow_playback", playing);
            emit c->styleChanged();
        });
        a->setCheckable(true);
        a->setChecked(c->settings().value("viewers_follow_playback", false).toBool() == playing);
    }
}
constexpr struct { const char *id, *name; } kKinds[] = {{"", "Front cover"}, {"back", "Back cover"}, {"disc", "Disc"}, {"artist", "Artist"}}; // as ArtworkKind
QString ArtworkPanel::kind() const { return kKinds[int(kind_)].id; }
void ArtworkPanel::setKind(const QString& kind) {
    int now = 0;
    for (int i = 0; i < int(std::size(kKinds)); ++i) if (kind == kKinds[i].id) now = i;
    if (now == int(kind_)) return;
    kind_ = ArtworkKind(now);
    path_.clear();
    load();
}
void ArtworkPanel::fillMenu(QMenu* menu) {
    for (auto& k : kKinds) {
        auto* a = menu->addAction(k.name, this, [this, id = QString(k.id)] { setKind(id); });
        a->setCheckable(true);
        a->setChecked(kind() == k.id);
    }
    menu->addSeparator();
    addFollowing(*menu, c_);
}
void ArtworkPanel::contextMenuEvent(QContextMenuEvent* e) {
    QMenu menu;
    fillMenu(&menu);
    menu.exec(e->globalPos());
}

// Properties

PropertiesPanel::PropertiesPanel(Controller* controller, QWidget* parent) : Calm(0, 2, parent), c_(controller) {
    setObjectName("properties_panel");
    setHorizontalHeaderLabels({"Name", "Value"});
    horizontalHeader()->setStretchLastSection(true);
    setColumnWidth(0, 110);
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 6);
    setEditTriggers(DoubleClicked | EditKeyPressed);
    connect(this, &QTableWidget::itemChanged, this, &PropertiesPanel::edited);
    setShowGrid(false);
    setWordWrap(false);
    connect(c_, &Controller::trackChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::songChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::statisticsChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::selectionChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::styleChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::listsChanged, this, &PropertiesPanel::reload); // tags may have been edited
    reload();
}
static bool shows(Controller* c, const char* section) { return !c->settings().value("properties_hidden").toStringList().contains(section); }
void PropertiesPanel::reload() {
    late_ = state() == EditingState || !changes_.empty();
    if (late_) return; // see closeEditor() and settled()
    const QSignalBlocker quiet(this);
    std::vector<core::TrackRef> tracks = c_->selection();
    if (const auto t = c_->viewed(); t && (tracks.empty() || t != tracks[0])) tracks = {t}; // the playing one
    setRowCount(0);
    shown_ = tracks;
    if (tracks.empty()) return;
    const bool files = std::none_of(tracks.begin(), tracks.end(), [](auto& t) { return audio::isAddress(t->path); });
    const auto section = [&, this](const QString& title, const std::vector<Property>& all, bool editable) {
        const auto row = [this, editable](const QString& name, const QString& value, bool heading) {
            const int r = rowCount();
            insertRow(r);
            auto *n = new QTableWidgetItem(name), *v = new QTableWidgetItem(value);
            if (heading) { QFont f = font(); f.setBold(true); n->setFont(f); }
            v->setToolTip(value);
            n->setFlags(n->flags() & ~Qt::ItemIsEditable);
            if (heading || !editable) v->setFlags(v->flags() & ~Qt::ItemIsEditable);
            v->setData(Qt::UserRole, value); // as it was
            setItem(r, 0, n);
            setItem(r, 1, v);
        };
        row(title, "", true);
        for (auto& p : all) if (!p.value.isEmpty()) row(p.name, p.value, false);
    };
    auto tags = metadata(tracks);
    std::erase_if(tags, [](auto& p) { return convert::isGainTag(std8(p.name)); }); // have a part of their own
    if (shows(c_, "Metadata")) section("Metadata", tags, files);
    for (auto& s : details(tracks)) if (shows(c_, s.name)) section(s.name, s.all, false);
}
void PropertiesPanel::edited(QTableWidgetItem* i) {
    if (i->column() != 1) return;
    const std::string name = std8(item(i->row(), 0)->text());
    const bool changed = i->text() != i->data(Qt::UserRole).toString();
    if (changed) changes_[name] = splitValues(name, i->text());
    else changes_.erase(name);
    {
        const QSignalBlocker quiet(this);
        QFont f = font();
        f.setBold(changed);
        i->setFont(f);
        i->setToolTip(i->text());
    }
    emit unwritten(int(changes_.size()), int(shown_.size()));
    if (changes_.empty()) settled();
}
void PropertiesPanel::apply() {
    if (auto* editor = focusWidget(); editor && editor != this && isAncestorOf(editor)) setFocus(); // finishes an open edit
    if (changes_.empty()) return;
    std::vector<core::Track> tracks;
    for (auto& t : shown_) tracks.push_back(*t);
    const auto changes = std::exchange(changes_, {});
    {
        const QSignalBlocker quiet(this);
        for (int r = 0; r < rowCount(); ++r)
            if (auto* i = item(r, 1); i->flags() & Qt::ItemIsEditable) { i->setData(Qt::UserRole, i->text()); i->setFont(font()); }
    }
    c_->writeTags(tracks, changes);
    settled();
}
void PropertiesPanel::discard() {
    changes_.clear();
    late_ = true;
    settled();
}
void PropertiesPanel::settled() {
    emit unwritten(0, 0);
    if (state() != EditingState && std::exchange(late_, false)) QTimer::singleShot(0, this, &PropertiesPanel::reload);
}
QWidget* PropertiesPanel::withBar(Controller* controller) {
    auto* all = new QWidget;
    auto* panel = new PropertiesPanel(controller);
    auto* bar = new QWidget;
    bar->setObjectName("unwritten");
    auto* text = new QLabel;
    text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // the panel may be narrow
    auto *discard = new QPushButton("Discard"), *apply = new QPushButton("Apply");
    discard->setObjectName("discard");
    apply->setObjectName("apply");
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(6, 4, 6, 4);
    row->addWidget(text, 1);
    row->addWidget(discard);
    row->addWidget(apply);
    auto* column = new QVBoxLayout(all);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(panel, 1);
    column->addWidget(bar);
    bar->hide();
    connect(discard, &QPushButton::clicked, panel, &PropertiesPanel::discard);
    connect(apply, &QPushButton::clicked, panel, &PropertiesPanel::apply);
    connect(panel, &PropertiesPanel::unwritten, bar, [bar, text](int values, int tracks) {
        text->setText(tracks == 1 ? QString("Not written yet") : QString("Not written yet, %1 tracks").arg(tracks));
        text->setToolTip("The panel stays with " + QString(tracks == 1 ? "this track" : "these tracks") + " until the changes are written or discarded.");
        bar->setVisible(values > 0);
    });
    return all;
}
void PropertiesPanel::closeEditor(QWidget* editor, QAbstractItemDelegate::EndEditHint hint) {
    QTableWidget::closeEditor(editor, hint);
    if (changes_.empty() && std::exchange(late_, false)) QTimer::singleShot(0, this, &PropertiesPanel::reload);
}
void PropertiesPanel::fillMenu(QMenu* menu) {
    std::vector<const char*> sections{"Metadata"};
    sections.insert(sections.end(), std::begin(kSections), std::end(kSections));
    for (const char* section : sections) {
        const QString name = section;
        auto* a = menu->addAction("Show " + (name == "ReplayGain" ? name : name.toLower()), this, [this, section] {
            auto hidden = c_->settings().value("properties_hidden").toStringList();
            if (!hidden.removeOne(section)) hidden.append(section);
            c_->settings().setValue("properties_hidden", hidden);
            emit c_->styleChanged();
        });
        a->setCheckable(true);
        a->setChecked(shows(c_, section));
    }
    menu->addSeparator();
    addFollowing(*menu, c_);
}
void PropertiesPanel::contextMenuEvent(QContextMenuEvent* e) {
    QMenu menu;
    fillMenu(&menu);
    menu.exec(e->globalPos());
}

// Console

ConsoleView::ConsoleView(Controller* controller, QWidget* parent) : QPlainTextEdit(parent) {
    setObjectName("console");
    setReadOnly(true);
    setMaximumBlockCount(Controller::kConsole);
    setPlainText(controller->console().join('\n'));
    connect(controller, &Controller::logged, this, &QPlainTextEdit::appendPlainText); // follows only while the end is in sight
}
void ConsoleView::showEvent(QShowEvent* e) {
    QPlainTextEdit::showEvent(e);
    if (!std::exchange(seen_, true)) QTimer::singleShot(0, this, [this] { moveCursor(QTextCursor::End); ensureCursorVisible(); });
}
void ConsoleView::contextMenuEvent(QContextMenuEvent* e) {
    const std::unique_ptr<QMenu> menu(createStandardContextMenu());
    menu->addSeparator();
    menu->addAction("Clear", this, &QPlainTextEdit::clear)->setEnabled(!document()->isEmpty());
    menu->exec(e->globalPos());
}

} // namespace lv::ui
