// Component worker: loads Windows audio components and serves them over the
// bridge protocol (docs/bridge-protocol.md). Runs under Wine.
//
// Derived from foobar-dsp-host, Copyright (c) 2026 Cody Williams, MIT License
// (LICENSE.foobar-dsp-host).
//
// Threads:
//   reader  reads frames and hands them out
//   audio   Process and Reset; the only thread that touches the DSP instances
//   decode  opens and reads files; the only thread that touches the decoders
//   artwork asks for covers, which may wait for a server
//   main    message pump, component loading, dialogs, everything else
// The main thread only edits the chain configuration. The audio thread picks the
// change up at the next block, so a dialog never stalls playback.

#include <SDK/foobar2000.h>
#include <SDK/album_art.h>
#include <SDK/dsp.h>
#include <SDK/dsp_manager.h>
#include <SDK/file_info_impl.h>
#include <SDK/input.h>
#include <SDK/initquit.h>
#include <SDK/input_file_type.h>
#include <SDK/main_thread_callback.h>

#include <windows.h>
#include <windowsx.h>
#include <csignal>
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
// The newer controls, as in the player. With the old ones, drop-down lists show a single line
// in dialogs that do not give them a height.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../src/bridge/protocol.h"
#include "host.h"

extern "C" foobar2000_client* __cdecl foobar2000_get_interface(foobar2000_api*, HINSTANCE);

using namespace lv::bridge;

namespace {

constexpr UINT WM_REQUEST = WM_APP + 1;
constexpr UINT WM_CALLBACKS = WM_APP + 2, WM_END = WM_APP + 9;

HWND g_window = nullptr;
DWORD g_mainThread = 0;

struct Request { Msg type; uint32_t id; Bytes payload; };
template <class T> class Queue {
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<T> items_;

public:
    void push(T item) {
        { std::lock_guard<std::mutex> lock(mutex_); items_.push_back(std::move(item)); }
        ready_.notify_one();
    }
    T pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [this] { return !items_.empty(); });
        T item = std::move(items_.front());
        items_.pop_front();
        return item;
    }
};

struct RequestError : std::runtime_error { using std::runtime_error::runtime_error; };

// ---- Pipes ----

HANDLE g_in, g_out;
std::mutex g_outMutex;

bool readAll(void* p, size_t n) {
    auto b = static_cast<uint8_t*>(p);
    while (n) {
        DWORD got = 0;
        if (!ReadFile(g_in, b, DWORD(n), &got, nullptr) || !got) return false;
        b += got; n -= got;
    }
    return true;
}

void writeAll(const void* p, size_t size) { // locked
    static bool gone = false; // the player. The reader sees that, too, and ends this process in good order
    for (size_t done = 0; done < size && !gone;) {
        DWORD n = 0;
        if (!WriteFile(g_out, static_cast<const uint8_t*>(p) + done, DWORD(size - done), &n, nullptr)) { gone = true; break; }
        done += n;
    }
}
// The file for pictures of a film. If it cannot be used, they go as messages
uint8_t* g_filmPlaces = nullptr;
size_t g_filmSize = 0; // of one
void shareFilm(const std::string& name, size_t size) {
    const HANDLE file = CreateFileW(pfc::stringcvt::string_wide_from_utf8(name.c_str()), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    if (const HANDLE all = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, 0, nullptr)) {
        g_filmPlaces = static_cast<uint8_t*>(MapViewOfFile(all, FILE_MAP_WRITE, 0, 0, size * kFilmPlaces)); // until the worker ends
        g_filmSize = size;
        CloseHandle(all);
    }
    CloseHandle(file);
}
void send(Msg type, uint32_t id, const Bytes& payload = {}) {
    Header h = makeHeader(type, id, payload.size());
    const bool large = payload.size() > 0x10000; // to copy it would take longer than to write twice
    Bytes frame(sizeof h + (large ? 0 : payload.size()));
    memcpy(frame.data(), &h, sizeof h);
    if (!large && !payload.empty()) memcpy(frame.data() + sizeof h, payload.data(), payload.size());
    std::lock_guard<std::mutex> lock(g_outMutex);
    writeAll(frame.data(), frame.size());
    if (large) writeAll(payload.data(), payload.size());
}

void sendError(uint32_t id, const char* what) {
    Writer w;
    w.str(what && *what ? what : "unknown error");
    send(Msg::Error, id, w.data);
}

// ---- Host services offered to components ----

GUID g_missing = {}; // the service that was asked for last of those that are not here
class HostApi : public foobar2000_api {
    struct Bucket { GUID guid; std::vector<service_factory_base*> factories; };
    std::vector<std::unique_ptr<Bucket>> buckets_; // buckets are never removed, so pointers stay valid
    std::mutex mutex_;
    std::string profile_;

    Bucket* find(const GUID& g) {
        for (auto& b : buckets_) if (b->guid == g) return b.get();
        return nullptr;
    }

public:
    HostApi() {
        // Where components keep files of their own, such as what is still to be reported to a server
        std::wstring dir = configFile("profile");
        if (dir.empty()) {
            wchar_t temporary[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, temporary);
            dir = std::wstring(temporary) + L"component-profile";
        }
        CreateDirectoryW(dir.substr(0, dir.rfind(L'\\')).c_str(), nullptr);
        CreateDirectoryW(dir.c_str(), nullptr);
        profile_ = std::string("file://") + pfc::stringcvt::string_utf8_from_wide(dir.c_str()).get_ptr();
    }
    void add(service_factory_base* head) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto f = head; f; f = f->__internal__next) {
            Bucket* b = find(f->get_class_guid());
            if (!b) {
                buckets_.push_back(std::make_unique<Bucket>());
                b = buckets_.back().get();
                b->guid = f->get_class_guid();
            }
            b->factories.push_back(f);
        }
    }
    service_class_ref service_enum_find_class(const GUID& g) override {
        std::lock_guard<std::mutex> lock(mutex_);
        Bucket* b = find(g);
        // Shows what a component expects of the player when it does not work here.
        static const bool trace = GetEnvironmentVariableA("LUVAR_TRACE_SERVICES", nullptr, 0) != 0;
        if (!b) g_missing = g;
        static std::set<std::string> reported;
        if (trace && !b) {
            std::string name = pfc::print_guid(g).get_ptr();
            if (reported.insert(name).second) fprintf(stderr, "missing service %s\n", name.c_str());
        }
        return (service_class_ref)b;
    }
    t_size service_enum_get_count(service_class_ref c) override {
        std::lock_guard<std::mutex> lock(mutex_);
        return c ? ((Bucket*)c)->factories.size() : 0;
    }
    bool service_enum_create(service_ptr_t<service_base>& out, service_class_ref c, t_size i) override {
        service_factory_base* f;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto b = (Bucket*)c;
            if (!b || i >= b->factories.size()) return false;
            f = b->factories[i];
        }
        f->instance_create(out); // may call back into this object, so not under the lock
        return out.is_valid();
    }
    fb2k::hwnd_t get_main_window() override { return g_window; }
    bool is_main_thread() override { return GetCurrentThreadId() == g_mainThread; }
    bool assert_main_thread() override { return is_main_thread(); }
    bool is_shutting_down() override { return false; }
    const char* get_profile_path() override { return profile_.c_str(); }
    bool is_initializing() override { return false; }
    bool is_portable_mode_enabled() override { return true; }
    bool is_quiet_mode_enabled() override { return false; }
};
HostApi g_api;

std::mutex g_callbackMutex;
std::deque<main_thread_callback::ptr> g_callbacks;

class CallbackManager : public main_thread_callback_manager {
public:
    void add_callback(main_thread_callback::ptr p) override {
        { std::lock_guard<std::mutex> lock(g_callbackMutex); g_callbacks.push_back(p); }
        PostMessageW(g_window, WM_CALLBACKS, 0, 0);
    }
};
service_factory_single_t<CallbackManager> g_callbackManagerFactory;

bool callbacksWait() { std::lock_guard<std::mutex> lock(g_callbackMutex); return !g_callbacks.empty(); }
void runCallbacks() {
    for (;;) {
        main_thread_callback::ptr p;
        {
            std::lock_guard<std::mutex> lock(g_callbackMutex);
            if (g_callbacks.empty()) return;
            p = g_callbacks.front();
            g_callbacks.pop_front();
        }
        try { p->callback_run(); } catch (std::exception const& e) { fprintf(stderr, "callback: %s\n", e.what()); }
    }
}

