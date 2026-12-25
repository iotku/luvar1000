#include "moved_files.h"
#include "playlists.h"
#include "text.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

namespace lv::core {
namespace fs = std::filesystem;

namespace {

std::string trimmed(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    s.erase(0, std::min(s.find_first_not_of(" \t"), s.size()));
    return s;
}

// Addresses stay as they are. Windows separators are turned round if that finds the file.
std::string resolve(std::string entry, const fs::path& folder) {
    if (lower(entry.substr(0, 7)) == "file://") {
        std::string out;
        for (size_t i = 7; i < entry.size(); ++i) {
            if (entry[i] == '%' && i + 2 < entry.size() && isxdigit(uint8_t(entry[i + 1])) && isxdigit(uint8_t(entry[i + 2]))) {
                out += char(std::stoi(entry.substr(i + 1, 2), nullptr, 16));
                i += 2;
            } else out += entry[i];
        }
        if (out.size() > 1 && out[0] == '/' && isWindowsPath(std::string_view(out).substr(1))) out.erase(0, 1); // file:///C:/
        return out;
    }
    if (entry.find("://") != entry.npos) return entry;
    if (isWindowsPath(entry)) return entry;
    const auto full = [&](const std::string& p) { return (folder / p).lexically_normal().string(); };
    std::error_code error;
    if (entry.find('\\') != entry.npos && !fs::exists(full(entry), error)) {
        std::string turned = entry;
        for (char& c : turned) if (c == '\\') c = '/';
        if (fs::exists(full(turned), error)) return full(turned);
    }
    return full(entry);
}

} // namespace

static std::vector<Track> parse(std::istream& in, bool pls, const std::function<std::string(const std::string&)>& resolve) {
    std::vector<Track> out;
    std::map<long long, Track> numbered; // .pls
    std::string title;
    double length = 0;
    bool first = true;
    for (std::string line; std::getline(in, line);) {
        if (first && line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
        first = false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string whole = line; // names may end in a space
        line = trimmed(line);
        if (line.empty()) continue;
        if (pls) {
            const size_t equals = line.find('=');
            if (equals == line.npos) continue;
            const std::string name = lower(line.substr(0, equals)), value = trimmed(line.substr(equals + 1));
            for (const char* field : {"file", "title", "length"}) {
                const size_t size = std::string_view(field).size();
                if (name.compare(0, size, field) || name.size() == size) continue;
                Track& t = numbered[toInteger(name.substr(size))];
                if (*field == 'f') t.path = resolve(value);
                else if (*field == 't') t.tags = {{"title", value}};
                else t.length = double(std::max(0LL, toInteger(value)));
            }
        } else if (line[0] == '#') {
            const size_t comma = line.find(',');
            if (line.rfind("#EXTINF:", 0) != 0 || comma == line.npos) continue;
            length = double(std::max(0LL, toInteger(line.substr(8, comma - 8))));
            title = trimmed(line.substr(comma + 1));
        } else {
            Track t;
            t.path = resolve(whole);
            t.length = length;
            if (!title.empty()) t.tags = {{"title", title}};
            if (!t.path.empty()) out.push_back(std::move(t));
            title.clear();
            length = 0;
        }
    }
    for (auto& [n, t] : numbered) if (!t.path.empty()) out.push_back(std::move(t));
    return out;
}

std::vector<Track> readPlaylistFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    const std::string extension = lower(fs::path(path).extension().string());
    if (extension == ".fpl") {
        const std::string all(std::istreambuf_iterator<char>(in), {});
        try { return parseFpl(all); } catch (const std::runtime_error& e) { throw std::runtime_error(path + ": " + e.what()); }
    }
    std::error_code error;
    const fs::path folder = fs::absolute(path, error).parent_path();
    return parse(in, extension == ".pls", [&](const std::string& entry) { return resolve(entry, folder); });
}

std::vector<Track> readWebPlaylist(const std::string& text, const std::string& address) {
    std::istringstream in(text);
    const size_t host = address.find("://") + 3, slash = address.find('/', host);
    const std::string root = address.substr(0, slash), path = address.substr(0, address.find_first_of("?#")), folder = path.substr(0, slash == path.npos ? path.npos : path.rfind('/'));
    return parse(in, lower(text).find("[playlist]") != text.npos, [&](const std::string& whole) -> std::string {
        const std::string entry = trimmed(whole), small = lower(entry.substr(0, 8));
        if (small.rfind("http://", 0) == 0 || small.rfind("https://", 0) == 0) return entry;
        if (entry.empty() || entry.find("://") != entry.npos || small.rfind("file:", 0) == 0) return ""; // nothing of this computer
        return entry[0] == '/' ? root + entry : folder + "/" + entry;
    });
}

void writePlaylistFile(const std::string& path, const std::vector<Item>& items) {
    static const TitleFormat title("[%artist% - ]%title%");
    const std::string folder = fs::absolute(path).parent_path().lexically_normal().string();
    const std::string base = folder == "/" ? folder : folder + "/";
    std::ostringstream text;
    text << "#EXTM3U\n";
    for (auto& i : items) {
        std::string name = title(*i.track);
        for (char& c : name) if (c == '\n' || c == '\r') c = ' ';
        std::string file = i.track->path;
        if (file.find_first_of("\r\n") != file.npos) throw std::runtime_error("a playlist file cannot hold this name: " + file);
        if (file.rfind(base, 0) == 0) file.erase(0, base.size());
        if (file[0] == '#' || file[0] == ' ') file = "./" + file;
        text << "#EXTINF:" << (i.track->length > 0 ? std::llround(i.track->length) : -1) << ',' << name << '\n' << file << '\n';
    }
    // Written beside the old file first, so that a full disk does not cost it.
    const std::string temporary = path + ".new";
    std::ofstream out(temporary, std::ios::binary);
    out << text.str();
    out.close();
    std::error_code error;
    if (out) fs::rename(temporary, path, error);
    if (!out || error) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw std::runtime_error("cannot write " + path);
    }
}

} // namespace lv::core
