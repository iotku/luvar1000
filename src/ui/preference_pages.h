// Pages of the preferences that have no better place.
#pragma once
#include "controller.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QTableWidget;
class QTreeWidget;

namespace lv::ui {

// Names with their patterns, in an order. For the columns of a playlist also their widths and sides, and whether they are shown.
class PatternTable : public QWidget {
    Q_OBJECT

public:
    struct Row { QString name, pattern; int width = 100; bool right = false, centre = false, shown = true; QString sort = {}, style = {}, lists = {}; bool except = false, pinned = false; };
    PatternTable(const char* name, bool columns, int most = 100, int least = 1, QWidget* parent = nullptr);
    ~PatternTable() override;
    void setRows(const std::vector<Row>& rows);
    std::vector<Row> rows() const; // without empty ones
    void addScripts(); // below it, the pattern for sorting, the script for colours and the playlists of the chosen column
    void setFresh(const QString& pattern) { fresh_ = pattern; } // what Add begins with

signals:
    void changed();

private:
    void add(const Row& row);
    void move(int by);
    QTableWidget* table_;
    const bool columns_;
    QString fresh_;
};

class PlaylistViewPage : public QWidget {
    Q_OBJECT

public:
    explicit PlaylistViewPage(Controller* controller, QWidget* parent = nullptr);
    void apply();
    void reset();

private:
    Controller* c_;
    void load();
    QStringList state() const;
    QStringList loaded_; // as in the settings, or as they were applied
    bool covers() const;  // whether that column is shown
    void chooseGrouping(const QString& pattern);
    bool covered_ = false, byDefault_ = false; // whether covers() was so before the user changed it; whether the default for it is wanted again
    void showGroupings(); // to choose from
    PatternTable *columns_, *schemes_;
    QComboBox* grouping_;
    QLineEdit* group_;
    QPlainTextEdit* script_ = nullptr; // for the colours of all columns, there only
    QPlainTextEdit* levels_ = nullptr; // instead of both in the Columns interface
};

// Of the album list or of Facets: what it shows, what clicks do, and the playlist for what is selected
class LibraryViewPage : public QWidget {
    Q_OBJECT

public:
    enum class Kind { AlbumList, Facets };
    LibraryViewPage(Controller* controller, Kind kind, QWidget* parent = nullptr);
    void apply();
    void reset();

private:
    QString key(const char* name) const;
    Controller* c_;
    const Kind kind_;
    PatternTable* patterns_;
    QComboBox *double_, *middle_;
    QCheckBox *send_, *activate_, *counts_ = nullptr;
    std::vector<std::pair<QString, QCheckBox*>> sections_; // above All Music
    QLineEdit* list_;
};

// What other programs, above all the file manager, do with this one
class ShellPage : public QWidget {
    Q_OBJECT

public:
    explicit ShellPage(Controller* controller, QWidget* parent = nullptr);
    void apply();
    void reset();

private:
    void showTypes();
    Controller* c_;
    QRadioButton *add_, *replace_, *send_;
    QLineEdit* list_;
    QCheckBox* front_;
    QTreeWidget* types_;
    bool canChange_ = false; // which files open with the program
};

// What is in the desktop's password store of ours, never the passwords themselves
class SavedPasswordsPage : public QWidget {
    Q_OBJECT

public:
    explicit SavedPasswordsPage(Controller* controller, QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent* e) override;

private:
    void reload();
    void show(Secrets::Result result, const std::vector<SecretKey>& keys);
    Controller* c_;
    QTreeWidget* list_;
    QPushButton *remove_, *unlock_;
    QLabel* note_;
    std::vector<SecretKey> keys_; // in the list
};

} // namespace lv::ui
