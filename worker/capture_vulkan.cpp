// What components draw with Vulkan, copied just before it is presented, as capture.cpp does for the rest. They find its
// functions by name, one from the other, so ours are handed out for the few that matter. See vulkan.h.
#include "host.h"
#include "vulkan.h"

#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>

namespace {

using namespace vulkan;
using GetFunction = Function(WINAPI*)(Object, const char*);
GetFunction g_ofInstance, g_ofDevice;

struct Surface { HWND window; Object instance; };
struct Device { Object physical; };
struct Queue { Object device; uint32_t family; };
struct Copy { // to the computer's memory. While a film runs there are three, so that the component can go on while one is under way or read
    Handle fence = 0, buffer = 0, storage = 0;
    Object commands = nullptr;
    void* here = nullptr;
    bool used = false;
};
struct Chain {
    Object device = nullptr;
    HWND window = nullptr;
    MemoryAbout memory = {};
    uint32_t width = 0, height = 0, format = 0, family = 0;
    bool hurries = false; // it does not wait for the screen
    std::vector<Handle> images, ready;
    Handle pool = 0;
    std::vector<Copy> copies;
    bool failed = false;
};
constexpr size_t kMostCopies = 3;
std::mutex g_mutex;
std::condition_variable g_changed; // a copy was read
std::map<Handle, Surface> g_surfaces;
std::map<Object, Device> g_devices;
std::map<Object, Queue> g_queues;
std::map<Handle, Chain> g_chains;
Chain* g_late = nullptr; // whose copies are read by another thread

template <class F> F ofInstance(Object instance, const char* name) { return reinterpret_cast<F>(g_ofInstance(instance, name)); }
template <class F> F ofDevice(Object device, const char* name) { return reinterpret_cast<F>(g_ofDevice(device, name)); }

Result WINAPI createSurface(Object instance, const SurfaceInfo* info, const void* with, Handle* out) {
    const Result r = ofInstance<Result(WINAPI*)(Object, const SurfaceInfo*, const void*, Handle*)>(instance, "vkCreateWin32SurfaceKHR")(instance, info, with, out);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!r) g_surfaces[*out] = {info->window, instance};
    return r;
}
Object g_instance; // the last one
Function g_createDevice = nullptr; // theirs, for who found it without an instance
Result WINAPI createDevice(Object physical, const void* info, const void* with, Object* out) {
    using Create = Result(WINAPI*)(Object, const void*, const void*, Object*);
    const Result r = (g_instance ? ofInstance<Create>(g_instance, "vkCreateDevice") : reinterpret_cast<Create>(g_createDevice))(physical, info, with, out);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!r) g_devices[*out] = {physical};
    return r;
}
void WINAPI getQueue(Object device, uint32_t family, uint32_t index, Object* out) {
    ofDevice<void(WINAPI*)(Object, uint32_t, uint32_t, Object*)>(device, "vkGetDeviceQueue")(device, family, index, out);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queues[*out] = {device, family};
}
void WINAPI getQueue2(Object device, const QueueInfo* info, Object* out) {
    ofDevice<void(WINAPI*)(Object, const QueueInfo*, Object*)>(device, "vkGetDeviceQueue2")(device, info, out);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queues[*out] = {device, info->family};
}

