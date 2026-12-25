#include "on_top.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFile>
#include <QGuiApplication>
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
} // namespace

// For Plasma 5 and 6, which name some things differently. Dialogs stay above the window that they belong to by themselves.
QString KWinOnTop::script(qint64 pid, bool on) {
    QString s = QString(R"(function set(w) { if (w && w.pid === %1 && w.normalWindow && !w.transient) w.keepAbove = %2; }
(workspace.windowList ? workspace.windowList() : workspace.clientList()).forEach(set);
)").arg(pid).arg(on ? "true" : "false");
    if (on) s += "(workspace.windowAdded || workspace.clientAdded).connect(set);\n";
    return s;
}

KWinOnTop::~KWinOnTop() { if (on_) QDBusConnection::sessionBus().call(message("unloadScript", {name()}), QDBus::Block, 500); }

void KWinOnTop::set(bool on, Done done) {
    if (on == on_) return done(true);
    // First without what ran before
    ask(this, message("unloadScript", {name()}), [this, on, done](const QDBusMessage& r) { r.type() == QDBusMessage::ReplyMessage ? run(on, done) : done(false); });
}
void KWinOnTop::run(bool on, const Done& done) {
    if (!folder_) folder_ = std::make_unique<QTemporaryDir>();
    const QString path = folder_->filePath(on ? "on.js" : "off.js");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(script(QCoreApplication::applicationPid(), on).toUtf8()) < 0) return done(false);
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

OnTop::OnTop(QWidget* window) : QObject(window), window_(window), kwin_(this) {}
void OnTop::set(bool on, KWinOnTop::Done done) {
    if (QGuiApplication::platformName().startsWith("wayland")) return kwin_.set(on, std::move(done));
    window_->windowHandle()->setFlag(Qt::WindowStaysOnTopHint, on);
    done(true);
}

} // namespace lv::ui
