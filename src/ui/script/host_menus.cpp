// Menus: the script's own, those of tracks, and the main menu
#include "host.h"
#include "../context_menu.h"
#include "../dialogs.h"
#include "../playlist_view.h"

#include <QApplication>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>

namespace lv::ui::script {

namespace {
enum MenuFlags { Grayed = 1, Disabled = 2, Checked = 8, Popup = 0x10, Separator = 0x800 }; // of Windows

class MenuObject : public HostObject, public std::enable_shared_from_this<MenuObject> {
public:
    static constexpr char kKind[] = "MenuObject";
    const char* kind() const override { return kKind; }
    struct Item { int flags = 0, id = 0; QString text; std::shared_ptr<MenuObject> menu; QPointer<QAction> source; };
    std::vector<Item> items;

    bool holds(const MenuObject& other) const { return this == &other || std::any_of(items.begin(), items.end(), [&](auto& i) { return i.menu && i.menu->holds(other); }); }
    void fill(QMenu* m) const {
        for (auto& i : items) {
            if (i.flags & Separator) m->addSeparator();
            else if (i.menu) {
                QMenu* sub = m->addMenu(i.text);
                sub->setEnabled(!(i.flags & (Grayed | Disabled)));
                i.menu->fill(sub);
            } else {
                QAction* a = m->addAction(QString(i.text).replace('\t', "    "));
                a->setData(i.id);
                a->setEnabled(!(i.flags & (Grayed | Disabled)));
                if (i.flags & Checked) { a->setCheckable(true); a->setChecked(true); }
                a->setProperty("source", QVariant::fromValue(i.source.data()));
            }
        }
    }
};

QString plain(QString name) { // of a command, for comparing
    name = name.section('\t', 0, 0).remove('&').trimmed().toLower();
    while (name.endsWith('.')) name.chop(1);
    return name;
}
QAction* find(const QList<QAction*>& all, const QStringList& path, qsizetype at = 0) {
    for (auto* a : all) {
        if (a->isSeparator() || plain(a->text()) != plain(path[at])) continue;
        if (at + 1 == path.size()) return a->menu() ? nullptr : a;
        if (a->menu()) if (auto* found = find(a->menu()->actions(), path, at + 1)) return found;
    }
    return nullptr;
}

// A menu of the player, copied into one of the script. Its entries are run by number
class Manager {
public:
    std::unique_ptr<QMenu> own;       // or
    QPointer<QMenu> shown;            // one that is the window's
    std::vector<QPointer<QAction>> actions;
    void build(MenuObject& into, int base, int most) {
        actions.clear();
        if (QMenu* m = own ? own.get() : shown.data()) copy(m, into, base, most < 0 ? 100000 : most);
        else throw Error("it has to be told first what the menu is for");
    }
    QAction* at(int i) const { return i >= 0 && i < int(actions.size()) ? actions[size_t(i)].data() : nullptr; }

private:
    void copy(QMenu* m, MenuObject& into, int base, int most) {
        emit m->aboutToShow(); // many are filled then
        for (auto* a : m->actions()) {
            if (!a->isVisible()) continue;
            if (a->isSeparator()) { into.items.push_back({Separator, 0, {}, {}, {}}); continue; }
            MenuObject::Item i{a->isEnabled() ? 0 : Grayed, 0, a->text(), {}, {}};
            if (a->menu()) { i.menu = std::make_shared<MenuObject>(); copy(a->menu(), *i.menu, base, most); }
            else {
                if (int(actions.size()) >= most) return;
                if (a->isChecked()) i.flags |= Checked;
                i.id = base + int(actions.size());
                i.source = a;
                actions.push_back(a);
            }
            into.items.push_back(std::move(i));
        }
    }
};
class ContextManager : public HostObject, public Manager {
public:
    static constexpr char kKind[] = "ContextMenuManager";
    const char* kind() const override { return kKind; }
};
class MainManager : public HostObject, public Manager {
public:
    static constexpr char kKind[] = "MainMenuManager";
    const char* kind() const override { return kKind; }
};

// What changes files does so only for the user's own choice
bool harmless(const QAction* a, const QMenu* top) {
    const QMenu* in = nullptr; // the menu of the first level that it is in
    std::function<bool(const QMenu*)> holds = [&](const QMenu* m) {
        for (auto* b : m->actions()) if (b == a || (b->menu() && holds(b->menu()))) return true;
        return false;
    };
    for (auto* b : top->actions()) if (b->menu() && holds(b->menu())) in = b->menu();
    return !in || (in->title() == "Playback Statistics" && !a->text().contains("file tags"));
}
} // namespace

void Host::addMenus(Members m) {
    m.method("window", "CreatePopupMenu", [](const Args&) { return Value(std::make_shared<MenuObject>()); });
    using M = MenuObject;
    m.method<M>("AppendMenuItem", [](M& menu, const Args& a) {
        if (a.whole(1, 0) <= 0 && !(a.whole(0) & Separator)) throw Error("the number of an entry has to be greater than 0");
        menu.items.push_back({a.whole(0), a.whole(1, 0), a.text(2, ""), {}, {}});
        return Value();
    });
    m.method<M>("AppendMenuSeparator", [](M& menu, const Args&) { menu.items.push_back({Separator, 0, {}, {}, {}}); return Value(); });
    m.method<M>("AppendTo", [](M& menu, const Args& a) {
        const auto parent = a.object<M>(0);
        if (menu.holds(*parent)) throw Error("a menu cannot be inside itself");
        parent->items.push_back({a.whole(1), 0, a.text(2), menu.shared_from_this(), {}}); // it may still be filled after this
        return Value();
    });
    m.method<M>("CheckMenuItem", [](M& menu, const Args& a) { for (auto& i : menu.items) if (i.id == a.whole(0) && !i.menu) i.flags = a.flag(1) ? i.flags | Checked : i.flags & ~Checked; return Value(); });
    m.method<M>("CheckMenuRadioItem", [](M& menu, const Args& a) {
        for (auto& i : menu.items) if (i.id >= a.whole(0) && i.id <= a.whole(1) && i.id && !i.menu) i.flags = i.id == a.whole(2) ? i.flags | Checked : i.flags & ~Checked;
        return Value();
    });
    m.method<M>("TrackPopupMenu", [this](M& menu, const Args& a) {
        picked = nullptr;
        if (!panel_ || !panel_->isVisible()) return Value(0);
        const QPoint at = panel_->mapToGlobal(QPoint(a.whole(0), a.whole(1)));
        const QPointer<QMenu> shown = new QMenu(panel_);
        menu.fill(shown);
        QAction* chosen;
        {
            const Clock::Pause pause(clock());
            chosen = shown->isEmpty() ? nullptr : shown->exec(at);
        }
        if (!shown) throw Stopped("the panel was closed"); // while it was open
        const int id = chosen ? chosen->data().toInt() : 0;
        if (chosen) picked = chosen->property("source").value<QAction*>();
        shown->deleteLater();
        return Value(id);
    });

    // Menus of tracks. InitContext(handles)
    m.method("fb", "CreateContextMenuManager", [](const Args&) { return Value(std::make_shared<ContextManager>()); });
    const auto fill = [this](Manager& to, const std::vector<core::TrackRef>& tracks) {
        if (!panel_) return;
        to.own = std::make_unique<QMenu>();
        ContextActions actions;
        actions.play = [c = c_, tracks] { if (!tracks.empty()) { const auto list = c->listNamed("Script"); c->lists().replace(list, tracks); c->edited(); c->playItem(list, 0); } };
        actions.enqueue = [c = c_, tracks] { for (auto& t : tracks) c->lists().enqueue(t); c->edited(); };
        fillContextMenu(to.own.get(), c_, tracks, actions, panel_->window());
    };
    const auto tracksOf = [](const Args& a, size_t i) {
        const auto* o = a[i].get<Object>();
        if (o) if (const auto h = std::dynamic_pointer_cast<Handle>(*o)) return std::vector{h->track};
        return a.object<HandleList>(i)->tracks();
    };
    m.method<ContextManager>("InitContext", [fill, tracksOf](ContextManager& c, const Args& a) { fill(c, tracksOf(a, 0)); return Value(); });
    m.method<ContextManager>("InitContextPlaylist", [this, fill](ContextManager& c, const Args&) { fill(c, playlistView()->selectedTracks()); return Value(); });
    m.method<ContextManager>("InitNowPlaying", [this, fill](ContextManager& c, const Args&) { fill(c, c_->track() ? std::vector{c_->track()} : std::vector<core::TrackRef>{}); return Value(); });
    m.method<ContextManager>("BuildMenu", [](ContextManager& c, const Args& a) { c.build(*a.object<MenuObject>(0), a.whole(1), a.whole(2, -1)); return Value(); });
    const auto later = [this](QAction* a) { QTimer::singleShot(0, this, [a = QPointer(a)] { if (a) a->trigger(); }); }; // not inside a call of the script, as it may open a dialog
    m.method<ContextManager>("ExecuteByID", [this](ContextManager& c, const Args& a) {
        QAction* action = c.at(a.whole(0));
        if (!action || !action->isEnabled()) return Value(false);
        if (picked != action && !harmless(action, c.own.get())) throw Error(QString("\"%1\" changes files, so the user has to choose it in a menu").arg(action->text()));
        const auto keep = std::shared_ptr<QMenu>(std::move(c.own)); // the script may forget the manager before it is run
        QTimer::singleShot(0, this, [keep, action = QPointer(action)] { if (action) action->trigger(); });
        return Value(true);
    });
    const auto context = [this, fill](const QString& command, const std::vector<core::TrackRef>& tracks) {
        const auto manager = std::make_shared<Manager>();
        fill(*manager, tracks);
        if (!manager->own) return Value(false);
        emit manager->own->aboutToShow();
        QAction* action = find(manager->own->actions(), command.split('/'));
        if (!action || !action->isEnabled()) return Value(false);
        if (!harmless(action, manager->own.get())) throw Error(QString("\"%1\" changes files, so the user has to choose it in a menu").arg(command));
        QTimer::singleShot(0, this, [manager, action = QPointer(action)] { if (action) action->trigger(); });
        return Value(true);
    };
    m.method("fb", "RunContextCommand", [this, context](const Args& a) { return context(a.text(0), c_->track() ? std::vector{c_->track()} : std::vector<core::TrackRef>{}); });
    m.method("fb", "RunContextCommandWithMetadb", [context, tracksOf](const Args& a) { return context(a.text(0), tracksOf(a, 1)); });

    // The main menu. What changes files there asks first
    const auto bar = [this]() -> QMenuBar* { return panel_ ? panel_->window()->findChild<QMenuBar*>() : nullptr; };
    const auto command = [bar](const QString& path) { auto* b = bar(); return b ? find(b->actions(), path.split('/')) : nullptr; };
    const auto run = [command, later](const QString& path) {
        QAction* a = command(path);
        if (!a || !a->isEnabled()) return false;
        later(a);
        return true;
    };
    m.method("fb", "RunMainMenuCommand", [run](const Args& a) { return Value(run(a.text(0))); });
    m.method("fb", "IsMainMenuCommandChecked", [command](const Args& a) {
        QAction* action = command(a.text(0));
        if (!action) throw Error("there is no command \"" + a.text(0).left(100) + "\"");
        return Value(action->isChecked());
    });
    for (auto [name, path] : std::initializer_list<std::pair<const char*, const char*>>{{"ShowPreferences", "File/Preferences"}, {"ShowConsole", "View/Console"}, {"AddFiles", "File/Add files"}, {"AddDirectory", "File/Add folder"},
             {"LoadPlaylist", "File/Load playlist"}, {"SavePlaylist", "File/Save playlist"}, {"Exit", "File/Exit"}})
        m.method("fb", name, [run, path = QString(path)](const Args&) { if (!run(path)) throw Error("there is no \"" + path + "\" in the menu"); return Value(); });
    m.get("fb", "AlwaysOnTop", [command] { auto* a = command("View/Always on top"); return Value(a && a->isChecked()); });
    m.set("fb", "AlwaysOnTop", [command, later](const Args& a) { if (auto* on = command("View/Always on top"); on && on->isChecked() != a.flag(0)) later(on); return Value(); });
    m.method("fb", "CreateMainMenuManager", [](const Args&) { return Value(std::make_shared<MainManager>()); });
    m.method<MainManager>("Init", [bar](MainManager& c, const Args& a) {
        const QString wanted = plain(a.text(0));
        if (auto* b = bar()) for (auto* top : b->actions()) if (top->menu() && plain(top->text()) == wanted) { c.shown = top->menu(); return Value(true); }
        return Value(false);
    });
    m.method<MainManager>("BuildMenu", [](MainManager& c, const Args& a) { c.build(*a.object<MenuObject>(0), a.whole(1), a.whole(2, -1)); return Value(); });
    m.method<MainManager>("ExecuteByID", [later](MainManager& c, const Args& a) {
        QAction* action = c.at(a.whole(0));
        if (!action || !action->isEnabled()) return Value(false);
        later(action);
        return Value(true);
    });

    m.method("fb", "ShowLibrarySearchUI", [this](const Args& a) {
        const QString query = a.text(0);
        QTimer::singleShot(0, this, [this, query] {
            if (!panel_) return;
            auto* d = new SearchDialog(c_, false, panel_->window());
            d->show();
            if (auto* line = d->findChild<QLineEdit*>()) line->setText(query);
        });
        return Value();
    });
    m.method("fb", "ShowPopupMessage", [this](const Args& a) { // one for each panel, and it says whose it is
        if (!panel_) return Value();
        const QString key = "script_message";
        auto* box = panel_->findChild<QMessageBox*>(key);
        if (!box) {
            box = new QMessageBox(panel_);
            box->setObjectName(key);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->setWindowModality(Qt::NonModal);
        }
        box->setTextFormat(Qt::PlainText);
        box->setWindowTitle(a.text(1, name()) + " (scripted panel)");
        box->setText(a.text(0).left(5000));
        box->show();
        return Value();
    });
}

} // namespace lv::ui::script
