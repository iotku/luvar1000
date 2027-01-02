// The smaller panels of the main window.
#pragma once
#include "controller.h"
#include "covers.h"
#include "steady.h"

#include <QDialog>
#include <QImage>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTabBar>
#include <QTableWidget>
#include <QTimer>

#include <atomic>
#include <map>

class QCheckBox;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;

namespace lv::ui {

// For one playlist (0: none), where playlists are listed
void fillPlaylistMenu(QMenu* menu, Controller* controller, uint64_t list, QWidget* parent);
void renamePlaylist(Controller* controller, uint64_t list, QWidget* parent);
void removePlaylist(Controller* controller, uint64_t list);
void restorePlaylist(Controller* controller); // the one removed last
void savePlaylist(Controller* controller, uint64_t list, QWidget* parent);
void saveTracks(const std::vector<core::TrackRef>& tracks, QWidget* parent); // as a playlist, named after what they have in common

class AutoplaylistDialog : public QDialog { // what an autoplaylist looks for, or makes one of a playlist
    Q_OBJECT

public:
    AutoplaylistDialog(Controller* controller, uint64_t list, QWidget* parent);

private:
    void check();
    bool apply();
    Controller* c_;
    const uint64_t list_;
    QLineEdit* query_;
    QCheckBox* sorted_;
    QLabel* note_;
    QPushButton* ok_;
};

class PlaylistTabs : public QTabBar {
    Q_OBJECT

public:
    explicit PlaylistTabs(Controller* controller, QWidget* parent = nullptr);

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override; // tracks and files, onto a playlist or, beside the tabs, into a new one

private:
    QTimer hover_; // until the tab under what is dragged is shown
    int hovered_ = -1;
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

// Text of the user's, for whatever it may be. All of these show the same one
class Scratchbox : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit Scratchbox(Controller* controller, QWidget* parent = nullptr);
};

class PlaylistManager : public Calm<QListWidget> {
    Q_OBJECT

public:
    explicit PlaylistManager(Controller* controller, QWidget* parent = nullptr);
    void fillColumns(QMenu* menu); // what stands beside the names
    void editColumns();            // those with patterns of the user's own
    static core::Value field(Controller& c, const core::Playlist& p, std::string_view name); // of a playlist, for such patterns

protected:
    void changeEvent(QEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override; // F2 renames, Delete removes, Enter plays
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dropEvent(QDropEvent* e) override; // as on tabs

private:
    class Delegate;
    std::vector<int> widths_; // of the columns
    uint64_t list(const QListWidgetItem* i) const { return i ? i->data(Qt::UserRole).toULongLong() : 0; }
    void reload();
    Controller* c_;
};

class ArtworkPanel : public QWidget {
    Q_OBJECT

public:
    explicit ArtworkPanel(Controller* controller, QWidget* parent = nullptr);
    ~ArtworkPanel() override { gone_ = true; }
    const QImage& image() const { return image_; }
    QString kind() const; // as in layouts; empty for the front
    void setKind(const QString& kind);
    void fillMenu(QMenu* menu);

protected:
    void paintEvent(QPaintEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void load();
    Controller* c_;
    ArtworkKind kind_ = ArtworkKind::Front;
    std::string path_;   // of the track shown
    QImage image_;       // no larger than there was room for
    QSize room_;
    bool reduced_ = false;
    QPixmap scaled_;
    std::atomic<bool> gone_{false};
    unsigned wanted_ = 0; // counts up with each picture
    QThreadPool pool_;   // last, so that it finishes before the rest goes
};

class PropertiesPanel : public Calm<QTableWidget> {
    Q_OBJECT

public:
    explicit PropertiesPanel(Controller* controller, QWidget* parent = nullptr);
    static QWidget* withBar(Controller* controller); // and what writes or discards the changes, below it while there are any
    void fillMenu(QMenu* menu);
    void apply(); // Nothing is written before
    void discard();

signals:
    void unwritten(int values, int tracks);

protected:
    void changeEvent(QEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void closeEditor(QWidget* editor, QAbstractItemDelegate::EndEditHint hint) override;

private:
    void edited(QTableWidgetItem* item);
    std::map<std::string, std::vector<std::string>> changes_; // stay with the tracks that are shown until they are written or discarded
    void settled();
    std::vector<core::TrackRef> shown_;
    bool late_ = false; // something changed while a value was being typed, or was not written yet
    void reload();
    Controller* c_;
};

} // namespace lv::ui
