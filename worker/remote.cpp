// Music on the web, and files that no loaded component decodes. Some components only know the way to
// a track, and count on the player to decode what is there. The player does that on the Linux side, so
// here they get a decoder that merely remembers what it was opened for.
// Others want the sound of tracks, whatever they are. They get a decoder that asks the player for it.
// And those that look something up, such as lyrics, get the answer of the server, which the player asks, too.

#include "host.h"

#include <SDK/filesystem.h>
#include <SDK/http_client.h>
#include <SDK/input.h>

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <utility>

namespace {

thread_local std::optional<Elsewhere> t_elsewhere;

[[noreturn]] void refuse() { throw exception_io_data("only the player reads this"); }

// Questions to the player that are waiting for an answer
using namespace lv::bridge;
// Not std::condition_variable: with the C++ runtime of Wine 10, its wait_for() keeps the mutex
SRWLOCK g_lock = SRWLOCK_INIT;
CONDITION_VARIABLE g_news = CONDITION_VARIABLE_INIT;
struct Lock {
    Lock() { lock(); }
    ~Lock() { if (held_) unlock(); }
    void lock() { AcquireSRWLockExclusive(&g_lock); held_ = true; }
    void unlock() { held_ = false; ReleaseSRWLockExclusive(&g_lock); }

private:
    bool held_ = false;
};
std::map<uint32_t, std::optional<SourceAnswer>> g_waiting;

SourceAnswer ask(SourceQuestion q, abort_callback& abort) {
    static uint32_t last = 0;
    Lock lock;
    q.number = ++last;
    g_waiting[q.number];
    lock.unlock();
    Writer w;
    put(w, q);
    sendEvent(Msg::Question, w.data);
    lock.lock();
    while (!g_waiting[q.number]) {
        SleepConditionVariableSRW(&g_news, &g_lock, 50, 0);
        if (!abort.is_aborting()) continue;
        g_waiting.erase(q.number);
        lock.unlock();
        if (q.kind == SourceQuestion::Open || q.kind == SourceQuestion::Web) { // the player may have opened it by now
            SourceQuestion c;
            c.kind = SourceQuestion::Close;
            c.source = q.number;
            Writer w;
            put(w, c);
            sendEvent(Msg::Question, w.data);
        }
        abort.check();
        throw exception_aborted();
    }
    SourceAnswer a = std::move(*g_waiting[q.number]);
    g_waiting.erase(q.number);
    if (!a.problem.empty()) throw exception_io_data(a.problem.c_str());
    return a;
}

// What a server has sent
template <class Base> class Contents : public Base {
protected:
    std::optional<SourceAnswer> got_;
    t_filesize at_ = 0;
    virtual void need(abort_callback& abort) { abort.check(); }
    bool header(const char* name, pfc::string_base& out, bool all) const {
        out = "";
        bool found = false;
        for (size_t from = 0, to; got_ && (to = got_->headers.find("\r\n", from)) != std::string::npos; from = to + 2) {
            const size_t colon = got_->headers.find(':', from);
            if (colon >= to || colon - from != strlen(name) || pfc::stricmp_ascii_ex(got_->headers.c_str() + from, colon - from, name, SIZE_MAX)) continue;
            if (found) out += "\r\n";
            const size_t value = std::min(got_->headers.find_first_not_of(' ', colon + 1), to);
            out.add_string(got_->headers.c_str() + value, to - value);
            found = true;
            if (!all) break;
        }
        return found;
    }

public:
    t_size read(void* to, t_size most, abort_callback& abort) override {
        need(abort);
        const t_size n = at_ < got_->body.size() ? std::min(most, t_size(got_->body.size() - at_)) : 0;
        if (n) memcpy(to, got_->body.data() + at_, n);
        at_ += n;
        return n;
    }
    void write(const void*, t_size, abort_callback&) override { throw exception_io_denied(); }
    void resize(t_filesize, abort_callback&) override { throw exception_io_denied(); }
    t_filesize get_size(abort_callback&) override { return got_ ? got_->body.size() : filesize_invalid; }
    t_filesize get_position(abort_callback&) override { return at_; }
    void seek(t_filesize at, abort_callback& abort) override {
        if (at) need(abort);
        if (got_ && at > got_->body.size()) throw exception_io_seek_out_of_range();
        at_ = at;
    }
    bool can_seek() override { return true; }
    bool get_content_type(pfc::string_base& out) override { return header("content-type", out, false); }
    void reopen(abort_callback&) override { at_ = 0; }
    bool is_remote() override { return true; }
    t_filestats2 get_stats2(uint32_t, abort_callback&) override { return filestats2_invalid; }
};

SourceAnswer askWeb(const SourceQuestion& q, bool any, abort_callback& abort) { // any: also if the server refuses
    SourceAnswer a = ask(q, abort);
    if (!any && a.status.rfind("2", 0) != 0) throw exception_io_data(a.status.c_str());
    return a;
}

// What a GET returns. It may be music, which the player gets itself, so nothing is transferred before somebody reads
class NOVTABLE RemoteFile : public file_v2 {
    FB2K_MAKE_SERVICE_INTERFACE(RemoteFile, file_v2);
public:
    virtual const Elsewhere& where() = 0;
};
const GUID RemoteFile::class_guid = {0x5d0a3c86, 0x2f41, 0x4be9, {0x9b, 0x1e, 0x37, 0xc4, 0x0d, 0x82, 0x6a, 0xf5}};

class RemoteFileImpl : public Contents<RemoteFile> {
    const Elsewhere where_;
    const bool web_, any_;
    void need(abort_callback& abort) override {
        abort.check();
        if (got_) return;
        if (!web_) refuse();
        SourceQuestion q;
        q.kind = SourceQuestion::Web;
        q.method = "GET";
        q.path = where_.where;
        q.headers = where_.headers;
        got_ = askWeb(q, any_, abort);
    }

public:
    explicit RemoteFileImpl(Elsewhere w, bool web = false, bool any = false) : where_(std::move(w)), web_(web), any_(any) {}
    const Elsewhere& where() override { return where_; }
};

// What a POST returns
class Reply : public Contents<service_multi_inherit<file_v2, http_reply>> {
public:
    explicit Reply(SourceAnswer a) { got_ = std::move(a); }
    void get_status(pfc::string_base& out) override { out = got_->status.c_str(); }
    bool get_http_header(const char* name, pfc::string_base& out) override { return header(name, out, false); }
    bool get_http_header_multi(const char* name, pfc::string_base& out) override { return header(name, out, true); }
};

class Web : public http_client {
    template <class Base> class Request : public Base {
    protected:
        std::string headers_;
        virtual file::ptr start(const char* url, bool any, abort_callback& abort) { (void)abort; return new service_impl_t<RemoteFileImpl>(Elsewhere{url, headers_}, true, any); }

    public:
        void add_header(const char* line) override { if (line && *line && !strpbrk(line, "\r\n")) headers_ += std::string(line) + "\r\n"; }
        file::ptr run(const char* url, abort_callback& abort) override { abort.check(); return start(url, false, abort); }
        file::ptr run_ex(const char* url, abort_callback& abort) override { abort.check(); return start(url, true, abort); }
    };
    class Post : public Request<http_request_post_v2> {
        struct Field { std::string name, file, type; Bytes data; };
        std::vector<Field> fields_;
        Bytes body_;
        std::string type_;

