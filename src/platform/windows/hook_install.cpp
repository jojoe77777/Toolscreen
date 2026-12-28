#include "platform/windows/hook_install.h"

#include "MinHook.h"
#include "common/resize_perf.h"
#include "common/utils.h"
#include "platform/lifecycle.h"
#include "platform/windows/crash_handler.h"
#include "platform/windows/cursor_hooks.h"
#include "platform/windows/glfw_hooks.h"
#include "platform/windows/glfw_module.h"
#include "platform/windows/hook_chain.h"
#include "platform/windows/lwjgl_thread_guard.h"
#include "platform/windows/opengl_hooks.h"
#include "platform/windows/opengl_present.h"
#include "platform/windows/sdl_hooks.h"
#include "platform/windows/vulkan_loader.h"
#include "platform/windows/window_attach.h"
#include "testing/game_test_mode.h"
#include "version.h"

#include <algorithm>
#include <chrono>
#include <eh.h>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static std::mutex g_hookNamesMutex;
static std::map<void*, std::string> g_hookNames;

bool CreateHookOrDie(LPVOID pTarget, LPVOID pDetour, void** ppOriginal, const char* hookName) {
    if (pTarget == NULL) {
        std::string warnMsg = std::string("WARNING: ") + hookName + " function not found (NULL pointer)";
        Log(warnMsg);
        return false;
    }
    if (MH_CreateHook(pTarget, pDetour, ppOriginal) != MH_OK) {
        std::string errorMsg = std::string("ERROR: ") + hookName + " hook failed!";
        Log(errorMsg);
        return false;
    }
    LogCategory("init", "Created hook for " + std::string(hookName));
    std::lock_guard<std::mutex> lock(g_hookNamesMutex);
    g_hookNames[pTarget] = hookName;
    return true;
}

static std::mutex g_enableHooksMutex;
static std::vector<std::pair<void*, HRESULT>> g_failedHooks; // Written by MinHook during MH_EnableHook(MH_ALL_HOOKS).
static std::set<void*> g_reportedHooks;
std::atomic<size_t> g_failedHookCount{ 0 };
std::atomic<bool> g_minHookEnabled{ false };

static void WINAPI RecordFailedHook(LPVOID target, HRESULT result) { g_failedHooks.emplace_back(target, result); }

// By default one function that cannot be hooked makes MinHook drop all the others too.
void KeepHooksIndependent() { MH_SetBulkOperationMode(TRUE, &RecordFailedHook); }

// Enables all created hooks and logs each one that failed, once. A hook that failed still calls the real function, so the
// others can work without it. Returns false when MinHook could not enable any.
bool EnableCreatedHooks() {
    std::vector<std::pair<void*, HRESULT>> newFailures;
    std::vector<void*> recovered;
    MH_STATUS status = MH_OK;
    {
        std::lock_guard<std::mutex> lock(g_enableHooksMutex);
        g_failedHooks.clear();
        status = MH_EnableHook(MH_ALL_HOOKS);
        if (status == MH_OK || status == MH_ERROR_PARTIAL_FAILURE) {
            std::set<void*> failed;
            for (const auto& failure : g_failedHooks) {
                failed.insert(failure.first);
                if (!g_reportedHooks.contains(failure.first)) { newFailures.push_back(failure); }
            }
            std::set_difference(g_reportedHooks.begin(), g_reportedHooks.end(), failed.begin(), failed.end(), std::back_inserter(recovered));
            g_failedHookCount = failed.size();
            g_reportedHooks = std::move(failed);
        }
    }
    // Not under the lock: describing an address can load a DLL, which can end up here again.
    if (status != MH_OK && status != MH_ERROR_PARTIAL_FAILURE) {
        Log("ERROR: Could not enable the hooks (" + std::string(MH_StatusToString(status)) + ").");
        return false;
    }
    const auto nameOf = [](void* target) {
        std::lock_guard<std::mutex> lock(g_hookNamesMutex);
        const auto it = g_hookNames.find(target);
        return it != g_hookNames.end() ? it->second : std::string("a function");
    };
    for (const auto& [target, result] : newFailures) {
        std::ostringstream reason;
        reason << "0x" << std::hex << static_cast<unsigned long>(result);
        Log("ERROR: Could not hook " + nameOf(target) + " at " + HookChain::DescribeAddressWithOwner(target) + " (" + reason.str() +
            "). The other hooks stay active.");
    }
    for (void* target : recovered) { Log("Hooked " + nameOf(target) + " after an earlier failure."); }
    return true;
}

