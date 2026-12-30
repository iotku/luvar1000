// What components draw with Direct2D, Direct3D, DirectDraw and OpenGL goes past the window that others see, so a page that the
// player shows would stay empty there. It is copied here just before each picture is presented.
#include "host.h"

#include <d3d11.h>
#include <d3d9.h>
#include <ddraw.h>
#include <dxgi1_2.h>
#include <GL/gl.h>

#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <utility>

namespace {

struct Picture { int width = 0, height = 0; std::vector<uint32_t> pixels; ULONGLONG at = 0; uint32_t looks = 0; }; // looks: g_looks when it was drawn
std::mutex g_mutex;
std::map<HWND, Picture> g_pictures;
std::atomic<HWND> g_watched{nullptr};
std::vector<std::vector<uint32_t>> g_spare; // of pictures of a film
HWND g_whole = nullptr; // the only window with a picture, which fills all of a film, as wholeDrawing() saw it last
SIZE g_wholeSize = {};

// How the player keeps up with the pictures. No std::condition_variable, as with the runtime of Wine 10 its wait_for() keeps the mutex
SRWLOCK g_paceLock = SRWLOCK_INIT; // for these
CONDITION_VARIABLE g_paceChanged = CONDITION_VARIABLE_INIT;
uint32_t g_looks = 0;       // how often the pictures were taken
bool g_wanted = true;       // the player waits for one
ULONGLONG g_unwanted = 0;   // since when it does not
constexpr ULONGLONG kIdle = 500; // milliseconds of that, and nobody sees the panel: it is hidden, or its window is minimised
struct Pace { Pace() { AcquireSRWLockExclusive(&g_paceLock); } ~Pace() { ReleaseSRWLockExclusive(&g_paceLock); } };

template <class T> struct Ref {
    T* p = nullptr;
    Ref() = default;
    Ref(const Ref&) = delete;
    ~Ref() { if (p) p->Release(); }
    T* operator->() const { return p; }
    explicit operator bool() const { return p; }
};

} // namespace

bool isWatched(HWND w) {
    const HWND all = g_watched;
    return all && w && (w == all || IsChild(all, w));
}
// Nobody sees more than this many, and what nobody sees does not wait for the screen. Whoever draws is one picture ahead of the
// player at most, and only draws a few in a second if nobody looks. Still some, as the last one has to be there once somebody does
void slowDrawing(HWND w, DWORD least) {
    if (filmRuns()) return;
    ULONGLONG at = 0;
    uint32_t looks = 0;
    { std::lock_guard<std::mutex> lock(g_mutex); const auto i = g_pictures.find(w); if (i == g_pictures.end()) return; at = i->second.at; looks = i->second.looks; }
    if (filming()) { // as presenting does not wait for the screen
        least = std::max<DWORD>(least, 16);
        if (const ULONGLONG gone = GetTickCount64() - at; gone < least) Sleep(DWORD(least - gone));
        return;
    }
    const bool taker = GetWindowThreadProcessId(w, nullptr) == GetCurrentThreadId(); // who takes them does so on this thread
    const Pace lock;
    for (;;) {
        const ULONGLONG now = GetTickCount64(), gone = now - at;
        ULONGLONG most = least;
        if (!taker && g_looks == looks) most = g_wanted ? 15 : 250;
        if (!g_wanted && now - g_unwanted > kIdle) most = taker ? 100 : 250;
        if (gone >= most || filmRuns()) return;
        SleepConditionVariableSRW(&g_paceChanged, &g_paceLock, DWORD(most - gone), 0);
    }
}
void wantDrawing(bool on, bool seen) {
    {
        const Pace lock;
        if (g_wanted && !on) g_unwanted = GetTickCount64();
        if (!seen) g_unwanted = 0;
        g_wanted = on;
    }
    stallWanted(on);
    WakeAllConditionVariable(&g_paceChanged);
}
// Memory for a picture. For a film it is used again and again, as with Wine getting that much anew takes longer than filling it
std::vector<uint32_t> newPixels(size_t count) {
    if (filmRuns()) {
        std::lock_guard<std::mutex> lock(g_mutex);
        while (!g_spare.empty()) {
            std::vector<uint32_t> v = std::move(g_spare.back());
            g_spare.pop_back();
            if (v.size() == count) return v;
        }
    }
    return std::vector<uint32_t>(count);
}
void sparePixels(std::vector<uint32_t>&& pixels) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!pixels.empty() && g_spare.size() < 4) g_spare.push_back(std::move(pixels));
}
void keepDrawing(HWND w, int width, int height, const std::function<void(uint32_t*)>& fill) {
    const size_t count = size_t(width) * size_t(height);
    const bool runs = filmRuns(); // then whoever wants the last one may take its memory away
    std::vector<uint32_t> fresh;
    if (runs) { fresh = newPixels(count); fill(fresh.data()); }
    uint32_t looks;
    { const Pace lock; looks = g_looks; }
    std::lock_guard<std::mutex> lock(g_mutex);
    Picture& p = g_pictures[w];
    p.width = width; p.height = height;
    if (runs) p.pixels = std::move(fresh);
    else { p.pixels.resize(count); fill(p.pixels.data()); } // where the last one was, as new memory takes longer than to fill it
    p.at = GetTickCount64();
    p.looks = looks;
    if (!runs) stallDrawn();
}

