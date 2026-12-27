#include "import.h"
#include "styling.h"
#include "../facets.h"
#include "../layout.h"
#include "../toolbar_parts.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <stdexcept>

namespace lv::ui::columns {

namespace {
using fcl::Guid;
namespace panels = fcl::panels;

const Guid kPlaylistColours = Guid::of("C882D3AC-C014-44DF-9C7E-2DADF37645A0"), kPlaylistFont = Guid::of("19F8E0B3-E822-4F07-B200-D4A67E4872F9"),
           kTabsFont = Guid::of("942C36A4-4E28-4CEA-9644-F223C9A838EC"), kFilterFont = Guid::of("D93F1EF3-4AEE-4632-B5BF-0220CEC76DED");

QString oneLine(QString s) { return s.remove('\r').remove('\n'); }
void add(QStringList& missing, const QString& what) { if (!missing.contains(what)) missing.append(what); }

class Planner {
    const fcl::File& f_;
    Plan& out_;
    int panels_ = 0;
    bool filters_ = false; // they have their place
    bool beside_ = false, hiding_ = false, spread_ = false;

    void lost(const QString& what) { add(out_.missing, what); }
    QString text(const QString& what, const std::string& pattern) { return patternOf(what, qt(pattern), out_.missing, qt(f_.variables)); }

    void filter(const fcl::Panel& p) {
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
        const Pattern one{name, all};
        if (std::find(out_.filters.begin(), out_.filters.end(), one) != out_.filters.end()) return;
        if (out_.filters.size() == Facets::kMost) return lost("Filter " + name + ": there are too many");
        out_.filters.push_back(one);
    }

