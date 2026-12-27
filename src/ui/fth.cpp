#include "fth.h"
#include "columns/reader.h"

namespace lv::fth {

namespace {
using fcl::Damaged;
using fcl::Reader;

constexpr int kDeepest = 64; // elements in elements. Each splitter has only two parts, so there are many

const Guid kFile = Guid::of("ADA0BA98-36D4-4A16-8E14-415F73B4CB21"), kTree = Guid::of("6872CAFD-F704-4A1F-9223-B1249C4EE2F5"), kNames = Guid::of("9CF8150D-F2E6-420C-85EE-13256771D0DD");

int scaled(uint32_t value, uint32_t dpi) { return int(std::clamp(double(int32_t(value)) * 96 / (dpi >= 48 && dpi <= 960 ? dpi : 96), 0.0, 32767.0)); }

std::vector<Toolbar> toolbarList(Reader in) {
    std::vector<Toolbar> all;
    in.u32();
    for (uint32_t n = in.count(28); n--;) {
        Toolbar bar{in.guid(), {}};
        in.u32(); // its width
        in.u32(); // not known; 0 but for the first one of a toolbar header, where it is 1
        Reader its(in.sized());
        if (bar.guid == bars::kButtons && its.left()) {
            const uint32_t k = its.u32();
            if (its.left() == size_t(k) * 36) // else they are of a kind that is not known
                for (uint32_t i = 0; i < k; ++i) { its.guid(); its.u32(); bar.buttons.push_back(its.guid()); }
            bar.others = bar.buttons.empty();
        }
        all.push_back(std::move(bar));
    }
    return all;
}

void contents(Element& e, std::span<const uint8_t> data, int depth);

Element element(const Guid& guid, std::span<const uint8_t> data, int depth) {
    Element e;
    e.guid = guid;
    if (depth > kDeepest) throw Damaged("its elements are nested too deeply");
    try { contents(e, data, depth); }
    catch (const Damaged&) { // the others may be good
        e = {};
        e.guid = guid;
        e.settingsRead = false;
    }
    return e;
}
void contents(Element& e, std::span<const uint8_t> data, int depth) {
    if (data.empty()) return; // as it is at first
    Reader in(data);
    if (e.guid == elements::kRow || e.guid == elements::kColumn) {
        const Guid first = in.guid(), second = in.guid();
        const uint32_t one = in.u32(), two = in.u32(), share = in.u32();
        const auto its = in.take(one), others = in.take(two);
        if (share > 10000) throw Damaged("a share is too large");
        e.share = share / 10000.0;
        if (in.left() >= 12) {
            const uint32_t dpi = in.u32();
            for (int& size : e.locked) if (const uint32_t n = in.u32(); n != UINT32_MAX) size = scaled(n, dpi);
        }
        e.children = {element(first, its, depth + 1), element(second, others, depth + 1)};
    } else if (e.guid == elements::kTabs) {
        const uint32_t n = in.count(24), active = in.u32();
        for (uint32_t i = 0; i < n; ++i) {
            const Guid guid = in.guid();
            std::string title = in.text();
            e.children.push_back(element(guid, in.sized(), depth + 1));
            e.children.back().title = std::move(title);
        }
        if (active < n) e.active = int(active);
    } else if (e.guid == elements::kHeader) {
        const auto its = in.sized();
        const Guid guid = in.guid();
        e.children = {element(guid, in.sized(), depth + 1)};
        try { e.toolbars = toolbarList(Reader(its)); } catch (const Damaged&) { e.settingsRead = false; } // the element below them is there all the same
    } else if (e.guid == elements::kPlaylistTabs) {
        const Guid guid = in.guid();
        e.children = {element(guid, in.take(in.left()), depth + 1)};
    } else if (e.guid == elements::kPlaylistView) {
        const uint32_t n = in.count(36);
        in.u32();
        for (uint32_t i = 0; i < n; ++i) {
            Column c;
            c.guid = in.guid();
            c.name = in.text();
            c.pattern = in.text();
            const uint32_t width = in.u32();
            c.width = scaled(width, in.u32());
            c.side = in.u32();
            e.columns.push_back(std::move(c));
        }
        const auto rest = in.take(in.left());
        e.ungrouped = rest.size() >= 12 && std::ranges::all_of(rest, [](uint8_t b) { return !b; });
    } else if (e.guid == elements::kArtwork && data.size() == 20) {
        in.u32(); // not known
        e.picture = in.guid();
    } else if (e.guid == elements::kAlbumList) {
        in.u32(); // not known
        e.view = in.text();
    } else if (e.guid == elements::kSpectrum && data.size() == 4) e.bars = in.u32();
    else e.settings.assign(data.begin(), data.end());
}

void layout(File& f, Reader in) {
    for (uint32_t n = in.count(20); n--;) {
        const Guid part = in.guid();
        Reader its(in.sized());
        if (part == kTree) {
            const Guid outermost = its.guid();
            f.layout = element(outermost, its.take(its.left()), 0);
        } else if (part == kNames)
            for (uint32_t k = its.count(20); k--;) {
                const Guid g = its.guid();
                f.names.push_back({g, its.text()});
            }
    }
}
void statusBar(File& f, Reader in) { in.u32(); in.u32(); f.statusText = in.text(); }
void toolbars(File& f, Reader in) { f.toolbars = toolbarList(in); }
void colourList(File& f, Reader in) {
    for (uint32_t n = in.count(20); n--;) {
        const Guid of = in.guid();
        const auto c = in.take(4);
        f.colours.push_back({of, uint32_t(c[0]) << 16 | uint32_t(c[1]) << 8 | c[2], c[3] == 0});
    }
}
void fontList(File& f, Reader in) {
    for (uint32_t n = in.count(30); n--;) {
        Font one;
        one.of = in.guid();
        one.points = in.u32() * 72 / 480.0; // it is in pixels of a screen with 480 DPI
        one.weight = int(std::min(in.u32(), 1000u));
        one.italic = in.yes();
        in.take(1); // the character set
        one.family = in.text();
        f.fonts.push_back(std::move(one));
    }
}

struct Part { Guid guid; const char* name; void (*read)(File&, Reader); };
const std::vector<Part>& known() {
    static const std::vector<Part> all = {{Guid::of("16691D51-440B-4E55-A459-F1AFA3EBF343"), "layout", layout},
                                          {Guid::of("3670C62D-2CC8-4762-97A0-2440ABE8518D"), "status bar", statusBar},
                                          {Guid::of("4F958346-B4D5-484C-AACA-2EB6FE004A49"), "toolbars", toolbars},
                                          {Guid::of("779E8557-2F11-4099-A04D-527D1B61742A"), "fonts", fontList},
                                          {Guid::of("598CEE8C-8A8D-488D-AA95-CA5BDA02622D"), "colours", colourList}};
    return all;
}
} // namespace

std::string File::nameOf(const Guid& element) const {
    for (auto& n : names) if (n.guid == element && !n.name.empty()) return n.name;
    return element.text();
}

File read(std::span<const uint8_t> data) {
    std::vector<std::pair<Guid, std::span<const uint8_t>>> parts;
    try {
        Reader in(data);
        if (in.left() < 16 || in.guid() != kFile) throw std::runtime_error("This is not a theme file of the Default User Interface.");
        for (uint32_t n = in.count(36); n--;) {
            const Guid g = in.guid();
            const uint32_t size = in.u32();
            in.guid();
            parts.emplace_back(g, in.take(size));
        }
    } catch (const Damaged&) { throw std::runtime_error("This file is damaged or incomplete."); }

    File f;
    size_t good = 0;
    for (auto& [guid, bytes] : parts) {
        const auto part = std::ranges::find(known(), guid, &Part::guid);
        if (part == known().end()) { f.unknown.push_back(guid.text()); continue; }
        try { part->read(f, Reader(bytes)); ++good; }
        catch (const Damaged& e) { f.damaged.push_back(std::string(part->name) + ": " + e.what()); }
    }
    if (!good) throw std::runtime_error(f.damaged.empty() ? "There is nothing in this file that this program knows." : "This file is damaged: nothing in it could be read.");
    return f;
}

} // namespace lv::fth
