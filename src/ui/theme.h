// How the player looks, as one file: the layout, the toolbar, colours and fonts, and what playlists show. A file with only the first two,
// as View > Layout > Export layout writes it, is one with fewer parts; that menu reads these, too.
#pragma once
#include <QDialog>
#include <QJsonObject>

class QCheckBox;

namespace lv::ui {

class Controller;
class LayoutView;

struct ThemePart { const char *key, *title; };
constexpr ThemePart kThemeParts[] = {{"layout", "Layout"}, {"toolbar", "Toolbar and its buttons"}, {"look", "Colours and fonts"}, {"playlist", "Playlist columns and grouping"}};

QByteArray writeTheme(Controller* c, const LayoutView* layout);
QJsonObject readTheme(const QByteArray& text); // with one key for each part that is there; throws std::runtime_error
void applyTheme(Controller* c, LayoutView* layout, const QJsonObject& parts);

class ThemeDialog : public QDialog { // which parts of a theme to use
    Q_OBJECT

public:
    ThemeDialog(Controller* controller, LayoutView* layout, const QJsonObject& theme, QWidget* parent);
};

void importTheme(Controller* c, LayoutView* layout, QWidget* parent); // these two ask for a file
void exportTheme(Controller* c, const LayoutView* layout, QWidget* parent);

} // namespace lv::ui
