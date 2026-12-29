// Settings of components, on disk. Those of today go through configStore and share one file. Older
// components write all of theirs into a stream, which gets a file for each component.

#include "host.h"

#include <SDK/configStore.h>
#include <SDK/filesystem_helper.h>

#include <windows.h>

#include <cstdio>
#include <algorithm>
#include <map>
#include <mutex>
#include <set>

#include "../src/bridge/protocol.h"

using lv::bridge::Bytes;

std::wstring configFile(const std::string& name) { // also before anything else is ready
    static const std::wstring folder = [] {
        wchar_t path[4096] = {};
        const DWORD n = GetEnvironmentVariableW(L"LUVAR_COMPONENT_SETTINGS", path, 4096);
        std::wstring out = n && n < 4096 ? L"Z:" + std::wstring(path) + L"/" : L"";
        for (wchar_t& c : out) if (c == L'/') c = L'\\';
        return out;
    }();
    return folder.empty() ? L"" : folder + pfc::stringcvt::string_wide_from_utf8(name.c_str()).get_ptr();
}

namespace {

constexpr uint32_t kFormat = 0x3143564C; // "LVC1"

// Empty if nothing is kept
Bytes read(const std::wstring& path) {
    Bytes out;
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    uint8_t part[65536];
    for (DWORD n = 0; ReadFile(h, part, sizeof part, &n, nullptr) && n;) out.insert(out.end(), part, part + n);
    CloseHandle(h);
    return out;
}

// All or nothing, as another worker may read it now.
bool write(const std::wstring& path, const Bytes& data) {
    const std::wstring temporary = path + L".new";
    const HANDLE h = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    bool ok = h != INVALID_HANDLE_VALUE && (data.empty() || WriteFile(h, data.data(), DWORD(data.size()), &n, nullptr)) && n == data.size();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (ok && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    fprintf(stderr, "cannot save component settings (Windows error %lu)\n", GetLastError());
    return false;
}

struct Lock { // among all workers
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"LuvarComponentSettings");
    Lock() { WaitForSingleObject(mutex, 5000); }
    ~Lock() { ReleaseMutex(mutex); CloseHandle(mutex); }
};

using Values = std::map<std::string, Bytes>; // names start with a letter for the type

Values parse(const Bytes& data) {
    Values out;
    try {
        lv::bridge::Reader r(data);
        if (data.empty() || r.u32() != kFormat) return out;
        for (uint32_t n = r.count(8); n; --n) { const std::string name = r.str(); out[name] = r.blob(); }
    } catch (const lv::bridge::ProtocolError&) { fprintf(stderr, "the file of component settings is damaged\n"); }
    return out;
}

class ConfigStore : public fb2k::configStore {
    std::mutex mutex_;
    Values values_ = parse(read(configFile("settings")));
    std::set<std::string> changed_;

    bool get(char type, const char* name, Bytes& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = values_.find(type + std::string(name));
        if (at == values_.end()) return false;
        out = at->second;
        return true;
    }
    void put(char type, const char* name, const void* data, size_t size) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto bytes = static_cast<const uint8_t*>(data);
        values_[type + std::string(name)] = Bytes(bytes, bytes + size);
        changed_.insert(type + std::string(name));
    }
    void drop(char type, const char* name) {
        std::lock_guard<std::mutex> lock(mutex_);
        values_.erase(type + std::string(name));
        changed_.insert(type + std::string(name));
    }
    template <class T> T number(char type, const char* name, T otherwise) {
        Bytes b;
        if (get(type, name, b) && b.size() == sizeof(T)) memcpy(&otherwise, b.data(), sizeof(T));
        return otherwise;
    }

public:
    bool save() {
        const std::wstring path = configFile("settings");
        std::lock_guard<std::mutex> lock(mutex_);
        if (path.empty()) { const bool any = !changed_.empty(); changed_.clear(); return any; }
        if (changed_.empty()) return false;
        Lock others;
        const Values before = parse(read(path));
        Values now = before; // what other workers saved stays
        for (auto& name : changed_) {
            const auto at = values_.find(name);
            if (at == values_.end()) now.erase(name); else now[name] = at->second;
        }
        if (now == before) { changed_.clear(); return false; }
        lv::bridge::Writer w;
        w.u32(kFormat);
        w.u32(uint32_t(now.size()));
        for (auto& [name, value] : now) { w.str(name); w.blob(value); }
        if (!write(path, w.data)) return false; // the next time
        changed_.clear();
        return true;
    }