uint32_t rgbOf(uint32_t r, uint32_t g, uint32_t b) { return r << 16 | g << 8 | b; }
static uint32_t swapped(uint32_t v) { return rgbOf(v & 255, v >> 8 & 255, v >> 16 & 255); }
uint32_t fromHalf(uint16_t h) { // 0 to 1, linear, as 0 to 255
    const int e = h >> 10 & 31;
    if (h & 0x8000 || e == 31) return h & 0x8000 ? 0 : 255;
    const double v = e ? std::ldexp(1024 + (h & 1023), e - 25) : std::ldexp(h & 1023, -24);
    return uint32_t(std::lround(255 * (v >= 1 ? 1 : v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
}

namespace {

// Direct2D and Direct3D 10 and 11

bool readPixels(const D3D11_TEXTURE2D_DESC& d, const D3D11_MAPPED_SUBRESOURCE& m, uint32_t* out) {
    for (UINT y = 0; y < d.Height; ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(m.pData) + size_t(y) * m.RowPitch);
        uint32_t* to = out + size_t(y) * d.Width;
        switch (d.Format) {
        case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
            memcpy(to, row, size_t(d.Width) * 4);
            break;
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            for (UINT x = 0; x < d.Width; ++x) to[x] = swapped(row[x]);
            break;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            for (UINT x = 0; x < d.Width; ++x) to[x] = rgbOf(row[x] >> 2 & 255, row[x] >> 12 & 255, row[x] >> 22 & 255);
            break;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: {
            const auto* v = reinterpret_cast<const uint16_t*>(row);
            for (UINT x = 0; x < d.Width; ++x) to[x] = rgbOf(fromHalf(v[4 * x]), fromHalf(v[4 * x + 1]), fromHalf(v[4 * x + 2]));
            break;
        }
        default: return false;
        }
    }
    return true;
}

// Where pictures are fetched from the graphics card. Once a film runs, that is only done when the next one was drawn, as the
// card needs time for each, in which the component can go on. Another thread reads them meanwhile, so there are three
struct Later {
    enum class State { Free, Drawn, There, Read }; // Drawn: the card may still be at it. There: it can be read. Read: to be given back
    struct One { ID3D11Texture2D* texture = nullptr; D3D11_MAPPED_SUBRESOURCE map = {}; State state = State::Free; };
    std::mutex mutex;
    std::condition_variable changed;
    ID3D11Device* device = nullptr; // kept with what follows until the worker ends, or another one draws
    ID3D11DeviceContext* context = nullptr;
    D3D11_TEXTURE2D_DESC about = {};
    One all[3];

    bool fetch() { // the one that was drawn, if there is one. Locked, as all that follows
        for (int i = 0; i < 3; ++i) {
            if (all[i].state != State::Drawn) continue;
            const FilmClock clock(FilmPart::Read);
            const bool good = SUCCEEDED(context->Map(all[i].texture, 0, D3D11_MAP_READ, 0, &all[i].map));
            all[i].state = good ? State::There : State::Free;
            filmFetched(i, good);
            return true;
        }
        return false;
    }
    void giveBack() { for (auto& o : all) if (o.state == State::Read) { context->Unmap(o.texture, 0); o.state = State::Free; } }
    One* free(std::unique_lock<std::mutex>& lock) {
        One* found = nullptr;
        changed.wait(lock, [&] { giveBack(); for (auto& o : all) if (o.state == State::Free) found = &o; return found != nullptr; });
        return found;
    }
    bool prepare(std::unique_lock<std::mutex>& lock, Ref<ID3D11Device>& d, Ref<ID3D11DeviceContext>& c, const D3D11_TEXTURE2D_DESC& a) {
        if (device == d.p && !memcmp(&about, &a, sizeof a)) return true;
        changed.wait(lock, [this] { giveBack(); return std::all_of(std::begin(all), std::end(all), [](const One& o) { return o.state == State::Free; }); });
        for (auto& o : all) if (o.texture) std::exchange(o.texture, nullptr)->Release();
        if (context) std::exchange(context, nullptr)->Release();
        if (device) std::exchange(device, nullptr)->Release();
        for (auto& o : all) if (FAILED(d->CreateTexture2D(&a, nullptr, &o.texture))) return false;
        context = std::exchange(c.p, nullptr);
        device = std::exchange(d.p, nullptr);
        about = a;
        return true;
    }
};
Later& later() { static Later& l = *new Later; return l; }
bool readable(DXGI_FORMAT f) {
    static const DXGI_FORMAT all[] = {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8X8_UNORM, DXGI_FORMAT_B8G8R8X8_UNORM_SRGB,
                                      DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT};
    return std::find(std::begin(all), std::end(all), f) != std::end(all);
}

int copy(IDXGISwapChain* chain) { // which one it is, if it is to be fetched later
    DXGI_SWAP_CHAIN_DESC about = {};
    if (FAILED(chain->GetDesc(&about)) || !isWatched(about.OutputWindow)) return -1;
    slowDrawing(about.OutputWindow, 8);
    Ref<ID3D11Device> device;
    Ref<ID3D11Texture2D> back, one, here;
    if (FAILED(chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device.p))) || FAILED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back.p)))) return -1;
    Ref<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context.p);
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    d.MipLevels = d.ArraySize = 1;
    d.MiscFlags = 0;
    ID3D11Texture2D* from = back.p;
    if (d.SampleDesc.Count > 1) {
        d.SampleDesc = {1, 0};
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        d.CPUAccessFlags = 0;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &one.p))) return -1;
        context->ResolveSubresource(one.p, 0, back.p, 0, d.Format);
        from = one.p;
    }
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (filmRuns() && isWholeFilm(about.OutputWindow, int(d.Width), int(d.Height)) && readable(d.Format)) {
        Later& l = later();
        std::unique_lock<std::mutex> lock(l.mutex);
        context->Flush(); // so that the card goes on with this one while we wait for the last
        l.fetch();
        if (l.prepare(lock, device, context, d)) {
            Later::One* const one = l.free(lock);
            l.context->CopyResource(one->texture, from);
            l.context->Flush();
            one->state = Later::State::Drawn;
            return int(one - l.all);
        }
        if (!device || !context) return -1;
    }
    if (!readable(d.Format)) return -1;
    // Kept with the chain, as to make one takes time, too
    static const GUID ours = {0x5d1f4a0e, 0x2c0b, 0x4e57, {0x9a, 0x61, 0x3b, 0x7e, 0x08, 0xd2, 0xc4, 0x15}};
    UINT size = sizeof here.p;
    if (SUCCEEDED(chain->GetPrivateData(ours, &size, &here.p)) && here.p) {
        D3D11_TEXTURE2D_DESC is;
        here->GetDesc(&is);
        if (memcmp(&is, &d, sizeof d)) std::exchange(here.p, nullptr)->Release();
    } else here.p = nullptr;
    if (!here.p) {
        if (FAILED(device->CreateTexture2D(&d, nullptr, &here.p))) return -1;
        chain->SetPrivateDataInterface(ours, here.p);
    }
    context->CopyResource(here.p, from);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(context->Map(here.p, 0, D3D11_MAP_READ, 0, &m))) return -1;
    keepDrawing(about.OutputWindow, int(d.Width), int(d.Height), [&](uint32_t* to) { readPixels(d, m, to); });
    context->Unmap(here.p, 0);
    return -1;
}

