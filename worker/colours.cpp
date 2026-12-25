// Windows of components in the colours of the player. All workers have the same ones, as Wine keeps them for all of its programs.

#include "host.h"

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>

#include <string>
#include <vector>

// The visual style that is set up in this Wine prefix. EnableTheming() turns it off, but not on again
static void useStyle() {
    const auto setting = [](const wchar_t* name) {
        wchar_t text[MAX_PATH] = {};
        DWORD size = sizeof text - sizeof *text;
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager", name, RRF_RT_REG_SZ, nullptr, text, &size);
        return std::wstring(text);
    };
    const std::wstring file = setting(L"DllName"), colour = setting(L"ColorName"), size = setting(L"SizeName");
    // These have numbers instead of names
    using Open = HRESULT(WINAPI*)(const wchar_t* file, const wchar_t* colour, const wchar_t* size, HANDLE* out, DWORD);
    using Apply = HRESULT(WINAPI*)(HANDLE style, char*, HWND);
    using Close = HRESULT(WINAPI*)(HANDLE style);
    const HMODULE library = GetModuleHandleW(L"uxtheme.dll");
    if (!library || file.empty()) return; // the plain look remains
    const auto open = reinterpret_cast<Open>(GetProcAddress(library, MAKEINTRESOURCEA(2)));
    const auto close = reinterpret_cast<Close>(GetProcAddress(library, MAKEINTRESOURCEA(3)));
    const auto apply = reinterpret_cast<Apply>(GetProcAddress(library, MAKEINTRESOURCEA(4)));
    HANDLE style = nullptr;
    if (!open || !close || !apply || FAILED(open(file.c_str(), colour.empty() ? nullptr : colour.c_str(), size.empty() ? nullptr : size.c_str(), &style, 0)) || !style) return;
    apply(style, nullptr, nullptr);
    close(style);
}

// Lists take the colours for their own when they are made. Those that a component has chosen stay
struct Before { COLORREF back, text; };
static void renewList(HWND w, const Before& before) {
    wchar_t name[32] = {};
    RealGetWindowClassW(w, name, 32);
    if (wcscmp(name, WC_LISTVIEWW)) return;
    const auto renew = [&](UINT get, UINT set, COLORREF old, int now) { if (COLORREF(SendMessageW(w, get, 0, 0)) == old) SendMessageW(w, set, 0, LPARAM(GetSysColor(now))); };
    renew(LVM_GETBKCOLOR, LVM_SETBKCOLOR, before.back, COLOR_WINDOW);
    renew(LVM_GETTEXTBKCOLOR, LVM_SETTEXTBKCOLOR, before.back, COLOR_WINDOW);
    renew(LVM_GETTEXTCOLOR, LVM_SETTEXTCOLOR, before.text, COLOR_WINDOWTEXT);
}

void useColours(const lv::bridge::Colours& colours) {
    static Before used = {GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT)};
    const Before before = used;
    // A visual style is pictures, and there are none for the dark. Without it everything goes by the colours
    if (colours.dark && IsThemeActive()) EnableTheming(FALSE);
    if (!colours.dark && !IsThemeActive()) useStyle();
    std::vector<INT> which;
    std::vector<COLORREF> what;
    for (auto& [index, c] : colours.system) {
        if (index > COLOR_MENUBAR) continue;
        which.push_back(INT(index));
        what.push_back(RGB(c >> 16 & 255, c >> 8 & 255, c & 255));
    }
    if (!which.empty()) SetSysColors(int(which.size()), which.data(), what.data()); // the style has brought its own
    used = {GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT)};
    // Wine's lists and trees go by a copy of the colours, which only such a window brings up to date. There may be none yet
    static const HWND tree = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr); // never shown
    SendMessageW(tree, WM_SYSCOLORCHANGE, 0, 0);
    EnumThreadWindows(GetCurrentThreadId(), [](HWND top, LPARAM before) -> BOOL {
        const auto tell = [](HWND w, LPARAM before) -> BOOL {
            SendMessageW(w, WM_THEMECHANGED, 0, 0);
            SendMessageW(w, WM_SYSCOLORCHANGE, 0, 0);
            renewList(w, *reinterpret_cast<const Before*>(before));
            return TRUE;
        };
        tell(top, before);
        EnumChildWindows(top, tell, before);
        RedrawWindow(top, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        return TRUE;
    }, LPARAM(&before));
}
