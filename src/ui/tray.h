// The icon in the notification area ("system tray") of desktops that have one.
#pragma once
#include "controller.h"

#include <QMenu>
#include <QSystemTrayIcon>

namespace lv::ui {

class MainWindow;

class Tray : public QObject {
    Q_OBJECT

public:
    Tray(Controller* controller, MainWindow* window);
    static bool available(); // whether the desktop has such an area now
    static bool wanted(QSettings& settings) { return settings.value("tray", true).toBool(); }
    static bool wantedOnClose(QSettings& settings) { return wanted(settings) && settings.value("close_to_tray", false).toBool(); }
    bool staysOnClose() const; // whether closing the window should leave the player here: only if one can get back to it
    QMenu* menu() { return &menu_; }
    QSystemTrayIcon* icon() { return &icon_; }

private:
    void showTrack();
    Controller* c_;
    MainWindow* window_;
    QMenu menu_;
    QSystemTrayIcon icon_;
    QAction* window_action_;
};

} // namespace lv::ui
