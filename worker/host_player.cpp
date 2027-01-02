// Stand-ins for the parts of the player that decoders consult while opening a file:
// the output settings, the track database, tag reading, messages and MD5.
//
// The database knows of tracks only what components tell it. It has no tags of files to
// offer, so decoders fall back to reading them.

#include "host.h"

#include <SDK/foobar2000.h>
#include <SDK/console.h>
#include <SDK/coreversion.h>
#include <SDK/metadb.h>
#include <SDK/metadb_callbacks.h>
#include <SDK/completion_notify.h>
#include <SDK/file_info_filter.h>
#include <SDK/metadb_index.h>
#include <SDK/metadb_handle.h>
#include <SDK/output.h>
#include <SDK/playable_location.h>
#include <SDK/metadb_info_container_impl.h>
#include <SDK/tag_processor.h>
#include <SDK/threaded_process.h>

#include "../src/tags/tags.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

class OutputManager : public output_manager_v2 {
public:
    output::ptr instantiateCoreDefault(double) override { throw pfc::exception_not_implemented(); }
    void getCoreConfig(void* out, size_t size) override {
        auto config = outputCoreConfig_t::defaults();
        config.m_bitDepth = 32;
        memset(out, 0, size);
        memcpy(out, &config, std::min(size, sizeof config));
    }
    void setCoreConfig(const void*, size_t, bool) override {}
    void setCoreConfigDevice(const GUID&, const GUID&) override {}
    void listDevices(output_device_list_callback&) override {}
    void addCallback(output_config_change_callback*) override {} // the settings never change
    void removeCallback(output_config_change_callback*) override {}
};

using Hook = titleformat_hook;
using Script = service_ptr_t<titleformat_object>;
using Filter = titleformat_text_filter;
using Info = metadb_info_container::ptr;

class Track final : public metadb_handle {
    const playable_location_impl location_;
    static std::mutex mutex_; // of all, as there may be a hundred thousand
    Info info_;
    std::atomic<int> refs_{1};

public:
    explicit Track(const playable_location& l) : location_(l) {}
    bool service_query(service_ptr_t<service_base>& out, const GUID& guid) override { return handle_service_query(out, guid, this); }
    int service_add_ref() throw() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
    bool try_add_ref() noexcept {
        int n = refs_.load(std::memory_order_relaxed);
        while (n > 0) if (refs_.compare_exchange_weak(n, n + 1, std::memory_order_acq_rel, std::memory_order_relaxed)) return true;
        return false;
    }
    int service_release() throw() override;
    void learn(const Info& info) { std::lock_guard<std::mutex> lock(mutex_); info_ = info; }
    const playable_location& get_location() const override { return location_; }
    void metadb_lock() override {}
    void metadb_unlock() override {}
    t_filestats get_filestats() const override { const Info i = get_info_ref(); return i.is_valid() ? i->stats() : filestats_invalid; }
    bool is_info_loaded() const override { return get_info_ref().is_valid(); }
    bool is_info_loaded_async() const override { return is_info_loaded(); }
    bool get_info(file_info& out) const override { const Info i = get_info_ref(); if (i.is_valid()) out = i->info(); return i.is_valid(); }
    bool get_info_locked(const file_info*&) const override { return false; }
    bool get_info_async(file_info& out) const override { return get_info(out); }
    bool get_info_async_locked(const file_info*&) const override { return false; }
    bool get_browse_info(file_info& out, t_filetimestamp& time) const override { time = filetimestamp_invalid; return get_info(out); }
    bool get_browse_info_locked(const file_info*&, t_filetimestamp&) const override { return false; }
    bool get_info_ref(Info& out) const override { out = get_info_ref(); return out.is_valid(); }
    bool get_async_info_ref(Info& out) const override { return get_info_ref(out); }
    void get_browse_info_ref(Info& info, Info& browse) const override { info = get_info_ref(); browse.release(); }
    Info get_info_ref() const override { std::lock_guard<std::mutex> lock(mutex_); return info_; }
    Info get_async_info_ref() const override { return get_info_ref(); }
    bool format_title(Hook* hook, pfc::string_base& out, const Script& script, Filter* filter) override {
        const Info i = get_info_ref();
        formatTitle(out, location_, i.is_valid() ? &i->info() : nullptr, i.is_valid() ? i->stats() : filestats_invalid, script, hook, filter);
        return i.is_valid();
    }
    bool format_title_nonlocking(Hook* hook, pfc::string_base& out, const Script& script, Filter* filter) override { return format_title(hook, out, script, filter); }
    void format_title_from_external_info(const file_info& info, Hook* hook, pfc::string_base& out, const Script& script, Filter* filter) override { formatTitle(out, location_, &info, get_filestats(), script, hook, filter); }
    void format_title_from_external_info_nonlocking(const file_info& info, Hook* hook, pfc::string_base& out, const Script& script, Filter* filter) override { format_title_from_external_info(info, hook, out, script, filter); }
};

