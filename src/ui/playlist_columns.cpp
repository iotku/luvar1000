#include "playlist_columns.h"
#include "columns/styling.h"
#include "visualisation.h"

#include <QApplication>
#include <QPainter>
#include <QRegularExpression>
#include <QStyle>
#include <QTextLayout>

#include <algorithm>

namespace lv::ui {

namespace {
constexpr char16_t kDim = 0xE0F0, kBright = 0xE0F1; // of the private use area
constexpr int kStrongest = 3;
}

std::vector<Column> readColumns(QSettings& s, const QString& key) {
    std::vector<Column> out;
    const int n = s.beginReadArray(key);
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        out.push_back({s.value("title").toString(), s.value("format").toString(), std::max(20, s.value("width", 100).toInt()), s.value("right").toBool(), s.value("centre").toBool(), s.value("sort").toString(), s.value("style").toString(), s.value("lists").toString(), s.value("except").toBool(), s.value("pinned").toBool()});
    }
    s.endArray();
    return out;
}
void writeColumns(QSettings& s, const QString& key, const std::vector<Column>& columns) {
    s.remove(key);
    if (columns.empty()) return;
    s.beginWriteArray(key, int(columns.size()));
    for (size_t i = 0; i < columns.size(); ++i) {
        s.setArrayIndex(int(i));
        s.setValue("title", columns[i].title);
        s.setValue("format", columns[i].format);
        s.setValue("width", columns[i].width);
        s.setValue("right", columns[i].right);
        if (columns[i].centre) s.setValue("centre", true);
        if (!columns[i].sort.isEmpty()) s.setValue("sort", columns[i].sort);
        if (!columns[i].style.isEmpty()) s.setValue("style", columns[i].style);
        if (!columns[i].lists.isEmpty()) s.setValue("lists", columns[i].lists);
        if (columns[i].except) s.setValue("except", true);
        if (columns[i].pinned) s.setValue("pinned", true);
    }
    s.endArray();
}
const std::vector<Column>& builtInColumns() {
    static const std::vector<Column> all = [] {
        std::vector<Column> out = defaultColumns();
        for (auto& c : withArtistApart(out, true)) if (std::none_of(out.begin(), out.end(), [&](auto& x) { return x.format == c.format; })) out.push_back(c);
        for (auto& c : std::initializer_list<Column>{{"Title", "%title%", 250}, {"Track artist", "[%artist%]", 170}, {"Date", "[%date%]", 80}, {"Genre", "[%genre%]", 110},
                 {"Rating", "%rating_stars%", 90}, {"Play count", "%play_count%", 70, true}, {"Last played", "[%last_played%]", 140}, {"Added", "[%added%]", 140},
                 {"Codec", "%codec%[ / %codec_profile%]", 80}, {"Bitrate", "[%bitrate% kbps]", 80, true}, {"Sample rate", "[%samplerate% Hz]", 80, true},
                 {"File name", "%filename_ext%", 220}, {"Folder", "%directoryname%", 170}, {"File size", "[%filesize_natural%]", 80, true}}) out.push_back(c);
        return out;
    }();
    return all;
}
bool isBuiltIn(const Column& c) { return c.format == kCover || std::any_of(builtInColumns().begin(), builtInColumns().end(), [&](auto& b) { return b.format == c.format; }); }
bool sameColumn(const Column& a, const Column& b) { return a.format == b.format && (a.title == b.title || isBuiltIn(a)); }
std::vector<Column> ownColumns(QSettings& s) { return readColumns(s, "own_columns"); }
void storeOwnColumns(QSettings& s, const std::vector<Column>& columns) { writeColumns(s, "own_columns", columns); }

const std::vector<Pattern>& builtInGroupings() {
    static const std::vector<Pattern> all{{"None", ""}, {"By album", kAlbumHeader}, {"By artist", "%album artist%"}, {"By folder", kFolderHeader}};
    return all;
}
std::vector<Pattern> ownGroupings(const QSettings& s) { return loadPatterns(s, "own_groupings", {}, 100); }
void storeOwnGroupings(QSettings& s, const std::vector<Pattern>& groupings) { storePatterns(s, "own_groupings", groupings, {}); }

