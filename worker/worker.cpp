// What components need of the player, and the player of components: serves them over the bridge protocol
// (docs/bridge-protocol.md). The worker for Wine and luvar-host are both made of this. What is only in one of them is
// behind platform.h.
//
// Derived from foobar-dsp-host, Copyright (c) 2026 Cody Williams, MIT License
// (LICENSE.foobar-dsp-host).
//
// Threads:
//   reader  reads frames and hands them out
//   audio   Process and Reset; the only thread that touches the DSP instances
//   decode  opens and reads files; the only thread that touches the decoders
//   artwork asks for covers, which may wait for a server
//   main    component loading, dialogs, everything else
// The main thread only edits the chain configuration. The audio thread picks the
// change up at the next block, so a dialog never stalls playback.

#include "host.h"

#include <SDK/dsp_manager.h>
#include <SDK/file_info_impl.h>
#include <SDK/initquit.h>
#include <SDK/main_thread_callback.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace lv::bridge;

namespace {

template <class T> class Queue {
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<T> items_;

public:
    void push(T item) {
        { std::lock_guard<std::mutex> lock(mutex_); items_.push_back(std::move(item)); }
        ready_.notify_one();
    }
    T pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [this] { return !items_.empty(); });
        T item = std::move(items_.front());
        items_.pop_front();
        return item;
    }
};

std::mutex g_outMutex;
void writeAll(const void* p, size_t size) { // locked
    static bool gone = false; // the player. The reader sees that, too, and ends this process in good order
    if (size && !gone) gone = !writePipe(p, size);
}
void sendError(uint32_t id, const char* what) {
    Writer w;
    w.str(what && *what ? what : "unknown error");
    send(Msg::Error, id, w.data);
}

// ---- Host services offered to components ----

GUID g_missing = {}; // the service that was asked for last of those that are not here
class HostApi : public foobar2000_api {
    struct Bucket { GUID guid; std::vector<service_factory_base*> factories; };
    std::vector<std::unique_ptr<Bucket>> buckets_; // buckets are never removed, so pointers stay valid
    std::mutex mutex_;
    const std::string profile_;

    Bucket* find(const GUID& g) {
        for (auto& b : buckets_) if (b->guid == g) return b.get();
        return nullptr;
    }

public:
    HostApi() : profile_(profileFolder()) {} // where components keep files of their own, such as what is still to be reported to a server
    void add(service_factory_base* head) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto f = head; f; f = f->__internal__next) {
            Bucket* b = find(f->get_class_guid());
            if (!b) {
                buckets_.push_back(std::make_unique<Bucket>());
                b = buckets_.back().get();
                b->guid = f->get_class_guid();
            }
            b->factories.push_back(f);
        }
    }
    service_class_ref service_enum_find_class(const GUID& g) override {
        std::lock_guard<std::mutex> lock(mutex_);
        Bucket* b = find(g);
        // Shows what a component expects of the player when it does not work here.
        static const bool trace = inEnvironment("LUVAR_TRACE_SERVICES");
        if (!b) g_missing = g;
        static std::set<std::string> reported;
        if (trace && !b) {
            std::string name = pfc::print_guid(g).get_ptr();
            if (reported.insert(name).second) fprintf(stderr, "missing service %s\n", name.c_str());
        }
        return (service_class_ref)b;
    }
    t_size service_enum_get_count(service_class_ref c) override {
        std::lock_guard<std::mutex> lock(mutex_);
        return c ? ((Bucket*)c)->factories.size() : 0;
    }
    bool service_enum_create(service_ptr_t<service_base>& out, service_class_ref c, t_size i) override {
        service_factory_base* f;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto b = (Bucket*)c;
            if (!b || i >= b->factories.size()) return false;
            f = b->factories[i];
        }
        f->instance_create(out); // may call back into this object, so not under the lock
        return out.is_valid();
    }
    fb2k::hwnd_t get_main_window() override { return mainWindow(); }
    bool is_main_thread() override { return inMainThread(); }
    bool assert_main_thread() override { return is_main_thread(); }
    bool is_shutting_down() override { return false; }
    const char* get_profile_path() override { return profile_.c_str(); }
    bool is_initializing() override { return false; }
    bool is_portable_mode_enabled() override { return true; }
    bool is_quiet_mode_enabled() override { return false; }
};
HostApi g_api;

std::mutex g_callbackMutex;
std::deque<main_thread_callback::ptr> g_callbacks;

