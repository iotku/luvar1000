// Makes .fcl files for the tests, from the notes in docs/fcl-format.md.
#pragma once
#include "ui/columns/fcl.h"

namespace fclwriter {
using lv::fcl::Bytes;
using lv::fcl::Guid;

struct Out {
    Bytes b;
    Out& u8(uint8_t v) { b.push_back(v); return *this; }
    Out& u32(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> 8 * i)); return *this; }
    Out& guid(const Guid& g) { b.insert(b.end(), g.bytes.begin(), g.bytes.end()); return *this; }
    Out& raw(const Bytes& v) { b.insert(b.end(), v.begin(), v.end()); return *this; }
    Out& sized(const Bytes& v) { return u32(uint32_t(v.size())).raw(v); }
    Out& text(const std::string& s) { return sized({s.begin(), s.end()}); }
    // An item
    Out& item(uint32_t id, const Bytes& v) { return u32(id).sized(v); }
    Out& item(uint32_t id, const Out& v) { return item(id, v.b); }
    Out& item(uint32_t id, const std::string& s) { return item(id, Bytes{s.begin(), s.end()}); }
    Out& item(uint32_t id, const char* s) { return item(id, std::string(s)); }
    Out& item(uint32_t id, uint32_t n) { return item(id, Out().u32(n)); }
    Out& item(uint32_t id, int n) { return item(id, uint32_t(n)); }
    Out& item(uint32_t id, bool on) { return item(id, Out().u8(on)); }
};

struct Child { Guid guid; Bytes settings; uint32_t size = 200; bool caption = true, locked = false, hidden = false; std::string title = {}; uint32_t dpi = 96; bool hides = false, beside = false; };
inline Bytes splitter(const std::vector<Child>& all, bool sizes = true) {
    Out o;
    o.u32(0).u32(uint32_t(all.size()));
    for (auto& c : all) o.guid(c.guid).u32(c.beside).u8(c.locked).u8(c.hidden).u8(c.caption).u8(c.hides).u32(c.size).u8(0).sized(c.settings).u8(!c.title.empty()).text(c.title);
    if (sizes) for (auto& c : all) o.sized(Out().u32(c.size).u32(c.dpi).b);
    return o.b;
}
inline Bytes tabs(const std::vector<Child>& all, uint32_t active) {
    Out o;
    o.u32(0).u32(active).u32(uint32_t(all.size()));
    for (auto& c : all) o.guid(c.guid).sized(c.settings).u8(!c.title.empty()).text(c.title);
    return o.b;
}
inline Bytes details(const std::string& script, uint32_t across = 1, uint32_t down = 2) {
    Out o;
    o.u32(3).text(script).u32(0).u8(0).u32(across).u8(1).u32(0).u32(down);
    for (int i = 0; i < 4; ++i) o.u32(3).u32(96);
    return o.b;
}
inline Bytes filter(const std::string& field) { return Out().u32(1).text(field).u8(0).u8(0).b; }

struct Set { Guid guid; std::string name; Bytes data; };
inline Bytes file(const std::vector<Set>& sets, const std::vector<std::pair<Guid, std::string>>& panels = {}, uint32_t version = 2) {
    Out o;
    o.guid(Guid::of("9FAADFF3-E51A-4A8B-B4A3-D209A36AB301")).u32(version);
    if (version >= 1) o.u32(0);
    o.u32(uint32_t(panels.size()));
    for (auto& [guid, name] : panels) o.guid(guid).text(name);
    o.u32(uint32_t(sets.size()));
    for (auto& s : sets) {
        o.guid(s.guid).text(s.name).u32(uint32_t(panels.size()));
        for (uint32_t i = 0; i < panels.size(); ++i) o.u32(i);
        o.sized(s.data);
    }
    return o.b;
}

struct NewColumn { std::string name, pattern; uint32_t width = 100, side = 0; bool shown = true; std::string style = {}; uint32_t lists = 0; std::string playlists = {}; bool pinned = false; };
inline Bytes columns(const std::vector<NewColumn>& all) {
    Out o;
    o.u32(uint32_t(all.size()));
    for (auto& c : all)
        o.item(0, Out().item(0, c.name).item(1, c.pattern).item(4, c.style).item(12, "TITLE").item(5, !c.style.empty()).item(3, false).item(11, c.shown).item(8, c.lists).item(9, c.playlists).item(7, c.side)
                      .item(10, 1u).item(6, c.width).item(13, 96u).item(14, c.pinned));
    return o.b;
}
inline Bytes groups(const std::vector<std::string>& all) {
    Out levels;
    levels.u32(uint32_t(all.size()));
    for (auto& g : all) levels.item(0, Out().item(0, g).item(1, 0u).item(2, ""));
    return Out().item(1, true).item(0, levels).b;
}
inline Bytes buttons(const std::vector<Guid>& all, bool old = false) { // a command each; none: a separator
    Out o;
    o.guid(Guid::of(old ? "AFD89390-8E1F-434C-B9C5-A4C1261BB792" : "A7D77FE1-CEE2-4FEE-A007-E9FC97DD2BC7")).u32(old ? 1 : 2).item(0, false).item(1, 0);
    if (!old) o.item(3, 0).item(4, Out().u32(5).u32(96)).item(5, Out().u32(16).u32(96));
    o.u32(2).u32(4).u32(uint32_t(all.size()));
    for (auto& g : all) o.sized(Out().item(0, g.none() ? 0 : 3).item(1, 3).item(2, 0).item(3, Out().guid(g)).item(4, false).b);
    return o.b;
}
inline Out font(const Guid& of, const std::string& family, uint32_t tenths, uint32_t weight = 400) {
    Out l; // LOGFONT
    l.u32(uint32_t(-16)).u32(0).u32(0).u32(0).u32(weight);
    for (int i = 0; i < 8; ++i) l.u8(0);
    for (size_t i = 0; i < 32; ++i) l.u8(i < family.size() ? uint8_t(family[i]) : 0).u8(0);
    return Out().item(0, Out().guid(of)).item(1, 2u).item(2, l).item(3, tenths).item(6, family);
}
inline Out colour(const Guid& of, uint32_t text, uint32_t back, uint32_t selected) { // as 0xBBGGRR
    return Out().item(0, Out().guid(of)).item(1, 3u).item(5, text).item(6, 0u).item(7, 0u).item(2, back).item(3, selected).item(4, 0u).item(9, false).item(8, 0u);
}