std::mutex Track::mutex_;

// Weak index of live Track handles so unused tracks are freed instead of leaking for the process's lifetime.
// Those that something was said of last are held, as components give a hint and ask for it later, without a handle in between.
struct TrackTable {
    struct Before {
        using is_transparent = void;
        static const playable_location& of(const playable_location& l) { return l; }
        static const playable_location& of(const Track* t) { return t->get_location(); }
        template <class A, class B> bool operator()(const A& a, const B& b) const {
            const int c = strcmp(of(a).get_path(), of(b).get_path());
            return c ? c < 0 : of(a).get_subsong() < of(b).get_subsong();
        }
    };
    std::mutex mutex;
    std::set<Track*, Before> tracks;
    std::array<metadb_handle_ptr, 1000> noted;
    size_t nextNoted = 0;

    void hold(metadb_handle_ptr track) { // what goes for it ends outside the lock, as that asks for it, too
        std::lock_guard<std::mutex> lock(mutex);
        std::swap(noted[nextNoted++ % noted.size()], track);
    }
    static TrackTable& get() { static auto* t = new TrackTable; return *t; } // outlives any handle released at exit
    void forget(Track* t) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto at = tracks.find(t->get_location());
        if (at != tracks.end() && *at == t) tracks.erase(at);
    }
    void acquire(metadb_handle_ptr& out, const playable_location& l) {
        Track* chosen = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto at = tracks.find(l);
            if (at != tracks.end() && (*at)->try_add_ref()) {
                chosen = *at;
            } else {
                if (at != tracks.end()) tracks.erase(at); // dying Track's service_release() is waiting on mutex
                chosen = new Track(l);
                tracks.insert(chosen);
            }
        }
        out.attach(chosen); // outside the lock, as replacing an existing out may release a Track
    }
};

int Track::service_release() throw() {
    const int ret = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (ret == 0) {
        TrackTable::get().forget(this);
        delete this;
    }
    return ret;
}

class Database : public metadb_v2 {
    void database_lock() override {}
    void database_unlock() override {}

public:
    // Components compare handles by address, so a location always gets the same one while it is alive.
    void handle_create(metadb_handle_ptr& out, const playable_location& l) override { TrackTable::get().acquire(out, l); }

    // Version 2
    static rec_t record(const metadb_handle_ptr& t) { rec_t r; r.info = t->get_info_ref(); return r; }
    rec_t query(playable_location const& l) override { metadb_handle_ptr t; handle_create(t, l); return record(t); }
    void queryMulti(metadb_handle_list_cref tracks, queryMultiCallback_t& to) override { for (size_t i = 0; i < tracks.get_count(); ++i) to.onInfo(i, record(tracks[i])); }
    void queryMultiParallel(metadb_handle_list_cref tracks, queryMultiParallelCallback_t& to) override { // nothing here takes long enough for several threads
        void* const context = to.initThreadContext();
        for (size_t i = 0; i < tracks.get_count(); ++i) to.onInfo(i, record(tracks[i]), context);
        to.clearThreadContext(context);
    }
    void formatTitle_v2(const metadb_handle_ptr& t, const rec_t& r, Hook* hook, pfc::string_base& out, const Script& script, Filter* filter) override {
        formatTitle(out, t->get_location(), r.info.is_valid() ? &r.info->info() : nullptr, r.info.is_valid() ? r.info->stats() : filestats_invalid, script, hook, filter);
    }
};

