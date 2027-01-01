#include "component_menus.h"

#include <algorithm>

namespace lv::ui {

ComponentMenus::ComponentMenus(Controller* controller, std::map<QString, Place> places, QWidget* window) : QObject(window), c_(controller), window_(window), places_(std::move(places)) {
    for (auto signal : {&Controller::componentsChanged, &Controller::mainCommandsChanged}) connect(c_, signal, this, &ComponentMenus::show);
    show();
}

static bool shownElsewhere(const components::Offer& o, const std::string& name) { // some also have a command for a panel or a library, which has its entry already
    return std::any_of(o.visuals.begin(), o.visuals.end(), [&](auto& v) { return v.name == name; }) || std::find(o.viewers.begin(), o.viewers.end(), name) != o.viewers.end();
}

void ComponentMenus::show() {
    for (auto& a : around_) if (a) { if (auto* m = qobject_cast<QMenu*>(a)) m->menuAction()->setVisible(false); a->deleteLater(); }
    around_.clear();
    for (auto& [key, a] : actions_) for (auto& [name, p] : places_) p.menu->removeAction(a);

    std::set<std::pair<QString, QString>> there;
    std::set<QString> separated;
    std::map<QString, QMenu*> menus; // by all the names up to it
    bool others = false;
    for (auto& o : c_->offers())
        for (auto& m : o.main) {
            const auto place = m.menu.empty() ? places_.end() : places_.find(qt(m.menu[0]));
            if (place == places_.end() || shownElsewhere(o, m.name)) continue;
            const auto& [top, before, line] = place->second;
            const std::pair key{qt(o.component.name), qt(m.id)};
            if (!there.insert(key).second) continue;
            QAction*& a = actions_[key];
            if (!a) {
                a = new QAction(window_);
                connect(a, &QAction::triggered, c_, [c = c_, key] { c->runMain(key.first, key.second); });
                others = true;
            }
            QStringList names;
            for (auto& n : m.menu) names.append(qt(n));
            QString name = names.join(" / ") + " / " + qt(m.name);
            a->setProperty("command", name.remove("..."));
            a->setText(qt(m.text).replace("&", "&&"));
            a->setStatusTip(qt(m.about));
            a->setCheckable(m.flags & bridge::MenuEntry::Checked);
            a->setChecked(m.flags & bridge::MenuEntry::Checked);
            if (m.flags & bridge::MenuEntry::Hidden) continue;
            if (line && separated.insert(names[0]).second) around_.append(top->insertSeparator(before));
            QMenu* in = top;
            QString path = names[0];
            for (qsizetype i = 1; i < names.size(); ++i) {
                path += '\n' + names[i];
                QMenu*& next = menus[path];
                if (!next) {
                    next = new QMenu(QString(names[i]).replace("&", "&&"), in);
                    if (in == top) top->insertMenu(before, next); else in->addMenu(next);
                    around_.append(next);
                }
                in = next;
            }
            in->insertAction(in == top ? before : nullptr, a);
        }
    for (auto i = actions_.begin(); i != actions_.end();) {
        if (there.count(i->first)) { ++i; continue; }
        i->second->deleteLater();
        i->second->setProperty("command", {}); // it is not one any more
        i = actions_.erase(i);
        others = true;
    }
    if (others) emit changed();
}

} // namespace lv::ui
