#include "tray.h"
#include "main_window.h"

#include <QEvent>
#include <QGuiApplication>

namespace lv::ui {

bool Tray::available() { return QSystemTrayIcon::isSystemTrayAvailable(); }

Tray::Tray(Controller* controller, MainWindow* window) : QObject(window), c_(controller), window_(window) {
    window_action_ = menu_.addAction("Hide window", window_, &MainWindow::showOrHide);
    menu_.addSeparator();
    stop_ = menu_.addAction("Stop", c_, [this] { c_->stop(); showTrack(); }); // a click has turned the mark over
    stop_->setCheckable(true);
    play_ = menu_.addAction("Play", c_, &Controller::playOrPause);
    menu_.addAction("Previous", c_, [this] { c_->previous(); });
    menu_.addAction("Next", c_, [this] { c_->next(); });
    menu_.addAction("Random", c_, [this] { c_->playRandom(); });
    menu_.addSeparator();
    menu_.addAction("Preferences", window_, [this] { window_->showPreferences(); });
    menu_.addSeparator();
    menu_.addAction("Exit", window_, &MainWindow::quit);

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
    icon_.setIcon(own.isNull() ? QIcon::fromTheme(QGuiApplication::desktopFileName(), window_->windowIcon()) : QIcon(own));
    icon_.setVisible(always(c_->settings()) || hidden);
}

void Tray::showTrack() {
    static const core::TitleFormat name("[%artist% - ]%title%");
    QString text = APP_NAME;
    if (c_->track()) text = qt(name(*c_->track(), c_->extra())) + (c_->state() == Controller::State::Paused ? " (paused)" : "");
    if (icon_.toolTip() != text) icon_.setToolTip(text);
    play_->setText(c_->state() == Controller::State::Playing ? "Pause" : "Play");
    stop_->setChecked(c_->state() == Controller::State::Stopped);
}

} // namespace lv::ui
