#include "remote.h"
#include "context_menu.h"
#include "main_window.h"
#include "playlist_view.h"
#include "properties.h"
#include "shortcuts.h"
#include "tray.h"

#include <QAction>
#include <QFileInfo>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QTimer>

#include <memory>
#include <stdexcept>

namespace lv::ui {

namespace {

const QStringList kSimple{"play", "pause", "play-pause", "stop", "next", "previous", "random", "show", "hide", "quit", "add", "list-commands"};
const QStringList kNamed{"command", "playlist-command", "playing-command", "track-command"};

QString same(QString name) { // of a command: neither upper case, spaces around the slashes, nor the dots at the end matter
    QStringList parts = name.remove("...").replace("visualisation", "visualization", Qt::CaseInsensitive).split('/');
    for (auto& p : parts) {
        p = p.simplified().toLower();
        if (!p.isEmpty() && p.count(QChar(0x2605)) == p.size()) p = QString::number(p.size()); // stars of a rating, which are hard to type
    }
    return parts.join('/');
}
void visit(const QMenu* menu, const QString& before, const std::function<void(const QString& name, QAction*)>& each) {
    for (auto* a : menu->actions()) {
        if (a->isSeparator()) continue;
        const QString name = before + QString(a->text()).replace("&&", "\1").remove('&').replace('\1', '&').remove("...");
        if (a->menu() && componentGroup(a->menu())) { each(name + " / ...", a); continue; } // what is in it depends on the tracks
        if (a->menu()) { if (a->isEnabled()) visit(a->menu(), name + " / ", each); }
        else each(name, a);
    }
}
std::unique_ptr<QMenu> trackMenu(Controller* c, MainWindow* window, const std::vector<core::TrackRef>& tracks) {
    auto menu = std::make_unique<QMenu>();
    ContextActions actions;
    actions.enqueue = [c, tracks] { for (auto& t : tracks) c->lists().enqueue(t); c->edited(); };
    actions.properties = [c, window, tracks] { (new PropertiesDialog(c, tracks, window))->show(); };
    fillContextMenu(menu.get(), c, tracks, actions, window, true);
    return menu;
}
// Runs a command of this menu once we are back in the event loop
Answer run(std::unique_ptr<QMenu> menu, const QString& name, MainWindow* window, Controller* c, const std::vector<core::TrackRef>& tracks) {
    QAction* found = nullptr;
    QString group;
    visit(menu.get(), "", [&](const QString& n, QAction* a) {
        if (!a->menu() || !group.isEmpty()) return;
        if (const QString start = same(n.chopped(3)); same(name).startsWith(start)) { found = a; group = start; }
    });
    if (found && found->isEnabled()) { // a component says what is in it, which may take a moment
        const auto at = *componentGroup(found->menu());
        c->listEntries(at.component, at.id, tracks, [c, at, tracks, name, wanted = same(name).mid(group.size())](const std::vector<bridge::MenuEntry>& entries, const QString& problem) {
            if (!problem.isEmpty()) return emit c->message(name + ": " + problem);
            const std::function<bool(const std::vector<bridge::MenuEntry>&, const QString&, bridge::MenuWay)> find = [&](auto& all, const QString& before, bridge::MenuWay way) {
                for (size_t i = 0; i < all.size(); ++i) {
                    auto& e = all[i];
                    if (e.flags & (bridge::MenuEntry::Hidden | bridge::MenuEntry::Separator | bridge::MenuEntry::Off)) continue;
                    way.push_back({uint32_t(i), e.text});
                    const QString here = before + same(qt(e.text));
                    if (e.entries.empty() && here == wanted) { c->runCommand(at.component, at.id, tracks, way); return true; }
                    if (!e.entries.empty() && find(e.entries, here + "/", way)) return true;
                    way.pop_back();
                }
                return false;
            };
            if (!find(entries, "", {})) emit c->message("There is no command \"" + name + "\" for these tracks");
        });
        return {};
    }
    visit(menu.get(), "", [&](const QString& n, QAction* a) { if (!found && same(n) == same(name)) found = a; });
    if (!found) return {"There is no command \"" + name + "\" for tracks. --list-commands shows them all.", true};
    if (!found->isEnabled()) return {"\"" + name + "\" cannot be used now", true};
    QTimer::singleShot(0, window, [found, m = std::shared_ptr<QMenu>(std::move(menu))] { found->trigger(); });
    return {};
}
Answer runMain(const QString& name, MainWindow* window) {
    for (auto& i : commands(window)) {
        if (same(i.name) != same(name)) continue;
        if (!i.action->isEnabled()) return {"\"" + name + "\" cannot be used now", true};
        QTimer::singleShot(0, i.action, [a = i.action] { a->trigger(); });
        return {};
    }
    return {"There is no command \"" + name + "\". --list-commands shows them all.", true};
}

} // namespace

const char* commandLineHelp() {
    return "usage: " APP_NAME " [options] [FILE...]\n"
           "Opens files, folders, playlists and addresses. If the player runs already, that one does what is asked for.\n"
           "  --add                    only adds the files to the current playlist\n"
           "  --play, --pause, --play-pause, --stop, --next, --previous, --random\n"
           "  --show, --hide           the window\n"
           "  --quit                   ends the player, if it runs\n"
           "  --command NAME           something from the main menu, such as \"Edit / Sort / Reverse\"\n"
           "  --playlist-command NAME  something from the menu of tracks, such as \"Convert / Quick convert (FLAC)\", for those that are selected\n"
           "  --playing-command NAME   the same for the track that plays, such as \"Playback Statistics / Rating / 5\"\n"
           "  --track-command NAME     the same for the files that are given, which are not opened then\n"
           "  --list-commands          the names of all of them\n"
           "  --help, --version\n"
           "  --                       what follows are files\n";
}

Request readRequest(const QStringList& arguments) {
    Request r;
    bool only = false; // files from here on
    bool takesFiles = false;
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        const QString& a = arguments[i];
        if (only || !a.startsWith("--")) { r.files.append(a.contains("://") ? a : QFileInfo(a).absoluteFilePath()); continue; }
        if (a == "--") { only = true; continue; }
        const QString name = a.mid(2).section('=', 0, 0);
        if (kSimple.contains(name) && !a.contains('=')) { r.orders.append(name); continue; }
        if (!kNamed.contains(name)) throw std::runtime_error("There is no option " + a.toStdString() + ". --help shows them all.");
        const QString value = a.contains('=') ? a.section('=', 1) : i + 1 < arguments.size() ? arguments[++i] : "";
        if (value.trimmed().isEmpty()) throw std::runtime_error("--" + name.toStdString() + " needs the name of a command");
        r.orders.append(name + "=" + value);
        takesFiles |= name == "track-command";
    }
    if (takesFiles && r.files.isEmpty()) throw std::runtime_error("--track-command needs files");
    if (r.orders.contains("add") && r.files.isEmpty()) throw std::runtime_error("--add needs files");
    return r;
}

