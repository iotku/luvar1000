#include "component_visual.h"
#include "described_panel.h"

#include "component_pages.h"

#include <QClipboard>
#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QThreadPool>
#include <QVBoxLayout>

#include <algorithm>

namespace lv::ui {

using bridge::PageInput;

// SoundFeed

SoundFeed::SoundFeed(Controller* controller, const Controller::HostRef& host, std::shared_ptr<QThreadPool> work) : c_(controller), host_(host), work_(std::move(work)) {
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(16);
    connect(&timer_, &QTimer::timeout, this, &SoundFeed::tick);
    connect(c_, &Controller::stateChanged, this, [this] { if (on_) timer_.start(); });
}

void SoundFeed::tick() {
    if (*busy_) return; // the next one takes it all
    const auto end = [](const audio::Player::Stretch& s) { return s.from + (s.sound.channels ? double(s.sound.samples.size() / s.sound.channels) / s.sound.rate : 0); };
    auto s = c_->soundAfter(sent_);
    if (end(s) < sent_ - 1e-3 || s.now < now_ - 0.5) s = c_->soundAfter(0); // the clock of another player
    else s.now = std::max(s.now, now_); // it is a guess, which can be a little less than the last one
    sent_ = end(s);
    now_ = s.now;
    if (!s.running) timer_.stop(); // this is the last until it goes on
    *busy_ = true;
    work_->start([host = host_, busy = busy_, s = std::move(s)] {
        bridge::SoundData data{s.now, s.running, s.from, {}};
        if (!s.sound.samples.empty()) data.chunks.push_back({s.sound.rate, s.sound.channels, s.sound.mask, {s.sound.samples.begin(), s.sound.samples.end()}});
        if (const auto h = host.lock()) h->sound(data);
        *busy = false;
    });
}

// ComponentVisual

static QString changed(const components::Component& c) { return qt(c.path) + " " + QString::number(QFileInfo(qt(c.path)).lastModified().toMSecsSinceEpoch()); } // its version, too

ComponentVisual::ComponentVisual(Controller* controller, const QString& component, const QString& id, const QString& name, bridge::Bytes settings, QWidget* parent)
    : QWidget(parent), c_(controller), component_(component), id_(id), name_(name), settings_(std::move(settings)), text_(new QLabel), again_(new QPushButton("Try again")), view_(new PageView(true)) {
    setObjectName("component_visual");
    setMinimumSize(60, 40);
    setFocusProxy(view_);
    text_->setObjectName("visual_text");
    text_->setTextFormat(Qt::PlainText);
    text_->setWordWrap(true);
    text_->setAlignment(Qt::AlignCenter);
    text_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    again_->setObjectName("visual_again");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(text_, 1);
    layout->addWidget(again_, 0, Qt::AlignCenter);
    layout->addWidget(view_, 1);
    connect(view_, &PageView::input, this, &ComponentVisual::send);
    connect(view_, &PageView::drawn, this, [this] {
        PageInput i;
        i.kind = PageInput::Drawn;
        send(i);
    });
    connect(view_, &PageView::opening, this, [this](QMenu* menu) {
        menu->addSeparator();
        if (full_) menu->addAction("Leave full screen\tEsc", full_, &QWidget::close);
        else menu->addAction("Full screen\tF11", this, &ComponentVisual::showFullScreen);
    });
    connect(again_, &QPushButton::clicked, this, [this] { close(); present(); });
    connect(c_, &Controller::componentsChanged, this, &ComponentVisual::check);
    connect(c_, &Controller::componentSettingsChanged, this, [this](const QString& path) { if (const auto* o = offer(); o && qt(o->component.path) == path) old_ = true; }); // until componentsChanged()
    resized_.setSingleShot(true);
    resized_.setInterval(50);
    connect(&resized_, &QTimer::timeout, this, [this] {
        if (!seen() || !session_ || !session_->host || asked_ == wanted()) return;
        asked_ = wanted();
        PageInput i;
        i.kind = PageInput::Size;
        i.x = asked_.width();
        i.y = asked_.height();
        send(i);
    });
    gone_.setSingleShot(true);
    gone_.setInterval(200); // a change of the layout takes it out and puts it back
    connect(&gone_, &QTimer::timeout, this, [this] { // components can rest then
        if (seen() || !session_ || !session_->host || std::exchange(session_->resting, true)) return;
        PageInput i;
        i.kind = PageInput::Hide;
        send(i);
    });
    watch_.setInterval(300);
    connect(&watch_, &QTimer::timeout, this, [this] {
        if (!session_ || !session_->host || session_->host->alive() || !session_->problem.isEmpty()) return;
        session_->problem = "its worker stopped";
        present();
    });
    say("");
}
ComponentVisual::~ComponentVisual() {
    view_->disconnect(this);
    if (full_) full_->removeEventFilter(this);
    close();
}

const components::Offer* ComponentVisual::offer() const {
    for (auto& o : c_->offers())
        if (qt(o.component.name) == component_ && std::any_of(o.visuals.begin(), o.visuals.end(), [&](auto& v) { return qt(v.id) == id_ && v.panel; })) return &o;
    return nullptr;
}
QSize ComponentVisual::wanted() const {
    const QSize all = full_ ? full_->size() : size();
    const double scale = PageView::scale(all);
    return {std::max(1, int(all.width() / scale)), std::max(1, int(all.height() / scale))};
}

void ComponentVisual::say(const QString& text, bool again) {
    text_->setText(text);
    text_->setVisible(!text.isEmpty());
    again_->setVisible(again);
    view_->setVisible(text.isEmpty());
    if (!text.isEmpty() && full_) full_->close();
}
void ComponentVisual::send(const PageInput& input) {
    if (session_ && session_->host && session_->problem.isEmpty()) session_->work->start([host = session_->host, input] { host->pageInput(input); });
}
void ComponentVisual::close() {
    const auto s = std::exchange(session_, nullptr);
    view_->clear();
    if (!s) return;
    s->sound.reset();
    if (s->host) c_->closePages(std::move(s->host), std::move(s->work), false);
}

std::shared_ptr<FilmStage> ComponentVisual::take() {
    if (!film_ || !session_ || !session_->host || !session_->host->alive() || !session_->problem.isEmpty() || view_->picture().isNull()) return nullptr;
    const auto s = std::exchange(session_, nullptr);
    taken_ = true;
    s->sound.reset();
    c_->leave(s->host);
    s->film->host = std::move(s->host);
    s->film->work = std::move(s->work);
    return s->film;
}

void ComponentVisual::check() {
    if (taken_) return;
    const auto* o = offer();
    if (described_ && (!o || !o->describedAs(std8(id_)) || o->component.path != described_->path())) delete std::exchange(described_, nullptr);
    if (session_ && (!o || (!c_->examining() && (old_ || stamp_ != changed(o->component))))) close();
    if (seen() && (!session_ || !session_->host)) present();
}

void ComponentVisual::present() {
    if (taken_) return;
    const auto* o = offer();
    if (!o) {
        if (c_->examining()) return say(components::usesWindows() ? "Starting Wine..." : "Starting...");
        const auto there = std::find_if(c_->offers().begin(), c_->offers().end(), [&](auto& o) { return qt(o.component.name) == component_; });
        return say(there == c_->offers().end() ? name_ + " needs the component " + component_ + ", which is not installed"
                   : c_->turnedOff(there->component) ? name_ + " needs the component " + component_ + ", which is turned off in Preferences > Components"
                   : there->problem.empty()    ? "The component " + component_ + " does not have " + name_
                                               : name_ + " cannot be shown: " + qt(there->problem));
    }
    if (const auto* d = o->describedAs(std8(id_))) {
        if (described_) return;
        close();
        for (QWidget* w : std::initializer_list<QWidget*>{text_, again_, view_}) w->hide();
        described_ = new DescribedPanel(c_, o->component, *d);
        setFocusProxy(described_);
        static_cast<QVBoxLayout*>(layout())->addWidget(described_, 1);
        return;
    }
    if (!session_) {
        const auto s = session_ = std::make_shared<Session>();
        s->work = std::make_shared<QThreadPool>();
        s->work->setMaxThreadCount(1);
        stamp_ = changed(o->component);
        old_ = false;
        const std::weak_ptr<Session> weak = s;
        const auto ours = [this, weak] { const auto s = weak.lock(); return s && s == session_ && s->problem.isEmpty(); }; // a session is gone before we are
        bridge::PageCallbacks calls;
        calls.picture = [this, ours](const bridge::PagePicture& p) { if (ours()) { view_->draw(p); if (!text_->isHidden()) say(""); } };
        calls.choices = [this, ours](const bridge::PageChoices& c) { if (ours()) view_->choose(c); };
        calls.menu = [this, ours](const bridge::PageMenu& m) { if (ours()) view_->choose(m); };
        calls.copied = [ours](const std::string& text) { if (ours()) QGuiApplication::clipboard()->setText(qt(text)); };
        calls.typing = [this, ours](bool on) { if (ours()) view_->setTyping(on); };
        calls.changed = [this, ours](const bridge::Bytes& settings) { if (ours() && settings != settings_) { settings_ = settings; emit settingsChanged(); } };
        if (film_) {
            s->film = std::make_shared<FilmStage>();
            calls.film = [film = std::weak_ptr(s->film)](bridge::FilmPicture p) { if (const auto f = film.lock()) f->drawn(std::move(p)); }; // it has the worker, which has this
        }
        c_->openPages(o->component, std::move(calls), [this, c = c_, weak](Controller::HostRef host, const QString& problem) {
            const auto s = weak.lock();
            if (!s) { if (host) c->closePages(std::move(host), nullptr, false); return; }
            s->host = std::move(host);
            s->problem = problem;
            if (!s->host) { if (seen()) present(); return; }
            s->sound = std::make_unique<SoundFeed>(c_, s->host, s->work);
            asked_ = wanted();
            s->work->start([c, host = s->host, id = std8(id_), settings = settings_, size = asked_, film = film_, weak, self = QPointer(this)] {
                try { if (film) host->film(); host->showPanel(id, settings, uint32_t(size.width()), uint32_t(size.height())); }
                catch (const std::exception& e) {
                    QMetaObject::invokeMethod(c, [weak, self, problem = qt(e.what())] {
                        const auto s = weak.lock();
                        if (!s || !self) return;
                        s->problem = problem;
                        if (self->seen()) self->present();
                    });
                }
            });
            if (seen()) s->sound->start();
            else tellSeen();
        });
    }
    if (!session_->problem.isEmpty()) {
        session_->sound.reset();
        view_->clear();
        return say(name_ + " cannot be shown: " + session_->problem, true);
    }
    if (view_->picture().isNull()) say("Starting Wine...");
}

void ComponentVisual::showEvent(QShowEvent*) {
    present();
    tellSeen();
    resized_.start(); // it may have had another size when it was hidden
}
void ComponentVisual::hideEvent(QHideEvent*) {
    if (!seen()) tellSeen();
}
void ComponentVisual::tellSeen() {
    if (seen()) watch_.start(); else watch_.stop();
    if (!session_ || !session_->sound) return;
    if (seen()) session_->sound->start(); else session_->sound->stop();
    if (!seen()) return gone_.start();
    gone_.stop();
    if (!std::exchange(session_->resting, false)) return;
    PageInput i;
    i.kind = PageInput::Drawn;
    send(i);
}
void ComponentVisual::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_F11) showFullScreen();
    else QWidget::keyPressEvent(e);
}

