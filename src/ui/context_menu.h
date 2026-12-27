// What a right-click on tracks offers, in lists and for the playing track in the notification area's
// menu, and the preferences page that chooses among it.
#pragma once
#include "controller.h"

#include <QWidget>

class QMenu;
class QTreeWidget;
class QTreeWidgetItem;

namespace lv::ui {

struct ContextItem {
    const char *id, *name;
    bool usual = true;             // shown until chosen otherwise
    std::vector<const char*> parts = {}; // of a menu of its own, by their names. More may come, such as presets
};
const std::vector<ContextItem>& contextItems(); // in their order
bool contextShown(const QSettings& s, const QString& id); // id: of one without parts, or "ID/PART"
bool contextShown(const QSettings& s, const QString& component, const bridge::TrackCommand& command);

// What depends on where the tracks are. Those that are missing are left out
struct ContextActions {
    std::function<void()> play, enqueue, unqueue, send, properties;
    bool keys = false; // shows the shortcuts of lists
};
// Menus that a component makes for the tracks are filled when they open. For whoever wants what is in one without opening it:
struct ComponentGroup { QString component, id; };
std::optional<ComponentGroup> componentGroup(const QMenu* menu);

// all: also what is not to be shown
void fillContextMenu(QMenu* menu, Controller* c, const std::vector<core::TrackRef>& tracks, const ContextActions& actions, QWidget* window, bool all = false);
void addContextPart(QMenu* menu, Controller* c, const std::vector<core::TrackRef>& tracks, const char* id, QWidget* window, bool all = false); // one with parts

class ContextMenuPage : public QWidget {
    Q_OBJECT

public:
    explicit ContextMenuPage(Controller* controller, QWidget* parent = nullptr);
    void apply();
    void reset();

private:
    void show(const std::function<bool(const QString& id, bool usual)>& on);
    Controller* c_;
    QTreeWidget* tree_;
};

} // namespace lv::ui
