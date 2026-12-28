// Stand-ins for the parts of the player that decoders consult while opening a file:
// the output settings, the track database, tag reading, messages and MD5.
//
// The database knows of tracks only what components tell it. It has no tags of files to
// offer, so decoders fall back to reading them.

#include "host.h"

#include <SDK/foobar2000.h>
#include <SDK/console.h>
#include <SDK/coreversion.h>
#include <SDK/hasher_md5.h>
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

#include "../src/tags/tags.h"

#include <windows.h>

#include <algorithm>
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

class Track : public metadb_handle {
    const playable_location_impl location_;
    static std::mutex mutex_; // of all, as there may be a hundred thousand
    Info info_;

public:
    explicit Track(const playable_location& l) : location_(l) {}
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

class Database : public metadb {
    struct Before {
        using is_transparent = void;
        static const playable_location& of(const playable_location& l) { return l; }
        static const playable_location& of(const metadb_handle_ptr& t) { return t->get_location(); }
        template <class A, class B> bool operator()(const A& a, const B& b) const {
            const int c = strcmp(of(a).get_path(), of(b).get_path());
            return c ? c < 0 : of(a).get_subsong() < of(b).get_subsong();
        }
    };
    std::mutex mutex_;
    std::set<metadb_handle_ptr, Before> tracks_;

    void database_lock() override {}
    void database_unlock() override {}

public:
    // Components compare handles by address, so a location always gets the same one.
    void handle_create(metadb_handle_ptr& out, const playable_location& l) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto at = tracks_.find(l);
        if (at == tracks_.end()) at = tracks_.insert(metadb_handle_ptr(new service_impl_t<Track>(l))).first;
        out = *at;
    }
};

// What components say of tracks, mostly of those that only they can read
class Hints : public metadb_hint_list_v3 {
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
    void on_done() override {}
    void add_hint_browse(metadb_handle_ptr const&, const file_info&, t_filetimestamp) override {}
    void add_hint_v3(metadb_handle_ptr const& t, Info info, bool) override { if (t.is_valid()) static_cast<Track*>(t.get_ptr())->learn(info); } // all are ours
    void add_hint_browse_v3(metadb_handle_ptr const&, Info) override {}
    void add_hint_forced(metadb_handle_ptr const& t, const file_info& info, const t_filestats& stats, bool fresh) override { add_hint(t, info, stats, fresh); }
    void add_hint_forced_v3(metadb_handle_ptr const& t, Info info, bool fresh) override { add_hint_v3(t, info, fresh); }
    void add_hint_forced_reader(const char* path, service_ptr_t<input_info_reader> const& reader, abort_callback& abort) override { add_hint_reader(path, reader, abort); }
};

std::vector<metadb_io_callback_dynamic*> g_ofTags; // who wants to know of tags that change

class DatabaseAccess : public metadb_io_v3 {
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
        for (MSG m; !*state;) { // as while a dialog is open
            const BOOL got = GetMessageW(&m, nullptr, 0, 0);
            if (got <= 0) { if (!got) PostQuitMessage(int(m.wParam)); return update_info_aborted; }
            if (isFiltered(m)) continue;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        return **state;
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

class Id3v2 : public tag_processor_id3v2 {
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
};

class TrailingTags : public tag_processor_trailing {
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
};

class Console : public console_receiver {
public:
    void print(const char* text, size_t length) override { fprintf(stderr, "%.*s\n", int(pfc::strlen_max(text, length)), text); }
};

// Windows' own MD5, whose state fits in the component's.
struct Md5Context { ULONG bits[2], state[4]; UCHAR input[64], digest[16]; };
static_assert(sizeof(Md5Context) <= sizeof(hasher_md5_state));

class Md5 : public hasher_md5 {
    using Step = void(WINAPI*)(Md5Context*);
    using Update = void(WINAPI*)(Md5Context*, const void*, unsigned);
    HMODULE library_ = LoadLibraryW(L"advapi32.dll");
    Step init_ = Step(GetProcAddress(library_, "MD5Init"));
    Step final_ = Step(GetProcAddress(library_, "MD5Final"));
    Update update_ = Update(GetProcAddress(library_, "MD5Update"));

public:
    void initialize(hasher_md5_state& s) override { init_(reinterpret_cast<Md5Context*>(&s)); }
    void process(hasher_md5_state& s, const void* data, size_t bytes) override {
        auto p = static_cast<const uint8_t*>(data);
        while (bytes) {
            const auto n = unsigned(std::min<size_t>(bytes, 1u << 30));
            update_(reinterpret_cast<Md5Context*>(&s), p, n);
            p += n;
            bytes -= n;
        }
    }
    hasher_md5_result get_result(const hasher_md5_state& s) override {
        Md5Context c;
        memcpy(&c, &s, sizeof c);
        final_(&c);
        hasher_md5_result r;
        memcpy(&r, c.digest, sizeof r);
        return r;
    }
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
service_factory_single_t<Md5> g_md5;

} // namespace

metadb_handle_ptr trackAt(const char* path, uint32_t subsong) {
    pfc::string8 full;
    filesystem::g_get_canonical_path(path, full);
    return metadb::get()->handle_create(full, subsong);
}
void learn(const metadb_handle_ptr& track, const file_info& info) { metadb_io_v2::get()->create_hint_list()->add_hint(track, info, filestats_invalid, true); }
void relearn(const std::vector<std::pair<metadb_handle_ptr, file_info_impl>>& tracks, bool alsoNew) {
    std::set<metadb_handle_ptr> sorted; // by address, as listeners expect it. The SDK's own sorting brings in parts that clash with pfc's
    for (auto& [track, info] : tracks) {
        file_info_impl before;
        const bool known = track->get_info(before);
        learn(track, info);
        if (known ? !file_info::g_is_meta_equal(before, info) || before.get_replaygain() != info.get_replaygain() : alsoNew) sorted.insert(track);
    }
    if (sorted.empty()) return;
    metadb_handle_list changed;
    for (auto& t : sorted) changed.add_item(t);
    const auto tell = [&](auto& c) {
        try { c.on_changed_sorted(changed, false); } catch (std::exception const& e) { fprintf(stderr, "listener for tags: %s\n", e.what()); }
    };
    for (auto c : metadb_io_callback::enumerate()) tell(*c);
    const auto all = g_ofTags; // they may come and go meanwhile
    for (auto* c : all) if (std::find(g_ofTags.begin(), g_ofTags.end(), c) != g_ofTags.end()) tell(*c);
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
