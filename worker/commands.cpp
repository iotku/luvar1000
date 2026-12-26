// What components offer in the menu of tracks, and what they need of the player for that: menus to put it in, a say in
// the messages of windows, and tags that they can change.
#include "host.h"
#include "window.h"

#include <SDK/completion_notify.h>
#include <SDK/contextmenu.h>
#include <SDK/contextmenu_manager.h>
#include <SDK/file_info_filter.h>
#include <SDK/hasher_md5.h>
#include <SDK/message_loop.h>

#include <algorithm>
#include <map>
#include <memory>
#include <utility>

using namespace lv::bridge;

namespace {

struct Less { bool operator()(const GUID& a, const GUID& b) const { return memcmp(&a, &b, sizeof a) < 0; } };

// Older components name a menu by a path such as "Tools/Name". Newer ones have groups, which have a parent
class Groups : public contextmenu_group_manager {
    std::map<GUID, std::string, Less> paths_;

public:
    GUID path_to_group(const char* path) override {
        if (!path || !*path) return contextmenu_groups::root;
        const GUID id = hasher_md5::get()->process_single_guid(path, strlen(path));
        paths_[id] = path;
        return id;
    }
    void group_to_path(const GUID& group, pfc::string_base& out) override {
        out = "";
        for (auto& m : menu(group)) { if (!out.is_empty()) out += "/"; out += m.c_str(); }
    }
    std::vector<std::string> menu(GUID group) const { // the menus that it is in, from the outside
        static const std::pair<GUID, const char*> ours[] = {{contextmenu_groups::tagging, "Tagging"}, {contextmenu_groups::tagging_pictures, "Tagging"}, {contextmenu_groups::utilities, "Utilities"}, {contextmenu_groups::replaygain, "ReplayGain"},
                                                            {contextmenu_groups::fileoperations, "File Operations"}, {contextmenu_groups::convert, "Convert"}, {contextmenu_groups::playbackstatistics, "Playback Statistics"}};
        std::vector<std::string> out;
        for (int depth = 0; depth < kDeepestMenu; ++depth) {
            for (auto& [id, name] : ours) if (id == group) { out.insert(out.begin(), name); return out; }
            if (const auto at = paths_.find(group); at != paths_.end()) {
                std::vector<std::string> parts;
                for (size_t from = 0; from <= at->second.size();) {
                    const size_t end = std::min(at->second.find('/', from), at->second.size());
                    if (end > from) parts.push_back(at->second.substr(from, end - from));
                    from = end + 1;
                }
                out.insert(out.begin(), parts.begin(), parts.end());
                return out;
            }
            contextmenu_group::ptr found;
            for (auto g : contextmenu_group::enumerate()) if (g->get_guid() == group) { found = g; break; }
            if (found.is_empty()) return out; // the outermost menu
            if (contextmenu_group_popup::ptr popup; popup &= found) {
                pfc::string8 name;
                popup->get_display_string(name);
                out.insert(out.begin(), name.c_str());
            }
            group = found->get_parent();
        }
        return out;
    }
};
service_factory_single_t<Groups> g_groups;

struct Filter { message_filter* filter; UINT lowest, highest; };
std::vector<Filter> g_filters;
class Loop : public message_loop_v2 {
public:
    void add_message_filter(message_filter* f) override { add_message_filter_ex(f, 0, UINT_MAX); }
    void add_message_filter_ex(message_filter* f, t_uint32 lowest, t_uint32 highest) override { g_filters.push_back({f, lowest, highest}); }
    void remove_message_filter(message_filter* f) override { g_filters.erase(std::remove_if(g_filters.begin(), g_filters.end(), [&](auto& x) { return x.filter == f; }), g_filters.end()); }
    void add_idle_handler(idle_handler*) override {} // nothing waits for the worker to be idle
    void remove_idle_handler(idle_handler*) override {}
};
service_factory_single_t<Loop> g_loop;

Fields differences(const file_info& before, const file_info& after) {
    Fields out;
    const auto values = [](const file_info& f, size_t at) {
        std::vector<std::string> v;
        for (size_t i = 0; at != SIZE_MAX && i < f.meta_enum_value_count(at); ++i) v.push_back(f.meta_enum_value(at, i));
        return v;
    };
    for (size_t i = 0; i < after.meta_get_count(); ++i) {
        const char* name = after.meta_enum_name(i);
        const auto now = values(after, i);
        if (now != values(before, before.meta_find(name))) for (auto& v : now) out.emplace_back(name, v);
    }
    for (size_t i = 0; i < before.meta_get_count(); ++i) if (!after.meta_exists(before.meta_enum_name(i))) out.emplace_back(before.meta_enum_name(i), "");
    const auto gains = [](const file_info& f) {
        const replaygain_info g = f.get_replaygain();
        std::vector<std::pair<std::string, std::string>> all;
        for (auto& [name, format] : {std::pair{"replaygain_track_gain", &replaygain_info::format_track_gain}, {"replaygain_album_gain", &replaygain_info::format_album_gain},
                                     {"replaygain_track_peak", &replaygain_info::format_track_peak}, {"replaygain_album_peak", &replaygain_info::format_album_peak}}) {
            char text[replaygain_info::text_buffer_size];
            all.emplace_back(name, (g.*format)(text) ? text : "");
        }
        return all;
    };
    const auto had = gains(before), has = gains(after);
    for (size_t i = 0; i < has.size(); ++i) if (has[i] != had[i]) out.push_back(has[i]);
    return out;
}

} // namespace

