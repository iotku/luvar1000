// Pages of components' preferences inside ours. Another program's window cannot be put into this one
// under Wayland, so a worker sends pictures of the page and is told what the user does to them.
#include "component_pages.h"
#include "described_page.h"

#include <QActionGroup>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QThreadPool>
#include <QVBoxLayout>

#include <cstring>

namespace lv::ui {

using bridge::PageInput;

static uint32_t held(Qt::KeyboardModifiers keys, Qt::MouseButtons buttons = {}) {
    uint32_t out = 0;
    if (keys & Qt::ShiftModifier) out |= PageInput::Shift;
    if (keys & Qt::ControlModifier) out |= PageInput::Control;
    if (keys & Qt::AltModifier) out |= PageInput::Alt;
    if (buttons & Qt::LeftButton) out |= PageInput::Left;
    if (buttons & Qt::RightButton) out |= PageInput::Right;
    if (buttons & Qt::MiddleButton) out |= PageInput::Middle;
    return out;
}

static int windowsKey(int key) { // 0: none that a page would use
    if ((key >= Qt::Key_0 && key <= Qt::Key_9) || (key >= Qt::Key_A && key <= Qt::Key_Z) || key == Qt::Key_Space) return key;
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return 0x70 + key - Qt::Key_F1;
    switch (key) {
    case Qt::Key_Backspace: return 0x08;
    case Qt::Key_Tab: case Qt::Key_Backtab: return 0x09;
    case Qt::Key_Return: case Qt::Key_Enter: return 0x0D;
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_End: return 0x23;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_Insert: return 0x2D;
    case Qt::Key_Delete: return 0x2E;
    case Qt::Key_ScrollLock: return 0x91;
    default: return 0;
    }
}

// PageView

PageView::PageView(bool panel, QWidget* parent) : QWidget(parent), panel_(panel) {
    setObjectName("page_view");
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_InputMethodEnabled);
    moves_.setSingleShot(true);
    moves_.setInterval(15);
    connect(&moves_, &QTimer::timeout, this, &PageView::sendMove);
}

void PageView::clear() {
    picture_ = {};
    fresh_ = false;
    move_.reset();
    update();
}
void PageView::draw(const bridge::PagePicture& p) {
    const QSize size(int(p.width), int(p.height));
    const bool resized = picture_.size() != size;
    if (p.there) { // it stays as it is until we ask for the next but one
        if (resized && !panel_) resize(size);
        picture_ = QImage(p.there.get(), size.width(), size.height(), size.width() * 4, QImage::Format_RGB32, [](void* all) { delete static_cast<std::shared_ptr<const uint8_t>*>(all); }, new std::shared_ptr<const uint8_t>(p.there));
        fresh_ = true;
        if (scale() == 1 && !resized) update(int(p.x), int(p.y), int(p.w), int(p.h));
        else update();
        return;
    }
    if (resized) {
        if (p.w != p.width || p.h != p.height) return; // a part of what we do not have
        picture_ = QImage(size, QImage::Format_RGB32);
        if (!panel_) resize(size);
        update();
    }
    for (uint32_t y = 0; y < p.h; ++y) std::memcpy(picture_.scanLine(int(p.y + y)) + p.x * 4, p.row(y), size_t(p.w) * 4);
    fresh_ = true;
    if (scale() == 1) update(int(p.x), int(p.y), int(p.w), int(p.h));
    else update();
}
double PageView::scale(QSize panel) { return std::max(1.0, std::max(panel.width(), panel.height()) / double(bridge::kMaxPage)); }
QPoint PageView::point(const QPointF& at) const { return (at / scale()).toPoint(); }
void PageView::paintEvent(QPaintEvent*) {
    if (picture_.isNull()) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::SmoothPixmapTransform); // for screens with a scale
    painter.scale(scale(), scale());
    painter.drawImage(0, 0, picture_);
    if (isVisible() && std::exchange(fresh_, false)) emit drawn();
}

