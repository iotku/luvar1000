#include "fth_import.h"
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

const std::pair<fth::Guid, const char*> kButtons[] = { // commands
    {fth::Guid::of("C3378028-165F-4374-966C-2FA2E0FCD3A8"), "Playback / Stop"}, {fth::Guid::of("D3F83B15-D4AF-4586-8BD0-4EA415E31FE1"), "Playback / Play"},
    {fth::Guid::of("FCEF5262-7FA5-452E-A527-C14E0CB582DE"), "Playback / Pause"}, {fth::Guid::of("059C4566-4708-4EBF-8139-6A8EA5A9DFC8"), "Playback / Previous"},
    {fth::Guid::of("E58895A0-A2F0-45B6-8799-1440E4DB7284"), "Playback / Next"}, {fth::Guid::of("42BDA765-30A8-40FA-BFA4-6A4E2F2B2CE9"), "Playback / Random"}};

class Planner {
    const fth::File& f_;
    columns::Plan& out_;
    int panels_ = 0;
    bool seen_ = false, options_ = false; // a playlist view; settings of panels

    void lost(const QString& what) { if (!out_.missing.contains(what)) out_.missing.append(what); }

    // Splitters have two parts each, so three beside each other are one in another. They become one.
    void flatten(const fth::Element& e, QSize room, int depth, QJsonArray& children, QJsonArray& sizes) {
        const bool stacked = e.guid == elements::kColumn;
        const int all = stacked ? room.height() : room.width();
        const auto& [one, two] = e.locked;
        int first = one >= 0 ? std::min(one, all) : two >= 0 ? std::max(0, all - two) : int(std::lround(all * e.share));
        first = std::clamp(first, 1, std::max(1, all - 1));
        for (size_t i = 0; i < 2; ++i) {
            const int size = i ? std::max(1, all - first) : first;
            const QSize its = stacked ? QSize(room.width(), size) : QSize(size, room.height());
            const auto& c = e.children[i];
            const bool locked = e.locked[i] >= 0;
            if (c.guid == e.guid && c.children.size() == 2 && !locked) { flatten(c, its, depth, children, sizes); continue; }
            QJsonObject node = element(c, its, depth + 1);
            if (locked) node["locked"] = true;
            children.append(node);
            sizes.append(size);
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
    QJsonObject element(const fth::Element& e, QSize room, int depth) {
        const QString name = named(f_.nameOf(e.guid), "An element");
        if (!e.settingsRead) lost(name + ": its settings could not be read");
        if (e.guid.none()) return {{"type", "empty"}};
        if (depth > kDeepest) { lost("Elements that are nested very deeply"); return {{"type", "empty"}, {"wanted", name}}; }
        if (e.guid == elements::kRow || e.guid == elements::kColumn) {
            const char* type = e.guid == elements::kColumn ? "vertical" : "horizontal";
            if (e.children.size() != 2) return {{"type", type}, {"children", QJsonArray{QJsonObject{{"type", "empty"}}, QJsonObject{{"type", "empty"}}}}};
            QJsonArray children, sizes;
            flatten(e, room, depth, children, sizes);
            return {{"type", type}, {"children", children}, {"sizes", sizes}};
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
            lost("Toolbars within the layout: what is below them stays");
            return element(e.children[0], room, depth + 1);
        }
        const char* type = nullptr;
        for (auto& [guid, ours] : kSame) if (guid == e.guid) type = ours;
        if (!type) for (auto& [theirs, ours] : kCalled) if (!name.compare(theirs, Qt::CaseInsensitive)) type = ours;
        if (!type) {
            lost("Panel " + name + ": not available here. Its place stays, with its name");
            return {{"type", "empty"}, {"wanted", name}};
        }
        ++panels_;
        if (e.guid == elements::kPlaylistView) playlist(e);
        else options_ = true;
        return {{"type", type}};
    }

public:
    Planner(const fth::File& file, columns::Plan& out) : f_(file), out_(out) {}

    void layout(QSize room) {
        if (!f_.layout) { lost("Layout: there is none in the file, so the present one stays"); return; }
        out_.layout = element(*f_.layout, room.expandedTo({400, 300}), 0);
        out_.taken.prepend(QString("Layout: %1").arg(panels_ == 1 ? "1 panel" : QString("%1 panels").arg(panels_)));
        if (options_) lost("Options of single panels: they are as they are here at first");
    }
    void toolbars() {
        QStringList names;
        for (auto& t : f_.toolbars) {
            const char* ours = nullptr;
            for (auto& [guid, name] : {std::pair{fth::bars::kMenu, "Menu"}, {fth::bars::kButtons, "Playback buttons"}, {fth::bars::kOrder, "Playback order"}, {fth::bars::kSpectrum, "Spectrum"}, {fth::bars::kSeekbar, "Seekbar"}, {fth::bars::kVolume, "Volume"}})
                if (t.guid == guid) ours = name;
            if (!ours) lost("A toolbar that is not known here");
            else if (!names.contains(ours)) names << ours;
            if (t.others) lost("Which buttons the toolbar has");
            for (auto& b : t.buttons) {
                const auto k = std::find_if(std::begin(kButtons), std::end(kButtons), [&](auto& i) { return i.first == b; });
                if (k == std::end(kButtons)) lost("A button that is not known here");
                else out_.buttons << k->second;
            }
        }
        if (names.isEmpty()) return;
        out_.taken << "Toolbars: " + names.join(", ");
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
    void look(const Look& now) {
        Look look = now;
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

columns::Plan plan(const fth::File& file, const Look& now, QSize room) {
    columns::Plan out;
    Planner p(file, out);
    p.layout(room);
    p.toolbars();
    p.statusBar();
    p.look(now);
    p.rest();
    return out;
}
columns::Source sourceOf(const QString& name, fth::File file, const Look& now, QSize room) {
    return {name + ", a theme of the original's Default User Interface",
            "It goes into the Default interface, which is then in use. The Columns interface stays as it is. Undo the last import, in Preferences > Display, brings back how Default was before.",
            {}, 0, [file = std::move(file), now, room](size_t) { return plan(file, now, room); }};
}

} // namespace lv::ui
