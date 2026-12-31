#include "fth_import.h"
#include "album_list.h"
#include "columns/styling.h"
#include "layout.h"

#include <QFontDatabase>
#include <QJsonArray>

#include <cmath>

namespace lv::ui {

namespace {
namespace elements = fth::elements;
using columns::named;

constexpr int kDeepest = 20; // splitters and tabs in each other, of which LayoutView allows a few more
constexpr char kFirstStatus[] = "%codec% | %bitrate% kbps | %samplerate% Hz | %channels% | %playback_time%[ / %length%]"; // the original's, if the user changed nothing

const std::pair<fth::Guid, const char*> kSame[] = {
    {elements::kPlaylistView, "playlist"}, {elements::kArtwork, "artwork"}, {elements::kAlbumList, "album_list"}, {elements::kConsole, "console"},
    {elements::kEqualizer, "equalizer"}, {elements::kSearch, "search"}, {elements::kOscilloscope, "oscilloscope"}, {elements::kPeakMeter, "peak_meter"},
    {elements::kVuMeter, "vu_meter"}, {elements::kSpectrogram, "spectrogram"}, {elements::kSpectrum, "spectrum"}, {elements::kProperties, "properties"}};
// Those that were in none of the files at hand, by the name in the file
constexpr std::pair<const char*, const char*> kCalled[] = {{"Playlist Manager", "playlist_manager"}, {"Facets", "facets"}, {"ReFacets", "facets"}, {"Waveform Seekbar", "waveform"}, {"Waveform Minibar", "waveform"}, {"Scratchbox", "scratchbox"}};
const fth::Guid kNumber = fth::Guid::of("A7FAA27E-DAE4-425B-A15B-65548A4F8E09"); // the column with the place in the playlist
// The other columns that every playlist view offers, as places in defaultColumns()
const std::pair<fth::Guid, size_t> kColumns[] = {
    {fth::Guid::of("BE4DBEDE-FC6F-48EE-AB9C-BED6522974C7"), 0}, {fth::Guid::of("4913A329-9C25-488D-9EC2-7385CB29A4AF"), 1}, {fth::Guid::of("E8E73649-4F74-42BB-BA8C-0CA323D91183"), 2},
    {fth::Guid::of("E9E2CFC8-26E3-4835-833C-50321BFD3308"), 3}, {fth::Guid::of("9F954E49-50B5-4402-8038-8E804517C4D4"), 4}};

const std::pair<fth::Guid, const char*> kButtons[] = { // commands, by the numbers that the public SDK has for them
    {fth::Guid::of("C3378028-165F-4374-966C-2FA2E0FCD3A8"), "Playback / Stop"}, {fth::Guid::of("D3F83B15-D4AF-4586-8BD0-4EA415E31FE1"), "Playback / Play"},
    {fth::Guid::of("FCEF5262-7FA5-452E-A527-C14E0CB582DE"), "Playback / Pause"}, {fth::Guid::of("8DEBC44E-EDA2-48D4-8696-31FC29D1F383"), "Playback / Play or pause"},
    {fth::Guid::of("059C4566-4708-4EBF-8139-6A8EA5A9DFC8"), "Playback / Previous"}, {fth::Guid::of("E58895A0-A2F0-45B6-8799-1440E4DB7284"), "Playback / Next"},
    {fth::Guid::of("42BDA765-30A8-40FA-BFA4-6A4E2F2B2CE9"), "Playback / Random"},
    {fth::Guid::of("EE057982-22F9-4862-A986-859E463316FB"), "Playback / Stop after current"},
    {fth::Guid::of("FBCFE01C-6C57-4E6A-A9F1-62334640DC91"), "Playback / Playback follows cursor"},
    {fth::Guid::of("0E1C730A-1EA9-41CC-9C30-25700ABDD9FA"), "Playback / Cursor follows playback"},
    {fth::Guid::of("A313E630-A04A-4AE8-B5B4-0A944AC964FF"), "Playback / Volume up"}, {fth::Guid::of("11DC6526-73C4-44F0-91B1-DE5C2D26B0C7"), "Playback / Volume down"},
    {fth::Guid::of("4A36285B-B4AF-46ED-A1AA-6333057F485B"), "Playback / Mute"}, {fth::Guid::of("69C778AA-B836-40A0-89CD-7A2E50C102CB"), "File / Open"},
    {fth::Guid::of("FC89C278-4475-4853-96C9-F7F05E8CC837"), "File / Add files"}, {fth::Guid::of("2DC43C22-CA09-4EF9-A61E-7A0C1DAAE21E"), "File / Add folder"},
    {fth::Guid::of("9CA39D38-AC9B-4CCA-B0CE-C0F62D188114"), "File / Add location"}, {fth::Guid::of("BF72488F-36AC-46B3-A36D-193E60C79BC5"), "File / New playlist"},
    {fth::Guid::of("D94393D4-9DBB-4E5C-BE8C-BE9CA80E214D"), "File / Load playlist"}, {fth::Guid::of("370B720B-4CF7-465B-908C-2D2ADD027900"), "File / Save playlist"},
    {fth::Guid::of("11213A01-9F36-4E69-A1BB-7A72F418DE3A"), "File / Preferences"}, {fth::Guid::of("6D38C73A-15D8-472C-8E68-6F946B82ECB4"), "File / Exit"},
    {fth::Guid::of("29910B33-79E9-40DA-992B-5A4AA4281F78"), "Edit / Undo"}, {fth::Guid::of("7A9D9450-A8BF-4A88-B44F-DCD83A49DD7A"), "Edit / Redo"},
    {fth::Guid::of("55559142-7AEA-4C20-9B72-1D48E970A274"), "Edit / Clear"}, {fth::Guid::of("03445FCC-71D9-4E01-AE02-A557D30B4CD7"), "Edit / Select all"},
    {fth::Guid::of("A6CFC2A8-56B3-4D12-88E7-0237961AC47E"), "Edit / Search"}, {fth::Guid::of("D08C2921-7750-4979-98F9-3A513A31FF96"), "Edit / Remove duplicates"},
    {fth::Guid::of("C297BADB-8098-45A9-A5E8-B53A0D780CE3"), "Edit / Remove dead items"}, {fth::Guid::of("77CFBCD0-98DC-4015-B327-D7142C664806"), "View / Always on Top"},
    {fth::Guid::of("5B652D25-CE44-4737-99BB-A3CF2AEB35CC"), "View / Console"}, {fth::Guid::of("58712F87-3D7B-4F2E-88E5-7DEAE1A5F23D"), "View / Internet Radio"},
    {fth::Guid::of("D9473FB2-BF11-4BE0-972F-0E43F166A118"), "View / Show or hide the window"},
    {fth::Guid::of("A305602D-4716-4FC2-9157-C6339C4B1CE9"), "Library / Configure"}, {fth::Guid::of("B21D432E-B14D-4C8D-AFDA-0F45C7B62226"), "Library / Rescan folders"},
    {fth::Guid::of("EDA23441-5D38-4499-A22C-FE0CE0A987D9"), "Help / About"}};
constexpr size_t kLargest = 1 << 20; // settings of a panel that are kept

class Planner {
    const fth::File& f_;
    const Here& here_;
    QStringList added_; // panels of components
    columns::Plan& out_;
    int panels_ = 0;
    bool seen_ = false, options_ = false; // a playlist view; settings of panels

