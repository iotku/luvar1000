// What a playlist can show: columns and album headers to choose from, ours and those the user made, and dimmed or
// highlighted parts of columns.
#pragma once
#include "library_actions.h"
#include "playlist_view.h"

#include <QColor>
#include <functional>
#include <QStyledItemDelegate>
#include <QTextCharFormat>

namespace lv::ui {

std::vector<Column> readColumns(QSettings& settings, const QString& key);
void writeColumns(QSettings& settings, const QString& key, const std::vector<Column>& columns);
const std::vector<Column>& builtInColumns();   // without covers, which have an entry of their own
bool isBuiltIn(const Column& column);          // whatever its title
bool sameColumn(const Column& a, const Column& b); // but for width and side
std::vector<Column> ownColumns(QSettings& settings); // also while they are hidden
void storeOwnColumns(QSettings& settings, const std::vector<Column>& columns);

const std::vector<Pattern>& builtInGroupings();
std::vector<Pattern> ownGroupings(const QSettings& settings);
void storeOwnGroupings(QSettings& settings, const std::vector<Pattern>& groupings);

// In the pattern of a column, <text> is dimmed and >text< highlighted; up to three of them make it stronger. Inside
// quotes these are ordinary characters, as they are in tags.
QString marked(const QString& pattern);  // with marks in their place, which no tag has
QString unmarked(QString text);          // what a pattern gave, without them
bool isColoured(const QString& pattern); // whether it has $rgb(), $set_font() or the like, see core::TitleFormat::kColours and kFonts
bool showsTime(const QString& pattern);  // whether it changes while a track plays
struct Marked {
    QString text;
    std::vector<int> levels; // of each character: below 0 dimmed, above highlighted
    std::vector<std::pair<QColor, QColor>> colours; // also of each: usual and selected, not valid if there is none
    std::vector<size_t> font;           // also of each: one of these, of which the first is the usual one
    std::vector<QTextCharFormat> fonts;
};
Marked readMarks(const QString& text);

void drawEdges(QPainter* p, const QRect& cell, const CellStyle& style, const QPalette& palette);

class MarkedDelegate : public QStyledItemDelegate { // draws them
    Q_OBJECT

public:
    static constexpr int kRole = Qt::UserRole + 40; // of the model: the text with marks, if it has any
    using QStyledItemDelegate::QStyledItemDelegate;
    std::function<bool(const QModelIndex&)> skip;       // if set and true, leaves the cell unpainted (group headers and cover gaps)
    std::function<void(QStyleOptionViewItem&, const QModelIndex&)> prepare; // if set, what the view knows better than Qt
    std::function<CellStyle(const QModelIndex&)> style; // if set
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

} // namespace lv::ui