// Nobody sees the window while a film runs, and to present there takes as long as much else. But who asked to be told when the
// next picture can be drawn is only told by that
template <class Show> HRESULT film(IDXGISwapChain* chain, Show show) {
    const int late = copy(chain);
    DXGI_SWAP_CHAIN_DESC about = {};
    const bool known = SUCCEEDED(chain->GetDesc(&about));
    HRESULT r = S_OK;
    if (!known || !filmRuns() || !isWatched(about.OutputWindow) || (about.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)) {
        const FilmClock clock(FilmPart::Show);
        r = show();
    }
    if (known) filmDrawn(about.OutputWindow, late, late >= 0);
    return r;
}
using Present = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1 = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
Present g_present;
Present1 g_present1;
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* c, UINT sync, UINT flags) {
    if (flags & DXGI_PRESENT_TEST) return g_present(c, sync, flags);
    if (filming()) return film(c, [&] { return g_present(c, 0, flags); });
    copy(c);
    return g_present(c, sync, flags);
}
HRESULT STDMETHODCALLTYPE present1(IDXGISwapChain1* c, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    if (flags & DXGI_PRESENT_TEST) return g_present1(c, sync, flags, p);
    if (filming()) return film(c, [&] { return g_present1(c, 0, flags, p); });
    copy(c);
    return g_present1(c, sync, flags, p);
}

// Direct3D 9

