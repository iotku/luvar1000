#include "album_list.h"
#include "look.h"
#include "dialogs.h"
#include "library_actions.h"
#include "core/statistics.h"
#include "core/text.h"
#include "steady.h"

#include <QAbstractItemModel>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDrag>
#include <QGridLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QRandomGenerator>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QVarLengthArray>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <functional>
#include <map>
#include <numeric>
#include <random>
#include <unordered_map>

namespace lv::ui {

namespace {
// | separates the levels
const std::vector<Pattern> kViews = {
    {"by artist/album", "%album artist% - ['['%date%']' ]%album%|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by artist", "%album artist%|[%album% - ][[%discnumber%.]%tracknumber%. ]%title%"},
    {"by album", "%album%[ '['%album artist%']']|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by genre", "%genre%|%album artist%|%album%|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by year", "%date%|%album artist%|%album%|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by folder structure", AlbumList::kFolders}};
constexpr char kStored[] = "album_list/views", kView[] = "album_list/view", kAbove[] = "album_list/sections";
constexpr size_t kMostAlbums = 100; // in a section
constexpr char kStarred[] = "navidrome_starred"; // a tag that a server's tracks come with

// Splits a titleformat pattern at its last top-level '|' (not inside '...', %...%, [...], or $func(...)).
// Returns nullopt if there is none, either side is empty, or the pattern uses variables or has syntax errors.
std::optional<std::pair<std::string, std::string>> splitPattern(std::string_view s) {
    if (s.starts_with("//")) return {}; // a comment
    if (s.find('\n') != s.npos || s.find('\r') != s.npos) return {};
    if (const std::string low = core::lower(s); low.find("$put(") != low.npos || low.find("$puts(") != low.npos || low.find("$get(") != low.npos) return {};
    size_t at = 0, lastPipe = s.npos;
    int depth = 0;
    const std::function<bool(std::string_view)> seq = [&](std::string_view end) -> bool {
        if (++depth > 200) return false;
        while (true) {
            if (at == s.size()) { if (!end.empty()) return false; break; }
            const char c = s[at];
            if (end.find(c) != end.npos) break;
            ++at;
            if (c == '\'') {
                const size_t close = s.find('\'', at);
                if (close == s.npos) return false;
                at = close + 1;
            } else if (c == '%') {
                const size_t close = s.find('%', at);
                if (close == s.npos) return false;
                at = close + 1;
            } else if (c == '$') {
                if (at < s.size() && s[at] == '$') { ++at; continue; }
                while (at < s.size() && (std::isalnum(static_cast<unsigned char>(s[at])) || s[at] == '_')) ++at;
                if (at == s.size() || s[at] != '(') return false;
                ++at;
                if (at < s.size() && s[at] == ')') ++at;
                else while (true) {
                    if (!seq(",)")) return false;
                    if (s[at++] == ')') break;
                }
            } else if (c == '[') {
                if (!seq("]")) return false;
                ++at;
            } else if (c == ']') {
                return false;
            } else if (c == '|' && depth == 1) {
                lastPipe = at - 1;
            }
        }
        --depth;
        return true;
    };
    if (!seq("") || lastPipe == s.npos || lastPipe == 0 || lastPipe + 1 == s.size() || s.substr(lastPipe + 1).starts_with("//")) return {};
    return std::pair{std::string(s.substr(0, lastPipe)), std::string(s.substr(lastPipe + 1))};
}

std::shared_ptr<const std::vector<uint32_t>> albumsOf(const std::vector<core::Track>& library) {
    const core::TitleFormat album("%album artist%|%album%|%date%");
    std::unordered_map<std::string, uint32_t> ids;
    std::vector<uint32_t> of;
    of.reserve(library.size());
    std::string prevKey;
    uint32_t prevId = 0;
    for (size_t i = 0; i < library.size(); ++i) {
        std::string key = album(library[i]);
        if (i > 0 && key == prevKey) {
            of.push_back(prevId);
            continue;
        }
        prevId = ids.emplace(key, uint32_t(ids.size())).first->second;
        prevKey = std::move(key);
        of.push_back(prevId);
    }
    return std::make_shared<const std::vector<uint32_t>>(std::move(of));
}
} // namespace

std::span<const AlbumList::Section> AlbumList::usualSections() {
    static constexpr Section all[] = {{"starred", "Starred", "What is starred on a Navidrome server, as of the last scan"},
                                      {"added", "Recently Added", "The albums that came into the library last"},
                                      {"most", "Most Played", "The albums played most in this player"},
                                      {"recent", "Recently Played", "The albums played last in this player"},
                                      {"random", "Random Albums", "Others at each start, and with a right-click"}};
    return all;
}
QStringList AlbumList::sections(const QSettings& s) {
    const QString v = s.value(kAbove).toString();
    const bool all = v.isEmpty() || v == "none"; // up to 0.2.1 "none" was also stored when nobody had chosen it
    QStringList out;
    for (auto& one : usualSections()) if (all || v.split(' ').contains(one.id)) out.append(one.id);
    return out;
}
void AlbumList::storeSections(QSettings& s, const QStringList& shown) {
    if (size_t(shown.size()) == usualSections().size()) s.remove(kAbove);
    else s.setValue(kAbove, shown.isEmpty() ? "off" : shown.join(' '));
}

const std::vector<Pattern>& AlbumList::usualViews() { return kViews; }
std::vector<Pattern> AlbumList::views(const QSettings& s) { return loadPatterns(s, kStored, kViews, 100); }
void AlbumList::storeViews(QSettings& s, const std::vector<Pattern>& now) {
    const auto before = views(s);
    if (now.empty() || now == before) return;
    const auto& chosen = before[size_t(std::clamp(s.value(kView, 0).toInt(), 0, int(before.size()) - 1))];
    auto at = std::find(now.begin(), now.end(), chosen);
    if (at == now.end()) at = std::find_if(now.begin(), now.end(), [&](auto& v) { return v.title == chosen.title; });
    if (at == now.end()) at = std::find_if(now.begin(), now.end(), [&](auto& v) { return v.format == chosen.format; });
    s.setValue(kView, at == now.end() ? 0 : int(at - now.begin()));
    storePatterns(s, kStored, now, kViews);
}

class AlbumList::Model : public QAbstractItemModel {
public:
    struct LeafGroup {
        QString name;
        uint32_t track, tracks;
    };
    struct TrackSpan {
        const Built* built;
        uint32_t track, tracks;
    };

    explicit Model(AlbumList* owner) : QAbstractItemModel(owner), owner_(owner) {}

    int sectionCount() const { return !sections_ || sections_->nodes->empty() ? 0 : int((*sections_->nodes)[0].child); }

    QModelIndex allMusicIndex() const {
        return built_ ? createIndex(sectionCount(), 0, quintptr(0)) : QModelIndex{};
    }

    void reset(BuiltRef built, BuiltRef sections) {
        beginResetModel();
        built_ = std::move(built);
        sections_ = std::move(sections);
        leafCache_.clear();
        countCache_.clear();
        endResetModel();
    }

    void clearSections() {
        const int n = sectionCount();
        if (!n) { sections_.reset(); return; }
        beginRemoveRows({}, 0, n - 1);
        sections_.reset();
        countCache_.clear();
        endRemoveRows();
    }

