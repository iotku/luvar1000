// Windows in which a component shows a library of its own, and what may open from there: messages,
// questions, and the progress of longer work.

#include "host.h"
#include "window.h"

#include <SDK/configStore.h>
#include <SDK/popup_message.h>
#include <SDK/threaded_process.h>

#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

namespace {

std::string nameOf(const ui_element::ptr& e) { pfc::string8 s; e->get_name(s); return s.c_str(); }
std::string nameOf(const library_viewer::ptr& v) { const char* s = v->get_name(); return s ? s : ""; }

class PanelHost : public ui_element_instance_callback_v3 {
public:
    void on_min_max_info_change() override {}
    void on_alt_pressed(bool) override {}
    bool query_color(const GUID&, t_ui_color&) override { return false; } // those of Windows
    bool request_activation(service_ptr_t<ui_element_instance>) override { return true; }
    bool is_edit_mode_enabled() override { return false; }
    void request_replace(service_ptr_t<ui_element_instance>) override {}
    t_ui_font query_font_ex(const GUID&) override { return font(); }
    bool is_elem_visible(service_ptr_t<ui_element_instance>) override { return true; }
    t_size notify(ui_element_instance*, const GUID&, t_size, const void*, t_size) override { return 0; }
};

// A panel, alone in a window. Its place and the panel's own settings are kept.
class PanelWindow : public Handler {
    const GUID id_;
    ui_element_instance::ptr panel_;
    HWND inside_ = nullptr;

    std::string key(const char* what) const { return std::string("luvar.viewer.") + pfc::print_guid(id_).get_ptr() + "." + what; }

public:
    bool done = false;

