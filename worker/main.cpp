// Component worker: loads Windows audio components and serves them over the
// bridge protocol (docs/bridge-protocol.md). Runs under Wine.
//
// Derived from foobar-dsp-host, Copyright (c) 2026 Cody Williams, MIT License
// (LICENSE.foobar-dsp-host).
//
// Here is all that has to do with windows, and with how this process begins and ends. The rest is in worker.cpp.

#include <SDK/foobar2000.h>
#include <SDK/dsp.h>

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
#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../src/bridge/protocol.h"
#include "host.h"

using namespace lv::bridge;

namespace {

constexpr UINT WM_WORK = WM_APP + 1;

HWND g_window = nullptr;
DWORD g_mainThread = 0;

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
struct Dialog { uint32_t stage; std::set<HWND> before; }; // the windows that were there when it opened
std::vector<Dialog> g_dialogs; // open now, each inside the message loop of the one before. Main thread only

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

LRESULT CALLBACK windowProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_WORK) {
        const std::unique_ptr<std::function<void()>> what(reinterpret_cast<std::function<void()>*>(lp));
        (*what)();
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

void tellMissing() { // the likeliest reason: many components do not expect that the player lacks something
    const GUID g = lastMissing();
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
    std::vector<std::string> out;
    eachComponent([&](auto&, const Component& c) {
        const Settings& settings = c.windows.settings;
        for (size_t i = 0; i < settings.pages.size() && out.empty(); ++i) if (settings.pages[i]->get_guid() == page) out = settings.place(i);
    });
    return out;
}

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
    sendParts(&front, sizeof front, room.data(), size);
}

void collectWindows(ComponentWindows& to, foobar2000_client* client) {
    collect(client, to.settings.pages);
    collect(client, to.settings.advanced);
    collect(client, to.viewers.panels);
    collect(client, to.viewers.windows);
    collect(client, to.visuals.commands);
    auto& panels = to.viewers.panels;
    for (auto& p : panels) { // library viewers have windows of their own, and what holds other panels is ours
        const GUID kind = p->get_subclass();
        if (kind != ui_element_subclass_media_library_viewers && kind != ui_element_subclass_containers && p->is_user_addable()) to.visuals.panels.push_back(p);
    }
    std::vector<GUID> groups{mainmenu_groups::view_visualisations}; // and those in it
    std::vector<mainmenu_group::ptr> own;
    collect(client, own);
    for (auto& g : own) if (g->get_parent() == groups[0]) groups.push_back(g->get_guid());
    auto& commands = to.visuals.commands;
    commands.erase(std::remove_if(commands.begin(), commands.end(), [&](auto& m) { const GUID in = m->get_parent(); return std::none_of(groups.begin(), groups.end(), [&](auto& g) { return g == in; }); }), commands.end());
    panels.erase(std::remove_if(panels.begin(), panels.end(), [](auto& p) { return p->get_subclass() != ui_element_subclass_media_library_viewers; }), panels.end());
    auto& windows = to.viewers.windows;
    windows.erase(std::remove_if(windows.begin(), windows.end(), [](auto& v) { return !v->have_activate(); }), windows.end());
    auto& pages = to.settings.pages;
    pages.erase(std::remove_if(pages.begin(), pages.end(), [](auto& p) {
        service_ptr_t<preferences_page_v4> v4;
        return p->get_parent_guid() == preferences_page::guid_hidden || (p->service_query_t(v4) && v4->is_hidden());
    }), pages.end());
}

void handleOnPlatform(const Request& q) {
    Reader r(q.payload);
    Writer w;
    switch (q.type) {
    case Msg::Configure:
        configure(q.id, r.u32());
        return;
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
        const Settings& settings = component(r.str()).windows.settings;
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
        const Settings settings = component(r.str()).windows.settings;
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
        const Settings& settings = component(r.str()).windows.settings;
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
        const auto names = component(path).windows.viewers.names();
        w.u32(uint32_t(names.size()));
        for (auto& n : names) w.str(n);
        w.str(folderOf(path));
        send(Msg::ViewerList, q.id, w.data);
        return;
    }
    case Msg::ListVisuals: {
        const auto& visuals = component(r.str()).windows.visuals;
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
        c.windows.visuals.open(id);
        waitForWindows(before);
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
        const SIZE least = c.windows.visuals.show(id, settings, {LONG(std::min(width, kMaxPage)), LONG(std::min(height, kMaxPage))}, file, number);
        w.u32(uint32_t(least.cx)); w.u32(uint32_t(least.cy));
        send(Msg::PageShown, q.id, w.data);
        return;
    }
    case Msg::OpenViewer: {
        const Viewers viewers = component(r.str()).windows.viewers;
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
    default:
        throw RequestError("unknown request");
    }
}

bool takeAtOnce(Request& q) {
    if (uint32_t kind; q.type == Msg::PageInput && q.payload.size() >= sizeof kind) { // the main thread may wait for this
        memcpy(&kind, q.payload.data(), sizeof kind);
        if (kind == PageInput::Drawn || kind == PageInput::Size) wantDrawing(true);
    }
    if (q.type != Msg::FilmStep) return false;
    try {
        Reader r(q.payload);
        const uint32_t number = r.u32();
        SoundData data;
        get(r, data);
        r.end();
        filmStep(number, std::move(data));
    } catch (std::exception const& e) {
        Writer w;
        w.str(e.what());
        send(Msg::Error, q.id, w.data);
    }
    return true;
}
void soundCame(bool playing) { stallHeard(playing); }

// ---- What platform.h has to do with windows ----

fb2k::hwnd_t mainWindow() { return g_window; }
bool inMainThread() { return GetCurrentThreadId() == g_mainThread; }
void postToMain(std::function<void()> what) {
    auto one = std::make_unique<std::function<void()>>(std::move(what));
    if (PostMessageW(g_window, WM_WORK, 0, LPARAM(one.get()))) one.release();
}
bool pumpUntil(const std::function<bool()>& done) { // as while a dialog is open
    for (MSG m; !done();) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got <= 0) { if (!got) PostQuitMessage(int(m.wParam)); return false; }
        if (isFiltered(m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return true;
}
struct Opening::State {
    const std::set<HWND> before = openWindows();
    const Talking talking;
    State() { g_dialogs.push_back({0, before}); }
    ~State() { g_dialogs.pop_back(); }
};
Opening::Opening() : state_(std::make_shared<State>()) {}
void Opening::finish(std::function<void()> then) { // others run inside the message loop of this one
    waitForWindows(state_->before, true);
    then();
}
bool windowsOpen() { return !g_dialogs.empty(); }
void chainChanged() {}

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
    if (!takePipes()) return 1;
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

    startWorker();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (isFiltered(m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