// ---- Components (main thread) ----

struct Component {
    std::vector<dsp_entry::ptr> dsps;
    std::vector<input_entry::ptr> inputs;
    std::vector<input_file_type::ptr> fileTypes;
    Settings settings;
    Viewers viewers;
    Visuals visuals;
    Commands commands;
    std::vector<componentversion::ptr> versions;
    std::vector<play_callback_static::ptr> listeners;
    std::vector<album_art_extractor::ptr> pictures;
};
std::map<std::string, Component> g_components; // they stay, so only looking for them and adding needs the mutex
std::mutex g_componentsMutex;

const Component* loaded(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_componentsMutex);
    const auto known = g_components.find(path);
    return known == g_components.end() ? nullptr : &known->second;
}

// How addresses of a component's own folders begin. It cannot be asked for that, but whether it knows one:
// that of foo_server would be "server://".
std::string folderOf(const std::string& path) {
    std::string name = path.substr(path.find_last_of("\\/") + 1);
    name = pfc::stringToLower(name.substr(0, name.rfind('.')).c_str()).get_ptr();
    for (const char* kind : {"foo_", "input_", "dsp_", "ui_"}) if (name.rfind(kind, 0) == 0) name.erase(0, strlen(kind));
    if (name.empty() || name == "file" || name == "http" || name == "https") return "";
    const std::string address = name + "://";
    filesystem_v3::ptr fs;
    const auto any = filesystem::tryGet((address + "server").c_str());
    return any.is_valid() && (fs &= any) ? address : "";
}

const Component& component(const std::string& path) {
    if (const auto known = loaded(path)) return *known;

    pfc::stringcvt::string_wide_from_utf8 wide(path.c_str());
    addComponentFolder(path.c_str());
    HMODULE dll = LoadLibraryExW(wide, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!dll) {
        DWORD e = GetLastError();
        throw RequestError(e == ERROR_BAD_EXE_FORMAT ? "component is for a different architecture"
                                                     : "cannot load component (Windows error " + std::to_string(e) + ")");
    }
    fillRuntime(dll);
    awaitDrawing();
    using GetInterface = foobar2000_client*(__cdecl*)(foobar2000_api*, HINSTANCE);
    auto getInterface = (GetInterface)GetProcAddress(dll, "foobar2000_get_interface");
    if (!getInterface) { FreeLibrary(dll); throw RequestError("not an audio component"); }

    foobar2000_client* client = getInterface(&g_api, dll);
    size_t slash = path.find_last_of("\\/");
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    name = name.substr(0, name.rfind('.'));
    client->set_library_path(path.c_str(), name.c_str());
    g_api.add(client->get_service_list());
    client->services_init(true);
    loadConfig(client, name);

    Component c;
    auto collect = [&](auto& list) {
        using Service = typename std::decay_t<decltype(list)>::value_type::obj_t;
        for (auto f = client->get_service_list(); f; f = f->__internal__next) {
            if (f->get_class_guid() != Service::class_guid) continue;
            service_ptr_t<service_base> base;
            f->instance_create(base);
            service_ptr_t<Service> e;
            if (base.is_valid() && base->cast(e)) list.push_back(e);
        }
    };
    collect(c.dsps);
    collect(c.inputs);
    collect(c.fileTypes);
    collect(c.settings.pages);
    collect(c.settings.advanced);
    collect(c.viewers.panels);
    collect(c.viewers.windows);
    collect(c.visuals.commands);
    collect(c.commands.items);
    collect(c.listeners);
    collect(c.pictures);
    collect(c.versions);
    auto& panels = c.viewers.panels;
    for (auto& p : panels) { // library viewers have windows of their own, and what holds other panels is ours
        const GUID kind = p->get_subclass();
        if (kind != ui_element_subclass_media_library_viewers && kind != ui_element_subclass_containers && p->is_user_addable()) c.visuals.panels.push_back(p);
    }
    std::vector<GUID> groups{mainmenu_groups::view_visualisations}; // and those in it
    std::vector<mainmenu_group::ptr> own;
    collect(own);
    for (auto& g : own) if (g->get_parent() == groups[0]) groups.push_back(g->get_guid());
    auto& commands = c.visuals.commands;
    commands.erase(std::remove_if(commands.begin(), commands.end(), [&](auto& m) { const GUID in = m->get_parent(); return std::none_of(groups.begin(), groups.end(), [&](auto& g) { return g == in; }); }), commands.end());
    panels.erase(std::remove_if(panels.begin(), panels.end(), [](auto& p) { return p->get_subclass() != ui_element_subclass_media_library_viewers; }), panels.end());
    auto& windows = c.viewers.windows;
    windows.erase(std::remove_if(windows.begin(), windows.end(), [](auto& v) { return !v->have_activate(); }), windows.end());
    auto& pages = c.settings.pages;
    pages.erase(std::remove_if(pages.begin(), pages.end(), [](auto& p) {
        service_ptr_t<preferences_page_v4> v4;
        return p->get_parent_guid() == preferences_page::guid_hidden || (p->service_query_t(v4) && v4->is_hidden());
    }), pages.end());
    std::lock_guard<std::mutex> lock(g_componentsMutex);
    return g_components[path] = std::move(c);
}

Bytes toBytes(const dsp_preset& p) {
    GUID g = p.get_owner();
    auto d = static_cast<const uint8_t*>(p.get_data());
    Bytes b(reinterpret_cast<uint8_t*>(&g), reinterpret_cast<uint8_t*>(&g) + kGuidSize);
    b.insert(b.end(), d, d + p.get_data_size());
    return b;
}

void fromBytes(dsp_preset& p, const Bytes& b) {
    if (b.size() < kGuidSize) throw RequestError("preset is too short");
    GUID g;
    memcpy(&g, b.data(), kGuidSize);
    p.set_owner(g);
    p.set_data(b.data() + kGuidSize, b.size() - kGuidSize);
}

// ---- Chain shared by the main and audio threads ----

std::mutex g_chainMutex;
dsp_chain_config_impl g_chain;
std::vector<bool> g_off; // for each of them, whether it is left out
bool g_chainDirty = false, g_chainReplaced = false;
struct Dialog { uint32_t stage; std::set<HWND> before; }; // the windows that were there when it opened
std::vector<Dialog> g_dialogs; // open now, each inside the message loop of the one before. Main thread only

dsp_preset_impl stagePreset(uint32_t stage) {
    std::lock_guard<std::mutex> lock(g_chainMutex);
    if (stage >= g_chain.get_count()) throw RequestError("no such stage");
    return dsp_preset_impl(g_chain.get_item(stage));
}

void setStagePreset(uint32_t stage, const dsp_preset& p) {
    std::lock_guard<std::mutex> lock(g_chainMutex);
    if (stage >= g_chain.get_count()) throw RequestError("no such stage");
    if (g_chain.get_item(stage).get_owner() != p.get_owner()) throw RequestError("preset belongs to another DSP");
    g_chain.replace_item(p, stage);
    g_chainDirty = true;
}

void sendPreset(Msg type, uint32_t id, uint32_t stage, const dsp_preset& p) {
    Writer w;
    w.u32(stage);
    w.blob(toBytes(p));
    send(type, id, w.data);
}

class DialogCallback : public dsp_preset_edit_callback {
public:
    explicit DialogCallback(uint32_t stage) : stage_(stage) {}
    void on_preset_changed(const dsp_preset& p) override {
        setStagePreset(stage_, p);
        sendPreset(Msg::PresetChanged, 0, stage_, p);
    }
private:
    uint32_t stage_;
};

