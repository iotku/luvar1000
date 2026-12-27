// What desktops use to show and control players: media keys, the widget in the panel, playerctl.
// See https://specifications.freedesktop.org/mpris-spec/latest/
#pragma once
#include "controller.h"
#include "remote.h"

#include <QDBusAbstractAdaptor>
#include <QDBusObjectPath>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QVariantMap>

#include <atomic>

namespace lv::ui {

class MainWindow;

// The program
class MprisRoot : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ yes CONSTANT)
    Q_PROPERTY(bool CanRaise READ yes CONSTANT)
    Q_PROPERTY(bool HasTrackList READ no CONSTANT)
    Q_PROPERTY(QString Identity READ name CONSTANT)
    Q_PROPERTY(QString DesktopEntry READ entry CONSTANT)
    Q_PROPERTY(QStringList SupportedUriSchemes READ none CONSTANT)
    Q_PROPERTY(QStringList SupportedMimeTypes READ none CONSTANT)

public:
    MprisRoot(QObject* parent, MainWindow* window) : QDBusAbstractAdaptor(parent), window_(window) {}
    bool yes() const { return true; }
    bool no() const { return false; }
    QString name() const { return APP_NAME; }
    QString entry() const;
    QStringList none() const { return {}; }

public slots:
    void Raise();
    void Quit();

private:
    MainWindow* window_;
};

// Ours: what a second start of the program asks the first one to do
class RemoteStart : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.iotku.player.Start")

public:
    RemoteStart(QObject* parent, Controller* controller, MainWindow* window) : QDBusAbstractAdaptor(parent), c_(controller), window_(window) {}

public slots:
    void Start(const QStringList& files, const QString& token); // token: with which Wayland lets a window come to the front
    QString Do(const QStringList& files, const QStringList& orders, const QString& token, bool& failed); // see remote.h

private:
    Controller* c_;
    MainWindow* window_;
};
// True if the program runs already, and shows itself and adds these files instead of us.
bool startElsewhere(const QStringList& files, const QString& token);

// The same for what else the command line can ask for. Nothing if the program does not run
std::optional<Answer> askElsewhere(const Request& request, const QString& token);

// What it plays
class MprisPlayer : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
    Q_PROPERTY(QString LoopStatus READ loopStatus WRITE setLoopStatus)
    Q_PROPERTY(bool Shuffle READ shuffle WRITE setShuffle)
    Q_PROPERTY(QVariantMap Metadata READ metadata)
    Q_PROPERTY(double Volume READ volume WRITE setVolume)
    Q_PROPERTY(qlonglong Position READ position)
    Q_PROPERTY(double Rate READ rate WRITE setRate)
    Q_PROPERTY(double MinimumRate READ rate CONSTANT)
    Q_PROPERTY(double MaximumRate READ rate CONSTANT)
    Q_PROPERTY(bool CanGoNext READ canPlay)
    Q_PROPERTY(bool CanGoPrevious READ canPlay)
    Q_PROPERTY(bool CanPlay READ canPlay)
    Q_PROPERTY(bool CanPause READ canPlay)
    Q_PROPERTY(bool CanSeek READ canSeek)
    Q_PROPERTY(bool CanControl READ yes CONSTANT)

public:
    MprisPlayer(QObject* parent, Controller* controller);
    ~MprisPlayer() override;
    QString playbackStatus() const;
    QString loopStatus() const;
    void setLoopStatus(const QString& status);
    bool shuffle() const;
    void setShuffle(bool on);
    QVariantMap metadata() const;
    double volume() const;
    void setVolume(double volume);
    qlonglong position() const { return qlonglong(c_->status().position * 1e6); } // microseconds, as all times here
    double rate() const { return 1; }
    void setRate(double rate) { if (rate == 0) Pause(); }
    bool canPlay() const;
    bool canSeek() const { return c_->track() && c_->status().info.canSeek; }
    bool yes() const { return true; }

public slots:
    void Next() { c_->next(); }
    void Previous() { c_->previous(); }
    void Pause() { if (c_->state() == Controller::State::Playing) c_->playOrPause(); }
    void PlayPause() { c_->playOrPause(); }
    void Stop() { c_->stop(); }
    void Play() { if (c_->state() != Controller::State::Playing) c_->play(); }
    void Seek(qlonglong by);
    void SetPosition(const QDBusObjectPath& track, qlonglong to);
    void OpenUri(const QString& address) { c_->openFromOutside({address}); }

signals:
    void Seeked(qlonglong position);

private:
    void tell(); // what changed
    void follow(); // jumps in the position, which are told apart from the rest
    void findCover();
    QDBusObjectPath id() const;

    Controller* c_;
    uint64_t track_ = 0; // counts up with each
    std::string path_;
    QString cover_; // its file
    QTemporaryDir covers_;
    std::atomic<bool> gone_{false};
    QVariantMap told_;
    double last_ = 0; // position, when clock_ started
    bool running_ = false;
    QElapsedTimer clock_;
    QThreadPool pool_; // last, so that it finishes first
};

class Mpris : public QObject {
    Q_OBJECT

public:
    Mpris(Controller* controller, MainWindow* window); // nothing comes of it if there is no session bus
    ~Mpris() override;

private:
    QString name_;
};

} // namespace lv::ui
