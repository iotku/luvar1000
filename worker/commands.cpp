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

// Whether it is a menu, as far as can be told without tracks. Some components do not expect that there are none, which must
// not be the end of the worker. Those may be one: what it really is shows once there are tracks
static bool isGroup(contextmenu_item* item, unsigned i) {
    try {
        const std::unique_ptr<contextmenu_item_node_root> node(item->instantiate_item(i, metadb_handle_list(), contextmenu_item::caller_keyboard_shortcut_list));
        return !node || node->get_type() == contextmenu_item_node::type_group;
    } catch (...) { return true; }
}
static bool isGroupOrFails(contextmenu_item* item, unsigned i) {
    __try { return isGroup(item, i); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return true; }
}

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
            out.push_back({idOf(item->get_item_guid(i)), name.c_str(), about.c_str(), menu, state == contextmenu_item::DEFAULT_ON, isGroupOrFails(item.get_ptr(), i)});
        }
    }
    return out;
}

static const GUID& kCaller = contextmenu_item::caller_active_playlist_selection;
using Root = std::unique_ptr<contextmenu_item_node_root>;

static Root makeRoot(const std::vector<contextmenu_item::ptr>& items, const std::string& id, metadb_handle_list_cref tracks) {
    for (auto& item : items)
        for (unsigned i = 0, n = item->get_num_items(); i < n; ++i)
            if (idOf(item->get_item_guid(i)) == id) return Root(item->instantiate_item(i, tracks, kCaller));
    throw exception_io_data("the component has no such command");
}
static MenuEntry look(contextmenu_item_node& node, metadb_handle_list_cref tracks, int depth) {
    MenuEntry e;
    if (node.get_type() == contextmenu_item_node::type_separator) { e.flags = MenuEntry::Separator; return e; }
    pfc::string8 name;
    unsigned flags = 0;
    if (!node.get_display_data(name, flags, tracks, kCaller)) { e.flags = MenuEntry::Hidden; return e; }
    e.text = name.c_str();
    if (flags & contextmenu_item_node::FLAG_DISABLED_GRAYED) e.flags |= MenuEntry::Off;
    if (flags & contextmenu_item_node::FLAG_CHECKED) e.flags |= MenuEntry::Checked;
    if (flags & contextmenu_item_node::FLAG_RADIOCHECKED) e.flags |= MenuEntry::Checked | MenuEntry::Radio;
    if (node.get_type() != contextmenu_item_node::type_group) return e;
    if (depth < kDeepestMenu)
        for (size_t i = 0, n = node.get_children_count(); i < n; ++i) {
            auto* child = node.get_child(i);
            if (child) e.entries.push_back(look(*child, tracks, depth + 1));
            else { e.entries.emplace_back(); e.entries.back().flags = MenuEntry::Hidden; }
        }
    if (e.entries.empty()) e.flags |= MenuEntry::Off; // or it would look like a command
    return e;
}

std::vector<MenuEntry> Commands::entries(const std::string& id, metadb_handle_list_cref tracks) const {
    const Root root = makeRoot(items, id, tracks);
    if (!root) return {};
    MenuEntry all = look(*root, tracks, 0);
    if (all.flags & (MenuEntry::Hidden | MenuEntry::Off)) return {};
    if (root->get_type() == contextmenu_item_node::type_group) return std::move(all.entries);
    return {std::move(all)}; // no group after all
}

void Commands::run(const std::string& id, metadb_handle_list_cref tracks, const MenuWay& way) const {
    const Root root = makeRoot(items, id, tracks);
    pfc::string8 name;
    unsigned flags = 0;
    const auto offered = [&](contextmenu_item_node* n) { flags = 0; return n && n->get_display_data(name, flags, tracks, kCaller) && !(flags & contextmenu_item_node::FLAG_DISABLED); };
    contextmenu_item_node* node = root.get();
    if (!offered(node)) throw exception_io_data("the component does not offer this for these tracks");
    if (node->get_type() == contextmenu_item_node::type_group)
        for (auto& step : way) {
            const auto is = [&](size_t i) { auto* n = node->get_child(i); return n && n->get_type() != contextmenu_item_node::type_separator && offered(n) && step.name == name.c_str(); };
            const size_t count = node->get_children_count();
            size_t at = step.index;
            if (at >= count || !is(at)) for (at = 0; at < count && !is(at); ++at) {}
            if (at == count) throw exception_io_data("the component does not offer this any more");
            node = node->get_child(at);
        }
    if (node->get_type() != contextmenu_item_node::type_command) throw exception_io_data("this is a menu");
    node->execute(tracks, kCaller);
}

bool isFiltered(MSG& m) {
    const auto all = g_filters; // one may remove itself, or others
    for (auto& f : all) {
        const bool there = std::any_of(g_filters.begin(), g_filters.end(), [&](auto& x) { return x.filter == f.filter; });
        if (there && m.message >= f.lowest && m.message <= f.highest && f.filter->pretranslate_message(&m)) return true;
    }
    return false;
}

static std::map<uint32_t, std::function<void(uint32_t result)>> g_tagsAsked; // by the number of the command

void changeTags(metadb_handle_list_cref tracks, const std::function<bool(size_t, file_info&)>& change, std::function<void(metadb_io::t_update_info_state)> done) {
    PlayerCommand c;
    c.kind = PlayerCommand::Tag;
    size_t unknown = 0;
    std::vector<std::pair<metadb_handle_ptr, file_info_impl>> changed;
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
        changed.emplace_back(tracks[i], after);
    }
    if (unknown) fprintf(stderr, "The tags of %zu tracks are not known here, so they stay as they are\n", unknown);
    const auto rest = unknown ? metadb_io::update_info_errors : metadb_io::update_info_success;
    if (c.tracks.empty()) return done(rest);
    static uint32_t last = 0;
    c.index = ++last;
    g_tagsAsked[c.index] = [changed = std::move(changed), rest, done = std::move(done)](uint32_t result) {
        if (result == metadb_io::update_info_success) for (auto& [track, info] : changed) learn(track, info);
        done(result == metadb_io::update_info_success ? rest : result == metadb_io::update_info_aborted ? metadb_io::update_info_aborted : metadb_io::update_info_errors);
    };
    tellPlayer(c);
}
void tagsAnswered(uint32_t number, uint32_t result) {
    const auto at = g_tagsAsked.find(number);
    if (at == g_tagsAsked.end()) return;
    const auto done = std::move(at->second);
    g_tagsAsked.erase(at); // first, as the component may go on with others
    try { done(result); } catch (std::exception const& e) { fprintf(stderr, "after changing tags: %s\n", e.what()); }
}
bool tagsWait() { return !g_tagsAsked.empty(); }