std::vector<metadb_io_callback_dynamic*> g_ofTags; // who wants to know of tags that change
std::vector<metadb_io_callback_v2_dynamic*> g_ofTags2;
void tellOfTags(const std::set<metadb_handle_ptr>& sorted) { // by address, as listeners expect it. The SDK's own sorting brings in parts that clash with pfc's
    if (sorted.empty()) return;
    metadb_handle_list changed;
    for (auto& t : sorted) changed.add_item(t);
    struct Records : metadb_io_callback_v2_data {
        metadb_handle_list_cref all;
        explicit Records(metadb_handle_list_cref a) : all(a) {}
        metadb_v2_rec_t get(size_t i) override { return Database::record(all[i]); }
    } records(changed);
    const auto safely = [](auto f) { try { f(); } catch (std::exception const& e) { fprintf(stderr, "listener for tags: %s\n", e.what()); } };
    for (auto c : metadb_io_callback::enumerate()) {
        metadb_io_callback_v2::ptr v2;
        safely([&] { if (v2 &= c) v2->on_changed_sorted_v2(changed, records, false); else c->on_changed_sorted(changed, false); });
    }
    const auto each = [&](auto& list, auto f) {
        const auto all = list; // they may come and go meanwhile
        for (auto* c : all) if (std::find(list.begin(), list.end(), c) != list.end()) safely([&] { f(*c); });
    };
    each(g_ofTags, [&](auto& c) { c.on_changed_sorted(changed, false); });
    each(g_ofTags2, [&](auto& c) { c.on_changed_sorted_v2(changed, records, false); });
}

bool differs(const file_info& a, const file_info& b) { return !file_info::g_is_meta_equal(a, b) || a.get_replaygain() != b.get_replaygain(); }

// What components say of tracks, mostly of those that only they can read
class Hints : public metadb_hint_list_v4 {
    std::set<metadb_handle_ptr> changed_;
    static Info keep(const file_info& info, const t_filestats& stats) {
        auto c = fb2k::service_new<metadb_info_container_const_impl>();
        c->m_info = info;
        c->m_stats = t_filestats2::from_legacy(stats);
        return c;
    }

public:
    void add_hint(metadb_handle_ptr const& t, const file_info& info, const t_filestats& stats, bool) override { add_hint_v3(t, keep(info, stats), true); }
    void add_hint_reader(const char* path, service_ptr_t<input_info_reader> const& reader, abort_callback& abort) override {
        for (t_uint32 i = 0, n = reader->get_subsong_count(); i < n; ++i) {
            const t_uint32 subsong = reader->get_subsong(i);
            file_info_impl info;
            reader->get_info(subsong, info, abort);
            add_hint(metadb::get()->handle_create(path, subsong), info, reader->get_file_stats(abort), true);
        }
    }
    void on_done() override {
        if (!kTellsAll || changed_.empty()) return;
        fb2k::inMainThread([all = std::exchange(changed_, {})] { tellOfTags(all); });
    }
    void add_hint_browse(metadb_handle_ptr const&, const file_info&, t_filetimestamp) override {}
    void add_hint_v3(metadb_handle_ptr const& t, Info info, bool) override {
        if (t.is_empty()) return;
        if (kTellsAll) if (const Info before = t->get_info_ref(); before.is_empty() || differs(before->info(), info->info())) changed_.insert(t);
        static_cast<Track*>(t.get_ptr())->learn(info); // all are ours
        TrackTable::get().hold(t);
    }
    void add_hint_browse_v3(metadb_handle_ptr const&, Info) override {}
    void add_hint_forced(metadb_handle_ptr const& t, const file_info& info, const t_filestats& stats, bool fresh) override { add_hint(t, info, stats, fresh); }
    void add_hint_forced_v3(metadb_handle_ptr const& t, Info info, bool fresh) override { add_hint_v3(t, info, fresh); }
    void add_hint_forced_reader(const char* path, service_ptr_t<input_info_reader> const& reader, abort_callback& abort) override { add_hint_reader(path, reader, abort); }
    void before_edit(const char*, service_ptr_t<input_info_reader>, abort_callback&) override {}
    void after_edit(const char* path, service_ptr_t<input_info_reader> reader, abort_callback& abort) override { add_hint_reader(path, reader, abort); }
};

