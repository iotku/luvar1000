// Colours and fonts, as the user wants them.
#pragma once
#include <QFont>
#include <QMap>
#include <QSettings>
#include <QString>

namespace lv::ui {

struct Look {
    QString theme;                 // "dark", "light" or empty for the system's
    QMap<QString, QString> colours; // those that differ from the theme, such as "#102030"; by the names in kColours
    QMap<QString, QString> fonts;   // those that differ from the system's, as QFont writes them; by the names in kFonts
    bool operator==(const Look&) const = default;
};
struct LookPart { const char *name, *title; };
constexpr LookPart kColours[] = {{"text", "Text"}, {"background", "Background"}, {"selection", "Selection and highlights"}};
constexpr LookPart kFonts[] = {{"general", "Everything else"}, {"playlist", "Playlist"}, {"album_list", "Album list and Facets"}, {"tabs", "Playlist tabs"}};

Look loadLook(QSettings& settings);
void saveLook(QSettings& settings, const Look& look);
void applyLook(const Look& look); // to the whole program
QFont lookFont(const char* name);    // as it is applied now
QColor lookColour(const char* name);

} // namespace lv::ui
