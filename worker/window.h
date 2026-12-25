// Helpers for the worker's own windows.
#pragma once
#include <SDK/foobar2000.h>

#include <windows.h>

#include <string>

inline std::wstring wide(const char* s) { return pfc::stringcvt::string_wide_from_utf8(s ? s : "").get_ptr(); }
inline std::wstring textOf(HWND w) {
    std::wstring s(size_t(GetWindowTextLengthW(w)) + 1, L'\0');
    s.resize(size_t(GetWindowTextW(w, s.data(), int(s.size()))));
    return s;
}
inline HFONT font() {
    static const HFONT f = [] {
        NONCLIENTMETRICSW m = {sizeof m};
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0);
        return CreateFontIndirectW(&m.lfMessageFont);
    }();
    return f;
}
inline int lineHeight() { // so that everything grows with the text
    static const int height = [] {
        const HDC dc = GetDC(nullptr);
        const HGDIOBJ old = SelectObject(dc, font());
        TEXTMETRICW t = {};
        GetTextMetricsW(dc, &t);
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
        return int(t.tmHeight);
    }();
    return height;
}
inline HWND make(HWND parent, const wchar_t* kind, const wchar_t* text, DWORD style, int id = 0, DWORD more = 0) {
    const HWND w = CreateWindowExW(more, kind, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, parent, HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(w, WM_SETFONT, WPARAM(font()), TRUE);
    return w;
}

// Windows whose messages go to an object.
struct Handler {
    HWND window = nullptr;
    virtual ~Handler() = default;
    virtual LRESULT on(UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NEXTDLGCTL) { // how Wine's IsDialogMessage handles Tab
            const HWND to = l ? HWND(w) : GetNextDlgTabItem(window, GetFocus(), w != 0);
            if (!to) return 0;
            SetFocus(to);
            if (SendMessageW(to, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL) SendMessageW(to, EM_SETSEL, 0, -1);
            return 0;
        }
        return DefWindowProcW(window, m, w, l);
    }
    void create(const wchar_t* title, DWORD style, DWORD more, HWND parent) {
        static const ATOM once = [] {
            WNDCLASSW c = {};
            c.lpfnWndProc = [](HWND w, UINT m, WPARAM wp, LPARAM lp) -> LRESULT {
                if (m == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
                auto* h = reinterpret_cast<Handler*>(GetWindowLongPtrW(w, GWLP_USERDATA));
                if (!h) return DefWindowProcW(w, m, wp, lp);
                h->window = w;
                return h->on(m, wp, lp);
            };
            c.hInstance = GetModuleHandleW(nullptr);
            c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // the arrow
            c.hbrBackground = HBRUSH(COLOR_BTNFACE + 1);
            c.lpszClassName = L"ComponentWindow";
            return RegisterClassW(&c);
        }();
        (void)once;
        CreateWindowExW(more, L"ComponentWindow", title, style, 0, 0, 100, 100, parent, nullptr, GetModuleHandleW(nullptr), this);
    }
};
