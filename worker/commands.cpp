// What components offer in the menu of tracks, and what they need of the player for that: menus to put it in, and
// tags that they can change.
#include "host.h"

#include <SDK/completion_notify.h>
#include <SDK/contextmenu.h>
#include <SDK/contextmenu_manager.h>
#include <SDK/file_info_filter.h>
#include <SDK/hasher_md5.h>
#include <SDK/menu.h>
#include <SDK/menu_helpers.h>
#include <SDK/playback_control.h>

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

// Commands of the player's own menus that components run, by their ids. They are not listed as services, or they would be offered as the component's
struct PlayersCommand { GUID id; const char* name; void (*run)(); };
const PlayersCommand* playersCommands(t_uint32& count) {
    using Known = standard_commands;
    static const PlayersCommand all[] = {
        {Known::guid_main_titleformat_help, "Title formatting help", [] { PlayerCommand c; c.kind = PlayerCommand::Help; tellPlayer(c); }},
        {Known::guid_main_preferences, "Preferences", [] { PlayerCommand c; c.kind = PlayerCommand::Preferences; tellPlayer(c); }},
        {Known::guid_main_play, "Play", [] { playback_control::get()->start(); }},
        {Known::guid_main_pause, "Pause", [] { playback_control::get()->toggle_pause(); }},
        {Known::guid_main_play_or_pause, "Play or pause", [] { playback_control::get()->play_or_pause(); }},
        {Known::guid_main_stop, "Stop", [] { playback_control::get()->stop(); }},
        {Known::guid_main_next, "Next", [] { playback_control::get()->next(); }},
        {Known::guid_main_previous, "Previous", [] { playback_control::get()->previous(); }},
        {Known::guid_main_random, "Random", [] { playback_control::get()->start(playback_control::track_command_rand); }}};
    count = t_uint32(std::size(all));
    return all;
}
class PlayersCommands : public mainmenu_commands {
    static const PlayersCommand& at(t_uint32 i) {
        t_uint32 count;
        const auto* all = playersCommands(count);
        if (i >= count) throw pfc::exception_invalid_params();
        return all[i];
    }

public:
    t_uint32 get_command_count() override { t_uint32 count; playersCommands(count); return count; }
    GUID get_command(t_uint32 i) override { return at(i).id; }
    void get_name(t_uint32 i, pfc::string_base& out) override { out = at(i).name; }
    bool get_description(t_uint32, pfc::string_base&) override { return false; }
    GUID get_parent() override { return pfc::guid_null; }
    void execute(t_uint32 i, ctx_t) override { at(i).run(); }
};
class Resolver : public menu_item_resolver { // without it, running any command by its id would end the worker
public:
    bool resolve_context_command(const GUID& id, contextmenu_item::ptr& out, t_uint32& index) override {
        for (auto item : contextmenu_item::enumerate())
            for (unsigned i = 0; i < item->get_num_items(); ++i) if (item->get_item_guid(i) == id) { out = item; index = i; return true; }
        return unknown(id);
    }
    bool resolve_main_command(const GUID& id, mainmenu_commands::ptr& out, t_uint32& index) override {
        const auto in = [&](const mainmenu_commands::ptr& c) {
            for (t_uint32 i = 0; i < c->get_command_count(); ++i) if (c->get_command(i) == id) { out = c; index = i; return true; }
            return false;
        };
        for (auto c : mainmenu_commands::enumerate()) if (in(c)) return true;
        return in(fb2k::service_new<PlayersCommands>()) || unknown(id);
    }

private:
    static bool unknown(const GUID& id) {
        fprintf(stderr, "a component asked for a menu command that is not here: %s\n", pfc::print_guid(id).c_str());
        return false;
    }
};
service_factory_single_t<Resolver> g_resolver;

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
    std::pair<contextmenu_item*, unsigned> which(item, i);
    return runGuarded([](void* p) { const auto& w = *static_cast<std::pair<contextmenu_item*, unsigned>*>(p); return isGroup(w.first, w.second); }, &which, true);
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

// ---- The menus of the window ----