    std::optional<QJsonObject> splitter(const fcl::Panel& p) {
        const bool stacked = p.guid == panels::kColumn;
        QJsonArray children, sizes;
        int place = -1; // of the filters, if it is here
        for (auto& c : p.children) {
            const int size = std::max(1, c.size);
            if (c.guid == panels::kFilter) { // all of them are one panel
                filter(c);
                if (place >= 0) sizes[place] = std::min(sizes[place].toInt() + size, 32767);
                else if (filters_) spread_ = true;
                else {
                    filters_ = true;
                    place = int(children.size());
                    children.append(QJsonObject{{"type", "facets"}, {"stacked", stacked}});
                    sizes.append(size);
                    ++panels_;
                }
                continue;
            }
            auto node = panel(c);
            if (!node) continue;
            if (c.caption) (*node)["caption"] = true;
            if (c.locked) (*node)["locked"] = true;
            if (c.hidden) (*node)["hidden"] = true;
            if (!c.title.empty()) (*node)["title"] = named(c.title, "");
            beside_ = beside_ || (c.caption && c.captionBeside);
            hiding_ = hiding_ || c.hidesItself;
            children.append(*node);
            sizes.append(size);
        }
        if (children.isEmpty()) return {};
        if (children.size() == 1 && place == 0) return children[0].toObject();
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
    Planner(const fcl::File& file, Plan& out) : f_(file), out_(out) {}

    std::optional<QJsonObject> panel(const fcl::Panel& p) { // null: nothing is left of it
        if (p.guid == panels::kRow || p.guid == panels::kColumn) return splitter(p);
        if (p.guid == panels::kTabs) return tabs(p);
        if (p.guid.none()) return QJsonObject{{"type", "empty"}};
        if (p.guid == panels::kFilter) { // alone in a tab, or in the window
            filter(p);
            if (std::exchange(filters_, true)) { spread_ = true; return {}; }
            ++panels_;
            return QJsonObject{{"type", "facets"}};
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
        for (auto& [guid, type] : {std::pair{panels::kPlaylistView, "playlist"}, {panels::kSwitcher, "playlist_manager"}, {panels::kArtwork, "artwork"},
                                   {panels::kProperties, "properties"}, {panels::kSpectrum, "spectrum"}, {panels::kAlbumList, "album_list"}})
            if (p.guid == guid) { ++panels_; return QJsonObject{{"type", type}}; }
        const QString name = named(f_.nameOf(p.guid), "A panel");
        lost("Panel " + name + ": not available here. Its place stays, with its name");
        return QJsonObject{{"type", "empty"}, {"wanted", name}};
    }
    void layout(size_t preset) {
        if (preset >= f_.presets.size()) { lost("Layout: there is none in the file, so the present one stays"); return; }
        const auto& one = f_.presets[preset];
        out_.layout = panel(one.panel).value_or(QJsonObject{{"type", "empty"}});
        out_.taken << QString("Layout %1: %2 panels").arg(named(one.name, "without a name")).arg(panels_);
        if (!out_.filters.empty()) out_.taken << QString("Filters, as columns of one Facets panel: %1").arg(out_.filters.size());
        if (spread_) lost("Filter panels in several places: all are in the first one");
        if (beside_) lost("Captions at the side: they are above the panels");
        if (hiding_) lost("Panels that hide by themselves: they stay open");
        if (f_.presets.size() > 1) lost("The other layouts in the file. Import it again to take another one");
    }
    void toolbars() {
        if (!f_.toolbars) return;
        QStringList bars;
        bool row = false;
        for (auto& t : *f_.toolbars) {
            row = row || t.newRow;
            const char* ours = nullptr;
            for (auto& [guid, name] : {std::pair{panels::kMenu, "Menu"}, {panels::kButtons, "Playback buttons"}, {panels::kOrder, "Playback order"}, {panels::kSpectrum, "Spectrum"}, {panels::kSeekbar, "Seekbar"}, {panels::kVolume, "Volume"}})
                if (t.guid == guid) ours = name;
            if (!ours) { lost("Toolbar " + (t.guid == panels::kFilterSearch ? "Filter search" : named(f_.nameOf(t.guid), "")) + ": not available here"); continue; }
            if (bars.contains(ours) || bars.contains(QString("|") + ours)) continue;
            bars << (row && !bars.isEmpty() ? "|" : "") + QString(ours);
            row = false;
        }
        if (bars.isEmpty()) return;
        out_.taken << QString("Toolbars: %1").arg(bars.size());
        lost("Widths of toolbars, and which buttons they have");
        if (!bars.contains("Menu") && !bars.contains("|Menu")) bars.prepend("Menu"); // there has to be one
        out_.bars = bars;
    }
    void playlist() {
        if (f_.columns) {
            std::vector<Column> all;
            QStringList hidden;
            for (auto& c : *f_.columns) {
                const QString name = named(c.name, "without a name"), what = "Column " + name;
                if (!c.shown) { hidden << name; continue; }
                if (c.lists == fcl::Lists::Only) { lost(what + ": it is only for some playlists"); continue; }
                if (c.lists == fcl::Lists::Except) lost(what + ": here it is in all playlists");
                if (c.side == 1) lost(what + ": centred text is on the left");
                if (c.ownStyle && !c.style.empty()) lost(what + ": its script for colours");
                if (c.ownSort && !c.sort.empty()) lost(what + ": its own pattern for sorting");
                if (c.pinned) lost(what + ": it is not pinned");
                all.push_back({qt(c.name).simplified().left(200), text(what, c.pattern), std::clamp(c.width, 20, 4000), c.side == 2});
            }
            if (!hidden.isEmpty()) lost("Columns that are not shown: " + hidden.join(", ").left(300));
            if (all.empty()) lost("Columns: none is left, so the present ones stay");
            else {
                out_.taken << QString("Columns of the playlist: %1").arg(all.size());
                out_.columns = std::move(all);
            }
        }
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
        if (!f_.style.empty()) lost("The script for colours and styles of the playlist");
    }
    void texts() {
        for (auto& [from, to, name] : {std::tuple{&f_.windowTitle, &out_.windowTitle, "Window title"}, {&f_.statusText, &out_.statusBar, "Status bar text"}})
            if (*from && !(*from)->empty()) { *to = text(name, **from); out_.taken << name; }
        if (f_.statusBar == false) lost("The status bar cannot be hidden");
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
                if (!c.of.none() && c.of != kPlaylistColours) { others = true; continue; }
                for (auto& [name, colour] : {std::pair{"text", c.text}, {"background", c.background}, {"selection", c.selection}})
                    if (colour) look.colours[name] = QColor(QRgb(*colour)).name();
            }
            if (others) lost("Colours of single panels: all have those of the playlist");
            if (*f_.mode == 2 && !look.colours.isEmpty()) look.theme = dark ? "dark" : "light"; // the colours fit only this one
            out_.taken << (look.colours.isEmpty() ? QString("Theme: ") + (look.theme.isEmpty() ? "the system's" : dark ? "dark" : "light") : QString("Colours: %1, on the %2 theme").arg(QStringList(look.colours.keys()).join(", "), dark ? "dark" : "light"));
            any = true;
        }
        if (f_.fonts.size() >= 2) {
            const auto find = [&](const Guid& of, size_t otherwise) {
                const fcl::Font* f = &f_.fonts[otherwise];
                for (size_t i = 2; i < f_.fonts.size(); ++i) if (f_.fonts[i].of == of && f_.fonts[i].kind != 3) f = f_.fonts[i].kind == 2 ? &f_.fonts[i] : &f_.fonts[f_.fonts[i].kind == 1];
                return f;
            };
            QStringList names;
            for (auto& [name, font] : {std::pair{"playlist", find(kPlaylistFont, 0)}, {"album_list", find(kFilterFont, 0)}, {"tabs", find(kTabsFont, 1)}}) {
                if (font->kind != 2 || font->family.empty() || font->points < 3 || font->points > 200) continue;
                const QString family = qt(font->family).simplified().left(100);
                look.fonts[name] = fontOf(family, font->points, font->weight, font->italic, out_.missing);
                if (const QString one = QString("%1 %2").arg(family).arg(font->points); !names.contains(one)) names << one;
                any = true;
            }
            if (!names.isEmpty()) out_.taken << "Fonts: " + names.join(", ");
            for (size_t i = 2; i < f_.fonts.size(); ++i)
                if (f_.fonts[i].kind == 2 && f_.fonts[i].of != kPlaylistFont && f_.fonts[i].of != kTabsFont && f_.fonts[i].of != kFilterFont) lost("Fonts of other panels than playlist, tabs and filters");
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
QString patternOf(const QString& what, const QString& old, QStringList& missing, const QString& variables) {
    QString now = plain(old);
    if (old.contains("$get_global(", Qt::CaseInsensitive)) { // from the playlist view's script
        const QString all = plain(variables);
        if (core::TitleFormat(std8(all))(core::Track{}).empty()) now = all + now;
        else add(missing, what + ": the variables that it uses");
    }
    for (auto* name : {"$rgb(", "$hsl(", "$blend(", "$transition(", "$set_font(", "$set_format(", "$set_style("})
        if (old.contains(name, Qt::CaseInsensitive)) { add(missing, what + ": colours and fonts within its text"); break; }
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

Plan plan(const fcl::File& file, size_t preset, bool dark, const Look& now) {
    Plan out;
    Planner p(file, out);
    p.layout(preset);
    p.toolbars();
    p.playlist();
    p.texts();
    p.look(dark, now);
    p.rest();
    return out;
}

void take(QSettings& s, const Plan& p) {
    if (!p.layout.isEmpty()) s.setValue("layout", writeLayout(p.layout));
    if (p.columns) saveColumns(s, *p.columns);
    if (p.groups) s.setValue("playlist_group", *p.groups);
    if (p.look) saveLook(s, *p.look);
    if (p.windowTitle) s.setValue("window_title", *p.windowTitle);
    if (p.statusBar) s.setValue("status_bar", *p.statusBar);
    if (p.bars) s.setValue("window/bars", *p.bars);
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
Source sourceOf(const QString& name, fcl::File file, const Look& now) {
    QStringList presets;
    for (auto& p : file.presets) presets << named(p.name, "Without a name");
    const size_t active = file.active;
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    return {name + ", a layout from Columns UI",
            "It goes into the Columns interface, which is then in use. The Default interface stays as it is. Preferences > Display goes back to it, or to how Columns was before.",
            presets, active, [file = std::move(file), now, dark](size_t preset) { return plan(file, preset, dark, now); }};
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
