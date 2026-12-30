// Pages of preferences that the player shows inside its own window. Another program's window cannot be put
// there under Wayland. So the page is in a window far outside of the screen, where Wine draws it but asks
// for no place on the desktop, the player gets pictures of it, and what the user does there comes back.

#include "host.h"
#include "window.h"

#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <utility>

namespace {

using lv::bridge::Bytes;
using lv::bridge::Msg;
using lv::bridge::MenuEntry;
using lv::bridge::PageChoices;
using lv::bridge::PageInput;
using lv::bridge::PageMenu;
using lv::bridge::PagePicture;
using lv::bridge::Writer;

constexpr int kAway = -20000; // such that points there fit into 16 bits
constexpr UINT kEvery = 40;   // milliseconds between looks at what changed
constexpr UINT kOften = 15;   // the same for a panel, which moves
constexpr DWORD kUnseen = 2000; // milliseconds in which the player does not draw a picture that it has
constexpr int kNone = -2; // no answer yet; -1 is that nothing was chosen
constexpr UINT WM_LATER = WM_APP + 20, WM_DROPDOWN = WM_APP + 21, WM_SETTINGS = WM_APP + 22;

std::wstring kindOf(HWND w) { // also of a class that is made from another one
    wchar_t name[64] = {};
    RealGetWindowClassW(w, name, 64);
    return name;
}

class Mirror : public Handler {
    std::map<size_t, SettingsTab> tabs_;
    size_t shown_ = 0;
    SIZE size_ = {}, sent_ = {};
    struct Canvas { HDC dc = nullptr; HBITMAP bitmap = nullptr; uint32_t* pixels = nullptr; };
    Canvas canvas_[lv::bridge::kPanelPlaces]; // the second only with a file. One has what the player shows then, the other gets the next picture
    std::vector<uint32_t> before_; // what the player has, without a file
    HANDLE file_ = nullptr;        // for all of them
    SIZE fileSize_ = {};           // of a picture there
    uint32_t number_ = 0, next_ = 0; // its number, and the canvas for the next picture
    bool shared_ = false, stale_ = true; // stale_: the canvases are for another size or file
    bool whole_ = true;            // the player needs all of the next picture
    HWND focus_ = nullptr; // when the page has it
    HWND list_ = nullptr;  // whose choices the player shows
    HWND popup_ = nullptr; // or this one's, which is a component's own kind of drop-down list
    std::vector<std::pair<HWND, int>> entries_; // of popup_: a list in it, and the place there. None once the player has answered
    DWORD answered_ = 0; // when that was
    const Talking talking_;
    bool panel_ = false, wanted_ = true; // wanted_: the player has drawn the last picture
    std::atomic<DWORD> asking_{0}; // the thread whose menu the player shows. Some panels have one of their own
    std::atomic<int> answer_{kNone};
    POINT mouse_ = {}; // in the page
    std::set<HWND> known_; // windows that it has opened
    bool running_ = false; // the timer
    DWORD looked_ = 0;
    bool typing_ = false; // the player was told so

