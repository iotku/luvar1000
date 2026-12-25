#include "dialogs.h"
#include "main_window.h"
#include "mpris.h"
#include "places.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>

using namespace lv;

int main(int argc, char** argv) {
    ui::useDesktopFileDialog();
    QApplication app(argc, argv);
    QApplication::setApplicationName(APP_NAME);
    QApplication::setDesktopFileName(APP_ID); // its icon and menu entry
    try {
        ui::Controller controller(library::Library::defaultPath(), library::PlaylistStore::defaultPath(),
                                  new QSettings(QSettings::IniFormat, QSettings::UserScope, APP_NAME, APP_NAME));
        ui::applyColours(controller.settings().value("colours").toString());
        ui::MainWindow window(&controller);
        window.show();
        new ui::Mpris(&controller, &window); // which owns it
        if (!controller.settings().contains("layout")) window.showQuickSetup(); // the first start
        if (controller.automatic() && !controller.library().folders().empty()) controller.rescan();
        QStringList files;
        for (auto& a : QApplication::arguments().mid(1)) files.append(a.contains("://") ? a : QFileInfo(a).absoluteFilePath());
        if (!files.isEmpty()) controller.addFiles(files, controller.active(), SIZE_MAX);
        return QApplication::exec();
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, APP_NAME, ui::qt(e.what()));
        return 1;
    }
}
