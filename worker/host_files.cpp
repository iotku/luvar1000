// File access that components expect from the player: a file:// file system,
// in-memory temporary files, and a way to open other files through loaded decoders.
//
// Writing is refused on purpose, except where components keep files of their own. Tag editing belongs to the player, not to a component.

#include "host.h"

#include <SDK/foobar2000.h>
#include <SDK/filesystem.h>
#include <SDK/input.h>

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

t_filetimestamp stamp(FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; }

template <class Data> // WIN32_FIND_DATAW, WIN32_FILE_ATTRIBUTE_DATA, BY_HANDLE_FILE_INFORMATION
t_filestats2 makeStats(const Data& d) {
    t_filestats2 s;
    const bool folder = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (!folder) s.m_size = (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
    s.m_timestamp = stamp(d.ftLastWriteTime);
    s.m_timestampCreate = stamp(d.ftCreationTime);
    s.set_folder(folder);
    s.set_readonly(true);
    s.set_hidden((d.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0);
    s.set_remote(false);
    return s;
}

bool isPlain(const char* p) { return (pfc::char_is_ascii_alpha(p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) || (p[0] == '\\' && p[1] == '\\'); } // C:\ or \\server, which some use as they are

std::wstring nativePath(const char* given) {
    pfc::string8 native;
    std::string path = isPlain(given) ? std::string("file://") + given : given;
    given = path.c_str();
    std::replace(path.begin() + (matchProtocol(given, "file") ? 7 : 0), path.end(), '/', '\\'); // the long form of a path knows only these
    // Linux names may hold characters that Windows paths cannot, such as "Why?.flac".
    // Wine opens those through its own prefix. Z: is always the Linux root.
    if (extract_native_path(path.c_str(), native) && pfc::ascii_tolower(native[0]) == 'z' && native[1] == ':' && strpbrk(native.c_str(), "?*\"<>|")) {
        pfc::string8 unixPath = "\\\\?\\unix";
        unixPath += native.c_str() + 2;
        return pfc::stringcvt::string_wide_from_utf8(unixPath.c_str()).get_ptr();
    }
    if (!extract_native_path_ex(path.c_str(), native)) throw exception_io_no_handler_for_path();
    return pfc::stringcvt::string_wide_from_utf8(native.c_str()).get_ptr();
}

// Whether it is where components keep files of their own, or for a moment: Wine's folder for that, which is the player's
bool isOwn(const char* path) {
    static const std::vector<std::wstring> folders = [] {
        std::vector<std::wstring> all{nativePath(core_api::get_profile_path()) + L"\\"};
        wchar_t passing[MAX_PATH + 1];
        if (const DWORD n = GetTempPathW(MAX_PATH + 1, passing); n > 3 && n <= MAX_PATH) all.push_back(nativePath(pfc::stringcvt::string_utf8_from_wide(passing, n - 1)) + L"\\"); // it ends in one
        return all;
    }();
    const std::wstring p = nativePath(path) + L"\\";
    return p.find(L"\\..\\") == p.npos && std::any_of(folders.begin(), folders.end(), [&](auto& f) { return p.size() > f.size() && !_wcsnicmp(p.c_str(), f.c_str(), f.size()); });
}
// What it brought along may go, as some move that to the profile folder, if the player keeps another copy (see copyFiles in src/components)
std::mutex g_foldersMutex;
std::vector<std::wstring> g_folders;
bool isCopied(const char* path) {
    const std::wstring p = nativePath(path);
    std::lock_guard lock(g_foldersMutex);
    return p.find(L"\\..\\") == p.npos && std::any_of(g_folders.begin(), g_folders.end(), [&](auto& f) {
        return p.size() > f.size() && !_wcsnicmp(p.c_str(), f.c_str(), f.size()) && (p.find(L'\\', f.size()) != p.npos || GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_DIRECTORY);
    });
}
void needOwn(const char* path, abort_callback& abort) {
    abort.check();
    if (isOwn(path)) return;
    fprintf(stderr, "not allowed to write %s\n", path); // so that it can be seen what a component misses
    throw exception_io_denied();
}

std::mutex g_missingMutex;
std::string g_missing;

class LocalFile : public file_v2 {
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    const bool writes_;

public:
    LocalFile(const char* path, filesystem::t_open_mode mode) : writes_(mode != filesystem::open_mode_read) {
        handle_ = CreateFileW(nativePath(path).c_str(), GENERIC_READ | (writes_ ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, mode == filesystem::open_mode_write_new ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ != INVALID_HANDLE_VALUE) return;
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            pfc::string8 shown;
            if (!extract_native_path(path, shown)) shown = path;
            std::lock_guard lock(g_missingMutex);
            g_missing = shown.c_str();
        }
        exception_io_from_win32(error);
    }
    ~LocalFile() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }

    t_size read(void* out, t_size bytes, abort_callback& abort) override {
        auto p = static_cast<uint8_t*>(out);
        t_size done = 0;
        while (done < bytes) {
            abort.check();
            DWORD got = 0;
            WIN32_IO_OP(ReadFile(handle_, p + done, DWORD(std::min<t_size>(bytes - done, 1 << 20)), &got, nullptr));
            if (!got) break;
            done += got;
        }
        return done;
    }
    void write(const void* in, t_size bytes, abort_callback& abort) override {
        if (!writes_) throw exception_io_denied();
        auto p = static_cast<const uint8_t*>(in);
        while (bytes) {
            abort.check();
            DWORD done = 0;
            WIN32_IO_OP(WriteFile(handle_, p, DWORD(std::min<t_size>(bytes, 1 << 20)), &done, nullptr));
            p += done;
            bytes -= done;
        }
    }
    void resize(t_filesize size, abort_callback& abort) override {
        if (!writes_) throw exception_io_denied();
        const t_filesize before = get_position(abort);
        LARGE_INTEGER n;
        n.QuadPart = LONGLONG(size);
        WIN32_IO_OP(SetFilePointerEx(handle_, n, nullptr, FILE_BEGIN) && SetEndOfFile(handle_));
        n.QuadPart = LONGLONG(std::min(before, size));
        WIN32_IO_OP(SetFilePointerEx(handle_, n, nullptr, FILE_BEGIN));
    }
    t_filesize get_size(abort_callback& abort) override {
        abort.check();
        LARGE_INTEGER n;
        WIN32_IO_OP(GetFileSizeEx(handle_, &n));
        return t_filesize(n.QuadPart);
    }
    t_filesize get_position(abort_callback& abort) override {
        abort.check();
        LARGE_INTEGER zero = {}, n;
        WIN32_IO_OP(SetFilePointerEx(handle_, zero, &n, FILE_CURRENT));
        return t_filesize(n.QuadPart);
    }
    void seek(t_filesize position, abort_callback& abort) override {
        if (position > get_size(abort)) throw exception_io_seek_out_of_range();
        LARGE_INTEGER n;
        n.QuadPart = LONGLONG(position);
        WIN32_IO_OP(SetFilePointerEx(handle_, n, nullptr, FILE_BEGIN));
    }
    t_filestats2 get_stats2(uint32_t, abort_callback& abort) override {
        abort.check();
        BY_HANDLE_FILE_INFORMATION d;
        WIN32_IO_OP(GetFileInformationByHandle(handle_, &d));
        auto s = makeStats(d);
        s.set_readonly(!writes_);
        return s;
    }
    bool can_seek() override { return true; }
    bool get_content_type(pfc::string_base&) override { return false; }
    void reopen(abort_callback& abort) override { seek(0, abort); }
    bool is_remote() override { return false; }
};

class LocalFileSystem : public filesystem_v3 {
    static bool hasScheme(const char* p) { return strstr(p, "://") != nullptr; }

public:
    bool get_canonical_path(const char* path, pfc::string_base& out) override {
        if (matchProtocol(path, "file")) { out = path; return true; }
        const bool drive = pfc::char_is_ascii_alpha(path[0]) && path[1] == ':';
        if (hasScheme(path) || !(drive || (path[0] == '\\' && path[1] == '\\'))) return false;
        pfc::string8 p = path;
        p.replace_char('/', '\\');
        out = "file://";
        out += p;
        return true;
    }
    bool is_our_path(const char* path) override { return matchProtocol(path, "file") || isPlain(path); }
    bool get_display_path(const char* path, pfc::string_base& out) override { return extract_native_path(path, out); }
    bool is_remote(const char*) override { return false; }
    bool supports_content_types() override { return false; }
    char pathSeparator() override { return '\\'; }

    void open(file::ptr& out, const char* path, t_open_mode mode, abort_callback& abort) override {
        abort.check();
        mode &= open_mode_mask;
        if (mode != open_mode_read) needOwn(path, abort);
        out = new service_impl_t<LocalFile>(path, mode);
    }
    t_filestats2 get_stats2(const char* path, uint32_t, abort_callback& abort) override {
        abort.check();
        WIN32_FILE_ATTRIBUTE_DATA d;
        WIN32_IO_OP(GetFileAttributesExW(nativePath(path).c_str(), GetFileExInfoStandard, &d));
        auto s = makeStats(d);
        s.set_readonly(!isOwn(path));
        return s;
    }
    void list_directory_v3(const char* path, directory_callback_v3& callback, unsigned mode, abort_callback& abort) override {
        std::wstring dir = nativePath(path);
        if (dir.empty() || dir.back() != L'\\') dir += L'\\';
        pfc::string8 url = path;
        url.fix_dir_separator('\\');
        WIN32_FIND_DATAW d;
        HANDLE h = FindFirstFileW((dir + L"*").c_str(), &d);
        if (h == INVALID_HANDLE_VALUE) exception_io_from_win32(GetLastError());
        struct Close { HANDLE h; ~Close() { FindClose(h); } } close{h};
        do {
            abort.check();
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
            auto stats = makeStats(d);
            if (!(mode & (stats.is_folder() ? listMode::folders : listMode::files))) continue;
            if (stats.is_hidden() && !(mode & listMode::hidden)) continue;
            pfc::string8 item = url;
            item += pfc::stringcvt::string_utf8_from_wide(d.cFileName);
            if (!callback.on_entry(this, item, stats, abort)) return;
        } while (FindNextFileW(h, &d));
    }

    void remove(const char* path, abort_callback& abort) override {
        if (!isCopied(path)) needOwn(path, abort);
        const std::wstring p = nativePath(path);
        const DWORD kind = GetFileAttributesW(p.c_str());
        WIN32_IO_OP(kind != INVALID_FILE_ATTRIBUTES && kind & FILE_ATTRIBUTE_DIRECTORY ? RemoveDirectoryW(p.c_str()) : DeleteFileW(p.c_str()));
    }
    void move(const char* from, const char* to, abort_callback& abort) override { move(from, to, abort, 0); }
    void move_overwrite(const char* from, const char* to, abort_callback& abort) override { move(from, to, abort, MOVEFILE_REPLACE_EXISTING); }
    void create_directory(const char* path, abort_callback& abort) override {
        if (directory_exists(path, abort)) throw exception_io_already_exists();
        needOwn(path, abort);
        WIN32_IO_OP(CreateDirectoryW(nativePath(path).c_str(), nullptr));
    }
    void make_directory(const char* path, abort_callback& abort, bool* made) override {
        if (made) *made = false;
        if (directory_exists(path, abort)) return; // some make all folders on the way
        needOwn(path, abort);
        const bool now = CreateDirectoryW(nativePath(path).c_str(), nullptr);
        if (!now && GetLastError() != ERROR_ALREADY_EXISTS) exception_io_from_win32(GetLastError());
        if (made) *made = now;
    }

private:
    static void move(const char* from, const char* to, abort_callback& abort, DWORD how) {
        if (!isCopied(from)) needOwn(from, abort);
        needOwn(to, abort);
        WIN32_IO_OP(MoveFileExW(nativePath(from).c_str(), nativePath(to).c_str(), how | MOVEFILE_COPY_ALLOWED)); // the folders may be on different disks
    }
};

class MemoryFile : public file_v2 {
    std::vector<uint8_t> data_;
    size_t position_ = 0;

public:
    t_size read(void* out, t_size bytes, abort_callback& abort) override {
        abort.check();
        bytes = std::min(bytes, data_.size() - position_);
        if (bytes) memcpy(out, data_.data() + position_, bytes);
        position_ += bytes;
        return bytes;
    }
    void write(const void* in, t_size bytes, abort_callback& abort) override {
        abort.check();
        if (bytes > data_.size() - position_) data_.resize(position_ + bytes);
        if (bytes) memcpy(data_.data() + position_, in, bytes);
        position_ += bytes;
    }
    void resize(t_filesize size, abort_callback& abort) override {
        abort.check();
        data_.resize(pfc::downcast_guarded<size_t>(size));
        position_ = std::min(position_, data_.size());
    }
    void seek(t_filesize position, abort_callback& abort) override {
        abort.check();
        if (position > data_.size()) throw exception_io_seek_out_of_range();
        position_ = size_t(position);
    }
    t_filestats2 get_stats2(uint32_t, abort_callback&) override {
        t_filestats2 s;
        s.m_size = data_.size();
        s.set_file();
        s.set_readonly(false);
        s.set_remote(false);
        return s;
    }
    t_filesize get_size(abort_callback&) override { return data_.size(); }
    t_filesize get_position(abort_callback&) override { return position_; }
    bool can_seek() override { return true; }
    bool get_content_type(pfc::string_base&) override { return false; }
    bool is_in_memory() override { return true; }
    void reopen(abort_callback& abort) override { seek(0, abort); }
    bool is_remote() override { return false; }
};

class MemoryFileSystem : public filesystem {
public:
    bool get_canonical_path(const char* path, pfc::string_base& out) override {
        if (!is_our_path(path)) return false;
        out = path;
        return true;
    }
    bool is_our_path(const char* path) override { return matchProtocol(path, "tempmem"); }
    bool get_display_path(const char* path, pfc::string_base& out) override { out = path; return true; }
    void open(file::ptr& out, const char*, t_open_mode mode, abort_callback&) override {
        if ((mode & open_mode_mask) != open_mode_write_new) throw exception_io_not_found();
        out = new service_impl_t<MemoryFile>();
    }
    void remove(const char*, abort_callback&) override { throw exception_io_not_found(); }
    void move(const char*, const char*, abort_callback&) override { throw exception_io_denied(); }
    bool is_remote(const char*) override { return false; }
    void get_stats(const char*, t_filestats&, bool&, abort_callback&) override { throw exception_io_not_found(); }
    void create_directory(const char*, abort_callback&) override { throw exception_io_denied(); }
    void list_directory(const char*, directory_callback&, abort_callback&) override { throw exception_io_not_found(); }
    bool supports_content_types() override { return false; }
};

// For components that open other files, such as archives and cue sheets.
class InputManager : public input_manager_v3 {
    static bool usable(const input_entry::ptr& e, uint32_t flags) { return !((flags & flagFromRedirect) && e->is_redirect()); }

public:
    service_ptr open(const GUID& what, file::ptr hint, const char* path, bool redirected, abort_callback& abort, GUID* used) override {
        return open_v3(what, hint, path, redirected ? uint32_t(flagFromRedirect) : 0, nullptr, abort, used);
    }
    service_ptr open_v2(const GUID& what, file::ptr hint, const char* path, bool redirected, event_logger::ptr log, abort_callback& abort, GUID* used) override {
        return open_v3(what, hint, path, redirected ? uint32_t(flagFromRedirect) : 0, log, abort, used);
    }
    service_ptr open_v3(const GUID& what, file::ptr hint, const char* path, uint32_t flags, event_logger::ptr log, abort_callback& abort, GUID* used) override {
        if (isStandIn(hint)) hint.release();
        pfc::list_t<input_entry::ptr> list;
        input_entry::g_find_inputs_by_path_ex(list, path, [&](input_entry::ptr e) { return usable(e, flags); });
        if (what == input_decoder::class_guid && (flags & flagFromRedirect))
            if (service_ptr left = leaveToPlayer(hint, path, list.get_count() > 0, abort); left.is_valid()) return left;
        if (!list.get_count() && (what == input_decoder::class_guid || what == input_info_reader::class_guid)) return playersDecoder(path); // for those that work on the sound of any track
        return input_entry::g_open_from_list(list, what, hint, path, log, abort, used);
    }
    void get_enabled_inputs(pfc::list_base_t<input_entry::ptr>& out) override {
        out.remove_all();
        for (auto e : input_entry::enumerate()) out.add_item(e);
    }
    uint32_t flags_for_path(const char* path, uint32_t mask) override {
        uint32_t flags = 0;
        const auto extension = pfc::string_extension(path);
        for (auto e : input_entry::enumerate()) if (e->is_our_path(path, extension)) flags |= e->get_flags();
        return flags & mask;
    }
    uint32_t flags_for_content_type(const char* type, uint32_t mask) override {
        uint32_t flags = 0;
        for (auto e : input_entry::enumerate()) if (e->is_our_content_type(type)) flags |= e->get_flags();
        return flags & mask;
    }
};

// Files are local and Linux already reads ahead, so nothing is added here.
class ReadAhead : public read_ahead_tools {
public:
    file::ptr add_read_ahead(file::ptr f, size_t, abort_callback&) override { return f; }
    void open_file_helper(file::ptr& f, const char* path, abort_callback& abort) override {
        if (f.is_empty()) filesystem::g_open_read(f, path, abort);
    }
};

service_factory_single_t<LocalFileSystem> g_localFiles;
service_factory_single_t<MemoryFileSystem> g_memoryFiles;
service_factory_single_t<InputManager> g_inputManager;
service_factory_single_t<ReadAhead> g_readAhead;

} // namespace

std::string playerPath(const char* path) {
    if (!matchProtocol(path, "file") && !isPlain(path)) return path;
    using ToUnix = char*(__cdecl*)(const wchar_t*);
    static const auto toUnix = ToUnix(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_unix_file_name"));
    const std::wstring native = nativePath(path);
    if (char* name = toUnix ? toUnix(native.c_str()) : nullptr) {
        const std::string out = name;
        HeapFree(GetProcessHeap(), 0, name);
        return out;
    }
    // Wine only knows it if its folder is there. The player calls everything Z:, so that it can say what is missing
    if (const size_t drive = native.rfind(L"\\\\?\\", 0) == 0 ? 4 : 0; (native[drive] | 32) == L'z' && native[drive + 1] == L':') {
        std::string out(pfc::stringcvt::string_utf8_from_wide(native.c_str() + drive + 2));
        std::replace(out.begin(), out.end(), '\\', '/');
        return out;
    }
    throw exception_io_no_handler_for_path();
}

// The last file a component asked for that does not exist, since the previous call.
// Components often hide this behind a message of their own.
std::string takeMissingFile() {
    std::lock_guard lock(g_missingMutex);
    return std::exchange(g_missing, {});
}

void addComponentFolder(const char* dll) {
    if (!isPlain(dll)) return; // the player gives whole paths
    std::wstring folder = nativePath(dll);
    folder.resize(folder.rfind(L'\\') + 1); // with the backslash
    const std::wstring above = folder.substr(0, folder.rfind(L'\\', folder.size() - 2) + 1);
    if (GetFileAttributesW((above + L".copied").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    std::lock_guard lock(g_foldersMutex);
    g_folders.push_back(std::move(folder));
}
