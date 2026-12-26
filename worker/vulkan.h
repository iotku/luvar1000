// The few parts of Vulkan's interface that are used here, declared anew, as that saves its headers.
// Handles are 64 bits wide, except those of instances, devices and queues.
#pragma once
#include <cstdint>
#include <windows.h>

namespace vulkan {

using Object = void*;    // VkInstance, VkPhysicalDevice, VkDevice, VkQueue, VkCommandBuffer
using Handle = uint64_t; // all others
using Result = int32_t;
using Function = void(WINAPI*)();
constexpr uint32_t kSubmit = 4, kAllocate = 5, kFence = 8, kSemaphore = 9, kBuffer = 12, kPool = 39, kCommands = 40, kBegin = 42, kImageBarrier = 45;
constexpr uint32_t kTransferSource = 1, kPresented = 1000001002, kSource = 6, kTransferStage = 0x1000, kAllCommands = 0x10000;

struct SurfaceInfo { uint32_t type; const void* next; uint32_t flags; HINSTANCE module; HWND window; };
struct ChainInfo {
    uint32_t type; const void* next; uint32_t flags; Handle surface;
    uint32_t least, format, space, width, height, layers, usage, sharing, families; const uint32_t* family;
    uint32_t transform, alpha, mode, clipped; Handle old;
};
struct PresentInfo { uint32_t type; const void* next; uint32_t waits; const Handle* wait; uint32_t chains; const Handle* chain; const uint32_t* image; Result* results; };
struct SubmitInfo { uint32_t type; const void* next; uint32_t waits; const Handle* wait; const uint32_t* stages; uint32_t buffers; const Object* buffer; uint32_t signals; const Handle* signal; };
struct SurfaceAbout { uint32_t some[12]; uint32_t usage; };
struct MemoryAbout { uint32_t types; struct { uint32_t flags, heap; } type[32]; uint32_t heaps; struct { uint64_t size; uint32_t flags; } heap[16]; };
struct MemoryNeeds { uint64_t size, alignment; uint32_t types; };
struct BufferInfo { uint32_t type; const void* next; uint32_t flags; uint64_t size; uint32_t usage, sharing, families; const uint32_t* family; };
struct AllocateInfo { uint32_t type; const void* next; uint64_t size; uint32_t kind; };
struct PoolInfo { uint32_t type; const void* next; uint32_t flags, family; };
struct CommandsInfo { uint32_t type; const void* next; Handle pool; uint32_t level, count; };
struct BeginInfo { uint32_t type; const void* next; uint32_t flags; const void* parent; };
struct PlainInfo { uint32_t type; const void* next; uint32_t flags; };
struct QueueInfo { uint32_t type; const void* next; uint32_t flags, family, index; };
struct ImageBarrier { uint32_t type; const void* next; uint32_t from, to, before, after, fromFamily, toFamily; Handle image; uint32_t aspect, level, levels, layer, layers; };
struct ImageCopy { uint64_t offset; uint32_t row, rows, aspect, level, layer, layers; int32_t x, y, z; uint32_t width, height, depth; };
struct ApplicationInfo { uint32_t type; const void* next; const char* name; uint32_t version; const char* engine; uint32_t engineVersion, api; };
struct InstanceInfo { uint32_t type; const void* next; uint32_t flags; const ApplicationInfo* application; uint32_t layers; const char* const* layer; uint32_t extensions; const char* const* extension; };
struct DeviceQueueInfo { uint32_t type; const void* next; uint32_t flags, family, count; const float* priority; };
struct DeviceInfo { uint32_t type; const void* next; uint32_t flags, queues; const DeviceQueueInfo* queue; uint32_t layers; const char* const* layer; uint32_t extensions; const char* const* extension; const void* features; };
struct SurfaceFormat { uint32_t format, space; };
struct ImageRange { uint32_t aspect, level, levels, layer, layers; };

} // namespace vulkan
