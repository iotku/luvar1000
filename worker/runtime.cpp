// Functions of Microsoft's C++ runtime that Wine only has as stubs, which end the process when a component
// calls them. The component gets ours instead, and nobody has to install that runtime. Likewise menus, which would
// open where nobody sees them, pictures of DirectDraw, OpenGL and Vulkan, and a library of Windows that Wine only pretends to have.
#include "host.h"

#include <d3dcommon.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>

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

// Wine has DirectComposition in name only, so windows drawn with it stay white. Components that look for it, as it came with
// Windows 8, do without it where it is missing
bool isMissing(const wchar_t* path) {
    if (!path) return false;
    const wchar_t* name = path;
    for (const wchar_t* p = path; *p; ++p) if (*p == L'\\' || *p == L'/') name = p + 1;
    if (_wcsicmp(name, L"dcomp.dll") && _wcsicmp(name, L"dcomp")) return false;
    SetLastError(ERROR_MOD_NOT_FOUND);
    return true;
}
// Some components have plug-ins, such as those of Winamp, which need the same as they do
HMODULE filled(HMODULE m) {
    const DWORD error = GetLastError();
    wchar_t path[MAX_PATH] = {}, windows[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(windows, MAX_PATH);
    // The lowest bits are set if it was not loaded to be run
    if (m && !(ULONG_PTR(m) & 3) && n && n < MAX_PATH && GetModuleFileNameW(m, path, MAX_PATH) && _wcsnicmp(path, windows, n)) {
        fillRuntime(m);
        awaitDrawing();
    }
    SetLastError(error);
    return m;
}
HMODULE WINAPI loadLibrary(const wchar_t* path) { return isMissing(path) ? nullptr : filled(LoadLibraryW(path)); }
HMODULE WINAPI loadLibraryEx(const wchar_t* path, HANDLE file, DWORD flags) { return isMissing(path) ? nullptr : filled(LoadLibraryExW(path, file, flags)); }
std::wstring longer(const char* s) {
    std::wstring out(size_t(MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0)), L'\0'); // with the 0 at its end
    MultiByteToWideChar(CP_ACP, 0, s, -1, out.data(), int(out.size()));
    return out;
}
HMODULE WINAPI loadLibraryOld(const char* path) { return path ? loadLibrary(longer(path).c_str()) : LoadLibraryA(path); }
HMODULE WINAPI loadLibraryExOld(const char* path, HANDLE file, DWORD flags) { return path ? loadLibraryEx(longer(path).c_str(), file, flags) : LoadLibraryExA(path, file, flags); }

} // namespace
// shaders.cpp
HRESULT WINAPI compileShader(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
HRESULT WINAPI compileShaderOld(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
namespace {

struct Ours { const char *library, *name; void* function; };
const Ours kOurs[] = {
    {"kernel32.dll", "GetProcAddress", reinterpret_cast<void*>(&findFunction)},
    {"kernel32.dll", "LoadLibraryW", reinterpret_cast<void*>(&loadLibrary)},
    {"kernel32.dll", "LoadLibraryExW", reinterpret_cast<void*>(&loadLibraryEx)},
    {"kernel32.dll", "LoadLibraryA", reinterpret_cast<void*>(&loadLibraryOld)},
    {"kernel32.dll", "LoadLibraryExA", reinterpret_cast<void*>(&loadLibraryExOld)},
    {"api-ms-win-crt-stdio-l1-1-0.dll", "_wfopen_s", reinterpret_cast<void*>(&openFile)},
    {"gdi32.dll", "SwapBuffers", reinterpret_cast<void*>(&swapBuffers)},
    {"gdi32.dll", "BitBlt", reinterpret_cast<void*>(&copyBits)},
    {"gdi32.dll", "StretchBlt", reinterpret_cast<void*>(&stretchBits)},
    {"gdi32.dll", "StretchDIBits", reinterpret_cast<void*>(&stretchPixels)},
    {"d3dcompiler_47.dll", "D3DCompile", reinterpret_cast<void*>(&compileShader)},
    {"d3dcompiler_43.dll", "D3DCompile", reinterpret_cast<void*>(&compileShaderOld)},
    {"ddraw.dll", "DirectDrawCreate", reinterpret_cast<void*>(&directDraw)},
    {"ddraw.dll", "DirectDrawCreateEx", reinterpret_cast<void*>(&directDraw7)},
    {"opengl32.dll", "wglSwapBuffers", reinterpret_cast<void*>(&swapBuffers)},
    {"user32.dll", "MonitorFromWindow", reinterpret_cast<void*>(&monitorOfWindow)},
    {"user32.dll", "MonitorFromPoint", reinterpret_cast<void*>(&monitorAt)},
    {"user32.dll", "MonitorFromRect", reinterpret_cast<void*>(&monitorAround)},
    {"ole32.dll", "DoDragDrop", reinterpret_cast<void*>(&dragDrop)},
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

void* replaceImport(HMODULE module, const char* from, const char* function, void* ours) {
    const auto base = reinterpret_cast<uint8_t*>(module);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& imports = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress) return nullptr;
    for (auto* i = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress); i->Name; ++i) {
        if (!i->OriginalFirstThunk || _stricmp(reinterpret_cast<const char*>(base + i->Name), from)) continue;
        const auto* wanted = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + i->OriginalFirstThunk);
        auto* used = reinterpret_cast<IMAGE_THUNK_DATA*>(base + i->FirstThunk);
        for (; wanted->u1.AddressOfData; ++wanted, ++used) {
            if (IMAGE_SNAP_BY_ORDINAL(wanted->u1.Ordinal) || strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + wanted->u1.AddressOfData)->Name, function)) continue;
            DWORD before = 0;
            if (!VirtualProtect(&used->u1.Function, sizeof used->u1.Function, PAGE_READWRITE, &before)) return nullptr;
            void* theirs = reinterpret_cast<void*>(used->u1.Function);
            used->u1.Function = reinterpret_cast<ULONG_PTR>(ours);
            VirtualProtect(&used->u1.Function, sizeof used->u1.Function, before, &before);
            return theirs;
        }
    }
    return nullptr;
}

