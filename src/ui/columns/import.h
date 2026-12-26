// Turns a layout of Columns UI into one of ours, and says what is lost on the way.
#pragma once
#include "fcl.h"
#include "../library_actions.h"
#include "../look.h"
#include "../playlist_view.h"

#include <QDialog>
#include <QJsonObject>

#include <optional>

class QListWidget;

namespace lv::ui::columns {

struct Plan {
    QJsonObject layout;
    std::optional<std::vector<Column>> columns;
    std::optional<QString> groups; // a line for each level
    std::optional<Look> look;
    std::optional<QString> windowTitle, statusBar;
    std::optional<QStringList> bars; // toolbars by name, with | before those that begin a row
    std::vector<Pattern> filters;    // columns of Facets
    QStringList taken, missing;      // for the user
};
// dark: whether the desktop is, for those that follow it; now: what stays where the file says nothing
Plan plan(const fcl::File& file, size_t preset, bool dark, const Look& now);
void take(QSettings& settings, const Plan& plan); // into what is in use. "window/bars" is for MainWindow::adoptInterface()

fcl::File readFile(const QString& path); // throws std::runtime_error

// Shows what would be taken over and what not
class ImportDialog : public QDialog {
    Q_OBJECT

public:
    ImportDialog(const QString& name, fcl::File file, const Look& now, QWidget* parent = nullptr);
    const Plan& chosen() const { return plan_; }

private:
    void showPlan(size_t preset);
    const fcl::File file_;
    const Look now_;
    Plan plan_;
    QListWidget *taken_, *missing_;
};

} // namespace lv::ui::columns
