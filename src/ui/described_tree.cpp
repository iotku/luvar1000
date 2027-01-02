#include "described_tree.h"
#include "components/components.h"
#include "controller.h"
#include "look.h"
#include "playlist_view.h"
#include "steady.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QBuffer>
#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QHeaderView>
#include <QHelpEvent>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace lv::ui {

using bridge::ViewEvent, bridge::ViewInput, bridge::ViewRow;

namespace {

enum RowFlag : uint32_t { kOpens = 1, kPlays = 2, kStarred = 4, kProblem = 8, kBold = 16, kOpen = 32 }; // luvar::row_flags
constexpr int kPicture = 28;       // the side of one
constexpr size_t kAtOnce = 12;     // pictures that are asked for
constexpr size_t kManyParts = 300; // in which rows come and go, so that it is quicker to make them all anew

} // namespace

struct DescribedTree::Node {
    enum Special : uint8_t { None, Loading, Empty, Failed }; // rows of ours
    ViewRow row;
    Node* parent = nullptr;
    int at = 0;            // in it
    uint32_t request = 0;  // for what is below it
    bool loaded = false;
    Special special = None;
    std::vector<std::unique_ptr<Node>> below;
};

// The rows

class DescribedTree::Model : public QAbstractItemModel {
public:
    using QAbstractItemModel::QAbstractItemModel;
    Node root;

    static Node* node(const QModelIndex& i) { return static_cast<Node*>(i.internalPointer()); }
    QModelIndex indexOf(const Node* n) const { return n && n != &root ? createIndex(n->at, 0, const_cast<Node*>(n)) : QModelIndex(); }
    const Node* nodeOf(const QModelIndex& i) const { return i.isValid() ? node(i) : &root; }

    QModelIndex index(int row, int column, const QModelIndex& in = {}) const override {
        const Node* p = nodeOf(in);
        return column || row < 0 || row >= int(p->below.size()) ? QModelIndex() : createIndex(row, 0, p->below[size_t(row)].get());
    }
    QModelIndex parent(const QModelIndex& i) const override { return i.isValid() ? indexOf(node(i)->parent) : QModelIndex(); }
    int rowCount(const QModelIndex& in = {}) const override { return int(nodeOf(in)->below.size()); }
    int columnCount(const QModelIndex& = {}) const override { return 1; }
    bool hasChildren(const QModelIndex& in = {}) const override { const Node* n = nodeOf(in); return n == &root || n->row.flags & kOpens; }
    Qt::ItemFlags flags(const QModelIndex& i) const override {
        const Node* n = node(i);
        if (n->special) return n->special == Node::Failed ? Qt::ItemIsEnabled | Qt::ItemNeverHasChildren : Qt::ItemNeverHasChildren;
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable | (n->row.flags & kPlays ? Qt::ItemIsDragEnabled : Qt::NoItemFlags) | (n->row.flags & kOpens ? Qt::NoItemFlags : Qt::ItemNeverHasChildren);
    }
    QVariant data(const QModelIndex& i, int role) const override {
        const ViewRow& r = node(i)->row;
        if (role == Qt::DisplayRole) return qt(r.text);
        if (role == Qt::AccessibleTextRole) return r.detail.empty() ? qt(r.text) : qt(r.text + ", " + r.detail);
        return {};
    }