    void insertSections(BuiltRef sections) {
        const int n = !sections || sections->nodes->empty() ? 0 : int((*sections->nodes)[0].child);
        if (!n) { sections_ = std::move(sections); return; }
        beginInsertRows({}, 0, n - 1);
        sections_ = std::move(sections);
        endInsertRows();
    }

    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override {
        if (column != 0 || row < 0 || !built_) return {};
        if (!parent.isValid()) {
            const int secs = sectionCount();
            if (row < secs) return createIndex(row, 0, quintptr(uint32_t(row) | kInSection));
            if (row == secs) return createIndex(row, 0, quintptr(0));
            return {};
        }
        const uint32_t pid = uint32_t(parent.internalId());
        if (pid & kIsLeaf) return {};
        const Built* from = builtFor(pid);
        if (!from) return {};
        const uint32_t pIdx = pid & kNodeMask;
        const Node& pNode = (*from->nodes)[pIdx];
        if (pNode.child == kLazyLeaf) {
            const auto& groups = leafGroups(pIdx);
            return size_t(row) < groups.size() ? createIndex(row, 0, quintptr(pIdx | kIsLeaf)) : QModelIndex{};
        }
        return uint32_t(row) < pNode.children ? createIndex(row, 0, quintptr((pNode.child + uint32_t(row)) | (pid & kInSection))) : QModelIndex{};
    }

    QModelIndex parent(const QModelIndex& idx) const override {
        if (!idx.isValid() || !built_) return {};
        const uint32_t id = uint32_t(idx.internalId());
        if (id & kIsLeaf) {
            const uint32_t pIdx = id & kNodeMask;
            const auto& nodes = *built_->nodes;
            const uint32_t gpIdx = nodes[pIdx].parent;
            const int pRow = gpIdx == UINT32_MAX ? sectionCount() : int(pIdx - nodes[gpIdx].child);
            return createIndex(pRow, 0, quintptr(pIdx));
        }
        const bool inSec = (id & kInSection) != 0;
        const Built* from = builtFor(id);
        if (!from) return {};
        const auto& nodes = *from->nodes;
        const uint32_t pIdx = nodes[id & kNodeMask].parent;
        if (pIdx == UINT32_MAX) return {};
        const uint32_t gpIdx = nodes[pIdx].parent;
        const int pRow = gpIdx == UINT32_MAX ? (inSec ? int(pIdx) : sectionCount()) : int(pIdx - nodes[gpIdx].child);
        return createIndex(pRow, 0, quintptr(pIdx | (id & kInSection)));
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        if (!built_ || parent.column() > 0) return 0;
        if (!parent.isValid()) return sectionCount() + 1;
        const uint32_t pid = uint32_t(parent.internalId());
        if (pid & kIsLeaf) return 0;
        const Built* from = builtFor(pid);
        if (!from) return 0;
        const uint32_t pIdx = pid & kNodeMask;
        const Node& pNode = (*from->nodes)[pIdx];
        if (pNode.child == kLazyLeaf) return int(leafGroups(pIdx).size());
        return int(pNode.children);
    }

    int columnCount(const QModelIndex& = {}) const override { return 1; }

    bool hasChildren(const QModelIndex& parent = {}) const override {
        if (!built_) return false;
        if (!parent.isValid()) return true;
        const uint32_t pid = uint32_t(parent.internalId());
        if (pid & kIsLeaf) return false;
        const Built* from = builtFor(pid);
        if (!from) return false;
        const Node& pNode = (*from->nodes)[pid & kNodeMask];
        return pNode.children > 0 || pNode.child == kLazyLeaf;
    }

    QVariant data(const QModelIndex& idx, int role = Qt::DisplayRole) const override {
        if (!idx.isValid() || !built_ || role != Qt::DisplayRole) return {};
        const uint32_t id = uint32_t(idx.internalId());
        if (id & kIsLeaf) {
            const auto& groups = leafGroups(id & kNodeMask);
            if (idx.row() < 0 || size_t(idx.row()) >= groups.size()) return {};
            const LeafGroup& g = groups[size_t(idx.row())];
            if (!owner_->counts_) return g.name;
            const uint32_t count = fileCount(*built_, UINT32_MAX, g.track, g.tracks);
            return count > 1 ? g.name + QString(" (%1)").arg(count) : g.name;
        }
        const bool inSec = (id & kInSection) != 0;
        const uint32_t nodeIdx = id & kNodeMask;
        if (!inSec && nodeIdx == 0 && !owner_->c_->libraryLoaded()) return QStringLiteral("Loading...");
        const Built* from = builtFor(id);
        if (!from) return {};
        const Node& node = (*from->nodes)[nodeIdx];
        const QString name = qt(&(*from->names)[node.name]);
        if (!owner_->counts_) return name;
        const bool branch = node.children > 0 || node.child == kLazyLeaf;
        const uint32_t count = fileCount(*from, id, node.track, node.tracks);
        return (branch || count > 1) ? name + QString(" (%1)").arg(count) : name;
    }

    Qt::ItemFlags flags(const QModelIndex& idx) const override {
        if (!idx.isValid()) return Qt::NoItemFlags;
        Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
        if (!hasChildren(idx)) f |= Qt::ItemNeverHasChildren;
        return f;
    }

    QStringList mimeTypes() const override { return {"text/uri-list"}; }
    QMimeData* mimeData(const QModelIndexList&) const override { return dragged(owner_->selectedTracks()); }

    QString rawName(const QModelIndex& idx) const {
        if (!idx.isValid() || !built_) return {};
        const uint32_t id = uint32_t(idx.internalId());
        if (id & kIsLeaf) {
            const auto& groups = leafGroups(id & kNodeMask);
            return idx.row() >= 0 && size_t(idx.row()) < groups.size() ? groups[size_t(idx.row())].name : QString();
        }
        const Built* from = builtFor(id);
        return from ? qt(&(*from->names)[(*from->nodes)[id & kNodeMask].name]) : QString();
    }

    TrackSpan trackSpan(const QModelIndex& idx) const {
        if (!idx.isValid() || !built_) return {nullptr, 0, 0};
        const uint32_t id = uint32_t(idx.internalId());
        if (id & kIsLeaf) {
            const auto& groups = leafGroups(id & kNodeMask);
            if (idx.row() < 0 || size_t(idx.row()) >= groups.size()) return {nullptr, 0, 0};
            const LeafGroup& g = groups[size_t(idx.row())];
            return {built_.get(), g.track, g.tracks};
        }
        const Built* from = builtFor(id);
        if (!from) return {nullptr, 0, 0};
        const Node& node = (*from->nodes)[id & kNodeMask];
        return {from, node.track, node.tracks};
    }

private:
    static constexpr size_t kMaxLeafCache = 64;
    struct LeafEntry {
        uint32_t node;
        std::vector<LeafGroup> groups;
    };

    const Built* builtFor(uint32_t id) const { return (id & kInSection) ? sections_.get() : built_.get(); }

