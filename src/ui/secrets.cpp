#include "secrets.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>

#include <algorithm>
#include <climits>
#include <memory>

namespace lv::ui {

namespace {
constexpr char kService[] = "org.freedesktop.secrets", kPath[] = "/org/freedesktop/secrets";
using Attributes = QMap<QString, QString>;

struct Secret { QDBusObjectPath session; QByteArray parameters, value; QString type; };
QDBusArgument& operator<<(QDBusArgument& a, const Secret& s) { a.beginStructure(); a << s.session << s.parameters << s.value << s.type; a.endStructure(); return a; }
const QDBusArgument& operator>>(const QDBusArgument& a, Secret& s) { a.beginStructure(); a >> s.session >> s.parameters >> s.value >> s.type; a.endStructure(); return a; }

Attributes attributes(const SecretKey& k) { return {{"application", APP_NAME}, {"purpose", k.purpose}, {"server", k.server}, {"user", k.user}}; }
QString pathAt(const QDBusMessage& m, qsizetype i) { return qdbus_cast<QDBusObjectPath>(m.arguments().value(i)).path(); }
QStringList pathsAt(const QDBusMessage& m, qsizetype i) {
    QStringList out;
    for (auto& p : qdbus_cast<QList<QDBusObjectPath>>(m.arguments().value(i))) out.append(p.path());
    return out;
}
bool isPath(const QString& p) { return p.size() > 1; } // "/" is none
} // namespace

QString SecretKey::shown() const { return (purpose == "proxy" ? "HTTP proxy" : purpose) + " " + server; }

Secrets::Secrets(QObject* parent) : QObject(parent) {
    qDBusRegisterMetaType<Attributes>();
    qDBusRegisterMetaType<Secret>();
}

void Secrets::start(std::function<void()> work, Then then) {
    work_.push_back({std::move(work), std::move(then)});
    if (work_.size() == 1) run();
}
void Secrets::run() {
    const auto work = work_.front().start;
    work();
}
void Secrets::finish(Result result) {
    if (!session_.isEmpty()) QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(kService, session_, "org.freedesktop.Secret.Session", "Close"));
    session_.clear();
    const auto then = std::move(work_.front().then);
    if (then) then(result);
    work_.pop_front();
    if (!work_.empty()) run();
}

void Secrets::call(const QString& path, const char* interface, const char* method, const QVariantList& arguments, Next next, Next failed) {
    auto m = QDBusMessage::createMethodCall(kService, path, interface, method);
    m.setArguments(arguments);
    // Some may only answer once the user has. If the store ends, the bus answers
    auto* w = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(m, QByteArray(interface).endsWith("Service") && QByteArray(method) != "Unlock" ? 25000 : INT_MAX), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w, next = std::move(next), failed = std::move(failed)] {
        w->deleteLater();
        const auto r = w->reply();
        if (r.type() == QDBusMessage::ReplyMessage) return next(r);
        if (failed) return failed(r);
        finish(r.errorName() == "org.freedesktop.Secret.Error.IsLocked" ? Result::Locked : Result::Missing);
    });
}

void Secrets::prompt(const QDBusMessage& reply, qsizetype argument, std::function<void(const QVariant&)> next) {
    const QString path = pathAt(reply, argument);
    if (!isPath(path)) return next({});
    prompted_ = std::move(next);
    prompt_ = path;
    asker_ = reply.service();
    QDBusConnection::sessionBus().connect(asker_, path, "org.freedesktop.Secret.Prompt", "Completed", this, SLOT(prompted(bool, QDBusVariant)));
    auto* gone = new QDBusServiceWatcher(asker_, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForUnregistration, this);
    gone->addWatchedService(kService); // Qt 6.10 does not tell of the other
    connect(gone, &QDBusServiceWatcher::serviceUnregistered, this, [this, path] { if (prompt_ == path) prompted(true, {}); });
    connect(this, &Secrets::promptOver, gone, &QObject::deleteLater);
    call(path, "org.freedesktop.Secret.Prompt", "Prompt", {QString()}, [](auto&) {}, [this, path](auto&) { if (prompt_ == path) prompted(true, {}); });
}
void Secrets::prompted(bool dismissed, const QDBusVariant& result) {
    if (prompt_.isEmpty()) return;
    QDBusConnection::sessionBus().disconnect(asker_, prompt_, "org.freedesktop.Secret.Prompt", "Completed", this, SLOT(prompted(bool, QDBusVariant)));
    prompt_.clear();
    emit promptOver();
    const auto next = std::exchange(prompted_, {});
    if (dismissed) finish(Result::Locked);
    else next(result.variant());
}

