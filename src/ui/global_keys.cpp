#include "global_keys.h"
#include "bridge/worker_client.h"
#include "shortcuts.h"

#include <QAction>
#include <QApplication>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QRandomGenerator>

namespace lv::ui {

namespace {
constexpr char kService[] = "org.freedesktop.portal.Desktop", kPath[] = "/org/freedesktop/portal/desktop", kShortcuts[] = "org.freedesktop.portal.GlobalShortcuts",
               kRequest[] = "org.freedesktop.portal.Request", kSession[] = "org.freedesktop.portal.Session", kConnection[] = "global_keys";
constexpr int kPatience = 25000; // in ms, for the service to start and answer; not for the user, who is asked later

// D-Bus "(sa{sv})"
struct Shortcut { QString id; QVariantMap about; };
QDBusArgument& operator<<(QDBusArgument& a, const Shortcut& s) { a.beginStructure(); a << s.id << s.about; a.endStructure(); return a; }
const QDBusArgument& operator>>(const QDBusArgument& a, Shortcut& s) { a.beginStructure(); a >> s.id >> s.about; a.endStructure(); return a; }

QString idOf(const QString& command) { // without what a desktop's settings file might trip over
    QString id = command.toLower().replace("visualizations", "visualisations"); // as desktops know it from older versions
    for (QChar& c : id) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) c = '_';
    return id;
}

// Names of keys as xkbcommon has them
const std::map<int, const char*> kKeys = {
    {Qt::Key_Space, "space"}, {Qt::Key_Return, "Return"}, {Qt::Key_Escape, "Escape"}, {Qt::Key_Tab, "Tab"}, {Qt::Key_Backspace, "BackSpace"},
    {Qt::Key_Delete, "Delete"}, {Qt::Key_Insert, "Insert"}, {Qt::Key_Home, "Home"}, {Qt::Key_End, "End"}, {Qt::Key_PageUp, "Prior"}, {Qt::Key_PageDown, "Next"},
    {Qt::Key_Left, "Left"}, {Qt::Key_Right, "Right"}, {Qt::Key_Up, "Up"}, {Qt::Key_Down, "Down"}, {Qt::Key_Comma, "comma"}, {Qt::Key_Period, "period"},
    {Qt::Key_Slash, "slash"}, {Qt::Key_Backslash, "backslash"}, {Qt::Key_Semicolon, "semicolon"}, {Qt::Key_Apostrophe, "apostrophe"}, {Qt::Key_BracketLeft, "bracketleft"},
    {Qt::Key_BracketRight, "bracketright"}, {Qt::Key_Minus, "minus"}, {Qt::Key_Equal, "equal"}, {Qt::Key_Plus, "plus"}, {Qt::Key_QuoteLeft, "grave"},
    {Qt::Key_MediaPlay, "XF86AudioPlay"}, {Qt::Key_MediaTogglePlayPause, "XF86AudioPlay"}, {Qt::Key_MediaPause, "XF86AudioPause"}, {Qt::Key_MediaStop, "XF86AudioStop"},
    {Qt::Key_MediaNext, "XF86AudioNext"}, {Qt::Key_MediaPrevious, "XF86AudioPrev"}, {Qt::Key_VolumeUp, "XF86AudioRaiseVolume"}, {Qt::Key_VolumeDown, "XF86AudioLowerVolume"},
    {Qt::Key_VolumeMute, "XF86AudioMute"}};
} // namespace

QString GlobalKeys::written(const QKeySequence& sequence) {
    if (sequence.count() != 1) return {};
    const int key = sequence[0].key();
    const auto held = sequence[0].keyboardModifiers();
    QString name;
    bool alone = false; // may be taken without another key held, as nobody types with it
    if (key >= Qt::Key_A && key <= Qt::Key_Z) name = QChar('a' + key - Qt::Key_A);
    else if (key >= Qt::Key_0 && key <= Qt::Key_9) name = QChar('0' + key - Qt::Key_0);
    else if (key >= Qt::Key_F1 && key <= Qt::Key_F35) { name = "F" + QString::number(key - Qt::Key_F1 + 1); alone = true; }
    else if (const auto i = kKeys.find(key); i != kKeys.end()) { name = i->second; alone = name.startsWith("XF86"); }
    if (name.isEmpty() || (held & Qt::KeypadModifier) || (!alone && !(held & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))) return {};
    QString out;
    for (auto [modifier, text] : {std::pair{Qt::ControlModifier, "CTRL+"}, {Qt::AltModifier, "ALT+"}, {Qt::ShiftModifier, "SHIFT+"}, {Qt::MetaModifier, "LOGO+"}}) if (held & modifier) out += text;
    return out + name;
}