    const std::vector<LeafGroup>& leafGroups(uint32_t nodeIdx) const {
        for (size_t i = 0; i < leafCache_.size(); ++i) {
            if (leafCache_[i].node == nodeIdx) {
                if (i > 0) std::rotate(leafCache_.begin(), leafCache_.begin() + ptrdiff_t(i), leafCache_.begin() + ptrdiff_t(i) + 1);
                return leafCache_.front().groups;
            }
        }
        const Node& node = (*built_->nodes)[nodeIdx];
        const auto& lib = *built_->library;
        const auto& tracks = *built_->tracks;
        std::vector<LeafGroup> groups;
        groups.reserve(node.tracks);
        std::string prevFolded;
        for (uint32_t i = node.track; i < node.track + node.tracks; ++i) {
            const core::Track& t = lib[tracks[i]];
            std::string name;
            if (built_->folderLeaves) {
                const std::string p = t.path.str();
                name = p.substr(p.rfind('/') + 1);
            } else {
                name = (*built_->leafFormat)(t);
            }
            std::string folded = core::fold(name);
            if (!groups.empty() && core::compareFolded(prevFolded, folded) == 0) {
                ++groups.back().tracks;
            } else {
                groups.push_back({qt(name), i, 1});
                prevFolded = std::move(folded);
            }
        }
        if (leafCache_.size() >= kMaxLeafCache) leafCache_.pop_back();
        leafCache_.insert(leafCache_.begin(), LeafEntry{nodeIdx, std::move(groups)});
        return leafCache_.front().groups;
    }

    uint32_t fileCount(const Built& from, uint32_t cacheKey, uint32_t track, uint32_t tracks) const {
        if (!from.files || tracks <= 1) return tracks;
        if (cacheKey != UINT32_MAX) {
            if (const auto it = countCache_.find(cacheKey); it != countCache_.end()) return it->second;
        }
        std::vector<uint32_t> inside;
        inside.reserve(tracks);
        const auto& files = *from.files;
        const auto& list = *from.tracks;
        for (uint32_t i = track; i < track + tracks; ++i) inside.push_back(files[list[i]]);
        std::sort(inside.begin(), inside.end());
        const uint32_t count = uint32_t(std::unique(inside.begin(), inside.end()) - inside.begin());
        if (cacheKey != UINT32_MAX && tracks > 32) {
            if (countCache_.size() >= 4096) countCache_.clear();
            countCache_.emplace(cacheKey, count);
        }
        return count;
    }

    AlbumList* owner_;
    BuiltRef built_, sections_;
    mutable std::vector<LeafEntry> leafCache_;
    mutable std::unordered_map<uint32_t, uint32_t> countCache_;
};

class AlbumList::Tree : public Calm<QTreeView> {
public:
    explicit Tree(AlbumList* owner) : Calm(owner), owner_(owner) {}

protected:
    void startDrag(Qt::DropActions) override {
        if (!selectionModel()->hasSelection()) return;
        auto* drag = new QDrag(this);
        drag->setMimeData(dragged(owner_->selectedTracks()));
        drag->exec(Qt::CopyAction);
    }

    void contextMenuEvent(QContextMenuEvent* e) override {
        if (!selectionModel()->hasSelection()) return;
        const QPointer<QMenu> menu = new QMenu(this); // not on the stack: if the layout changes while it is open, it goes with us
        fillLibraryMenu(menu, owner_->c_, owner_->selectedTracks(), owner_->title(), window());
        if (const QModelIndex at = indexAt(e->pos()); at.isValid() && !at.parent().isValid() && (uint32_t(at.internalId()) & kInSection) && owner_->model_->rawName(at) == "Random Albums") {
            auto* const first = menu->actions().value(0);
            auto* const others = new QAction("Choose others", menu);
            connect(others, &QAction::triggered, owner_, [this] { owner_->seed_ = QRandomGenerator::global()->generate(); owner_->refreshSections(); });
            menu->insertAction(first, others);
            menu->insertSeparator(first);
        }
        menu->exec(e->globalPos());
        delete menu;
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::MiddleButton) return QTreeView::mousePressEvent(e);
        const QModelIndex at = indexAt(e->position().toPoint());
        if (!at.isValid() || owner_->c_->settings().value("album_list/middle_click").toString().isEmpty()) return;
        if (!selectionModel()->isSelected(at)) selectionModel()->setCurrentIndex(at, QItemSelectionModel::ClearAndSelect);
        owner_->click("middle_click");
    }

    void keyPressEvent(QKeyEvent* e) override {
        const QModelIndex at = currentIndex();
        if ((e->key() != Qt::Key_Return && e->key() != Qt::Key_Enter) || !at.isValid()) return QTreeView::keyPressEvent(e);
        if (expandsOnDoubleClick() && model()->hasChildren(at)) setExpanded(at, !isExpanded(at));
        else owner_->click("double_click");
    }

private:
    AlbumList* owner_;
};

AlbumList::AlbumList(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), view_(new QComboBox), filter_(new QLineEdit), model_(new Model(this)), tree_(new Tree(this)), seed_(QRandomGenerator::global()->generate()) {
    connect(filter_->addAction(helpIcon(), QLineEdit::TrailingPosition), &QAction::triggered, this, [this] { showQueryHelp(this); });
    filter_->setClearButtonEnabled(true);
    tree_->setModel(model_);
    tree_->setObjectName("album_list");
    tree_->setHeaderHidden(true);
    const auto font = [this] { tree_->setFont(lookFont("album_list")); };
    connect(c_, &Controller::styleChanged, tree_, font);
    font();
    tree_->setUniformRowHeights(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setDragEnabled(true);
    tree_->setDragDropMode(QAbstractItemView::DragOnly);
    loadOptions();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(tree_, 1);
    auto* below = new QGridLayout;
    below->setContentsMargins(4, 0, 4, 4);
    below->setHorizontalSpacing(8);
    below->setVerticalSpacing(1);
    below->addWidget(new QLabel("View"), 0, 0);
    below->addWidget(new QLabel("Filter"), 0, 1);
    below->addWidget(view_, 1, 0);
    below->addWidget(filter_, 1, 1);
    below->setColumnStretch(0, 1);
    below->setColumnStretch(1, 1);
    for (auto* w : std::initializer_list<QWidget*>{view_, filter_}) { w->setMinimumWidth(40); w->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); }
    layout->addLayout(below);
    connect(view_, &QComboBox::currentIndexChanged, this, [this](int i) { closed_ = false; c_->settings().setValue(kView, i); rebuild(); });
    connect(c_, &Controller::styleChanged, this, [this] {
        const auto before = std::tuple(format(), counts_, wanted_);
        loadOptions();
        if (before != std::tuple(format(), counts_, wanted_)) rebuild();
    });
    filter_->setObjectName("album_filter");
    wait_.setSingleShot(true);
    wait_.setInterval(100);
    connect(filter_, &QLineEdit::textChanged, this, [this] { closed_ = false; wait_.start(); }); // to see what is found
    connect(&wait_, &QTimer::timeout, this, &AlbumList::rebuild);
    pool_.setMaxThreadCount(1);
    const auto onLibrary = [this] {
        if (wasShown_ && !isVisible()) {
            if (stop_) *stop_ = true;
            ++version_; // what is under way is not to be shown, as it would bring the old library back
            if (!savedState_ && built_) {
                State& s = savedState_.emplace();
                const int oldTop = model_->rowCount();
                for (int i = 0; i < oldTop; ++i) remember(s, model_->index(i, 0), "", false);
            }
            all_.reset();
            built_.reset();
            sections_.reset();
            model_->reset({}, {});
            dirty_ = true;
            return;
        }
        rebuild();
    };
    connect(c_, &Controller::libraryChanged, this, onLibrary);
    connect(c_, &Controller::libraryGrew, this, onLibrary);
    connect(c_, &Controller::statisticsChanged, this, [this] {
        if (!core::usesStatistics(format()) && !core::usesStatistics(std8(filter_->text()))) return refreshSections();
        all_ = nullptr;
        rebuild();
    });
    const auto isMusic = [](const QModelIndex& idx) { return idx.isValid() && !idx.parent().isValid() && idx.internalId() == 0; };
    connect(tree_, &QTreeView::collapsed, this, [this, isMusic](const QModelIndex& idx) { if (isMusic(idx)) closed_ = true; });
    connect(tree_, &QTreeView::expanded, this, [this, isMusic](const QModelIndex& idx) { if (isMusic(idx)) closed_ = false; });
    connect(tree_, &QTreeView::doubleClicked, this, [this](const QModelIndex& idx) {
        if (!tree_->expandsOnDoubleClick() || !model_->hasChildren(idx)) click("double_click"); // else it opens or closes
    });
    send_.setSingleShot(true);
    send_.setInterval(100);
    connect(&send_, &QTimer::timeout, this, &AlbumList::send);
    connect(tree_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        if (same_) return;
        auto t = selectedTracks();
        if (t.empty()) return send_.stop();
        c_->setSelection(std::move(t));
        if (selectionPlaylist(false).on(c_->settings())) send_.start();
    });
    rebuild();
}

