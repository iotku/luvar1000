// Services of the player that components for Linux ask for, or that the SDK itself asks for on their behalf: many of them end
// the process if one is missing. What the player has and does not say here is plainly empty.
#include "host.h"

#include <SDK/app_close_blocker.h>
#include <SDK/autoplaylist.h>
#include <SDK/completion_notify.h>
#include <SDK/console_manager.h>
#include <SDK/contextmenu_manager.h>
#include <SDK/file_lock_manager.h>
#include <SDK/file_operation_callback.h>
#include <SDK/hasher_md5.h>
#include <SDK/library_callbacks.h>
#include <SDK/playback_stream_capture.h>
#include <SDK/powerManager.h>
#include <SDK/replaygain.h>
#include <SDK/search_tools.h>
#include <SDK/system_time_keeper.h>
#include <SDK/threadPool.h>
#include <SDK/timer.h>
#include <SDK/ui.h>

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

#include "core/query.h"

namespace {

// ---- Being told of an abort ----

// Those of the SDK tell by themselves. For others a thread waits, which exists only while somebody wants to know
class AbortNotes : public abort_notify_manager {
    struct Waiting { abort_callback* what; _abort_notify* who; };
    std::mutex mutex_;                  // for the next two. Not held while anything of them is called
    std::unordered_map<abort_callback*, _abort_extended*> able_;
    std::vector<Waiting> waiting_;
    std::mutex telling_;                // held while the thread does, so that remove_notify() returns once it is over
    std::thread::id teller_;
    int news_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    bool runs_ = false;

    void wake() { const uint64_t one = 1; if (write(news_, &one, sizeof one) < 0) {} }
    void watch() {
        teller_ = std::this_thread::get_id();
        for (;;) {
            std::vector<pollfd> all{{news_, POLLIN, 0}};
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto& w : waiting_) all.push_back({w.what->get_abort_event(), POLLIN, 0});
            }
            poll(all.data(), all.size(), -1);
            uint64_t count;
            if (read(news_, &count, sizeof count) < 0) {}
            for (;;) {
                std::lock_guard<std::mutex> telling(telling_);
                _abort_notify* due = nullptr;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    const auto at = std::find_if(waiting_.begin(), waiting_.end(), [](auto& w) { return w.what->is_aborting(); });
                    if (at != waiting_.end()) { due = at->who; waiting_.erase(at); }
                }
                if (!due) break;
                due->on_abort();
            }
        }
    }
    _abort_extended* find(abort_callback* a) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = able_.find(a);
        return at == able_.end() ? nullptr : at->second;
    }

public:
    void add_object(abort_callback* a, _abort_extended* e) noexcept override { std::lock_guard<std::mutex> lock(mutex_); able_[a] = e; }
    void remove_object(abort_callback* a) noexcept override { std::lock_guard<std::mutex> lock(mutex_); able_.erase(a); }
    void add_notify(abort_callback* a, _abort_notify* n) noexcept override {
        if (auto* e = find(a)) return e->add_notify(n);
        std::lock_guard<std::mutex> lock(mutex_);
        waiting_.push_back({a, n});
        if (!std::exchange(runs_, true)) std::thread([this] { beginThread(); watch(); }).detach();
        wake();
    }
    void remove_notify(abort_callback* a, _abort_notify* n) noexcept override {
        if (auto* e = find(a)) return e->remove_notify(n);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto at = std::find_if(waiting_.begin(), waiting_.end(), [&](auto& w) { return w.who == n; });
            if (at != waiting_.end()) { waiting_.erase(at); wake(); return; }
        }
        if (std::this_thread::get_id() != teller_) std::lock_guard<std::mutex> over(telling_);
    }
};
service_factory_single_t<AbortNotes> g_abortNotes;

// ---- Time and threads ----

