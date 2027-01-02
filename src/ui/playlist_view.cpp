#include "playlist_view.h"
#include "context_menu.h"
#include "look.h"
#include "file_dialogs.h"
#include "dialogs.h"
#include "playlist_columns.h"
#include "columns/interface.h"
#include "places.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDataStream>
#include <QDateTime>
#include <QHeaderView>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QDateTime>
#include <QRegularExpression>
#include <QRubberBand>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOption>
#include <QUrl>

#include <algorithm>
#include <climits>
#include <set>
#include <tuple>
#include <unordered_set>

namespace lv::ui {

namespace {
constexpr char kRows[] = "application/x-luvar-rows";
constexpr int kEmpty = INT_MIN, kOuter = INT_MIN / 2;
constexpr char kLevel = '\n';
uint64_t hashTitle(std::string_view s) {
    if (s.empty()) return 0; // 0 is reserved for empty strings (skipped in multi-level grouping)
    uint64_t h = 14695981039346656037ull;
    for (const char c : s) h = (h ^ uint8_t(c)) * 1099511628211ull;
    return h ? h : 1;
}
} // namespace

const std::vector<Column>& defaultColumns() {
    static const std::vector<Column> all = {
        {"Playing", "$if(%isplaying%,$if(%ispaused%,▮▮,▶))[ '['%queue_indexes%']']", 60},
        {"Artist/album", "[%album artist% - ]['['%album%" LV_DISC "']']", 260},
        {"Track no", "[%tracknumber%]", 70, true},
        {"Title / track artist", "%title%[ // %track artist%]", 300},
        {"Duration", "[%length%]", 70, true}};
    return all;
}
namespace {
const std::vector<Column> kApart = {{"Artist", "[%album artist%]", 170}, {"Album", "[%album%]" LV_DISC, 200}}; // instead of the default "Artist/album"
auto columnLike(std::vector<Column>& columns, const Column& c) { return std::find_if(columns.begin(), columns.end(), [&](auto& x) { return x.format == c.format; }); }
}
bool artistApart(std::vector<Column> columns) {
    return columnLike(columns, kApart[0]) != columns.end() && columnLike(columns, kApart[1]) != columns.end();
}
std::vector<Column> withArtistApart(std::vector<Column> columns, bool apart) {
    const Column& together = defaultColumns()[1];
    if (apart == artistApart(columns)) return columns;
    if (apart) {
        auto at = columnLike(columns, together);
        at = at == columns.end() ? columns.begin() + (columns.empty() ? 0 : 1) : columns.erase(at);
        const long place = at - columns.begin();
        for (const size_t i : {1, 0}) if (columnLike(columns, kApart[i]) == columns.end()) columns.insert(columns.begin() + place, kApart[i]);
        return columns;
    }
    const auto artist = columnLike(columns, kApart[0]);
    *artist = together;
    columns.erase(columnLike(columns, kApart[1]));
    return columns;
}
const std::vector<PlaylistStyle>& playlistStyles() {
    static const std::vector<PlaylistStyle> all = [] {
        auto covers = defaultColumns(), apart = defaultColumns();
        covers.push_back({"Album cover", kCover, 200});
        apart = withArtistApart(apart, true);
        return std::vector<PlaylistStyle>{{"Album art in playlist", covers, kAlbumHeader}, {"Default playlist", defaultColumns(), ""},
                                          {"Group by albums, without covers", defaultColumns(), kAlbumHeader}, {"Separate album & artist columns", apart, ""}};
    }();
    return all;
}
static bool coverIn(const std::vector<Column>& columns) { return std::any_of(columns.begin(), columns.end(), [](auto& c) { return c.format == kCover; }); }
static int coverWidth(const QSettings& s) { return std::clamp(s.value("playlist_cover_width", 200).toInt(), 20, 1000); }
std::vector<Column> withCoverFor(const QString& group, std::vector<Column> columns, int width) {
    if (group.isEmpty()) std::erase_if(columns, [](auto& c) { return c.format == kCover; });
    else if ((group == kAlbumHeader || group == kFolderHeader) && !coverIn(columns)) columns.push_back({"Album cover", kCover, width, false});
    return columns.empty() ? defaultColumns() : columns;
}
void setPlaylistStyle(Controller* c, const PlaylistStyle& style) {
    if (!style.group.isEmpty() && !coverIn(style.columns)) c->settings().setValue("playlist_cover", false);
    else c->settings().remove("playlist_cover");
    setPlaylistStyle(c, style.columns, style.group);
}
void setPlaylistStyle(Controller* c, const std::vector<Column>& columns, const QString& group) {
    saveColumns(c->settings(), columns);
    c->settings().setValue("playlist_group", group);
    emit c->styleChanged();
}
std::vector<Column> loadColumns(QSettings& s) {
    std::vector<Column> out = readColumns(s, "columns");
    // As they were before
    for (auto& c : out) if (c.format == "[%album artist% - ]['['%album%[ CD%discnumber%]']']" || c.format == "[%album%][ CD%discnumber%]") c.format.replace("[ CD%discnumber%]", LV_DISC);
    return out.empty() ? defaultColumns() : out;
}
void saveColumns(QSettings& s, const std::vector<Column>& columns) {
    writeColumns(s, "columns", columns);
    for (auto& c : columns) if (c.format == kCover) s.setValue("playlist_cover_width", c.width); // for when it comes back
}
bool Column::isFor(const QString& playlist) const {
    const QStringList names = lists.split(';', Qt::SkipEmptyParts);
    if (names.join("").trimmed().isEmpty()) return true;
    return except != std::any_of(names.begin(), names.end(), [&](auto& n) { return QRegularExpression(QRegularExpression::anchoredPattern(QRegularExpression::escape(n.trimmed()).replace("\\*", ".*")), QRegularExpression::CaseInsensitiveOption).match(playlist).hasMatch(); });
}
static int side(const Column& c) { return int((c.right ? Qt::AlignRight : c.centre ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter); }

// Model

TrackModel::TrackModel(Controller* controller, QObject* parent) : QAbstractTableModel(parent), c_(controller) { setColumns(loadColumns(c_->settings())); }

bool TrackModel::setItems(const std::vector<core::Item>& items, uint64_t list, bool anew) {
    // Most edits leave nearly all of a long playlist as it was: only what is between its unchanged ends is taken over.
    const auto same = [](const core::Item& a, const core::Item& b) { return a.id == b.id && a.track == b.track; };
    const size_t most = std::min(items.size(), items_.size());
    size_t from = 0, end = 0;
    while (from < most && same(items[from], items_[from])) ++from;
    while (end < most - from && same(items[items.size() - 1 - end], items_[items_.size() - 1 - end])) ++end;
    if (from == items.size() && items.size() == items_.size() && list == list_ && !anew) return false;
    beginResetModel();
    const auto first = items_.begin() + long(from), last = items_.end() - long(end);
    const std::vector<core::Item> before(std::make_move_iterator(first), std::make_move_iterator(last)); // these tracks must not make way for new ones at the same addresses
    const auto put = items.begin() + long(from);
    const size_t count = items.size() - end - from, common = std::min(count, before.size());
    std::copy(put, put + long(common), first);
    if (count > common) items_.insert(first + long(common), put + long(common), put + long(count));
    else items_.erase(first + long(common), last);
    if (items_.empty()) std::vector<core::Item>().swap(items_);
    else if (items_.capacity() > items_.size() * 2 && items_.capacity() > 4096) items_.shrink_to_fit();
    list_ = list;
    arrange(from, before, count);
    endResetModel();
    return true;
}
void TrackModel::setColumns(std::vector<Column> columns) {
    beginResetModel();
    columns_ = std::move(columns);
    formats_.clear();
    marked_.clear();
    styles_.clear();
    timed_ = std::any_of(columns_.begin(), columns_.end(), [](auto& c) { return showsTime(c.format); });
    for (auto& c : columns_) {
        const QString m = marked(c.format);
        formats_.emplace_back(std8(m));
        marked_.push_back(m != c.format || isColoured(c.format));
        styles_.emplace_back(std8(c.style));
    }
    endResetModel();
}
void TrackModel::setStyle(const QString& script) {
    if (script == styleSource_) return;
    beginResetModel();
    styleSource_ = script;
    style_ = core::TitleFormat(std8(script));
    styled_ = !script.trimmed().isEmpty();
    endResetModel();
}
core::TitleFormat::Extra TrackModel::extraOf(size_t at, std::function<std::optional<core::Value>(std::string_view)> more) const {
    return [more = std::move(more), usual = list_ ? c_->extra(list_, at) : core::TitleFormat::Extra{}](std::string_view name) -> std::optional<core::Value> {
        if (more) if (auto v = more(name)) return v;
        if (name == "is_dark" || name == "is_light") { const bool on = (lookColour("background", "playlist").lightness() < 128) == (name == "is_dark"); return core::Value{on ? "1" : "?", on}; }
        if (name == "default_font_size") return core::Value{std8(QString::number(QFontInfo(lookFont("playlist")).pointSizeF(), 'f', 1)), true};
        if (name == "default_font_face") return core::Value{std8(lookFont("playlist").family()), true};
        if (name.starts_with("_system_")) {
            const QDateTime now = QDateTime::currentDateTime();
            for (auto& [what, n] : std::initializer_list<std::pair<const char*, qint64>>{{"_system_year", now.date().year()}, {"_system_month", now.date().month()}, {"_system_day", now.date().day()},
                     {"_system_day_of_week", now.date().dayOfWeek() % 7 + 1}, {"_system_hour", now.time().hour()}, {"_system_julian_day", now.date().toJulianDay()}})
                if (name == what) return core::Value{std::to_string(n), true};
        }
        return usual ? usual(name) : std::nullopt;
    };
}
CellStyle TrackModel::style(int row, int column, const QPalette& usual, CellStyle s) const {
    const Group* group = header(row);
    const size_t at = group ? group->first : item(row);
    if (at >= items_.size()) return s;
    const auto code = [&](const QColor& own, QPalette::ColorGroup g, QPalette::ColorRole r) {
        const QColor c = own.isValid() ? own : usual.color(g, r);
        return core::Value{std8(QString::asprintf("\3%02X%02X%02X\3", c.blue(), c.green(), c.red())), true};
    };
    const auto extra = extraOf(at, [&](std::string_view name) -> std::optional<core::Value> {
        if (name == core::TitleFormat::kColours || name == core::TitleFormat::kStyles) return core::Value{"", true};
        if (name.empty() || name[0] != '_') return {};
        if (name == "_display_index") return core::Value{std::to_string(row), true};
        if (name == "_is_group") return core::Value{group ? "1" : "?", group != nullptr};
        if (name == "_is_themed") return core::Value{"?", false};
        if (name == "_text") return code(s.text, QPalette::Active, QPalette::Text);
        if (name == "_back") return code(s.back, QPalette::Active, QPalette::Base);
        if (name == "_selected_text") return code(s.selectedText, QPalette::Active, QPalette::HighlightedText);
        if (name == "_selected_back") return code(s.selectedBack, QPalette::Active, QPalette::Highlight);
        if (name == "_selected_text_no_focus") return code(s.idleText.isValid() ? s.idleText : s.selectedText, QPalette::Inactive, QPalette::HighlightedText);
        if (name == "_selected_back_no_focus") return code(s.idleBack.isValid() ? s.idleBack : s.selectedBack, QPalette::Inactive, QPalette::Highlight);
        return {};
    });
    const std::string said = (column < 0 ? style_ : styles_[size_t(column)])(!group && list_ && c_->isPlaying(list_, items_[at].id) ? *c_->track() : *items_[at].track, extra);
    s.apply(qt(said));
    return s;
}
void CellStyle::apply(const QString& said) {
    static const QRegularExpression one("\\x04([^\\x04]*)\\x04"), code("^\\x03([0-9A-F]{6})(?:\\|([0-9A-F]{6}))?\\x03$");
    for (auto i = one.globalMatch(said); i.hasNext();) {
        const QStringList a = i.next().captured(1).split(QChar(5));
        const QString what = a[0].trimmed().toLower();
        const auto colour = [&](int n, int part = 1) {
            const auto m = code.match(a.value(n).trimmed());
            const uint c = m.captured(part).toUInt(nullptr, 16);
            return m.hasMatch() && !m.captured(part).isEmpty() ? QColor(int(c & 255), int(c >> 8 & 255), int(c >> 16)) : QColor();
        };
        const QString state = a.value(1).trimmed().toLower();
        const bool on = state == "1" || state == "true";
        if (what == "text" || what == "back") { // what is left out stays as it was
            auto [usual, selected, idle] = what == "text" ? std::tie(text, selectedText, idleText) : std::tie(back, selectedBack, idleBack);
            if (colour(1).isValid()) usual = colour(1);
            if (const QColor c = colour(2).isValid() ? colour(2) : colour(1, 2); c.isValid()) { selected = c; idle = QColor(); }
            if (colour(3).isValid()) idle = colour(3);
        } else if (what == "group-line") { line = on; lineColour = colour(2); }
        else for (size_t e = 0; auto* name : {"frame-left", "frame-top", "frame-right", "frame-bottom"}) { if (what == name) edges[e] = {on, colour(2)}; ++e; }
    }
}
void TrackModel::setGrouping(const QString& pattern, const CoverSpace& covers) {
    if (pattern == pattern_ && covers == space_) return;
    beginResetModel();
    if (pattern != pattern_) keys_.clear();
    pattern_ = pattern;
    space_ = covers;
    const QStringList levels = pattern.split(kLevel, Qt::SkipEmptyParts);
    groupFormat_ = core::TitleFormat(std8(levels.isEmpty() ? QString(kAlbumHeader) : levels.last())); // covers alone still go by album
    levels_.clear();
    for (int i = 0; i + 1 < levels.size(); ++i) levels_.emplace_back(std8(levels[i]));
    arrange();
    endResetModel();
}
void TrackModel::hashTitles(const core::Track& t, uint64_t* out) const {
    for (size_t l = 0; l < levels_.size(); ++l) {
        std::string one = levels_[l](t);
        std::erase(one, kLevel);
        out[l] = hashTitle(one);
    }
    std::string last = groupFormat_(t);
    if (!levels_.empty()) std::erase(last, kLevel);
    out[levels_.size()] = hashTitle(last);
}
QString TrackModel::groupTitle(const Group& g) const {
    if (g.first >= items_.size()) return {};
    const core::Track& t = *items_[g.first].track;
    if (levels_.empty()) return qt(groupFormat_(t));
    std::string s = size_t(g.level) < levels_.size() ? levels_[size_t(g.level)](t) : groupFormat_(t);
    std::erase(s, kLevel);
    return qt(s);
}
std::vector<core::TitleFormat> TrackModel::grouping() const {
    if (pattern_.isEmpty()) return {};
    auto all = levels_;
    all.push_back(groupFormat_);
    return all;
}
int TrackModel::rowsWith(const CoverSpace& covers) const {
    int rows = rowCount();
    for (auto& g : groups_) rows += padded(g.first, g.count, covers) - g.rows;
    return rows;
}
void TrackModel::arrange(size_t first, const std::vector<core::Item>& before, size_t count) {
    groups_.clear();
    outer_.clear();
    rows_.clear();
    rowOf_.clear();
    if ((pattern_.isEmpty() && !space_.width) || items_.empty()) { // nothing to keep, nor the room for it, which clear() does
        const auto drop = [](auto& what) { std::decay_t<decltype(what)>().swap(what); };
        drop(groups_); drop(outer_); drop(rows_); drop(rowOf_); drop(keys_);
        if (items_.empty()) { drop(tall_); tallLimit_ = 2048; }
        else if (tall_.size() > 2048) pruneTall();
        return;
    }
    const size_t stride = levels_.size() + 1;
    // Titles are hashed once per track, as a long playlist would otherwise be slow to edit.
    std::vector<uint64_t> oldKeys;
    std::unordered_map<const core::Track*, size_t> known;
    if (keys_.size() + count * stride == (items_.size() + before.size()) * stride) {
        const auto old = keys_.begin() + long(first * stride);
        if (!before.empty()) {
            oldKeys.assign(old, old + long(before.size() * stride));
            known.reserve(before.size());
            for (size_t i = 0; i < before.size(); ++i) known.emplace(before[i].track.get(), i);
        }
        if (count > before.size()) keys_.insert(old, (count - before.size()) * stride, 0);
        else if (count < before.size()) keys_.erase(old, old + long((before.size() - count) * stride));
    } else { // there are none yet
        keys_.resize(items_.size() * stride);
        first = 0;
        count = items_.size();
    }
    for (size_t i = first; i < first + count; ++i) {
        const core::Track* t = items_[i].track.get();
        uint64_t* dst = keys_.data() + i * stride;
        if (i > first && t == items_[i - 1].track.get()) {
            std::copy_n(dst - stride, stride, dst);
        } else if (!known.empty()) {
            if (const auto at = known.find(t); at != known.end()) std::copy_n(oldKeys.data() + at->second * stride, stride, dst);
            else hashTitles(*t, dst);
        } else {
            hashTitles(*t, dst);
        }
    }
    known = {};
    oldKeys = {};
    const auto sameKeys = [&](size_t a, size_t b, size_t upto) {
        const uint64_t* pa = keys_.data() + a * stride;
        const uint64_t* pb = keys_.data() + b * stride;
        for (size_t l = 0; l < upto; ++l) if (pa[l] != pb[l]) return false;
        return true;
    };
    rowOf_.resize(items_.size());
    for (size_t from = 0, to; from < items_.size(); from = to) {
        for (to = from + 1; to < items_.size() && sameKeys(from, to, stride);) ++to;
        bool shown = !pattern_.isEmpty();
        if (!levels_.empty()) { // headers for the levels that change here
            bool other = !from;
            for (size_t level = 0; level < levels_.size(); ++level) {
                const uint64_t cur = keys_[from * stride + level];
                other = other || cur != keys_[(from - 1) * stride + level];
                if (!other || cur == 0) continue;
                size_t end = to;
                while (end < items_.size() && sameKeys(from, end, level + 1)) ++end;
                rows_.push_back(kOuter + int(outer_.size()));
                outer_.push_back({int(rows_.size()), 0, uint32_t(from), uint32_t(end - from), int(level)});
            }
            shown = keys_[from * stride + levels_.size()] != 0;
        }
        if (shown) rows_.push_back(-1 - int(groups_.size()));
        groups_.push_back({int(rows_.size()), padded(from, to - from), uint32_t(from), uint32_t(to - from), int(levels_.size())});
        for (size_t i = from; i < to; ++i) { rowOf_[i] = int(rows_.size()); rows_.push_back(int(i)); }
        for (int i = int(to - from); i < groups_.back().rows; ++i) rows_.push_back(kEmpty);
    }
    const auto trim = [](auto& v) { if (v.capacity() > v.size() * 2 && v.capacity() > 4096) v.shrink_to_fit(); };
    trim(groups_); trim(outer_); trim(rows_); trim(rowOf_); trim(keys_);
    tallLimit_ = 2048;
    if (tall_.size() > 2048) pruneTall();
}
void TrackModel::pruneTall() {
    std::unordered_set<std::string> live;
    live.reserve(groups_.size());
    for (auto& g : groups_) live.insert(items_[g.first].track->path.str());
    std::erase_if(tall_, [&](auto& e) { return !live.count(e.first); });
    tallLimit_ = std::max<size_t>(2048, tall_.size() * 2);
}
void TrackModel::setCover(const std::string& path, double tall) {
    if (const auto [at, added] = tall_.emplace(path, tall); !added && std::exchange(at->second, tall) == tall) return;
    if (tall_.size() > tallLimit_) pruneTall();
    for (size_t g = 0; g < groups_.size(); ++g) {
        if (items_[groups_[g].first].track->path != path) continue;
        const int rows = padded(groups_[g].first, groups_[g].count), change = rows - groups_[g].rows;
        if (!change) continue;
        const int at = groups_[g].row + std::min(rows, groups_[g].rows);
        if (change > 0) { beginInsertRows({}, at, at + change - 1); rows_.insert(rows_.begin() + at, size_t(change), kEmpty); }
        else { beginRemoveRows({}, at, at - change - 1); rows_.erase(rows_.begin() + at, rows_.begin() + at - change); }
        groups_[g].rows = rows;
        for (size_t later = g + 1; later < groups_.size(); ++later) groups_[later].row += change;
        for (auto& o : outer_) if (o.first > groups_[g].first) o.row += change;
        for (size_t i = groups_[g].first + groups_[g].count; i < rowOf_.size(); ++i) rowOf_[i] += change;
        if (change > 0) endInsertRows(); else endRemoveRows();
    }
}
size_t TrackModel::item(int row) const {
    if (row < 0 || row >= rowCount()) return SIZE_MAX;
    return !grouped() ? size_t(row) : rows_[size_t(row)] < 0 ? SIZE_MAX : size_t(rows_[size_t(row)]);
}
size_t TrackModel::itemFrom(int row) const {
    for (; row >= 0 && row < rowCount(); ++row) if (const size_t i = item(row); i != SIZE_MAX) return i;
    return items_.size();
}
const TrackModel::Group* TrackModel::header(int row) const {
    if (!grouped() || row < 0 || row >= int(rows_.size())) return nullptr;
    const int r = rows_[size_t(row)];
    if (r >= 0 || r == kEmpty) return nullptr;
    return r < kOuter + int(outer_.size()) ? &outer_[size_t(r - kOuter)] : &groups_[size_t(-1 - r)];
}
int TrackModel::coverColumn() const {
    for (size_t i = 0; i < columns_.size(); ++i) if (columns_[i].format == kCover) return int(i);
    return -1;
}
void TrackModel::tick() {
    if (!timed_ || !list_ || std::exchange(second_, qint64(c_->status().position)) == qint64(c_->status().position)) return;
    const auto p = c_->lists().playing();
    if (p.list != list_ || p.index >= items_.size() || items_[p.index].id != p.item) return;
    emit dataChanged(index(row(p.index), 0), index(row(p.index), columnCount() - 1));
}
void TrackModel::refresh() { if (!items_.empty()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1)); }

QVariant TrackModel::data(const QModelIndex& i, int role) const {
    if (!i.isValid()) return {};
    if (role == Qt::SizeHintRole) return QSize(0, QFontMetrics(lookFont("playlist")).height() + 4); // the same for all
    const size_t row = item(i.row()), column = size_t(i.column());
    if (row == SIZE_MAX || columns_[column].format == kCover) return {};
    if (role == MarkedDelegate::kRole && !marked_[column]) return {};
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole || role == MarkedDelegate::kRole) {
        const auto extra = extraOf(row, role != MarkedDelegate::kRole ? std::function<std::optional<core::Value>(std::string_view)>() : [](std::string_view name) {
            return name == core::TitleFormat::kColours || name == core::TitleFormat::kFonts ? std::optional(core::Value{"", true}) : std::nullopt;
        });
        const QString text = qt(formats_[column](list_ && c_->isPlaying(list_, items_[row].id) ? *c_->track() : *items_[row].track, extra)).replace('\n', ' ');
        return marked_[column] && role != MarkedDelegate::kRole ? unmarked(text) : text;
    }
    if (role == Qt::TextAlignmentRole) return side(columns_[column]);
    if (role == Qt::FontRole && list_ && c_->state() != Controller::State::Stopped) {
        const auto p = c_->lists().playingItem();
        if (p.list == list_ && p.item == items_[row].id) { QFont f = lookFont("playlist"); f.setBold(true); return f; }
    }
    return {};
}
QVariant TrackModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || size_t(section) >= columns_.size()) return {};
    if (role == Qt::DisplayRole) return columns_[size_t(section)].title;
    if (role == Qt::TextAlignmentRole) return side(columns_[size_t(section)]);
    return {};
}
Qt::ItemFlags TrackModel::flags(const QModelIndex& i) const {
    if (!i.isValid()) return Qt::ItemIsDropEnabled; // dropped between rows, never on one
    if (item(i.row()) == SIZE_MAX) return Qt::NoItemFlags;
    return Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren;
}
QStringList TrackModel::mimeTypes() const { return {kRows, "text/uri-list"}; }
QMimeData* TrackModel::mimeData(const QModelIndexList& indexes) const {
    std::set<size_t> rows;
    for (auto& i : indexes) if (const size_t r = item(i.row()); r != SIZE_MAX) rows.insert(r);
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << qulonglong(list_);
    QList<QUrl> urls;
    for (const size_t r : rows) {
        out << qulonglong(items_[r].id);
        const QString path = qt(items_[r].track->path);
        const QUrl url = audio::isAddress(std8(path)) ? QUrl(path) : QUrl::fromLocalFile(path);
        if (urls.isEmpty() || urls.back() != url) urls.append(url);
    }
    auto* m = new QMimeData;
    if (list_) m->setData(kRows, bytes);
    m->setUrls(urls); // for file managers
    return m;
}
bool canDrop(const QMimeData* m) { return dynamic_cast<const TrackMime*>(m) || m->hasFormat(kRows) || m->hasUrls(); }
void dropOn(Controller* c, uint64_t list, size_t at, const QMimeData* m, Qt::DropAction action) {
    if (const auto* dragged = dynamic_cast<const TrackMime*>(m)) {
        if (c->lists().insert(list, at, dragged->tracks)) c->edited();
        return;
    }
    if (m->hasFormat(kRows)) {
        QDataStream in(m->data(kRows));
        qulonglong from = 0, id = 0;
        in >> from;
        std::set<uint64_t> ids;
        while (!in.atEnd()) { in >> id; ids.insert(id); }
        const core::Playlist* p = c->lists().find(from);
        if (!p) return;
        std::vector<size_t> rows;
        std::vector<core::TrackRef> tracks;
        for (size_t i = 0; i < p->items.size(); ++i) if (ids.count(p->items[i].id)) { rows.push_back(i); tracks.push_back(p->items[i].track); }
        if (from == list && action == Qt::MoveAction ? c->lists().moveItems(list, rows, at) : c->lists().insert(list, at, tracks)) c->edited();
        return;
    }
    QStringList paths;
    for (auto& u : m->urls()) paths.append(u.isLocalFile() ? u.toLocalFile() : u.toString(QUrl::FullyEncoded)); // network shares, too
    c->addFiles(paths, list, at);
}
bool TrackModel::dropMimeData(const QMimeData* m, Qt::DropAction action, int row, int, const QModelIndex&) {
    if (list_) dropOn(c_, list_, row < 0 ? items_.size() : itemFrom(row), m, action);
    return false; // the view must not remove the rows itself
}