// The menus that a group is in, from the outside. Nothing if the player has them elsewhere: visualisations, and the settings of DSPs
static std::vector<std::string> mainMenu(GUID group) {
    using G = mainmenu_groups;
    static const std::pair<GUID, const char*> ours[] = {
        {G::file, "File"}, {G::file_open, "File"}, {G::file_add, "File"}, {G::file_playlist, "File"}, {G::file_etc, "File"}, {G::file_etc_preferences, "File"}, {G::file_etc_exit, "File"},
        {G::edit, "Edit"}, {G::edit_part1, "Edit"}, {G::edit_part2, "Edit"}, {G::edit_part3, "Edit"}, {G::edit_part2_selection, "Edit"}, {G::edit_part2_sort, "Edit"}, {G::edit_part2_selection_sort, "Edit"},
        {G::view, "View"}, {G::view_alwaysontop, "View"}, {G::playback, "Playback"}, {G::playback_controls, "Playback"}, {G::playback_etc, "Playback"},
        {G::library, "Library"}, {G::library_refresh, "Library"}, {G::help, "Help"}, {G::help_about, "Help"}};
    std::vector<std::string> out;
    for (int depth = 0; depth < kDeepestMenu; ++depth) {
        for (auto& [id, name] : ours) if (id == group) { out.insert(out.begin(), name); return out; }
        mainmenu_group::ptr found;
        for (auto g : mainmenu_group::enumerate()) if (g->get_guid() == group) { found = g; break; }
        if (found.is_empty()) return {};
        if (mainmenu_group_popup::ptr popup; popup &= found) {
            pfc::string8 name;
            popup->get_display_string(name);
            out.insert(out.begin(), name.c_str());
        }
        group = found->get_parent();
    }
    return {};
}
namespace {
struct Shown { mainmenu_commands* item; t_uint32 number; pfc::string8 text = {}; t_uint32 flags = 0; bool there = false; };
}
// Some do not expect to be asked before they are started, which must not be the end of the worker
static bool look(Shown& s) {
    s.there = false;
    const bool ok = runGuarded([](void* p) {
        auto& s = *static_cast<Shown*>(p);
        s.flags = 0;
        try { s.there = s.item->get_display(s.number, s.text, s.flags); } catch (...) { return false; }
        return true;
    }, &s, false);
    if (!ok) { s.flags = 0; s.text = ""; s.there = true; }
    return ok;
}
static bool dependsOnTime(mainmenu_commands::ptr item, t_uint32 number) { // a menu of its own, whose entries are made when it opens
    mainmenu_commands_v2::ptr v2;
    return (v2 &= item) && v2->is_command_dynamic(number);
}

std::vector<MainCommand> MainMenu::list() const {
    std::vector<std::pair<t_uint32, MainCommand>> all;
    for (auto& item : items) {
        const auto menu = mainMenu(item->get_parent());
        if (menu.empty()) continue;
        for (t_uint32 i = 0, n = item->get_command_count(); i < n; ++i) {
            if (dependsOnTime(item, i)) continue;
            Shown s{item.get_ptr(), i};
            look(s);
            pfc::string8 name, about;
            item->get_name(i, name);
            if (!item->get_description(i, about)) about = "";
            MainCommand c{idOf(item->get_command(i)), name.c_str(), about.c_str(), s.text.is_empty() ? name.c_str() : s.text.c_str(), menu};
            if (!s.there || (s.flags & mainmenu_commands::flag_defaulthidden)) c.flags |= MenuEntry::Hidden;
            if (s.flags & mainmenu_commands::flag_checked) c.flags |= MenuEntry::Checked;
            if (s.flags & mainmenu_commands::flag_radiochecked) c.flags |= MenuEntry::Checked | MenuEntry::Radio;
            all.emplace_back(item->get_sort_priority(), std::move(c));
        }
    }
    std::stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::vector<MainCommand> out;
    for (auto& [order, c] : all) out.push_back(std::move(c));
    return out;
}
void MainMenu::run(const std::string& id) const {
    for (auto& item : items)
        for (t_uint32 i = 0, n = item->get_command_count(); i < n; ++i) {
            if (idOf(item->get_command(i)) != id) continue;
            Shown s{item.get_ptr(), i};
            look(s);
            if (s.there && (s.flags & mainmenu_commands::flag_disabled)) throw exception_io_data("this cannot be used now");
            return item->execute(i, nullptr);
        }
    throw exception_io_data("the component has no such command");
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
        if (result == metadb_io::update_info_success) relearn(changed);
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