class DatabaseAccess : public metadb_io_v5 {
    using Tracks = metadb_handle_list_cref;
    using Notify = completion_notify_ptr;
    using Stats = pfc::list_base_const_t<t_filestats>;
    static void fail(Notify n) { if (n.is_valid()) n->on_completion_async(load_info_errors); } // reading files is the player's

public:
    bool is_busy() override { return false; }
    bool is_updating_disabled() override { return false; }
    bool is_file_updating_blocked() override { return false; }
    void highlight_running_process() override {}
    t_load_info_state load_info_multi(Tracks, t_load_info_type, fb2k::hwnd_t, bool) override { return load_info_errors; }
    t_update_info_state update_info_multi(Tracks t, const pfc::list_base_const_t<file_info*>& now, fb2k::hwnd_t, bool) override {
        const auto state = std::make_shared<std::optional<t_update_info_state>>();
        changeTags(t, [&](size_t i, file_info& info) { info = *now[i]; return true; }, [state](t_update_info_state s) { *state = s; });
        return pumpUntil([&] { return state->has_value(); }) ? **state : update_info_aborted;
    }
    t_update_info_state rewrite_info_multi(Tracks, fb2k::hwnd_t, bool) override { return update_info_errors; }
    t_update_info_state remove_info_multi(Tracks, fb2k::hwnd_t, bool) override { return update_info_errors; }
    void hint_multi(Tracks t, const pfc::list_base_const_t<const file_info*>& infos, const Stats& stats, const bit_array& fresh) override {
        auto list = create_hint_list();
        for (size_t i = 0; i < t.get_count(); ++i) list->add_hint(t[i], *infos[i], stats[i], fresh[i]);
        list->on_done();
    }
    void hint_multi_async(Tracks t, const pfc::list_base_const_t<const file_info*>& infos, const Stats& stats, const bit_array& fresh) override { hint_multi(t, infos, stats, fresh); }
    void hint_reader(service_ptr_t<input_info_reader> reader, const char* path, abort_callback& abort) override { create_hint_list()->add_hint_reader(path, reader, abort); }
    void path_to_handles_simple(const char* path, metadb_handle_list_ref out) override { out.remove_all(); out.add_item(trackAt(path, 0)); }
    void dispatch_refresh(Tracks) override {}
    void load_info_async(Tracks, t_load_info_type, fb2k::hwnd_t, t_uint32, Notify n) override { fail(n); }
    // The player writes the files. It says itself what goes wrong there
    static void change(Tracks t, Notify n, const std::function<bool(const metadb_handle_ptr&, file_info&)>& how) {
        fb2k::inMainThread([tracks = metadb_handle_list(t), n, how] { // later, as the player does
            const auto done = [n](t_update_info_state state) { if (n.is_valid()) n->on_completion(state); };
            try { return changeTags(tracks, [&](size_t i, file_info& info) { return how(tracks[i], info); }, done); }
            catch (std::exception const& e) { fprintf(stderr, "changing tags: %s\n", e.what()); }
            done(update_info_errors);
        });
    }
    void update_info_async(Tracks t, service_ptr_t<file_info_filter> f, fb2k::hwnd_t, t_uint32, Notify n) override { change(t, n, [f](const metadb_handle_ptr& track, file_info& info) { return f->apply_filter(track, track->get_filestats(), info); }); }
    void rewrite_info_async(Tracks, fb2k::hwnd_t, t_uint32, Notify n) override { fail(n); }
    void remove_info_async(Tracks t, fb2k::hwnd_t, t_uint32, Notify n) override { change(t, n, [](const metadb_handle_ptr&, file_info& info) { info.meta_remove_all(); info.reset_replaygain(); return true; }); }
    metadb_hint_list::ptr create_hint_list() override { return new service_impl_t<Hints>(); }
    void register_callback(metadb_io_callback_dynamic* c) override { if (std::find(g_ofTags.begin(), g_ofTags.end(), c) == g_ofTags.end()) g_ofTags.push_back(c); }
    void unregister_callback(metadb_io_callback_dynamic* c) override { g_ofTags.erase(std::remove(g_ofTags.begin(), g_ofTags.end(), c), g_ofTags.end()); }