    void clear(Node* p) {
        if (p->below.empty()) return;
        beginRemoveRows(indexOf(p), 0, int(p->below.size()) - 1);
        const auto old = std::move(p->below); // until nobody has an index of them
        p->below.clear();
        endRemoveRows();
    }
    void say(Node* p, Node::Special what, const std::string& text) { // one row of ours, in place of all
        clear(p);
        std::vector<ViewRow> one(1);
        one[0].text = text;
        insert(p, 0, one, 0, 1);
        p->below[0]->special = what;
        const QModelIndex i = indexOf(p->below[0].get());
        emit dataChanged(i, i);
    }
    void insert(Node* p, size_t at, std::vector<ViewRow>& rows, size_t from, size_t count) {
        if (!count) return;
        beginInsertRows(indexOf(p), int(at), int(at + count) - 1);
        std::vector<std::unique_ptr<Node>> fresh(count);
        for (size_t i = 0; i < count; ++i) {
            fresh[i] = std::make_unique<Node>();
            fresh[i]->row = std::move(rows[from + i]);
            fresh[i]->parent = p;
        }
        p->below.insert(p->below.begin() + long(at), std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
        number(p, at);
        endInsertRows();
    }
    // Those with the same id stay the same, with what is below them. False if that is too much work
    bool merge(Node* p, std::vector<ViewRow>& rows) {
        std::unordered_map<std::string_view, size_t> places; // in the new ones
        places.reserve(rows.size());
        for (size_t i = 0; i < rows.size(); ++i) places.emplace(rows[i].id, i);
        std::vector<size_t> to(p->below.size(), SIZE_MAX);
        std::vector<char> there(rows.size(), 0);
        for (size_t i = 0; i < to.size(); ++i)
            if (const auto at = places.find(p->below[i]->row.id); at != places.end() && !there[at->second]) { to[i] = at->second; there[at->second] = 1; }
        size_t parts = 0;
        for (size_t i = 0; i < to.size(); ++i) parts += to[i] == SIZE_MAX && (!i || to[i - 1] != SIZE_MAX);
        for (size_t i = 0; i < there.size(); ++i) parts += !there[i] && (!i || there[i - 1]);
        if (parts > kManyParts) return false;
        for (size_t end = to.size(); end > 0;) {
            if (to[end - 1] != SIZE_MAX) { --end; continue; }
            size_t from = end - 1;
            while (from > 0 && to[from - 1] == SIZE_MAX) --from;
            beginRemoveRows(indexOf(p), int(from), int(end) - 1);
            std::vector<std::unique_ptr<Node>> old(std::make_move_iterator(p->below.begin() + long(from)), std::make_move_iterator(p->below.begin() + long(end)));
            p->below.erase(p->below.begin() + long(from), p->below.begin() + long(end));
            to.erase(to.begin() + long(from), to.begin() + long(end));
            number(p, from);
            endRemoveRows();
            end = from;
        }
        if (!std::is_sorted(to.begin(), to.end())) {
            const QList<QPersistentModelIndex> in{QPersistentModelIndex(indexOf(p))};
            emit layoutAboutToBeChanged(in);
            const QModelIndexList before = persistentIndexList();
            std::vector<size_t> order(to.size());
            for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return to[a] < to[b]; });
            std::vector<std::unique_ptr<Node>> now;
            now.reserve(order.size());
            for (const size_t i : order) now.push_back(std::move(p->below[i]));
            p->below = std::move(now);
            std::sort(to.begin(), to.end());
            number(p, 0);
            QModelIndexList after;
            for (auto& i : before) after.append(createIndex(node(i)->at, 0, node(i)));
            changePersistentIndexList(before, after);
            emit layoutChanged(in);
        }
        int first = -1, last = -1;
        for (size_t i = 0; i < to.size(); ++i) {
            ViewRow &was = p->below[i]->row, &now = rows[to[i]];
            if (was.flags == now.flags && was.text == now.text && was.detail == now.detail && was.picture == now.picture) continue;
            was = now;
            if (first < 0) first = int(i);
            last = int(i);
        }
        if (first >= 0) emit dataChanged(index(first, 0, indexOf(p)), index(last, 0, indexOf(p)));
        for (size_t i = 0; i < there.size();) {
            size_t end = i;
            while (end < there.size() && !there[end]) ++end;
            insert(p, i, rows, i, end - i);
            i = end + 1;
        }
        return true;
    }
    template <class F> void each(Node* p, const F& f) { // of the component, from the outside; f says whether to look below it
        for (auto& n : p->below) if (!n->special && f(n.get())) each(n.get(), f);
    }

private:
    static void number(Node* p, size_t from) { for (size_t i = from; i < p->below.size(); ++i) p->below[i]->at = int(i); }
};

// How they look

class DescribedTree::Look : public QStyledItemDelegate {
public:
    explicit Look(DescribedTree* t) : QStyledItemDelegate(t), tree(t) {}
    DescribedTree* const tree;

    QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex&) const override {
        return {o.fontMetrics.averageCharWidth() * 20, std::max(o.fontMetrics.height() + 6, tree->pictured_ ? kPicture + 4 : 0)}; // the view has one column, as wide as it is
    }
    void paint(QPainter* p, const QStyleOptionViewItem& given, const QModelIndex& i) const override {
        const Node& n = *Model::node(i);
        QStyleOptionViewItem o = given;
        initStyleOption(&o, i);
        const QStyle* style = o.widget ? o.widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &o, p, o.widget);
        const bool chosen = o.state & QStyle::State_Selected;
        const auto group = !(o.state & QStyle::State_Active) ? QPalette::Inactive : QPalette::Normal;
        QColor text = o.palette.color(group, chosen ? QPalette::HighlightedText : QPalette::Text), dim = text;
        if (chosen) dim.setAlphaF(0.75f);
        else dim = o.palette.color(group, QPalette::PlaceholderText);
        if (n.special && n.special != Node::Failed) text = dim;
        else if (!chosen && (n.row.flags & kProblem || n.special == Node::Failed)) text = warningColour(o.palette);
        p->save();
        const bool right = o.direction == Qt::RightToLeft;
        QRect room = o.rect.adjusted(4, 0, -4, 0);
        const auto take = [&](int width) { // from the side where one begins to read
            const QRect r(right ? room.right() + 1 - width : room.left(), room.top(), std::max(width, 0), room.height());
            if (right) room.setRight(room.right() - width);
            else room.setLeft(room.left() + width);
            return r;
        };
        if (!n.row.picture.empty()) {
            const QRect r = QStyle::alignedRect(o.direction, Qt::AlignCenter, {kPicture, kPicture}, take(kPicture));
            if (const QPixmap* picture = tree->cache_.object(QByteArray::fromStdString(n.row.picture)); picture && !picture->isNull()) {
                const QSize size = picture->deviceIndependentSize().toSize();
                p->drawPixmap(QStyle::alignedRect(o.direction, Qt::AlignCenter, size, r), *picture);
            } else {
                QColor back = text;
                back.setAlphaF(0.08f);
                p->fillRect(r, back);
                if (!picture && !tree->look_.isActive()) tree->look_.start();
            }
            take(8);
        }
        QFont font = o.font;
        font.setBold(font.bold() || n.row.flags & kBold);
        font.setItalic(font.italic() || n.special == Node::Loading || n.special == Node::Empty);
        const QFontMetrics wide(font);
        const int star = n.row.flags & kStarred ? wide.ascent() + 6 : 0;
        const QString name = qt(n.row.text).simplified();
        const int width = std::max(0, std::min(int(std::ceil(QFontMetricsF(font).horizontalAdvance(name))) + 1, room.width() - star));
        p->setFont(font);
        p->setPen(text);
        p->drawText(take(width), Qt::AlignVCenter | Qt::TextSingleLine | (right ? Qt::AlignRight : Qt::AlignLeft), wide.elidedText(name, Qt::ElideRight, width));
        if (star && room.width() >= star) {
            const QRectF r = take(star);
            const double size = wide.ascent() * 0.5;
            QPainterPath path;
            for (int k = 0; k < 10; ++k) {
                const double angle = M_PI * k / 5, far = k % 2 ? size * 0.42 : size;
                const QPointF at = r.center() + QPointF(std::sin(angle) * far, -std::cos(angle) * far);
                if (k) path.lineTo(at); else path.moveTo(at);
            }
            path.closeSubpath();
            p->setRenderHint(QPainter::Antialiasing);
            p->fillPath(path, chosen ? text : QColor("#e0a020"));
        }
        if (!n.row.detail.empty() && room.width() > 24) {
            take(8);
            p->setFont(o.font);
            p->setPen(dim);
            p->drawText(room, Qt::AlignVCenter | Qt::TextSingleLine | (right ? Qt::AlignRight : Qt::AlignLeft), o.fontMetrics.elidedText(qt(n.row.detail).simplified(), Qt::ElideRight, room.width()));
        }
        p->restore();
    }
    bool helpEvent(QHelpEvent* e, QAbstractItemView* view, const QStyleOptionViewItem& o, const QModelIndex& i) override {
        if (e->type() != QEvent::ToolTip || !i.isValid()) return QStyledItemDelegate::helpEvent(e, view, o, i);
        const ViewRow& r = Model::node(i)->row;
        const int needed = view->fontMetrics().horizontalAdvance(qt(r.text + r.detail)) + (r.picture.empty() ? 0 : kPicture + 8) + 24;
        if (needed > view->visualRect(i).width()) QToolTip::showText(e->globalPos(), "<p>" + qt(r.text).toHtmlEscaped() + (r.detail.empty() ? "" : "<br>" + qt(r.detail).toHtmlEscaped()) + "</p>", view);
        else QToolTip::hideText();
        return true;
    }
};

class DescribedTree::View : public Calm<QTreeView> {
public:
    explicit View(DescribedTree* owner) : Calm(owner), owner_(owner) {}
    void arrangeAnew() { scheduleDelayedItemsLayout(); } // rows are higher now

protected:
    bool event(QEvent* e) override {
        if (e->type() == QEvent::ShortcutOverride && owner_->ownKey(static_cast<QKeyEvent*>(e), false)) { e->accept(); return true; }
        return Calm::event(e);
    }
    void startDrag(Qt::DropActions) override { owner_->drag(); }
    void contextMenuEvent(QContextMenuEvent* e) override {
        const QModelIndex current = currentIndex();
        owner_->openMenu(e->reason() == QContextMenuEvent::Keyboard && current.isValid() ? viewport()->mapToGlobal(visualRect(current).bottomLeft()) : e->globalPos());
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (owner_->ownKey(e, true)) return;
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            if (e->modifiers() & Qt::ShiftModifier) owner_->use(owner_->actions_.add);
            else owner_->activate(currentIndex());
        }
        else Calm::keyPressEvent(e);
    }

private:
    DescribedTree* const owner_;
};

