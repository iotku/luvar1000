#include "album_list.h"
#include "look.h"
#include "dialogs.h"
#include "library_actions.h"
#include "core/statistics.h"
#include "core/text.h"
#include "steady.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QRandomGenerator>
#include <QVBoxLayout>

#include <algorithm>
#include <ctime>
#include <map>
#include <random>
#include <unordered_map>
#include <unordered_set>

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

class AlbumList::Tree : public Calm<QTreeWidget> {
public:
    explicit Tree(AlbumList* owner) : Calm(owner), owner_(owner) {}

protected:
    QStringList mimeTypes() const override { return {"text/uri-list"}; }
    QMimeData* mimeData(const QList<QTreeWidgetItem*>&) const override {
        return dragged(owner_->selectedTracks());
    }
    void contextMenuEvent(QContextMenuEvent* e) override {
        if (selectedItems().isEmpty()) return;
        const QPointer<QMenu> menu = new QMenu(this); // not on the stack: if the layout changes while it is open, it goes with us
        fillLibraryMenu(menu, owner_->c_, owner_->selectedTracks(), owner_->title(), window());
        if (const auto* at = itemAt(e->pos()); at && !at->parent() && at->data(0, Qt::UserRole + 1).toString() == "Random Albums" && at->data(0, Qt::UserRole).toUInt() & kInSection) {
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
        if (e->button() != Qt::MiddleButton) return QTreeWidget::mousePressEvent(e);
        auto* at = itemAt(e->position().toPoint());
        if (!at || owner_->c_->settings().value("album_list/middle_click").toString().isEmpty()) return;
        if (!at->isSelected()) setCurrentItem(at, 0, QItemSelectionModel::ClearAndSelect);
        owner_->click("middle_click");
    }
    void keyPressEvent(QKeyEvent* e) override {
        auto* at = currentItem();
        if ((e->key() != Qt::Key_Return && e->key() != Qt::Key_Enter) || !at) return QTreeWidget::keyPressEvent(e);
        if (expandsOnDoubleClick() && at->childIndicatorPolicy() == QTreeWidgetItem::ShowIndicator) at->setExpanded(!at->isExpanded());
        else owner_->click("double_click");
    }

private:
    AlbumList* owner_;
};

AlbumList::AlbumList(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), view_(new QComboBox), filter_(new QLineEdit), tree_(new Tree(this)), seed_(QRandomGenerator::global()->generate()) {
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
    connect(c_, &Controller::libraryChanged, this, &AlbumList::rebuild);
    connect(c_, &Controller::libraryGrew, this, &AlbumList::rebuild);
    connect(c_, &Controller::statisticsChanged, this, [this] {
        if (!core::usesStatistics(format()) && !core::usesStatistics(std8(filter_->text()))) return refreshSections();
        all_ = nullptr;
        rebuild();
    });
    // Children are made when first shown: a large library has far more tracks than anyone opens.
    const auto isMusic = [](const QTreeWidgetItem* item) { return !item->parent() && item->data(0, Qt::UserRole).toUInt() == 0; };
    connect(tree_, &QTreeWidget::itemCollapsed, this, [this, isMusic](QTreeWidgetItem* item) { if (isMusic(item)) closed_ = true; });
    connect(tree_, &QTreeWidget::itemExpanded, this, [this, isMusic](QTreeWidgetItem* item) {
        if (isMusic(item)) closed_ = false;
        if (!item->childCount()) fill(item, item->data(0, Qt::UserRole).toUInt());
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if (!tree_->expandsOnDoubleClick() || item->childIndicatorPolicy() != QTreeWidgetItem::ShowIndicator) click("double_click"); // else it opens or closes
    });
    send_.setSingleShot(true);
    send_.setInterval(100);
    connect(&send_, &QTimer::timeout, this, &AlbumList::send);
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (same_) return;
        auto t = selectedTracks();
        if (t.empty()) return send_.stop();
        c_->setSelection(std::move(t));
        if (selectionPlaylist(false).on(c_->settings())) send_.start();
    });
    rebuild();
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
    const uint64_t version = ++version_;
    if (stop_) *stop_ = true;
    stop_ = std::make_shared<std::atomic<bool>>(false);
    const auto library = c_->library().tracks();
    wanted_ = sections(c_->settings());
    struct Work { BuiltRef all, shown, sections; };
    const auto work = [library, last = all_, stop = stop_, filter = std8(filter_->text().trimmed()), format = format(), folders = c_->library().folders(), wanted = wanted_, seed = seed_] {
        Work out;
        out.all = last;
        if (!out.all || out.all->library != library || out.all->format != format || out.all->folders != folders) out.all = build(library, format, folders);
        if (!wanted.isEmpty()) out.all = numbered(out.all);
        out.shown = filter.empty() ? out.all : filtered(*out.all, filter, *stop);
        if (!wanted.isEmpty() && !*stop) out.sections = sectionsOf(*out.shown, wanted, seed);
        return out;
    };
    const auto done = [this, version](Work built) {
        if (version == version_) return show(std::move(built.all), std::move(built.shown), std::move(built.sections));
        // Something else is typed by now, for which this is still of use
        if (built.all->library == c_->library().tracks() && built.all->format == format()) all_ = std::move(built.all);
    };
    if (library->size() < 3000) return done(work()); // takes a moment only
    pool_.clear();
    pool_.start([this, work, done] {
        QMetaObject::invokeMethod(this, [done, built = work()] { done(built); });
    });
}

