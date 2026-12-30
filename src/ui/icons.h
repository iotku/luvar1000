// Icons of commands, for toolbar buttons. Drawn here so that they fit any palette, and are there without an icon theme.
#pragma once
#include <QIcon>

namespace lv::ui {

QIcon commandIcon(const QString& command, const QColor& colour); // by the names of commands(); none if there is no picture of it, so that its name is shown

} // namespace lv::ui