void runCallbacks() {
    for (;;) {
        main_thread_callback::ptr p;
        {
            std::lock_guard<std::mutex> lock(g_callbackMutex);
            if (g_callbacks.empty()) return;
            p = g_callbacks.front();
            g_callbacks.pop_front();
        }
        try { p->callback_run(); } catch (std::exception const& e) { fprintf(stderr, "callback: %s\n", e.what()); }
    }
}

class CallbackManager : public main_thread_callback_manager_v2 {
public:
    void add_callback(main_thread_callback::ptr p) override {
        { std::lock_guard<std::mutex> lock(g_callbackMutex); g_callbacks.push_back(p); }
        postToMain(runCallbacks);
    }
    void run_synchronously(main_thread_callback::ptr p) override {
        if (inMainThread()) return p->callback_run();
        const auto done = std::make_shared<std::promise<void>>();
        postToMain([p, done] {
            try { p->callback_run(); done->set_value(); } catch (...) { done->set_exception(std::current_exception()); }
        });
        done->get_future().get();
    }
};
service_factory_single_t<CallbackManager> g_callbackManagerFactory;

// ---- Components (main thread) ----

std::map<std::string, Component> g_components; // they stay, so only looking for them and adding needs the mutex
std::mutex g_componentsMutex;

const Component* loaded(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_componentsMutex);
    const auto known = g_components.find(path);
    return known == g_components.end() ? nullptr : &known->second;
}

} // namespace

// How addresses of a component's own folders begin. It cannot be asked for that, but whether it knows one:
// that of foo_server would be "server://".
std::string folderOf(const std::string& path) {
    std::string name = path.substr(path.find_last_of("\\/") + 1);
    name = pfc::stringToLower(name.substr(0, name.rfind('.')).c_str()).get_ptr();
    for (const char* kind : {"foo_", "input_", "dsp_", "ui_"}) if (name.rfind(kind, 0) == 0) name.erase(0, strlen(kind));
    if (name.empty() || name == "file" || name == "http" || name == "https") return "";
    const std::string address = name + "://";
    filesystem_v3::ptr fs;
    const auto any = filesystem::tryGet((address + "server").c_str());
    return any.is_valid() && (fs &= any) ? address : "";
}

const Component& component(const std::string& path) {
    if (const auto known = loaded(path)) return *known;

    foobar2000_client* client = openModule(path, &g_api);
    size_t slash = path.find_last_of("\\/");
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    name = name.substr(0, name.rfind('.'));
    client->set_library_path(path.c_str(), name.c_str());
    g_api.add(client->get_service_list());
    client->services_init(true);
    loadConfig(client, name);

    Component c;
    collect(client, c.dsps);
    collect(client, c.inputs);
    collect(client, c.fileTypes);
    collect(client, c.commands.items);
    collect(client, c.menu.items);
    collect(client, c.listeners);
    collect(client, c.pictures);
    collect(client, c.versions);
    collectWindows(c.windows, client);
    std::lock_guard<std::mutex> lock(g_componentsMutex);
    return g_components[path] = std::move(c);
}
void eachComponent(const std::function<void(const std::string&, const Component&)>& what) {
    std::lock_guard<std::mutex> lock(g_componentsMutex);
    for (auto& [path, c] : g_components) what(path, c);
}

namespace {

Bytes toBytes(const dsp_preset& p) {
    GUID g = p.get_owner();
    auto d = static_cast<const uint8_t*>(p.get_data());
    Bytes b(reinterpret_cast<uint8_t*>(&g), reinterpret_cast<uint8_t*>(&g) + kGuidSize);
    b.insert(b.end(), d, d + p.get_data_size());
    return b;
}

void fromBytes(dsp_preset& p, const Bytes& b) {
    if (b.size() < kGuidSize) throw RequestError("preset is too short");
    GUID g;
    memcpy(&g, b.data(), kGuidSize);
    p.set_owner(g);
    p.set_data(b.data() + kGuidSize, b.size() - kGuidSize);
}

// ---- Chain shared by the main and audio threads ----

std::mutex g_chainMutex;
dsp_chain_config_impl g_chain;
std::vector<bool> g_off; // for each of them, whether it is left out
bool g_chainDirty = false, g_chainReplaced = false;
} // namespace

dsp_preset_impl stagePreset(uint32_t stage) {
    std::lock_guard<std::mutex> lock(g_chainMutex);
    if (stage >= g_chain.get_count()) throw RequestError("no such stage");
    return dsp_preset_impl(g_chain.get_item(stage));
}

