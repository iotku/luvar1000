#include "import.h"
#include "styling.h"
#include "../facets.h"
#include "../fth_import.h"
#include "../layout.h"
#include "../playlist_columns.h"
#include "../toolbar_parts.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <stdexcept>

namespace lv::ui::columns {

namespace {
using fcl::Guid;
namespace panels = fcl::panels;

struct Named { const char* name; Guid guid; };
const Named kPanelColours[] = { // by the names in kLookPanels
    {"playlist", Guid::of("C882D3AC-C014-44DF-9C7E-2DADF37645A0")}, {"facets", Guid::of("4D6774AF-C292-44AC-8A8F-3B0855DCBDF4")},
    {"playlist_manager", Guid::of("EB38A997-3B5F-4126-8746-262AA9C1F94B")}, {"properties", Guid::of("862F8A37-16E0-4A74-B27E-2B73DB567D0F")},
    {"item_details", Guid::of("4E20CEED-42F6-4743-8EB3-610454457E19")}, {"artwork", Guid::of("E32DCBA9-A2BF-4901-AB43-228628071410")}};
const Named kFontsOf[] = { // by the names of fonts
    {"playlist", Guid::of("19F8E0B3-E822-4F07-B200-D4A67E4872F9")}, {"facets", Guid::of("D93F1EF3-4AEE-4632-B5BF-0220CEC76DED")},
    {"playlist_manager", Guid::of("70A5C273-67AB-4BB6-B61C-F7975A6871FD")}, {"properties", Guid::of("755FBB3D-A8D4-46F3-B0BA-005B0A10A01A")},
    {"item_details", Guid::of("77F3FA70-E39C-46F8-8E8A-6ECC64DDE234")}, {"tabs", Guid::of("942C36A4-4E28-4CEA-9644-F223C9A838EC")}};

const char* barOf(const Guid& guid) { // ours for a toolbar
    static const std::pair<Guid, const char*> all[] = {{panels::kMenu, "Menu"}, {panels::kButtons, "Playback buttons"}, {panels::kOrder, "Playback order"}, {panels::kSpectrum, "Spectrum"},
        {panels::kSeekbar, "Seekbar"}, {panels::kVolume, "Volume"}, {panels::kFilterSearch, "Search"}, {panels::kOutput, "Output switcher"}};
    for (auto& [theirs, ours] : all) if (theirs == guid) return ours;
    return nullptr;
}
// Panels of components that ours can stand for, while these are not installed
constexpr std::pair<const char*, const char*> kAlike[] = {{"Waveform minibar (mod)", "waveform"}, {"Waveform seekbar", "waveform"}, {"Spectrum Analyzer", "spectrum"}, {"Musical Spectrum", "spectrum"},
    {"Channel spectrum panel", "spectrum"}, {"Peakmeter Spectrum", "spectrum"}, {"Peak Meter", "peak_meter"}, {"Analog VU Meter", "vu_meter"}};

QString oneLine(QString s) { return s.remove('\r').remove('\n'); }
void add(QStringList& missing, const QString& what) { if (!missing.contains(what)) missing.append(what); }

class Planner {
    const fcl::File& f_;
    Plan& out_;
    const std::set<QString>& installed_;
    QStringList added_; // panels of components
    int panels_ = 0;
    int places_ = 0; // of filters

    void lost(const QString& what) { add(out_.missing, what); }
    QString text(const QString& what, const std::string& pattern, bool colours = false) { return patternOf(what, qt(pattern), out_.missing, qt(f_.variables), colours); }

