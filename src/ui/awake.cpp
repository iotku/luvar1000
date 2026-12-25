#include "awake.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>

namespace lv::ui {

namespace {
constexpr char kReason[] = "Playing music";
constexpr uint kIdle = 8; // of the portal: neither the screen nor the session goes idle

QDBusMessage saver(const char* method, const QVariantList& arguments) {
    auto m = QDBusMessage::createMethodCall("org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver", method);
    m.setArguments(arguments);
    return m;
}
} // namespace

Awake::Awake(Controller* controller, QObject* parent) : QObject(parent), c_(controller) {
    connect(c_, &Controller::stateChanged, this, &Awake::look);
    connect(c_, &Controller::optionsChanged, this, [this] { refused_ = false; look(); });
    look();
}
Awake::~Awake() { release(); }

void Awake::look() {
    wanted_ = c_->state() == Controller::State::Playing && c_->settings().value("keep_awake", false).toBool();
    if (busy_) return; // answered() looks again
    const bool has = cookie_ || !request_.isEmpty();
    if (wanted_ && !has && !refused_) ask();
    if (!wanted_ && has) release();
}
void Awake::ask() {
    busy_ = true;
    auto* w = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(saver("Inhibit", {APP_NAME, kReason}), 5000), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
        w->deleteLater();
        const auto r = w->reply();
        if (r.type() != QDBusMessage::ReplyMessage || r.arguments().value(0).typeId() != QMetaType::UInt) return askPortal();
        cookie_ = r.arguments()[0].toUInt();
        answered(true);
    });
}
void Awake::askPortal() {
    auto m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Inhibit", "Inhibit");
    m.setArguments({"", kIdle, QVariantMap{{"reason", kReason}}});
    auto* w = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(m, 5000), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
        w->deleteLater();
        const auto r = w->reply();
        if (r.type() == QDBusMessage::ReplyMessage) request_ = r.arguments().value(0).value<QDBusObjectPath>().path();
        answered(!request_.isEmpty());
    });
}
void Awake::answered(bool worked) {
    busy_ = false;
    refused_ = !worked;
    c_->log(worked ? "The screen stays on while playing" : "The desktop has no way to keep the screen on");
    look();
}
void Awake::release() {
    auto bus = QDBusConnection::sessionBus();
    if (cookie_) bus.send(saver("UnInhibit", {*cookie_}));
    if (!request_.isEmpty()) bus.send(QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", request_, "org.freedesktop.portal.Request", "Close"));
    if (cookie_ || !request_.isEmpty()) c_->log("The screen may go off again");
    cookie_.reset();
    request_.clear();
}

} // namespace lv::ui