void setStagePreset(uint32_t stage, const dsp_preset& p) {
    std::lock_guard<std::mutex> lock(g_chainMutex);
    if (stage >= g_chain.get_count()) throw RequestError("no such stage");
    if (g_chain.get_item(stage).get_owner() != p.get_owner()) throw RequestError("preset belongs to another DSP");
    g_chain.replace_item(p, stage);
    g_chainDirty = true;
}

void sendPreset(Msg type, uint32_t id, uint32_t stage, const dsp_preset& p) {
    Writer w;
    w.u32(stage);
    w.blob(toBytes(p));
    send(type, id, w.data);
}

namespace {

// Some settings dialogs ask the player for the active DSPs. They see those of this process. They can
// change settings of these, but which there are is up to the player. Main thread only.
class ConfigManager : public PlayersDsps {
public:
    void get_core_settings(dsp_chain_config& out) override {
        std::lock_guard<std::mutex> lock(g_chainMutex);
        dsp_chain_config_impl on;
        for (size_t i = 0; i < g_chain.get_count(); ++i) if (!g_off[i]) on.add_item(g_chain.get_item(i));
        out.copy(on);
    }
    void set_core_settings(const dsp_chain_config& wanted) override {
        // Which of ours each one is. What is missing is off from now on
        std::vector<dsp_preset_impl> now;
        std::vector<bool> off;
        {
            std::lock_guard<std::mutex> lock(g_chainMutex);
            for (size_t i = 0; i < g_chain.get_count(); ++i) now.push_back(g_chain.get_item(i));
            off = g_off;
        }
        std::vector<size_t> which(now.size(), SIZE_MAX);
        const auto place = [&](bool those) { // first among those that are on, as there may be two of a kind
            for (size_t n = 0; n < wanted.get_count(); ++n) {
                if (std::find(which.begin(), which.end(), n) != which.end()) continue;
                for (size_t i = 0; i < now.size(); ++i)
                    if (which[i] == SIZE_MAX && off[i] == those && now[i].get_owner() == wanted.get_item(n).get_owner()) { which[i] = n; break; }
            }
        };
        place(false);
        place(true);
        size_t found = 0, last = 0;
        bool sorted = true;
        for (size_t i = 0; i < which.size(); ++i) {
            if (which[i] == SIZE_MAX) continue;
            ++found;
            if (!off[i]) { sorted &= which[i] >= last; last = which[i]; }
        }
        if (found != wanted.get_count() || !sorted) { fprintf(stderr, "a component tried to add or reorder DSPs\n"); return; }
        for (size_t i = 0; i < now.size(); ++i) {
            if (const bool gone = which[i] == SIZE_MAX; gone != off[i]) {
                { std::lock_guard<std::mutex> lock(g_chainMutex); g_off[i] = gone; g_chainDirty = true; }
                Writer w;
                w.u32(uint32_t(i)); w.u32(gone);
                send(Msg::StageSwitched, 0, w.data);
            }
            if (which[i] == SIZE_MAX) continue;
            const dsp_preset& p = wanted.get_item(which[i]);
            if (toBytes(p) == toBytes(now[i])) continue;
            setStagePreset(uint32_t(i), p);
            sendPreset(Msg::PresetChanged, 0, uint32_t(i), p);
        }
        chainChanged();
    }
    // Presets of whole chains are the player's
    size_t get_preset_count() override { return 0; }
    void get_preset_name(size_t, pfc::string_base&) override { throw pfc::exception_invalid_params(); }
    void get_preset_data(size_t, dsp_chain_config&) override { throw pfc::exception_invalid_params(); }
    void select_preset(size_t) override {}
    size_t get_selected_preset() override { return SIZE_MAX; }
    service_ptr acquire_live_edit_scope() override { // changes are heard with the next block anyway
        return fb2k::service_new<service_base>();
    }
    bool test_live_edit_scope() override { return false; }
};
service_factory_single_t<ConfigManager> g_configManagerFactory;

std::atomic<bool> g_started{false};
template <class F> void guarded(F f) { try { f(); } catch (std::exception const& e) { fprintf(stderr, "component: %s\n", e.what()); } }
} // namespace
void announceStart() {
    if (g_started.exchange(true)) return;
    const OneAtATime turn;
    for (const uint32_t stage : {init_stages::before_config_read, init_stages::after_config_read, init_stages::before_library_init, init_stages::after_library_init, init_stages::before_ui_init})
        for (auto s : init_stage_callback::enumerate()) guarded([&] { s->on_init_stage(stage); });
    for (auto s : initquit::enumerate()) guarded([&] { s->on_init(); });
    for (auto s : init_stage_callback::enumerate()) guarded([&] { s->on_init_stage(init_stages::after_ui_init); });
}
namespace {
void announceEnd() {
    playerGone();
    if (!g_started.exchange(false)) return;
    for (auto s : initquit::enumerate()) guarded([&] { s->on_quit(); });
    saveConfig();
    endTasks();
}

metadb_handle_list readTracks(Reader& r) { // and what is known of them
    metadb_handle_list tracks;
    for (uint32_t n = r.count(12); n; --n) {
        TrackData t;
        get(r, t);
        tracks.add_item(trackAt(t.path.c_str(), t.subsong));
        if (!t.known) continue;
        file_info_impl info;
        fill(info, t);
        learn(tracks[tracks.get_count() - 1], info);
    }
    return tracks;
}

// ---- Decoding ----

struct DecodeJob { Request request; std::vector<input_entry::ptr> inputs; }; // inputs: OpenInput only
Queue<DecodeJob> g_decodeQueue;
struct ArtworkJob { Request request; std::vector<album_art_extractor::ptr> from; };
Queue<ArtworkJob> g_artworkQueue;
// Requests about files, if their component is loaded
bool toOwnThread(const Request& q) {
    if (q.type != Msg::OpenInput && q.type != Msg::ListFolder && q.type != Msg::FindArtwork) return false;
    const Component* c = nullptr;
    try { c = loaded(Reader(q.payload).str()); } catch (ProtocolError const&) {} // the main thread will complain
    if (!c) return false;
    if (q.type == Msg::FindArtwork) g_artworkQueue.push({q, c->pictures}); else g_decodeQueue.push({q, c->inputs});
    return true;
}

void handleOnMain(const Request& q) {
    Reader r(q.payload);
    Writer w;
    switch (q.type) {
    case Msg::Hello:
        r.u32(); // the client decides whether the versions match
        w.u32(kVersion);
        w.u32(uint32_t(sizeof(void*) * 8));
        w.str("component-worker 0.2");
        send(Msg::Hello, q.id, w.data);
        return;
    case Msg::ListDsps: {
        auto& entries = componentIn(r).dsps;
        w.u32(uint32_t(entries.size()));
        for (auto& e : entries) {
            GUID g = e->get_guid();
            pfc::string8 name;
            e->get_name(name);
            dsp_preset_impl preset;
            if (!e->get_default_preset(preset)) { preset.set_owner(g); preset.set_data(nullptr, 0); }
            w.raw(&g, sizeof g);
            w.str(name.c_str());
            w.u32(e->have_config_popup() || describesDsp(e->get_guid()));
            w.blob(toBytes(preset));
        }
        send(Msg::DspList, q.id, w.data);
        return;
    }
    case Msg::SetChain: {
        if (windowsOpen()) throw RequestError("close the settings dialog first");
        dsp_chain_config_impl chain;
        std::vector<bool> off;
        for (uint32_t n = r.count(12); n; --n) {
            std::string path = r.str();
            dsp_preset_impl preset;
            fromBytes(preset, r.blob());
            off.push_back(r.u32() != 0);
            bool found = false;
            for (auto& e : component(path).dsps) found |= e->get_guid() == preset.get_owner();
            if (!found) throw RequestError("the component does not contain this DSP");
            chain.add_item(preset);
        }
        r.end();
        {
            std::lock_guard<std::mutex> lock(g_chainMutex);
            g_chain.copy(chain);
            g_off = off;
            g_chainDirty = g_chainReplaced = true;
        }
        chainChanged();
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::GetPreset: {
        uint32_t stage = r.u32();
        sendPreset(Msg::Preset, q.id, stage, stagePreset(stage));
        return;
    }
    case Msg::SetPreset: {
        uint32_t stage = r.u32();
        dsp_preset_impl preset;
        fromBytes(preset, r.blob());
        setStagePreset(stage, preset);
        chainChanged();
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::ListInputs: {
        auto& c = componentIn(r);
        w.u32(uint32_t(c.inputs.size()));
        for (auto& e : c.inputs) {
            GUID g = e->get_guid_();
            const char* name = e->get_name_();
            w.raw(&g, sizeof g);
            w.str(name ? name : "");
        }
        std::vector<std::string> masks;
        for (auto& t : c.fileTypes) {
            for (unsigned i = 0, n = t->get_count(); i < n; ++i) {
                pfc::string8 mask;
                if (t->get_mask(i, mask)) masks.push_back(mask.c_str());
            }
        }
        w.u32(uint32_t(masks.size()));
        for (auto& m : masks) w.str(m);
        send(Msg::InputList, q.id, w.data);
        return;
    }
    case Msg::ListCommands: {
        const auto all = componentIn(r).commands.list();
        r.end();
        w.u32(uint32_t(all.size()));
        for (auto& c : all) put(w, c);
        send(Msg::CommandList, q.id, w.data);
        return;
    }
    case Msg::ListEntries: {
        const auto& c = componentIn(r);
        const std::string id = r.str();
        const metadb_handle_list tracks = readTracks(r);
        r.end();
        announceStart();
        put(w, c.commands.entries(id, tracks));
        send(Msg::EntryList, q.id, w.data);
        return;
    }
    case Msg::RunCommand: { // others may run meanwhile, each inside the message loop of the one before
        const auto& c = componentIn(r);
        const std::string id = r.str();
        const metadb_handle_list tracks = readTracks(r);
        MenuWay way;
        get(r, way);
        r.end();
        Opening opening;
        announceStart();
        c.commands.run(id, tracks, way);
        opening.finish([id = q.id] {
            saveConfig();
            send(Msg::Ok, id);
        });
        return;
    }
    case Msg::ListMain: {
        const auto all = componentIn(r).menu.list();
        r.end();
        put(w, all);
        send(Msg::MainList, q.id, w.data);
        return;
    }
    case Msg::RunMain: {
        const auto& c = componentIn(r);
        const std::string id = r.str();
        r.end();
        Opening opening;
        announceStart();
        c.menu.run(id);
        opening.finish([id = q.id, &menu = c.menu] {
            saveConfig();
            Writer w;
            put(w, menu.list());
            send(Msg::MainList, id, w.data);
        });
        return;
    }
    case Msg::ListVersions: {
        const auto& versions = componentIn(r).versions;
        r.end();
        w.u32(uint32_t(versions.size()));
        for (auto& v : versions) {
            pfc::string8 name, version, about;
            v->get_component_name(name);
            v->get_component_version(version);
            v->get_about_message(about);
            w.str(name.c_str());
            w.str(version.c_str());
            w.str(about.c_str());
        }
        send(Msg::VersionList, q.id, w.data);
        return;
    }
    case Msg::SetPlayer: {
        PlayerState state;
        get(r, state);
        r.end();
        if (!state.on) soundOver();
        usePlayer(std::move(state));
        return; // no reply
    }
    case Msg::TagsAnswered: {
        const uint32_t number = r.u32(), result = r.u32();
        r.end();
        tagsAnswered(number, result);
        return; // no reply
    }
    case Msg::Listens: {
        const bool any = !componentIn(r).listeners.empty();
        r.end();
        if (!any) throw RequestError("the component does not care what is played");
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Listen: {
        const auto& c = componentIn(r);
        r.end();
        announceStart();
        listenToPlayer(c.listeners);
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Plays: {
        auto& inputs = componentIn(r).inputs;
        const std::string path = r.str();
        r.end();
        const auto extension = pfc::string_extension(path.c_str());
        if (std::none_of(inputs.begin(), inputs.end(), [&](auto& e) { return e->is_our_path(path.c_str(), extension); })) throw RequestError("the component does not play this");
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::ListFolder:
    case Msg::OpenInput: // components load on this thread, files open on the decode thread
        componentIn(r);
        toOwnThread(q);
        return;
    case Msg::FindArtwork:
        componentIn(r);
        toOwnThread(q);
        return;
    default:
        handleOnPlatform(q);
    }
}

// Exceptions stay inside the process: the peer only ever sees an Error reply.
// Hard faults are not caught. They end the process, and the client recovers.
template <class F> void guarded(const Request& q, F f) {
    try { f(q); }
    catch (std::exception const& e) { sendError(q.id, e.what()); }
    catch (...) { sendError(q.id, "component threw an unknown exception"); }
}

// ---- Artwork thread ----

void artworkThread() {
    beginThread();
    for (;;) {
        ArtworkJob job = g_artworkQueue.pop();
        guarded(job.request, [&](const Request& q) {
            Reader r(q.payload);
            r.str(); // the component, already loaded
            const std::string address = r.str();
            r.end();
            pfc::string8 path;
            filesystem::g_get_canonical_path(address.c_str(), path);
            const auto extension = pfc::string_extension(path);
            Bytes picture;
            for (auto& e : job.from) {
                if (!e->is_our_path(path, extension)) continue;
                try {
                    TimeLimit limit(15);
                    const album_art_data_ptr found = e->open(nullptr, path, limit)->query(album_art_ids::cover_front, limit);
                    const auto bytes = static_cast<const uint8_t*>(found->data());
                    if (found->size() < kMaxPayload - 4) picture.assign(bytes, bytes + found->size());
                } catch (exception_album_art_not_found const&) {}
                break;
            }
            Writer w;
            w.blob(picture);
            send(Msg::Artwork, q.id, w.data);
        });
    }
}

// ---- Decode thread ----

Chunk toWire(const audio_chunk& c) {
    Chunk o{c.get_srate(), c.get_channels(), c.get_channel_config(), {}};
    o.samples.assign(c.get_data(), c.get_data() + c.get_sample_count() * c.get_channels());
    return o;
}

// Adds the file a component could not find, such as the library that a .miniusf refers to.
template <class F> auto explainMissing(F f) {
    takeMissingFile();
    try { return f(); }
    catch (std::exception const& e) {
        std::string missing = takeMissingFile();
        if (missing.empty()) throw;
        throw RequestError(std::string(e.what()) + " (file not found: " + missing + ")");
    }
}

// redirects: whether it may only know the way to the music
template <class Reader> service_ptr_t<Reader> openInput(const std::vector<input_entry::ptr>& inputs, const char* path, bool& redirects) {
    const auto extension = pfc::string_extension(path);
    pfc::list_t<input_entry::ptr> matches;
    for (auto& e : inputs) if (e->is_our_path(path, extension)) matches.add_item(e);
    if (!matches.get_count()) throw RequestError("the component does not handle this kind of file");
    redirects = false;
    for (size_t i = 0; i < matches.get_count(); ++i) redirects |= matches[i]->is_redirect();
    leavesToPlayer() = redirects;
    service_ptr_t<Reader> d;
    d ^= input_entry::g_open_from_list(matches, Reader::class_guid, nullptr, path, nullptr, fb2k::noAbort);
    return d;
}

// A folder that only the component knows, with everything in it
class Folder : public directory_callback_v3 {
    std::vector<std::string> folders_, files_;
    std::string address_;

    bool on_entry(filesystem*, const char* path, t_filestats2 const& stats, abort_callback&) override {
        (stats.is_folder() ? folders_ : files_).push_back(path);
        return true;
    }

public:
    bool look(const std::string& address) { // false if nobody knows it
        files_.clear();
        address_ = address;
        pfc::string8 full;
        filesystem::g_get_canonical_path(address.c_str(), full);
        filesystem_v3::ptr fs;
        if (const auto any = filesystem::tryGet(full); any.is_empty() || matchProtocol(full, "file") || !(fs &= any)) return false;
        std::set<std::string> seen;
        folders_ = {full.get_ptr()};
        while (!folders_.empty()) {
            const std::string at = std::move(folders_.back());
            folders_.pop_back();
            if (seen.insert(at).second) fs->list_directory_v3(at.c_str(), *this, listMode::files | listMode::folders, fb2k::noAbort);
        }
        return true;
    }
    const std::string& address() const { return address_; }
    void forget() { address_.clear(); files_ = {}; }
    size_t size() const { return files_.size(); }
    TrackData read(size_t n, const std::vector<input_entry::ptr>& inputs) const {
        TrackData t;
        t.path = files_[n];
        t.known = true;
        try {
            bool redirects;
            struct Guard { ~Guard() { leavesToPlayer() = false; } } guard;
            const auto reader = openInput<input_info_reader>(inputs, t.path.c_str(), redirects);
            file_info_impl info;
            reader->get_info(reader->get_subsong(0), info, fb2k::noAbort);
            describe(t, info);
        } catch (std::exception const&) {} // its name tells enough to find it
        return t;
    }
};

void decodeThread() {
    beginThread();
    struct Input { input_decoder::ptr decoder; uint32_t subsong, flags; bool ended; };
    std::map<uint32_t, Input> open;
    uint32_t nextHandle = 1;
    Folder folder;
    for (;;) {
        DecodeJob job = g_decodeQueue.pop();
        guarded(job.request, [&](const Request& q) {
            Reader r(q.payload);
            Writer w;
            if (q.type == Msg::ListFolder) { // in parts, as it may be long
                r.str();
                const std::string address = r.str();
                const uint32_t from = r.u32();
                r.end();
                const bool known = (from && folder.address() == address) || folder.look(address);
                const size_t end = known ? pfc::min_t<size_t>(folder.size(), size_t(from) + 1000) : from;
                w.u32(known ? uint32_t(folder.size()) : kEnd);
                w.u32(uint32_t(end > from ? end - from : 0));
                for (size_t i = from; i < end; ++i) put(w, folder.read(i, job.inputs));
                send(Msg::FolderList, q.id, w.data);
                if (known && end == folder.size()) { folder.forget(); tidyMemory(); } // there may have been hundreds of thousands
                return;
            }
            if (q.type == Msg::OpenInput) {
                r.str(); // the component, already loaded
                std::string file = r.str();
                uint32_t subsong = r.u32(), flags = r.u32();
                r.end();
                pfc::string8 path;
                filesystem::g_get_canonical_path(file.c_str(), path);
                bool redirects = false;
                takeElsewhere();
                struct Guard { ~Guard() { leavesToPlayer() = false; } } guard;
                auto d = explainMissing([&] { return openInput<input_decoder>(job.inputs, path, redirects); });
                const uint32_t count = d->get_subsong_count();
                if (subsong >= count) throw RequestError("no such subsong");
                subsong = d->get_subsong(subsong); // position to the decoder's own number
                file_info_impl info;
                explainMissing([&] {
                    d->get_info(subsong, info, fb2k::noAbort);
                    d->initialize(subsong, flags, fb2k::noAbort);
                });

                auto elsewhere = takeElsewhere();
                if (!redirects) elsewhere.reset();

                TrackData about;
                describe(about, info);
                w.u32(elsewhere ? 0 : nextHandle);
                w.u32(count);
                w.u32(d->can_seek());
                for (double v : {about.length, about.trackGain, about.albumGain, about.trackPeak, about.albumPeak}) w.f64(v);
                put(w, about.tech);
                put(w, about.tags);
                w.str(elsewhere ? elsewhere->where : "");
                w.str(elsewhere ? elsewhere->headers : "");
                if (!elsewhere) open[nextHandle++] = {d, subsong, flags, false};
                send(Msg::InputOpened, q.id, w.data);
                return;
            }
            auto it = open.find(r.u32());
            if (it == open.end()) throw RequestError("no such open file");
            auto& d = it->second.decoder;
            if (q.type == Msg::ReadInput) {
                const uint32_t wanted = r.u32();
                r.end();
                std::vector<Chunk> output;
                size_t frames = 0, samples = 0;
                audio_chunk_impl c;
                do {
                    c.reset(); // some decoders report the end by leaving the chunk empty
                    if (!d->run(c, fb2k::noAbort)) { it->second.ended = true; break; }
                    if (c.is_empty()) continue;
                    output.push_back(toWire(c));
                    frames += output.back().frames();
                    samples += output.back().samples.size();
                } while (frames < wanted && samples < (kMaxPayload / sizeof(double)) / 4);
                w.f64(0);
                w.chunks(output);
                send(Msg::Audio, q.id, w.data);
            } else if (q.type == Msg::SeekInput) {
                const double seconds = r.f64();
                r.end();
                if (!d->can_seek()) throw RequestError("this file cannot seek");
                // Some decoders stay at the end once they reach it, whatever they are told to seek to.
                if (it->second.ended) d->initialize(it->second.subsong, it->second.flags, fb2k::noAbort);
                it->second.ended = false;
                d->seek(seconds, fb2k::noAbort);
                send(Msg::Ok, q.id);
            } else {
                r.end();
                open.erase(it);
                send(Msg::Ok, q.id);
            }
        });
    }
}

// ---- Audio thread ----

Queue<Request> g_audioQueue;

void audioThread() {
    beginThread();
    dsp_manager manager;
    for (;;) {
        Request request = g_audioQueue.pop();
        guarded(request, [&](const Request& q) {
            if (q.type == Msg::Reset) {
                manager.close(); // instances are rebuilt from the stored chain on the next block
                send(Msg::Ok, q.id);
                return;
            }
            Reader r(q.payload);
            uint32_t flags = r.u32();
            auto input = r.chunks();
            r.end();
            {
                std::lock_guard<std::mutex> lock(g_chainMutex);
                if (g_chainReplaced) manager.close();
                if (g_chainDirty) {
                    dsp_chain_config_impl on;
                    for (size_t i = 0; i < g_chain.get_count(); ++i) if (!g_off[i]) on.add_item(g_chain.get_item(i));
                    manager.set_config(on);
                }
                g_chainDirty = g_chainReplaced = false;
            }
            dsp_chunk_list_impl list;
            for (auto& c : input) {
                std::vector<audio_sample> samples(c.samples.begin(), c.samples.end());
                unsigned mask = c.channelMask ? c.channelMask : audio_chunk::g_guess_channel_config(c.channels);
                list.add_item()->set_data(samples.data(), c.frames(), c.channels, c.rate, mask);
            }
            unsigned sdkFlags = (flags & kEndOfTrack ? dsp::END_OF_TRACK : 0) | (flags & kFlush ? dsp::FLUSH : 0);
            double latency = manager.run(&list, dsp_track_t(), sdkFlags, fb2k::noAbort);

            std::vector<Chunk> output;
            for (t_size i = 0; i < list.get_count(); ++i) if (list.get_item(i)->get_channels() && list.get_item(i)->get_srate()) output.push_back(toWire(*list.get_item(i))); // some leave empty ones
            Writer w;
            w.f64(latency);
            w.chunks(output);
            send(Msg::Audio, q.id, w.data);
        });
    }
}

void postRequest(std::shared_ptr<Request> q) {
    postToMain([q] { guarded(*q, handleOnMain); });
}

void readerThread() {
    for (;;) {
        Header h;
        if (!readPipe(&h, sizeof h)) break;
        if (h.magic != kMagic || h.size > kMaxPayload) { fprintf(stderr, "bad frame\n"); break; }
        auto q = std::make_unique<Request>(Request{Msg(h.type), h.id, Bytes(h.size)});
        if (h.size && !readPipe(q->payload.data(), h.size)) break;
        if (q->type == Msg::Quit) break;
        if (takeAtOnce(*q)) continue;
        if (q->type == Msg::Process || q->type == Msg::Reset) {
            g_audioQueue.push(std::move(*q));
        } else if (q->type == Msg::Sound) {
            guarded(*q, [](const Request& q) {
                Reader r(q.payload);
                SoundData data;
                get(r, data);
                r.end();
                soundCame(data.running);
                useSound(std::move(data));
            });
        } else if (q->type == Msg::SetPlayer && takeEntries(q->payload)) {
        } else if (q->type == Msg::Answer) {
            guarded(*q, [](const Request& q) {
                Reader r(q.payload);
                SourceAnswer a;
                get(r, a);
                r.end();
                answered(std::move(a));
            });
        } else if (toOwnThread(*q)) { // this thread and the main one, which a window may keep busy, have no part in it
        } else if (q->type == Msg::ReadInput || q->type == Msg::SeekInput || q->type == Msg::CloseInput) {
            g_decodeQueue.push({std::move(*q), {}});
        } else {
            postRequest(std::move(q));
        }
    }
    // The player is gone or asked us to stop. Components that were told of the start hear of the end, if
    // they are quick. Their teardown is a common source of crashes, so skip that.
    if (g_started && !filmRuns()) postAndWait(announceEnd, 1500);
    endProcess(0);
}

} // namespace

std::string idOf(const GUID& g) {
    std::string out;
    for (size_t i = 0; i < sizeof g; ++i) { const uint8_t b = reinterpret_cast<const uint8_t*>(&g)[i]; out += "0123456789abcdef"[b >> 4]; out += "0123456789abcdef"[b & 15]; }
    return out;
}
void send(Msg type, uint32_t id, const Bytes& payload) {
    Header h = makeHeader(type, id, payload.size());
    const bool large = payload.size() > 0x10000; // to copy it would take longer than to write twice
    Bytes frame(sizeof h + (large ? 0 : payload.size()));
    memcpy(frame.data(), &h, sizeof h);
    if (!large && !payload.empty()) memcpy(frame.data() + sizeof h, payload.data(), payload.size());
    sendParts(frame.data(), frame.size(), payload.data(), large ? payload.size() : 0);
}
void sendParts(const void* a, size_t aSize, const void* b, size_t bSize) {
    std::lock_guard<std::mutex> lock(g_outMutex);
    writeAll(a, aSize);
    writeAll(b, bSize);
}
void sendEvent(Msg type, const Bytes& payload) { send(type, 0, payload); }
void postState(const PlayerState& state) {
    Writer w;
    put(w, state);
    postRequest(std::make_shared<Request>(Request{Msg::SetPlayer, 0, std::move(w.data)}));
}
void sendCommand(const PlayerCommand& command) {
    Writer w;
    put(w, command);
    send(Msg::Command, 0, w.data);
}
GUID lastMissing() { return g_missing; }
bool callbacksWait() { std::lock_guard<std::mutex> lock(g_callbackMutex); return !g_callbacks.empty(); }

void startWorker() {
    foobar2000_client* own = ownServices(&g_api);
    own->set_library_path("", "worker");
    g_api.add(own->get_service_list());
    own->services_init(true);
    for (const auto thread : {audioThread, decodeThread, artworkThread, readerThread}) std::thread(thread).detach();
}
