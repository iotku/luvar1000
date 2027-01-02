// Read-only mmap binary search over foo_navidrome-library.tsv via upstream's trackPathResolver() hook.
// Keeps the long-lived luvar-host from loading the entire TSV (~120-145 MB for ~200k tracks) into
// LibraryIndex's std::map, without patching any file in upstream/.
#include "client.h"
#include "TrackUri.h"
#include <SDK/filesystem.h>
#include <SDK/initquit.h>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace core = navidrome;

namespace lv::navidrome {
namespace {

struct Line {
    size_t start, next;
    std::string_view key, val;
};

Line line_at(const char* data, size_t len, size_t offset) {
    size_t start = offset;
    while (start > 0 && data[start - 1] != '\n') --start;
    const void* nl = std::memchr(data + offset, '\n', len - offset);
    const size_t end = nl ? size_t(static_cast<const char*>(nl) - data) : len;
    const size_t next = end < len ? end + 1 : len;
    size_t line_end = end;
    if (line_end > start && data[line_end - 1] == '\r') --line_end;
    const void* tab = std::memchr(data + start, '\t', line_end - start);
    if (!tab) return {start, next, {data + start, line_end - start}, {}};
    const auto* t = static_cast<const char*>(tab);
    return {start, next, {data + start, size_t(t - (data + start))}, {t + 1, size_t((data + line_end) - (t + 1))}};
}

size_t lower_bound(const char* data, size_t len, std::string_view target) {
    size_t lo = 0, hi = len;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const Line l = line_at(data, len, mid);
        if (l.key < target) lo = l.next;
        else hi = l.start;
    }
    return lo;
}

class mmap_resolver {
public:
    ~mmap_resolver() { unmap(); }

    void set_fallback(core::TrackPathResolver fb) {
        std::lock_guard lock(mutex_);
        if (fb) fallback_ = fb;
    }

    std::string resolve(const std::string& path) {
        core::TrackPathResolver fallback = nullptr;
        {
            std::lock_guard lock(mutex_);
            if (file_.empty())
                file_ = filesystem::g_get_native_path(core_api::pathInProfile("foo_navidrome-library.tsv")).c_str();
            struct stat st{};
            if (::stat(file_.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
                unmap();
                mapped_ = false;
                return {};
            }
            if (!mapped_ || st.st_dev != dev_ || st.st_ino != ino_ || st.st_size != size_ ||
                st.st_mtim.tv_sec != mtime_.tv_sec || st.st_mtim.tv_nsec != mtime_.tv_nsec) {
                remap();
            }
            if (valid_) {
                if (!map_ || map_size_ == 0) return {};
                const size_t off = lower_bound(map_, map_size_, path);
                if (off >= map_size_) return {};
                const Line l = line_at(map_, map_size_, off);
                if (l.val.find('\t') == std::string_view::npos)
                    return l.key == path && !l.val.empty() ? std::string(l.val) : std::string();
                // Unexpected TSV schema — fall back to upstream's resolver
                unmap();
                valid_ = false;
            }
            fallback = fallback_;
        }
        return fallback ? fallback(path) : std::string();
    }

private:
    void unmap() {
        if (map_) {
            ::munmap(const_cast<char*>(map_), map_size_);
            map_ = nullptr;
            map_size_ = 0;
        }
    }

    void remap() {
        unmap();
        mapped_ = true;
        valid_ = true;
        dev_ = 0;
        ino_ = 0;
        size_ = 0;
        mtime_ = {};
        const int fd = ::open(file_.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;
        struct stat st{};
        if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
            dev_ = st.st_dev;
            ino_ = st.st_ino;
            size_ = st.st_size;
            mtime_ = st.st_mtim;
            if (st.st_size > 0) {
                const size_t bytes = size_t(st.st_size);
                void* p = ::mmap(nullptr, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
                if (p != MAP_FAILED) {
                    map_ = static_cast<const char*>(p);
                    map_size_ = bytes;
                } else {
                    valid_ = false;
                }
            }
        }
        ::close(fd);
        if (valid_ && map_ && map_size_ > 0) {
            // O(1) sanity check: single-tab format and sorted order at start, middle, and end
            const Line first = line_at(map_, map_size_, 0);
            const Line mid = line_at(map_, map_size_, map_size_ / 2);
            const Line last = line_at(map_, map_size_, map_size_ - 1);
            const auto ok = [](const Line& l) { return !l.key.empty() && !l.val.empty() && l.val.find('\t') == std::string_view::npos; };
            if (!ok(first) || !ok(mid) || !ok(last) || first.key > mid.key || mid.key > last.key) {
                unmap();
                valid_ = false;
            }
        }
    }

    std::mutex mutex_;
    std::string file_;
    core::TrackPathResolver fallback_ = nullptr;
    const char* map_ = nullptr;
    size_t map_size_ = 0;
    dev_t dev_ = 0;
    ino_t ino_ = 0;
    off_t size_ = 0;
    timespec mtime_{};
    bool mapped_ = false;
    bool valid_ = true;
};

mmap_resolver& resolver() {
    static auto& instance = *new mmap_resolver; // outlives threads that may still resolve paths at exit
    return instance;
}

std::string resolve_library_path(const std::string& path) { return resolver().resolve(path); }

std::mutex g_install_mutex;

class mmap_resolver_initquit : public initquit {
public:
    void on_init() override { install_library_path_resolver(); }
    void on_quit() override {}
};
static initquit_factory_t<mmap_resolver_initquit> g_mmap_resolver_initquit;

[[maybe_unused]] const bool g_installed_early = [] {
    install_library_path_resolver();
    return true;
}();

} // namespace

void install_library_path_resolver() {
    std::lock_guard lock(g_install_mutex);
    core::TrackPathResolver& slot = core::trackPathResolver();
    if (slot == &resolve_library_path) return;
    if (slot) resolver().set_fallback(slot);
    slot = &resolve_library_path;
}

} // namespace lv::navidrome
