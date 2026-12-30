// Visualisations that draw in each of the ways that real ones do. All fill themselves with a colour: green is the kind,
// blue the loudness of what is heard (255 is full scale), red changes with each picture.
#include <cmath>
#include <SDK/foobar2000.h>
#include <SDK/contextmenu_manager.h>
#include <SDK/genrand.h>
#include <SDK/library_manager.h>
#include <SDK/menu.h>
#include <SDK/playlist.h>
#include <SDK/ui.h>
#include <SDK/ui_element_typable_window_manager.h>
#include <SDK/ui_element.h>
#include <SDK/vis.h>
#include <windows.h>
#include <commctrl.h>
#include <d2d1.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d9.h>
#include <ddraw.h>
#include <GL/gl.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>
#include "../vulkan.h"

namespace {

GUID id(unsigned char n) { return {0x2a7be0f1, 0x91c3, 0x4d57, {0xb0, 0x4e, 0x13, 0x8f, 0x60, 0x2c, 0xd9, n}}; }

struct Painter {
    virtual ~Painter() = default;
    virtual void fill(HWND w, float r, float g, float b) = 0;
};
void check(HRESULT r) { if (FAILED(r)) throw pfc::exception(pfc::format("drawing failed: ", pfc::format_hex(unsigned(r)))); }
template <class T> struct Ref { T* p = nullptr; ~Ref() { if (p) p->Release(); } T* operator->() const { return p; } T** put() { if (p) p->Release(); p = nullptr; return &p; } };
SIZE sizeOf(HWND w) { RECT r; GetClientRect(w, &r); return {std::max(r.right, 1L), std::max(r.bottom, 1L)}; }

struct Gdi : Painter {
    void fill(HWND w, float r, float g, float b) override {
        const HDC dc = GetDC(w);
        RECT all;
        GetClientRect(w, &all);
        const HBRUSH brush = CreateSolidBrush(RGB(r * 255 + .5f, g * 255 + .5f, b * 255 + .5f));
        FillRect(dc, &all, brush);
        DeleteObject(brush);
        ReleaseDC(w, dc);
    }
};
struct Direct2D : Painter {
    Ref<ID2D1Factory> factory;
    Ref<ID2D1HwndRenderTarget> target;
    void fill(HWND w, float r, float g, float b) override {
        const SIZE s = sizeOf(w);
        const auto size = D2D1::SizeU(UINT32(s.cx), UINT32(s.cy));
        if (!factory.p) check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
        if (!target.p) check(factory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), D2D1::HwndRenderTargetProperties(w, size, D2D1_PRESENT_OPTIONS_IMMEDIATELY), target.put()));
        else if (const auto now = target->GetPixelSize(); now.width != size.width || now.height != size.height) check(target->Resize(size));
        target->BeginDraw();
        target->Clear(D2D1::ColorF(r, g, b));
        check(target->EndDraw());
    }
};
// The second loop is one that Wine's compiler would never be done with. It is to come back all the same, with whatever result
void compileSome() {
    const auto compile = [](const char* body, ID3DBlob** code) {
        const std::string all = std::string("Texture2D t : register(t0); SamplerState s : register(s0); float4 main(float4 at : SV_Position, float2 uv : TEXCOORD0) : SV_Target { float3 sum = 0; ") + body + " return float4(sum, 1); }";
        Ref<ID3DBlob> errors;
        return D3DCompile(all.data(), all.size(), nullptr, nullptr, nullptr, "main", "ps_4_0", 0, 0, code, errors.put());
    };
    Ref<ID3DBlob> easy, hard, wrong;
    check(compile("sum = t.Sample(s, uv).xyz;", easy.put()));
    if (!easy.p || easy->GetBufferSize() < 4 || memcmp(easy->GetBufferPointer(), "DXBC", 4)) check(E_FAIL);
    if (SUCCEEDED(compile("sum = nothing;", wrong.put()))) check(E_FAIL);
    ULONGLONG before = GetTickCount64();
    while (GetTickCount64() - before < 1500) check(compile("sum = t.Sample(s, uv).xyz;", easy.put())); // none of many is taken for one that lasts too long
    before = GetTickCount64();
    compile("for (int i = 0; i < 24; ++i) { float3 c = t.Sample(s, uv + i * 0.01).xyz; if (c.x > 0.5) sum += c; else sum -= c * 0.1; sum = lerp(sum, c, 0.1); }", hard.put());
    if (GetTickCount64() - before > 30000) check(E_FAIL);
    check(compile("sum = t.Sample(s, uv * 2).xyz;", easy.put())); // and the next is compiled again
}