// View

static bool fitted(const QSettings& s) { return s.value("playlist_fit", false).toBool(); }
static bool growing(const QSettings& s) { return s.value("playlist_cover_grows", true).toBool(); }

TrackView::TrackView(Controller* controller, bool playlist, QWidget* parent, std::function<bool()> resting) : Steady(parent), resting(std::move(resting)), c_(controller), model_(new TrackModel(controller, this)), playlist_(playlist), covers_(controller) {
    setObjectName(playlist ? "playlist" : "results");
    setModel(model_);
    auto* cells = new MarkedDelegate(this);
    cells->skip = [this](const QModelIndex& i) { return model_->item(i.row()) == SIZE_MAX; };
    cells->prepare = [this](QStyleOptionViewItem& o, const QModelIndex& i) { // desktops draw a row as one piece, for which a table says too little
        using Option = QStyleOptionViewItem;
        o.state.setFlag(QStyle::State_HasFocus, false); // see paintEvent()
        o.state.setFlag(QStyle::State_MouseOver, under_.isValid() && under_.row() == i.row());
        const int at = header()->visualIndex(i.column());
        const auto seen = [&](int from, int step) { for (int v = from; v >= 0 && v < header()->count(); v += step) if (!header()->isSectionHidden(header()->logicalIndex(v))) return true; return false; };
        const bool first = !seen(at - 1, -1), last = !seen(at + 1, 1);
        o.viewItemPosition = first && last ? Option::OnlyOne : first ? Option::Beginning : last ? Option::End : Option::Middle;
    };
    cells->style = [this](const QModelIndex& i) {
        if (i.column() == model_->coverColumn()) return CellStyle{};
        CellStyle row;
        if (model_->styled()) {
            if (cachedRow_ != i.row()) {
                cachedRow_ = i.row();
                row_ = model_->style(i.row(), -1, palette());
            }
            row = *row_;
        }
        return model_->styled(i.column()) ? model_->style(i.row(), i.column(), palette(), row) : row;
    };
    setItemDelegate(cells);
    setShowGrid(false);
    setCornerButtonEnabled(false);
    setSelectionBehavior(SelectRows);
    setTabKeyNavigation(false); // Tab goes on to the next panel
    setSelectionMode(ExtendedSelection);
    setAlternatingRowColors(true);
    setWordWrap(false);
    setDragEnabled(true);
    setDragDropOverwriteMode(false);
    verticalHeader()->hide();
    verticalHeader()->setMinimumSectionSize(1);
    verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    updateRowHeight();
    if (playlist) {
        setAcceptDrops(true);
        setDragDropMode(DragDrop);
        setDefaultDropAction(Qt::MoveAction);
        setDropIndicatorShown(false); // see dropLine()
    }
    header()->setSectionsClickable(true);
    header()->setSectionsMovable(true);
    header()->setHighlightSections(false);
    header()->setStretchLastSection(false);
    header()->setFirstSectionMovable(true);
    const auto widths = [this] {
        fitting_ = true;
        for (size_t i = 0; i < model_->columns().size(); ++i) setColumnWidth(int(i), model_->columns()[i].width);
        chooseColumns();
        fitting_ = false;
        fit();
    };
    widths();
    connect(model_, &QAbstractItemModel::modelReset, this, widths);
    if (!playlist) { // results show no covers
        auto columns = model_->columns();
        std::erase_if(columns, [](auto& c) { return c.format == kCover; });
        model_->setColumns(columns);
    }
    connect(header(), &QHeaderView::sectionResized, this, [this](int i, int, int width) {
        if (!playlist_ || fitting_ || header()->isSectionHidden(i)) return;
        auto columns = loadColumns(c_->settings());
        if (size_t(i) >= columns.size() || columns[size_t(i)].width == width) return;
        columns[size_t(i)].width = width;
        const QSignalBlocker quiet(model_);
        const_cast<std::vector<Column>&>(model_->columns())[size_t(i)].width = width;
        saveColumns(c_->settings(), columns);
        if (i == model_->coverColumn()) {
            resized_.start();
            if (!fitted(c_->settings())) return; // it grows again once the mouse rests
        }
        fit(i);
    });
    connect(header(), &QHeaderView::sectionMoved, this, &TrackView::moved);
    resized_.setSingleShot(true);
    resized_.setInterval(150);
    connect(&resized_, &QTimer::timeout, this, &TrackView::showStyle);
    connect(c_, &Controller::libraryChanged, &covers_, &Covers::clear); // files may have changed
    for (auto changed : {&Controller::componentsChanged, &Controller::artworkChanged}) connect(c_, changed, this, [this] { covers_.clear(); viewport()->update(); }); // there may be others now
    connect(&covers_, &Covers::ready, this, &TrackView::coverKnown);
    connect(header(), &QHeaderView::sectionClicked, this, [this](int i) {
        if (!playlist_ || i == model_->coverColumn()) return;
        // Sorts the playlist itself; a second click turns it round.
        static int last = -1;
        static bool descending = false;
        descending = last == i && !descending;
        last = i;
        if (c_->lists().sort(model_->list(), core::TitleFormat(std8(model_->columns()[size_t(i)].sort.isEmpty() ? model_->columns()[size_t(i)].format : model_->columns()[size_t(i)].sort)), descending, {}, model_->grouping())) c_->edited();
    });
    scroll_.setInterval(40);
    connect(&scroll_, &QTimer::timeout, this, [this] {
        const int y = band_ ? band_->to.y() : 0, beyond = y < 0 ? y : std::max(0, y - viewport()->height() + 1);
        if (!beyond) return;
        const int step = verticalScrollMode() == ScrollPerItem ? 1 : std::max(1, itemRowHeight());
        verticalScrollBar()->setValue(verticalScrollBar()->value() + (beyond < 0 ? -1 : 1) * std::min(10, 1 + std::abs(beyond) / 20) * step);
        viewport()->update(); // it was moved along with the rows
        moveBand(band_->to);
    });
    // Panels that show the selection need not follow every step of a fast change.
    selected_.setSingleShot(true);
    selected_.setInterval(50);
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, &selected_, qOverload<>(&QTimer::start));
    connect(&selected_, &QTimer::timeout, this, [this] {
        if (auto t = selectedTracks(); !t.empty() || hasFocus()) c_->setSelection(std::move(t));
        if (!playlist_) return;
        const auto items = selection();
        c_->setChosen(model_->list(), {items.begin(), items.end()});
    });
    if (playlist_) {
        header()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(header(), &QWidget::customContextMenuRequested, this, &TrackView::headerMenu);
        connect(c_, &Controller::styleChanged, this, &TrackView::showStyle);
        showStyle();
    }
    connect(this, &QTableView::doubleClicked, this, &TrackView::activate);
    connect(c_, &Controller::trackChanged, model_, &TrackModel::refresh);
    connect(c_, &Controller::songChanged, model_, &TrackModel::refresh);
    connect(c_, &Controller::statisticsChanged, model_, &TrackModel::refresh);
    connect(c_, &Controller::stateChanged, model_, &TrackModel::refresh);
    connect(c_, &Controller::positionChanged, model_, &TrackModel::tick);
    if (playlist) {
        connect(selectionModel(), &QItemSelectionModel::currentChanged, c_, [this](const QModelIndex& i) { if (const size_t r = model_->item(i.row()); r != SIZE_MAX) c_->setCursor(r); });
        connect(c_, &Controller::listsChanged, this, [this] { reload(); });
        connect(c_, &Controller::activeChanged, this, [this] { reload(); scrollToTop(); });
        connect(c_, &Controller::trackChanged, this, [this] { if (c_->settings().value("cursor_follows_playback", true).toBool()) showPlaying(); });
        reload();
    }
}