    fb2k::objRef acquireTransactionScope() override { return fb2k::objRef(); }
    void commitBlocking() override {}
    int64_t getConfigInt(const char* k, int64_t d) override { return number('i', k, d); }
    void setConfigInt(const char* k, int64_t v) override { put('i', k, &v, sizeof v); }
    void deleteConfigInt(const char* k) override { drop('i', k); }
    fb2k::stringRef getConfigString(const char* k, fb2k::stringRef d) override {
        Bytes b;
        return get('s', k, b) ? fb2k::string::stringWithString(std::string(b.begin(), b.end()).c_str()) : d;
    }
    void setConfigString(const char* k, const char* v) override { put('s', k, v, strlen(v)); }
    void deleteConfigString(const char* k) override { drop('s', k); }
    fb2k::memBlockRef getConfigBlob(const char* k, fb2k::memBlockRef d) override {
        Bytes b;
        return get('b', k, b) ? fb2k::memBlockRef(fb2k::memBlock::blockWithData(b.data(), b.size())) : d;
    }
    void setConfigBlob(const char* k, const void* p, size_t n) override { put('b', k, p, n); }
    void setConfigBlob(const char* k, fb2k::memBlockRef v) override { if (v.is_valid()) put('b', k, v->data(), v->size()); else drop('b', k); }
    void deleteConfigBlob(const char* k) override { drop('b', k); }
    double getConfigFloat(const char* k, double d) override { return number('f', k, d); }
    void setConfigFloat(const char* k, double v) override { put('f', k, &v, sizeof v); }
    void deleteConfigFloat(const char* k) override { drop('f', k); }
    void addNotify(const char*, fb2k::configStoreNotify*) override {}
    void removeNotify(const char*, fb2k::configStoreNotify*) override {}
    fb2k::arrayRef listDomainValues(const char*, bool) override { return fb2k::array::empty(); }
    void callNotify(const char*) override {}
};
service_factory_single_t<ConfigStore> g_store;

struct Older { foobar2000_client* component; std::string name; Bytes last; };
std::vector<Older> g_older;

// The SDK's older settings are in one stream: for each value its GUID, the size and the data. Empty if this is something else
std::vector<std::pair<std::string, std::string>> split(const Bytes& all) {
    std::vector<std::pair<std::string, std::string>> out;
    std::set<std::string> names;
    const auto* p = reinterpret_cast<const char*>(all.data());
    for (size_t at = 0; at < all.size();) {
        uint32_t size = 0;
        if (all.size() - at < 20) return {};
        memcpy(&size, p + at + 16, 4);
        if (size > all.size() - at - 20 || !names.insert(std::string(p + at, 16)).second) return {};
        out.emplace_back(std::string(p + at, 16), std::string(p + at + 20, size));
        at += 20 + size;
    }
    return out;
}
// What is saved, with the values that changed here since the last time. The others may be newer there, from another worker
Bytes merged(const Bytes& saved, const Bytes& last, const Bytes& now) {
    auto all = split(saved);
    const auto before = split(last), here = split(now);
    if (all.empty() || before.empty() || here.empty()) return now;
    for (auto& value : here) {
        const auto there = std::find_if(all.begin(), all.end(), [&](auto& v) { return v.first == value.first; });
        if (there == all.end()) all.push_back(value);
        else if (std::find(before.begin(), before.end(), value) == before.end()) there->second = value.second;
    }
    Bytes out;
    for (auto& [name, data] : all) {
        const auto size = uint32_t(data.size());
        const auto* s = reinterpret_cast<const uint8_t*>(&size);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), s, s + 4);
        out.insert(out.end(), data.begin(), data.end());
    }
    return out;
}

Bytes streamOf(foobar2000_client* component) {
    stream_writer_buffer_simple out;
    try { component->get_config(&out, fb2k::noAbort); }
    catch (std::exception const& e) { fprintf(stderr, "settings of a component: %s\n", e.what()); return {}; }
    return Bytes(out.m_buffer.get_ptr(), out.m_buffer.get_ptr() + out.m_buffer.get_size());
}

} // namespace

void loadConfig(foobar2000_client* component, const std::string& name) {
    const std::wstring path = configFile(name + ".cfg");
    if (const Bytes saved = path.empty() ? Bytes() : read(path); !saved.empty()) {
        stream_reader_memblock_ref in(saved.data(), saved.size());
        try { component->set_config(&in, fb2k::noAbort); }
        catch (std::exception const& e) { fprintf(stderr, "settings of %s: %s\n", name.c_str(), e.what()); }
    }
    Bytes now = streamOf(component);
    // OpenLyrics' own window has a see-through background unless told otherwise. That takes DirectComposition, which Wine lacks:
    // the background would be black, and so would the text
    const GUID opaque = {0xd7937a05, 0xbf33, 0x4647, {0x8b, 0x24, 0xf4, 0x88, 0xb6, 0xc0, 0xca, 0x76}};
    const auto* id = reinterpret_cast<const uint8_t*>(&opaque);
    if (std::search(now.begin(), now.end(), id, id + sizeof opaque) != now.end()) {
        const uint32_t rest[2] = {4, 1}; // size and value
        Bytes one(id, id + sizeof opaque);
        one.insert(one.end(), reinterpret_cast<const uint8_t*>(rest), reinterpret_cast<const uint8_t*>(rest) + sizeof rest);
        stream_reader_memblock_ref in(one.data(), one.size());
        try { component->set_config(&in, fb2k::noAbort); now = streamOf(component); }
        catch (std::exception const& e) { fprintf(stderr, "settings of %s: %s\n", name.c_str(), e.what()); }
    }
    g_older.push_back({component, name, std::move(now)});
}

bool saveConfig() {
    bool any = g_store.get_static_instance().save();
    for (auto& o : g_older) {
        Bytes now = streamOf(o.component);
        if (now.empty() || now == o.last) continue;
        if (const std::wstring path = configFile(o.name + ".cfg"); !path.empty()) {
            const Lock others;
            if (!write(path, merged(read(path), o.last, now))) continue; // the next time
        }
        any = true;
        o.last = std::move(now); // of this worker, which does not have what the others changed
    }
    return any;
}
