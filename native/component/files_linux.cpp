// Files on disk for components compiled for Linux: a file:// file system. Its addresses are "file://" and the plain path.
//
// Writing is refused on purpose, except where components keep files of their own. Tag editing belongs to the player, not to
// a component.
#include "host.h"

#include <SDK/filesystem.h>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

bool isPlain(const char* p) { return p[0] == '/'; } // which some use as they are

std::string nativePath(const char* given) {
    const char* p = matchProtocol(given, "file") ? given + 7 : given;
    if (!isPlain(p)) throw exception_io_no_handler_for_path();
    return p;
}

// Whether it is where components keep files of their own, or for a moment
bool isOwn(const std::string& path) {
    static const std::vector<std::string> folders = [] {
        pfc::string8 passing;
        uGetTempPath(passing);
        std::vector<std::string> all{nativePath(core_api::get_profile_path()), passing.get_ptr()};
        for (auto& f : all) if (f.empty() || f.back() != '/') f += '/';
        return all;
    }();
    const std::string p = path + "/";
    return p.find("/../") == p.npos && std::any_of(folders.begin(), folders.end(), [&](auto& f) { return p.size() > f.size() && p.rfind(f, 0) == 0; });
}
std::string needOwn(const char* path, abort_callback& abort) {
    abort.check();
    const std::string p = nativePath(path);
    if (isOwn(p)) return p;
    fprintf(stderr, "not allowed to write %s\n", path); // so that it can be seen what a component misses
    throw exception_io_denied();
}

t_filestats2 makeStats(const struct stat& st, const char* name, bool writes) {
    auto s = nixMakeFileStats2(st);
    s.set_readonly(!writes);
    s.set_hidden(name[0] == '.');
    return s;
}

std::mutex g_missingMutex;
std::string g_missing;

class LocalFile : public file_v2 {
    int file_ = -1;
    const bool writes_;

public:
    LocalFile(const std::string& path, filesystem::t_open_mode mode) : writes_(mode != filesystem::open_mode_read) {
        // Not to wait for a pipe that nobody writes to
        file_ = open(path.c_str(), (writes_ ? O_RDWR : O_RDONLY) | (mode == filesystem::open_mode_write_new ? O_CREAT | O_TRUNC : 0) | O_CLOEXEC | O_NOCTTY | O_NONBLOCK, 0666);
        struct stat st;
        if (file_ >= 0 && !fstat(file_, &st)) {
            if (S_ISREG(st.st_mode)) return;
            close(file_);
            throw exception_io_unsupported_format("not a file");
        }
        const int error = errno;
        if (error == ENOENT) { std::lock_guard<std::mutex> lock(g_missingMutex); g_missing = path; }
        exception_io_from_nix(error);
    }
    ~LocalFile() { close(file_); }

    t_size read(void* out, t_size bytes, abort_callback& abort) override {
        auto p = static_cast<uint8_t*>(out);
        t_size done = 0;
        while (done < bytes) {
            abort.check();
            const ssize_t got = ::read(file_, p + done, std::min<t_size>(bytes - done, 1 << 20));
            if (got < 0 && errno == EINTR) continue;
            if (got < 0) exception_io_from_nix(errno);
            if (!got) break;
            done += t_size(got);
        }
        return done;
    }
    void write(const void* in, t_size bytes, abort_callback& abort) override {
        if (!writes_) throw exception_io_denied();
        auto p = static_cast<const uint8_t*>(in);
        while (bytes) {
            abort.check();
            const ssize_t done = ::write(file_, p, std::min<t_size>(bytes, 1 << 20));
            if (done < 0 && errno == EINTR) continue;
            if (done < 0) exception_io_from_nix(errno);
            p += done;
            bytes -= t_size(done);
        }
    }
    void resize(t_filesize size, abort_callback& abort) override {
        if (!writes_) throw exception_io_denied();
        const t_filesize before = get_position(abort);
        NIX_IO_OP(!ftruncate(file_, off_t(size)));
        NIX_IO_OP(lseek(file_, off_t(std::min(before, size)), SEEK_SET) >= 0);
    }
    t_filesize get_size(abort_callback& abort) override { return get_stats2(0, abort).m_size; }
    t_filesize get_position(abort_callback& abort) override {
        abort.check();
        off_t at = 0;
        NIX_IO_OP((at = lseek(file_, 0, SEEK_CUR)) >= 0);
        return t_filesize(at);
    }
    void seek(t_filesize position, abort_callback& abort) override {
        if (position > get_size(abort)) throw exception_io_seek_out_of_range();
        NIX_IO_OP(lseek(file_, off_t(position), SEEK_SET) >= 0);
    }
    t_filestats2 get_stats2(uint32_t, abort_callback& abort) override {
        abort.check();
        struct stat st;
        NIX_IO_OP(!fstat(file_, &st));
        return makeStats(st, "", writes_);
    }
    bool can_seek() override { return true; }
    bool get_content_type(pfc::string_base&) override { return false; }
    void reopen(abort_callback& abort) override { seek(0, abort); }
    bool is_remote() override { return false; }
};