    void resize(SIZE wanted) {
        const SIZE room = tabs_[shown_].room;
        const LONG most = LONG(lv::bridge::kMaxPage);
        size_ = {std::clamp(std::max(wanted.cx, room.cx), 1L, most), std::clamp(std::max(wanted.cy, room.cy), 1L, most)};
        SetWindowPos(window, nullptr, kAway, kAway, size_.cx, size_.cy, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(tabs_[shown_].window, HWND_TOP, 0, 0, size_.cx, size_.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void seeFocus() {
        const HWND w = GetFocus();
        if (!panel_ || !w || !IsChild(window, w)) return;
        const bool typing = (SendMessageW(w, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL) || isTypedInto(w);
        if (typing == std::exchange(typing_, typing)) return;
        Writer t;
        t.u32(typing);
        sendEvent(Msg::Typing, t.data);
    }
    void share(const std::string& name, uint32_t number, SIZE size) { // from now on
        if (file_) CloseHandle(std::exchange(file_, nullptr));
        number_ = number;
        fileSize_ = size;
        stale_ = true;
        if (name.empty()) return;
        const HANDLE file = CreateFileW(pfc::stringcvt::string_wide_from_utf8(name.c_str()), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        file_ = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, 0, nullptr);
        CloseHandle(file);
    }
    static void drop(Canvas& c) {
        if (c.dc) DeleteDC(c.dc);
        if (c.bitmap) DeleteObject(c.bitmap);
        c = {};
    }
    static bool make(Canvas& c, SIZE size, HANDLE file, DWORD at) {
        BITMAPINFO info = {};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        void* pixels = nullptr;
        c.dc = CreateCompatibleDC(nullptr);
        c.bitmap = CreateDIBSection(c.dc, &info, DIB_RGB_COLORS, &pixels, file, at);
        if (!c.bitmap || !pixels) { drop(c); return false; }
        SelectObject(c.dc, c.bitmap);
        c.pixels = static_cast<uint32_t*>(pixels);
        return true;
    }
    bool prepare() { // the canvases
        if (!stale_ && sent_.cx == size_.cx && sent_.cy == size_.cy) return canvas_[0].pixels;
        for (auto& c : canvas_) drop(c);
        std::vector<uint32_t>().swap(before_);
        stale_ = false;
        whole_ = true;
        next_ = 0;
        sent_ = size_;
        shared_ = file_ && fileSize_.cx == size_.cx && fileSize_.cy == size_.cy && make(canvas_[0], size_, file_, 0) && make(canvas_[1], size_, file_, DWORD(size_.cx) * DWORD(size_.cy) * 4);
        if (!shared_) { for (auto& c : canvas_) drop(c); make(canvas_[0], size_, nullptr, 0); }
        return canvas_[0].pixels;
    }
    void fetch(const Canvas& c) { // what the windows show now
        const HDC from = GetDC(window);
        BitBlt(c.dc, 0, 0, size_.cx, size_.cy, from, 0, 0, SRCCOPY);
        ReleaseDC(window, from);
        addDrawing(window, c.dc);
        GdiFlush();
    }
    void film(uint32_t which) {
        RedrawWindow(window, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
        std::vector<uint32_t> pixels;
        if (filmNeedsLook()) {
            if (prepare()) { fetch(canvas_[next_]); pixels = newPixels(size_t(size_.cx) * size_t(size_.cy)); memcpy(pixels.data(), canvas_[next_].pixels, pixels.size() * 4); }
        }
        filmLooked(which, std::move(pixels));
    }
    void look() {
        if (filmRuns()) return;
        if (panel_) stallAlive();
        seeFocus();
        const bool fresh = stale_ || sent_.cx != size_.cx || sent_.cy != size_.cy;
        if (panel_ && !wanted_ && !fresh && !whole_) {
            if (GetTickCount() - looked_ > kUnseen) seePanel(false); // its window is minimised, or on another desktop. Drawn ends this
            return;
        }
        looked_ = GetTickCount();
        if (!prepare()) return;
        const Canvas& canvas = canvas_[next_];
        fetch(canvas);
        const uint32_t* const now = canvas.pixels;
        const size_t width = size_t(size_.cx), height = size_t(size_.cy);
        size_t top = 0, bottom = height, left = 0, right = width;
        if (!whole_) {
            const uint32_t* const before = shared_ ? canvas_[1 - next_].pixels : before_.data();
            const auto same = [&](size_t y) { return !memcmp(now + y * width, before + y * width, width * 4); };
            while (top < bottom && same(top)) ++top;
            if (top == bottom) return;
            while (same(bottom - 1)) --bottom;
            left = width;
            right = 0;
            for (size_t y = top; y < bottom; ++y) {
                const uint32_t *a = now + y * width, *b = before + y * width;
                size_t x = 0;
                while (x < left && a[x] == b[x]) ++x;
                left = x;
                for (x = width; x > right && a[x - 1] == b[x - 1];) --x;
                right = x;
            }
        }
        whole_ = false;
        PagePicture p;
        p.page = uint32_t(shown_);
        p.width = uint32_t(width); p.height = uint32_t(height);
        p.x = uint32_t(left); p.y = uint32_t(top); p.w = uint32_t(right - left); p.h = uint32_t(bottom - top);
        p.file = number_;
        if (shared_) {
            p.place = next_ + 1;
            next_ = 1 - next_;
        } else {
            before_.assign(now, now + width * height);
            p.pixels.resize(size_t(p.w) * p.h * 4);
            for (size_t y = 0; y < p.h; ++y) memcpy(p.pixels.data() + y * p.w * 4, now + (top + y) * width + left, size_t(p.w) * 4);
        }
        Writer w;
        put(w, p);
        wanted_ = false;
        if (panel_) wantDrawing(false); // before the player can answer
        sendEvent(Msg::Picture, w.data);
    }

    static std::string textOf(HWND list, bool plain, int i) { // of a list box, or a list view with all of its columns
        std::wstring all;
        if (plain) {
            all.resize(size_t(std::max<LRESULT>(SendMessageW(list, LB_GETTEXTLEN, WPARAM(i), 0), 0)) + 1);
            all.resize(size_t(std::max<LRESULT>(SendMessageW(list, LB_GETTEXT, WPARAM(i), LPARAM(all.data())), 0)));
        } else {
            const HWND header = HWND(SendMessageW(list, LVM_GETHEADER, 0, 0));
            for (int n = 0, columns = std::max(header ? int(SendMessageW(header, HDM_GETITEMCOUNT, 0, 0)) : 0, 1); n < columns; ++n) {
                wchar_t text[512] = {};
                LVITEMW item = {};
                item.iSubItem = n;
                item.pszText = text;
                item.cchTextMax = 511;
                SendMessageW(list, LVM_GETITEMTEXTW, WPARAM(i), LPARAM(&item));
                if (*text) all += (all.empty() ? L"" : L"  ") + std::wstring(text);
            }
        }
        return pfc::stringcvt::string_utf8_from_wide(all.c_str()).get_ptr();
    }
    // Some components have drop-down lists of their own kind: a window without a title that has nothing but a list. It opens
    // beside the page, where nobody sees it, so the player shows its entries. Not if it leaves the focus where it was, as
    // with suggestions, since the player's menu would take the keys of who types
    void fetchList() {
        if (popup_ && !IsWindowVisible(popup_)) popup_ = nullptr;
        if (popup_ && entries_.empty() && GetTickCount() - answered_ > 300) { // it stays open, though nobody sees it
            const HWND old = std::exchange(popup_, nullptr);
            leave();
            if (IsWindowVisible(old)) ShowWindow(old, SW_HIDE);
        }
        const HWND w = GetFocus() ? GetAncestor(GetFocus(), GA_ROOT) : nullptr;
        if (!w || w == popup_ || w == window || !IsWindowVisible(w) || IsIconic(w) || known_.count(w)) return;
        const auto style = GetWindowLongPtrW(w, GWL_STYLE);
        RECT r;
        if (!(style & WS_POPUP) || (style & WS_CAPTION) == WS_CAPTION || !GetWindowRect(w, &r) || MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) return;
        PageChoices c;
        c.page = uint32_t(shown_);
        std::vector<std::pair<HWND, int>> entries;
        std::vector<std::pair<LONG, HWND>> lists; // from the left, such as what can be done, then the values there are
        for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) if (RECT at; IsWindowVisible(c) && GetWindowRect(c, &at)) lists.emplace_back(at.left, c);
        std::sort(lists.begin(), lists.end());
        for (auto& [left, list] : lists) {
            const bool plain = kindOf(list) == L"ListBox";
            const HWND header = plain ? nullptr : FindWindowExW(list, nullptr, WC_HEADERW, nullptr); // as the class may have any name
            if (!plain && !header) return;
            const int count = int(std::min<LRESULT>(SendMessageW(list, plain ? LB_GETCOUNT : LVM_GETITEMCOUNT, 0, 0), 1000));
            for (int i = 0; i < count; ++i) {
                const std::string name = textOf(list, plain, i);
                if (name.empty()) continue;
                if (plain ? SendMessageW(list, LB_GETCURSEL, 0, 0) == i : (SendMessageW(list, LVM_GETITEMSTATE, WPARAM(i), LVIS_SELECTED) & LVIS_SELECTED) != 0) c.current = int32_t(c.names.size());
                c.names.push_back(name);
                entries.emplace_back(list, i);
            }
        }
        if (entries.empty()) return;
        popup_ = w;
        entries_ = std::move(entries);
        // It may be wide, with its text at the other end, so it is where the mouse is
        c.x = std::clamp(mouse_.x, r.left - kAway, std::max(r.left, r.right - 1) - kAway);
        c.y = std::max(mouse_.y, r.top - kAway);
        Writer t;
        t.u32(c.page);
        for (const int32_t v : {c.x, c.y, c.width, c.current}) t.u32(uint32_t(v));
        t.u32(uint32_t(c.names.size()));
        for (auto& n : c.names) t.str(n);
        sendEvent(Msg::Choices, t.data);
    }
    void chooseInPopup(int which) {
        const auto entries = std::exchange(entries_, {});
        answered_ = GetTickCount();
        if (!IsWindowVisible(popup_)) return;
        if (which >= 0 && size_t(which) < entries.size()) {
            const auto [list, i] = entries[size_t(which)];
            const bool plain = kindOf(list) == L"ListBox";
            RECT all = {}, r = {LVIR_BOUNDS, 0, 0, 0};
            if (plain) SendMessageW(list, LB_SETTOPINDEX, WPARAM(i), 0); else SendMessageW(list, LVM_ENSUREVISIBLE, WPARAM(i), FALSE);
            GetClientRect(list, &all);
            if (SendMessageW(list, plain ? LB_GETITEMRECT : LVM_GETITEMRECT, WPARAM(i), LPARAM(&r)) > 0 && IntersectRect(&r, &r, &all)) {
                const LPARAM at = MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2);
                PostMessageW(list, WM_MOUSEMOVE, 0, at);
                PostMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, at);
                PostMessageW(list, WM_LBUTTONUP, 0, at);
                return;
            }
        }
        const HWND list = IsChild(popup_, GetFocus()) ? GetFocus() : entries.front().first;
        PostMessageW(list, WM_KEYDOWN, VK_ESCAPE, 1);
        PostMessageW(list, WM_KEYUP, VK_ESCAPE, LPARAM(1 | 3u << 30));
    }
    void leave() { // so that lists close which do so without the focus
        if (GetActiveWindow() == window) return;
        SetActiveWindow(window);
        SetFocus(tabs_[shown_].window);
    }

    // What a page opens is placed around it, so where nobody sees it, or in the middle of the first screen
    void fetchWindows() {
        std::set<HWND> open;
        const std::pair<Mirror*, std::set<HWND>*> with{this, &open};
        EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM p) -> BOOL {
            auto& [self, open] = *reinterpret_cast<const std::pair<Mirror*, std::set<HWND>*>*>(p);
            if (w == self->window || w == self->popup_ || !IsWindowVisible(w) || !(GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION)) return TRUE;
            open->insert(w);
            RECT r;
            if (IsIconic(w) || !GetWindowRect(w, &r) || r.right <= r.left) return TRUE;
            const HMONITOR on = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
            if (on) {
                MONITORINFO info = {sizeof info};
                if (self->known_.count(w) || !GetMonitorInfoW(on, &info)) return TRUE;
                // Wine puts what belongs to the page at the edge of a screen that is nearest to it, which says nothing
                const HWND owner = GetWindow(w, GW_OWNER);
                const bool blocks = owner && !IsWindowEnabled(self->window) && self->contains(owner);
                if (!blocks && on == monitorOfWindow(self->window, 0)) return TRUE;
                const auto middle = [&](const RECT& all) { return std::abs(r.left + r.right - all.left - all.right) < 8 && std::abs(r.top + r.bottom - all.top - all.bottom) < 8; };
                if (!blocks && !middle(info.rcWork) && !middle(info.rcMonitor)) return TRUE; // where it was left, perhaps
            }
            const RECT screen = playerScreen();
            SetWindowPos(w, HWND_TOP, std::max(screen.left, (screen.left + screen.right - r.right + r.left) / 2), std::max(screen.top, (screen.top + screen.bottom - r.bottom + r.top) / 2), 0, 0, SWP_NOSIZE);
            toFront(w);
            return TRUE;
        }, LPARAM(&with));
        for (const HWND w : open) if (!known_.count(w) && GetForegroundWindow() != w) toFront(w);
        known_ = std::move(open);
    }

