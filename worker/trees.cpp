// Trees with many rows. For each question about a row, Wine looks through the list of all rows for it, from the start. A component
// that asks about all of them, as some do at each click, would take seconds. Here the search begins where the last one ended.
#include "host.h"

#include <commctrl.h>
#include <dpa_dsa.h>
#include <intrin.h>

#include <cstring>

namespace {

uintptr_t g_begin = 0, g_end = 0; // of the library with the trees
thread_local int g_last = 0;      // where something was found

int WINAPI indexOf(HDPA list, const void* p) {
    if (!list) return -1;
    void* const* const all = DPA_GetPtrPtr(list);
    const int n = DPA_GetPtrCount(list);
    if (!all) return -1;
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (caller < g_begin || caller >= g_end) { // the lists of others may have something twice, of which the first counts
        for (int i = 0; i < n; ++i) if (all[i] == p) return i;
        return -1;
    }
    for (int up = g_last < n ? g_last : 0, down = up - 1; up < n || down >= 0; ++up, --down) {
        if (up < n && all[up] == p) return g_last = up;
        if (down >= 0 && all[down] == p) return g_last = down;
    }
    return -1;
}

} // namespace

void fasterTrees() {
    if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) return;
    const HMODULE library = GetModuleHandleW(L"comctl32.dll");
    auto* const theirs = library ? reinterpret_cast<uint8_t*>(GetProcAddress(library, MAKEINTRESOURCEA(333))) : nullptr; // DPA_GetPtrIndex
    if (!theirs) return;
    const auto base = reinterpret_cast<uintptr_t>(library);
    g_begin = base;
    g_end = base + reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
    // The library calls it itself, so replacing imports would not do: a jump goes to the start of the function
#ifdef _WIN64
    uint8_t jump[] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0}; // mov rax, ...; jmp rax
    const uint64_t to = reinterpret_cast<uint64_t>(&indexOf);
    memcpy(jump + 2, &to, sizeof to);
#else
    uint8_t jump[] = {0xb8, 0, 0, 0, 0, 0xff, 0xe0}; // mov eax, ...; jmp eax
    const uint32_t to = reinterpret_cast<uint32_t>(&indexOf);
    memcpy(jump + 1, &to, sizeof to);
#endif
    if (*theirs == 0xe9 || *theirs == 0xeb || *theirs == 0xff) return; // goes elsewhere already, and may be shorter
    DWORD before = 0;
    if (!VirtualProtect(theirs, sizeof jump, PAGE_EXECUTE_READWRITE, &before)) return;
    memcpy(theirs, jump, sizeof jump);
    VirtualProtect(theirs, sizeof jump, before, &before);
    FlushInstructionCache(GetCurrentProcess(), theirs, sizeof jump);
}
