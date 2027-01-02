// Reads layout files of Columns UI (.fcl). Written from the notes in docs/fcl-format.md.
//
// Everything in such a file is checked before it is used: it may be damaged, or come from anywhere.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lv::fcl {

using Bytes = std::vector<uint8_t>;

struct Guid {
    std::array<uint8_t, 16> bytes{}; // as in the file
    static Guid of(const char* text); // "9FAADFF3-E51A-4A8B-B4A3-D209A36AB301"
    std::string text() const;
    bool none() const { return *this == Guid{}; }
    bool operator==(const Guid&) const = default;
};

namespace panels {
inline const Guid kRow = Guid::of("8FA0BC24-882A-4FFF-8A3B-215EA7FBD07F"), kColumn = Guid::of("77653A44-66D1-49E0-9A7A-1C71898C0441"),
    kTabs = Guid::of("5CB67C98-B77F-4926-A79F-49D9B21B9705"), kPlaylistTabs = Guid::of("ABB72D0D-DBF0-4BBA-8C68-3357EBE07A4D"),
    kPlaylistView = Guid::of("FB059406-5F14-4BD0-8A11-4242854CBBA5"), kSwitcher = Guid::of("C2CF9425-0540-4579-AB3F-13E217663D9B"),
    kFilter = Guid::of("FB059406-DDDD-4BD0-8A11-4242854CBBA5"), kArtwork = Guid::of("DEEAD6EC-F0B9-4919-B16D-280AEDDE7343"),
    kDetails = Guid::of("59B4F428-26A5-4A51-89E5-3945D327B4CB"), kProperties = Guid::of("8F6069CD-2E36-4EAD-B171-93F3DFF0073A"),
    kSpectrum = Guid::of("D947777C-94C7-409A-B02C-9B0EB9E374FA"), kAlbumList = Guid::of("606E9CDD-45EE-4C3B-9FD5-49381CEBE8AE"),
    // Toolbars. The spectrum is one, too
    kMenu = Guid::of("76E6DB50-0DE3-4F30-A7E4-93FD628B1401"), kButtons = Guid::of("D8E65660-64ED-42E7-850B-31D828C25294"),
    kOrder = Guid::of("ABA09E7E-9C95-443E-BDFC-049D66B324A0"), kSeekbar = Guid::of("678FE380-ABBB-4C72-A0B3-72E769671125"),
    kVolume = Guid::of("B3259290-CB68-4D37-B0F1-8094862A9524"), kFilterSearch = Guid::of("6E3B8B17-AEBD-40D2-A10F-9D3ACF74F091"),
    kOutput = Guid::of("C25E4FE6-B9A0-48C3-A4C0-443D69DAD36D"),
    kColumnsPlaylist = Guid::of("F20BED8F-225B-46C3-9FC7-454CEDB6CDAD"); // of old versions
}

struct Panel {
    Guid guid; // none: empty
    // What the splitter or the tabs around it say
    std::string title; // empty: the panel's own name
    bool caption = false, captionBeside = false, locked = false, hidden = false, hidesItself = false;
    int size = 0; // in pixels at 96 DPI
    // What is in it
    std::vector<Panel> children;
    int active = -1; // the tab
    std::string text; // the script of item details, or the field of a filter
    int across = 0, down = 0; // how item details are aligned: 0 left or top, 1 centre, 2 right or bottom
    bool wraps = false;
    bool settingsRead = true; // false: they are damaged or of a newer version
    std::vector<Guid> buttons{}; // commands of a toolbar with buttons. None: a separator
};
struct Preset { std::string name; Panel panel; };
struct Toolbar { Guid guid; int width; bool newRow; std::vector<Guid> buttons{}; bool settingsRead = true; };
enum class Lists { All, Only, Except }; // the playlists something is for
struct Column {
    std::string name, pattern, sort, style;
    bool ownSort = false, ownStyle = false, shown = true, pinned = false;
    int width = 100, side = 0; // at 96 DPI; 0 left, 1 centre, 2 right
    Lists lists = Lists::All;
    std::string playlists; // their names
};
struct Group { std::string pattern; Lists lists = Lists::All; };
struct Field { std::string name, pattern; };
struct Colours {
    Guid of; // none: the general ones
    uint32_t scheme = 0; // 3: the colours below
    std::optional<uint32_t> text, background, selection; // 0xRRGGBB
};
struct Font {
    Guid of;
    uint32_t kind = 0; // 2: the font below
    std::string family;
    double points = 0;
    int weight = 400;
    bool italic = false;
};

struct File {
    uint32_t version = 0;
    bool forOneself = false;
    struct Named { Guid guid; std::string name; };
    std::vector<Named> needed;  // panels
    std::vector<Named> parts;   // all in the file
    std::vector<Named> unknown; // of these, those that this does not read
    std::vector<std::string> damaged; // names of parts that could not be read, and why

    std::vector<Preset> presets;
    size_t active = 0;
    std::optional<bool> statusBar;
    std::optional<std::vector<Toolbar>> toolbars;
    std::optional<std::vector<Column>> columns;
    std::optional<std::vector<Group>> groups;
    bool grouping = true;
    std::optional<bool> fit; // whether the columns share the width
    std::optional<bool> artwork; // beside the groups
    int artworkWidth = 0;
    std::string variables, style; // scripts
    std::optional<std::string> windowTitle, statusText;
    std::vector<Field> fields;
    std::optional<uint32_t> mode; // 0 light, 1 dark, 2 the system's
    std::vector<Colours> light, dark; // the general ones first
    std::vector<Font> fonts;          // those of lists first, then labels
    std::string nameOf(const Guid& panel) const; // or its GUID
};

File read(std::span<const uint8_t> data); // throws std::runtime_error if this is no such file, or it is cut off

} // namespace lv::fcl
