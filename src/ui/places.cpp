#include "places.h"
#include "library/library.h"

#include <dbus/dbus.h>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QThreadPool>

#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include <fcntl.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace lv::ui {

namespace {
struct Unref { void operator()(DBusMessage* m) const { dbus_message_unref(m); } };
using Message = std::unique_ptr<DBusMessage, Unref>;

using Cancelled = std::function<bool()>;

// Null if there is no session bus, nobody to ask, or an error.
// finish: adds what needs our name on the bus.
Message ask(DBusMessage* question, int timeout, const Cancelled& cancelled = {}, const std::function<void(DBusConnection*, const char* self)>& finish = {}) {
    Message m(question);
    dbus_threads_init_default();
    DBusConnection* bus = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
    if (!bus) return nullptr;
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    if (finish) finish(bus, dbus_bus_get_unique_name(bus));
    Message reply;
    DBusPendingCall* call = nullptr;
    if (dbus_connection_send_with_reply(bus, m.get(), &call, timeout) && call) {
        const qint64 until = QDateTime::currentMSecsSinceEpoch() + timeout; // nothing else watches it here
        while (!dbus_pending_call_get_completed(call) && QDateTime::currentMSecsSinceEpoch() < until && !(cancelled && cancelled()) && dbus_connection_read_write_dispatch(bus, 100)) {}
        if (dbus_pending_call_get_completed(call)) reply.reset(dbus_pending_call_steal_reply(call));
        else dbus_pending_call_cancel(call);
        dbus_pending_call_unref(call);
        if (reply && dbus_message_get_type(reply.get()) == DBUS_MESSAGE_TYPE_ERROR) reply.reset();
    }
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return reply;
}

QString runtimeFolder() { return qEnvironmentVariable("XDG_RUNTIME_DIR", "/run/user/" + QString::number(getuid())); }

// Where KDE mounts an address, which it does if needed. Empty if it cannot.
QString mountedByKde(const QUrl& url, const Cancelled& cancelled = {}) {
    const QByteArray text = url.toEncoded();
    const char *address = text.constData(), *path = nullptr;
    DBusMessage* m = dbus_message_new_method_call("org.kde.KIOFuse", "/org/kde/KIOFuse", "org.kde.KIOFuse.VFS", "mountUrl");
    dbus_message_append_args(m, DBUS_TYPE_STRING, &address, DBUS_TYPE_INVALID);
    const Message reply = ask(m, 30000, cancelled);
    return reply && dbus_message_get_args(reply.get(), nullptr, DBUS_TYPE_STRING, &path, DBUS_TYPE_INVALID) ? QString::fromUtf8(path) : QString();
}

// A share of KDE: what is mounted, and where in it. In its folder are the scheme, the host and the path.
struct Share { QStringList parts; QString at, rest; }; // parts: scheme, [user@]host[:port] and, for smb, the share
bool shareOf(const QString& path, Share& out) {
    const QString before = runtimeFolder() + "/";
    if (!path.startsWith(before)) return false;
    const QStringList all = QDir::cleanPath(path).mid(before.size()).split('/');
    if (all[0] != "kio-fuse" && !all[0].startsWith("kio-fuse-")) return false; // the second, with a random end, up to version 5.1.1
    const qsizetype count = all.value(1) == "smb" ? 3 : 2;
    if (all.size() <= count) return false; // all shares of a server
    out.parts = all.mid(1, count);
    out.at = before + all.mid(0, count + 1).join('/');
    out.rest = all.size() > count + 1 ? "/" + all.mid(count + 1).join('/') : QString();
    return true;
}
QUrl addressOf(const QStringList& parts, const QString& rest) {
    QUrl url;
    url.setScheme(parts.value(0));
    url.setAuthority(parts.value(1));
    url.setPath((parts.size() > 2 ? "/" + parts[2] : QString()) + (parts.size() < 3 && rest.isEmpty() ? "/" : rest), QUrl::DecodedMode);
    return url;
}

// The links: named like "smb me@nas music", which tells what they stand for
QString linkFolder() {
    static const QString at = QFileInfo(QString::fromStdString(library::Library::defaultPath())).path() + "/shares/";
    return at;
}
bool pointTo(const QString& link, const QString& target) {
    QDir().mkpath(QFileInfo(link).path());
    const QString fresh = link + ".new";
    QFile::remove(fresh);
    return QFile::link(target, fresh) && !::rename(QFile::encodeName(fresh).constData(), QFile::encodeName(link).constData()); // at once
}

// GNOME asks who we are, where the keyring does not have it: a guest, once, if that will do, and nobody otherwise
DBusHandlerResult answerAsGuest(DBusConnection* bus, DBusMessage* question, void* guest) {
    if (!dbus_message_is_method_call(question, "org.gtk.vfs.MountOperation", "AskPassword")) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    constexpr dbus_uint32_t kGuestsAllowed = 16;
    const char *text = "", *user = "", *domain = "", *none = "";
    dbus_uint32_t allowed = 0, saved = 0; // the password is not to be
    dbus_message_get_args(question, nullptr, DBUS_TYPE_STRING, &text, DBUS_TYPE_STRING, &user, DBUS_TYPE_STRING, &domain, DBUS_TYPE_UINT32, &allowed, DBUS_TYPE_INVALID);
    const dbus_bool_t handled = TRUE, anonymous = std::exchange(*static_cast<bool*>(guest), false) && (allowed & kGuestsAllowed), aborted = !anonymous;
    const Message answer(dbus_message_new_method_return(question));
    dbus_message_append_args(answer.get(), DBUS_TYPE_BOOLEAN, &handled, DBUS_TYPE_BOOLEAN, &aborted, DBUS_TYPE_STRING, &none, DBUS_TYPE_STRING, &user, DBUS_TYPE_STRING, &domain, DBUS_TYPE_BOOLEAN, &anonymous, DBUS_TYPE_UINT32, &saved, DBUS_TYPE_INVALID);
    dbus_connection_send(bus, answer.get(), nullptr);
    return DBUS_HANDLER_RESULT_HANDLED;
}

// Passwords come from the keyring; nobody is asked. name: of the folder, as in mountedPath()
bool mountByGnome(const QString& name, const Cancelled& cancelled) {
    const QByteArray kind = name.section(':', 0, 0).toUtf8();
    if (kind.isEmpty()) return false;
    DBusMessage* m = dbus_message_new_method_call("org.gtk.vfs.Daemon", "/org/gtk/vfs/mounttracker", "org.gtk.vfs.MountTracker", "MountLocation");
    DBusMessageIter all, spec, items, source;
    dbus_message_iter_init_append(m, &all);
    const auto bytes = [](DBusMessageIter* to, const QByteArray& text) { // with the 0 at the end
        DBusMessageIter array;
        const char* data = text.constData();
        dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "y", &array);
        dbus_message_iter_append_fixed_array(&array, DBUS_TYPE_BYTE, &data, int(text.size()) + 1);
        dbus_message_iter_close_container(to, &array);
    };
    const auto item = [&](const QByteArray& key, const QByteArray& value) {
        DBusMessageIter pair, variant;
        const char* k = key.constData();
        dbus_message_iter_open_container(&items, DBUS_TYPE_DICT_ENTRY, nullptr, &pair);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &k);
        dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, "ay", &variant);
        bytes(&variant, value);
        dbus_message_iter_close_container(&pair, &variant);
        dbus_message_iter_close_container(&items, &pair);
    };
    QByteArray prefix = "/";
    dbus_message_iter_open_container(&all, DBUS_TYPE_STRUCT, nullptr, &spec);
    std::map<QByteArray, QByteArray> is; // the folder's name has just what the mount is known by
    for (auto& part : name.section(':', 1).split(',')) {
        const QByteArray key = part.section('=', 0, 0).toUtf8(), value = QUrl::fromPercentEncoding(part.section('=', 1).toUtf8()).toUtf8();
        if (key == "prefix") prefix = value;
        else if (!key.isEmpty()) is[key] = value;
    }
    is["type"] = kind;
    bytes(&spec, prefix);
    dbus_message_iter_open_container(&spec, DBUS_TYPE_ARRAY, "{sv}", &items);
    for (auto& [key, value] : is) item(key, value);
    dbus_message_iter_close_container(&spec, &items);
    dbus_message_iter_close_container(&all, &spec);
    bool guest = !is.count("user"); // for what follows
    return ask(m, 30000, cancelled, [&](DBusConnection* bus, const char* self) {
        const char* here = "/guest";
        dbus_message_iter_open_container(&all, DBUS_TYPE_STRUCT, nullptr, &source);
        dbus_message_iter_append_basic(&source, DBUS_TYPE_STRING, &self);
        dbus_message_iter_append_basic(&source, DBUS_TYPE_OBJECT_PATH, &here);
        dbus_message_iter_close_container(&all, &source);
        dbus_connection_add_filter(bus, answerAsGuest, &guest, nullptr);
    }) != nullptr;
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
    if (const QString p = mountedPath(url, runtimeFolder() + "/gvfs", mounts); !p.isEmpty()) return p;
    return lasting(mountedByKde(url));
}