void TrackView::reload() { reload(false); }
void TrackView::reload(bool style) {
    const core::Playlist* p = c_->lists().find(c_->active());
    if (!p) return;
    if (resting && resting()) { model_->setItems({}, 0); return; }
    std::vector<uint64_t> selected;
    uint64_t current = 0;
    if (model_->list() == p->id) {
        for (const size_t r : selection()) selected.push_back(model_->items()[r].id);
        if (const size_t r = model_->item(currentIndex().row()); r != SIZE_MAX) current = model_->items()[r].id;
    }
    const QModelIndex top = indexAt({0, 0});
    const size_t first = top.isValid() ? model_->itemFrom(top.row()) : 0;
    const bool atHeader = top.isValid() && model_->header(top.row());
    if (style) {
        const auto columns = loadColumns(c_->settings());
        const auto same = [](const Column& a, const Column& b) { return a.title == b.title && a.format == b.format && a.width == b.width && a.right == b.right && a.centre == b.centre && a.sort == b.sort && a.style == b.style && a.lists == b.lists && a.except == b.except && a.pinned == b.pinned; };
        if (!std::equal(columns.begin(), columns.end(), model_->columns().begin(), model_->columns().end(), same)) model_->setColumns(columns);
        fit();
        model_->setStyle(c_->settings().value("playlist_style").toString());
        model_->setGrouping(c_->settings().value("playlist_group").toString(), coverSpace());
        resized_.stop(); // this was it
    }
    chooseColumns();
    std::sort(selected.begin(), selected.end());
    const int oldRows = model_->rowCount();
    if (!model_->setItems(p->items, p->id, style)) return model_->refresh(); // another playlist changed, or the queue
    if (oldRows > 4096 && model_->rowCount() < oldRows / 2) c_->giveBackMemory();
    // As few ranges as possible, also across headers: Qt goes through all of them for much of what it does.
    QItemSelection again;
    int from = -1, to = -1;
    const auto add = [&] { if (from >= 0) again.select(model_->index(from, 0), model_->index(to, model_->columnCount() - 1)); from = -1; };
    for (int r = 0; r < model_->rowCount(); ++r) {
        const size_t item = model_->item(r);
        if (item == SIZE_MAX) continue;
        const uint64_t id = p->items[item].id;
        if (!selected.empty() && std::binary_search(selected.begin(), selected.end(), id)) { if (from < 0) from = r; to = r; }
        else add();
        if (id == current) selectionModel()->setCurrentIndex(model_->index(r, firstVisibleColumn()), QItemSelectionModel::NoUpdate);
    }
    add();
    selected_.start(); // the tracks may be new, or gone
    selectionModel()->select(again, QItemSelectionModel::Select);
    if (first < p->items.size()) {
        const int r = model_->row(first);
        scrollTo(model_->index(r - (r > 0 && model_->header(r - 1) && (atHeader || !first)), firstVisibleColumn()), PositionAtTop);
    }
}

