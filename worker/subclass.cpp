// SetWindowSubclass() and what belongs to it, for components. Wine keeps the list for each window on its server and asks for it
// several times for each message, which a component that sends thousands of them at a click takes seconds for. Here it is kept in
// this process. As in Windows, all of it is only for the thread that the window belongs to.
#include "host.h"

#include <commctrl.h>

#include <algorithm>
#include <memory>
#include <unordered_map>

namespace {

struct One { SUBCLASSPROC function; UINT_PTR id; DWORD_PTR data; };
struct Chain {
    WNDPROC before = nullptr;
    std::vector<std::shared_ptr<One>> all; // the last one set comes first
    std::vector<std::shared_ptr<One>> now; // of the message under way
    size_t next = 0;                       // of these
    int running = 0;                       // messages, one inside the other
    bool destroyed = false;
};
thread_local std::unordered_map<HWND, std::shared_ptr<Chain>> t_chains;
thread_local HWND t_lastWindow = nullptr;
thread_local std::shared_ptr<Chain> t_last;

std::shared_ptr<Chain> chainOf(HWND window) {
    if (window == t_lastWindow && t_last) return t_last;
    const auto at = t_chains.find(window);
    if (at == t_chains.end()) return nullptr;
    t_lastWindow = window;
    return t_last = at->second;
}
void forget(HWND window) {
    if (t_lastWindow == window) { t_lastWindow = nullptr; t_last = nullptr; }
    t_chains.erase(window);
}

LRESULT callNext(Chain& c, HWND window, UINT m, WPARAM w, LPARAM l) {
    const size_t was = c.next;
    LRESULT result = 0;
    while (c.next < c.now.size() && !c.now[c.next]->function) ++c.next; // removed meanwhile
    if (c.next < c.now.size()) {
        const auto one = c.now[c.next++];
        result = one->function(window, m, w, l, one->id, one->data);
    } else result = IsWindowUnicode(window) ? CallWindowProcW(c.before, window, m, w, l) : CallWindowProcA(c.before, window, m, w, l);
    c.next = was;
    return result;
}

LRESULT CALLBACK subclassed(HWND window, UINT m, WPARAM w, LPARAM l);
WNDPROC current(HWND window) { return reinterpret_cast<WNDPROC>(IsWindowUnicode(window) ? GetWindowLongPtrW(window, GWLP_WNDPROC) : GetWindowLongPtrA(window, GWLP_WNDPROC)); }
WNDPROC replace(HWND window, WNDPROC by) {
    return reinterpret_cast<WNDPROC>(IsWindowUnicode(window) ? SetWindowLongPtrW(window, GWLP_WNDPROC, LONG_PTR(by)) : SetWindowLongPtrA(window, GWLP_WNDPROC, LONG_PTR(by)));
}
void endIfUnused(HWND window, Chain& c) {
    if (c.running || (!c.all.empty() && !c.destroyed)) return;
    if (!c.destroyed) {
        if (current(window) != &subclassed) return; // someone came after us and still calls us, so this stays and only passes on
        replace(window, c.before);
    }
    forget(window);
}

LRESULT CALLBACK subclassed(HWND window, UINT m, WPARAM w, LPARAM l) {
    const auto c = chainOf(window); // stays, whatever happens to the window meanwhile
    if (!c) return DefWindowProcW(window, m, w, l);
    auto before = c->all;
    std::swap(before, c->now);
    const size_t next = c->next;
    c->next = 0;
    ++c->running;
    const LRESULT result = callNext(*c, window, m, w, l);
    --c->running;
    c->next = next;
    std::swap(before, c->now);
    if (m == WM_NCDESTROY) c->destroyed = true;
    endIfUnused(window, *c);
    return result;
}

bool isOurs(HWND window) { return window && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId(); }
template <class C> auto find(C& all, SUBCLASSPROC function, UINT_PTR id) { return std::find_if(all.begin(), all.end(), [&](auto& o) { return o->function == function && o->id == id; }); }

BOOL WINAPI set(HWND window, SUBCLASSPROC function, UINT_PTR id, DWORD_PTR data) {
    if (!function || !isOurs(window)) return FALSE;
    auto c = chainOf(window);
    if (!c) {
        c = std::make_shared<Chain>();
        t_chains[window] = c; // first, as messages may come at once
        c->before = current(window);
        if (!replace(window, &subclassed)) { forget(window); return FALSE; }
    }
    if (const auto at = find(c->all, function, id); at != c->all.end()) (*at)->data = data;
    else c->all.insert(c->all.begin(), std::make_shared<One>(One{function, id, data}));
    return TRUE;
}
BOOL WINAPI get(HWND window, SUBCLASSPROC function, UINT_PTR id, DWORD_PTR* data) {
    if (data) *data = 0;
    const auto c = isOurs(window) ? chainOf(window) : nullptr;
    if (!c) return FALSE;
    const auto at = find(c->all, function, id);
    if (at == c->all.end()) return FALSE;
    if (data) *data = (*at)->data;
    return TRUE;
}
BOOL WINAPI removeOne(HWND window, SUBCLASSPROC function, UINT_PTR id) {
    const auto c = isOurs(window) ? chainOf(window) : nullptr;
    if (!c) return FALSE;
    const auto at = find(c->all, function, id);
    if (at == c->all.end()) return FALSE;
    (*at)->function = nullptr; // it may be next in a message under way
    c->all.erase(at);
    endIfUnused(window, *c);
    return TRUE;
}
LRESULT WINAPI pass(HWND window, UINT m, WPARAM w, LPARAM l) {
    const auto c = isOurs(window) ? chainOf(window) : nullptr;
    if (!c || !c->running) return DefWindowProcW(window, m, w, l);
    return callNext(*c, window, m, w, l);
}

} // namespace

void* subclassFunction(const void* theirs) {
    static const auto at = [](int number) { return reinterpret_cast<const void*>(GetProcAddress(GetModuleHandleW(L"comctl32.dll"), MAKEINTRESOURCEA(number))); };
    static const struct { const void* theirs; void* ours; } all[] = {
        {at(410), reinterpret_cast<void*>(&set)}, {at(411), reinterpret_cast<void*>(&get)}, {at(412), reinterpret_cast<void*>(&removeOne)}, {at(413), reinterpret_cast<void*>(&pass)}};
    if (!theirs) return nullptr;
    for (auto& a : all) if (a.theirs == theirs) return a.ours;
    return nullptr;
}
