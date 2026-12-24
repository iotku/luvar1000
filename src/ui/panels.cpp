#include "panels.h"
#include "core/text.h"
#include "dialogs.h"
#include "library/tag_file.h"

#include <QContextMenuEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>

#include <algorithm>
#include <filesystem>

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

void savePlaylist(Controller* c, uint64_t list, QWidget* parent) {
    const auto* p = c->lists().find(list);
    if (!p) return;
    QString path = QFileDialog::getSaveFileName(parent, "Save playlist", qt(p->name).replace('/', '-') + ".m3u8", "Playlist (*.m3u8)");
    p = c->lists().find(list); // it may have changed meanwhile
    if (path.isEmpty() || !p) return;
    if (QFileInfo(path).suffix().isEmpty()) {
        path += ".m3u8";
        if (QFileInfo::exists(path) && QMessageBox::question(parent, "Save playlist", path + " exists. Replace it?") != QMessageBox::Yes) return;
    }
    try { core::writePlaylistFile(std8(path), p->items); }
    catch (const std::exception& e) { QMessageBox::warning(parent, "Save playlist", qt(e.what())); }
}

static void removePlaylist(Controller* c, uint64_t list) {
    // The neighbour becomes active rather than the first.
    const auto& all = c->lists().all();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == list && list == c->active() && all.size() > 1) { c->setActive(all[i + 1 < all.size() ? i + 1 : i - 1].id); break; }
    c->lists().remove(list);
    c->edited();
}

void fillPlaylistMenu(QMenu* menu, Controller* c, uint64_t list, QWidget* parent) {
    if (list) {
        menu->addAction("Rename playlist", c, [=] { renamePlaylist(c, list, parent); });
        menu->addAction("Remove playlist", c, [=] { removePlaylist(c, list); });
    }
    menu->addAction("Add new playlist", c, [c] { const uint64_t n = c->lists().create("New playlist"); c->edited(); c->setActive(n); });
    menu->addAction("Restore removed playlist", c, [c] { if (const uint64_t n = c->lists().restore()) { c->edited(); c->setActive(n); } });
    if (list) menu->addAction("Save playlist...", c, [=] { savePlaylist(c, list, parent); });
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
    reload();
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
        if (lists[size_t(i)].id == c_->active()) setCurrentIndex(i);
    }
}
void PlaylistTabs::contextMenuEvent(QContextMenuEvent* e) {
    const int tab = tabAt(e->pos());
    QMenu menu;
    fillPlaylistMenu(&menu, c_, tab < 0 ? 0 : list(tab), window());
    menu.exec(e->globalPos());
}

PlaylistManager::PlaylistManager(Controller* controller, QWidget* parent) : QListWidget(parent), c_(controller) {
    setObjectName("playlist_manager");
    setDragDropMode(InternalMove);
    connect(this, &QListWidget::currentRowChanged, this, [this](int i) { if (i >= 0) c_->setActive(item(i)->data(Qt::UserRole).toULongLong()); });
    connect(this, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* i) { renamePlaylist(c_, i->data(Qt::UserRole).toULongLong(), window()); });
    // Once the list has finished moving its own item
    connect(model(), &QAbstractItemModel::rowsMoved, this, [this] {
        for (int i = 0; i < count(); ++i) c_->lists().move(item(i)->data(Qt::UserRole).toULongLong(), size_t(i));
        c_->edited();
    }, Qt::QueuedConnection);
    connect(c_, &Controller::listsChanged, this, &PlaylistManager::reload);
    connect(c_, &Controller::activeChanged, this, &PlaylistManager::reload);
    reload();
}
void PlaylistManager::reload() {
    const QSignalBlocker quiet(this);
    const auto& lists = c_->lists().all();
    while (count() > int(lists.size())) delete takeItem(count() - 1);
    while (count() < int(lists.size())) addItem("");
    for (int i = 0; i < count(); ++i) {
        const auto& p = lists[size_t(i)];
        item(i)->setText(QString("%1 (%2)").arg(qt(p.name)).arg(p.items.size()));
        item(i)->setData(Qt::UserRole, qulonglong(p.id));
        if (p.id == c_->active()) setCurrentRow(i);
    }
}
void PlaylistManager::contextMenuEvent(QContextMenuEvent* e) {
    const auto* i = itemAt(viewport()->mapFromGlobal(e->globalPos()));
    QMenu menu;
    fillPlaylistMenu(&menu, c_, i ? i->data(Qt::UserRole).toULongLong() : 0, window());
    menu.exec(e->globalPos());
}

// Artwork