// Tracks that are dragged may not be known when they are let go. Then whoever got them hears of it once they are: until that this keeps
// the drop back, and afterwards does it again
namespace {
template <class P> P pointAs(const QPointF& p) {
    if constexpr (std::is_same_v<P, QPointF>) return p;
    else return p.toPoint();
}
class LateDrop : public QObject {
public:
    explicit LateDrop(TrackMime* tracks) : tracks_(tracks) { qApp->installEventFilter(this); }
    bool known = false;
    bool eventFilter(QObject* watched, QEvent* e) override {
        if (known || e->type() != QEvent::Drop || !watched->isWidgetType()) return false;
        auto* const drop = static_cast<QDropEvent*>(e);
        if (!tracks_ || drop->mimeData() != tracks_) return false;
        to_ = static_cast<QWidget*>(watched);
        at_ = drop->position();
        keys_ = drop->modifiers();
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        QMetaObject::invokeMethod(to_, [to = to_] { QDragLeaveEvent leave; if (to) QCoreApplication::sendEvent(to, &leave); }, Qt::QueuedConnection); // it shows no more where they go
        return true;
    }
    bool dropped() const { return to_; }
    void repeat(const QMimeData* data) { // now that they are known
        if (!to_ || !to_->isVisible()) return;
        if (QWidget* modal = QApplication::activeModalWidget(); modal && !modal->isAncestorOf(to_)) return;
        // Later versions of Qt want QPointF
        using Point = std::conditional_t<std::is_constructible_v<QDragMoveEvent, QPointF, Qt::DropActions, const QMimeData*, Qt::MouseButtons, Qt::KeyboardModifiers>, QPointF, QPoint>;
        const Point p = pointAs<Point>(at_);
        const QPointer<QWidget> to = to_;
        QDragEnterEvent enter(p, Qt::CopyAction, data, Qt::LeftButton, keys_);
        enter.setDropAction(Qt::CopyAction);
        QCoreApplication::sendEvent(to, &enter);
        if (!to || !enter.isAccepted()) return;
        QDragMoveEvent move(p, Qt::CopyAction, data, Qt::LeftButton, keys_);
        move.setDropAction(Qt::CopyAction);
        QCoreApplication::sendEvent(to, &move);
        if (!to) return;
        QDropEvent drop(at_, Qt::CopyAction, data, Qt::NoButton, keys_);
        drop.setDropAction(Qt::CopyAction);
        QCoreApplication::sendEvent(to, &drop);
    }

private:
    const QPointer<TrackMime> tracks_;
    QPointer<QWidget> to_;
    QPointF at_;
    Qt::KeyboardModifiers keys_;
};

// As rows of no playlist. Playlists take only what has a format they know, and Wayland what has one at all, also before the tracks are known
void mark(TrackMime& data) { data.setData("application/x-luvar-rows", QByteArray(8, 0)); }
void give(TrackMime& to, const Tracks& tracks) {
    to.tracks = tracks;
    QList<QUrl> urls; // for other programs. An address may have a password in it, so none of those
    for (auto& t : tracks)
        if (const std::string path = t->path; !path.empty() && path[0] == '/')
            if (const QUrl u = QUrl::fromLocalFile(qt(path)); urls.isEmpty() || urls.back() != u) urls.append(u);
    if (!urls.isEmpty()) to.setUrls(urls);
}
} // namespace

// All of it

DescribedTree::DescribedTree(std::unique_ptr<DescribedView> view, Actions actions, QWidget* parent)
    : QWidget(parent), view_(std::move(view)), actions_(std::move(actions)), model_(new Model(this)), tree_(new View(this)), search_(new QLineEdit), note_(new QLabel), again_(new QPushButton("Try again")), menu_(new DescribedMenu(view_.get(), this)) {
    setObjectName("described_tree");
    search_->setObjectName("described_search");
    search_->setPlaceholderText("Search");
    search_->setClearButtonEnabled(true);
    search_->installEventFilter(this);
    tree_->setObjectName("described_rows");
    styleChanged();
    tree_->setModel(model_);
    tree_->setItemDelegate(new Look(this));
    tree_->setHeaderHidden(true);
    tree_->header()->setStretchLastSection(true);
    tree_->setUniformRowHeights(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setDragEnabled(true);
    tree_->setDragDropMode(QAbstractItemView::DragOnly);
    tree_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    note_->setObjectName("described_note");
    note_->setWordWrap(true);
    note_->setTextFormat(Qt::RichText);
    note_->setContentsMargins(4, 2, 4, 2);
    note_->hide();
    again_->setObjectName("described_again");
    again_->hide();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(search_);
    layout->addWidget(tree_, 1);
    layout->addWidget(note_);
    layout->addWidget(again_, 0, Qt::AlignLeft);
    for (auto [timer, ms] : std::initializer_list<std::pair<QTimer*, int>>{{&typed_, 250}, {&slow_, 400}, {&selected_, 100}, {&look_, 40}, {&busy_, 400}}) { timer->setSingleShot(true); timer->setInterval(ms); }
    decoding_.setMaxThreadCount(2);

    connect(search_, &QLineEdit::textChanged, &typed_, qOverload<>(&QTimer::start));
    connect(search_, &QLineEdit::returnPressed, this, &DescribedTree::searchAnew);
    connect(&typed_, &QTimer::timeout, this, &DescribedTree::searchAnew);
    connect(&slow_, &QTimer::timeout, this, [this] { if (model_->root.request) model_->say(&model_->root, Node::Loading, "Searching..."); });
    connect(tree_, &QTreeView::expanded, this, [this](const QModelIndex& i) { if (Node* n = Model::node(i); !n->loaded && !n->request) load(n); });
    connect(tree_, &QTreeView::collapsed, this, [this](const QModelIndex& i) {
        if (Model::node(i)->request) QMetaObject::invokeMethod(this, [this, i = QPersistentModelIndex(i)] { if (i.isValid() && !tree_->isExpanded(i) && Model::node(i)->request) drop(Model::node(i)); }, Qt::QueuedConnection);
    });
    connect(tree_, &QTreeView::doubleClicked, this, [this](const QModelIndex& i) { if (!(Model::node(i)->row.flags & kOpens)) activate(i); }); // the others open and close
    connect(tree_->selectionModel(), &QItemSelectionModel::selectionChanged, &selected_, qOverload<>(&QTimer::start));
    connect(tree_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this](const QItemSelection& now) { if (!going_ && !now.isEmpty()) way_.clear(); });
    connect(&selected_, &QTimer::timeout, this, [this] {
        notePlace();
        auto ids = idsOf(chosen(false));
        if (ids == told_) return;
        told_ = ids;
        ViewInput i;
        i.kind = ViewInput::Selected;
        i.ids = std::move(ids);
        view_->send(std::move(i));
    });
    connect(&look_, &QTimer::timeout, this, &DescribedTree::lookForPictures);
    connect(&busy_, &QTimer::timeout, this, [this] { if (!tracks_.empty()) say("Asking for the tracks... <a href=\"stop\">Cancel</a>"); });
    connect(note_, &QLabel::linkActivated, this, [this] {
        for (auto& [n, asked] : std::exchange(tracks_, {})) { giveUp(n); if (asked.failed) asked.failed(); }
        say("");
    });
    connect(again_, &QPushButton::clicked, this, &DescribedTree::againWanted);

    load(&model_->root);
    view_->listen([this](ViewEvent& e) { take(e); }, [this](const QString& problem) {
        for (auto* t : {&typed_, &slow_, &selected_, &look_, &busy_}) t->stop();
        for (auto& [n, node] : std::exchange(rows_, {})) { node->request = 0; if (!node->loaded) model_->clear(node); }
        for (auto& [n, asked] : std::exchange(tracks_, {})) if (asked.failed) asked.failed();
        pictures_.clear();
        search_->setEnabled(false);
        tree_->setEnabled(false);
        say(problem.isEmpty() ? "The component has closed this." : (model_->root.loaded ? "The component stopped: " : "This cannot be shown: ") + problem.toHtmlEscaped(), !problem.isEmpty());
        again_->show();
        emit closed(problem);
    });
}
DescribedTree::~DescribedTree() {
    tree_->disconnect(this);
    tree_->selectionModel()->disconnect();
    for (auto& [n, asked] : std::exchange(tracks_, {})) if (asked.failed) asked.failed();
    delete menu_; // it needs the view
}

