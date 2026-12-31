// The core asks the kernel of a Mac for the version of the system, for its log and its diagnostics
#pragma once
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>

namespace lv { std::string systemVersion(); } // linux/system.cpp: such as "Ubuntu 24.04.2 LTS"

inline int sysctlbyname(const char* name, void* out, size_t* size, void*, size_t) {
    if (std::strcmp(name, "kern.osproductversion") || !size || !*size) { errno = ENOENT; return -1; }
    const std::string text = lv::systemVersion().substr(0, *size - 1);
    std::memcpy(out, text.c_str(), text.size() + 1);
    *size = text.size() + 1;
    return 0;
}
