// window: the panel itself, its properties, timers, colours and fonts, tooltips
#include "host.h"
#include "../look.h"

#include <QApplication>
#include <QCursor>
#include <QJsonArray>
#include <QToolTip>

namespace lv::ui::script {

namespace {
std::set<Host*>& hosts() { static std::set<Host*> all; return all; } // that run

class Tooltip : public HostObject {
public:
    static constexpr char kKind[] = "FbTooltip";
    const char* kind() const override { return kKind; }
    QString text;
    int width = 0; // 0: any
    bool shown = false;
};

QJsonValue toJson(const Value& v) {
    if (const auto* b = v.get<bool>()) return *b;
    if (const auto* n = v.get<double>()) return *n;
    if (const auto* s = v.get<QString>()) return *s;
    throw Error("a property can be a number, a text, or true and false");
}
Value fromJson(const QJsonValue& v) { return v.isBool() ? Value(v.toBool()) : v.isDouble() ? Value(v.toDouble()) : v.isString() ? Value(v.toString()) : Value(nullptr); }

Qt::CursorShape cursor(int id) { // numbers of Windows
    switch (id) {
    case 32513: return Qt::IBeamCursor;
    case 32514: return Qt::WaitCursor;
    case 32515: return Qt::CrossCursor;
    case 32516: return Qt::UpArrowCursor;
    case 32642: return Qt::SizeFDiagCursor;
    case 32643: return Qt::SizeBDiagCursor;
    case 32644: return Qt::SizeHorCursor;
    case 32645: return Qt::SizeVerCursor;
    case 32646: return Qt::SizeAllCursor;
    case 32648: return Qt::ForbiddenCursor;
    case 32649: return Qt::PointingHandCursor;
    case 32650: return Qt::BusyCursor;
    case 32651: return Qt::WhatsThisCursor;
    case -1: return Qt::BlankCursor;
    default: return Qt::ArrowCursor;
    }
}
} // namespace

int windowsKey(int k) {
    if ((k >= Qt::Key_0 && k <= Qt::Key_9) || (k >= Qt::Key_A && k <= Qt::Key_Z)) return k;
    if (k >= Qt::Key_F1 && k <= Qt::Key_F24) return 0x70 + k - Qt::Key_F1;
    static const std::map<int, int> others{{Qt::Key_Backspace, 0x08}, {Qt::Key_Tab, 0x09}, {Qt::Key_Backtab, 0x09}, {Qt::Key_Return, 0x0d}, {Qt::Key_Enter, 0x0d}, {Qt::Key_Shift, 0x10}, {Qt::Key_Control, 0x11}, {Qt::Key_Alt, 0x12},
        {Qt::Key_Pause, 0x13}, {Qt::Key_CapsLock, 0x14}, {Qt::Key_Escape, 0x1b}, {Qt::Key_Space, 0x20}, {Qt::Key_PageUp, 0x21}, {Qt::Key_PageDown, 0x22}, {Qt::Key_End, 0x23}, {Qt::Key_Home, 0x24}, {Qt::Key_Left, 0x25},
        {Qt::Key_Up, 0x26}, {Qt::Key_Right, 0x27}, {Qt::Key_Down, 0x28}, {Qt::Key_Insert, 0x2d}, {Qt::Key_Delete, 0x2e}, {Qt::Key_Meta, 0x5b}, {Qt::Key_Menu, 0x5d}, {Qt::Key_Asterisk, 0x6a}, {Qt::Key_Plus, 0xbb},
        {Qt::Key_Minus, 0xbd}, {Qt::Key_Comma, 0xbc}, {Qt::Key_Period, 0xbe}, {Qt::Key_Slash, 0xbf}, {Qt::Key_Semicolon, 0xba}, {Qt::Key_Equal, 0xbb}, {Qt::Key_BracketLeft, 0xdb}, {Qt::Key_Backslash, 0xdc}, {Qt::Key_BracketRight, 0xdd}};
    const auto i = others.find(k);
    return i == others.end() ? 0 : i->second;
}

void Host::addWindow(Members m) {
    hosts().insert(this);
    connect(this, &QObject::destroyed, [this] { hosts().erase(this); });

    m.get("window", "Width", [this] { return Value(panel_ ? panel_->width() : 0); });
    m.get("window", "Height", [this] { return Value(panel_ ? panel_->height() : 0); });
    m.get("window", "IsVisible", [this] { return Value(panel_ && panel_->isVisible()); });
    m.get("window", "IsTransparent", [] { return Value(false); });
    m.get("window", "InstanceType", [] { return Value(1); }); // inside the default interface
    m.get("window", "ID", [this] { return Value(double(quintptr(this) >> 4 & 0x7fffffff)); });
    m.get("window", "Name", [this] { return Value(scriptName_.isEmpty() ? name() : scriptName_); });
    auto size = [this, m](const char* name, int Sizes::*which) mutable {
        m.get("window", name, [this, which] { return Value(sizes.*which); });
        m.set("window", name, [this, which](const Args& a) {
            sizes.*which = std::clamp(a.whole(0), 0, QWIDGETSIZE_MAX);
            if (panel_) {
                panel_->setMinimumSize(std::min(sizes.minWidth, 4000), std::min(sizes.minHeight, 4000)); // more than a screen would hide the rest of the window
                panel_->setMaximumSize(std::max(sizes.maxWidth, 20), std::max(sizes.maxHeight, 20));
            }
            return Value();
        });
    };
    size("MinWidth", &Sizes::minWidth);
    size("MinHeight", &Sizes::minHeight);
    size("MaxWidth", &Sizes::maxWidth);
    size("MaxHeight", &Sizes::maxHeight);
    m.get("window", "DlgCode", [this] { return Value(wantedKeys); });
    m.set("window", "DlgCode", [this](const Args& a) { wantedKeys = a.whole(0); return Value(); });
    const auto memory = [this] { return engine_ ? double(engine_->memory()) : 0; };
    m.get("window", "JsMemoryStats", [this, memory] { return Value(Map{{"MemoryUsage", memory()}, {"TotalMemoryUsage", memory()}, {"TotalMemoryLimit", double(Engine::Limits{}.memory)}}); });
    m.get("window", "PanelMemoryUsage", [memory] { return Value(memory()); });
    m.get("window", "TotalMemoryUsage", [memory] { return Value(memory()); });
    m.get("window", "MemoryLimit", [] { return Value(double(Engine::Limits{}.memory)); });
    m.get("window", "ScriptInfo", [this] { return Value(Map{{"Name", scriptName_.isEmpty() ? name() : scriptName_}, {"Author", author_}, {"Version", version_}}); });

    const auto define = [this](const Args& a) {
        if (std::exchange(defined_, true)) throw Error("this can only be called once");
        scriptName_ = a.text(0);
        const auto each = [&](size_t i, auto use) { if (const auto* o = a[i].get<Map>()) for (auto& [key, value] : *o) use(key, value); };
        each(1, [&](const QString& key, const Value& v) { if (key == "author") author_ = toText(v); else if (key == "version") version_ = toText(v); });
        each(2, [&](const QString& key, const Value& v) {
            const auto* on = v.get<bool>();
            if (key == "grab_focus") grabsFocus = !on || *on;
            if (key == "drag_n_drop" && on && *on) log("Dropping something on scripted panels is not supported, so on_drag_... are never called");
        });
        return Value();
    };
    m.method("window", "DefineScript", define);
    m.method("window", "DefinePanel", define);

    m.method("window", "Repaint", [this](const Args&) { if (panel_) panel_->update(); return Value(); });
    m.method("window", "RepaintRect", [this](const Args& a) {
        // One pixel more, for what is smoothed
        if (panel_) panel_->update(QRectF(a.number(0), a.number(1), a.number(2), a.number(3)).toAlignedRect().adjusted(-1, -1, 1, 1));
        return Value();
    });
    m.method("window", "Reload", [this](const Args&) { emit reloadWanted(); return Value(); });
    for (auto* name : {"ShowConfigure", "ShowConfigureV2", "EditScript"}) m.method("window", name, [this](const Args&) { emit editWanted(); return Value(); });
    m.method("window", "ShowProperties", [this](const Args&) { emit propertiesWanted(); return Value(); });
    m.method("window", "SetCursor", [this](const Args& a) { if (panel_) panel_->setCursor(cursor(a.whole(0))); return Value(); });

    // Properties, kept in the layout
    m.method("window", "GetProperty", [this](const Args& a) {
        const QString key = a.text(0).trimmed();
        if (const auto i = properties_.find(key); i != properties_.end()) return fromJson(*i);
        if (!a.has(1)) return Value(nullptr);
        properties_[key] = toJson(a[1]);
        emit propertiesChanged();
        return a[1];
    });
    m.method("window", "SetProperty", [this](const Args& a) {
        const QString key = a.text(0).trimmed();
        if (a.has(1) && key.size() + toText(a[1]).size() > 1 << 20) throw Error("this is too much for a property");
        const QJsonObject before = properties_;
        if (a.has(1)) properties_[key] = toJson(a[1]);
        else properties_.remove(key);
        if (properties_.size() > 10000) { properties_ = before; throw Error("there are too many properties"); }
        if (properties_ != before) emit propertiesChanged();
        return Value();
    });

    // Timers, also without "window."
    for (auto* owner : {"window", ""}) {
        m.method(owner, *owner ? "SetTimeout" : "setTimeout", [this](const Args& a) { return Value(timer(a, false)); });
        m.method(owner, *owner ? "SetInterval" : "setInterval", [this](const Args& a) { return Value(timer(a, true)); });
        for (auto* name : *owner ? std::initializer_list<const char*>{"ClearTimeout", "ClearInterval"} : std::initializer_list<const char*>{"clearTimeout", "clearInterval"})
            m.method(owner, name, [this](const Args& a) {
                if (const auto i = a.has(0) ? timers_.find(a.whole(0)) : timers_.end(); i != timers_.end()) {
                    i->second.timer->stop();
                    i->second.timer.release()->deleteLater(); // it may be the one that is speaking
                    timers_.erase(i);
                }
                return Value();
            });
    }

    m.method("window", "NotifyOthers", [this](const Args& a) {
        const QString what = a.text(0);
        for (Host* h : hosts()) if (h != this && h->running_) QMetaObject::invokeMethod(h, [h, what, info = a[1]] { h->send("on_notify_data", {what, info}); }, Qt::QueuedConnection);
        return Value();
    });

    // Colours and fonts, as Preferences > Display has them
    m.method("window", "GetColourDUI", [](const Args& a) { // text, background, highlight, selection
        const auto which = a.whole(0);
        return Value(which < 0 || which > 3 ? 4278190080.0 : argb(lookColour(which == 0 ? "text" : which == 1 ? "background" : "selection")));
    });
    m.method("window", "GetColourCUI", [](const Args& a) {
        const QPalette p = QApplication::palette();
        switch (a.whole(0)) {
        case 0: return Value(argb(p.color(QPalette::Text)));
        case 1: case 2: return Value(argb(p.color(QPalette::HighlightedText)));
        case 3: return Value(argb(p.color(QPalette::Base)));
        case 4: case 5: case 6: return Value(argb(p.color(QPalette::Highlight)));
        default: return Value(4278190080.0);
        }
    });
    m.method("window", "GetFontDUI", [](const Args& a) { // general, tabs, lists, playlist, status bar, console
        const int which = a.whole(0);
        return which < 0 || which > 5 ? Value(nullptr) : Value(std::make_shared<Font>(lookFont(which == 1 ? "tabs" : which == 2 ? "album_list" : which == 3 ? "playlist" : "general")));
    });
    m.method("window", "GetFontCUI", [](const Args& a) { return a.whole(0) < 0 || a.whole(0) > 1 ? Value(nullptr) : Value(std::make_shared<Font>(lookFont(a.whole(0) ? "general" : "playlist"))); });
    m.missing("window", {"CreateThemeManager"}, "there are no themes of Windows");

    // One tooltip for each panel
    const auto tip = std::make_shared<Tooltip>();
    const auto show = [this, t = std::weak_ptr(tip)] {
        const auto tip = t.lock();
        if (!tip || !tip->shown || !panel_) return;
        const QString text = tip->text.toHtmlEscaped().replace("\r\n", "<br>").replace('\n', "<br>");
        QToolTip::showText(panel_->mapToGlobal(mouse), tip->text.isEmpty() ? QString() : tip->width > 0 ? QString("<div style='width:%1px'>%2</div>").arg(tip->width).arg(text) : QString("<div style='white-space:pre'>%1</div>").arg(text), panel_);
    };
    m.get("window", "Tooltip", [tip] { return Value(tip); });
    m.method("window", "CreateTooltip", [tip](const Args&) { return Value(tip); });
    m.get<Tooltip>("Text", [](Tooltip& t) { return Value(t.text); });
    m.set<Tooltip>("Text", [show](Tooltip& t, const Args& a) { t.text = a.text(0); show(); return Value(); });
    m.set<Tooltip>("TrackActivate", [](Tooltip&, const Args&) { return Value(); }); // it follows the mouse by itself
    m.method<Tooltip>("Activate", [show](Tooltip& t, const Args&) { t.shown = true; show(); return Value(); });
    m.method<Tooltip>("Deactivate", [](Tooltip& t, const Args&) { if (std::exchange(t.shown, false)) QToolTip::hideText(); return Value(); });
    m.method<Tooltip>("SetMaxWidth", [](Tooltip& t, const Args& a) { t.width = std::clamp(a.whole(0), 0, 2000); return Value(); });
    m.method<Tooltip>("TrackPosition", [show](Tooltip&, const Args&) { show(); return Value(); });
    m.method<Tooltip>("SetFont", [](Tooltip&, const Args&) { return Value(); }); // the desktop's
    m.method<Tooltip>("GetDelayTime", [](Tooltip&, const Args& a) { return Value(a.whole(0, 0) == 2 ? 5000 : 500); });
    m.method<Tooltip>("SetDelayTime", [](Tooltip&, const Args&) { return Value(); });

    m.method("console", "log", [this](const Args& a) {
        QStringList parts;
        for (size_t i = 0; i < a.size(); ++i) parts.append(toText(a[i]));
        log(parts.join(' '));
        return Value();
    });
}

} // namespace lv::ui::script
