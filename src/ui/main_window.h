// The main window: menus, toolbar, album list, playlist tabs and status bar.
#pragma once
#include "controller.h"

#include <QMainWindow>

class QComboBox;
class QLabel;
class QSlider;
class QSplitter;
class QTabBar;

namespace lv::ui {

class AlbumList;
class TrackView;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(Controller* controller);
    TrackView* playlist() const { return view_; }
    AlbumList* albums() const { return albums_; }

protected:
    void closeEvent(QCloseEvent* e) override;

private:
    void makeMenus();
    void makeToolbar();
    void showOptions();  // order, volume and so on, as they are
    void showLists();
    void showTitle();
    void showPosition();
    void showPreferences(const QString& page = {});
    void showConsole();
    void tabMenu(const QPoint& at);
    void rename(uint64_t list);
    void removeList(uint64_t list);
    void savePlaylist();
    void sortBy(const std::string& format);
    void removeWhere(const std::function<bool(const core::Track&)>& which);
    uint64_t tabList(int tab) const;

    Controller* c_;
    AlbumList* albums_;
    TrackView* view_;
    QTabBar* tabs_;
    QSplitter* splitter_;
    QSlider *seek_, *volume_;
    QComboBox* order_;
    QLabel *status_, *output_;
    std::vector<QAction*> orders_;
    QAction *stopAfter_, *follow_, *undo_, *redo_;
    core::TitleFormat titleFormat_, statusFormat_;
    void loadFormats();
};

} // namespace lv::ui
