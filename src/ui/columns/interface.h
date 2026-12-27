// The second interface, "Columns". It is made of the same panels, but has a layout, columns, groups, colours and fonts of its own.
//
// What is in use is where it always was in the settings. That of the other interface waits under "interfaces/...".
#pragma once
#include <QJsonObject>
#include <QSettings>

namespace lv::ui::columns {

bool active(const QSettings& settings);
// Keeps what is in use, and brings back what the other one had. The window has to take it over, see MainWindow::adoptInterface()
void switchTo(QSettings& settings, bool columns);
void begin(QSettings& settings); // as Columns is at first

// Before an import into the interface in use, and back. Each has its own
void keepForUndo(QSettings& settings);
bool canUndo(const QSettings& settings);
void undoImport(QSettings& settings);

} // namespace lv::ui::columns