    void lost(const QString& what) { if (!out_.missing.contains(what)) out_.missing.append(what); }

    // Splitters have two parts each, so three beside each other are one in another. They become one.
    void flatten(const fth::Element& e, QSize room, int depth, QJsonArray& children, QJsonArray& sizes, QJsonArray& locked) {
        const bool stacked = e.guid == elements::kColumn;
        const int all = stacked ? room.height() : room.width();
        const auto& [one, two] = e.locked;
        int first = one >= 0 ? std::min(one, all) : two >= 0 ? std::max(0, all - two) : int(std::lround(all * e.share));
        first = std::clamp(first, 1, std::max(1, all - 1));
        for (size_t i = 0; i < 2; ++i) {
            const int size = i ? std::max(1, all - first) : first;
            const QSize its = stacked ? QSize(room.width(), size) : QSize(size, room.height());
            const auto& c = e.children[i];
            const bool keeps = e.locked[i] >= 0;
            if (c.guid == e.guid && c.children.size() == 2 && !keeps) { flatten(c, its, depth, children, sizes, locked); continue; }
            children.append(element(c, its, depth + 1));
            sizes.append(size);
            locked.append(keeps);
        }
    }
    void playlist(const fth::Element& e) {
        if (std::exchange(seen_, true)) return lost("Playlist views in several places: all have the columns of the first one");
        std::vector<Column> all;
        for (auto& c : e.columns) {
            if (c.guid == kNumber) { all.push_back({"Item", "%list_index%", c.width ? std::clamp(c.width, 20, 4000) : 50, true}); continue; }
            if (!c.guid.none()) {
                const auto same = std::find_if(std::begin(kColumns), std::end(kColumns), [&](auto& k) { return k.first == c.guid; });
                if (same == std::end(kColumns)) { lost("A column of the playlist that is not known here"); continue; }
                Column ours = defaultColumns()[same->second];
                if (c.width) ours.width = std::clamp(c.width, 20, 4000);
                all.push_back(ours);
                continue;
            }
            const QString name = named(c.name, "without a name"), what = "Column " + name;
            if (c.side) lost(what + ": which side its text is on");
            const QString pattern = qt(c.pattern).remove('\r').remove('\n'); // with its colours, which the playlist can show
            columns::check(what, columns::plain(pattern), out_.missing);
            all.push_back({qt(c.name).simplified().left(200), pattern, c.width ? std::clamp(c.width, 20, 4000) : 100});
        }
        if (all.empty()) return e.columns.empty() ? void() : lost("Columns: none is left, so the present ones stay");
        out_.taken << QString("Columns of the playlist: %1").arg(all.size());
        out_.columns = std::move(all);
        if (e.ungrouped) out_.groups = "";
        else lost("How the playlist is grouped: the present groups stay");
    }
    QStringList read(const std::vector<fth::Toolbar>& toolbars, QStringList& buttons) {
        QStringList names;
        for (auto& t : toolbars) {
            const char* ours = nullptr;
            for (auto& [guid, name] : {std::pair{fth::bars::kMenu, "Menu"}, {fth::bars::kButtons, "Playback buttons"}, {fth::bars::kOrder, "Playback order"}, {fth::bars::kSpectrum, "Spectrum"}, {fth::bars::kSeekbar, "Seekbar"}, {fth::bars::kVolume, "Volume"}, {fth::bars::kSearch, "Search"}})
                if (t.guid == guid) ours = name;
            if (!ours) lost("A toolbar that is not known here: " + qt(t.guid.text()));
            else if (!names.contains(ours)) names << ours;
            if (t.others) lost("Which buttons the toolbar has");
            if (!t.buttons.empty() && !buttons.isEmpty()) buttons << ""; // a separator
            for (auto& b : t.buttons) {
                const auto k = std::find_if(std::begin(kButtons), std::end(kButtons), [&](auto& i) { return i.first == b; });
                if (k == std::end(kButtons)) lost("A button that is not known here");
                else buttons << k->second;
            }
        }
        while (!buttons.isEmpty() && buttons.last().isEmpty()) buttons.removeLast();
        return names;
    }
    QJsonObject element(const fth::Element& e, QSize room, int depth) {
        const QString name = named(f_.nameOf(e.guid), "An element");
        if (!e.settingsRead) lost(name + ": its settings could not be read");
        if (e.guid.none()) return {{"type", "empty"}};
        if (depth > kDeepest) { lost("Elements that are nested very deeply"); return {{"type", "empty"}, {"wanted", name}}; }
        if (e.guid == elements::kRow || e.guid == elements::kColumn) {
            const char* type = e.guid == elements::kColumn ? "vertical" : "horizontal";
            if (e.children.size() != 2) return {{"type", type}, {"children", QJsonArray{QJsonObject{{"type", "empty"}}, QJsonObject{{"type", "empty"}}}}};
            QJsonArray children, sizes, locked;
            flatten(e, room, depth, children, sizes, locked);
            QJsonObject out{{"type", type}, {"children", children}, {"sizes", sizes}};
            if (locked.contains(true)) out["locked_parts"] = locked;
            return out;
        }
        if (e.guid == elements::kTabs) {
            QJsonArray children, titles;
            for (auto& c : e.children) {
                children.append(element(c, room, depth + 1));
                titles.append(named(c.title, ""));
            }
            if (children.isEmpty()) return {{"type", "tabs"}, {"children", QJsonArray{QJsonObject{{"type", "empty"}}}}};
            return {{"type", "tabs"}, {"children", children}, {"titles", titles}, {"current", e.active}};
        }
        if (e.guid == elements::kPlaylistTabs)
            return {{"type", "playlist_tabs"}, {"children", QJsonArray{e.children.empty() ? QJsonObject{{"type", "empty"}} : element(e.children[0], room, depth + 1)}}};
        if (e.guid == elements::kHeader && !e.children.empty()) {
            const QJsonObject below = element(e.children[0], room, depth + 1);
            QStringList buttons;
            QStringList bars = read(e.toolbars, buttons);
            if (bars.removeAll("Menu")) lost("Menus within the layout: they are at the top of the window");
            if (bars.isEmpty()) return below;
            out_.taken << "Toolbars within the layout: " + bars.join(", ").replace("Playback buttons", "Buttons");
            QJsonObject out{{"type", "toolbar"}, {"bars", QJsonArray::fromStringList(bars)}, {"children", QJsonArray{below}}};
            if (bars.contains("Playback buttons") && !buttons.isEmpty()) out["buttons"] = QJsonArray::fromStringList(buttons);
            return out;
        }
        const char* type = nullptr;
        for (auto& [guid, ours] : kSame) if (guid == e.guid) type = ours;
        if (!type) for (auto& [theirs, ours] : kCalled) if (!name.compare(theirs, Qt::CaseInsensitive)) type = ours;
        if (!type) {
            // LayoutView fills it once a component has this panel, with the settings that the component wrote itself
            const QString id = QByteArray(reinterpret_cast<const char*>(e.guid.bytes.data()), qsizetype(e.guid.bytes.size())).toHex();
            QJsonObject place{{"type", "empty"}, {"wanted", name}, {"id", id}};
            if (e.settings.size() > kLargest) lost("Panel " + name + ": its settings, which are very large");
            else if (!e.settings.empty()) place["settings"] = QString(QByteArray(reinterpret_cast<const char*>(e.settings.data()), qsizetype(e.settings.size())).toBase64());
            if (here_.panels.contains(id)) { ++panels_; if (!added_.contains(name)) added_ << name; }
            else lost("Panel " + name + ": no installed component has it. Its place stays, and is filled once one does");
            return place;
        }
        ++panels_;
        QJsonObject out{{"type", type}};
        if (e.guid == elements::kPlaylistView) playlist(e);
        else if (e.guid == elements::kArtwork) {
            const char* shows = e.picture == fth::pictures::kBack ? "back" : e.picture == fth::pictures::kDisc ? "disc" : e.picture == fth::pictures::kArtist ? "artist" : nullptr;
            if (shows) out["shows"] = shows;
            else if (!e.picture.none() && e.picture != fth::pictures::kFront) lost(name + ": the kind of picture that it shows. Here it is the front cover");
        } else if (e.guid == elements::kAlbumList) {
            const QString view = qt(e.view);
            if (here_.views.contains(view)) { out["view"] = view; out_.taken << "Album list: " + view; }
            else if (!view.isEmpty()) lost("Album list: the view " + named(e.view, "that it shows") + ", which is not among those here");
        } else if (e.guid == elements::kSpectrum && e.bars) {
            if (e.bars == 10 || e.bars == 20 || e.bars == 40 || e.bars == 80) { out["options"] = QJsonObject{{"bars", int(e.bars)}}; out_.taken << QString("Spectrum: %1 bars").arg(e.bars); }
            else lost("Spectrum: the number of its bars");
        }
        options_ = options_ || !e.settings.empty();
        return out;
    }

public:
    Planner(const fth::File& file, const Here& here, columns::Plan& out) : f_(file), here_(here), out_(out) {}