using LOADLIBRARYAPROC = HMODULE(WINAPI*)(LPCSTR);
using LOADLIBRARYWPROC = HMODULE(WINAPI*)(LPCWSTR);
using LOADLIBRARYEXAPROC = HMODULE(WINAPI*)(LPCSTR, HANDLE, DWORD);
using LOADLIBRARYEXWPROC = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
LOADLIBRARYAPROC oLoadLibraryA = nullptr;
LOADLIBRARYWPROC oLoadLibraryW = nullptr;
LOADLIBRARYEXAPROC oLoadLibraryExA = nullptr;
LOADLIBRARYEXWPROC oLoadLibraryExW = nullptr;
GETPROCADDRESSPROC oGetProcAddress = nullptr;

static void NotifyLateGraphicsModule(HMODULE module) {
    if (!module) return;
    VulkanHooks::NotifyModuleLoaded(module);
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(module, path, MAX_PATH)) return;
    const wchar_t* leaf = wcsrchr(path, L'\\');
    leaf = leaf ? leaf + 1 : path;
    if (_wcsicmp(leaf, L"glfw.dll") == 0) TryInstallGlfwHooks(module);
    if (_wcsicmp(leaf, L"SDL3.dll") == 0) TryInstallSdlHooks(module);
}

static thread_local int t_timedLoadLibraryDepth = 0;

static std::string LoadLibraryLeafName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

template <typename LoadCall>
static HMODULE TimedLoadLibrary(LPCWSTR widePath, LPCSTR narrowPath, LoadCall&& load) {
    if (t_timedLoadLibraryDepth > 0 || !ResizePerf::Watching()) { return load(); }
    HMODULE existing = nullptr;
    if (widePath && widePath[0] != L'\0') {
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, widePath, &existing);
    } else if (narrowPath && narrowPath[0] != '\0') {
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, narrowPath, &existing);
    }
    ++t_timedLoadLibraryDepth;
    const int64_t start = ResizePerf::NowUs();
    HMODULE module = load();
    const DWORD loadError = GetLastError();
    const int64_t duration = ResizePerf::NowUs() - start;
    --t_timedLoadLibraryDepth;
    try {
        const std::string requested = widePath ? WideToUtf8(widePath) : std::string(narrowPath ? narrowPath : "");
        ResizePerf::RecordLoadLibrary(duration, existing != nullptr && module == existing, LoadLibraryLeafName(requested));
    } catch (...) {
    }
    SetLastError(loadError);
    return module;
}

HMODULE WINAPI hkLoadLibraryA(LPCSTR path) {
    HMODULE module = TimedLoadLibrary(nullptr, path, [&] { return oLoadLibraryA ? oLoadLibraryA(path) : nullptr; });
    NotifyLateGraphicsModule(module);
    return module;
}

HMODULE WINAPI hkLoadLibraryW(LPCWSTR path) {
    HMODULE module = TimedLoadLibrary(path, nullptr, [&] { return oLoadLibraryW ? oLoadLibraryW(path) : nullptr; });
    NotifyLateGraphicsModule(module);
    return module;
}

HMODULE WINAPI hkLoadLibraryExA(LPCSTR path, HANDLE file, DWORD flags) {
    HMODULE module = TimedLoadLibrary(nullptr, path, [&] { return oLoadLibraryExA ? oLoadLibraryExA(path, file, flags) : nullptr; });
    NotifyLateGraphicsModule(module);
    return module;
}

HMODULE WINAPI hkLoadLibraryExW(LPCWSTR path, HANDLE file, DWORD flags) {
    HMODULE module = TimedLoadLibrary(path, nullptr, [&] { return oLoadLibraryExW ? oLoadLibraryExW(path, file, flags) : nullptr; });
    NotifyLateGraphicsModule(module);
    return module;
}

FARPROC WINAPI hkGetProcAddress(HMODULE module, LPCSTR name) {
    FARPROC realFunction = oGetProcAddress ? oGetProcAddress(module, name) : nullptr;
    return VulkanHooks::InterceptLoaderGetProcAddress(module, name, realFunction);
}

static constexpr auto kGameWindowHookDelay = std::chrono::seconds(2);

