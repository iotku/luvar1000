#pragma once

// Linux replacement for upstream LibraryIndex (which loads the entire TSV into a std::map).
// Keeps the sorted path\turi\n TSV file memory-mapped read-only and binary-searches it in place,
// avoiding ~120-145 MB of private heap RSS for large libraries while preserving the on-disk format.

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numeric>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <unordered_set>
#include <utility>
#include <vector>

namespace navidrome {

inline TrackURI trackURIFromSong(Song&& s) {
    TrackURI t;
    t.id         = std::move(s.id);
    t.title      = std::move(s.title);
    t.artist     = std::move(s.artist);
    t.album      = std::move(s.album);
    t.coverArtId = std::move(s.coverArtId);
    t.suffix     = std::move(s.suffix);
    t.albumId    = std::move(s.albumId);
    t.track      = s.track;
    t.year       = s.year;
    t.rating     = s.rating;
    t.duration   = s.duration;
    t.starred    = s.starred;
    t.tags       = std::move(s.tags);
    return t;
}

// Builds library entries directly from songs without duplicating the Song vector or allocating BrowserNodes.
// Consumes songs in place to keep peak memory low during full library scans.
inline std::vector<std::pair<std::string, std::string>> libraryEntriesDirect(
        const std::string& root, std::vector<Song>& songs,
        LibraryPathStyle style = LibraryPathStyle::Tags,
        std::size_t* serverFallbacks = nullptr) {
    std::unordered_set<std::string> multiDiscFolders;
    for (const auto& song : songs)
        if (!song.id.empty() && song.tags.discNumber > 1)
            multiDiscFolders.insert(libraryTrackFolder(song));

    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(songs.size());
    std::unordered_set<std::string> used;
    used.reserve(songs.size());
    std::size_t fallbacks = 0;

    for (auto& song : songs) {
        std::string relPath = style == LibraryPathStyle::Server ? libraryServerPath(song.path) : std::string();
        if (style == LibraryPathStyle::Server && relPath.empty()) ++fallbacks;
        if (song.id.empty()) { song = {}; continue; }
        if (relPath.empty()) {
            const std::string relFolder = libraryTrackFolder(song);
            relPath = relFolder + libraryTrackFileName(song, multiDiscFolders.count(relFolder) > 0);
        }
        const std::size_t slash = relPath.rfind('/');
        const std::string folder = root + (slash == std::string::npos ? std::string() : relPath.substr(0, slash + 1));
        const std::string file = slash == std::string::npos ? relPath : relPath.substr(slash + 1);
        std::string path = folder + file;
        for (int n = 2; used.count(path); ++n) {
            const std::size_t dot = file.rfind('.');
            const std::string stem = dot == std::string::npos ? file : file.substr(0, dot);
            const std::string ext = dot == std::string::npos ? std::string() : file.substr(dot);
            path = folder + stem + " (" + std::to_string(n) + ")" + ext;
        }
        used.insert(path);
        std::string uri = buildTrackURI(trackURIFromSong(std::move(song)));
        song = {};
        if (!uri.empty()) out.emplace_back(std::move(path), std::move(uri));
    }
    songs.clear();
    songs.shrink_to_fit();
    if (serverFallbacks) *serverFallbacks = fallbacks;
    return out;
}

class LibraryIndex {
public:
    enum class Kind { None, Folder, Track };

    LibraryIndex() = default;
    LibraryIndex(const LibraryIndex&) = delete;
    LibraryIndex& operator=(const LibraryIndex&) = delete;
    ~LibraryIndex() { unmapLocked(); }

    void setFile(std::string pathUtf8) {
        std::lock_guard<std::mutex> lock(m_mutex);
        unmapLocked();
        m_owned.clear();
        m_owned.shrink_to_fit();
        m_file = std::move(pathUtf8);
        m_loaded = false;
        m_count = 0;
        m_countKnown = false;
    }