class Timers : public fb2k::timerManager {
    struct Running : service_base {
        std::shared_ptr<void> timer;
    };

public:
    fb2k::objRef addTimer(double interval, completion_notify::ptr callback) override {
        const auto t = fb2k::service_new<Running>();
        t->timer = ::addTimer(interval, [callback] { callback->on_completion(0); });
        return t;
    }
};
service_factory_single_t<Timers> g_timers;

class Time : public system_time_keeper { // calls when a multiple of what they want to know exactly is over
    std::map<system_time_callback*, std::shared_ptr<void>> all_;

public:
    void register_callback(system_time_callback* c, t_filetimestamp resolution) override {
        resolution = std::max<t_filetimestamp>(resolution, filetimestamp_1second_increment);
        all_[c] = addTimer(1, [c, resolution, last = filetimestamp_from_system_timer() / resolution]() mutable {
            const t_filetimestamp now = filetimestamp_from_system_timer();
            if (std::exchange(last, now / resolution) != now / resolution) c->on_time_changed(now);
        });
        c->on_time_changed(filetimestamp_from_system_timer());
    }
    void unregister_callback(system_time_callback* c) override { all_.erase(c); }
};
service_factory_single_t<Time> g_time;

class Threads : public fb2k::cpuThreadPool {
    static void work(fb2k::threadEntry::ptr const& what) {
        beginThread();
        try { what->run(); } catch (std::exception const& e) { fprintf(stderr, "background work: %s\n", e.what()); }
    }

public:
    void runSingle(fb2k::threadEntry::ptr what) override { std::thread([what] { work(what); }).detach(); }
    void runMulti(fb2k::threadEntry::ptr what, size_t runs, bool blocking) override {
        std::vector<std::thread> all;
        for (size_t i = blocking ? 1 : 0; i < runs; ++i) all.emplace_back([what] { work(what); });
        if (blocking && runs) what->run(); // here, too
        for (auto& t : all) if (blocking) t.join(); else t.detach();
    }
    size_t numRunsSanity(size_t suggested) override { return std::clamp<size_t>(suggested, 1, std::max(1u, std::thread::hardware_concurrency())); }
};
service_factory_single_t<Threads> g_threads;

class Power : public fb2k::powerManager { // the player sees to it while it plays
public:
    fb2k::objRef makeTask(const char*, unsigned) override { return fb2k::service_new<service_base>(); }
    bool haveACPower() override { return true; }
};
service_factory_single_t<Power> g_power;

class ClosingTasks : public app_close_blocking_task_manager { // the player does not ask before it ends
public:
    void register_task(app_close_blocking_task*) override {}
    void unregister_task(app_close_blocking_task*) override {}
};
service_factory_single_t<ClosingTasks> g_closingTasks;

// ---- MD5 (RFC 1321) ----

class Md5 : public hasher_md5 {
    struct State { uint32_t sum[4]; uint8_t block[64]; uint64_t size; };
    static_assert(sizeof(State) <= sizeof(hasher_md5_state));