namespace {
QImage findArtwork(const std::string& path) {
    namespace fs = std::filesystem;
    try {
        auto inside = library::readPictures(path);
        std::stable_sort(inside.begin(), inside.end(), [](auto& a, auto& b) { return a.front > b.front; });
        for (auto& p : inside)
            if (const QImage i = QImage::fromData(QByteArray::fromRawData(p.bytes.data(), qsizetype(p.bytes.size()))); !i.isNull()) return i;
    } catch (const std::exception&) {} // no tags to read
    // Next to the file, whatever the case of the name
    std::map<std::string, std::string> files;
    std::error_code e;
    for (fs::directory_iterator i(fs::path(path).parent_path(), e), end; !e && i != end; i.increment(e)) files[core::lower(i->path().filename().string())] = i->path().string();
    for (auto* name : {"cover", "front", "folder", "album"})
        for (auto* type : {".jpg", ".jpeg", ".png", ".gif", ".bmp"})
            if (const auto f = files.find(std::string(name) + type); f != files.end())
                if (const QImage i(qt(f->second)); !i.isNull()) return i;
    return {};
}
} // namespace

ArtworkPanel::ArtworkPanel(Controller* controller, bool followCursor, QWidget* parent) : QWidget(parent), c_(controller), follow_(followCursor) {
    setObjectName("artwork");
    setMinimumSize(40, 40);
    pool_.setMaxThreadCount(1);
    connect(c_, &Controller::trackChanged, this, &ArtworkPanel::load);
    connect(c_, &Controller::selectionChanged, this, &ArtworkPanel::load);
    load();
}
void ArtworkPanel::load() {
    core::TrackRef t = follow_ ? nullptr : c_->track();
    if (!t && !c_->selection().empty()) t = c_->selection()[0];
    const std::string path = t ? t->path : "";
    if (path == path_) return;
    path_ = path;
    if (path.empty()) { image_ = {}; scaled_ = {}; return update(); }
    pool_.clear(); // those not begun are no longer wanted
    pool_.start([this, path] {
        const QImage image = findArtwork(path);
        QMetaObject::invokeMethod(this, [this, path, image] {
            if (path != path_) return;
            image_ = image;
            scaled_ = {};
            update();
        });
    });
}
void ArtworkPanel::paintEvent(QPaintEvent*) {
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
// Whether a panel shows the playing track or the selection
static void followMenu(const QPoint& at, bool cursor, const std::function<void(bool)>& choose) {
    QMenu menu;
    for (const bool c : {false, true}) {
        QAction* a = menu.addAction(c ? "Follow cursor" : "Prefer now playing", &menu, [=] { choose(c); });
        a->setCheckable(true);
        a->setChecked(c == cursor);
    }
    menu.exec(at);
}
void ArtworkPanel::contextMenuEvent(QContextMenuEvent* e) { followMenu(e->globalPos(), follow_, [this](bool cursor) { follow_ = cursor; load(); }); }

// Properties

PropertiesPanel::PropertiesPanel(Controller* controller, bool followPlayback, QWidget* parent) : QTableWidget(0, 2, parent), c_(controller), follow_(followPlayback) {
    setObjectName("properties_panel");
    setHorizontalHeaderLabels({"Name", "Value"});
    horizontalHeader()->setStretchLastSection(true);
    setColumnWidth(0, 110);
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 6);
    setEditTriggers(NoEditTriggers);
    setShowGrid(false);
    setWordWrap(false);
    connect(c_, &Controller::trackChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::selectionChanged, this, &PropertiesPanel::reload);
    connect(c_, &Controller::listsChanged, this, &PropertiesPanel::reload); // tags may have been edited
    reload();
}
void PropertiesPanel::reload() {
    std::vector<core::TrackRef> tracks = c_->selection();
    if (c_->track() && (follow_ || tracks.empty())) tracks = {c_->track()};
    setRowCount(0);
    if (tracks.empty()) return;
    const auto section = [this](const QString& title, const std::vector<Property>& all) {
        const auto row = [this](const QString& name, const QString& value, bool heading) {
            const int r = rowCount();
            insertRow(r);
            auto *n = new QTableWidgetItem(name), *v = new QTableWidgetItem(value);
            if (heading) { QFont f = font(); f.setBold(true); n->setFont(f); }
            v->setToolTip(value);
            setItem(r, 0, n);
            setItem(r, 1, v);
        };
        row(title, "", true);
        for (auto& p : all) if (!p.value.isEmpty()) row(p.name, p.value, false);
    };
    section("Metadata", metadata(tracks));
    section("General", details(tracks));
}
void PropertiesPanel::contextMenuEvent(QContextMenuEvent* e) { followMenu(e->globalPos(), !follow_, [this](bool cursor) { follow_ = !cursor; reload(); }); }

} // namespace lv::ui
