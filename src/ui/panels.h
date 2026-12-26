// The smaller panels of the main window.
#pragma once
#include "controller.h"

#include <QImage>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTabBar>
#include <QTableWidget>

#include <atomic>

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

class ConsoleView : public QPlainTextEdit { // what goes on, as it does
    Q_OBJECT

public:
    explicit ConsoleView(Controller* controller, QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    bool seen_ = false;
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
    explicit ArtworkPanel(Controller* controller, QWidget* parent = nullptr);
    ~ArtworkPanel() override { gone_ = true; }
    const QImage& image() const { return image_; }

protected:
    void paintEvent(QPaintEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void load();
    Controller* c_;
    std::string path_;   // of the track shown
    QImage image_;       // no larger than there was room for
    QSize room_;
    bool reduced_ = false;
    QPixmap scaled_;
    std::atomic<bool> gone_{false};
    unsigned wanted_ = 0; // counts up with each picture
    QThreadPool pool_;   // last, so that it finishes before the rest goes
};

class PropertiesPanel : public QTableWidget {
    Q_OBJECT

public:
    explicit PropertiesPanel(Controller* controller, QWidget* parent = nullptr);

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void reload();
    Controller* c_;
};

} // namespace lv::ui
