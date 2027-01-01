#include "player.h"
#include <SDK/configStore.h>
#include <SDK/console_manager.h>
#include <SDK/coreversion.h>
#include <SDK/main_thread_callback.h>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

namespace stand_in {
std::atomic<int> failures = 0;
answering& server = *new answering;
std::map<std::string, std::string> settings;
std::string printed, profile;
std::vector<std::string> missing;
std::string copied;
std::vector<dialog> dialogs;
std::vector<GUID> shown;
std::vector<std::string> messages;

namespace {
std::mutex g_mutex; // for all of these
std::condition_variable g_more;
std::deque<main_thread_callback::ptr> g_calls;
std::thread::id g_main;

class calls : public main_thread_callback_manager {
    void add_callback(main_thread_callback::ptr what) override {
        std::lock_guard lock(g_mutex);
        g_calls.push_back(what);
        g_more.notify_all();
    }
};

class store : public fb2k::configStore {
    bool get(const std::string& name, std::string& out) {
        std::lock_guard lock(g_mutex);
        const auto at = settings.find(name);
        if (at == settings.end()) return false;
        out = at->second;
        return true;
    }
    void put(const std::string& name, const std::string& value) {
        std::lock_guard lock(g_mutex);
        settings[name] = value;
    }
    void drop(const std::string& name) {
        std::lock_guard lock(g_mutex);
        settings.erase(name);
    }
    fb2k::objRef acquireTransactionScope() override { return {}; }
    void commitBlocking() override {}
    int64_t getConfigInt(const char* name, int64_t other) override { std::string v; return get(std::string("i") + name, v) ? std::atoll(v.c_str()) : other; }
    void setConfigInt(const char* name, int64_t v) override { put(std::string("i") + name, std::to_string(v)); }
    void deleteConfigInt(const char* name) override { drop(std::string("i") + name); }
    fb2k::stringRef getConfigString(const char* name, fb2k::stringRef other) override { std::string v; return get(std::string("s") + name, v) ? fb2k::makeString(v.c_str()) : other; }
    void setConfigString(const char* name, const char* v) override { put(std::string("s") + name, v); }
    void deleteConfigString(const char* name) override { drop(std::string("s") + name); }
    fb2k::memBlockRef getConfigBlob(const char*, fb2k::memBlockRef other) override { return other; }
    void setConfigBlob(const char*, const void*, size_t) override {}
    void setConfigBlob(const char*, fb2k::memBlockRef) override {}
    void deleteConfigBlob(const char*) override {}
    double getConfigFloat(const char*, double other) override { return other; }
    void setConfigFloat(const char*, double) override {}
    void deleteConfigFloat(const char*) override {}
    void addNotify(const char*, fb2k::configStoreNotify*) override {}
    void removeNotify(const char*, fb2k::configStoreNotify*) override {}
    fb2k::arrayRef listDomainValues(const char*, bool) override { return fb2k::array::empty(); }
    void callNotify(const char*) override {}
};

class console_text : public console_receiver {
    void print(const char* text, t_size size) override {
        std::lock_guard lock(g_mutex);
        printed += std::string(text, strnlen(text, size)) + "\n";
    }
};

class version : public core_version_info {
    const char* get_version_string() override { return "stand-in 1"; }
};

void wait(int milliseconds, abort_callback& abort) {
    if (milliseconds > 0 && pfc::event::g_wait_for(abort.get_abort_event(), milliseconds / 1000.0)) throw exception_aborted();
    abort.check();
}

class stream : public service_multi_inherit<file_readonly, http_reply> {
public:
    explicit stream(reply what) : what_(std::move(what)) {}
    t_size read(void* to, t_size size, abort_callback& abort) override {
        wait(what_.part_wait_ms, abort);
        const size_t n = std::min({size, what_.part, what_.body.size() - at_});
        std::memcpy(to, what_.body.data() + at_, n);
        at_ += n;
        return n;
    }
    t_filesize get_size(abort_callback&) override { return what_.body.size(); }
    t_filesize get_position(abort_callback&) override { return at_; }
    void seek(t_filesize, abort_callback&) override { throw exception_io_object_not_seekable(); }
    bool can_seek() override { return false; }
    bool get_content_type(pfc::string_base& out) override { out = what_.type.c_str(); return true; }
    void reopen(abort_callback&) override { at_ = 0; }
    bool is_remote() override { return true; }
    void get_status(pfc::string_base& out) override { out = (std::to_string(what_.status) + " Something").c_str(); }
    bool get_http_header(const char*, pfc::string_base&) override { return false; }
    bool get_http_header_multi(const char*, pfc::string_base&) override { return false; }

private:
    const reply what_;
    size_t at_ = 0;
};

class request : public http_request_post_v2 {
public:
    explicit request(const char* method) { what_.method = method; }
    void add_header(const char* line) override { what_.headers.push_back(line); }
    file::ptr run(const char* url, abort_callback& abort) override {
        const auto out = get(url, abort);
        if (out.status == 404) throw exception_io_not_found();
        if (out.status / 100 != 2) throw exception_io_data();
        return fb2k::service_new<stream>(out);
    }
    file::ptr run_ex(const char* url, abort_callback& abort) override { return fb2k::service_new<stream>(get(url, abort)); }
    void add_post_data(const char*, const void*, t_size, const char*, const char*) override {}
    void set_post_data(const void* data, size_t size, const char* type) override {
        what_.body.assign(static_cast<const char*>(data), size);
        what_.content_type = type;
    }

private:
    reply get(const char* url, abort_callback& abort) {
        what_.url = url;
        auto out = server(what_);
        wait(out.wait_ms, abort);
        if (out.fail) out.fail();
        return out;
    }
    asked what_;
};
class client : public http_client {
    http_request::ptr create_request(const char* type) override { return fb2k::service_new<request>(type); }
};

class windows : public luvar::player_windows {
    void show_dialog(const char* title, std::function<luvar::page_instance::ptr(luvar::window_host::ptr)> open) override {
        dialogs.push_back({title, open(fb2k::service_new<window>())});
    }
    void show(const GUID& which) override { shown.push_back(which); }
};

class clipboard : public luvar::player_clipboard {
    void set_text(const char* text) override { copied = text; }
};

class popups : public popup_message_v3 {
    void show_query(query_t const& what) override { messages.push_back(what.msg); }
    uint32_t show_query_modal(query_t const&) override { return 0; }
};
class popups_old : public popup_message {
    void show_ex(const char* text, size_t size, const char*, size_t, t_icon) override { messages.emplace_back(text, strnlen(text, size)); }
};

service_factory_single_t<popups> g_popups;
service_factory_single_t<popups_old> g_popups_old;
service_factory_single_t<calls> g_calls_service;
service_factory_single_t<store> g_store;
service_factory_single_t<console_text> g_console;
service_factory_single_t<version> g_version;
service_factory_single_t<client> g_client;
service_factory_single_t<windows> g_windows;
service_factory_single_t<clipboard> g_clipboard;

struct bucket { GUID id; std::vector<service_factory_base*> all; };
class player : public foobar2000_api {
public:
    std::deque<bucket> buckets;
    std::mutex mutex;

