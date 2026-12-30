#include "on_top.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QWidget>
#include <QWindow>

namespace lv::ui {

namespace {
QString name() { return QString(APP_NAME "-on-top-%1").arg(QCoreApplication::applicationPid()); }
QDBusMessage message(const char* method, const QVariantList& arguments = {}) {
    auto m = QDBusMessage::createMethodCall("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", method);
    m.setArguments(arguments);
    return m;
}
void ask(QObject* parent, const QDBusMessage& m, const std::function<void(const QDBusMessage&)>& then) {
    auto* w = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(m, 3000), parent);
    QObject::connect(w, &QDBusPendingCallWatcher::finished, parent, [w, then] { w->deleteLater(); then(w->reply()); });
}
bool isFlatpak() { return QFileInfo::exists("/.flatpak-info"); }
} // namespace

KWinOnTop::KWinOnTop(QObject* parent, bool sandboxed) : QObject(parent), sandboxed_(sandboxed) {}

// For Plasma 5 and 6, which name some things differently. Dialogs stay above the window that they belong to by themselves.
QString KWinOnTop::script(bool on) const {
    const QString ours = sandboxed_ ? QString("String(w.desktopFileName) === '%1'").arg(QGuiApplication::desktopFileName()) : QString("w.pid === %1").arg(QCoreApplication::applicationPid());
    QString s = QString(R"(function set(w) { if (w && %1 && w.normalWindow && !w.transient) w.keepAbove = %2; }
(workspace.windowList ? workspace.windowList() : workspace.clientList()).forEach(set);
)").arg(ours, QString(on ? "true" : "false"));
    if (!on) return s;
    // Those of components, which belong to Wine, are kept above others as well while we are used (worker/screens.cpp). So KWin
    // would leave them behind us, as they are new or as we are clicked. Plasma 5 cannot raise a window from here.
    return s + QString(R"((workspace.windowAdded || workspace.clientAdded).connect(set);
if (workspace.raiseWindow) {
    const isOurs = w => %1, isTheirs = w => String(w.resourceClass).startsWith("luvar-worker");
    const lift = () => {
        const all = workspace.stackingOrder; // from the bottom
        if (!workspace.activeWindow || !isOurs(workspace.activeWindow)) return;
        const last = all.reduce((found, w, i) => isOurs(w) && (w.normalWindow || w.dialog) && !w.popupWindow ? i : found, -1);
        all.filter((w, i) => i < last && isTheirs(w) && w.keepAbove && !w.minimized).forEach(w => workspace.raiseWindow(w));
    };
    const soon = new QTimer(); // once KWin is done with what it does
    soon.singleShot = true;
    soon.interval = 20;
    soon.timeout.connect(lift);
    const start = () => soon.start();
    const follow = w => {
        if (isTheirs(w)) w.keepAboveChanged.connect(start);
        if (isTheirs(w) || isOurs(w)) { w.stackingOrderChanged.connect(start); start(); }
    };
    workspace.windowList().forEach(follow);
    workspace.windowAdded.connect(follow);
    workspace.windowActivated.connect(start);
}
)").arg(ours);
}

KWinOnTop::~KWinOnTop() { if (on_) QDBusConnection::sessionBus().call(message("unloadScript", {name()}), QDBus::Block, 500); }

void KWinOnTop::set(bool on, Done done) {
    if (on == on_) return done(true);
    // First without what ran before
    ask(this, message("unloadScript", {name()}), [this, on, done](const QDBusMessage& r) { r.type() == QDBusMessage::ReplyMessage ? run(on, done) : done(false); });
}
void KWinOnTop::run(bool on, const Done& done) {
    if (!folder_) { // not in /tmp, as that of a Flatpak is its own, and KWin has to find the file
        const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        QDir().mkpath(cache);
        folder_ = std::make_unique<QTemporaryDir>(cache + "/on-top-XXXXXX");
    }
    const QString path = folder_->filePath(on ? "on.js" : "off.js");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(script(on).toUtf8()) < 0) return done(false);
    f.close();
    ask(this, message("loadScript", {path, name()}), [this, on, done](const QDBusMessage& r) {
        if (r.type() != QDBusMessage::ReplyMessage || r.arguments().value(0, -1).toInt() < 0) return done(false);
        ask(this, message("start"), [this, on, done](const QDBusMessage& r) {
            if (r.type() != QDBusMessage::ReplyMessage) return done(false);
            on_ = on;
            done(true);
        });
    });
}

OnTop::OnTop(QWidget* window) : QObject(window), window_(window), kwin_(this, isFlatpak()) {}
QString OnTop::permission(bool flatpak, const QString& desktop) {
    if (!flatpak || !desktop.split(':').contains("KDE", Qt::CaseInsensitive)) return {};
    return "flatpak override --user --talk-name=org.kde.KWin " + QGuiApplication::desktopFileName();
}
QString OnTop::permission() { return permission(isFlatpak(), qEnvironmentVariable("XDG_CURRENT_DESKTOP")); }
void OnTop::set(bool on, KWinOnTop::Done done) {
    if (QGuiApplication::platformName().startsWith("wayland")) return kwin_.set(on, std::move(done));
    window_->windowHandle()->setFlag(Qt::WindowStaysOnTopHint, on);
    done(true);
}

} // namespace lv::ui
