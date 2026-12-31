// Services that only components for Windows know or need: windows, their messages and keys, and what Windows itself has.
#include "host.h"

#include <SDK/contextmenu_manager.h>
#include <SDK/hasher_md5.h>
#include <SDK/library_manager.h>
#include <SDK/message_loop.h>
#include <SDK/modeless_dialog.h>
#include <SDK/ui.h>
#include <SDK/ui_element_typable_window_manager.h>

#include <algorithm>
#include <mutex>
#include <set>

using lv::bridge::PlayerCommand;

namespace {

// Windows that wait for the player's message loop to give them Tab, Escape and the like
std::vector<HWND> g_waiting;
class Dialogs : public modeless_dialog_manager {
public:
    void add(HWND w) override { remove(w); g_waiting.push_back(w); }
    void remove(HWND w) override { g_waiting.erase(std::remove(g_waiting.begin(), g_waiting.end(), w), g_waiting.end()); }
};
service_factory_single_t<Dialogs> g_dialogs;

// The player's window is another program's, so there is little to do
class NoWindow : public ui_control_v2 {
public:
    bool is_visible() override { return true; }
    void activate() override {}
    void hide() override {}
    fb2k::hicon_t get_main_icon() override { return LoadIconW(nullptr, IDI_APPLICATION); }
    fb2k::hicon_t load_main_icon(unsigned width, unsigned height) override { return HICON(CopyImage(LoadIconW(nullptr, IDI_APPLICATION), IMAGE_ICON, int(width), int(height), 0)); }
    void show_preferences(const GUID& page) override {
        PlayerCommand c;
        c.kind = PlayerCommand::Preferences;
        for (auto& part : placeOfPage(page)) c.name += (c.name.empty() ? "" : "\n") + part;
        if (!c.name.empty()) tellPlayer(c);
    }
    bool override_status_text_create(service_ptr_t<ui_status_text_override>&) override { return false; }
    void register_status_host(fb2k::hwnd_t, ui_status_host::ptr) override {}
    void unregister_status_host(fb2k::hwnd_t) override {}
};
service_factory_single_t<NoWindow> g_control;

// Fields of panels that take what is typed, so that it is no shortcut of the player
class TypedInto : public ui_element_typable_window_manager {
    std::mutex mutex_;
    std::set<HWND> all_;

public:
    void add(HWND w) override { std::lock_guard<std::mutex> lock(mutex_); all_.insert(w); }
    void remove(HWND w) override { std::lock_guard<std::mutex> lock(mutex_); all_.erase(w); }
    bool is_registered(HWND w) override { std::lock_guard<std::mutex> lock(mutex_); return all_.count(w) != 0; }
};
service_factory_single_t<TypedInto> g_typedInto;

// Suggests values of tags from the library, which is the player's and not known here
class Suggestions : public library_meta_autocomplete {
public:
    bool get_value_list(const char*, pfc::com_ptr_t<IUnknown>&) override { return false; }
};
class LaterSuggestions : public library_meta_autocomplete_v2 {
public:
    bool get_value_list_async(const char*, pfc::com_ptr_t<IUnknown>&) override { return false; }
};
service_factory_single_t<Suggestions> g_suggestions;
service_factory_single_t<LaterSuggestions> g_laterSuggestions;

// The player goes through its shortcuts before a component sees a key, so there is none left to be found
class Shortcuts : public keyboard_shortcut_manager_v2 {
public:
    bool process_keydown(shortcut_type, metadb_handle_list_cref, unsigned) override { return false; }
    bool process_keydown_ex(shortcut_type, metadb_handle_list_cref, unsigned, const GUID&) override { return false; }
    bool get_key_description_for_action(const GUID&, const GUID&, pfc::string_base&, shortcut_type, bool) override { return false; }
    bool process_keydown_simple(t_uint32) override { return false; }
};
service_factory_single_t<Shortcuts> g_shortcuts;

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

// Windows' own MD5, whose state fits in the component's.
struct Md5Context { ULONG bits[2], state[4]; UCHAR input[64], digest[16]; };
static_assert(sizeof(Md5Context) <= sizeof(hasher_md5_state));

class Md5 : public hasher_md5 {
    using Step = void(WINAPI*)(Md5Context*);
    using Update = void(WINAPI*)(Md5Context*, const void*, unsigned);
    HMODULE library_ = LoadLibraryW(L"advapi32.dll");
    Step init_ = Step(GetProcAddress(library_, "MD5Init"));
    Step final_ = Step(GetProcAddress(library_, "MD5Final"));
    Update update_ = Update(GetProcAddress(library_, "MD5Update"));

public:
    void initialize(hasher_md5_state& s) override { init_(reinterpret_cast<Md5Context*>(&s)); }
    void process(hasher_md5_state& s, const void* data, size_t bytes) override {
        auto p = static_cast<const uint8_t*>(data);
        while (bytes) {
            const auto n = unsigned(std::min<size_t>(bytes, 1u << 30));
            update_(reinterpret_cast<Md5Context*>(&s), p, n);
            p += n;
            bytes -= n;
        }
    }
    hasher_md5_result get_result(const hasher_md5_state& s) override {
        Md5Context c;
        memcpy(&c, &s, sizeof c);
        final_(&c);
        hasher_md5_result r;
        memcpy(&r, c.digest, sizeof r);
        return r;
    }
};

service_factory_single_t<Md5> g_md5;

} // namespace

bool isTypedInto(HWND w) { return ui_element_typable_window_manager::get()->is_registered(w); }

bool isForDialog(MSG& m) {
    const auto all = g_waiting; // it may close
    return std::any_of(all.begin(), all.end(), [&](HWND w) { return (w == m.hwnd || IsChild(w, m.hwnd)) && IsDialogMessageW(w, &m); });
}

bool isFiltered(MSG& m) {
    const auto all = g_filters; // one may remove itself, or others
    for (auto& f : all) {
        const bool there = std::any_of(g_filters.begin(), g_filters.end(), [&](auto& x) { return x.filter == f.filter; });
        if (there && m.message >= f.lowest && m.message <= f.highest && f.filter->pretranslate_message(&m)) return true;
    }
    return false;
}