    void replace(const std::vector<std::pair<std::string, std::string>>& entries) {
        std::lock_guard<std::mutex> lock(m_mutex);
        unmapLocked();
        m_owned.clear();
        m_owned.shrink_to_fit();
        m_loaded = true;
        m_count = 0;
        m_countKnown = true;

        if (entries.empty()) {
            if (!m_file.empty()) {
                std::error_code ec;
                std::filesystem::remove(offline::fsPath(m_file), ec);
            }
            return;
        }

        // Sort by index so we never duplicate the entry strings in memory.
        // stable_sort + keeping the last of equal keys matches std::map::operator[] semantics.
        std::vector<std::size_t> order(entries.size());
        std::iota(order.begin(), order.end(), std::size_t(0));
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return entries[a].first < entries[b].first;
        });

        if (!m_file.empty()) {
            std::size_t written = 0;
            if (writeSortedFileLocked(entries, order, written)) {
                mapFileLocked();
                m_count = written;
                m_countKnown = true;
                return;
            }
        }

        // Fallback when no file is set (or writing failed): keep the same compact flat sorted TSV in memory.
        std::size_t totalBytes = 0;
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (i + 1 < order.size() && entries[order[i]].first == entries[order[i + 1]].first) continue;
            const auto& e = entries[order[i]];
            totalBytes += e.first.size() + 1 + e.second.size() + 1;
        }
        m_owned.reserve(totalBytes);
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (i + 1 < order.size() && entries[order[i]].first == entries[order[i + 1]].first) continue;
            const auto& e = entries[order[i]];
            m_owned.append(e.first);
            m_owned.push_back('\t');
            m_owned.append(e.second);
            m_owned.push_back('\n');
            ++m_count;
        }
    }

    std::string trackURI(const std::string& path) {
        std::lock_guard<std::mutex> lock(m_mutex);
        loadLocked();
        const char* data = dataLocked();
        const std::size_t len = sizeBytesLocked();
        if (!len) return std::string();
        const std::size_t off = lowerBound(data, len, path);
        if (off >= len) return std::string();
        const Line l = lineAt(data, len, off);
        return l.key == path ? std::string(l.val) : std::string();
    }

    Kind kind(const std::string& path) {
        std::lock_guard<std::mutex> lock(m_mutex);
        loadLocked();
        const char* data = dataLocked();
        const std::size_t len = sizeBytesLocked();
        if (!len) return Kind::None;
        const std::size_t off = lowerBound(data, len, path);
        if (off < len && lineAt(data, len, off).key == path) return Kind::Track;
        std::string folder = path;
        if (folder.empty() || folder.back() != '/') folder += '/';
        const std::size_t foff = lowerBound(data, len, folder);
        if (foff < len) {
            const Line l = lineAt(data, len, foff);
            if (l.key.size() >= folder.size() && l.key.compare(0, folder.size(), folder) == 0)
                return Kind::Folder;
        }
        return Kind::None;
    }

    std::vector<std::pair<std::string, bool>> children(const std::string& path) {
        std::lock_guard<std::mutex> lock(m_mutex);
        loadLocked();
        std::vector<std::pair<std::string, bool>> out;
        const char* data = dataLocked();
        const std::size_t len = sizeBytesLocked();
        if (!len) return out;
        std::string folder = path;
        if (folder.empty() || folder.back() != '/') folder += '/';
        std::size_t off = lowerBound(data, len, folder);
        while (off < len) {
            const Line l = lineAt(data, len, off);
            if (l.key.size() < folder.size() || l.key.compare(0, folder.size(), folder) != 0) break;
            const std::size_t slash = l.key.find('/', folder.size());
            if (slash == std::string_view::npos) {
                out.emplace_back(std::string(l.key), false);
                off = l.next;
            } else {
                std::string sub(l.key.substr(0, slash));
                std::string after = sub;
                after += '0'; // ASCII '/' is 47 and '0' is 48: jumps directly past everything under sub + '/'
                out.emplace_back(std::move(sub), true);
                off = lowerBound(data, len, after);
            }
        }
        return out;
    }

    std::size_t size() {
        std::lock_guard<std::mutex> lock(m_mutex);
        loadLocked();
        if (m_countKnown) return m_count;
        const char* data = dataLocked();
        const std::size_t len = sizeBytesLocked();
        std::size_t count = 0;
        for (std::size_t off = 0; off < len;) {
            const Line l = lineAt(data, len, off);
            if (!l.key.empty() && !l.val.empty()) ++count;
            off = l.next;
        }
        m_count = count;
        m_countKnown = true;
        return m_count;
    }