static std::thread& g_hookCompatThread = *new std::thread;
static std::atomic<bool> g_stopHookCompat{ false };

// Blocks until one game window has existed continuously for
// kGameWindowHookDelay. A window that disappears early (such as a bootstrap
// window) restarts the wait. Returns the window, or NULL on shutdown.
static HWND WaitForStableGameWindow() {
    HWND tracked = NULL;
    const auto waitStart = std::chrono::steady_clock::now();
    auto firstSeen = waitStart;
    int windowsLogged = 0;
    bool warned = false;
    while (!g_stopHookCompat.load(std::memory_order_acquire) && !g_isShuttingDown.load(std::memory_order_acquire)) {
        const bool trackedAlive = tracked && IsWindow(tracked);
        if (!trackedAlive || !IsWindowVisible(tracked)) {
            // Prefer a visible window over a hidden one we were already timing.
            const HWND candidate = FindGameWindow();
            if (candidate != tracked && (!trackedAlive || (candidate && IsWindowVisible(candidate)))) {
                tracked = candidate;
                firstSeen = std::chrono::steady_clock::now();
                if (tracked && windowsLogged++ < 5) {
                    wchar_t className[64]{};
                    GetClassNameW(tracked, className, 64);
                    Log("[STARTUP] Game window found (class " + WideToUtf8(className) + "); waiting 2s before installing hooks.");
                }
            }
        }
        if (!tracked && !warned && std::chrono::steady_clock::now() - waitStart >= std::chrono::seconds(60)) {
            warned = true;
            Log("[STARTUP] WARNING: No game window after 60s. The overlay starts when one opens.");
        }
        lifecycle::RetryHeldConfig(false);
        if (tracked && std::chrono::steady_clock::now() - firstSeen >= kGameWindowHookDelay) {
            return tracked;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return NULL;
}

// Installs every hook except the Vulkan proc-address capture, which DllMain
// installs immediately so it sees LWJGL's Vulkan instance/device creation.
static void InstallGameWindowHooks(HWND gameWindow) {
    LogCategory("init", "Setting up game-window hooks...");

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    HMODULE hUser32 = GetModuleHandle(L"user32.dll");
    HMODULE hGlfw = GlfwModule::FindForWindow(gameWindow);
    HMODULE hSdl = GetModuleHandle(L"SDL3.dll");
    HMODULE hKernel32 = GetModuleHandle(L"kernel32.dll");

    if (!hUser32) {
        Log("ERROR: GetModuleHandle(user32.dll) returned NULL");
        return;
    }

#define HOOK(mod, name) CreateHookOrDie(GetProcAddress(mod, #name), &hk##name, &o##name, #name)
    if (hOpenGL32) {
        HOOK(hOpenGL32, wglSwapBuffers);
        HOOK(hOpenGL32, glBindTexture);
    }
    // Keep the established export-hook range intact and add the 26.2 renderer.
    if (IsVersionInRange(g_gameVersion, GameVersion(1, 0, 0), GameVersion(1, 21, 0)) ||
        IsMinecraft26_2FinalOrNewer(g_gameVersion)) {
        if (hOpenGL32 && HOOK(hOpenGL32, glViewport)) {
            g_glViewportHookCount.fetch_add(1);
            LogCategory("init", "Initial glViewport hook created via opengl32.dll");
        }
    }
    HOOK(hUser32, SetCursorPos);
    HOOK(hUser32, GetCursorPos);
    HOOK(hUser32, GetClientRect);
    HOOK(hUser32, ClipCursor);
    HOOK(hUser32, SetCursor);
    HOOK(hUser32, GetRawInputData);
    if (hKernel32) {
        HOOK(hKernel32, LoadLibraryA);
        HOOK(hKernel32, LoadLibraryW);
        HOOK(hKernel32, LoadLibraryExA);
        HOOK(hKernel32, LoadLibraryExW);
    }
    if (hGlfw) TryInstallGlfwHooks(hGlfw);
    else LogCategory("init", "[WINDOW] glfw.dll is not loaded yet; its hooks will install when it loads.");
    if (hSdl) TryInstallSdlHooks(hSdl);
    else LogCategory("init", "[WINDOW] SDL3.dll is not loaded yet; its hooks will install when it loads.");
#undef HOOK

    LPVOID pGlBindFramebuffer = hOpenGL32 ? GetProcAddress(hOpenGL32, "glBindFramebuffer") : nullptr;
    if (pGlBindFramebuffer != NULL) {
        CreateHookOrDie(pGlBindFramebuffer, &hkglBindFramebuffer, &oglBindFramebuffer, "glBindFramebuffer");
    } else {
        LogCategory("init",
                    "WARNING: glBindFramebuffer not found in opengl32.dll - will attempt to hook via WGL/GLEW after context init");
    }

    LPVOID pGlBlitNamedFramebuffer = hOpenGL32 ? GetProcAddress(hOpenGL32, "glBlitNamedFramebuffer") : nullptr;
    if (pGlBlitNamedFramebuffer != NULL) {
        CreateHookOrDie(pGlBlitNamedFramebuffer, &hkglBlitNamedFramebuffer, &oglBlitNamedFramebuffer, "glBlitNamedFramebuffer");
    } else {
        LogCategory("init",
                    "WARNING: glBlitNamedFramebuffer not found in opengl32.dll - will attempt to hook via GLEW after context init");
    }

    LPVOID pGlBlitFramebuffer = hOpenGL32 ? GetProcAddress(hOpenGL32, "glBlitFramebuffer") : nullptr;
    if (pGlBlitFramebuffer != NULL) {
        if (CreateHookOrDie(pGlBlitFramebuffer, &hkglBlitFramebuffer, &oglBlitFramebuffer, "glBlitFramebuffer")) {
            g_glBlitFramebufferHooked.store(true, std::memory_order_release);
        }
    } else {
        LogCategory("init",
                    "WARNING: glBlitFramebuffer not found in opengl32.dll - will attempt to hook via WGL/GLEW after context init");
    }

    for (int attempt = 0; !EnableCreatedHooks(); ++attempt) {
        if (attempt == 3) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    g_minHookEnabled.store(true, std::memory_order_release);
    // Close the GetModuleHandle/LoadLibrary-hook handoff: GLFW may have
    // loaded after the first probe but before these loader hooks went live.
    if (HMODULE lateGlfw = GlfwModule::FindForWindow(gameWindow)) {
        TryInstallGlfwHooks(lateGlfw);
        AdoptExistingGlfwWindow(lateGlfw, gameWindow);
    }
    if (HMODULE lateSdl = GetModuleHandleW(L"SDL3.dll")) {
        TryInstallSdlHooks(lateSdl);
        AdoptExistingSdlWindow(lateSdl, gameWindow);
    }

    g_gameWindowHooksReady.store(true, std::memory_order_release);
    const size_t failedHooks = g_failedHookCount;
    Log("[STARTUP] Game-window hooks enabled" + (failedHooks ? ", " + std::to_string(failedHooks) + " failed." : std::string(".")));
}

static void HookThreadMain() {
    const HWND gameWindow = WaitForStableGameWindow();
    if (!gameWindow) return;
    lifecycle::RetryHeldConfig(true);
    InstallGameWindowHooks(gameWindow);
    GameTest::StartRunner(gameWindow);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    int hookRetriesLeft = 5;
    while (!g_stopHookCompat.load(std::memory_order_acquire) && !g_isShuttingDown.load(std::memory_order_acquire)) {
        // Another program may have been changing the same function at that moment.
        if (g_failedHookCount > 0 && hookRetriesLeft-- > 0) { EnableCreatedHooks(); }
        HookChain::RefreshAllThirdPartyHookChains();
        VulkanHooks::WarnIfGameVulkanWasMissed(IsTrackedGlfwNoApiWindow() || IsTrackedSdlNoApiWindow(),
                                               std::chrono::steady_clock::now());
        LwjglThreadGuard::Restore();

        for (int i = 0; i < 20; i++) {
            if (g_stopHookCompat.load(std::memory_order_acquire) || g_isShuttingDown.load(std::memory_order_acquire)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

void StartHookThread() {
    g_stopHookCompat.store(false, std::memory_order_release);
    g_hookCompatThread = std::thread([]() {
        _set_se_translator(SEHTranslator);
        lifecycle::RunStep("The hook thread", [] { HookThreadMain(); });
    });
}

void StopHookThread() {
    g_stopHookCompat.store(true, std::memory_order_release);
    if (g_hookCompatThread.joinable()) { g_hookCompatThread.join(); }
}
