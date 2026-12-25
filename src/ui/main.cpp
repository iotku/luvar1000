#include "look.h"
#include "main_window.h"
#include "mpris.h"
#include "notifications.h"
#include "places.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>

#include <cstdio>

using namespace lv;

int main(int argc, char** argv) {
    ui::useDesktopFileDialog();
    const QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN"); // before Qt takes it
    QApplication app(argc, argv);
    QApplication::setApplicationName(APP_NAME);
    QApplication::setDesktopFileName(APP_ID); // its icon and menu entry
    QApplication::setQuitOnLastWindowClosed(false); // it may go on in the notification area
    QStringList files;
    for (auto& a : QApplication::arguments().mid(1)) files.append(a.contains("://") ? a : QFileInfo(a).absoluteFilePath());
    if (ui::startElsewhere(files, token)) {
        std::puts(APP_NAME " is running already, and was brought to the front.");
        return 0;
    }
    try {
        ui::Controller controller(library::Library::defaultPath(), library::PlaylistStore::defaultPath(),
                                  new QSettings(QSettings::IniFormat, QSettings::UserScope, APP_NAME, APP_NAME));
        ui::applyLook(ui::loadLook(controller.settings()));
        ui::MainWindow window(&controller);
        QObject::connect(&window, &ui::MainWindow::finished, &app, [] { QCoreApplication::exit(); }, Qt::QueuedConnection);
        window.show();
        new ui::Mpris(&controller, &window); // which owns it
        new ui::Notifications(&controller, &window);
        if (!controller.settings().contains("layout")) window.showQuickSetup(); // the first start
        if (controller.automatic() && !controller.library().folders().empty()) controller.rescan();
        if (!files.isEmpty()) controller.addFiles(files, controller.active(), SIZE_MAX);
        return QApplication::exec();
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, APP_NAME, ui::qt(e.what()));
        return 1;
    }
}