Answer carryOut(const Request& r, Controller* c, MainWindow* w) {
    QStringList lines;
    bool failed = false, forFiles = false;
    const auto note = [&](const Answer& a) { if (!a.text.isEmpty()) lines.append(a.text); failed |= a.failed; };
    for (auto& order : r.orders) forFiles |= order.startsWith("track-command=");
    if (!forFiles && !r.files.isEmpty()) {
        if (r.orders.contains("add")) c->addFiles(r.files, c->active(), SIZE_MAX);
        else c->openFromOutside(r.files);
    }
    for (auto& order : r.orders) {
        const QString what = order.section('=', 0, 0), name = order.section('=', 1);
        const auto state = c->state();
        if (what == "play") { if (state != Controller::State::Playing) c->play(); }
        else if (what == "pause") { if (state == Controller::State::Playing) c->playOrPause(); }
        else if (what == "play-pause") c->playOrPause();
        else if (what == "stop") c->stop();
        else if (what == "next") c->next();
        else if (what == "previous") c->previous();
        else if (what == "random") c->playRandom();
        else if (what == "show") w->present();
        else if (what == "hide") {
            if (QSystemTrayIcon::isSystemTrayAvailable() && w->tray()->icon()->isVisible()) w->putAway();
            else w->showMinimized(); // or nothing would bring it back
        }
        else if (what == "quit") QTimer::singleShot(0, w, &MainWindow::quit);
        else if (what == "command") note(runMain(name, w));
        else if (what == "playlist-command") note(run(trackMenu(c, w, w->playlist()->selectedTracks()), name, w, c, w->playlist()->selectedTracks()));
        else if (what == "playing-command") {
            if (const auto t = c->track()) note(run(trackMenu(c, w, {t}), name, w, c, {t}));
            else note({"Nothing is played", true});
        }
        else if (what == "track-command") c->gather(r.files, [c, w, name](const std::vector<core::TrackRef>& tracks) {
            if (const Answer a = run(trackMenu(c, w, tracks), name, w, c, tracks); a.failed) emit c->message(a.text); // the answer has gone out already
        });
        else if (what == "list-commands") {
            for (auto& i : commands(w)) lines.append("--command \"" + i.name + "\"");
            const auto t = c->track();
            visit(trackMenu(c, w, t ? std::vector<core::TrackRef>{t} : std::vector<core::TrackRef>{}).get(), "", [&](const QString& n, QAction*) { lines.append("--playing-command \"" + n + "\""); });
        }
        else if (what != "add") note({"This version does not know --" + what, true});
    }
    return {lines.join('\n'), failed};
}

} // namespace lv::ui