    static void add(State& s, const uint8_t* p) { // 64 bytes
        static const auto table = [] {
            std::array<uint32_t, 64> t;
            for (size_t i = 0; i < 64; ++i) t[i] = uint32_t(std::floor(std::fabs(std::sin(double(i + 1))) * 4294967296.0));
            return t;
        }();
        static constexpr int kTurns[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
        uint32_t word[16], a = s.sum[0], b = s.sum[1], c = s.sum[2], d = s.sum[3];
        memcpy(word, p, 64);
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t f, k;
            if (i < 16) { f = (b & c) | (~b & d); k = i; }
            else if (i < 32) { f = (d & b) | (~d & c); k = 5 * i + 1; }
            else if (i < 48) { f = b ^ c ^ d; k = 3 * i + 5; }
            else { f = c ^ (b | ~d); k = 7 * i; }
            f += a + table[i] + word[k % 16];
            a = d; d = c; c = b;
            b += std::rotl(f, kTurns[i / 16][i % 4]);
        }
        s.sum[0] += a; s.sum[1] += b; s.sum[2] += c; s.sum[3] += d;
    }
    static void add(State& s, const void* data, size_t bytes) {
        auto p = static_cast<const uint8_t*>(data);
        while (bytes) {
            const size_t used = s.size % 64, n = std::min(bytes, 64 - used);
            memcpy(s.block + used, p, n);
            s.size += n;
            p += n;
            bytes -= n;
            if (used + n == 64) add(s, s.block);
        }
    }

public:
    void initialize(hasher_md5_state& to) override {
        const State s = {{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}, {}, 0};
        memcpy(&to, &s, sizeof s);
    }
    void process(hasher_md5_state& to, const void* data, size_t bytes) override {
        State s;
        memcpy(&s, &to, sizeof s);
        add(s, data, bytes);
        memcpy(&to, &s, sizeof s);
    }
    hasher_md5_result get_result(const hasher_md5_state& of) override {
        State s;
        memcpy(&s, &of, sizeof s);
        const uint64_t bits = s.size * 8;
        static constexpr uint8_t kEnd[64] = {0x80};
        add(s, kEnd, 1 + (119 - s.size % 64) % 64);
        add(s, &bits, 8);
        hasher_md5_result r;
        memcpy(&r, s.sum, sizeof r);
        return r;
    }
};
service_factory_single_t<Md5> g_md5;

// ---- Files that several want ----

class Locks : public file_lock_manager_v2 {
    struct Hold;
    struct Path { std::vector<Hold*> held; int writersWait = 0; };
    static inline std::mutex mutex_; // for all of it. The locks may outlive a caller's interest in this object
    static inline std::condition_variable freed_;
    static inline std::map<std::string, Path> paths_;

    struct Hold : file_lock {
        std::string path;
        bool writes = false, over = false;
        file_lock_interrupt::ptr interrupt;
        ~Hold() { std::lock_guard<std::mutex> lock(mutex_); release(); }
        void release() { // locked
            if (std::exchange(over, true)) return;
            const auto at = paths_.find(path);
            if (at == paths_.end()) return;
            std::erase(at->second.held, this);
            if (at->second.held.empty() && !at->second.writersWait) paths_.erase(at);
            freed_.notify_all();
        }
        bool is_release_requested() override { std::lock_guard<std::mutex> lock(mutex_); const auto at = paths_.find(path); return !over && at != paths_.end() && at->second.writersWait; }
    };
    static service_ptr_t<Hold> get(const char* path, bool writes, file_lock_interrupt::ptr interrupt, abort_callback& abort) {
        const auto h = fb2k::service_new<Hold>();
        h->over = true; // it holds nothing yet
        h->path = path;
        h->writes = writes;
        h->interrupt = interrupt;
        std::unique_lock<std::mutex> lock(mutex_);
        struct Wait { Path& p; int n; ~Wait() { p.writersWait -= n; } } wait{paths_[h->path], writes};
        wait.p.writersWait += wait.n;
        for (;;) {
            abort.check();
            auto& held = wait.p.held;
            if (writes ? held.empty() : (!wait.p.writersWait && std::none_of(held.begin(), held.end(), [](auto* o) { return o->writes; }))) break;
            const auto willing = std::find_if(held.begin(), held.end(), [&](auto* o) { return writes && o->interrupt.is_valid(); });
            if (willing != held.end()) {
                service_ptr_t<Hold> o = *willing;
                const auto stop = o->interrupt;
                lock.unlock();
                try { stop->interrupt(abort); } catch (...) { lock.lock(); throw; }
                lock.lock();
                o->interrupt.release();
                o->release();
                continue;
            }
            freed_.wait_for(lock, std::chrono::milliseconds(50));
        }
        wait.p.held.push_back(h.get_ptr());
        h->over = false;
        return h;
    }

public:
    file_lock_ptr acquire(const char* path, t_mode mode, abort_callback& abort) override { return get(path, mode == mode_write, nullptr, abort); }
    fb2k::objRef acquire_read_v2(const char* path, file_lock_interrupt::ptr interrupt, abort_callback& abort) override { return get(path, false, interrupt, abort); }
};
service_factory_single_t<Locks> g_locks;