    service_class_ref service_enum_find_class(const GUID& id) override {
        std::lock_guard lock(mutex);
        for (auto& b : buckets)
            if (b.id == id) return &b;
        const std::string name = pfc::print_guid(id).get_ptr();
        if (std::find(missing.begin(), missing.end(), name) == missing.end()) missing.push_back(name);
        return nullptr;
    }
    bool service_enum_create(service_ptr_t<service_base>& out, service_class_ref in, t_size index) override {
        service_factory_base* from;
        {
            std::lock_guard lock(mutex);
            auto* b = static_cast<bucket*>(const_cast<void*>(in));
            if (!b || index >= b->all.size()) return false;
            from = b->all[index];
        }
        from->instance_create(out);
        return out.is_valid();
    }
    t_size service_enum_get_count(service_class_ref in) override {
        std::lock_guard lock(mutex);
        return in ? static_cast<bucket*>(const_cast<void*>(in))->all.size() : 0;
    }
    fb2k::hwnd_t get_main_window() override { return nullptr; }
    bool assert_main_thread() override { return is_main_thread(); }
    bool is_main_thread() override { return std::this_thread::get_id() == g_main; }
    bool is_shutting_down() override { return false; }
    const char* get_profile_path() override { return profile_url.c_str(); }
    bool is_initializing() override { return false; }
    bool is_portable_mode_enabled() override { return false; }
    bool is_quiet_mode_enabled() override { return false; }
    std::string profile_url;
};
player& g_player = *new player; // threads of the component may outlive main()

class looker final : public luvar::control_sink {
public:
    std::vector<shown_control> all;
    void add(const luvar::control& c) override {
        shown_control out{c.kind, c.flags, c.id, c.label, c.value, {}, {}, {}};
        for (size_t i = 0; i < c.option_count; ++i) out.options.push_back(c.options[i]);
        for (size_t i = 0; i < c.row_count * c.option_count; ++i) out.cells.push_back(c.cells[i]);
        for (size_t i = 0; c.checked_rows && i < c.row_count; ++i) out.checks.push_back(c.checked_rows[i]);
        all.push_back(std::move(out));
    }
};
} // namespace

foobar2000_api* api() { return &g_player; }

void add_services(service_factory_base* list) {
    std::lock_guard lock(g_player.mutex);
    for (auto* f = list; f; f = f->__internal__next) {
        auto at = std::find_if(g_player.buckets.begin(), g_player.buckets.end(), [&](auto& b) { return b.id == f->get_class_guid(); });
        if (at == g_player.buckets.end()) at = g_player.buckets.insert(at, {f->get_class_guid(), {}});
        at->all.push_back(f);
    }
}

#ifdef __SANITIZE_THREAD__
// The tests end with _Exit(), which would hide what it found. The SDK's abort_callback_impl has a plain bool for its state
#define FOR_THE_SANITIZER extern "C" __attribute__((visibility("default"))) // hidden, it would not find them
FOR_THE_SANITIZER void __tsan_on_report(void*) { ++failures; }
FOR_THE_SANITIZER const char* __tsan_default_suppressions() { return "race:foobar2000_io::abort_callback_impl\n"; }
#endif

extern "C" foobar2000_client* foobar2000_get_interface(foobar2000_api*, void*);
void start() {
    g_main = std::this_thread::get_id();
    char folder[] = "/tmp/navidrome-test-XXXXXX";
    profile = mkdtemp(folder);
    g_player.profile_url = "file://" + profile;
    auto* self = foobar2000_get_interface(&g_player, nullptr);
    add_services(self->get_service_list());
    self->services_init(true);
}

static bool call_one(int milliseconds) {
    main_thread_callback::ptr what;
    {
        std::unique_lock lock(g_mutex);
        if (!g_more.wait_for(lock, std::chrono::milliseconds(milliseconds), [] { return !g_calls.empty(); })) return false;
        what = g_calls.front();
        g_calls.pop_front();
    }
    what->callback_run();
    return true;
}
void run(const std::function<bool()>& until) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!until()) {
        if (std::chrono::steady_clock::now() > end) {
            std::fprintf(stderr, "nothing came for 10 seconds\n");
            ++failures;
            return;
        }
        call_one(20);
    }
}
void stop_calls() {
    while (call_one(300)) {}
}
void stop() {
    dialogs.clear();
    stop_calls();
    if (!profile.empty()) std::filesystem::remove_all(profile);
}

std::vector<shown_control> look(luvar::page_instance& page) {
    looker sink;
    page.describe(sink);
    return sink.all;
}
const shown_control& find(const std::vector<shown_control>& all, const std::string& id) {
    for (const auto& c : all)
        if (c.id == id) return c;
    std::fprintf(stderr, "there is no control \"%s\"\n", id.c_str());
    ++failures;
    static const shown_control none{};
    return none;
}
} // namespace stand_in