void copyNow(IDirect3DDevice9* device, IDirect3DSwapChain9* chain, HWND window) {
    slowDrawing(window, 8);
    Ref<IDirect3DSurface9> back, one, here;
    D3DSURFACE_DESC d;
    if (FAILED(chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back.p)) || FAILED(back->GetDesc(&d))) return;
    IDirect3DSurface9* from = back.p;
    if (d.MultiSampleType != D3DMULTISAMPLE_NONE || (d.Format != D3DFMT_X8R8G8B8 && d.Format != D3DFMT_A8R8G8B8)) {
        d.Format = D3DFMT_X8R8G8B8;
        if (FAILED(device->CreateRenderTarget(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &one.p, nullptr)) || FAILED(device->StretchRect(back.p, nullptr, one.p, nullptr, D3DTEXF_NONE))) return;
        from = one.p;
    }
    D3DLOCKED_RECT l;
    if (FAILED(device->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &here.p, nullptr)) || FAILED(device->GetRenderTargetData(from, here.p)) || FAILED(here->LockRect(&l, nullptr, D3DLOCK_READONLY))) return;
    keepDrawing(window, int(d.Width), int(d.Height), [&](uint32_t* to) { for (UINT y = 0; y < d.Height; ++y) memcpy(to + size_t(y) * d.Width, static_cast<const uint8_t*>(l.pBits) + ptrdiff_t(y) * l.Pitch, size_t(d.Width) * 4); });
    here->UnlockRect();
}
// Once a film runs, that is all: to present it would wait for the screen. Before that it has to be, as only then buffers get a new size
bool copy(IDirect3DDevice9* device, IDirect3DSwapChain9* chain, HWND window) {
    D3DPRESENT_PARAMETERS about = {};
    if (FAILED(chain->GetPresentParameters(&about))) return false;
    if (!window) window = about.hDeviceWindow;
    if (!isWatched(window)) return false;
    copyNow(device, chain, window);
    const bool runs = filmRuns();
    filmDrawn(window);
    return runs;
}
using Present9 = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using Present9Ex = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using PresentChain = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
Present9 g_present9;
Present9Ex g_present9Ex;
PresentChain g_presentChain;
bool copy(IDirect3DDevice9* d, HWND w) {
    Ref<IDirect3DSwapChain9> chain;
    return SUCCEEDED(d->GetSwapChain(0, &chain.p)) && copy(d, chain.p, w);
}
HRESULT STDMETHODCALLTYPE present9(IDirect3DDevice9* d, const RECT* from, const RECT* to, HWND w, const RGNDATA* dirty) {
    if (copy(d, w)) return D3D_OK;
    return g_present9(d, from, to, w, dirty);
}
HRESULT STDMETHODCALLTYPE present9Ex(IDirect3DDevice9Ex* d, const RECT* from, const RECT* to, HWND w, const RGNDATA* dirty, DWORD flags) {
    if (copy(d, w)) return D3D_OK;
    return g_present9Ex(d, from, to, w, dirty, flags);
}
HRESULT STDMETHODCALLTYPE presentChain(IDirect3DSwapChain9* c, const RECT* from, const RECT* to, HWND w, const RGNDATA* dirty, DWORD flags) {
    Ref<IDirect3DDevice9> device;
    if (SUCCEEDED(c->GetDevice(&device.p)) && copy(device.p, c, w)) return D3D_OK;
    return g_presentChain(c, from, to, w, dirty, flags);
}

// All objects of a kind share their table of functions
template <class F> void replace(void* object, size_t slot, F ours, F& theirs) {
    void** table = *static_cast<void***>(object);
    if (table[slot] == reinterpret_cast<void*>(ours)) return;
    DWORD before;
    if (!VirtualProtect(&table[slot], sizeof(void*), PAGE_READWRITE, &before)) return;
    theirs = reinterpret_cast<F>(table[slot]);
    table[slot] = reinterpret_cast<void*>(ours);
    VirtualProtect(&table[slot], sizeof(void*), before, &before);
}
struct Window { // for objects that are only made to find that table
    const HWND w = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
    ~Window() { DestroyWindow(w); }
};
void watchDirect3D11(HMODULE d3d11) {
    const auto make = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!make) return;
    const Window window;
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferDesc.Width = d.BufferDesc.Height = 16;
    d.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 1;
    d.OutputWindow = window.w;
    d.Windowed = TRUE;
    Ref<IDXGISwapChain> chain;
    Ref<ID3D11Device> device;
    if (FAILED(make(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &chain.p, &device.p, nullptr, nullptr))) return;
    replace(chain.p, 8, &present, g_present);
    Ref<IDXGISwapChain1> newer;
    if (SUCCEEDED(chain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&newer.p)))) replace(newer.p, 22, &present1, g_present1);
}
void watchDirect3D9(HMODULE d3d9) {
    const Window window;
    D3DPRESENT_PARAMETERS p = {};
    p.BackBufferWidth = p.BackBufferHeight = 16;
    p.BackBufferFormat = D3DFMT_X8R8G8B8;
    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.hDeviceWindow = window.w;
    p.Windowed = TRUE;
    constexpr DWORD kHow = D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;
    const auto watch = [](IDirect3DDevice9* device) {
        replace(device, 17, &present9, g_present9);
        Ref<IDirect3DSwapChain9> chain;
        if (SUCCEEDED(device->GetSwapChain(0, &chain.p))) replace(chain.p, 3, &presentChain, g_presentChain);
    };
    if (const auto make = reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(d3d9, "Direct3DCreate9"))) {
        Ref<IDirect3D9> d3d;
        Ref<IDirect3DDevice9> device;
        d3d.p = make(D3D_SDK_VERSION);
        if (d3d && SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window.w, kHow, &p, &device.p))) watch(device.p);
    }
    if (const auto make = reinterpret_cast<HRESULT(WINAPI*)(UINT, IDirect3D9Ex**)>(GetProcAddress(d3d9, "Direct3DCreate9Ex"))) {
        Ref<IDirect3D9Ex> d3d;
        Ref<IDirect3DDevice9Ex> device;
        if (SUCCEEDED(make(D3D_SDK_VERSION, &d3d.p)) && SUCCEEDED(d3d->CreateDeviceEx(0, D3DDEVTYPE_HAL, window.w, kHow, &p, nullptr, &device.p))) {
            watch(device.p);
            replace(device.p, 121, &present9Ex, g_present9Ex);
        }
    }
}

// OpenGL. Its functions are those of the component's library, which we do not load ourselves