void Secrets::search(const Attributes& wanted, std::function<void(const QStringList&, const QStringList&)> next) {
    call(kPath, "org.freedesktop.Secret.Service", "SearchItems", {QVariant::fromValue(wanted)}, [next = std::move(next)](auto& r) { next(pathsAt(r, 0), pathsAt(r, 1)); });
}
void Secrets::open(const QStringList& paths, std::function<void()> next) {
    if (paths.isEmpty()) return next();
    QList<QDBusObjectPath> all;
    for (auto& p : paths) all.append(QDBusObjectPath(p));
    call(kPath, "org.freedesktop.Secret.Service", "Unlock", {QVariant::fromValue(all)}, [this, next = std::move(next)](auto& r) { prompt(r, 1, [next](auto&) { next(); }); });
}
void Secrets::withSession(std::function<void()> next) {
    // "plain": the password passes the bus as it is, which only programs of the same user reach. Those could ask the store for it as well
    call(kPath, "org.freedesktop.Secret.Service", "OpenSession", {"plain", QVariant::fromValue(QDBusVariant(QString()))}, [this, next = std::move(next)](auto& r) {
        session_ = pathAt(r, 1);
        next();
    });
}
void Secrets::withCollection(std::function<void(const QString&)> next) {
    call(kPath, "org.freedesktop.Secret.Service", "ReadAlias", {"default"}, [this, next = std::move(next)](auto& r) {
        if (const QString path = pathAt(r, 0); isPath(path)) return open({path}, [next, path] { next(path); });
        call(kPath, "org.freedesktop.Secret.Service", "CreateCollection", {QVariantMap{{"org.freedesktop.Secret.Collection.Label", "Default"}}, "default"}, [this, next](auto& r) {
            prompt(r, 1, [next, made = pathAt(r, 0)](const QVariant& later) { next(isPath(made) ? made : qdbus_cast<QDBusObjectPath>(later).path()); });
        });
    });
}
void Secrets::erase(const QStringList& items, std::function<void()> next) {
    if (items.isEmpty()) return next();
    call(items[0], "org.freedesktop.Secret.Item", "Delete", {}, [this, items, next = std::move(next)](auto& r) { prompt(r, 0, [this, items, next](auto&) { erase(items.mid(1), next); }); });
}

void Secrets::save(const SecretKey& key, const QString& password, Then then) {
    start([=, this] {
        withSession([=, this] {
            withCollection([=, this](const QString& collection) {
                const QVariantMap about{{"org.freedesktop.Secret.Item.Label", APP_NAME ": " + key.shown()}, {"org.freedesktop.Secret.Item.Attributes", QVariant::fromValue(attributes(key))}};
                call(collection, "org.freedesktop.Secret.Collection", "CreateItem", {about, QVariant::fromValue(Secret{QDBusObjectPath(session_), {}, password.toUtf8(), "text/plain"}), true},
                     [this](auto& r) { prompt(r, 1, [this](auto&) { finish(Result::Good); }); });
            });
        });
    }, [this, then = std::move(then)](Result r) { if (then) then(r); if (r == Result::Good) emit changed(); });
}
void Secrets::read(const SecretKey& key, std::function<void(Result, const QString&)> then) {
    const auto found = std::make_shared<QString>();
    start([=, this] {
        search(attributes(key), [=, this](const QStringList& items, const QStringList& locked) {
            const QStringList all = items + locked;
            if (all.isEmpty()) return finish(Result::None);
            open(items.isEmpty() ? locked.mid(0, 1) : QStringList(), [=, this] {
                withSession([=, this] {
                    call(all[0], "org.freedesktop.Secret.Item", "GetSecret", {QVariant::fromValue(QDBusObjectPath(session_))}, [this, found](auto& r) {
                        *found = QString::fromUtf8(qdbus_cast<Secret>(r.arguments().value(0)).value);
                        finish(Result::Good);
                    });
                });
            });
        });
    }, [found, then = std::move(then)](Result r) { then(r, *found); });
}
void Secrets::remove(const SecretKey& key, Then then) {
    start([=, this] {
        search(attributes(key), [this](const QStringList& items, const QStringList& locked) {
            if (items.isEmpty() && locked.isEmpty()) return finish(Result::None);
            open(locked, [=, this] { erase(items + locked, [this] { finish(Result::Good); }); });
        });
    }, [this, key, then = std::move(then)](Result r) { if (then) then(r); if (r == Result::Good) { emit removed(key); emit changed(); } });
}
void Secrets::unlock(Then then) {
    start([this] { search({{"application", APP_NAME}}, [this](auto&, const QStringList& locked) { open(locked, [this] { finish(Result::Good); }); }); }, std::move(then));
}
void Secrets::list(std::function<void(Result, const std::vector<SecretKey>&)> then) {
    struct Found { std::vector<SecretKey> keys; qsizetype left = 0; bool hidden = false; };
    const auto found = std::make_shared<Found>();
    start([=, this] {
        search({{"application", APP_NAME}}, [=, this](const QStringList& items, const QStringList& locked) {
            const QStringList all = items + locked;
            found->left = all.size();
            if (all.isEmpty()) return finish(Result::Good);
            for (auto& path : all) {
                const auto add = [this, found](const Attributes& a) {
                    if (a.contains("purpose")) found->keys.push_back({a["purpose"], a["server"], a["user"]});
                    else found->hidden = true; // some do not tell while locked
                    if (!--found->left) finish(found->hidden ? Result::Locked : Result::Good);
                };
                call(path, "org.freedesktop.DBus.Properties", "Get", {"org.freedesktop.Secret.Item", "Attributes"},
                     [add](auto& r) { add(qdbus_cast<Attributes>(qdbus_cast<QDBusVariant>(r.arguments().value(0)).variant())); }, [add](auto&) { add({}); });
            }
        });
    }, [found, then = std::move(then)](Result r) {
        std::sort(found->keys.begin(), found->keys.end(), [](auto& a, auto& b) { return std::pair(a.shown(), a.user) < std::pair(b.shown(), b.user); });
        then(r, found->keys);
    });
}

} // namespace lv::ui