    // Versions 4 and 5
    using Work = service_ptr_t<threaded_process_callback>;
    static Work inBackground(std::function<void()> start, Notify n) { // the player shows how far it is
        return threaded_process_callback_lambda::create([start = std::move(start)](fb2k::hwnd_t) { if (start) start(); }, [](threaded_process_status&, abort_callback&) {},
                                                        [n, none = !start](fb2k::hwnd_t, bool) { if (none) fail(n); });
    }
    Work spawn_update_info(Tracks t, service_ptr_t<file_info_filter> f, uint32_t flags, Notify n) override { return inBackground([this, t = metadb_handle_list(t), f, flags, n] { update_info_async(t, f, nullptr, flags, n); }, n); }
    Work spawn_remove_info(Tracks t, uint32_t flags, Notify n) override { return inBackground([this, t = metadb_handle_list(t), flags, n] { remove_info_async(t, nullptr, flags, n); }, n); }
    Work spawn_load_info(Tracks, t_load_info_type, uint32_t, Notify n) override { return inBackground(nullptr, n); }
    void register_callback_v2(metadb_io_callback_v2_dynamic* c) override { if (std::find(g_ofTags2.begin(), g_ofTags2.end(), c) == g_ofTags2.end()) g_ofTags2.push_back(c); }
    void unregister_callback_v2(metadb_io_callback_v2_dynamic* c) override { g_ofTags2.erase(std::remove(g_ofTags2.begin(), g_ofTags2.end(), c), g_ofTags2.end()); }
};

// The version whose services components may expect
class Version : public core_version_info_v2 {
public:
    const char* get_version_string() override { return "component-worker 2.25"; }
    const char* get_name() override { return "component-worker"; }
    const char* get_version_as_text() override { return "2.25"; }
    t_core_version_data get_version() override { return {2, 25, 0, 0}; }
};

void setTags(file_info& info, const lv::tags::Fields& fields) {
    info.meta_remove_all();
    info.reset_replaygain();
    for (auto& [name, value] : fields)
        if (!info.info_set_replaygain(name.c_str(), value.c_str())) info.meta_add(name.c_str(), value.c_str());
}

std::vector<uint8_t> readAt(const file::ptr& f, t_filesize at, size_t size, abort_callback& abort) {
    std::vector<uint8_t> data(size);
    f->seek(at, abort);
    data.resize(f->read(data.data(), size, abort));
    return data;
}