        void pack() { // the fields, in the way of forms
            const auto add = [&](const std::string& s) { body_.insert(body_.end(), s.begin(), s.end()); };
            if (std::none_of(fields_.begin(), fields_.end(), [](auto& f) { return !f.file.empty() || !f.type.empty(); })) {
                const auto coded = [&](const auto& bytes) {
                    for (const auto b : bytes) {
                        const auto c = (unsigned char)b;
                        char hex[4];
                        snprintf(hex, sizeof hex, "%%%02X", c);
                        add(c < 128 && (pfc::char_is_ascii_alphanumeric(char(c)) || (c && strchr("-._~", c))) ? std::string(1, char(c)) : hex);
                    }
                };
                for (auto& f : fields_) { if (!body_.empty()) add("&"); coded(f.name); add("="); coded(f.data); }
                type_ = "application/x-www-form-urlencoded";
                return;
            }
            const std::string line = "----" + std::string(pfc::print_guid(pfc::createGUID()));
            for (auto& f : fields_) {
                add("--" + line + "\r\nContent-Disposition: form-data; name=\"" + f.name + "\"" + (f.file.empty() ? "" : "; filename=\"" + f.file + "\"") + "\r\n" + (f.type.empty() ? "" : "Content-Type: " + f.type + "\r\n") + "\r\n");
                body_.insert(body_.end(), f.data.begin(), f.data.end());
                add("\r\n");
            }
            add("--" + line + "--\r\n");
            type_ = "multipart/form-data; boundary=" + line;
        }
        file::ptr start(const char* url, bool any, abort_callback& abort) override {
            if (!fields_.empty() && body_.empty()) pack();
            SourceQuestion q;
            q.kind = SourceQuestion::Web;
            q.method = "POST";
            q.path = url;
            q.headers = headers_ + (type_.empty() ? "" : "Content-Type: " + type_ + "\r\n");
            q.body = body_;
            return new service_impl_t<Reply>(askWeb(q, any, abort));
        }