void AlbumList::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    wasShown_ = true;
    if (std::exchange(dirty_, false)) rebuild();
}

void AlbumList::loadOptions() {
    QSettings& s = c_->settings();
    if (auto now = views(s); now != views_) {
        // What this one shows stays, as another may show something else
        const auto same = views_.empty() ? now.end() : std::find(now.begin(), now.end(), views_[size_t(view_->currentIndex())]);
        const int at = same != now.end() ? int(same - now.begin()) : std::clamp(s.value(kView, 0).toInt(), 0, int(now.size()) - 1);
        const QSignalBlocker quiet(view_);
        views_ = std::move(now);
        view_->clear();
        for (auto& v : views_) view_->addItem(v.title);
        view_->setCurrentIndex(at);
    }
    counts_ = s.value("album_list/counts", true).toBool();
    wanted_ = sections(c_->settings());
    tree_->setExpandsOnDoubleClick(s.value("album_list/double_click").toString().isEmpty());
}
void AlbumList::setView(const QString& name) {
    if (const int i = view_->findText(name, Qt::MatchExactly); i >= 0) view_->setCurrentIndex(i);
}
void AlbumList::loadView() { view_->setCurrentIndex(std::clamp(c_->settings().value(kView, 0).toInt(), 0, view_->count() - 1)); }
void AlbumList::send() {
    send_.stop();
    if (const auto t = selectedTracks(); !t.empty()) selectionPlaylist(false).send(c_, t);
}
void AlbumList::click(const char* setting) {
    const auto tracks = selectedTracks();
    const QString action = c_->settings().value(QString("album_list/") + setting).toString();
    if (tracks.empty()) return;
    const auto& playlist = selectionPlaylist(false);
    if (!action.isEmpty()) {
        if (send_.isActive()) send(); // first what the click chose
        act(c_, action, tracks, title());
    } else if (playlist.on(c_->settings())) {
        send_.stop();
        c_->playItem(playlist.send(c_, tracks), 0);
    } else addToCurrent(c_, tracks, title());
}

void AlbumList::rebuild() {
    dirty_ = false;
    const uint64_t version = ++version_;
    if (stop_) *stop_ = true;
    stop_ = std::make_shared<std::atomic<bool>>(false);
    const auto library = c_->library().tracks();
    const std::string fmt = format();
    const auto folders = c_->library().folders();
    wanted_ = sections(c_->settings());
    BuiltRef last = all_ && all_->library == library && all_->format == fmt && all_->folders == folders ? all_ : BuiltRef{};
    struct Work { BuiltRef all, shown, sections; };
    const auto work = [library, last = std::move(last), stop = stop_, filter = std8(filter_->text().trimmed()), format = fmt, folders, wanted = wanted_, seed = seed_] {
        Work out;
        out.all = last;
        if (!out.all) out.all = build(library, format, folders, !wanted.isEmpty());
        else if (!wanted.isEmpty() && !out.all->albums) out.all = numbered(out.all);
        out.shown = filter.empty() ? out.all : filtered(*out.all, filter, *stop);
        if (!wanted.isEmpty() && !*stop) out.sections = sectionsOf(*out.shown, wanted, seed);
        return out;
    };
    const auto done = [this, version](Work built) {
        if (version == version_) return show(std::move(built.all), std::move(built.shown), std::move(built.sections));
        // Something else is typed by now, for which this is still of use
        if (built.all && built.all->library == c_->library().tracks() && built.all->format == format() && built.all->folders == c_->library().folders()) all_ = std::move(built.all);
    };
    if (library->size() < 3000) return done(work()); // takes a moment only
    pool_.clear();
    pool_.start([this, work, done] {
        QMetaObject::invokeMethod(this, [done, built = work()]() mutable { done(std::move(built)); });
    });
}