QTreeView* DescribedTree::tree() const { return tree_; }

// Those that the rows and the search have in common. They are more useful here than what they do in the whole window
bool DescribedTree::ownKey(QKeyEvent* e, bool now) {
    const bool find = e->matches(QKeySequence::Find), anew = e->key() == Qt::Key_F5 && !(e->modifiers() & ~Qt::KeypadModifier);
    if (!find && !anew) return false;
    if (now && find) { search_->setFocus(Qt::ShortcutFocusReason); search_->selectAll(); }
    if (now && anew && !view_->closed()) refresh(&model_->root);
    return true;
}
bool DescribedTree::eventFilter(QObject* watched, QEvent* e) {
    if (watched == search_ && e->type() == QEvent::ShortcutOverride && ownKey(static_cast<QKeyEvent*>(e), false)) { e->accept(); return true; }
    if (watched == search_ && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(e)->key();
        if (ownKey(static_cast<QKeyEvent*>(e), true)) return true;
        if (key == Qt::Key_Escape && !search_->text().isEmpty()) { search_->clear(); return true; }
        if (key == Qt::Key_Down) {
            tree_->setFocus(Qt::TabFocusReason);
            if (!tree_->selectionModel()->hasSelection()) tree_->setCurrentIndex(tree_->currentIndex().isValid() ? tree_->currentIndex() : model_->index(0, 0)); // the focus alone selects nothing
            return true;
        }
    }
    return QWidget::eventFilter(watched, e);
}
void DescribedTree::styleChanged() { tree_->setFont(lookFont("album_list")); }
void DescribedTree::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::FontChange || e->type() == QEvent::ApplicationFontChange) styleChanged();
    else if (e->type() == QEvent::PaletteChange) paintNote(note_, note_->property("warning").toBool());
}
void DescribedTree::say(const QString& text, bool warning) {
    said_ = text;
    saidWarns_ = warning;
    showNote();
}
void DescribedTree::showNote() {
    const QString& text = said_.isEmpty() ? status_ : said_;
    paintNote(note_, said_.isEmpty() ? statusWarns_ : saidWarns_);
    note_->setText(text);
    note_->setVisible(!text.isEmpty());
}

// Rows

