// Settings of components, on disk. Those of today go through configStore and share one file. Older
// components write all of theirs into a stream, which gets a file for each component.

#include "host.h"

#include <SDK/configStore.h>
#include <SDK/filesystem_helper.h>

#include <cstdio>
#include <algorithm>
#include <map>
#include <mutex>
#include <set>

#include "../src/bridge/protocol.h"

using lv::bridge::Bytes;

namespace {

constexpr uint32_t kFormat = 0x3143564C; // "LVC1"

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

class ConfigStore : public fb2k::configStore2 {
    std::recursive_mutex watching_;
    std::vector<std::pair<std::string, fb2k::configStoreNotify*>> watchers_;
    std::mutex mutex_; // for what follows
    Values values_ = parse(readSettings(kSettingsFile));
    std::set<std::string> changed_;

    bool get(char type, const char* name, Bytes& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = values_.find(type + std::string(name));
        if (at == values_.end()) return false;
        out = at->second;
        return true;
    }
    void put(char type, const char* name, const void* data, size_t size) {
        const auto bytes = static_cast<const uint8_t*>(data);
        Bytes now(bytes, bytes + size);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto [at, fresh] = values_.try_emplace(type + std::string(name));
            changed_.insert(at->first); // another worker may have saved something else
            if (!fresh && at->second == now) return;
            at->second = std::move(now);
        }
        callNotify(name);
    }
    void drop(char type, const char* name) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            changed_.insert(type + std::string(name));
            if (!values_.erase(type + std::string(name))) return;
        }
        callNotify(name);
    }
    template <class T> T number(char type, const char* name, T otherwise) {
        Bytes b;
        if (get(type, name, b) && b.size() == sizeof(T)) memcpy(&otherwise, b.data(), sizeof(T));
        return otherwise;
    }

public:
    bool save() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!keepsSettings()) { const bool any = !changed_.empty(); changed_.clear(); return any; }
        if (changed_.empty()) return false;
        const SettingsLock others;
        const Values before = parse(readSettings(kSettingsFile));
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
        if (!writeSettings(kSettingsFile, w.data)) return false; // the next time
        changed_.clear();
        return true;
    }

    fb2k::objRef acquireTransactionScope() override { return fb2k::objRef(); }
    void commitBlocking() override {}
    int64_t getConfigInt2(const char* k, int64_t d, uint32_t) override {
        // foo_navidrome and its relatives would look for updates every day, and put them where only foobar2000 installs them from
        if (!strcmp(k, "santiagorod92.updates.auto")) d = 0;
        heardDefault('i', k, &d, sizeof d);
        return number('i', k, d);
    }
    void setConfigInt2(const char* k, int64_t v, uint32_t) override { put('i', k, &v, sizeof v); }
    void deleteConfigInt2(const char* k, uint32_t) override { drop('i', k); }
    fb2k::stringRef getConfigString2(const char* k, fb2k::stringRef d, uint32_t) override {
        if (d.is_valid()) heardDefault('s', k, d->c_str(), d->length());
        Bytes b;
        return get('s', k, b) ? fb2k::string::stringWithString(std::string(b.begin(), b.end()).c_str()) : d;
    }
    void setConfigString2(const char* k, const char* v, uint32_t) override { put('s', k, v, strlen(v)); }
    void deleteConfigString2(const char* k, uint32_t) override { drop('s', k); }
    fb2k::memBlockRef getConfigBlob2(const char* k, fb2k::memBlockRef d, uint32_t) override {
        heardDefault('b', k, nullptr, 0);
        Bytes b;
        return get('b', k, b) ? fb2k::memBlockRef(fb2k::memBlock::blockWithData(b.data(), b.size())) : d;
    }
    void setConfigBlob2(const char* k, const void* p, size_t n, uint32_t) override { put('b', k, p, n); }
    void setConfigBlob2(const char* k, fb2k::memBlockRef v, uint32_t) override { if (v.is_valid()) put('b', k, v->data(), v->size()); else drop('b', k); }
    void deleteConfigBlob2(const char* k, uint32_t) override { drop('b', k); }
    double getConfigFloat2(const char* k, double d, uint32_t) override { heardDefault('f', k, &d, sizeof d); return number('f', k, d); }
    void setConfigFloat2(const char* k, double v, uint32_t) override { put('f', k, &v, sizeof v); }
    void deleteConfigFloat2(const char* k, uint32_t) override { drop('f', k); }
    void addNotify(const char* k, fb2k::configStoreNotify* n) override { std::lock_guard<std::recursive_mutex> lock(watching_); watchers_.emplace_back(k, n); }
    void removeNotify(const char* k, fb2k::configStoreNotify* n) override { // once this returns, it is not called any more
        std::lock_guard<std::recursive_mutex> lock(watching_);
        const auto at = std::find(watchers_.begin(), watchers_.end(), std::pair(std::string(k), n));
        if (at != watchers_.end()) watchers_.erase(at);
    }
    fb2k::arrayRef listDomainValues(const char* domain, bool deeper) override { // the names in "a.b": "a.b.c", and "a.b.c.d" if deeper
        std::string in = domain ? domain : "";
        if (!in.empty() && in.back() != '.') in += '.';
        std::set<std::string> names;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto& [key, value] : values_) if (!key.compare(1, in.size(), in) && (deeper || key.find('.', 1 + in.size()) == key.npos)) names.insert(key.substr(1));
        }
        const auto out = fb2k::arrayMutable::empty();
        for (auto& n : names) out->add(fb2k::string::stringWithString(n.c_str()));
        return out->makeConst();
    }
    void callNotify(const char* k) override {
        std::lock_guard<std::recursive_mutex> lock(watching_); // a watcher may add others, or set something itself
        const auto now = watchers_;
        for (auto& w : now) if (w.first == k && std::find(watchers_.begin(), watchers_.end(), w) != watchers_.end()) w.second->onVarChange();
    }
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
    if (const Bytes saved = readSettings(name + ".cfg"); !saved.empty()) {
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
        if (keepsSettings()) {
            const SettingsLock others;
            if (!writeSettings(o.name + ".cfg", merged(readSettings(o.name + ".cfg"), o.last, now))) continue; // the next time
        }
        any = true;
        o.last = std::move(now); // of this worker, which does not have what the others changed
    }
    return any;
}
