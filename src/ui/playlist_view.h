// A list of tracks: the active playlist, or search results.
#pragma once
#include "controller.h"
#include "covers.h"
#include "steady.h"

#include <array>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <QAbstractTableModel>
#include <QColor>
#include <QItemSelection>
#include <QMimeData>
#include <QTableView>

#include <unordered_map>

namespace lv::ui {

class TrackMime : public QMimeData { Q_OBJECT public: std::vector<core::TrackRef> tracks; }; // dragged within the program

struct Column { QString title, format; int width; bool right = false, centre = false; QString sort = {}, style = {}; // sort: a pattern for that, if it is not the same; style: see CellStyle
    QString lists = {}; bool except = false; // only for the playlists with these names, with ; between them and * for any text, or for all others. None: for all
    bool pinned = false; // stands in the menu of the headers itself, not below "Columns"
    bool isFor(const QString& playlist) const;
};
std::vector<Column> loadColumns(QSettings& settings);
void saveColumns(QSettings& settings, const std::vector<Column>& columns);
const std::vector<Column>& defaultColumns();
// Which disc of the album, as " CD2". Many files with only one say that they are on disc 1, which is not worth a word
#define LV_DISC "$if($or($greater(%discnumber%,1),$greater(%totaldiscs%,1)), CD%discnumber%)"
constexpr char kCover[] = "%album_cover%"; // as a column's whole pattern: the cover of each album, beside its tracks
constexpr char kAlbumHeader[] = "[%album artist% - ]['['%date%']' ]%album%[ '('%codec%[ / %codec_profile%]')']";
constexpr char kFolderHeader[] = "$directory(%path%)";
// Columns and grouping together, as offered by the quick setup
struct PlaylistStyle { QString name; std::vector<Column> columns; QString group; };
const std::vector<PlaylistStyle>& playlistStyles();
bool artistApart(std::vector<Column> columns); // artist and album have a column each
std::vector<Column> withArtistApart(std::vector<Column> columns, bool apart); // or share one; the other columns stay
// By default covers come with a grouping by albums or folders, and go without a grouping. Not once the user turned them on or off: "playlist_cover"
std::vector<Column> withCoverFor(const QString& group, std::vector<Column> columns, int width);
void setPlaylistStyle(Controller* c, const PlaylistStyle& style); // one of those above; the default for covers is back, or without covers it is as if they were turned off
void setPlaylistStyle(Controller* c, const std::vector<Column>& columns, const QString& group); // in all views, and remembered

// How a cell looks, by a script with $set_style(). A colour that is not valid is the usual one. Idle: while the window is not in use
struct CellStyle {
    QColor text, selectedText, idleText, back, selectedBack, idleBack;
    std::optional<bool> line; // beside the title of a group
    QColor lineColour;
    struct Edge { bool on = false; QColor colour; };
    std::array<Edge, 4> edges; // left, top, right, bottom
    void apply(const QString& said); // what the script gave
};

// Rows are tracks, headers above groups of tracks, and empty rows where a cover needs the space.
class TrackModel : public QAbstractTableModel {
    Q_OBJECT

public:
    TrackModel(Controller* controller, QObject* parent);
    bool setItems(const std::vector<core::Item>& items, uint64_t list, bool anew = false); // whether that changed any; anew: resets even if not. list 0: not a playlist, so read-only
    void setColumns(std::vector<Column> columns);
    // How covers are shown: as wide as the column, but no higher than the tracks beside them, or than `least` if those take less
    struct CoverSpace {
        int width = 0, row = 1; // 0: none are shown; row: its height
        int least = 0;          // rows are added up to this height only, so that a wide column does not push albums apart
        bool square = false;    // all have the same room, whatever their shape
        bool operator==(const CoverSpace&) const = default;
        QSize room(size_t tracks) const { return {width, std::max(int(tracks) * row - 4, least)}; }
        int rows(double tall) const { return width && tall > 0 ? (int(std::ceil(square ? least : std::min(width * tall, double(least)))) + 4 + row - 1) / row : 0; }
    };
    void setStyle(const QString& script); // for all cells and headers; a column's own goes on from what it gives
    bool styled(int column = -1) const { return column < 0 ? styled_ : !columns_[size_t(column)].style.isEmpty(); }
    CellStyle style(int row, int column, const QPalette& usual, CellStyle before = {}) const; // column -1: by the one for all
    void setGrouping(const QString& pattern, const CoverSpace& covers); // empty: none, a line for each level
    // How high the cover of the group that starts with this track is, as a part of its width, or 0 if there is none. Until told, room is kept for a square.
    void setCover(const std::string& path, double tall);
    const CoverSpace& coverSpace() const { return space_; }
    int rowsWith(const CoverSpace& covers) const; // how many there would be
    struct Group { int row, rows; uint32_t first, count; int level = 0; }; // rows without the header; first: of its tracks
    const std::vector<Group>& groups() const { return groups_; }
    QString groupTitle(const Group& group) const;
    const Group* header(int row) const;      // null if this is no header
    size_t item(int row) const;              // SIZE_MAX if this is no track
    size_t itemFrom(int row) const;          // the first at or after it
    bool isGap(int row) const { return row >= 0 && row < rowCount() && item(row) == SIZE_MAX && !header(row); } // makes room for a cover
    int row(size_t item) const { return grouped() ? rowOf_[item] : int(item); }
    std::vector<core::TitleFormat> grouping() const; // what the headers go by, the outermost first; none without headers
    bool grouped() const { return !groups_.empty(); }
    int coverColumn() const;                 // -1 if there is none
    const std::vector<core::Item>& items() const { return items_; }
    const std::vector<Column>& columns() const { return columns_; }
    uint64_t list() const { return list_; }
    void tick(); // the time of the playing track went on
    void refresh(); // the playing track, its time or the queue changed

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : grouped() ? int(rows_.size()) : int(items_.size()); }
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
    bool timed_ = false; // a column shows how far the playing track is
    qint64 second_ = -1; // that it shows
    std::vector<char> marked_; // which of them have dimmed or highlighted parts
    std::vector<core::TitleFormat> styles_;
    QString styleSource_;
    core::TitleFormat style_;
    bool styled_ = false;
    core::TitleFormat::Extra extraOf(size_t item, std::function<std::optional<core::Value>(std::string_view)> more = {}) const;
    uint64_t list_ = 0;
    // Grouping
    void arrange(size_t from = 0, const std::vector<core::Item>& before = {}, size_t count = 0); // after `count` entries from there took the place of these
    void hashTitles(const core::Track& track, uint64_t* out) const;
    QString pattern_;
    core::TitleFormat groupFormat_;
    std::vector<core::TitleFormat> levels_; // of the groups around the innermost ones, if there are several levels
    std::vector<Group> outer_;              // and these groups. The rows of each begin after its header
    CoverSpace space_;
    std::unordered_map<std::string, double> tall_; // what is known of covers, by the first tracks of groups
    size_t tallLimit_ = 2048;
    void pruneTall();
    int padded(size_t first, size_t count) const { return padded(first, count, space_); }
    int padded(size_t first, size_t count, const CoverSpace& space) const { const auto known = tall_.find(items_[first].track->path); return std::max(int(count), space.rows(known == tall_.end() ? 1 : known->second)); }
    std::vector<Group> groups_;
    std::vector<int> rows_;   // item, or -1 - group for a header, or kOuter + one of outer_, or kEmpty
    std::vector<int> rowOf_;  // of each item
    std::vector<uint64_t> keys_; // (levels_.size() + 1) hashes per item: group titles (0 = empty)
};