AlbumList::BuiltRef AlbumList::build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& pattern, const std::vector<std::string>& folders, bool needAlbums) {
    const bool folderMode = pattern == kFolders;
    std::optional<core::TitleFormat> leafFormat;
    std::vector<Node> nodes;
    std::vector<uint32_t> tracks;
    std::vector<char> text;
    bool uniqueFiles = true;

    {
        bool useLazy = folderMode;
        core::TitleFormat branchFormat;
        const core::TitleFormat cueTitle("[%tracknumber%. ]%title%");
        if (!folderMode) {
            if (const auto split = splitPattern(pattern)) {
                branchFormat = core::TitleFormat(split->first);
                leafFormat.emplace(split->second);
                useLazy = true;
            } else {
                branchFormat = core::TitleFormat(pattern);
            }
            // Check whether every track is a distinct file (library is sorted by path)
            std::string prevPath;
            for (size_t i = 0; i < library->size(); ++i) {
                const core::Track& t = (*library)[i];
                if (!t.sheet().empty() || t.subsong() != 0) { uniqueFiles = false; break; }
                std::string p = t.path.str();
                if (i > 0 && p <= prevPath) { uniqueFiles = false; break; }
                prevPath = std::move(p);
            }
        }

        // Each branch name once, then sorted, so that rows compare as numbers.
        std::unordered_map<std::string, uint32_t> ids;
        std::vector<const std::string*> names;
        std::vector<uint32_t> levels; // of all rows
        struct Row { uint32_t from, track; uint16_t count; uint8_t hasLazy; };
        std::vector<Row> rows;
        rows.reserve(library->size());
        std::string prevPath;
        for (size_t i = 0; i < library->size(); ++i) {
            const core::Track& t = (*library)[i];
            Row row{uint32_t(levels.size()), uint32_t(i), 0, 0};
            const auto level = [&](std::string name) {
                const auto [at, fresh] = ids.emplace(std::move(name), uint32_t(names.size()));
                if (fresh) names.push_back(&at->first);
                levels.push_back(at->second);
                ++row.count;
            };
            const auto addSegments = [&](std::string_view str, char sep) {
                for (size_t at = 0; at <= str.size();) {
                    const size_t end = std::min(str.find(sep, at), str.size());
                    if (end > at) level(std::string(str.substr(at, end - at)));
                    at = end + 1;
                }
            };
            if (folderMode) {
                const std::string path = t.path.str();
                if (uniqueFiles) {
                    if (!t.sheet().empty() || t.subsong() != 0 || (i > 0 && path <= prevPath)) uniqueFiles = false;
                    else prevPath = path;
                }
                std::string rel = path;
                for (auto& f : folders) {
                    if (path.size() > f.size() && path[f.size()] == '/' && path.compare(0, f.size(), f) == 0) {
                        rel = f.substr(f.rfind('/') + 1) + path.substr(f.size());
                        break;
                    }
                }
                if (t.subsong() || !t.sheet().empty()) {
                    rel += "/" + cueTitle(t);
                    addSegments(rel, '/');
                    if (!row.count) level("?");
                } else {
                    const size_t slash = rel.rfind('/');
                    if (slash != rel.npos && slash + 1 < rel.size()) {
                        addSegments(std::string_view(rel).substr(0, slash), '/');
                        if (row.count) {
                            row.hasLazy = 1;
                        } else {
                            level(rel.substr(slash + 1));
                        }
                    } else {
                        addSegments(rel, '/');
                        if (!row.count) level("?");
                    }
                }
            } else {
                const std::string formatted = branchFormat(t);
                addSegments(formatted, '|');
                if (useLazy) row.hasLazy = 1;
                else if (!row.count) level("?");
            }
            rows.push_back(row);
        }
        prevPath.clear();
        prevPath.shrink_to_fit();

        std::vector<uint32_t> order(names.size()), rank(names.size());
        std::iota(order.begin(), order.end(), 0);
        {
            std::vector<std::string> folded(names.size());
            for (size_t i = 0; i < names.size(); ++i) folded[i] = core::fold(*names[i]);
            std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return core::compareFolded(folded[a], folded[b]) < 0; });
            // Names that differ only in case or accents belong together.
            for (size_t i = 1; i < order.size(); ++i) rank[order[i]] = rank[order[i - 1]] + (core::compareFolded(folded[order[i - 1]], folded[order[i]]) != 0);
        }
        order.clear();
        order.shrink_to_fit();

        std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
            for (uint32_t i = 0; i < std::min<uint32_t>(a.count, b.count); ++i)
                if (const uint32_t x = rank[levels[a.from + i]], y = rank[levels[b.from + i]]; x != y) return x < y;
            return a.count != b.count ? a.count < b.count : a.track < b.track;
        });

        const auto keep = [&](const std::string& name) {
            const auto at = uint32_t(text.size());
            text.insert(text.end(), name.c_str(), name.c_str() + name.size() + 1);
            return at;
        };
        std::vector<uint32_t> kept(names.size(), UINT32_MAX);
        nodes.push_back({keep("All Music"), UINT32_MAX, 0, 0, 0, uint32_t(rows.size())});

        std::vector<std::pair<uint32_t, uint32_t>> deferredExpand;
        std::vector<std::string> leafFolded;
        std::vector<uint32_t> perm;
        std::vector<Row> sortedRows;

        // Level by level, so that children follow one another
        for (uint32_t depth = 0, n = 0; n < nodes.size(); ++depth) {
            for (const auto end = uint32_t(nodes.size()); n < end; ++n) {
                const Node node = nodes[n];
                if (!node.tracks) continue;
                bool anyDeeper = false, anyLazy = false, anyDone = false;
                for (uint32_t i = node.track; i < node.track + node.tracks; ++i) {
                    const Row& r = rows[i];
                    if (r.count > depth) anyDeeper = true;
                    else if (r.count == depth && r.hasLazy) anyLazy = true;
                    else anyDone = true;
                }
                if (!anyDeeper && !anyLazy) continue; // finished leaf

                if (anyDeeper && !anyLazy) {
                    // Normal internal branch: all remaining tracks use pre-ranked levels
                    const auto child = uint32_t(nodes.size());
                    uint32_t last = 0;
                    for (uint32_t i = node.track; i < node.track + node.tracks; ++i) {
                        if (rows[i].count <= depth) continue;
                        const uint32_t name = levels[rows[i].from + depth];
                        if (nodes.size() == child || rank[name] != last) {
                            if (kept[name] == UINT32_MAX) kept[name] = keep(*names[name]);
                            nodes.push_back({kept[name], n, 0, 0, i, 0});
                            last = rank[name];
                        }
                        ++nodes.back().tracks;
                    }
                    nodes[n].child = nodes.size() == child ? 0 : child;
                    nodes[n].children = uint32_t(nodes.size()) - child;
                    continue;
                }

                if (!anyDeeper && !anyDone) {
                    // Pure lazy leaf branch (common case for albums and leaf folders)
                    if (node.tracks == 1) {
                        if (!folderMode) {
                            const std::string s = (*leafFormat)((*library)[rows[node.track].track]);
                            if (s.empty() || s.find('|') != s.npos) { deferredExpand.emplace_back(n, depth); continue; }
                        }
                        nodes[n].child = kLazyLeaf;
                        nodes[n].children = 0;
                        continue;
                    }
                    leafFolded.clear();
                    leafFolded.reserve(node.tracks);
                    bool complex = false;
                    for (uint32_t i = node.track; i < node.track + node.tracks; ++i) {
                        const core::Track& t = (*library)[rows[i].track];
                        std::string s;
                        if (folderMode) {
                            const std::string p = t.path.str();
                            s = p.substr(p.rfind('/') + 1);
                        } else {
                            s = (*leafFormat)(t);
                            if (s.empty() || s.find('|') != s.npos) { complex = true; break; }
                        }
                        leafFolded.push_back(core::fold(s));
                    }
                    if (complex) {
                        deferredExpand.emplace_back(n, depth);
                        continue;
                    }
                    perm.resize(node.tracks);
                    std::iota(perm.begin(), perm.end(), 0);
                    std::sort(perm.begin(), perm.end(), [&](uint32_t a, uint32_t b) {
                        if (const int c = core::compareFolded(leafFolded[a], leafFolded[b]); c != 0) return c < 0;
                        return rows[node.track + a].track < rows[node.track + b].track;
                    });
                    sortedRows.resize(node.tracks);
                    for (uint32_t k = 0; k < node.tracks; ++k) sortedRows[k] = rows[node.track + perm[k]];
                    std::copy(sortedRows.begin(), sortedRows.end(), rows.begin() + node.track);
                    nodes[n].child = kLazyLeaf;
                    nodes[n].children = 0;
                    continue;
                }

                // Mixed branch: e.g. a folder containing both subfolders and direct files
                struct LazyItem { std::string name, folded; };
                std::vector<LazyItem> lazyItems;
                std::vector<uint8_t> kind(node.tracks, 0); // 0: done/empty, 1: direct lazy leaf, 2: branch level
                std::vector<uint32_t> ref(node.tracks, 0);
                bool hasPipe = false;
                for (uint32_t k = 0; k < node.tracks; ++k) {
                    const Row& r = rows[node.track + k];
                    if (r.count > depth) {
                        kind[k] = 2;
                        ref[k] = levels[r.from + depth];
                    } else if (r.count == depth && r.hasLazy) {
                        const core::Track& t = (*library)[r.track];
                        std::string s;
                        if (folderMode) {
                            const std::string p = t.path.str();
                            s = p.substr(p.rfind('/') + 1);
                        } else {
                            s = (*leafFormat)(t);
                            if (s.find('|') != s.npos) { hasPipe = true; break; }
                            if (s.empty() && n == 0) s = "?";
                        }
                        if (!s.empty()) {
                            kind[k] = 1;
                            ref[k] = uint32_t(lazyItems.size());
                            std::string f = core::fold(s);
                            lazyItems.push_back({std::move(s), std::move(f)});
                        }
                    }
                }
                if (hasPipe) {
                    deferredExpand.emplace_back(n, depth);
                    continue;
                }
                std::unordered_map<uint32_t, std::string> branchFold;
                for (uint32_t k = 0; k < node.tracks; ++k) {
                    if (kind[k] == 2) {
                        auto [it, fresh] = branchFold.try_emplace(ref[k]);
                        if (fresh) it->second = core::fold(*names[ref[k]]);
                    }
                }
                const auto foldedVal = [&](uint32_t k) -> const std::string& {
                    return kind[k] == 1 ? lazyItems[ref[k]].folded : branchFold.at(ref[k]);
                };
                perm.resize(node.tracks);
                std::iota(perm.begin(), perm.end(), 0);
                std::sort(perm.begin(), perm.end(), [&](uint32_t a, uint32_t b) {
                    const bool hasA = kind[a] != 0, hasB = kind[b] != 0;
                    if (hasA != hasB) return !hasA;
                    if (!hasA) return a < b;
                    if (const int c = core::compareFolded(foldedVal(a), foldedVal(b)); c != 0) return c < 0;
                    const bool contA = kind[a] == 2 && (rows[node.track + a].count > depth + 1 || rows[node.track + a].hasLazy);
                    const bool contB = kind[b] == 2 && (rows[node.track + b].count > depth + 1 || rows[node.track + b].hasLazy);
                    if (contA != contB) return !contA;
                    if (!contA) return rows[node.track + a].track < rows[node.track + b].track;
                    return a < b;
                });
                sortedRows.resize(node.tracks);
                for (uint32_t k = 0; k < node.tracks; ++k) {
                    sortedRows[k] = rows[node.track + perm[k]];
                    if (kind[perm[k]] != 2) sortedRows[k].hasLazy = 0;
                }
                std::copy(sortedRows.begin(), sortedRows.end(), rows.begin() + node.track);
                const auto child = uint32_t(nodes.size());
                const std::string* lastFold = nullptr;
                for (uint32_t k = 0; k < node.tracks; ++k) {
                    const uint32_t p = perm[k];
                    if (kind[p] == 0) continue;
                    const std::string& f = foldedVal(p);
                    if (nodes.size() == child || core::compareFolded(*lastFold, f) != 0) {
                        uint32_t nameAt;
                        if (kind[p] == 2) {
                            const uint32_t id = ref[p];
                            if (kept[id] == UINT32_MAX) kept[id] = keep(*names[id]);
                            nameAt = kept[id];
                        } else {
                            nameAt = keep(lazyItems[ref[p]].name);
                        }
                        nodes.push_back({nameAt, n, 0, 0, node.track + k, 0});
                        lastFold = &f;
                    }
                    ++nodes.back().tracks;
                }
                nodes[n].child = nodes.size() == child ? 0 : child;
                nodes[n].children = uint32_t(nodes.size()) - child;
            }
        }

        tracks.reserve(rows.size());
        for (auto& r : rows) tracks.push_back(r.track);

        // Rare fallback: expand any branch whose formatted leaf text contained '|' or was empty
        for (const auto& [branchIdx, depth] : deferredExpand) {
            const uint32_t start = nodes[branchIdx].track, count = nodes[branchIdx].tracks;
            std::vector<std::vector<std::string>> rem(count), remFolded(count);
            std::vector<uint32_t> localTracks(count);
            for (uint32_t k = 0; k < count; ++k) {
                const uint32_t i = start + k;
                const uint32_t t = tracks[i];
                localTracks[k] = t;
                for (uint32_t d = depth; d < rows[i].count; ++d) rem[k].push_back(*names[levels[rows[i].from + d]]);
                if (rows[i].hasLazy) {
                    const std::string leaf = (*leafFormat)((*library)[t]);
                    for (size_t at = 0; at <= leaf.size();) {
                        const size_t end = std::min(leaf.find('|', at), leaf.size());
                        if (end > at) rem[k].push_back(leaf.substr(at, end - at));
                        at = end + 1;
                    }
                }
                if (branchIdx == 0 && rem[k].empty()) rem[k].push_back("?");
                remFolded[k].reserve(rem[k].size());
                for (const auto& s : rem[k]) remFolded[k].push_back(core::fold(s));
            }
            perm.resize(count);
            std::iota(perm.begin(), perm.end(), 0);
            std::sort(perm.begin(), perm.end(), [&](uint32_t a, uint32_t b) {
                const size_t m = std::min(remFolded[a].size(), remFolded[b].size());
                for (size_t d = 0; d < m; ++d)
                    if (const int c = core::compareFolded(remFolded[a][d], remFolded[b][d]); c != 0) return c < 0;
                return remFolded[a].size() != remFolded[b].size() ? remFolded[a].size() < remFolded[b].size() : localTracks[a] < localTracks[b];
            });
            for (uint32_t k = 0; k < count; ++k) tracks[start + k] = localTracks[perm[k]];
            std::vector<uint32_t> queue{branchIdx};
            for (uint32_t ld = 0; !queue.empty(); ++ld) {
                std::vector<uint32_t> nextQueue;
                for (const uint32_t cur : queue) {
                    const Node node = nodes[cur];
                    const auto child = uint32_t(nodes.size());
                    const std::string* lastFold = nullptr;
                    for (uint32_t i = node.track; i < node.track + node.tracks; ++i) {
                        const uint32_t p = perm[i - start];
                        if (rem[p].size() <= ld) continue;
                        if (nodes.size() == child || core::compareFolded(*lastFold, remFolded[p][ld]) != 0) {
                            nodes.push_back({keep(rem[p][ld]), cur, 0, 0, i, 0});
                            lastFold = &remFolded[p][ld];
                            nextQueue.push_back(uint32_t(nodes.size()) - 1);
                        }
                        ++nodes.back().tracks;
                    }
                    nodes[cur].child = nodes.size() == child ? 0 : child;
                    nodes[cur].children = uint32_t(nodes.size()) - child;
                }
                queue = std::move(nextQueue);
            }
        }
    }

    nodes.shrink_to_fit();
    tracks.shrink_to_fit();
    text.shrink_to_fit();

    Built out;
    out.format = pattern;
    out.folders = folders;
    out.nodes = std::make_shared<const std::vector<Node>>(std::move(nodes));
    out.tracks = std::make_shared<const std::vector<uint32_t>>(std::move(tracks));
    out.names = std::make_shared<const std::vector<char>>(std::move(text));
    if (!uniqueFiles) out.files = std::make_shared<const std::vector<uint32_t>>(library::fileNumbers(*library));
    if (needAlbums) out.albums = albumsOf(*library);
    out.leafFormat = std::move(leafFormat);
    out.folderLeaves = folderMode;
    out.library = std::move(library);
    return std::make_shared<const Built>(std::move(out));
}

