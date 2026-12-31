// File access that components expect from the player: in-memory temporary files, and a way to open other files through
// loaded decoders. Those on disk are in files_windows.cpp, and for Linux in native/component/files_linux.cpp.

#include "host.h"

#include <SDK/foobar2000.h>
#include <SDK/filesystem.h>
#include <SDK/input.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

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
        if (kTellsAll && !list.get_count() && what == input_decoder::class_guid && leavesToPlayer()) // also without that flag
            if (service_ptr left = leaveToPlayer(hint, path, false, abort); left.is_valid()) return left;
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

service_factory_single_t<MemoryFileSystem> g_memoryFiles;
service_factory_single_t<InputManager> g_inputManager;
service_factory_single_t<ReadAhead> g_readAhead;

} // namespace