// Some settings dialogs ask the player for the active DSPs. They see those of this process. They can
// change settings of these, but which there are is up to the player. Main thread only.
class ConfigManager : public dsp_config_manager {
public:
    void get_core_settings(dsp_chain_config& out) override {
        std::lock_guard<std::mutex> lock(g_chainMutex);
        dsp_chain_config_impl on;
        for (size_t i = 0; i < g_chain.get_count(); ++i) if (!g_off[i]) on.add_item(g_chain.get_item(i));
        out.copy(on);
    }
    void set_core_settings(const dsp_chain_config& wanted) override {
        // Which of ours each one is. What is missing is off from now on
        std::vector<dsp_preset_impl> now;
        std::vector<bool> off;
        {
            std::lock_guard<std::mutex> lock(g_chainMutex);
            for (size_t i = 0; i < g_chain.get_count(); ++i) now.push_back(g_chain.get_item(i));
            off = g_off;
        }
        std::vector<size_t> which(now.size(), SIZE_MAX);
        const auto place = [&](bool those) { // first among those that are on, as there may be two of a kind
            for (size_t n = 0; n < wanted.get_count(); ++n) {
                if (std::find(which.begin(), which.end(), n) != which.end()) continue;
                for (size_t i = 0; i < now.size(); ++i)
                    if (which[i] == SIZE_MAX && off[i] == those && now[i].get_owner() == wanted.get_item(n).get_owner()) { which[i] = n; break; }
            }
        };
        place(false);
        place(true);
        size_t found = 0, last = 0;
        bool sorted = true;
        for (size_t i = 0; i < which.size(); ++i) {
            if (which[i] == SIZE_MAX) continue;
            ++found;
            if (!off[i]) { sorted &= which[i] >= last; last = which[i]; }
        }
        if (found != wanted.get_count() || !sorted) { fprintf(stderr, "a component tried to add or reorder DSPs\n"); return; }
        for (size_t i = 0; i < now.size(); ++i) {
            if (const bool gone = which[i] == SIZE_MAX; gone != off[i]) {
                { std::lock_guard<std::mutex> lock(g_chainMutex); g_off[i] = gone; g_chainDirty = true; }
                Writer w;
                w.u32(uint32_t(i)); w.u32(gone);
                send(Msg::StageSwitched, 0, w.data);
            }
            if (which[i] == SIZE_MAX) continue;
            const dsp_preset& p = wanted.get_item(which[i]);
            if (toBytes(p) == toBytes(now[i])) continue;
            setStagePreset(uint32_t(i), p);
            sendPreset(Msg::PresetChanged, 0, uint32_t(i), p);
        }
    }
    bool configure_popup(dsp_chain_config&, fb2k::hwnd_t, const char*) override { return false; }
    fb2k::hwnd_t configure_embedded(const dsp_chain_config&, fb2k::hwnd_t, unsigned, bool) override { throw pfc::exception_not_implemented(); }
    void configure_embedded_retrieve(fb2k::hwnd_t, dsp_chain_config&) override { throw pfc::exception_not_implemented(); }
    void configure_embedded_change(fb2k::hwnd_t, const dsp_chain_config&) override { throw pfc::exception_not_implemented(); }
};
service_factory_single_t<ConfigManager> g_configManagerFactory;

std::set<HWND> openWindows() {
    std::set<HWND> all;
    EnumThreadWindows(g_mainThread, [](HWND w, LPARAM to) -> BOOL {
        if (IsWindowVisible(w)) reinterpret_cast<std::set<HWND>*>(to)->insert(w);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&all));
    return all;
}

// Of a stage's settings, that of a component being stage 0
std::set<HWND> windowsOf(uint32_t stage) {
    const auto now = openWindows();
    std::set<HWND> out;
    for (size_t i = 0; i < g_dialogs.size(); ++i) {
        if (g_dialogs[i].stage != stage) continue;
        for (HWND w : i + 1 < g_dialogs.size() ? g_dialogs[i + 1].before : now) if (now.count(w) && !g_dialogs[i].before.count(w)) out.insert(w);
    }
    return out;
}

void raiseWindows(uint32_t stage) {
    const auto open = windowsOf(stage);
    if (open.empty()) throw RequestError("no settings are open");
    for (HWND w : open) {
        if (!(GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) || !IsWindowEnabled(w)) continue; // lists and tips; those that wait for another
        toFront(w);
    }
}

