// Keyboard shortcuts of what is in the main menu and a little more, which the user can change.
#pragma once
#include "controller.h"

#include <QKeySequence>
#include <QWidget>

class QAction;
class QLabel;
class QMenuBar;
class QPushButton;
class QTreeWidget;

namespace lv::ui {

class GlobalKeys;

struct Command { QString name; QAction* action; QKeySequence standard; }; // name: such as "Edit / Sort / Reverse"

// The window's commands. The first call names them, and must come before any key is changed.
std::vector<Command> commands(QWidget* window);
void nameCommands(QMenuBar* menus);
QString commandNow(const QString& saved); // the name that a command has now, for settings of older versions
void loadShortcuts(QWidget* window, Controller* c); // as the user set them

class ShortcutsPage : public QWidget {
    Q_OBJECT

public:
    ShortcutsPage(Controller* controller, QWidget* window, GlobalKeys* global = nullptr, QWidget* parent = nullptr);
    void assign(const QString& command, const QKeySequence& key); // taken away from whatever has it
    void apply();
    void reset();

private:
    void reload();
    void showGlobal();
    Controller* c_;
    QWidget* window_;
    GlobalKeys* global_;
    QTreeWidget* list_;
    QLabel* desktop_;     // what it says
    QPushButton* ask_;
    std::map<QString, QKeySequence> keys_;
};

} // namespace lv::ui