QString lasting(const QString& path) {
    Share share;
    if (!shareOf(path, share) || !QFileInfo(path).exists()) return path; // not seen from a Flatpak
    QStringList names;
    for (auto& p : share.parts) names.append(QString::fromLatin1(QUrl::toPercentEncoding(p, "@")));
    const QString link = linkFolder() + names.join(' ');
    if (QFile::symLinkTarget(link) != share.at && !pointTo(link, share.at)) return path;
    return link + share.rest;
}

bool bringBack(const QString& path, const Cancelled& cancelled) {
    const QString gvfs = runtimeFolder() + "/gvfs/";
    const bool ours = path.startsWith(linkFolder()), gnome = path.startsWith(gvfs);
    Share share; // of KDE
    if (!ours && !gnome && !shareOf(path, share)) return true;
    QString place = share.at, name;
    if (ours || gnome) {
        const QString root = ours ? linkFolder() : gvfs;
        name = path.mid(root.size()).section('/', 0, 0);
        if (name.isEmpty()) return false;
        place = root + name;
        share.rest = path.mid(place.size());
        if (ours) for (auto& p : name.split(' ')) share.parts.append(QUrl::fromPercentEncoding(p.toLatin1()));
    }
    if (QFileInfo(place).exists()) return true;

    static std::mutex one; // several files of a share are often wanted together
    static std::map<QString, qint64> failed;
    std::unique_lock lock(one, std::defer_lock);
    while (!lock.try_lock()) { if (cancelled && cancelled()) return false; usleep(20000); }
    if (QFileInfo(place).exists()) return true;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (const auto f = failed.find(place); f != failed.end() && now - f->second < 15000) return false; // not for each file
    bool good = false;
    if (gnome) {
        if (mountByGnome(name, cancelled)) // its folder follows a moment later
            for (int i = 0; i < 30 && !(good = QFileInfo(place).exists()) && !(cancelled && cancelled()); ++i) usleep(100000);
    } else {
        Share now;
        // The whole of it, or this file if the server does not show what is above
        for (auto& r : {QString(), share.rest}) {
            if (good || (cancelled && cancelled())) break;
            good = shareOf(mountedByKde(addressOf(share.parts, r), cancelled), now) && QFileInfo(now.at + r).exists() && (ours ? pointTo(place, now.at) : QFileInfo(place + r).exists());
        }
    }
    if (good) failed.erase(place);
    else if (!(cancelled && cancelled())) failed[place] = QDateTime::currentMSecsSinceEpoch();
    return good;
}

