#include "album_list.h"
#include "look.h"
#include "dialogs.h"
#include "file_dialogs.h"
#include "playlist_view.h"
#include "core/text.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>
#include <unordered_map>
#include <unordered_set>

namespace lv::ui {

namespace {
struct View { const char *name, *format; }; // | separates the levels
constexpr View kViews[] = {
    {"by artist/album", "%album artist% - ['['%date%']' ]%album%|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by artist", "%album artist%|[%album% - ][[%discnumber%.]%tracknumber%. ]%title%"},
    {"by album", "%album%[ '['%album artist%']']|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by genre", "%genre%|%album artist%|%album%|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by year", "%date%|%album artist%|%album%|[[%discnumber%.]%tracknumber%. ][%track artist% - ]%title%"},
    {"by folder structure", ""}}; // from the path
} // namespace

class AlbumList::Tree : public QTreeWidget {
public:
    explicit Tree(AlbumList* owner) : QTreeWidget(owner), owner_(owner) {}

protected:
    QStringList mimeTypes() const override { return {"text/uri-list"}; }
    QMimeData* mimeData(const QList<QTreeWidgetItem*>&) const override {
        auto* m = new TrackMime;
        m->tracks = owner_->selectedTracks();
        QList<QUrl> urls;
        for (auto& t : m->tracks) if (const QUrl u = QUrl::fromLocalFile(qt(t->path)); urls.isEmpty() || urls.back() != u) urls.append(u);
        m->setUrls(urls);
        return m;
    }
    void contextMenuEvent(QContextMenuEvent* e) override {
        if (selectedItems().isEmpty()) return;
        QMenu menu(this);
        menu.addAction("Send to current playlist", owner_, &AlbumList::sendToCurrent);
        menu.addAction("Add to current playlist", owner_, &AlbumList::addToCurrent);
        menu.addAction("Send to new playlist", owner_, &AlbumList::sendToNew);
        menu.addSeparator();
        const auto chosen = owner_->selectedTracks();
        QMenu *gain = menu.addMenu("ReplayGain"), *tagging = menu.addMenu("Tagging"), *convert = menu.addMenu("Convert");
        for (auto* m : {gain, tagging, convert}) m->setEnabled(std::none_of(chosen.begin(), chosen.end(), [](auto& t) { return audio::isAddress(t->path); }));
        addGainActions(gain, owner_->c_, chosen, window());
        addTaggingActions(tagging, owner_->c_, chosen, window());
        addConvertActions(convert, owner_->c_, chosen, window());
        menu.exec(e->globalPos());
    }

private:
    AlbumList* owner_;
};

AlbumList::AlbumList(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), view_(new QComboBox), filter_(new QLineEdit), tree_(new Tree(this)) {
    for (auto& v : kViews) view_->addItem(v.name);
    view_->setCurrentIndex(std::clamp(c_->settings().value("album_list/view", 0).toInt(), 0, int(std::size(kViews)) - 1));
    connect(filter_->addAction(helpIcon(), QLineEdit::TrailingPosition), &QAction::triggered, this, [this] { showQueryHelp(this); });
    filter_->setClearButtonEnabled(true);
    tree_->setObjectName("album_list");
    tree_->setHeaderHidden(true);
    const auto font = [this] { tree_->setFont(lookFont("album_list")); };
    connect(c_, &Controller::styleChanged, tree_, font);
    font();
    tree_->setUniformRowHeights(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setDragEnabled(true);
    tree_->setDragDropMode(QAbstractItemView::DragOnly);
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
    connect(view_, &QComboBox::currentIndexChanged, this, [this](int i) { c_->settings().setValue("album_list/view", i); rebuild(); });
    filter_->setObjectName("album_filter");
    wait_.setSingleShot(true);
    wait_.setInterval(100);
    connect(filter_, &QLineEdit::textChanged, &wait_, qOverload<>(&QTimer::start));
    connect(&wait_, &QTimer::timeout, this, &AlbumList::rebuild);
    pool_.setMaxThreadCount(1);
    connect(c_, &Controller::libraryChanged, this, &AlbumList::rebuild);
    connect(c_, &Controller::libraryGrew, this, &AlbumList::rebuild);
    // Children are made when first shown: a large library has far more tracks than anyone opens.
    connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (!item->childCount()) fill(item, item->data(0, Qt::UserRole).toUInt());
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if (item->childIndicatorPolicy() != QTreeWidgetItem::ShowIndicator) addToCurrent(); // folders open and close
    });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] { if (auto t = selectedTracks(); !t.empty()) c_->setSelection(std::move(t)); });
    rebuild();
}

