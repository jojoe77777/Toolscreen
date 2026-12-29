#include "platform/macos/cocoa.h"

#include "platform/macos/main_thread.h"

#include "common/utils.h"
#include "platform/lifecycle.h"
#include "platform/macos/distant_viewport.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_callbacks.h"
#include "platform/macos/tracked_window.h"
#include "platform/macos/window_internal.h"
#include "platform/timing.h"
#include "render/opengl_frame.h"
#include "render/vulkan/vulkan_hooks.h"

#include <dispatch/dispatch.h>
#include <pthread.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace platform::macos {
namespace {

constinit std::mutex g_tasksMutex;
constinit std::vector<std::function<void()>> g_tasks;
constinit std::atomic<bool> g_drainQueued{ false };
constinit std::atomic<void (*)()> g_wake{ nullptr };

bool HasTasks() {
    const std::lock_guard<std::mutex> lock(g_tasksMutex);
    return !g_tasks.empty();
}

// Until the first window is visible, a config that another program holds is tried again. After that, the check for a Vulkan game
// that started before Toolscreen, which keeps its state for one thread.
void RunPeriodicChecks() {
    static std::uint64_t s_lastConfigCheckMs = 0;
    static std::uint64_t s_lastVulkanCheckMs = 0;
    const std::uint64_t nowMs = platform::GetTickMs();
    if (AreWindowHooksReady()) {
        CheckBorderless();
        if (nowMs - s_lastVulkanCheckMs < 2000) { return; }
        s_lastVulkanCheckMs = nowMs;
        VulkanHooks::WarnIfGameVulkanWasMissed(UsesVulkanWindow(), std::chrono::steady_clock::now());
    } else if (IsAnyWindowVisible()) {
        MakeWindowHooksReady();
    } else if (nowMs - s_lastConfigCheckMs >= 50) {
        s_lastConfigCheckMs = nowMs;
        lifecycle::RetryHeldConfig(false);
    }
}

// A callback of the game can pump events itself
int g_pumpDepth = 0;

} // namespace

bool IsMainThread() { return pthread_main_np() != 0; }

void RunOnMainThread(std::function<void()> task) {
    {
        const std::lock_guard<std::mutex> lock(g_tasksMutex);
        g_tasks.push_back(std::move(task));
    }
    if (GetTrackedWindow().library == WindowLibrary::Lwjgl2) {
        DrainThroughMainQueue();
    } else if (void (*const wake)() = g_wake.load()) {
        wake();
    }
}

void DrainMainThreadTasks() {
    static bool s_draining = false;
    if (s_draining) { return; }
    std::vector<std::function<void()>> tasks;
    {
        const std::lock_guard<std::mutex> lock(g_tasksMutex);
        tasks.swap(g_tasks);
    }
    s_draining = true;
    for (std::function<void()>& task : tasks) {
        @autoreleasepool {
            RunNoThrowObjC("a task for the main thread", task);
            task = nullptr; // What it holds goes away here, on the main thread and in order
        }
    }
    s_draining = false;
    // A dialog that a task opens can run the main queue. The tasks that came during it wait for the next pump, or for this.
    if (GetTrackedWindow().library == WindowLibrary::Lwjgl2 && HasTasks()) { DrainThroughMainQueue(); }
}

void DrainThroughMainQueue() {
    if (g_drainQueued.exchange(true)) { return; }
    dispatch_async(dispatch_get_main_queue(), ^{
        g_drainQueued.store(false);
        DrainMainThreadTasks();
    });
}

EventWaitScope::EventWaitScope(void (*wake)()) {
    g_wake.store(wake);
    // A task that came just before did not see the function yet.
    if (HasTasks()) { wake(); }
}

EventWaitScope::~EventWaitScope() { g_wake.store(nullptr); }

void BeginEventPump() {
    if (g_pumpDepth++ > 0) { return; }
    @autoreleasepool {
        // Minecraft reads its events between the last drawing and the swap, and a change of the mode deletes the picture there.
        if (HasDistantGameViewport()) {
            RunNoThrowObjC("the picture before an event pump", [] {
                if (PrepareOpenGlRenderer()) { FixDistantGameViewport(); }
            });
        }
        RunNoThrowObjC("the start of an event pump", [] { OnEventPumpStart(); });
    }
}

void FinishEventPump(bool queueEmpty) {
    if (--g_pumpDepth > 0) { return; }
    @autoreleasepool {
        if (queueEmpty) { RunNoThrowObjC("reading the window", [] { RefreshWindowMetrics(); }); }
        RunNoThrowObjC("the end of an event pump", [] { OnEventPumpEnd(); });
        if (!queueEmpty || g_isShuttingDown.load()) { return; }
        RunNoThrowObjC("the checks after an event pump", [] { RunPeriodicChecks(); });
        DrainMainThreadTasks();
    }
}

bool AreWindowHooksReady() { return g_gameWindowHooksReady.load(std::memory_order_acquire); }

void MakeWindowHooksReady() {
    if (AreWindowHooksReady()) { return; }
    // Also when this fails: the game must not try again with each frame.
    RunNoThrowObjC("loading the config", [] { lifecycle::RetryHeldConfig(true); });
    g_gameWindowHooksReady.store(true, std::memory_order_release);
    Log("[STARTUP] The game's window is visible; Toolscreen is active.");
    DeliverWaitingResize();
}

} // namespace platform::macos