// One with a bit of everything
inline const Guid kStranger = Guid::of("12345678-9ABC-DEF0-1122-334455667788");
inline Bytes everything() {
    using namespace lv::fcl::panels;
    const Guid none;
    const Bytes left = splitter({{kSwitcher, {}, 200, true, false, false, "Lists"}, {kArtwork, {}, 250, true, true}, {kDetails, details("$set_font(Sans,14,bold;)%title%$reset_font()$crlf()%artist%"), 100, false}});
    const Bytes filters = splitter({{kFilter, filter("Genre"), 200, false}, {kFilter, filter("Artist"), 200, false}});
    const Bytes right = splitter({{kRow, filters, 180}, {kPlaylistTabs, Out().guid(kPlaylistView).sized({}).b, 500, false}, {kStranger, {1, 2, 3}, 90, true, false, true}});
    const Bytes main = splitter({{kColumn, left, 300, false}, {kColumn, right, 900, false}});
    const Bytes other = tabs({{kPlaylistView, {}}, {kSpectrum, {}, 0, false, false, false, "Bars"}}, 1);
    Out layout;
    layout.u32(0).u32(0).u32(3).guid(kRow).text("Main").sized(main).guid(kTabs).text("Tabs").sized(other).guid(none).text("Nothing").sized({});
    for (int i = 0; i < 3; ++i) layout.sized({0, 0});
    Out toolbars;
    toolbars.u32(0).u32(4).guid(kMenu).u32(300).u8(1).sized({}).guid(kButtons).u32(200).u8(0).sized({1, 2}).guid(kSeekbar).u32(300).u8(1).sized({}).guid(kFilterSearch).u32(100).u8(0).sized({});
    Out fields;
    for (auto& [name, pattern] : {std::pair{"Genre", "Genre"}, {"Artist", "Album Artist;Artist"}}) {
        if (fields.b.empty()) fields.u32(2);
        fields.sized(Out().item(1, name).item(2, pattern).item(3, false).b);
    }
    return file({{Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8"), "Layout", layout.b},
                 {Guid::of("78AA8894-4B2C-477D-B233-E7A7A7663D24"), "Misc", Out().item(0, 1).item(1, 0).item(2, true).b},
                 {Guid::of("2F802663-0BD1-4D3D-AE7E-0663007A9C2B"), "Toolbars", toolbars.b},
                 {Guid::of("2415AAE7-7F5E-4AD8-94E2-1E730A2139EF"), "Columns", columns({{"Nr", "$get_global(nr)", 50, 2}, {"Title", "$rgb(255,0,0)%title%", 300, 0, true, "$set_style(text,$rgb(1,2,3))"}, {"Hidden", "%codec%", 50, 0, false}, {"Length", "%length%", 60, 1}})},
                 {Guid::of("A89F68C6-B40A-4200-BA2A-68999F704FFD"), "Groups", groups({"%album artist%", "[%date% - ]%album%"})},
                 {Guid::of("190F4811-899A-4366-A181-FF5161FC1C77"), "View", Out().item(0, "$set_global(nr,$num(%tracknumber%,2))").item(1, "// all black\r\n$set_style(back,\r\n$rgb(0,0,0))").item(2, 1).item(6, true).b},
                 {Guid::of("1D5291B1-392D-4469-B905-91202B80EB7B"), "Look", Out().item(15, true).item(18, 180).b},
                 {Guid::of("9AF6A28B-3EFF-4D1A-AD81-FA1759F1D66C"), "Titles", Out().item(1, "%codec%").item(5, "%title%").item(0, "%title% - %artist%").b},
                 {Guid::of("4C440D22-CDD6-41CD-899E-782A3526AF14"), "Fields", fields.b},
                 {Guid::of("165946E7-6165-4680-A08E-84B5768458E8"), "Colours", Out().item(4, 1).item(0, colour(none, 0, 0xFFFFFF, 0xFF0000)).item(2, colour(none, 0xE0D0C0, 0x201000, 0x804020)).item(1, Out().u32(0)).item(3, Out().u32(0)).b},
                 {Guid::of("A806A9CD-4117-43DA-805E-FE4EB348C90C"), "Fonts", Out().item(0, font(none, "DejaVu Sans", 90)).item(1, font(none, "DejaVu Sans", 90))
                     .item(2, Out().u32(1).item(0, font(Guid::of("19F8E0B3-E822-4F07-B200-D4A67E4872F9"), "DejaVu Serif", 115, 700))).b},
                 {kStranger, "Of another component", {1, 2, 3}}},
                {{kRow, "Row"}, {kStranger, "Lyrics of a stranger"}});
}
} // namespace fclwriter