void DescribedTree::giveUp(uint32_t number) {
    ViewInput i;
    i.kind = ViewInput::GiveUp;
    i.number = number;
    view_->send(std::move(i));
}
void DescribedTree::load(Node* n) {
    if (n->request) { rows_.erase(n->request); giveUp(n->request); }
    ViewInput i;
    i.kind = ViewInput::Rows;
    i.id = n->row.id;
    i.text = searched_;
    n->request = view_->ask(std::move(i));
    rows_[n->request] = n;
    if (!n->loaded) model_->say(n, Node::Loading, "Loading...");
}
void DescribedTree::drop(Node* n) {
    const auto forget = [this](Node* one) { if (one->request) { rows_.erase(one->request); giveUp(std::exchange(one->request, 0)); } };
    forget(n);
    model_->each(n, [&](Node* one) { forget(one); return true; });
    n->loaded = false;
    model_->clear(n);
}
void DescribedTree::answered(Node* n, ViewEvent& e) {
    rows_.erase(n->request);
    n->request = 0;
    if (n == &model_->root) slow_.stop();
    if (!e.problem.empty()) {
        drop(n);
        return model_->say(n, Node::Failed, e.problem + (e.problem.ends_with('.') ? "" : ".") + " Double-click to try again");
    }
    if (!pictured_ && std::any_of(e.rows.begin(), e.rows.end(), [](auto& r) { return !r.picture.empty(); })) {
        pictured_ = true;
        tree_->arrangeAnew();
    }
    const bool before = std::exchange(n->loaded, true) && !(n->below.size() == 1 && n->below[0]->special);
    if (before && !e.rows.empty()) {
        // What stays may have others below it as well
        std::set<std::string> open, marked;
        keepOpen(n, open);
        if (model_->merge(n, e.rows)) {
            std::vector<Node*> again;
            model_->each(n, [&](Node* one) { if (!one->below.empty() || one->request) again.push_back(one); return false; });
            for (Node* one : again) refresh(one);
            return goOn(n);
        }
        for (auto* one : chosen(false)) marked.insert(one->row.id);
        const QModelIndex current = tree_->currentIndex();
        const std::string at = current.isValid() ? Model::node(current)->row.id : "";
        drop(n);
        n->loaded = true;
        model_->insert(n, 0, e.rows, 0, e.rows.size());
        QItemSelection selection;
        for (auto& one : n->below) {
            if (one->row.id == at) tree_->selectionModel()->setCurrentIndex(model_->indexOf(one.get()), QItemSelectionModel::NoUpdate);
            if (marked.count(one->row.id)) selection.select(model_->indexOf(one.get()), model_->indexOf(one.get()));
        }
        tree_->selectionModel()->select(selection, QItemSelectionModel::Select);
        wanted_.merge(open);
        openWanted(n, 0, n->below.size());
        return goOn(n);
    }
    drop(n);
    n->loaded = true;
    if (e.rows.empty()) return model_->say(n, Node::Empty, searched_.empty() ? "There is nothing in it" : "Nothing was found");
    for (auto& r : e.rows) if (r.flags & kOpen) wanted_.insert(r.id);
    model_->insert(n, 0, e.rows, 0, e.rows.size());
    openWanted(n, 0, n->below.size());
    goOn(n);
}
void DescribedTree::goTo(std::vector<std::string> way) {
    place_ = way;
    way_ = std::move(way);
    gone_ = 0;
    if (model_->root.loaded) goOn(&model_->root);
}
void DescribedTree::goOn(const Node* n) {
    while (!way_.empty() && (gone_ ? n->row.id == way_[gone_ - 1] : n == &model_->root)) {
        const auto at = std::find_if(n->below.begin(), n->below.end(), [&](auto& one) { return !one->special && one->row.id == way_[gone_]; });
        if (at == n->below.end()) return way_.clear(); // it is no longer there
        const Node* next = at->get();
        const QModelIndex i = model_->indexOf(next);
        if (++gone_ == way_.size()) {
            way_.clear();
            going_ = true;
            tree_->setCurrentIndex(i);
            going_ = false;
            return tree_->scrollTo(i);
        }
        if (!(next->row.flags & kOpens)) return way_.clear();
        tree_->expand(i);
        if (!next->loaded) return; // this goes on once it is
        n = next;
    }
}
void DescribedTree::notePlace() {
    const QModelIndex now = tree_->currentIndex();
    if (!searched_.empty() || !way_.empty() || !now.isValid() || !tree_->selectionModel()->isSelected(now)) return;
    std::vector<std::string> way;
    for (const Node* n = Model::node(now); n->parent; n = n->parent) way.insert(way.begin(), n->row.id);
    if (way == place_) return;
    place_ = std::move(way);
    emit placeChanged(place_);
}
void DescribedTree::openWanted(const Node* n, size_t from, size_t count) {
    if (wanted_.empty()) return;
    std::vector<QPersistentModelIndex> open; // each asks for rows
    for (size_t i = from; i < from + count; ++i)
        if (const Node& one = *n->below[i]; one.row.flags & kOpens && wanted_.erase(one.row.id)) open.emplace_back(model_->indexOf(&one));
    for (auto& i : open) if (i.isValid()) tree_->expand(i);
}
void DescribedTree::keepOpen(const Node* n, std::set<std::string>& ids) const {
    model_->each(const_cast<Node*>(n), [&](Node* one) {
        if (!(one->row.flags & kOpens) || !tree_->isExpanded(model_->indexOf(one))) return false;
        ids.insert(one->row.id);
        return true;
    });
}
void DescribedTree::refresh(Node* n) {
    if (n == &model_->root || (n->row.flags & kOpens && tree_->isExpanded(model_->indexOf(n)))) load(n);
    else drop(n);
}
void DescribedTree::searchAnew() {
    typed_.stop();
    const std::string text = std8(search_->text().trimmed());
    if (text == searched_) return;
    if (searched_.empty()) {
        notePlace();
        before_.clear();
        keepOpen(&model_->root, before_);
    }
    searched_ = text;
    way_ = text.empty() ? place_ : std::vector<std::string>();
    gone_ = 0;
    if (tracks_.empty()) say(""); // what was wrong before
    wanted_ = text.empty() ? before_ : std::set<std::string>();
    // Nothing below is asked for any more, and the rows stay until there are others, unless that takes long
    Node& root = model_->root;
    std::vector<Node*> all;
    model_->each(&root, [&](Node* one) { if (one->request) all.push_back(one); return true; });
    for (Node* one : all) if (one->request) { tree_->collapse(model_->indexOf(one)); drop(one); }
    const bool there = root.loaded;
    root.loaded = true; // no "Loading..." yet
    load(&root);
    root.loaded = false; // what comes takes the place of all
    if (there) slow_.start();
}

