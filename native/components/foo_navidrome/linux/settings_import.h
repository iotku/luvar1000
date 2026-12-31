// Takes over the settings of the Windows component, which the player keeps while that runs under Wine. No SDK in here, so
// that the player can include it.
//
// How they are stored. foo_navidrome 1.56 uses the SDK's modern cfg_var, on Windows as here, so all its settings are in
// configStore, which worker/host_config.cpp writes to the file "settings" ("LVC1", entries of a name and a value). A name
// there is a letter for the type and the name in configStore:
//   s  text, UTF-8, no zero at the end     i  int64, little-endian; toggles are 0 or 1
// and the name in configStore is one of
//   cfg_var.A1B2C3D4-1111-2222-AABB-CCDDEEFFGGII            GG and II as in upstream's NavidromeGuids.h
//   advconfig.unnamed.A1B2C3D4-1111-2222-AABB-CCDDEEFF0118  refresh ratings at the start
//   advconfig.unnamed.A1B2C3D4-1111-2222-AABB-CCDDEEFF0501  verbose logging
//   foo_navidrome.prefetch, foo_navidrome.prefetch_limit_mb, foo_navidrome.warm_next
// The native component has the same names and types. So nothing is renamed: a copy takes these entries, without those of other
// components, and only the folders in the path mappings (cfg_var....0B02) turn from Wine's into those of Linux.
//
// Versions made for foobar2000 1.x wrote a stream instead, "foo_navidrome.cfg" here: for each value the GUID, u32 size, data.
// from_stream() makes entries of it. If there are both, configStore's are newer.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lv::navidrome {

using setting_entries = std::map<std::string, std::vector<uint8_t>>; // as in the file: with the letter

inline constexpr std::string_view kSettingGuids = "A1B2C3D4-1111-2222-AABB-CCDDEEFF"; // two bytes follow

// Wine's Z: is / unless somebody changed it. The other drives are up to the caller: "D" to "/mnt/music", say
inline std::optional<std::string> unix_folder(std::string_view path, const std::map<char, std::string>& drives) {
    if (path.size() < 2 || path[1] != ':') return std::nullopt;
    const char drive = char(path[0] & ~32);
    std::string out;
    if (const auto at = drives.find(drive); at != drives.end()) out = at->second;
    else if (drive != 'Z') return std::nullopt;
    while (out.ends_with('/')) out.pop_back();
    std::string rest(path.substr(2));
    for (char& c : rest)
        if (c == '\\') c = '/';
    if (!rest.starts_with('/')) rest.insert(0, "/");
    return out + rest;
}

// "server path=local path" in each line. Lines that nobody can translate stay as they are, and go to left_over too
inline std::string unix_mappings(std::string_view text, const std::map<char, std::string>& drives, std::vector<std::string>* left_over = nullptr) {
    std::string out;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        while (line.ends_with('\r')) line.remove_suffix(1);
        const size_t equals = line.find('=');
        std::string made(line);
        if (equals != std::string_view::npos) {
            size_t from = equals + 1;
            while (from < line.size() && line[from] == ' ') ++from;
            const std::string_view local = line.substr(from);
            if (const auto folder = unix_folder(local, drives)) made = std::string(line.substr(0, from)) + *folder;
            else if (!local.empty() && local[0] != '/' && left_over) left_over->push_back(made);
        }
        if (!out.empty()) out += '\n';
        out += made;
    }
    return out;
}

inline setting_entries from_windows(const setting_entries& windows, const std::map<char, std::string>& drives = {}, std::vector<std::string>* left_over = nullptr) {
    setting_entries out;
    for (const auto& [name, value] : windows) {
        if (name.empty()) continue;
        std::string_view key(name);
        key.remove_prefix(1);
        const bool own = key.starts_with("foo_navidrome.") || key.starts_with("cfg_var." + std::string(kSettingGuids)) ||
                         key.starts_with("advconfig.unnamed." + std::string(kSettingGuids));
        if (!own) continue;
        if (name == "scfg_var." + std::string(kSettingGuids) + "0B02") {
            const std::string text = unix_mappings({reinterpret_cast<const char*>(value.data()), value.size()}, drives, left_over);
            out[name].assign(text.begin(), text.end());
        } else {
            out[name] = value;
        }
    }
    return out;
}

inline setting_entries from_stream(const std::vector<uint8_t>& stream) {
    static constexpr uint8_t start[] = {0xd4, 0xc3, 0xb2, 0xa1, 0x11, 0x11, 0x22, 0x22, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    // The settings that are numbers or toggles. All others are texts
    static constexpr uint16_t numbers[] = {0x010b, 0x010d, 0x0110, 0x0404, 0x0406, 0x0407, 0x0409, 0x0b01, 0x0c01, 0x0c02, 0x0d01, 0x0118, 0x0501, 0x0701, 0x0702, 0x0703};
    setting_entries out;
    for (size_t at = 0; stream.size() - at >= 20;) {
        const uint8_t* p = stream.data() + at;
        const uint32_t size = uint32_t(p[16]) | uint32_t(p[17]) << 8 | uint32_t(p[18]) << 16 | uint32_t(p[19]) << 24;
        if (size > stream.size() - at - 20) break; // damaged from here on
        at += 20 + size;
        if (std::memcmp(p, start, sizeof start)) continue;
        const auto id = uint16_t(p[14] << 8 | p[15]);
        const uint8_t* data = p + 20;
        static constexpr char digits[] = "0123456789ABCDEF";
        std::string guid(kSettingGuids);
        for (const int shift : {12, 8, 4, 0}) guid += digits[id >> shift & 15];
        std::string name = (id == 0x0118 || id == 0x0501 ? "advconfig.unnamed." : "cfg_var.") + guid;
        if (id == 0x0701) name = "foo_navidrome.prefetch";
        if (id == 0x0702) name = "foo_navidrome.prefetch_limit_mb";
        if (id == 0x0703) name = "foo_navidrome.warm_next";
        bool number = false;
        for (const uint16_t one : numbers) number |= one == id;
        if (!number) {
            out["s" + name].assign(data, data + size);
            continue;
        }
        uint64_t value = 0;
        if (id == 0x0702) { // the SDK writes this one as text
            for (uint32_t i = 0; i < size && data[i] >= '0' && data[i] <= '9'; ++i) value = value * 10 + (data[i] - '0');
        } else {
            if (size != 1 && size != 4 && size != 8) continue;
            for (uint32_t i = 0; i < size; ++i) value |= uint64_t(data[i]) << (8 * i);
            if (size == 4 && value >> 31) value |= 0xffffffff00000000;
        }
        auto& bytes = out["i" + name];
        for (int i = 0; i < 8; ++i) bytes.push_back(uint8_t(value >> (8 * i)));
    }
    return out;
}
} // namespace lv::navidrome
