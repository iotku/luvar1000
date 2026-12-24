// A list of tracks: the active playlist, or search results.
#pragma once
#include "controller.h"

#include <QAbstractTableModel>
#include <QMimeData>
#include <QTreeView>

namespace lv::ui {

class TrackMime : public QMimeData { Q_OBJECT public: std::vector<core::TrackRef> tracks; }; // dragged within the program

struct Column { QString title, format; int width; bool right = false; };
std::vector<Column> loadColumns(QSettings& settings);
void saveColumns(QSettings& settings, const std::vector<Column>& columns);
const std::vector<Column>& defaultColumns();

class TrackModel : public QAbstractTableModel {
    Q_OBJECT

public:
    TrackModel(Controller* controller, QObject* parent);
    void setItems(std::vector<core::Item> items, uint64_t list); // list 0: not a playlist, so read-only
    void setColumns(std::vector<Column> columns);
    const std::vector<core::Item>& items() const { return items_; }
    const std::vector<Column>& columns() const { return columns_; }
    uint64_t list() const { return list_; }
    void refresh(); // the playing track, its time or the queue changed

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(items_.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(columns_.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction | Qt::CopyAction; }
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) override;

private:
    Controller* c_;
    std::vector<core::Item> items_;
    std::vector<Column> columns_;
    std::vector<core::TitleFormat> formats_;
    uint64_t list_ = 0;
};

class TrackView : public QTreeView {
    Q_OBJECT

public:
    TrackView(Controller* controller, bool playlist, QWidget* parent = nullptr); // playlist: shows the active one
    TrackModel* model() const { return model_; }
    std::vector<size_t> selection() const; // rows, in order
    std::vector<core::TrackRef> selectedTracks() const;
    void showPlaying();
    void addTrackActions(QMenu* menu); // what applies to the selection, here and in the main menu

public slots:
    void removeSelected();
    void cropToSelected();
    void enqueueSelected();
    void showProperties();
    void copyToNewPlaylist();

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    void reload();
    void activate(const QModelIndex& index);

    Controller* c_;
    TrackModel* model_;
    const bool playlist_;
    QTimer selected_;
};

} // namespace lv::ui
