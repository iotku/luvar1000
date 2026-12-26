#include "host.h"
#include "../main_window.h"
#include "../playlist_view.h"

#include <QFile>

namespace lv::ui::script {

void Members::missing(const char* owner, std::initializer_list<const char*> names, const char* why) {
    for (auto* n : names) method(owner, n, [why](const Args&) -> Value { throw Error(QString("not supported: ") + why); });
}

Host::Host(Setup setup) : setup_(std::move(setup)), c_(setup_.controller), panel_(setup_.panel), files_(setup_.folder), tracks_(Tracks::of(c_)), properties_(setup_.properties) {
    pool_.setMaxThreadCount(2);
    Members m(members_);
    addDrawing(m);
    addWindow(m);
    addMenus(m);
    addPlayer(m);
    addTracks(m);
    addPlaylists(m);
    addUtilities(m);
    addFiles(m);
}
Host::~Host() {
    *gone_ = true;
    timers_.clear(); // their functions are the engine's
    pool_.clear();
    pool_.waitForDone();
}

Value Host::use(Engine::Member::Type type, const char* owner, const char* name, const List& args, HostObject* self) {
    for (auto& m : members_) if (m.type == type && m.owner == owner && m.name == name) return m.call(self, Args(args));
    throw Error(QString("%1.%2 is unknown").arg(owner, name));
}

void Host::log(const QString& text) {
    if (!logged_.isValid() || logged_.elapsed() > 1000) {
        if (lines_ > 100) c_->log(QString("%1: %2 more lines were left out").arg(name()).arg(lines_ - 100));
        logged_.start();
        lines_ = 0;
    }
    if (++lines_ <= 100) c_->log(name() + ": " + text.left(10000));
}

// Running

template <class F> Value Host::guarded(std::chrono::milliseconds most, F work) {
    if (!running_) return {};
    const auto self = shared_from_this(); // while a menu of the script is open, its panel may go
    QString problem;
    Value out;
    ++depth_;
    try {
        const Clock::Turn turn(engine_->clock(), most);
        out = work();
    } catch (const Error& e) { problem = e.text(); }
    catch (const std::exception& e) { problem = QString::fromUtf8(e.what()); }
    --depth_;
    if (problem.isEmpty() && running_ && engine_->clock().busy()) problem = "the script kept the player busy nearly all the time and was stopped";
    if (!problem.isEmpty()) {
        if (running_) stop(problem);
        return {};
    }
    return out;
}

bool Host::start(const QString& source, const QString& file) {
    running_ = true;
    const auto self = shared_from_this();
    try {
        engine_ = makeEngine();
        if (!engine_) throw Error("This version of the player was built without a JavaScript engine, so scripted panels cannot run. See docs/scripted-panels.md");
        engine_->define(members_);
    } catch (const std::exception& e) {
        stop(QString::fromUtf8(e.what()));
        return false;
    }
    guarded(kStart, [&] {
        QFile prelude(":/script/prelude.js");
        if (!prelude.open(QIODevice::ReadOnly)) throw Error("prelude.js is missing"); // a slip of ours
        engine_->run(QString::fromUtf8(prelude.readAll()), "prelude.js");
        return engine_->run(source, file);
    });
    if (running_) followPlayer();
    return running_;
}
Value Host::send(const QString& callback, const List& args) {
    return guarded(kCall, [&] { return engine_->has(callback) ? engine_->call(callback, args) : Value(); });
}
Value Host::send(const Function& function, const List& args) { return guarded(kCall, [&] { return engine_->call(function, args); }); }
void Host::stop(const QString& why) {
    if (!running_) return;
    running_ = false;
    *gone_ = true;
    if (engine_) engine_->clock().end(); // it may be waiting for a menu
    for (auto& [id, t] : timers_) t.timer->stop();
    disconnect(c_, nullptr, this, nullptr);
    disconnect(tracks_.get(), nullptr, this, nullptr);
    if (!why.isEmpty()) c_->log(name() + ": " + why);
    emit stopped(why);
}
void Host::unload() {
    if (!depth_) send("on_script_unload");
    stop();
}

void Host::paint(QPainter& painter) {
    const auto g = std::make_shared<Graphics>(&painter);
    painting_ = true;
    send("on_paint", {g});
    painting_ = false;
    g->end();
}

void Host::background(std::function<void()> work, std::function<void()> then) {
    // then may hold functions of the script, which only this thread may let go: it always comes back here, whatever happens.
    // The shared pointer is for Qt before 6.6, which copies what it runs; the other thread hands on what is in it.
    using Then = std::unique_ptr<std::function<void()>>;
    const auto held = std::make_shared<Then>(std::make_unique<std::function<void()>>(std::move(then)));
    pool_.start([this, work = std::move(work), held, gone = gone_] {
        if (!*gone) work();
        QMetaObject::invokeMethod(this, [then = std::move(*held), gone] { if (!*gone) (*then)(); }, Qt::QueuedConnection); // the destructor waits for this thread
    });
}

double Host::timer(const Args& args, bool repeat) {
    if (timers_.size() >= 500) throw Error("there are more than 500 timers");
    const Function f = args.function(0);
    const int id = nextTimer_++;
    auto t = std::make_unique<QTimer>();
    t->setSingleShot(!repeat);
    t->setTimerType(Qt::PreciseTimer);
    t->setInterval(int(std::clamp(args.number(1, 0), 10.0, 2147483647.0))); // as in Windows, no more often than this
    connect(t.get(), &QTimer::timeout, this, [this, id, repeat] {
        const auto i = timers_.find(id);
        if (i == timers_.end()) return;
        const auto self = shared_from_this();
        const Function f = i->second.function;
        const List with = i->second.args;
        if (!repeat) { i->second.timer.release()->deleteLater(); timers_.erase(i); } // it is the one that is speaking
        send(f, with);
    });
    t->start();
    List with;
    for (size_t i = 2; i < args.size(); ++i) with.push_back(args[i]);
    timers_[id] = {std::move(t), f, std::move(with)};
    return id;
}

// Finding things

TrackView* Host::playlistView() const {
    auto* window = panel_ ? panel_->window() : nullptr;
    if (auto* main = qobject_cast<MainWindow*>(window)) return main->playlist();
    if (window) for (auto* v : window->findChildren<TrackView*>()) if (v->model()->list() == c_->active()) return v;
    throw Error("there is no window with a playlist");
}
const core::Playlist& Host::listAt(const Args& args, size_t i) const {
    const double n = args.number(i);
    const auto& all = c_->lists().all();
    if (!(n >= 0 && n < double(all.size()))) throw Error(QString("there is no playlist with the number %1").arg(n));
    return all[size_t(n)];
}
double Host::numberOf(uint64_t list) const {
    const auto& all = c_->lists().all();
    for (size_t i = 0; i < all.size(); ++i) if (all[i].id == list) return double(i);
    return -1;
}

} // namespace lv::ui::script
