// Colours and fonts, as the user wants them.
#pragma once
#include <QFont>
#include <QMap>
#include <QSettings>
#include <QString>

class QWidget;

namespace lv::ui {

struct Look {
    QString theme;                 // "dark", "light" or empty for the system's
    QMap<QString, QString> colours; // those that differ from the theme, such as "#102030"; by the names in kColours, or for one kind of panel as "playlist/text"
    QMap<QString, QString> fonts;   // those that differ from the system's, as QFont writes them; by the names in kFonts
    bool operator==(const Look&) const = default;
};
struct LookPart { const char *name, *title; };
constexpr LookPart kColours[] = {{"text", "Text"}, {"background", "Background"}, {"selection", "Selection and highlights"}};
constexpr LookPart kFonts[] = {{"general", "Everything else"}, {"playlist", "Playlist"}, {"album_list", "Album list and Facets"}, {"tabs", "Playlist tabs"}};
// Panels that can have colours of their own, by their type in a layout, and those that can have a font. Offered in the Columns interface
constexpr LookPart kLookPanels[] = {{"playlist", "Playlist"}, {"playlist_manager", "Playlist Manager"}, {"album_list", "Album list"}, {"facets", "Facets"}, {"item_details", "Item details"}, {"properties", "Selection properties"}, {"artwork", "Artwork"}};
constexpr LookPart kPanelFonts[] = {{"facets", "Facets"}, {"playlist_manager", "Playlist Manager"}, {"item_details", "Item details"}, {"properties", "Selection properties"}};

Look loadLook(QSettings& settings);
void saveLook(QSettings& settings, const Look& look);
void applyLook(const Look& look); // to the whole program
QFont lookFont(const char* name);    // as it is applied now
QColor lookColour(const char* name, const QString& panel = "");
void dress(QWidget* widget, const QString& panel); // in the colours of that kind of panel, from now on

} // namespace lv::ui