struct Compiling : Gdi {
    bool done = false;
    void fill(HWND w, float r, float g, float b) override {
        if (!done) { done = true; compileSome(); }
        Gdi::fill(w, r, g, b);
    }
};
struct Direct3D11 : Painter {
    Ref<ID3D11Device> device;
    Ref<ID3D11DeviceContext> context;
    Ref<IDXGISwapChain> chain;
    SIZE size = {};
    void fill(HWND w, float r, float g, float b) override {
        const SIZE s = sizeOf(w);
        if (!chain.p) {
            DXGI_SWAP_CHAIN_DESC d = {};
            d.BufferDesc = {UINT(s.cx), UINT(s.cy), {0, 0}, DXGI_FORMAT_R8G8B8A8_UNORM, {}, {}};
            d.SampleDesc.Count = 1;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.BufferCount = 2;
            d.OutputWindow = w;
            d.Windowed = TRUE;
            d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            check(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d, chain.put(), device.put(), nullptr, context.put()));
        } else if (s.cx != size.cx || s.cy != size.cy) check(chain->ResizeBuffers(0, UINT(s.cx), UINT(s.cy), DXGI_FORMAT_UNKNOWN, 0));
        size = s;
        Ref<ID3D11Texture2D> back;
        Ref<ID3D11RenderTargetView> view;
        check(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(back.put())));
        check(device->CreateRenderTargetView(back.p, nullptr, view.put()));
        const float colour[] = {r, g, b, 1};
        context->ClearRenderTargetView(view.p, colour);
        check(chain->Present(0, 0));
    }
};
struct Direct3D9 : Painter {
    Ref<IDirect3D9> d3d;
    Ref<IDirect3DDevice9> device;
    SIZE size = {};
    void fill(HWND w, float r, float g, float b) override {
        const SIZE s = sizeOf(w);
        D3DPRESENT_PARAMETERS p = {};
        p.BackBufferWidth = UINT(s.cx); p.BackBufferHeight = UINT(s.cy);
        p.BackBufferFormat = D3DFMT_X8R8G8B8;
        p.BackBufferCount = 1;
        p.SwapEffect = D3DSWAPEFFECT_DISCARD;
        p.hDeviceWindow = w;
        p.Windowed = TRUE;
        p.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        if (!d3d.p) d3d.p = Direct3DCreate9(D3D_SDK_VERSION);
        if (!d3d.p) throw pfc::exception("no Direct3D 9");
        if (!device.p) check(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &p, device.put()));
        else if (s.cx != size.cx || s.cy != size.cy) check(device->Reset(&p));
        size = s;
        check(device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_COLORVALUE(r, g, b, 1), 1, 0));
        check(device->Present(nullptr, nullptr, nullptr, nullptr));
    }
};
struct OpenGl : Painter {
    HDC dc = nullptr;
    HGLRC context = nullptr;
    HWND window = nullptr;
    ~OpenGl() { wglMakeCurrent(nullptr, nullptr); if (context) wglDeleteContext(context); if (dc) ReleaseDC(window, dc); }
    void fill(HWND w, float r, float g, float b) override {
        if (!context) {
            window = w;
            dc = GetDC(w);
            PIXELFORMATDESCRIPTOR f = {sizeof f, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24};
            if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &f), &f) || !(context = wglCreateContext(dc))) throw pfc::exception("no OpenGL");
        }
        wglMakeCurrent(dc, context);
        const SIZE s = sizeOf(w);
        glViewport(0, 0, s.cx, s.cy);
        glClearColor(r, g, b, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        SwapBuffers(dc);
    }
};
struct Vulkan : Painter { // found by name, as most do
    using Find = vulkan::Function(WINAPI*)(vulkan::Object, const char*);
    Find ofInstance = nullptr, ofDevice = nullptr;
    vulkan::Object instance = nullptr, physical = nullptr, device = nullptr, queue = nullptr, commands = nullptr;
    vulkan::Handle surface = 0, chain = 0, pool = 0, got = 0, done = 0;
    std::vector<vulkan::Handle> images;
    SIZE size = {};

    static void ok(vulkan::Result r) { if (r < 0) throw pfc::exception(pfc::format("Vulkan failed: ", int(r))); }
    template <class... A> void in(const char* name, A... a) { ok(reinterpret_cast<vulkan::Result(WINAPI*)(A...)>(ofInstance(instance, name))(a...)); }
    template <class... A> void on(const char* name, A... a) { ok(reinterpret_cast<vulkan::Result(WINAPI*)(A...)>(ofDevice(device, name))(a...)); }
    template <class... A> void just(const char* name, A... a) { reinterpret_cast<void(WINAPI*)(A...)>(ofDevice(device, name))(a...); }
    static const void* none() { return nullptr; }

