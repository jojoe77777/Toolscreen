// Runs vulkan_loader.mm with fake Vulkan libraries. The shared Vulkan hooks and the window list are small stand-ins here;
// vulkan_hooks_tests.mm uses the real hooks. Each case is a process of its own, because the first library is final.
#include "platform/macos/cocoa.h"

#include "platform/macos/import_rebinding.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/present_scope.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/vulkan_loader.h"
#include "platform/vulkan_platform.h"
#include "render/vulkan/vulkan_hooks.h"
#include "vulkan_test_support.h"

#import <QuartzCore/QuartzCore.h>
#include <vulkan/vulkan_macos.h>
#include <vulkan/vulkan_metal.h>

#include <algorithm>
#include <atomic>
#include <thread>

std::atomic<bool> g_isShuttingDown{ false };
static std::vector<std::string> g_log;
void Log(const std::string& message) { g_log.push_back(message); }

static std::vector<void*> g_listedWindows;
static platform::macos::TrackedWindow g_trackedWindow;

namespace platform::macos {
TrackedWindow GetTrackedWindow() { return g_trackedWindow; }
platform::WindowHandle FindVulkanWindow() { return g_trackedWindow.noApi ? g_trackedWindow.window : nullptr; }
bool IsListedWindow(platform::WindowHandle window) {
    return std::find(g_listedWindows.begin(), g_listedWindows.end(), window) != g_listedWindows.end();
}
bool IsMainThread() { return NSThread.isMainThread; }
} // namespace platform::macos

struct Surface {
    VkSurfaceKHR surface;
    VkInstance instance;
    void* window;
};
static std::vector<Surface> g_surfaces;

static std::atomic<PFN_vkGetInstanceProcAddr> g_realGetInstanceProcAddr{ nullptr };
static std::atomic<PFN_vkCreateInstance> g_realCreateInstance{ nullptr };

static PFN_vkVoidFunction GetInstanceProcAddrHook(VkInstance instance, const char* name) {
    return VulkanHooks::SubstituteFunction(name, g_realGetInstanceProcAddr.load()(instance, name));
}
static VkResult CreateInstanceHook(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    return g_realCreateInstance.load()(info, allocator, instance);
}

namespace VulkanHooks {
PFN_vkVoidFunction SubstituteFunction(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return real;
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) {
        PFN_vkGetInstanceProcAddr expected = nullptr;
        g_realGetInstanceProcAddr.compare_exchange_strong(expected, reinterpret_cast<PFN_vkGetInstanceProcAddr>(real));
        return reinterpret_cast<PFN_vkVoidFunction>(&GetInstanceProcAddrHook);
    }
    if (std::strcmp(name, "vkCreateInstance") == 0) {
        PFN_vkCreateInstance expected = nullptr;
        g_realCreateInstance.compare_exchange_strong(expected, reinterpret_cast<PFN_vkCreateInstance>(real));
        return reinterpret_cast<PFN_vkVoidFunction>(&CreateInstanceHook);
    }
    return platform::vulkan::WrapSurfaceFunction(name, real);
}
void TrackSurface(VkSurfaceKHR surface, VkInstance instance, platform::WindowHandle window) {
    g_surfaces.push_back({ surface, instance, window });
}
} // namespace VulkanHooks

// As in SDL_cocoametalview.m: a subview that makes its own layer.
@interface SdlStyleView : NSView
@end
@implementation SdlStyleView
- (CALayer*)makeBackingLayer {
    return [CAMetalLayer layer];
}
- (BOOL)wantsUpdateLayer {
    return YES;
}
@end

