// What can be done with tracks chosen in a view of the library.
#pragma once
#include "controller.h"

class QMenu;
class QMimeData;

namespace lv::ui {

using Tracks = std::vector<core::TrackRef>;

void sendToCurrent(Controller* c, const Tracks& tracks, const QString& name); // replaces the active playlist; name: of a new one, if that cannot be changed
void addToCurrent(Controller* c, const Tracks& tracks, const QString& name);
void sendToNew(Controller* c, const Tracks& tracks, const QString& name);
void fillLibraryMenu(QMenu* menu, Controller* c, const Tracks& tracks, const QString& name, QWidget* window);
QMimeData* dragged(const Tracks& tracks);

} // namespace lv::ui
