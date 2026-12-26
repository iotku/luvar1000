// Properties, search, preferences.
#pragma once
#include "controller.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QStackedWidget;
class QTreeWidgetItem;
class QTableWidget;
class QTreeWidget;

namespace lv::ui {

class ComponentPage;
class LayoutView;
class TrackView;

struct Property { QString name, value; bool mixed = false; };
std::vector<Property> metadata(const std::vector<core::TrackRef>& tracks); // the common fields, also if empty, then the others
std::vector<Property> details(const std::vector<core::TrackRef>& tracks);  // files and audio

// Shows and edits the tags of one or more files.
class PropertiesDialog : public QDialog {
    Q_OBJECT

public:
    PropertiesDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent);
    void apply(); // writes what was edited

private:
    void addRow(const QString& name, const QString& value, bool mixed);
    Controller* c_;
    const std::vector<core::TrackRef> tracks_;
    QTableWidget* table_;
};

// Searches the library, or the active playlist.
class SearchView : public QWidget {
    Q_OBJECT

public:
    SearchView(Controller* controller, bool playlist, QWidget* parent = nullptr); // playlist: searches the active one, otherwise the library

private:
    void search();
    Controller* c_;
    const bool playlist_;
    QLineEdit* query_;
    QLabel* note_;
    TrackView* results_;
    std::vector<size_t> rows_; // of the results, in the playlist
};
class SearchDialog : public QDialog {
    Q_OBJECT

public:
    SearchDialog(Controller* controller, bool playlist, QWidget* parent);
};

// Whole layouts and colours to choose from, seen at once in the window behind.
class QuickSetup : public QDialog {
    Q_OBJECT

public:
    QuickSetup(Controller* controller, LayoutView* layout, QWidget* parent);
};

// What bit-perfect output needs, in two columns: what is not met is red. Tooltips tell more.
class NeedsView : public QWidget {
    Q_OBJECT

public:
    explicit NeedsView(QWidget* parent = nullptr);
    void show(const std::vector<Controller::Need>& needs);

private:
    std::vector<QLabel*> labels_;
};

class PreferencesDialog : public QDialog {
    Q_OBJECT

public:
    PreferencesDialog(Controller* controller, QWidget* parent);
    void showPage(const QString& name);

signals:
    void displayChanged();
    void albumListWanted();

private:
    void showComponentPages(); // in the tree, where each component puts its own
    QWidget* displayPage();
    QWidget* lookPage();
    QWidget* networkPage();
    QWidget* backgroundPage();
    QWidget* libraryPage();
    QWidget* playbackPage();
    QWidget* outputPage();
    Controller* c_;
    QTreeWidget* pages_;
    QStackedWidget* stack_;
    ComponentPage* componentPage_; // whichever is selected
    QLabel* branch_ = nullptr;     // for what only holds others
    std::vector<std::function<void()>> apply_; // one per page
};

QIcon helpIcon(); // a question mark
void showQueryHelp(QWidget* parent);

} // namespace lv::ui
