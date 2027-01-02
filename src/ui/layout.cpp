#include "layout.h"
#include "album_list.h"
#include "columns/frame.h"
#include "columns/interface.h"
#include "columns/item_details.h"
#include "look.h"
#include "component_visual.h"
#include "dialogs.h"
#include "equalizer_window.h"
#include "facets.h"
#include "panels.h"
#include "playlist_view.h"
#include "script/panel.h"
#include "theme.h"
#include "toolbar_header.h"
#include "visualisation.h"
#include "waveform.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <numeric>
#include <stdexcept>

namespace lv::ui {

namespace {

constexpr int kDeepest = 24, kUndo = 100;

struct Type {
    const char *id, *name;
    enum Kind { Panel, Container, Single } kind; // Single: holds exactly one other
};
constexpr Type kTypes[] = {
    {"horizontal", "Splitter (left/right)", Type::Container},
    {"vertical", "Splitter (top/bottom)", Type::Container},
    {"tabs", "Tabs", Type::Container},
    {"playlist_tabs", "Playlist tabs", Type::Single},
    {"toolbar", "Toolbar (above another element)", Type::Single},
    {"playlist", "Playlist view", Type::Panel},
    {"playlist_manager", "Playlist Manager", Type::Panel},
    {"album_list", "Album List", Type::Panel},
    {"facets", "Facets", Type::Panel},
    {"search", "Library search", Type::Panel},
    {"artwork", "Artwork", Type::Panel},
    {"properties", "Selection properties", Type::Panel},
    {"item_details", "Item details", Type::Panel},
    {"waveform", "Waveform seekbar", Type::Panel},
    {"spectrum", "Spectrum", Type::Panel},
    {"spectrogram", "Spectrogram", Type::Panel},
    {"oscilloscope", "Oscilloscope", Type::Panel},
    {"vu_meter", "VU meter", Type::Panel},
    {"peak_meter", "Peak meter", Type::Panel},
    {"equalizer", "Equalizer", Type::Panel},
    {"console", "Console", Type::Panel},
    {"scratchbox", "Scratchbox", Type::Panel},
    {"script", "Scripted panel", Type::Panel},
    {"empty", "Empty", Type::Panel}};

const Type* typeOf(const QString& id) {
    for (auto& t : kTypes) if (id == t.id) return &t;
    return nullptr;
}
QString nameOf(const QJsonObject& node) {
    const QString id = node["type"].toString();
    if (id == "empty" && !node["wanted"].toString().isEmpty()) return node["wanted"].toString().left(60); // a panel of another player that is not there
    if (id == "component") return node[node["name"].toString().isEmpty() ? "component" : "name"].toString().left(60);
    if (id == "script" && !node["name"].toString().isEmpty()) return node["name"].toString().left(60);
    const Type* t = typeOf(id);
    return t ? t->name : "Unknown element: " + id.left(60);
}
bool holds(const QJsonObject& node) { const Type* t = typeOf(node["type"].toString()); return t && t->kind != Type::Panel; }

QJsonObject make(const QString& type, const QJsonArray& children = {}, const QJsonArray& sizes = {}) {
    QJsonObject o{{"type", type}};
    if (!children.isEmpty()) o["children"] = children;
    if (!sizes.isEmpty()) o["sizes"] = sizes;
    return o;
}
bool single(const QJsonObject& node) { const Type* t = typeOf(node["type"].toString()); return t && t->kind == Type::Single; }
QString shortName(const QJsonObject& node) { return node["type"] == "toolbar" ? "Toolbar" : nameOf(node); }
void moveFrame(QJsonObject& from, QJsonObject& to) { // what belongs to the place within a splitter
    for (auto* key : {"caption", "beside", "hidden", "locked", "hides", "title"}) if (from.contains(key)) to[key] = from.take(key);
}
QJsonObject fresh(const QString& type, const QJsonObject& inside = {}) {
    const Type* t = typeOf(type);
    if (!t || t->kind == Type::Panel) return make(type);
    const QJsonObject first = inside.isEmpty() ? make("empty") : inside;
    if (t->kind == Type::Single) return make(type, {first});
    return make(type, {first, make("empty")});
}

// A panel of a component
QJsonObject panelOf(const components::Offer& offer, const bridge::VisualInfo& v) { return {{"type", "component"}, {"component", qt(offer.component.name)}, {"id", qt(v.id)}, {"name", qt(v.name)}}; }
bridge::Bytes settingsOf(const QJsonObject& node) { const QByteArray b = QByteArray::fromBase64(node["settings"].toString().toLatin1()); return {b.begin(), b.end()}; }

// Only what build() can deal with. Elements of an unknown type keep their settings.
QJsonObject checked(QJsonObject node, int depth = 0) {
    if (depth > kDeepest || !node["type"].isString()) return make("empty");
    if (!holds(node)) return node;
    QJsonArray children;
    for (auto c : node["children"].toArray()) children.append(checked(c.toObject(), depth + 1));
    if (typeOf(node["type"].toString())->kind == Type::Single) while (children.size() > 1) children.removeLast();
    if (children.isEmpty()) children.append(make("empty"));
    node["children"] = children;
    for (auto* key : {"sizes", "titles", "locked_parts"}) if (node.contains(key) && node[key].toArray().size() != children.size()) node.remove(key);
    return node;
}

bool hasPlaylist(const QJsonObject& node) {
    if (node["type"] == "playlist") return true;
    for (auto c : node["children"].toArray()) if (hasPlaylist(c.toObject())) return true;
    return false;
}

class Outline : public QWidget {
public:
    explicit Outline(QWidget* parent) : QWidget(parent) { setAttribute(Qt::WA_TransparentForMouseEvents); hide(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(QPen(palette().color(QPalette::Highlight), 3));
        p.drawRect(rect().adjusted(1, 1, -2, -2));
    }
};

class Splitter : public QSplitter { // its parts get as much each once it is seen, unless it is given sizes
    bool even_;

public:
    Splitter(Qt::Orientation o, bool even) : QSplitter(o), even_(even) { setChildrenCollapsible(false); }

protected:
    void showEvent(QShowEvent* e) override {
        QSplitter::showEvent(e);
        if (std::exchange(even_, false)) QTimer::singleShot(0, this, [this] {
            const int all = (orientation() == Qt::Horizontal ? width() : height()) - (count() - 1) * handleWidth();
            setSizes(QList<int>(count(), std::max(1, all / std::max(1, count()))));
        });
    }
};

class Placeholder : public QWidget {
    const LayoutView* view_;
    const QString text_;

public:
    Placeholder(const LayoutView* view, QString text) : view_(view), text_(std::move(text)) { setMinimumSize(20, 20); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(palette().color(QPalette::Disabled, QPalette::Text));
        const QString text = !text_.isEmpty() ? text_ : view_->editing() ? "Right-click to add an element" : "";
        p.drawText(rect().adjusted(4, 4, -4, -4), Qt::AlignCenter | Qt::TextWordWrap, text);
    }
};

} // namespace

const std::vector<Preset>& presets() {
    static const std::vector<Preset> all = [] {
        const QJsonObject playlist = make("playlist_tabs", {make("playlist")}), albums = make("album_list"), art = make("artwork"),
                          info = make("properties"), bars = make("spectrum"), both = make("tabs", {albums, info});
        const auto beside = [&](const QJsonObject& left) { return make("horizontal", {left, playlist}, {330, 820}); };
        const auto above = [&](const QJsonObject& top, const QJsonObject& bottom, int a, int b) { return make("vertical", {top, bottom}, {a, b}); };
        return std::vector<Preset>{
            {"Album List", make("horizontal", {albums, playlist}, {280, 820})},
            {"Album List + visualization", beside(above(albums, bars, 430, 200))},
            {"Album List + visualization (alternate)", make("horizontal", {albums, above(playlist, bars, 480, 150)}, {330, 820})},
            {"Album List + properties", beside(above(albums, info, 400, 260))},
            {"Album List + properties (tabbed)", beside(both)},
            {"Album List + properties (tabbed) + visualization", beside(above(both, bars, 430, 200))},
            {"Album List + properties + visualization", beside(make("vertical", {albums, info, bars}, {300, 200, 160}))},
            {"Album List + cover art", beside(above(albums, art, 350, 310))},
            {"Simple playlist + tabs", playlist},
            {"Visualization + cover art + tabs", above(make("horizontal", {art, bars}, {200, 900}), playlist, 200, 450)},
            {"Playlist Manager + cover art", make("horizontal", {above(make("playlist_manager"), art, 350, 310), make("playlist")}, {300, 850})},
            {"Facets", above(make("facets"), playlist, 260, 400)},
        };
    }();
    return all;
}

bool sameLayout(QJsonObject a, QJsonObject b) {
    for (auto* key : {"sizes", "widths", "current", "state"}) { a.remove(key); b.remove(key); }
    const QJsonArray in = a["children"].toArray(), other = b["children"].toArray();
    a.remove("children");
    b.remove("children");
    return a == b && std::equal(in.begin(), in.end(), other.begin(), other.end(), [](const QJsonValue& x, const QJsonValue& y) { return sameLayout(x.toObject(), y.toObject()); });
}

QByteArray writeLayout(const QJsonObject& root, const QJsonObject& toolbar, const QJsonObject& playlist) {
    QJsonObject o{{"version", 1}, {"layout", root}};
    if (!toolbar.isEmpty()) o["toolbar"] = toolbar;
    if (!playlist.isEmpty()) o["playlist"] = playlist;
    return QJsonDocument(o).toJson();
}
QJsonObject readLayout(const QByteArray& text) {
    const QJsonObject o = QJsonDocument::fromJson(text).object();
    if (!o["layout"].isObject()) throw std::runtime_error("this is not a layout file");
    if (o["version"].toInt() != 1) throw std::runtime_error("this layout is from a newer version of the program");
    return checked(o["layout"].toObject());
}

LayoutView::LayoutView(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), outline_(new Outline(this)) {
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    setLayout(presets()[0].layout);
    connect(c_, &Controller::componentsChanged, this, [this] {
        const QJsonObject now = layout(), then = filled(now);
        if (then == now) return;
        root_ = then;
        rebuild();
    });
}
LayoutView::~LayoutView() {
    qApp->removeEventFilter(this);
    for (auto& w : old_) delete w;
}

void LayoutView::setLayout(const QJsonObject& root, const QJsonObject& above, const QJsonObject& playlist) {
    const bool both = !above.isEmpty() && toolbar.set;
    if (content_) {
        undo_.push_back({layout(), both ? toolbar.now() : QJsonObject{}, playlist.isEmpty() ? QJsonObject{} : playlistPart(c_)});
        if (undo_.size() > kUndo) undo_.erase(undo_.begin());
    }
    root_ = filled(checked(root));
    rebuild();
    if (both) toolbar.set(above);
    if (!playlist.isEmpty()) applyPlaylistPart(c_, playlist);
}
bool LayoutView::undo() {
    if (undo_.empty()) return false;
    const auto [before, above, playlist] = std::move(undo_.back());
    undo_.pop_back();
    root_ = filled(before);
    rebuild();
    if (!above.isEmpty()) toolbar.set(above);
    if (!playlist.isEmpty()) applyPlaylistPart(c_, playlist);
    return true;
}

QJsonObject LayoutView::filled(QJsonObject node) const {
    if (holds(node)) {
        QJsonArray children;
        for (auto c : node["children"].toArray()) children.append(filled(c.toObject()));
        node["children"] = children;
    } else if (const std::string id = std8(node.value("id").toString()); node.value("type") == "empty" && !id.empty()) // value(), as [] would add it
        for (auto& o : c_->offers())
            for (auto& v : o.visuals) {
                if (!v.panel || v.id != id) continue;
                const QJsonObject panel = panelOf(o, v);
                for (auto i = panel.begin(); i != panel.end(); ++i) node[i.key()] = i.value(); // the rest is as it was, with the settings
                node.remove("wanted");
                return node;
            }
    return node;
}

void LayoutView::rebuild() {
    outline_->hide();
    // Views of the library move to the new layout as they are: filling them takes a while if it is large
    const auto keep = [this]<class T>(const char* type, T*) {
        if (!content_) return;
        auto views = content_->findChildren<T*>();
        if (auto* v = qobject_cast<T*>(content_)) { views.append(v); content_ = nullptr; }
        for (auto* v : views) { v->hide(); v->setParent(this); }
        spare_[type].insert(spare_[type].begin(), views.begin(), views.end()); // before an older one
    };
    keep("album_list", static_cast<AlbumList*>(nullptr));
    keep("facets", static_cast<Facets*>(nullptr));
    keep("search", static_cast<SearchView*>(nullptr));
    if (content_) { // starting Wine again takes a while, too
        const auto all = content_->findChildren<ComponentVisual*>();
        visuals_ = {all.begin(), all.end()};
        if (auto* v = qobject_cast<ComponentVisual*>(content_)) { visuals_.push_back(v); content_ = nullptr; }
        for (auto* v : visuals_) { v->hide(); v->setParent(this); }
    }
    if (content_) { content_->hide(); content_->setParent(nullptr); content_->deleteLater(); std::erase(old_, nullptr); old_.push_back(content_); }
    widgets_.clear();
    content_ = build(root_, {});
    linkFacets();
    for (auto* v : std::exchange(visuals_, {})) v->deleteLater();
    static_cast<QVBoxLayout*>(QWidget::layout())->addWidget(content_);
    for (auto& [type, views] : spare_)
        while (views.size() > 1) { // perhaps still handling an event
            views.back()->deleteLater();
            views.pop_back();
        }
    emit rebuilt();
}

QWidget* LayoutView::build(const QJsonObject& node, const Path& path) {
    const QString type = node["type"].toString();
    const QJsonArray children = node["children"].toArray();
    const auto child = [&](int i) { Path p = path; p.push_back(i); return build(children[i].toObject(), p); };
    QWidget* w;
    if (type == "horizontal" || type == "vertical") {
        auto* s = new Splitter(type == "horizontal" ? Qt::Horizontal : Qt::Vertical, !node.contains("sizes"));
        const bool any = hasPlaylist(node);
        QList<int> sizes;
        for (int i = 0; i < children.size(); ++i) {
            QWidget* part = child(i);
            const QJsonObject its = children[i].toObject();
            if (columns::Frame::wanted(its)) part = new columns::Frame(part, its["title"].toString().isEmpty() ? nameOf(its) : its["title"].toString(), its, s->orientation(), node["sizes"].toArray().at(i).toInt());
            s->addWidget(part);
            sizes.append(node.contains("sizes") ? std::max(1, node["sizes"].toArray().at(i).toInt()) : 1000);
            if (auto* f = qobject_cast<columns::Frame*>(part)) sizes.back() = f->shownSize(sizes.back());
        }
        columns::Frame::arrange(s);
        s->setSizes(sizes);
        // The playlist takes what a larger window offers, else all parts whose size is not locked
        const QJsonArray locked = node["locked_parts"].toArray();
        const auto takes = [&](int i, bool playlists) { return !locked.at(i).toBool() && (!playlists || hasPlaylist(children[i].toObject())); };
        bool some = false;
        for (int i = 0; i < children.size(); ++i) some |= takes(i, any);
        for (int i = 0; i < children.size(); ++i) s->setStretchFactor(i, takes(i, any && some));
        lockHandles(s, locked);
        w = s;
    } else if (type == "tabs") {
        auto* t = new QTabWidget;
        t->setDocumentMode(true);
        for (int i = 0; i < children.size(); ++i) {
            const QString title = node["titles"].toArray().at(i).toString();
            t->addTab(child(i), QString(title.isEmpty() ? nameOf(children[i].toObject()) : title).replace('&', "&&"));
        }
        t->setCurrentIndex(node["current"].toInt());
        w = t;
    } else if (type == "playlist_tabs") {
        w = new QWidget;
        auto* l = new QVBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(0);
        l->addWidget(new PlaylistTabs(c_));
        l->addWidget(child(0), 1);
    } else if (type == "toolbar") {
        auto* h = new ToolbarHeader(c_, child(0), node);
        connect(h, &ToolbarHeader::lockWanted, this, &LayoutView::toolbarLockWanted);
        connect(h, &ToolbarHeader::removeWanted, this, [this, h] {
            for (auto& [at, w] : widgets_) if (w == h) return element(at)["bare"].toBool() && element(at)["children"][0]["type"] == "empty" ? remove(Path(at)) : detach(Path(at));
        }, Qt::QueuedConnection); // its menu is still open
        w = h;
    } else if (type == "playlist") w = new TrackView(c_, true);
    else if (type == "playlist_manager") w = new PlaylistManager(c_);
    else if (type == "album_list" || type == "facets" || type == "search") {
        auto& spare = spare_[type];
        if (spare.empty()) w = type == "facets" ? static_cast<QWidget*>(new Facets(c_)) : type == "search" ? static_cast<QWidget*>(new SearchView(c_, false)) : new AlbumList(c_);
        else {
            w = spare.front();
            spare.erase(spare.begin());
            w->setParent(nullptr);
            w->setAttribute(Qt::WA_WState_ExplicitShowHide, false); // so that what it is put into shows it
        }
        if (const QString view = node["view"].toString(); type == "album_list" && !view.isEmpty()) static_cast<AlbumList*>(w)->setView(view); // from an import. It is then its own
        if (auto* f = qobject_cast<Facets*>(w)) {
            w->findChild<QSplitter*>()->setOrientation(node["stacked"].toBool() ? Qt::Vertical : Qt::Horizontal);
            f->restore(node);
            f->setInLayout();
            connect(f, &Facets::chainChanged, this, &LayoutView::linkFacets, Qt::UniqueConnection);
        }
    }
    else if (type == "component") {
        const QString component = node["component"].toString(), id = node["id"].toString();
        const auto settings = settingsOf(node);
        const auto same = std::find_if(visuals_.begin(), visuals_.end(), [&](auto* v) { return v->component() == component && v->id() == id && v->settings() == settings; });
        if (same == visuals_.end()) w = new ComponentVisual(c_, component, id, nameOf(node), settings);
        else {
            w = *same;
            visuals_.erase(same);
            w->setParent(nullptr);
            w->setAttribute(Qt::WA_WState_ExplicitShowHide, false);
        }
    }
    else if (type == "artwork") {
        auto* a = new ArtworkPanel(c_);
        a->setKind(node["shows"].toString());
        w = a;
    }
    else if (type == "item_details") w = new columns::ItemDetails(c_, node);
    else if (type == "equalizer") w = EqualizerPanel::scrolling(c_);
    else if (type == "console") w = new ConsoleView(c_);
    else if (type == "scratchbox") w = new Scratchbox(c_);
    else if (type == "script") w = new script::ScriptPanel(c_, node["name"].toString(), node["properties"].toObject());
    else if (type == "waveform") w = new WaveformSeekbar(c_);
    else if (type == "properties") w = PropertiesPanel::withBar(c_);
    else if (auto* v = Visualisation::make(type, c_)) { v->setOptions(node["options"].toObject()); w = v; }
    else w = new Placeholder(this, type != "empty" ? nameOf(node) : !node["wanted"].toString().isEmpty() ? nameOf(node) + (node.contains("id") ? "\n(shown here once a component that has it is installed)" : "\n(not available here)") : "");
    if (std::any_of(std::begin(kLookPanels), std::end(kLookPanels), [&](auto& k) { return type == k.name; })) dress(w, type);
    widgets_[path] = w;
    return w;
}

void LayoutView::linkFacets() { // those with columns of their own, in the order of the layout
    for (auto* f : spare_["facets"]) static_cast<Facets*>(f)->follow(nullptr);
    Facets* before = nullptr;
    for (auto& [path, w] : widgets_)
        if (auto* f = qobject_cast<Facets*>(w)) { f->follow(f->own() ? before : nullptr); if (f->own()) before = f; }
}
void LayoutView::lockToolbars(bool on) { for (auto* h : findChildren<ToolbarHeader*>()) h->lock(on); }
void LayoutView::lockHandles(QSplitter* s, const QJsonArray& locked) const { // those beside a part that keeps its size, unless the layout is being edited
    for (int i = 1; i < s->count(); ++i) s->handle(i)->setEnabled(editing_ || (!locked.at(i - 1).toBool() && !locked.at(i).toBool()));
}

QJsonObject LayoutView::layout() const { return capture(root_, {}); }

QJsonObject LayoutView::capture(const QJsonObject& node, const Path& path) const {
    QJsonObject out = node;
    QWidget* w = widgets_.at(path);
    if (auto* s = qobject_cast<QSplitter*>(w)) {
        const QList<int> sizes = s->sizes();
        if (std::accumulate(sizes.begin(), sizes.end(), 0) > 0) { // laid out
            QJsonArray a;
            for (int i = 0; i < sizes.size(); ++i) { auto* f = qobject_cast<columns::Frame*>(s->widget(i)); a.append(f ? f->openSize(sizes[i]) : sizes[i]); }
            out["sizes"] = a;
        }
    } else if (auto* t = qobject_cast<QTabWidget*>(w)) out["current"] = t->currentIndex();
    else if (auto* h = qobject_cast<ToolbarHeader*>(w)) h->save(out);
    else if (auto* a = qobject_cast<ArtworkPanel*>(w)) {
        if (const QString kind = a->kind(); kind.isEmpty()) out.remove("shows"); else out["shows"] = kind;
    } else if (auto* v = qobject_cast<Visualisation*>(w)) {
        if (v->options().isEmpty()) out.remove("options"); else out["options"] = v->options();
    } else if (auto* v = qobject_cast<ComponentVisual*>(w); v && !v->settings().empty())
        out["settings"] = QString(QByteArray(reinterpret_cast<const char*>(v->settings().data()), qsizetype(v->settings().size())).toBase64());
    else if (qobject_cast<AlbumList*>(w)) out.remove("view");
    else if (auto* f = qobject_cast<Facets*>(w)) f->save(out);
    else if (auto* d = qobject_cast<columns::ItemDetails*>(w)) d->save(out);
    else if (auto* s = qobject_cast<script::ScriptPanel*>(w)) {
        const auto keep = [&](const char* key, const QJsonValue& v, bool any) { if (any) out[key] = v; else out.remove(key); };
        keep("name", s->name(), !s->name().isEmpty());
        keep("properties", s->properties(), !s->properties().isEmpty());
    }
    if (auto* f = columns::Frame::around(w)) f->save(out);
    if (holds(node)) {
        QJsonArray children;
        const QJsonArray before = node["children"].toArray();
        for (int i = 0; i < before.size(); ++i) { Path p = path; p.push_back(i); children.append(capture(before[i].toObject(), p)); }
        out["children"] = children;
    }
    return out;
}

// Editing

namespace {
QJsonObject changed(QJsonObject node, const LayoutView::Path& at, size_t depth, const std::function<QJsonObject(QJsonObject)>& how) {
    if (depth == at.size()) return how(node);
    QJsonArray children = node["children"].toArray();
    if (at[depth] < 0 || at[depth] >= children.size()) return node;
    children[at[depth]] = changed(children[at[depth]].toObject(), at, depth + 1, how);
    node["children"] = children;
    return node;
}
} // namespace

void LayoutView::change(const Path& at, const std::function<QJsonObject(QJsonObject)>& how) {
    const QJsonObject now = layout(), then = changed(now, at, 0, how);
    if (then != now) setLayout(then);
}
QJsonObject LayoutView::element(const Path& at) const {
    QJsonObject node = layout();
    for (const int i : at) node = node["children"].toArray().at(i).toObject();
    return node;
}
void LayoutView::replace(const Path& at, const QString& type) {
    if (const Type* t = typeOf(type); t && t->kind == Type::Single && element(at)["type"] != "empty") return attach(at, type);
    change(at, [&](const QJsonObject& old) {
        const Type *was = typeOf(old["type"].toString()), *is = typeOf(type);
        if (was && is && was->kind == Type::Container && is->kind == Type::Container) { // the same contents, arranged differently
            QJsonObject o = old;
            o["type"] = type;
            o.remove("sizes");
            return o;
        }
        return fresh(type, old["type"] == "empty" ? QJsonObject{} : old);
    });
}
void LayoutView::wrap(const Path& at, const QString& type) { change(at, [&](const QJsonObject& old) { return fresh(type, old); }); }
void LayoutView::paste(const Path& at, const QJsonObject& element) { if (!element.isEmpty()) change(at, [&](const QJsonObject&) { return element; }); }
void LayoutView::add(const Path& container, const QString& type) { add(container, fresh(type)); }
void LayoutView::add(const Path& container, const QJsonObject& element) {
    change(container, [&](QJsonObject o) {
        const Type* t = typeOf(o["type"].toString());
        if (!t || t->kind != Type::Container) return o;
        QJsonArray children = o["children"].toArray(), sizes = o["sizes"].toArray(), titles = o["titles"].toArray();
        children.append(element);
        if (!sizes.isEmpty()) {
            int total = 0;
            for (auto s : sizes) total += s.toInt();
            sizes.append(std::max<int>(1, total / int(sizes.size())));
            o["sizes"] = sizes;
        }
        if (!titles.isEmpty()) { titles.append(""); o["titles"] = titles; }
        if (QJsonArray locked = o["locked_parts"].toArray(); !locked.isEmpty()) { locked.append(false); o["locked_parts"] = locked; }
        o["children"] = children;
        return o;
    });
}
void LayoutView::remove(const Path& at) {
    if (at.empty()) return change(at, [](const QJsonObject&) { return make("empty"); });
    const Path parent(at.begin(), at.end() - 1);
    change(parent, [&](QJsonObject o) {
        const int i = at.back();
        QJsonArray children = o["children"].toArray();
        if (i < 0 || i >= children.size()) return o;
        if (children.size() == 1) { children[0] = make("empty"); o["children"] = children; o.remove("titles"); return o; }
        children.removeAt(i);
        // Nothing is left to split
        if (children.size() == 1 && (o["type"] == "horizontal" || o["type"] == "vertical")) return children[0].toObject();
        o["children"] = children;
        for (auto* key : {"sizes", "titles", "locked_parts"}) if (QJsonArray a = o[key].toArray(); i < a.size()) { a.removeAt(i); o[key] = a; }
        return o;
    });
}
void LayoutView::attach(const Path& at, const QString& type) {
    change(at, [&](QJsonObject inside) {
        QJsonObject o = make(type);
        moveFrame(inside, o);
        o["children"] = QJsonArray{inside};
        return o;
    });
}
void LayoutView::detach(const Path& at) {
    change(at, [](QJsonObject o) {
        if (!single(o)) return o;
        QJsonObject inside = o["children"].toArray()[0].toObject();
        moveFrame(o, inside);
        return inside;
    });
}
void LayoutView::move(const Path& at, int by) {
    if (at.empty()) return;
    change(Path(at.begin(), at.end() - 1), [&](QJsonObject o) {
        const int i = at.back(), to = i + by;
        if (to < 0 || to >= o["children"].toArray().size()) return o;
        for (auto* key : {"children", "sizes", "titles", "locked_parts"}) {
            QJsonArray a = o[key].toArray();
            if (a.isEmpty()) continue;
            const QJsonValue x = a[i], y = a[to];
            a[i] = y;
            a[to] = x;
            o[key] = a;
        }
        if (o["current"] == i) o["current"] = to;
        return o;
    });
}
void LayoutView::lock(const Path& at, bool on) {
    if (at.empty()) return;
    change(Path(at.begin(), at.end() - 1), [&](QJsonObject o) {
        QJsonArray locked = o["locked_parts"].toArray();
        while (locked.size() < o["children"].toArray().size()) locked.append(false);
        locked[at.back()] = on;
        if (std::any_of(locked.begin(), locked.end(), [](const auto& l) { return l.toBool(); })) o["locked_parts"] = locked;
        else o.remove("locked_parts");
        return o;
    });
}
void LayoutView::renameTab(const Path& at, const QString& title) {
    if (at.empty()) return;
    change(Path(at.begin(), at.end() - 1), [&](QJsonObject o) {
        QJsonArray titles = o["titles"].toArray();
        while (titles.size() < o["children"].toArray().size()) titles.append("");
        titles[at.back()] = title;
        o["titles"] = titles;
        return o;
    });
}

// Editing with the mouse

void LayoutView::setEditing(bool on) {
    if (on == editing_) return;
    editing_ = on;
    if (on) qApp->installEventFilter(this);
    else qApp->removeEventFilter(this);
    outline_->hide();
    update();
    for (auto& [path, w] : widgets_) {
        w->update();
        if (auto* s = qobject_cast<QSplitter*>(w)) lockHandles(s, element(path)["locked_parts"].toArray());
    }
    emit editingChanged(on);
}

LayoutView::Path LayoutView::at(QWidget* widget) const {
    for (QWidget* w = widget; w && w != this; w = w->parentWidget()) {
        const auto* f = qobject_cast<columns::Frame*>(w); // on a caption, its panel is meant
        for (auto& [path, element] : widgets_) if (element == (f ? f->panel() : w)) return path;
    }
    return {};
}

void LayoutView::outline(const Path& at) {
    QWidget* w = widgets_.at(at);
    QRect r(w->mapTo(this, QPoint(0, 0)), w->size());
    if (single(element(at))) { // only itself, and not what it is above
        Path inside = at;
        inside.push_back(0);
        if (const auto i = widgets_.find(inside); i != widgets_.end()) if (const int top = i->second->mapTo(this, QPoint(0, 0)).y(); top > r.top() + 6) r.setBottom(top - 1);
    }
    outline_->setGeometry(r);
    outline_->raise();
    outline_->show();
}

void LayoutView::fillMenu(QMenu* menu, const Path& at) {
    const QJsonObject node = element(at);
    const Type* type = typeOf(node["type"].toString());
    menu->addAction(nameOf(node))->setEnabled(false);
    menu->addSeparator();
    const bool above = type && type->kind == Type::Single; // it is attached to another one, which is not meant here
    const QJsonObject below = above ? node["children"].toArray()[0].toObject() : QJsonObject{};
    const bool container = type && type->kind == Type::Container;
    const auto types = [&](const QString& name, bool containers, auto action, auto theirs) {
        QMenu* m = menu->addMenu(name);
        const auto ofComponents = [&](bool visual) {
            for (auto& o : c_->offers())
                for (auto& v : o.visuals) if (v.panel && v.visual == visual && o.lists(v)) m->addAction(qt(v.name).replace('&', "&&"), this, [theirs, node = panelOf(o, v)] { theirs(node); });
        };
        for (auto& t : kTypes) {
            if (t.kind == Type::Container && !containers) continue;
            m->addAction(t.name, this, [action, id = QString(t.id)] { action(id); });
            if (QString(t.id) == Visualisation::kinds().back().id) ofComponents(true); // they come after ours
        }
        ofComponents(false);
    };
    if (!above) types("Replace UI element", false, [this, at](const QString& id) { replace(at, id); }, [this, at](const QJsonObject& node) { paste(at, node); });
    if (container) types("Add UI element", true, [this, at](const QString& id) { add(at, id); }, [this, at](const QJsonObject& node) { add(at, node); });
    // What is there stays, with what is below it, as the first part
    for (auto& [id, name] : {std::pair{"horizontal", "Split left/right"}, {"vertical", "Split top/bottom"}, {"tabs", "Put into tabs"}})
        menu->addAction(name, this, [this, at, id = QString(id)] { wrap(at, id); });
    if (container) {
        QMenu* m = menu->addMenu("Change to"); // with the same parts
        for (auto& t : kTypes) if (t.kind == Type::Container && t.id != node["type"].toString()) m->addAction(t.name, this, [this, at, id = QString(t.id)] { replace(at, id); });
    }
    if (auto* h = qobject_cast<ToolbarHeader*>(widgets_.at(at))) {
        QMenu* m = h->createPopupMenu();
        m->setTitle("Toolbars");
        m->setParent(menu, m->windowFlags()); // and goes with it
        menu->addMenu(m);
    }
    {   // What is above the panel, whether that or the panel was clicked
        Path panel = at;
        while (single(element(panel))) panel.push_back(0);
        for (auto& [id, name] : {std::pair{"toolbar", "Toolbar above"}, {"playlist_tabs", "Playlist tabs above"}}) {
            std::optional<Path> there;
            for (Path p = panel; !p.empty() && !there;) {
                p.pop_back();
                const QJsonObject o = element(p);
                if (!single(o)) break;
                if (o["type"] == id) there = p;
            }
            if (!there && id == QString("playlist_tabs") && !hasPlaylist(element(panel))) continue;
            auto* a = menu->addAction(name, this, [this, panel, there, id = QString(id)] { if (there) detach(*there); else attach(panel, id); });
            a->setCheckable(true);
            a->setChecked(there.has_value());
        }
    }
    menu->addSeparator();
    const QString with = above && below["type"] != "empty" ? " with " + shortName(below) : ""; // so that nobody loses it without knowing
    menu->addAction("Cut" + with, this, [this, at] { copied_ = element(at); remove(at); });
    menu->addAction("Copy" + with, this, [this, at] { copied_ = element(at); });
    menu->addAction("Paste", this, [this, at] { paste(at, copied_); })->setEnabled(!copied_.isEmpty());
    if (with.isEmpty()) menu->addAction("Remove", this, [this, at] { remove(at); });
    else menu->addAction(QString("Remove %1, keep %2").arg(shortName(node), shortName(below)), this, [this, at] { detach(at); });
    if (at.empty()) return;
    const Path parent(at.begin(), at.end() - 1);
    const QJsonObject around = element(parent);
    if (const int count = int(around["children"].toArray().size()); count > 1) {
        const bool down = around["type"] == "vertical";
        menu->addAction(down ? "Move up" : "Move left", this, [this, at] { move(at, -1); })->setEnabled(at.back() > 0);
        menu->addAction(down ? "Move down" : "Move right", this, [this, at] { move(at, 1); })->setEnabled(at.back() + 1 < count);
    }
    if (!columns::active(c_->settings()) && (around["type"] == "horizontal" || around["type"] == "vertical")) { // there, frames do it
        const bool locked = around["locked_parts"].toArray().at(at.back()).toBool();
        auto* a = menu->addAction(around["type"] == "horizontal" ? "Lock width" : "Lock height", this, [this, at, locked] { lock(at, !locked); });
        a->setCheckable(true);
        a->setChecked(locked);
    }
    if (around["type"] == "tabs")
        menu->addAction("Rename tab...", this, [this, at, old = around["titles"].toArray().at(at.back()).toString()] {
            bool ok = false;
            const QString title = QInputDialog::getText(this, "Rename tab", "Name", QLineEdit::Normal, old, &ok);
            if (ok) renameTab(at, title);
        });
    if (columns::active(c_->settings()) && (around["type"] == "horizontal" || around["type"] == "vertical")) {
        menu->addSeparator();
        for (auto& [name, key] : {std::pair{"Caption", "caption"}, {"Caption at the side", "beside"}, {"Locked size", "locked"}, {"Hide by itself", "hides"}}) {
            auto* a = menu->addAction(name, this, [this, at, key = QString(key)] { change(at, [&](QJsonObject o) { if (o[key].toBool()) o.remove(key); else o[key] = true; return o; }); });
            a->setCheckable(true);
            a->setChecked(node[key].toBool());
        }
        menu->addAction("Rename caption...", this, [this, at, old = node["title"].toString()] {
            bool ok = false;
            const QString title = QInputDialog::getText(this, "Rename caption", "Name", QLineEdit::Normal, old, &ok);
            if (ok) change(at, [&](QJsonObject o) { o["title"] = title; return o; });
        });
    }
    menu->addSeparator();
    fillMenu(menu->addMenu("Parent"), parent);
}

bool LayoutView::eventFilter(QObject* object, QEvent* e) {
    auto* w = qobject_cast<QWidget*>(object);
    if (!w || !isAncestorOf(w)) return false;
    // Splitters and tabs still work, so that every part can be reached and sized.
    const bool handle = qobject_cast<QSplitterHandle*>(w) || (qobject_cast<QTabBar*>(w) && qobject_cast<QTabWidget*>(w->parentWidget()));
    switch (e->type()) {
    case QEvent::ContextMenu: {
        auto* c = static_cast<QContextMenuEvent*>(e);
        const QPoint where = c->globalPos();
        // On a tab, its page is meant
        Path path = at(w);
        if (auto* bar = qobject_cast<QTabBar*>(w); bar && handle) if (const int tab = bar->tabAt(c->pos()); tab >= 0) path.push_back(tab);
        QTimer::singleShot(0, this, [this, path, where] { // the menu may replace the widget that has this event
            if (!widgets_.count(path)) return;
            QMenu menu;
            fillMenu(&menu, path);
            outline(path);
            menu.exec(where);
            outline_->hide();
        });
        return true;
    }
    case QEvent::MouseButtonPress:
        if (auto* m = static_cast<QMouseEvent*>(e); !handle && m->button() == Qt::LeftButton) // or the mouse would seem to be broken
            QToolTip::showText(m->globalPosition().toPoint(), "The layout is being edited: right-click to change it, Esc to finish", w);
        [[fallthrough]];
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
        return !handle || static_cast<QMouseEvent*>(e)->button() == Qt::RightButton;
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) { setEditing(false); return true; }
        [[fallthrough]];
    case QEvent::Wheel:
    case QEvent::DragEnter:
        return !handle;
    default: return false;
    }
}

} // namespace lv::ui
