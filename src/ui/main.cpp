#include "awake.h"
#include "look.h"
#include "main_window.h"
#include "mpris.h"
#include "notifications.h"
#include "places.h"
#include "remote.h"

#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QSocketNotifier>
#include <QTimer>

#include <csignal>
#include <cstdio>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

using namespace lv;

// The end of the session, or Ctrl+C: leaves as by the menu, so that everything is saved
static int g_signals[2];
static void leaveOnSignals(ui::MainWindow* window) {
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, g_signals)) return;
    auto* n = new QSocketNotifier(g_signals[1], QSocketNotifier::Read, window);
    QObject::connect(n, &QSocketNotifier::activated, window, [n, window] { n->setEnabled(false); window->quit(); });
    struct sigaction a{};
    a.sa_handler = [](int) { const char c = 0; [[maybe_unused]] const auto n = write(g_signals[0], &c, 1); };
    a.sa_flags = SA_RESTART | int(SA_RESETHAND); // a second one ends it at once
    for (int s : {SIGTERM, SIGINT, SIGHUP}) {
        struct sigaction before{};
        if (!sigaction(s, nullptr, &before) && before.sa_handler != SIG_IGN) sigaction(s, &a, nullptr); // as under nohup
    }
}

static int say(const ui::Answer& a) {
    if (!a.text.isEmpty()) std::fprintf(a.failed ? stderr : stdout, "%s\n", a.text.toUtf8().constData());
    std::fflush(stdout);
    return a.failed;
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc && std::string_view(argv[i]) != "--"; ++i) { // these need no display
        if (std::string_view(argv[i]) == "--help") return std::fputs(ui::commandLineHelp(), stdout), 0;
        if (std::string_view(argv[i]) == "--version") return std::puts(APP_NAME " " APP_VERSION), 0;
    }
    ui::useDesktopFileDialog();
    const QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN"); // before Qt takes it
    QApplication app(argc, argv);
    QApplication::setApplicationName(APP_NAME);
    QApplication::setDesktopFileName(APP_ID); // its icon and menu entry
    QApplication::setQuitOnLastWindowClosed(false); // it may go on in the notification area
    ui::Request request;
    try { request = ui::readRequest(QApplication::arguments().mid(1)); }
    catch (const std::exception& e) { return std::fprintf(stderr, "%s\n", e.what()), 2; }
    if (!request.plain()) {
        if (const auto answer = ui::askElsewhere(request, token)) return say(*answer);
        if (request.orders.contains("quit")) return 0;
    } else if (ui::startElsewhere(request.files, token)) {
        std::puts(APP_NAME " is running already.");
        return 0;
    }
    try {
        ui::Controller controller(library::Library::defaultPath(), library::PlaylistStore::defaultPath(),
                                  new QSettings(QSettings::IniFormat, QSettings::UserScope, APP_NAME, APP_NAME));
        ui::applyLook(ui::loadLook(controller.settings()));
        ui::MainWindow window(&controller);
        leaveOnSignals(&window);
        QObject::connect(&window, &ui::MainWindow::finished, &app, [] { QCoreApplication::exit(); }, Qt::QueuedConnection);
        window.show();
        new ui::Mpris(&controller, &window); // which owns it
        new ui::Notifications(&controller, &window);
        new ui::Awake(&controller, &window);
        if (!controller.settings().contains("layout")) window.showQuickSetup(); // the first start
        if (controller.automatic() && !controller.library().folders().empty()) controller.rescan();
        if (!request.plain()) {
            controller.resume();
            QTimer::singleShot(0, &window, [&] { say(ui::carryOut(request, &controller, &window)); });
        } else if (!controller.openFromOutside(request.files)) controller.resume();
        return QApplication::exec();
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, APP_NAME, ui::qt(e.what()));
        return 1;
    }
}