void AlbumList::rebuild() {
    const uint64_t version = ++version_;
    if (stop_) *stop_ = true;
    stop_ = std::make_shared<std::atomic<bool>>(false);
    const auto library = c_->library().tracks();
    const auto work = [library, last = all_, stop = stop_, filter = std8(filter_->text().trimmed()), format = std::string(kViews[view_->currentIndex()].format), folders = c_->library().folders()] {
        BuiltRef all = last;
        if (!all || all->library != library || all->format != format || all->folders != folders) all = build(library, format, folders);
        return std::pair(all, filter.empty() ? all : filtered(*all, filter, *stop));
    };
    const auto done = [this, version](std::pair<BuiltRef, BuiltRef> built) {
        if (version == version_) return show(std::move(built.first), std::move(built.second));
        // Something else is typed by now, for which this is still of use
        if (built.first->library == c_->library().tracks() && built.first->format == kViews[view_->currentIndex()].format) all_ = std::move(built.first);
    };
    if (library->size() < 3000) return done(work()); // takes a moment only
    pool_.clear();
    pool_.start([this, work, done] {
        QMetaObject::invokeMethod(this, [done, built = work()] { done(built); });
    });
}

AlbumList::BuiltRef AlbumList::build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& source, const std::vector<std::string>& folders) {
    const core::TitleFormat format(source), title("%filename_ext%");
    // Each name once, then sorted, so that rows compare as numbers.
    std::unordered_map<std::string, uint32_t> ids;
    std::vector<const std::string*> names;
    std::vector<uint32_t> levels; // of all rows
    struct Row { uint32_t from, count, track; };
    std::vector<Row> rows;
    rows.reserve(library->size());
    for (size_t i = 0; i < library->size(); ++i) {
        const core::Track& t = (*library)[i];
        const std::string path = source.empty() ? t.path.str() : "";
        std::string text = source.empty() ? path : format(t);
        if (source.empty()) {
            for (auto& f : folders) if (path.compare(0, f.size() + 1, f + "/") == 0) { text = f.substr(f.rfind('/') + 1) + path.substr(f.size()); break; }
            if (t.subsong || !t.sheet.empty()) text += "/" + core::TitleFormat("[%tracknumber%. ]%title%")(t);
        }
        Row row{uint32_t(levels.size()), 0, uint32_t(i)};
        const auto level = [&](std::string name) {
            const auto [at, fresh] = ids.emplace(std::move(name), uint32_t(names.size()));
            if (fresh) names.push_back(&at->first);
            levels.push_back(at->second);
            ++row.count;
        };
        const char separator = source.empty() ? '/' : '|';
        for (size_t at = 0; at <= text.size();) {
            const size_t end = std::min(text.find(separator, at), text.size());
            if (end > at) level(text.substr(at, end - at));
            at = end + 1;
        }
        if (!row.count) level("?");
        rows.push_back(row);
    }
    std::vector<uint32_t> order(names.size()), rank(names.size());
    for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    {
        std::vector<std::string> folded(names.size());
        for (size_t i = 0; i < names.size(); ++i) folded[i] = core::fold(*names[i]);
        std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return core::compareFolded(folded[a], folded[b]) < 0; });
        // Names that differ only in case or accents belong together.
        for (size_t i = 1; i < order.size(); ++i) rank[order[i]] = rank[order[i - 1]] + (core::compareFolded(folded[order[i - 1]], folded[order[i]]) != 0);
    }
    std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        for (uint32_t i = 0; i < std::min(a.count, b.count); ++i)
            if (const uint32_t x = rank[levels[a.from + i]], y = rank[levels[b.from + i]]; x != y) return x < y;
        return a.count != b.count ? a.count < b.count : a.track < b.track;
    });

    Built out;
    out.format = source;
    out.folders = folders;
    std::vector<char> text;
    out.files = std::make_shared<const std::vector<uint32_t>>(library::fileNumbers(*library));
    out.library = std::move(library);
    out.tracks.reserve(rows.size());
    for (auto& r : rows) out.tracks.push_back(r.track);
    const auto keep = [&](const std::string& name) { const auto at = uint32_t(text.size()); text.insert(text.end(), name.c_str(), name.c_str() + name.size() + 1); return at; };
    std::vector<uint32_t> kept(names.size(), UINT32_MAX);
    out.nodes.push_back({keep("All Music"), 0, 0, 0, uint32_t(rows.size())});
    // Level by level, so that children follow one another
    for (uint32_t depth = 0, n = 0; n < out.nodes.size(); ++depth) {
        for (const auto end = uint32_t(out.nodes.size()); n < end; ++n) {
            const Node node = out.nodes[n];
            const auto child = uint32_t(out.nodes.size());
            uint32_t last = 0;
            for (uint32_t i = node.track; i < node.track + node.tracks; ++i) {
                if (rows[i].count <= depth) continue; // directly in this one
                const uint32_t name = levels[rows[i].from + depth];
                if (out.nodes.size() == child || rank[name] != last) {
                    if (kept[name] == UINT32_MAX) kept[name] = keep(*names[name]);
                    out.nodes.push_back({kept[name], 0, 0, i, 0});
                    last = rank[name];
                }
                ++out.nodes.back().tracks;
            }
            out.nodes[n].child = child;
            out.nodes[n].children = uint32_t(out.nodes.size()) - child;
        }
    }
    out.nodes.shrink_to_fit();
    text.shrink_to_fit();
    out.names = std::make_shared<const std::vector<char>>(std::move(text));
    return std::make_shared<const Built>(std::move(out));
}