// Marks

QString marked(const QString& pattern) {
    QString out = pattern;
    bool quoted = false;
    for (QChar& c : out) {
        if (c == '\'') quoted = !quoted;
        else if (!quoted && c == '<') c = QChar(kDim);
        else if (!quoted && c == '>') c = QChar(kBright);
    }
    return out;
}
bool showsTime(const QString& pattern) { return pattern.contains("%playback_time", Qt::CaseInsensitive) || pattern.contains("%_time_", Qt::CaseInsensitive); }
QString unmarked(QString text) { return text.remove(QChar(kDim)).remove(QChar(kBright)); }
Marked readMarks(const QString& text) {
    static const QRegularExpression code("\\G\\x03(?:([0-9A-F]{6})(?:\\|([0-9A-F]{6}))?)?\\x03");
    const auto colour = [](const QString& s) { const uint n = s.toUInt(nullptr, 16); return s.isEmpty() ? QColor() : QColor(int(n & 255), int(n >> 8 & 255), int(n >> 16)); };
    Marked out;
    int level = 0;
    std::pair<QColor, QColor> now;
    out.fonts.emplace_back();
    size_t font = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == QChar(kDim)) --level;
        else if (c == QChar(kBright)) ++level;
        else if (const auto m = c == QChar(3) ? code.match(text, i) : QRegularExpressionMatch(); m.hasMatch()) {
            now = {colour(m.captured(1)), colour(m.captured(2))};
            i += m.capturedLength() - 1;
        } else if (const qsizetype end = c == QChar(6) ? text.indexOf(c, i + 2) : -1; end > 0) {
            QTextCharFormat next = out.fonts[font];
            columns::changeFont(next, text[i + 1], text.mid(i + 2, end - i - 2).split(QChar(5)));
            font = size_t(std::find(out.fonts.begin(), out.fonts.end(), next) - out.fonts.begin());
            if (font == out.fonts.size()) out.fonts.push_back(next);
            i = end;
        } else {
            out.text.append(c);
            out.font.push_back(font);
            out.levels.push_back(std::clamp(level, -kStrongest, kStrongest));
            out.colours.push_back(now);
        }
    }
    return out;
}
bool isColoured(const QString& pattern) {
    static const QRegularExpression any("\\$(rgb|hsl|blend|transition|set_font|set_format)\\(", QRegularExpression::CaseInsensitiveOption);
    return pattern.contains(any);
}

void drawEdges(QPainter* p, const QRect& r, const CellStyle& s, const QPalette& palette) {
    const std::array<QRect, 4> at{QRect(r.x(), r.y(), 1, r.height()), QRect(r.x(), r.y(), r.width(), 1), QRect(r.right(), r.y(), 1, r.height()), QRect(r.x(), r.bottom(), r.width(), 1)};
    for (size_t i = 0; i < at.size(); ++i) if (s.edges[i].on) p->fillRect(at[i], s.edges[i].colour.isValid() ? s.edges[i].colour : palette.color(QPalette::Mid));
}

void MarkedDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    if (skip && skip(index)) return p->fillRect(option.rect, option.palette.color(QPalette::Active, QPalette::Base)); // over the stripes
    const CellStyle cell = this->style ? this->style(index) : CellStyle{};
    const bool selected = option.state & QStyle::State_Selected, idle = !(option.state & QStyle::State_Active);
    const auto one = [&](const QColor& usual, const QColor& chosen, const QColor& chosenIdle) { return !selected ? usual : idle && chosenIdle.isValid() ? chosenIdle : chosen; };
    const QColor ground = one(cell.back, cell.selectedBack, cell.idleBack);
    QColor ink = one(cell.text, cell.selectedText, cell.idleText);
    QStyleOptionViewItem o = option;
    if (prepare) prepare(o, index);
    if (ground.isValid()) {
        p->fillRect(o.rect, ground);
        if (selected && !ink.isValid()) ink = o.palette.color(idle ? QPalette::Inactive : QPalette::Active, QPalette::HighlightedText);
        o.state &= ~QStyle::State_Selected; // or the desktop's style would paint over it
    }
    if (ink.isValid()) for (auto role : {QPalette::Text, QPalette::HighlightedText}) o.palette.setColor(role, ink);
    const QString text = index.data(kRole).toString();
    if (text.isEmpty()) {
        QStyledItemDelegate::paint(p, o, index);
        return drawEdges(p, option.rect, cell, option.palette);
    }
    initStyleOption(&o, index);
    o.text.clear();
    const QStyle* style = o.widget ? o.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);
    const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, o.widget) + 1;
    const QRect room = o.rect.adjusted(margin, 0, -margin, 0);
    if (room.width() <= 0) return;
    const Marked all = readMarks(text);
    QString shown = all.fonts.size() > 1 ? all.text : o.fontMetrics.elidedText(all.text, Qt::ElideRight, room.width());
    const auto group = o.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive;
    const QColor front = o.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text), back = ground.isValid() ? ground : o.palette.color(group, selected ? QPalette::Highlight : QPalette::Base);
    const QColor bright = selected ? front : accentColour(o.palette);
    const auto mix = [](const QColor& a, const QColor& b, double part) { return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * part), float(a.greenF() + (b.greenF() - a.greenF()) * part), float(a.blueF() + (b.blueF() - a.blueF()) * part)); };
    const auto lay = [](QTextLayout& l, const QList<QTextLayout::FormatRange>& parts) {
        l.setFormats(parts);
        l.beginLayout();
        QTextLine line = l.createLine();
        if (line.isValid()) line.setLineWidth(1e6);
        l.endLayout();
        return line;
    };
    if (all.fonts.size() > 1) { // parts are as wide as their fonts make them
        QList<QTextLayout::FormatRange> parts;
        for (int i = 0; i < shown.size(); ++i)
            if (const auto& f = all.fonts[all.font[size_t(i)]]; !parts.isEmpty() && parts.back().format == f) ++parts.back().length; else parts.append({i, 1, f});
        QTextLayout whole(shown, o.font);
        if (const QTextLine line = lay(whole, parts); line.isValid() && line.naturalTextWidth() > room.width()) {
            constexpr QChar kDots(0x2026);
            int cut = line.xToCursor(room.width(), QTextLine::CursorOnCharacter);
            const auto dots = [&](int at) { return QFontMetricsF(all.fonts[all.font[size_t(at)]].font().resolve(o.font)).horizontalAdvance(kDots); };
            while (cut > 0 && line.cursorToX(cut) + dots(cut - 1) > room.width()) cut = whole.previousCursorPosition(cut);
            shown = shown.left(cut) + kDots;
        }
    }
    QTextLayout layout(shown, o.font);
    QList<QTextLayout::FormatRange> parts;
    for (int i = 0; i < shown.size(); ++i) { // the last level goes on for the dots
        const size_t at = std::min(size_t(i), all.levels.size() - 1);
        const int level = all.levels.empty() ? 0 : all.levels[at];
        const QColor own = all.levels.empty() ? QColor() : selected ? all.colours[at].second : all.colours[at].first; // made for the usual background, so not used when selected
        const QColor base = own.isValid() ? own : front;
        QTextCharFormat f = all.levels.empty() ? QTextCharFormat() : all.fonts[all.font[at]];
        f.setForeground(level < 0 ? mix(base, back, -level * 0.25) : level ? mix(base, bright, 0.25 + level * 0.25) : base);
        if (!parts.isEmpty() && parts.back().format == f) ++parts.back().length;
        else parts.append({i, 1, f});
    }
    const QTextLine line = lay(layout, parts);
    if (!line.isValid()) return;
    const double width = line.naturalTextWidth();
    const double x = o.displayAlignment & Qt::AlignRight ? room.right() + 1 - width : o.displayAlignment & Qt::AlignHCenter ? room.x() + (room.width() - width) / 2 : room.x();
    p->save();
    p->setClipRect(o.rect, Qt::IntersectClip);
    p->setPen(front);
    layout.draw(p, {x, o.rect.y() + (o.rect.height() - line.height()) / 2});
    p->restore();
    drawEdges(p, option.rect, cell, option.palette);
}

} // namespace lv::ui
