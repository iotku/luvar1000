// Passwords in the desktop's password store: KWallet, GNOME Keyring or another one that offers the Secret Service.
// See https://specifications.freedesktop.org/secret-service-spec/latest/
#pragma once
#include <QDBusMessage>
#include <QDBusVariant>
#include <QMap>
#include <QObject>
#include <QStringList>

#include <deque>
#include <functional>
#include <vector>

namespace lv::ui {

// What a password is for, by which it is found again
struct SecretKey {
    QString purpose, server, user; // purpose: such as "proxy"
    bool operator==(const SecretKey&) const = default;
    QString shown() const; // without the user
};

class Secrets : public QObject {
    Q_OBJECT

public:
    // None: no such password. Missing: there is no store, or it does not work. Locked: it is, and the user did not unlock it
    enum class Result { Good, None, Missing, Locked };
    using Then = std::function<void(Result)>;

    explicit Secrets(QObject* parent = nullptr);
    // One is done after the other. What follows is called later in this thread, unless this ends before.
    // For all but list(), the desktop may ask the user to unlock the store
    void save(const SecretKey& key, const QString& password, Then then);
    void read(const SecretKey& key, std::function<void(Result, const QString& password)> then);
    void remove(const SecretKey& key, Then then);
    void unlock(Then then);
    void list(std::function<void(Result, const std::vector<SecretKey>&)> then); // Locked: there are more

signals:
    void changed(); // what is saved
    void removed(const SecretKey& key);
    void promptOver();

private slots:
    void prompted(bool dismissed, const QDBusVariant& result);

private:
    using Next = std::function<void(const QDBusMessage&)>;
    void start(std::function<void()> work, Then then);
    void run();
    void finish(Result result); // what is done now
    void call(const QString& path, const char* interface, const char* method, const QVariantList& arguments, Next next, Next failed = {});
    void prompt(const QDBusMessage& reply, qsizetype argument, std::function<void(const QVariant&)> next); // if the reply asks for that
    void search(const QMap<QString, QString>& attributes, std::function<void(const QStringList& open, const QStringList& locked)> next);
    void open(const QStringList& paths, std::function<void()> next); // unlocks them
    void withSession(std::function<void()> next);
    void withCollection(std::function<void(const QString& path)> next); // the one for new passwords, unlocked
    void erase(const QStringList& items, std::function<void()> next);

    struct Work { std::function<void()> start; Then then; };
    std::deque<Work> work_; // the first is being done
    QString session_, prompt_, asker_; // prompt: being shown, by asker
    std::function<void(const QVariant&)> prompted_;
};

} // namespace lv::ui