GlobalKeys::GlobalKeys(Controller* controller, QWidget* window) : QObject(window), c_(controller), window_(window) {
    qRegisterMetaType<QDBusObjectPath>(); // of our slots: without these, connecting them fails until something else has used the types
    qRegisterMetaType<QDBusMessage>();
    qDBusRegisterMetaType<Shortcut>();
    qDBusRegisterMetaType<QList<Shortcut>>();
    update();
}
GlobalKeys::~GlobalKeys() {
    forget();
    bus_ = QDBusConnection("");
    QDBusConnection::disconnectFromBus(kConnection);
}

QStringList GlobalKeys::wanted(const QSettings& settings) {
    QStringList all = settings.value("global_shortcuts").toStringList();
    for (auto& name : all) name = commandNow(name);
    return all;
}

void GlobalKeys::set(State state) { state_ = state; emit changed(); }

void GlobalKeys::forget() {
    if (bus_.isConnected()) {
        const auto close = [this](const QString& path, const char* interface) { if (!path.isEmpty()) bus_.send(QDBusMessage::createMethodCall(kService, path, interface, "Close")); };
        if (!request_.isEmpty()) bus_.disconnect(kService, request_, kRequest, "Response", this, slot_);
        close(request_, kRequest);
        if (!session_.isEmpty()) bus_.disconnect(kService, session_, kSession, "Closed", this, SLOT(sessionClosed()));
        close(session_, kSession);
    }
    request_.clear();
    session_.clear();
    keys_.clear();
}

void GlobalKeys::update(bool again) {
    std::map<QString, QString> now;
    const QStringList names = wanted(c_->settings());
    for (auto& i : commands(window_)) if (names.contains(i.name)) now[i.name] = written(i.action->shortcut());
    if (now == asked_ && !again) return;
    asked_ = std::move(now);
    forget();
    if (asked_.empty()) return set(State::Off);
    if (!bus_.isConnected()) {
        QDBusConnection::disconnectFromBus(kConnection);
        bus_ = QDBusConnection::connectToBus(QDBusConnection::SessionBus, kConnection);
        if (!bus_.isConnected()) return set(State::Unavailable);
        auto* watcher = new QDBusServiceWatcher(kService, bus_, QDBusServiceWatcher::WatchForUnregistration, this);
        connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, &GlobalKeys::serviceGone);
        bus_.connect(kService, kPath, kShortcuts, "Activated", this, SLOT(activated(QDBusObjectPath, QString, qulonglong, QVariantMap)));
        bus_.connect(kService, kPath, kShortcuts, "ShortcutsChanged", this, SLOT(keysChanged(QDBusObjectPath, QDBusMessage)));
        // Who we are. In a Flatpak this is known, and older desktops do not ask: then this fails, which does not matter
        auto hello = QDBusMessage::createMethodCall(kService, kPath, "org.freedesktop.host.portal.Registry", "Register");
        hello << QGuiApplication::desktopFileName() << QVariantMap();
        bus_.asyncCall(hello);
        auto version = QDBusMessage::createMethodCall(kService, kPath, "org.freedesktop.DBus.Properties", "Get");
        version << kShortcuts << "version";
        auto* answer = new QDBusPendingCallWatcher(bus_.asyncCall(version, kPatience), this);
        connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
            answer->deleteLater();
            if (const QDBusPendingReply<QDBusVariant> r = *answer; !r.isError()) { version_ = r.value().variant().toUInt(); emit changed(); }
        });
    }
    set(State::Asking);
    request("CreateSession", {}, {{"session_handle_token", QString("luvar%1").arg(QRandomGenerator::global()->generate())}}, SLOT(sessionMade(uint, QVariantMap)));
}