void copy(HDC dc) {
    const HWND window = WindowFromDC(dc);
    if (!isWatched(window)) return;
    static const HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    if (!gl) return;
    static const auto function = [](const char* name) { return reinterpret_cast<void*>(GetProcAddress(gl, name)); };
    static const auto current = reinterpret_cast<HDC(WINAPI*)()>(function("wglGetCurrentDC"));
    static const auto extra = reinterpret_cast<PROC(WINAPI*)(LPCSTR)>(function("wglGetProcAddress"));
    static const auto get = reinterpret_cast<void(APIENTRY*)(GLenum, GLint*)>(function("glGetIntegerv"));
    static const auto store = reinterpret_cast<void(APIENTRY*)(GLenum, GLint)>(function("glPixelStorei"));
    static const auto readFrom = reinterpret_cast<void(APIENTRY*)(GLenum)>(function("glReadBuffer"));
    static const auto read = reinterpret_cast<void(APIENTRY*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)>(function("glReadPixels"));
    if (!current || !extra || !get || !store || !readFrom || !read || current() != dc) return;
    slowDrawing(window, 8);
    RECT r;
    GetClientRect(window, &r);
    const int width = r.right, height = r.bottom;
    if (width <= 0 || height <= 0) return;

    using Bind = void(APIENTRY*)(GLenum, GLuint);
    const auto bindFrame = reinterpret_cast<Bind>(extra("glBindFramebuffer")), bindBuffer = reinterpret_cast<Bind>(extra("glBindBuffer"));
    constexpr GLenum kReadFrame = 0x8CA8, kReadFrameNow = 0x8CAA, kPack = 0x88EB, kPackNow = 0x88ED, kBgra = 0x80E1;
    constexpr GLenum kStores[] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS};
    GLint frame = 0, buffer = 0, side = GL_BACK, stores[4] = {};
    if (bindFrame) { get(kReadFrameNow, &frame); if (frame) bindFrame(kReadFrame, 0); }
    if (bindBuffer) { get(kPackNow, &buffer); if (buffer) bindBuffer(kPack, 0); }
    get(GL_READ_BUFFER, &side);
    for (int i = 0; i < 4; ++i) { get(kStores[i], &stores[i]); store(kStores[i], i ? 0 : 4); }
    readFrom(GL_BACK);
    keepDrawing(window, width, height, [&](uint32_t* to) {
        read(0, 0, width, height, kBgra, GL_UNSIGNED_BYTE, to);
        for (int y = 0; y < height / 2; ++y) std::swap_ranges(to + size_t(y) * width, to + size_t(y + 1) * width, to + size_t(height - 1 - y) * width); // from the bottom up
    });
    readFrom(GLenum(side));
    for (int i = 0; i < 4; ++i) store(kStores[i], stores[i]);
    if (buffer) bindBuffer(kPack, GLuint(buffer));
    if (frame) bindFrame(kReadFrame, GLuint(frame));
}

} // namespace

BOOL WINAPI swapBuffers(HDC dc) {
    copy(dc);
    const HWND w = filming() ? WindowFromDC(dc) : nullptr;
    const bool runs = filmRuns();
    if (isWatched(w)) filmDrawn(w);
    return isWatched(w) && runs ? TRUE : SwapBuffers(dc); // the screen has no part in a film
}