AlbumList::BuiltRef AlbumList::filtered(const Built& all, const std::string& filter, const std::atomic<bool>& stop) {
    std::vector<size_t> which;
    try { which = core::Query(filter).select(*all.library, int64_t(time(nullptr)), &stop); }
    catch (const core::QueryError&) {} // half typed
    std::vector<uint8_t> stays(all.library->size());
    for (const size_t i : which) stays[i] = 1;
    std::vector<uint32_t> tracks;
    std::vector<uint32_t> before; // how many of those ahead of each track in the tree stay
    before.reserve(all.tracks->size() + 1);
    for (const uint32_t t : *all.tracks) {
        before.push_back(uint32_t(tracks.size()));
        if (stays[t]) tracks.push_back(t);
    }
    before.push_back(uint32_t(tracks.size()));
    std::vector<Node> nodes;
    const auto& allNodes = *all.nodes;
    // The same nodes in the same order, without the empty ones
    const auto add = [&](uint32_t n, uint32_t parent) {
        const Node& node = allNodes[n];
        const uint32_t from = before[node.track], count = before[node.track + node.tracks] - from;
        if (count || !n) nodes.push_back({node.name, parent, n, 0, from, count}); // child: which it was, until its own are there
    };
    add(0, UINT32_MAX);
    for (size_t n = 0; n < nodes.size(); ++n) {
        const Node& was = allNodes[nodes[n].child];
        if (was.child == kLazyLeaf) {
            nodes[n].child = nodes[n].tracks ? kLazyLeaf : 0;
            nodes[n].children = 0;
            continue;
        }
        const auto child = uint32_t(nodes.size());
        for (uint32_t c = was.child; c < was.child + was.children; ++c) add(c, uint32_t(n));
        nodes[n].child = nodes.size() == child ? 0 : child;
        nodes[n].children = uint32_t(nodes.size()) - child;
    }
    nodes.shrink_to_fit();
    tracks.shrink_to_fit();
    Built out;
    out.library = all.library;
    out.format = all.format;
    out.folders = all.folders;
    out.nodes = std::make_shared<const std::vector<Node>>(std::move(nodes));
    out.tracks = std::make_shared<const std::vector<uint32_t>>(std::move(tracks));
    out.names = all.names;
    out.files = all.files;
    out.albums = all.albums;
    out.leafFormat = all.leafFormat;
    out.folderLeaves = all.folderLeaves;
    return std::make_shared<const Built>(std::move(out));
}

