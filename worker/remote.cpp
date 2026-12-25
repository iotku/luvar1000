// Music on the web, and files that no loaded component decodes. Some components only know the way to
// a track, and count on the player to decode what is there. The player does that on the Linux side, so
// here they get a decoder that merely remembers what it was opened for.

#include "host.h"

#include <SDK/filesystem.h>
#include <SDK/http_client.h>
#include <SDK/input.h>

#include <windows.h>

#include <cstring>
#include <optional>
#include <utility>

namespace {

thread_local std::optional<Elsewhere> t_elsewhere;

[[noreturn]] void refuse() { throw exception_io_data("only the player reads files on the web"); }

// What a request returns. Nothing is transferred until the player asks the server itself.
class NOVTABLE RemoteFile : public file_v2 {
    FB2K_MAKE_SERVICE_INTERFACE(RemoteFile, file_v2);
public:
    virtual const Elsewhere& where() = 0;
};
const GUID RemoteFile::class_guid = {0x5d0a3c86, 0x2f41, 0x4be9, {0x9b, 0x1e, 0x37, 0xc4, 0x0d, 0x82, 0x6a, 0xf5}};

class RemoteFileImpl : public RemoteFile {
    const Elsewhere where_;

public:
    explicit RemoteFileImpl(Elsewhere w) : where_(std::move(w)) {}
    const Elsewhere& where() override { return where_; }
    t_size read(void*, t_size, abort_callback&) override { refuse(); }
    void write(const void*, t_size, abort_callback&) override { throw exception_io_denied(); }
    void resize(t_filesize, abort_callback&) override { throw exception_io_denied(); }
    t_filesize get_size(abort_callback&) override { return filesize_invalid; }
    t_filesize get_position(abort_callback&) override { return 0; }
    void seek(t_filesize at, abort_callback&) override { if (at) refuse(); }
    bool can_seek() override { return true; }
    bool get_content_type(pfc::string_base&) override { return false; }
    void reopen(abort_callback&) override {}
    bool is_remote() override { return true; }
    t_filestats2 get_stats2(uint32_t, abort_callback&) override { return filestats2_invalid; }
};

class Web : public http_client {
    class Request : public http_request {
        std::string headers_;

    public:
        void add_header(const char* line) override { if (line && *line && !strpbrk(line, "\r\n")) headers_ += std::string(line) + "\r\n"; }
        file::ptr run(const char* url, abort_callback& abort) override { return run_ex(url, abort); }
        file::ptr run_ex(const char* url, abort_callback& abort) override {
            abort.check();
            return new service_impl_t<RemoteFileImpl>(Elsewhere{url, headers_});
        }
    };

public:
    http_request::ptr create_request(const char* type) override {
        if (pfc::stricmp_ascii(type, "GET")) throw pfc::exception_not_implemented();
        return new service_impl_t<Request>();
    }
};
service_factory_single_t<Web> g_web;

class LeftToPlayer : public input_decoder {
    const Elsewhere where_;

public:
    explicit LeftToPlayer(Elsewhere w) : where_(std::move(w)) {}
    t_uint32 get_subsong_count() override { return 1; }
    t_uint32 get_subsong(t_uint32) override { return 0; }
    void get_info(t_uint32, file_info&, abort_callback& abort) override { abort.check(); }
    t_filestats get_file_stats(abort_callback&) override { return filestats_invalid; }
    void initialize(t_uint32, unsigned, abort_callback& abort) override { abort.check(); t_elsewhere = where_; }
    bool run(audio_chunk&, abort_callback&) override { refuse(); }
    void seek(double, abort_callback&) override {}
    bool can_seek() override { return true; }
    bool get_dynamic_info(file_info&, double&) override { return false; }
    bool get_dynamic_info_track(file_info&, double&) override { return false; }
    void on_idle(abort_callback&) override {}
};

bool onWeb(const char* path) { return !pfc::strcmp_partial(path, "http://") || !pfc::strcmp_partial(path, "https://"); }

} // namespace

std::optional<Elsewhere> takeElsewhere() { return std::exchange(t_elsewhere, std::nullopt); }

service_ptr leaveToPlayer(file::ptr hint, const char* path, bool decodable, abort_callback& abort) {
    if (RemoteFile::ptr remote; hint.is_valid() && (remote &= hint)) return new service_impl_t<LeftToPlayer>(remote->where());
    if (onWeb(path)) return new service_impl_t<LeftToPlayer>(Elsewhere{path, ""});
    if (decodable) return nullptr;
    pfc::string8 full;
    filesystem::g_get_canonical_path(path, full);
    if (!matchProtocol(full, "file")) return nullptr;
    if (hint.is_empty()) filesystem::g_open_read(hint, full, abort); // components try something else if it is missing
    return new service_impl_t<LeftToPlayer>(Elsewhere{playerPath(full), ""});
}