std::vector<size_t> TrackView::selection() const {
    std::vector<size_t> rows;
    for (auto& range : selectionModel()->selection()) for (int r = range.top(); r <= range.bottom(); ++r) if (const size_t item = model_->item(r); item != SIZE_MAX) rows.push_back(item);
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}
std::vector<core::TrackRef> TrackView::selectedTracks() const {
    std::vector<core::TrackRef> out;
    for (const size_t r : selection()) out.push_back(model_->items()[r].track);
    return out;
}

// Columns, album headers and covers

TrackModel::CoverSpace TrackView::coverSpace(int width) const {
    const int column = model_->coverColumn();
    if (column < 0) return {};
    if (width < 0) width = header()->sectionSize(column);
    const int row = QFontMetrics(lookFont("playlist")).height() + 4;
    width = std::clamp(width - 4, 16, 1000);
    const int given = model_->columns()[size_t(column)].width - 4; // also while the column is wider
    return {width, row, std::clamp(given, 16, width), c_->settings().value("playlist_cover_square", false).toBool()};
}
void TrackView::showStyle() { updateRowHeight(); reload(true); }
void TrackView::headerMenu(const QPoint& at) {
    const QPointer<QMenu> menu = new QMenu(this); // not on the stack: if the layout changes while it is open, it goes with us
    fillHeaderMenu(*menu, header()->logicalIndexAt(at));
    menu->exec(header()->mapToGlobal(at));
    delete menu;
}
void TrackView::fillHeaderMenu(QMenu& menu, int at) {
    auto columns = loadColumns(c_->settings());
    const QString group = c_->settings().value("playlist_group").toString();
    const int cover = model_->coverColumn();
    const auto check = [](QAction* a, bool on) { a->setCheckable(true); a->setChecked(on); };
    // All there are: ours, those of the user, and what else is shown
    std::vector<Column> all = builtInColumns();
    const auto known = ownColumns(c_->settings());
    for (auto& c : all) for (auto& own : known) if (own.pinned && sameColumn(c, own)) c = own;
    const auto add = [&](const Column& c) { if (c.format != kCover && std::none_of(all.begin(), all.end(), [&](auto& x) { return sameColumn(x, c); })) all.push_back(c); };
    for (auto& c : known) add(c);
    for (auto& c : columns) add(c);
    const auto entry = [&](QMenu* to, const Column& one) {
        const auto here = std::find_if(columns.begin(), columns.end(), [&](auto& c) { return sameColumn(c, one); });
        const long place = here == columns.end() ? -1 : here - columns.begin();
        auto* a = to->addAction(QString(place < 0 ? one.title : here->title).replace('&', "&&"), this, [=, this]() mutable {
            if (place < 0) columns.push_back(one);
            else {
                if (auto own = ownColumns(c_->settings()); !isBuiltIn(one) || columns[size_t(place)].pinned) { // or it would be lost
                    std::erase_if(own, [&](auto& c) { return sameColumn(c, one); });
                    own.push_back(columns[size_t(place)]);
                    storeOwnColumns(c_->settings(), own);
                }
                columns.erase(columns.begin() + place);
            }
            setPlaylistStyle(c_, columns, group);
        });
        check(a, place >= 0);
        a->setEnabled(place < 0 || columns.size() > 1);
    };
    const auto isPinned = [&](const Column& c) { const auto here = std::find_if(columns.begin(), columns.end(), [&](auto& x) { return sameColumn(x, c); }); return here == columns.end() ? c.pinned : here->pinned; };
    std::vector<Column> pinned;
    for (auto& c : all) if (isPinned(c)) pinned.push_back(c);
    std::stable_sort(pinned.begin(), pinned.end(), [](auto& a, auto& b) { return QString::localeAwareCompare(a.title, b.title) < 0; });
    for (auto& c : pinned) entry(&menu, c);
    if (!pinned.empty()) menu.addSeparator();
    auto* shown = menu.addMenu("Columns");
    for (size_t i = 0; i < all.size(); ++i) {
        if (i == builtInColumns().size()) shown->addSeparator();
        if (!isPinned(all[i])) entry(shown, all[i]);
    }
    const auto more = [this] { emit c_->preferencesWanted("Playlist View"); };
    shown->addSeparator();
    shown->addAction("More...", this, more);
    if (at >= 0 && at < int(columns.size()) && at != cover) {
        auto* sides = menu.addMenu("Alignment");
        auto* one = new QActionGroup(sides);
        const Column now = columns[size_t(at)];
        for (auto& [name, centre, right] : std::initializer_list<std::tuple<const char*, bool, bool>>{{"Left", false, false}, {"Centre", true, false}, {"Right", false, true}}) {
            auto* a = one->addAction(sides->addAction(name, this, [=, this]() mutable {
                columns[size_t(at)].centre = centre;
                columns[size_t(at)].right = right;
                setPlaylistStyle(c_, columns, group);
            }));
            check(a, right == now.right && (now.right || centre == now.centre));
        }
        if (now.pinned || columns::active(c_->settings()))
            check(menu.addAction("Pin to this menu", this, [=, this]() mutable {
                columns[size_t(at)].pinned = !now.pinned;
                setPlaylistStyle(c_, columns, group);
            }), now.pinned);
    }
    auto* groups = menu.addMenu("Grouping");
    auto* one = new QActionGroup(groups);
    auto schemes = builtInGroupings();
    for (auto& g : ownGroupings(c_->settings())) schemes.push_back(g);
    if (std::none_of(schemes.begin(), schemes.end(), [&](auto& g) { return g.format == group; })) schemes.push_back({"Custom", group});
    bool found = false;
    for (size_t i = 0; i < schemes.size(); ++i) {
        if (i == builtInGroupings().size()) groups->addSeparator();
        const Pattern scheme = schemes[i];
        auto* a = one->addAction(groups->addAction(QString(scheme.title).replace('&', "&&"), this, [=, this] { setPlaylistStyle(c_, scheme.format == group || c_->settings().contains("playlist_cover") ? columns : withCoverFor(scheme.format, columns, coverWidth(c_->settings())), scheme.format); }));
        check(a, scheme.format == group && !std::exchange(found, found || scheme.format == group));
    }
    groups->addSeparator();
    groups->addAction("More...", this, more);
    check(menu.addAction("Album cover", this, [=, this]() mutable {
        if (cover >= 0) columns.erase(columns.begin() + cover);
        else columns.push_back({"Album cover", kCover, coverWidth(c_->settings()), false});
        c_->settings().setValue("playlist_cover", cover < 0);
        setPlaylistStyle(c_, columns, group);
    }), cover >= 0);
    if (cover >= 0) {
        const bool square = c_->settings().value("playlist_cover_square", false).toBool();
        const bool grows = growing(c_->settings());
        auto* a = menu.addAction("Album cover fills free space", this, [this, grows] { c_->settings().setValue("playlist_cover_grows", !grows); emit c_->styleChanged(); });
        check(a, grows);
        a->setEnabled(!fitted(c_->settings())); // which leaves none
        check(menu.addAction("Fit covers into a square", this, [this, square] { c_->settings().setValue("playlist_cover_square", !square); emit c_->styleChanged(); }), square);
    }
    const bool fits = fitted(c_->settings());
    check(menu.addAction("Fit columns to the window", this, [this, fits] { c_->settings().setValue("playlist_fit", !fits); emit c_->styleChanged(); }), fits);
    const bool apart = artistApart(columns);
    menu.addAction(apart ? "Combine album && artist columns" : "Separate album && artist columns", this, [=, this] { setPlaylistStyle(c_, withArtistApart(columns, !apart), group); });
    menu.addSeparator();
    for (auto& style : playlistStyles()) // without those that the entries above lead to
        if (!artistApart(style.columns) && style.name != "Group by albums, without covers") menu.addAction(style.name, this, [this, &style] { setPlaylistStyle(c_, style); });
}
void TrackView::chooseColumns() {
    const auto& columns = model_->columns();
    const core::Playlist* p = playlist_ ? c_->lists().find(c_->active()) : nullptr;
    std::vector<bool> shown;
    for (auto& c : columns) shown.push_back(!p || c.isFor(qt(p->name)));
    if (std::none_of(shown.begin(), shown.end(), [](bool on) { return on; })) shown.assign(shown.size(), true); // or there would be no header to change it
    bool changed = false;
    for (size_t i = 0; i < shown.size() && int(i) < header()->count(); ++i) {
        if (header()->isSectionHidden(int(i)) != shown[i]) continue;
        const bool before = std::exchange(fitting_, true);
        header()->setSectionHidden(int(i), !shown[i]);
        fitting_ = before;
        changed = true;
    }
    if (changed) fit();
}
void TrackView::fit(int keep) {
    if (!playlist_ || fitting_ || !isVisible()) return;
    if (fitted(c_->settings())) fitColumns(keep);
    else growCover();
    if (model_->coverColumn() >= 0 && !(coverSpace() == model_->coverSpace())) resized_.start(); // the pictures and their rows follow once this rests
}
void TrackView::growCover() { // to what the others leave. The width that it was given is the least, and stays as it is stored
    const int cover = model_->coverColumn();
    if (cover < 0) return;
    int room = viewport()->width();
    for (int i = 0; i < header()->count(); ++i) if (i != cover) room -= header()->sectionSize(i);
    // Where a cover of that size would need a scroll bar, there is room for one, as it would have to be smaller with it, and so on
    if (const auto space = coverSpace(room); !verticalScrollBar()->isVisible() && model_->rowsWith(space) * space.row > viewport()->height()) room -= verticalScrollBar()->sizeHint().width();
    const int least = model_->columns()[size_t(cover)].width;
    fitting_ = true;
    setColumnWidth(cover, growing(c_->settings()) ? std::max(least, room) : least);
    fitting_ = false;
}
void TrackView::fitColumns(int keep) {
    const auto& columns = model_->columns();
    const int cover = model_->coverColumn(), count = int(columns.size());
    // Those after the one that was made wider or narrower take or give the room, else all
    int last = count - 1;
    while (last > 0 && header()->isSectionHidden(last)) --last;
    const auto free = [&](int i) { return i != cover && i != keep && !header()->isSectionHidden(i) && (keep < 0 || keep == last || i > keep); };
    int room = viewport()->width();
    double sum = 0;
    int left = 0;
    for (int i = 0; i < count; ++i) {
        if (free(i)) { sum += columns[size_t(i)].width; ++left; }
        else room -= header()->sectionSize(i);
    }
    fitting_ = true;
    if (!left && keep >= 0 && cover > keep) { // only the cover can take or give the room
        constexpr int kLeast = 60;
        const int all = room + header()->sectionSize(cover);
        if (all < kLeast) setColumnWidth(keep, std::max(20, header()->sectionSize(keep) + all - kLeast));
        setColumnWidth(cover, std::max(kLeast, all));
    }
    for (int i = 0; i < count; ++i) {
        if (!free(i)) continue;
        const int width = std::max(20, --left ? int(std::lround(room * columns[size_t(i)].width / sum)) : room);
        room -= width;
        sum -= columns[size_t(i)].width;
        setColumnWidth(i, width);
    }
    fitting_ = false;
    if (keep < 0) return;
    // As they are seen now, so that they keep their shares when the window changes
    auto now = loadColumns(c_->settings());
    if (now.size() != columns.size()) return;
    for (int i = 0; i < count; ++i) if (!header()->isSectionHidden(i)) const_cast<std::vector<Column>&>(columns)[size_t(i)].width = now[size_t(i)].width = header()->sectionSize(i);
    saveColumns(c_->settings(), now);
}
void TrackView::updateRowHeight() {
    const int h = QFontMetrics(lookFont("playlist")).height() + 4;
    if (verticalHeader()->defaultSectionSize() != h) verticalHeader()->setDefaultSectionSize(h);
}
int TrackView::firstVisibleColumn() const {
    for (int i = 0; i < header()->count(); ++i) {
        const int logical = header()->logicalIndex(i);
        if (!header()->isSectionHidden(logical)) return logical;
    }
    return 0;
}
void TrackView::resizeEvent(QResizeEvent* e) {
    QTableView::resizeEvent(e);
    fit();
}
void TrackView::showEvent(QShowEvent* e) {
    QTableView::showEvent(e);
    updateRowHeight();
    fit();
}
void TrackView::changeEvent(QEvent* e) {
    QTableView::changeEvent(e);
    if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange) updateRowHeight();
}
void TrackView::moved(int, int from, int to) {
    if (!playlist_ || moving_) return;
    // The list of columns is put into that order, and the header back into the list's
    QTimer::singleShot(0, this, [this, from, to] {
        moving_ = true;
        header()->moveSection(to, from);
        moving_ = false;
        auto columns = loadColumns(c_->settings());
        if (size_t(std::max(from, to)) >= columns.size()) return;
        const Column c = columns[size_t(from)];
        columns.erase(columns.begin() + from);
        columns.insert(columns.begin() + to, c);
        setPlaylistStyle(c_, columns, c_->settings().value("playlist_group").toString());
    });
}
void TrackView::drawHeader(QPainter* p, const QRect& rect, const TrackModel::Group& group, int row) const {
    const CellStyle own = model_->styled() ? model_->style(row, -1, palette()) : CellStyle{};
    if (own.back.isValid()) p->fillRect(rect, own.back);
    const QRect r(group.level * 14, rect.y(), viewport()->width() - group.level * 14, rect.height());
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    const QColor colour = dark ? palette().color(QPalette::Highlight).lighter(150) : palette().color(QPalette::Highlight).darker(110);
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 1.1);
    p->setFont(f);
    p->setPen(own.text.isValid() ? own.text : colour);
    const QFontMetrics m(f);
    const QString text = m.elidedText(model_->groupTitle(group), Qt::ElideRight, r.width() - 12);
    p->drawText(r.adjusted(4, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
    const int from = r.x() + m.horizontalAdvance(text) + 14;
    if (own.lineColour.isValid()) p->setPen(own.lineColour);
    if (from < r.right() - 8 && own.line.value_or(true)) p->drawLine(from, r.center().y(), r.right() - 4, r.center().y());
    drawEdges(p, rect, own, palette());
}
void TrackView::coverKnown(const QString& path, double tall) {
    // Rows that come or go must not move what is being looked at
    const QPersistentModelIndex top = indexAt({0, 0});
    const int col = firstVisibleColumn();
    const QPersistentModelIndex next = top.isValid() ? model_->index(model_->row(std::min(model_->itemFrom(top.row()), model_->items().size() - 1)), col) : QModelIndex();
    const bool looking = top.isValid();
    const int rows = model_->rowCount();
    model_->setCover(std8(path), tall);
    if (looking && model_->rowCount() != rows) {
        const int r = next.row();
        scrollTo(top.isValid() ? QModelIndex(top) : model_->index(r - (r > 0 && model_->header(r - 1)), col), PositionAtTop); // it was one of the empty rows
    }
    if (model_->rowCount() != rows) fit();
    viewport()->update();
}
// Qt would show places in the gaps, though what is dropped in one goes to the end of the album above it
int TrackView::dropLine(const QPoint& at) const {
    const QModelIndex i = indexAt(at);
    if (!i.isValid()) return -1;
    const QRect r = visualRect(i);
    int row = i.row() + (at.y() >= r.center().y()); // it goes before this one, as Qt sees it
    while (model_->isGap(row - 1)) --row;
    return r.top() + (row - i.row()) * r.height();
}
void TrackView::showDropLine(int y) { if (std::exchange(line_, y) != y) viewport()->update(); }
void TrackView::dragMoveEvent(QDragMoveEvent* e) {
    QTableView::dragMoveEvent(e);
    showDropLine(e->isAccepted() ? dropLine(e->position().toPoint()) : -1);
}
void TrackView::dragLeaveEvent(QDragLeaveEvent* e) { showDropLine(-1); QTableView::dragLeaveEvent(e); }
void TrackView::dropEvent(QDropEvent* e) { showDropLine(-1); QTableView::dropEvent(e); }

void TrackView::paintEvent(QPaintEvent* e) {
    cachedRow_ = -1;
    row_.reset();
    QTableView::paintEvent(e);
    cachedRow_ = -1;
    row_.reset();
    if (const QModelIndex at = currentIndex(); hasFocus() && model_->item(at.row()) != SIZE_MAX) {
        QStyleOptionFocusRect o;
        o.initFrom(this);
        o.state |= QStyle::State_KeyboardFocusChange;
        o.backgroundColor = palette().color(selectionModel()->isSelected(at) ? QPalette::Highlight : QPalette::Base);
        o.rect = QRect(-horizontalOffset(), rowViewportPosition(at.row()), header()->length(), rowHeight(at.row()));
        QPainter p(viewport());
        style()->drawPrimitive(QStyle::PE_FrameFocusRect, &o, &p, this);
    }
    if (model_->grouped()) {
        const int h = itemRowHeight(), count = model_->rowCount();
        if (h > 0 && count > 0) {
            const int first = std::max(0, (e->rect().top() + verticalOffset()) / h);
            const int last = std::min(count - 1, (e->rect().bottom() + verticalOffset()) / h);
            QPainter p(viewport());
            for (int r = first; r <= last; ++r)
                if (const auto* group = model_->header(r))
                    drawHeader(&p, QRect(0, rowViewportPosition(r), viewport()->width(), rowHeight(r)), *group, r);
        }
    }
    paintCovers();
    if (line_ < 0 && !band_) return;
    QPainter p(viewport());
    if (band_ && !bandRect().isEmpty()) {
        QStyleOptionRubberBand o;
        o.initFrom(viewport());
        o.shape = QRubberBand::Rectangle;
        o.opaque = false;
        o.rect = bandRect();
        style()->drawControl(QStyle::CE_RubberBand, &o, &p);
    }
    if (line_ < 0) return;
    QStyleOption o;
    o.initFrom(this);
    o.rect = QRect(0, line_, viewport()->width(), 0);
    style()->drawPrimitive(QStyle::PE_IndicatorItemViewItemDrop, &o, &p, this);
}
void TrackView::paintCovers() {
    const int column = model_->coverColumn();
    if (column < 0 || !model_->grouped()) return;
    const QModelIndex top = indexAt({0, 0}), bottom = indexAt({0, viewport()->height() - 1});
    if (!top.isValid()) return;
    QPainter p(viewport());
    covers_.begin();
    const auto& groups = model_->groups();
    auto g = std::upper_bound(groups.begin(), groups.end(), top.row(), [](int row, auto& group) { return row < group.row; });
    if (g != groups.begin()) --g;
    const auto& space = model_->coverSpace(); // what the rows are made for, while the column is being resized
    const int height = visualRect(top).height(), x = columnViewportPosition(column);
    const double ratio = devicePixelRatioF();
    for (; g != groups.end() && (!bottom.isValid() || g->row <= bottom.row()); ++g) {
        const int y = visualRect(top).y() + (g->row - top.row()) * height;
        const QRect place(x, y, header()->sectionSize(column), g->rows * height);
        p.setClipping(false);
        p.fillRect(place, palette().color(QPalette::Base)); // over the stripes and the selection
        const QSizeF room = space.room(g->count);
        constexpr double kMost = 768; // pixels; so that all that are seen at once fit into the cache
        const auto& track = model_->items()[g->first].track;
        const QPixmap* cover = covers_.get(track, (room * std::min(ratio, kMost / std::max(room.width(), room.height()))).toSize());
        if (!cover) cover = covers_.last(track);
        if (!cover || cover->isNull()) continue;
        const QSizeF shown = QSizeF(cover->size()).scaled(room, Qt::KeepAspectRatio);
        p.setClipRect(place);
        p.drawPixmap(QRectF(QPointF(x + (place.width() - shown.width()) / 2, y + 2 + (space.square ? std::max(0.0, (std::min(room.width(), room.height()) - shown.height()) / 2) : 0)), shown), *cover, QRectF(cover->rect()));
    }
}
int TrackView::itemRowHeight() const { return verticalHeader()->defaultSectionSize(); }
QRect TrackView::bandRect() const {
    const QPoint from = band_->from - QPoint(horizontalOffset(), verticalOffset());
    return QRect(QPoint(std::min(from.x(), band_->to.x()), std::min(from.y(), band_->to.y())), QSize(std::abs(from.x() - band_->to.x()), std::abs(from.y() - band_->to.y())));
}
void TrackView::moveBand(const QPoint& to) {
    const QRect old = bandRect();
    band_->to = to;
    const QRect now = bandRect();
    viewport()->update(old.adjusted(-2, -2, 2, 2));
    viewport()->update(now.adjusted(-2, -2, 2, 2));
    QItemSelection touched = band_->before;
    const int height = itemRowHeight(), rows = model_->rowCount();
    const int left = now.left() + horizontalOffset(), top = now.top() + verticalOffset(), bottom = top + now.height();
    if (height > 0 && rows && band_->from != to + QPoint(horizontalOffset(), verticalOffset()) && left < header()->length() && bottom >= 0 && top < rows * height)
        touched.merge({model_->index(std::max(0, top) / height, 0), model_->index(std::min(rows - 1, bottom / height), model_->columnCount() - 1)}, QItemSelectionModel::Select);
    selectionModel()->select(touched, QItemSelectionModel::ClearAndSelect);
}
void TrackView::endBand() {
    if (!band_) return;
    scroll_.stop();
    viewport()->update();
    // Keys go on from the track where it ended
    const int height = itemRowHeight();
    if (const int y = band_->to.y() + verticalOffset(); height > 0 && y >= 0)
        if (const QModelIndex at = model_->index(std::min(y / height, model_->rowCount() - 1), firstVisibleColumn()); model_->item(at.row()) != SIZE_MAX && selectionModel()->isSelected(at)) selectionModel()->setCurrentIndex(at, QItemSelectionModel::NoUpdate);
    band_.reset();
}
void TrackView::mouseMoveEvent(QMouseEvent* e) {
    if (band_ && !(e->buttons() & Qt::LeftButton)) endBand(); // let go where we did not see it
    if (band_) moveBand(e->position().toPoint());
    if (!apart_) QTableView::mouseMoveEvent(e);
}
void TrackView::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) endBand();
    if (!std::exchange(apart_, false)) QTableView::mouseReleaseEvent(e);
}
void TrackView::mousePressEvent(QMouseEvent* e) {
    // A header stands for its tracks
    const QModelIndex at = indexAt(e->pos());
    const auto* group = e->button() == Qt::MiddleButton ? nullptr : model_->header(at.row());
    endBand();
    apart_ = group || model_->isGap(at.row()) || (!at.isValid() && e->button() == Qt::LeftButton);
    if (!apart_) return QTableView::mousePressEvent(e);
    if (!group) {
        if (e->button() != Qt::LeftButton) return;
        const bool more = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
        if (!more) clearSelection();
        band_ = Band{e->pos() + QPoint(horizontalOffset(), verticalOffset()), e->pos(), selectionModel()->selection()};
        scroll_.start();
        return;
    }
    const QModelIndex first = model_->index(model_->row(group->first), 0), last = model_->index(model_->row(group->first + group->count - 1), model_->columnCount() - 1);
    const bool more = e->modifiers() & Qt::ControlModifier;
    if (e->button() == Qt::RightButton && selectionModel()->isSelected(first)) return;
    selectionModel()->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
    selectionModel()->select(QItemSelection(first, last), more ? QItemSelectionModel::Toggle : QItemSelectionModel::ClearAndSelect);
}