class Id3v2 : public tag_processor_id3v2_v3 {
public:
    void read(const file::ptr& f, file_info& info, abort_callback& abort) override {
        auto data = readAt(f, 0, lv::tags::kId3v2HeaderSize, abort);
        const size_t size = data.size() == lv::tags::kId3v2HeaderSize ? lv::tags::id3v2Size(data.data()) : 0;
        if (!size) throw exception_tag_not_found();
        data = readAt(f, 0, size, abort);
        auto fields = lv::tags::parseId3v2(data.data(), data.size());
        if (!fields) throw exception_tag_not_found();
        setTags(info, *fields);
    }
    void write(const file::ptr&, const file_info&, abort_callback&) override { throw exception_tagging_unsupported(); }
    void write_ex(tag_write_callback&, const file::ptr&, const file_info&, abort_callback&) override { throw exception_tagging_unsupported(); }
    bool read_v2(file::ptr const& f, file_info& info, abort_callback& abort) override {
        try { read(f, info, abort); } catch (exception_tag_not_found const&) { return false; }
        return true;
    }
    bool read_v3(file::ptr const& f, file_info& info, event_logger::ptr const&, abort_callback& abort) override { return read_v2(f, info, abort); }
};

class TrailingTags : public tag_processor_trailing_v3 {
public:
    void read(const file::ptr& f, file_info& info, abort_callback& abort) override { t_filesize at; read_ex(f, info, at, abort); }
    // APEv2 wins over ID3v1, which may follow it.
    void read_ex(const file::ptr& f, file_info& info, t_filesize& start, abort_callback& abort) override {
        using namespace lv::tags;
        t_filesize end = f->get_size_ex(abort);
        std::optional<Fields> fields;
        if (end >= kId3v1Size) {
            auto v1 = readAt(f, end - kId3v1Size, kId3v1Size, abort);
            fields = parseId3v1(v1.data(), v1.size());
            if (fields) end -= kId3v1Size;
        }
        start = end;
        if (end >= kApeFooterSize) {
            auto raw = readAt(f, end - kApeFooterSize, kApeFooterSize, abort);
            auto footer = raw.size() == kApeFooterSize ? parseApeFooter(raw.data()) : std::nullopt;
            if (footer && footer->size <= end) {
                start = end - footer->size;
                auto items = readAt(f, start, footer->size - kApeFooterSize, abort);
                fields = parseApeItems(items.data(), items.size(), footer->items);
                if (start >= kApeFooterSize) { // the optional header
                    auto head = readAt(f, start - kApeFooterSize, 8, abort);
                    if (head.size() == 8 && !memcmp(head.data(), "APETAGEX", 8)) start -= kApeFooterSize;
                }
            }
        }
        if (!fields) throw exception_tag_not_found();
        setTags(info, *fields);
    }
    void write(const file::ptr&, const file_info&, unsigned, abort_callback&) override { throw exception_tagging_unsupported(); }
    void remove(const file::ptr&, abort_callback&) override { throw exception_tagging_unsupported(); }
    bool is_id3v1_sufficient(const file_info&) override { return false; }
    void truncate_to_id3v1(file_info&) override {}
    t_filesize read_v2(const file::ptr& f, file_info& info, abort_callback& abort) override {
        t_filesize at = filesize_invalid;
        try { read_ex(f, info, at, abort); } catch (exception_tag_not_found const&) { return filesize_invalid; }
        return at;
    }
    t_filesize read_v3(const file::ptr& f, file_info& info, event_logger::ptr const&, abort_callback& abort) override { return read_v2(f, info, abort); }
};

class Console : public console_receiver {
public:
    void print(const char* text, size_t length) override { fprintf(stderr, "%.*s\n", int(pfc::strlen_max(text, length)), text); }
};

// Notes that components attach to tracks, such as which synthesizer is to play one. They last as long as the process,
// as the menus where users make such notes are not offered anyway.
class TrackNotes : public metadb_index_manager_v2 {
    struct Less { bool operator()(const GUID& a, const GUID& b) const { return memcmp(&a, &b, sizeof a) < 0; } };
    using Notes = std::map<metadb_index_hash, std::vector<uint8_t>>;
    std::mutex mutex_;
    std::map<GUID, Notes, Less> all_;

    class Transaction : public metadb_index_transaction { // each change holds at once
        service_ptr_t<TrackNotes> notes_;