std::vector<TrackCommand> Commands::list() const {
    std::vector<TrackCommand> out;
    for (auto& item : items) {
        const GUID parent = item->get_parent_();
        if (parent == pfc::guid_null) continue; // it is not to be seen
        const auto menu = g_groups.get_static_instance().menu(parent);
        for (unsigned i = 0, n = item->get_num_items(); i < n; ++i) {
            const auto state = item->get_enabled_state(i);
            if (state == contextmenu_item::FORCE_OFF) continue;
            pfc::string8 name, about;
            item->get_item_name(i, name);
            if (!item->get_item_description(i, about)) about = "";
            out.push_back({idOf(item->get_item_guid(i)), name.c_str(), about.c_str(), menu, state == contextmenu_item::DEFAULT_ON});
        }
    }
    return out;
}

void Commands::run(const std::string& id, metadb_handle_list_cref tracks) const {
    for (auto& item : items)
        for (unsigned i = 0, n = item->get_num_items(); i < n; ++i) {
            if (idOf(item->get_item_guid(i)) != id) continue;
            const GUID& from = contextmenu_item::caller_active_playlist_selection;
            const std::unique_ptr<contextmenu_item_node_root> node(item->instantiate_item(i, tracks, from));
            pfc::string8 name;
            unsigned flags = 0;
            if (!node || !node->get_display_data(name, flags, tracks, from) || (flags & contextmenu_item_node::FLAG_DISABLED)) throw exception_io_data("the component does not offer this for these tracks");
            if (node->get_type() != contextmenu_item_node::type_command) throw exception_io_data("this is a menu that the component makes itself, which does not work here");
            return node->execute(tracks, from);
        }
    throw exception_io_data("the component has no such command");
}

bool isFiltered(MSG& m) {
    const auto all = g_filters; // one may remove itself, or others
    for (auto& f : all) {
        const bool there = std::any_of(g_filters.begin(), g_filters.end(), [&](auto& x) { return x.filter == f.filter; });
        if (there && m.message >= f.lowest && m.message <= f.highest && f.filter->pretranslate_message(&m)) return true;
    }
    return false;
}

bool changeTags(metadb_handle_list_cref tracks, const std::function<bool(size_t, file_info&)>& change) {
    PlayerCommand c;
    c.kind = PlayerCommand::Tag;
    size_t unknown = 0;
    for (size_t i = 0; i < tracks.get_count(); ++i) {
        file_info_impl before;
        if (!tracks[i]->get_info(before)) { ++unknown; continue; }
        file_info_impl after = before;
        if (!change(i, after)) continue;
        TrackData t;
        t.tags = differences(before, after);
        if (t.tags.empty()) continue;
        t.path = playerPath(tracks[i]->get_path());
        t.subsong = tracks[i]->get_subsong_index();
        t.known = true;
        c.tracks.push_back(std::move(t));
        learn(tracks[i], after);
    }
    if (unknown) fprintf(stderr, "The tags of %zu tracks are not known here, so they stay as they are\n", unknown);
    if (!c.tracks.empty()) tellPlayer(c);
    return !unknown;
}
