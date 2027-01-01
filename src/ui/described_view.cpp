#include "described_view.h"
#include "controller.h"

#include <QMenu>
#include <QPalette>
#include <QThreadPool>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <mutex>
#include <utility>

namespace lv::ui {

using bridge::ViewEvent, bridge::ViewInput;

QColor warningColour(const QPalette& p) { return p.color(QPalette::Window).lightness() < 128 ? QColor("#f0a860") : QColor("#a83c00"); }
void paintNote(QWidget* note, bool warning) {
    QPalette p;
    if (warning) p.setColor(QPalette::WindowText, warningColour(note->parentWidget()->palette()));
    note->setProperty("warning", warning);
    note->setPalette(p);
}
QString withoutLetters(const std::string& text) { return qt(text).replace('&', "&&"); }

struct DescribedView::State {
    uint32_t number = 0; // 0: it is not open yet
    std::string id;
    bool closed = false, left = false; // by the component or its end; by us
    QString problem;
    Event event;
    Closed onClosed;
    std::vector<ViewInput> waiting; // for the number
    std::vector<ViewEvent> events;  // for listen()
    std::map<uint32_t, Applied> applies;
    uint32_t last = 0;
};

// The widget

DescribedView::DescribedView(DescribedLink* link, std::shared_ptr<State> state) : link_(link), state_(std::move(state)) {}
DescribedView::~DescribedView() {
    state_->event = nullptr;
    state_->onClosed = nullptr;
    state_->events.clear();
    state_->left = true;
    if (link_) link_->leave(state_);
}
void DescribedView::listen(Event event, Closed closed) {
    const auto s = state_; // the callbacks may end this
    s->event = std::move(event);
    s->onClosed = std::move(closed);
    for (auto& e : std::exchange(s->events, {})) if (s->event) s->event(e);
    if (s->closed && s->onClosed) s->onClosed(s->problem);
}
void DescribedView::send(ViewInput input) { if (link_) link_->send(state_, std::move(input)); }
uint32_t DescribedView::ask(ViewInput input) {
    const uint32_t number = input.number = ++state_->last;
    send(std::move(input));
    return number;
}
void DescribedView::apply(Applied done) {
    if (state_->closed || !link_) return done(state_->problem.isEmpty() ? "It is closed" : state_->problem);
    ViewInput i;
    i.kind = ViewInput::Apply;
    i.number = ++state_->last;
    state_->applies[i.number] = std::move(done);
    link_->send(state_, std::move(i));
}
bool DescribedView::closed() const { return state_->closed; }

// The worker

struct DescribedLink::Gate {
    std::mutex mutex;
    DescribedLink* link = nullptr; // null once it is gone
    void post(std::function<void(DescribedLink*)> what) {
        std::lock_guard lock(mutex);
        if (link) QMetaObject::invokeMethod(link, [l = link, what = std::move(what)] { what(l); }, Qt::QueuedConnection);
    }
};

DescribedLink::DescribedLink(QObject* parent) : QObject(parent), gate_(std::make_shared<Gate>()), work_(std::make_shared<QThreadPool>()) {
    gate_->link = this;
    work_->setMaxThreadCount(1);
}
DescribedLink::~DescribedLink() {
    for (auto& [n, s] : std::map(views_)) { s->applies.clear(); leave(s); }
    for (auto& s : opening_) s->closed = true;
    { std::lock_guard lock(gate_->mutex); gate_->link = nullptr; }
    // The worker may take its time, and ends with the last who has it
    QThreadPool::globalInstance()->start([work = std::move(work_), worker = std::move(worker_)]() mutable { work->waitForDone(); work.reset(); worker.reset(); });
}

std::function<void(ViewEvent)> DescribedLink::handler() const {
    return [gate = gate_](ViewEvent e) { gate->post([e = std::make_shared<ViewEvent>(std::move(e))](DescribedLink* l) { l->take(*e); }); };
}

void DescribedLink::start(Worker worker) {
    worker_ = std::make_shared<const Worker>(std::move(worker));
    for (auto& s : std::vector(opening_)) begin(s);
}
void DescribedLink::fail(const QString& problem) {
    failed_ = true;
    problem_ = problem;
    if (idle()) return;
    for (auto& s : std::exchange(opening_, {})) close(s, problem);
    for (auto& [n, s] : std::map(views_)) close(s, problem);
    emit becameIdle();
}

std::unique_ptr<DescribedView> DescribedLink::open(const std::string& id) {
    auto s = std::make_shared<DescribedView::State>();
    s->id = id;
    if (failed_) { s->closed = true; s->problem = problem_; }
    else {
        opening_.push_back(s);
        if (worker_) begin(s);
    }
    return std::unique_ptr<DescribedView>(new DescribedView(this, std::move(s)));
}
void DescribedLink::begin(const StateRef& s) {
    work_->start([worker = worker_, gate = gate_, s, id = s->id] {
        uint32_t number = 0;
        QString problem;
        try { number = worker->open(id); }
        catch (const std::exception& e) { problem = *e.what() ? qt(e.what()) : QString("it did not work"); }
        gate->post([s, number, problem](DescribedLink* l) { l->opened(s, number, problem); });
    });
}
void DescribedLink::opened(const StateRef& s, uint32_t number, const QString& problem) {
    std::erase(opening_, s);
    if (!problem.isEmpty()) close(s, problem);
    else {
        s->number = number;
        views_[number] = s;
        for (auto& i : std::exchange(s->waiting, {})) send(s, std::move(i));
        if (const auto at = early_.find(number); at != early_.end()) {
            auto events = std::move(at->second);
            early_.erase(at);
            for (auto& e : events) give(s, e);
        }
        if (s->left) leave(s);
    }
    if (opening_.empty()) early_.clear();
    if (idle()) emit becameIdle();
}

void DescribedLink::send(const StateRef& s, ViewInput input) {
    if (s->closed) return;
    if (!s->number) { s->waiting.push_back(std::move(input)); return; }
    input.view = s->number;
    // The worker may have nobody else once its last window is closed, and should still hear of that
    std::shared_ptr<const void> kept;
    if (input.kind == ViewInput::Close && worker_->keep) kept = worker_->keep();
    work_->start([kept = std::move(kept), worker = worker_, gate = gate_, i = std::make_shared<const ViewInput>(std::move(input))] {
        try { worker->send(*i); }
        catch (const std::exception& e) { // too much of it. If the worker is gone, each view is closed
            ViewEvent no;
            no.view = i->view;
            no.number = i->number;
            no.kind = i->kind == ViewInput::Apply ? ViewEvent::Applied : i->kind == ViewInput::Rows ? ViewEvent::Rows : i->kind == ViewInput::Menu ? ViewEvent::Menu : ViewEvent::Tracks;
            no.problem = *e.what() ? e.what() : "it did not work";
            if (no.number) gate->post([no](DescribedLink* l) { auto e = no; l->take(e); });
        }
    });
}

void DescribedLink::take(ViewEvent& e) {
    if (e.kind == ViewEvent::Show) { if (onShow) onShow(e.id); return; }
    if (e.kind == ViewEvent::Dialog) {
        auto s = std::make_shared<DescribedView::State>();
        s->number = e.view;
        views_[e.view] = s;
        std::unique_ptr<DescribedView> view(new DescribedView(this, std::move(s)));
        if (onDialog) onDialog(std::move(view), qt(e.title));
        return; // without a place for it, that closes it
    }
    const auto at = views_.find(e.view);
    if (at != views_.end()) return give(StateRef(at->second), e);
    if (!opening_.empty()) early_[e.view].push_back(std::move(e)); // else it is of one that is closed
}
void DescribedLink::give(const StateRef& s, ViewEvent& e) {
    if (e.kind == ViewEvent::Closed) { close(s, qt(e.problem)); if (idle()) emit becameIdle(); return; }
    if (e.kind == ViewEvent::Applied) {
        const auto at = s->applies.find(e.number);
        if (at == s->applies.end()) return;
        const auto done = std::move(at->second);
        s->applies.erase(at);
        if (done) done(qt(e.problem));
        if (s->left) leave(s);
        return;
    }
    if (s->left) return;
    if (s->event) s->event(e);
    else s->events.push_back(std::move(e));
}
void DescribedLink::close(const StateRef& s, const QString& problem) {
    if (std::exchange(s->closed, true)) return;
    s->problem = problem;
    views_.erase(s->number);
    for (auto& [n, done] : std::exchange(s->applies, {})) if (done) done(problem.isEmpty() ? "It is closed" : problem);
    if (const auto closed = s->onClosed) closed(problem);
}
void DescribedLink::leave(const StateRef& s) {
    if (s->closed || !s->applies.empty() || !s->number) return; // opened() comes back to it
    ViewInput i;
    i.kind = ViewInput::Close;
    send(s, std::move(i));
    s->closed = true;
    views_.erase(s->number);
    if (idle()) emit becameIdle();
}

// The menu

DescribedMenu::DescribedMenu(DescribedView* view, QWidget* on) : QObject(on), view_(view), on_(on) {
    late_.setSingleShot(true);
    late_.setInterval(200);
    connect(&late_, &QTimer::timeout, this, &DescribedMenu::show);
}
DescribedMenu::~DescribedMenu() { delete menu_; }

void DescribedMenu::open(QMenu* menu, const std::vector<std::string>& ids, const QPoint& at) {
    end();
    delete menu_;
    menu_ = menu;
    menu->setParent(on_, menu->windowFlags());
    menu->setObjectName("described_menu");
    connect(menu, &QMenu::aboutToHide, this, &DescribedMenu::end);
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater); // after what was chosen
    ids_ = ids;
    at_ = at;
    ViewInput i;
    i.kind = ViewInput::Menu;
    i.ids = ids;
    number_ = view_->ask(std::move(i));
    late_.start();
}
void DescribedMenu::end() { // nobody waits for the entries any more
    late_.stop();
    if (!number_) return;
    ViewInput i;
    i.kind = ViewInput::GiveUp;
    i.number = std::exchange(number_, 0);
    view_->send(std::move(i));
}
void DescribedMenu::show() {
    late_.stop();
    if (menu_ && !menu_->isEmpty()) menu_->popup(at_);
}
void DescribedMenu::take(const ViewEvent& e) {
    if (!number_ || e.number != number_) return;
    number_ = 0;
    if (!menu_) return;
    if (!menu_->isEmpty() && !e.menu.empty()) menu_->addSeparator();
    const std::function<void(QMenu*, const std::vector<bridge::ViewMenuEntry>&)> fill = [&](QMenu* to, const std::vector<bridge::ViewMenuEntry>& entries) {
        enum { Off = 1, Checked = 2, Separator = 4 }; // luvar::menu_flags
        for (auto& entry : entries) {
            if (entry.flags & Separator) { to->addSeparator(); continue; }
            QAction* a = nullptr;
            if (!entry.entries.empty()) {
                auto* below = to->addMenu(withoutLetters(entry.text));
                fill(below, entry.entries);
                a = below->menuAction();
            } else a = to->addAction(withoutLetters(entry.text), this, [this, id = entry.id, ids = ids_] {
                ViewInput i;
                i.kind = ViewInput::Command;
                i.id = id;
                i.ids = ids;
                view_->send(std::move(i));
            });
            a->setEnabled(!(entry.flags & Off));
            if (entry.flags & Checked) { a->setCheckable(true); a->setChecked(true); }
        }
    };
    fill(menu_, e.menu);
    if (!menu_->isVisible()) show();
}

} // namespace lv::ui