    public:
        explicit Transaction(TrackNotes* notes) : notes_(notes) {}
        void set_user_data(const GUID& index, const metadb_index_hash& track, const void* data, t_size size) override { notes_->set_user_data(index, track, data, size); }
        void commit() override {}
    };

public:
    void add(metadb_index_client::ptr, const GUID&, t_filetimestamp) override {}
    void remove(const GUID& index) override { erase_orphaned_data(index); }
    void set_user_data(const GUID& index, const metadb_index_hash& track, const void* data, t_size size) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto bytes = static_cast<const uint8_t*>(data);
        if (size) all_[index][track].assign(bytes, bytes + size);
        else all_[index].erase(track);
    }
    void get_user_data(const GUID& index, const metadb_index_hash& track, mem_block_container& out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const Notes& notes = all_[index];
        const auto at = notes.find(track);
        if (at == notes.end()) out.set_size(0);
        else out.set(at->second.data(), at->second.size());
    }
    void dispatch_refresh(const GUID&, const pfc::list_base_const_t<metadb_index_hash>&) override {}
    void dispatch_global_refresh() override {}
    void get_ML_handles(const GUID&, const metadb_index_hash&, metadb_handle_list_ref out) override { out.remove_all(); }
    void get_all_hashes(const GUID& index, pfc::list_base_t<metadb_index_hash>& out) override {
        std::lock_guard<std::mutex> lock(mutex_);
        out.remove_all();
        for (auto& [track, data] : all_[index]) out.add_item(track);
    }
    bool have_orphaned_data(const GUID&) override { return false; }
    void erase_orphaned_data(const GUID& index) override { std::lock_guard<std::mutex> lock(mutex_); all_.erase(index); }
    void save_index_data(const GUID&) override {}
    metadb_index_transaction::ptr begin_transaction() override { return new service_impl_t<Transaction>(this); }
};

service_factory_single_t<TrackNotes> g_trackNotes;
service_factory_single_t<OutputManager> g_output;
service_factory_single_t<Database> g_database;
service_factory_single_t<DatabaseAccess> g_databaseAccess;
service_factory_single_t<Version> g_version;
service_factory_single_t<Id3v2> g_id3v2;
service_factory_single_t<TrailingTags> g_trailingTags;
service_factory_single_t<Console> g_console;

} // namespace

metadb_handle_ptr trackAt(const char* path, uint32_t subsong) {
    pfc::string8 full;
    filesystem::g_get_canonical_path(path, full);
    return metadb::get()->handle_create(full, subsong);
}
void learn(const metadb_handle_ptr& track, const file_info& info) { metadb_io_v2::get()->create_hint_list()->add_hint(track, info, filestats_invalid, true); }
void relearn(const std::vector<std::pair<metadb_handle_ptr, file_info_impl>>& tracks, bool alsoNew) {
    std::set<metadb_handle_ptr> changed;
    for (auto& [track, info] : tracks) {
        file_info_impl before;
        const bool known = track->get_info(before);
        learn(track, info);
        if (known ? differs(before, info) : alsoNew) changed.insert(track);
    }
    tellOfTags(changed);
}

void describe(lv::bridge::TrackData& t, const file_info& info) {
    const auto gain = info.get_replaygain();
    t.known = true;
    t.length = info.get_length();
    if (gain.is_track_gain_present()) t.trackGain = gain.m_track_gain;
    if (gain.is_album_gain_present()) t.albumGain = gain.m_album_gain;
    if (gain.is_track_peak_present()) t.trackPeak = gain.m_track_peak;
    if (gain.is_album_peak_present()) t.albumPeak = gain.m_album_peak;
    for (size_t i = 0; i < info.info_get_count(); ++i) t.tech.emplace_back(info.info_enum_name(i), info.info_enum_value(i));
    for (size_t i = 0; i < info.meta_get_count(); ++i)
        for (size_t v = 0; v < info.meta_enum_value_count(i); ++v) t.tags.emplace_back(info.meta_enum_name(i), info.meta_enum_value(i, v));
}
