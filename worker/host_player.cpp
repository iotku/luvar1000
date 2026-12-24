// Stand-ins for the parts of the player that decoders consult while opening a file:
// the output settings, the track database, tag reading, messages and MD5.
//
// The database knows tracks by location only. It has no tags to offer, so decoders
// fall back to reading the file.

#include <SDK/foobar2000.h>
#include <SDK/console.h>
#include <SDK/hasher_md5.h>
#include <SDK/metadb.h>
#include <SDK/metadb_handle.h>
#include <SDK/output.h>
#include <SDK/playable_location.h>
#include <SDK/popup_message.h>
#include <SDK/tag_processor.h>

#include "../src/tags/tags.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>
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
    playable_location_impl location_;

public:
    explicit Track(const playable_location& l) : location_(l) {}
    const playable_location& get_location() const override { return location_; }
    void metadb_lock() override {}
    void metadb_unlock() override {}
    t_filestats get_filestats() const override { return filestats_invalid; }
    bool is_info_loaded() const override { return false; }
    bool is_info_loaded_async() const override { return false; }
    bool get_info(file_info&) const override { return false; }
    bool get_info_locked(const file_info*&) const override { return false; }
    bool get_info_async(file_info&) const override { return false; }
    bool get_info_async_locked(const file_info*&) const override { return false; }
    bool get_browse_info(file_info&, t_filetimestamp&) const override { return false; }
    bool get_browse_info_locked(const file_info*&, t_filetimestamp&) const override { return false; }
    bool get_info_ref(Info&) const override { return false; }
    bool get_async_info_ref(Info&) const override { return false; }
    void get_browse_info_ref(Info& info, Info& browse) const override { info.release(); browse.release(); }
    Info get_info_ref() const override { return nullptr; }
    Info get_async_info_ref() const override { return nullptr; }
    bool format_title(Hook*, pfc::string_base& out, const Script&, Filter*) override { out.reset(); return false; }
    bool format_title_nonlocking(Hook*, pfc::string_base& out, const Script&, Filter*) override { out.reset(); return false; }
    void format_title_from_external_info(const file_info&, Hook*, pfc::string_base& out, const Script&, Filter*) override { out.reset(); }
    void format_title_from_external_info_nonlocking(const file_info&, Hook*, pfc::string_base& out, const Script&, Filter*) override { out.reset(); }
};

class Database : public metadb {
    std::mutex mutex_;
    std::map<std::pair<std::string, uint32_t>, metadb_handle_ptr> tracks_;

    void database_lock() override {}
    void database_unlock() override {}

public:
    // Components compare handles by address, so a location always gets the same one.
    void handle_create(metadb_handle_ptr& out, const playable_location& l) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& track = tracks_[{l.get_path(), l.get_subsong()}];
        if (track.is_empty()) track = new service_impl_t<Track>(l);
        out = track;
    }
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

class Popup : public popup_message {
public:
    void show_ex(const char* text, size_t textLength, const char* title, size_t titleLength, t_icon) override {
        fprintf(stderr, "%.*s: %.*s\n", int(pfc::strlen_max(title, titleLength)), title, int(pfc::strlen_max(text, textLength)), text);
    }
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

service_factory_single_t<OutputManager> g_output;
service_factory_single_t<Database> g_database;
service_factory_single_t<Id3v2> g_id3v2;
service_factory_single_t<TrailingTags> g_trailingTags;
service_factory_single_t<Popup> g_popup;
service_factory_single_t<Console> g_console;
service_factory_single_t<Md5> g_md5;

} // namespace
