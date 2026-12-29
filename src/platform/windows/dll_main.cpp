#include "platform/windows/dll_main.h"

#include "MinHook.h"
#include "common/resize_perf.h"
#include "common/utils.h"
#include "platform/lifecycle.h"
#include "platform/paths.h"
#include "platform/process.h"
#include "platform/windows/hook_install.h"
#include "platform/windows/input_low_level_hook.h"
#include "platform/windows/input_setting_override.h"
#include "platform/windows/input_settings.h"
#include "platform/windows/lwjgl_thread_guard.h"
#include "platform/windows/vulkan_loader.h"
#include "platform/windows/window_messages.h"
#include "testing/game_test_mode.h"
#include "version.h"

#include <Psapi.h>
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Msimg32.lib")
#pragma comment(lib, "opengl32.lib")
#pragma comment(lib, "libglew32.lib")
#pragma comment(lib, "DbgHelp.lib")

HMODULE g_hModule = NULL;

static uint64_t FileTimeNow() {
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    return (static_cast<uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
}

static uint64_t ProcessStartFileTime() {
    FILETIME start{}, exit{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &start, &exit, &kernel, &user);
    return (static_cast<uint64_t>(start.dwHighDateTime) << 32) | start.dwLowDateTime;
}

// Programs started from the game inherit the Vulkan layer variables, so the Vulkan loader loads this DLL into them too.
bool ShouldStayInertInProcess(const std::wstring& layerHostPid, DWORD ownPid, const std::wstring& exeName, bool hasJvm) {
    return !layerHostPid.empty() && layerHostPid != std::to_wstring(ownPid) && !hasJvm && _wcsicmp(exeName.c_str(), L"java.exe") != 0 &&
           _wcsicmp(exeName.c_str(), L"javaw.exe") != 0;
}

// For a game on Java 8 the wrapper names Toolscreen in JDK_JAVA_OPTIONS, for mods that start the game again in a newer Java. Every other
// newer Java that the game starts reads it too.
bool IsHelperOfRestartedGame(std::wstring commandLine, std::wstring javaOptions) {
    for (std::wstring* text : { &commandLine, &javaOptions }) { CharLowerBuffW(text->data(), static_cast<DWORD>(text->size())); }
    const auto has = [&commandLine](const wchar_t* text) { return commandLine.find(text) != std::wstring::npos; };
    if (javaOptions.find(L"toolscreen.dll") == std::wstring::npos || has(L"-agentpath:")) return false;
    // lwjgl3ify has the arguments of the game in a file. It names that file to a helper first, which then starts the game.
    return !has(L"--accesstoken") && (!has(L"lwjgl3ify-relaunch-") || has(L"relauncherstub"));
}

static bool g_inertInThisProcess = false;

// The wrapper lets Java load this DLL with -agentpath. DllMain has started everything by then. Any other result ends the game.
extern "C" __declspec(dllexport) int __stdcall Agent_OnLoad(void*, char*, void*) { return 0; }

// Tells a second copy that this one checks for other copies. Versions without this export start in any case.
extern "C" __declspec(dllexport) void ToolscreenAllowsOneCopyPerProcess() {}

static HANDLE g_activeCopyMarker = NULL; // Windows closes it when the process ends.

// Two injectors can load Toolscreen from different folders. Both copies would hook and draw, so the later one stays inactive.
// Returns the path of the copy that is already there, or an empty string.
std::wstring FindActiveCopy(HMODULE self, HANDLE& marker) {
    const std::wstring name = L"Local\\ToolscreenActiveCopy-" + std::to_wstring(GetCurrentProcessId());
    marker = CreateMutexW(NULL, FALSE, name.c_str());
    const bool markerTaken = marker != NULL && GetLastError() == ERROR_ALREADY_EXISTS;

    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) { bytes = 0; }
    const size_t count = (std::min<size_t>)(bytes / sizeof(HMODULE), std::size(modules));
    std::wstring other;
    for (size_t i = 0; i < count && other.empty(); ++i) {
        if (modules[i] == self) continue;
        const bool hasCheck = GetProcAddress(modules[i], "ToolscreenAllowsOneCopyPerProcess") != nullptr;
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(modules[i], path, MAX_PATH);
        const wchar_t* leaf = wcsrchr(path, L'\\');
        // Another new copy that is still waiting to start does not have the marker, and will stay inactive itself.
        if (hasCheck ? markerTaken : (leaf && _wcsicmp(leaf + 1, L"Toolscreen.dll") == 0)) { other = path; }
    }
    if (markerTaken && other.empty()) { other = L"unknown path"; }
    if (!other.empty() && marker) {
        CloseHandle(marker);
        marker = NULL;
    }
    return other;
}