    public:
        void add_post_data(const char* name, const void* data, t_size size, const char* file, const char* type) override {
            const auto* bytes = static_cast<const uint8_t*>(data);
            fields_.push_back({name, file ? file : "", type ? type : "", Bytes(bytes, bytes + size)});
        }
        void set_post_data(const void* data, size_t size, const char* type) override {
            const auto* bytes = static_cast<const uint8_t*>(data);
            body_.assign(bytes, bytes + size);
            type_ = type ? type : "";
        }
    };

public:
    http_request::ptr create_request(const char* type) override {
        if (!pfc::stricmp_ascii(type, "GET")) return new service_impl_t<Request<http_request>>();
        if (!pfc::stricmp_ascii(type, "POST")) return new service_impl_t<Post>();
        throw pfc::exception_not_implemented();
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

class PlayersDecoder : public input_decoder {
    const std::string path_;
    std::optional<SourceAnswer> open_; // its number is what the player knows it by
    uint32_t subsong_ = 0;
    std::deque<Chunk> chunks_;
    bool ended_ = false;

    void close() {
        if (!open_) return;
        SourceQuestion q;
        q.kind = SourceQuestion::Close;
        q.source = open_->number;
        open_.reset();
        chunks_.clear();
        ended_ = false;
        Writer w;
        put(w, q);
        sendEvent(Msg::Question, w.data);
    }
    void need(uint32_t subsong, abort_callback& abort) {
        abort.check();
        if (open_ && subsong_ == subsong) return;
        close();
        SourceQuestion q;
        q.kind = SourceQuestion::Open;
        q.path = path_;
        q.subsong = subsong;
        open_ = ask(q, abort);
        subsong_ = subsong;
    }

public:
    explicit PlayersDecoder(std::string path) : path_(std::move(path)) {}
    ~PlayersDecoder() { close(); }
    t_uint32 get_subsong_count() override { return 1; }
    t_uint32 get_subsong(t_uint32) override { return 0; }
    void get_info(t_uint32 subsong, file_info& info, abort_callback& abort) override { need(subsong, abort); fill(info, open_->track); }
    t_filestats get_file_stats(abort_callback&) override { return filestats_invalid; }
    void initialize(t_uint32 subsong, unsigned, abort_callback& abort) override {
        const bool again = open_ && subsong_ == subsong && (ended_ || !chunks_.empty());
        need(subsong, abort);
        if (again) seek(0, abort);
    }
    bool run(audio_chunk& out, abort_callback& abort) override {
        need(subsong_, abort);
        if (chunks_.empty() && !ended_) {
            SourceQuestion q;
            q.kind = SourceQuestion::Read;
            q.source = open_->number;
            q.seconds = 0.5;
            for (auto& c : ask(q, abort).chunks) if (c.frames()) chunks_.push_back(std::move(c));
            ended_ = chunks_.empty();
        }
        if (chunks_.empty()) return false;
        const Chunk c = std::move(chunks_.front());
        chunks_.pop_front();
        const std::vector<audio_sample> samples(c.samples.begin(), c.samples.end());
        out.set_data(samples.data(), c.frames(), c.channels, c.rate, c.channelMask ? c.channelMask : audio_chunk::g_guess_channel_config(c.channels));
        return true;
    }
    void seek(double seconds, abort_callback& abort) override {
        need(subsong_, abort);
        if (!open_->canSeek) throw exception_io_object_not_seekable();
        SourceQuestion q;
        q.kind = SourceQuestion::Seek;
        q.source = open_->number;
        q.seconds = seconds;
        ask(q, abort);
        chunks_.clear();
        ended_ = false;
    }
    bool can_seek() override { return !open_ || open_->canSeek; }
    bool get_dynamic_info(file_info&, double&) override { return false; }
    bool get_dynamic_info_track(file_info&, double&) override { return false; }
    void on_idle(abort_callback&) override {}
};

// Some components open a track as a file before they decode it. For what is no file, such as the song of a server that another
// component knows, they get one without contents. InputManager takes it for none.
class Addresses : public filesystem {
public:
    bool get_canonical_path(const char* path, pfc::string_base& out) override {
        if (!is_our_path(path)) return false;
        out = path;
        return true;
    }
    bool is_our_path(const char* path) override {
        const char* end = strstr(path, "://");
        if (!end || end == path || !std::all_of(path, end, [](char c) { return pfc::char_is_ascii_alphanumeric(c) || strchr("+-.", c); })) return false;
        if (matchProtocol(path, "file") || matchProtocol(path, "unpack")) return false;
        for (auto other : filesystem::enumerate()) if (other.get_ptr() != this && other->is_our_path(path)) return false;
        return true;
    }
    bool get_display_path(const char* path, pfc::string_base& out) override { out = path; return true; }
    void open(file::ptr& out, const char* path, t_open_mode mode, abort_callback& abort) override {
        abort.check();
        if ((mode & open_mode_mask) != open_mode_read) throw exception_io_denied();
        out = new service_impl_t<RemoteFileImpl>(Elsewhere{path, ""});
    }
    void remove(const char*, abort_callback&) override { throw exception_io_denied(); }
    void move(const char*, const char*, abort_callback&) override { throw exception_io_denied(); }
    bool is_remote(const char*) override { return true; }
    void get_stats(const char*, t_filestats& stats, bool& writable, abort_callback& abort) override { abort.check(); stats = filestats_invalid; writable = false; }
    void create_directory(const char*, abort_callback&) override { throw exception_io_denied(); }
    void list_directory(const char*, directory_callback&, abort_callback&) override { throw exception_io_not_found(); }
    bool supports_content_types() override { return false; }
};
service_factory_single_t<Addresses> g_addresses;

bool onWeb(const char* path) { return !pfc::strcmp_partial(path, "http://") || !pfc::strcmp_partial(path, "https://"); }

} // namespace

void answered(SourceAnswer a) {
    {
        Lock lock;
        const auto at = g_waiting.find(a.number);
        if (at == g_waiting.end()) return; // it was given up
        at->second = std::move(a);
    }
    WakeAllConditionVariable(&g_news);
}
std::vector<uint8_t> playersCover(const metadb_handle_ptr& track, uint32_t which, abort_callback& abort) {
    abort.check();
    SourceQuestion q;
    q.kind = SourceQuestion::Cover;
    q.source = which;
    q.path = playerPath(track->get_path());
    q.subsong = track->get_subsong_index();
    auto found = ask(q, abort).picture;
    if (GetEnvironmentVariableA("LUVAR_TRACE_SERVICES", nullptr, 0)) fprintf(stderr, "cover %u of %s: %zu bytes\n", which, q.path.c_str(), found.size());
    return found;
}
input_decoder::ptr playersDecoder(const char* path) {
    pfc::string8 full;
    filesystem::g_get_canonical_path(path, full);
    return new service_impl_t<PlayersDecoder>(playerPath(full));
}

bool isStandIn(const file::ptr& f) {
    RemoteFile::ptr remote;
    return f.is_valid() && (remote &= f) && !onWeb(remote->where().where.c_str());
}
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
