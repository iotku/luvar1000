#include "fcl.h"
#include "reader.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <stdexcept>

namespace lv::fcl {

namespace {
constexpr int kDeepest = 24; // panels in panels
constexpr uint32_t kNewest = 2;

const Guid kFile = Guid::of("9FAADFF3-E51A-4A8B-B4A3-D209A36AB301");

struct Item {
    uint32_t id;
    std::span<const uint8_t> data;
    std::string text() const { return {data.begin(), data.end()}; }
    uint32_t number() const { // however many bytes it was written with
        uint32_t n = 0;
        for (size_t i = 0; i < std::min<size_t>(4, data.size()); ++i) n |= uint32_t(data[i]) << (8 * i);
        return n;
    }
    bool yes() const { return number(); }
    uint32_t colour() const { const uint32_t n = number(); return (n & 0xFF) << 16 | (n & 0xFF00) | (n >> 16 & 0xFF); }
};
void items(Reader in, const std::function<void(const Item&)>& each) {
    while (in.left()) {
        const uint32_t id = in.u32();
        each({id, in.sized()});
    }
}
void items(std::span<const uint8_t> data, const std::function<void(const Item&)>& each) { items(Reader(data), each); }
void list(Reader& in, const std::function<void(const Item&)>& each) { // a count, and as many items with id 0
    for (uint32_t n = in.count(8); n--;) {
        const uint32_t id = in.u32();
        const auto data = in.sized();
        if (id == 0) each({id, data});
    }
}

int scaled(uint32_t value, uint32_t dpi) { // to 96 DPI, and to what a screen may have
    const double n = double(int32_t(value)) * 96 / (dpi >= 48 && dpi <= 960 ? dpi : 96);
    return int(std::clamp(n, 0.0, 32767.0));
}
Lists lists(uint32_t n) { return n == 1 ? Lists::Only : n == 2 ? Lists::Except : Lists::All; }
int third(uint32_t n) { return n <= 2 ? int(n) : 0; }

// Layout

void contents(Panel& p, std::span<const uint8_t> data, int depth);

void splitter(Panel& p, Reader in, int depth) {
    in.version(0);
    const uint32_t n = in.count(38);
    for (uint32_t i = 0; i < n; ++i) {
        Panel c;
        c.guid = in.guid();
        c.captionBeside = in.u32() == 1;
        c.locked = in.yes();
        c.hidden = in.yes();
        c.caption = in.yes();
        c.hidesItself = in.yes();
        c.size = scaled(in.u32(), 96);
        in.yes(); // the strip at the edge
        const auto settings = in.sized();
        const bool named = in.yes();
        c.title = in.text();
        if (!named) c.title.clear();
        contents(c, settings, depth);
        p.children.push_back(std::move(c));
    }
    if (!in.left()) return; // from before 0.5.0
    for (auto& c : p.children) {
        Reader more(in.sized());
        const uint32_t size = more.u32();
        c.size = scaled(size, more.u32());
    }
}
void tabs(Panel& p, Reader in, int depth) {
    in.version(0);
    const uint32_t active = in.u32(), n = in.count(25);
    for (uint32_t i = 0; i < n; ++i) {
        Panel c;
        c.guid = in.guid();
        const auto settings = in.sized();
        const bool named = in.yes();
        c.title = in.text();
        if (!named) c.title.clear();
        contents(c, settings, depth);
        p.children.push_back(std::move(c));
    }
    if (active < n) p.active = int(active);
}
void details(Panel& p, Reader in) {
    const uint32_t version = in.u32();
    if (version > 3) throw Damaged("it is from a newer version");
    p.text = in.text();
    in.u32(); // which track
    in.yes(); // scrolls sideways
    p.across = third(in.u32());
    if (version >= 1) p.wraps = in.yes();
    if (version >= 2) { in.u32(); p.down = third(in.u32()); }
}
std::vector<Guid> buttons(Reader in) { // items, of which the last has the number of buttons, which come after it
    static const Guid kNew = Guid::of("A7D77FE1-CEE2-4FEE-A007-E9FC97DD2BC7"), kOld = Guid::of("AFD89390-8E1F-434C-B9C5-A4C1261BB792");
    if (const Guid form = in.guid(); form != kNew && form != kOld) throw Damaged("its form is not known");
    in.version(2);
    while (in.u32() != 2) in.sized();
    if (in.u32() != 4) throw Damaged("its form is not known");
    std::vector<Guid> all;
    for (uint32_t n = in.count(4); n--;) {
        uint32_t kind = 0;
        Guid command;
        items(in.sized(), [&](const Item& i) {
            if (i.id == 0) kind = i.number();
            if (i.id == 3) { Reader r(i.data); command = r.guid(); }
        });
        all.push_back(kind ? command : Guid{});
    }
    return all;
}
void contents(Panel& p, std::span<const uint8_t> data, int depth) {
    if (data.empty()) return; // as it is at first
    if (depth >= kDeepest) throw Damaged("its panels are nested too deeply");
    const Reader in(data);
    if (p.guid == panels::kRow || p.guid == panels::kColumn) splitter(p, in, depth + 1);
    else if (p.guid == panels::kTabs) tabs(p, in, depth + 1);
    else if (p.guid == panels::kPlaylistTabs) {
        Reader r = in;
        Panel c;
        c.guid = r.guid();
        contents(c, r.sized(), depth + 1);
        if (!c.guid.none()) p.children.push_back(std::move(c));
    } else try { // one panel that is not understood is no reason to give up the others
        if (p.guid == panels::kDetails) details(p, in);
        else if (p.guid == panels::kButtons) p.buttons = buttons(in);
        else if (p.guid == panels::kFilter) { Reader r = in; r.version(1); p.text = r.text(); }
    } catch (const Damaged&) {
        p.text.clear();
        p.settingsRead = false;
    }
}
void layout(File& f, Reader in) {
    in.version(0);
    const uint32_t active = in.u32(), n = in.count(24);
    std::vector<Preset> all;
    for (uint32_t i = 0; i < n; ++i) { // where the window was comes after them
        Preset p;
        p.panel.guid = in.guid();
        p.name = in.text();
        contents(p.panel, in.sized(), 0);
        all.push_back(std::move(p));
    }
    f.presets = std::move(all);
    f.active = active < n ? active : 0;
}
void toolbars(File& f, Reader in) {
    in.version(0);
    std::vector<Toolbar> all;
    for (uint32_t n = in.count(25); n--;) {
        Toolbar t;
        t.guid = in.guid();
        t.width = scaled(in.u32(), 96);
        t.newRow = in.yes();
        const auto settings = in.sized();
        if (t.guid == panels::kButtons && !settings.empty()) try { t.buttons = buttons(Reader(settings)); } catch (const Damaged&) { t.settingsRead = false; }
        all.push_back(std::move(t));
    }
    f.toolbars = std::move(all);
}

// Playlist view

void columns(File& f, Reader in) {
    std::vector<Column> all;
    list(in, [&](const Item& one) {
        Column c;
        uint32_t width = 100, dpi = 96;
        items(one.data, [&](const Item& i) {
            switch (i.id) {
            case 0: c.name = i.text(); break;
            case 1: c.pattern = i.text(); break;
            case 2: c.sort = i.text(); break;
            case 3: c.ownSort = i.yes(); break;
            case 4: c.style = i.text(); break;
            case 5: c.ownStyle = i.yes(); break;
            case 6: width = i.number(); break;
            case 7: c.side = third(i.number()); break;
            case 8: c.lists = lists(i.number()); break;
            case 9: c.playlists = i.text(); break;
            case 11: c.shown = i.yes(); break;
            case 13: dpi = i.number(); break;
            case 14: c.pinned = i.yes(); break;
            default: break;
            }
        });
        c.width = scaled(width, dpi);
        all.push_back(std::move(c));
    });
    f.columns = std::move(all);
}
void groups(File& f, Reader in) {
    std::optional<std::vector<Group>> all;
    bool on = true;
    items(in, [&](const Item& part) {
        if (part.id == 1) on = part.yes();
        if (part.id != 0) return;
        all.emplace();
        Reader r(part.data);
        list(r, [&](const Item& one) {
            Group g;
            items(one.data, [&](const Item& i) {
                if (i.id == 0) g.pattern = i.text();
                if (i.id == 1) g.lists = lists(i.number());
            });
            all->push_back(std::move(g));
        });
    });
    f.groups = std::move(all);
    f.grouping = on;
}
void view(File& f, Reader in) {
    std::string variables, style;
    bool used = true;
    items(in, [&](const Item& i) {
        if (i.id == 0) variables = i.text();
        if (i.id == 1) style = i.text();
        if (i.id == 3) f.fit = i.yes();
        if (i.id == 6) used = i.yes();
    });
    f.variables = used ? variables : "";
    f.style = style;
}
void viewLook(File& f, Reader in) {
    bool on = true; // files of older versions do not say, and show it
    uint32_t width = 100;
    items(in, [&](const Item& i) {
        if (i.id == 15) on = i.yes();
        if (i.id == 18) width = i.number();
    });
    f.artwork = on;
    f.artworkWidth = scaled(width, 96);
}
void fields(File& f, Reader in) {
    std::vector<Field> all;
    for (uint32_t n = in.count(4); n--;) {
        Field field;
        items(in.sized(), [&](const Item& i) {
            if (i.id == 1) field.name = i.text();
            if (i.id == 2) field.pattern = i.text();
        });
        all.push_back(std::move(field));
    }
    f.fields = std::move(all);
}

// Texts, colours, fonts

void texts(File& f, Reader in) {
    std::optional<std::string> title, status;
    items(in, [&](const Item& i) {
        if (i.id == 0) title = i.text();
        if (i.id == 1) status = i.text();
    });
    f.windowTitle = title;
    f.statusText = status;
}
Colours colour(const Item& one, bool general) {
    Colours c;
    items(one.data, [&](const Item& i) {
        if (i.id == 0) { Reader r(i.data); c.of = r.guid(); }
        if (i.id == 1) c.scheme = i.number();
        if (i.id == 2) c.background = i.colour();
        if (i.id == 3) c.selection = i.colour();
        if (i.id == 5) c.text = i.colour();
    });
    if (general) c.of = {};
    return c;
}
void colours(File& f, Reader in) {
    std::vector<Colours> all[2]; // light, dark
    uint32_t mode = 0;
    items(in, [&](const Item& part) {
        if (part.id == 4) mode = part.number();
        if (part.id > 3) return;
        auto& into = all[part.id / 2];
        if (part.id % 2 == 0) into.insert(into.begin(), colour(part, true));
        else { Reader r(part.data); list(r, [&](const Item& one) { into.push_back(colour(one, false)); }); }
    });
    f.mode = mode;
    f.light = std::move(all[0]);
    f.dark = std::move(all[1]);
}
std::string fromUtf16(std::span<const uint8_t> b) {
    std::string out;
    const auto unit = [&](size_t i) { return uint32_t(b[i]) | uint32_t(b[i + 1]) << 8; };
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
        uint32_t c = unit(i);
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < b.size() && unit(i + 2) >= 0xDC00 && unit(i + 2) < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (unit(i + 2) - 0xDC00); i += 2; }
        else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        const auto more = [&](int shift) { out += char(0x80 | (c >> shift & 0x3F)); };
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | c >> 6); more(0); }
        else if (c < 0x10000) { out += char(0xE0 | c >> 12); more(6); more(0); }
        else { out += char(0xF0 | c >> 18); more(12); more(6); more(0); }
    }
    return out;
}
Font font(const Item& one) {
    Font f;
    items(one.data, [&](const Item& i) {
        if (i.id == 0) { Reader r(i.data); f.of = r.guid(); }
        if (i.id == 1) f.kind = i.number();
        if (i.id == 2 && i.data.size() >= 92) {
            Reader r(i.data);
            const int height = int32_t(r.u32());
            r.take(12);
            f.weight = std::clamp(int(int32_t(r.u32())), 0, 1000);
            f.italic = r.yes();
            r.take(7);
            if (f.family.empty()) f.family = fromUtf16(r.take(64));
            if (!f.points && height < 0 && height > -1000) f.points = -height * 72.0 / 96;
        }
        if (i.id == 3 && i.number() <= 5000) f.points = i.number() / 10.0;
        if (i.id == 6 && !i.data.empty()) f.family = i.text();
    });
    return f;
}
void fonts(File& f, Reader in) {
    std::vector<Font> all(2);
    items(in, [&](const Item& part) {
        if (part.id < 2) { all[part.id] = font(part); all[part.id].of = {}; }
        if (part.id == 2) { Reader r(part.data); list(r, [&](const Item& one) { all.push_back(font(one)); }); }
    });
    f.fonts = std::move(all);
}