// What the component says

void DescribedTree::take(ViewEvent& e) {
    switch (e.kind) {
    case ViewEvent::Rows:
        if (const auto at = rows_.find(e.number); at != rows_.end()) answered(at->second, e);
        break;
    case ViewEvent::RowsChanged: {
        if (e.id.empty()) { refresh(&model_->root); break; }
        std::vector<Node*> found;
        model_->each(&model_->root, [&](Node* one) { if (one->row.id != e.id) return true; if (!one->below.empty() || one->request) found.push_back(one); return false; });
        for (Node* one : found) refresh(one);
        break;
    }
    case ViewEvent::Tracks: {
        const auto at = tracks_.find(e.number);
        if (at == tracks_.end()) break;
        const Asked asked = std::move(at->second);
        tracks_.erase(at);
        if (tracks_.empty()) { busy_.stop(); say(""); }
        if (!e.problem.empty() || e.tracks.empty()) {
            say(e.problem.empty() ? "There are no tracks in it." : qt(e.problem).toHtmlEscaped(), !e.problem.empty());
            if (asked.failed) asked.failed();
            break;
        }
        Tracks tracks;
        if (actions_.unpack) {
            tracks = actions_.unpack(e.tracks);
        } else {
            core::Packer packer(e.tracks.size() <= 1 ? 0 : std::min<uint32_t>(64 * 1024, uint32_t(e.tracks.size()) * 512));
            tracks.reserve(e.tracks.size());
            for (auto& t : e.tracks) tracks.push_back(std::make_shared<const core::Track>(components::toTrack(t, packer)));
        }
        asked.then(tracks);
        break;
    }
    case ViewEvent::Picture: {
        const auto at = pictures_.find(e.number);
        if (at == pictures_.end()) break;
        // Its number stays until it is decoded, so that it is not asked for again
        decoding_.start([this, number = e.number, bytes = QByteArray(reinterpret_cast<const char*>(e.picture.data()), qsizetype(e.picture.size())), ratio = devicePixelRatioF()] {
            QBuffer in(const_cast<QByteArray*>(&bytes));
            QImageReader reader(&in);
            const QSize room = QSizeF(kPicture * ratio, kPicture * ratio).toSize();
            if (const QSize size = reader.size(); size.isValid()) reader.setScaledSize(size.scaled(room, Qt::KeepAspectRatio).expandedTo({1, 1}));
            QImage image = bytes.isEmpty() ? QImage() : reader.read();
            if (!image.isNull() && (image.width() > room.width() || image.height() > room.height())) image = image.scaled(room, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            image.setDevicePixelRatio(ratio);
            QMetaObject::invokeMethod(this, [this, number, image] {
                const auto at = pictures_.find(number);
                if (at == pictures_.end()) return;
                cache_.insert(QByteArray::fromStdString(at->second), new QPixmap(QPixmap::fromImage(image)));
                pictures_.erase(at);
                tree_->viewport()->update();
                look_.start();
            });
        });
        break;
    }
    case ViewEvent::Menu: menu_->take(e); break;
    case ViewEvent::Status:
        status_ = qt(e.title).toHtmlEscaped();
        statusWarns_ = e.changes;
        showNote();
        break;
    default: break;
    }
}

// Only for what is seen, and no longer for what was scrolled away
void DescribedTree::lookForPictures() {
    std::vector<std::string> wanted;
    std::set<std::string> seen;
    for (QModelIndex i = tree_->indexAt({1, 1}); i.isValid() && tree_->visualRect(i).top() < tree_->viewport()->height(); i = tree_->indexBelow(i))
        if (const std::string& id = Model::node(i)->row.picture; !id.empty() && !cache_.contains(QByteArray::fromStdString(id)) && seen.insert(id).second) wanted.push_back(id);
    for (auto i = pictures_.begin(); i != pictures_.end();) {
        if (seen.count(i->second)) { std::erase(wanted, i->second); ++i; continue; }
        giveUp(i->first);
        i = pictures_.erase(i);
    }
    for (auto& id : wanted) {
        if (pictures_.size() >= kAtOnce) break; // the rest once these are there
        ViewInput i;
        i.kind = ViewInput::Picture;
        i.id = id;
        i.row = uint32_t(std::lround(kPicture * devicePixelRatioF()));
        pictures_[view_->ask(std::move(i))] = id;
    }
}

// What the user does with them

std::vector<const DescribedTree::Node*> DescribedTree::chosen(bool plays) const {
    struct Part { std::vector<int> way; const Node* in; int from, to; };
    std::vector<Part> parts;
    const auto* s = tree_->selectionModel();
    for (auto& range : s->selection()) {
        Part p{{}, model_->nodeOf(range.parent()), range.top(), range.bottom()};
        bool inside = false; // of one that is selected
        for (const Node* up = p.in; up && up->parent; up = up->parent) { p.way.insert(p.way.begin(), up->at); inside |= plays && up->row.flags & kPlays && s->isSelected(model_->indexOf(up)); }
        p.way.push_back(range.top());
        if (!inside) parts.push_back(std::move(p));
    }
    std::sort(parts.begin(), parts.end(), [](auto& a, auto& b) { return a.way < b.way; });
    std::vector<const Node*> out;
    for (auto& p : parts) for (int i = p.from; i <= p.to; ++i) if (const Node* n = p.in->below[size_t(i)].get(); !n->special && (!plays || n->row.flags & kPlays)) out.push_back(n);
    return out;
}
std::vector<std::string> DescribedTree::idsOf(const std::vector<const Node*>& nodes) {
    std::vector<std::string> ids;
    ids.reserve(nodes.size());
    for (auto* n : nodes) ids.push_back(n->row.id);
    return ids;
}
QString DescribedTree::nameOf(const std::vector<const Node*>& nodes) const {
    if (nodes.empty()) return "New";
    const Node* one = nodes.front();
    if (nodes.size() > 1) { // where they all are, if that is one place
        for (auto* n : nodes) if (n->parent != one->parent) return qt(one->row.text);
        if (one->parent != &model_->root) one = one->parent;
    }
    return qt(one->row.text);
}
uint32_t DescribedTree::tracks(const std::vector<const Node*>& nodes, std::function<void(const Tracks&)> then, std::function<void()> failed) {
    if (nodes.empty() || view_->closed()) { if (failed) failed(); return 0; }
    ViewInput i;
    i.kind = ViewInput::Tracks;
    i.ids = idsOf(nodes);
    const uint32_t number = view_->ask(std::move(i));
    tracks_[number] = {idsOf(nodes), std::move(then), std::move(failed)};
    say("");
    busy_.start();
    return number;
}
void DescribedTree::use(const Use& what) {
    const auto nodes = chosen(true);
    if (what && !nodes.empty()) tracks(nodes, [what, name = nameOf(nodes)](const Tracks& t) { what(t, name); });
}
void DescribedTree::activate(const QModelIndex& i) {
    if (!i.isValid()) return;
    Node* n = Model::node(i);
    if (n->special == Node::Failed) { n = n->parent; n->loaded = false; load(n); }
    else if (n->row.flags & kOpens) tree_->setExpanded(i, !tree_->isExpanded(i));
    else use(actions_.doubleClick ? actions_.doubleClick : actions_.play);
}
void DescribedTree::openMenu(const QPoint& at) {
    if (view_->closed()) return;
    const auto ids = idsOf(chosen(false));
    const bool plays = !chosen(true).empty();
    auto* menu = new QMenu(this);
    if (!ids.empty())
        for (auto& [text, what] : {std::pair<const char*, const Use*>{"Play", &actions_.play}, {"Add to current playlist", &actions_.add}, {"Add to new playlist", &actions_.addToNew}})
            if (*what) menu->addAction(text, this, [this, what = what] { use(*what); })->setEnabled(plays);
    menu_->open(menu, ids, at);
}

void DescribedTree::drag() {
    const auto nodes = chosen(true);
    if (nodes.empty() || view_->closed()) return;
    auto* data = new TrackMime; // the drag has it
    mark(*data);
    const QPointer<TrackMime> mime = data;
    const auto late = std::make_shared<LateDrop>(data);
    const uint32_t number = tracks(nodes, [mime, late](const Tracks& t) {
        late->known = true;
        if (late->dropped()) {
            TrackMime again;
            mark(again);
            give(again, t);
            late->repeat(&again);
        } else if (mime) give(*mime, t);
    });
    const QPointer<DescribedTree> self = this;
    auto* drag = new QDrag(this);
    drag->setMimeData(data);
    drag->exec(Qt::CopyAction);
    // Nobody took them, so nobody needs to know which they are
    if (self && !late->dropped() && !late->known && tracks_.erase(number)) { giveUp(number); if (tracks_.empty()) { busy_.stop(); say(""); } }
}

} // namespace lv::ui