    void start(HWND w) {
        const HMODULE library = LoadLibraryW(L"vulkan-1.dll");
        ofInstance = library ? reinterpret_cast<Find>(GetProcAddress(library, "vkGetInstanceProcAddr")) : nullptr;
        if (!ofInstance) throw pfc::exception("no Vulkan");
        const char* const need[] = {"VK_KHR_surface", "VK_KHR_win32_surface"}, *const chains = "VK_KHR_swapchain";
        const vulkan::ApplicationInfo application{0, nullptr, "fixture", 1, nullptr, 0, 1u << 22};
        const vulkan::InstanceInfo info{1, nullptr, 0, &application, 0, nullptr, 2, need};
        in("vkCreateInstance", &info, none(), &instance);
        ofDevice = reinterpret_cast<Find>(ofInstance(instance, "vkGetDeviceProcAddr"));
        uint32_t one = 1;
        in("vkEnumeratePhysicalDevices", instance, &one, &physical);
        if (!one) throw pfc::exception("no device for Vulkan");
        const vulkan::SurfaceInfo about{1000009000, nullptr, 0, core_api::get_my_instance(), w};
        in("vkCreateWin32SurfaceKHR", instance, &about, none(), &surface);
        const float priority = 1;
        const vulkan::DeviceQueueInfo queues{2, nullptr, 0, 0, 1, &priority};
        const vulkan::DeviceInfo wanted{3, nullptr, 0, 1, &queues, 0, nullptr, 1, &chains, nullptr};
        in("vkCreateDevice", physical, &wanted, none(), &device);
        just("vkGetDeviceQueue", device, 0u, 0u, &queue);
        const vulkan::PoolInfo pools{vulkan::kPool, nullptr, 2, 0};
        on("vkCreateCommandPool", device, &pools, none(), &pool);
        const vulkan::CommandsInfo buffers{vulkan::kCommands, nullptr, pool, 0, 1};
        on("vkAllocateCommandBuffers", device, &buffers, &commands);
        const vulkan::PlainInfo semaphore{vulkan::kSemaphore, nullptr, 0};
        on("vkCreateSemaphore", device, &semaphore, none(), &got);
        on("vkCreateSemaphore", device, &semaphore, none(), &done);
    }
    void sized(const SIZE& s) {
        uint32_t seen = 0; // asked for, as one must before a chain is made
        in("vkGetPhysicalDeviceSurfaceSupportKHR", physical, 0u, surface, &seen);
        std::vector<uint32_t> about(64);
        in("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", physical, surface, about.data());
        uint32_t count = 16;
        vulkan::SurfaceFormat formats[16] = {};
        in("vkGetPhysicalDeviceSurfaceFormatsKHR", physical, surface, &count, formats);
        const auto* plain = std::find_if(formats, formats + count, [](auto& f) { return f.format == 44 || f.format == 37; });
        if (plain == formats + count) throw pfc::exception("no format for Vulkan");
        const vulkan::ChainInfo info{1000001000, nullptr, 0, surface, std::max(2u, about[0]), plain->format, plain->space, uint32_t(s.cx), uint32_t(s.cy), 1, 0x12, 0, 0, nullptr, 1, 1, 2, 1, chain};
        vulkan::Handle now = 0;
        on("vkCreateSwapchainKHR", device, &info, none(), &now);
        if (chain) just("vkDestroySwapchainKHR", device, chain, none());
        chain = now;
        on("vkGetSwapchainImagesKHR", device, chain, &count, static_cast<vulkan::Handle*>(nullptr));
        images.resize(count);
        on("vkGetSwapchainImagesKHR", device, chain, &count, images.data());
        size = s;
    }
    void fill(HWND w, float r, float g, float b) override {
        if (!instance) start(w);
        const SIZE s = sizeOf(w);
        if (!chain || s.cx != size.cx || s.cy != size.cy) { on("vkDeviceWaitIdle", device); sized(s); }
        uint32_t n = 0;
        on("vkAcquireNextImageKHR", device, chain, ~uint64_t(0), got, vulkan::Handle(0), &n);
        const vulkan::BeginInfo begin{vulkan::kBegin, nullptr, 1, nullptr};
        on("vkBeginCommandBuffer", commands, &begin);
        const auto turn = [&](uint32_t from, uint32_t to, uint32_t before, uint32_t after) {
            const vulkan::ImageBarrier i{vulkan::kImageBarrier, nullptr, from, to, before, after, UINT32_MAX, UINT32_MAX, images[n], 1, 0, 1, 0, 1};
            just("vkCmdPipelineBarrier", commands, vulkan::kAllCommands, vulkan::kAllCommands, 0u, 0u, none(), 0u, none(), 1u, &i);
        };
        turn(0, 0x1000, 0, 7);
        const float colour[] = {r, g, b, 1};
        const vulkan::ImageRange all{1, 0, 1, 0, 1};
        just("vkCmdClearColorImage", commands, images[n], 7u, &colour[0], 1u, &all);
        turn(0x1000, 0, 7, vulkan::kPresented);
        on("vkEndCommandBuffer", commands);
        const uint32_t stage = vulkan::kAllCommands;
        const vulkan::SubmitInfo submit{vulkan::kSubmit, nullptr, 1, &got, &stage, 1, &commands, 1, &done};
        on("vkQueueSubmit", queue, 1u, &submit, vulkan::Handle(0));
        const vulkan::PresentInfo present{1000001001, nullptr, 1, &done, 1, &chain, &n, nullptr};
        on("vkQueuePresentKHR", queue, &present);
        on("vkQueueWaitIdle", queue);
    }
};
// As AVS does: into a picture of DirectDraw, and from there with a function of Windows
struct DirectDraw : Painter {
    Ref<IDirectDraw> draw;
    Ref<IDirectDrawSurface> picture;
    void fill(HWND w, float r, float g, float b) override {
        if (!draw.p) {
            check(DirectDrawCreate(nullptr, draw.put(), nullptr));
            check(draw->SetCooperativeLevel(w, DDSCL_NORMAL | DDSCL_NOWINDOWCHANGES));
            DDSURFACEDESC d = {sizeof d};
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            d.dwWidth = d.dwHeight = 32;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
            check(draw->CreateSurface(&d, picture.put(), nullptr));
        }
        HDC from = nullptr;
        check(picture->GetDC(&from));
        const RECT all = {0, 0, 32, 32};
        const HBRUSH brush = CreateSolidBrush(RGB(r * 255 + .5f, g * 255 + .5f, b * 255 + .5f));
        FillRect(from, &all, brush);
        DeleteObject(brush);
        const SIZE s = sizeOf(w);
        const HDC to = GetDC(w);
        StretchBlt(to, 0, 0, s.cx, s.cy, from, 0, 0, 32, 32, SRCCOPY);
        ReleaseDC(w, to);
        picture->ReleaseDC(from);
    }
};
const char* const kNames[] = {"Fixture GDI", "Fixture Direct2D", "Fixture Direct3D 11", "Fixture Direct3D 9", "Fixture OpenGL", "Fixture Vulkan", "Fixture facts", "Fixture DirectDraw"}; // "facts" is no visualisation; the last has a thread of its own

