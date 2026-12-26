// Functions of Microsoft's C++ runtime that Wine only has as stubs, which end the process when a component
// calls them. The component gets ours instead, and nobody has to install that runtime. Likewise menus, which would
// open where nobody sees them, and pictures of OpenGL and Vulkan.
#include "host.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace {

// The modified Bessel function of the first kind, from its series. All of its terms are positive, so nothing cancels
// out, and there are about as many as x is large. std::cyl_bessel_i() of components ends up here.
double __stdcall besselI(double order, double x) {
    if (std::isnan(order) || std::isnan(x)) return order + x;
    if (order < 0 || x < 0) return std::numeric_limits<double>::quiet_NaN();
    if (x == 0) return order == 0 ? 1 : 0;
    const double half = x / 2;
    double term = order == 0 ? 1 : std::exp(order * std::log(half) - std::lgamma(order + 1)), sum = term;
    for (double k = 1; std::isfinite(sum); ++k) {
        term *= half / k * (half / (k + order));
        sum += term;
        if (k > half && term <= sum * 1e-17) break; // from half on they only become smaller
    }
    return sum;
}

BOOL WINAPI trackMenu(HMENU menu, UINT flags, int x, int y, HWND owner, LPTPMPARAMS around) {
    if (const auto done = mirrorMenu(menu, flags, {x, y}, owner)) return *done;
    return TrackPopupMenuEx(menu, flags, x, y, owner, around);
}
BOOL WINAPI trackMenuOld(HMENU menu, UINT flags, int x, int y, int, HWND owner, const RECT*) { return trackMenu(menu, flags, x, y, owner, nullptr); }

struct Ours { const char *library, *name; void* function; };
const Ours kOurs[] = {
    {"kernel32.dll", "GetProcAddress", reinterpret_cast<void*>(&findFunction)},
    {"gdi32.dll", "SwapBuffers", reinterpret_cast<void*>(&swapBuffers)},
    {"opengl32.dll", "wglSwapBuffers", reinterpret_cast<void*>(&swapBuffers)},
    {"user32.dll", "MonitorFromWindow", reinterpret_cast<void*>(&monitorOfWindow)},
    {"user32.dll", "MonitorFromPoint", reinterpret_cast<void*>(&monitorAt)},
    {"user32.dll", "MonitorFromRect", reinterpret_cast<void*>(&monitorAround)},
    {"user32.dll", "GetCursorPos", reinterpret_cast<void*>(&mousePosition)},
    {"user32.dll", "SetParent", reinterpret_cast<void*>(&putInto)},
    {"user32.dll", "TrackPopupMenu", reinterpret_cast<void*>(&trackMenuOld)},
    {"user32.dll", "TrackPopupMenuEx", reinterpret_cast<void*>(&trackMenu)},
#ifdef _WIN64
    {"msvcp140_2.dll", "__std_smf_cyl_bessel_i", reinterpret_cast<void*>(&besselI)},
#else
    {"msvcp140_2.dll", "___std_smf_cyl_bessel_i@16", reinterpret_cast<void*>(&besselI)},
#endif
};

} // namespace

void fillRuntime(HMODULE component) {
    const auto base = reinterpret_cast<uint8_t*>(component);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& imports = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress) return;
    for (auto* from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress); from->Name; ++from) {
        if (!from->OriginalFirstThunk) continue; // without names
        const auto* library = reinterpret_cast<const char*>(base + from->Name);
        const auto* wanted = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + from->OriginalFirstThunk);
        auto* used = reinterpret_cast<IMAGE_THUNK_DATA*>(base + from->FirstThunk);
        for (; wanted->u1.AddressOfData; ++wanted, ++used) {
            if (IMAGE_SNAP_BY_ORDINAL(wanted->u1.Ordinal)) continue;
            const char* name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + wanted->u1.AddressOfData)->Name;
            for (auto& ours : kOurs) {
                if (_stricmp(library, ours.library) || strcmp(name, ours.name)) continue;
                DWORD before = 0;
                if (!VirtualProtect(&used->u1.Function, sizeof used->u1.Function, PAGE_READWRITE, &before)) continue;
                used->u1.Function = reinterpret_cast<ULONG_PTR>(ours.function);
                VirtualProtect(&used->u1.Function, sizeof used->u1.Function, before, &before);
            }
        }
    }
}