// The answer comes later, from an object whose path we know beforehand
void GlobalKeys::request(const char* method, QVariantList arguments, QVariantMap options, const char* slot) {
    const QString token = QString("luvar%1_%2").arg(++count_).arg(QRandomGenerator::global()->generate());
    options["handle_token"] = token;
    request_ = QString(kPath) + "/request/" + bus_.baseService().mid(1).replace('.', '_') + "/" + token;
    slot_ = slot;
    bus_.connect(kService, request_, kRequest, "Response", this, slot);
    auto m = QDBusMessage::createMethodCall(kService, kPath, kShortcuts, method);
    m.setArguments(arguments << options);
    auto* reply = new QDBusPendingCallWatcher(bus_.asyncCall(m, kPatience), this);
    connect(reply, &QDBusPendingCallWatcher::finished, this, [this, reply, asked = request_] {
        reply->deleteLater();
        if (asked != request_) return; // answered already, or given up
        const QDBusPendingReply<QDBusObjectPath> r = *reply;
        if (r.isError()) {
            forget();
            set(State::Unavailable);
        } else if (r.value().path() != request_) { // old versions choose the path
            bus_.disconnect(kService, request_, kRequest, "Response", this, slot_);
            request_ = r.value().path();
            bus_.connect(kService, request_, kRequest, "Response", this, slot_);
        }
    });
}

void GlobalKeys::sessionMade(uint result, const QVariantMap& what) {
    bus_.disconnect(kService, request_, kRequest, "Response", this, slot_);
    request_.clear();
    session_ = what["session_handle"].toString();
    if (what["session_handle"].canConvert<QDBusObjectPath>() && session_.isEmpty()) session_ = what["session_handle"].value<QDBusObjectPath>().path();
    if (result || session_.isEmpty()) { forget(); return set(State::Unavailable); }
    bus_.connect(kService, session_, kSession, "Closed", this, SLOT(sessionClosed()));
    QList<Shortcut> all;
    for (auto& [command, key] : asked_) {
        QVariantMap about{{"description", command}};
        if (!key.isEmpty()) about["preferred_trigger"] = key;
        all.append({idOf(command), about});
    }
    request("BindShortcuts", {QVariant::fromValue(QDBusObjectPath(session_)), QVariant::fromValue(all), parentWindow()}, {}, SLOT(bound(uint, QVariantMap)));
}
void GlobalKeys::bound(uint result, const QVariantMap& what) {
    bus_.disconnect(kService, request_, kRequest, "Response", this, slot_);
    request_.clear();
    if (result) { forget(); return set(State::Refused); }
    read(what["shortcuts"]);
    set(State::On);
}
void GlobalKeys::read(const QVariant& shortcuts) {
    keys_.clear();
    const auto all = qdbus_cast<QList<Shortcut>>(shortcuts);
    for (auto& [command, key] : asked_)
        for (auto& s : all) if (s.id == idOf(command)) keys_[command] = s.about["trigger_description"].toString();
}

void GlobalKeys::activated(const QDBusObjectPath& session, const QString& id, qulonglong, const QVariantMap& options) {
    if (session.path() != session_) return;
    for (auto& i : commands(window_)) {
        if (!asked_.count(i.name) || idOf(i.name) != id) continue;
        if (const QString token = options["activation_token"].toString(); !token.isEmpty()) bridge::setEnvironment("XDG_ACTIVATION_TOKEN", token.toUtf8().constData()); // lets a window come to the front
        // A dialog waits for an answer: then only what opens none
        if (!QApplication::activeModalWidget() || i.name.startsWith("Playback / ")) i.action->trigger();
        return;
    }
}
void GlobalKeys::keysChanged(const QDBusObjectPath& session, const QDBusMessage& message) {
    if (session.path() != session_) return;
    read(message.arguments().value(1));
    emit changed();
}
void GlobalKeys::sessionClosed() {
    session_.clear();
    forget();
    set(State::Refused);
}
// It was updated, say, and starts again when it is asked something. Not if it ended over our question
void GlobalKeys::serviceGone() {
    const bool on = state_ == State::On;
    request_.clear();
    session_.clear();
    forget();
    QDBusConnection::disconnectFromBus(kConnection); // a new connection, on which we say again who we are
    bus_ = QDBusConnection("");
    for (auto* w : findChildren<QDBusServiceWatcher*>()) w->deleteLater();
    set(on ? State::Off : State::Unavailable);
    if (on) QTimer::singleShot(1000, this, [this] { if (state_ == State::Off) update(true); });
}

void GlobalKeys::configure() {
    auto m = QDBusMessage::createMethodCall(kService, kPath, kShortcuts, "ConfigureShortcuts");
    m << QVariant::fromValue(QDBusObjectPath(session_)) << parentWindow() << QVariantMap();
    bus_.asyncCall(m);
}
QString GlobalKeys::parentWindow() const { // under Wayland Qt keeps its name for itself, and it may be left out
    return QGuiApplication::platformName() == "xcb" ? "x11:" + QString::number(window_->window()->winId(), 16) : QString();
}

} // namespace lv::ui