QString whyNotLasting(const QString& path) {
    if (!QFileInfo::exists("/.flatpak-info")) return {};
    QString real = path;
    if (path.startsWith(runtimeFolder() + "/doc/")) { // handed into the Flatpak by the desktop
        char at[4096];
        const ssize_t n = getxattr(QFile::encodeName(path).constData(), "user.document-portal.host-path", at, sizeof at);
        if (n > 0) real = QFile::decodeName(QByteArray(at, at[n - 1] ? n : n - 1));
    }
    if (real.startsWith(runtimeFolder() + "/kio-fuse/") && !QFileInfo::exists(real)) return "KDE's network shares were mounted anew, which a Flatpak does not see while it runs. Close " APP_NAME " and start it again: " + path;
    if (!real.startsWith(runtimeFolder() + "/kio-fuse-")) return {};
    return QString("KDE's network shares ") + (real == path ? "cannot be used" : "work only until you log out") + " in the Flatpak, with this version of kio-fuse: " + path + ". Mount the share permanently (/etc/fstab) and add it from there.";
}

bool askFileManager(const QString& path, bool sandboxed) {
    const auto works = [](const QDBusMessage& m) {
        const QDBusMessage reply = QDBusConnection::sessionBus().call(m, QDBus::Block, 15000);
        return reply.type() == QDBusMessage::ReplyMessage || reply.errorName() == "org.freedesktop.DBus.Error.NoReply"; // it may only be slow
    };
    if (!sandboxed) {
        const QString real = QFileInfo(path).canonicalFilePath(); // not our link to a share
        auto m = QDBusMessage::createMethodCall("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems");
        m.setArguments({QStringList{QUrl::fromLocalFile(real.isEmpty() ? path : real).toString(QUrl::FullyEncoded)}, QString()});
        return works(m);
    }
    // The portal knows where the file is outside. It has to be the file itself: one that was handed into the
    // Flatpak is in a folder that outside stands for the file, so opening that folder would open the file
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    QDBusUnixFileDescriptor file;
    file.giveFileDescriptor(fd);
    auto m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.OpenURI", "OpenDirectory");
    m.setArguments({QString(), QVariant::fromValue(file), QVariantMap()});
    return works(m);
}