AlbumList::BuiltRef AlbumList::filtered(const Built& all, const std::string& filter, const std::atomic<bool>& stop) {
    std::vector<size_t> which;
    try { which = core::Query(filter).select(*all.library, int64_t(time(nullptr)), &stop); }
    catch (const core::QueryError&) {} // half typed
    std::vector<bool> stays(all.library->size());
    for (const size_t i : which) stays[i] = true;
    Built out{all.library, all.format, all.folders, {}, {}, all.names, all.files};
    std::vector<uint32_t> before; // how many of those ahead of each track in the tree stay
    before.reserve(all.tracks.size() + 1);
    for (const uint32_t t : all.tracks) {
        before.push_back(uint32_t(out.tracks.size()));
        if (stays[t]) out.tracks.push_back(t);
    }
    before.push_back(uint32_t(out.tracks.size()));
    // The same nodes in the same order, without the empty ones
    const auto add = [&](uint32_t n) {
        const Node& node = all.nodes[n];
        const uint32_t from = before[node.track], count = before[node.track + node.tracks] - from;
        if (count || !n) out.nodes.push_back({node.name, n, 0, from, count}); // child: which it was, until its own are there
    };
    add(0);
    for (size_t n = 0; n < out.nodes.size(); ++n) {
        const Node& was = all.nodes[out.nodes[n].child];
        const auto child = uint32_t(out.nodes.size());
        for (uint32_t c = was.child; c < was.child + was.children; ++c) add(c);
        out.nodes[n].child = child;
        out.nodes[n].children = uint32_t(out.nodes.size()) - child;
    }
    return std::make_shared<const Built>(std::move(out));
}

