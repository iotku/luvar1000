// Turns a theme of the original's Default User Interface into one of ours, and says what is lost on the way.
#pragma once
#include "columns/import.h"
#include "fth.h"

#include <set>

namespace lv::ui {

struct Here { // what the player has
    Look look;  // stays where the file says nothing
    QSize room; // of the layout in the window, for the sizes
    QStringList views; // of the album list
    std::set<QString> panels; // of installed components, by their id
};
Here here(Controller& controller, QSize room);
columns::Plan plan(const fth::File& file, const Here& here);
const char* commandOf(const fcl::Guid& guid); // of a button; null if it is not known
QStringList buttonsKnown(); // the commands that buttons can become
columns::Source sourceOf(const QString& name, fth::File file, const Here& here);

} // namespace lv::ui