    void layout() {
        if (!f_.layout) { lost("Layout: there is none in the file, so the present one stays"); return; }
        out_.layout = element(*f_.layout, here_.room.expandedTo({400, 300}), 0);
        out_.taken.prepend(QString("Layout: %1").arg(panels_ == 1 ? "1 panel" : QString("%1 panels").arg(panels_)));
        if (!added_.isEmpty()) out_.taken << "Panels of components, with their settings: " + added_.join(", ");
        if (options_) lost("Options of single panels: they are as they are here at first");
    }
    void toolbars() {
        QStringList names = read(f_.toolbars, out_.buttons);
        if (names.isEmpty()) return;
        out_.taken << "Toolbars: " + names.join(", ").replace("Playback buttons", "Buttons");
        lost("Widths and rows of toolbars");
        if (!names.contains("Menu")) names.prepend("Menu"); // there has to be one
        out_.bars = names;
    }
    void statusBar() {
        if (!f_.statusText || f_.statusText->empty()) return;
        if (*f_.statusText == kFirstStatus) return lost("Status bar text: it is what every new installation has, so the present one stays");
        out_.statusBar = columns::patternOf("Status bar text", qt(*f_.statusText), out_.missing);
        out_.taken << "Status bar text";
    }
    void look() {
        Look look = here_.look;
        bool any = false;
        const auto colour = [&](const fth::Guid& of) -> const fth::Colour* { for (auto& c : f_.colours) if (c.of == of && c.own) return &c; return nullptr; }; // the others have a value, too, but it is not used
        if (std::any_of(f_.colours.begin(), f_.colours.end(), [](auto& c) { return c.own; })) {
            look.colours.clear();
            for (auto& [name, of] : {std::pair{"text", fth::colours::kText}, {"background", fth::colours::kBackground}, {"selection", fth::colours::kSelection}})
                if (const auto* c = colour(of)) look.colours[name] = QColor(QRgb(c->rgb)).name();
            if (const auto* c = colour(fth::colours::kBackground)) look.theme = QColor(QRgb(c->rgb)).lightness() < 128 ? "dark" : "light";
            else if (const auto* t = colour(fth::colours::kText)) look.theme = QColor(QRgb(t->rgb)).lightness() < 128 ? "light" : "dark"; // so that it can be read
            const auto *highlight = colour(fth::colours::kHighlight), *selection = colour(fth::colours::kSelection);
            if (highlight && (!selection || selection->rgb != highlight->rgb)) lost("The colour for highlights: here it is that of the selection");
            if (!look.colours.isEmpty()) { out_.taken << QString("Colours: %1, on the %2 theme").arg(QStringList(look.colours.keys()).join(", "), look.theme.isEmpty() ? "system's" : look.theme); any = true; }
        }
        QStringList names;
        for (auto& font : f_.fonts) {
            const char* ours = nullptr;
            for (auto& [of, name] : {std::pair{fth::fonts::kDefault, "general"}, {fth::fonts::kPlaylists, "playlist"}, {fth::fonts::kLists, "album_list"}, {fth::fonts::kTabs, "tabs"}}) if (of == font.of) ours = name;
            if (!ours) { lost("Fonts of the status bar, the console and components"); continue; }
            const QString family = qt(font.family).simplified().left(100);
            if (family.isEmpty() || font.points < 3 || font.points > 200) { lost("A font without a usable name or size"); continue; }
            look.fonts[ours] = columns::fontOf(family, font.points, font.weight, font.italic, out_.missing);
            if (const QString one = QString("%1 %2").arg(family).arg(font.points); !names.contains(one)) names << one;
            any = true;
        }
        if (!names.isEmpty()) out_.taken << "Fonts: " + names.join(", ");
        if (any) out_.look = look;
    }
    void rest() {
        for (auto& d : f_.damaged) lost("Damaged part of the file: " + qt(d));
        if (!f_.unknown.empty()) lost(QString("Parts of the file that are not known: %1").arg(f_.unknown.size()));
    }
};
} // namespace

Here here(Controller& c, QSize room) {
    Here out{loadLook(c.settings()), room, {}, {}};
    for (auto& v : AlbumList::views(c.settings())) out.views << v.title;
    for (auto& o : c.offers()) for (auto& v : o.visuals) if (v.panel) out.panels.insert(qt(v.id));
    return out;
}
columns::Plan plan(const fth::File& file, const Here& here) {
    columns::Plan out;
    Planner p(file, here, out);
    p.layout();
    p.toolbars();
    p.statusBar();
    p.look();
    p.rest();
    return out;
}
const char* commandOf(const fcl::Guid& guid) {
    for (auto& [known, name] : kButtons) if (known == guid) return name;
    return nullptr;
}
QStringList buttonsKnown() {
    QStringList out;
    for (auto& [guid, name] : kButtons) out << name;
    return out;
}
columns::Source sourceOf(const QString& name, fth::File file, const Here& here) {
    return {name + ", a theme of the original's Default User Interface",
            "It goes into the Default interface, which is then in use. The Columns interface stays as it is. Undo the last import, in Preferences > Display, brings back how Default was before.",
            {}, 0, [file = std::move(file), here](size_t) { return plan(file, here); }};
}

} // namespace lv::ui