void AlbumList::show(BuiltRef all, BuiltRef built) {
    shown_ = version_;
    QStringList open; // stays open
    const std::function<void(QTreeWidgetItem*, const QString&)> remember = [&](QTreeWidgetItem* item, const QString& path) {
        for (int i = 0; i < item->childCount(); ++i)
            if (auto* child = item->child(i); child->isExpanded()) {
                const QString p = path + QChar(1) + child->data(0, Qt::UserRole + 1).toString();
                open.append(p);
                remember(child, p);
            }
    };
    remember(tree_->invisibleRootItem(), "");
    tree_->clear(); // its items are numbers of nodes
    all_ = std::move(all);
    built_ = std::move(built);
    tree_->addTopLevelItem(item(0));
    c_->giveBackMemory();
    if (!c_->libraryLoaded()) tree_->topLevelItem(0)->setText(0, "Loading...");
    tree_->topLevelItem(0)->setExpanded(true);
    const std::function<void(QTreeWidgetItem*, const QString&)> restore = [&](QTreeWidgetItem* item, const QString& path) {
        for (int i = 0; i < item->childCount(); ++i) {
            auto* child = item->child(i);
            const QString p = path + QChar(1) + child->data(0, Qt::UserRole + 1).toString();
            if (open.contains(p)) { child->setExpanded(true); restore(child, p); }
        }
    };
    if (!open.isEmpty()) restore(tree_->invisibleRootItem(), "");
}

QTreeWidgetItem* AlbumList::item(uint32_t n) const {
    const Node& node = built_->nodes[n];
    const QString name = qt(&(*built_->names)[node.name]);
    std::vector<uint32_t> inside; // counts files, of which a cue sheet makes several tracks
    for (uint32_t i = node.track; i < node.track + node.tracks; ++i) inside.push_back((*built_->files)[built_->tracks[i]]);
    std::sort(inside.begin(), inside.end());
    const auto count = std::unique(inside.begin(), inside.end()) - inside.begin();
    auto* i = new QTreeWidgetItem({node.children || count > 1 ? name + QString(" (%1)").arg(count) : name});
    i->setData(0, Qt::UserRole, n);
    i->setData(0, Qt::UserRole + 1, name);
    if (node.children) i->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    return i;
}
void AlbumList::fill(QTreeWidgetItem* parent, uint32_t n) {
    QList<QTreeWidgetItem*> items;
    const Node& node = built_->nodes[n];
    for (uint32_t c = node.child; c < node.child + node.children; ++c) items.append(item(c));
    parent->addChildren(items);
}

std::vector<core::TrackRef> AlbumList::selectedTracks() const {
    std::vector<uint32_t> which;
    const std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* item) {
        for (int i = 0; i < item->childCount(); ++i) {
            auto* child = item->child(i);
            if (child->isSelected()) {
                const Node& node = built_->nodes[child->data(0, Qt::UserRole).toUInt()];
                which.insert(which.end(), built_->tracks.begin() + node.track, built_->tracks.begin() + node.track + node.tracks);
            }
            else visit(child);
        }
    };
    visit(tree_->invisibleRootItem());
    std::vector<core::TrackRef> out;
    std::unordered_set<uint32_t> seen;
    for (const uint32_t i : which) if (seen.insert(i).second) out.push_back({built_->library, &(*built_->library)[i]});
    return out;
}

void AlbumList::sendToCurrent() {
    const core::Playlist* p = c_->lists().find(c_->active());
    if (p->automatic()) return sendToNew();
    std::vector<size_t> all(p->items.size());
    for (size_t i = 0; i < all.size(); ++i) all[i] = i;
    if (!all.empty()) c_->lists().erase(p->id, all);
    addToCurrent();
}
void AlbumList::addToCurrent() {
    if (!c_->lists().insert(c_->active(), SIZE_MAX, selectedTracks())) return sendToNew();
    c_->edited();
}
void AlbumList::sendToNew() {
    const auto tracks = selectedTracks();
    if (tracks.empty()) return;
    const auto* item = tree_->selectedItems().value(0);
    const uint64_t list = c_->lists().create(std8(item->data(0, Qt::UserRole + 1).toString()));
    c_->lists().insert(list, 0, tracks);
    c_->edited();
    c_->setActive(list);
}

} // namespace lv::ui
