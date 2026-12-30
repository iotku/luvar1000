// Which screen the player is on. Components look for the screen of their window, but that is far outside of all of them
// (see mirror.cpp), so they would always find the first one. They get the player's instead.
#include "host.h"

#include <windows.h>

#include <set>
#include <vector>

namespace {

POINT g_at = {-1, -1}; // the middle of the player's screen, in 65536ths of all screens together; -1 until it is known

// The player and Wine may count pixels differently, but the screens are arranged alike
struct Search { RECT all; HMONITOR best; double distance; };
BOOL CALLBACK closer(HMONITOR m, HDC, LPRECT r, LPARAM p) {
    auto& s = *reinterpret_cast<Search*>(p);
    const double x = ((r->left + r->right) / 2.0 - s.all.left) / (s.all.right - s.all.left) - g_at.x / 65536.0;
    const double y = ((r->top + r->bottom) / 2.0 - s.all.top) / (s.all.bottom - s.all.top) - g_at.y / 65536.0;
    if (const double d = x * x + y * y; !s.best || d < s.distance) { s.best = m; s.distance = d; }
    return TRUE;
}
BOOL CALLBACK around(HMONITOR, HDC, LPRECT r, LPARAM p) { auto& all = *reinterpret_cast<RECT*>(p); UnionRect(&all, &all, r); return TRUE; }

HMONITOR playerMonitor() {
    Search s = {};
    EnumDisplayMonitors(nullptr, nullptr, around, LPARAM(&s.all));
    if (g_at.x >= 0 && !IsRectEmpty(&s.all)) EnumDisplayMonitors(nullptr, nullptr, closer, LPARAM(&s));
    return s.best ? s.best : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}
HMONITOR orPlayers(HMONITOR found, DWORD otherwise) { return found || otherwise == MONITOR_DEFAULTTONULL ? found : playerMonitor(); }

} // namespace

RECT playerScreen() {
    MONITORINFO info = {sizeof info};
    if (!GetMonitorInfoW(playerMonitor(), &info)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0);
    return info.rcWork;
}
void useScreen(uint32_t x, uint32_t y, HWND owner) {
    g_at = {LONG(x), LONG(y)};
    const RECT r = playerScreen();
    SetWindowPos(owner, nullptr, (r.left + r.right) / 2, (r.top + r.bottom) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// The desktop does not know that these windows belong to the player, and under Wayland it cannot be told. So they would be
// lost behind it with a click on the player. While that or a window of any component is used they are above all others, and
// among them again as soon as the user goes to another program.
namespace {
bool g_used = false;
std::set<HWND> g_front; // made so by us

void setFront(HWND w, bool on) { SetWindowPos(w, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS); }
BOOL CALLBACK addFloating(HWND w, LPARAM p) { // of any thread, as components have their own. One as large as the screen would leave no way to the player
    DWORD process = 0;
    GetWindowThreadProcessId(w, &process);
    if (process == GetCurrentProcessId() && IsWindowVisible(w) && (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION && !IsZoomed(w)) reinterpret_cast<std::vector<HWND>*>(p)->push_back(w);
    return TRUE;
}
void CALLBACK lookAtWindows(HWND, UINT, UINT_PTR, DWORD) {
    std::vector<HWND> windows; // from the top
    EnumWindows(addFloating, LPARAM(&windows));
    const HWND front = GetForegroundWindow(); // none, or the desktop, while the focus is outside of Wine
    const bool on = g_used || (front && front != GetDesktopWindow());
    const std::set<HWND> now(windows.begin(), windows.end());
    for (auto i = g_front.begin(); i != g_front.end();) {
        if (now.count(*i)) { ++i; continue; }
        if (IsWindow(*i)) setFront(*i, false);
        i = g_front.erase(i);
    }
    for (auto i = windows.rbegin(); i != windows.rend(); ++i) { // so that they stay in order
        if (on && !g_front.count(*i) && !(GetWindowLongPtrW(*i, GWL_EXSTYLE) & WS_EX_TOPMOST)) { setFront(*i, true); g_front.insert(*i); }
        else if (!on && g_front.erase(*i)) setFront(*i, false);
    }
}
} // namespace
void keepInFront(bool used) {
    static const UINT_PTR timer = SetTimer(nullptr, 0, 300, lookAtWindows);
    g_used = used;
    if (timer) lookAtWindows(nullptr, 0, 0, 0);
}

// For the component in place of those of Windows
HMONITOR WINAPI monitorOfWindow(HWND w, DWORD otherwise) {
    if (inMirror(w)) return playerMonitor();
    return orPlayers(MonitorFromWindow(w, MONITOR_DEFAULTTONULL), otherwise);
}
HMONITOR WINAPI monitorAt(POINT p, DWORD otherwise) {
    if (otherwise == MONITOR_DEFAULTTOPRIMARY) return MonitorFromPoint(p, otherwise); // how one asks for the first
    return orPlayers(MonitorFromPoint(p, MONITOR_DEFAULTTONULL), otherwise);
}
HMONITOR WINAPI monitorAround(LPCRECT r, DWORD otherwise) { return orPlayers(MonitorFromRect(r, MONITOR_DEFAULTTONULL), otherwise); }
BOOL WINAPI mousePosition(LPPOINT p) {
    if (p && mirrorMouse(*p)) return TRUE;
    return GetCursorPos(p);
}
// A panel that leaves our window for its own full screen lands on the first screen. Wine makes it a full screen there before it
// moves it, and then KWin no longer lets it move. So it is on the player's screen before it is shown.
HWND WINAPI putInto(HWND w, HWND parent) {
    const bool leaves = (!parent || parent == GetDesktopWindow()) && inMirror(w);
    MONITORINFO info = {sizeof info};
    const bool known = leaves && GetMonitorInfoW(playerMonitor(), &info);
    const HWND before = SetParent(w, parent);
    if (before && known) SetWindowPos(w, nullptr, info.rcMonitor.left, info.rcMonitor.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    return before;
}
