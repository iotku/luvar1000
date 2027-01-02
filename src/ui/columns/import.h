// Turns a layout of Columns UI into one of ours, and says what is lost on the way.
#pragma once
#include "fcl.h"
#include "../library_actions.h"
#include "../look.h"
#include "../playlist_view.h"

#include <QDialog>
#include <QJsonObject>

#include <functional>
#include <optional>
#include <set>

class QListWidget;

namespace lv::ui::columns {

struct Plan {
    QJsonObject layout;
    std::optional<std::vector<Column>> columns;
    std::vector<Column> hidden;    // to choose in the menu of the headers
    std::optional<QString> groups; // a line for each level
    std::optional<QString> style;  // the script for colours of the playlist
    std::optional<Look> look;
    std::optional<QString> windowTitle, statusBar;
    QStringList buttons; // of the toolbar "Playback buttons", if that is among bars; none: the standard ones
    std::optional<QStringList> bars; // toolbars by name, with | before those that begin a row
    QJsonObject barWidths; // by their names
    std::vector<Pattern> filters;    // columns of Facets
    std::optional<bool> fit;         // the columns share the width of the playlist
    QStringList taken, missing;      // for the user
};
// dark: whether the desktop is, for those that follow it; now: what stays where the file says nothing
// panels: of installed components, by their id
Plan plan(const fcl::File& file, size_t preset, bool dark, const Look& now, const std::set<QString>& panels = {});
void take(QSettings& settings, const Plan& plan); // into what is in use. "window/bars" is for MainWindow::adoptInterface()

// For readers of other files, too
void check(const QString& what, const QString& pattern, QStringList& missing); // for functions that would show as a mistake
QString named(const std::string& text, const QString& otherwise);
QString patternOf(const QString& what, const QString& pattern, QStringList& missing, const QString& variables = "", bool colours = false); // without fonts, and without colours if not wanted
QString fontOf(const QString& family, double points, int weight, bool italic, QStringList& missing);

fcl::Bytes bytesOf(const QString& path); // throws std::runtime_error

struct Source { // a file, for the dialog
    QString heading, where; // where: what is changed
    QStringList presets;    // if there is a choice
    size_t active = 0;
    std::function<Plan(size_t preset)> plan;
};
Source sourceOf(const QString& name, fcl::File file, const Look& now, const std::set<QString>& panels = {});

// Shows what would be taken over and what not
class ImportDialog : public QDialog {
    Q_OBJECT

public:
    explicit ImportDialog(Source source, QWidget* parent = nullptr);
    const Plan& chosen() const { return plan_; }

private:
    void showPlan(size_t preset);
    const Source source_;
    Plan plan_;
    QListWidget *taken_, *missing_;
};

} // namespace lv::ui::columns
