#include "places.h"

#include <dbus/dbus.h>

#include <QDir>
#include <QFile>

#include <map>
#include <memory>

#include <unistd.h>

namespace lv::ui {

namespace {
struct Unref { void operator()(DBusMessage* m) const { dbus_message_unref(m); } };
using Message = std::unique_ptr<DBusMessage, Unref>;

// Null if there is no session bus, nobody to ask, or an error.
Message ask(DBusMessage* question, int timeout) {
    Message m(question);
    dbus_threads_init_default();
    DBusConnection* bus = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
    if (!bus) return nullptr;
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    Message reply(dbus_connection_send_with_reply_and_block(bus, m.get(), timeout, nullptr));
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return reply;
}

// "a\040b" as in /proc/self/mounts
QByteArray unescaped(const QByteArray& s) {
    QByteArray out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        bool octal = false;
        const int c = s[i] == '\\' ? s.mid(i + 1, 3).toInt(&octal, 8) : 0;
        if (octal) { out.append(char(c)); i += 3; }
        else out.append(s[i]);
    }
    return out;
}
bool same(const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) == 0; }
} // namespace

void useDesktopFileDialog() {
    if (qEnvironmentVariableIsSet("QT_QPA_PLATFORMTHEME")) return;
    // Asked first, as Qt would take a missing service for "cancelled"
    const char *interface = "org.freedesktop.portal.FileChooser", *property = "version";
    DBusMessage* m = dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.DBus.Properties", "Get");
    dbus_message_append_args(m, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID);
    if (ask(m, 3000)) qputenv("QT_QPA_PLATFORMTHEME", "xdgdesktopportal"); // looks otherwise stay the desktop's
}

QString mountedPath(const QUrl& url, const QString& gvfs, const QByteArray& mounts) {
    const QString path = url.path(QUrl::FullyDecoded);
    if (url.scheme() == "smb") {
        const QString share = path.section('/', 1, 1), rest = path.section('/', 2);
        if (share.isEmpty()) return {};
        for (auto& line : mounts.split('\n')) {
            const auto f = line.split(' ');
            if (f.size() < 3 || (f[2] != "cifs" && f[2] != "smb3")) continue;
            const QString what = QString::fromUtf8(unescaped(f[0])), inside = what.section('/', 4); // may be a folder in the share
            if (!same(what.section('/', 2, 2), url.host()) || !same(what.section('/', 3, 3), share)) continue;
            if (!inside.isEmpty() && rest != inside && !rest.startsWith(inside + "/")) continue;
            return QDir::cleanPath(QString::fromUtf8(unescaped(f[1])) + "/" + rest.mid(inside.size()));
        }
    }
    // Named like smb-share:server=nas,share=music,user=me or sftp:host=nas,user=me
    const QString kind = url.scheme() == "smb" ? "smb-share" : url.scheme(), host = kind == "smb-share" ? "server" : "host";
    QString found;
    for (auto& name : QDir(gvfs).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (name.section(':', 0, 0) != kind) continue;
        std::map<QString, QString> is;
        for (auto& part : name.section(':', 1).split(',')) is[part.section('=', 0, 0)] = QUrl::fromPercentEncoding(part.section('=', 1).toUtf8());
        if (!same(is[host], url.host()) || (url.port() > 0 && is["port"].toInt() != url.port())) continue;
        QString rest = path;
        if (kind == "smb-share") {
            if (!same(is["share"], path.section('/', 1, 1))) continue;
            rest = "/" + path.section('/', 2);
        } else if (const QString prefix = is["prefix"]; !prefix.isEmpty() && rest.startsWith(prefix + "/")) rest = rest.mid(prefix.size());
        const QString user = url.userName().section(';', -1); // DOMAIN;user
        const QString here = QDir::cleanPath(gvfs + "/" + name + rest);
        if (user.isEmpty() || same(is["user"], user)) return here;
        if (found.isEmpty()) found = here; // mounted as someone else, better than nothing
    }
    return found;
}

QString localPath(const QUrl& url) {
    if (url.isLocalFile()) return url.toLocalFile();
    QFile f("/proc/self/mounts");
    const QByteArray mounts = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    const QString run = qEnvironmentVariable("XDG_RUNTIME_DIR", "/run/user/" + QString::number(getuid()));
    if (const QString p = mountedPath(url, run + "/gvfs", mounts); !p.isEmpty()) return p;

    const QByteArray text = url.toEncoded();
    const char* address = text.constData();
    DBusMessage* m = dbus_message_new_method_call("org.kde.KIOFuse", "/org/kde/KIOFuse", "org.kde.KIOFuse.VFS", "mountUrl");
    dbus_message_append_args(m, DBUS_TYPE_STRING, &address, DBUS_TYPE_INVALID);
    const char* path = nullptr;
    const Message reply = ask(m, 30000);
    if (reply && dbus_message_get_args(reply.get(), nullptr, DBUS_TYPE_STRING, &path, DBUS_TYPE_INVALID)) return QString::fromUtf8(path);
    return {};
}

} // namespace lv::ui