    PanelWindow(const ui_element::ptr& element, const std::string& title) : id_(element->get_guid()) {
        // Without an owner, in front of which it would always stay
        create(wide(title.c_str()).c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, WS_EX_CONTROLPARENT, nullptr);
        const auto store = fb2k::configStore::get();
        const auto saved = store->getConfigBlob(key("panel").c_str());
        try {
            panel_ = element->instantiate(window, saved->size() ? ui_element_config::g_create(id_, saved->data(), saved->size()) : element->get_default_configuration(),
                                          new service_impl_t<PanelHost>());
            if (panel_.is_valid()) inside_ = HWND(panel_->get_wnd());
            if (!inside_) throw exception_io_data("the component made no window");
        } catch (...) { panel_.release(); DestroyWindow(window); throw; }

        RECT screen;
        screen = playerScreen();
        const LONG line = lineHeight(), width = std::min(line * 32, screen.right - screen.left), height = std::min(line * 40, screen.bottom - screen.top);
        RECT r = {(screen.left + screen.right - width) / 2, (screen.top + screen.bottom - height) / 2, 0, 0};
        r.right = r.left + width; r.bottom = r.top + height;
        const auto place = store->getConfigBlob(key("place").c_str());
        if (RECT was; place->size() == sizeof was) {
            memcpy(&was, place->data(), sizeof was);
            RECT seen;
            if (IntersectRect(&seen, &was, &screen) && was.right - was.left >= line * 5 && was.bottom - was.top >= line * 5) r = was;
        }
        SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER);
        arrange();
        ShowWindow(inside_, SW_SHOW);
        toFront(window);
        panel_->set_default_focus();
    }
    ~PanelWindow() {
        const auto store = fb2k::configStore::get();
        WINDOWPLACEMENT p = {sizeof p};
        if (GetWindowPlacement(window, &p)) store->setConfigBlob(key("place").c_str(), &p.rcNormalPosition, sizeof p.rcNormalPosition);
        try {
            if (const auto c = panel_->get_configuration(); c.is_valid() && c->get_data_size()) store->setConfigBlob(key("panel").c_str(), c->get_data(), c->get_data_size());
        } catch (std::exception const& e) { fprintf(stderr, "viewer: %s\n", e.what()); }
        DestroyWindow(inside_);
        panel_.release();
        DestroyWindow(window);
    }
    void arrange() {
        RECT r;
        GetClientRect(window, &r);
        SetWindowPos(inside_, nullptr, 0, 0, r.right, r.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    LRESULT on(UINT m, WPARAM w, LPARAM l) override {
        if (m == WM_SIZE && inside_) { if (w != SIZE_MINIMIZED) arrange(); return 0; }
        if (m == WM_SETFOCUS && panel_.is_valid()) { panel_->set_default_focus(); return 0; }
        if (m == WM_CLOSE) { done = true; return 0; }
        return Handler::on(m, w, l);
    }
};

// Messages and questions

int g_talking = 0, g_working = 0;

class Popup : public popup_message {
public:
    void show_ex(const char* text, size_t textLength, const char* title, size_t titleLength, t_icon icon) override {
        const std::string what(text, pfc::strlen_max(text, textLength)), head(title, pfc::strlen_max(title, titleLength));
        fprintf(stderr, "%s: %s\n", head.c_str(), what.c_str());
        fb2k::inMainThread([=] { // returns at once, as in the player
            if (g_talking) MessageBoxW(GetActiveWindow(), wide(what.c_str()).c_str(), wide(head.c_str()).c_str(), icon == icon_error ? MB_ICONERROR : icon == icon_query ? MB_ICONQUESTION : MB_ICONINFORMATION);
        });
    }
};

class Question : public popup_message_v3 {
    static uint32_t ask(const std::string& title, const std::string& text, uint32_t buttons, uint32_t icon, HWND parent) {
        if (!g_talking) return buttons & buttonCancel ? buttonCancel : buttons & buttonNo ? buttonNo : buttonOK;
        const auto has = [&](uint32_t which) { return (buttons & which) == which; };
        const UINT kind = has(buttonYes | buttonNo | buttonCancel) ? MB_YESNOCANCEL : has(buttonYes) ? MB_YESNO : has(buttonAbort) ? MB_ABORTRETRYIGNORE
                        : has(buttonRetry) ? MB_RETRYCANCEL : has(buttonCancel) ? MB_OKCANCEL : MB_OK;
        const UINT picture = icon == iconError ? MB_ICONERROR : icon == iconWarning ? MB_ICONWARNING : icon == iconQuestion ? MB_ICONQUESTION : icon == iconInformation ? MB_ICONINFORMATION : 0;
        switch (MessageBoxW(parent && IsWindowVisible(parent) ? parent : GetActiveWindow(), wide(text.c_str()).c_str(), wide(title.c_str()).c_str(), kind | picture)) {
        case IDYES: return buttonYes;
        case IDNO: return buttonNo;
        case IDCANCEL: return buttonCancel;
        case IDRETRY: return buttonRetry;
        case IDABORT: return buttonAbort;
        case IDIGNORE: return buttonIgnore;
        default: return buttonOK;
        }
    }

public:
    void show_query(const query_t& q) override {
        fb2k::inMainThread([title = std::string(q.title ? q.title : ""), text = std::string(q.msg ? q.msg : ""), buttons = q.buttons, icon = q.icon, parent = HWND(q.wndParent), reply = q.reply] {
            const uint32_t answer = ask(title, text, buttons, icon, parent);
            if (reply.is_valid()) reply->on_completion(answer);
        });
    }
    uint32_t show_query_modal(const query_t& q) override { return ask(q.title ? q.title : "", q.msg ? q.msg : "", q.buttons, q.icon, HWND(q.wndParent)); }
};

// Work in the background, with a window that shows how far it is

class Progress : public Handler, public threaded_process_status {
    enum { kRefresh = WM_APP + 1, kShow = 1 };
    const threaded_process_callback::ptr work_;
    const unsigned flags_;
    abort_callback_impl abort_;
    HWND label_ = nullptr, bar_ = nullptr, cancel_ = nullptr;
    std::mutex mutex_; // for what follows
    std::wstring item_, title_;
    size_t at_ = 0;

    void refresh() {
        std::lock_guard<std::mutex> lock(mutex_);
        SetWindowTextW(label_, item_.c_str());
        SetWindowTextW(window, title_.c_str());
        SendMessageW(bar_, PBM_SETPOS, at_, 0);
    }
    template <class F> void change(F f) {
        { std::lock_guard<std::mutex> lock(mutex_); f(); }
        PostMessageW(window, kRefresh, 0, 0);
    }

    Progress(threaded_process_callback::ptr work, unsigned flags, HWND parent, std::wstring title) : work_(work), flags_(flags), title_(std::move(title)) {
        const int line = lineHeight(), gap = line / 2, width = line * 26;
        create(title_.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, WS_EX_CONTROLPARENT, parent);
        label_ = make(window, WC_STATICW, L"", SS_ENDELLIPSIS | SS_NOPREFIX);
        bar_ = make(window, PROGRESS_CLASSW, L"", 0);
        cancel_ = make(window, WC_BUTTONW, L"Cancel", WS_TABSTOP, IDCANCEL);
        SendMessageW(bar_, PBM_SETRANGE32, progress_min, progress_max);
        MoveWindow(label_, gap, gap, width - 2 * gap, line + 2, FALSE);
        MoveWindow(bar_, gap, gap * 2 + line, width - 2 * gap, line, FALSE);
        MoveWindow(cancel_, width - gap - line * 6, gap * 3 + line * 2, line * 6, line * 2, FALSE);
        EnableWindow(cancel_, (flags & threaded_process::flag_show_abort) != 0);
        RECT r = {0, 0, width, gap * 4 + line * 4}, screen;
        AdjustWindowRectEx(&r, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE, 0);
        screen = playerScreen();
        SetWindowPos(window, nullptr, (screen.left + screen.right - (r.right - r.left)) / 2, (screen.top + screen.bottom - (r.bottom - r.top)) / 2, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void run() {
        try { work_->run(*this, abort_); }
        catch (exception_aborted const&) {}
        catch (std::exception const& e) { fprintf(stderr, "background work: %s\n", e.what()); }
    }

public:
    bool over = false, aborted = false;
    LRESULT on(UINT m, WPARAM w, LPARAM l) override {
        if (m == kRefresh) { refresh(); return 0; }
        if (m == WM_TIMER && w == kShow) { KillTimer(window, kShow); ShowWindow(window, SW_SHOW); return 0; }
        if (m == WM_CLOSE || (m == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
            if (!(flags_ & threaded_process::flag_show_abort)) return 0;
            abort_.abort();
            EnableWindow(cancel_, FALSE);
            return 0;
        }
        return Handler::on(m, w, l);
    }

    void set_progress(t_size at) override { change([&] { at_ = at; }); }
    void set_item(const char* s, t_size n) override { change([&] { item_ = wide(std::string(s, pfc::strlen_max(s, n)).c_str()); }); }
    void set_item_path(const char* s, t_size n) override { set_item(s, n); }
    void set_title(const char* s, t_size n) override { change([&] { title_ = wide(std::string(s, pfc::strlen_max(s, n)).c_str()); }); }

    // over is set, in the main thread, once everything is done
    static std::shared_ptr<Progress> start(threaded_process_callback::ptr work, unsigned flags, HWND parent, const char* title, t_size length) {
        std::shared_ptr<Progress> p(new Progress(work, flags, parent, wide(std::string(title, pfc::strlen_max(title, length)).c_str())));
        work->on_init(p->window);
        ++g_working;
        if (!(flags & threaded_process::flag_silent)) SetTimer(p->window, kShow, flags & threaded_process::flag_show_delayed ? 500 : 1, nullptr);
        std::thread([p] {
            p->run();
            fb2k::inMainThread([p] {
                p->aborted = p->abort_.is_aborting();
                try { p->work_->on_done(p->window, p->aborted); } catch (std::exception const& e) { fprintf(stderr, "background work: %s\n", e.what()); }
                p->over = true;
                --g_working;
                DestroyWindow(p->window);
            });
        }).detach();
        return p;
    }
};

class Processes : public threaded_process {
public:
    bool run_modeless(threaded_process_callback::ptr work, unsigned flags, fb2k::hwnd_t parent, const char* title, t_size length) override {
        Progress::start(work, flags, HWND(parent), title, length);
        return true;
    }
    bool run_modal(threaded_process_callback::ptr work, unsigned flags, fb2k::hwnd_t parent, const char* title, t_size length) override {
        const HWND behind = HWND(parent);
        const bool enabled = behind && IsWindowEnabled(behind);
        if (enabled) EnableWindow(behind, FALSE);
        const auto p = Progress::start(work, flags, behind, title, length);
        for (MSG m; !p->over;) {
            const BOOL got = GetMessageW(&m, nullptr, 0, 0);
            if (got <= 0) { if (!got) PostQuitMessage(int(m.wParam)); break; }
            if (IsDialogMessageW(p->window, &m)) continue;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (enabled) EnableWindow(behind, TRUE);
        return !p->aborted;
    }
};

service_factory_single_t<Popup> g_popup;
service_factory_single_t<Question> g_question;
service_factory_single_t<Processes> g_processes;

} // namespace

int workInBackground() { return g_working; }
Talking::Talking() { ++g_talking; }
Talking::~Talking() { --g_talking; }

std::vector<std::string> Viewers::names() const {
    std::vector<std::string> out;
    for (auto& p : panels) out.push_back(nameOf(p));
    for (auto& v : windows) if (const std::string n = nameOf(v); std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
    return out;
}

void Viewers::show(const std::string& name, const std::string& title) const {
    for (auto& p : panels) {
        if (nameOf(p) != name) continue;
        PanelWindow w(p, title);
        for (MSG m; !w.done;) {
            const BOOL got = GetMessageW(&m, nullptr, 0, 0);
            if (got <= 0) { if (!got) PostQuitMessage(int(m.wParam)); return; }
            // Tab moves on. All other keys are the panel's, such as Return in a list
            if (m.message == WM_KEYDOWN && m.wParam == VK_TAB && IsChild(w.window, m.hwnd) && IsDialogMessageW(w.window, &m)) continue;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        return;
    }
    for (auto& v : windows) if (nameOf(v) == name) return v->activate();
    throw exception_io_data("the component has no such library");
}
