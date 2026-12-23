// Component worker: loads Windows audio components and serves them over the
// bridge protocol (docs/bridge-protocol.md). Runs under Wine.
//
// Derived from foobar-dsp-host, Copyright (c) 2026 Cody Williams, MIT License
// (LICENSE.foobar-dsp-host).
//
// Threads:
//   reader  reads frames and hands them out
//   audio   Process and Reset; the only thread that touches the DSP instances
//   main    message pump, component loading, dialogs, everything else
// The main thread only edits the chain configuration. The audio thread picks the
// change up at the next block, so a dialog never stalls playback.

#include <SDK/foobar2000.h>
#include <SDK/component.h>
#include <SDK/configStore.h>
#include <SDK/dsp.h>
#include <SDK/dsp_manager.h>
#include <SDK/main_thread_callback.h>

#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../src/bridge/protocol.h"

extern "C" foobar2000_client* __cdecl foobar2000_get_interface(foobar2000_api*, HINSTANCE);

using namespace lv::bridge;

namespace {

constexpr UINT WM_REQUEST = WM_APP + 1;
constexpr UINT WM_CALLBACKS = WM_APP + 2;

HWND g_window = nullptr;
DWORD g_mainThread = 0;

struct Request { Msg type; uint32_t id; Bytes payload; };
struct RequestError : std::runtime_error { using std::runtime_error::runtime_error; };

// ---- Pipes ----

HANDLE g_in, g_out;
std::mutex g_outMutex;

bool readAll(void* p, size_t n) {
    auto b = static_cast<uint8_t*>(p);
    while (n) {
        DWORD got = 0;
        if (!ReadFile(g_in, b, DWORD(n), &got, nullptr) || !got) return false;
        b += got; n -= got;
    }
    return true;
}

void send(Msg type, uint32_t id, const Bytes& payload = {}) {
    Header h = makeHeader(type, id, payload.size());
    Bytes frame(sizeof h + payload.size());
    memcpy(frame.data(), &h, sizeof h);
    if (!payload.empty()) memcpy(frame.data() + sizeof h, payload.data(), payload.size());
    std::lock_guard<std::mutex> lock(g_outMutex);
    for (size_t done = 0; done < frame.size();) {
        DWORD n = 0;
        if (!WriteFile(g_out, frame.data() + done, DWORD(frame.size() - done), &n, nullptr)) ExitProcess(3);
        done += n;
    }
}

void sendError(uint32_t id, const char* what) {
    Writer w;
    w.str(what && *what ? what : "unknown error");
    send(Msg::Error, id, w.data);
}

// ---- Host services offered to components ----

class HostApi : public foobar2000_api {
    struct Bucket { GUID guid; std::vector<service_factory_base*> factories; };
    std::vector<std::unique_ptr<Bucket>> buckets_; // buckets are never removed, so pointers stay valid
    std::mutex mutex_;
    std::string profile_;

