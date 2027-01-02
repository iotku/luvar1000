#include "toolbar_header.h"
#include "shortcuts.h"
#include "toolbar_parts.h"

#include <QAction>
#include <QComboBox>
#include <QEvent>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QSplitter>
#include <QTimer>
#include <QToolBar>

#include <algorithm>
#include <set>

namespace lv::ui {

namespace {
const QStringList kFirst{"Playlist switcher"};
constexpr char kButtons[] = "Playback buttons"; // as it is saved, from when it had no others

class LateBar : public SizedBar { // its content is made when it is first shown, as most never are
    std::function<QWidget*()> make_;

public:
    LateBar(const QString& title, std::function<QWidget*()> make) : SizedBar(title), make_(std::move(make)) {}
    void setVisible(bool on) override {
        if (const auto make = on ? std::exchange(make_, nullptr) : nullptr) addWidget(make());
        QToolBar::setVisible(on);
    }
};
QString nameOf(const QToolBar* bar) { return bar->property("bar").toString(); }
} // namespace

ToolbarHeader::ToolbarHeader(Controller* controller, QWidget* content, const QJsonObject& node) : c_(controller), buttonBar_(new SizedBar("Buttons")),
    bare_(node["bare"].toBool() && node["children"][0]["type"] == "empty" && node["children"][0]["wanted"].toString().isEmpty()), empty_(new QToolBar) {
    setWindowFlags(Qt::Widget);
    connect(c_, &Controller::componentsChanged, this, [this] { if (!buttonBar_->actions().isEmpty()) fillButtons(); }); // their commands come and go
    for (auto b : node["buttons"].toArray()) buttons_ << commandNow(b.toString());
    buttonBar_->setProperty("bar", kButtons);
    bars_.push_back(buttonBar_);
    for (auto& kind : barKinds()) {
        auto* bar = new LateBar(kind.title, [this, make = kind.make] {
            auto* w = make(c_);
            if (qobject_cast<QComboBox*>(w)) w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // as wide as what is below
            return w;
        });
        bar->setProperty("bar", kind.name);
        bars_.push_back(bar);
    }
    for (auto* bar : bars_) {
        bar->setObjectName("Header: " + nameOf(bar)); // the main one has a bar of each name, too
        bar->setIconSize({18, 18});
        bar->setFloatable(false);
    }
    empty_->setObjectName("Header: empty");
    empty_->setMovable(false);
    auto* hint = new QLabel("Empty toolbar: right-click to add to it, or to remove it");
    hint->setEnabled(false);
    hint->setMinimumWidth(1); // it is cut off where there is less room
    empty_->addWidget(hint);
    for (auto* bar : bars_) for (auto signal : {&QAction::toggled, &QAction::triggered}) connect(bar->toggleViewAction(), signal, this, &ToolbarHeader::showEmpty); // by the menu, it is hidden between the two
    widths_ = node["widths"].toObject();
    setWidths(bars_, widths_, nameOf);
    setCentralWidget(content);
    content->setHidden(bare_);
    QStringList wanted;
    for (auto b : node["bars"].toArray()) wanted << b.toString();
    arrange(node.contains("bars") ? wanted : kFirst);
    if (const QString state = node["state"].toString(); !state.isEmpty()) restoreState(QByteArray::fromBase64(state.toLatin1()));
    showEmpty();
    lock(c_->settings().value("window/toolbar_locked", false).toBool());
}

void ToolbarHeader::arrange(const QStringList& wanted) {
    for (auto* bar : bars_) { removeToolBarBreak(bar); removeToolBar(bar); }
    std::set<QToolBar*> there;
    for (QString name : wanted) {
        const bool row = name.startsWith('|');
        if (row) name.remove(0, 1);
        const auto bar = std::find_if(bars_.begin(), bars_.end(), [&](auto* b) { return nameOf(b) == name; });
        if (bar == bars_.end() || !there.insert(*bar).second) continue;
        if (row && there.size() > 1) addToolBarBreak(Qt::TopToolBarArea);
        addToolBar(Qt::TopToolBarArea, *bar);
        (*bar)->show();
    }
    for (auto* bar : bars_) if (!there.count(bar)) { addToolBar(Qt::TopToolBarArea, bar); bar->hide(); } // where the menu shows them
    addToolBar(Qt::TopToolBarArea, empty_);
    showEmpty();
}
void ToolbarHeader::showEmpty() { empty_->setVisible(std::all_of(bars_.begin(), bars_.end(), [](auto* b) { return b->isHidden(); })); }

QStringList ToolbarHeader::shown() const {
    std::vector<QToolBar*> all;
    for (auto* b : bars_) if (!b->isHidden()) all.push_back(b);
    std::stable_sort(all.begin(), all.end(), [](auto* a, auto* b) { return std::pair(a->y(), a->x()) < std::pair(b->y(), b->x()); });
    QStringList out;
    for (size_t i = 0; i < all.size(); ++i) out << (i && all[i]->y() > all[i - 1]->y() ? "|" : "") + nameOf(all[i]);
    return out;
}
void ToolbarHeader::save(QJsonObject& node) const {
    QStringList was;
    for (auto b : node["bars"].toArray()) was << b.toString();
    if (!node.contains("bars")) was = kFirst;
    if (isVisible()) was = shown(); // else nothing has a place yet
    node["bars"] = QJsonArray::fromStringList(was);
    if (isVisible()) node["state"] = QString(saveState().toBase64());
    if (widths_.isEmpty()) node.remove("widths"); else node["widths"] = widths_;
    if (buttons_.isEmpty()) node.remove("buttons"); else node["buttons"] = QJsonArray::fromStringList(buttons_);
}
void ToolbarHeader::lock(bool on) {
    for (auto* bar : bars_) bar->setMovable(!on);
}

bool ToolbarHeader::event(QEvent* e) {
    const bool done = QMainWindow::event(e);
    if (bare_ && (e->type() == QEvent::LayoutRequest || e->type() == QEvent::Show || e->type() == QEvent::Polish))
        if (const int high = sizeHint().height(); high > 0 && high != minimumHeight()) {
            const auto* around = qobject_cast<QSplitter*>(parentWidget());
            setMinimumHeight(high);
            setMaximumHeight(around && around->orientation() == Qt::Vertical ? high : QWIDGETSIZE_MAX); // what is beside it would be as low
            if (around) QTimer::singleShot(0, this, [this] { // it does not give the room by itself
                auto* s = qobject_cast<QSplitter*>(parentWidget());
                if (!s) return;
                QList<int> sizes = s->sizes();
                int& mine = sizes[s->indexOf(this)];
                const int more = minimumHeight() - mine;
                mine += more;
                if (auto most = std::max_element(sizes.begin(), sizes.end()); &*most != &mine) *most -= more;
                s->setSizes(sizes);
            });
        }
    return done;
}
void ToolbarHeader::showEvent(QShowEvent* e) {
    QMainWindow::showEvent(e);
    if (buttonBar_->actions().isEmpty()) fillButtons(); // the commands are those of the window around it
}
void ToolbarHeader::fillButtons() { buttons::fill(buttonBar_, window(), buttons_.isEmpty() ? buttons::standard() : buttons_); }

QMenu* ToolbarHeader::createPopupMenu() {
    auto* m = new QMenu(this);
    auto* lock = m->addAction("Lock the toolbar");
    lock->setCheckable(true);
    lock->setChecked(c_->settings().value("window/toolbar_locked", false).toBool());
    connect(lock, &QAction::toggled, this, &ToolbarHeader::lockWanted);
    m->addSeparator();
    auto parts = bars_;
    std::sort(parts.begin(), parts.end(), [](auto* a, auto* b) { return a->windowTitle() < b->windowTitle(); });
    for (auto* bar : parts) m->addAction(bar->toggleViewAction());
    m->addSeparator();
    m->addAction("Reset toolbar", this, [this] {
        arrange(kFirst);
        widths_ = {};
        setWidths(bars_, widths_, nameOf);
        buttons_.clear();
        fillButtons();
    });
    m->addSeparator();
    m->addAction("Remove this toolbar", this, &ToolbarHeader::removeWanted);
    m->addAction("Customize buttons...", this, [this] {
        QStringList names;
        for (auto& i : commands(window())) names << i.name;
        names.removeDuplicates();
        auto* d = new ButtonsDialog(names, !buttons_.isEmpty() ? buttons_ : buttonBar_->isHidden() ? QStringList() : buttons::standard(), this);
        d->setAttribute(Qt::WA_DeleteOnClose);
        connect(d, &QDialog::accepted, this, [this, d] {
            buttons_ = d->names() == buttons::standard() ? QStringList() : d->names();
            fillButtons();
            buttonBar_->setVisible(!d->names().isEmpty()); // or it would seem that nothing was done
            showEmpty();
        });
        d->open();
    });
    return m;
}

} // namespace lv::ui
