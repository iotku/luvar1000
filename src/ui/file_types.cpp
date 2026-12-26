#include "file_types.h"

#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMimeDatabase>
#include <QDir>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <stdexcept>

namespace lv::ui {

namespace {
constexpr char kDefaults[] = "[Default Applications]";

QString entry() { return QGuiApplication::desktopFileName() + ".desktop"; }
QString installed(const QString& entry) { return QStandardPaths::locate(QStandardPaths::ApplicationsLocation, entry); }
QString ownList() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/mimeapps.list"; }
QStringList lines(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QStringList out = QString::fromUtf8(f.readAll()).split('\n');
    if (out.last().isEmpty()) out.removeLast();
    return out;
}
struct Line { QString name; QStringList programs; };
Line parse(const QString& line) {
    const auto at = line.indexOf('=');
    return at < 0 || line.trimmed().startsWith('#') ? Line{} : Line{line.left(at).trimmed(), line.mid(at + 1).trimmed().split(';', Qt::SkipEmptyParts)};
}
QStringList allLists() { // the first that knows a type decides
    QStringList out;
    const QStringList desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower().split(':', Qt::SkipEmptyParts);
    for (auto kind : {QStandardPaths::GenericConfigLocation, QStandardPaths::ApplicationsLocation})
        for (auto& folder : QStandardPaths::standardLocations(kind)) {
            for (auto& d : desktops) out.append(folder + "/" + d + "-mimeapps.list");
            out.append(folder + "/mimeapps.list");
        }
    return out;
}
} // namespace

QString whyNoFileTypes() {
    if (QFileInfo::exists("/.flatpak-info")) return "A Flatpak cannot change this. The desktop's settings can, or \"Open with\" in the file manager.";
    if (installed(entry()).isEmpty()) return "The desktop does not know " APP_NAME " yet, as it was not installed with its menu entry (cmake --install).";
    return {};
}

std::vector<FileType> fileTypes() {
    const QString path = installed(entry());
    QStringList all;
    for (auto& line : lines(path)) if (line.startsWith("MimeType=")) all = line.mid(9).split(';', Qt::SkipEmptyParts);
    std::vector<QMap<QString, QStringList>> lists;
    for (auto& file : allLists()) {
        QMap<QString, QStringList> known;
        bool inside = false;
        for (auto& line : lines(file)) {
            if (line.startsWith('[')) inside = line.trimmed() == kDefaults;
            else if (const Line l = parse(line); inside && !l.programs.isEmpty()) known[l.name] = l.programs;
        }
        lists.push_back(std::move(known));
    }
    const auto opens = [&](const QString& type) -> QString {
        for (auto& l : lists) for (auto& program : l.value(type)) if (!installed(program).isEmpty()) return program;
        return {};
    };
    std::vector<FileType> out;
    const QMimeDatabase types;
    for (auto& name : all) {
        if (name.startsWith("inode/")) continue; // folders belong to the file manager
        const QMimeType type = types.mimeTypeForName(name);
        const QString title = type.isValid() && !type.comment().isEmpty() ? type.comment() : name, usual = type.isValid() ? type.name() : name;
        auto at = std::find_if(out.begin(), out.end(), [&](auto& t) { return t.names[0] == usual; });
        if (at == out.end()) at = out.insert(at, {title, {usual}, false});
        if (!at->names.contains(name)) at->names.append(name);
    }
    for (auto& t : out) {
        QString program;
        for (auto& name : t.names) if (program.isEmpty()) program = opens(name);
        t.ours = program == entry();
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.title.localeAwareCompare(b.title) < 0; });
    return out;
}

void setFileTypes(const QStringList& ours, const QStringList& others) {
    const QString us = entry(), path = ownList();
    QFile old(path);
    if (old.exists() && !old.open(QIODevice::ReadOnly)) throw std::runtime_error((path + ": " + old.errorString()).toStdString()); // not to be replaced by an empty one
    QStringList all = lines(path), left = ours;
    qsizetype after = -1; // the section's title
    bool inside = false;
    for (qsizetype i = 0; i < all.size(); ++i) {
        if (all[i].startsWith('[')) { inside = all[i].trimmed() == kDefaults; if (inside && after < 0) after = i; continue; }
        Line l = parse(all[i]);
        if (!inside || !(ours.contains(l.name) || others.contains(l.name))) continue;
        l.programs.removeAll(us);
        if (ours.contains(l.name)) { l.programs.prepend(us); left.removeAll(l.name); }
        if (l.programs.isEmpty()) all.removeAt(i--);
        else all[i] = l.name + "=" + l.programs.join(';') + ";";
    }
    if (!left.isEmpty() && after < 0) { all.append(kDefaults); after = all.size() - 1; }
    for (auto& name : left) all.insert(++after, name + "=" + us + ";");
    const QByteArray text = all.isEmpty() ? QByteArray() : (all.join('\n') + "\n").toUtf8();
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size() || !f.commit()) throw std::runtime_error((path + ": " + f.errorString()).toStdString());
}

} // namespace lv::ui
