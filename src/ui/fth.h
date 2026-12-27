// Reads themes of the original's Default User Interface (.fth). Written from the notes in docs/fth-format.md.
//
// Everything in such a file is checked before it is used: it may be damaged, or come from anywhere.
#pragma once
#include "columns/fcl.h"

namespace lv::fth {

using fcl::Bytes;
using fcl::Guid;

namespace elements {
inline const Guid kRow = Guid::of("6A6C6E86-3698-4FB7-BE37-647B885DB626"), kColumn = Guid::of("2E898E90-7868-4CE1-AB77-B48648F9330D"),
    kTabs = Guid::of("84758751-4EB0-4258-BF8C-4101D33A5499"), kPlaylistTabs = Guid::of("807F853B-ECBA-4756-8DC5-EDD2C41CB34C"),
    kHeader = Guid::of("2BFEBB3E-7424-4D08-9D87-9530B2DBB8D3"), // toolbars above one element
    kPlaylistView = Guid::of("B0C1C629-A9F9-4754-AC30-85E2CAB50727"), kArtwork = Guid::of("9D84E85C-6FBF-4FA2-898C-3B7112CFB8CA"),
    kAlbumList = Guid::of("510E4C96-9908-4E0E-8A3F-067E758DC8E8"), kConsole = Guid::of("5B652D25-CE44-4737-99BB-A3CF2AEB35CC"),
    kEqualizer = Guid::of("18412765-4342-41BD-9416-6DCA4F999333"), kSearch = Guid::of("C13D5322-DD6E-4C10-B076-5F42A8A6D97F"),
    kOscilloscope = Guid::of("5B6DBE39-18FB-4122-B7D1-12A2FE46B26E"), kPeakMeter = Guid::of("AABC24D4-5AA2-4BE4-B38A-E93719EA56A8"),
    kVuMeter = Guid::of("436CCE6F-DD3E-44E6-8B91-3977AA063E16"), kSpectrogram = Guid::of("709234F8-4114-48B6-82EA-1C7AF29592C7"),
    kSpectrum = Guid::of("A66E6BA8-CA39-441A-8596-331117FC79A7"), kProperties = Guid::of("25D8E843-5710-494B-991E-ED22C10EAB3F");
}

struct Column {
    Guid guid; // none: one of the user's own, with name and pattern
    std::string name, pattern;
    int width = 0; // at 96 DPI; 0: as it is at first
    uint32_t side = 0; // 0: as it is at first. What other numbers mean is not known
};
struct Toolbar { Guid guid; std::vector<Guid> buttons; bool others = false; }; // the latter two of kButtons. others: they could not be read
struct Element {
    Guid guid; // none: empty
    std::string title; // of its tab
    std::vector<Element> children; // two of a splitter, all of tabs, one of playlist tabs and of a toolbar header
    double share = 0.5; // of a splitter: that of the first part
    int locked[2] = {-1, -1}; // of a splitter: the size of a part that keeps it, at 96 DPI
    int active = 0; // of tabs
    std::vector<Column> columns; // of a playlist view
    bool ungrouped = false;      // of one: it has no groups. false: it may have some, which are not read
    std::vector<Toolbar> toolbars; // of a toolbar header
    Guid picture;                // that an artwork panel shows; none: as at first
    std::string view;            // of an album list; none: as at first
    uint32_t bars = 0;           // of a spectrum; 0: as at first
    Bytes settings;              // of an element that is not known here, as they are; and of others if only a part of them is
    bool settingsRead = true;    // false: they are damaged or of a newer version
};
struct Colour { Guid of; uint32_t rgb; bool own; }; // own: chosen by the user, not the system's
struct Font { Guid of; std::string family; double points; int weight; bool italic; };

namespace colours {
inline const Guid kText = Guid::of("5DD38BE7-FF8A-416F-882D-A48E318785B2"), kBackground = Guid::of("16FC40C1-1CBA-4385-933B-E9327F6E351F"),
    kHighlight = Guid::of("D2F98042-3E6A-423A-B866-6501FEA97593"), kSelection = Guid::of("EBE1A36B-7E0A-469A-8EC5-CF03129040B5");
}
namespace fonts {
inline const Guid kDefault = Guid::of("9EF02CEF-E58A-4F99-9FE3-85390BEDC5E0"), kTabs = Guid::of("65FFD7AC-71CE-495C-A599-485BBF7A047B"),
    kLists = Guid::of("A86198B3-B5D8-40CF-AC19-F9DA0CB5D424"), kPlaylists = Guid::of("D85B7B7E-BF83-41ED-88CE-019931943E2F");
}

namespace bars {
inline const Guid kMenu = Guid::of("07C074E0-126F-40C8-9DDE-E9F94C51F439"), kButtons = Guid::of("E9A13A10-B524-4FCA-95FE-188B6AF4FDE6"),
    kSpectrum = Guid::of("DF77F17C-F077-45BE-801C-673CFD08D1EB"), kVolume = Guid::of("74BC7B4D-9D86-407D-A2D9-7A7F58CC0D5F"),
    kSeekbar = Guid::of("77609C19-6445-49BB-BC99-97E3BDF20DBC"), kSearch = Guid::of("857CD487-0321-424D-B696-6807A4DEBF57"), kOrder = Guid::of("350740EC-578D-419C-A14E-479D43239BB7");
}
namespace pictures { // from the public SDK
inline const Guid kFront = Guid::of("F1E66F4E-FE09-4B94-91A3-67C23ED1445E"), kBack = Guid::of("CB552D19-86D5-434C-AC77-BB24ED567EE4"),
    kDisc = Guid::of("3DBA9F36-F928-4FA4-879C-D3404759587E"), kIcon = Guid::of("74CDF5B4-7053-4B3D-9A3C-5469F5826EEC"), kArtist = Guid::of("9A654042-ACD1-43F7-BFCF-D3EC0FFE40FA");
}

struct File {
    std::optional<Element> layout;
    struct Named { Guid guid; std::string name; };
    std::vector<Named> names; // of the elements in the layout
    std::optional<std::string> statusText;
    std::vector<Toolbar> toolbars; // in their order
    std::vector<Colour> colours;
    std::vector<Font> fonts;
    std::vector<std::string> unknown, damaged; // parts of the file; the latter with the reason
    std::string nameOf(const Guid& element) const; // or its GUID
};

File read(std::span<const uint8_t> data); // throws std::runtime_error if this is no such file, or it is cut off

} // namespace lv::fth