struct Part { Guid guid; const char* name; void (*read)(File&, Reader); };
const std::vector<Part>& known() {
    static const std::vector<Part> all = {
        {Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8"), "layout", layout},
        {Guid::of("78AA8894-4B2C-477D-B233-E7A7A7663D24"), "status bar", [](File& f, Reader in) { items(in, [&](const Item& i) { if (i.id == 0) f.statusBar = i.yes(); }); }},
        {Guid::of("2F802663-0BD1-4D3D-AE7E-0663007A9C2B"), "toolbars", toolbars},
        {Guid::of("2415AAE7-7F5E-4AD8-94E2-1E730A2139EF"), "columns", columns},
        {Guid::of("A89F68C6-B40A-4200-BA2A-68999F704FFD"), "groups", groups},
        {Guid::of("190F4811-899A-4366-A181-FF5161FC1C77"), "scripts of the playlist view", view},
        {Guid::of("1D5291B1-392D-4469-B905-91202B80EB7B"), "look of the playlist view", viewLook},
        {Guid::of("9AF6A28B-3EFF-4D1A-AD81-FA1759F1D66C"), "window title and status bar text", texts},
        {Guid::of("4C440D22-CDD6-41CD-899E-782A3526AF14"), "fields of the filters", fields},
        {Guid::of("165946E7-6165-4680-A08E-84B5768458E8"), "colours", colours},
        {Guid::of("A806A9CD-4117-43DA-805E-FE4EB348C90C"), "fonts", fonts}};
    return all;
}
} // namespace