void PageView::sendMove() { if (move_) emit input(*std::exchange(move_, std::nullopt)); }
void PageView::button(QMouseEvent* e, uint32_t kind) {
    if (e->button() != Qt::LeftButton && e->button() != Qt::RightButton && e->button() != Qt::MiddleButton) return e->ignore();
    sendMove();
    PageInput i;
    i.kind = kind;
    i.x = point(e->position()).x();
    i.y = point(e->position()).y();
    i.held = held(e->modifiers(), e->buttons());
    i.code = int32_t(e->button() == Qt::LeftButton ? PageInput::Left : e->button() == Qt::RightButton ? PageInput::Right : PageInput::Middle);
    emit input(i);
}
void PageView::mouseMoveEvent(QMouseEvent* e) {
    PageInput i;
    i.x = point(e->position()).x();
    i.y = point(e->position()).y();
    i.held = held(e->modifiers(), e->buttons());
    move_ = i;
    if (!moves_.isActive()) moves_.start();
}
void PageView::wheelEvent(QWheelEvent* e) {
    const auto* area = qobject_cast<QScrollArea*>(parentWidget() ? parentWidget()->parentWidget() : nullptr);
    if (!e->angleDelta().y() || (area && area->verticalScrollBar()->maximum() > 0)) return e->ignore(); // the page is what scrolls
    PageInput i;
    i.kind = PageInput::Wheel;
    i.x = point(e->position()).x();
    i.y = point(e->position()).y();
    i.held = held(e->modifiers(), e->buttons());
    i.code = e->angleDelta().y();
    emit input(i);
}

void PageView::sendText(const QString& text) {
    if (text.isEmpty()) return;
    PageInput i;
    i.kind = PageInput::Text;
    i.text = std8(QString(text).replace("\r\n", "\n").replace('\n', '\r'));
    emit input(i);
}
void PageView::key(QKeyEvent* e, bool down) {
    const bool control = e->modifiers() & Qt::ControlModifier, alt = e->modifiers() & Qt::AltModifier;
    if (e->key() == Qt::Key_Escape) return e->ignore(); // closes the preferences
    if (panel_ && e->key() == Qt::Key_F11) return e->ignore(); // fills the screen
    if (control && (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab)) { if (down) QWidget::focusNextPrevChild(e->key() == Qt::Key_Tab); return; }
    if (e->matches(QKeySequence::Paste)) { if (down) sendText(QGuiApplication::clipboard()->text()); return; } // what Wine has may be old
    const QString text = e->text();
    if (!text.isEmpty() && text[0].isPrint() && e->key() != Qt::Key_Space && control == alt) { if (down) sendText(text); return; }
    PageInput i;
    i.kind = down ? PageInput::KeyDown : PageInput::KeyUp;
    i.held = held(e->modifiers());
    if (e->key() == Qt::Key_Backtab) i.held |= PageInput::Shift;
    i.code = windowsKey(e->key());
    if (!i.code) return e->ignore();
    emit input(i);
}
static bool isForText(const QKeyEvent& e) {
    const auto held = e.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const int key = e.key();
    const bool moves = (key >= Qt::Key_Home && key <= Qt::Key_PageDown) || key == Qt::Key_Backspace || key == Qt::Key_Delete || key == Qt::Key_Insert;
    if (!held) return moves || key == Qt::Key_Return || key == Qt::Key_Enter || (!e.text().isEmpty() && e.text()[0].isPrint());
    if (held == (Qt::ControlModifier | Qt::AltModifier)) return !e.text().isEmpty() && e.text()[0].isPrint(); // AltGr
    return held == Qt::ControlModifier && (moves || key == Qt::Key_A || key == Qt::Key_C || key == Qt::Key_V || key == Qt::Key_X || key == Qt::Key_Y || key == Qt::Key_Z);
}
bool PageView::event(QEvent* e) {
    if (e->type() == QEvent::ShortcutOverride) { // keys are for the page. Panels leave shortcuts to the player, unless they are for text
        const auto* k = static_cast<QKeyEvent*>(e);
        if (panel_ ? typing_ && isForText(*k) : k->key() != Qt::Key_Escape) { e->accept(); return true; }
    }
    return QWidget::event(e);
}
void PageView::inputMethodEvent(QInputMethodEvent* e) { sendText(e->commitString()); }
void PageView::focusInEvent(QFocusEvent* e) {
    if (e->reason() == Qt::PopupFocusReason) return;
    PageInput i;
    i.kind = PageInput::Focus;
    emit input(i);
}
void PageView::focusOutEvent(QFocusEvent* e) {
    if (e->reason() == Qt::PopupFocusReason) return;
    PageInput i;
    i.kind = PageInput::Blur;
    emit input(i);
}