void openFolderOf(const core::Track& track); // in the file manager

// Tracks and files that are dragged onto a playlist, or onto its name in tabs and lists
bool canDrop(const QMimeData* data);
void dropOn(Controller* c, uint64_t list, size_t at, const QMimeData* data, Qt::DropAction action);

class TrackView : public Steady<QTableView> {
    Q_OBJECT

public:
    TrackView(Controller* controller, bool playlist, QWidget* parent = nullptr, std::function<bool()> resting = {}); // playlist: shows the active one
    TrackModel* model() const { return model_; }
    QHeaderView* header() const { return horizontalHeader(); }
    std::vector<size_t> selection() const; // rows, in order
    std::vector<core::TrackRef> selectedTracks() const;
    void fillHeaderMenu(QMenu& menu, int column = -1); // of the columns, as for a right-click on this one
    void showPlaying();
    void addSortActions(QMenu* menu, bool all); // of the whole playlist, or of what is selected
    void openFolder(); // of the first one selected
    void addTrackActions(QMenu* menu, bool all); // what applies to the selection, here and in the main menu. all: also what the preferences hide
    void addSelectionActions(QMenu* menu); // what changes the playlist: remove, crop and sort
    void fillMenu(QMenu* menu, bool all); // as at a right-click
    bool canPaste() const;
    std::function<bool()> resting; // if set and true, nobody sees this one, and it stays empty
    void wake() { if (model_->list() != c_->active()) reload(); } // as it no longer is

public slots:
    void removeSelected();
    void cropToSelected();
    void enqueueSelected();
    void showProperties();
    void copyToNewPlaylist();
    void copySelected();
    void cutSelected();
    void paste();

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    QModelIndex moveCursor(CursorAction how, Qt::KeyboardModifiers keys) override; // by rows, where a table would go by cells
    bool viewportEvent(QEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    void drawHeader(QPainter* p, const QRect& rect, const TrackModel::Group& group, int row) const;
    void updateRowHeight();
    int firstVisibleColumn() const;
    void fit(int keep = -1); // the columns to the window, if that is wanted, or else the cover to what is free; keep: the one whose width is right
    void fitColumns(int keep);
    void chooseColumns(); // those for this playlist
    void growCover();
    void moved(int column, int from, int to); // a header, by the mouse
    std::vector<size_t> queued() const;
    void reload();
    void reload(bool style); // style: columns and grouping too, as set
    void showStyle();
    void coverKnown(const QString& path, double tall);
    TrackModel::CoverSpace coverSpace(int column = -1) const; // as set, and as wide as the column is, or would be
    void headerMenu(const QPoint& at);
    void paintCovers();
    int dropLine(const QPoint& at) const; // how high up it is, for something held there; -1: none
    void showDropLine(int y);
    void activate(const QModelIndex& index);

    Controller* c_;
    TrackModel* model_;
    const bool playlist_;
    QTimer selected_, resized_;
    Covers covers_;
    mutable int cachedRow_ = -1;
    QPersistentModelIndex under_; // the mouse
    mutable std::optional<CellStyle> row_; // of the one that is drawn just now, before its columns say more
    int line_ = -1; // see dropLine()
    bool apart_ = false; // the mouse was pressed where there is no track, which Qt is not to know
    // A rectangle that selects what it touches, drawn from where there is no track. Qt would select up to the first or last one from there
    struct Band { QPoint from, to; QItemSelection before; }; // from: in the whole list; to: the mouse, as seen; before: stays selected
    std::optional<Band> band_;
    QTimer scroll_; // while the mouse is held above or below the view
    QRect bandRect() const; // as seen
    int itemRowHeight() const;
    void moveBand(const QPoint& to);
    void endBand();
    bool fitting_ = false, moving_ = false; // not by the user
};

} // namespace lv::ui