AlbumList::BuiltRef AlbumList::build(std::shared_ptr<const std::vector<core::Track>> library, const std::string& pattern, const std::vector<std::string>& folders) {
    const std::string source = pattern == kFolders ? "" : pattern; // from the path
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
    out.format = pattern;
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
    Built out{all.library, all.format, all.folders, {}, {}, all.names, all.files, all.albums};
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

AlbumList::BuiltRef AlbumList::numbered(const BuiltRef& all) {
    if (all->albums) return all;
    const core::TitleFormat album("%album artist%|%album%|%date%");
    std::unordered_map<std::string, uint32_t> ids;
    std::vector<uint32_t> of;
    of.reserve(all->library->size());
    for (auto& t : *all->library) of.push_back(ids.emplace(album(t), uint32_t(ids.size())).first->second);
    Built out = *all;
    out.albums = std::make_shared<const std::vector<uint32_t>>(std::move(of));
    return std::make_shared<const Built>(std::move(out));
}

AlbumList::BuiltRef AlbumList::sectionsOf(const Built& built, const QStringList& which, uint32_t seed) {
    const auto& library = *built.library;
    const auto& albumOf = *built.albums;
    struct Album { int64_t added = 0, plays = 0, last = 0; bool there = false; };
    std::vector<Album> albums(albumOf.empty() ? 0 : *std::max_element(albumOf.begin(), albumOf.end()) + 1);
    const bool played = which.contains("most") || which.contains("recent");
    std::vector<uint32_t> starred;
    for (const uint32_t i : built.tracks) {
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
    const auto fill = [&](const Section& s, const std::vector<uint32_t>& order, const std::vector<uint32_t>& tracks) { // order: of the albums
        std::unordered_map<uint32_t, size_t> place;
        for (size_t i = 0; i < order.size(); ++i) place.emplace(order[i], i);
        std::vector<Rows> rows(order.size());
        for (const uint32_t i : tracks) if (const auto at = place.find(albumOf[i]); at != place.end()) rows[at->second].push_back({track(library[i]), i});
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
        fill(s, order, built.tracks);
    }
    // Level by level, so that children follow one another
    for (size_t n = 0; n < all.size(); ++n) {
        const auto from = uint32_t(out.tracks.size());
        for (auto& rows : all[n]) for (auto& r : rows) out.tracks.push_back(r.track);
        out.nodes.push_back({keep(titles[n]), 0, uint32_t(all[n].size()), from, uint32_t(out.tracks.size()) - from});
    }
    for (size_t n = 0; n < all.size(); ++n) {
        out.nodes[n].child = uint32_t(out.nodes.size());
        uint32_t from = out.nodes[n].track;
        for (auto& rows : all[n]) {
            out.nodes.push_back({keep(title(library[rows.front().track])), 0, uint32_t(rows.size()), from, uint32_t(rows.size())});
            from += uint32_t(rows.size());
        }
    }
    for (size_t n = all.size(), section = 0; section < all.size(); ++section)
        for (auto& rows : all[section]) {
            out.nodes[n++].child = uint32_t(out.nodes.size());
            const uint32_t from = out.nodes[n - 1].track;
            for (uint32_t i = 0; i < rows.size(); ++i) out.nodes.push_back({keep(rows[i].name), 0, 0, from + i, 1});
        }
    out.names = std::make_shared<const std::vector<char>>(std::move(text));
    return std::make_shared<const Built>(std::move(out));
}

namespace {
// Which are open, by their names, and to have them so again
void remember(QStringList& open, const QTreeWidgetItem* item, const QString& path, QStringList* selected = nullptr) {
    const QString p = path + QChar(1) + item->data(0, Qt::UserRole + 1).toString();
    if (selected && item->isSelected()) selected->append(p);
    if (!item->isExpanded()) return;
    open.append(p);
    for (int i = 0; i < item->childCount(); ++i) remember(open, item->child(i), p, selected);
}
void restore(const QStringList& open, QTreeWidgetItem* item, const QString& path, const QStringList& selected = {}) {
    const QString p = path + QChar(1) + item->data(0, Qt::UserRole + 1).toString();
    if (selected.contains(p)) item->setSelected(true);
    if (!open.contains(p)) return;
    item->setExpanded(true);
    for (int i = 0; i < item->childCount(); ++i) restore(open, item->child(i), p, selected);
}
} // namespace

void AlbumList::showSections(BuiltRef sections) {
    QStringList open, selected;
    same_ = true; // what is selected
    while (tree_->topLevelItemCount() && tree_->topLevelItem(0)->data(0, Qt::UserRole).toUInt() & kInSection) {
        remember(open, tree_->topLevelItem(0), "", &selected);
        delete tree_->takeTopLevelItem(0);
    }
    sections_ = std::move(sections);
    for (uint32_t n = 0, end = !sections_ || sections_->nodes.empty() ? 0 : sections_->nodes[0].child; n < end; ++n) {
        tree_->insertTopLevelItem(int(n), item(n | kInSection));
        restore(open, tree_->topLevelItem(int(n)), "", selected);
    }
    same_ = false;
}
void AlbumList::refreshSections() {
    if (wanted_.isEmpty() || !built_ || !built_->albums || busy()) return; // busy: it comes with what is under way
    const auto done = [this, version = version_, order = ++sectionsVersion_](BuiltRef sections) { if (version == version_ && order == sectionsVersion_) showSections(std::move(sections)); };
    const auto work = [built = built_, wanted = wanted_, seed = seed_] { return sectionsOf(*built, wanted, seed); };
    if (built_->library->size() < 3000) return done(work());
    pool_.start([this, work, done] { QMetaObject::invokeMethod(this, [done, sections = work()] { done(sections); }); });
}

void AlbumList::show(BuiltRef all, BuiltRef built, BuiltRef sections) {
    shown_ = version_;
    QStringList open; // stays open
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) remember(open, tree_->topLevelItem(i), "");
    tree_->clear(); // its items are numbers of nodes
    all_ = std::move(all);
    built_ = std::move(built);
    showSections(std::move(sections));
    auto* const music = item(0);
    tree_->addTopLevelItem(music);
    c_->giveBackMemory();
    if (!c_->libraryLoaded()) music->setText(0, "Loading...");
    if (!closed_) music->setExpanded(true);
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) restore(open, tree_->topLevelItem(i), "");
}