void TrackView::showPlaying() {
    const auto p = c_->lists().playing(); // even if it is so short that it is over already
    if (!c_->track() || p.list != model_->list() || p.index >= model_->items().size()) return;
    const QModelIndex i = model_->index(model_->row(p.index), firstVisibleColumn());
    scrollTo(i);
    if (selection().size() <= 1) setCurrentIndex(i);
}
void TrackView::activate(const QModelIndex& i) {
    const size_t item = model_->item(i.row());
    if (item == SIZE_MAX) return;
    if (playlist_) return c_->playItem(model_->list(), item);
    // From a search: into the active playlist, and play it there.
    const core::Playlist* p = c_->lists().find(c_->active());
    const size_t at = p->items.size();
    if (!c_->lists().insert(p->id, at, {model_->items()[item].track})) return;
    c_->edited();
    c_->playItem(c_->active(), at);
}
void TrackView::removeSelected() { if (playlist_ && c_->lists().erase(model_->list(), selection())) c_->edited(); }
void TrackView::cropToSelected() {
    const auto keep = selection();
    std::vector<size_t> others;
    for (size_t i = 0; i < model_->items().size(); ++i) if (!std::binary_search(keep.begin(), keep.end(), i)) others.push_back(i);
    if (playlist_ && !keep.empty() && c_->lists().erase(model_->list(), others)) c_->edited();
}
void TrackView::enqueueSelected() {
    for (const size_t r : selection()) {
        if (playlist_) c_->lists().enqueue(model_->list(), r);
        else c_->lists().enqueue(model_->items()[r].track);
    }
    c_->edited();
}
void TrackView::showProperties() {
    const auto tracks = selectedTracks();
    if (!tracks.empty()) (new PropertiesDialog(c_, tracks, window()))->show();
}
void TrackView::copyToNewPlaylist() {
    const auto tracks = selectedTracks();
    if (tracks.empty()) return;
    const uint64_t list = c_->lists().create("New playlist");
    c_->lists().insert(list, 0, tracks);
    c_->edited();
    c_->setActive(list);
}