class LocalFileSystem : public filesystem_v4 {
public:
    bool get_canonical_path(const char* path, pfc::string_base& out) override {
        if (matchProtocol(path, "file")) { out = path; return true; }
        if (!isPlain(path)) return false;
        out = "file://";
        out += path;
        return true;
    }
    bool is_our_path(const char* path) override { return matchProtocol(path, "file") || isPlain(path); }
    bool get_display_path(const char* path, pfc::string_base& out) override { return extract_native_path(path, out); }
    bool supports_content_types() override { return false; }
    char pathSeparator() override { return '/'; }
    fb2k::stringRef getNativePath(const char* path, abort_callback&) override { return fb2k::makeString(nativePath(path).c_str()); }

    void open(file::ptr& out, const char* path, t_open_mode mode, abort_callback& abort) override {
        abort.check();
        mode &= open_mode_mask;
        out = new service_impl_t<LocalFile>(mode == open_mode_read ? nativePath(path) : needOwn(path, abort), mode);
    }
    t_filestats2 get_stats2(const char* path, uint32_t, abort_callback& abort) override {
        abort.check();
        const std::string p = nativePath(path);
        struct stat st;
        NIX_IO_OP(!stat(p.c_str(), &st));
        return makeStats(st, p.c_str() + p.rfind('/') + 1, isOwn(p));
    }
    t_filestats2 getStatsOpportunist(const char* path) override {
        try { return get_stats2(path, 0, fb2k::noAbort); } catch (exception_io const&) { return filestats2_invalid; }
    }
    void list_directory_v3(const char* path, directory_callback_v3& callback, unsigned mode, abort_callback& abort) override {
        const std::string folder = nativePath(path);
        const std::unique_ptr<DIR, int (*)(DIR*)> all(opendir(folder.c_str()), [](DIR* d) { return closedir(d); });
        if (!all) exception_io_from_nix(errno);
        pfc::string8 url = path;
        url.fix_dir_separator('/');
        const bool own = isOwn(folder + "/x");
        for (;;) {
            abort.check();
            errno = 0;
            const dirent* d = readdir(all.get());
            if (!d) { if (errno) exception_io_from_nix(errno); return; }
            const std::string name = d->d_name;
            struct stat st;
            if (name == "." || name == ".." || (name[0] == '.' && !(mode & listMode::hidden))) continue;
            if (fstatat(dirfd(all.get()), d->d_name, &st, 0)) continue; // such as a link to nothing
            const auto stats = makeStats(st, d->d_name, own);
            if (!(mode & (stats.is_folder() ? listMode::folders : listMode::files))) continue;
            if (!callback.on_entry(this, (url + d->d_name).c_str(), stats, abort)) return;
        }
    }

    void remove(const char* path, abort_callback& abort) override {
        const std::string p = needOwn(path, abort);
        NIX_IO_OP(!::remove(p.c_str())); // a file, or an empty folder
    }
    void move(const char* from, const char* to, abort_callback& abort) override {
        struct stat st;
        const std::string there = needOwn(to, abort);
        if (!lstat(there.c_str(), &st)) throw exception_io_already_exists();
        move_overwrite(from, to, abort);
    }
    void move_overwrite(const char* from, const char* to, abort_callback& abort) override {
        const std::string a = needOwn(from, abort), b = needOwn(to, abort);
        if (!rename(a.c_str(), b.c_str())) return;
        if (errno != EXDEV) exception_io_from_nix(errno);
        const std::string passing = b + ".part"; // on another disk, so what is there stays until the copy is complete
        g_copy(("file://" + a).c_str(), ("file://" + passing).c_str(), abort);
        NIX_IO_OP(!rename(passing.c_str(), b.c_str()));
        NIX_IO_OP(!::remove(a.c_str()));
    }
    void create_directory(const char* path, abort_callback& abort) override {
        const std::string p = needOwn(path, abort);
        NIX_IO_OP(!mkdir(p.c_str(), 0777));
    }
    void make_directory(const char* path, abort_callback& abort, bool* made) override {
        if (made) *made = false;
        if (directory_exists(path, abort)) return; // some make all folders on the way
        const std::string p = needOwn(path, abort);
        const bool now = !mkdir(p.c_str(), 0777);
        if (!now && errno != EEXIST) exception_io_from_nix(errno);
        if (made) *made = now;
    }
};

service_factory_single_t<LocalFileSystem> g_localFiles;

} // namespace

std::string playerPath(const char* path) { return matchProtocol(path, "file") || isPlain(path) ? nativePath(path) : path; }

// The last file a component asked for that does not exist, since the previous call.
// Components often hide this behind a message of their own.
std::string takeMissingFile() {
    std::lock_guard<std::mutex> lock(g_missingMutex);
    return std::exchange(g_missing, {});
}

OneAtATime::OneAtATime() {} // what comes with a component for Linux stays where it is
OneAtATime::~OneAtATime() {}