private:
    struct Line {
        std::size_t      start;
        std::size_t      next;
        std::string_view key;
        std::string_view val;
    };

    const char* dataLocked() const { return m_map ? m_map : m_owned.data(); }
    std::size_t sizeBytesLocked() const { return m_map ? m_mapSize : m_owned.size(); }

    void unmapLocked() {
        if (m_map) {
            ::munmap(const_cast<char*>(m_map), m_mapSize);
            m_map = nullptr;
            m_mapSize = 0;
        }
    }

    void mapFileLocked() {
        unmapLocked();
        if (m_file.empty()) return;
        const int fd = ::open(m_file.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;
        struct stat st{};
        if (::fstat(fd, &st) == 0 && st.st_size > 0) {
            const std::size_t size = static_cast<std::size_t>(st.st_size);
            void* mapped = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (mapped != MAP_FAILED) {
                m_map = static_cast<const char*>(mapped);
                m_mapSize = size;
            }
        }
        ::close(fd);
    }

    void loadLocked() {
        if (m_loaded || m_file.empty()) return;
        m_loaded = true;
        m_count = 0;
        m_countKnown = false;
        mapFileLocked();
    }

    bool writeSortedFileLocked(const std::vector<std::pair<std::string, std::string>>& entries,
                               const std::vector<std::size_t>& order,
                               std::size_t& outWritten) const {
        std::error_code ec;
        const auto path = offline::fsPath(m_file);
        if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
        const auto tmp = offline::fsPath(m_file + ".tmp");
        std::size_t count = 0;
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            std::string buf;
            buf.reserve(64 * 1024);
            for (std::size_t i = 0; i < order.size(); ++i) {
                if (i + 1 < order.size() && entries[order[i]].first == entries[order[i + 1]].first) continue;
                const auto& e = entries[order[i]];
                buf.append(e.first);
                buf.push_back('\t');
                buf.append(e.second);
                buf.push_back('\n');
                ++count;
                if (buf.size() >= 64 * 1024) {
                    out.write(buf.data(), static_cast<std::streamsize>(buf.size()));
                    if (!out) return false;
                    buf.clear();
                }
            }
            if (!buf.empty()) {
                out.write(buf.data(), static_cast<std::streamsize>(buf.size()));
                if (!out) return false;
            }
            out.flush();
            if (!out) return false;
        }
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
        outWritten = count;
        return true;
    }

    static Line lineAt(const char* data, std::size_t len, std::size_t offset) {
        std::size_t start = offset;
        while (start > 0 && data[start - 1] != '\n') --start;
        const void* nl = std::memchr(data + offset, '\n', len - offset);
        const std::size_t end = nl ? static_cast<std::size_t>(static_cast<const char*>(nl) - data) : len;
        const std::size_t next = end < len ? end + 1 : len;
        std::size_t lineEnd = end;
        if (lineEnd > start && data[lineEnd - 1] == '\r') --lineEnd;
        const void* tab = std::memchr(data + start, '\t', lineEnd - start);
        if (!tab) return { start, next, std::string_view(data + start, lineEnd - start), {} };
        const auto* t = static_cast<const char*>(tab);
        return {
            start,
            next,
            std::string_view(data + start, static_cast<std::size_t>(t - (data + start))),
            std::string_view(t + 1, static_cast<std::size_t>((data + lineEnd) - (t + 1)))
        };
    }

    static std::size_t lowerBound(const char* data, std::size_t len, std::string_view target) {
        std::size_t lo = 0, hi = len;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            const Line l = lineAt(data, len, mid);
            if (l.key < target) lo = l.next;
            else hi = l.start;
        }
        return lo;
    }

    std::string  m_file;
    bool         m_loaded = false;
    const char*  m_map = nullptr;
    std::size_t  m_mapSize = 0;
    std::string  m_owned;
    std::size_t  m_count = 0;
    bool         m_countKnown = false;
    std::mutex   m_mutex;
};

} // namespace navidrome