void ComponentVisual::showFullScreen() {
    if (full_ || view_->isHidden()) return;
    full_ = new QWidget(this, Qt::Window); // on top of our window, and closed with it
    full_->setObjectName("visual_full");
    full_->setAttribute(Qt::WA_DeleteOnClose);
    full_->setWindowTitle(name_);
    full_->installEventFilter(this);
    auto* all = new QVBoxLayout(full_);
    all->setContentsMargins(0, 0, 0, 0);
    all->addWidget(view_); // the same one, as another would need another worker
    full_->setScreen(screen());
    full_->setGeometry(screen()->geometry());
    full_->showFullScreen();
    full_->activateWindow();
    view_->setFocus();
}
bool ComponentVisual::eventFilter(QObject* watched, QEvent* event) {
    if (watched != full_) return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::Resize) resized_.start();
    if (event->type() == QEvent::KeyPress) if (const int key = static_cast<QKeyEvent*>(event)->key(); key == Qt::Key_Escape || key == Qt::Key_F11) return full_->close();
    if (event->type() == QEvent::Close) {
        full_ = nullptr;
        static_cast<QVBoxLayout*>(layout())->addWidget(view_, 1);
        view_->setVisible(text_->isHidden());
        view_->setFocus();
        resized_.start();
        if (!seen()) tellSeen();
    }
    return false;
}

} // namespace lv::ui