namespace {

constexpr const char* kLwjgl = "hook_test_caller_1.dylib";
constexpr const char* kSdl = "hook_test_caller_2.dylib";
constexpr const char* kGetInstanceProcAddr = "vkGetInstanceProcAddr";

void* Hook() { return reinterpret_cast<void*>(&GetInstanceProcAddrHook); }

void SameAddressForEveryone() {
    const Caller lwjgl(kLwjgl);
    platform::macos::InstallImportRebinding();
    const Caller sdl(kSdl);
    Check(!platform::vulkan::IsLibraryLoaded(), "no Vulkan library yet");
    void* const moltenVk = OpenTestLibrary("libMoltenVK.dylib");
    Check(platform::vulkan::IsLibraryLoaded(), "found by its name before anybody looks a function up");

    Check(lwjgl.lookup(moltenVk, kGetInstanceProcAddr) == Hook(), "LWJGL gets the wrapper");
    Check(sdl.lookup(moltenVk, kGetInstanceProcAddr) == Hook(), "and SDL the same address");
    const auto getInstanceProcAddr = lwjgl.Find<PFN_vkGetInstanceProcAddr>(moltenVk, kGetInstanceProcAddr);
    Check(reinterpret_cast<void*>(getInstanceProcAddr(nullptr, kGetInstanceProcAddr)) == Hook(), "also from the function itself");
    Check(reinterpret_cast<void*>(g_realGetInstanceProcAddr.load()) == dlsym(moltenVk, kGetInstanceProcAddr), "the original is MoltenVK's");
    Check(lwjgl.lookup(moltenVk, "vkEnumerateInstanceVersion") == dlsym(moltenVk, "vkEnumerateInstanceVersion"), "a function without a wrapper");
    Check(lwjgl.lookup(moltenVk, "vkMissing") == nullptr && dlerror() != nullptr, "a failed lookup keeps its error");
    lwjgl.lookup(moltenVk, kGetInstanceProcAddr);
    Check(dlerror() == nullptr, "a lookup that worked leaves none");
    // The real LWJGL jumps to dlsym, so the caller is code that Java generated.
    const std::vector<char> generatedCode(16);
    void* const original = dlsym(moltenVk, kGetInstanceProcAddr);
    Check(platform::macos::InterceptVulkanSymbol(kGetInstanceProcAddr, original, generatedCode.data()) == Hook(), "a caller without a library");
    Check(dlerror() == nullptr, "leaves no error either");
}

void OtherFunctionLookedUpFirst() {
    platform::macos::InstallImportRebinding();
    const Caller lwjgl(kLwjgl);
    void* const moltenVk = OpenTestLibrary("libMoltenVK.dylib");
    Check(lwjgl.lookup(moltenVk, "vkCreateInstance") == reinterpret_cast<void*>(&CreateInstanceHook), "the wrapper");
    Check(reinterpret_cast<void*>(g_realGetInstanceProcAddr.load()) == dlsym(moltenVk, kGetInstanceProcAddr),
          "vkGetInstanceProcAddr is known by then");
}

void SecondLibraryLeftAlone() {
    platform::macos::InstallImportRebinding();
    const Caller lwjgl(kLwjgl);
    const Caller sdl(kSdl);
    void* const moltenVk = OpenTestLibrary("libMoltenVK.dylib");
    void* const loader = OpenTestLibrary("libvulkan.1.dylib");
    Check(lwjgl.lookup(moltenVk, kGetInstanceProcAddr) == Hook(), "the first library");
    Check(sdl.lookup(loader, kGetInstanceProcAddr) == dlsym(loader, kGetInstanceProcAddr), "the second keeps its own function");
    Check(sdl.lookup(loader, "vkCreateInstance") == dlsym(loader, "vkCreateInstance"), "for each name");
    Check(sdl.lookup(moltenVk, kGetInstanceProcAddr) == Hook(), "and everyone still agrees on the first");
}

void UseLoader(const char* file) {
    platform::macos::InstallImportRebinding();
    const Caller lwjgl(kLwjgl);
    void* const loader = OpenTestLibrary(file);

    // The loader asks its driver before the game asks the loader.
    std::uint32_t version = 0;
    reinterpret_cast<PFN_vkEnumerateInstanceVersion>(dlsym(loader, "vkEnumerateInstanceVersion"))(&version);
    Check(version == VK_API_VERSION_1_2, "the loader reaches its driver");
    Check(g_realGetInstanceProcAddr.load() == nullptr, "a loader's own lookups are not the game's");

    const auto getInstanceProcAddr = lwjgl.Find<PFN_vkGetInstanceProcAddr>(loader, kGetInstanceProcAddr);
    Check(reinterpret_cast<void*>(getInstanceProcAddr) == Hook(), "the game gets the wrapper for the loader");
    Check(reinterpret_cast<void*>(g_realGetInstanceProcAddr.load()) == dlsym(loader, kGetInstanceProcAddr), "whose original is the loader's");
    const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(getInstanceProcAddr(nullptr, "vkCreateInstance"));
    VkInstance instance = VK_NULL_HANDLE;
    const VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    Check(createInstance(&info, nullptr, &instance) == VK_SUCCESS && instance, "an instance through both libraries");
    Check(!StateOf(loader).recursion && StateOf(loader).createInstanceCalls == 1, "the loader did not reach itself");
    Check(StateOf(OpenTestLibrary("libMoltenVK.dylib")).createInstanceCalls == 1, "the driver was called once");
}

void LoaderFindsItsDriver() { UseLoader("libvulkan.1.dylib"); }
void RenamedLoaderFindsItsDriver() { UseLoader("vulkan_test_renamed_loader.dylib"); }

void ManyThreadsAtOnce() {
    platform::macos::InstallImportRebinding();
    const Caller lwjgl(kLwjgl);
    void* const moltenVk = OpenTestLibrary("libMoltenVK.dylib");
    std::atomic<int> wrong{ 0 };
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&] {
            for (int round = 0; round < 500; ++round) {
                if (lwjgl.lookup(moltenVk, "vkCreateInstance") != reinterpret_cast<void*>(&CreateInstanceHook) || !g_realGetInstanceProcAddr.load()) ++wrong;
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    Check(wrong == 0, "nobody gets a wrapper before vkGetInstanceProcAddr is known");
}

// --- Surfaces ---

struct VulkanSession {
    VulkanSession() {
        platform::macos::InstallImportRebinding();
        const Caller lwjgl(kLwjgl);
        library = OpenTestLibrary("libMoltenVK.dylib");
        getInstanceProcAddr = lwjgl.Find<PFN_vkGetInstanceProcAddr>(library, kGetInstanceProcAddr);
        const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(getInstanceProcAddr(nullptr, "vkCreateInstance"));
        const VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        createInstance(&info, nullptr, &instance);
    }

    void* WindowOfMetalSurface(CAMetalLayer* layer) {
        VkMetalSurfaceCreateInfoEXT info{};
        info.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
        info.pLayer = layer;
        const auto create = reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(getInstanceProcAddr(instance, "vkCreateMetalSurfaceEXT"));
        return Run([&](VkSurfaceKHR* surface) { return create(instance, &info, nullptr, surface); });
    }

    void* WindowOfMacOSSurface(id viewOrLayer) {
        VkMacOSSurfaceCreateInfoMVK info{};
        info.sType = VK_STRUCTURE_TYPE_MACOS_SURFACE_CREATE_INFO_MVK;
        info.pView = (__bridge const void*)viewOrLayer;
        const auto create = reinterpret_cast<PFN_vkCreateMacOSSurfaceMVK>(getInstanceProcAddr(instance, "vkCreateMacOSSurfaceMVK"));
        return Run([&](VkSurfaceKHR* surface) { return create(instance, &info, nullptr, surface); });
    }

    // The window that was tracked, or null
    template <typename Create> void* Run(Create create) {
        const std::size_t before = g_surfaces.size();
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        Check(create(&surface) == VK_SUCCESS && surface, "the real function made the surface");
        if (g_surfaces.size() == before) return nullptr;
        Check(g_surfaces.back().surface == surface && g_surfaces.back().instance == instance, "surface and instance are passed on");
        return g_surfaces.back().window;
    }

    void* library = nullptr;
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
};

NSWindow* MakeWindow(bool listed) {
    [NSApplication sharedApplication];
    if (!NSScreen.mainScreen) {
        std::cout << "  No display, so no windows.\n";
        std::exit(kSkipped);
    }
    NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                                         styleMask:NSWindowStyleMaskTitled
                                                           backing:NSBackingStoreBuffered
                                                             defer:NO];
    window.releasedWhenClosed = NO;
    if (listed) g_listedWindows.push_back((__bridge void*)window);
    return window;
}

void SurfaceFindsItsWindow() {
    VulkanSession vulkan;
    NSWindow* const helper = MakeWindow(true);
    NSWindow* const game = MakeWindow(true);
    void* const gameHandle = (__bridge void*)game;
    g_trackedWindow.window = (__bridge void*)helper; // The newest one is not the one with the surface

    // As in GLFW's cocoa_window.m
    CAMetalLayer* const layer = [CAMetalLayer layer];
    NSView* const view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 200, 100)];
    game.contentView = view;
    [view setLayer:layer];
    [view setWantsLayer:YES];
    Check(vulkan.WindowOfMetalSurface(layer) == gameHandle, "GLFW, Metal surface");
    Check(vulkan.WindowOfMacOSSurface(view) == gameHandle, "GLFW, macOS surface with a view");
    Check(vulkan.WindowOfMacOSSurface(layer) == gameHandle, "macOS surface with a layer");

    SdlStyleView* const metalView = [[SdlStyleView alloc] initWithFrame:NSMakeRect(0, 0, 200, 100)];
    metalView.wantsLayer = YES;
    [game.contentView addSubview:metalView];
    Check(vulkan.WindowOfMetalSurface((CAMetalLayer*)metalView.layer) == gameHandle, "SDL, Metal surface");
    Check(StateOf(vulkan.library).metalSurfaces == 2 && StateOf(vulkan.library).macosSurfaces == 2, "each call reached MoltenVK once");
}