    void filter(const fcl::Panel& p, QJsonObject& to, int width = 0) { // one more column there
        const QString name = qt(p.text).trimmed();
        if (name.isEmpty()) return lost(p.settingsRead ? "A filter panel without a field" : "A filter panel whose settings could not be read");
        QString pattern = name;
        for (auto& field : f_.fields) if (!qt(field.name).compare(name, Qt::CaseInsensitive)) pattern = qt(field.pattern);
        // Names of tags, of which the first one there counts
        QStringList tags;
        for (const QString& t : pattern.split(';', Qt::SkipEmptyParts)) if (const QString tag = t.trimmed().remove('%').toLower(); !tag.isEmpty()) tags.append(tag);
        if (tags.isEmpty()) return lost("Filter " + name + ": it has no field");
        if (tags == QStringList{"album artist", "artist"}) tags.removeLast(); // which the first one does by itself
        QString all = '%' + tags.takeLast() + '%';
        while (!tags.isEmpty()) all = "$if2(%" + tags.takeLast() + "%," + all + ')';
        QJsonArray there = to["columns"].toArray();
        const QJsonArray one{name, all};
        if (there.contains(one)) return;
        if (there.size() == qsizetype(Facets::kMost)) return lost("Filter " + name + ": there are too many");
        there.append(one);
        to["columns"] = there;
        if (!width) return;
        QJsonArray widths = to["widths"].toArray();
        widths.append(width);
        to["widths"] = widths;
    }
    std::optional<QJsonObject> filters(const fcl::Panel& p, bool stacked, int width = 0) { // null: it has no field
        QJsonObject one{{"type", "facets"}, {"stacked", stacked}, {"filter", false}};
        filter(p, one, width);
        if (!one.contains("columns")) return {};
        ++places_;
        ++panels_;
        return one;
    }
    QJsonObject settled(QJsonObject node, bool shared) { // shared: as there is one place only, its columns are those of the settings
        QJsonArray children;
        for (auto c : node["children"].toArray()) children.append(settled(c.toObject(), shared));
        if (!children.isEmpty()) node["children"] = children;
        if (node["type"] != "facets" || !shared) return node;
        for (auto c : node["columns"].toArray()) out_.filters.push_back({c.toArray()[0].toString(), c.toArray()[1].toString()});
        for (auto* key : {"columns", "widths", "filter"}) node.remove(key);
        return node;
    }

    QStringList buttons(const std::vector<Guid>& commands, bool read) {
        if (!read) lost("Which buttons the toolbar has");
        QStringList all;
        for (auto& guid : commands) {
            if (guid.none()) all << "";
            else if (const char* name = commandOf(guid)) all << name;
            else lost("A button that is not known here");
        }
        while (!all.isEmpty() && all.last().isEmpty()) all.removeLast();
        return all;
    }
    // A toolbar as a panel. It has nothing below it
    static bool bare(const QJsonObject& node) { return node.value("bare").toBool(); }
    std::optional<QJsonObject> bar(const fcl::Panel& p) {
        const char* name = barOf(p.guid);
        if (p.guid == panels::kMenu) { lost("Menus within the layout: they are at the top of the window"); return {}; }
        ++panels_;
        QJsonObject out{{"type", "toolbar"}, {"bare", true}, {"bars", QJsonArray{name}}, {"children", QJsonArray{QJsonObject{{"type", "empty"}}}}};
        if (p.guid == panels::kButtons) if (const QStringList all = buttons(p.buttons, p.settingsRead); !all.isEmpty()) out["buttons"] = QJsonArray::fromStringList(all);
        return out;
    }
    static bool join(QJsonObject& one, const QJsonObject& next, bool stacked) { // into one toolbar, unless both have the same part
        QStringList all = one["bars"].toVariant().toStringList(), more = next["bars"].toVariant().toStringList();
        const auto name = [](const QString& s) { return s.startsWith('|') ? s.mid(1) : s; };
        for (auto& a : all) for (auto& b : more) if (name(a) == name(b)) return false;
        if (stacked) more[0] = '|' + name(more[0]);
        one["bars"] = QJsonArray::fromStringList(all + more);
        if (next.contains("buttons")) one["buttons"] = next["buttons"];
        if (const QJsonObject more = next["widths"].toObject(); !more.isEmpty()) {
            QJsonObject widths = one["widths"].toObject();
            for (auto i = more.begin(); i != more.end(); ++i) widths[i.key()] = i.value();
            one["widths"] = widths;
        }
        return true;
    }