// Each function that a module imports, by name or, without one, by number
template <class F> static void replaceEach(HMODULE module, F ours) { // ours(name or null, theirs): null to leave it
    const auto base = reinterpret_cast<uint8_t*>(module);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& imports = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress) return;
    for (auto* i = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress); i->Name; ++i) {
        if (!i->OriginalFirstThunk) continue;
        const auto* wanted = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + i->OriginalFirstThunk);
        auto* used = reinterpret_cast<IMAGE_THUNK_DATA*>(base + i->FirstThunk);
        for (; wanted->u1.AddressOfData; ++wanted, ++used) {
            const char* const name = IMAGE_SNAP_BY_ORDINAL(wanted->u1.Ordinal) ? nullptr : reinterpret_cast<const char*>(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + wanted->u1.AddressOfData)->Name);
            void* const by = ours(name, reinterpret_cast<const void*>(used->u1.Function));
            DWORD before = 0;
            if (!by || !VirtualProtect(&used->u1.Function, sizeof used->u1.Function, PAGE_READWRITE, &before)) continue;
            used->u1.Function = reinterpret_cast<ULONG_PTR>(by);
            VirtualProtect(&used->u1.Function, sizeof used->u1.Function, before, &before);
        }
    }
}
void fillRuntime(HMODULE component) {
    for (auto& ours : kOurs) replaceImport(component, ours.library, ours.name, ours.function);
    replaceEach(component, [](const char*, const void* theirs) { return subclassFunction(theirs); });
    // By name only, as newer programs find them in libraries that stand for others
    if (filming()) replaceEach(component, [](const char* name, const void*) { return name ? filmFunction(name) : nullptr; });
}