void PageView::answer(int choice) {
    PageInput i;
    i.kind = PageInput::Choose;
    i.code = choice;
    emit input(i);
}
void PageView::choose(const bridge::PageChoices& choices) {
    if (choices.names.empty() || !isVisible()) return answer(-1); // the component waits for it
    auto* menu = new QMenu(this);
    menu->setObjectName("page_choices");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setMinimumWidth(choices.width);
    const auto chosen = std::make_shared<bool>(false);
    for (size_t n = 0; n < choices.names.size(); ++n) {
        auto* a = menu->addAction(qt(choices.names[n]).replace("&", "&&"));
        a->setCheckable(true);
        a->setChecked(int32_t(n) == choices.current);
        if (a->isChecked()) menu->setActiveAction(a);
        connect(a, &QAction::triggered, this, [this, chosen, n] { *chosen = true; answer(int(n)); });
    }
    connect(menu, &QMenu::aboutToHide, this, [this, chosen] { QTimer::singleShot(0, this, [this, chosen] { if (!*chosen) answer(-1); }); }); // comes before the choice
    menu->popup(mapToGlobal(QPoint(choices.x, choices.y) * scale()));
}
void PageView::choose(const bridge::PageMenu& sent) {
    if (sent.entries.empty() || !isVisible()) return answer(-1);
    auto* menu = new QMenu(this);
    menu->setObjectName("page_menu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto chosen = std::make_shared<bool>(false);
    int count = 0;
    const std::function<void(QMenu*, const std::vector<bridge::MenuEntry>&)> fill = [&](QMenu* to, const std::vector<bridge::MenuEntry>& entries) {
        for (auto& e : entries) {
            const int n = count++;
            QAction* a;
            if (e.flags & bridge::MenuEntry::Separator) a = to->addSeparator();
            else if (!e.entries.empty()) {
                auto* more = to->addMenu(qt(e.text));
                fill(more, e.entries);
                a = more->menuAction();
            } else {
                a = to->addAction(qt(e.text));
                connect(a, &QAction::triggered, this, [this, chosen, n] { *chosen = true; answer(n); });
            }
            a->setEnabled(!(e.flags & bridge::MenuEntry::Off));
            if (!(e.flags & bridge::MenuEntry::Checked)) continue;
            a->setCheckable(true);
            if (e.flags & bridge::MenuEntry::Radio) (new QActionGroup(a))->addAction(a); // for its mark
            a->setChecked(true);
        }
    };
    fill(menu, sent.entries);
    emit opening(menu);
    connect(menu, &QMenu::aboutToHide, this, [this, chosen] { QTimer::singleShot(0, this, [this, chosen] { if (!*chosen) answer(-1); }); });
    menu->popup(mapToGlobal(QPoint(sent.x, sent.y) * scale()));
}

// ComponentPage

ComponentPage::ComponentPage(Controller* controller, QWidget* parent)
    : QWidget(parent), c_(controller), report_(new QLabel), text_(new QLabel), area_(new QScrollArea), view_(new PageView), open_(new QPushButton("Open in a window...")), again_(new QPushButton("Try again")) {
    report_->setObjectName("report_to_us");
    askForReports();
    report_->setWordWrap(true);
    report_->setOpenExternalLinks(true);
    report_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    report_->setFrameShape(QFrame::StyledPanel);
    report_->setMargin(6);
    report_->setBackgroundRole(QPalette::AlternateBase);
    report_->setAutoFillBackground(true);
    report_->hide();
    text_->setTextFormat(Qt::PlainText);
    text_->setWordWrap(true);
    text_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    text_->setObjectName("page_text");
    area_->setWidget(view_);
    area_->setFrameShape(QFrame::NoFrame);
    open_->setObjectName("open_page");
    open_->setToolTip("The component's own window, if something does not work here. What was changed here and not applied is lost");
    again_->setObjectName("page_again");
    auto* row = new QHBoxLayout;
    for (auto* b : {open_, again_}) row->addWidget(b);
    row->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(report_);
    layout->addWidget(text_, 1);
    layout->addWidget(area_, 1);
    layout->addLayout(row);
    connect(view_, &PageView::input, this, &ComponentPage::send);
    connect(open_, &QPushButton::clicked, this, [this] {
        if (const auto s = sessions_.find(component_); s != sessions_.end()) close(s); // two could undo each other's changes
        c_->openComponentSettings(component_, page_);
        present();
    });
    connect(again_, &QPushButton::clicked, this, [this] { if (const auto s = sessions_.find(component_); s != sessions_.end()) close(s); present(); });
    connect(c_, &Controller::componentsChanged, this, [this] { // some may be gone, or be another version now, such as the native one. The preferences show what is selected anew
        for (auto i = sessions_.begin(); i != sessions_.end();) {
            const auto next = std::next(i);
            if (std::none_of(c_->offers().begin(), c_->offers().end(), [&](auto& o) { return qt(o.component.name) == i->first && i->second->of(o) && !c_->turnedOff(o.component); })) close(i);
            i = next;
        }
    });
    resized_.setSingleShot(true);
    resized_.setInterval(50);
    connect(&resized_, &QTimer::timeout, this, [this] {
        PageInput i;
        i.kind = PageInput::Size;
        i.x = area_->maximumViewportSize().width();
        i.y = area_->maximumViewportSize().height();
        send(i);
    });
    watch_.setInterval(300);
    connect(&watch_, &QTimer::timeout, this, [this] {
        const auto s = sessions_.find(component_);
        const bool died = s != sessions_.end() && s->second->host && !s->second->link && !s->second->host->alive() && s->second->problem.isEmpty();
        if (died) s->second->problem = "its worker stopped";
        if (died || window_ != c_->settingsOpen(component_)) present();
    });
    say("");
}
ComponentPage::~ComponentPage() { while (!sessions_.empty()) close(sessions_.begin()); }

void ComponentPage::reset() {
    const auto s = current();
    if (s && s->link) { if (const auto p = s->pages.find(page_); p != s->pages.end() && p->second) p->second->reset(); }
    else if (s && s->work) s->work->start([host = s->host] { try { host->resetPage(); } catch (const std::exception&) {} });
}

std::shared_ptr<ComponentPage::Session> ComponentPage::start(const components::Offer& offer) {
    const auto s = std::make_shared<Session>();
    s->path = offer.component.path;
    s->versions = offer.versions;
    s->settings = offer.settings;
    return s;
}
void ComponentPage::close(Sessions::iterator i) {
    const auto s = i->second;
    sessions_.erase(i);
    for (auto& [n, p] : s->pages) if (p) { p->hide(); p->deleteLater(); } // perhaps still handling an event
    if (s->host && s->link && !s->link->idle()) { // these close first, once what is being applied is saved
        connect(s->link, &DescribedLink::becameIdle, c_, [c = c_, host = s->host]() mutable { c->closePages(std::move(host), nullptr, true); }, Qt::SingleShotConnection);
        return;
    }
    if (s->host) c_->closePages(std::move(s->host), std::move(s->work), s->applied);
}
std::shared_ptr<ComponentPage::Session> ComponentPage::current() const {
    const auto i = sessions_.find(component_);
    return i != sessions_.end() && i->second->host && i->second->problem.isEmpty() ? i->second : nullptr;
}
void ComponentPage::askForReports() {
    report_->clear(); // the link keeps the colour that it had when the text was set
    report_->setText("This component runs here without Wine, which its author may not know about. If something does not work, please "
                     "<a href=\"" + QString(kIssues) + "\">report it to " APP_NAME "</a> first: it may be our fault, not theirs.");
}
void ComponentPage::changeEvent(QEvent* e) {
    if (e->type() == QEvent::PaletteChange) askForReports();
    QWidget::changeEvent(e);
}
void ComponentPage::say(const QString& text) {
    text_->setText(text);
    text_->setVisible(!text.isEmpty());
    area_->setVisible(text.isEmpty());
    again_->hide();
}
void ComponentPage::send(const PageInput& input) {
    if (const auto s = current(); s && s->work) s->work->start([host = s->host, input] { host->pageInput(input); });
}

void ComponentPage::show(const QString& component, uint32_t page) {
    if (component != component_ && isVisible()) { PageInput i; i.kind = PageInput::Hide; send(i); }
    if (component != component_ || page != page_) view_->clear();
    component_ = component;
    page_ = page;
    if (isVisible()) present();
}
void ComponentPage::showEvent(QShowEvent*) { watch_.start(); present(); }
void ComponentPage::hideEvent(QHideEvent*) {
    watch_.stop();
    PageInput i;
    i.kind = PageInput::Hide;
    send(i);
}
void ComponentPage::resizeEvent(QResizeEvent*) { resized_.start(); }

void ComponentPage::present() {
    const auto offer = std::find_if(c_->offers().begin(), c_->offers().end(), [&](auto& o) { return qt(o.component.name) == component_; });
    report_->setVisible(offer != c_->offers().end() && reportedToUs(offer->component));
    window_ = c_->settingsOpen(component_);
    if (window_) {
        if (const auto s = sessions_.find(component_); s != sessions_.end()) close(s);
        view_->clear();
        return say("These settings are open in a window of their own.");
    }
    hideDescribed();
    open_->show();
    if (offer == c_->offers().end() || c_->turnedOff(offer->component)) return say("");
    if (const auto i = sessions_.find(component_); i != sessions_.end() && !i->second->of(*offer)) close(i);
    if (offer->describedPage(page_)) return presentDescribed(*offer);
    auto& s = sessions_[component_];
    if (!s) {
        s = start(*offer);
        s->work = std::make_shared<QThreadPool>();
        s->work->setMaxThreadCount(1);
        const std::weak_ptr<Session> weak = s;
        const auto ours = [this, weak] { const auto s = weak.lock(); return s && s == current(); }; // a session is gone before we are
        bridge::PageCallbacks calls;
        calls.picture = [this, ours](const bridge::PagePicture& p) { if (ours() && p.page == page_) { view_->draw(p); if (!text_->isHidden()) { say(""); resized_.start(); } } }; // only now it has its room
        calls.choices = [this, ours](const bridge::PageChoices& c) { if (ours() && c.page == page_ && isVisible()) view_->choose(c); };
        calls.menu = [this, ours](const bridge::PageMenu& m) {
            if (!ours()) return;
            if (m.page == page_) return view_->choose(m);
            PageInput none;
            none.kind = PageInput::Choose;
            none.code = -1;
            send(none);
        };
        calls.copied = [ours](const std::string& text) { if (ours()) QGuiApplication::clipboard()->setText(qt(text)); };
        c_->openPages(offer->component, std::move(calls), [this, c = c_, weak](Controller::HostRef host, const QString& problem) {
            const auto s = weak.lock();
            if (!s) { if (host) c->closePages(std::move(host), nullptr, false); return; }
            s->host = std::move(host);
            s->problem = problem;
            if (isVisible()) present();
        });
    }
    if (!s->problem.isEmpty()) {
        view_->clear();
        say("This page cannot be shown here: " + s->problem);
        again_->show();
        return;
    }
    if (!s->host) return say(components::usesWindows() ? "Starting Wine..." : "Starting...");
    s->work->start([c = c_, page = page_, size = area_->maximumViewportSize(), host = s->host, weak = std::weak_ptr(s), self = QPointer(this)] {
        try { host->showPage(page, uint32_t(std::max(size.width(), 1)), uint32_t(std::max(size.height(), 1))); }
        catch (const std::exception& e) {
            QMetaObject::invokeMethod(c, [weak, self, problem = qt(e.what())] {
                const auto s = weak.lock();
                if (!s || !self) return;
                s->problem = problem;
                if (self->isVisible()) self->present();
            });
        }
    });
}

void ComponentPage::hideDescribed(const QWidget* but) {
    for (auto& [name, s] : sessions_) if (s) for (auto& [n, p] : s->pages) if (p && p != but) p->hide();
}

void ComponentPage::presentDescribed(const components::Offer& offer) {
    open_->hide();
    auto& s = sessions_[component_];
    if (!s) {
        s = start(offer);
        c_->openDescribed(offer.component, true, [this, c = c_, weak = std::weak_ptr(s)](Controller::HostRef host, DescribedLink* link, const QString& problem) {
            const auto s = weak.lock();
            if (!s) { if (host) c->closePages(std::move(host), nullptr, false); return; }
            s->host = std::move(host);
            s->link = link;
            s->problem = s->host && !link ? "its worker ended" : problem;
            if (isVisible()) present();
        });
    }
    if (s->host && !s->link && s->problem.isEmpty()) s->problem = "its worker ended";
    if (!s->problem.isEmpty()) {
        say("This page cannot be shown here: " + s->problem);
        again_->show();
        return;
    }
    if (!s->host) return say("...");
    auto& page = s->pages[page_];
    if (!page) {
        page = new DescribedPage(s->link->open(offer.describedPage(page_)->id));
        static_cast<QVBoxLayout*>(layout())->insertWidget(1, page, 1);
        connect(page, &DescribedPage::againWanted, this, [this, weak = std::weak_ptr(s)] {
            for (auto i = sessions_.begin(); i != sessions_.end(); ++i) if (i->second == weak.lock()) { close(i); break; }
            present();
        });
        // Some buttons save by themselves, such as one that tests a connection. After that nothing is changed any more, but others have to hear of it
        connect(page, &DescribedPage::changedChanged, this, [weak = std::weak_ptr(s), n = page_](bool changed) { if (const auto s = weak.lock(); s && changed) s->touched.insert(n); });
    }
    for (QWidget* w : std::initializer_list<QWidget*>{text_, area_, again_}) w->hide();
    page->show();
}

void ComponentPage::apply() {
    for (auto& [name, s] : sessions_) {
        if (!s->host || !s->host->alive()) continue;
        const auto offer = std::find_if(c_->offers().begin(), c_->offers().end(), [&, &name = name](auto& o) { return qt(o.component.name) == name; });
        if (offer == c_->offers().end()) continue;
        if (s->link) { // told once, when all of its pages are done
            struct Done { int left = 0; bool changed = false; QStringList problems; };
            const auto done = std::make_shared<Done>();
            std::vector<DescribedPage*> pages;
            for (auto& [n, p] : s->pages) if (p && (p->changed() || s->touched.count(n))) pages.push_back(p);
            s->touched.clear();
            done->left = int(pages.size());
            s->applied |= !pages.empty();
            for (auto* p : pages)
                p->apply([c = c_, path = offer->component.path, done](const QString& problem) {
                    if (problem.isEmpty()) done->changed = true; else done->problems.append(problem);
                    if (!--done->left) c->settingsApplied(path, done->changed, done->problems.join('\n'));
                }, true);
            continue;
        }
        if (!s->work) continue; // its link has gone, and its pages with it
        s->applied = true;
        s->work->start([c = c_, host = s->host, path = offer->component.path] {
            bool changed = false;
            QString problem;
            try { changed = host->applyPages(); }
            catch (const std::exception& e) { problem = qt(e.what()); }
            QMetaObject::invokeMethod(c, [c, path, changed, problem] { c->settingsApplied(path, changed, problem); });
        });
    }
}

} // namespace lv::ui