void SurfaceOfOtherWindowIgnored() {
    VulkanSession vulkan;
    NSWindow* const other = MakeWindow(false);
    g_trackedWindow.window = (__bridge void*)MakeWindow(true);
    g_trackedWindow.noApi = true;
    Check(vulkan.WindowOfMacOSSurface(other.contentView) == nullptr, "a window that neither GLFW nor SDL made");
}

void SurfaceWithoutWindow() {
    VulkanSession vulkan;
    NSWindow* const window = MakeWindow(true);
    void* const handle = (__bridge void*)window;
    g_trackedWindow.window = handle;
    CAMetalLayer* const layer = [CAMetalLayer layer];
    Check(vulkan.WindowOfMetalSurface(layer) == nullptr, "a window with OpenGL is not taken");
    g_trackedWindow.noApi = true;
    Check(vulkan.WindowOfMetalSurface(layer) == handle, "the game window without OpenGL is");
    void* fromThread = nullptr;
    std::thread([&] { fromThread = vulkan.WindowOfMetalSurface(layer); }).join();
    Check(fromThread == handle, "also away from the main thread, without waiting for it");
}

void ExitWaitsForAFrame() {
    using platform::macos::PresentScope;
    std::atomic<bool> isDrawing{ false }, mayEnd{ false };
    std::thread game([&] {
        Check(platform::vulkan::BeginFrameWork(), "a frame before the exit");
        isDrawing = true;
        while (!mayEnd) std::this_thread::yield();
        platform::vulkan::EndFrameWork();
    });
    while (!isDrawing) std::this_thread::yield();
    g_isShuttingDown = true;
    Check(!platform::vulkan::BeginFrameWork(), "no new frame during the exit");
    Check(!PresentScope::WaitForOtherPresents(std::chrono::milliseconds(20)), "the exit waits for the frame");
    mayEnd = true;
    Check(PresentScope::WaitForOtherPresents(std::chrono::seconds(10)), "until it is done");
    game.join();
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        const int result = RunTests(argc, argv, {
            { "same_address_for_everyone", &SameAddressForEveryone },
            { "other_function_looked_up_first", &OtherFunctionLookedUpFirst },
            { "second_library_left_alone", &SecondLibraryLeftAlone },
            { "loader_finds_its_driver", &LoaderFindsItsDriver },
            { "renamed_loader_finds_its_driver", &RenamedLoaderFindsItsDriver },
            { "many_threads_at_once", &ManyThreadsAtOnce },
            { "surface_finds_its_window", &SurfaceFindsItsWindow },
            { "surface_of_other_window_ignored", &SurfaceOfOtherWindowIgnored },
            { "surface_without_window", &SurfaceWithoutWindow },
            { "exit_waits_for_a_frame", &ExitWaitsForAFrame },
        });
        for (const std::string& line : g_log) std::cout << "  " << line << '\n';
        return result;
    }
}
