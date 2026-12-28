#include "platform/macos/cocoa.h"

#include "platform/macos/vulkan_loader.h"

#include "platform/macos/guard.h"
#include "platform/macos/import_rebinding.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/present_scope.h"
#include "platform/macos/symbol_hooks.h"
#include "platform/macos/tracked_window.h"
#include "platform/vulkan_platform.h"
#include "render/vulkan/vulkan_hooks.h"

#import <QuartzCore/QuartzCore.h>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <vulkan/vulkan_macos.h>
#include <vulkan/vulkan_metal.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

extern std::atomic<bool> g_isShuttingDown; // common/utils.h

namespace platform::macos {
namespace {

// The image of the first Vulkan library that somebody looked a function up in. The originals point into it.
constinit std::atomic<const void*> g_library{ nullptr };
constinit std::mutex g_libraryMutex;
constinit std::atomic<bool> g_otherLibraryLogged{ false };
constinit std::atomic<int> g_loggedLookups{ 0 };
// The images that looked something up, and whether they are a part of Vulkan
constinit std::mutex g_callersMutex;
constinit std::vector<std::pair<const void*, bool>> g_callers;

constinit std::atomic<PFN_vkCreateMetalSurfaceEXT> g_realCreateMetalSurface{ nullptr };
constinit std::atomic<PFN_vkCreateMacOSSurfaceMVK> g_realCreateMacOSSurface{ nullptr };

const char* GetLeafName(const char* path) {
    const char* const slash = std::strrchr(path, '/');
    return slash ? slash + 1 : path;
}

bool StartsWith(const char* text, const char* prefix) { return std::strncmp(text, prefix, std::strlen(prefix)) == 0; }

bool HasVulkanLibraryName(const char* path) {
    const char* const name = GetLeafName(path);
    return StartsWith(name, "libMoltenVK") || StartsWith(name, "libvulkan") || std::strcmp(name, "MoltenVK") == 0 ||
           std::strcmp(name, "vulkan") == 0;
}

// dlsym also searches the libraries that an image links to, and those do not count.
void* FindOwnFunction(void* handle, const void* image, const char* name) {
    void* const function = dlsym(handle, name);
    Dl_info info{};
    return function && dladdr(function, &info) && info.dli_fbase == image ? function : nullptr;
}

// A loader, a driver or a layer. They look each other's functions up, and a loader that got a wrapper for its driver would
// call itself without end.
bool IsPartOfVulkan(const void* address) {
    Dl_info info{};
    if (!dladdr(address, &info) || !info.dli_fname) return false;
    if (info.dli_fbase == g_library.load(std::memory_order_acquire) || HasVulkanLibraryName(info.dli_fname) ||
        StartsWith(GetLeafName(info.dli_fname), "libVkLayer")) {
        return true;
    }
    {
        const std::lock_guard<std::mutex> lock(g_callersMutex);
        for (const auto& [image, isPart] : g_callers) {
            if (image == info.dli_fbase) return isPart;
        }
    }
    // Stays open. When several threads open and close one library, macOS 13 can miscount and unload it while it is in use.
    void* const handle = dlopen(info.dli_fname, RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD);
    bool found = false;
    if (handle) {
        for (const char* name : { "vkGetInstanceProcAddr", "vk_icdGetInstanceProcAddr", "vkNegotiateLoaderLayerInterfaceVersion" }) {
            found = found || FindOwnFunction(handle, info.dli_fbase, name) != nullptr;
        }
        const std::lock_guard<std::mutex> lock(g_callersMutex);
        g_callers.emplace_back(info.dli_fbase, found);
    }
    dlerror(); // The game's lookup worked, so it must not find an error of ours.
    return found;
}

bool IsFromGameLibrary(void* real) {
    Dl_info info{};
    if (!dladdr(real, &info) || !info.dli_fname) return false;
    const void* library = g_library.load(std::memory_order_acquire);
    if (!library) {
        // Before the lock: a library's initializer can look functions up while its thread holds a lock of dyld.
        void* const handle = dlopen(info.dli_fname, RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD);
        void* const getInstanceProcAddr = handle ? FindOwnFunction(handle, info.dli_fbase, "vkGetInstanceProcAddr") : nullptr;
        dlerror();
        if (!getInstanceProcAddr) return false; // The handle stays open, as in IsPartOfVulkan
        bool first = false;
        {
            const std::lock_guard<std::mutex> lock(g_libraryMutex);
            library = g_library.load(std::memory_order_relaxed);
            if (!library) {
                // The wrappers of all other functions need this one.
                VulkanHooks::SubstituteFunction("vkGetInstanceProcAddr", reinterpret_cast<PFN_vkVoidFunction>(getInstanceProcAddr));
                library = info.dli_fbase;
                g_library.store(library, std::memory_order_release);
                first = true;
            }
        }
        if (first) {
            LogReboundImages();
            Log(std::string("[VULKAN] The game's Vulkan library is ") + GetLeafName(info.dli_fname) + ".");
        }
    }
    if (library == info.dli_fbase) return true;
    if (!g_otherLibraryLogged.exchange(true)) {
        Log(std::string("[VULKAN] ") + GetLeafName(info.dli_fname) + " is a second Vulkan library. Toolscreen leaves it alone.");
    }
    return false;
}

const VulkanSymbolInterceptorRegistration kRegistration(InterceptVulkanSymbol);

bool HasLayer(NSView* view, const CALayer* layer) {
    if (view.layer == layer) return true;
    for (NSView* child in view.subviews) {
        if (HasLayer(child, layer)) return true;
    }
    return false;
}

NSWindow* FindWindow(id viewOrLayer) {
    if ([viewOrLayer isKindOfClass:NSView.class]) return ((NSView*)viewOrLayer).window;
    if (![viewOrLayer isKindOfClass:CALayer.class]) return nil;
    CALayer* const layer = (CALayer*)viewOrLayer;
    const id owner = layer.delegate;
    if ([owner isKindOfClass:NSView.class] && ((NSView*)owner).window) return ((NSView*)owner).window;
    // GLFW gives its view a finished layer, and AppKit does not become the delegate of such a layer.
    for (NSWindow* window in NSApp.windows) {
        if (window.contentView && HasLayer(window.contentView, layer)) return window;
    }
    return nil;
}

void TrackNewSurface(VkSurfaceKHR surface, VkInstance instance, id viewOrLayer) {
    WindowHandle window = IsMainThread() ? (__bridge void*)FindWindow(viewOrLayer) : nullptr;
    if (!window) {
        // A window with OpenGL cannot have a Vulkan surface. Since 26.3 a hidden one of these exists too.
        window = FindVulkanWindow();
        if (window) { Log("[VULKAN] No window has the layer of the new surface. Toolscreen takes the game window."); }
    }
    if (!window || !IsListedWindow(window)) {
        Log("[VULKAN] Ignored a surface of a window that the game did not create.");
        return;
    }
    VulkanHooks::TrackSurface(surface, instance, window);
    Log("[VULKAN] Tracked a Metal surface for its exact Minecraft window.");
}

template <typename Info, typename GetObject>
VkResult CreateSurface(VkResult (*create)(VkInstance, const Info*, const VkAllocationCallbacks*, VkSurfaceKHR*), VkInstance instance,
                       const Info* info, const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface, GetObject getObject) {
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = create(instance, info, allocator, surface);
    if (result == VK_SUCCESS && info && surface && *surface) {
        @autoreleasepool {
            RunNoThrowObjC("a new Vulkan surface", [&] { TrackNewSurface(*surface, instance, getObject()); });
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateMetalSurfaceWrapper(VkInstance instance, const VkMetalSurfaceCreateInfoEXT* info,
                                                         const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    return CreateSurface(g_realCreateMetalSurface.load(std::memory_order_acquire), instance, info, allocator, surface,
                         [&]() -> id { return (id)info->pLayer; });
}

VKAPI_ATTR VkResult VKAPI_CALL CreateMacOSSurfaceWrapper(VkInstance instance, const VkMacOSSurfaceCreateInfoMVK* info,
                                                         const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    return CreateSurface(g_realCreateMacOSSurface.load(std::memory_order_acquire), instance, info, allocator, surface,
                         [&]() -> id { return (__bridge id)info->pView; }); // An NSView or a CAMetalLayer
}

template <typename Function> PFN_vkVoidFunction Wrap(std::atomic<Function>& original, Function wrapper, PFN_vkVoidFunction real) {
    Function expected = nullptr;
    original.compare_exchange_strong(expected, reinterpret_cast<Function>(real), std::memory_order_acq_rel);
    return reinterpret_cast<PFN_vkVoidFunction>(wrapper);
}

} // namespace

void* InterceptVulkanSymbol(const char* name, void* real, const void* caller) {
    if (!name || !real || IsPartOfVulkan(caller) || !IsFromGameLibrary(real)) return real;
    void* const answer = reinterpret_cast<void*>(VulkanHooks::SubstituteFunction(name, reinterpret_cast<PFN_vkVoidFunction>(real)));
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0 && g_loggedLookups.fetch_add(1) < 8) {
        // When Minecraft reports a mismatch, the log has to show who got the wrapper. LWJGL's native function jumps to dlsym,
        // so its caller is code that Java generated, which belongs to no library.
        Dl_info info{};
        const bool known = dladdr(caller, &info) && info.dli_fname;
        Log(std::string("[VULKAN] ") + (known ? GetLeafName(info.dli_fname) : "Java code (LWJGL)") + " got Toolscreen's vkGetInstanceProcAddr.");
    }
    return answer;
}

} // namespace platform::macos

namespace platform::vulkan {

PFN_vkVoidFunction WrapSurfaceFunction(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return real;
    if (std::strcmp(name, "vkCreateMetalSurfaceEXT") == 0) {
        return macos::Wrap(macos::g_realCreateMetalSurface, &macos::CreateMetalSurfaceWrapper, real);
    }
    if (std::strcmp(name, "vkCreateMacOSSurfaceMVK") == 0) {
        return macos::Wrap(macos::g_realCreateMacOSSurface, &macos::CreateMacOSSurfaceWrapper, real);
    }
    return real;
}

PFN_vkGetDeviceProcAddr GetRendererDeviceProcAddr(VkDevice) { return nullptr; }
bool DefersRendererTeardown(VkDevice) { return false; }

bool DescribeIndirectPresentImage(VkDevice, const VkImageCreateInfo&, VulkanHooks::SwapchainMetadata&) { return false; }
WindowHandle GetIndirectPresentWindow() { return nullptr; }

bool BeginFrameWork() {
    macos::PresentScope::Enter();
    if (!g_isShuttingDown.load()) return true;
    macos::PresentScope::Leave();
    return false;
}
void EndFrameWork() { macos::PresentScope::Leave(); }

bool IsLibraryLoaded() {
    if (macos::g_library.load(std::memory_order_acquire)) return true;
    for (std::uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* const path = _dyld_get_image_name(i);
        if (path && macos::HasVulkanLibraryName(path)) return true;
    }
    return false;
}

// The game keeps the wrappers, so the originals have to stay.
void Shutdown() {}

} // namespace platform::vulkan