class FileOperations : public file_operation_callback_dynamic_manager { // the player does not say what it moves or deletes
public:
    void register_callback(file_operation_callback_dynamic*) override {}
    void unregister_callback(file_operation_callback_dynamic*) override {}
};
service_factory_single_t<FileOperations> g_fileOperations;

// ---- The library: the player's. Its folders are known here, and not its tracks ----

class Library : public library_manager_v6 {
    using Tracks = const pfc::list_base_const_t<metadb_handle_ptr>&;

    // Where in the library: after the name of the folder. Null if it is in none
    static const char* within(const std::string& path) {
        for (auto& f : playersLibrary()) {
            if (f.empty() || path.compare(0, f.size(), f)) continue;
            const char* rest = path.c_str() + f.size();
            if (f.back() == '/' || *rest == '/' || !*rest) return *rest == '/' ? rest + 1 : rest;
        }
        return nullptr;
    }

public:
    // Also says yes to a file there that the player leaves out of its library
    bool is_item_in_library(const metadb_handle_ptr& t) override { return within(playerPath(t->get_path())) != nullptr; }
    bool is_item_addable(const metadb_handle_ptr&) override { return false; }
    bool is_path_addable(const char*) override { return false; }
    bool get_relative_path(const metadb_handle_ptr& t, pfc::string_base& out) override {
        const std::string path = playerPath(t->get_path());
        const char* const rest = within(path);
        if (rest) out = rest;
        return rest;
    }
    void enum_items(enum_callback&) override {}
    void add_items(Tracks) override {}
    void remove_items(Tracks) override {}
    void add_items_async(Tracks) override {}
    void on_files_deleted_sorted(const pfc::list_base_const_t<const char*>&) override {}
    void get_all_items(pfc::list_base_t<metadb_handle_ptr>& out) override { out.remove_all(); }
    bool is_library_enabled() override { return !playersLibrary().empty(); }
    void show_preferences() override { ui_control::get()->show_preferences(preferences_page::guid_media_library); }
    void rescan() override {}
    void check_dead_entries(const pfc::list_base_t<metadb_handle_ptr>&) override {}
    bool is_rescan_running() override { return false; }
    void rescan_async(fb2k::hwnd_t, completion_notify_ptr n) override { completion_notify::g_signal_completion_async(n, 0); }
    void check_dead_entries_async(Tracks, fb2k::hwnd_t, completion_notify_ptr n) override { completion_notify::g_signal_completion_async(n, 0); }
    bool get_new_file_pattern_tracks(pfc::string_base&, pfc::string_base&) override { return false; }
    bool get_new_file_pattern_images(pfc::string_base&, pfc::string_base&) override { return false; }
    void register_callback(library_callback_dynamic*) override {}
    void unregister_callback(library_callback_dynamic*) override {}
    void register_callback_v2(library_callback_v2_dynamic*) override {}
    void unregister_callback_v2(library_callback_v2_dynamic*) override {}
    bool is_initialized() override { return true; }
    size_t library_status(const GUID&, size_t, void*, size_t) override { return 0; }
    void set_callback_merit(library_callback_v2_dynamic*, fb2k::callback_merit_t) override {}
};
service_factory_single_t<Library> g_library;

// Searches, as the player does them
class Search : public search_filter_v4 {
    const lv::core::Query query_;