Result WINAPI createChain(Object device, const ChainInfo* wanted, const void* with, Handle* out) {
    const auto make = ofDevice<Result(WINAPI*)(Object, const ChainInfo*, const void*, Handle*)>(device, "vkCreateSwapchainKHR");
    ChainInfo info = *wanted;
    Chain c;
    bool known = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto s = g_surfaces.find(info.surface);
        const auto d = g_devices.find(device);
        if (s != g_surfaces.end() && d != g_devices.end()) {
            known = true;
            const Object instance = s->second.instance, physical = d->second.physical;
            c.device = device;
            c.window = s->second.window;
            ofInstance<void(WINAPI*)(Object, MemoryAbout*)>(instance, "vkGetPhysicalDeviceMemoryProperties")(physical, &c.memory);
            SurfaceAbout about = {};
            if (ofInstance<Result(WINAPI*)(Object, Handle, SurfaceAbout*)>(instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")(physical, info.surface, &about) || !(about.usage & kTransferSource)) known = false;
            // What nobody sees does not wait for the screen, which may never come to it
            if (known && !info.next && info.mode >= 2 && !MonitorFromWindow(GetAncestor(c.window, GA_ROOT), MONITOR_DEFAULTTONULL)) {
                uint32_t modes[16] = {}, count = 16;
                if (ofInstance<Result(WINAPI*)(Object, Handle, uint32_t*, uint32_t*)>(instance, "vkGetPhysicalDeviceSurfacePresentModesKHR")(physical, info.surface, &count, modes) >= 0)
                    for (const uint32_t better : {0u, 1u}) if (std::find(modes, modes + count, better) != modes + count) { info.mode = better; c.hurries = true; }
            }
        }
    }
    if (known) info.usage |= kTransferSource;
    const Result r = make(device, &info, with, out);
    if (r || !known) return r;
    c.width = info.width; c.height = info.height; c.format = info.format;
    uint32_t count = 0;
    const auto images = ofDevice<Result(WINAPI*)(Object, Handle, uint32_t*, Handle*)>(device, "vkGetSwapchainImagesKHR");
    images(device, *out, &count, nullptr);
    c.images.resize(count);
    if (images(device, *out, &count, c.images.data())) return r;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_chains[*out] = std::move(c);
    return r;
}

void drop(const Chain& c) {
    using Destroy = void(WINAPI*)(Object, Handle, const void*);
    const auto destroy = [&](const char* name, Handle h) { if (h) ofDevice<Destroy>(c.device, name)(c.device, h, nullptr); };
    for (const Handle s : c.ready) destroy("vkDestroySemaphore", s);
    for (auto& o : c.copies) {
        destroy("vkDestroyFence", o.fence);
        destroy("vkDestroyBuffer", o.buffer);
        destroy("vkFreeMemory", o.storage);
    }
    destroy("vkDestroyCommandPool", c.pool);
}
void WINAPI destroyChain(Object device, Handle chain, const void* with) {
    ofDevice<void(WINAPI*)(Object, Handle, const void*)>(device, "vkDestroySwapchainKHR")(device, chain, with);
    std::unique_lock<std::mutex> lock(g_mutex);
    const auto i = g_chains.find(chain);
    if (i == g_chains.end()) return;
    g_changed.wait(lock, [&] { return std::none_of(i->second.copies.begin(), i->second.copies.end(), [](auto& o) { return o.used; }); });
    if (g_late == &i->second) g_late = nullptr;
    drop(i->second);
    g_chains.erase(i);
}

size_t pixelSize(uint32_t format) { return format == 97 ? 8 : format == 37 || format == 43 || format == 44 || format == 50 || format == 58 || format == 64 ? 4 : 0; }

using Create = Result(WINAPI*)(Object, const PlainInfo*, const void*, Handle*);
bool prepare(Chain& c, uint32_t family) { // once
    const Object d = c.device;
    c.family = family;
    if (!pixelSize(c.format)) return false;
    const PoolInfo pool{kPool, nullptr, 2, family}; // whose buffers can be used again
    if (ofDevice<Result(WINAPI*)(Object, const PoolInfo*, const void*, Handle*)>(d, "vkCreateCommandPool")(d, &pool, nullptr, &c.pool)) return false;
    const PlainInfo semaphore{kSemaphore, nullptr, 0};
    for (size_t i = 0; i < c.images.size(); ++i) {
        Handle s = 0;
        if (ofDevice<Create>(d, "vkCreateSemaphore")(d, &semaphore, nullptr, &s)) return false;
        c.ready.push_back(s);
    }
    return true;
}
bool prepare(const Chain& c, Copy& o) {
    const Object d = c.device;
    const CommandsInfo commands{kCommands, nullptr, c.pool, 0, 1};
    if (ofDevice<Result(WINAPI*)(Object, const CommandsInfo*, Object*)>(d, "vkAllocateCommandBuffers")(d, &commands, &o.commands)) return false;
    const PlainInfo fence{kFence, nullptr, 0};
    if (ofDevice<Create>(d, "vkCreateFence")(d, &fence, nullptr, &o.fence)) return false;
    const BufferInfo buffer{kBuffer, nullptr, 0, uint64_t(c.width) * c.height * pixelSize(c.format), 2, 0, 0, nullptr};
    if (ofDevice<Result(WINAPI*)(Object, const BufferInfo*, const void*, Handle*)>(d, "vkCreateBuffer")(d, &buffer, nullptr, &o.buffer)) return false;
    MemoryNeeds needs = {};
    ofDevice<void(WINAPI*)(Object, Handle, MemoryNeeds*)>(d, "vkGetBufferMemoryRequirements")(d, o.buffer, &needs);
    // Visible here without further ado, and best cached, as reading is slow otherwise
    uint32_t kind = UINT32_MAX;
    for (const uint32_t flags : {14u, 6u}) for (uint32_t i = 0; i < c.memory.types && kind == UINT32_MAX; ++i) if ((needs.types >> i & 1) && (c.memory.type[i].flags & flags) == flags) kind = i;
    if (kind == UINT32_MAX) return false;
    const AllocateInfo allocate{kAllocate, nullptr, needs.size, kind};
    return !ofDevice<Result(WINAPI*)(Object, const AllocateInfo*, const void*, Handle*)>(d, "vkAllocateMemory")(d, &allocate, nullptr, &o.storage)
        && !ofDevice<Result(WINAPI*)(Object, Handle, Handle, uint64_t)>(d, "vkBindBufferMemory")(d, o.buffer, o.storage, 0)
        && !ofDevice<Result(WINAPI*)(Object, Handle, uint64_t, uint64_t, uint32_t, void**)>(d, "vkMapMemory")(d, o.storage, 0, ~uint64_t(0), 0, &o.here);
}

void readPixels(const Chain& c, const void* here, uint32_t* out) {
    const auto* from = static_cast<const uint32_t*>(here);
    const size_t count = size_t(c.width) * c.height;
    switch (c.format) {
    case 44: case 50: memcpy(out, from, count * 4); break; // B8G8R8A8
    case 37: case 43: for (size_t i = 0; i < count; ++i) out[i] = rgbOf(from[i] & 255, from[i] >> 8 & 255, from[i] >> 16 & 255); break;
    case 58: for (size_t i = 0; i < count; ++i) out[i] = rgbOf(from[i] >> 22 & 255, from[i] >> 12 & 255, from[i] >> 2 & 255); break; // A2R10G10B10
    case 64: for (size_t i = 0; i < count; ++i) out[i] = rgbOf(from[i] >> 2 & 255, from[i] >> 12 & 255, from[i] >> 22 & 255); break;
    default: for (size_t i = 0; i < count; ++i) { const auto* v = static_cast<const uint16_t*>(here) + 4 * i; out[i] = rgbOf(fromHalf(v[0]), fromHalf(v[1]), fromHalf(v[2])); }
    }
}
bool finish(const Chain& c, const Copy& o) { // whether it is there
    if (ofDevice<Result(WINAPI*)(Object, uint32_t, const Handle*, uint32_t, uint64_t)>(c.device, "vkWaitForFences")(c.device, 1, &o.fence, 1, 5000000000)) return false;
    return !ofDevice<Result(WINAPI*)(Object, uint32_t, const Handle*)>(c.device, "vkResetFences")(c.device, 1, &o.fence);
}

bool copy(Object queue, Chain& c, uint32_t image, const PresentInfo& info, std::unique_lock<std::mutex>& lock, int& late) { // then only c.ready[image] is to be waited for. late: which one is still under way
    Copy* found = nullptr;
    const auto look = [&] { for (auto& o : c.copies) if (!o.used) found = &o; return found != nullptr; };
    if (!look() && c.copies.size() < kMostCopies) {
        Copy fresh;
        const bool good = prepare(c, fresh);
        c.copies.reserve(kMostCopies); // they stay where they are, as another thread may read one
        c.copies.push_back(fresh); // which are given back with the rest
        if (!good) return false;
        found = &c.copies.back();
    }
    if (!found) g_changed.wait(lock, look);
    Copy& o = *found;
    const Object d = c.device;
    const BeginInfo begin{kBegin, nullptr, 1, nullptr};
    if (ofDevice<Result(WINAPI*)(Object, const BeginInfo*)>(d, "vkBeginCommandBuffer")(o.commands, &begin)) return false;
    const auto barrier = ofDevice<void(WINAPI*)(Object, uint32_t, uint32_t, uint32_t, uint32_t, const void*, uint32_t, const void*, uint32_t, const ImageBarrier*)>(d, "vkCmdPipelineBarrier");
    ImageBarrier b{kImageBarrier, nullptr, 0x8000, 0x800, kPresented, kSource, UINT32_MAX, UINT32_MAX, c.images[image], 1, 0, 1, 0, 1};
    barrier(o.commands, kAllCommands, kTransferStage, 0, 0, nullptr, 0, nullptr, 1, &b);
    const ImageCopy all{0, 0, 0, 1, 0, 0, 1, 0, 0, 0, c.width, c.height, 1};
    ofDevice<void(WINAPI*)(Object, Handle, uint32_t, Handle, uint32_t, const ImageCopy*)>(d, "vkCmdCopyImageToBuffer")(o.commands, c.images[image], kSource, o.buffer, 1, &all);
    std::swap(b.from, b.to);
    std::swap(b.before, b.after);
    struct { uint32_t type; const void* next; uint32_t from, to; } seen{46, nullptr, 0x1000, 0x2000}; // the buffer, by this side
    barrier(o.commands, kTransferStage, kAllCommands | 0x4000, 0, 1, &seen, 0, nullptr, 1, &b);
    if (ofDevice<Result(WINAPI*)(Object)>(d, "vkEndCommandBuffer")(o.commands)) return false;
    const std::vector<uint32_t> stages(info.waits, kAllCommands);
    const SubmitInfo submit{kSubmit, nullptr, info.waits, info.wait, stages.data(), 1, &o.commands, 1, &c.ready[image]};
    if (ofDevice<Result(WINAPI*)(Object, uint32_t, const SubmitInfo*, Handle)>(d, "vkQueueSubmit")(queue, 1, &submit, o.fence)) return false;
    if (filmRuns() && isWholeFilm(c.window, int(c.width), int(c.height)) && (!g_late || g_late == &c)) {
        g_late = &c;
        o.used = true;
        late = int(&o - c.copies.data());
        return true;
    }
    if (!finish(c, o)) { c.failed = true; return true; }
    keepDrawing(c.window, int(c.width), int(c.height), [&](uint32_t* to) { readPixels(c, o.here, to); });
    return true;
}

Result WINAPI present(Object queue, const PresentInfo* wanted) {
    PresentInfo info = *wanted;
    Object device = nullptr;
    HWND slow = nullptr;
    DWORD least = 8;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto q = g_queues.find(queue);
        for (uint32_t i = 0; i < info.chains && q != g_queues.end() && !slow; ++i) {
            const auto c = g_chains.find(info.chain[i]);
            if (c != g_chains.end() && isWatched(c->second.window)) { slow = c->second.window; if (c->second.hurries) least = 16; }
        }
    }
    if (slow) slowDrawing(slow, least);
    int late = -1;
    {
        std::unique_lock<std::mutex> lock(g_mutex);
        if (const auto q = g_queues.find(queue); q != g_queues.end()) {
            device = q->second.device;
            for (uint32_t i = 0; i < info.chains && slow; ++i) {
                const auto found = g_chains.find(info.chain[i]);
                if (found == g_chains.end() || found->second.window != slow || info.image[i] >= found->second.images.size()) continue;
                Chain& c = found->second;
                if (!c.pool && !c.failed) c.failed = !prepare(c, q->second.family);
                if (c.failed || c.family != q->second.family) break;
                if (copy(queue, c, info.image[i], info, lock, late)) { info.waits = 1; info.wait = &c.ready[info.image[i]]; }
                else c.failed = true;
                break;
            }
        }
    }
    const auto theirs = device ? ofDevice<Result(WINAPI*)(Object, const PresentInfo*)>(device, "vkQueuePresentKHR") : ofInstance<Result(WINAPI*)(Object, const PresentInfo*)>(g_instance, "vkQueuePresentKHR");
    const Result r = theirs(queue, &info);
    if (slow) filmDrawn(slow, late < 0 ? -1 : kVulkanDrawings + late);
    return r;
}

