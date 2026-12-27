#include "mpris.h"
#include "bridge/worker_client.h"
#include "covers.h"
#include "main_window.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QUrl>

#include <cmath>

namespace lv::ui {

constexpr char kPath[] = "/org/mpris/MediaPlayer2";

QString MprisRoot::entry() const { return QGuiApplication::desktopFileName(); }
void MprisRoot::Raise() { window_->present(); }
void MprisRoot::Quit() { QMetaObject::invokeMethod(window_, &MainWindow::quit, Qt::QueuedConnection); } // after the answer

void RemoteStart::Start(const QStringList& files, const QString& token) {
    if (files.isEmpty() || c_->settings().value("shell/front", true).toBool()) {
        if (!token.isEmpty()) bridge::setEnvironment("XDG_ACTIVATION_TOKEN", token.toUtf8().constData()); // where Qt looks for it
        window_->present();
    }
    c_->openFromOutside(files);
}
bool startElsewhere(const QStringList& files, const QString& token) {
    auto bus = QDBusConnection::sessionBus();
    const QString name = QString("org.mpris.MediaPlayer2.") + APP_NAME;
    if (!bus.isConnected() || !bus.interface()->isServiceRegistered(name)) return false;
    auto m = QDBusMessage::createMethodCall(name, kPath, "io.github.iotku.player.Start", "Start");
    m << files << token;
    return bus.call(m, QDBus::Block, 5000).type() == QDBusMessage::ReplyMessage; // if it hangs, or is an older version, start as usual
}

QString RemoteStart::Do(const QStringList& files, const QStringList& orders, const QString& token, bool& failed) {
    if (!token.isEmpty()) bridge::setEnvironment("XDG_ACTIVATION_TOKEN", token.toUtf8().constData());
    const Answer a = carryOut({files, orders}, c_, window_);
    failed = a.failed;
    return a.text;
}
std::optional<Answer> askElsewhere(const Request& r, const QString& token) {
    auto bus = QDBusConnection::sessionBus();
    const QString name = QString("org.mpris.MediaPlayer2.") + APP_NAME;
    if (!bus.isConnected() || !bus.interface()->isServiceRegistered(name)) return {};
    auto m = QDBusMessage::createMethodCall(name, kPath, "io.github.iotku.player.Start", "Do");
    m << r.files << r.orders << token;
    const QDBusMessage answer = bus.call(m, QDBus::Block, 10000);
    if (answer.type() != QDBusMessage::ReplyMessage || answer.arguments().size() < 2) // not to be started twice for this
        return Answer{"The player that runs does not answer, or is of an older version: " + answer.errorMessage(), true};
    return Answer{answer.arguments()[0].toString(), answer.arguments()[1].toBool()};
}

static QString coverFolder() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation); // which the desktop can read, also if we are in a Flatpak
    QDir().mkpath(base);
    return base + "/covers-XXXXXX";
}

MprisPlayer::MprisPlayer(QObject* parent, Controller* controller) : QDBusAbstractAdaptor(parent), c_(controller), covers_(coverFolder()) {
    pool_.setMaxThreadCount(1);
    connect(c_, &Controller::trackChanged, this, [this] { ++track_; last_ = 0; clock_.start(); findCover(); tell(); });
    for (auto changed : {&Controller::songChanged, &Controller::stateChanged, &Controller::optionsChanged, &Controller::listsChanged, &Controller::activeChanged}) connect(c_, changed, this, &MprisPlayer::tell);
    connect(c_, &Controller::positionChanged, this, [this] {
        follow();
        // The length, and whether one can seek, are known a little later than the track
        if (canSeek() != told_["CanSeek"].toBool() || metadata().value("mpris:length") != told_["Metadata"].toMap().value("mpris:length")) tell();
    });
    connect(c_, &Controller::componentsChanged, this, [this] { if (cover_.isEmpty()) { path_.clear(); findCover(); } }); // they may know more now
    clock_.start();
    findCover();
    tell();
}
MprisPlayer::~MprisPlayer() { gone_ = true; pool_.clear(); }

QString MprisPlayer::playbackStatus() const {
    if (!c_->track()) return "Stopped";
    return c_->state() == Controller::State::Playing ? "Playing" : c_->state() == Controller::State::Paused ? "Paused" : "Stopped";
}
QString MprisPlayer::loopStatus() const {
    const auto order = c_->lists().order;
    return order == core::Order::RepeatPlaylist ? "Playlist" : order == core::Order::RepeatTrack ? "Track" : "None";
}
void MprisPlayer::setLoopStatus(const QString& status) {
    if (status == loopStatus()) return;
    if (status == "Playlist") c_->setOrder(int(core::Order::RepeatPlaylist));
    if (status == "Track") c_->setOrder(int(core::Order::RepeatTrack));
    if (status == "None") c_->setOrder(int(core::Order::Default));
}
bool MprisPlayer::shuffle() const { return c_->lists().order >= core::Order::Random; }
void MprisPlayer::setShuffle(bool on) { if (on != shuffle()) c_->setOrder(int(on ? core::Order::ShuffleTracks : core::Order::Default)); }
double MprisPlayer::volume() const { return fromDecibels(c_->volume()) / 1000.0; } // as our own slider has it
void MprisPlayer::setVolume(double volume) { if (std::isfinite(volume)) c_->setVolume(toDecibels(int(std::lround(std::clamp(volume, 0.0, 1.0) * 1000)))); }
bool MprisPlayer::canPlay() const {
    const auto* p = c_->lists().find(c_->active());
    return c_->track() || (p && !p->items.empty());
}
QDBusObjectPath MprisPlayer::id() const { return QDBusObjectPath(QString("/org/%1/track/%2").arg(APP_NAME).arg(track_)); }