class Instance : public ui_element_instance {
    const int kind_;
    HWND window_, drawn_ = nullptr;
    HANDLE thread_ = nullptr;
    std::unique_ptr<Painter> painter_;
    visualisation_stream_v3::ptr stream_;
    unsigned pictures_ = 0, menus_ = 0, sizes_ = 0;
    uint8_t choice_ = 0;
    bool locked_ = false; // the setting, which makes it as red as that
    bool failed_ = false;

    void draw() {
        if (failed_) return;
        double now = 0, loud = 0;
        audio_chunk_impl c;
        if (stream_->get_absolute_time(now) && stream_->get_chunk_absolute(c, now - 0.02, 0.02)) loud = c.get_peak();
        if (loud > 0) { // and the notes: a steady value is all in the lowest one
            audio_chunk_impl s;
            if (!stream_->get_spectrum_absolute(s, now - 0.05, 1024) || s.get_sample_count() != 512 || s.get_channels() != c.get_channels() || std::abs(s.get_data()[0] - loud) > 0.02 || s.get_data()[c.get_channels() * 20] > 0.01) loud = 1;
        }
        const float red = choice_ ? choice_ / 255.f : (++pictures_ % 2 ? 0.f : 1.f);
        try { painter_->fill(drawn_, red, float(40 + kind_ % 6 * 40) / 255, float(loud)); }
        catch (std::exception const& e) { failed_ = true; fprintf(stderr, "%s: %s\n", kNames[kind_], e.what()); }
    }
    // As AVS does, which may not hear of a new size before that is done, but has to afterwards. Red says how it went
    void fillScreen() {
        Ref<IDirectDraw> screen;
        const LONG style = GetWindowLongW(drawn_, GWL_STYLE);
        SetWindowLongW(drawn_, GWL_STYLE, LONG(WS_POPUP | WS_VISIBLE));
        const HWND parent = SetParent(drawn_, nullptr);
        try {
            check(DirectDrawCreate(nullptr, screen.put(), nullptr));
            sizes_ = 0;
            check(screen->SetCooperativeLevel(drawn_, DDSCL_FULLSCREEN | DDSCL_EXCLUSIVE | DDSCL_NOWINDOWCHANGES));
            check(screen->SetDisplayMode(DWORD(GetSystemMetrics(SM_CXSCREEN)), DWORD(GetSystemMetrics(SM_CYSCREEN)), 32));
            const unsigned early = sizes_;
            MSG m;
            while (PeekMessageW(&m, drawn_, WM_SIZE, WM_SIZE, PM_REMOVE)) DispatchMessageW(&m);
            choice_ = early ? 70 : sizes_ ? 60 : 80;
            check(screen->SetCooperativeLevel(drawn_, DDSCL_NORMAL));
        } catch (std::exception const& e) { choice_ = 90; fprintf(stderr, "full screen: %s\n", e.what()); }
        SetParent(drawn_, parent);
        SetWindowLongW(drawn_, GWL_STYLE, style);
    }
    static HMENU menu() {
        const HMENU m = CreatePopupMenu(), more = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"&Moving");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(more, MF_STRING, 100, L"Dark");
        AppendMenuW(more, MF_STRING, 200, L"Bright");
        AppendMenuW(m, MF_POPUP, UINT_PTR(more), L"Red");
        AppendMenuW(m, MF_STRING | MF_GRAYED, 2, L"Nothing");
        return m;
    }
    static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
        if (m == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto* self = reinterpret_cast<Instance*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (m == WM_TIMER && self) { if (self->thread_) { const SIZE s = sizeOf(self->window_); MoveWindow(w, 0, 0, s.cx, s.cy, FALSE); } self->draw(); return 0; }
        if (m == WM_KEYDOWN && wp == VK_SPACE && self) { self->choice_ = 50; return 0; }
        if (m == WM_KEYDOWN && wp == VK_PAUSE && self) { // as with a preset that takes too long
            FILE* preset = nullptr;
            if (!_wfopen_s(&preset, L"Z:\\tmp\\stands still.milk", L"rb")) fclose(preset);
            Sleep(7000);
            return 0;
        }
        if (m == WM_KEYDOWN && wp == VK_RETURN && self && self->thread_) { self->fillScreen(); return 0; }
        if (m == WM_SIZE && self) { ++self->sizes_; return 0; }
        if (m == WM_ERASEBKGND) return 1;
        if (m == WM_PAINT) { ValidateRect(w, nullptr); return 0; }
        if (m == WM_KEYDOWN && wp == VK_SCROLL && self) { self->locked_ = GetKeyState(VK_SCROLL) & 1; return 0; } // as MilkDrop does
        if (m == WM_INITMENUPOPUP && self) { CheckMenuItem(HMENU(wp), self->choice_ ? self->choice_ : 1, MF_CHECKED); if (self->locked_) CheckMenuItem(HMENU(wp), 2, MF_CHECKED); return 0; }
        if (m == WM_COMMAND && self) { self->choice_ = uint8_t(LOWORD(wp) == 1 ? 0 : LOWORD(wp)); return 0; }
        if (m == WM_CONTEXTMENU && self) {
            const HMENU all = menu();
            POINT p = {LOWORD(lp), HIWORD(lp)}; // without their sign, as some do
            if (self->kind_ == 0 && self->menus_++) GetCursorPos(&p); // or so
            MONITORINFO info = {sizeof info};
            if (!GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &info)) return 0;
            fprintf(stderr, "its screen begins at %ld,%ld\n", info.rcMonitor.left, info.rcMonitor.top);
            TrackPopupMenu(all, TPM_RIGHTBUTTON, p.x, p.y, 0, w, nullptr);
            DestroyMenu(all);
            return 0;
        }
        return DefWindowProcW(w, m, wp, lp);
    }