    std::optional<QJsonObject> splitter(const fcl::Panel& p) {
        const bool stacked = p.guid == panels::kColumn;
        // A spectrum is a toolbar where it is among them, and a panel elsewhere
        const bool strip = !stacked && std::ranges::all_of(p.children, [](auto& c) { return barOf(c.guid); }) && std::ranges::any_of(p.children, [](auto& c) { return c.guid != panels::kSpectrum; });
        QJsonArray children, sizes;
        int place = -1; // of filters that the next one can go to
        for (auto& c : p.children) {
            const int size = std::max(1, c.size);
            if (c.guid == panels::kFilter && !c.caption && !c.hidden) { // those beside each other are one panel
                if (place >= 0 && place == int(children.size()) - 1) {
                    QJsonObject one = children.last().toObject();
                    filter(c, one, size);
                    children[place] = one;
                    sizes[place] = std::min(sizes[place].toInt() + size, 32767);
                } else if (const auto one = filters(c, stacked, size)) {
                    place = int(children.size());
                    children.append(*one);
                    sizes.append(size);
                }
                continue;
            }
            if (barOf(c.guid) && c.guid != panels::kSpectrum && c.hidden) { lost("Toolbars within the layout that are hidden"); continue; }
            auto node = strip ? bar(c) : panel(c);
            if (!node) continue;
            if (bare(*node) && !stacked) (*node)["widths"] = QJsonObject{{(*node)["bars"][0].toString(), std::clamp(size, 20, 5000)}};
            if (bare(*node) && !c.caption && !c.hidden && !children.isEmpty()) {
                QJsonObject last = children.last().toObject();
                if (bare(last) && !last.contains("caption") && !last.contains("hidden") && join(last, *node, stacked)) {
                    children[children.size() - 1] = last;
                    if (stacked) sizes[sizes.size() - 1] = std::min(sizes.last().toInt() + size, 32767);
                    continue;
                }
            }
            if (c.caption) (*node)["caption"] = true;
            if (c.locked && !(bare(*node) && !c.caption && !c.hidden)) (*node)["locked"] = true; // toolbars have their height anyway
            if (c.hidden) (*node)["hidden"] = true;
            if (!c.title.empty()) (*node)["title"] = named(c.title, "");
            else if (c.guid == panels::kFilter) (*node)["title"] = named(c.text, "Filter");
            if (c.caption && c.captionBeside) (*node)["beside"] = true;
            if (c.hidesItself && !bare(*node)) (*node)["hides"] = true;
            children.append(*node);
            sizes.append(size);
        }
        if (children.isEmpty()) return {};
        if (children.size() == 1 && (place == 0 || (bare(children[0].toObject()) && !children[0].toObject().contains("caption")))) return children[0].toObject();
        return QJsonObject{{"type", stacked ? "vertical" : "horizontal"}, {"children", children}, {"sizes", sizes}};
    }
    std::optional<QJsonObject> tabs(const fcl::Panel& p) {
        QJsonArray children, titles;
        int current = 0;
        for (int i = 0; auto& c : p.children) {
            auto node = panel(c);
            if (i++ == p.active) current = int(children.size());
            if (!node) continue;
            children.append(*node);
            titles.append(named(c.title, ""));
        }
        if (children.isEmpty()) return {};
        return QJsonObject{{"type", "tabs"}, {"children", children}, {"titles", titles}, {"current", std::min(current, int(children.size()) - 1)}};
    }

public:
    Planner(const fcl::File& file, Plan& out, const std::set<QString>& installed) : f_(file), out_(out), installed_(installed) {}