// DirectDraw. A window that it is told of gets a surface of its own from Wine, and from then on all that is drawn in the window
// goes there, even with the usual functions of Windows, which is how AVS shows its pictures. So those are done once more, for us
namespace {
struct Second { // of such a window
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    uint32_t* pixels = nullptr;
    SIZE size = {};
};
std::mutex g_secondsMutex;
std::map<HWND, Second> g_seconds;
std::atomic<bool> g_anySeconds{false};

void drop(Second& s) {
    if (s.dc) DeleteDC(s.dc);
    if (s.bitmap) DeleteObject(s.bitmap);
    s = {};
}
void addSecond(HWND w) {
    if (!w) return;
    std::lock_guard<std::mutex> lock(g_secondsMutex);
    for (auto i = g_seconds.begin(); i != g_seconds.end();) {
        if (IsWindow(i->first)) { ++i; continue; }
        drop(i->second);
        i = g_seconds.erase(i);
    }
    g_seconds[w];
    g_anySeconds = true;
}
// Once a film runs, those that fill all of it are each drawn on a sheet of their own, so that another thread can read one while the
// component goes on
struct Sheet : Second { HWND window = nullptr; bool used = false; };
Sheet g_sheets[3];
Sheet* g_lastSheet = nullptr; // what is in the window now, unless that is with the rest
std::condition_variable g_sheetsChanged;

bool make(Second& s, SIZE size) {
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* pixels = nullptr;
    s.dc = CreateCompatibleDC(nullptr);
    s.bitmap = CreateDIBSection(s.dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!s.bitmap) { drop(s); return false; }
    SelectObject(s.dc, s.bitmap);
    s.pixels = static_cast<uint32_t*>(pixels);
    s.size = size;
    return true;
}
struct Again { bool drawn = false; int sheet = -1; }; // drawn: that was most of the window
template <class Draw> Again drawAgain(HWND w, HDC dc, int x, int y, int width, int height, bool replaces, Draw draw) { // replaces: whatever was there
    std::unique_lock<std::mutex> lock(g_secondsMutex);
    if (filming()) g_seconds[w]; // to notice when they draw
    const auto found = g_seconds.find(w);
    if (found == g_seconds.end()) return {};
    Second& s = found->second;
    RECT r;
    GetClientRect(w, &r);
    if (r.right <= 0 || r.bottom <= 0) return {};
    if (!s.bitmap || s.size.cx != r.right || s.size.cy != r.bottom) {
        drop(s);
        if (!make(s, {r.right, r.bottom})) return {};
    }
    POINT p[] = {{x, y}, {x + width, y + height}};
    LPtoDP(dc, p, 2);
    if (filmRuns() && isWholeFilm(w, s.size.cx, s.size.cy)) {
        const bool all = replaces && std::min(p[0].x, p[1].x) <= 0 && std::min(p[0].y, p[1].y) <= 0 && std::max(p[0].x, p[1].x) >= r.right && std::max(p[0].y, p[1].y) >= r.bottom;
        Sheet* on = nullptr;
        if (all) g_sheetsChanged.wait(lock, [&] { for (auto& o : g_sheets) if (!o.used) on = &o; return on != nullptr; });
        if (on && (on->size.cx != s.size.cx || on->size.cy != s.size.cy)) { drop(*on); if (!make(*on, s.size)) on = nullptr; }
        if (on) {
            SetStretchBltMode(on->dc, GetStretchBltMode(dc));
            draw(on->dc, int(p[0].x), int(p[0].y), int(p[1].x - p[0].x), int(p[1].y - p[0].y));
            GdiFlush();
            on->used = true;
            on->window = w;
            g_lastSheet = on;
            return {true, int(on - g_sheets)};
        }
    }
    if (g_lastSheet && g_lastSheet->window == w) { // this one draws on that
        const Sheet& last = *std::exchange(g_lastSheet, nullptr);
        if (last.size.cx == s.size.cx && last.size.cy == s.size.cy) memcpy(s.pixels, last.pixels, size_t(s.size.cx) * s.size.cy * 4);
    }
    SetStretchBltMode(s.dc, GetStretchBltMode(dc));
    draw(s.dc, int(p[0].x), int(p[0].y), int(p[1].x - p[0].x), int(p[1].y - p[0].y));
    GdiFlush();
    keepDrawing(w, s.size.cx, s.size.cy, [&](uint32_t* to) { memcpy(to, s.pixels, size_t(s.size.cx) * s.size.cy * 4); });
    RECT done = {std::min(p[0].x, p[1].x), std::min(p[0].y, p[1].y), std::max(p[0].x, p[1].x), std::max(p[0].y, p[1].y)};
    IntersectRect(&done, &done, &r);
    return 2.0 * (done.right - done.left) * (done.bottom - done.top) > double(r.right) * r.bottom ? Again{true} : Again{};
}
template <class Draw> void again(HDC dc, int x, int y, int width, int height, DWORD how, Draw draw) {
    if (!g_anySeconds && !filming()) return;
    const HWND w = WindowFromDC(dc);
    const Again a = isWatched(w) ? drawAgain(w, dc, x, y, width, height, how == SRCCOPY, draw) : Again{};
    if (a.drawn && !filming()) slowDrawing(w, 8); // some draw as fast as they can
    if (a.drawn) filmDrawn(w, a.sheet < 0 ? -1 : kWindowDrawings + a.sheet);
}
// Once a film runs and we have its pictures from here, nobody sees the window, and to draw there takes as long as all the rest
bool onlyFilmed(HDC dc) { return filmRuns() && !filmNeedsLook() && isWatched(WindowFromDC(dc)); }

// Who goes full screen may ask for its window to be left alone. Wine makes it as large as the screen all the same, so AVS hears of
// a new size half way, waits to be told of the last one, and shows nothing more. It hears of it afterwards instead
thread_local HWND t_alone = nullptr; // was asked for, by the thread of the window
thread_local bool t_changing = false, t_held = false;
thread_local WPARAM t_heldHow = 0;
thread_local LPARAM t_heldSize = 0;
LRESULT CALLBACK hold(HWND w, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (m == WM_SIZE && t_changing && w == t_alone) { t_held = true; t_heldHow = wp; t_heldSize = lp; return 0; }
    if (m == WM_NCDESTROY) { RemoveWindowSubclass(w, &hold, id); if (w == t_alone) t_alone = nullptr; }
    return DefSubclassProc(w, m, wp, lp);
}
template <class Change> HRESULT quietly(Change change) {
    if (!t_alone || t_changing) return change();
    t_changing = true;
    const HRESULT r = change();
    t_changing = false;
    if (std::exchange(t_held, false)) PostMessageW(t_alone, WM_SIZE, t_heldHow, t_heldSize);
    return r;
}
template <class Change> HRESULT cooperateWith(HWND w, DWORD how, Change change) {
    if (how & DDSCL_FULLSCREEN) {
        const bool alone = w && (how & DDSCL_NOWINDOWCHANGES) && GetWindowThreadProcessId(w, nullptr) == GetCurrentThreadId();
        t_alone = alone && SetWindowSubclass(w, &hold, 1, 0) ? w : nullptr;
    }
    const HRESULT r = quietly(change);
    if (SUCCEEDED(r)) addSecond(w);
    return r;
}

// Slots 20 and 21 in all versions of it
using Cooperate = HRESULT(STDMETHODCALLTYPE*)(void*, HWND, DWORD);
using SetMode = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DWORD, DWORD);
using SetMode7 = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, DWORD, DWORD, DWORD, DWORD);
Cooperate g_cooperate, g_cooperate7;
SetMode g_setMode;
SetMode7 g_setMode7;
HRESULT STDMETHODCALLTYPE cooperate(void* d, HWND w, DWORD how) { return cooperateWith(w, how, [&] { return g_cooperate(d, w, how); }); }
HRESULT STDMETHODCALLTYPE cooperate7(void* d, HWND w, DWORD how) { return cooperateWith(w, how, [&] { return g_cooperate7(d, w, how); }); }
HRESULT STDMETHODCALLTYPE setMode(void* d, DWORD w, DWORD h, DWORD bits) { return quietly([&] { return g_setMode(d, w, h, bits); }); }
HRESULT STDMETHODCALLTYPE setMode7(void* d, DWORD w, DWORD h, DWORD bits, DWORD rate, DWORD how) { return quietly([&] { return g_setMode7(d, w, h, bits, rate, how); }); }
template <class F> F ofDirectDraw(const char* name) { return reinterpret_cast<F>(GetProcAddress(GetModuleHandleW(L"ddraw.dll"), name)); }
} // namespace