AlbumList::BuiltRef AlbumList::numbered(const BuiltRef& all) {
    if (all->albums) return all;
    Built out = *all; // cheap: nodes, tracks, names, files are shared_ptrs
    out.albums = albumsOf(*all->library);
    return std::make_shared<const Built>(std::move(out));
}

AlbumList::BuiltRef AlbumList::sectionsOf(const Built& built, const QStringList& which, uint32_t seed) {
    const auto& library = *built.library;
    const auto& albumOf = *built.albums;
    const auto& builtTracks = *built.tracks;
    struct Album { int64_t added = 0, plays = 0, last = 0; bool there = false; };
    std::vector<Album> albums(albumOf.empty() ? 0 : *std::max_element(albumOf.begin(), albumOf.end()) + 1);
    const bool played = which.contains("most") || which.contains("recent");
    std::vector<uint32_t> starred;
    for (const uint32_t i : builtTracks) {
        Album& a = albums[albumOf[i]];
        a.there = true;
        a.added = std::max(a.added, library[i].added);
        if (played) {
            const core::Statistic s = core::statistics().get(library[i]);
            a.plays += s.plays;
            a.last = std::max(a.last, s.last);
        }
        if (library[i].has(kStarred)) starred.push_back(i);
    }

    Built out;
    out.library = built.library;
    out.files = built.files;
    std::vector<char> text;
    const auto keep = [&](const std::string& name) { const auto at = uint32_t(text.size()); text.insert(text.end(), name.c_str(), name.c_str() + name.size() + 1); return at; };
    const core::TitleFormat title("[%album artist% - ]%album%"), track("[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%");
    struct Row { std::string name; uint32_t track; };
    using Rows = std::vector<Row>;
    std::vector<std::vector<Rows>> all; // the albums of each section
    std::vector<const char*> titles;
    const auto fill = [&](const Section& s, const std::vector<uint32_t>& order, const std::vector<uint32_t>& srcTracks) { // order: of the albums
        std::unordered_map<uint32_t, size_t> place;
        for (size_t i = 0; i < order.size(); ++i) place.emplace(order[i], i);
        std::vector<Rows> rows(order.size());
        for (const uint32_t i : srcTracks) if (const auto at = place.find(albumOf[i]); at != place.end()) rows[at->second].push_back({track(library[i]), i});
        for (auto& r : rows) std::stable_sort(r.begin(), r.end(), [](auto& a, auto& b) { return core::compareNatural(a.name, b.name) < 0; });
        if (order.empty()) return; // nothing to show
        all.push_back(std::move(rows));
        titles.push_back(s.title);
    };
    for (auto& s : usualSections()) {
        if (!which.contains(s.id)) continue;
        const std::string id = s.id;
        std::vector<uint32_t> order;
        if (id == "starred") {
            std::map<uint32_t, std::string> names;
            for (const uint32_t i : starred) if (const auto [at, fresh] = names.try_emplace(albumOf[i]); fresh) at->second = title(library[i]);
            for (auto& [album, name] : names) order.push_back(album);
            std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return core::compareNatural(names[a], names[b]) < 0; });
            fill(s, order, starred);
            continue;
        }
        const auto rank = [&](uint32_t n) -> int64_t { // the highest come first, and none with 0
            const Album& a = albums[n];
            if (id == "added") return a.added;
            if (id == "most") return a.plays;
            if (id == "recent") return a.last;
            std::seed_seq from{seed, n}; // stays the same while something is typed
            uint32_t r = 0;
            from.generate(&r, &r + 1);
            return int64_t(r) + 1;
        };
        std::vector<std::pair<int64_t, uint32_t>> ranks;
        for (uint32_t n = 0; n < albums.size(); ++n) if (albums[n].there) if (const int64_t r = rank(n); r > 0) ranks.push_back({-r, n});
        const auto end = ranks.begin() + ptrdiff_t(std::min(ranks.size(), kMostAlbums));
        std::partial_sort(ranks.begin(), end, ranks.end());
        for (auto i = ranks.begin(); i != end; ++i) order.push_back(i->second);
        fill(s, order, builtTracks);
    }
    std::vector<Node> nodes;
    std::vector<uint32_t> tracks;
    // Level by level, so that children follow one another
    for (size_t n = 0; n < all.size(); ++n) {
        const auto from = uint32_t(tracks.size());
        for (auto& rows : all[n]) for (auto& r : rows) tracks.push_back(r.track);
        nodes.push_back({keep(titles[n]), UINT32_MAX, 0, uint32_t(all[n].size()), from, uint32_t(tracks.size()) - from});
    }
    for (size_t n = 0; n < all.size(); ++n) {
        nodes[n].child = uint32_t(nodes.size());
        uint32_t from = nodes[n].track;
        for (auto& rows : all[n]) {
            nodes.push_back({keep(title(library[rows.front().track])), uint32_t(n), 0, uint32_t(rows.size()), from, uint32_t(rows.size())});
            from += uint32_t(rows.size());
        }
    }
    for (size_t n = all.size(), section = 0; section < all.size(); ++section)
        for (auto& rows : all[section]) {
            const uint32_t albumNode = uint32_t(n++);
            nodes[albumNode].child = uint32_t(nodes.size());
            const uint32_t from = nodes[albumNode].track;
            for (uint32_t i = 0; i < rows.size(); ++i) nodes.push_back({keep(rows[i].name), albumNode, 0, 0, from + i, 1});
        }
    nodes.shrink_to_fit();
    tracks.shrink_to_fit();
    text.shrink_to_fit();
    out.nodes = std::make_shared<const std::vector<Node>>(std::move(nodes));
    out.tracks = std::make_shared<const std::vector<uint32_t>>(std::move(tracks));
    out.names = std::make_shared<const std::vector<char>>(std::move(text));
    return std::make_shared<const Built>(std::move(out));
}