Guid Guid::of(const char* text) {
    std::array<uint8_t, 16> read{}; // in the order they are written
    size_t digits = 0;
    for (; *text && digits < 32; ++text) {
        const char c = *text;
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) continue;
        read[digits / 2] = uint8_t(read[digits / 2] << 4 | v);
        ++digits;
    }
    Guid g;
    constexpr size_t order[] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    for (size_t i = 0; i < 16; ++i) g.bytes[i] = read[order[i]];
    return g;
}
std::string Guid::text() const {
    const auto& b = bytes;
    char s[40];
    std::snprintf(s, sizeof s, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10],
                  b[11], b[12], b[13], b[14], b[15]);
    return s;
}
std::string File::nameOf(const Guid& panel) const {
    for (auto& p : needed) if (p.guid == panel && !p.name.empty()) return p.name;
    return panel.text();
}

File read(std::span<const uint8_t> data) {
    File f;
    std::vector<std::pair<Guid, std::span<const uint8_t>>> sets;
    try {
        Reader in(data);
        if (in.left() < 16 || in.guid() != kFile) throw std::runtime_error("This is not a layout file of Columns UI.");
        f.version = in.u32();
        if (f.version > kNewest) throw std::runtime_error("This file is from a newer version of Columns UI than this program knows.");
        if (f.version >= 1) f.forOneself = in.u32() == 1;
        for (uint32_t n = in.count(20); n--;) {
            const Guid g = in.guid();
            f.needed.push_back({g, in.text()});
        }
        for (uint32_t n = in.count(28); n--;) {
            const Guid g = in.guid();
            f.parts.push_back({g, in.text()});
            in.take(size_t(in.count(4)) * 4);
            sets.push_back({g, in.sized()});
        }
    } catch (const Damaged&) { throw std::runtime_error("This file is damaged or incomplete."); }

    size_t good = 0;
    static const Guid kOldFonts = Guid::of("0A297BE7-DE43-49DA-8D8E-C8D888CF1014"); // of old versions, beside the new ones
    for (auto& p : f.parts) if (p.guid != kOldFonts && std::ranges::find(known(), p.guid, &Part::guid) == known().end()) f.unknown.push_back(p);
    for (auto& [guid, set] : sets)
        for (auto& part : known()) {
            if (part.guid != guid) continue;
            try { part.read(f, Reader(set)); ++good; }
            catch (const Damaged& e) { f.damaged.push_back(std::string(part.name) + ": " + e.what()); }
        }
    if (!good) throw std::runtime_error(f.damaged.empty() ? "There is nothing in this file that this program knows." : "This file is damaged: nothing in it could be read.");
    return f;
}

} // namespace lv::fcl
