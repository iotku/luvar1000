#include "look.h"

#include <QApplication>
#include <QColor>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QStyle>
#include <QWidget>

#include <cmath>
#include <map>

namespace lv::ui {

namespace {
const std::map<QString, const char*> kClasses = {{"playlist", "lv::ui::TrackView"}, {"album_list", "lv::ui::AlbumList"}, {"tabs", "lv::ui::PlaylistTabs"}, {"facets", "lv::ui::Facets"},
                                               {"playlist_manager", "lv::ui::PlaylistManager"}, {"item_details", "lv::ui::columns::ItemDetails"}, {"properties", "lv::ui::PropertiesPanel"}}; // that have a font of their own
constexpr char kPanel[] = "lv_look"; // property of what is dressed
QMap<QString, QString>& colours() { static QMap<QString, QString> all; return all; } // as they are applied

QMap<QString, QString> texts(const QJsonValue& v) {
    QMap<QString, QString> out;
    const QJsonObject o = v.toObject();
    for (auto i = o.begin(); i != o.end(); ++i) if (i->isString()) out[i.key()] = i->toString();
    return out;
}
QJsonObject object(const QMap<QString, QString>& texts) {
    QJsonObject o;
    for (auto i = texts.begin(); i != texts.end(); ++i) o[i.key()] = i.value();
    return o;
}

QColor mixed(const QColor& a, const QColor& b, double part) { // so much of b
    const auto mix = [&](int x, int y) { return int(std::lround(x + (y - x) * part)); };
    return QColor(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue()));
}

QPalette themed(bool dark) {
    const auto pick = [dark](const char* d, const char* l) { return QColor(dark ? d : l); };
    QPalette p;
    for (auto& [role, colour] : std::initializer_list<std::pair<QPalette::ColorRole, QColor>>{
             {QPalette::Window, pick("#202020", "#f0f0f0")}, {QPalette::WindowText, pick("#e0e0e0", "#000000")}, {QPalette::Base, pick("#181818", "#ffffff")},
             {QPalette::AlternateBase, pick("#1f1f1f", "#f6f6f6")}, {QPalette::Text, pick("#e0e0e0", "#000000")}, {QPalette::Button, pick("#2c2c2c", "#ececec")},
             {QPalette::ButtonText, pick("#e0e0e0", "#000000")}, {QPalette::ToolTipBase, pick("#2c2c2c", "#ffffe1")}, {QPalette::ToolTipText, pick("#e0e0e0", "#000000")},
             {QPalette::Highlight, pick("#3a5f8a", "#3080c8")}, {QPalette::HighlightedText, QColor("#ffffff")}, {QPalette::Link, pick("#7ab0e8", "#1a5fb4")},
             {QPalette::PlaceholderText, pick("#8a8a8a", "#707070")}, {QPalette::Light, pick("#3a3a3a", "#ffffff")}, {QPalette::Midlight, pick("#333333", "#f8f8f8")},
             {QPalette::Mid, pick("#1a1a1a", "#b8b8b8")}, {QPalette::Dark, pick("#121212", "#a0a0a0")}, {QPalette::Shadow, pick("#000000", "#707070")}})
        p.setColor(role, colour);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) p.setColor(QPalette::Disabled, role, pick("#7a7a7a", "#8a8a8a"));
    return p;
}

void recolour(QPalette& p, const QMap<QString, QString>& own, const QString& start) {
    const auto colour = [&](const char* name) { return QColor::fromString(own.value(start + name)); };
    const QColor text = colour("text"), background = colour("background"), selection = colour("selection");
    if (background.isValid()) p.setColor(QPalette::Base, background);
    if (text.isValid()) p.setColor(QPalette::Text, text);
    if (text.isValid() || background.isValid()) { // what lies between the two
        const QColor front = p.color(QPalette::Text), back = p.color(QPalette::Base);
        p.setColor(QPalette::AlternateBase, mixed(back, front, 0.04));
        p.setColor(QPalette::PlaceholderText, mixed(back, front, 0.55));
        p.setColor(QPalette::Disabled, QPalette::Text, mixed(back, front, 0.5));
    }
    if (selection.isValid()) {
        p.setColor(QPalette::Highlight, selection);
        p.setColor(QPalette::HighlightedText, qGray(selection.rgb()) > 150 ? Qt::black : Qt::white);
    }
}
void colour(QWidget* w, const QString& panel) {
    QPalette p; // what is not set stays that of the program
    recolour(p, colours(), panel + '/');
    w->setPalette(p);
    if (panel == "artwork") { // which draws nothing beside the picture
        w->setBackgroundRole(QPalette::Base);
        w->setAutoFillBackground(lookColour("background", panel) != lookColour("background"));
    }
}

void applyColours(const Look& look) {
    static const QString style = QApplication::style()->objectName();
    static const QPalette system = QApplication::palette();
    const bool own = look.theme == "dark" || look.theme == "light";
    const QString wanted = own ? "fusion" : style; // other styles may ignore the palette
    if (QApplication::style()->objectName() != wanted) QApplication::setStyle(wanted);
    QPalette p = own ? themed(look.theme == "dark") : system;
    recolour(p, look.colours, "");
    QApplication::setPalette(p);
    colours() = look.colours;
    for (auto* w : QApplication::allWidgets()) if (const QString panel = w->property(kPanel).toString(); !panel.isEmpty()) colour(w, panel);
}

void applyFonts(const Look& look) {
    static const QFont system = QApplication::font();
    static QMap<QString, QString> applied;
    if (look.fonts == applied) return;
    applied = look.fonts;
    const auto font = [&](const QString& name, const QFont& otherwise) {
        QFont f;
        return look.fonts.contains(name) && f.fromString(look.fonts[name]) ? f : otherwise;
    };
    const QFont general = font("general", system);
    QApplication::setFont(general); // which also forgets those below
    for (auto& [name, type] : kClasses) QApplication::setFont(font(name, name == "facets" ? font("album_list", general) : general), type);
}
} // namespace

Look loadLook(QSettings& s) {
    const auto read = [&](const char* key) { return texts(QJsonDocument::fromJson(s.value(key).toByteArray()).object()); };
    return {s.value("colours").toString(), read("own_colours"), read("fonts")};
}
void saveLook(QSettings& s, const Look& look) {
    s.setValue("colours", look.theme);
    s.setValue("own_colours", QJsonDocument(object(look.colours)).toJson(QJsonDocument::Compact));
    s.setValue("fonts", QJsonDocument(object(look.fonts)).toJson(QJsonDocument::Compact));
}
void applyLook(const Look& look) {
    applyFonts(look);
    applyColours(look);
}
QFont lookFont(const char* name) {
    const auto i = kClasses.find(name);
    return i == kClasses.end() ? QApplication::font() : QApplication::font(i->second);
}
void dress(QWidget* w, const QString& panel) {
    w->setProperty(kPanel, panel);
    colour(w, panel);
}
QColor lookColour(const char* name, const QString& panel) {
    if (!panel.isEmpty()) if (const QColor own = QColor::fromString(colours().value(panel + '/' + name)); own.isValid()) return own;
    return QApplication::palette().color(*name == 't' ? QPalette::Text : *name == 'b' ? QPalette::Base : QPalette::Highlight);
}

} // namespace lv::ui