Function WINAPI ofInstanceOurs(Object instance, const char* name);
Function WINAPI ofDeviceOurs(Object device, const char* name);
const struct { const char* name; void* function; } kVulkan[] = {
    {"vkGetInstanceProcAddr", reinterpret_cast<void*>(&ofInstanceOurs)},
    {"vkGetDeviceProcAddr", reinterpret_cast<void*>(&ofDeviceOurs)},
    {"vkCreateWin32SurfaceKHR", reinterpret_cast<void*>(&createSurface)},
    {"vkCreateDevice", reinterpret_cast<void*>(&createDevice)},
    {"vkGetDeviceQueue", reinterpret_cast<void*>(&getQueue)},
    {"vkGetDeviceQueue2", reinterpret_cast<void*>(&getQueue2)},
    {"vkCreateSwapchainKHR", reinterpret_cast<void*>(&createChain)},
    {"vkDestroySwapchainKHR", reinterpret_cast<void*>(&destroyChain)},
    {"vkQueuePresentKHR", reinterpret_cast<void*>(&present)},
};
Function ours(const char* name, Function theirs) { // none of ours for what is not there
    if (theirs) for (auto& v : kVulkan) if (!strcmp(v.name, name)) return reinterpret_cast<Function>(v.function);
    return theirs;
}
Function WINAPI ofInstanceOurs(Object instance, const char* name) {
    if (instance) {
        g_instance = instance;
        if (!g_ofDevice) g_ofDevice = reinterpret_cast<GetFunction>(g_ofInstance(instance, "vkGetDeviceProcAddr"));
    }
    return ours(name, g_ofInstance(instance, name));
}
Function WINAPI ofDeviceOurs(Object device, const char* name) { return ours(name, g_ofDevice(device, name)); }

} // namespace

