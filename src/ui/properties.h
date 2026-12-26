// What is known about tracks, and editing it: the Properties dialog and what it is made of.
#pragma once
#include "controller.h"

#include <QDialog>
#include <QStringList>

class QComboBox;
class QMenu;
class QTableWidget;

namespace lv::ui {

class GainPage;
class PicturesPage;

struct Property { QString name, value; bool mixed = false; };
std::vector<Property> metadata(const std::vector<core::TrackRef>& tracks); // the common fields, also if empty, then the others
struct Section { const char* name; std::vector<Property> all; };
constexpr const char* kSections[] = {"Location", "General", "ReplayGain", "Playback Statistics"};
std::vector<Section> details(const std::vector<core::TrackRef>& tracks); // of those, the ones that have something to say

std::vector<std::string> splitValues(const std::string& name, const QString& text); // of a field, as they are written: separated by ;

// Reads fields out of a text such as a file name, by a pattern such as "%artist% - %title%". %% matches anything and is
// left out. Nothing if the text does not fit.
std::optional<std::map<QString, QString>> readFields(const QString& pattern, const QString& text);
// Track numbers and how many there are, counting the tracks of each folder in the order that they have
std::vector<std::pair<int, int>> numbered(const std::vector<core::TrackRef>& tracks);

// Shows and edits the tags of one or more files.
class PropertiesDialog : public QDialog {
    Q_OBJECT

public:
    PropertiesDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent);
    void apply(); // writes what was edited
    void fillTools(QMenu* menu); // for the fields that are selected, and for all
    void setValues(const QString& name, const QStringList& values); // of each track, by the name of the field, which is added if it is new

private:
    struct Field { QString name; QStringList before, now; }; // of each track, several values as one text
    int row(const QString& name); // of a field, which is added if it is not there
    void addRow(const Field& field);
    void showRow(int row);
    void edited(int row, int column);
    void edit(int row); // in a window of its own: for all, or for each track
    std::vector<int> chosen() const;
    void clearChosen();
    void copy() const;
    void paste();
    void fillFrom(); // asks for a pattern
    bool each() const { return tracks_.size() == files_; } // whether tracks can differ: those in one file have its tags in common
    Controller* c_;
    const std::vector<core::TrackRef> tracks_;
    size_t files_ = 0;
    std::vector<Field> fields_; // as the rows
    QTableWidget* table_;
    PicturesPage* pictures_;
    GainPage* gains_;
};

// Fills fields from the name of each file, or from other fields
class FillDialog : public QDialog {
    Q_OBJECT

public:
    FillDialog(Controller* controller, const std::vector<core::TrackRef>& tracks, QWidget* parent);
    std::map<QString, QStringList> values() const; // by field, for each track. A null one stays as it is

private:
    void preview();
    Controller* c_;
    const std::vector<core::TrackRef> tracks_;
    QComboBox *source_, *pattern_;
    QTableWidget* list_;
    std::vector<std::optional<std::map<QString, QString>>> found_;
};

} // namespace lv::ui