QTreeWidgetItem* AlbumList::item(uint32_t n) const {
    const Built& from = of(n);
    const Node& node = from.nodes[n & ~kInSection];
    const QString name = qt(&(*from.names)[node.name]);
    ptrdiff_t count = 0;
    if (counts_) { // files, of which a cue sheet makes several tracks
        std::vector<uint32_t> inside;
        for (uint32_t i = node.track; i < node.track + node.tracks; ++i) inside.push_back((*from.files)[from.tracks[i]]);
        std::sort(inside.begin(), inside.end());
        count = std::unique(inside.begin(), inside.end()) - inside.begin();
    }
    auto* i = new QTreeWidgetItem({counts_ && (node.children || count > 1) ? name + QString(" (%1)").arg(count) : name});
    i->setData(0, Qt::UserRole, n);
    i->setData(0, Qt::UserRole + 1, name);
    if (node.children) i->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    return i;
}
void AlbumList::fill(QTreeWidgetItem* parent, uint32_t n) {
    QList<QTreeWidgetItem*> items;
    const Node& node = of(n).nodes[n & ~kInSection];
    for (uint32_t c = node.child; c < node.child + node.children; ++c) items.append(item(c | (n & kInSection)));
    parent->addChildren(items);
}

std::vector<core::TrackRef> AlbumList::selectedTracks() const {
    std::vector<uint32_t> which;
    const std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* item) {
        for (int i = 0; i < item->childCount(); ++i) {
            auto* child = item->child(i);
            if (child->isSelected()) {
                const uint32_t n = child->data(0, Qt::UserRole).toUInt();
                const Built& from = of(n);
                const Node& node = from.nodes[n & ~kInSection];
                which.insert(which.end(), from.tracks.begin() + node.track, from.tracks.begin() + node.track + node.tracks);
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

QString AlbumList::title() const {
    const auto* item = tree_->selectedItems().value(0);
    return item ? item->data(0, Qt::UserRole + 1).toString() : "";
}

} // namespace lv::ui
