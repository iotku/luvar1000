// The window with a component's preferences. The player has a tree of all pages; here, those of one
// component are tabs, and what it adds to the advanced preferences is a list on the last one.

#include "host.h"
#include "window.h"

#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <memory>

namespace {

enum Id { kReset = 100, kTabs, kList, kEdit };

class Advanced : public Handler {
    struct Entry {
        advconfig_entry::ptr entry;
        service_ptr_t<advconfig_entry_checkbox> check; // either this
        service_ptr_t<advconfig_entry_string> text;    // or this
        std::wstring name, value, valueBefore;
        bool on = false, onBefore = false;
    };
    std::vector<Entry> entries_;
    HWND list_ = nullptr, label_ = nullptr, edit_ = nullptr;
    int current_ = -1;
    bool filling_ = false; // so what changes is not the user's doing

    void showRow(int i) {
        const Entry& e = entries_[size_t(i)];
        const bool before = filling_;
        filling_ = true;
        ListView_SetItemState(list_, i, INDEXTOSTATEIMAGEMASK(e.check.is_valid() ? (e.on ? 2 : 1) : 0), LVIS_STATEIMAGEMASK);
        if (e.text.is_valid()) ListView_SetItemText(list_, i, 1, const_cast<wchar_t*>(e.value.c_str()));
        filling_ = before;
    }
    void select(int i) {
        current_ = i;
        const bool text = i >= 0 && entries_[size_t(i)].text.is_valid();
        filling_ = true;
        SetWindowTextW(label_, text ? entries_[size_t(i)].name.c_str() : L"");
        SetWindowTextW(edit_, text ? entries_[size_t(i)].value.c_str() : L"");
        filling_ = false;
        EnableWindow(edit_, text);
    }
    void toggled(int i) {
        Entry& e = entries_[size_t(i)];
        const bool on = ListView_GetCheckState(list_, i) != 0;
        if (e.check.is_empty()) return showRow(i);
        if (e.check->is_radio()) { // one of its branch is always on
            if (on) for (size_t k = 0; k < entries_.size(); ++k)
                if (auto& other = entries_[k]; other.check.is_valid() && other.check->is_radio() && other.entry->get_parent() == e.entry->get_parent()) { other.on = int(k) == i; showRow(int(k)); }
            return showRow(i);
        }
        e.on = on;
    }

public:
    Advanced(const std::vector<advconfig_entry::ptr>& all, HWND parent) {
        for (auto& a : all) {
            Entry e;
            e.entry = a;
            a->service_query_t(e.check);
            a->service_query_t(e.text);
            if (e.check.is_empty() && e.text.is_empty()) continue; // a branch
            pfc::string8 name;
            a->get_name(name);
            for (GUID up = a->get_parent();;) {
                const auto branch = std::find_if(all.begin(), all.end(), [&](auto& b) { return b->get_guid() == up; });
                if (branch == all.end() || name.length() > 1000) break;
                pfc::string8 above;
                (*branch)->get_name(above);
                name = pfc::format(above, " / ", name);
                up = (*branch)->get_parent();
            }
            e.name = wide(name);
            if (e.check.is_valid()) e.on = e.onBefore = e.check->get_state();
            else { pfc::string8 v; e.text->get_state(v); e.value = e.valueBefore = wide(v); }
            entries_.push_back(std::move(e));
        }
        create(L"", WS_CHILD, WS_EX_CONTROLPARENT, parent);
        list_ = make(window, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, kList, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        label_ = make(window, WC_STATICW, L"", SS_ENDELLIPSIS | SS_NOPREFIX);
        edit_ = make(window, WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kEdit, WS_EX_CLIENTEDGE);
        LVCOLUMNW c = {LVCF_TEXT | LVCF_WIDTH};
        c.cx = lineHeight() * 20; c.pszText = const_cast<wchar_t*>(L"Setting");
        ListView_InsertColumn(list_, 0, &c);
        c.cx = lineHeight() * 9; c.pszText = const_cast<wchar_t*>(L"Value");
        ListView_InsertColumn(list_, 1, &c);
        filling_ = true;
        for (size_t i = 0; i < entries_.size(); ++i) {
            LVITEMW item = {LVIF_TEXT};
            item.iItem = int(i);
            item.pszText = const_cast<wchar_t*>(entries_[i].name.c_str());
            ListView_InsertItem(list_, &item);
            showRow(int(i));
        }
        filling_ = false;
        select(-1);
        SetWindowPos(window, nullptr, 0, 0, lineHeight() * 30, lineHeight() * 18, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    LRESULT on(UINT m, WPARAM w, LPARAM l) override {
        if (m == WM_SIZE && list_) {
            const int line = lineHeight(), width = LOWORD(l), below = line * 3;
            MoveWindow(list_, 0, 0, width, std::max(HIWORD(l) - below - line / 2, 0), TRUE);
            ListView_SetColumnWidth(list_, 0, std::max(width - line * 11, line * 8)); // leaves room for the values and a scroll bar
            MoveWindow(label_, 0, HIWORD(l) - below, width, line + 2, TRUE);
            MoveWindow(edit_, 0, HIWORD(l) - below + line + line / 4, width, line + line / 2, TRUE);
            return 0;
        }
        if (m == WM_NOTIFY && !filling_ && reinterpret_cast<NMHDR*>(l)->idFrom == kList && reinterpret_cast<NMHDR*>(l)->code == LVN_ITEMCHANGED) {
            const auto& n = *reinterpret_cast<NMLISTVIEW*>(l);
            const UINT flipped = n.uOldState ^ n.uNewState;
            if (n.iItem >= 0 && (n.uChanged & LVIF_STATE)) {
                if (flipped & LVIS_STATEIMAGEMASK) toggled(n.iItem);
                if ((flipped & LVIS_SELECTED) && (n.uNewState & LVIS_SELECTED)) select(n.iItem);
            }
            return 0;
        }
        if (m == WM_COMMAND && !filling_ && LOWORD(w) == kEdit && HIWORD(w) == EN_CHANGE && current_ >= 0) {
            entries_[size_t(current_)].value = textOf(edit_);
            showRow(current_);
            return 0;
        }
        return Handler::on(m, w, l);
    }
    void apply() { // only what was changed here, as the other pages may set the same things
        for (auto& e : entries_) {
            if (e.check.is_valid()) { if (e.on != e.onBefore) e.check->set_state(e.onBefore = e.on); continue; }
            if (e.value == e.valueBefore) continue;
            e.valueBefore = e.value;
            pfc::string8 now = pfc::stringcvt::string_utf8_from_wide(e.value.c_str()).get_ptr();
            if (service_ptr_t<advconfig_entry_string_v2> v2; e.text->service_query_t(v2)) v2->validate(now);
            e.text->set_state(now);
        }
    }
    void reset() {
        for (size_t i = 0; i < entries_.size(); ++i) {
            Entry& e = entries_[i];
            if (service_ptr_t<advconfig_entry_checkbox_v2> v2; e.check.is_valid() && e.check->service_query_t(v2)) e.on = v2->get_default_state();
            if (service_ptr_t<advconfig_entry_string_v2> v2; e.text.is_valid() && e.text->service_query_t(v2)) { pfc::string8 s; v2->get_default_state(s); e.value = wide(s); }
            showRow(int(i));
        }
        select(current_);
    }
};

class Changes : public preferences_page_callback {
public:
    void on_state_changed() override {} // asked for when it is needed
};

class Frame : public Handler {
    std::vector<SettingsTab> tabs_;
    HWND bar_ = nullptr, buttons_[3] = {};
    size_t shown_ = 0;
    static Frame* open_;

    RECT inside() const { // of the tabs
        RECT r;
        GetClientRect(window, &r);
        const int gap = lineHeight() / 2;
        r = {gap, gap, r.right - gap, r.bottom - lineHeight() * 2 - gap * 2};
        if (bar_) { TabCtrl_AdjustRect(bar_, FALSE, &r); InflateRect(&r, -gap / 2, -gap / 2); }
        return r;
    }
    void arrange() {
        RECT all;
        GetClientRect(window, &all);
        const int line = lineHeight(), gap = line / 2, width = line * 6, height = line * 2, y = all.bottom - gap - height;
        if (bar_) MoveWindow(bar_, gap, gap, all.right - 2 * gap, y - 2 * gap, TRUE);
        MoveWindow(buttons_[0], gap, y, width, height, TRUE);
        MoveWindow(buttons_[1], all.right - 2 * (width + gap), y, width, height, TRUE);
        MoveWindow(buttons_[2], all.right - width - gap, y, width, height, TRUE);
        const RECT r = inside();
        for (auto& t : tabs_) if (t.window) SetWindowPos(t.window, HWND_TOP, r.left, r.top, std::max<LONG>(r.right - r.left, 0), std::max<LONG>(r.bottom - r.top, 0), SWP_NOACTIVATE);
    }
    void showTab(size_t which) {
        shown_ = which;
        for (size_t i = 0; i < tabs_.size(); ++i) ShowWindow(tabs_[i].window, i == which ? SW_SHOW : SW_HIDE);
    }
public:
    bool done = false;
    static Frame* open() { return open_; }
    void select(size_t tab) {
        if (tab >= tabs_.size()) return;
        if (bar_) TabCtrl_SetCurSel(bar_, int(tab));
        showTab(tab);
    }

    Frame(const Settings& s, const std::string& title, HWND owner, size_t first) {
        create(wide(title.c_str()).c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN, WS_EX_CONTROLPARENT | WS_EX_DLGMODALFRAME, owner);
        const auto names = s.names();
        if (names.size() > 1) {
            bar_ = make(window, WC_TABCONTROLW, L"", WS_TABSTOP | WS_CLIPSIBLINGS, kTabs);
            for (size_t i = 0; i < names.size(); ++i) {
                std::wstring name = wide(names[i].c_str());
                TCITEMW item = {TCIF_TEXT};
                item.pszText = name.data();
                TabCtrl_InsertItem(bar_, int(i), &item);
            }
        }
        for (size_t i = 0; i < names.size(); ++i) tabs_.push_back(makeSettingsTab(s, i, window));
        buttons_[0] = make(window, WC_BUTTONW, L"Reset page", WS_TABSTOP, kReset);
        buttons_[1] = make(window, WC_BUTTONW, L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK);
        buttons_[2] = make(window, WC_BUTTONW, L"Cancel", WS_TABSTOP, IDCANCEL);

        // As large as the largest page, and in the middle of the screen
        const int line = lineHeight(), gap = line / 2;
        SIZE room = {line * 26, line * 10};
        for (auto& t : tabs_) { room.cx = std::max(room.cx, t.room.cx); room.cy = std::max(room.cy, t.room.cy); }
        RECT r = {0, 0, room.cx, room.cy}, screen;
        if (bar_) { InflateRect(&r, gap / 2, gap / 2); TabCtrl_AdjustRect(bar_, TRUE, &r); }
        r = {0, 0, r.right - r.left + 2 * gap, r.bottom - r.top + 3 * gap + 2 * line};
        AdjustWindowRectEx(&r, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)));
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &screen, 0);
        const LONG width = std::min(r.right - r.left, screen.right - screen.left), height = std::min(r.bottom - r.top, screen.bottom - screen.top);
        SetWindowPos(window, nullptr, (screen.left + screen.right - width) / 2, (screen.top + screen.bottom - height) / 2, width, height, SWP_NOZORDER);
        arrange();
        showTab(0);
        select(first);
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
        if (const HWND start = GetNextDlgTabItem(window, nullptr, FALSE)) SetFocus(start);
        open_ = this;
    }
    ~Frame() {
        open_ = nullptr;
        for (auto& t : tabs_) t.close();
        DestroyWindow(window);
    }
    LRESULT on(UINT m, WPARAM w, LPARAM l) override {
        switch (m) {
        case WM_SIZE: if (buttons_[2]) arrange(); return 0;
        case WM_CLOSE: done = true; return 0;
        case WM_NOTIFY:
            if (bar_ && reinterpret_cast<NMHDR*>(l)->hwndFrom == bar_ && reinterpret_cast<NMHDR*>(l)->code == TCN_SELCHANGE) showTab(size_t(TabCtrl_GetCurSel(bar_)));
            return 0;
        case WM_COMMAND:
            try {
                if (LOWORD(w) == IDOK) { for (auto& t : tabs_) t.apply(); done = true; }
                if (LOWORD(w) == IDCANCEL) done = true;
                if (LOWORD(w) == kReset) tabs_[shown_].reset();
            } catch (std::exception const& e) { MessageBoxW(window, wide(e.what()).c_str(), L"Settings", MB_ICONERROR); }
            return 0;
        }
        return Handler::on(m, w, l);
    }
};

Frame* Frame::open_ = nullptr;

} // namespace

