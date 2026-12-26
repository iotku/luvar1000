// Properties, search, preferences.
#pragma once
#include "controller.h"

#include <QDialog>
#include <QTimer>

class QComboBox;
class QRadioButton;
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

// The output device: which sound server, and one of its devices.
class DevicePicker : public QWidget {
    Q_OBJECT

public:
    DevicePicker(const std::vector<audio::Device>& devices, const QString& current, QWidget* parent = nullptr);
    QString name() const; // as in the settings
    void choose(const QString& name); // adds it if it is not there
    void setDevices(const std::vector<audio::Device>& devices); // what is chosen stays so
    void setHidden(const QStringList& names); // not to be listed, but for the chosen one
    static QString label(const audio::Device& device);
    bool pipewire() const { return at_ == 0; }

signals:
    void changed();

private:
    struct Item { QString text, name; };
    struct Server { QRadioButton* button; std::vector<Item> items; int chosen = 0; };
    size_t serverOf(const QString& name) const;
    void list(size_t server);
    QStringList hidden_;
    std::vector<Server> servers_; // PipeWire, ALSA, JACK
    size_t at_ = 0;
    QComboBox* devices_;
};

// What is set for each device: whether it can be chosen, and what goes with it
class DevicesPage : public QWidget {
    Q_OBJECT

public:
    DevicesPage(Controller* controller, const std::vector<audio::Device>& devices, QWidget* parent = nullptr);
    void setDevices(std::vector<audio::Device> devices); // what is set stays so
    void apply();
    void reset() { show({}); }

signals:
    void hidden(const QStringList& names); // of those that are, after apply()

protected:
    void showEvent(QShowEvent* e) override;

private:
    void show(const std::map<QString, Controller::DeviceOptions>& options);
    std::map<QString, Controller::DeviceOptions> chosen() const;
    void fill(std::vector<audio::Device> devices, const std::map<QString, Controller::DeviceOptions>& options);
    Controller* c_;
    std::vector<audio::Device> devices_;
    QTreeWidget* list_;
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
    void importWanted();
    void undoImportWanted();
    void interfaceWanted(bool columns); // after displayChanged(); the pages then belong to the other one

protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    void lookForDevices(); // in another thread, and shows them
    DevicePicker* device_ = nullptr;
    DevicesPage* devices_ = nullptr;
    std::vector<audio::Device> found_; // shown now
    QTimer look_;
    bool looking_ = false;
    void showComponentPages(); // in the tree, where each component puts its own
    QWidget* displayPage();
    QWidget* standardPage(); // Default User Interface
    QWidget* lookPage();
    QWidget* networkPage();
    QWidget* backgroundPage();
    QWidget* libraryPage();
    QWidget* playbackPage();
    QWidget* outputPage(const std::vector<audio::Device>& found, DevicesPage* devices);
    Controller* c_;
    QTreeWidget* pages_;
    QStackedWidget* stack_;
    ComponentPage* componentPage_; // whichever is selected
    QLabel* branch_ = nullptr;     // for what only holds others
    std::vector<std::function<void()>> apply_; // one per page
    std::map<QWidget*, std::function<void()>> reset_; // by page, for those that can go back to how they were at first
    void resetAll();
};

QIcon helpIcon(); // a question mark
void showQueryHelp(QWidget* parent);

} // namespace lv::ui
