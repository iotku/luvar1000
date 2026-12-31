#include "take_over.h"
#include "bridge/protocol.h"
#include "foo_navidrome/linux/settings_import.h"

#include <cctype>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace lv::components {

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kFormat = 0x3143564C; // "LVC1", see worker/host_config.cpp
using Entries = std::map<std::string, bridge::Bytes>;

bridge::Bytes read(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
Entries parse(const bridge::Bytes& data) {
    Entries out;
    if (data.empty()) return out;
    bridge::Reader r(data);
    if (r.u32() != kFormat) return out;
    for (uint32_t n = r.count(8); n; --n) { const std::string name = r.str(); out[name] = r.blob(); }
    return out;
}
Entries parseOr(const fs::path& file) {
    try { return parse(read(file)); }
    catch (const bridge::ProtocolError&) { return {}; }
}

void write(const fs::path& file, const Entries& entries) {
    bridge::Writer w;
    w.u32(kFormat);
    w.u32(uint32_t(entries.size()));
    for (auto& [name, value] : entries) { w.str(name); w.blob(value); }
    const std::string temporary = file.string() + ".new";
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); // there are passwords among them
    bool ok = fd >= 0;
    for (size_t done = 0; ok && done < w.data.size();) {
        const ssize_t n = ::write(fd, w.data.data() + done, w.data.size() - done);
        if (n > 0) done += size_t(n); else ok = n < 0 && errno == EINTR;
    }
    ok = ok && !fsync(fd) && !rename(temporary.c_str(), file.c_str());
    const int why = errno;
    if (fd >= 0) close(fd);
    if (!ok) throw std::runtime_error(std::string("cannot save its settings: ") + std::strerror(why));
}

std::map<char, std::string> drives(const fs::path& prefix) {
    std::map<char, std::string> out;
    std::error_code e;
    for (fs::directory_iterator i(prefix / "dosdevices", e), end; !e && i != end; i.increment(e)) {
        const std::string name = i->path().filename().string();
        if (name.size() != 2 || name[1] != ':') continue; // d:: is the device
        std::error_code gone;
        if (const fs::path to = fs::canonical(i->path(), gone); !gone) out[char(std::toupper(static_cast<unsigned char>(name[0])))] = to.string();
    }
    return out;
}

} // namespace

TakenOver takeOver(const std::string& name, const std::string& settings, const std::string& winePrefix) {
    TakenOver out;
    if (name != "foo_navidrome") return out;
    const fs::path folder(settings);
    Entries theirs = navidrome::from_windows(parseOr(folder / "settings"), drives(winePrefix), &out.unclear);
    theirs.merge(navidrome::from_stream(read(folder / (name + ".cfg")))); // of an older version
    if (theirs.empty()) return out;
    out.any = true;
    const int lock = open((folder / "lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600); // see SettingsLock
    if (lock >= 0) flock(lock, LOCK_EX);
    try {
        const fs::path file = folder / "native.config";
        Entries ours = parseOr(file);
        ours.merge(theirs);
        write(file, ours);
    } catch (...) { if (lock >= 0) close(lock); throw; }
    if (lock >= 0) close(lock);
    return out;
}

} // namespace lv::components
