#include "tray.h"
#include "audio/source.h"
#include "dialogs.h"
#include "file_dialogs.h"
#include "main_window.h"
#include "playlist_view.h"

#include <QEvent>

namespace lv::ui {

bool Tray::available() { return QSystemTrayIcon::isSystemTrayAvailable(); }

Tray::Tray(Controller* controller, MainWindow* window) : QObject(window), c_(controller), window_(window) {
    window_action_ = menu_.addAction("Hide window", window_, &MainWindow::showOrHide);
    menu_.addSeparator();
    now_ = menu_.addMenu("");
    line_ = menu_.addSeparator();
    menu_.addAction("Stop", c_, &Controller::stop);
    play_ = menu_.addAction("Play", c_, &Controller::playOrPause);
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
    for (auto changed : {&Controller::trackChanged, &Controller::songChanged, &Controller::stateChanged}) connect(c_, changed, this, &Tray::showTrack);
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
    play_->setText(c_->state() == Controller::State::Playing ? "Pause" : "Play");
    const bool any = c_->track() && c_->state() != Controller::State::Stopped;
    if (any) { // short, as the longest line makes the whole menu as wide
        const QFontMetrics m(menu_.font());
        now_->setTitle(m.elidedText("Now Playing: " + qt(name(*c_->track(), c_->extra())), Qt::ElideRight, m.averageCharWidth() * 45).replace("&", "&&"));
    }
    now_->menuAction()->setVisible(any);
    line_->setVisible(any);
    fillNow();
}

void Tray::fillNow() {
    const core::TrackRef t = c_->state() == Controller::State::Stopped ? nullptr : c_->track();
    QVariantList presets;
    for (const char* key : {"converter/last", "converter/presets", "file_operations/copy_presets", "file_operations/move_presets", "file_operations/rename_presets"}) presets.append(c_->settings().value(key));
    if (t == filledFor_ && presets == presets_) return;
    filledFor_ = t;
    presets_ = presets;
    // Later, as one of them may be what was just clicked
    for (auto* a : now_->actions()) { now_->removeAction(a); if (!a->menu()) a->deleteLater(); }
    for (auto* m : now_->findChildren<QMenu*>(Qt::FindDirectChildrenOnly)) m->deleteLater();
    if (!t) return;

    const Tracks tracks{t};
    const bool local = !audio::isAddress(t->path);
    now_->addAction("Add to playback queue", c_, [this, t] {
        const auto p = c_->lists().playing();
        if (c_->track() != t || !c_->lists().enqueue(p.list, p.index)) c_->lists().enqueue(t);
        c_->edited();
    });
    now_->addAction("Play", c_, [this] { // from its beginning
        const auto p = c_->lists().playing();
        if (const auto* list = c_->lists().find(p.list); list && p.index < list->items.size()) c_->playItem(p.list, p.index);
        else c_->play();
    });
    now_->addAction("Open containing folder", c_, [t] { openFolderOf(*t); })->setEnabled(local);
    const auto more = [&](const QString& name, auto add) {
        QMenu* m = now_->addMenu(name);
        add(m, c_, tracks, window_);
        m->setEnabled(local);
    };
    more("Tagging", addTaggingActions);
    more("File operations", addFileActions);
    more("Convert", addConvertActions);
    more("ReplayGain", addGainActions);
    now_->addSeparator();
    now_->addAction("Properties", c_, [this, tracks] { (new PropertiesDialog(c_, tracks, window_))->show(); });
}

} // namespace lv::ui