    std::optional<QJsonObject> panel(const fcl::Panel& p) { // null: nothing is left of it
        if (p.guid == panels::kRow || p.guid == panels::kColumn) return splitter(p);
        if (p.guid == panels::kTabs) return tabs(p);
        if (p.guid.none()) return QJsonObject{{"type", "empty"}};
        if (p.guid == panels::kFilter) { // alone in a tab, or in the window
            return filters(p, false);
        }
        if (p.guid == panels::kPlaylistTabs) {
            const auto inside = p.children.empty() ? std::nullopt : panel(p.children[0]);
            return QJsonObject{{"type", "playlist_tabs"}, {"children", QJsonArray{inside.value_or(QJsonObject{{"type", "empty"}})}}};
        }
        if (p.guid == panels::kDetails) {
            if (!p.settingsRead) lost("Item details: its settings could not be read");
            ++panels_;
            QJsonObject o{{"type", "item_details"}, {"across", p.across}, {"down", p.down}, {"wraps", p.wraps}};
            if (!p.text.empty()) {
                o["pattern"] = qt(p.text);
                check("Item details", plain(qt(p.text)), out_.missing);
                for (auto* name : {"$hsl(", "$blend(", "$transition("}) if (qt(p.text).contains(name, Qt::CaseInsensitive)) lost("Item details: calculated colours");
            }
            return o;
        }
        for (auto& [guid, type] : {std::pair{panels::kPlaylistView, "playlist"}, {panels::kColumnsPlaylist, "playlist"}, {panels::kSwitcher, "playlist_manager"}, {panels::kArtwork, "artwork"},
                                   {panels::kProperties, "properties"}, {panels::kSpectrum, "spectrum"}, {panels::kAlbumList, "album_list"}})
            if (p.guid == guid) { ++panels_; return QJsonObject{{"type", type}}; }
        const QString name = named(f_.nameOf(p.guid), "A panel");
        if (barOf(p.guid)) return bar(p);
        // LayoutView fills it once a component has this panel. The settings in the file are for the panel in the other interface, so may not fit
        const QString id = QByteArray(reinterpret_cast<const char*>(p.guid.bytes.data()), qsizetype(p.guid.bytes.size())).toHex();
        if (installed_.contains(id)) {
            ++panels_;
            if (!added_.contains(name)) added_ << name;
            lost("Panel " + name + ": its settings");
        } else {
            for (auto& [theirs, ours] : kAlike) if (!name.compare(theirs, Qt::CaseInsensitive)) {
                ++panels_;
                lost("Panel " + name + ": no installed component has it, so ours of that kind is in its place");
                return QJsonObject{{"type", ours}};
            }
            lost("Panel " + name + ": no installed component has it. Its place stays, and is filled once one does");
        }
        return QJsonObject{{"type", "empty"}, {"wanted", name}, {"id", id}};
    }
    void layout(size_t preset) {
        if (preset >= f_.presets.size()) { lost("Layout: there is none in the file, so the present one stays"); return; }
        const auto& one = f_.presets[preset];
        out_.layout = panel(one.panel).value_or(QJsonObject{{"type", "empty"}});
        out_.taken << QString("Layout %1: %2 panels").arg(named(one.name, "without a name")).arg(panels_);
        if (places_) out_.layout = settled(out_.layout, places_ == 1);
        if (!out_.filters.empty()) out_.taken << QString("Filters, as columns of one Facets panel: %1").arg(out_.filters.size());
        else if (places_ > 1) out_.taken << QString("Filters in several places, as %1 Facets panels that are linked").arg(places_);
        if (!added_.isEmpty()) out_.taken << "Panels of components: " + added_.join(", ");
        if (f_.presets.size() > 1) lost("The other layouts in the file. Import it again to take another one");
    }
    void toolbars() {
        if (!f_.toolbars) return;
        QStringList bars;
        bool row = false;
        for (auto& t : *f_.toolbars) {
            row = row || t.newRow;
            const char* ours = barOf(t.guid);
            if (!ours) { lost("Toolbar " + named(f_.nameOf(t.guid), "") + ": not available here"); continue; }
            if (t.guid == panels::kFilterSearch) lost("Filter search: here it searches the library");
            if (t.guid == panels::kButtons && out_.buttons.isEmpty()) {
                out_.buttons = buttons(t.buttons, t.settingsRead);
                if (!t.buttons.empty() && out_.buttons.isEmpty()) { lost("Toolbar Buttons: none of its buttons is known here"); continue; } // instead of the standard ones
            }
            if (bars.contains(ours) || bars.contains(QString("|") + ours)) continue;
            bars << (row && !bars.isEmpty() ? "|" : "") + QString(ours);
            if (t.width > 0) out_.barWidths[ours] = std::clamp(t.width, 20, 5000);
            row = false;
        }
        if (bars.isEmpty()) return;
        out_.taken << QString("Toolbars: %1").arg(bars.size());
        if (!bars.contains("Menu") && !bars.contains("|Menu")) bars.prepend("Menu"); // there has to be one
        out_.bars = bars;
    }
    void playlist() {
        if (f_.columns) {
            std::vector<Column> all;
            QStringList hidden;
            for (auto& c : *f_.columns) {
                const QString name = named(c.name, "without a name"), what = "Column " + name;
                const Column one{qt(c.name).simplified().left(200), text(what, c.pattern, true), std::clamp(c.width, 20, 4000), c.side == 2, c.side == 1,
                                 c.ownSort ? text(what + ", sorting", c.sort) : "", c.ownStyle ? text(what + ", its script for colours", c.style, true) : "",
                                 c.lists == fcl::Lists::All ? "" : qt(c.playlists).simplified().left(2000), c.lists == fcl::Lists::Except, c.pinned};
                if (c.shown && !(c.lists == fcl::Lists::Only && one.lists.isEmpty())) { all.push_back(one); continue; } // only for none
                hidden << name;
                out_.hidden.push_back(one);
            }
            if (!hidden.isEmpty()) out_.taken << "Columns that are not shown, to choose with a right-click on the headers: " + hidden.join(", ").left(300);
            if (all.empty()) lost("Columns: none is left, so the present ones stay");
            else {
                out_.taken << QString("Columns of the playlist: %1").arg(all.size());
                out_.columns = std::move(all);
            }
        }
        if (f_.fit) { out_.fit = f_.fit; if (*f_.fit) out_.taken << "Columns share the width of the playlist"; }
        if (f_.groups) {
            QStringList levels;
            for (int i = 0; auto& g : *f_.groups) {
                const QString what = QString("Group level %1").arg(++i);
                if (g.lists == fcl::Lists::Only) { lost(what + ": it is only for some playlists"); continue; }
                if (g.lists == fcl::Lists::Except) lost(what + ": here it is in all playlists");
                if (const QString p = text(what, g.pattern); !p.trimmed().isEmpty()) levels << p;
            }
            if (!f_.grouping) { if (!levels.isEmpty()) lost("Groups: they were turned off"); levels.clear(); }
            else if (!levels.isEmpty()) out_.taken << QString("Groups in the playlist: %1").arg(levels.size() == 1 ? "1 level" : QString("%1 levels").arg(levels.size()));
            out_.groups = levels.join('\n');
        }
        if (f_.artwork.value_or(false) && out_.groups && !out_.groups->isEmpty()) {
            if (!out_.columns) lost("Artwork beside the groups: it comes with the columns, which are not in the file");
            else {
                out_.columns->insert(out_.columns->begin(), {"Cover", kCover, f_.artworkWidth >= 20 ? std::min(f_.artworkWidth, 1000) : 130});
                out_.taken << "Artwork beside the groups, as the first column";
            }
        }
        if (out_.columns || !f_.style.empty()) out_.style = text("The script for colours of the playlist", f_.style, true);
        if (!f_.style.empty()) out_.taken << "The script for colours of the playlist";
    }
    void texts() {
        for (auto& [from, to, name] : {std::tuple{&f_.windowTitle, &out_.windowTitle, "Window title"}, {&f_.statusText, &out_.statusBar, "Status bar text"}})
            if (*from && !(*from)->empty()) { *to = text(name, **from); out_.taken << name; }
        if (f_.statusBar == false) lost("The status bar cannot be hidden");
    }
    static QString coloursOf(const Look& look) {
        QStringList out;
        for (auto& name : look.colours.keys()) {
            const auto panel = std::ranges::find_if(kLookPanels, [&](auto& k) { return name.startsWith(QString(k.name) + '/'); });
            const QString one = panel == std::end(kLookPanels) ? name : QString(panel->title);
            if (!out.contains(one)) out << one;
        }
        return out.join(", ");
    }
    void look(bool dark, const Look& now) {
        Look look = now;
        bool any = false;
        if (f_.mode) {
            if (*f_.mode < 2) dark = *f_.mode == 1;
            look.theme = *f_.mode == 2 ? "" : dark ? "dark" : "light";
            look.colours.clear();
            bool others = false;
            for (auto& c : dark ? f_.dark : f_.light) {
                if (c.scheme != 3) continue;
                QString start;
                if (!c.of.none()) {
                    const auto panel = std::ranges::find(kPanelColours, c.of, &Named::guid);
                    if (panel == std::end(kPanelColours)) { others = true; continue; }
                    start = QString(panel->name) + '/';
                }
                for (auto& [name, colour] : {std::pair{"text", c.text}, {"background", c.background}, {"selection", c.selection}})
                    if (colour) look.colours[start + name] = QColor(QRgb(*colour)).name();
            }
            if (others) lost("Colours of a panel that is not known here");
            if (*f_.mode == 2 && !look.colours.isEmpty()) look.theme = dark ? "dark" : "light"; // the colours fit only this one
            out_.taken << (look.colours.isEmpty() ? QString("Theme: ") + (look.theme.isEmpty() ? "the system's" : dark ? "dark" : "light") : QString("Colours: %1, on the %2 theme").arg(coloursOf(look), dark ? "dark" : "light"));
            any = true;
        }
        if (f_.fonts.size() >= 2) {
            const auto find = [&](const Guid& of, size_t otherwise) {
                const fcl::Font* f = &f_.fonts[otherwise];
                for (size_t i = 2; i < f_.fonts.size(); ++i) if (f_.fonts[i].of == of && f_.fonts[i].kind != 3) f = f_.fonts[i].kind == 2 ? &f_.fonts[i] : &f_.fonts[f_.fonts[i].kind == 1];
                return f;
            };
            std::vector<std::pair<QString, const fcl::Font*>> all{{"album_list", &f_.fonts[0]}};
            for (auto& k : kFontsOf) all.emplace_back(k.name, find(k.guid, k.name == QString("tabs")));
            QStringList names;
            for (auto& [name, font] : all) {
                if (font->kind != 2 || font->family.empty() || font->points < 3 || font->points > 200) continue;
                const QString family = qt(font->family).simplified().left(100);
                look.fonts[name] = fontOf(family, font->points, font->weight, font->italic, out_.missing);
                if (const QString one = QString("%1 %2").arg(family).arg(font->points); !names.contains(one)) names << one;
                any = true;
            }
            if (!names.isEmpty()) out_.taken << "Fonts: " + names.join(", ");
            for (size_t i = 2; i < f_.fonts.size(); ++i)
                if (f_.fonts[i].kind == 2 && std::ranges::find(kFontsOf, f_.fonts[i].of, &Named::guid) == std::end(kFontsOf)) lost("Fonts of headers, groups and panels that have no font of their own here");
        }
        if (any) out_.look = look;
    }
    void rest() {
        for (auto& d : f_.damaged) lost("Damaged part of the file: " + qt(d));
        QStringList names;
        for (auto& p : f_.unknown) names << named(p.name, qt(p.guid.text()));
        if (!names.isEmpty()) lost("Other parts of the file: " + names.join(", ").left(300));
    }
};
} // namespace

void check(const QString& what, const QString& pattern, QStringList& missing) {
    if (core::TitleFormat(std8(pattern))(core::Track{}).find("[UNKNOWN FUNCTION]") != std::string::npos) add(missing, what + ": uses functions that are not known here, and shows that in their place");
}
QString named(const std::string& text, const QString& otherwise) { const QString s = qt(text).simplified().left(60); return s.isEmpty() ? otherwise : s; }
QString patternOf(const QString& what, const QString& old, QStringList& missing, const QString& variables, bool colours) {
    const auto kept = [&](const QString& s) { return colours ? coloured(s) : plain(coloured(s)); }; // that takes the comments out, too
    QString now = kept(old);
    if (old.contains("$get_global(", Qt::CaseInsensitive)) { // from the playlist view's script
        const QString all = kept(variables);
        if (core::TitleFormat(std8(all))(core::Track{}).empty()) now = all + now;
        else add(missing, what + ": the variables that it uses");
    }
    for (auto* name : {"$set_font(", "$set_format(", "$rgb(", "$hsl(", "$blend(", "$transition(", "$set_style("})
        if (!colours && old.contains(name, Qt::CaseInsensitive)) { add(missing, what + ": colours and fonts within its text"); break; }
    now = oneLine(now);
    check(what, now, missing);
    return now;
}
QString fontOf(const QString& family, double points, int weight, bool italic, QStringList& missing) {
    QFont f(family);
    f.setPointSizeF(points);
    f.setWeight(QFont::Weight(std::clamp(weight, 1, 1000)));
    f.setItalic(italic);
    if (!QFontDatabase::families().contains(family, Qt::CaseInsensitive)) add(missing, "Font " + family + ": it is not installed, so another one is seen");
    return f.toString();
}

Plan plan(const fcl::File& file, size_t preset, bool dark, const Look& now, const std::set<QString>& installed) {
    Plan out;
    Planner p(file, out, installed);
    p.layout(preset);
    p.toolbars();
    p.playlist();
    p.texts();
    p.look(dark, now);
    p.rest();
    return out;
}

// The widths in the file are for the smaller letters of Windows, so that names of columns could be cut off
static std::vector<Column> widened(std::vector<Column> columns, const QFont& font) {
    constexpr int kMost = 200; // for a very long name
    QTreeWidget like;
    like.header()->setFont(font);
    QStringList names;
    for (auto& c : columns) names << c.title;
    like.setHeaderLabels(names);
    for (size_t i = 0; i < columns.size(); ++i)
        if (columns[i].format != kCover) columns[i].width = std::max(columns[i].width, std::min(kMost, like.header()->sectionSizeHint(int(i))));
    return columns;
}

void take(QSettings& s, const Plan& p) {
    if (!p.layout.isEmpty()) s.setValue("layout", writeLayout(p.layout));
    if (p.columns) {
        std::vector<Column> columns = *p.columns;
        for (const char* name : {"general", "playlist"}) { // the names may be in either
            QFont font = lookFont(name);
            if (const QString own = p.look ? p.look->fonts.value(name) : ""; !own.isEmpty()) font.fromString(own);
            columns = widened(std::move(columns), font);
        }
        saveColumns(s, columns);
    }
    if (p.fit) s.setValue("playlist_fit", *p.fit);
    if (p.columns) s.setValue("playlist_cover_grows", false); // the file has their widths
    if (p.groups) s.setValue("playlist_group", *p.groups);
    if (p.style && !p.style->isEmpty()) s.setValue("playlist_style", *p.style); else if (p.style) s.remove("playlist_style");
    if (!p.hidden.empty()) {
        auto own = ownColumns(s);
        for (auto& c : p.hidden) { std::erase_if(own, [&](auto& o) { return sameColumn(o, c); }); own.push_back(c); }
        storeOwnColumns(s, own);
    }
    if (p.look) saveLook(s, *p.look);
    if (p.windowTitle) s.setValue("window_title", *p.windowTitle);
    if (p.statusBar) s.setValue("status_bar", *p.statusBar);
    if (p.bars) s.setValue("window/bars", *p.bars);
    if (p.bars && p.barWidths.isEmpty()) s.remove("window/bar_widths");
    else if (p.bars) s.setValue("window/bar_widths", QJsonDocument(p.barWidths).toJson(QJsonDocument::Compact));
    if (p.bars && p.bars->contains("Playback buttons")) buttons::store(s, p.buttons);
    if (!p.filters.empty()) Facets::store(s, p.filters);
}

fcl::Bytes bytesOf(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(std8(f.errorString()));
    if (f.size() > 64 << 20) throw std::runtime_error("This file is too large for a layout.");
    const QByteArray all = f.readAll();
    return {all.begin(), all.end()};
}
Source sourceOf(const QString& name, fcl::File file, const Look& now, const std::set<QString>& installed) {
    QStringList presets;
    for (auto& p : file.presets) presets << named(p.name, "Without a name");
    const size_t active = file.active;
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    return {name + ", a layout from Columns UI",
            "It goes into the Columns interface, which is then in use. The Default interface stays as it is. Preferences > Display goes back to it, or to how Columns was before.",
            presets, active, [file = std::move(file), now, dark, installed](size_t preset) { return plan(file, preset, dark, now, installed); }};
}

ImportDialog::ImportDialog(Source source, QWidget* parent) : QDialog(parent), source_(std::move(source)), taken_(new QListWidget), missing_(new QListWidget) {
    setObjectName("import_columns");
    setWindowTitle("Import layout");
    resize(620, 560);
    auto* all = new QVBoxLayout(this);
    const auto label = [&](const QString& text) { auto* l = new QLabel(text); l->setTextFormat(Qt::PlainText); l->setWordWrap(true); all->addWidget(l); };
    label(source_.heading);
    if (source_.presets.size() > 1) {
        auto* presets = new QComboBox;
        presets->setObjectName("presets");
        presets->addItems(source_.presets);
        presets->setCurrentIndex(int(source_.active));
        all->addWidget(presets);
        connect(presets, &QComboBox::currentIndexChanged, this, [this](int i) { if (i >= 0) showPlan(size_t(i)); });
    }
    for (auto& [title, id, list] : {std::tuple{"Is taken over:", "taken", taken_}, {"Is not, or not quite:", "missing", missing_}}) {
        label(title);
        list->setObjectName(id);
        list->setWordWrap(true);
        list->setSelectionMode(QAbstractItemView::NoSelection);
        list->setFocusPolicy(Qt::NoFocus);
        all->addWidget(list, list == missing_ ? 3 : 2);
    }
    label(source_.where);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* import = buttons->addButton("Import", QDialogButtonBox::AcceptRole);
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    import->setDefault(true);
    import->setFocus();
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    all->addWidget(buttons);
    showPlan(source_.active);
}
void ImportDialog::showPlan(size_t preset) {
    plan_ = source_.plan(preset);
    for (auto& [list, lines] : {std::pair{taken_, plan_.taken}, {missing_, plan_.missing}}) {
        list->clear();
        list->addItems(lines);
    }
    if (plan_.missing.isEmpty()) missing_->addItem("Nothing is lost");
}

} // namespace lv::ui::columns
