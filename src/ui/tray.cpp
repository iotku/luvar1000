#include "tray.h"
#include "context_menu.h"
#include "dialogs.h"
#include "file_dialogs.h"
#include "library_actions.h"
#include "main_window.h"
#include "playlist_view.h"

#include <QActionGroup>
#include <QEvent>

namespace lv::ui {

bool Tray::available() { return QSystemTrayIcon::isSystemTrayAvailable(); }

Tray::Tray(Controller* controller, MainWindow* window) : QObject(window), c_(controller), window_(window) {
    window_action_ = menu_.addAction("Hide window", window_, &MainWindow::showOrHide);
    menu_.addSeparator();
    now_ = menu_.addMenu("");
    line_ = menu_.addSeparator();
    stop_ = menu_.addAction("Stop", c_, [this] { c_->stop(); showTrack(); });
    pause_ = menu_.addAction("Pause", c_, [this] { if (c_->state() != Controller::State::Stopped) c_->playOrPause(); showTrack(); });
    play_ = menu_.addAction("Play", c_, [this] { c_->play(); showTrack(); });
    // One of them is always on. As a group, a click on that one leaves its mark, also in Plasma's own copy of the menu
    auto* group = new QActionGroup(this);
    for (auto* a : {stop_, pause_, play_}) {
        a->setCheckable(true);
        group->addAction(a);
    }
    menu_.addAction("Previous", c_, [this] { c_->previous(); });
    menu_.addAction("Next", c_, [this] { c_->next(); });
    menu_.addAction("Random", c_, [this] { c_->playRandom(); });
    menu_.addSeparator();
    menu_.addAction("Preferences", window_, [this] { window_->showPreferences(); });
    menu_.addSeparator();
    menu_.addAction("Exit", window_, &MainWindow::quit);

    connect(&menu_, &QMenu::aboutToShow, this, &Tray::fillNow);
    icon_.setContextMenu(&menu_);
    connect(&icon_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason why) {
        if (why == QSystemTrayIcon::Trigger) window_->showOrHide();
        if (why == QSystemTrayIcon::MiddleClick) c_->playOrPause();
    });
    for (auto changed : {&Controller::trackChanged, &Controller::songChanged, &Controller::tagsChanged, &Controller::stateChanged}) connect(c_, changed, this, &Tray::showTrack);
    connect(c_, &Controller::styleChanged, this, &Tray::showIcon);
    window_->installEventFilter(this);
    showTrack();
    showIcon();
}

bool Tray::eventFilter(QObject* watched, QEvent* event) {
    if (watched == window_ && (event->type() == QEvent::Show || event->type() == QEvent::Hide)) QMetaObject::invokeMethod(this, &Tray::showIcon, Qt::QueuedConnection);
    return QObject::eventFilter(watched, event);
}
void Tray::showIcon() {
    const bool hidden = !window_->isVisible() && window_->wasShown() && !window_->leaves();
    window_action_->setText(hidden ? "Show window" : "Hide window");
    const QPixmap own(c_->settings().value("tray_icon").toString());
    icon_.setIcon(own.isNull() ? window_->windowIcon() : QIcon(own));
    icon_.setVisible(always(c_->settings()) || hidden);
}

void Tray::showTrack() {
    static const core::TitleFormat name("[%artist% - ]%title%");
    QString text = APP_NAME;
    if (c_->track()) text = qt(name(*c_->track(), c_->extra())) + (c_->state() == Controller::State::Paused ? " (paused)" : "");
    if (icon_.toolTip() != text) icon_.setToolTip(text);
    // The marks say what goes on now
    play_->setChecked(c_->state() == Controller::State::Playing);
    pause_->setChecked(c_->state() == Controller::State::Paused);
    stop_->setChecked(c_->state() == Controller::State::Stopped);
    const bool any = c_->track() && c_->state() != Controller::State::Stopped;
    if (any) { // short, as the longest line makes the whole menu as wide
        const QFontMetrics m(menu_.font());
        // Plasma draws this menu itself, and puts the arrow over the end of the longest line (see menus.h)
        const QChar space(0x00A0);
        const QString room(std::max(2, 8 / std::max(1, m.horizontalAdvance(space))), space);
        now_->setTitle(m.elidedText("Now Playing: " + qt(name(*c_->track(), c_->extra())), Qt::ElideRight, m.averageCharWidth() * 45).replace("&", "&&") + room);
    }
    now_->menuAction()->setVisible(any);
    line_->setVisible(any);
    fillNow();
}

void Tray::fillNow() {
    const core::TrackRef t = c_->state() == Controller::State::Stopped ? nullptr : c_->track();
    QVariantList presets;
    for (const char* key : {"converter/last", "converter/presets", "file_operations/copy_presets", "file_operations/move_presets", "file_operations/rename_presets", "context_menu"}) presets.append(c_->settings().value(key));
    const auto isIt = [at = c_->lists().playing(), t](const core::Playlists::Queued& q) { return q.item ? q.list == at.list && q.item == at.item : q.track == t; };
    const auto& queue = c_->lists().queue();
    const bool queued = t && std::any_of(queue.begin(), queue.end(), isIt);
    presets.append(queued);
    presets.append(!queue.empty());
    if (t == filledFor_ && presets == presets_) return;
    filledFor_ = t;
    presets_ = presets;
    // Later, as one of them may be what was just clicked
    for (auto* a : now_->actions()) { now_->removeAction(a); if (!a->menu()) a->deleteLater(); }
    for (auto* m : now_->findChildren<QMenu*>(Qt::FindDirectChildrenOnly)) m->deleteLater();
    if (!t) return;

    const Tracks tracks{t};
    ContextActions actions;
    actions.enqueue = [this, t] {
        const auto p = c_->lists().playing();
        if (c_->track() != t || !c_->lists().enqueue(p.list, p.index)) c_->lists().enqueue(t);
        c_->edited();
    };
    if (queued) actions.unqueue = [this, isIt] {
        for (size_t i = c_->lists().queue().size(); i-- > 0;) if (isIt(c_->lists().queue()[i])) c_->lists().unqueue(i);
        c_->edited();
    };
    actions.play = [this] { // from its beginning
        const auto p = c_->lists().playing();
        if (const auto* list = c_->lists().find(p.list); list && p.index < list->items.size()) c_->playItem(p.list, p.index);
        else c_->play();
    };
    actions.send = [this, tracks] { sendToNew(c_, tracks, "New playlist"); };
    actions.properties = [this, tracks] { (new PropertiesDialog(c_, tracks, window_))->show(); };
    fillContextMenu(now_, c_, tracks, actions, window_);
}

} // namespace lv::ui
