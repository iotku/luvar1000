// Where the preferences of components are in the player's tree of them.
#include "host.h"

#include <algorithm>

// Below which of the player's own branches something is
template <size_t N> static std::vector<std::string> below(const std::pair<const GUID*, std::vector<std::string>> (&known)[N], const GUID& parent, const char* otherwise) {
    for (auto& [guid, place] : known) if (*guid == parent) return place;
    return {otherwise};
}

std::vector<std::string> placeAmong(const std::vector<PlacedPage>& pages, size_t which) {
    using P = preferences_page;
    static const std::pair<const GUID*, std::vector<std::string>> kPages[] = {
        {&P::guid_root, {}}, {&P::guid_tools, {"Tools"}}, {&P::guid_media_library, {"Media Library"}}, {&P::guid_display, {"Display"}},
        {&P::guid_playback, {"Playback"}}, {&P::guid_input, {"Playback", "Decoding"}}, {&P::guid_dsp, {"Playback", "DSP Manager"}},
        {&P::guid_output, {"Playback", "Output"}}, {&P::guid_visualisations, {"Display", "Visualisations"}}, {&P::guid_components, {"Components"}},
        {&P::guid_keyboard_shortcuts, {"Keyboard Shortcuts"}}, {&P::guid_advanced, {"Advanced"}}};
    std::vector<std::string> own = {pages[which].name};
    GUID up = pages[which].parent;
    for (size_t depth = 0; depth < pages.size(); ++depth) { // it may be below others of the component
        const auto parent = std::find_if(pages.begin(), pages.end(), [&](auto& p) { return p.id == up; });
        if (parent == pages.end()) break;
        own.insert(own.begin(), parent->name);
        up = parent->parent;
    }
    auto out = below(kPages, up, "Tools");
    out.insert(out.end(), own.begin(), own.end());
    return out;
}

std::vector<std::string> placeOfAdvanced(const std::vector<advconfig_entry::ptr>& all) { // named after its own branch, or else after an entry in one of the player's
    using A = advconfig_branch;
    static const std::pair<const GUID*, std::vector<std::string>> kAdvanced[] = {
        {&A::guid_root, {"Advanced"}}, {&A::guid_branch_tools, {"Advanced", "Tools"}}, {&A::guid_branch_playback, {"Advanced", "Playback"}},
        {&A::guid_branch_decoding, {"Advanced", "Decoding"}}, {&A::guid_branch_display, {"Advanced", "Display"}}, {&A::guid_branch_tagging, {"Advanced", "Tagging"}}};
    std::vector<std::string> out = {"Advanced"};
    std::pair<bool, std::string> best = {true, ""};
    for (auto& a : all) {
        const GUID up = a->get_parent();
        if (std::any_of(all.begin(), all.end(), [&](auto& b) { return b->get_guid() == up; })) continue;
        pfc::string8 name;
        a->get_name(name);
        service_ptr_t<advconfig_branch> branch;
        const std::pair<bool, std::string> one = {!a->service_query_t(branch), name.get_ptr()};
        if (out.size() > 1 && best <= one) continue;
        best = one;
        out = below(kAdvanced, up, "Advanced");
        out.push_back(one.second);
    }
    return out;
}
