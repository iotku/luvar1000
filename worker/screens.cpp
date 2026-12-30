// Which screen the player is on. Components look for the screen of their window, but that is far outside of all of them
// (see mirror.cpp), so they would always find the first one. They get the player's instead.
#include "host.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <map>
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
struct Windows { std::vector<HWND> floating, hidden, tools; };
BOOL CALLBACK addWindow(HWND w, LPARAM p) { // of any thread, as components have their own. One as large as the screen would leave no way to the player
    DWORD process = 0;
    GetWindowThreadProcessId(w, &process);
    if (process != GetCurrentProcessId() || (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) return TRUE;
    Windows& all = *reinterpret_cast<Windows*>(p);
    if (IsWindowVisible(w)) { if (!IsZoomed(w)) all.floating.push_back(w); }
    else if (GetWindowLongPtrW(w, GWL_STYLE) & WS_SYSMENU && !inMirror(w)) all.hidden.push_back(w); // not our own, which are without one
    const HWND owner = GetWindow(w, GW_OWNER);
    if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW && (!owner || !IsWindowVisible(owner) || inMirror(owner))) all.tools.push_back(w);
    return TRUE;
}
void trace(const char* what, HWND w) {
    static const bool wanted = GetEnvironmentVariableA("LUVAR_TRACE_WINDOWS", nullptr, 0) != 0;
    if (!wanted) return;
    wchar_t title[80] = {};
    InternalGetWindowText(w, title, 80);
    fprintf(stderr, "%llu window %p \"%ls\": %s\n", GetTickCount64() % 1000000, static_cast<void*>(w), title, what);
    fflush(stderr);
}
// Such as the editor of AVS: the desktop leaves them out of its list of windows, so there would be no way to one that is behind
// others. Those of another window that is seen stay as they are, as they go with that
void makeOrdinary(HWND w) {
    const bool seen = IsWindowVisible(w); // the desktop looks at the kind of a window only as it appears
    const UINT rest = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (seen) SetWindowPos(w, nullptr, 0, 0, 0, 0, rest | SWP_HIDEWINDOW);
    RECT inside, now, all;
    GetClientRect(w, &inside);
    SetWindowLongPtrW(w, GWL_EXSTYLE, (GetWindowLongPtrW(w, GWL_EXSTYLE) & ~LONG_PTR(WS_EX_TOOLWINDOW)) | WS_EX_APPWINDOW);
    SetWindowPos(w, nullptr, 0, 0, 0, 0, rest | SWP_FRAMECHANGED);
    // The title bar is higher now, for which the inside is not to become smaller
    if (GetClientRect(w, &now) && GetWindowRect(w, &all)) SetWindowPos(w, nullptr, 0, 0, all.right - all.left + inside.right - now.right, all.bottom - all.top + inside.bottom - now.bottom, rest & ~SWP_NOSIZE);
    if (seen) SetWindowPos(w, nullptr, 0, 0, 0, 0, rest | SWP_SHOWWINDOW);
    trace("made an ordinary one", w);
}
bool inUse() { // the player, or a window of any component
    const HWND front = GetForegroundWindow(); // none, or the desktop, while the focus is outside of Wine
    return g_used || (front && front != GetDesktopWindow());
}
void lookAtWindows() {
    static ULONGLONG used = 0; // last
    Windows all;
    EnumWindows(addWindow, LPARAM(&all)); // from the top
    for (HWND w : all.tools) makeOrdinary(w);
    const ULONGLONG now = GetTickCount64();
    if (inUse()) used = now;
    const bool on = used && now - used < 500; // on the way from one of ours to the player neither has the focus
    static std::set<HWND> before; // those that were seen
    const std::set<HWND> seen(all.floating.begin(), all.floating.end());
    // Hidden ones, too, so that they are in front as they appear: the desktop may put a window that wants the focus behind
    std::vector<HWND> ours = all.floating;
    ours.insert(ours.end(), all.hidden.begin(), all.hidden.end());
    for (auto i = g_front.begin(); i != g_front.end();) {
        if (std::find(ours.begin(), ours.end(), *i) != ours.end()) { ++i; continue; }
        if (IsWindow(*i)) setFront(*i, false);
        i = g_front.erase(i);
    }
    for (auto i = ours.rbegin(); i != ours.rend(); ++i) { // so that they stay in order
        if (on && !(GetWindowLongPtrW(*i, GWL_EXSTYLE) & WS_EX_TOPMOST)) { trace(g_front.count(*i) ? "in front, asked once more" : "in front", *i); setFront(*i, true); g_front.insert(*i); }
        else if (!on && g_front.erase(*i)) { trace("among the others", *i); setFront(*i, false); }
    }
    // ... and then marks it as one that wants attention, which it need not, as it is in front
    static std::map<HWND, int> fresh; // how often that is still to be taken back
    for (HWND w : seen) if (!before.count(w)) { trace("appeared", w); fresh[w] = 4; }
    before = seen;
    for (auto i = fresh.begin(); i != fresh.end();) {
        if (on && seen.count(i->first)) { FLASHWINFO f = {sizeof f, i->first, FLASHW_STOP, 0, 0}; FlashWindowEx(&f); }
        if (--i->second <= 0 || !seen.count(i->first)) i = fresh.erase(i); else ++i;
    }
}
void CALLBACK onTimer(HWND, UINT, UINT_PTR, DWORD) { lookAtWindows(); }
} // namespace
bool putInFront(HWND w) {
    if (!inUse() || IsIconic(w) || IsZoomed(w) || (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) return false;
    trace("to the front", w);
    if (!(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST)) g_front.insert(w);
    setFront(w, true); // also above others that are kept there
    return true;
}
void keepInFront(bool used) {
    static const UINT_PTR timer = SetTimer(nullptr, 0, 200, onTimer);
    trace(used ? "the player is used" : "the player is not used", GetForegroundWindow());
    g_used = used;
    if (timer) lookAtWindows();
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