void AlbumList::remember(State& state, const QModelIndex& idx, const QString& path, bool keepSelected) const {
    const bool expanded = tree_->isExpanded(idx);
    const bool sel = keepSelected && tree_->selectionModel()->isSelected(idx);
    if (!expanded && !sel) return;
    const QString p = path + QChar(1) + model_->rawName(idx);
    if (!path.isEmpty()) state.hasInside.insert(path);
    if (sel) state.selected.insert(p);
    if (!expanded) return;
    state.open.insert(p);
    const int n = model_->rowCount(idx);
    for (int i = 0; i < n; ++i) remember(state, model_->index(i, 0, idx), p, keepSelected);
}

void AlbumList::restore(const State& state, const QModelIndex& idx, const QString& path, bool keepSelected) const {
    if (state.open.isEmpty() && (!keepSelected || state.selected.isEmpty())) return;
    const QString p = path + QChar(1) + model_->rawName(idx);
    if (keepSelected && state.selected.contains(p)) tree_->selectionModel()->select(idx, QItemSelectionModel::Select);
    if (!state.open.contains(p)) return;
    tree_->expand(idx);
    if (!state.hasInside.contains(p)) return;
    const int n = model_->rowCount(idx);
    for (int i = 0; i < n; ++i) restore(state, model_->index(i, 0, idx), p, keepSelected);
}

void AlbumList::showSections(BuiltRef sections) {
    State state;
    same_ = true; // what is selected
    const int oldSecs = model_->sectionCount();
    for (int i = 0; i < oldSecs; ++i) remember(state, model_->index(i, 0), "", true);
    model_->clearSections();
    sections_ = std::move(sections);
    model_->insertSections(sections_);
    const int newSecs = model_->sectionCount();
    for (int i = 0; i < newSecs; ++i) restore(state, model_->index(i, 0), "", true);
    same_ = false;
}

void AlbumList::refreshSections() {
    if (wanted_.isEmpty() || !built_ || !built_->albums || busy()) return; // busy: it comes with what is under way
    const auto done = [this, version = version_, order = ++sectionsVersion_](BuiltRef sections) { if (version == version_ && order == sectionsVersion_) showSections(std::move(sections)); };
    const auto work = [built = built_, wanted = wanted_, seed = seed_] { return sectionsOf(*built, wanted, seed); };
    if (built_->library->size() < 3000) return done(work());
    pool_.start([this, work, done] { QMetaObject::invokeMethod(this, [done, sections = work()]() mutable { done(std::move(sections)); }); });
}

void AlbumList::show(BuiltRef all, BuiltRef built, BuiltRef sections) {
    shown_ = version_;
    {
        State state; // stays open
        if (savedState_) {
            state = std::move(*savedState_);
            savedState_.reset();
        } else {
            const int oldTop = model_->rowCount();
            for (int i = 0; i < oldTop; ++i) remember(state, model_->index(i, 0), "", false);
        }
        all_ = std::move(all);
        built_ = std::move(built);
        sections_ = std::move(sections);
        model_->reset(built_, sections_);
        if (const QModelIndex music = model_->allMusicIndex(); music.isValid() && !closed_) tree_->expand(music);
        const int newTop = model_->rowCount();
        for (int i = 0; i < newTop; ++i) restore(state, model_->index(i, 0), "", false);
    }
    c_->giveBackMemory();
}

std::vector<core::TrackRef> AlbumList::selectedTracks() const {
    if (!built_) return {};
    const auto* sm = tree_->selectionModel();
    const QItemSelection selection = sm->selection();
    if (selection.isEmpty()) return {};
    std::vector<QModelIndex> chosen;
    for (const QItemSelectionRange& range : selection) {
        if (!range.isValid()) continue;
        bool parentSelected = false;
        for (QModelIndex p = range.parent(); p.isValid(); p = p.parent())
            if (sm->isSelected(p)) { parentSelected = true; break; }
        if (parentSelected) continue;
        const QModelIndex parent = range.parent();
        for (int r = range.top(); r <= range.bottom(); ++r)
            chosen.push_back(model_->index(r, 0, parent));
    }
    if (chosen.empty()) return {};
    if (chosen.size() == 1) {
        const auto [from, track, tracks] = model_->trackSpan(chosen[0]);
        if (!from) return {};
        std::vector<core::TrackRef> out;
        out.reserve(tracks);
        const auto& lib = *from->library;
        const auto& list = *from->tracks;
        for (uint32_t i = track; i < track + tracks; ++i) out.push_back({from->library, &lib[list[i]]});
        return out;
    }
    // Keep pre-order tree order when multiple nodes are selected
    const auto pathOf = [](QModelIndex idx) {
        QVarLengthArray<int, 8> path;
        for (; idx.isValid(); idx = idx.parent()) path.push_back(idx.row());
        std::reverse(path.begin(), path.end());
        return path;
    };
    std::vector<QVarLengthArray<int, 8>> paths;
    paths.reserve(chosen.size());
    for (const auto& idx : chosen) paths.push_back(pathOf(idx));
    std::vector<size_t> order(chosen.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return std::lexicographical_compare(paths[a].begin(), paths[a].end(), paths[b].begin(), paths[b].end());
    });
    std::vector<core::TrackRef> out;
    std::vector<uint8_t> seen(built_->library->size(), 0);
    const auto& lib = *built_->library;
    for (const size_t k : order) {
        const auto [from, track, tracks] = model_->trackSpan(chosen[k]);
        if (!from) continue;
        const auto& list = *from->tracks;
        for (uint32_t i = track; i < track + tracks; ++i) {
            const uint32_t t = list[i];
            if (!seen[t]) {
                seen[t] = 1;
                out.push_back({built_->library, &lib[t]});
            }
        }
    }
    return out;
}

QString AlbumList::title() const {
    for (const QItemSelectionRange& r : tree_->selectionModel()->selection())
        if (r.isValid()) return model_->rawName(r.topLeft());
    return {};
}

} // namespace lv::ui
