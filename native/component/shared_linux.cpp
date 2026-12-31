// What the SDK's shared library has for Windows and the Mac only
#include <SDK/foobar2000.h>

bool uSetClipboardString(const char*) { return false; } // the player has the clipboard
bool uGetClipboardString(pfc::string_base& out) { out = ""; return false; }
void fb2k::crashOnException(std::function<void()> f, const char*) {
    [&]() noexcept { f(); }();
}
