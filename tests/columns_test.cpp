// The second interface, and reading layouts for it. Without a screen.
#include "check.h"
#include "fcl_writer.h"

#include <algorithm>
#include <random>
#include <stdexcept>

using namespace lv;
using namespace fclwriter;

static std::string refusal(std::span<const uint8_t> b) { try { fcl::read(b); return ""; } catch (const std::runtime_error& e) { return e.what(); } }

static void reading() {
    using namespace fcl::panels;
    CHECK(kRow.text() == "8FA0BC24-882A-4FFF-8A3B-215EA7FBD07F" && kRow.bytes[0] == 0x24 && kRow.bytes[8] == 0x8A);
    const fcl::File f = fcl::read(everything());
    CHECK(f.version == 2 && !f.forOneself && f.damaged.empty() && f.parts.size() == 12 && f.nameOf(kStranger) == "Lyrics of a stranger" && f.nameOf(kTabs) == kTabs.text());
    CHECK(f.presets.size() == 3 && f.presets[0].name == "Main" && f.presets[2].panel.guid.none() && f.active == 0);
    const auto& main = f.presets[0].panel;
    CHECK(main.guid == kRow && main.children.size() == 2 && main.children[0].size == 300);
    const auto& left = main.children[0].children;
    CHECK(left.size() == 3 && left[0].guid == kSwitcher && left[0].title == "Lists" && left[0].caption && left[1].locked && !left[1].hidden && !left[2].caption);
    CHECK(left[2].text.starts_with("$set_font") && left[2].across == 1 && left[2].down == 2 && left[2].wraps);
    const auto& right = main.children[1].children;
    CHECK(right[0].children[1].text == "Artist" && right[1].children.size() == 1 && right[1].children[0].guid == kPlaylistView && right[2].guid == kStranger && right[2].hidden);
    CHECK(f.presets[1].panel.active == 1 && f.presets[1].panel.children[1].title == "Bars");
    CHECK(f.toolbars->size() == 4 && (*f.toolbars)[2].newRow && !(*f.toolbars)[1].newRow && f.statusBar == true);
    CHECK(f.columns->size() == 4 && (*f.columns)[0].side == 2 && (*f.columns)[1].width == 300 && (*f.columns)[1].ownStyle && !(*f.columns)[2].shown);
    CHECK(f.groups->size() == 2 && (*f.groups)[1].pattern == "[%date% - ]%album%" && f.grouping && f.artwork == true && f.artworkWidth == 180);
    CHECK(f.windowTitle == "%title% - %artist%" && f.statusText == "%codec%" && f.fields.size() == 2 && f.fields[1].pattern == "Album Artist;Artist");
    CHECK(f.mode == 1u && f.dark[0].background == 0x001020u && f.dark[0].text == 0xC0D0E0u && f.light[0].selection == 0x0000FFu);
    CHECK(f.fonts.size() == 3 && f.fonts[2].family == "DejaVu Serif" && f.fonts[2].points == 11.5 && f.fonts[2].weight == 700);

    // Older ones: no sizes for other screens, and no mode
    const Guid layout = Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8");
    const auto preset = [&](const Guid& guid, const Bytes& settings) { return Out().u32(0).u32(7).u32(1).guid(guid).text("One").sized(settings).b; };
    const auto old = fcl::read(file({{layout, "Layout", preset(kColumn, splitter({{kArtwork, {}, 120}}, false))}}, {}, 0));
    CHECK(old.version == 0 && old.active == 0 && old.presets[0].panel.children[0].size == 120 && !old.columns && !old.mode);
    CHECK(fcl::read(file({{layout, "", preset(kColumn, splitter({{kArtwork, {}, 300, true, false, false, "", 144}}))}})).presets[0].panel.children[0].size == 200);
}

static void refusing() {
    const Bytes good = everything();
    CHECK(refusal({}) == "This is not a layout file of Columns UI." && refusal(Bytes(100, 'x')) == refusal({}));
    CHECK(refusal(file({})).starts_with("There is nothing") && refusal(file({}, {}, 3)).find("newer") != std::string::npos);
    for (size_t n = 0; n < good.size(); ++n) CHECK(!refusal(Bytes(good.begin(), good.begin() + long(n))).empty()); // cut off anywhere

    // Each part cut off anywhere, in a file that is whole otherwise: the others are still read
    const Guid layout = Guid::of("2CF00365-F2D7-4E78-9FCA-C1D56E2707D8"), texts = Guid::of("9AF6A28B-3EFF-4D1A-AD81-FA1759F1D66C");
    for (const char* part : {"2CF00365-F2D7-4E78-9FCA-C1D56E2707D8", "78AA8894-4B2C-477D-B233-E7A7A7663D24", "2F802663-0BD1-4D3D-AE7E-0663007A9C2B", "2415AAE7-7F5E-4AD8-94E2-1E730A2139EF", "A89F68C6-B40A-4200-BA2A-68999F704FFD",
                             "4C440D22-CDD6-41CD-899E-782A3526AF14", "165946E7-6165-4680-A08E-84B5768458E8", "A806A9CD-4117-43DA-805E-FE4EB348C90C"}) {
        // Finds its bytes in the good file: GUID, name, panels, size
        const Guid g = Guid::of(part);
        const auto at = std::search(good.begin(), good.end(), g.bytes.begin(), g.bytes.end());
        CHECK(at != good.end());
        const auto number = [&](size_t i) { uint32_t n = 0; for (size_t k = 4; k--;) n = n << 8 | *(at + long(i + k)); return size_t(n); };
        size_t from = 16 + 4 + number(16);
        from += 4 + 4 * number(from);
        const Bytes whole(at + long(from) + 4, at + long(from + 4 + number(from)));
        size_t bad = 0;
        for (size_t n = 0; n < whole.size(); ++n) {
            const fcl::File f = fcl::read(file({{g, "", Bytes(whole.begin(), whole.begin() + long(n))}, {texts, "", Out().item(0, "x").b}}));
            CHECK(f.windowTitle == "x");
            bad += f.damaged.size();
        }
        CHECK(bad > whole.size() / 2);
        CHECK(fcl::read(file({{g, "", whole}})).damaged.empty());
    }

    // Numbers that promise more than there is, and panels in panels without end
    CHECK(!refusal(file({{layout, "", Out().u32(0).u32(0).u32(0xFFFFFFFF).b}})).empty());
    CHECK(!refusal(file({{layout, "", Out().u32(9).b}})).empty());
    Bytes deep;
    for (int i = 0; i < 40; ++i) deep = splitter({{fcl::panels::kRow, deep}});
    CHECK(!refusal(file({{layout, "", Out().u32(0).u32(0).u32(1).guid(fcl::panels::kRow).text("").sized(deep).b}})).empty());

    // Whatever is changed in it, it is read or refused
    std::mt19937 random(1);
    for (int i = 0; i < 20000; ++i) {
        Bytes b = good;
        for (int n = 1 + int(random() % 4); n--;) b[random() % b.size()] = random() % 3 ? uint8_t(random()) : random() % 2 ? 0xFF : 0;
        refusal(b);
    }
}

int main(int argc, char** argv) {
    const std::string t = argc > 1 ? argv[1] : "";
    if (t == "reading") reading();
    else if (t == "refusing") refusing();
    else return 2;
}