void readVulkan(int which, uint32_t* to) {
    const Chain* c;
    Copy* o;
    { std::lock_guard<std::mutex> lock(g_mutex); c = g_late; o = &g_late->copies[size_t(which)]; } // it stays until it was read
    bool there;
    { const FilmClock clock(FilmPart::Read); there = finish(*c, *o); }
    if (there && to) { const FilmClock clock(FilmPart::Copy); readPixels(*c, o->here, to); }
    { std::lock_guard<std::mutex> lock(g_mutex); o->used = false; if (!there) g_late->failed = true; }
    g_changed.notify_all();
}

FARPROC WINAPI findFunction(HMODULE module, LPCSTR name) {
    const FARPROC theirs = GetProcAddress(module, name);
    if (theirs && !IS_INTRESOURCE(name)) if (void* const ours = filmFunction(name)) return reinterpret_cast<FARPROC>(ours);
    if (void* const ours = theirs ? subclassFunction(reinterpret_cast<const void*>(theirs)) : nullptr) return reinterpret_cast<FARPROC>(ours);
    if (!theirs || IS_INTRESOURCE(name) || strncmp(name, "vk", 2) || module != GetModuleHandleW(L"vulkan-1.dll")) return theirs;
    if (!g_ofInstance) g_ofInstance = reinterpret_cast<GetFunction>(GetProcAddress(module, "vkGetInstanceProcAddr"));
    if (!g_ofDevice) g_ofDevice = reinterpret_cast<GetFunction>(GetProcAddress(module, "vkGetDeviceProcAddr"));
    if (!strcmp(name, "vkCreateDevice")) g_createDevice = reinterpret_cast<Function>(theirs);
    return reinterpret_cast<FARPROC>(ours(name, reinterpret_cast<Function>(theirs)));
}
