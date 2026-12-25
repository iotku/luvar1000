#include "awake.h"
#include "look.h"
#include "main_window.h"
#include "mpris.h"
#include "notifications.h"
#include "places.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QSocketNotifier>

#include <csignal>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

using namespace lv;

// The end of the session, or Ctrl+C: leaves as by the menu, so that everything is saved
static int g_signals[2];
static void leaveOnSignals(QObject* parent) {
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, g_signals)) return;
    auto* n = new QSocketNotifier(g_signals[1], QSocketNotifier::Read, parent);
    QObject::connect(n, &QSocketNotifier::activated, parent, [n] { n->setEnabled(false); QCoreApplication::exit(); });
    struct sigaction a{};
    a.sa_handler = [](int) { const char c = 0; [[maybe_unused]] const auto n = write(g_signals[0], &c, 1); };
    a.sa_flags = SA_RESTART | int(SA_RESETHAND); // a second one ends it at once
    for (int s : {SIGTERM, SIGINT, SIGHUP}) {
        struct sigaction before{};
        if (!sigaction(s, nullptr, &before) && before.sa_handler != SIG_IGN) sigaction(s, &a, nullptr); // as under nohup
    }
}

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
        leaveOnSignals(&app);
        QObject::connect(&window, &ui::MainWindow::finished, &app, [] { QCoreApplication::exit(); }, Qt::QueuedConnection);
        window.show();
        new ui::Mpris(&controller, &window); // which owns it
        new ui::Notifications(&controller, &window);
        new ui::Awake(&controller, &window);
        if (!controller.settings().contains("layout")) window.showQuickSetup(); // the first start
        if (controller.automatic() && !controller.library().folders().empty()) controller.rescan();
        if (!files.isEmpty()) controller.addFiles(files, controller.active(), SIZE_MAX);
        controller.resume();
        return QApplication::exec();
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, APP_NAME, ui::qt(e.what()));
        return 1;
    }
}