public:
    Instance(int kind, HWND parent, ui_element_config::ptr config) : kind_(kind) {
        static const ATOM once = [] {
            WNDCLASSW c = {};
            c.lpfnWndProc = proc;
            c.hInstance = core_api::get_my_instance();
            c.lpszClassName = L"FixtureVisual";
            return RegisterClassW(&c);
        }();
        (void)once;
        if (config->get_data_size() == 1) choice_ = *static_cast<const uint8_t*>(config->get_data());
        if (kind == 0) painter_ = std::make_unique<Gdi>();
        if (kind == 6) painter_ = std::make_unique<Compiling>();
        if (kind == 1) painter_ = std::make_unique<Direct2D>();
        if (kind == 2) painter_ = std::make_unique<Direct3D11>();
        if (kind == 3) painter_ = std::make_unique<Direct3D9>();
        if (kind == 4) painter_ = std::make_unique<OpenGl>();
        if (kind == 5) painter_ = std::make_unique<Vulkan>();
        visualisation_manager::get()->create_stream(stream_, visualisation_manager::KStreamFlagNewFFT);
        if (kind == 7) {
            painter_ = std::make_unique<DirectDraw>();
            window_ = CreateWindowExW(0, WC_STATICW, L"", WS_CHILD, 0, 0, 100, 100, parent, nullptr, core_api::get_my_instance(), nullptr);
            thread_ = CreateThread(nullptr, 0, [](void* p) -> DWORD { static_cast<Instance*>(p)->run(); return 0; }, this, CREATE_SUSPENDED, nullptr);
            ResumeThread(thread_);
            return;
        }
        drawn_ = window_ = CreateWindowExW(0, L"FixtureVisual", L"", WS_CHILD, 0, 0, 100, 100, parent, nullptr, core_api::get_my_instance(), this);
        SetTimer(window_, 1, 15, nullptr);
    }
    ~Instance() {
        if (thread_) {
            PostThreadMessageW(GetThreadId(thread_), WM_QUIT, 0, 0);
            while (MsgWaitForMultipleObjects(1, &thread_, FALSE, 5000, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) { MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); } // it may tell our window something
            CloseHandle(thread_);
        }
        painter_.reset();
    }
    void run() {
        drawn_ = CreateWindowExW(0, L"FixtureVisual", L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 100, window_, nullptr, core_api::get_my_instance(), this);
        SetTimer(drawn_, 1, 15, nullptr);
        for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    fb2k::hwnd_t get_wnd() override { return window_; }
    void set_configuration(ui_element_config::ptr) override {}
    ui_element_config::ptr get_configuration() override { return ui_element_config::g_create(get_guid(), &choice_, 1); }
    GUID get_guid() override { return id(uint8_t(kind_)); }
    GUID get_subclass() override { return kind_ == 6 ? ui_element_subclass_utility : ui_element_subclass_playback_visualisation; }
    ui_element_min_max_info get_min_max_info() override { ui_element_min_max_info i; i.m_min_width = 60; i.m_min_height = 40; return i; }
};
template <int kind> class Element : public ui_element {
public:
    GUID get_guid() override { return id(kind); }
    GUID get_subclass() override { return kind == 6 ? ui_element_subclass_utility : ui_element_subclass_playback_visualisation; }
    void get_name(pfc::string_base& out) override { out = kNames[kind]; }
    ui_element_instance_ptr instantiate(fb2k::hwnd_t parent, ui_element_config::ptr config, ui_element_instance_callback_ptr) override { return new service_impl_t<Instance>(kind, HWND(parent), config); }
    ui_element_config::ptr get_default_configuration() override { return ui_element_config::g_create_empty(get_guid()); }
    ui_element_children_enumerator_ptr enumerate_children(ui_element_config::ptr) override { return nullptr; }
};
service_factory_single_t<Element<0>> g0;
service_factory_single_t<Element<1>> g1;
service_factory_single_t<Element<2>> g2;
service_factory_single_t<Element<3>> g3;
service_factory_single_t<Element<4>> g4;
service_factory_single_t<Element<5>> g5;
service_factory_single_t<Element<6>> g6;
service_factory_single_t<Element<7>> g7;