    static std::vector<lv::core::Track> describeAll(metadb_handle_list_cref tracks, abort_callback& abort) {
        std::vector<lv::core::Track> out;
        for (size_t i = 0; i < tracks.get_count(); ++i) {
            abort.check();
            const auto info = tracks[i]->get_info_ref();
            out.push_back(describeTrack(tracks[i]->get_location(), info.is_valid() ? &info->info() : nullptr, info.is_valid() ? info->stats() : filestats_invalid));
        }
        return out;
    }

public:
    explicit Search(const char* text) : query_(text) {}
    bool test_locked(const metadb_handle_ptr& t, const file_info* info) override { return query_.matches(describeTrack(t->get_location(), info, filestats_invalid), time(nullptr)); }
    void test_multi(metadb_handle_list_cref tracks, bool* out) override { test_multi_ex(tracks, out, fb2k::noAbort); }
    bool get_sort_pattern(titleformat_object::ptr&, int&) override { return false; } // search_v4() sorts
    void test_multi_ex(metadb_handle_list_cref tracks, bool* out, abort_callback& abort) override {
        const auto all = describeAll(tracks, abort);
        for (size_t i = 0; i < all.size(); ++i) out[i] = query_.matches(all[i], time(nullptr));
    }
    bool is_sort_explicit() override { return query_.sorted(); }
    void test_v4(metadb_handle_list_cref tracks, metadb_io_callback_v2_data*, bool* out, abort_callback& abort) override { test_multi_ex(tracks, out, abort); }
    fb2k::arrayRef search_v4(metadb_handle_list_cref tracks, uint32_t, metadb_io_callback_v2_data*, abort_callback& abort) override {
        std::vector<fb2k::objRef> found;
        for (const size_t i : query_.select(describeAll(tracks, abort), time(nullptr))) found.push_back(tracks[i]);
        return fb2k::array::arrayWithObjects(found.data(), found.size());
    }
};
class Searches : public search_filter_manager_v2 {
public:
    search_filter::ptr create(const char* text) override { return create_ex(text, nullptr, 0); }
    void get_manual(pfc::string_base& out) override { out = "See the help of the player for its search."; }
    search_filter_v2::ptr create_ex(const char* text, completion_notify::ptr, t_uint32) override {
        try { return fb2k::service_new<Search>(text); } catch (lv::core::QueryError const& e) { throw exception_io_data(e.what()); }
    }
    void show_manual() override {}
};
service_factory_single_t<Searches> g_searches;

class Autoplaylists : public autoplaylist_manager_v2 { // are the player's own
    [[noreturn]] static void refuse() { throw exception_io_data("components cannot make autoplaylists here"); }

public:
    void add_client(autoplaylist_client_ptr, t_size, t_uint32) override { refuse(); }
    bool is_client_present(t_size) override { return false; }
    autoplaylist_client_ptr query_client(t_size) override { refuse(); }
    void remove_client(t_size) override {}
    void add_client_simple(const char*, const char*, t_size, t_uint32) override { refuse(); }
    t_uint32 get_client_flags(t_size) override { return 0; }
    void set_client_flags(t_size, t_uint32) override {}
    t_uint32 get_client_flags(autoplaylist_client::ptr) override { return 0; }
    void set_client_flags(autoplaylist_client::ptr, t_uint32) override {}
};
service_factory_single_t<Autoplaylists> g_autoplaylists;

// ---- Sound ----

class Loudness : public replaygain_manager_v2 { // the player applies its own, whatever is set here. This lasts as long as the process
    t_replaygain_config now_;
    std::vector<replaygain_core_settings_notify*> all_;

public:
    void get_core_settings(t_replaygain_config& out) override { out = now_; }
    fb2k::hwnd_t configure_embedded(const t_replaygain_config&, fb2k::hwnd_t, unsigned, bool) override { return nullptr; }
    void configure_embedded_retrieve(fb2k::hwnd_t, t_replaygain_config&) override {}
    bool configure_popup(t_replaygain_config&, fb2k::hwnd_t, const char*) override { return false; }
    void set_core_settings(const t_replaygain_config& c) override {
        now_ = c;
        for (auto* n : std::vector(all_)) if (std::find(all_.begin(), all_.end(), n) != all_.end()) n->on_changed(c);
    }
    void configure_embedded_set(fb2k::hwnd_t, t_replaygain_config const&) override {}
    void get_core_defaults(t_replaygain_config& out) override { out = {}; }
    void add_notify(replaygain_core_settings_notify* n) override { all_.push_back(n); }
    void remove_notify(replaygain_core_settings_notify* n) override { std::erase(all_, n); }
};
service_factory_single_t<Loudness> g_loudness;

