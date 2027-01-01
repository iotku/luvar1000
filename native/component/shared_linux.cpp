// What the SDK's shared library has for Windows and the Mac only
#include <SDK/foobar2000.h>

#include <luvar_ui.h>

bool uSetClipboardString(const char* text) {
    luvar::player_clipboard::ptr clipboard;
    if (!luvar::player_clipboard::tryGet(clipboard)) return false;
    clipboard->set_text(text);
    return true;
}
bool uGetClipboardString(pfc::string_base& out) { out = ""; return false; } // what others copied is only the player's to see
void fb2k::crashOnException(std::function<void()> f, const char*) {
    [&]() noexcept { f(); }();
}
