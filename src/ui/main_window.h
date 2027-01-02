// The main window: menus, toolbar, status bar, and a layout of panels between them.
#pragma once
#include "controller.h"

#include <QTimer>
#include <QMainWindow>
#include <functional>
#include <QPointer>

class QLabel;
class QMenuBar;
class QMessageBox;
class QToolBar;
class QToolButton;

namespace lv::ui {

class ComponentMenus;
class GlobalKeys;
class LayoutView;
class OnTop;
class PreferencesDialog;
class TrackView;
class Tray;

// Of the volume slider, from 0 to 1000
double toDecibels(int volume);
int fromDecibels(double decibels);

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(Controller* controller);
    ~MainWindow() override;
    TrackView* playlist() const; // the playlist view that menus act on; a hidden one if the layout has none
    LayoutView* layout() const { return layout_; }
    Tray* tray() const { return tray_; }
    GlobalKeys* globalKeys() const { return globalKeys_; }
    void showQuickSetup();
    void showPreferences(const QString& page = {});
    void adoptInterface();              // takes over its layout, look and toolbars from the settings
    QMenu* createPopupMenu() override; // of the toolbar: a lock, which parts are shown, and a way back
    void present();    // shows it, and brings it to the front
    void showOrHide();
    void putAway(); // hides it
    bool wasShown() const { return wasShown_; } // ever
    bool leaves() const { return quitting_; }
    void quit();       // also if closing the window would not

signals:
    void finished(); // the program should end

protected:
    void closeEvent(QCloseEvent* e) override;
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void keepOnTop(bool on, bool asked);

private:
    void makeMenus();
    QWidget* makeEditingBar();
    void makeToolbar();
    void lockToolbar(bool on);
    void arrangeToolbar(const QStringList& shown); // by name, with | before those that begin a row
    QJsonObject toolbarNow() const; // for files: "bars" as above, "buttons", and "state", where each is
    void setToolbar(const QJsonObject& toolbar);
    void loadBarWidths(); // of the toolbars, which an import can bring
    void fillButtons();
    void customizeButtons();
    std::vector<QToolBar*> bars_; // the parts, shown or not
    QToolBar* buttonBar_;
    void drawIcons();
    void showOptions();
    void showPlaying(); // the marks of Play and Pause  // order, volume and so on, as they are
    void showVisual(const QString& component, const QString& id, const QString& name); // of a component
    void showView(QWidget* view, const QString& title, QSize size);
    void showAlbumList();
    void showFacets();
    void importLayout();
    void importForeign(const QString& path); // a file of the original, after asking
    void leavePreferences(const std::function<void()>& change); // whose pages have what is changed
    void exportLayout();
    void showTitle();
    void showPosition();
    void save();
    void finish();
    void showOutputFailure(const QString& why);
    void askAboutTags(const QString& component);
    void showConsole();
    void showNowPlaying(); // in its playlist
    void statusMenu(const QPoint& at);
    void showSums();
    void removeWhere(const std::function<bool(const core::Track&)>& which);

    Controller* c_;
    LayoutView* layout_;
    TrackView* hidden_;
    Tray* tray_ = nullptr;
    bool wasShown_ = false;
    GlobalKeys* globalKeys_ = nullptr;
    OnTop* onTop_ = nullptr;
    double loud_ = -20; // the volume before it was muted
    bool quitting_ = false;
    QPointer<QMessageBox> failure_; // of the output
    QMenuBar* menus_;
    QLabel *status_, *sums_; // sums_: how much is selected
    QTimer saying_; // while a message is in its place
    QToolButton *decoder_, *output_; // in the status bar
    QPointer<PreferencesDialog> preferences_; // while it is open
    std::vector<QAction*> orders_;
    ComponentMenus* componentMenus_ = nullptr;
    QList<QAction*> viewers_, visuals_; // libraries and visualisations that components show
    QAction *alwaysOnTop_, *stopAfter_, *followCursor_, *follow_, *undo_, *redo_, *editLayout_;
    QAction *pause_ = nullptr, *play_ = nullptr;
    core::TitleFormat titleFormat_, statusFormat_;
    void loadFormats();
    void say(const QString& message); // for some seconds; empty: no longer
};

} // namespace lv::ui
