// Visualisations and other panels of components: panels, which the player shows as pictures, and commands that open a window.
#include "host.h"
#include "window.h"

#include <SDK/menu.h>
#include <SDK/configStore.h>

#include <algorithm>
#include <memory>

std::string idOf(const GUID& g) {
    std::string out;
    for (size_t i = 0; i < sizeof g; ++i) { const uint8_t b = reinterpret_cast<const uint8_t*>(&g)[i]; out += "0123456789abcdef"[b >> 4]; out += "0123456789abcdef"[b & 15]; }
    return out;
}

namespace {

using lv::bridge::Bytes;

bool g_dark = false;

class Host : public ui_element_instance_callback_v3 {
public:
    bool seen = true;
    std::function<void()> resized;
    void on_min_max_info_change() override { if (resized) resized(); }
    void on_alt_pressed(bool) override {}
    bool query_color(const GUID& what, t_ui_color& out) override { // the others are those of Windows, which follow the player
        if (what != ui_color_darkmode) return false;
        out = g_dark ? 0 : 0xFFFFFF;
        return true;
    }
    bool request_activation(service_ptr_t<ui_element_instance>) override { return true; }
    bool is_edit_mode_enabled() override { return false; }
    void request_replace(service_ptr_t<ui_element_instance>) override {}
    t_ui_font query_font_ex(const GUID&) override { return font(); }
    bool is_elem_visible(service_ptr_t<ui_element_instance>) override { return seen; }
    t_size notify(ui_element_instance*, const GUID&, t_size, const void*, t_size) override { return 0; }
};

// Geiss 0.0.6 never returns from one of its movements ("terra") when its picture is more than 1.4 times as high as wide:
// it takes the root of a negative number, and waits for the result to become positive. Its pictures may be smaller than
// the panel, and their centre is up to 15 of their pixels off.
int widthFor(int width, int height) {
    static const bool geiss = GetModuleHandleW(L"foo_vis_geiss.dll");
    return geiss ? std::max(width, (height + 120) * 10 / 14) : width;
}

// Around the panel, as some take their parent for a window of the player
class Panel : public Handler {
    const GUID id_;
    const service_ptr_t<service_impl_t<Host>> host_ = new service_impl_t<Host>();
    ui_element_instance::ptr panel_;
    Bytes told_; // the settings that the player has

public:
    Panel(const ui_element::ptr& element, const Bytes& settings, HWND parent) : id_(element->get_guid()) {
        create(L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, WS_EX_CONTROLPARENT, parent);
        try {
            panel_ = element->instantiate(window, settings.empty() ? element->get_default_configuration() : ui_element_config::g_create(id_, settings.data(), settings.size()), host_);
            if (panel_.is_empty() || !panel_->get_wnd()) throw exception_io_data("the component made no window");
        } catch (...) { panel_.release(); DestroyWindow(window); throw; }
        told_ = settings;
        ShowWindow(HWND(panel_->get_wnd()), SW_SHOW);
    }
    SIZE least() const {
        try {
            const auto i = panel_->get_min_max_info();
            return {LONG(std::min(i.m_min_width, lv::bridge::kMaxPage)), LONG(std::min(i.m_min_height, lv::bridge::kMaxPage))};
        } catch (std::exception const&) { return {}; }
    }
    void keep() { // its settings, if they are new
        const auto c = panel_->get_configuration();
        if (c.is_empty()) return;
        const auto* data = static_cast<const uint8_t*>(c->get_data());
        Bytes now(data, data + c->get_data_size());
        if (now.empty() || now == told_) return;
        told_ = now;
        lv::bridge::Writer w;
        w.blob(now);
        sendEvent(lv::bridge::Msg::PanelChanged, w.data);
    }
    void see(bool on) {
        if (std::exchange(host_->seen, on) != on) panel_->notify(ui_element_notify_visibility_changed, on, nullptr, 0);
    }
    void recolour() { panel_->notify(ui_element_notify_colors_changed, 0, nullptr, 0); }
    LRESULT on(UINT m, WPARAM w, LPARAM l) override {
        if (m == WM_SIZE && panel_.is_valid()) {
            const int width = LOWORD(l), height = HIWORD(l), wide = widthFor(width, height);
            SetWindowPos(HWND(panel_->get_wnd()), nullptr, (width - wide) / 2, 0, wide, height, SWP_NOZORDER | SWP_NOACTIVATE); // its middle is seen
            return 0;
        }
        if (m == WM_SETFOCUS && panel_.is_valid()) { panel_->set_default_focus(); return 0; }
        return Handler::on(m, w, l);
    }
};
Panel* g_panel = nullptr; // until the worker ends

struct Entry { std::string id, name; ui_element::ptr panel; mainmenu_commands::ptr commands; t_uint32 command = 0; };
std::vector<Entry> entriesOf(const Visuals& v) {
    std::vector<Entry> out;
    for (auto& p : v.panels) {
        pfc::string8 name;
        p->get_name(name);
        out.push_back({idOf(p->get_guid()), name.c_str(), p, {}, 0});
    }
    for (auto& c : v.commands)
        for (t_uint32 i = 0, n = c->get_command_count(); i < n; ++i) {
            pfc::string8 name;
            t_uint32 flags = 0;
            if (!c->get_display(i, name, flags) || (flags & (mainmenu_commands::flag_defaulthidden | mainmenu_commands::flag_disabled))) continue;
            // Some have a command for their panel, too
            if (std::any_of(out.begin(), out.end(), [&](auto& e) { return e.name == name.c_str(); })) continue;
            out.push_back({idOf(c->get_command(i)), name.c_str(), {}, c, i});
        }
    return out;
}

} // namespace

std::vector<Visual> Visuals::list() const {
    std::vector<Visual> out;
    for (auto& e : entriesOf(*this)) out.push_back({e.id, e.name, e.panel.is_valid(), !e.panel.is_valid() || e.panel->get_subclass() == ui_element_subclass_playback_visualisation});
    return out;
}

void Visuals::open(const std::string& id) const {
    for (auto& e : entriesOf(*this)) if (e.id == id && e.commands.is_valid()) return e.commands->execute(e.command, nullptr);
    throw exception_io_data("the component has no such visualisation");
}

SIZE Visuals::show(const std::string& id, const Bytes& settings, SIZE size, const std::string& file, uint32_t number) const {
    if (g_panel) throw exception_io_data("a panel is already shown");
    for (auto& e : entriesOf(*this)) {
        if (e.id != id || e.panel.is_empty()) continue;
        mirrorPanel([&](HWND parent) { g_panel = new Panel(e.panel, settings, parent); return g_panel->window; }, size, file, number);
        return g_panel->least();
    }
    throw exception_io_data("the component has no such panel");
}

void keepPanel() {
    if (!g_panel) return;
    try { g_panel->keep(); } catch (std::exception const& e) { fprintf(stderr, "panel: %s\n", e.what()); }
    saveConfig();
}
void seePanel(bool on) { if (g_panel) g_panel->see(on); }
void recolourPanel(bool dark) { g_dark = dark; if (g_panel) g_panel->recolour(); }