void openFolderOf(const core::Track& track) {
    showInFileManager(qt(track.path));
}

// The clipboard holds tracks of its own: ours would keep the whole library as it was in memory
static const QString kClipboard = "application/x-" APP_NAME "-tracks";
static struct { QByteArray mark; std::vector<core::TrackRef> tracks; } copied;

void TrackView::copySelected() {
    const auto tracks = selectedTracks();
    if (tracks.empty()) return;
    copied.tracks.clear();
    copied.tracks.reserve(tracks.size());
    core::Packer packer(tracks.size() <= 1 ? 0 : uint32_t(std::min<size_t>(64 * 1024, tracks.size() * 512)));
    for (auto& t : tracks) copied.tracks.push_back(std::make_shared<const core::Track>(t->detached(packer)));
    copied.mark = QByteArray::number(QDateTime::currentMSecsSinceEpoch());
    auto* m = new QMimeData;
    m->setData(kClipboard, copied.mark);
    QList<QUrl> urls; // for other programs
    for (auto& t : tracks) if (const QUrl u = audio::isAddress(t->path) ? QUrl(qt(t->path)) : QUrl::fromLocalFile(qt(t->path)); urls.isEmpty() || urls.back() != u) urls.append(u);
    m->setUrls(urls);
    QApplication::clipboard()->setMimeData(m);
}
void TrackView::cutSelected() {
    if (const auto* p = c_->lists().find(model_->list()); !playlist_ || !p || p->automatic()) return;
    copySelected();
    removeSelected();
}
bool TrackView::canPaste() const {
    const auto* m = QApplication::clipboard()->mimeData();
    const auto* p = c_->lists().find(model_->list());
    return playlist_ && p && !p->automatic() && m && (m->hasUrls() || (m->hasFormat(kClipboard) && m->data(kClipboard) == copied.mark));
}
void TrackView::paste() { // after what is selected
    if (!canPaste()) return;
    const auto rows = selection();
    const size_t at = rows.empty() ? model_->items().size() : rows.back() + 1;
    const auto* m = QApplication::clipboard()->mimeData();
    if (m->hasFormat(kClipboard) && m->data(kClipboard) == copied.mark) {
        if (c_->lists().insert(model_->list(), at, copied.tracks)) c_->edited();
        return;
    }
    QStringList paths;
    for (auto& u : m->urls()) paths.append(u.isLocalFile() ? u.toLocalFile() : u.toString(QUrl::FullyEncoded));
    c_->addFiles(paths, model_->list(), at);
}
void TrackView::addSortActions(QMenu* menu, bool all) {
    const auto rows = [this, all] { return all ? std::vector<size_t>{} : selection(); };
    const auto add = [&](const char* name, auto change) { // change: of the entries of a list, whether it did
        menu->addAction(name, this, [=, this] {
            const uint64_t list = c_->active();
            const auto which = rows();
            if ((all || which.size() > 1) && change(list, which)) c_->edited();
        });
    };
    add("Sort by...", [=, this](uint64_t list, const std::vector<size_t>& which) {
        const QString format = QInputDialog::getText(window(), "Sort by", "Pattern", QLineEdit::Normal, "%album artist%|%date%|%album%|%discnumber%|%tracknumber%");
        return !format.isEmpty() && list == c_->active() && which == rows() && c_->lists().sort(list, core::TitleFormat(std8(format)), false, which);
    });
    add("Randomize", [this](uint64_t list, const std::vector<size_t>& which) { return c_->lists().shuffle(list, which); });
    add("Reverse", [this](uint64_t list, const std::vector<size_t>& which) { return c_->lists().reverse(list, which); });
    for (auto [name, format] : {std::pair{"Sort by album", "%album%|%discnumber%|%tracknumber%|%title%"}, {"Sort by artist", "%artist%|%album%|%discnumber%|%tracknumber%|%title%"},
                                {"Sort by file path", "%path%|%subsong%"}, {"Sort by title", "%title%"}, {"Sort by track number", "%discnumber%|%tracknumber%"}})
        add(name, [this, format](uint64_t list, const std::vector<size_t>& which) { return c_->lists().sort(list, core::TitleFormat(format), false, which); });
}
void TrackView::openFolder() {
    if (const auto rows = selection(); !rows.empty()) if (const auto t = model_->items()[rows[0]].track; !audio::isAddress(t->path)) openFolderOf(*t);
}