void showSettingsTab(size_t tab) { if (Frame::open()) Frame::open()->select(tab); }

SettingsTab makeSettingsTab(const Settings& s, size_t tab, HWND parent) {
    SettingsTab t;
    if (tab >= s.pages.size()) {
        const auto advanced = std::make_shared<Advanced>(s.advanced, parent);
        t.window = advanced->window;
        t.apply = [advanced] { advanced->apply(); };
        t.reset = [advanced] { advanced->reset(); };
        t.close = [w = t.window] { DestroyWindow(w); };
    } else {
        preferences_page::ptr page = s.pages[tab];
        preferences_page_instance::ptr instance;
        std::string problem = "This page cannot be shown";
        try {
            if (service_ptr_t<preferences_page_v3> v3; page->service_query_t(v3)) {
                instance = v3->instantiate(parent, new service_impl_t<Changes>());
                if (instance.is_valid()) t.window = HWND(instance->get_wnd());
            } else t.window = HWND(page->create(parent));
        } catch (std::exception const& e) { problem += std::string(": ") + e.what(); }
        if (!t.window) { instance.release(); page.release(); t.window = make(parent, WC_STATICW, wide(problem.c_str()).c_str(), 0); }
        SetWindowLongPtrW(t.window, GWL_EXSTYLE, GetWindowLongPtrW(t.window, GWL_EXSTYLE) | WS_EX_CONTROLPARENT);
        t.apply = [instance] { if (instance.is_valid() && (instance->get_state() & preferences_state::changed)) instance->apply(); };
        t.reset = [instance, page] {
            if (instance.is_valid()) instance->reset();
            else if (page.is_valid() && page->reset_query()) page->reset();
        };
        t.close = [w = t.window, instance]() mutable { DestroyWindow(w); instance.release(); }; // in this order, as the SDK asks
    }
    RECT r;
    GetWindowRect(t.window, &r);
    // Some pages are smaller than what they hold, and count on the space that the player gives them
    const int gap = lineHeight() / 4;
    for (HWND c = GetWindow(t.window, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        RECT in;
        if (GetWindowLongPtrW(c, GWL_STYLE) & WS_VISIBLE) { GetWindowRect(c, &in); r.right = std::max<LONG>(r.right, in.right + gap); r.bottom = std::max<LONG>(r.bottom, in.bottom + gap); }
    }
    t.room = {r.right - r.left, r.bottom - r.top};
    return t;
}

// Below which of the player's own branches something is
template <size_t N> std::vector<std::string> below(const std::pair<const GUID*, std::vector<std::string>> (&known)[N], const GUID& parent, const char* otherwise) {
    for (auto& [guid, place] : known) if (*guid == parent) return place;
    return {otherwise};
}

std::vector<std::string> Settings::place(size_t tab) const {
    using P = preferences_page;
    using A = advconfig_branch;
    static const std::pair<const GUID*, std::vector<std::string>> kPages[] = {
        {&P::guid_root, {}}, {&P::guid_tools, {"Tools"}}, {&P::guid_media_library, {"Media Library"}}, {&P::guid_display, {"Display"}},
        {&P::guid_playback, {"Playback"}}, {&P::guid_input, {"Playback", "Decoding"}}, {&P::guid_dsp, {"Playback", "DSP Manager"}},
        {&P::guid_output, {"Playback", "Output"}}, {&P::guid_visualisations, {"Display", "Visualisations"}}, {&P::guid_components, {"Components"}},
        {&P::guid_keyboard_shortcuts, {"Keyboard Shortcuts"}}, {&P::guid_advanced, {"Advanced"}}};
    static const std::pair<const GUID*, std::vector<std::string>> kAdvanced[] = {
        {&A::guid_root, {"Advanced"}}, {&A::guid_branch_tools, {"Advanced", "Tools"}}, {&A::guid_branch_playback, {"Advanced", "Playback"}},
        {&A::guid_branch_decoding, {"Advanced", "Decoding"}}, {&A::guid_branch_display, {"Advanced", "Display"}}, {&A::guid_branch_tagging, {"Advanced", "Tagging"}}};
    if (tab >= pages.size()) { // named after its own branch, or else after an entry in one of the player's
        std::vector<std::string> out = {"Advanced"};
        std::pair<bool, std::string> best = {true, ""};
        for (auto& a : advanced) {
            const GUID up = a->get_parent();
            if (std::any_of(advanced.begin(), advanced.end(), [&](auto& b) { return b->get_guid() == up; })) continue;
            pfc::string8 name;
            a->get_name(name);
            service_ptr_t<advconfig_branch> branch;
            const std::pair<bool, std::string> one = {!a->service_query_t(branch), name.get_ptr()};
            if (out.size() > 1 && best <= one) continue;
            best = one;
            out = below(kAdvanced, up, "Advanced");
            out.push_back(one.second);
        }
        return out;
    }
    const auto all = names();
    std::vector<std::string> own = {all[tab]};
    GUID up = pages[tab]->get_parent_guid();
    for (size_t depth = 0; depth < pages.size(); ++depth) { // it may be below others of the component
        const auto parent = std::find_if(pages.begin(), pages.end(), [&](auto& p) { return p->get_guid() == up; });
        if (parent == pages.end()) break;
        own.insert(own.begin(), all[size_t(parent - pages.begin())]);
        up = (*parent)->get_parent_guid();
    }
    auto out = below(kPages, up, "Tools");
    out.insert(out.end(), own.begin(), own.end());
    return out;
}

std::vector<std::string> Settings::names() const {
    std::vector<std::string> out;
    for (auto& p : pages) { const char* name = p->get_name(); out.push_back(name && *name ? name : "Settings"); }
    for (auto& a : advanced)
        if (service_ptr_t<advconfig_branch> branch; !a->service_query_t(branch)) { out.push_back("Advanced"); break; }
    return out;
}

void Settings::show(const std::string& title, HWND owner, size_t tab) const {
    Frame frame(*this, title, owner, tab);
    for (MSG m; !frame.done;) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got <= 0) { if (!got) PostQuitMessage(int(m.wParam)); return; }
        if (IsDialogMessageW(frame.window, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}