    HWND at(HWND w, POINT p, LRESULT& part) const { // the window there, and which part of it
        for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            RECT r;
            GetWindowRect(c, &r);
            if (!IsWindowVisible(c) || !IsWindowEnabled(c) || !PtInRect(&r, p)) continue;
            if (const HWND in = at(c, p, part)) return in;
        }
        part = SendMessageW(w, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y));
        return part == HTTRANSPARENT ? nullptr : w;
    }

    static void hold(uint32_t held) { // which keys components find held
        BYTE keys[256] = {};
        GetKeyboardState(keys);
        const std::pair<int, uint32_t> all[] = {{VK_LBUTTON, PageInput::Left}, {VK_RBUTTON, PageInput::Right}, {VK_MBUTTON, PageInput::Middle}, {VK_SHIFT, PageInput::Shift},
            {VK_LSHIFT, PageInput::Shift}, {VK_CONTROL, PageInput::Control}, {VK_LCONTROL, PageInput::Control}, {VK_MENU, PageInput::Alt}, {VK_LMENU, PageInput::Alt}};
        for (auto& [key, bit] : all) keys[key] = BYTE((keys[key] & 1) | (held & bit ? 0x80 : 0));
        SetKeyboardState(keys);
    }

    // Components ask whether it is on, rather than count how often it was pressed. It is off at first, whatever the keyboard's
    // light says. Wine may take over the desktop's state, which knows nothing of this, so it is set for each key, and the key is
    // not posted, as that would leave time for it
    static void scrollLock(HWND to, const MSG& m, bool down) {
        static bool on = false, held = false; // it repeats
        if (down && !held) on = !on;
        held = down;
        BYTE keys[256] = {};
        GetKeyboardState(keys);
        keys[VK_SCROLL] = BYTE((on ? 1 : 0) | (down ? 0x80 : 0));
        SetKeyboardState(keys);
        SendMessageW(to, m.message, m.wParam, m.lParam);
    }

    // Drop-down lists are windows of their own, so the player shows them
    bool dropDown(HWND box) {
        if (kindOf(box) != L"ComboBox") return false;
        const HWND parent = GetParent(box);
        const auto tell = [&](WORD what) { SendMessageW(parent, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(box), what), LPARAM(box)); };
        const auto style = GetWindowLongPtrW(box, GWL_STYLE);
        if ((style & 3) == CBS_SIMPLE) return false;
        SetFocus(box);
        tell(CBN_DROPDOWN); // some fill the list only now
        const bool extended = kindOf(parent) == WC_COMBOBOXEXW, drawn = (style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) && !(style & CBS_HASSTRINGS);
        PageChoices c;
        c.page = uint32_t(shown_);
        const int count = int(SendMessageW(box, CB_GETCOUNT, 0, 0));
        for (int i = 0; i < count; ++i) {
            std::wstring name;
            if (extended) {
                wchar_t text[512] = {};
                COMBOBOXEXITEMW item = {};
                item.mask = CBEIF_TEXT;
                item.iItem = i;
                item.pszText = text;
                item.cchTextMax = 511;
                if (SendMessageW(parent, CBEM_GETITEMW, 0, LPARAM(&item)) && item.pszText && item.pszText != LPWSTR(-1)) name = item.pszText;
            } else if (!drawn) {
                name.resize(size_t(std::max<LRESULT>(SendMessageW(box, CB_GETLBTEXTLEN, WPARAM(i), 0), 0)) + 1);
                name.resize(size_t(std::max<LRESULT>(SendMessageW(box, CB_GETLBTEXT, WPARAM(i), LPARAM(name.data())), 0)));
            }
            if (name.empty() && drawn) name = L"Item " + std::to_wstring(i + 1); // only the component knows what it draws
            c.names.push_back(pfc::stringcvt::string_utf8_from_wide(name.c_str()).get_ptr());
        }
        RECT r;
        GetWindowRect(box, &r);
        list_ = box;
        Writer w;
        w.u32(c.page);
        for (const LONG v : {r.left - kAway, r.bottom - kAway, r.right - r.left, LONG(SendMessageW(box, CB_GETCURSEL, 0, 0))}) w.u32(uint32_t(v));
        w.u32(uint32_t(c.names.size()));
        for (auto& n : c.names) w.str(n);
        sendEvent(Msg::Choices, w.data);
        return true;
    }
    void choose(int which) {
        if (popup_ && !entries_.empty()) return chooseInPopup(which);
        const HWND box = std::exchange(list_, nullptr);
        if (!box || !IsWindow(box)) return;
        const auto tell = [&](WORD what) { if (IsWindow(box)) SendMessageW(GetParent(box), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(box), what), LPARAM(box)); };
        const bool chosen = which >= 0 && which != int(SendMessageW(box, CB_GETCURSEL, 0, 0));
        if (chosen) SendMessageW(box, CB_SETCURSEL, WPARAM(which), 0);
        tell(which >= 0 ? CBN_SELENDOK : CBN_SELENDCANCEL);
        tell(CBN_CLOSEUP);
        if (chosen) tell(CBN_SELCHANGE);
    }

    void mouse(const PageInput& i) {
        GUITHREADINFO state = {sizeof state};
        if (i.kind == PageInput::Press && GetGUIThreadInfo(GetCurrentThreadId(), &state) && (state.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE))) { EndMenu(); return; }
        POINT p = {i.x + kAway, i.y + kAway};
        LRESULT part = HTCLIENT;
        HWND to = GetCapture();
        // A control that was let go of keeps the mouse until it gets to know, which may be after this
        const uint32_t buttons = i.held & (PageInput::Left | PageInput::Right | PageInput::Middle);
        const bool fresh = i.kind == PageInput::Move ? !buttons : (i.kind == PageInput::Press || i.kind == PageInput::DoubleClick) && buttons == uint32_t(i.code);
        if (to && fresh) {
            MSG m;
            for (const UINT up : {WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP}) if (PeekMessageW(&m, to, up, up, PM_NOREMOVE)) { to = nullptr; break; }
        }
        if (!to || i.kind == PageInput::Wheel) to = at(window, p, part);
        if (!to) return;
        const WPARAM held = i.held & 0x1F;
        if (i.kind == PageInput::Wheel) { PostMessageW(to, WM_MOUSEWHEEL, MAKEWPARAM(held, i.code), MAKELPARAM(p.x, p.y)); return; }
        if (part == HTCLIENT && i.code == PageInput::Left && (i.kind == PageInput::Press || i.kind == PageInput::DoubleClick)) {
            COMBOBOXINFO box = {sizeof box};
            POINT in = p;
            ScreenToClient(to, &in);
            const bool list = kindOf(to) == L"ComboBox";
            if (list && ((GetWindowLongPtrW(to, GWL_STYLE) & 3) == CBS_DROPDOWNLIST || (GetComboBoxInfo(to, &box) && PtInRect(&box.rcButton, in)))) { PostMessageW(window, WM_DROPDOWN, 0, LPARAM(to)); return; }
        }
        const bool right = i.code == PageInput::Right, middle = i.code == PageInput::Middle;
        UINT m = WM_MOUSEMOVE;
        if (i.kind != PageInput::Move) {
            m = right ? WM_RBUTTONDOWN : middle ? WM_MBUTTONDOWN : WM_LBUTTONDOWN;
            if (i.kind == PageInput::Release) m += 1;
            if (i.kind == PageInput::DoubleClick && (part != HTCLIENT || (GetClassLongPtrW(to, GCL_STYLE) & CS_DBLCLKS))) m += 2;
        }
        // Posted, as some controls wait for what follows in a loop of their own
        if (part != HTCLIENT) { PostMessageW(to, m - WM_MOUSEMOVE + WM_NCMOUSEMOVE, WPARAM(part), MAKELPARAM(p.x, p.y)); return; }
        ScreenToClient(to, &p);
        PostMessageW(to, m, held, MAKELPARAM(p.x, p.y));
    }

    void key(const PageInput& i) {
        HWND to = GetFocus();
        if (!to || !IsChild(window, to)) {
            if (i.kind == PageInput::KeyUp) return;
            if (panel_) { // the window that a click in the middle would be for
                RECT r = {};
                LRESULT part = 0;
                GetWindowRect(tabs_[0].window, &r);
                to = at(tabs_[0].window, {(r.left + r.right) / 2, (r.top + r.bottom) / 2}, part);
            } else to = GetNextDlgTabItem(window, nullptr, FALSE);
            if (!to) return;
            SetFocus(to);
            if (i.code == VK_TAB) return;
        }
        if (i.kind == PageInput::Text) {
            for (const wchar_t c : wide(i.text.c_str())) PostMessageW(to, WM_CHAR, c, 1);
            return;
        }
        const bool down = i.kind == PageInput::KeyDown, control = (i.held & PageInput::Control) && !(i.held & PageInput::Alt);
        const HWND box = kindOf(to) == L"ComboBox" ? to : kindOf(GetParent(to)) == L"ComboBox" ? GetParent(to) : nullptr;
        if (down && box && (i.code == VK_F4 || (i.code == VK_DOWN && (i.held & PageInput::Alt))) && dropDown(box)) return;
        if (down && control && (i.code == 'C' || i.code == 'X')) return copy(to, i.code == 'X');
        const UINT scan = MapVirtualKeyW(UINT(i.code), MAPVK_VK_TO_VSC);
        const bool more = (i.code >= VK_PRIOR && i.code <= VK_DOWN) || i.code == VK_INSERT || i.code == VK_DELETE;
        MSG m = {to, UINT(i.held & PageInput::Alt ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP) : (down ? WM_KEYDOWN : WM_KEYUP)), WPARAM(i.code),
                 LPARAM(1 | scan << 16 | (more ? 1u << 24 : 0) | (down ? 0 : 3u << 30)), GetTickCount(), {}};
        if (i.code == VK_SCROLL) return scrollLock(to, m, down);
        // Tab, arrows between choices, and the like. It gives a window everything else at once, which nothing comes of if that is
        // another thread's, as with some panels
        if (GetWindowThreadProcessId(to, nullptr) == GetCurrentThreadId() && IsDialogMessageW(window, &m)) return;
        PostMessageW(to, m.message, m.wParam, m.lParam);
    }

    // The desktop may not see what windows copy that it does not show, so the player does it
    static void copy(HWND from, bool cut) {
        const DWORD before = GetClipboardSequenceNumber();
        SendMessageW(from, cut ? WM_CUT : WM_COPY, 0, 0);
        if (GetClipboardSequenceNumber() == before || !OpenClipboard(from)) return;
        std::string text;
        if (const HANDLE h = GetClipboardData(CF_UNICODETEXT))
            if (const auto* s = static_cast<const wchar_t*>(GlobalLock(h))) { text = pfc::stringcvt::string_utf8_from_wide(s).get_ptr(); GlobalUnlock(h); }
        CloseClipboard();
        if (text.empty()) return;
        Writer w;
        w.str(text);
        sendEvent(Msg::Copied, w.data);
    }