// A panel for what is selected, with a field that is one of Windows, and one of its own. It tells in its settings what it hears
class Fields : public ui_element_instance, private playlist_callback_single_impl_base, private ui_selection_callback_impl_base, private metadb_io_callback_dynamic_impl_base {
    HWND window_ = nullptr, field_ = nullptr, own_ = nullptr;
    pfc::string8 heard_;

    static pfc::string8 titles(metadb_handle_list_cref tracks) {
        pfc::string8 out;
        for (size_t i = 0; i < tracks.get_count(); ++i) {
            file_info_impl info;
            out << (i ? "," : "") << (tracks[i]->get_info(info) && info.meta_get("title", 0) ? info.meta_get("title", 0) : "?");
        }
        return out;
    }
    void tell(const char* what) { heard_ << what << "\n"; fprintf(stderr, "fixture hears: %s\n", what); }
    void on_items_selection_change(const bit_array&, const bit_array&) override {
        metadb_handle_list tracks;
        const auto lists = playlist_manager::get();
        lists->activeplaylist_get_selected_items(tracks);
        size_t each = 0; // as MilkDrop does it
        for (size_t i = 0; i < lists->activeplaylist_get_item_count(); ++i) each += lists->activeplaylist_is_item_selected(i);
        tell(pfc::format("list ", each == lists->activeplaylist_get_selection_count(SIZE_MAX) ? each : SIZE_MAX, " ", titles(tracks)));
    }
    void on_playlist_switch() override { tell("switch"); }
    void on_changed_sorted(metadb_handle_list_cref tracks, bool) override { tell(pfc::format("tags ", titles(tracks))); }
    void on_selection_changed(metadb_handle_list_cref tracks) override {
        const GUID type = ui_selection_manager::get()->get_selection_type();
        tell(pfc::format(type == contextmenu_item::caller_now_playing ? "played " : "selected ", titles(tracks)));
    }

