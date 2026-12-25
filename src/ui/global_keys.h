// Keys that work while another program has the focus. The desktop watches them for us, as under Wayland no program sees
// what is typed into another. It asks the user, and has the last word on which key it is.
// See https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.GlobalShortcuts.html
#pragma once
#include "controller.h"

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QKeySequence>
#include <QVariantMap>
#include <QWidget>

#include <map>

namespace lv::ui {

class GlobalKeys : public QObject {
    Q_OBJECT

public:
    enum class State { Off, Asking, On, Refused, Unavailable };
    GlobalKeys(Controller* controller, QWidget* window); // for the commands of this window
    ~GlobalKeys() override;
    static QStringList wanted(QSettings& settings) { return settings.value("global_shortcuts").toStringList(); } // names of commands
    static QString written(const QKeySequence& key); // as desktops want it; empty if it is not fit to be taken from all other programs
    void update(bool again = false); // to what the settings say now. again: also if nothing changed
    State state() const { return state_; }
    QString key(const QString& command) const { return keys_.count(command) ? keys_.at(command) : QString(); } // in the desktop's words
    bool canConfigure() const { return state_ == State::On && version_ >= 2; }
    void configure(); // in a window of the desktop

signals:
    void changed();

private slots:
    void sessionMade(uint result, const QVariantMap& what);
    void bound(uint result, const QVariantMap& what);
    void activated(const QDBusObjectPath& session, const QString& id, qulonglong time, const QVariantMap& options);
    void keysChanged(const QDBusObjectPath& session, const QDBusMessage& message);
    void sessionClosed();
    void serviceGone();

private:
    void set(State state);
    void request(const char* method, QVariantList arguments, QVariantMap options, const char* slot);
    void forget(); // the session and what is being asked
    void read(const QVariant& shortcuts);
    QString parentWindow() const;
    Controller* c_;
    QWidget* window_;
    QDBusConnection bus_{""}; // of our own, as we have to say who we are before anything else is asked there
    State state_ = State::Off;
    std::map<QString, QString> asked_; // commands, and the keys we proposed
    std::map<QString, QString> keys_;
    QString session_, request_; // their paths
    const char* slot_ = nullptr; // for the answer to the request
    uint version_ = 0;
    int count_ = 0; // of requests
};

} // namespace lv::ui
