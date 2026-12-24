#include "archive.h"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace lv::components {

namespace fs = std::filesystem;

namespace {
constexpr size_t kMaxArchive = 256u << 20, kMaxTotal = 1024u << 20, kMaxEntries = 10000;

[[noreturn]] void damaged() { throw std::runtime_error("the archive is damaged"); }

struct Bytes {
    std::vector<uint8_t> data;
    void need(size_t at, size_t n) const { if (at > data.size() || n > data.size() - at) damaged(); }
    uint32_t number(size_t at, int size) const {
        need(at, size_t(size));
        uint32_t v = 0;
        for (int i = 0; i < size; ++i) v |= uint32_t(data[at + size_t(i)]) << (8 * i);
        return v;
    }
};

// Relative, with "/", and staying inside. Empty for a folder, which its files make anyway.
fs::path safeName(std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    if (name.empty() || name.back() == '/') return {};
    if (name.find('\0') != name.npos) damaged();
    const fs::path p(name);
    if (p.is_absolute()) damaged();
    for (auto& part : p) if (part == "..") damaged();
    return p;
}

std::vector<uint8_t> inflated(const uint8_t* from, size_t packed, size_t size) {
    std::vector<uint8_t> out(size + 1); // one more, to notice a stream that is longer than it says
    z_stream z{};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) throw std::runtime_error("cannot unpack");
    z.next_in = const_cast<Bytef*>(from);
    z.avail_in = uInt(packed);
    z.next_out = out.data();
    z.avail_out = uInt(out.size());
    const int result = inflate(&z, Z_FINISH);
    const size_t made = z.total_out;
    inflateEnd(&z);
    if (result != Z_STREAM_END || made != size) damaged();
    out.resize(size);
    return out;
}
} // namespace

void unpackZip(const std::string& file, const std::string& folder) {
    std::error_code error;
    const auto length = fs::file_size(file, error);
    if (error) throw std::runtime_error("cannot read " + file);
    if (length > kMaxArchive) throw std::runtime_error("the archive is too large");
    Bytes b;
    b.data.resize(size_t(length));
    std::ifstream in(file, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(b.data.data()), std::streamsize(length))) throw std::runtime_error("cannot read " + file);

    // The list of contents is at the end, before a comment of up to 64 KiB
    if (b.data.size() < 22) throw std::runtime_error("this is not a component archive");
    size_t end = b.data.size() - 22;
    while (b.number(end, 4) != 0x06054b50) if (!end-- || b.data.size() - end > 22 + 65535) throw std::runtime_error("this is not a component archive");
    const size_t count = b.number(end + 10, 2);
    size_t at = b.number(end + 16, 4), total = 0;
    if (count > kMaxEntries) throw std::runtime_error("the archive holds too many files");
    for (size_t i = 0; i < count; ++i) {
        if (b.number(at, 4) != 0x02014b50) damaged();
        const uint32_t flags = b.number(at + 8, 2), method = b.number(at + 10, 2), crc = b.number(at + 16, 4);
        const size_t packed = b.number(at + 20, 4), size = b.number(at + 24, 4);
        const size_t nameSize = b.number(at + 28, 2), local = b.number(at + 42, 4);
        b.need(at + 46, nameSize);
        const fs::path name = safeName(std::string(b.data.begin() + long(at + 46), b.data.begin() + long(at + 46 + nameSize)));
        at += 46 + nameSize + b.number(at + 30, 2) + b.number(at + 32, 2);
        if (name.empty()) continue;
        if (flags & 1) throw std::runtime_error("the archive is encrypted");
        if ((total += size) > kMaxTotal) throw std::runtime_error("the archive is too large");
        if (b.number(local, 4) != 0x04034b50) damaged();
        const size_t from = local + 30 + b.number(local + 26, 2) + b.number(local + 28, 2);
        b.need(from, packed);
        std::vector<uint8_t> data;
        if (method == 8) data = inflated(b.data.data() + from, packed, size);
        else if (method == 0 && packed == size) data.assign(b.data.begin() + long(from), b.data.begin() + long(from + size));
        else throw std::runtime_error("the archive is packed in a way that is not supported");
        if (crc32(crc32(0, nullptr, 0), data.data(), uInt(data.size())) != crc) damaged();
        const fs::path to = fs::path(folder) / name;
        fs::create_directories(to.parent_path());
        std::ofstream out(to, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        out.close();
        if (!out) throw std::runtime_error("cannot write " + to.string());
    }
}

} // namespace lv::components
