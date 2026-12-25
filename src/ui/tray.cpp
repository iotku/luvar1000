#include "tray.h"
#include "main_window.h"

#include <QGuiApplication>

namespace lv::ui {

bool Tray::available() { return QSystemTrayIcon::isSystemTrayAvailable(); }
bool Tray::staysOnClose() const { return wantedOnClose(c_->settings()) && icon_.isVisible() && available(); }

Tray::Tray(Controller* controller, MainWindow* window) : QObject(window), c_(controller), window_(window) {
    using State = Controller::State;
    window_action_ = menu_.addAction("", window_, &MainWindow::showOrHide);
    connect(&menu_, &QMenu::aboutToShow, this, [this] { window_action_->setText(window_->isVisible() ? "Hide window" : "Show window"); });
    window_action_->setText("Show or hide window"); // some desktops do not say when they show the menu
    menu_.addSeparator();
    menu_.addAction("Stop", c_, [this] { c_->stop(); });
    menu_.addAction("Pause", c_, [this] { if (c_->state() != State::Stopped) c_->playOrPause(); });
    menu_.addAction("Play", c_, [this] { c_->play(); });
    menu_.addAction("Previous", c_, [this] { c_->previous(); });
    menu_.addAction("Next", c_, [this] { c_->next(); });
    menu_.addAction("Random", c_, [this] { c_->playRandom(); });
    menu_.addSeparator();
    menu_.addAction("Preferences", window_, [this] { window_->showPreferences(); });
    menu_.addAction("Exit", window_, &MainWindow::quit);

    icon_.setIcon(QIcon::fromTheme(QGuiApplication::desktopFileName(), window_->windowIcon()));
    icon_.setContextMenu(&menu_);
    connect(&icon_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason why) {
        if (why == QSystemTrayIcon::Trigger) window_->showOrHide();
        if (why == QSystemTrayIcon::MiddleClick) c_->playOrPause();
    });
    for (auto changed : {&Controller::trackChanged, &Controller::songChanged, &Controller::stateChanged}) connect(c_, changed, this, &Tray::showTrack);
    const auto apply = [this] { icon_.setVisible(wanted(c_->settings())); };
    connect(c_, &Controller::styleChanged, this, apply);
    showTrack();
    apply();
}

void Tray::showTrack() {
    static const core::TitleFormat name("[%artist% - ]%title%");
    QString text = APP_NAME;
    if (c_->track()) text = qt(name(*c_->track(), c_->extra())) + (c_->state() == Controller::State::Paused ? " (paused)" : "");
    if (icon_.toolTip() != text) icon_.setToolTip(text);
}

} // namespace lv::ui
