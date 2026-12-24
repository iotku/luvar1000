// The smaller panels of the main window.
#pragma once
#include "controller.h"

#include <QImage>
#include <QListWidget>
#include <QTabBar>
#include <QTableWidget>

class QMenu;

namespace lv::ui {

// For one playlist (0: none), where playlists are listed
void fillPlaylistMenu(QMenu* menu, Controller* controller, uint64_t list, QWidget* parent);
void renamePlaylist(Controller* controller, uint64_t list, QWidget* parent);
void savePlaylist(Controller* controller, uint64_t list, QWidget* parent);

class PlaylistTabs : public QTabBar {
    Q_OBJECT

public:
    explicit PlaylistTabs(Controller* controller, QWidget* parent = nullptr);

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void reload();
    uint64_t list(int tab) const { return tabData(tab).toULongLong(); }
    Controller* c_;
};

class PlaylistManager : public QListWidget {
    Q_OBJECT

public:
    explicit PlaylistManager(Controller* controller, QWidget* parent = nullptr);

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void reload();
    Controller* c_;
};

class ArtworkPanel : public QWidget {
    Q_OBJECT

public:
    ArtworkPanel(Controller* controller, bool followCursor, QWidget* parent = nullptr);
    bool followsCursor() const { return follow_; }
    const QImage& image() const { return image_; }

protected:
    void paintEvent(QPaintEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void load();
    Controller* c_;
    bool follow_;
    std::string path_;   // of the track shown
    QImage image_;
    QPixmap scaled_;
    QThreadPool pool_;   // last, so that it finishes before the rest goes
};

class PropertiesPanel : public QTableWidget {
    Q_OBJECT

public:
    PropertiesPanel(Controller* controller, bool followPlayback, QWidget* parent = nullptr);
    bool followsPlayback() const { return follow_; }

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void reload();
    Controller* c_;
    bool follow_;
};

} // namespace lv::ui
