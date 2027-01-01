// What components have in the menus of the window.
#pragma once
#include "controller.h"

#include <QAction>
#include <QMenu>
#include <QPointer>

#include <map>
#include <set>

namespace lv::ui {

class ComponentMenus : public QObject {
    Q_OBJECT
public:
    struct Place { QMenu* menu = nullptr; QAction* before = nullptr; bool separated = false; }; // before: null for the end. separated: by a line above
    ComponentMenus(Controller* controller, std::map<QString, Place> places, QWidget* window); // by the names that components use, such as "File"

signals:
    void changed(); // there are others. Not when only a text or a tick is another one

private:
    void show();
    Controller* c_;
    QWidget* window_;
    std::map<QString, Place> places_;
    std::map<std::pair<QString, QString>, QAction*> actions_; // by component and id. They last, as buttons and keys hold on to them
    QList<QPointer<QObject>> around_; // lines and menus
};

} // namespace lv::ui
