#include "context_menu.h"
#include "audio/source.h"
#include "file_dialogs.h"
#include "playlist_view.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>

namespace lv::ui {

static constexpr const char* kComponents = "components";
static constexpr const char* kKey = "context_menu"; // the ids of those that are not as usual

const std::vector<ContextItem>& contextItems() {
    static const std::vector<ContextItem> all{
        {"queue", "Add to playback queue"},
        {"unqueue", "Remove from playback queue"},
        {"clear_queue", "Clear playback queue"},
        {"play", "Play"},
        {"folder", "Open containing folder"},
        {"tagging", "Tagging", true, {"MP3 tag types...", "Attach pictures", "Remove pictures", "Remove all pictures..."}},
        {"files", "File Operations", true, {"Copy to...", "Move to...", "Rename to...", "Delete file"}},
        {"convert", "Convert", true, {"Quick convert", "Choose format and folder...", "Video of a visualization..."}},
        {"utilities", "Utilities", true, {"Verify integrity", "Save as playlist...", "Decoding speed test"}},
        {"replaygain", "ReplayGain", true, {"Scan per-file track gain", "Scan as a single album", "Scan as albums (by tags)", "Remove ReplayGain information from files"}},
        {"statistics", "Playback Statistics", true, {"Rating", "Write to file tags", "Read from file tags", "Reset..."}},
        {kComponents, "Commands of components"}, // has those as parts
        {"names", "Copy names", false},
        {"new_playlist", "Send to new playlist", false},
        {"properties", "Properties"},
    };
    return all;
}
static bool usual(const QString& id) {
    for (auto& i : contextItems()) if (id == i.id) return i.usual;
    return true; // parts
}
static bool isShown(const QSettings& s, const QString& id, bool usual) {
    static const std::map<QString, QString> before{ // what older versions called them
        {"tagging/Attach pictures", "tagging/Attach picture"}, {"tagging/Remove all pictures...", "tagging/Remove pictures..."}, {"convert/Video of a visualization...", "convert/Video of a visualisation..."},
        {"replaygain/Scan as a single album", "replaygain/Scan selection as a single album"}, {"replaygain/Scan as albums (by tags)", "replaygain/Scan selection as albums (by tags)"}};
    const QStringList other = s.value(kKey).toStringList();
    const auto old = before.find(id);
    return usual != (other.contains(id) || (old != before.end() && other.contains(old->second)));
}
bool contextShown(const QSettings& s, const QString& id) { return isShown(s, id, usual(id)); }
static QString idOf(const QString& component, const bridge::TrackCommand& c) { return QString("%1/%2/%3").arg(kComponents, component, qt(c.id)); }
bool contextShown(const QSettings& s, const QString& component, const bridge::TrackCommand& c) { return isShown(s, idOf(component, c), c.usual); }

static constexpr const char* kGroup = "component_group";
std::optional<ComponentGroup> componentGroup(const QMenu* menu) {
    const QStringList at = menu->property(kGroup).toStringList();
    if (at.size() != 2) return {};
    return ComponentGroup{at[0], at[1]};
}
static QString plain(QString s) { return s.replace("&", "&&"); }
static void addEntries(QMenu* menu, const std::vector<bridge::MenuEntry>& entries, const bridge::MenuWay& before, const std::function<void(const bridge::MenuWay&)>& run) {
    using E = bridge::MenuEntry;
    for (size_t i = 0; i < entries.size(); ++i) {
        const E& e = entries[i];
        if (e.flags & E::Hidden) continue;
        if (e.flags & E::Separator) { menu->addSeparator(); continue; }
        bridge::MenuWay way = before;
        way.push_back({uint32_t(i), e.text});
        QAction* a;
        if (!e.entries.empty()) {
            QMenu* m = menu->addMenu(plain(qt(e.text)));
            addEntries(m, e.entries, way, run);
            a = m->menuAction();
        } else a = menu->addAction(plain(qt(e.text)), menu, [run, way] { run(way); });
        a->setEnabled(!(e.flags & E::Off));
        if (!(e.flags & E::Checked) || !e.entries.empty()) continue;
        a->setCheckable(true);
        a->setChecked(true);
        if (e.flags & E::Radio) (new QActionGroup(a))->addAction(a); // for the round mark
    }
}
static QMenu* addGroup(QMenu* to, Controller* c, const QString& component, const bridge::TrackCommand& command, const Tracks& tracks) {
    QMenu* m = to->addMenu(plain(qt(command.name)));
    m->setProperty(kGroup, QStringList{component, qt(command.id)});
    m->addAction("Loading...")->setEnabled(false); // an empty menu would not open
    QObject::connect(m, &QMenu::aboutToShow, c, [m, c, component, id = qt(command.id), tracks] {
        if (m->property("asked").toBool()) return;
        m->setProperty("asked", true);
        c->listEntries(component, id, tracks, [m = QPointer<QMenu>(m), c = QPointer<Controller>(c), component, id, tracks](const std::vector<bridge::MenuEntry>& entries, const QString& problem) {
            if (!m || !c) return;
            const auto old = m->actions();
            addEntries(m, entries, {}, [c, component, id, tracks](const bridge::MenuWay& way) { if (c) c->runCommand(component, id, tracks, way); });
            if (m->actions().size() == old.size()) m->addAction(problem.isEmpty() ? "Nothing for these tracks" : plain(problem))->setEnabled(false);
            for (auto* a : old) { m->removeAction(a); a->deleteLater(); } // last, so that the menu is never empty
            if (!problem.isEmpty()) m->setProperty("asked", false); // again next time
        });
    });
    return m;
}

// Each goes where the component wants it, also into menus of ours
static void addCommands(QMenu* menu, Controller* c, const Tracks& tracks, bool all) {
    for (auto& o : c->offers()) {
        const QString component = qt(o.component.name);
        for (auto& command : o.commands) {
            if (!all && !contextShown(c->settings(), component, command)) continue;
            QMenu* to = menu;
            for (auto& m : command.menu) {
                const QString name = plain(qt(m));
                const auto actions = to->actions();
                const auto there = std::find_if(actions.begin(), actions.end(), [&](auto* a) { return a->menu() && a->text() == name && a->isEnabled() && !componentGroup(a->menu()); });
                if (there != actions.end()) { to = (*there)->menu(); continue; }
                to = to->addMenu(name);
                to->setToolTipsVisible(true);
            }
            QAction* a = command.group ? addGroup(to, c, component, command, tracks)->menuAction() : to->addAction(plain(qt(command.name)), c, [c, component, id = qt(command.id), tracks] { c->runCommand(component, id, tracks); });
            a->setToolTip(qt(command.about).toHtmlEscaped());
            a->setEnabled(!tracks.empty());
        }
    }
}

void addContextPart(QMenu* menu, Controller* c, const Tracks& tracks, const char* id, QWidget* window, bool all) {
    if (id == std::string_view(kComponents)) return addCommands(menu, c, tracks, all);
    for (auto& i : contextItems()) {
        if (i.id != std::string_view(id)) continue;
        std::vector<const char*> hidden;
        if (!all) for (auto* part : i.parts) if (!contextShown(c->settings(), QString("%1/%2").arg(i.id, part))) hidden.push_back(part);
        if (hidden.size() == i.parts.size()) return;
        QMenu* m = menu->addMenu(i.name);
        const std::string_view which = id;
        (which == "tagging" ? addTaggingActions : which == "files" ? addFileActions : which == "convert" ? addConvertActions : which == "utilities" ? addUtilityActions : which == "statistics" ? addStatisticsActions : addGainActions)(m, c, tracks, window);
        for (auto* a : m->actions()) if (std::any_of(hidden.begin(), hidden.end(), [&](auto* part) { return a->text().startsWith(part); })) a->setVisible(false);
        const auto without = [&](auto what) { return std::none_of(tracks.begin(), tracks.end(), [&](auto& t) { return what(t->path); }); };
        m->setEnabled(!tracks.empty() && (which == "statistics" || which == "utilities" || (which == "convert" || which == "files" ? without(audio::isStream) : without(audio::isAddress)))); // radio has no end
    }
}

void fillContextMenu(QMenu* menu, Controller* c, const Tracks& tracks, const ContextActions& actions, QWidget* window, bool all) {
    const bool any = !tracks.empty(), local = any && std::none_of(tracks.begin(), tracks.end(), [](auto& t) { return audio::isAddress(t->path); });
    const auto add = [&](const ContextItem& i, const std::function<void()>& run, const char* key = "") {
        QAction* a = menu->addAction(i.name, c, run);
        a->setEnabled(any);
        if (actions.keys && *key) { a->setShortcut(QKeySequence(key)); a->setShortcutContext(Qt::WidgetShortcut); }
        return a;
    };
    for (auto& i : contextItems()) {
        const std::string_view id = i.id;
        if (!i.parts.empty() || id == kComponents) { addContextPart(menu, c, tracks, i.id, window, all); continue; }
        if (!all && !contextShown(c->settings(), i.id)) continue;
        if (id == "queue" && actions.enqueue) add(i, actions.enqueue, "Q");
        else if (id == "unqueue" && actions.unqueue) add(i, actions.unqueue);
        else if (id == "clear_queue" && !c->lists().queue().empty()) add(i, [c] { c->lists().clearQueue(); c->edited(); })->setEnabled(true);
        else if (id == "play" && actions.play) add(i, actions.play);
        else if (id == "folder") add(i, [t = any ? tracks[0] : nullptr] { openFolderOf(*t); })->setEnabled(local);
        else if (id == "names") add(i, [tracks] {
            static const core::TitleFormat name("[%artist% - ]%title%");
            QStringList lines;
            for (auto& t : tracks) lines.append(qt(name(*t)));
            QApplication::clipboard()->setText(lines.join('\n'));
        });
        else if (id == "new_playlist" && actions.send) add(i, actions.send);
        else if (id == "properties" && actions.properties) {
            if (!menu->isEmpty()) menu->addSeparator();
            add(i, actions.properties, "Alt+Return");
        }
    }
}

// Preferences

static constexpr int kUsual = Qt::UserRole + 1; // set for commands of components
static bool usualOf(const QTreeWidgetItem* i) { const QVariant v = i->data(0, kUsual); return v.isValid() ? v.toBool() : usual(i->data(0, Qt::UserRole).toString()); }

ContextMenuPage::ContextMenuPage(Controller* controller, QWidget* parent) : QWidget(parent), c_(controller), tree_(new QTreeWidget) {
    tree_->setObjectName("context_menu");
    tree_->setHeaderHidden(true);
    for (auto& i : contextItems()) {
        auto* item = new QTreeWidgetItem(tree_, {i.name});
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | (i.parts.empty() ? Qt::ItemFlags() : Qt::ItemIsAutoTristate));
        item->setData(0, Qt::UserRole, i.id);
        for (auto* part : i.parts) {
            auto* p = new QTreeWidgetItem(item, {part});
            p->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            p->setData(0, Qt::UserRole, QString("%1/%2").arg(i.id, part));
        }
        if (i.id != std::string_view(kComponents)) continue;
        for (auto& o : c_->offers())
            for (auto& command : o.commands) {
                QStringList name;
                for (auto& m : command.menu) name.append(qt(m));
                auto* p = new QTreeWidgetItem(item, {(name << qt(command.name)).join(" / ")});
                p->setToolTip(0, qt(o.component.name));
                p->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
                p->setData(0, Qt::UserRole, idOf(qt(o.component.name), command));
                p->setData(0, kUsual, command.usual);
            }
        if (item->childCount()) item->setFlags(item->flags() | Qt::ItemIsAutoTristate);
        else delete item;
    }
    show([this](const QString& id, bool usual) { return isShown(c_->settings(), id, usual); });
    auto* note = new QLabel("What a right-click on tracks offers, also for the playing one in the notification area's menu. "
                            "Hold Shift while right-clicking to see all of it.");
    note->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(note);
    layout->addWidget(tree_, 1);
}
void ContextMenuPage::show(const std::function<bool(const QString&, bool)>& on) {
    for (QTreeWidgetItemIterator i(tree_); *i; ++i) {
        if ((*i)->childCount()) continue; // it follows its parts
        const QString id = (*i)->data(0, Qt::UserRole).toString();
        (*i)->setCheckState(0, on(id, usualOf(*i)) ? Qt::Checked : Qt::Unchecked);
    }
}
void ContextMenuPage::reset() { show([](const QString&, bool usual) { return usual; }); }
void ContextMenuPage::apply() {
    QStringList other;
    for (QTreeWidgetItemIterator i(tree_); *i; ++i) {
        const QString id = (*i)->data(0, Qt::UserRole).toString();
        if (!(*i)->childCount() && ((*i)->checkState(0) == Qt::Checked) != usualOf(*i)) other.append(id);
    }
    if (other.isEmpty()) c_->settings().remove(kKey);
    else c_->settings().setValue(kKey, other);
}

} // namespace lv::ui
