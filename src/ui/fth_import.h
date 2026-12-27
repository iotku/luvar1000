// Turns a theme of the original's Default User Interface into one of ours, and says what is lost on the way.
#pragma once
#include "columns/import.h"
#include "fth.h"

namespace lv::ui {

// now: what stays where the file says nothing; room: of the layout in the window, for the sizes
columns::Plan plan(const fth::File& file, const Look& now, QSize room);
columns::Source sourceOf(const QString& name, fth::File file, const Look& now, QSize room);

} // namespace lv::ui
