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
    static bool always(QSettings& settings) { return settings.value("tray", true).toBool(); } // else only while the window is hidden
    // What hides the window: "close", "minimize" or nothing
    static QString hiding(QSettings& settings) { return settings.value("hide_on", always(settings) && settings.value("close_to_tray", false).toBool() ? "close" : "").toString(); }
    bool hidesOn(const QString& what) const { return hiding(c_->settings()) == what && available(); } // only if one can get back to it
    QMenu* menu() { return &menu_; }
    QSystemTrayIcon* icon() { return &icon_; }
    void showIcon(); // as the settings and the window are now

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // of the window

private:
    void showTrack();
    void fillNow(); // what can be done with the playing track, if that or the presets changed
    Controller* c_;
    MainWindow* window_;
    QMenu menu_;
    QMenu* now_;
    core::TrackRef filledFor_;
    QVariantList presets_; // that are in it
    QSystemTrayIcon icon_;
    QAction *window_action_, *stop_, *pause_, *play_, *line_; // line_: below now_
};

} // namespace lv::ui