class Capture : public playback_stream_capture_v2 { // the sound is in the player. visualisation_manager has what is needed to show it
public:
    void add_callback(playback_stream_capture_callback*) override {}
    void remove_callback(playback_stream_capture_callback*) override {}
    void add_callback_v2(playback_stream_capture_callback*, double) override {}
};
service_factory_single_t<Capture> g_capture;

// ---- The player's window ----

class NoWindow : public ui_control_v2 { // it is another program's, so there is little to do
public:
    bool is_visible() override { return true; }
    void activate() override {}
    void hide() override {}
    void show_preferences(const GUID& page) override {
        lv::bridge::PlayerCommand c;
        c.kind = lv::bridge::PlayerCommand::Preferences;
        for (auto& part : placeOfPage(page)) c.name += (c.name.empty() ? "" : "\n") + part;
        if (!c.name.empty()) tellPlayer(c);
    }
    bool override_status_text_create(service_ptr_t<ui_status_text_override>&) override { return false; }
    void register_status_host(fb2k::hwnd_t, ui_status_host::ptr) override {}
    void unregister_status_host(fb2k::hwnd_t) override {}
};
service_factory_single_t<NoWindow> g_control;

class Shortcuts : public keyboard_shortcut_manager_v2 { // the player goes through its own before
public:
    bool process_keydown(shortcut_type, metadb_handle_list_cref, unsigned) override { return false; }
    bool process_keydown_ex(shortcut_type, metadb_handle_list_cref, unsigned, const GUID&) override { return false; }
    bool get_key_description_for_action(const GUID&, const GUID&, pfc::string_base&, shortcut_type, bool) override { return false; }
    bool process_keydown_simple(t_uint32) override { return false; }
};
service_factory_single_t<Shortcuts> g_shortcuts;

lv::bridge::Colours g_colours; // main thread only
std::vector<ui_config_callback*> g_colourful;
class Looks : public ui_config_manager_v2 {
public:
    void add_callback(ui_config_callback* c) override { g_colourful.push_back(c); }
    void remove_callback(ui_config_callback* c) override { std::erase(g_colourful, c); }
    bool query_color(const GUID& what, t_ui_color& out) override {
        if (what == ui_color_darkmode) { out = g_colours.dark ? 0 : 0xFFFFFF; return true; }
        // The numbers that Windows has for them, as the player tells them
        static const std::pair<const GUID*, uint32_t> kNumbers[] = {{&ui_color_text, 8}, {&ui_color_background, 5}, {&ui_color_highlight, 26}, {&ui_color_selection, 13}};
        for (auto& [id, number] : kNumbers)
            for (auto& [which, colour] : g_colours.system)
                if (*id == what && which == number) { out = (colour & 0xFF00) | (colour >> 16 & 0xFF) | (colour & 0xFF) << 16; return true; }
        return false;
    }
    t_ui_font query_font(const GUID&) override { return {}; }
    void notify_system_theme_changed() override {}
};
service_factory_single_t<Looks> g_looks;

class ConsoleLines : public fb2k::console_manager { // they go to stderr, which the player keeps
public:
    void clearBacklog() override {}
    fb2k::arrayRef getLines() override { return fb2k::array::empty(); }
    fb2k::arrayRef getLinesTimestamped() override { return fb2k::array::empty(); }
    void addNotify(fb2k::console_notify*) override {}
    void removeNotify(fb2k::console_notify*) override {}
    void saveBacklog() override {}
    bool isVerbose() override { return false; }
};
service_factory_single_t<ConsoleLines> g_consoleLines;

} // namespace

void useColours(const lv::bridge::Colours& colours) {
    if (g_colours == colours) return;
    g_colours = colours;
    for (auto* c : std::vector(g_colourful)) if (std::find(g_colourful.begin(), g_colourful.end(), c) != g_colourful.end()) c->ui_colors_changed();
}