    // A drop-down list of its own kind: the text is in the second column, and it closes when it is no longer in use
    inline static Fields* it_ = nullptr;
    inline static WNDPROC button_ = nullptr;
    static LRESULT CALLBACK onOpener(HWND w, UINT m, WPARAM wp, LPARAM lp) {
        if (m == WM_LBUTTONUP) it_->open(w);
        return CallWindowProcW(button_, w, m, wp, lp);
    }
    static LRESULT CALLBACK onPopup(HWND w, UINT m, WPARAM wp, LPARAM lp) {
        auto& me = *it_;
        const auto* n = reinterpret_cast<const NMITEMACTIVATE*>(lp);
        if (m == WM_NOTIFY && n->hdr.code == NM_CLICK) { me.tell(pfc::format("entry ", n->iItem)); PostMessageW(w, WM_CLOSE, 0, 0); }
        if (m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) PostMessageW(w, WM_CLOSE, 0, 0);
        if (m == WM_CLOSE) { me.tell("closed"); DestroyWindow(w); return 0; }
        return DefWindowProcW(w, m, wp, lp);
    }
    void open(HWND below) {
        RECT r;
        GetWindowRect(below, &r);
        const HWND w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WC_STATICW, L"", WS_POPUP | WS_BORDER, r.left - 100, r.bottom, 200, 40, nullptr, nullptr, core_api::get_my_instance(), nullptr);
        SetWindowLongPtrW(w, GWLP_WNDPROC, LONG_PTR(&onPopup));
        const HWND list = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_NOCOLUMNHEADER, 0, 0, 198, 38, w, nullptr, core_api::get_my_instance(), nullptr);
        SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        for (int i = 0; i < 2; ++i) { LVCOLUMNW c = {}; c.mask = LVCF_WIDTH; c.cx = i * 180; SendMessageW(list, LVM_INSERTCOLUMNW, WPARAM(i), LPARAM(&c)); }
        const wchar_t* const names[] = {L"Clear", L"Restore", L"Copy", L"Paste", L"Last"};
        for (int i = 0; i < 5; ++i) {
            LVITEMW item = {};
            item.iItem = i;
            SendMessageW(list, LVM_INSERTITEMW, 0, LPARAM(&item));
            item.iSubItem = 1;
            item.pszText = const_cast<wchar_t*>(names[i]);
            SendMessageW(list, LVM_SETITEMTEXTW, WPARAM(i), LPARAM(&item));
        }
        ShowWindow(w, SW_SHOW);
        SetFocus(list);
    }

