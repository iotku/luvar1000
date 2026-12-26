#include "context_menu.h"
#include "audio/source.h"
#include "file_dialogs.h"
#include "playlist_view.h"

#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace lv::ui {

static constexpr const char* kKey = "context_menu"; // the ids of those that are not as usual

const std::vector<ContextItem>& contextItems() {
    static const std::vector<ContextItem> all{
        {"queue", "Add to playback queue"},
        {"unqueue", "Remove from playback queue"},
        {"clear_queue", "Clear playback queue"},
        {"play", "Play"},
        {"folder", "Open containing folder"},
        {"tagging", "Tagging", true, {"Attach picture", "Remove pictures...", "MP3 tag types..."}},
        {"files", "File Operations", true, {"Copy to...", "Move to...", "Rename to..."}},
        {"convert", "Convert", true, {"Quick convert", "Choose format and folder..."}},
        {"replaygain", "ReplayGain", true, {"Scan per-file track gain", "Scan selection as a single album", "Scan selection as albums (by tags)", "Remove ReplayGain information from files"}},
        {"statistics", "Playback Statistics", true, {"Rating", "Write to file tags", "Read from file tags", "Reset..."}},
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
bool contextShown(const QSettings& s, const QString& id) { return usual(id) != s.value(kKey).toStringList().contains(id); }

void addContextPart(QMenu* menu, Controller* c, const Tracks& tracks, const char* id, QWidget* window, bool all) {
    for (auto& i : contextItems()) {
        if (i.id != std::string_view(id)) continue;
        std::vector<const char*> hidden;
        if (!all) for (auto* part : i.parts) if (!contextShown(c->settings(), QString("%1/%2").arg(i.id, part))) hidden.push_back(part);
        if (hidden.size() == i.parts.size()) return;
        QMenu* m = menu->addMenu(i.name);
        const std::string_view which = id;
        (which == "tagging" ? addTaggingActions : which == "files" ? addFileActions : which == "convert" ? addConvertActions : which == "statistics" ? addStatisticsActions : addGainActions)(m, c, tracks, window);
        for (auto* a : m->actions()) if (std::any_of(hidden.begin(), hidden.end(), [&](auto* part) { return a->text().startsWith(part); })) a->setVisible(false);
        m->setEnabled(!tracks.empty() && (which == "statistics" || std::none_of(tracks.begin(), tracks.end(), [](auto& t) { return audio::isAddress(t->path); })));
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
        if (!i.parts.empty()) { addContextPart(menu, c, tracks, i.id, window, all); continue; }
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
    }
    show([this](const QString& id, bool) { return contextShown(c_->settings(), id); });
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
        (*i)->setCheckState(0, on(id, usual(id)) ? Qt::Checked : Qt::Unchecked);
    }
}
void ContextMenuPage::reset() { show([](const QString&, bool usual) { return usual; }); }
void ContextMenuPage::apply() {
    QStringList other;
    for (QTreeWidgetItemIterator i(tree_); *i; ++i) {
        const QString id = (*i)->data(0, Qt::UserRole).toString();
        if (!(*i)->childCount() && ((*i)->checkState(0) == Qt::Checked) != usual(id)) other.append(id);
    }
    if (other.isEmpty()) c_->settings().remove(kKey);
    else c_->settings().setValue(kKey, other);
}

} // namespace lv::ui