public:
    Mirror() { create(L"", WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_CONTROLPARENT, nullptr); }

    SIZE show(const Settings& settings, size_t tab, SIZE size) {
        watchDrawing(window); // which may take a moment, so not while the user waits for an answer
        if (!tabs_.count(tab)) tabs_[tab] = makeSettingsTab(settings, tab, window);
        if (tab != shown_) focus_ = list_ = nullptr;
        shown_ = tab;
        for (auto& [i, t] : tabs_) if (i != tab) ShowWindow(t.window, SW_HIDE);
        resize(size);
        ShowWindow(window, SW_SHOWNOACTIVATE);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        whole_ = true; // the player starts anew
        SetTimer(window, 1, kEvery, nullptr);
        look();
        return tabs_[tab].room;
    }
    void showPanel(const std::function<HWND(HWND)>& make, SIZE size, const std::string& file, uint32_t number) {
        share(file, number, size);
        resize(size); // some look at their parent
        watchDrawing(window);
        tabs_[0].window = make(window);
        panel_ = true;
        resize(size);
        ShowWindow(window, SW_SHOWNOACTIVATE);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        SetTimer(window, 1, kOften, nullptr);
        running_ = true;
        if (filming()) filmWindow(window, size_);
        SetTimer(window, 2, 2000, nullptr);
        look();
    }

    void sizeTo(SIZE size) {
        resize(size);
        filmWindow(window, size_);
    }

    void answer(int which) {
        const DWORD thread = asking_;
        if (!thread) return;
        answer_ = which;
        PostThreadMessageW(thread, WM_NULL, 0, 0); // it waits for messages
    }
    // On the thread of the owner, which may not be ours
    std::optional<int> menu(HMENU what, UINT flags, POINT at, HWND owner) {
        if (!IsWindow(owner) || (owner != window && !IsChild(window, owner)) || !IsWindowVisible(window)) return {};
        DWORD nobody = 0;
        if (!asking_.compare_exchange_strong(nobody, GetCurrentThreadId())) return {};
        answer_ = kNone;
        const bool quiet = flags & TPM_NONOTIFY;
        std::vector<std::pair<HMENU, int>> which; // by number
        if (!quiet) { SendMessageW(owner, WM_ENTERMENULOOP, TRUE, 0); SendMessageW(owner, WM_INITMENU, WPARAM(what), 0); }
        const std::function<std::vector<MenuEntry>(HMENU, int)> read = [&](HMENU m, int depth) {
            std::vector<MenuEntry> out;
            if (!quiet) SendMessageW(owner, WM_INITMENUPOPUP, WPARAM(m), 0);
            for (int i = 0, n = GetMenuItemCount(m); i < n; ++i) {
                wchar_t text[512] = {};
                MENUITEMINFOW item = {sizeof item};
                item.fMask = MIIM_STATE | MIIM_FTYPE | MIIM_SUBMENU | MIIM_STRING;
                item.dwTypeData = text;
                item.cch = 512;
                if (!GetMenuItemInfoW(m, UINT(i), TRUE, &item)) continue;
                which.emplace_back(m, i);
                MenuEntry e;
                if (item.fType & MFT_SEPARATOR) { e.flags = MenuEntry::Separator; out.push_back(std::move(e)); continue; }
                if (item.fState & MFS_DISABLED) e.flags |= MenuEntry::Off;
                if (item.fState & MFS_CHECKED) e.flags |= MenuEntry::Checked;
                if (item.fType & MFT_RADIOCHECK) e.flags |= MenuEntry::Radio;
                e.text = pfc::stringcvt::string_utf8_from_wide(text).get_ptr();
                if (e.text.empty()) e.text = "Item " + std::to_string(i + 1); // only the component knows what it draws
                if (item.hSubMenu && depth < lv::bridge::kDeepestMenu) e.entries = read(item.hSubMenu, depth + 1);
                out.push_back(std::move(e));
            }
            return out;
        };
        // Some lose the sign of such far coordinates
        POINT place = {at.x - kAway, at.y - kAway};
        if (place.x < 0 || place.y < 0 || place.x > size_.cx || place.y > size_.cy) place = mouse_;
        PageMenu m{uint32_t(shown_), place.x, place.y, read(what, 1)};
        const HWND captured = GetCapture();
        if (captured) ReleaseCapture();
        Writer w;
        put(w, m);
        sendEvent(Msg::Menu, w.data);
        while (answer_ == kNone && IsWindow(owner)) {
            MSG msg;
            const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
            if (got <= 0) { if (!got) PostQuitMessage(int(msg.wParam)); break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const int n = answer_;
        asking_ = 0;
        int id = 0;
        if (n >= 0 && size_t(n) < which.size() && IsMenu(which[size_t(n)].first)) {
            const auto [from, i] = which[size_t(n)];
            id = int(GetMenuItemID(from, i));
            if (id == -1) id = 0;
            MENUINFO info = {sizeof info};
            info.fMask = MIM_STYLE;
            if (id && !(flags & TPM_RETURNCMD)) {
                if (GetMenuInfo(what, &info) && (info.dwStyle & MNS_NOTIFYBYPOS)) PostMessageW(owner, WM_MENUCOMMAND, WPARAM(i), LPARAM(from));
                else PostMessageW(owner, WM_COMMAND, WPARAM(id), 0);
            }
        }
        if (!quiet && IsWindow(owner)) { SendMessageW(owner, WM_UNINITMENUPOPUP, WPARAM(what), 0); SendMessageW(owner, WM_EXITMENULOOP, TRUE, 0); }
        if (panel_) PostMessageW(window, WM_SETTINGS, 0, 0); // it may have changed settings
        return flags & TPM_RETURNCMD ? id : 1;
    }
    void input(const PageInput& i) {
        if (!tabs_.count(shown_)) return;
        switch (i.kind) {
        case PageInput::Size:
            if (filmRuns()) return;
            resize({i.x, i.y});
            if (filming()) filmWindow(window, size_);
            if (!panel_) return;
            share(i.text, uint32_t(i.code), {i.x, i.y});
            [[fallthrough]];
        case PageInput::Drawn:
            if (!panel_) return;
            wanted_ = true;
            seePanel(true);
            if (GetTickCount() - looked_ >= kOften) look(); // rather than with the next tick
            if (!running_) SetTimer(window, 1, kOften, nullptr);
            running_ = true;
            return;
        case PageInput::Hide:
            KillTimer(window, 1);
            running_ = false;
            answer(-1);
            if (panel_) wantDrawing(false, false);
            seePanel(false);
            return;
        case PageInput::Choose:
            if (asking_) return answer(std::max(i.code, -1));
            [[fallthrough]];
        case PageInput::KeyDown:
        case PageInput::KeyUp:
        case PageInput::Text: // after the clicks before it, which are posted too
            PostMessageW(window, WM_LATER, 0, LPARAM(new PageInput(i)));
            return;
        case PageInput::Focus:
        case PageInput::Blur:
        default: break;
        }
        act(i);
    }
    void act(const PageInput& i) {
        if (i.kind == PageInput::Choose) return choose(i.code);
        if (i.kind == PageInput::Blur) { // some take what was typed only then
            if (const HWND w = GetFocus(); w && IsChild(window, w)) { focus_ = w; SetFocus(nullptr); }
            return;
        }
        if (i.kind == PageInput::Focus) { if (!GetFocus() && focus_ && IsWindow(focus_) && IsWindowEnabled(window)) SetFocus(focus_); return; }
        if (!IsWindowEnabled(window)) { // it asks something in a window of its own
            if (i.kind == PageInput::Press) if (const HWND w = GetLastActivePopup(window); w != window) SetForegroundWindow(w);
            return;
        }
        if (i.kind == PageInput::Press && !IsWindowEnabled(window)) for (const HWND w : known_) if (IsWindow(w) && IsWindowEnabled(w)) toFront(w); // it waits for that one
        hold(i.held);
        if (i.kind <= PageInput::Wheel) mouse_ = {i.x, i.y};
        if (i.kind <= PageInput::Wheel) mouse(i); else key(i);
    }
    void apply() {
        // What the user did just before is still under way
        const std::pair<UINT, UINT> ranges[] = {{WM_NCMOUSEMOVE, WM_NCMBUTTONDBLCLK}, {WM_KEYFIRST, WM_KEYLAST}, {WM_MOUSEFIRST, WM_MOUSELAST}, {WM_LATER, WM_DROPDOWN}};
        for (bool more = true; more;) {
            more = false;
            for (auto& [from, to] : ranges)
                for (MSG m; PeekMessageW(&m, window, from, to, PM_REMOVE); more = true) { TranslateMessage(&m); DispatchMessageW(&m); }
        }
        for (auto& [i, t] : tabs_) t.apply();
    }
    bool contains(HWND w) const { return w == window || IsChild(window, w); }
    bool mouse(POINT& p) const { // not while a window that it has opened is used
        const HWND front = GetForegroundWindow();
        DWORD process = 0;
        if (front) GetWindowThreadProcessId(front, &process);
        if (!IsWindowVisible(window) || (process == GetCurrentProcessId() && !contains(front))) return false;
        p = {mouse_.x + kAway, mouse_.y + kAway};
        return true;
    }
    void reset() { if (tabs_.count(shown_)) tabs_[shown_].reset(); }

    LRESULT on(UINT m, WPARAM w, LPARAM l) override {
        if (m == WM_FILM) { film(uint32_t(w)); return 0; }
        if (m == WM_TIMER && w == 1 && filmRuns()) { watchDrawing(window); return 0; }
        if (m == WM_TIMER && w == 1) { watchDrawing(window); fetchList(); fetchWindows(); look(); return 0; }
        if (m == WM_TIMER && w == 2 && filmRuns()) return 0;
        if (m == WM_TIMER && w == 2) { SetTimer(window, 2, 2000, nullptr); keepPanel(); return 0; }
        if (m == WM_LATER) { act(*std::unique_ptr<PageInput>(reinterpret_cast<PageInput*>(l))); return 0; }
        if (m == WM_DROPDOWN) { if (IsWindow(HWND(l))) dropDown(HWND(l)); return 0; }
        if (m == WM_SETTINGS) { SetTimer(window, 2, 200, nullptr); return 0; }
        if (m == WM_CLOSE) return 0;
        return Handler::on(m, w, l);
    }
};
Mirror* g_mirror = nullptr; // until the worker ends

} // namespace

SIZE showMirror(const Settings& settings, size_t tab, SIZE size) {
    if (!g_mirror) g_mirror = new Mirror;
    return g_mirror->show(settings, tab, size);
}
void mirrorPanel(const std::function<HWND(HWND)>& make, SIZE size, const std::string& file, uint32_t number) {
    if (g_mirror) throw exception_io_data("this worker shows a page already");
    auto mirror = std::make_unique<Mirror>();
    mirror->showPanel(make, size, file, number);
    g_mirror = mirror.release();
}
void sizePanel(SIZE size) {
    if (!g_mirror) throw exception_io_data("no panel is shown");
    g_mirror->sizeTo(size);
}
std::optional<int> mirrorMenu(HMENU menu, UINT flags, POINT at, HWND owner) { return g_mirror ? g_mirror->menu(menu, flags, at, owner) : std::nullopt; }
void mirrorInput(const PageInput& input) { if (g_mirror) g_mirror->input(input); }
void applyMirror() { if (g_mirror) g_mirror->apply(); }
void resetMirror() { if (g_mirror) g_mirror->reset(); }
bool inMirror(HWND w) { return g_mirror && w && g_mirror->contains(w); }
bool mirrorMouse(POINT& p) { return g_mirror && g_mirror->mouse(p); }