    Bucket* find(const GUID& g) {
        for (auto& b : buckets_) if (b->guid == g) return b.get();
        return nullptr;
    }

public:
    HostApi() {
        char dir[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, dir);
        profile_ = std::string("file://") + dir + "component-profile";
    }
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
        return (service_class_ref)find(g);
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
    fb2k::hwnd_t get_main_window() override { return g_window; }
    bool is_main_thread() override { return GetCurrentThreadId() == g_mainThread; }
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

class CallbackManager : public main_thread_callback_manager {
public:
    void add_callback(main_thread_callback::ptr p) override {
        { std::lock_guard<std::mutex> lock(g_callbackMutex); g_callbacks.push_back(p); }
        PostMessageW(g_window, WM_CALLBACKS, 0, 0);
    }
};
service_factory_single_t<CallbackManager> g_callbackManagerFactory;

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

// Component settings, kept for the life of this process only. DSP settings that matter
// live in presets, which the player stores.
class ConfigStore : public fb2k::configStore {
    std::mutex m_;
    std::map<std::string, int64_t> ints_;
    std::map<std::string, double> floats_;
    std::map<std::string, fb2k::stringRef> strings_;
    std::map<std::string, fb2k::memBlockRef> blobs_;
    template <class M, class V> V get(M& map, const char* k, V def) {
        std::lock_guard<std::mutex> lock(m_);
        auto it = map.find(k);
        return it == map.end() ? def : it->second;
    }
    template <class M, class V> void put(M& map, const char* k, V v) {
        std::lock_guard<std::mutex> lock(m_);
        map[k] = v;
    }
    template <class M> void drop(M& map, const char* k) {
        std::lock_guard<std::mutex> lock(m_);
        map.erase(k);
    }

public:
    fb2k::objRef acquireTransactionScope() override { return fb2k::objRef(); }
    void commitBlocking() override {}
    int64_t getConfigInt(const char* k, int64_t d) override { return get(ints_, k, d); }
    void setConfigInt(const char* k, int64_t v) override { put(ints_, k, v); }
    void deleteConfigInt(const char* k) override { drop(ints_, k); }
    fb2k::stringRef getConfigString(const char* k, fb2k::stringRef d) override { return get(strings_, k, d); }
    void setConfigString(const char* k, const char* v) override { put(strings_, k, fb2k::string::stringWithString(v)); }
    void deleteConfigString(const char* k) override { drop(strings_, k); }
    fb2k::memBlockRef getConfigBlob(const char* k, fb2k::memBlockRef d) override { return get(blobs_, k, d); }
    void setConfigBlob(const char* k, const void* p, size_t n) override { put(blobs_, k, fb2k::memBlockRef(fb2k::memBlock::blockWithData(p, n))); }
    void setConfigBlob(const char* k, fb2k::memBlockRef v) override { put(blobs_, k, v); }
    void deleteConfigBlob(const char* k) override { drop(blobs_, k); }
    double getConfigFloat(const char* k, double d) override { return get(floats_, k, d); }
    void setConfigFloat(const char* k, double v) override { put(floats_, k, v); }
    void deleteConfigFloat(const char* k) override { drop(floats_, k); }
    void addNotify(const char*, fb2k::configStoreNotify*) override {}
    void removeNotify(const char*, fb2k::configStoreNotify*) override {}
    fb2k::arrayRef listDomainValues(const char*, bool) override { return fb2k::array::empty(); }
    void callNotify(const char*) override {}
};
service_factory_single_t<ConfigStore> g_configStoreFactory;

// ---- Components (main thread) ----

std::map<std::string, std::vector<dsp_entry::ptr>> g_components;

const std::vector<dsp_entry::ptr>& component(const std::string& path) {
    auto known = g_components.find(path);
    if (known != g_components.end()) return known->second;

    pfc::stringcvt::string_wide_from_utf8 wide(path.c_str());
    HMODULE dll = LoadLibraryExW(wide, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!dll) {
        DWORD e = GetLastError();
        throw RequestError(e == ERROR_BAD_EXE_FORMAT ? "component is for a different architecture"
                                                     : "cannot load component (Windows error " + std::to_string(e) + ")");
    }
    using GetInterface = foobar2000_client*(__cdecl*)(foobar2000_api*, HINSTANCE);
    auto getInterface = (GetInterface)GetProcAddress(dll, "foobar2000_get_interface");
    if (!getInterface) { FreeLibrary(dll); throw RequestError("not an audio component"); }

    foobar2000_client* client = getInterface(&g_api, dll);
    size_t slash = path.find_last_of("\\/");
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    client->set_library_path(path.c_str(), name.substr(0, name.rfind('.')).c_str());
    g_api.add(client->get_service_list());
    client->services_init(true);

    std::vector<dsp_entry::ptr> entries;
    for (auto f = client->get_service_list(); f; f = f->__internal__next) {
        if (f->get_class_guid() != dsp_entry::class_guid) continue;
        service_ptr_t<service_base> base;
        f->instance_create(base);
        dsp_entry::ptr e;
        if (base.is_valid() && base->cast(e)) entries.push_back(e);
    }
    return g_components[path] = std::move(entries);
}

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
bool g_chainDirty = false, g_chainReplaced = false;
bool g_dialogOpen = false; // main thread only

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

class DialogCallback : public dsp_preset_edit_callback {
public:
    explicit DialogCallback(uint32_t stage) : stage_(stage) {}
    void on_preset_changed(const dsp_preset& p) override {
        setStagePreset(stage_, p);
        sendPreset(Msg::PresetChanged, 0, stage_, p);
    }
private:
    uint32_t stage_;
};

void configure(uint32_t id, uint32_t stage) {
    if (g_dialogOpen) throw RequestError("a settings dialog is already open");
    dsp_preset_impl preset = stagePreset(stage);
    auto entry = dsp_entry::g_get_interface(preset.get_owner());
    if (entry.is_empty() || !entry->have_config_popup()) throw RequestError("this DSP has no settings");
    struct Guard { Guard() { g_dialogOpen = true; } ~Guard() { g_dialogOpen = false; } } guard;
    DialogCallback callback(stage);
    entry->show_config_popup_v2_(preset, g_window, callback); // modal, but pumps messages
    sendPreset(Msg::Preset, id, stage, stagePreset(stage));
}

void handleOnMain(const Request& q) {
    Reader r(q.payload);
    Writer w;
    switch (q.type) {
    case Msg::Hello:
        r.u32(); // the client decides whether the versions match
        w.u32(kVersion);
        w.u32(uint32_t(sizeof(void*) * 8));
        w.str("component-worker 0.1");
        send(Msg::Hello, q.id, w.data);
        return;
    case Msg::ListDsps: {
        auto& entries = component(r.str());
        w.u32(uint32_t(entries.size()));
        for (auto& e : entries) {
            GUID g = e->get_guid();
            pfc::string8 name;
            e->get_name(name);
            dsp_preset_impl preset;
            if (!e->get_default_preset(preset)) { preset.set_owner(g); preset.set_data(nullptr, 0); }
            w.raw(&g, sizeof g);
            w.str(name.c_str());
            w.u32(e->have_config_popup());
            w.blob(toBytes(preset));
        }
        send(Msg::DspList, q.id, w.data);
        return;
    }
    case Msg::SetChain: {
        if (g_dialogOpen) throw RequestError("close the settings dialog first");
        dsp_chain_config_impl chain;
        for (uint32_t n = r.count(8); n; --n) {
            std::string path = r.str();
            dsp_preset_impl preset;
            fromBytes(preset, r.blob());
            bool found = false;
            for (auto& e : component(path)) found |= e->get_guid() == preset.get_owner();
            if (!found) throw RequestError("the component does not contain this DSP");
            chain.add_item(preset);
        }
        r.end();
        {
            std::lock_guard<std::mutex> lock(g_chainMutex);
            g_chain.copy(chain);
            g_chainDirty = g_chainReplaced = true;
        }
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
        send(Msg::Ok, q.id);
        return;
    }
    case Msg::Configure:
        configure(q.id, r.u32());
        return;
    case Msg::Decode:
        throw RequestError("decoding is not implemented yet");
    default:
        throw RequestError("unknown request");
    }
}

// Exceptions stay inside the process: the peer only ever sees an Error reply.
// Hard faults are not caught. They end the process, and the client recovers.
template <class F> void guarded(const Request& q, F f) {
    try { f(q); }
    catch (std::exception const& e) { sendError(q.id, e.what()); }
    catch (...) { sendError(q.id, "component threw an unknown exception"); }
}

// ---- Audio thread ----

std::mutex g_audioMutex;
std::condition_variable g_audioReady;
std::deque<Request> g_audioQueue;

void audioThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    dsp_manager manager;
    for (;;) {
        Request q;
        {
            std::unique_lock<std::mutex> lock(g_audioMutex);
            g_audioReady.wait(lock, [] { return !g_audioQueue.empty(); });
            q = std::move(g_audioQueue.front());
            g_audioQueue.pop_front();
        }
        guarded(q, [&](const Request& q) {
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
                if (g_chainDirty) manager.set_config(g_chain);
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
            for (t_size i = 0; i < list.get_count(); ++i) {
                audio_chunk* c = list.get_item(i);
                Chunk o{c->get_srate(), c->get_channels(), c->get_channel_config(), {}};
                o.samples.assign(c->get_data(), c->get_data() + c->get_sample_count() * c->get_channels());
                output.push_back(std::move(o));
            }
            Writer w;
            w.f64(latency);
            w.chunks(output);
            send(Msg::Audio, q.id, w.data);
        });
    }
}

void readerThread() {
    for (;;) {
        Header h;
        if (!readAll(&h, sizeof h)) break;
        if (h.magic != kMagic || h.size > kMaxPayload) { fprintf(stderr, "bad frame\n"); break; }
        auto q = std::make_unique<Request>(Request{Msg(h.type), h.id, Bytes(h.size)});
        if (h.size && !readAll(q->payload.data(), h.size)) break;
        if (q->type == Msg::Quit) break;
        if (q->type == Msg::Process || q->type == Msg::Reset) {
            { std::lock_guard<std::mutex> lock(g_audioMutex); g_audioQueue.push_back(std::move(*q)); }
            g_audioReady.notify_one();
        } else if (PostMessageW(g_window, WM_REQUEST, 0, (LPARAM)q.get())) {
            q.release();
        }
    }
    // The player is gone or asked us to stop. Component teardown is a common source of
    // crashes and there is nothing left to save, so skip it.
    TerminateProcess(GetCurrentProcess(), 0);
}

LRESULT CALLBACK windowProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_REQUEST) {
        std::unique_ptr<Request> q(reinterpret_cast<Request*>(lp));
        guarded(*q, handleOnMain);
        return 0;
    }
    if (m == WM_CALLBACKS) { runCallbacks(); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
    fprintf(stderr, "worker crashed: 0x%08lX at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    TerminateProcess(GetCurrentProcess(), 70); // skip the Wine debugger, which would delay recovery
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

int main() {
    // Keep the protocol pipe private, so a component that prints cannot corrupt it.
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE self = GetCurrentProcess();
    if (!DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &g_out, 0, FALSE, DUPLICATE_SAME_ACCESS)) return 1;
    _dup2(2, 1);
    SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE));
    setvbuf(stderr, nullptr, _IONBF, 0);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(onCrash);

    g_mainThread = GetCurrentThreadId();
    OleInitialize(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ComponentWorker";
    RegisterClassW(&wc);
    // Never shown. It owns the dialogs, so centre it: dialogs open around their owner.
    int x = GetSystemMetrics(SM_CXSCREEN) / 2, y = GetSystemMetrics(SM_CYSCREEN) / 2;
    g_window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, x, y, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_window) { fprintf(stderr, "cannot create a window: is a display available?\n"); return 1; }

    foobar2000_client* own = foobar2000_get_interface(&g_api, wc.hInstance);
    own->set_library_path("", "worker");
    g_api.add(own->get_service_list());
    own->services_init(true);

    std::thread(audioThread).detach();
    std::thread(readerThread).detach();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