QString moveToTrash(const QString& path) {
    bringBack(path);
    if (!QFileInfo::exists("/.flatpak-info")) {
        // Without this folder Qt has nowhere to put the trash, and drops the file into the current folder instead
        const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        if (data.isEmpty() || !QDir().mkpath(data)) return path + ": there is no folder for the trash";
        QFile file(path);
        return file.moveToTrash() ? QString() : path + ": " + (file.error() == QFileDevice::NoError ? QString("there is no trash for it") : file.errorString());
    }
    // A trash of our own would be out of sight. The portal takes only files that we could write to
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return path + ": " + QString::fromLocal8Bit(strerror(errno));
    QDBusUnixFileDescriptor file;
    file.giveFileDescriptor(fd);
    auto m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Trash", "TrashFile");
    m.setArguments({QVariant::fromValue(file)});
    const QDBusMessage reply = QDBusConnection::sessionBus().call(m, QDBus::Block, 60000);
    if (reply.type() != QDBusMessage::ReplyMessage) return path + ": " + reply.errorMessage();
    return reply.arguments().value(0).toUInt() == 1 ? QString() : path + ": the desktop did not move it to the trash";
}

void showInFileManager(const QString& path) {
    QThreadPool::globalInstance()->start([path] { // a server may be slow
        bringBack(path);
        if (askFileManager(path, QFileInfo::exists("/.flatpak-info")) || path.startsWith(runtimeFolder() + "/doc/")) return;
        QMetaObject::invokeMethod(qApp, [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).path())); });
    });
}

} // namespace lv::ui
