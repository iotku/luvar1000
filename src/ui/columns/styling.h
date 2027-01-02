// Fonts and colours within title formatting: $rgb, $set_format, $set_font and their like.
#pragma once
#include <QString>

class QFont;
class QTextCharFormat;
class QTextDocument;

namespace lv::ui::columns {

// The pattern for core::TitleFormat, with marks in the place of such functions. Also turns $set_global and $get_global into $puts and $get
QString marked(const QString& pattern);
QString coloured(const QString& pattern); // with its colours, fonts and $set_style(), but without comments: what core::TitleFormat knows of it
QString plain(const QString& pattern); // the same without marks: what is shown in one font and colour. Stays as it is if it has none of them
void changeFont(QTextCharFormat& now, QChar kind, const QStringList& arguments); // f: as by $set_font(), s: $set_format(), r: back to the usual one
void showMarked(QTextDocument* document, const QString& text, const QFont& font); // the text that a marked pattern gave

} // namespace lv::ui::columns