// Entries of the queue that are these tracks
std::vector<size_t> TrackView::queued() const {
    std::set<uint64_t> ids;
    std::set<std::tuple<std::string, uint32_t, double>> tracks;
    if (c_->lists().queue().empty()) return {};
    for (const size_t r : selection()) {
        const auto& i = model_->items()[r];
        if (playlist_) ids.insert(i.id);
        else tracks.insert({i.track->path, i.track->subsong(), i.track->start()});
    }
    std::vector<size_t> out;
    size_t at = 0;
    for (auto& q : c_->lists().queue()) {
        if (playlist_ ? q.list == model_->list() && ids.count(q.item) : tracks.count({q.track->path, q.track->subsong(), q.track->start()})) out.push_back(at);
        ++at;
    }
    return out;
}

void TrackView::addSelectionActions(QMenu* menu) {
    const auto* p = playlist_ ? c_->lists().find(model_->list()) : nullptr;
    const size_t chosen = selection().size();
    const bool ours = chosen && p && !p->automatic();
    QAction* remove = menu->addAction("Remove", this, &TrackView::removeSelected);
    remove->setShortcut(Qt::Key_Delete);
    remove->setShortcutContext(Qt::WidgetShortcut);
    remove->setEnabled(ours);
    menu->addAction("Crop", this, &TrackView::cropToSelected)->setEnabled(ours);
    QMenu* sort = menu->addMenu("Sort");
    addSortActions(sort, false);
    sort->setEnabled(ours && chosen > 1);
}
void TrackView::addTrackActions(QMenu* menu, bool all) {
    const auto add = [&](const QString& name, auto slot, QKeySequence key, bool on) {
        QAction* a = menu->addAction(name, this, slot);
        a->setEnabled(on);
        if (!key.isEmpty()) { a->setShortcut(key); a->setShortcutContext(Qt::WidgetShortcut); }
    };
    const bool any = !selection().empty();
    if (playlist_) {
        const auto* p = c_->lists().find(model_->list());
        const bool ours = any && p && !p->automatic();
        addSelectionActions(menu);
        menu->addSeparator();
        add("Cut", &TrackView::cutSelected, QKeySequence::Cut, ours);
    }
    add("Copy", &TrackView::copySelected, QKeySequence::Copy, any);
    if (playlist_) add("Paste", &TrackView::paste, QKeySequence::Paste, canPaste());
    menu->addSeparator();
    if (!playlist_) {
        add("Add to current playlist", [this] { if (c_->lists().insert(c_->active(), SIZE_MAX, selectedTracks())) c_->edited(); }, {}, any);
        add("Send to new playlist", &TrackView::copyToNewPlaylist, {}, any);
        menu->addSeparator();
    }
    ContextActions actions;
    actions.keys = true;
    actions.enqueue = [this] { enqueueSelected(); };
    if (!queued().empty()) actions.unqueue = [this] {
        const auto which = queued();
        for (size_t i = which.size(); i-- > 0;) c_->lists().unqueue(which[i]);
        c_->edited();
    };
    if (playlist_) actions.send = [this] { copyToNewPlaylist(); };
    actions.properties = [this] { showProperties(); };
    fillContextMenu(menu, c_, selectedTracks(), actions, window(), all);
}
void TrackView::fillMenu(QMenu* menu, bool all) {
    if (!selection().empty() && (all || contextShown(c_->settings(), "play"))) {
        menu->setDefaultAction(menu->addAction("Play", this, [this] { activate(model_->index(model_->row(selection().front()), 0)); }));
        menu->addSeparator();
    }
    addTrackActions(menu, all);
}
void TrackView::contextMenuEvent(QContextMenuEvent* e) {
    const QPointer<QMenu> menu = new QMenu(this); // not on the stack: if the layout changes while it is open, it goes with us
    fillMenu(menu, e->reason() == QContextMenuEvent::Mouse && (e->modifiers() & Qt::ShiftModifier));
    menu->exec(e->globalPos());
    delete menu;
}
QModelIndex TrackView::moveCursor(CursorAction how, Qt::KeyboardModifiers) {
    const int rows = model_->rowCount(), column = firstVisibleColumn();
    const auto track = [&](int row, int step) { // the nearest that way, or else the other way
        row = std::clamp(row, 0, std::max(0, rows - 1));
        for (const int way : {step, -step})
            for (int r = row; r >= 0 && r < rows; r += way) if (model_->item(r) != SIZE_MAX) return model_->index(r, column);
        return QModelIndex();
    };
    const QModelIndex now = currentIndex();
    if (!now.isValid()) return track(0, 1);
    const int page = std::max(1, viewport()->height() / std::max(1, itemRowHeight()) - 1);
    switch (how) {
    case MoveUp: case MovePrevious: return track(now.row() - 1, -1);
    case MoveDown: case MoveNext: return track(now.row() + 1, 1);
    case MovePageUp: return track(now.row() - page, -1);
    case MovePageDown: return track(now.row() + page, 1);
    case MoveHome: return track(0, 1);
    case MoveEnd: return track(rows - 1, -1);
    case MoveLeft: case MoveRight: {
        auto* bar = horizontalScrollBar();
        const bool left = (how == MoveLeft) != isRightToLeft();
        bar->setValue(bar->value() + (left ? -bar->singleStep() : bar->singleStep()));
        return now;
    }
    }
    return now;
}
bool TrackView::viewportEvent(QEvent* e) {
    const bool done = Steady<QTableView>::viewportEvent(e);
    const auto type = e->type();
    if (type != QEvent::HoverEnter && type != QEvent::HoverMove && type != QEvent::HoverLeave) return done;
    const QModelIndex now = type == QEvent::HoverLeave ? QModelIndex() : indexAt(static_cast<QHoverEvent*>(e)->position().toPoint());
    const int before = under_.isValid() ? under_.row() : -1;
    under_ = now;
    if (before != now.row()) for (const int row : {before, now.row()}) if (row >= 0) viewport()->update(0, rowViewportPosition(row), viewport()->width(), rowHeight(row));
    return done;
}
void TrackView::keyPressEvent(QKeyEvent* e) {
    const auto plain = e->modifiers() & ~Qt::KeypadModifier;
    if (e->key() == Qt::Key_Delete && plain == Qt::NoModifier) removeSelected();
    else if (e->matches(QKeySequence::Copy)) copySelected();
    else if (e->matches(QKeySequence::Cut)) cutSelected();
    else if (e->matches(QKeySequence::Paste)) paste();
    else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && plain == Qt::NoModifier) activate(currentIndex());
    else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && plain == Qt::AltModifier) showProperties();
    else if (e->key() == Qt::Key_Q && plain == Qt::NoModifier) enqueueSelected();
    else QTableView::keyPressEvent(e);
}

} // namespace lv::ui