// The component is linked with that library, so it is there
HRESULT WINAPI directDraw(GUID* which, void** out, IUnknown* outer) {
    const HRESULT r = ofDirectDraw<decltype(&directDraw)>("DirectDrawCreate")(which, out, outer);
    if (SUCCEEDED(r)) { replace(*out, 20, &cooperate, g_cooperate); replace(*out, 21, &setMode, g_setMode); }
    return r;
}
HRESULT WINAPI directDraw7(GUID* which, void** out, REFIID kind, IUnknown* outer) {
    const HRESULT r = ofDirectDraw<decltype(&directDraw7)>("DirectDrawCreateEx")(which, out, kind, outer);
    if (SUCCEEDED(r)) { replace(*out, 20, &cooperate7, g_cooperate7); replace(*out, 21, &setMode7, g_setMode7); }
    return r;
}
BOOL WINAPI copyBits(HDC to, int x, int y, int w, int h, HDC from, int fromX, int fromY, DWORD how) {
    const BOOL done = onlyFilmed(to) || BitBlt(to, x, y, w, h, from, fromX, fromY, how);
    if (done) again(to, x, y, w, h, how, [&](HDC dc, int ax, int ay, int aw, int ah) { BitBlt(dc, ax, ay, aw, ah, from, fromX, fromY, how); });
    return done;
}
BOOL WINAPI stretchBits(HDC to, int x, int y, int w, int h, HDC from, int fromX, int fromY, int fromW, int fromH, DWORD how) {
    const BOOL done = onlyFilmed(to) || StretchBlt(to, x, y, w, h, from, fromX, fromY, fromW, fromH, how);
    if (done) again(to, x, y, w, h, how, [&](HDC dc, int ax, int ay, int aw, int ah) { StretchBlt(dc, ax, ay, aw, ah, from, fromX, fromY, fromW, fromH, how); });
    return done;
}
int WINAPI stretchPixels(HDC to, int x, int y, int w, int h, int fromX, int fromY, int fromW, int fromH, const void* pixels, const BITMAPINFO* about, UINT use, DWORD how) {
    const int done = onlyFilmed(to) ? std::abs(fromH) : StretchDIBits(to, x, y, w, h, fromX, fromY, fromW, fromH, pixels, about, use, how);
    if (done) again(to, x, y, w, h, how, [&](HDC dc, int ax, int ay, int aw, int ah) { StretchDIBits(dc, ax, ay, aw, ah, fromX, fromY, fromW, fromH, pixels, about, use, how); });
    return done;
}

// To see what is presented, we need an object of each kind, and making it loads the driver of the graphics card: over 100 MB
// with some. Many components are only linked with Direct3D and hardly ever use it. All ways to it, Direct2D included, begin with
// Wine's own library, so we wait for that. Should a version of Wine call it something else, or a library have been
// loaded after we looked, we do not wait.
namespace {
struct Way {
    const wchar_t* library; // which has to be loaded
    const wchar_t* maker;   // which calls Wine's
    void (*watch)(HMODULE);
    void* (__cdecl* begin)(DWORD);
    void* (__cdecl* wines)(DWORD) = nullptr; // once we wait
    std::atomic<bool> begun{false}, watched{false};
    void watchNow() { if (const HMODULE m = GetModuleHandleW(library); m && !watched.exchange(true)) watch(m); }
    void* start(DWORD flags) {
        void* const made = wines(flags);
        begun = true;
        if (g_watched) watchNow(); // before anything can be presented, as some draw only once
        return made;
    }
};
template <int n> void* __cdecl begin(DWORD flags);
Way g_ways[] = {{L"d3d11.dll", L"dxgi.dll", &watchDirect3D11, &begin<0>}, {L"d3d9.dll", L"d3d9.dll", &watchDirect3D9, &begin<1>}};
template <int n> void* __cdecl begin(DWORD flags) { return g_ways[n].start(flags); }
} // namespace