// Most settings dialogs return when they are closed. Some open a window and return at once.
// work: also until nothing goes on in the background, which may open one when it is done
void waitForWindows(const std::set<HWND>& before, bool work = false) {
    for (;;) {
        const std::set<HWND> now = openWindows();
        if (std::includes(before.begin(), before.end(), now.begin(), now.end()) && !(work && (workInBackground() || callbacksWait() || tagsWait()))) return;
        MSG m;
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got <= 0) { if (!got) PostQuitMessage(int(m.wParam)); return; }
        if (isFiltered(m) || std::any_of(now.begin(), now.end(), [&](HWND w) { return IsDialogMessageW(w, &m); })) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// Windows describes the channel of a vertical slider as if it were horizontal. Wine does not, so
// components that place the thumb themselves would put it at one end whatever the user clicks.
// All sliders of the process are made with this. A hook would do as well, but under Wine it makes every message to any window slow.
WNDPROC g_slider = nullptr;
LRESULT CALLBACK sliderProc(HWND window, UINT m, WPARAM w, LPARAM l) {
    const LRESULT result = CallWindowProcW(g_slider, window, m, w, l);
    if (m == TBM_GETCHANNELRECT && l && (GetWindowLongPtrW(window, GWL_STYLE) & TBS_VERT)) {
        RECT& r = *reinterpret_cast<RECT*>(l);
        if (r.bottom - r.top > r.right - r.left) r = {r.top, r.left, r.bottom, r.right};
    }
    return result;
}
void fixSliders() {
    const HWND one = CreateWindowExW(0, TRACKBAR_CLASSW, L"", 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    if (!one) return;
    g_slider = reinterpret_cast<WNDPROC>(GetClassLongPtrW(one, GCLP_WNDPROC));
    if (g_slider) SetClassLongPtrW(one, GCLP_WNDPROC, reinterpret_cast<LONG_PTR>(&sliderProc));
    DestroyWindow(one);
}

bool isSlider(HWND w) {
    wchar_t name[64] = {};
    return w && GetClassNameW(w, name, 64) && !lstrcmpiW(name, TRACKBAR_CLASSW);
}
void moveSlider(HWND w, int to, WORD why) {
    SendMessageW(w, TBM_SETPOS, TRUE, to);
    const int now = int(SendMessageW(w, TBM_GETPOS, 0, 0));
    SendMessageW(GetParent(w), GetWindowLongPtrW(w, GWL_STYLE) & TBS_VERT ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(why, why == TB_ENDTRACK ? 0 : now), LPARAM(w));
}

// The thumbs of sliders are small, and a click beside one only moves it by a step. Here it goes to the mouse, and can be dragged
// on at once. The wheel moves it, too, which Wine's sliders ignore: by a hundredth of the range, or by the smallest step with Ctrl.
LRESULT CALLBACK easeSliders(int code, WPARAM removed, LPARAM l) {
    auto& m = *reinterpret_cast<MSG*>(l);
    if (code != HC_ACTION || removed != PM_REMOVE || (m.message != WM_LBUTTONDOWN && m.message != WM_LBUTTONDBLCLK && m.message != WM_MOUSEWHEEL)) return CallNextHookEx(nullptr, code, removed, l);
    HWND w = m.hwnd;
    if (m.message == WM_MOUSEWHEEL && !isSlider(w)) w = WindowFromPoint({GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)}); // it may have gone to what has the keys
    if (!isSlider(w) || !IsWindowEnabled(w) || GetWindowThreadProcessId(w, nullptr) != GetCurrentThreadId()) return CallNextHookEx(nullptr, code, removed, l);
    const bool upright = GetWindowLongPtrW(w, GWL_STYLE) & TBS_VERT;
    const int least = int(SendMessageW(w, TBM_GETRANGEMIN, 0, 0)), most = int(SendMessageW(w, TBM_GETRANGEMAX, 0, 0)), now = int(SendMessageW(w, TBM_GETPOS, 0, 0));
    const double range = double(most) - least;
    if (m.message == WM_MOUSEWHEEL) {
        static HWND last = nullptr;
        static int turned = 0; // less than a notch
        if (std::exchange(last, w) != w) turned = 0;
        turned += GET_WHEEL_DELTA_WPARAM(m.wParam);
        const int notches = turned / WHEEL_DELTA;
        turned -= notches * WHEEL_DELTA;
        const double line = double(std::max<LRESULT>(1, SendMessageW(w, TBM_GETLINESIZE, 0, 0))), step = LOWORD(m.wParam) & MK_CONTROL ? line : std::max(line, std::round(range / 100));
        const int to = int(std::clamp(now + (upright ? -1 : 1) * notches * step, double(least), double(std::max(least, most)))); // up is to the right
        m.message = WM_NULL;
        if (to != now) { moveSlider(w, to, TB_THUMBPOSITION); moveSlider(w, to, TB_ENDTRACK); }
    } else {
        RECT thumb = {}, channel = {};
        SendMessageW(w, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
        SendMessageW(w, TBM_GETCHANNELRECT, 0, LPARAM(&channel)); // as if it were horizontal, see above
        const int at = upright ? GET_Y_LPARAM(m.lParam) : GET_X_LPARAM(m.lParam);
        const bool beside = upright ? at < thumb.top || at >= thumb.bottom : at < thumb.left || at >= thumb.right;
        if (beside && range > 0 && channel.right > channel.left) {
            moveSlider(w, int(std::lround(least + std::clamp(double(at - channel.left) / (channel.right - channel.left), 0.0, 1.0) * range)), TB_THUMBTRACK);
            // With few steps the thumb is not quite there. It has to be hit to be dragged
            SendMessageW(w, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
            const int on = upright ? std::clamp<int>(at, thumb.top, thumb.bottom - 1) : std::clamp<int>(at, thumb.left, thumb.right - 1);
            m.lParam = upright ? MAKELPARAM((thumb.left + thumb.right) / 2, on) : MAKELPARAM(on, (thumb.top + thumb.bottom) / 2);
        }
    }
    return CallNextHookEx(nullptr, code, removed, l);
}

// The loop of the dialog opened last takes keys such as Tab and Escape for itself only. The others get theirs here.
LRESULT CALLBACK shareKeys(int code, WPARAM removed, LPARAM l) {
    auto& m = *reinterpret_cast<MSG*>(l);
    if (code == HC_ACTION && removed == PM_REMOVE && m.message >= WM_KEYFIRST && m.message <= WM_KEYLAST && isForDialog(m)) m.message = WM_NULL;
    if (code == HC_ACTION && removed == PM_REMOVE && g_dialogs.size() > 1 && m.message >= WM_KEYFIRST && m.message <= WM_KEYLAST) {
        const HWND window = GetAncestor(m.hwnd, GA_ROOT);
        wchar_t name[8] = {};
        GetClassNameW(window, name, 8);
        if (!lstrcmpW(name, L"#32770") && IsDialogMessageW(window, &m)) m.message = WM_NULL;
    }
    return CallNextHookEx(nullptr, code, removed, l);
}

// Components that show something expect to be told that the player has started.
std::atomic<bool> g_started{false};
template <class F> void guarded(F f) { try { f(); } catch (std::exception const& e) { fprintf(stderr, "component: %s\n", e.what()); } }
void announceStart() {
    if (g_started.exchange(true)) return;
    for (const uint32_t stage : {init_stages::before_config_read, init_stages::after_config_read, init_stages::before_library_init, init_stages::after_library_init, init_stages::before_ui_init})
        for (auto s : init_stage_callback::enumerate()) guarded([&] { s->on_init_stage(stage); });
    for (auto s : initquit::enumerate()) guarded([&] { s->on_init(); });
    for (auto s : init_stage_callback::enumerate()) guarded([&] { s->on_init_stage(init_stages::after_ui_init); });
}
void announceEnd() {
    playerGone();
    if (!g_started.exchange(false)) return;
    for (auto s : initquit::enumerate()) guarded([&] { s->on_quit(); });
    saveConfig();
    endTasks();
}

void configure(uint32_t id, uint32_t stage) {
    if (!windowsOf(stage).empty()) throw RequestError("the settings of this DSP are already open");
    dsp_preset_impl preset = stagePreset(stage);
    auto entry = dsp_entry::g_get_interface(preset.get_owner());
    if (entry.is_empty() || !entry->have_config_popup()) throw RequestError("this DSP has no settings");
    const auto before = openWindows();
    g_dialogs.push_back({stage, before});
    struct Guard { ~Guard() { g_dialogs.pop_back(); } } guard;
    DialogCallback callback(stage);
    entry->show_config_popup_v2_(preset, g_window, callback); // usually modal, but pumps messages
    waitForWindows(before);
    saveConfig(); // what it keeps apart from the preset, such as where the window was
    sendPreset(Msg::Preset, id, stage, stagePreset(stage));
}

metadb_handle_list readTracks(Reader& r) { // and what is known of them
    metadb_handle_list tracks;
    for (uint32_t n = r.count(12); n; --n) {
        TrackData t;
        get(r, t);
        tracks.add_item(trackAt(t.path.c_str(), t.subsong));
        if (!t.known) continue;
        file_info_impl info;
        fill(info, t);
        learn(tracks[tracks.get_count() - 1], info);
    }
    return tracks;
}

// ---- Decoding ----

struct DecodeJob { Request request; std::vector<input_entry::ptr> inputs; }; // inputs: OpenInput only
Queue<DecodeJob> g_decodeQueue;
struct ArtworkJob { Request request; std::vector<album_art_extractor::ptr> from; };
Queue<ArtworkJob> g_artworkQueue;
// Requests about files, if their component is loaded
bool toOwnThread(const Request& q) {
    if (q.type != Msg::OpenInput && q.type != Msg::ListFolder && q.type != Msg::FindArtwork) return false;
    const Component* c = nullptr;
    try { c = loaded(Reader(q.payload).str()); } catch (ProtocolError const&) {} // the main thread will complain
    if (!c) return false;
    if (q.type == Msg::FindArtwork) g_artworkQueue.push({q, c->pictures}); else g_decodeQueue.push({q, c->inputs});
    return true;
}

void handleOnMain(const Request& q) {
    Reader r(q.payload);
    Writer w;
    switch (q.type) {
    case Msg::Hello:
        r.u32(); // the client decides whether the versions match
        w.u32(kVersion);
        w.u32(uint32_t(sizeof(void*) * 8));
        w.str("component-worker 0.2");
        send(Msg::Hello, q.id, w.data);
        return;
    case Msg::ListDsps: {
        auto& entries = component(r.str()).dsps;
        w.u32(uint32_t(entries.size()));
        for (auto& e : entries) {
            GUID g = e->get_guid();
            pfc::string8 name;
            e->get_name(name);
            dsp_preset_impl preset;
            if (!e->get_default_preset(preset)) { preset.set_owner(g); preset.set_data(nullptr, 0); }
            w.raw(&g, sizeof g);
            w.str(name.c_str());
            w.u32(e->have_config_popup());
            w.blob(toBytes(preset));
        }
        send(Msg::DspList, q.id, w.data);
        return;
    }
    case Msg::SetChain: {
        if (!g_dialogs.empty()) throw RequestError("close the settings dialog first");
        dsp_chain_config_impl chain;
        std::vector<bool> off;
        for (uint32_t n = r.count(12); n; --n) {
            std::string path = r.str();
            dsp_preset_impl preset;
            fromBytes(preset, r.blob());
            off.push_back(r.u32() != 0);
            bool found = false;
            for (auto& e : component(path).dsps) found |= e->get_guid() == preset.get_owner();
            if (!found) throw RequestError("the component does not contain this DSP");
            chain.add_item(preset);
        }
        r.end();
        {
            std::lock_guard<std::mutex> lock(g_chainMutex);
            g_chain.copy(chain);
            g_off = off;
            g_chainDirty = g_chainReplaced = true;
        }
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::GetPreset: {
        uint32_t stage = r.u32();
        sendPreset(Msg::Preset, q.id, stage, stagePreset(stage));
        return;
    }
    case Msg::SetPreset: {
        uint32_t stage = r.u32();
        dsp_preset_impl preset;
        fromBytes(preset, r.blob());
        setStagePreset(stage, preset);
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Configure:
        configure(q.id, r.u32());
        return;
    case Msg::ListInputs: {
        auto& c = component(r.str());
        w.u32(uint32_t(c.inputs.size()));
        for (auto& e : c.inputs) {
            GUID g = e->get_guid_();
            const char* name = e->get_name_();
            w.raw(&g, sizeof g);
            w.str(name ? name : "");
        }
        std::vector<std::string> masks;
        for (auto& t : c.fileTypes) {
            for (unsigned i = 0, n = t->get_count(); i < n; ++i) {
                pfc::string8 mask;
                if (t->get_mask(i, mask)) masks.push_back(mask.c_str());
            }
        }
        w.u32(uint32_t(masks.size()));
        for (auto& m : masks) w.str(m);
        send(Msg::InputList, q.id, w.data);
        return;
    }
    case Msg::RaiseWindow: {
        const uint32_t stage = r.u32(), page = r.u32();
        r.end();
        raiseWindows(stage);
        showSettingsTab(page);
        send(Msg::Ok, q.id, {});
        return;
    }
    case Msg::CloseWindow: {
        const uint32_t stage = r.u32();
        r.end();
        for (HWND w : windowsOf(stage)) if (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) PostMessageW(w, WM_CLOSE, 0, 0);
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::ListSettings: {
        const Settings& settings = component(r.str()).settings;
        const size_t count = settings.names().size();
        w.u32(uint32_t(count));
        for (size_t i = 0; i < count; ++i) {
            const auto place = settings.place(i);
            w.u32(uint32_t(place.size()));
            for (auto& p : place) w.str(p);
        }
        send(Msg::SettingsList, q.id, w.data);
        return;
    }
    case Msg::OpenSettings: {
        const Settings settings = component(r.str()).settings;
        const std::string title = r.str();
        const uint32_t page = r.u32();
        r.end();
        if (settings.names().empty()) throw RequestError("this component has no settings");
        if (!g_dialogs.empty()) throw RequestError("a settings dialog is already open");
        g_dialogs.push_back({0, openWindows()});
        struct Guard { ~Guard() { g_dialogs.pop_back(); } } guard;
        const Talking talking;
        announceStart(); // some pages list what the component only knows from then on, and would save that there is none
        settings.show(title, g_window, page);
        w.u32(saveConfig());
        send(Msg::SettingsClosed, q.id, w.data);
        return;
    }
    case Msg::ShowPage: {
        const Settings& settings = component(r.str()).settings;
        const uint32_t page = r.u32(), width = r.u32(), height = r.u32();
        r.end();
        if (page >= settings.names().size()) throw RequestError("this component has no such page");
        announceStart(); // see OpenSettings
        const SIZE least = showMirror(settings, page, {LONG(std::min(width, kMaxPage)), LONG(std::min(height, kMaxPage))});
        w.u32(uint32_t(least.cx)); w.u32(uint32_t(least.cy));
        send(Msg::PageShown, q.id, w.data);
        return;
    }
    case Msg::PageInput: {
        PageInput input;
        get(r, input);
        r.end();
        mirrorInput(input);
        return;
    }
    case Msg::ApplyPages:
        applyMirror();
        w.u32(saveConfig());
        send(Msg::SettingsClosed, q.id, w.data);
        return;
    case Msg::ResetPage:
        resetMirror();
        send(Msg::Ok, q.id);
        return;
    case Msg::SetColours: {
        Colours colours;
        get(r, colours);
        r.end();
        useColours(colours);
        recolourPanel(colours.dark);
        return; // no reply
    }
    case Msg::SetScreen: {
        Screen screen;
        get(r, screen);
        r.end();
        useScreen(screen.x, screen.y, g_window);
        keepInFront(screen.used);
        return; // no reply
    }
    case Msg::ListViewers: {
        const std::string path = r.str();
        const auto names = component(path).viewers.names();
        w.u32(uint32_t(names.size()));
        for (auto& n : names) w.str(n);
        w.str(folderOf(path));
        send(Msg::ViewerList, q.id, w.data);
        return;
    }
    case Msg::ListVisuals: {
        const auto& visuals = component(r.str()).visuals;
        r.end();
        if (!visuals.commands.empty()) announceStart(); // some, as Shpeck, only find out then which there are
        const auto all = visuals.list();
        w.u32(uint32_t(all.size()));
        for (auto& v : all) { w.str(v.id); w.str(v.name); w.u32(!v.panel ? 0 : v.visual ? 1 : 2); }
        send(Msg::VisualList, q.id, w.data);
        return;
    }
    case Msg::OpenVisual: {
        const auto& c = component(r.str());
        const std::string id = r.str();
        r.end();
        if (!g_dialogs.empty()) throw RequestError("a window is already open");
        const auto before = openWindows();
        g_dialogs.push_back({0, before});
        struct Guard { ~Guard() { g_dialogs.pop_back(); } } guard;
        const Talking talking;
        announceStart();
        listenToPlayer(c.listeners);
        c.visuals.open(id);
        waitForWindows(before);
        saveConfig();
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::ListCommands: {
        const auto all = component(r.str()).commands.list();
        r.end();
        w.u32(uint32_t(all.size()));
        for (auto& c : all) put(w, c);
        send(Msg::CommandList, q.id, w.data);
        return;
    }
    case Msg::ListEntries: {
        const auto& c = component(r.str());
        const std::string id = r.str();
        const metadb_handle_list tracks = readTracks(r);
        r.end();
        announceStart();
        put(w, c.commands.entries(id, tracks));
        send(Msg::EntryList, q.id, w.data);
        return;
    }
    case Msg::RunCommand: { // others may run meanwhile, each inside the message loop of the one before
        const auto& c = component(r.str());
        const std::string id = r.str();
        const metadb_handle_list tracks = readTracks(r);
        MenuWay way;
        get(r, way);
        r.end();
        const auto before = openWindows();
        g_dialogs.push_back({0, before});
        struct Guard { ~Guard() { g_dialogs.pop_back(); } } guard;
        const Talking talking;
        announceStart();
        c.commands.run(id, tracks, way);
        waitForWindows(before, true);
        saveConfig();
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Film: {
        r.end();
        beginFilm();
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::FilmFrom: {
        const uint32_t rate = r.u32(), width = r.u32(), height = r.u32();
        const std::string file = r.str();
        r.end();
        if (!file.empty()) shareFilm(file, size_t(width) * height * 4);
        sizePanel({LONG(std::min(width, kMaxPage)), LONG(std::min(height, kMaxPage))});
        filmFrom(rate);
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::ShowPanel: {
        const auto& c = component(r.str());
        const std::string id = r.str();
        const Bytes settings = r.blob();
        const uint32_t width = r.u32(), height = r.u32();
        const std::string file = r.str();
        const uint32_t number = r.u32();
        r.end();
        announceStart();
        listenToPlayer(c.listeners);
        const SIZE least = c.visuals.show(id, settings, {LONG(std::min(width, kMaxPage)), LONG(std::min(height, kMaxPage))}, file, number);
        w.u32(uint32_t(least.cx)); w.u32(uint32_t(least.cy));
        send(Msg::PageShown, q.id, w.data);
        return;
    }
    case Msg::ListVersions: {
        const auto& versions = component(r.str()).versions;
        r.end();
        w.u32(uint32_t(versions.size()));
        for (auto& v : versions) {
            pfc::string8 name, version, about;
            v->get_component_name(name);
            v->get_component_version(version);
            v->get_about_message(about);
            w.str(name.c_str());
            w.str(version.c_str());
            w.str(about.c_str());
        }
        send(Msg::VersionList, q.id, w.data);
        return;
    }
    case Msg::OpenViewer: {
        const Viewers viewers = component(r.str()).viewers;
        const std::string name = r.str(), title = r.str();
        r.end();
        if (!g_dialogs.empty()) throw RequestError("a window is already open");
        const auto before = openWindows();
        g_dialogs.push_back({0, before});
        struct Guard { ~Guard() { g_dialogs.pop_back(); } } guard;
        const Talking talking;
        announceStart();
        viewers.show(name, title);
        waitForWindows(before); // its own, and others that are still at work
        saveConfig();
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::SetPlayer: {
        PlayerState state;
        get(r, state);
        r.end();
        if (!state.on) soundOver();
        usePlayer(std::move(state));
        return; // no reply
    }
    case Msg::TagsAnswered: {
        const uint32_t number = r.u32(), result = r.u32();
        r.end();
        tagsAnswered(number, result);
        return; // no reply
    }
    case Msg::Listens: {
        const bool any = !component(r.str()).listeners.empty();
        r.end();
        if (!any) throw RequestError("the component does not care what is played");
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Listen: {
        const auto& c = component(r.str());
        r.end();
        announceStart();
        listenToPlayer(c.listeners);
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Plays: {
        auto& inputs = component(r.str()).inputs;
        const std::string path = r.str();
        r.end();
        const auto extension = pfc::string_extension(path.c_str());
        if (std::none_of(inputs.begin(), inputs.end(), [&](auto& e) { return e->is_our_path(path.c_str(), extension); })) throw RequestError("the component does not play this");
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::ListFolder:
    case Msg::OpenInput: // components load on this thread, files open on the decode thread
        component(r.str());
        toOwnThread(q);
        return;
    case Msg::FindArtwork:
        component(r.str());
        toOwnThread(q);
        return;
    default:
        throw RequestError("unknown request");
    }
}

// Exceptions stay inside the process: the peer only ever sees an Error reply.
// Hard faults are not caught. They end the process, and the client recovers.
template <class F> void guarded(const Request& q, F f) {
    try { f(q); }
    catch (std::exception const& e) { sendError(q.id, e.what()); }
    catch (...) { sendError(q.id, "component threw an unknown exception"); }
}

// ---- Artwork thread ----

class TimeLimit : public abort_callback {
    HANDLE over_ = CreateWaitableTimerW(nullptr, TRUE, nullptr); // stays signalled

public:
    explicit TimeLimit(int seconds) {
        LARGE_INTEGER t;
        t.QuadPart = -10'000'000LL * seconds;
        SetWaitableTimer(over_, &t, 0, nullptr, nullptr, FALSE);
    }
    ~TimeLimit() { CloseHandle(over_); }
    bool is_aborting() const override { return WaitForSingleObject(over_, 0) == WAIT_OBJECT_0; }
    abort_callback_event get_abort_event() const override { return over_; }
};

void artworkThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        ArtworkJob job = g_artworkQueue.pop();
        guarded(job.request, [&](const Request& q) {
            Reader r(q.payload);
            r.str(); // the component, already loaded
            const std::string address = r.str();
            r.end();
            pfc::string8 path;
            filesystem::g_get_canonical_path(address.c_str(), path);
            const auto extension = pfc::string_extension(path);
            Bytes picture;
            for (auto& e : job.from) {
                if (!e->is_our_path(path, extension)) continue;
                try {
                    TimeLimit limit(15);
                    const album_art_data_ptr found = e->open(nullptr, path, limit)->query(album_art_ids::cover_front, limit);
                    const auto bytes = static_cast<const uint8_t*>(found->data());
                    if (found->size() < kMaxPayload - 4) picture.assign(bytes, bytes + found->size());
                } catch (exception_album_art_not_found const&) {}
                break;
            }
            Writer w;
            w.blob(picture);
            send(Msg::Artwork, q.id, w.data);
        });
    }
}

// ---- Decode thread ----

Chunk toWire(const audio_chunk& c) {
    Chunk o{c.get_srate(), c.get_channels(), c.get_channel_config(), {}};
    o.samples.assign(c.get_data(), c.get_data() + c.get_sample_count() * c.get_channels());
    return o;
}

// Adds the file a component could not find, such as the library that a .miniusf refers to.
template <class F> auto explainMissing(F f) {
    takeMissingFile();
    try { return f(); }
    catch (std::exception const& e) {
        std::string missing = takeMissingFile();
        if (missing.empty()) throw;
        if (missing.size() > 2 && (missing[0] == 'Z' || missing[0] == 'z') && missing[1] == ':') { // the Linux root
            missing.erase(0, 2);
            for (char& ch : missing) if (ch == '\\') ch = '/';
        }
        throw RequestError(std::string(e.what()) + " (file not found: " + missing + ")");
    }
}

// redirects: whether it may only know the way to the music
template <class Reader> service_ptr_t<Reader> openInput(const std::vector<input_entry::ptr>& inputs, const char* path, bool& redirects) {
    const auto extension = pfc::string_extension(path);
    pfc::list_t<input_entry::ptr> matches;
    for (auto& e : inputs) if (e->is_our_path(path, extension)) matches.add_item(e);
    if (!matches.get_count()) throw RequestError("the component does not handle this kind of file");
    redirects = false;
    for (size_t i = 0; i < matches.get_count(); ++i) redirects |= matches[i]->is_redirect();
    service_ptr_t<Reader> d;
    d ^= input_entry::g_open_from_list(matches, Reader::class_guid, nullptr, path, nullptr, fb2k::noAbort);
    return d;
}

// A folder that only the component knows, with everything in it
class Folder : public directory_callback_v3 {
    std::vector<std::string> folders_, files_;
    std::string address_;

    bool on_entry(filesystem*, const char* path, t_filestats2 const& stats, abort_callback&) override {
        (stats.is_folder() ? folders_ : files_).push_back(path);
        return true;
    }

public:
    bool look(const std::string& address) { // false if nobody knows it
        files_.clear();
        address_ = address;
        pfc::string8 full;
        filesystem::g_get_canonical_path(address.c_str(), full);
        filesystem_v3::ptr fs;
        if (const auto any = filesystem::tryGet(full); any.is_empty() || matchProtocol(full, "file") || !(fs &= any)) return false;
        std::set<std::string> seen;
        folders_ = {full.get_ptr()};
        while (!folders_.empty()) {
            const std::string at = std::move(folders_.back());
            folders_.pop_back();
            if (seen.insert(at).second) fs->list_directory_v3(at.c_str(), *this, listMode::files | listMode::folders, fb2k::noAbort);
        }
        return true;
    }
    const std::string& address() const { return address_; }
    size_t size() const { return files_.size(); }
    TrackData read(size_t n, const std::vector<input_entry::ptr>& inputs) const {
        TrackData t;
        t.path = files_[n];
        t.known = true;
        try {
            bool redirects;
            const auto reader = openInput<input_info_reader>(inputs, t.path.c_str(), redirects);
            file_info_impl info;
            reader->get_info(reader->get_subsong(0), info, fb2k::noAbort);
            describe(t, info);
        } catch (std::exception const&) {} // its name tells enough to find it
        return t;
    }
};

void decodeThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Input { input_decoder::ptr decoder; uint32_t subsong, flags; bool ended; };
    std::map<uint32_t, Input> open;
    uint32_t nextHandle = 1;
    Folder folder;
    for (;;) {
        DecodeJob job = g_decodeQueue.pop();
        guarded(job.request, [&](const Request& q) {
            Reader r(q.payload);
            Writer w;
            if (q.type == Msg::ListFolder) { // in parts, as it may be long
                r.str();
                const std::string address = r.str();
                const uint32_t from = r.u32();
                r.end();
                const bool known = (from && folder.address() == address) || folder.look(address);
                const size_t end = known ? pfc::min_t<size_t>(folder.size(), size_t(from) + 1000) : from;
                w.u32(known ? uint32_t(folder.size()) : kEnd);
                w.u32(uint32_t(end > from ? end - from : 0));
                for (size_t i = from; i < end; ++i) put(w, folder.read(i, job.inputs));
                send(Msg::FolderList, q.id, w.data);
                return;
            }
            if (q.type == Msg::OpenInput) {
                r.str(); // the component, already loaded
                std::string file = r.str();
                uint32_t subsong = r.u32(), flags = r.u32();
                r.end();
                pfc::string8 path;
                filesystem::g_get_canonical_path(file.c_str(), path);
                bool redirects = false;
                takeElsewhere();
                auto d = explainMissing([&] { return openInput<input_decoder>(job.inputs, path, redirects); });
                const uint32_t count = d->get_subsong_count();
                if (subsong >= count) throw RequestError("no such subsong");
                subsong = d->get_subsong(subsong); // position to the decoder's own number
                file_info_impl info;
                explainMissing([&] {
                    d->get_info(subsong, info, fb2k::noAbort);
                    d->initialize(subsong, flags, fb2k::noAbort);
                });

                auto elsewhere = takeElsewhere();
                if (!redirects) elsewhere.reset();

                TrackData about;
                describe(about, info);
                w.u32(elsewhere ? 0 : nextHandle);
                w.u32(count);
                w.u32(d->can_seek());
                for (double v : {about.length, about.trackGain, about.albumGain, about.trackPeak, about.albumPeak}) w.f64(v);
                put(w, about.tech);
                put(w, about.tags);
                w.str(elsewhere ? elsewhere->where : "");
                w.str(elsewhere ? elsewhere->headers : "");
                if (!elsewhere) open[nextHandle++] = {d, subsong, flags, false};
                send(Msg::InputOpened, q.id, w.data);
                return;
            }
            auto it = open.find(r.u32());
            if (it == open.end()) throw RequestError("no such open file");
            auto& d = it->second.decoder;
            if (q.type == Msg::ReadInput) {
                const uint32_t wanted = r.u32();
                r.end();
                std::vector<Chunk> output;
                size_t frames = 0, samples = 0;
                audio_chunk_impl c;
                do {
                    c.reset(); // some decoders report the end by leaving the chunk empty
                    if (!d->run(c, fb2k::noAbort)) { it->second.ended = true; break; }
                    if (c.is_empty()) continue;
                    output.push_back(toWire(c));
                    frames += output.back().frames();
                    samples += output.back().samples.size();
                } while (frames < wanted && samples < (kMaxPayload / sizeof(double)) / 4);
                w.f64(0);
                w.chunks(output);
                send(Msg::Audio, q.id, w.data);
            } else if (q.type == Msg::SeekInput) {
                const double seconds = r.f64();
                r.end();
                if (!d->can_seek()) throw RequestError("this file cannot seek");
                // Some decoders stay at the end once they reach it, whatever they are told to seek to.
                if (it->second.ended) d->initialize(it->second.subsong, it->second.flags, fb2k::noAbort);
                it->second.ended = false;
                d->seek(seconds, fb2k::noAbort);
                send(Msg::Ok, q.id);
            } else {
                r.end();
                open.erase(it);
                send(Msg::Ok, q.id);
            }
        });
    }
}

// ---- Audio thread ----

Queue<Request> g_audioQueue;

void audioThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    dsp_manager manager;
    for (;;) {
        Request request = g_audioQueue.pop();
        guarded(request, [&](const Request& q) {
            if (q.type == Msg::Reset) {
                manager.close(); // instances are rebuilt from the stored chain on the next block
                send(Msg::Ok, q.id);
                return;
            }
            Reader r(q.payload);
            uint32_t flags = r.u32();
            auto input = r.chunks();
            r.end();
            {
                std::lock_guard<std::mutex> lock(g_chainMutex);
                if (g_chainReplaced) manager.close();
                if (g_chainDirty) {
                    dsp_chain_config_impl on;
                    for (size_t i = 0; i < g_chain.get_count(); ++i) if (!g_off[i]) on.add_item(g_chain.get_item(i));
                    manager.set_config(on);
                }
                g_chainDirty = g_chainReplaced = false;
            }
            dsp_chunk_list_impl list;
            for (auto& c : input) {
                std::vector<audio_sample> samples(c.samples.begin(), c.samples.end());
                unsigned mask = c.channelMask ? c.channelMask : audio_chunk::g_guess_channel_config(c.channels);
                list.add_item()->set_data(samples.data(), c.frames(), c.channels, c.rate, mask);
            }
            unsigned sdkFlags = (flags & kEndOfTrack ? dsp::END_OF_TRACK : 0) | (flags & kFlush ? dsp::FLUSH : 0);
            double latency = manager.run(&list, dsp_track_t(), sdkFlags, fb2k::noAbort);

            std::vector<Chunk> output;
            for (t_size i = 0; i < list.get_count(); ++i) if (list.get_item(i)->get_channels() && list.get_item(i)->get_srate()) output.push_back(toWire(*list.get_item(i))); // some leave empty ones
            Writer w;
            w.f64(latency);
            w.chunks(output);
            send(Msg::Audio, q.id, w.data);
        });
    }
}

void readerThread() {
    for (;;) {
        Header h;
        if (!readAll(&h, sizeof h)) break;
        if (h.magic != kMagic || h.size > kMaxPayload) { fprintf(stderr, "bad frame\n"); break; }
        auto q = std::make_unique<Request>(Request{Msg(h.type), h.id, Bytes(h.size)});
        if (h.size && !readAll(q->payload.data(), h.size)) break;
        if (q->type == Msg::Quit) break;
        if (uint32_t kind; q->type == Msg::PageInput && q->payload.size() >= sizeof kind) { // at once, as the main thread may wait for this
            memcpy(&kind, q->payload.data(), sizeof kind);
            if (kind == PageInput::Drawn || kind == PageInput::Size) wantDrawing(true);
        }
        if (q->type == Msg::Process || q->type == Msg::Reset) {
            g_audioQueue.push(std::move(*q));
        } else if (q->type == Msg::Sound) {
            guarded(*q, [](const Request& q) {
                Reader r(q.payload);
                SoundData data;
                get(r, data);
                r.end();
                stallHeard(data.running);
                useSound(std::move(data));
            });
        } else if (q->type == Msg::FilmStep) {
            guarded(*q, [](const Request& q) {
                Reader r(q.payload);
                const uint32_t number = r.u32();
                SoundData data;
                get(r, data);
                r.end();
                filmStep(number, std::move(data));
            });
        } else if (q->type == Msg::SetPlayer && takeEntries(q->payload)) {
        } else if (q->type == Msg::Answer) {
            guarded(*q, [](const Request& q) {
                Reader r(q.payload);
                SourceAnswer a;
                get(r, a);
                r.end();
                answered(std::move(a));
            });
        } else if (toOwnThread(*q)) { // this thread and the main one, which a window may keep busy, have no part in it
        } else if (q->type == Msg::ReadInput || q->type == Msg::SeekInput || q->type == Msg::CloseInput) {
            g_decodeQueue.push({std::move(*q), {}});
        } else if (PostMessageW(g_window, WM_REQUEST, 0, (LPARAM)q.get())) {
            q.release();
        }
    }
    // The player is gone or asked us to stop. Components that were told of the start hear of the end, if
    // they are quick. Their teardown is a common source of crashes, so skip that.
    if (g_started && !filmRuns()) {
        const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (PostMessageW(g_window, WM_END, 0, LPARAM(done))) WaitForSingleObject(done, 1500);
    }
    TerminateProcess(GetCurrentProcess(), 0);
}

LRESULT CALLBACK windowProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_REQUEST) {
        std::unique_ptr<Request> q(reinterpret_cast<Request*>(lp));
        guarded(*q, handleOnMain);
        return 0;
    }
    if (m == WM_CALLBACKS) { runCallbacks(); return 0; }
    if (m == WM_END) { announceEnd(); SetEvent(HANDLE(lp)); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

void tellMissing() { // the likeliest reason: many components do not expect that the player lacks something
    const GUID g = g_missing;
    if (g != pfc::guid_null) fprintf(stderr, "worker: what a component asked for last, and is not here: %s\n", pfc::print_guid(g).get_ptr());
}
void __cdecl onAbort(int) {
    fputs("worker: a component gave up\n", stderr);
    tellMissing();
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 71);
}

// The calls that led there, for the console: components do not come with more than that
void tellCalls(const CONTEXT& at) {
    std::string all;
    for (const void* p : callsFrom(at, 16)) all += (all.empty() ? "" : " < ") + placeOf(p);
    fprintf(stderr, "worker: called by %s\n", all.c_str());
}
// How the SDK ends a component that finds something wrong. It handles that itself, so this is told before
LONG CALLBACK onGivingUp(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == 0xAA67913C) tellCalls(*e->ContextRecord);
    return EXCEPTION_CONTINUE_SEARCH;
}

// A component gave a function of the C runtime something that it does not take, such as a path for which there is no room.
// The runtime would end the process. With this it returns an error instead, and what was asked for is not done
void __cdecl onMisuse(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    static std::atomic<int> times{0};
    if (++times > 5) return;
    CONTEXT here = {};
    here.ContextFlags = CONTEXT_FULL;
    RtlCaptureContext(&here);
    fprintf(stderr, "worker: a component made a mistake, such as with a very long path, and goes on\n");
    tellCalls(here);
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
    static std::atomic<DWORD> crashed{0};
    if (crashed.exchange(GetCurrentThreadId()) == GetCurrentThreadId()) TerminateProcess(GetCurrentProcess(), 70); // in here, as after damage to the memory
    fprintf(stderr, "worker crashed: 0x%08lX at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    if (e->ExceptionRecord->ExceptionCode != 0xAA67913C && e->ExceptionRecord->ExceptionCode != EXCEPTION_STACK_OVERFLOW) tellCalls(*e->ContextRecord);
    tellMissing();
    TerminateProcess(GetCurrentProcess(), 70); // skip the Wine debugger, which would delay recovery
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

std::string placeOf(const void* address) { // as "file.dll+1234"
    HMODULE m = nullptr;
    char name[MAX_PATH] = {};
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(address), &m) || !GetModuleFileNameA(m, name, MAX_PATH)) return "?";
    const char* file = strrchr(name, '\\');
    char offset[32];
    snprintf(offset, sizeof offset, "+%zx", size_t(static_cast<const char*>(address) - reinterpret_cast<const char*>(m)));
    return (file ? file + 1 : name) + std::string(offset);
}
static int unwind(const CONTEXT& at, const void** out, int most) { // the stack may be damaged, or of a thread that goes on meanwhile
    int n = 0;
#ifdef _WIN64
    CONTEXT c = at;
    __try {
        while (n < most && c.Rip) {
            out[n++] = reinterpret_cast<const void*>(c.Rip);
            DWORD64 base = 0, frame = 0;
            void* data = nullptr;
            if (auto* f = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &data, &frame, nullptr);
            else { c.Rip = *reinterpret_cast<const DWORD64*>(c.Rsp); c.Rsp += 8; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
#else
    if (most > 0) out[n++] = reinterpret_cast<const void*>(at.Eip);
#endif
    return n;
}
std::vector<const void*> callsFrom(const CONTEXT& at, int most) {
    std::vector<const void*> out(size_t(most), nullptr);
    out.resize(size_t(unwind(at, out.data(), most)));
    return out;
}
DWORD mainThread() { return GetWindowThreadProcessId(g_window, nullptr); }

// Window managers may ignore a window that merely asks for it, but not one that is restored, or kept above others. Not both: KWin
// then sometimes does not show it at all
void toFront(HWND w) {
    if (putInFront(w)) {
        ShowWindow(w, SW_SHOW); // it may be new
        SetForegroundWindow(w);
        return;
    }
    if (!IsIconic(w)) ShowWindow(w, SW_MINIMIZE); // hiding it instead would lose its place and size
    ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
}

std::vector<std::string> placeOfPage(const GUID& page) {
    std::lock_guard<std::mutex> lock(g_componentsMutex);
    for (auto& [path, c] : g_components)
        for (size_t i = 0; i < c.settings.pages.size(); ++i)
            if (c.settings.pages[i]->get_guid() == page) return c.settings.place(i);
    return {};
}
void sendEvent(Msg type, const Bytes& payload) { send(type, 0, payload); }

void sendFilmDrawn(uint32_t number, uint32_t width, uint32_t height, const std::function<void(uint32_t*)>& fill) { // a FilmPicture, right to where it goes
    static uint32_t next = 0; // only the thread of the film is here
    static std::vector<uint32_t> room; // unless there is the file
    const uint32_t mine = next++ % kFilmPlaces;
    size_t size = fill ? size_t(width) * height * 4 : 0;
    const bool shared = g_filmPlaces && size && size == g_filmSize;
    if (size && !shared) room.resize(size / 4);
    if (size) fill(shared ? reinterpret_cast<uint32_t*>(g_filmPlaces + mine * size) : room.data());
    if (shared) size = 0;
    const struct { Header h; uint32_t about[5]; } front = {makeHeader(Msg::FilmDrawn, 0, 20 + size), {number, width, height, shared ? mine + 1 : 0, uint32_t(size)}};
    std::lock_guard<std::mutex> lock(g_outMutex);
    writeAll(&front, sizeof front);
    writeAll(room.data(), size);
}
void postState(const PlayerState& state) {
    Writer w;
    put(w, state);
    auto q = std::make_unique<Request>(Request{Msg::SetPlayer, 0, std::move(w.data)});
    if (PostMessageW(g_window, WM_REQUEST, 0, LPARAM(q.get()))) q.release();
}
void sendCommand(const PlayerCommand& command) {
    Writer w;
    put(w, command);
    send(Msg::Command, 0, w.data);
}

// Does the work in a new process, and ends with it. The player notices nothing
std::optional<int> startAnew() {
    const wchar_t kOnce[] = L"LUVAR_STARTED_ANEW";
    if (GetEnvironmentVariableW(kOnce, nullptr, 0)) return {};
    SetEnvironmentVariableW(kOnce, L"1");
    wchar_t file[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, file, MAX_PATH - 1)) return {};
    STARTUPINFOW with = {sizeof with};
    with.dwFlags = STARTF_USESTDHANDLES;
    const std::pair<HANDLE*, DWORD> all[] = {{&with.hStdInput, STD_INPUT_HANDLE}, {&with.hStdOutput, STD_OUTPUT_HANDLE}, {&with.hStdError, STD_ERROR_HANDLE}};
    for (auto& [to, which] : all) SetHandleInformation(*to = GetStdHandle(which), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    PROCESS_INFORMATION other = {};
    if (!CreateProcessW(file, nullptr, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &with, &other)) return {};
    for (auto& [handle, which] : all) if (which != STD_ERROR_HANDLE) CloseHandle(*handle); // or the player would not see that they are closed
    WaitForSingleObject(other.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(other.hProcess, &code);
    return int(code);
}

int main() {
    if (compilesShaders()) return compileShaders();
    if (chooseFonts()) if (const auto code = startAnew()) return *code;
    // Keep the protocol pipe private, so a component that prints cannot corrupt it.
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE self = GetCurrentProcess();
    if (!DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &g_out, 0, FALSE, DUPLICATE_SAME_ACCESS)) return 1;
    _dup2(2, 1);
    SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE));
    setvbuf(stderr, nullptr, _IONBF, 0);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(onCrash);
    AddVectoredExceptionHandler(1, onGivingUp);
    // A component that gives up would end the process in an orderly way, which waits forever for its other threads
    signal(SIGABRT, onAbort);
    _set_invalid_parameter_handler(onMisuse);
    if (const HMODULE theirs = LoadLibraryW(L"ucrtbase.dll")) { // which has a list of its own
        if (const auto set = reinterpret_cast<decltype(&signal)>(GetProcAddress(theirs, "signal"))) set(SIGABRT, onAbort);
        if (const auto set = reinterpret_cast<decltype(&_set_invalid_parameter_handler)>(GetProcAddress(theirs, "_set_invalid_parameter_handler"))) set(onMisuse);
    }

    g_mainThread = GetCurrentThreadId();
    fasterTrees();
    OleInitialize(nullptr);
    // Components count on the player for these: without them, dialogs with a slider do not open
    INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_COOL_CLASSES | ICC_DATE_CLASSES | ICC_USEREX_CLASSES | ICC_LINK_CLASS};
    InitCommonControlsEx(&controls);
    LoadLibraryW(L"riched20.dll");
    fixSliders();
    SetWindowsHookExW(WH_GETMESSAGE, shareKeys, nullptr, GetCurrentThreadId());
    SetWindowsHookExW(WH_GETMESSAGE, easeSliders, nullptr, GetCurrentThreadId());
    WNDCLASSW wc = {};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ComponentWorker";
    RegisterClassW(&wc);
    // Never shown. It owns the dialogs, so centre it: dialogs open around their owner.
    int x = GetSystemMetrics(SM_CXSCREEN) / 2, y = GetSystemMetrics(SM_CYSCREEN) / 2;
    g_window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, x, y, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_window) { fprintf(stderr, "cannot create a window: is a display available?\n"); return 1; }

    foobar2000_client* own = foobar2000_get_interface(&g_api, wc.hInstance);
    own->set_library_path("", "worker");
    g_api.add(own->get_service_list());
    own->services_init(true);

    std::thread(audioThread).detach();
    std::thread(decodeThread).detach();
    std::thread(artworkThread).detach();
    std::thread(readerThread).detach();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (isFiltered(m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