QVariantMap MprisPlayer::metadata() const {
    const core::TrackRef t = c_->track();
    if (!t) return {};
    QVariantMap out{{"mpris:trackid", QVariant::fromValue(id())}};
    const double length = t->length > 0 ? t->length : c_->status().info.length;
    if (length > 0) out["mpris:length"] = qlonglong(std::llround(length * 1e6));
    if (!cover_.isEmpty()) out["mpris:artUrl"] = QUrl::fromLocalFile(cover_).toString(QUrl::FullyEncoded);
    static const core::TitleFormat title("%title%"), number("%track number%"), disc("%discnumber%");
    out["xesam:title"] = qt(title(*t));
    for (auto& [ours, theirs] : {std::pair{"artist", "xesam:artist"}, {"album artist", "xesam:albumArtist"}, {"genre", "xesam:genre"}, {"composer", "xesam:composer"}}) {
        QStringList all;
        for (auto& v : t->values(ours)) all.append(qt(v));
        if (!all.isEmpty()) out[theirs] = all;
    }
    if (const auto album = t->values("album"); !album.empty()) out["xesam:album"] = qt(album[0]);
    if (const int n = qt(number(*t)).toInt()) out["xesam:trackNumber"] = n;
    if (const int n = qt(disc(*t)).toInt()) out["xesam:discNumber"] = n;
    // Not those of components: they may hold what a server wants to know of the user
    const QString path = qt(t->path);
    if (!audio::isAddress(t->path)) out["xesam:url"] = QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
    return out;
}

void MprisPlayer::Seek(qlonglong by) {
    if (!canSeek()) return;
    const double to = c_->status().position + double(by) / 1e6, length = c_->status().info.length;
    if (length > 0 && to > length) c_->next(); else c_->seek(to);
}
void MprisPlayer::SetPosition(const QDBusObjectPath& track, qlonglong to) {
    const double length = c_->status().info.length;
    if (track != id() || !canSeek() || to < 0 || (length > 0 && double(to) / 1e6 > length)) return; // meant for another track, for one
    c_->seek(double(to) / 1e6);
}

void MprisPlayer::follow() {
    const double now = c_->status().position, passed = running_ ? double(clock_.elapsed()) / 1000 : 0;
    if (std::abs(last_ + passed - now) > 1) emit Seeked(position());
    last_ = now;
    running_ = c_->state() == Controller::State::Playing;
    clock_.start();
}

void MprisPlayer::tell() {
    QVariantMap changed;
    for (auto& [name, value] : std::initializer_list<std::pair<const char*, QVariant>>{
             {"PlaybackStatus", playbackStatus()}, {"LoopStatus", loopStatus()}, {"Shuffle", shuffle()}, {"Metadata", metadata()}, {"Volume", volume()},
             {"CanGoNext", canPlay()}, {"CanGoPrevious", canPlay()}, {"CanPlay", canPlay()}, {"CanPause", canPlay()}, {"CanSeek", canSeek()}})
        if (told_.value(name) != value) changed[name] = told_[name] = value;
    if (changed.isEmpty()) return;
    auto m = QDBusMessage::createSignal(kPath, "org.freedesktop.DBus.Properties", "PropertiesChanged");
    m << "org.mpris.MediaPlayer2.Player" << changed << QStringList();
    QDBusConnection::sessionBus().send(m);
}

void MprisPlayer::findCover() {
    const core::TrackRef t = c_->track();
    if ((t ? t->path : "") == path_) return;
    path_ = t ? t->path : "";
    cover_.clear();
    pool_.clear(); // of those that have not begun
    if (!t || !covers_.isValid()) return;
    pool_.start([this, t, components = c_->decoders(), file = covers_.filePath(QString::number(track_) + ".jpg")] {
        QImage i = findArtwork(*t, components.get(), [this] { return bool(gone_); });
        if (i.isNull()) return;
        if (i.width() > 512 || i.height() > 512) i = i.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (!i.save(file, "JPG", 90)) return;
        QMetaObject::invokeMethod(this, [this, t, file] {
            if (t->path != path_) { QFile::remove(file); return; }
            for (auto& old : QDir(covers_.path()).entryInfoList(QDir::Files)) if (old.filePath() != file) QFile::remove(old.filePath());
            cover_ = file;
            tell();
        });
    });
}

Mpris::Mpris(Controller* controller, MainWindow* window) : QObject(window) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;
    new MprisRoot(this, window);
    new MprisPlayer(this, controller);
    new RemoteStart(this, controller, window);
    if (!bus.registerObject(kPath, this)) return;
    name_ = QString("org.mpris.MediaPlayer2.") + APP_NAME;
    if (!bus.registerService(name_)) bus.registerService(name_ += ".instance" + QString::number(QCoreApplication::applicationPid())); // we run twice
}
Mpris::~Mpris() {
    if (name_.isEmpty()) return;
    auto bus = QDBusConnection::sessionBus();
    bus.unregisterService(name_);
    bus.unregisterObject(kPath);
}

} // namespace lv::ui
