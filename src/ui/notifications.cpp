#include "notifications.h"
#include "covers.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QGuiApplication>

namespace lv::ui {

namespace {
struct Picture { QImage image; }; // D-Bus "(iiibiiay)". Not a file: from a sandbox the desktop could not read it
QDBusArgument& operator<<(QDBusArgument& a, const Picture& p) {
    const QImage& i = p.image; // RGBA8888
    a.beginStructure();
    a << i.width() << i.height() << int(i.bytesPerLine()) << true << 8 << 4 << QByteArray(reinterpret_cast<const char*>(i.constBits()), i.sizeInBytes());
    a.endStructure();
    return a;
}
const QDBusArgument& operator>>(const QDBusArgument& a, Picture&) { return a; } // we only send
} // namespace

} // namespace lv::ui
Q_DECLARE_METATYPE(lv::ui::Picture)
namespace lv::ui {

Notifications::Notifications(Controller* controller, QObject* parent) : QObject(parent), c_(controller), state_(controller->state()), volume_(controller->volume()) {
    qDBusRegisterMetaType<Picture>();
    pool_.setMaxThreadCount(1);
    wait_.setSingleShot(true);
    wait_.setInterval(150);
    connect(&wait_, &QTimer::timeout, this, &Notifications::look);
    for (auto changed : {&Controller::trackChanged, &Controller::songChanged}) connect(c_, changed, this, [this] { song_ = true; wait_.start(); });
    connect(c_, &Controller::stateChanged, &wait_, qOverload<>(&QTimer::start));
    connect(c_, &Controller::optionsChanged, this, [this] { if (c_->volume() != volume_) wait_.start(); });
}
Notifications::~Notifications() {
    gone_ = true;
    pool_.clear();
}

void Notifications::look() {
    const bool newSong = std::exchange(song_, false) && c_->track() && c_->state() == Controller::State::Playing;
    const bool newState = std::exchange(state_, c_->state()) != c_->state(), newVolume = std::exchange(volume_, c_->volume()) != c_->volume();
    if (newSong && songs(c_->settings())) return song();
    if (!controls(c_->settings()) || !(newState || newVolume)) return;
    static const core::TitleFormat name("[%artist% - ]%title%");
    const QString track = c_->track() ? qt(name(*c_->track(), c_->extra())) : "";
    if (newState) send({state_ == Controller::State::Playing ? "Playing" : state_ == Controller::State::Paused ? "Paused" : "Stopped", track, {}});
    else send({volume_ <= -100 ? "Muted" : QString("Volume: %1 dB").arg(volume_, 0, 'f', 1), "", {}});
}

void Notifications::song() {
    static const core::TitleFormat title("%title%"), text("[%artist%][$crlf()%album%]");
    const core::TrackRef t = c_->track();
    const Note note{qt(title(*t, c_->extra())), qt(text(*t, c_->extra())).trimmed(), {}};
    send(note);
    // The cover follows, as some take long to get
    pool_.clear();
    pool_.start([this, t, note = Note(note), mine = latest_, components = c_->decoders()]() mutable {
        const QImage i = findArtwork(*t, components.get(), [this] { return bool(gone_); });
        if (i.isNull()) return;
        note.picture = i.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        QMetaObject::invokeMethod(this, [this, note, mine] { if (mine == latest_) send(note); });
    });
}

void Notifications::send(const Note& note) {
    ++latest_;
    if (busy_) { next_ = note; return; } // until it is known which one to replace
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;
    QVariantMap hints{{"desktop-entry", QGuiApplication::desktopFileName()}, {"transient", true}, {"suppress-sound", true}};
    if (!note.picture.isNull()) hints["image-data"] = QVariant::fromValue(Picture{note.picture});
    auto m = QDBusMessage::createMethodCall("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify");
    m << QString(APP_NAME) << shown_ << QGuiApplication::desktopFileName() << note.title << note.text.toHtmlEscaped() << QStringList() << hints << -1;
    busy_ = true;
    auto* call = new QDBusPendingCallWatcher(bus.asyncCall(m, 5000), this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, call] {
        const QDBusPendingReply<uint> reply = *call;
        shown_ = reply.isError() ? 0 : reply.value();
        call->deleteLater();
        busy_ = false;
        if (const auto next = std::exchange(next_, {})) send(*next);
    });
}

} // namespace lv::ui