public:
    explicit Fields(HWND parent) : playlist_callback_single_impl_base(flag_on_items_selection_change | flag_on_playlist_switch) {
        window_ = CreateWindowExW(WS_EX_CONTROLPARENT, WC_STATICW, L"", WS_CHILD, 0, 0, 100, 100, parent, nullptr, core_api::get_my_instance(), nullptr);
        field_ = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 100, 20, window_, nullptr, core_api::get_my_instance(), nullptr);
        own_ = CreateWindowExW(0, WC_BUTTONW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 20, 100, 20, window_, nullptr, core_api::get_my_instance(), nullptr);
        CreateWindowExW(0, WC_BUTTONW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 40, 100, 20, window_, nullptr, core_api::get_my_instance(), nullptr);
        const HWND opener = CreateWindowExW(0, WC_BUTTONW, L"", WS_CHILD | WS_VISIBLE, 0, 60, 100, 20, window_, nullptr, core_api::get_my_instance(), nullptr);
        it_ = this;
        button_ = WNDPROC(SetWindowLongPtrW(opener, GWLP_WNDPROC, LONG_PTR(&onOpener)));
        ui_element_typable_window_manager::get()->add(own_);
        // Others that a component may ask for as it starts
        const auto random = genrand_service::g_create();
        random->seed(1);
        pfc::com_ptr_t<IUnknown> values;
        if (library_meta_autocomplete::get()->get_value_list("artist", values) || library_meta_autocomplete_v2::get()->get_value_list_async("artist", values)) tell("wrong");
        if (random->genrand(1) != 0 || random->genrand(5) >= 5 || keyboard_shortcut_manager_v2::get()->process_keydown_simple('A')) tell("wrong");
    }
    ~Fields() { ui_element_typable_window_manager::get()->remove(own_); }
    fb2k::hwnd_t get_wnd() override { return window_; }
    void set_configuration(ui_element_config::ptr) override {}
    ui_element_config::ptr get_configuration() override { return ui_element_config::g_create(get_guid(), heard_.get_ptr(), heard_.length()); }
    GUID get_guid() override { return id(20); }
    GUID get_subclass() override { return ui_element_subclass_utility; }
};
class FieldsElement : public ui_element {
public:
    GUID get_guid() override { return id(20); }
    GUID get_subclass() override { return ui_element_subclass_utility; }
    void get_name(pfc::string_base& out) override { out = "Fixture fields"; }
    ui_element_instance_ptr instantiate(fb2k::hwnd_t parent, ui_element_config::ptr, ui_element_instance_callback_ptr) override { return new service_impl_t<Fields>(HWND(parent)); }
    ui_element_config::ptr get_default_configuration() override { return ui_element_config::g_create_empty(get_guid()); }
    ui_element_children_enumerator_ptr enumerate_children(ui_element_config::ptr) override { return nullptr; }
};
service_factory_single_t<FieldsElement> g_fields;

bool g_begun = false; // the commands are only known from then on, as with Shpeck
class Begin : public initquit { void on_init() override { g_begun = true; } };
initquit_factory_t<Begin> g_begin;

class Command : public mainmenu_commands { // a window that the component opens, and what an "enabled" box in one does
public:
    t_uint32 get_command_count() override { return g_begun ? 2 : 0; }
    GUID get_command(t_uint32 n) override { return id(uint8_t(50 + n)); }
    void get_name(t_uint32 n, pfc::string_base& out) override { out = n ? "Fixture switch" : "Fixture window"; }
    bool get_description(t_uint32, pfc::string_base&) override { return false; }
    GUID get_parent() override { return mainmenu_groups::view_visualisations; }
    static DWORD WINAPI besides(void*) { // a tool window of a thread of its own, which tells once it is an ordinary one, as large inside as before, and kept above others
        char to[MAX_PATH] = {};
        GetEnvironmentVariableA("LUVAR_FIXTURE_FRONT", to, MAX_PATH);
        const HWND w = CreateWindowExW(WS_EX_TOOLWINDOW, WC_STATICW, L"Fixture besides", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr);
        SetTimer(w, 1, 100, nullptr);
        RECT inside, now;
        GetClientRect(w, &inside);
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            if (m.message != WM_TIMER || (GetWindowLongPtrW(w, GWL_EXSTYLE) & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) != WS_EX_TOPMOST || !GetClientRect(w, &now) || !EqualRect(&now, &inside)) { DispatchMessageW(&m); continue; }
            if (FILE* f = fopen(to, "w")) { fputs("above", f); fclose(f); }
            break;
        }
        return 0;
    }
    void execute(t_uint32 n, ctx_t) override {
        if (n) { // the first DSP goes and comes back
            static dsp_preset_impl was;
            static bool off = false;
            dsp_chain_config_impl all;
            const auto manager = dsp_config_manager::get();
            manager->get_core_settings(all);
            if (!off) { was = all.get_item(0); manager->core_disable_dsp(was.get_owner()); }
            else manager->core_enable_dsp(was, dsp_config_manager::default_insert_first);
            off = !off;
            return;
        }
        if (GetEnvironmentVariableA("LUVAR_FIXTURE_FRONT", nullptr, 0)) CloseHandle(CreateThread(nullptr, 0, besides, nullptr, 0, nullptr));
        CreateWindowExW(0, WC_STATICW, L"Fixture window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr);
    }
};
service_factory_single_t<Command> g_command;

} // namespace
