// Keyboard shortcuts of the main menu, which the user can change.
#pragma once
#include "controller.h"

#include <QKeySequence>
#include <QWidget>

class QAction;
class QMenuBar;
class QTreeWidget;

namespace lv::ui {

struct Command { QString name; QAction* action; QKeySequence standard; }; // name: such as "Edit / Sort / Reverse"

// The window's commands. The first call names them, and must come before any key is changed.
std::vector<Command> commands(QWidget* window);
void nameCommands(QMenuBar* menus);
void loadShortcuts(QWidget* window, Controller* c); // as the user set them

class ShortcutsPage : public QWidget {
    Q_OBJECT

public:
    ShortcutsPage(Controller* controller, QWidget* window, QWidget* parent = nullptr);
    void assign(const QString& command, const QKeySequence& key); // taken away from whatever has it
    void apply();

private:
    void reload();
    Controller* c_;
    QWidget* window_;
    QTreeWidget* list_;
    std::map<QString, QKeySequence> keys_;
};

} // namespace lv::ui