// The active copy keeps latest.log open, so this copy writes a log of its own next to it.
static void LogInactiveCopy(HMODULE self, const std::wstring& other) {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(self, path, MAX_PATH);
    const std::string message = "[STARTUP] This copy of Toolscreen v" + GetToolscreenVersionString() + " (" +
                                WideToUtf8(SanitizePathForDisplay(std::wstring(path))) +
                                ") stays inactive, because another copy is already running in this game: " +
                                WideToUtf8(SanitizePathForDisplay(other));
    OutputDebugStringA(("Toolscreen: " + message + "\n").c_str());
    const std::wstring toolscreenPath = GetToolscreenPath();
    LogSession session;
    if (toolscreenPath.empty() || !AcquireLatestLogSession(toolscreenPath + L"\\logs", session)) return;
    std::ofstream(std::filesystem::path(session.logFilePath), std::ios::binary) << BuildLogSessionHeader(session) << message << "\n";
    ReleaseLatestLogSession(session);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) try {
    if (g_inertInThisProcess) return TRUE;
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        // The wrapper only wants to know whether Java can load this file.
        g_inertInThisProcess = GetEnvironmentVariableW(L"TOOLSCREEN_CHECK_ONLY", nullptr, 0) != 0;
        if (g_inertInThisProcess) return TRUE;
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(NULL, exePath, MAX_PATH);
        g_inertInThisProcess = ShouldStayInertInProcess(GetEnvironmentVariableWide(VulkanHooks::kLayerHostPidVariable), GetCurrentProcessId(),
                                                        std::filesystem::path(exePath).filename().wstring(), GetModuleHandleW(L"jvm.dll") != NULL) ||
                               IsHelperOfRestartedGame(GetCommandLineW(), GetEnvironmentVariableWide(L"JDK_JAVA_OPTIONS"));
        if (g_inertInThisProcess) return TRUE;
        if (const std::wstring other = FindActiveCopy(hModule, g_activeCopyMarker); !other.empty()) {
            g_inertInThisProcess = true;
            LogInactiveCopy(hModule, other);
            return TRUE;
        }
        const uint64_t attachStart = FileTimeNow();
        LwjglThreadGuard::Start();
        GameTest::InitializeFromEnvironment();
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)DllMain,
                           &g_hModule);

        ResizePerf::SetMessageNamer(&DescribeWindowMessage);
        lifecycle::Begin();
        // Layer activation is capability-based: it is inert for OpenGL-only
        // clients and works when a launcher omits a Minecraft version flag.
        lifecycle::RunStep("Enabling the Vulkan layer", [hModule] {
            // On failure its newest line says why.
            if (!VulkanHooks::EnableProcessLocalObsRedirectLayer(hModule)) { LogLastHeldInitLine(); }
        });
        lifecycle::LoadConfigAndStartThreads();

        if (MH_Initialize() != MH_OK) {
            Log("ERROR: MH_Initialize() failed!");
            return TRUE;
        }
        // Before the hooks become independent: its two hooks only work as a pair.
        VulkanHooks::HookLoadedVulkanLoader();
        KeepHooksIndependent();

        // Vulkan context capture is the one hook that must run before the game
        // window exists: LWJGL resolves vkGetInstanceProcAddr and creates its
        // instance/device during window setup. Everything else waits for the
        // game window (see InstallGameWindowHooks).
        HMODULE hKernel32 = GetModuleHandle(L"kernel32.dll");
        if (!hKernel32 ||
            !CreateHookOrDie(GetProcAddress(hKernel32, "GetProcAddress"), &hkGetProcAddress, &oGetProcAddress, "GetProcAddress") ||
            MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
            Log("ERROR: Failed to enable the Vulkan proc-address capture hook.");
        } else {
            LogCategory("init", "Vulkan capture hook enabled; remaining hooks wait for the game window.");
        }

        StartHookThread();

        lifecycle::RunStep("Reading the input settings", [] {
            const InputSettingOverride::Lock lock;
            RestoreAbandonedInputSettings();

            // Save the original Windows mouse speed so we can restore it on exit
            SaveOriginalWindowsMouseSpeed();

            SaveOriginalKeyRepeatSettings();
        });
        Log("[STARTUP] Loaded " + std::to_string(static_cast<int64_t>(attachStart - ProcessStartFileTime()) / 10000) + "ms after the game process started, in " +
            std::to_string(static_cast<int64_t>(FileTimeNow() - attachStart) / 10000) + "ms.");

    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        // We should do MINIMAL cleanup here. Windows will automatically clean up:
        // - GPU resources (driver handles cleanup)
        // - Thread handles
        // 1. Other threads may still be running

        // lpReserved is non-NULL when the process is exiting (not a FreeLibrary). By then Windows has terminated
        // every other thread, possibly while one held a lock, so only do what still matters: restore the system
        // settings, save the config and flush the log without waiting on locks a dead thread may own.
        const bool processExiting = lpReserved != nullptr;
        lifecycle::BeginExit(processExiting);

        if (processExiting) {
            lifecycle::EndProcessExit();
            return TRUE;
        }

        LwjglThreadGuard::Stop();
        // First, since it can start the threads that StopThreads ends.
        StopHookThread();
        lifecycle::StopThreads();
        StopLowLevelKeyboardHookThread();
        VulkanHooks::Shutdown();
        lifecycle::CloseLog();

        if (g_activeCopyMarker) {
            CloseHandle(g_activeCopyMarker);
            g_activeCopyMarker = NULL;
        }
    }
    return TRUE;
} catch (...) {
    // An exception that leaves DllMain ends the game. FALSE would unload the DLL under its running threads.
    lifecycle::RunStep(ul_reason_for_call == DLL_PROCESS_ATTACH ? "Starting Toolscreen" : "Stopping Toolscreen", [] { throw; });
    return TRUE;
}