void awaitDrawing() {
    for (auto& w : g_ways) {
        const HMODULE m = w.wines ? nullptr : GetModuleHandleW(w.maker);
        // Ours may be called at once, so it has to know theirs before
        if (const HMODULE d3d = m ? GetModuleHandleW(L"wined3d.dll") : nullptr) w.wines = reinterpret_cast<void* (__cdecl*)(DWORD)>(GetProcAddress(d3d, "wined3d_create"));
        if (w.wines && m && !replaceImport(m, "wined3d.dll", "wined3d_create", reinterpret_cast<void*>(w.begin))) w.wines = nullptr;
    }
}
void watchDrawing(HWND window) {
    g_watched = window;
    for (auto& w : g_ways) if (!w.wines || w.begun) w.watchNow();
}

void addDrawing(HWND window, HDC to) {
    { const Pace lock; ++g_looks; }
    WakeAllConditionVariable(&g_paceChanged);
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto i = g_pictures.begin(); i != g_pictures.end();) {
        const HWND w = i->first;
        const Picture& p = i->second;
        if (!IsWindow(w)) { i = g_pictures.erase(i); continue; }
        ++i;
        if (p.pixels.empty()) continue;
        if (!IsWindowVisible(w) || (w != window && !IsChild(window, w))) continue;
        RECT inside, seen;
        GetClientRect(w, &inside);
        MapWindowPoints(w, window, reinterpret_cast<POINT*>(&inside), 2);
        seen = inside;
        for (HWND up = w; up != window && (up = GetParent(up));) { // what its parents leave of it
            RECT r;
            GetClientRect(up, &r);
            MapWindowPoints(up, window, reinterpret_cast<POINT*>(&r), 2);
            IntersectRect(&seen, &seen, &r);
        }
        if (IsRectEmpty(&seen)) continue;
        const int saved = SaveDC(to);
        IntersectClipRect(to, seen.left, seen.top, seen.right, seen.bottom);
        BITMAPINFO info = {};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), p.width, -p.height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        StretchDIBits(to, inside.left, inside.top, inside.right - inside.left, inside.bottom - inside.top, 0, 0, p.width, p.height, p.pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
        RestoreDC(to, saved);
    }
}

bool isWholeFilm(HWND w, int width, int height) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return w == g_whole && g_wholeSize.cx == width && g_wholeSize.cy == height && g_pictures.size() == 1;
}
bool fetchDrawing() {
    std::lock_guard<std::mutex> lock(later().mutex);
    return later().fetch();
}
void readDrawing(int which, uint32_t* to) {
    if (which >= kWindowDrawings) {
        Sheet& s = g_sheets[which - kWindowDrawings];
        if (to) {
            const FilmClock clock(FilmPart::Copy);
            memcpy(to, s.pixels, size_t(s.size.cx) * s.size.cy * 4);
        }
        { std::lock_guard<std::mutex> lock(g_secondsMutex); s.used = false; }
        g_sheetsChanged.notify_all();
        return;
    }
    if (which >= kVulkanDrawings) return readVulkan(which - kVulkanDrawings, to);
    Later& l = later();
    if (to) {
        const FilmClock clock(FilmPart::Copy);
        readPixels(l.about, l.all[which].map, to); // nobody else has it now
    }
    { std::lock_guard<std::mutex> lock(l.mutex); auto& state = l.all[which].state; state = state == Later::State::Drawn ? Later::State::Free : Later::State::Read; }
    l.changed.notify_all();
}
std::vector<uint32_t> wholeDrawing(HWND window, SIZE size) {
    {
        // Nearly always one picture that fills all
        std::lock_guard<std::mutex> lock(g_mutex);
        RECT r;
        g_whole = nullptr;
        if (g_pictures.size() == 1 && IsWindow(g_pictures.begin()->first)) {
            auto& [w, p] = *g_pictures.begin();
            GetClientRect(w, &r);
            MapWindowPoints(w, window, reinterpret_cast<POINT*>(&r), 2);
            if (!r.left && !r.top && r.right == size.cx && r.bottom == size.cy && p.width == size.cx && p.height == size.cy && !p.pixels.empty()) {
                g_whole = w;
                g_wholeSize = size;
                return std::move(p.pixels); // each of them is asked for once
            }
        }
    }
    std::vector<uint32_t> out;
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* pixels = nullptr;
    const HDC dc = CreateCompatibleDC(nullptr);
    if (const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0)) {
        const HGDIOBJ old = SelectObject(dc, bitmap);
        addDrawing(window, dc);
        GdiFlush();
        out = newPixels(size_t(size.cx) * size.cy);
        memcpy(out.data(), pixels, out.size() * 4);
        SelectObject(dc, old);
        DeleteObject(bitmap);
    }
    DeleteDC(dc);
    return out;
}
