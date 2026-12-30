#include "loaded_files.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace lv::bridge {

static bool replace(const std::string& file) {
    const std::string copy = file + ".luvar-" + std::to_string(::getpid());
    std::error_code error;
    const auto time = fs::last_write_time(file, error);
    if (!error) fs::copy_file(file, copy, fs::copy_options::overwrite_existing, error);
    if (!error) fs::last_write_time(copy, time, error);
    if (!error) fs::rename(copy, file, error);
    if (!error) return true;
    std::fprintf(stderr, "a DLL that another worker has loaded cannot be replaced: %s: %s\n", file.c_str(), error.message().c_str());
    std::error_code ignored;
    fs::remove(copy, ignored);
    return false;
}

size_t freeLoadedFiles(const std::string& winePrefix, pid_t own, const std::string& worker) {
    std::error_code error;
    const std::string users = fs::canonical(fs::path(winePrefix) / "drive_c" / "users", error).string() + "/";
    if (error) return 0; // a new prefix
    std::set<std::string> files;
    for (fs::directory_iterator i("/proc", error), end; !error && i != end; i.increment(error)) {
        const std::string name = i->path().filename().string();
        pid_t pid = 0;
        if (std::from_chars(name.data(), name.data() + name.size(), pid).ptr != name.data() + name.size() || ::getpgid(pid) == own) continue;
        std::ifstream command(i->path() / "cmdline", std::ios::binary);
        bool found = false; // by getline(), as other ways throw if the process ends meanwhile
        for (std::string part; !found && std::getline(command, part, '\0');) found = part.find(worker) != std::string::npos;
        if (!found) continue;
        std::ifstream maps(i->path() / "maps");
        for (std::string line; std::getline(maps, line);) { // addresses, rights, offset, device, inode, path
            const size_t at = line.find('/');
            if (at == std::string::npos || line.compare(at, users.size(), users) != 0) continue;
            const std::string file = line.substr(at);
            if (file.size() < 4 || ::strcasecmp(file.c_str() + file.size() - 4, ".dll") != 0) continue; // also those that were replaced: " (deleted)"
            struct stat s{};
            const std::string before = line.substr(0, at);
            const size_t to = before.find_last_not_of(' '), from = before.find_last_of(' ', to);
            if (to == std::string::npos || from == std::string::npos || ::stat(file.c_str(), &s) != 0) continue;
            if (before.substr(from + 1, to - from) == std::to_string(s.st_ino)) files.insert(file);
        }
    }
    return size_t(std::count_if(files.begin(), files.end(), replace));
}

} // namespace lv::bridge
