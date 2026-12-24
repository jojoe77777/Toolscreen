#include "features/fake_cursor.h"
#include "features/cursor_trail.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "hooks/input_hook.h"
#include "testing/game_test_mode.h"
#include "runtime/input_setting_override.h"
#include "runtime/logic_thread.h"
#include "render/mirror_thread.h"
#include "render/obs_thread.h"
#include "common/font_assets.h"
#include "common/lwjgl_thread_guard.h"
#include "common/profiler.h"
#include "common/resize_perf.h"
#include "render/render.h"
#include "render/render_backend.h"
#include "render/vulkan/vulkan_hooks.h"
#include "platform/resource.h"
#include "common/i18n.h"
#include "hooks/glfw_module.h"
#include "hooks/hook_chain.h"
#include "common/utils.h"
#include "version.h"
#include "features/browser_overlay.h"
#include "features/virtual_camera.h"
#include "features/window_overlay.h"
#include "features/ninjabrain_client.h"

#include "MinHook.h"
#include <array>
#include <DbgHelp.h>
#include <Psapi.h>
#include <ShlObj.h>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <intrin.h>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <synchapi.h>
#include <thread>
#include <unordered_set>
#include <windowsx.h>

#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Msimg32.lib")
#pragma comment(lib, "opengl32.lib")
#pragma comment(lib, "libglew32.lib")
#pragma comment(lib, "DbgHelp.lib")

#define STB_IMAGE_IMPLEMENTATION
#define STBI_WINDOWS_UTF8
#include "imgui_impl_opengl3.h"
#include "imgui_impl_win32.h"
#include "third_party/stb_image.h"

extern "C" NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID* BaseOfImage);

Config g_config;
Config g_sharedConfig;
std::atomic<bool> g_configIsDirty{ false };

std::atomic<uint64_t> g_configSnapshotVersion{ 0 };

// CONFIG SNAPSHOT (RCU) - Lock-free immutable config for reader threads
// The mutable g_config is only touched by the GUI/main thread.
// Reader threads call GetConfigSnapshot() for a safe, lock-free snapshot.
static std::atomic<std::shared_ptr<const Config>> g_configSnapshot;

void PublishConfigSnapshot() {
    PublishConfigSnapshot(g_config);
}

void PublishConfigSnapshot(const Config& config) {
    Config sanitizedConfig = config;
    SanitizeConfigKeyRebindsForCannotTypeTriggers(sanitizedConfig);
    RemoveMissingHotkeyModes(sanitizedConfig, /*logChanges=*/false);
    auto snapshot = std::make_shared<const Config>(std::move(sanitizedConfig));
    // Lock-free publish: atomic store of shared_ptr.
    g_configSnapshot.store(std::move(snapshot), std::memory_order_release);

    g_configSnapshotVersion.fetch_add(1, std::memory_order_release);
}

bool PublishConfigSnapshotIfUnchanged(const std::shared_ptr<const Config>& expectedSnapshot, const Config& config) {
    Config sanitizedConfig = config;
    SanitizeConfigKeyRebindsForCannotTypeTriggers(sanitizedConfig);
    auto snapshot = std::make_shared<const Config>(std::move(sanitizedConfig));
    auto expected = expectedSnapshot;
    if (!g_configSnapshot.compare_exchange_strong(expected, std::move(snapshot), std::memory_order_acq_rel, std::memory_order_acquire)) {
        return false;
    }

    g_configSnapshotVersion.fetch_add(1, std::memory_order_release);
    return true;
}

std::shared_ptr<const Config> GetConfigSnapshot() {
    // Lock-free read: atomic load of shared_ptr.
    return g_configSnapshot.load(std::memory_order_acquire);
}

// Guards the published mode-ID and game-state double buffers. Readers copy under a shared lock so a
// writer can never reassign a buffer string while another thread is still copying it.
static std::shared_mutex g_publishedStateBuffersLock;

std::string GetPublishedCurrentModeId() {
    std::shared_lock<std::shared_mutex> lock(g_publishedStateBuffersLock);
    return g_modeIdBuffers[g_currentModeIdIndex.load(std::memory_order_acquire)];
}

void PublishCurrentModeIdBuffer(const std::string& modeId) {
    std::unique_lock<std::shared_mutex> lock(g_publishedStateBuffersLock);
    const int nextIndex = 1 - g_currentModeIdIndex.load(std::memory_order_relaxed);
    g_modeIdBuffers[nextIndex] = modeId;
    g_currentModeIdIndex.store(nextIndex, std::memory_order_release);
}

std::string GetPublishedGameState() {
    std::shared_lock<std::shared_mutex> lock(g_publishedStateBuffersLock);
    return g_gameStateBuffers[g_currentGameStateIndex.load(std::memory_order_acquire)];
}

void PublishGameStateBufferIfChanged(const std::string& state) {
    std::unique_lock<std::shared_mutex> lock(g_publishedStateBuffersLock);
    const int currentIdx = g_currentGameStateIndex.load(std::memory_order_relaxed);
    if (g_gameStateBuffers[currentIdx] == state) { return; }
    const int nextIdx = 1 - currentIdx;
    g_gameStateBuffers[nextIdx] = state;
    g_currentGameStateIndex.store(nextIdx, std::memory_order_release);
}

// HOTKEY SECONDARY MODE STATE - Thread-safe runtime state separated from Config
static std::vector<std::string> g_hotkeySecondaryModes;
std::mutex g_hotkeySecondaryModesMutex;

std::string GetHotkeySecondaryMode(size_t hotkeyIndex) {
    std::lock_guard<std::mutex> lock(g_hotkeySecondaryModesMutex);
    if (hotkeyIndex < g_hotkeySecondaryModes.size()) { return g_hotkeySecondaryModes[hotkeyIndex]; }
    return "";
}

void SetHotkeySecondaryMode(size_t hotkeyIndex, const std::string& mode) {
    std::lock_guard<std::mutex> lock(g_hotkeySecondaryModesMutex);
    if (hotkeyIndex >= g_hotkeySecondaryModes.size()) { g_hotkeySecondaryModes.resize(hotkeyIndex + 1); }
    g_hotkeySecondaryModes[hotkeyIndex] = mode;
}

void ResetAllHotkeySecondaryModes() {
    std::lock_guard<std::mutex> lock(g_hotkeySecondaryModesMutex);
    g_hotkeySecondaryModes.resize(g_config.hotkeys.size());
    for (size_t i = 0; i < g_config.hotkeys.size(); ++i) { g_hotkeySecondaryModes[i] = g_config.hotkeys[i].secondaryMode; }
}

void ResetAllHotkeySecondaryModes(const Config& config) {
    std::lock_guard<std::mutex> lock(g_hotkeySecondaryModesMutex);
    g_hotkeySecondaryModes.resize(config.hotkeys.size());
    for (size_t i = 0; i < config.hotkeys.size(); ++i) { g_hotkeySecondaryModes[i] = config.hotkeys[i].secondaryMode; }
}

void ResizeHotkeySecondaryModes(size_t count) {
    std::lock_guard<std::mutex> lock(g_hotkeySecondaryModesMutex);
    g_hotkeySecondaryModes.resize(count);
}

TempSensitivityOverride g_tempSensitivityOverride;
std::mutex g_tempSensitivityMutex;

void ClearTempSensitivityOverride() {
    std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);
    g_tempSensitivityOverride.active = false;
    g_tempSensitivityOverride.sensitivityX = 1.0f;
    g_tempSensitivityOverride.sensitivityY = 1.0f;
    g_tempSensitivityOverride.activeSensHotkeyIndex = -1;
}

void OnSensitivityHotkeyRemoved(int index) {
    {
        std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);
        int& activeIndex = g_tempSensitivityOverride.activeSensHotkeyIndex;
        if (activeIndex > index) {
            --activeIndex;
            return;
        }
        // -1 is a hotkey without toggle, which could be the removed one.
        if (activeIndex != index && activeIndex != -1) return;
    }
    ClearTempSensitivityOverride();
}

std::atomic<bool> g_cursorsNeedReload{ false };
std::atomic<bool> g_showGui{ false };
std::atomic<bool> g_imageOverlaysVisible{ true };
std::atomic<bool> g_windowOverlaysVisible{ true };
std::atomic<bool> g_ninjabrainOverlayVisible{ true };
std::atomic<bool> g_browserOverlaysVisible{ true };
std::string g_currentlyEditingMirror;
std::string g_selectedMirrorName;
int g_selectedMirrorOutW = 0, g_selectedMirrorOutH = 0;
int g_selectedMirrorScreenX = 0, g_selectedMirrorScreenY = 0;
int g_selectedMirrorScreenW = 0, g_selectedMirrorScreenH = 0;
std::string g_scrollToMirrorName;
std::string g_selectedWindowOverlayName;
int g_selectedWindowOverlayScreenX = 0, g_selectedWindowOverlayScreenY = 0;
int g_selectedWindowOverlayScreenW = 0, g_selectedWindowOverlayScreenH = 0;
std::string g_scrollToWindowOverlayName;
bool g_windowOverlayCropMode = false;
std::string g_selectedImageName;
int g_selectedImageScreenX = 0, g_selectedImageScreenY = 0;
int g_selectedImageScreenW = 0, g_selectedImageScreenH = 0;
std::string g_scrollToImageName;
bool g_imageCropMode = false;
std::atomic<HWND> g_minecraftHwnd{ NULL };
std::atomic<bool> g_gameWindowHooksReady{ false };
std::wstring g_toolscreenPath;
std::string g_currentModeId = "";
std::mutex g_modeIdMutex;
// Lock-free mode ID access (double-buffered) - input handlers read from these without locking
std::string g_modeIdBuffers[2] = { "", "" };
std::atomic<int> g_currentModeIdIndex{ 0 };
std::atomic<bool> g_screenshotRequested{ false };
std::atomic<bool> g_pendingImageLoad{ false };
std::string g_configLoadError;
std::mutex g_configErrorMutex;
std::wstring g_modeFilePath;
std::atomic<bool> g_configLoadFailed{ false };
std::atomic<bool> g_configLoaded{ false };
std::unordered_map<std::string, std::chrono::steady_clock::time_point> g_hotkeyTimestamps;
std::atomic<bool> g_guiNeedsRecenter{ true };
std::atomic<bool> g_wasCursorVisible{ true };
std::atomic<bool> g_forceVisibleCursorWhileGuiOpen{ false };
constexpr int kDeferredGuiGlfwCursorModeNone = 0;
std::atomic<int> g_deferredGuiGlfwCursorMode{ kDeferredGuiGlfwCursorModeNone };
std::atomic<void*> g_lastGlfwCursorWindow{ nullptr };
constexpr int kDeferredGuiSdlRelativeMouseModeNone = -1;
std::atomic<int> g_deferredGuiSdlRelativeMouseMode{ kDeferredGuiSdlRelativeMouseModeNone };
std::atomic<void*> g_lastSdlCursorWindow{ nullptr };
// Lock-free GUI toggle debounce timestamp
std::atomic<int64_t> g_lastGuiToggleTimeMs{ 0 };

enum CapturingState { NONE = 0, DISABLED = 1, NORMAL = 2 };
std::atomic<CapturingState> g_capturingMousePos{ CapturingState::NONE };

std::unordered_set<DWORD> g_hotkeyMainKeys;
std::mutex g_hotkeyMainKeysMutex;

std::mutex g_hotkeyTimestampsMutex;

std::atomic<bool> g_imageDragMode{ false };
std::string g_draggedImageName = "";
std::mutex g_imageDragMutex;

std::atomic<bool> g_windowOverlayDragMode{ false };
std::atomic<bool> g_browserOverlayDragMode{ false };

std::atomic<bool> g_mirrorDragMode{ false };
std::atomic<bool> g_ninjabrainOverlayDragMode{ false };

std::atomic<bool> g_overlayEditorMode{ false };

std::atomic<bool> g_interactiveCreateRequested{ false };
std::atomic<bool> g_interactiveCreateRelativeToScreen{ false };
std::atomic<bool> g_interactiveCreateCancel{ false };
std::atomic<int> g_interactiveCreateStage{ 0 };

std::ofstream logFile;
std::mutex g_logFileMutex;
static LogSession g_logSession;
HMODULE g_hModule = NULL;

GameVersion g_gameVersion;

std::atomic<bool> g_glewLoaded{ false };
// GLEW owns process-global dispatch tables.  Only the first real Minecraft
// WGL context is allowed to populate them (a loader/bootstrap context must
// never win this race).
static std::mutex g_openGlInitializationMutex;
static HGLRC g_openGlRenderContext = NULL;
AtomicWndProc g_originalWndProc;
std::atomic<HWND> g_subclassedHwnd{ NULL };
std::atomic<bool> g_hwndChanged{ false };
std::atomic<bool> g_isShuttingDown{ false };
std::atomic<bool> g_allImagesLoaded{ false };
std::atomic<bool> g_isTransitioningMode{ false };
std::atomic<bool> g_skipViewportAnimation{ false };

ModeTransitionAnimation g_modeTransition;
std::mutex g_modeTransitionMutex;
// Read through GetViewportTransitionGeometry and GetViewportTransitionTargetModeId
ViewportTransitionSnapshot g_viewportTransitionSnapshots[2];
std::atomic<int> g_viewportTransitionSnapshotIndex{ 0 };
std::shared_mutex g_viewportTransitionSnapshotLock;

PendingModeSwitch g_pendingModeSwitch;
std::mutex g_pendingModeSwitchMutex;

std::atomic<double> g_lastFrameTimeMs{ 0.0 };
std::atomic<double> g_originalFrameTimeMs{ 0.0 };

std::chrono::high_resolution_clock::time_point g_lastFrameEndTime = std::chrono::high_resolution_clock::now();
std::mutex g_fpsLimitMutex;
HANDLE g_highResTimer = NULL;
int g_originalWindowsMouseSpeed = 0;                      // Original Windows mouse speed to restore on exit
std::atomic<bool> g_windowsMouseSpeedApplied{ false };
FILTERKEYS g_originalFilterKeys = { sizeof(FILTERKEYS) };
std::atomic<bool> g_filterKeysApplied{ false };
std::atomic<bool> g_originalFilterKeysCaptured{ false };

std::string g_lastFrameModeId = "";
std::mutex g_lastFrameModeIdMutex;
// Lock-free last frame mode ID for viewport hook
std::string g_lastFrameModeIdBuffers[2] = { "", "" };
std::atomic<int> g_lastFrameModeIdIndex{ 0 };
std::string g_gameStateBuffers[2] = { "title", "title" };
std::atomic<int> g_currentGameStateIndex{ 0 };
const ModeConfig* g_currentMode = nullptr;

std::atomic<bool> g_gameWindowActive{ false };
// Set when the window was subclassed while in the background, cleared by the first focus message the
// subclassed procedure sees or by ApplyPendingInitialInputState.
std::atomic<bool> g_pendingInitialInputStateApply{ false };

// Thread objects and what their threads use are never destroyed. When the process exits, Windows has already ended the
// threads, and destroying a std::thread that was not joined calls abort().
std::thread& g_monitorThread = *new std::thread;
std::thread& g_imageMonitorThread = *new std::thread;
static std::thread& g_hookCompatThread = *new std::thread;
static std::atomic<bool> g_stopHookCompat{ false };
HANDLE g_resizeThread = NULL;
std::atomic<bool> g_stopMonitoring{ false };
std::atomic<bool> g_stopImageMonitoring{ false };
std::wstring g_stateFilePath;
std::wstring g_hermesAliveFilePath;
std::wstring g_stateOutputFilePath;
std::atomic<bool> g_isStateOutputAvailable{ false };
std::atomic<bool> g_isModernLoadingScreen{ false };
std::atomic<GameStateSourceKind> g_activeGameStateSource{ GameStateSourceKind::None };

std::vector<DecodedImageData> g_decodedImagesQueue;
std::mutex g_decodedImagesMutex;

std::atomic<GLuint> g_cachedGameTextureId{ UINT_MAX };
std::atomic<GLuint> g_lastTrackedGameFramebufferTextureId{ UINT_MAX };
std::atomic<GLuint> g_lastTrackedGameTextureBindId{ UINT_MAX };
std::atomic<DWORD> g_lastSwapBuffersThreadId{ 0 };

std::atomic<HCURSOR> g_specialCursorHandle{ NULL };

std::atomic<bool> g_graphicsHookDetected{ false };
std::atomic<HMODULE> g_graphicsHookModule{ NULL };
std::chrono::steady_clock::time_point g_lastGraphicsHookCheck = std::chrono::steady_clock::now();
extern const int GRAPHICS_HOOK_CHECK_INTERVAL_MS = 2000;

std::atomic<bool> g_obsCaptureReady{ false };

void LoadConfig();
void SaveConfig();
void RenderSettingsGUI();
void AttemptAggressiveGlViewportHook();
void ApplyWindowsMouseSpeed();
void ApplyKeyRepeatSettings();

void InvalidateTrackedGameTextureId(bool clearSwapThread, bool clearCachedTexture) {
    if (clearCachedTexture) {
        g_cachedGameTextureId.store(UINT_MAX, std::memory_order_release);
    }
    g_lastTrackedGameFramebufferTextureId.store(UINT_MAX, std::memory_order_release);
    g_lastTrackedGameTextureBindId.store(UINT_MAX, std::memory_order_release);
    if (clearSwapThread) {
        g_lastSwapBuffersThreadId.store(0, std::memory_order_release);
    }
}

void SyncVirtualCameraRuntimeState(bool enabled) {
    static constexpr auto kVirtualCameraRetryInterval = std::chrono::milliseconds(100);
    static auto s_lastStartAttempt = std::chrono::steady_clock::time_point{};
    static uint32_t s_lastAttemptWidth = 0;
    static uint32_t s_lastAttemptHeight = 0;

    if (!enabled) {
        if (IsVirtualCameraActive()) { StopVirtualCamera(); }
        s_lastStartAttempt = std::chrono::steady_clock::time_point{};
        s_lastAttemptWidth = 0;
        s_lastAttemptHeight = 0;
        return;
    }

    if (!IsVirtualCameraDriverInstalled()) { return; }

    uint32_t width = 0;
    uint32_t height = 0;
    if (!GetPreferredVirtualCameraResolution(width, height)) { return; }

    if (IsVirtualCameraActive()) {
        // At a different preferred resolution this stops the camera, and a later call starts it again below.
        uint32_t activeWidth = 0, activeHeight = 0;
        if (GetVirtualCameraResolution(activeWidth, activeHeight) &&
            (activeWidth != width || activeHeight != height)) {
            EnsureVirtualCameraSize(width, height);
        }
        s_lastStartAttempt = std::chrono::steady_clock::time_point{};
        return;
    }

    if (IsVirtualCameraInUseByOBS()) { return; }

    const auto now = std::chrono::steady_clock::now();
    const bool dimensionsChanged = width != s_lastAttemptWidth || height != s_lastAttemptHeight;
    if (!dimensionsChanged && s_lastStartAttempt.time_since_epoch().count() != 0 &&
        (now - s_lastStartAttempt) < kVirtualCameraRetryInterval) {
        return;
    }

    s_lastStartAttempt = now;
    s_lastAttemptWidth = width;
    s_lastAttemptHeight = height;
    StartVirtualCamera(width, height);
}


bool SubclassGameWindow(HWND hwnd) {
    if (!hwnd) return false;

    if (g_isShuttingDown.load()) return false;

    HWND currentSubclassed = g_subclassedHwnd.load();
    if (currentSubclassed == hwnd && g_originalWndProc != NULL) {
        const WNDPROC currentProc = reinterpret_cast<WNDPROC>(
            GetWindowLongPtr(hwnd, GWLP_WNDPROC));
        // Another mod can put its own procedure in front that still calls Toolscreen's. Installing again would make the
        // two call each other forever, so ask whether messages still get here.
        static WNDPROC s_chainedProc = NULL;
        if (currentProc == SubclassedWndProc || (currentProc != NULL && currentProc == s_chainedProc)) {
            return true;
        }
        s_chainedProc = NULL;
        DWORD_PTR answer = 0;
        if (currentProc != NULL &&
            SendMessageTimeoutW(hwnd, GetToolscreenIsInstalledMessageId(), 0, 0, SMTO_ABORTIFHUNG, 50, &answer) == 0) {
            return true; // No answer from a busy window. The next check asks again.
        }
        if (answer == 1) {
            s_chainedProc = currentProc;
            Log("Another window procedure was installed in front of Toolscreen's and still calls it; leaving it in place.");
            return true;
        }
        Log(
            "Minecraft replaced the Toolscreen window procedure after initial subclassing; installing it again.");
        g_originalWndProc = NULL;
        g_subclassedHwnd.store(NULL);
        currentSubclassed = NULL;
    }

    if (currentSubclassed != NULL && currentSubclassed != hwnd) {
        Log("Window handle changed from " + std::to_string(reinterpret_cast<uintptr_t>(currentSubclassed)) + " to " +
            std::to_string(reinterpret_cast<uintptr_t>(hwnd)) + " (likely fullscreen toggle)");
        g_originalWndProc = NULL;

        g_minecraftHwnd.store(hwnd);
        InvalidateTrackedGameTextureId(false);
        g_hwndChanged.store(true);
    }

    WNDPROC oldProc = (WNDPROC)SetWindowLongPtr(hwnd, GWLP_WNDPROC, (LONG_PTR)SubclassedWndProc);
    if (oldProc) {
        // A recreated fullscreen HWND cannot reuse source dimensions observed
        // for its predecessor. The active renderer will publish fresh geometry.
        InvalidateLatestGameViewportSize();
        g_originalWndProc = oldProc;
        g_subclassedHwnd.store(hwnd);
        if (IsWindowInForegroundTree(hwnd)) {
            g_pendingInitialInputStateApply.store(false, std::memory_order_release);
            g_gameWindowActive.store(true, std::memory_order_release);
            ApplyWindowsMouseSpeed();
            ApplyKeyRepeatSettings();
            ApplyConfineCursorToGameWindow();
        } else {
            // The activation message may already have gone to the previous window procedure.
            g_pendingInitialInputStateApply.store(true, std::memory_order_release);
        }
        Log("Successfully subclassed window: " + std::to_string(reinterpret_cast<uintptr_t>(hwnd)));
        return true;
    } else {
        Log("ERROR: Failed to subclass window: " + std::to_string(reinterpret_cast<uintptr_t>(hwnd)));
        return false;
    }
}

// Called once per presented frame by the active renderer. Applies the global input state that
// SubclassGameWindow deferred, once the window reaches the foreground without a focus message.
void ApplyPendingInitialInputState(HWND hwnd) {
    if (!g_pendingInitialInputStateApply.load(std::memory_order_acquire)) return;
    if (hwnd == NULL || hwnd != g_subclassedHwnd.load(std::memory_order_acquire) || !IsWindowInForegroundTree(hwnd)) return;
    if (!g_pendingInitialInputStateApply.exchange(false, std::memory_order_acq_rel)) return;

    extern std::atomic<bool> g_isGameFocused;
    g_isGameFocused.store(true, std::memory_order_release);
    g_gameWindowActive.store(true, std::memory_order_release);
    ApplyWindowsMouseSpeed();
    ApplyKeyRepeatSettings();
    ApplyConfineCursorToGameWindow();
    Log("Applied deferred input state: the game window reached the foreground without a focus message.");
}

static std::mutex g_hookNamesMutex;
static std::map<void*, std::string> g_hookNames;

template <typename T> bool CreateHookOrDie(LPVOID pTarget, LPVOID pDetour, T** ppOriginal, const char* hookName) {
    if (pTarget == NULL) {
        std::string warnMsg = std::string("WARNING: ") + hookName + " function not found (NULL pointer)";
        Log(warnMsg);
        return false;
    }
    if (MH_CreateHook(pTarget, pDetour, reinterpret_cast<void**>(ppOriginal)) != MH_OK) {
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

// REQUIRES: g_configMutex and g_hotkeyMainKeysMutex must already be held by caller
void RebuildHotkeyMainKeys_Internal() {
    g_hotkeyMainKeys.clear();

    auto isModifier = [](DWORD key) {
        return key == VK_CONTROL || key == VK_LCONTROL || key == VK_RCONTROL || key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT ||
               key == VK_MENU || key == VK_LMENU || key == VK_RMENU;
    };

    auto addMainKey = [&](const std::vector<DWORD>& keys) {
        if (keys.empty()) return;
        DWORD mainKey = keys.back();
        g_hotkeyMainKeys.insert(mainKey);

        // For modifier keys, also add the generic version since Windows sends
        if (mainKey == VK_LCONTROL || mainKey == VK_RCONTROL) {
            g_hotkeyMainKeys.insert(VK_CONTROL);
        } else if (mainKey == VK_CONTROL) {
            g_hotkeyMainKeys.insert(VK_LCONTROL);
            g_hotkeyMainKeys.insert(VK_RCONTROL);
        } else if (mainKey == VK_LSHIFT || mainKey == VK_RSHIFT) {
            g_hotkeyMainKeys.insert(VK_SHIFT);
        } else if (mainKey == VK_SHIFT) {
            g_hotkeyMainKeys.insert(VK_LSHIFT);
            g_hotkeyMainKeys.insert(VK_RSHIFT);
        } else if (mainKey == VK_LMENU || mainKey == VK_RMENU) {
            g_hotkeyMainKeys.insert(VK_MENU);
        } else if (mainKey == VK_MENU) {
            g_hotkeyMainKeys.insert(VK_LMENU);
            g_hotkeyMainKeys.insert(VK_RMENU);
        }
    };

    for (const auto& hotkey : g_config.hotkeys) {
        addMainKey(hotkey.keys);

        for (const auto& alt : hotkey.altSecondaryModes) { addMainKey(alt.keys); }
    }

    for (const auto& sensHotkey : g_config.sensitivityHotkeys) { addMainKey(sensHotkey.keys); }

    addMainKey(g_config.guiHotkey);

    addMainKey(g_config.borderlessHotkey);

    addMainKey(g_config.imageOverlaysHotkey);

    addMainKey(g_config.windowOverlaysHotkey);

    addMainKey(g_config.ninjabrainOverlayHotkey);

    addMainKey(g_config.keyRebinds.toggleHotkey);

    g_hotkeyMainKeys.insert(VK_ESCAPE);

    if (g_config.keyRebinds.enabled) {
        for (const auto& rebind : g_config.keyRebinds.rebinds) {
            if (rebind.enabled && rebind.fromKey != 0) {
                g_hotkeyMainKeys.insert(rebind.fromKey);

                // Windows may deliver VK_SHIFT in wParam (and vice-versa).
                if (rebind.fromKey == VK_LCONTROL || rebind.fromKey == VK_RCONTROL) {
                    g_hotkeyMainKeys.insert(VK_CONTROL);
                } else if (rebind.fromKey == VK_CONTROL) {
                    g_hotkeyMainKeys.insert(VK_LCONTROL);
                    g_hotkeyMainKeys.insert(VK_RCONTROL);
                } else if (rebind.fromKey == VK_LSHIFT || rebind.fromKey == VK_RSHIFT) {
                    g_hotkeyMainKeys.insert(VK_SHIFT);
                } else if (rebind.fromKey == VK_SHIFT) {
                    g_hotkeyMainKeys.insert(VK_LSHIFT);
                    g_hotkeyMainKeys.insert(VK_RSHIFT);
                } else if (rebind.fromKey == VK_LMENU || rebind.fromKey == VK_RMENU) {
                    g_hotkeyMainKeys.insert(VK_MENU);
                } else if (rebind.fromKey == VK_MENU) {
                    g_hotkeyMainKeys.insert(VK_LMENU);
                    g_hotkeyMainKeys.insert(VK_RMENU);
                }
            }
        }
    }
}

// This version acquires both required locks - use when you don't already hold them
void RebuildHotkeyMainKeys() {
    std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
    RebuildHotkeyMainKeys_Internal();
}

static constexpr wchar_t kMouseSpeedRecord[] = L"MouseSpeed";
static constexpr wchar_t kFilterKeysRecord[] = L"FilterKeys";

static bool ReadWindowsMouseSpeed(int& speed) { return SystemParametersInfo(SPI_GETMOUSESPEED, 0, &speed, 0) != FALSE; }

static bool WriteWindowsMouseSpeed(int speed) {
    return SystemParametersInfo(SPI_SETMOUSESPEED, 0, reinterpret_cast<void*>(static_cast<intptr_t>(speed)), 0) != FALSE;
}

static bool ReadFilterKeys(FILTERKEYS& filterKeys) {
    filterKeys.cbSize = sizeof(FILTERKEYS);
    return SystemParametersInfo(SPI_GETFILTERKEYS, sizeof(FILTERKEYS), &filterKeys, 0) != FALSE;
}

static bool WriteFilterKeys(FILTERKEYS filterKeys) {
    return SystemParametersInfo(SPI_SETFILTERKEYS, sizeof(FILTERKEYS), &filterKeys, 0) != FALSE;
}

// Flags are left out: Windows and the keyboard shortcut can change them without touching the timings.
static bool SameFilterKeysTimings(const FILTERKEYS& a, const FILTERKEYS& b) {
    return a.iWaitMSec == b.iWaitMSec && a.iDelayMSec == b.iDelayMSec && a.iRepeatMSec == b.iRepeatMSec && a.iBounceMSec == b.iBounceMSec;
}

// Undoes the mouse speed and key repeat of a game that was killed while it had focus.
static void RestoreAbandonedInputSettings() {
    const InputSettingOverride::Lock lock;
    if (InputSettingOverride::RestoreAbandoned<int>(HKEY_CURRENT_USER, kMouseSpeedRecord, ReadWindowsMouseSpeed, std::equal_to<int>(),
                                                    WriteWindowsMouseSpeed)) {
        Log("Restored the Windows mouse speed left behind by a game that did not exit normally.");
    }
    if (InputSettingOverride::RestoreAbandoned<FILTERKEYS>(HKEY_CURRENT_USER, kFilterKeysRecord, ReadFilterKeys, SameFilterKeysTimings,
                                                           WriteFilterKeys)) {
        Log("Restored the key repeat settings left behind by a game that did not exit normally.");
    }
}

// Save the original Windows mouse speed setting
void SaveOriginalWindowsMouseSpeed() {
    int originalSpeed = 0;
    if (InputSettingOverride::ReadOriginal<int>(HKEY_CURRENT_USER, kMouseSpeedRecord, ReadWindowsMouseSpeed, std::equal_to<int>(),
                                                originalSpeed)) {
        g_originalWindowsMouseSpeed = originalSpeed;
        LogCategory("init", "Saved original Windows mouse speed: " + std::to_string(originalSpeed));
    } else {
        Log("WARNING: Failed to get current Windows mouse speed");
        if (g_originalWindowsMouseSpeed == 0) g_originalWindowsMouseSpeed = 10;
    }
}

void RestoreWindowsMouseSpeed();
void RestoreKeyRepeatSettings();

static bool ShouldOwnGlobalInputState() {
    const HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    return IsWindowInForegroundTree(hwnd);
}

// Apply the configured Windows mouse speed (if enabled)
void ApplyWindowsMouseSpeed() {
    const InputSettingOverride::Lock lock;
    if (!ShouldOwnGlobalInputState()) {
        RestoreWindowsMouseSpeed();
        return;
    }

    int targetSpeed = g_config.windowsMouseSpeed;

    if (targetSpeed == 0) {
        RestoreWindowsMouseSpeed();
        return;
    }

    if (targetSpeed < 1) targetSpeed = 1;
    if (targetSpeed > 20) targetSpeed = 20;

    // Not at startup: another instance may have had its own speed applied then.
    if (!g_windowsMouseSpeedApplied.load()) SaveOriginalWindowsMouseSpeed();
    InputSettingOverride::WriteRecord(HKEY_CURRENT_USER, kMouseSpeedRecord, g_originalWindowsMouseSpeed, targetSpeed);

    if (WriteWindowsMouseSpeed(targetSpeed)) {
        g_windowsMouseSpeedApplied.store(true);
        Log("Applied Windows mouse speed: " + std::to_string(targetSpeed));
    } else {
        Log("WARNING: Failed to set Windows mouse speed to: " + std::to_string(targetSpeed));
    }
}

// Restore the original Windows mouse speed on shutdown
void RestoreWindowsMouseSpeed() {
    const InputSettingOverride::Lock lock;
    if (g_windowsMouseSpeedApplied.load()) {
        if (InputSettingOverride::TakenOver<int>(HKEY_CURRENT_USER, kMouseSpeedRecord)) {
            Log("Left the Windows mouse speed to the instance that has focus now.");
        } else if (WriteWindowsMouseSpeed(g_originalWindowsMouseSpeed)) {
            InputSettingOverride::DeleteRecord(HKEY_CURRENT_USER, kMouseSpeedRecord);
            Log("Restored Windows mouse speed to: " + std::to_string(g_originalWindowsMouseSpeed));
        } else {
            Log("WARNING: Failed to restore Windows mouse speed");
        }
        g_windowsMouseSpeedApplied.store(false);
    }
}

void SaveOriginalKeyRepeatSettings() {
    FILTERKEYS original = { sizeof(FILTERKEYS) };
    if (InputSettingOverride::ReadOriginal<FILTERKEYS>(HKEY_CURRENT_USER, kFilterKeysRecord, ReadFilterKeys, SameFilterKeysTimings,
                                                       original)) {
        g_originalFilterKeys = original;
        g_originalFilterKeysCaptured.store(true);
        LogCategory("init", "Saved original FILTERKEYS: flags=0x" + std::to_string(g_originalFilterKeys.dwFlags) +
                                ", iDelayMSec=" + std::to_string(g_originalFilterKeys.iDelayMSec) +
                                ", iRepeatMSec=" + std::to_string(g_originalFilterKeys.iRepeatMSec));
    } else {
        Log("WARNING: Failed to get current FILTERKEYS settings");
    }
}

static int GetFallbackKeyboardDelayMs() {
    UINT keyboardDelay = 0;
    if (SystemParametersInfo(SPI_GETKEYBOARDDELAY, 0, &keyboardDelay, 0)) {
        keyboardDelay = (std::min)(keyboardDelay, 3u);
        return static_cast<int>((keyboardDelay + 1u) * 250u);
    }
    return 250;
}

static int GetFallbackKeyboardRepeatMs() {
    UINT keyboardSpeed = 31;
    if (SystemParametersInfo(SPI_GETKEYBOARDSPEED, 0, &keyboardSpeed, 0)) {
        keyboardSpeed = (std::min)(keyboardSpeed, 31u);
        const double repeatsPerSecond = 2.5 + (27.5 * (static_cast<double>(keyboardSpeed) / 31.0));
        if (repeatsPerSecond > 0.0) {
            return (std::max)(1, static_cast<int>(std::lround(1000.0 / repeatsPerSecond)));
        }
    }
    return 33;
}

static int ClampConfiguredKeyRepeatStartDelayValue(int value, bool useSystemKeyRepeat) {
    (void)useSystemKeyRepeat;
    if (value < 0) {
        return -1;
    }
    if (value < 100) {
        return 100;
    }

    value = (std::min)(value, 300);
    if (useSystemKeyRepeat) {
        return value;
    }
    return 100 + (((value - 100) + 2) / 5) * 5;
}

static int ClampConfiguredKeyRepeatDelayValue(int value, bool useSystemKeyRepeat) {
    if (value < 0) {
        return -1;
    }
    value = (std::max)(value, 1);
    return (std::min)(value, useSystemKeyRepeat ? 300 : 50);
}

// Windows fills in the FilterKeys timings even while FilterKeys is off, when they do not affect key repeat. Older
// versions used them anyway, and keyRepeatLegacyAuto keeps that for the configs they saved.
static bool UseOriginalFilterKeysTimings() {
    return g_originalFilterKeysCaptured.load(std::memory_order_acquire) &&
           (g_config.keyRepeatLegacyAuto || (g_originalFilterKeys.dwFlags & FKF_FILTERKEYSON) != 0);
}

static int GetSystemDefaultKeyRepeatStartDelayMs() {
    if (UseOriginalFilterKeysTimings() && g_originalFilterKeys.iDelayMSec > 0) {
        return g_originalFilterKeys.iDelayMSec;
    }
    return GetFallbackKeyboardDelayMs();
}

static int GetSystemDefaultKeyRepeatDelayMs() {
    if (UseOriginalFilterKeysTimings() && g_originalFilterKeys.iRepeatMSec > 0) {
        return g_originalFilterKeys.iRepeatMSec;
    }
    return GetFallbackKeyboardRepeatMs();
}

bool GetEffectiveKeyRepeatTimings(int& outStartDelayMs, int& outRepeatDelayMs) {
    constexpr bool useSystemKeyRepeat = true;
    int configuredStartDelay = ClampConfiguredKeyRepeatStartDelayValue(g_config.keyRepeatStartDelay, useSystemKeyRepeat);
    int configuredRepeatDelay = ClampConfiguredKeyRepeatDelayValue(g_config.keyRepeatDelay, useSystemKeyRepeat);
    outStartDelayMs = (configuredStartDelay >= 0)
                          ? configuredStartDelay
                          : (useSystemKeyRepeat ? GetSystemDefaultKeyRepeatStartDelayMs()
                                                : ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_START_DELAY_MS);
    outRepeatDelayMs = (configuredRepeatDelay >= 0)
                           ? configuredRepeatDelay
                           : (useSystemKeyRepeat ? GetSystemDefaultKeyRepeatDelayMs() : ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_DELAY_MS);
    outStartDelayMs = (std::max)(outStartDelayMs, 1);
    outRepeatDelayMs = (std::max)(outRepeatDelayMs, 1);
    return true;
}

static bool ApplySystemKeyRepeatFilterKeys() {
    int configuredStartDelay = ClampConfiguredKeyRepeatStartDelayValue(g_config.keyRepeatStartDelay, true);
    int configuredRepeatDelay = ClampConfiguredKeyRepeatDelayValue(g_config.keyRepeatDelay, true);

    if (configuredStartDelay == -1 && configuredRepeatDelay == -1) {
        RestoreKeyRepeatSettings();
        return true;
    }

    // Not at startup: another instance may have had its own settings applied then.
    if (!g_filterKeysApplied.load(std::memory_order_acquire)) SaveOriginalKeyRepeatSettings();

    FILTERKEYS targetFilterKeys = { sizeof(FILTERKEYS) };
    targetFilterKeys.dwFlags = FKF_FILTERKEYSON;
    targetFilterKeys.iWaitMSec = 0;
    targetFilterKeys.iDelayMSec = (configuredStartDelay >= 0) ? configuredStartDelay : GetSystemDefaultKeyRepeatStartDelayMs();
    targetFilterKeys.iRepeatMSec = (configuredRepeatDelay >= 0) ? configuredRepeatDelay : GetSystemDefaultKeyRepeatDelayMs();
    targetFilterKeys.iBounceMSec = 0;

    InputSettingOverride::WriteRecord(HKEY_CURRENT_USER, kFilterKeysRecord, g_originalFilterKeys, targetFilterKeys);
    if (WriteFilterKeys(targetFilterKeys)) {
        g_filterKeysApplied.store(true, std::memory_order_release);
        Log("Applied FILTERKEYS settings: iDelayMSec=" + std::to_string(targetFilterKeys.iDelayMSec) +
            ", iRepeatMSec=" + std::to_string(targetFilterKeys.iRepeatMSec));
        return true;
    }

    Log("WARNING: Failed to apply FILTERKEYS settings: iDelayMSec=" + std::to_string(targetFilterKeys.iDelayMSec) +
        ", iRepeatMSec=" + std::to_string(targetFilterKeys.iRepeatMSec));
    return false;
}

void ApplyKeyRepeatSettings() {
    ResetLocalKeyRepeatState(g_subclassedHwnd.load(std::memory_order_acquire));
    const InputSettingOverride::Lock lock;
    if (!ShouldOwnGlobalInputState()) {
        RestoreKeyRepeatSettings();
        return;
    }

    (void)ApplySystemKeyRepeatFilterKeys();
}

void RestoreKeyRepeatSettings() {
    const InputSettingOverride::Lock lock;
    if (g_filterKeysApplied.load()) {
        if (InputSettingOverride::TakenOver<FILTERKEYS>(HKEY_CURRENT_USER, kFilterKeysRecord)) {
            Log("Left the FILTERKEYS settings to the instance that has focus now.");
        } else if (WriteFilterKeys(g_originalFilterKeys)) {
            InputSettingOverride::DeleteRecord(HKEY_CURRENT_USER, kFilterKeysRecord);
            Log("Restored original FILTERKEYS settings");
        } else {
            Log("WARNING: Failed to restore FILTERKEYS settings");
        }
        g_filterKeysApplied.store(false);
    }
}

typedef BOOL(WINAPI* WGLSWAPBUFFERS)(HDC);
WGLSWAPBUFFERS owglSwapBuffers = NULL;
std::atomic<WGLSWAPBUFFERS> g_owglSwapBuffersThirdParty{ nullptr };
std::atomic<void*> g_wglSwapBuffersThirdPartyHookTarget{ nullptr };
typedef BOOL(WINAPI* SETCURSORPOSPROC)(int, int);
SETCURSORPOSPROC oSetCursorPos = NULL;
SETCURSORPOSPROC g_oSetCursorPosThirdParty = NULL;
std::atomic<void*> g_setCursorPosThirdPartyHookTarget{ nullptr };
typedef BOOL(WINAPI* GETCURSORPOSPROC)(LPPOINT);
GETCURSORPOSPROC oGetCursorPos = NULL;
typedef BOOL(WINAPI* GETCLIENTRECTPROC)(HWND, LPRECT);
GETCLIENTRECTPROC oGetClientRect = NULL;
std::atomic<HWND> g_lastLegacyLwjglResizeSyncHwnd{ NULL };
std::atomic<int> g_lastLegacyLwjglResizeSyncWidth{ 0 };
std::atomic<int> g_lastLegacyLwjglResizeSyncHeight{ 0 };
typedef BOOL(WINAPI* CLIPCURSORPROC)(const RECT*);
CLIPCURSORPROC oClipCursor = NULL;
CLIPCURSORPROC g_oClipCursorThirdParty = NULL;
std::atomic<void*> g_clipCursorThirdPartyHookTarget{ nullptr };
typedef HCURSOR(WINAPI* SETCURSORPROC)(HCURSOR);
SETCURSORPROC oSetCursor = NULL;
SETCURSORPROC g_oSetCursorThirdParty = NULL;
std::atomic<void*> g_setCursorThirdPartyHookTarget{ nullptr };
typedef void(WINAPI* GLVIEWPORTPROC)(GLint x, GLint y, GLsizei width, GLsizei height);
GLVIEWPORTPROC oglViewport = NULL;
typedef void(APIENTRY* GLBINDFRAMEBUFFERPROC)(GLenum target, GLuint framebuffer);
GLBINDFRAMEBUFFERPROC oglBindFramebuffer = NULL;
GLBINDFRAMEBUFFERPROC g_oglBindFramebufferDriver = NULL;

// Additional glViewport hook chains for compatibility with driver-level entrypoints and
GLVIEWPORTPROC g_oglViewportDriver = NULL;
GLVIEWPORTPROC g_oglViewportThirdParty = NULL;
std::atomic<void*> g_glViewportDriverHookTarget{ nullptr };
std::atomic<void*> g_glViewportThirdPartyHookTarget{ nullptr };

// Thread-local flag to track if glViewport is being called from our own code
thread_local bool g_internalViewportCall = false;

struct PendingViewportRestoreEntry {
    bool active = false;
    uint64_t sequence = 0;
    GLint x = 0;
    GLint y = 0;
    GLsizei width = 0;
    GLsizei height = 0;
};

thread_local PendingViewportRestoreEntry g_pendingViewportRestore;
thread_local uint64_t g_glStateHookSequence = 0;

struct TextureBindingCacheEntry {
    HGLRC context = nullptr;
    GLuint texture2D = 0;
    bool valid = false;
};


std::atomic<int> g_glViewportHookCount{ 0 };
std::atomic<bool> g_glViewportHookedViaGLEW{ false };
std::atomic<bool> g_glViewportHookedViaWGL{ false };

typedef void(WINAPI* GLBLITNAMEDFRAMEBUFFERPROC)(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1,
                                                 GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask,
                                                 GLenum filter);
GLBLITNAMEDFRAMEBUFFERPROC oglBlitNamedFramebuffer = NULL;

typedef void(APIENTRY* GLNAMEDFRAMEBUFFERTEXTUREPROC)(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level);
GLNAMEDFRAMEBUFFERTEXTUREPROC oglNamedFramebufferTexture = NULL;

typedef void(APIENTRY* PFNGLBLITFRAMEBUFFERPROC_HOOK)(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0,
                                                      GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
PFNGLBLITFRAMEBUFFERPROC_HOOK oglBlitFramebuffer = NULL;
PFNGLBLITFRAMEBUFFERPROC_HOOK g_oglBlitFramebufferDriver = NULL;
PFNGLBLITFRAMEBUFFERPROC_HOOK g_oglBlitFramebufferThirdParty = NULL;
std::atomic<void*> g_glBlitFramebufferThirdPartyHookTarget{ nullptr };
std::atomic<bool> g_glBlitFramebufferHooked{ false };

typedef void (APIENTRY* GLBINDTEXTUREPROC)(GLenum target, GLuint texture);
GLBINDTEXTUREPROC oglBindTexture = NULL;
GLBINDTEXTUREPROC g_oglBindTextureDriver = NULL;

struct InternalViewportCallScope {
    bool previous = false;

    InternalViewportCallScope() : previous(g_internalViewportCall) {
        g_internalViewportCall = true;
    }

    ~InternalViewportCallScope() {
        g_internalViewportCall = previous;
    }
};

static inline uint64_t NextGlStateHookSequence() {
    return ++g_glStateHookSequence;
}

static inline void ViewportDirect(GLint x, GLint y, GLsizei width, GLsizei height) {
    GLVIEWPORTPROC next = g_oglViewportDriver ? g_oglViewportDriver : oglViewport;
    InternalViewportCallScope scope;
    if (next) {
        next(x, y, width, height);
        return;
    }

    glViewport(x, y, width, height);
}

static __forceinline bool IsDynamicMemoryCaller(void* caller_address) {
    if (!caller_address) {
        return false;
    }

    struct CallerCacheEntry {
        void* caller = nullptr;
        bool isDynamic = false;
    };

    constexpr size_t kCallerCacheSize = 32;
    constexpr size_t kCallerCacheMask = kCallerCacheSize - 1;
    thread_local std::array<CallerCacheEntry, kCallerCacheSize> callerCache{};

    const size_t cacheIndex = (reinterpret_cast<uintptr_t>(caller_address) >> 4) & kCallerCacheMask;
    CallerCacheEntry& entry = callerCache[cacheIndex];
    if (entry.caller == caller_address) {
        return entry.isDynamic;
    }

    PVOID baseOfImage = nullptr;
    const bool isDynamic = (RtlPcToFileHeader(caller_address, &baseOfImage) == NULL);

    entry.caller = caller_address;
    entry.isDynamic = isDynamic;
    return isDynamic;
}

static __forceinline bool IsLegacyLwjglCaller(void* caller_address) {
    if (!caller_address) {
        return false;
    }

    struct CallerCacheEntry {
        void* caller = nullptr;
        bool isLegacyLwjgl = false;
    };

    constexpr size_t kCallerCacheSize = 32;
    constexpr size_t kCallerCacheMask = kCallerCacheSize - 1;
    thread_local std::array<CallerCacheEntry, kCallerCacheSize> callerCache{};

    const size_t cacheIndex = (reinterpret_cast<uintptr_t>(caller_address) >> 4) & kCallerCacheMask;
    CallerCacheEntry& entry = callerCache[cacheIndex];
    if (entry.caller == caller_address) {
        return entry.isLegacyLwjgl;
    }

    PVOID baseOfImage = nullptr;
    bool isLegacyLwjgl = false;
    if (RtlPcToFileHeader(caller_address, &baseOfImage) != NULL && baseOfImage != nullptr) {
        WCHAR modulePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(static_cast<HMODULE>(baseOfImage), modulePath, static_cast<DWORD>(std::size(modulePath)));
        if (len > 0) {
            std::wstring modulePathLower(modulePath, len);
            for (wchar_t& ch : modulePathLower) {
                ch = static_cast<wchar_t>(towlower(ch));
            }
            isLegacyLwjgl = modulePathLower.find(L"lwjgl") != std::wstring::npos;
        }
    }

    entry.caller = caller_address;
    entry.isLegacyLwjgl = isLegacyLwjgl;
    return isLegacyLwjgl;
}

static bool ShouldUseLegacyRequestedClientRect(HWND hwnd, int actualWidth, int actualHeight, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;

    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }

    const HWND trackedHwnd = g_minecraftHwnd.load(std::memory_order_acquire);
    const HWND subclassedHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    if (hwnd != trackedHwnd && hwnd != subclassedHwnd) {
        return false;
    }

    int requestedWidth = 0;
    int requestedHeight = 0;
    int previousRequestedWidth = 0;
    int previousRequestedHeight = 0;
    if (!GetRecentRequestedWindowClientResizes(requestedWidth, requestedHeight, previousRequestedWidth, previousRequestedHeight)) {
        return false;
    }

    if (requestedWidth <= 0 || requestedHeight <= 0) {
        return false;
    }

    if (actualWidth <= 0 || actualHeight <= 0) {
        return false;
    }

    if (requestedWidth == actualWidth && requestedHeight == actualHeight) {
        return false;
    }

    outWidth = requestedWidth;
    outHeight = requestedHeight;
    return true;
}

static __forceinline bool IsDisallowedThirdPartySwapCaller(void* caller_address) {
    void* installedHookTarget = g_wglSwapBuffersThirdPartyHookTarget.load(std::memory_order_acquire);
    if (installedHookTarget) {
        return false;
    }

    if (!caller_address) {
        return true;
    }

    PVOID baseOfImage = nullptr;
    if (RtlPcToFileHeader(caller_address, &baseOfImage) == NULL || !baseOfImage) {
        return true;
    }

    return !HookChain::IsAllowedSwapBuffersThirdPartyHookAddress(baseOfImage) &&
           !HookChain::IsAllowedSwapBuffersThirdPartyHookAddress(caller_address);
}

    void APIENTRY hkglBlitFramebuffer(GLint srcX0,
                          GLint srcY0,
                          GLint srcX1,
                          GLint srcY1,
                          GLint dstX0,
                          GLint dstY0,
                          GLint dstX1,
                          GLint dstY1,
                          GLbitfield mask,
                          GLenum filter);
    void APIENTRY hkglBlitFramebuffer_Driver(GLint srcX0,
                              GLint srcY0,
                              GLint srcX1,
                              GLint srcY1,
                              GLint dstX0,
                              GLint dstY0,
                              GLint dstX1,
                              GLint dstY1,
                              GLbitfield mask,
                              GLenum filter);
    void APIENTRY hkglBlitFramebuffer_ThirdParty(GLint srcX0,
                               GLint srcY0,
                               GLint srcX1,
                               GLint srcY1,
                               GLint dstX0,
                               GLint dstY0,
                               GLint dstX1,
                               GLint dstY1,
                               GLbitfield mask,
                               GLenum filter);

static bool IsReadableExecutablePointer(const void* address) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(address, &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }

    if (mbi.State != MEM_COMMIT) {
        return false;
    }

    const DWORD protect = mbi.Protect & 0xFF;
    return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
           protect == PAGE_EXECUTE_WRITECOPY || protect == PAGE_READONLY || protect == PAGE_READWRITE ||
           protect == PAGE_WRITECOPY;
}

static bool IsAbsoluteJumpStub(const uint8_t* bytes) {
    if (!bytes) {
        return false;
    }

    return (bytes[0] == 0xEB) || (bytes[0] == 0xE9) || (bytes[0] == 0xFF && bytes[1] == 0x25) ||
           (bytes[0] == 0x48 && bytes[1] == 0xB8 && bytes[10] == 0xFF && bytes[11] == 0xE0) ||
           (bytes[0] == 0x49 && bytes[1] == 0xBB && bytes[10] == 0x41 && bytes[11] == 0xFF && bytes[12] == 0xE3);
}

static bool TryResolveJumpTarget(void* current, void*& next) {
    next = nullptr;
    if (!current || !IsReadableExecutablePointer(current)) {
        return false;
    }

    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(current);
    if (bytes[0] == 0xEB) {
        const int8_t rel = *reinterpret_cast<const int8_t*>(bytes + 1);
        next = const_cast<uint8_t*>(bytes + 2 + rel);
    } else if (bytes[0] == 0xE9) {
        const int32_t rel = *reinterpret_cast<const int32_t*>(bytes + 1);
        next = const_cast<uint8_t*>(bytes + 5 + rel);
    } else if (bytes[0] == 0xFF && bytes[1] == 0x25) {
        const int32_t disp = *reinterpret_cast<const int32_t*>(bytes + 2);
        const uint8_t* ripNext = bytes + 6;
        const uint8_t* slot = ripNext + disp;
        if (!IsReadableExecutablePointer(slot)) {
            return false;
        }
        next = *reinterpret_cast<void* const*>(slot);
    } else if (bytes[0] == 0x48 && bytes[1] == 0xB8 && bytes[10] == 0xFF && bytes[11] == 0xE0) {
        next = *reinterpret_cast<void* const*>(bytes + 2);
    } else if (bytes[0] == 0x49 && bytes[1] == 0xBB && bytes[10] == 0x41 && bytes[11] == 0xFF && bytes[12] == 0xE3) {
        next = *reinterpret_cast<void* const*>(bytes + 2);
    }

    return next != nullptr;
}

static void* ResolveBlitFramebufferThirdPartyTarget(void* startAddress) {
    void* current = startAddress;
    for (int depth = 0; depth < 8; ++depth) {
        if (!current || !IsReadableExecutablePointer(current) || !IsAbsoluteJumpStub(reinterpret_cast<const uint8_t*>(current))) {
            return nullptr;
        }

        void* next = nullptr;
        if (!TryResolveJumpTarget(current, next) || !next) {
            return nullptr;
        }

        if (next != reinterpret_cast<void*>(&hkglBlitFramebuffer) &&
            next != reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver) &&
            next != reinterpret_cast<void*>(&hkglBlitFramebuffer_ThirdParty) &&
            next != reinterpret_cast<void*>(oglBlitFramebuffer) &&
            next != reinterpret_cast<void*>(g_oglBlitFramebufferDriver)) {
            return next;
        }

        current = next;
    }

    return nullptr;
}

void APIENTRY BindTextureDirect(GLenum target, GLuint texture) {
    GLBINDTEXTUREPROC next = oglBindTexture ? oglBindTexture : g_oglBindTextureDriver;
    if (next) {
        next(target, texture);
        return;
    }
    glBindTexture(target, texture);
}

static bool GetTexture2DLevel0Size(GLuint texture, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;
    if (texture == 0 || texture == UINT_MAX || glIsTexture(texture) != GL_TRUE) {
        return false;
    }

    GLint previousActiveTexture = 0;
    GLint previousTexture = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);

    BindTextureDirect(GL_TEXTURE_2D, texture);
    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);

    BindTextureDirect(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glActiveTexture(previousActiveTexture);

    if (textureWidth <= 0 || textureHeight <= 0) {
        return false;
    }

    outWidth = textureWidth;
    outHeight = textureHeight;
    return true;
}

void BlitFramebufferDirect(GLint srcX0,
                           GLint srcY0,
                           GLint srcX1,
                           GLint srcY1,
                           GLint dstX0,
                           GLint dstY0,
                           GLint dstX1,
                           GLint dstY1,
                           GLbitfield mask,
                           GLenum filter) {
    PFNGLBLITFRAMEBUFFERPROC_HOOK next = g_oglBlitFramebufferDriver ? g_oglBlitFramebufferDriver : oglBlitFramebuffer;
    if (next) {
        next(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
        return;
    }

    glBlitFramebuffer(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

static bool GetLatestViewportForHook(int& outModeW, int& outModeH, bool& outStretchEnabled, int& outStretchX, int& outStretchY,
                                     int& outStretchW, int& outStretchH);

static bool BoundTextureMatchesPreviousFrameModeSize() {
    int modeW = 0;
    int modeH = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchW = 0;
    int stretchH = 0;
    if (!GetLatestViewportForHook(modeW, modeH, stretchEnabled, stretchX, stretchY, stretchW, stretchH)) {
        return false;
    }

    if (modeW <= 0 || modeH <= 0) {
        return false;
    }

    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);
    return textureWidth == modeW && textureHeight == modeH;
}


static inline void BindTextureHook_Impl(GLBINDTEXTUREPROC next, GLenum target, GLuint texture) {
    if (next) next(target, texture);
    if (target == GL_TEXTURE_2D && texture != 0) {
        static thread_local const DWORD s_currentThreadId = GetCurrentThreadId();
        const DWORD lastSwapThreadId = g_lastSwapBuffersThreadId.load(std::memory_order_acquire);
        if (lastSwapThreadId != 0 && s_currentThreadId == lastSwapThreadId && BoundTextureMatchesPreviousFrameModeSize()) {
            g_lastTrackedGameTextureBindId.store(texture, std::memory_order_release);
        }
    }

}

void APIENTRY hkglBindTexture(GLenum target, GLuint texture) {
    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        if (oglBindTexture) {
            oglBindTexture(target, texture);
            return;
        }
        glBindTexture(target, texture);
        return;
    }

    BindTextureHook_Impl(oglBindTexture, target, texture);
}

void APIENTRY hkglBindTexture_Driver(GLenum target, GLuint texture) {
    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        if (g_oglBindTextureDriver) {
            g_oglBindTextureDriver(target, texture);
            return;
        }
        if (oglBindTexture) {
            oglBindTexture(target, texture);
            return;
        }
        glBindTexture(target, texture);
        return;
    }

    BindTextureHook_Impl(g_oglBindTextureDriver, target, texture);
}

static inline bool BindFramebufferTargetAffectsDraw(GLenum target) {
    return target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER;
}

static inline void BindFramebufferHook_Impl(GLBINDFRAMEBUFFERPROC next, GLenum target, GLuint framebuffer) {
    if (!next) {
        return;
    }

    const uint64_t hookSequence = NextGlStateHookSequence();
    const PendingViewportRestoreEntry pendingRestore = g_pendingViewportRestore;
    const bool targetAffectsDraw = BindFramebufferTargetAffectsDraw(target);

    const bool shouldRestoreViewport = pendingRestore.active && targetAffectsDraw && framebuffer != 0 &&
                                       hookSequence <= (pendingRestore.sequence + 2);

    next(target, framebuffer);

    if (pendingRestore.active && targetAffectsDraw) {
        g_pendingViewportRestore.active = false;
    }

    if (shouldRestoreViewport) {
        ViewportDirect(pendingRestore.x, pendingRestore.y, pendingRestore.width, pendingRestore.height);
    }
}

void APIENTRY hkglBindFramebuffer(GLenum target, GLuint framebuffer) {
    if (!oglBindFramebuffer) {
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        oglBindFramebuffer(target, framebuffer);
        return;
    }

    BindFramebufferHook_Impl(oglBindFramebuffer, target, framebuffer);
}

void APIENTRY hkglBindFramebuffer_Driver(GLenum target, GLuint framebuffer) {
    if (!g_oglBindFramebufferDriver) {
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        g_oglBindFramebufferDriver(target, framebuffer);
        return;
    }

    BindFramebufferHook_Impl(g_oglBindFramebufferDriver, target, framebuffer);
}

typedef void (*GLFWSETINPUTMODE)(void* window, int mode, int value);
GLFWSETINPUTMODE oglfwSetInputMode = NULL;
GLFWSETINPUTMODE g_oglfwSetInputModeThirdParty = NULL;
typedef void (*GLFWSETCURSOR)(void* window, void* cursor);
GLFWSETCURSOR oglfwSetCursor = NULL;
typedef void* (*GLFWCREATEWINDOW)(int width, int height, const char* title, void* monitor, void* share);
typedef HWND (*GLFWGETWIN32WINDOW)(void* window);
typedef void (*GLFWWINDOWHINT)(int hint, int value);
typedef void (*GLFWDESTROYWINDOW)(void* window);
GLFWCREATEWINDOW oglfwCreateWindow = NULL;
GLFWGETWIN32WINDOW glfwGetWin32WindowProc = NULL;
GLFWWINDOWHINT oglfwWindowHint = NULL;
GLFWDESTROYWINDOW oglfwDestroyWindow = NULL;
typedef int (*GLFWGETWINDOWATTRIBPROC)(void* window, int attrib);
static std::atomic<GLFWGETWINDOWATTRIBPROC> g_glfwGetWindowAttribProc{ nullptr };
typedef void (*GLFWWINDOWSIZEFUN)(void* window, int width, int height);
typedef GLFWWINDOWSIZEFUN (*GLFWSETWINDOWSIZECALLBACK)(void* window, GLFWWINDOWSIZEFUN callback);
GLFWSETWINDOWSIZECALLBACK oglfwSetWindowSizeCallback = NULL;
typedef void (*GLFWFRAMEBUFFERSIZEFUN)(void* window, int width, int height);
typedef GLFWFRAMEBUFFERSIZEFUN (*GLFWSETFRAMEBUFFERSIZECALLBACK)(void* window, GLFWFRAMEBUFFERSIZEFUN callback);
GLFWSETFRAMEBUFFERSIZECALLBACK oglfwSetFramebufferSizeCallback = NULL;
typedef void* (*GLFWGETCURRENTCONTEXTPROC)();
std::atomic<GLFWGETCURRENTCONTEXTPROC> glfwGetCurrentContextProc{ nullptr };
// Both GLFW's disabled cursor mode and SDL3's relative mouse mode represent
// Minecraft owning the cursor. Keep the Win32 input path backend-neutral.
std::atomic<bool> g_nativeCursorGrabbed{ false };
std::atomic<void*> g_glfwSetInputModeThirdPartyHookTarget{ nullptr };
// GLFW invokes all window callbacks on the owning window thread, but hooks
// and WM_APP replay requests can arrive concurrently.  Keep every identity
// used for a replay in one locked generation so a recycled HWND/window can
// never receive callbacks registered on its predecessor.
struct GlfwWindowState {
    void* window = nullptr;
    HWND hwnd = NULL;
    DWORD ownerThreadId = 0;
    uint64_t generation = 0;
    bool noApi = false;
    bool pendingNoApi = false;
    GLFWWINDOWSIZEFUN windowSizeCallback = nullptr;
    GLFWFRAMEBUFFERSIZEFUN framebufferSizeCallback = nullptr;
    bool initialResizeReplayPosted = false;
    bool replayPending = false;
    uint64_t replayGeneration = 0;
    HWND replayHwnd = NULL;
};
static GlfwWindowState g_glfwWindowState;
static std::mutex g_glfwWindowStateMutex;
std::atomic<void*> g_latestGlfwWindow{ nullptr };
static std::mutex g_glfwHookInstallMutex;
static std::atomic<bool> g_glfwHooksInstalled{ false };
static std::atomic<bool> g_minHookEnabled{ false };
// GLFW_NO_API is the authoritative pre-window signal for the native Vulkan
// client when a launcher does not provide a parseable Minecraft version.
static std::atomic<bool> g_glfwNoApiRequested{ false };

using SDLPROPERTIESID = uint32_t;
using SDLCREATEWINDOW = void* (*)(const char* title, int width, int height, uint64_t flags);
using SDLCREATEWINDOWWITHPROPERTIES = void* (*)(SDLPROPERTIESID properties);
using SDLDESTROYWINDOW = void (*)(void* window);
using SDLGETWINDOWPROPERTIES = SDLPROPERTIESID (*)(void* window);
using SDLGETPOINTERPROPERTY = void* (*)(SDLPROPERTIESID properties, const char* name, void* defaultValue);
using SDLGETWINDOWFLAGS = uint64_t (*)(void* window);
using SDLSETWINDOWRELATIVEMOUSEMODE = bool (*)(void* window, bool enabled);
using SDLGETWINDOWRELATIVEMOUSEMODE = bool (*)(void* window);
using SDLWARPMOUSEINWINDOW = void (*)(void* window, float x, float y);
using SDLSETWINDOWFULLSCREENMODE = bool (*)(void* window, const void* mode);
using SDLSETWINDOWSIZE = bool (*)(void* window, int width, int height);
using SDLGLGETCURRENTWINDOW = void* (*)();

static SDLCREATEWINDOW oSdlCreateWindow = nullptr;
static SDLCREATEWINDOWWITHPROPERTIES oSdlCreateWindowWithProperties = nullptr;
static SDLDESTROYWINDOW oSdlDestroyWindow = nullptr;
static SDLGETWINDOWPROPERTIES sdlGetWindowPropertiesProc = nullptr;
static SDLGETPOINTERPROPERTY sdlGetPointerPropertyProc = nullptr;
static SDLGETWINDOWFLAGS sdlGetWindowFlagsProc = nullptr;
static SDLSETWINDOWRELATIVEMOUSEMODE oSdlSetWindowRelativeMouseMode = nullptr;
static SDLGETWINDOWRELATIVEMOUSEMODE sdlGetWindowRelativeMouseModeProc = nullptr;
static SDLWARPMOUSEINWINDOW oSdlWarpMouseInWindow = nullptr;
using SDLGETGLOBALMOUSESTATE = uint32_t (*)(float* x, float* y);
static SDLGETGLOBALMOUSESTATE oSdlGetGlobalMouseState = nullptr;
static SDLSETWINDOWFULLSCREENMODE oSdlSetWindowFullscreenMode = nullptr;
static SDLSETWINDOWSIZE oSdlSetWindowSize = nullptr;
static std::atomic<SDLGLGETCURRENTWINDOW> sdlGlGetCurrentWindowProc{ nullptr };
using SDLPUSHEVENT = bool (*)(void* event);
using SDLGETWINDOWID = uint32_t (*)(void* window);
using SDLGETWINDOWSIZE = bool (*)(void* window, int* w, int* h);
static SDLPUSHEVENT sdlPushEventProc = nullptr;
static SDLGETWINDOWID sdlGetWindowIdProc = nullptr;
static SDLGETWINDOWSIZE sdlGetWindowSizeProc = nullptr;
using SDLEVENTFILTER = bool (*)(void* userdata, void* event);
using SDLSETEVENTFILTER = void (*)(SDLEVENTFILTER filter, void* userdata);
using SDLGETEVENTFILTER = bool (*)(SDLEVENTFILTER* filter, void** userdata);
static SDLEVENTFILTER g_previousSdlEventFilter = nullptr;
static void* g_previousSdlEventFilterUserdata = nullptr;
// Set once ToolscreenSdlEventFilter scales SDL3 mouse motion, which takes over from the raw input hook.
static std::atomic<bool> g_sdlMotionScalingInstalled{ false };
static bool ApplySdlRelativeMouseMode_Impl(SDLSETWINDOWRELATIVEMOUSEMODE next, void* window, bool enabled);

struct SdlWindowState {
    void* window = nullptr;
    HWND hwnd = NULL;
    DWORD ownerThreadId = 0;
    uint64_t generation = 0;
    bool noApi = false;
};
static SdlWindowState g_sdlWindowState;
static std::mutex g_sdlWindowStateMutex;
static std::mutex g_sdlHookInstallMutex;
static std::atomic<bool> g_sdlHooksInstalled{ false };

static bool IsTrackedGlfwNoApiWindow();
static bool IsTrackedSdlNoApiWindow();

typedef UINT(WINAPI* GETRAWINPUTDATAPROC)(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader);
GETRAWINPUTDATAPROC oGetRawInputData = NULL;
GETRAWINPUTDATAPROC g_oGetRawInputDataThirdParty = NULL;
std::atomic<void*> g_getRawInputDataThirdPartyHookTarget{ nullptr };

static const RECT* ResolveClipCursorRect(const RECT* lpRect, RECT& resolvedRect) {
    if (g_config.confineCursor) {
        HWND hwnd = g_minecraftHwnd.load();
        if (IsWindowInForegroundTree(hwnd) && GetWindowClientRectInScreen(hwnd, resolvedRect)) { return &resolvedRect; }
    }

    if (g_showGui.load()) { return NULL; }

    if (g_gameVersion < GameVersion(1, 13, 0) && g_config.allowCursorEscape) { return NULL; }

    return lpRect;
}

BOOL ClipCursorDirect(const RECT* lpRect) {
    CLIPCURSORPROC directProc = oClipCursor ? oClipCursor : ::ClipCursor;
    if (!directProc) return FALSE;
    return directProc(lpRect);
}

bool ApplyConfineCursorToGameWindow() {
    if (!g_config.confineCursor) { return false; }

    RECT clipRect{};
    HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (!IsWindowInForegroundTree(hwnd)) { return false; }
    if (!GetWindowClientRectInScreen(hwnd, clipRect)) { return false; }

    return ClipCursorDirect(&clipRect) != FALSE;
}

static BOOL ClipCursorHook_Impl(CLIPCURSORPROC next, const RECT* lpRect) {
    if (!next) return FALSE;

    RECT resolvedRect{};
    return next(ResolveClipCursorRect(lpRect, resolvedRect));
}

BOOL WINAPI hkClipCursor(const RECT* lpRect) { return ClipCursorHook_Impl(oClipCursor, lpRect); }

BOOL WINAPI hkClipCursor_ThirdParty(const RECT* lpRect) {
    CLIPCURSORPROC next = g_oClipCursorThirdParty ? g_oClipCursorThirdParty : oClipCursor;
    return ClipCursorHook_Impl(next, lpRect);
}

// LWJGL 2 hides the cursor by setting a fully transparent one, sized for the display scaling.
bool IsBlankCursor(HCURSOR cursor) {
    ICONINFO info{};
    if (!GetIconInfo(cursor, &info)) return false;

    // Reads a bitmap as 32-bit pixels. Black and white mask bits become 0x000000 and 0xFFFFFF.
    const auto readPixels = [](HBITMAP bitmap, std::vector<uint32_t>& pixels) {
        BITMAP size{};
        if (!bitmap || !GetObject(bitmap, sizeof(size), &size) || size.bmWidth <= 0 || size.bmHeight <= 0) return false;
        BITMAPINFO format{};
        format.bmiHeader.biSize = sizeof(format.bmiHeader);
        format.bmiHeader.biWidth = size.bmWidth;
        format.bmiHeader.biHeight = -size.bmHeight;
        format.bmiHeader.biPlanes = 1;
        format.bmiHeader.biBitCount = 32;
        format.bmiHeader.biCompression = BI_RGB;
        pixels.assign(static_cast<size_t>(size.bmWidth) * size.bmHeight, 0);
        HDC dc = GetDC(NULL);
        const int rows = GetDIBits(dc, bitmap, 0, size.bmHeight, pixels.data(), &format, DIB_RGB_COLORS);
        ReleaseDC(NULL, dc);
        return rows == size.bmHeight;
    };

    std::vector<uint32_t> mask;
    std::vector<uint32_t> color;
    bool blank = readPixels(info.hbmMask, mask) && (!info.hbmColor || readPixels(info.hbmColor, color));
    if (blank && !info.hbmColor) {
        // Without a color bitmap, the lower half of the mask holds the colors.
        color.assign(mask.begin() + mask.size() / 2, mask.end());
        mask.resize(mask.size() / 2);
    }
    blank = blank && std::all_of(mask.begin(), mask.end(), [](uint32_t pixel) { return (pixel & 0xFFFFFF) == 0xFFFFFF; }) &&
            std::all_of(color.begin(), color.end(), [](uint32_t pixel) { return pixel == 0; });

    if (info.hbmMask) DeleteObject(info.hbmMask);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    return blank;
}

static HCURSOR SetCursorHook_Impl(SETCURSORPROC next, HCURSOR hCursor) {
    if (!next) return NULL;

    if (g_gameVersion >= GameVersion(1, 13, 0)) {
        if (hCursor != NULL && !g_nativeCursorGrabbed.load(std::memory_order_acquire)) {
            const std::string localGameState = GetPublishedGameState();
            const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(localGameState, 64);
            if (cursorData && cursorData->hCursor) { return next(cursorData->hCursor); }
        }
        return next(hCursor);
    }

    if (g_showGui.load()) {
        const std::string localGameState = GetPublishedGameState();
        const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(localGameState, 64);
        if (cursorData && cursorData->hCursor) { return next(cursorData->hCursor); }
    }

    if (hCursor == NULL || g_specialCursorHandle.load() != NULL) { return next(hCursor); }

    static std::mutex s_scannedCursorHandlesMutex;
    static std::unordered_set<HCURSOR> s_scannedCursorHandles;
    {
        std::lock_guard<std::mutex> lock(s_scannedCursorHandlesMutex);
        if (!s_scannedCursorHandles.insert(hCursor).second) {
            return next(hCursor);
        }
    }

    if (IsBlankCursor(hCursor)) {
        Log("hkSetCursor: Detected the game's blank cursor, caching for later use");
        g_specialCursorHandle.store(hCursor);
    }

    return next(hCursor);
}

HCURSOR WINAPI hkSetCursor(HCURSOR hCursor) { return SetCursorHook_Impl(oSetCursor, hCursor); }

HCURSOR WINAPI hkSetCursor_ThirdParty(HCURSOR hCursor) {
    SETCURSORPROC next = g_oSetCursorThirdParty ? g_oSetCursorThirdParty : oSetCursor;
    return SetCursorHook_Impl(next, hCursor);
}
// OBS redirect now plugs into the main glBlitFramebuffer hook below.

static std::atomic<uint64_t> lastViewportSize{ 0 };

static uint64_t PackViewportSize(int width, int height) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(width)) << 32) |
           static_cast<uint32_t>(height);
}

static void UnpackViewportSize(uint64_t packed, int& width, int& height) {
    width = static_cast<int>(static_cast<uint32_t>(packed >> 32));
    height = static_cast<int>(static_cast<uint32_t>(packed));
}

static constexpr int kViewportHookRecentModeHistory = 6;

struct ViewportHookCache {
    uint64_t configVersion = UINT64_MAX;
    std::string modeId;
    int screenW = 0;
    int screenH = 0;
    int modeW = 0;
    int modeH = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchW = 0;
    int stretchH = 0;
    int recentModeW[kViewportHookRecentModeHistory] = {};
    int recentModeH[kViewportHookRecentModeHistory] = {};
    int recentModeCount = 0;
    bool valid = false;
};

static ViewportHookCache& GetViewportHookCache() {
    thread_local ViewportHookCache s_cache;
    return s_cache;
}

static void RememberViewportHookModeSize(ViewportHookCache& cache, int modeW, int modeH) {
    if (modeW < 1 || modeH < 1) { return; }

    int existingIndex = -1;
    for (int i = 0; i < cache.recentModeCount; ++i) {
        if (cache.recentModeW[i] == modeW && cache.recentModeH[i] == modeH) {
            existingIndex = i;
            break;
        }
    }

    if (existingIndex >= 0) {
        for (int i = existingIndex; i + 1 < cache.recentModeCount; ++i) {
            cache.recentModeW[i] = cache.recentModeW[i + 1];
            cache.recentModeH[i] = cache.recentModeH[i + 1];
        }
        cache.recentModeW[cache.recentModeCount - 1] = modeW;
        cache.recentModeH[cache.recentModeCount - 1] = modeH;
        return;
    }

    if (cache.recentModeCount < kViewportHookRecentModeHistory) {
        cache.recentModeW[cache.recentModeCount] = modeW;
        cache.recentModeH[cache.recentModeCount] = modeH;
        ++cache.recentModeCount;
        return;
    }

    for (int i = 1; i < kViewportHookRecentModeHistory; ++i) {
        cache.recentModeW[i - 1] = cache.recentModeW[i];
        cache.recentModeH[i - 1] = cache.recentModeH[i];
    }
    cache.recentModeW[kViewportHookRecentModeHistory - 1] = modeW;
    cache.recentModeH[kViewportHookRecentModeHistory - 1] = modeH;
}

static bool MatchesRecentViewportHookModeSize(const ViewportHookCache& cache, int modeW, int modeH) {
    for (int i = 0; i < cache.recentModeCount; ++i) {
        if (cache.recentModeW[i] == modeW && cache.recentModeH[i] == modeH) { return true; }
    }
    return false;
}

static bool GetLatestViewportForHook(int& outModeW, int& outModeH, bool& outStretchEnabled, int& outStretchX, int& outStretchY,
                                     int& outStretchW, int& outStretchH) {
    ViewportHookCache& s_cache = GetViewportHookCache();

    const uint64_t configVersion = g_configSnapshotVersion.load(std::memory_order_acquire);
    const std::string currentModeId = GetPublishedCurrentModeId();

    const int screenW = (std::max)(1, GetCachedWindowWidth());
    const int screenH = (std::max)(1, GetCachedWindowHeight());

    if (s_cache.valid && s_cache.configVersion == configVersion && s_cache.screenW == screenW && s_cache.screenH == screenH &&
        s_cache.modeId == currentModeId) {
        outModeW = s_cache.modeW;
        outModeH = s_cache.modeH;
        outStretchEnabled = s_cache.stretchEnabled;
        outStretchX = s_cache.stretchX;
        outStretchY = s_cache.stretchY;
        outStretchW = s_cache.stretchW;
        outStretchH = s_cache.stretchH;
        return true;
    }

    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap) { return false; }

    const ModeConfig* mode = GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId);
    if (!mode) { return false; }

    if (s_cache.valid && s_cache.modeId != currentModeId) {
        s_cache.recentModeCount = 0;
    } else if (s_cache.valid) {
        RememberViewportHookModeSize(s_cache, s_cache.modeW, s_cache.modeH);
    }

    // Single source of truth: logic-thread-recalculated mode dimensions.
    // Do not re-run relative/expression math in the hook; that can introduce
    // independent rounding/timing drift versus WM_SIZE enforcement.
    int modeW = mode->width;
    int modeH = mode->height;

    if (modeW < 1 || modeH < 1) { return false; }

    s_cache.configVersion = configVersion;
    s_cache.modeId = currentModeId;
    s_cache.screenW = screenW;
    s_cache.screenH = screenH;
    s_cache.modeW = modeW;
    s_cache.modeH = modeH;
    s_cache.stretchEnabled = mode->stretch.enabled;
    if (mode->stretch.enabled) {
        if (EqualsIgnoreCase(mode->id, "Fullscreen")) {
            s_cache.stretchX = 0;
            s_cache.stretchY = 0;
            s_cache.stretchW = screenW;
            s_cache.stretchH = screenH;
        } else {
            s_cache.stretchX = mode->stretch.x;
            s_cache.stretchY = mode->stretch.y;
            s_cache.stretchW = mode->stretch.width;
            s_cache.stretchH = mode->stretch.height;
        }
    } else {
        s_cache.stretchX = GetCenteredAxisOffset(screenW, modeW);
        s_cache.stretchY = GetCenteredAxisOffset(screenH, modeH);
        s_cache.stretchW = modeW;
        s_cache.stretchH = modeH;
    }

    s_cache.valid = true;

    outModeW = s_cache.modeW;
    outModeH = s_cache.modeH;
    outStretchEnabled = s_cache.stretchEnabled;
    outStretchX = s_cache.stretchX;
    outStretchY = s_cache.stretchY;
    outStretchW = s_cache.stretchW;
    outStretchH = s_cache.stretchH;

    return true;
}

static inline void ViewportHook_Impl(GLVIEWPORTPROC next, GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!next) return;

    if (g_internalViewportCall) {
        return next(x, y, width, height);
    }

    // Minecraft 26.2+ creates a short-lived WGL surface before rendering through
    // its real no-API Vulkan window. It is not a game viewport and must not seed
    // the live source dimensions later used to translate mouse coordinates.
    // Before Toolscreen's first frame, the tracked window can also be a hidden
    // helper window, and its size would shrink the game into a corner.
    if (GetRenderBackend() != RenderBackend::OpenGL) {
        return next(x, y, width, height);
    }

    const uint64_t hookSequence = NextGlStateHookSequence();
    g_pendingViewportRestore.active = false;

    const ViewportTransitionGeometry transitionSnap = GetViewportTransitionGeometry();
    bool isTransitionActive = transitionSnap.active;
    bool hideAnimationsInGame = false;
    if (isTransitionActive) {
        auto hookConfigSnap = GetConfigSnapshot();
        hideAnimationsInGame = hookConfigSnap ? hookConfigSnap->hideAnimationsInGame : g_config.hideAnimationsInGame;
    }
    const bool cutGameViewportTransition = isTransitionActive && hideAnimationsInGame;

    // Lock-free read of cached mode viewport data (updated by logic_thread)
    const CachedModeViewport& cachedMode = g_viewportModeCache[g_viewportModeCacheIndex.load(std::memory_order_acquire)];

    // The snapshot is updated synchronously on mode switch, while cache has ~16ms lag.
    int modeWidth, modeHeight;
    bool stretchEnabled;
    int stretchX, stretchY, stretchWidth, stretchHeight;

    if (isTransitionActive && !cutGameViewportTransition) {
        modeWidth = transitionSnap.toNativeWidth;
        modeHeight = transitionSnap.toNativeHeight;
        stretchEnabled = true;
        stretchX = transitionSnap.toX;
        stretchY = transitionSnap.toY;
        stretchWidth = transitionSnap.toWidth;
        stretchHeight = transitionSnap.toHeight;
    } else if (GetLatestViewportForHook(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        // Use live, recalculated dimensions so WM_SIZE-driven relative/expression updates
        // are reflected immediately even before the periodic viewport cache refresh.
    } else if (cachedMode.valid) {
        modeWidth = cachedMode.width;
        modeHeight = cachedMode.height;
        stretchEnabled = cachedMode.stretchEnabled;
        stretchX = cachedMode.stretchX;
        stretchY = cachedMode.stretchY;
        stretchWidth = cachedMode.stretchWidth;
        stretchHeight = cachedMode.stretchHeight;
    } else {
        return next(x, y, width, height);
    }

    const ViewportHookCache& hookCache = GetViewportHookCache();
    int lastViewportWValue = 0;
    int lastViewportHValue = 0;
    UnpackViewportSize(lastViewportSize.load(std::memory_order_acquire),
                       lastViewportWValue, lastViewportHValue);
    int requestedViewportW = 0;
    int requestedViewportH = 0;
    int previousRequestedViewportW = 0;
    int previousRequestedViewportH = 0;
    GetRecentRequestedWindowClientResizes(requestedViewportW, requestedViewportH, previousRequestedViewportW, previousRequestedViewportH);

    bool posValid = x == 0 && y == 0;
    bool dimsMatch = false;
    if (isTransitionActive && !cutGameViewportTransition) {
        dimsMatch = (width == transitionSnap.fromNativeWidth && height == transitionSnap.fromNativeHeight) ||
                    (width == transitionSnap.toNativeWidth && height == transitionSnap.toNativeHeight);

        if (!dimsMatch) {
            dimsMatch = (width == modeWidth && height == modeHeight) ||
                        (cachedMode.valid && width == cachedMode.width && height == cachedMode.height);
        }
    } else {
        dimsMatch = (width == modeWidth && height == modeHeight) ||
                    (width == lastViewportWValue && height == lastViewportHValue) ||
                    (cachedMode.valid && width == cachedMode.width && height == cachedMode.height) ||
                    (width == requestedViewportW && height == requestedViewportH) ||
                    (width == previousRequestedViewportW && height == previousRequestedViewportH) ||
                    MatchesRecentViewportHookModeSize(hookCache, static_cast<int>(width), static_cast<int>(height));

        if (isTransitionActive && !dimsMatch) {
            dimsMatch = (width == transitionSnap.toNativeWidth && height == transitionSnap.toNativeHeight);
        }
    }

    if (!posValid || !dimsMatch) {
        /*Log("Returning because viewport parameters don't match mode (x=" + std::to_string(x) + ", y=" + std::to_string(y) +
            ", width=" + std::to_string(width) + ", height=" + std::to_string(height) +
            "), lastViewportW=" + std::to_string(lastViewportWValue) + ", lastViewportH=" + std::to_string(lastViewportHValue) +
            ", requestedViewportW=" + std::to_string(requestedViewportW) + ", requestedViewportH=" + std::to_string(requestedViewportH) +
            ", previousRequestedViewportW=" + std::to_string(previousRequestedViewportW) +
            ", previousRequestedViewportH=" + std::to_string(previousRequestedViewportH) +
            ", cachedModeWidth=" + std::to_string(cachedMode.width) + ", cachedModeHeight=" + std::to_string(cachedMode.height) +
            ", modeWidth=" + std::to_string(modeWidth) + ", modeHeight=" + std::to_string(modeHeight) +
            ", recentModeCount=" + std::to_string(hookCache.recentModeCount) + ")");*/
        return next(x, y, width, height);
    }

    GLint drawFBO = 0;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFBO);

    GLint boundTexture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
    if (!IsMinecraftPresentViewport(g_gameVersion, static_cast<unsigned int>(drawFBO), static_cast<unsigned int>(boundTexture))) {
        return next(x, y, width, height);
    }

    if (!g_showGui.load(std::memory_order_acquire)) {
        // Track the latest verified in-game viewport only while the settings GUI is closed.
        // GUI rendering can issue its own viewport calls, and carrying those sizes into
        // post-close mouse translation can desync cursor mapping from the game surface.
        PublishLatestGameViewportSize(static_cast<int>(width), static_cast<int>(height));
    }

    const int screenW = GetCachedWindowWidth();
    const int screenH = GetCachedWindowHeight();
    if (screenW <= 0 || screenH <= 0) {
        return next(x, y, width, height);
    }

    bool useAnimatedDimensions = transitionSnap.active && !cutGameViewportTransition;
    int animatedX = transitionSnap.currentX;
    int animatedY = transitionSnap.currentY;
    int animatedWidth = transitionSnap.currentWidth;
    int animatedHeight = transitionSnap.currentHeight;
    int targetX = transitionSnap.toX;
    int targetY = transitionSnap.toY;
    int targetWidth = transitionSnap.toWidth;
    int targetHeight = transitionSnap.toHeight;

    if (useAnimatedDimensions) {
        bool shouldSkipAnimation = hideAnimationsInGame;

        if (shouldSkipAnimation) {
            stretchX = targetX;
            stretchY = targetY;
            stretchWidth = targetWidth;
            stretchHeight = targetHeight;
        } else {
            stretchX = animatedX;
            stretchY = animatedY;
            stretchWidth = animatedWidth;
            stretchHeight = animatedHeight;
        }
    } else {
        if (!stretchEnabled) {
            stretchX = GetCenteredAxisOffset(screenW, modeWidth);
            stretchY = GetCenteredAxisOffset(screenH, modeHeight);
            stretchWidth = modeWidth;
            stretchHeight = modeHeight;
        }
    }

    // Convert Y coordinate from Windows screen space (top-left origin) to OpenGL viewport space (bottom-left origin)
    int stretchY_gl = screenH - stretchY - stretchHeight;
    /*Log("Applying viewport hook with parameters: x=" + std::to_string(stretchX) + ", y=" + std::to_string(stretchY_gl) +
        ", width=" + std::to_string(stretchWidth) + ", height=" + std::to_string(stretchHeight) +
        ", modeWidth=" + std::to_string(modeWidth) + ", modeHeight=" + std::to_string(modeHeight) +
        ", screenW=" + std::to_string(screenW) + ", screenH=" + std::to_string(screenH) +
        (useAnimatedDimensions ? ", animated" : ""));*/

    g_pendingViewportRestore.active = true;
    g_pendingViewportRestore.sequence = hookSequence;
    g_pendingViewportRestore.x = x;
    g_pendingViewportRestore.y = y;
    g_pendingViewportRestore.width = width;
    g_pendingViewportRestore.height = height;

    return next(stretchX, stretchY_gl, stretchWidth, stretchHeight);
}

void WINAPI hkglViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!oglViewport) {
        return;
    }

    if (g_internalViewportCall) {
        oglViewport(x, y, width, height);
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        oglViewport(x, y, width, height);
        return;
    }

    ViewportHook_Impl(oglViewport, x, y, width, height);
}

// Driver-level glViewport hook (wglGetProcAddress / GLEW-resolved function pointer).
void WINAPI hkglViewport_Driver(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!g_oglViewportDriver) {
        return;
    }

    if (g_internalViewportCall) {
        g_oglViewportDriver(x, y, width, height);
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        g_oglViewportDriver(x, y, width, height);
        return;
    }

    ViewportHook_Impl(g_oglViewportDriver, x, y, width, height);
}

void WINAPI hkglViewport_ThirdParty(GLint x, GLint y, GLsizei width, GLsizei height) {
    GLVIEWPORTPROC next = g_oglViewportThirdParty ? g_oglViewportThirdParty : (oglViewport ? oglViewport : g_oglViewportDriver);

    if (!next) {
        return;
    }

    if (g_internalViewportCall) {
        next(x, y, width, height);
        return;
    }

    void* caller_address = _ReturnAddress();

    if (!IsDynamicMemoryCaller(caller_address)) {
        next(x, y, width, height);
        return;
    }

    ViewportHook_Impl(next, x, y, width, height);
}

void WINAPI hkglBlitNamedFramebuffer(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                                     GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
void APIENTRY hkglBlitFramebuffer(GLint srcX0,
                                  GLint srcY0,
                                  GLint srcX1,
                                  GLint srcY1,
                                  GLint dstX0,
                                  GLint dstY0,
                                  GLint dstX1,
                                  GLint dstY1,
                                  GLbitfield mask,
                                  GLenum filter);
void APIENTRY hkglBlitFramebuffer_Driver(GLint srcX0,
                                         GLint srcY0,
                                         GLint srcX1,
                                         GLint srcY1,
                                         GLint dstX0,
                                         GLint dstY0,
                                         GLint dstX1,
                                         GLint dstY1,
                                         GLbitfield mask,
                                         GLenum filter);
void APIENTRY hkglBlitFramebuffer_ThirdParty(GLint srcX0,
                                             GLint srcY0,
                                             GLint srcX1,
                                             GLint srcY1,
                                             GLint dstX0,
                                             GLint dstY0,
                                             GLint dstX1,
                                             GLint dstY1,
                                             GLbitfield mask,
                                             GLenum filter);
void APIENTRY hkglNamedFramebufferTexture(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level);

static inline void TrackNamedFramebufferTextureAttachment(GLenum attachment, GLuint texture) {
    if (attachment != GL_COLOR_ATTACHMENT0) {
        return;
    }

    const DWORD lastSwapThreadId = g_lastSwapBuffersThreadId.load(std::memory_order_acquire);
    if (lastSwapThreadId != 0 && GetCurrentThreadId() != lastSwapThreadId) {
        return;
    }

    g_lastTrackedGameFramebufferTextureId.store(texture != 0 ? texture : UINT_MAX, std::memory_order_release);
}

static inline void TrackCurrentReadFramebufferColorAttachmentTexture() {
    const DWORD lastSwapThreadId = g_lastSwapBuffersThreadId.load(std::memory_order_acquire);
    if (lastSwapThreadId != 0 && GetCurrentThreadId() != lastSwapThreadId) {
        return;
    }

    GLint attachmentType = GL_NONE;
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,
                                          GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,
                                          &attachmentType);
    if (attachmentType != GL_TEXTURE) {
        g_lastTrackedGameFramebufferTextureId.store(UINT_MAX, std::memory_order_release);
        return;
    }

    GLint attachmentName = 0;
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,
                                          GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,
                                          &attachmentName);
    g_lastTrackedGameFramebufferTextureId.store(attachmentName > 0 ? static_cast<GLuint>(attachmentName) : UINT_MAX,
                                                std::memory_order_release);
}

static bool TryHookGlBlitNamedFramebuffer(void* target, const char* source) {
    if (!target || target == reinterpret_cast<void*>(&hkglBlitNamedFramebuffer)) {
        return false;
    }

    MH_STATUS st = MH_CreateHook(target, reinterpret_cast<void*>(&hkglBlitNamedFramebuffer),
                                 reinterpret_cast<void**>(&oglBlitNamedFramebuffer));
    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) {
        return false;
    }
    st = MH_EnableHook(target);
    if (st != MH_OK && st != MH_ERROR_ENABLED) {
        return false;
    }

    LogCategory("init", std::string("Successfully hooked glBlitNamedFramebuffer via ") + source);
    return true;
}

static void AttemptHookGlBlitNamedFramebufferViaGlew() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;
    if (oglBlitNamedFramebuffer != NULL) {
        s_hooked.store(true, std::memory_order_release);
        return;
    }

    if (IsMinecraft26_2FinalOrNewer(g_gameVersion)) {
        HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
        if (hOpenGL32) {
            typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
            PFN_wglGetProcAddress wglGetProc =
                reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
            const void* exportTarget = reinterpret_cast<void*>(GetProcAddress(hOpenGL32, "glBlitNamedFramebuffer"));
            if (wglGetProc) {
                PROC wglTarget = wglGetProc("glBlitNamedFramebuffer");
                if (wglTarget && reinterpret_cast<void*>(wglTarget) != exportTarget &&
                    TryHookGlBlitNamedFramebuffer(reinterpret_cast<void*>(wglTarget), "wglGetProcAddress")) {
                    s_hooked.store(true, std::memory_order_release);
                    return;
                }
            }
        }
    }

    PFNGLBLITNAMEDFRAMEBUFFERPROC glewTarget = glBlitNamedFramebuffer;
    if (!glewTarget || !TryHookGlBlitNamedFramebuffer(reinterpret_cast<void*>(glewTarget), "GLEW")) return;

    s_hooked.store(true, std::memory_order_release);
}

// Minecraft presents with a blit to the window since 1.21.2. From 1.21.5 on it uses glBlitNamedFramebuffer when the
// driver has direct state access, and glBlitFramebuffer otherwise.
static bool ShouldRetargetMinecraftBlitFramebuffer(GLint readFBO, GLint drawFBO) {
    return drawFBO == 0 && readFBO != 0 && g_gameVersion >= GameVersion(1, 21, 2);
}

// Earlier versions draw the frame as a quad, which the viewport hook places. Newer Sodium (seen in 0.5.13 and 0.8.15)
// replaces that draw with a full-size color copy, so no viewport call is made.
static bool IsModdedMinecraftPresentBlit(GLint readFBO, GLint drawFBO, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0,
                                         GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask) {
    return drawFBO == 0 && readFBO != 0 && IsResolutionChangeSupported(g_gameVersion) && g_gameVersion < GameVersion(1, 21, 2) &&
           mask == GL_COLOR_BUFFER_BIT && srcX0 == 0 && srcY0 == 0 && srcX1 > 0 && srcY1 > 0 && dstX0 == 0 && dstY0 == 0 &&
           dstX1 == srcX1 && dstY1 == srcY1;
}

static bool GetNamedFramebufferColorAttachmentSize(GLuint framebuffer, int& outWidth, int& outHeight);

// Minecraft 26.2+ presents its main target with source rectangles clamped to the
// physical window: 26.2 copies the window-sized corner, 26.3 copies
// min(window, texture) per axis. Once Toolscreen has resized that target to the
// mode, sample all of it so the mode-sized frame is scaled into its presentation
// rectangle instead of being cropped.
static void ExpandMinecraftPresentSourceRect(GLuint readFramebuffer, GLint& srcX0, GLint& srcY0, GLint& srcX1, GLint& srcY1) {
    if (!IsMinecraft26_2FinalOrNewer(g_gameVersion)) return;
    if (srcX0 != 0 || srcY0 != 0 || srcX1 <= 0 || srcY1 <= 0) return;
    int attachmentWidth = 0;
    int attachmentHeight = 0;
    if (GetNamedFramebufferColorAttachmentSize(readFramebuffer, attachmentWidth, attachmentHeight)) {
        srcX1 = attachmentWidth;
        srcY1 = attachmentHeight;
    }
}

// Queried every call: Minecraft 26.x deletes and recreates its main target on
// resize, and drivers commonly hand the new texture the old name, so a cache
// keyed on the texture name returns the previous size after a mode switch.
static bool GetNamedFramebufferColorAttachmentSize(GLuint framebuffer, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;
    // Minecraft falls back to bind+glBlitFramebuffer without ARB_direct_state_access.
    if (!glGetNamedFramebufferAttachmentParameteriv || !glGetTextureLevelParameteriv) { return false; }

    GLint attachmentName = 0;
    glGetNamedFramebufferAttachmentParameteriv(framebuffer, GL_COLOR_ATTACHMENT0,
                                                GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &attachmentName);
    if (attachmentName <= 0) { return false; }

    GLint attachmentType = GL_NONE;
    glGetNamedFramebufferAttachmentParameteriv(framebuffer, GL_COLOR_ATTACHMENT0,
                                                GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &attachmentType);
    if (attachmentType != GL_TEXTURE) { return false; }

    GLint attachmentLevel = 0;
    glGetNamedFramebufferAttachmentParameteriv(framebuffer, GL_COLOR_ATTACHMENT0,
                                                GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &attachmentLevel);

    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTextureLevelParameteriv(static_cast<GLuint>(attachmentName), attachmentLevel, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTextureLevelParameteriv(static_cast<GLuint>(attachmentName), attachmentLevel, GL_TEXTURE_HEIGHT, &textureHeight);
    if (textureWidth <= 0 || textureHeight <= 0) { return false; }

    outWidth = textureWidth;
    outHeight = textureHeight;
    return true;
}

static inline void BlitFramebufferHook_Impl(PFNGLBLITFRAMEBUFFERPROC_HOOK next,
                                            GLint srcX0,
                                            GLint srcY0,
                                            GLint srcX1,
                                            GLint srcY1,
                                            GLint dstX0,
                                            GLint dstY0,
                                            GLint dstX1,
                                            GLint dstY1,
                                            GLbitfield mask,
                                            GLenum filter) {
    if (!next) {
        return;
    }

    GLint readFBO = 0;
    GLint drawFBO = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFBO);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFBO);

    const bool moddedPresent =
        IsModdedMinecraftPresentBlit(readFBO, drawFBO, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask);
    if (moddedPresent && !g_showGui.load(std::memory_order_acquire)) {
        // The viewport hook does this for the versions' own draw; mouse positions are translated with it.
        PublishLatestGameViewportSize(srcX1, srcY1);
    }

    if (moddedPresent || ShouldRetargetMinecraftBlitFramebuffer(readFBO, drawFBO)) {
        if ((mask & GL_COLOR_BUFFER_BIT) != 0) {
            TrackCurrentReadFramebufferColorAttachmentTexture();
        }

        int resolvedDstX0 = 0;
        int resolvedDstY0 = 0;
        int resolvedDstX1 = 0;
        int resolvedDstY1 = 0;
        if (ResolvePresentedGameBlitRect(resolvedDstX0, resolvedDstY0, resolvedDstX1, resolvedDstY1)) {
            ExpandMinecraftPresentSourceRect(static_cast<GLuint>(readFBO), srcX0, srcY0, srcX1, srcY1);
            // Sodium asks for linear, which has no effect at its 1:1 size. The draw it replaces scales with nearest.
            if (moddedPresent) { filter = GL_NEAREST; }
            next(srcX0, srcY0, srcX1, srcY1, resolvedDstX0, resolvedDstY0, resolvedDstX1, resolvedDstY1, mask, filter);
            return;
        }
    }

    if (TryObsBlitFramebufferRedirect(readFBO, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter)) {
        return;
    }

    next(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

static void AttemptHookGlBlitFramebufferViaWgl() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) return;

    void* pBlitFramebufferExport = reinterpret_cast<void*>(GetProcAddress(hOpenGL32, "glBlitFramebuffer"));

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) return;

    PROC pBlitFramebufferWGL = pwglGetProcAddress("glBlitFramebuffer");
    if (pBlitFramebufferWGL != NULL &&
        reinterpret_cast<void*>(pBlitFramebufferWGL) != reinterpret_cast<void*>(&hkglBlitFramebuffer) &&
        reinterpret_cast<void*>(pBlitFramebufferWGL) != reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBlitFramebufferWGL) != pBlitFramebufferExport) {
        LogCategory("init", "Attempting glBlitFramebuffer hook via wglGetProcAddress: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBlitFramebufferWGL)));

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(pBlitFramebufferWGL), reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver),
                                     reinterpret_cast<void**>(&g_oglBlitFramebufferDriver));
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            st = MH_EnableHook(reinterpret_cast<void*>(pBlitFramebufferWGL));
            if (st == MH_OK || st == MH_ERROR_ENABLED) {
                s_hooked.store(true, std::memory_order_release);
                g_glBlitFramebufferHooked.store(true, std::memory_order_release);
                LogCategory("init", "SUCCESS: glBlitFramebuffer hooked via wglGetProcAddress");
                return;
            }
        }
    }

    PFNGLBLITFRAMEBUFFERPROC_HOOK pBlitFramebufferGLEW = glBlitFramebuffer;
    if (pBlitFramebufferGLEW != NULL &&
        reinterpret_cast<void*>(pBlitFramebufferGLEW) != reinterpret_cast<void*>(&hkglBlitFramebuffer) &&
        reinterpret_cast<void*>(pBlitFramebufferGLEW) != reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBlitFramebufferGLEW) != pBlitFramebufferExport) {
        LogCategory("init", "Attempting glBlitFramebuffer hook via GLEW pointer: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBlitFramebufferGLEW)));

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(pBlitFramebufferGLEW), reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver),
                                     reinterpret_cast<void**>(&g_oglBlitFramebufferDriver));
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            st = MH_EnableHook(reinterpret_cast<void*>(pBlitFramebufferGLEW));
            if (st == MH_OK || st == MH_ERROR_ENABLED) {
                s_hooked.store(true, std::memory_order_release);
                g_glBlitFramebufferHooked.store(true, std::memory_order_release);
                LogCategory("init", "SUCCESS: glBlitFramebuffer hooked via GLEW pointer");
            }
        }
    }
}

static void AttemptHookGlBlitFramebufferThirdParty() {
    if (!g_graphicsHookDetected.load(std::memory_order_acquire)) {
        return;
    }

    if (g_glBlitFramebufferThirdPartyHookTarget.load(std::memory_order_acquire) != nullptr) {
        return;
    }

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) {
        return;
    }

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) {
        return;
    }

    void* startAddress = reinterpret_cast<void*>(pwglGetProcAddress("glBlitFramebuffer"));
    if (!startAddress) {
        return;
    }

    void* hookTarget = ResolveBlitFramebufferThirdPartyTarget(startAddress);
    if (!hookTarget) {
        return;
    }

    if (HookChain::TryCreateAndEnableHook(hookTarget, reinterpret_cast<void*>(&hkglBlitFramebuffer_ThirdParty),
                                          reinterpret_cast<void**>(&g_oglBlitFramebufferThirdParty),
                                          "glBlitFramebuffer (third-party chain)")) {
        g_glBlitFramebufferThirdPartyHookTarget.store(hookTarget, std::memory_order_release);
        LogCategory("hookchain",
                    std::string("[glBlitFramebuffer] installed third-party hook target ") +
                        HookChain::DescribeAddressWithOwner(hookTarget));
    }
}

static void AttemptHookGlNamedFramebufferTextureViaGlew() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;
    if (oglNamedFramebufferTexture != NULL) {
        s_hooked.store(true, std::memory_order_release);
        return;
    }

    GLNAMEDFRAMEBUFFERTEXTUREPROC pFunc = glNamedFramebufferTexture;
    if (pFunc == NULL) return;

    MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(pFunc), reinterpret_cast<void*>(&hkglNamedFramebufferTexture),
                                 reinterpret_cast<void**>(&oglNamedFramebufferTexture));
    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) {
        return;
    }
    st = MH_EnableHook(reinterpret_cast<void*>(pFunc));
    if (st != MH_OK && st != MH_ERROR_ENABLED) {
        return;
    }

    s_hooked.store(true, std::memory_order_release);
    LogCategory("init", "Successfully hooked glNamedFramebufferTexture via GLEW");
}

static BOOL SetCursorPosHook_Impl(SETCURSORPOSPROC next, int X, int Y) {
    if (!next) return FALSE;

    const bool guiOpen = g_showGui.load(std::memory_order_acquire);
    const CapturingState capturingState = g_capturingMousePos.load(std::memory_order_acquire);
    HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (hwnd != NULL && !IsWindowInForegroundTree(hwnd)) {
        if (guiOpen || capturingState != CapturingState::NONE) {
            g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
            return TRUE;
        }
        return next(X, Y);
    }

    if (guiOpen) { return TRUE; }
    if (g_isShuttingDown.load()) { return next(X, Y); }

    return next(X, Y);
}

BOOL WINAPI hkSetCursorPos(int X, int Y) { return SetCursorPosHook_Impl(oSetCursorPos, X, Y); }

BOOL WINAPI hkSetCursorPos_ThirdParty(int X, int Y) {
    SETCURSORPOSPROC next = g_oSetCursorPosThirdParty ? g_oSetCursorPosThirdParty : oSetCursorPos;
    return SetCursorPosHook_Impl(next, X, Y);
}

// Set while GLFW grabs the cursor. GLFW reads the cursor position during the grab and puts the cursor back there when
// the next game GUI opens. A mouse move handled between the game's centering warp and that read would displace the
// cursor (UCD), so the read reports the center instead. The release is left alone: GLFW's own saved position is what
// makes intentional cursor manipulation (ICM) by refocusing or resizing the window work.
struct GrabCenterOverride {
    bool active = false;
    POINT center{};
};
static thread_local GrabCenterOverride t_grabCenterOverride;

BOOL WINAPI hkGetCursorPos(LPPOINT point) {
    if (t_grabCenterOverride.active && point) {
        *point = t_grabCenterOverride.center;
        return TRUE;
    }
    return oGetCursorPos ? oGetCursorPos(point) : FALSE;
}

static bool TryGetViewportCenterOnScreen(HWND hwnd, POINT& center) {
    const ModeViewportInfo viewport = GetCurrentModeViewport();
    if (!viewport.valid) { return false; }

    RECT originRect{};
    if (!GetWindowClientRectInScreen(hwnd, originRect) && !GetMonitorRectForWindow(hwnd, originRect)) { return false; }

    center.x = originRect.left + viewport.stretchX + viewport.stretchWidth / 2;
    center.y = originRect.top + viewport.stretchY + viewport.stretchHeight / 2;
    return true;
}

static BOOL GetClientRectHook_Impl(GETCLIENTRECTPROC next, HWND hWnd, LPRECT lpRect) {
    if (!next) {
        return FALSE;
    }

    const BOOL result = next(hWnd, lpRect);
    if (!result || lpRect == nullptr) {
        return result;
    }

    if (!g_gameVersion.valid || g_gameVersion >= GameVersion(1, 13, 0)) {
        return result;
    }

    void* caller_address = _ReturnAddress();
    if (!IsLegacyLwjglCaller(caller_address)) {
        return result;
    }

    const int actualWidth = lpRect->right - lpRect->left;
    const int actualHeight = lpRect->bottom - lpRect->top;
    int requestedWidth = 0;
    int requestedHeight = 0;
    if (!ShouldUseLegacyRequestedClientRect(hWnd, actualWidth, actualHeight, requestedWidth, requestedHeight)) {
        return result;
    }

    lpRect->left = 0;
    lpRect->top = 0;
    lpRect->right = requestedWidth;
    lpRect->bottom = requestedHeight;
    return TRUE;
}

BOOL WINAPI hkGetClientRect(HWND hWnd, LPRECT lpRect) { return GetClientRectHook_Impl(oGetClientRect, hWnd, lpRect); }

static void SyncLegacyLwjglRequestedResizeOnSwapThread(HWND hwnd) {
    if (!g_gameVersion.valid || g_gameVersion >= GameVersion(1, 13, 0)) {
        return;
    }

    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }

    int requestedWidth = 0;
    int requestedHeight = 0;
    int previousRequestedWidth = 0;
    int previousRequestedHeight = 0;
    if (!GetRecentRequestedWindowClientResizes(requestedWidth, requestedHeight, previousRequestedWidth, previousRequestedHeight)) {
        return;
    }

    if (requestedWidth <= 0 || requestedHeight <= 0) {
        return;
    }

    const HWND lastSyncedHwnd = g_lastLegacyLwjglResizeSyncHwnd.load(std::memory_order_acquire);
    const int lastSyncedWidth = g_lastLegacyLwjglResizeSyncWidth.load(std::memory_order_acquire);
    const int lastSyncedHeight = g_lastLegacyLwjglResizeSyncHeight.load(std::memory_order_acquire);
    if (lastSyncedHwnd == hwnd && lastSyncedWidth == requestedWidth && lastSyncedHeight == requestedHeight) {
        return;
    }

    if (!PostMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(requestedWidth, requestedHeight))) {
        Log("[WINDOW] Failed to post legacy LWJGL WM_SIZE resize request: " + std::to_string(requestedWidth) + "x" +
            std::to_string(requestedHeight) + ", error=" + std::to_string(GetLastError()));
        return;
    }

    g_lastLegacyLwjglResizeSyncHwnd.store(hwnd, std::memory_order_release);
    g_lastLegacyLwjglResizeSyncWidth.store(requestedWidth, std::memory_order_release);
    g_lastLegacyLwjglResizeSyncHeight.store(requestedHeight, std::memory_order_release);
}

#define GLFW_CURSOR 0x00033001
#define GLFW_CURSOR_NORMAL 0x00034001
#define GLFW_CURSOR_HIDDEN 0x00034002
#define GLFW_CURSOR_DISABLED 0x00034003

static void UpdateGuiCursorRestoreState(bool cursorVisibleAfterClose) {
    if (!g_showGui.load(std::memory_order_acquire)) { return; }

    g_wasCursorVisible.store(cursorVisibleAfterClose, std::memory_order_release);
}

static void ApplyGlfwCursorMode_Impl(GLFWSETINPUTMODE next, void* window, int value) {
    if (!next) return;

    if (value == GLFW_CURSOR_DISABLED) {
        g_nativeCursorGrabbed.store(true, std::memory_order_release);
        g_capturingMousePos.store(CapturingState::DISABLED, std::memory_order_release);
        HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
        t_grabCenterOverride.active = !g_isShuttingDown.load() && IsWindowInForegroundTree(hwnd) &&
                                      TryGetViewportCenterOnScreen(hwnd, t_grabCenterOverride.center);
        next(window, GLFW_CURSOR, value);
        t_grabCenterOverride.active = false;
    } else if (value == GLFW_CURSOR_NORMAL) {
        g_nativeCursorGrabbed.store(false, std::memory_order_release);
        g_capturingMousePos.store(CapturingState::NORMAL, std::memory_order_release);
        next(window, GLFW_CURSOR, value);
    } else {
        next(window, GLFW_CURSOR, value);
    }

    g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
}

void ApplyDeferredGuiCursorModeAfterClose() {
    const int deferredMode = g_deferredGuiGlfwCursorMode.exchange(kDeferredGuiGlfwCursorModeNone, std::memory_order_acq_rel);
    if (deferredMode != kDeferredGuiGlfwCursorModeNone) {
        void* window = g_lastGlfwCursorWindow.load(std::memory_order_acquire);
        GLFWSETINPUTMODE directProc = oglfwSetInputMode ? oglfwSetInputMode : g_oglfwSetInputModeThirdParty;
        if (window && directProc) { ApplyGlfwCursorMode_Impl(directProc, window, deferredMode); }
    }

    const int deferredSdlMode =
        g_deferredGuiSdlRelativeMouseMode.exchange(kDeferredGuiSdlRelativeMouseModeNone, std::memory_order_acq_rel);
    void* sdlWindow = g_lastSdlCursorWindow.load(std::memory_order_acquire);
    if (deferredSdlMode != kDeferredGuiSdlRelativeMouseModeNone && sdlWindow && oSdlSetWindowRelativeMouseMode) {
        ApplySdlRelativeMouseMode_Impl(oSdlSetWindowRelativeMouseMode, sdlWindow, deferredSdlMode != 0);
    }
}

void FinalizeGuiCursorStateAfterClose() {
    if (g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire)) {
        if (g_gameVersion >= GameVersion(1, 13, 0) && IsCursorVisible()) {
            ShowCursor(FALSE);
        }
        g_forceVisibleCursorWhileGuiOpen.store(false, std::memory_order_release);
    }

    if (!g_wasCursorVisible.load(std::memory_order_acquire) && g_gameVersion < GameVersion(1, 13, 0)) {
        HCURSOR airCursor = g_specialCursorHandle.load(std::memory_order_acquire);
        if (airCursor != NULL) {
            SetCursor(airCursor);
        }
    }
}

static void GlfwSetInputModeHook_Impl(GLFWSETINPUTMODE next, void* window, int mode, int value) {
    if (!next) return;
    if (mode != GLFW_CURSOR) { return next(window, mode, value); }

    const bool guiOpen = g_showGui.load(std::memory_order_acquire);

    g_lastGlfwCursorWindow.store(window, std::memory_order_release);
    // Cursor traffic is useful for all modern GLFW windows, but never replace
    // the generation-bound resize/window state from this independent hook.

    if (guiOpen) {
        g_deferredGuiGlfwCursorMode.store(value, std::memory_order_release);
        UpdateGuiCursorRestoreState(value == GLFW_CURSOR_NORMAL);
        g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
        return;
    }

    ApplyGlfwCursorMode_Impl(next, window, value);
}

void hkglfwSetInputMode(void* window, int mode, int value) { GlfwSetInputModeHook_Impl(oglfwSetInputMode, window, mode, value); }

void hkglfwSetInputMode_ThirdParty(void* window, int mode, int value) {
    GLFWSETINPUTMODE next = g_oglfwSetInputModeThirdParty ? g_oglfwSetInputModeThirdParty : oglfwSetInputMode;
    GlfwSetInputModeHook_Impl(next, window, mode, value);
}

GLFWWINDOWSIZEFUN hkglfwSetWindowSizeCallback(void* window, GLFWWINDOWSIZEFUN callback);
GLFWFRAMEBUFFERSIZEFUN hkglfwSetFramebufferSizeCallback(void* window, GLFWFRAMEBUFFERSIZEFUN callback);
void hkglfwSetCursor(void* window, void* cursor);

static constexpr int GLFW_CLIENT_API_HINT = 0x00022001;
static constexpr int GLFW_NO_API_VALUE = 0;

static bool GetTrackedGlfwWindow(void*& window, HWND& hwnd, uint64_t& generation, bool& noApi) {
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    window = g_glfwWindowState.window;
    hwnd = g_glfwWindowState.hwnd;
    generation = g_glfwWindowState.generation;
    noApi = g_glfwWindowState.noApi;
    return window != nullptr && hwnd != NULL && IsWindow(hwnd);
}

static bool IsTrackedGlfwNoApiWindow() {
    void* window = nullptr;
    HWND hwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    return GetTrackedGlfwWindow(window, hwnd, generation, noApi) && noApi;
}

static bool ClearGlfwNoApiIfWindowReportsClientApi() {
    const GLFWGETWINDOWATTRIBPROC getWindowAttrib = g_glfwGetWindowAttribProc.load(std::memory_order_acquire);
    if (!getWindowAttrib) return false;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (!g_glfwWindowState.noApi || !g_glfwWindowState.window) return false;
        if (getWindowAttrib(g_glfwWindowState.window, GLFW_CLIENT_API_HINT) == GLFW_NO_API_VALUE) return false;
        g_glfwWindowState.noApi = false;
        g_glfwNoApiRequested.store(false, std::memory_order_release);
    }
    Log("[WINDOW] Adopted window has an OpenGL context; leaving no-API mode.");
    return true;
}

static void TrackGlfwWindow(void* window, HWND hwnd, bool noApi, DWORD ownerThreadId) {
    if (!window || !hwnd) return;
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    ++g_glfwWindowState.generation;
    g_glfwWindowState.window = window;
    g_glfwWindowState.hwnd = hwnd;
    g_glfwWindowState.ownerThreadId = ownerThreadId;
    g_glfwWindowState.noApi = noApi;
    g_glfwWindowState.windowSizeCallback = nullptr;
    g_glfwWindowState.framebufferSizeCallback = nullptr;
    g_glfwWindowState.initialResizeReplayPosted = false;
    g_glfwWindowState.replayPending = false;
    g_glfwWindowState.replayGeneration = 0;
    g_glfwWindowState.replayHwnd = NULL;
    g_latestGlfwWindow.store(window, std::memory_order_release);
    g_glfwNoApiRequested.store(noApi, std::memory_order_release);
}

static void ClearTrackedGlfwWindow(void* window, HWND hwnd = NULL) {
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    if (g_glfwWindowState.window != window || (hwnd && g_glfwWindowState.hwnd != hwnd)) return;
    ++g_glfwWindowState.generation;
    g_glfwWindowState.window = nullptr;
    g_glfwWindowState.hwnd = NULL;
    g_glfwWindowState.ownerThreadId = 0;
    g_glfwWindowState.noApi = false;
    g_glfwWindowState.windowSizeCallback = nullptr;
    g_glfwWindowState.framebufferSizeCallback = nullptr;
    g_glfwWindowState.initialResizeReplayPosted = false;
    g_glfwWindowState.replayPending = false;
    g_glfwWindowState.replayGeneration = 0;
    g_glfwWindowState.replayHwnd = NULL;
    g_latestGlfwWindow.store(nullptr, std::memory_order_release);
    g_lastGlfwCursorWindow.store(nullptr, std::memory_order_release);
    g_deferredGuiGlfwCursorMode.store(kDeferredGuiGlfwCursorModeNone, std::memory_order_release);
    g_nativeCursorGrabbed.store(false, std::memory_order_release);
    g_glfwNoApiRequested.store(false, std::memory_order_release);
}

void hkglfwWindowHint(int hint, int value) {
    if (hint == GLFW_CLIENT_API_HINT) {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        g_glfwWindowState.pendingNoApi = value == GLFW_NO_API_VALUE;
    }
    if (oglfwWindowHint) oglfwWindowHint(hint, value);
}

static HWND FindGameWindow();
static void AdoptExistingGlfwWindow(HMODULE glfw, HWND hwnd);
static void AdoptExistingSdlWindow(HMODULE sdl, HWND hwnd);

// Mods create worker and tool windows next to the game's. The window Toolscreen renders in is subclassed, so keep that
// one for as long as it lives.
static bool IsRenderedGameWindow(HWND hwnd) {
    return hwnd && hwnd == g_subclassedHwnd.load(std::memory_order_acquire) && IsWindow(hwnd);
}

// A replacement window created before the rendered one was destroyed was not tracked then, so pick it up now.
static void AdoptRemainingGameWindow() {
    const HWND hwnd = FindGameWindow();
    if (!hwnd) return;
    AdoptExistingGlfwWindow(GlfwModule::FindForWindow(hwnd), hwnd);
    AdoptExistingSdlWindow(GetModuleHandleW(L"SDL3.dll"), hwnd);
}

// GLFW creates Minecraft's native window before either the legacy WGL context
// or the 26.2 Vulkan device/surface.  Capturing it here is the common,
// version-independent readiness boundary.  Do not initialize rendering or
// subclass here: this can run while Minecraft is still constructing Window.
void* hkglfwCreateWindow(int width, int height, const char* title, void* monitor, void* share) {
    void* window = oglfwCreateWindow ? oglfwCreateWindow(width, height, title, monitor, share) : nullptr;
    if (!window || !glfwGetWin32WindowProc) return window;

    HWND hwnd = glfwGetWin32WindowProc(window);
    DWORD pid = 0;
    if (hwnd && IsWindow(hwnd) && GetWindowThreadProcessId(hwnd, &pid) != 0 && pid == GetCurrentProcessId()) {
        bool noApi = false;
        {
            std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
            // Minecraft 26.3+ uses SDL, so there a GLFW window belongs to a mod.
            if (IsRenderedGameWindow(g_subclassedHwnd.load(std::memory_order_acquire))) return window;
            noApi = g_glfwWindowState.pendingNoApi;
        }
        TrackGlfwWindow(window, hwnd, noApi, GetCurrentThreadId());
        g_minecraftHwnd.store(hwnd, std::memory_order_release);
        LogCategory("init", "[WINDOW] GLFW created the Minecraft HWND; deferring window-bound initialization until a real render backend frame.");
    }
    return window;
}

void hkglfwDestroyWindow(void* window) {
    HWND hwnd = NULL;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (g_glfwWindowState.window == window) hwnd = g_glfwWindowState.hwnd;
    }
    ClearTrackedGlfwWindow(window, hwnd);
    if (oglfwDestroyWindow) oglfwDestroyWindow(window);
    if (hwnd) AdoptRemainingGameWindow();
}

static bool TryInstallGlfwHooks(HMODULE glfw) {
    if (!glfw || g_glfwHooksInstalled.load(std::memory_order_acquire)) return g_glfwHooksInstalled.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(g_glfwHookInstallMutex);
    if (g_glfwHooksInstalled.load(std::memory_order_relaxed)) return true;

    glfwGetWin32WindowProc = reinterpret_cast<GLFWGETWIN32WINDOW>(GetProcAddress(glfw, "glfwGetWin32Window"));
    void* createWindow = reinterpret_cast<void*>(GetProcAddress(glfw, "glfwCreateWindow"));
    void* windowHint = reinterpret_cast<void*>(GetProcAddress(glfw, "glfwWindowHint"));
    if (!createWindow || !glfwGetWin32WindowProc ||
        !CreateHookOrDie(createWindow, &hkglfwCreateWindow, &oglfwCreateWindow, "glfwCreateWindow")) {
        LogCategory("init", "[WINDOW] GLFW loaded without the Win32 create-window API; waiting for a compatible GLFW module.");
        return false;
    }

    if (windowHint) {
        CreateHookOrDie(windowHint, &hkglfwWindowHint, &oglfwWindowHint, "glfwWindowHint");
    }

    CreateHookOrDie(GetProcAddress(glfw, "glfwSetInputMode"), &hkglfwSetInputMode, &oglfwSetInputMode, "glfwSetInputMode");
    CreateHookOrDie(GetProcAddress(glfw, "glfwSetCursor"), &hkglfwSetCursor, &oglfwSetCursor, "glfwSetCursor");
    CreateHookOrDie(GetProcAddress(glfw, "glfwSetWindowSizeCallback"), &hkglfwSetWindowSizeCallback,
                    &oglfwSetWindowSizeCallback, "glfwSetWindowSizeCallback");
    CreateHookOrDie(GetProcAddress(glfw, "glfwSetFramebufferSizeCallback"), &hkglfwSetFramebufferSizeCallback,
                    &oglfwSetFramebufferSizeCallback, "glfwSetFramebufferSizeCallback");
    glfwGetCurrentContextProc.store(reinterpret_cast<GLFWGETCURRENTCONTEXTPROC>(GetProcAddress(glfw, "glfwGetCurrentContext")),
                                    std::memory_order_release);
    g_glfwGetWindowAttribProc.store(reinterpret_cast<GLFWGETWINDOWATTRIBPROC>(GetProcAddress(glfw, "glfwGetWindowAttrib")),
                                    std::memory_order_release);
    CreateHookOrDie(GetProcAddress(glfw, "glfwDestroyWindow"), &hkglfwDestroyWindow, &oglfwDestroyWindow, "glfwDestroyWindow");
    // InstallGameWindowHooks enables these during initial startup.
    // Once startup completed, enable them here.
    if (g_minHookEnabled.load(std::memory_order_acquire)) {
        EnableCreatedHooks();
    }
    g_glfwHooksInstalled.store(true, std::memory_order_release);
    LogCategory("init", "[WINDOW] Installed GLFW create-window readiness hook.");
    return true;
}

GLFWWINDOWSIZEFUN hkglfwSetWindowSizeCallback(void* window, GLFWWINDOWSIZEFUN callback) {
    if (!oglfwSetWindowSizeCallback) { return nullptr; }
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    const GLFWWINDOWSIZEFUN previous = oglfwSetWindowSizeCallback(window, callback);
    if (g_glfwWindowState.window == window) g_glfwWindowState.windowSizeCallback = callback;
    return previous;
}

GLFWFRAMEBUFFERSIZEFUN hkglfwSetFramebufferSizeCallback(void* window, GLFWFRAMEBUFFERSIZEFUN callback) {
    if (!oglfwSetFramebufferSizeCallback) { return nullptr; }
    std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
    const GLFWFRAMEBUFFERSIZEFUN previous = oglfwSetFramebufferSizeCallback(window, callback);
    if (g_glfwWindowState.window == window) g_glfwWindowState.framebufferSizeCallback = callback;
    return previous;
}

void InvokeCapturedGlfwResizeCallbacks(HWND destinationHwnd, int width, int height) {
    if (width <= 0 || height <= 0 || g_isShuttingDown.load(std::memory_order_acquire)) return;
    void* window = nullptr;
    GLFWWINDOWSIZEFUN windowCallback = nullptr;
    GLFWFRAMEBUFFERSIZEFUN framebufferCallback = nullptr;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (!g_glfwWindowState.replayPending || g_glfwWindowState.replayHwnd != destinationHwnd ||
            g_glfwWindowState.replayGeneration != g_glfwWindowState.generation ||
            g_glfwWindowState.ownerThreadId != GetCurrentThreadId() || !IsWindow(destinationHwnd)) return;
        g_glfwWindowState.replayPending = false;
        window = g_glfwWindowState.window;
        generation = g_glfwWindowState.generation;
        windowCallback = g_glfwWindowState.windowSizeCallback;
        framebufferCallback = g_glfwWindowState.framebufferSizeCallback;
    }
    // The message target, generation, and owning thread were validated above.
    // Revalidate immediately before *each* GLFW-owned callback; the first
    // callback is allowed to recreate/destroy the window.
    const auto stillCurrent = [&]() {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        return generation == g_glfwWindowState.generation && window == g_glfwWindowState.window &&
               destinationHwnd == g_glfwWindowState.hwnd && IsWindow(destinationHwnd);
    };
    if (windowCallback && stillCurrent()) windowCallback(window, width, height);
    if (framebufferCallback && stillCurrent()) framebufferCallback(window, width, height);
}

void ClearCapturedGlfwResizeCallbacks(HWND destroyedHwnd) {
    void* window = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (destroyedHwnd && g_glfwWindowState.hwnd != destroyedHwnd) return;
        window = g_glfwWindowState.window;
    }
    if (window) ClearTrackedGlfwWindow(window);
}

static void ReplayPendingGlfwResizeCallbacksOnWindowThread(HWND hwnd) {
    if (!hwnd) return;

    int requestedWidth = 0;
    int requestedHeight = 0;
    int previousRequestedWidth = 0;
    int previousRequestedHeight = 0;
    if (!GetRecentRequestedWindowClientResizes(requestedWidth, requestedHeight, previousRequestedWidth, previousRequestedHeight)) { return; }

    {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (g_glfwWindowState.hwnd != hwnd || !g_glfwWindowState.window ||
            g_glfwWindowState.ownerThreadId != GetCurrentThreadId() || g_glfwWindowState.initialResizeReplayPosted) return;
        g_glfwWindowState.initialResizeReplayPosted = true;
        g_glfwWindowState.replayPending = true;
        g_glfwWindowState.replayGeneration = g_glfwWindowState.generation;
        g_glfwWindowState.replayHwnd = hwnd;
    }

    if (!PostMessage(hwnd, WM_TOOLSCREEN_INVOKE_GLFW_RESIZE_CALLBACKS, static_cast<WPARAM>(requestedWidth), static_cast<LPARAM>(requestedHeight))) {
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (g_glfwWindowState.hwnd == hwnd) {
            g_glfwWindowState.initialResizeReplayPosted = false;
            g_glfwWindowState.replayPending = false;
        }
        Log("[GLFW] Failed to defer initial resize callback replay. Error=" + std::to_string(GetLastError()));
    }
}

void hkglfwSetCursor(void* window, void* cursor) {
    if (cursor != nullptr && g_gameVersion >= GameVersion(1, 13, 0) && !g_nativeCursorGrabbed.load(std::memory_order_acquire)) {
        const std::string localGameState = GetPublishedGameState();
        const CursorTextures::CursorData* cursorData = CursorTextures::GetSelectedCursor(localGameState, 64);
        if (cursorData && cursorData->hCursor) {
            SetCursor(cursorData->hCursor);
            return;
        }
    }
    if (oglfwSetCursor) { oglfwSetCursor(window, cursor); }
}

static constexpr uint64_t SDL_WINDOW_FULLSCREEN_FLAG = 0x0000000000000001ull;
static constexpr uint64_t SDL_WINDOW_OPENGL_FLAG = 0x0000000000000002ull;
static constexpr uint64_t SDL_WINDOW_BORDERLESS_FLAG = 0x0000000000000010ull;
static constexpr uint64_t SDL_WINDOW_VULKAN_FLAG = 0x0000000010000000ull;
static constexpr const char* SDL_PROP_WINDOW_WIN32_HWND = "SDL.window.win32.hwnd";

static HWND ResolveSdlWindowHwnd(void* window) {
    if (!window || !sdlGetWindowPropertiesProc || !sdlGetPointerPropertyProc) return NULL;
    const SDLPROPERTIESID properties = sdlGetWindowPropertiesProc(window);
    if (!properties) return NULL;
    return static_cast<HWND>(sdlGetPointerPropertyProc(properties, SDL_PROP_WINDOW_WIN32_HWND, nullptr));
}

static bool GetTrackedSdlWindow(void*& window, HWND& hwnd, uint64_t& generation, bool& noApi) {
    std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
    window = g_sdlWindowState.window;
    hwnd = g_sdlWindowState.hwnd;
    generation = g_sdlWindowState.generation;
    noApi = g_sdlWindowState.noApi;
    return window != nullptr && hwnd != NULL && IsWindow(hwnd);
}

static bool IsTrackedSdlNoApiWindow() {
    void* window = nullptr;
    HWND hwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    return GetTrackedSdlWindow(window, hwnd, generation, noApi) && noApi;
}

static bool TrackSdlWindow(void* window, HWND hwnd, bool noApi, DWORD ownerThreadId) {
    if (!window || !hwnd) return false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (g_sdlWindowState.window != window || g_sdlWindowState.hwnd != hwnd) {
            ++g_sdlWindowState.generation;
            changed = true;
        }
        g_sdlWindowState.window = window;
        g_sdlWindowState.hwnd = hwnd;
        g_sdlWindowState.ownerThreadId = ownerThreadId;
        g_sdlWindowState.noApi = noApi;
    }
    g_lastSdlCursorWindow.store(window, std::memory_order_release);
    if (sdlGetWindowRelativeMouseModeProc) {
        g_nativeCursorGrabbed.store(sdlGetWindowRelativeMouseModeProc(window), std::memory_order_release);
    }
    return changed;
}

static void TrackSdlWindowFromHandle(void* window) {
    const HWND hwnd = ResolveSdlWindowHwnd(window);
    DWORD pid = 0;
    const DWORD ownerThreadId = hwnd && IsWindow(hwnd) ? GetWindowThreadProcessId(hwnd, &pid) : 0;
    if (ownerThreadId == 0 || pid != GetCurrentProcessId()) return;

    const uint64_t flags = sdlGetWindowFlagsProc ? sdlGetWindowFlagsProc(window) : 0;
    const bool noApi = (flags & SDL_WINDOW_VULKAN_FLAG) != 0 && (flags & SDL_WINDOW_OPENGL_FLAG) == 0;
    const bool changed = TrackSdlWindow(window, hwnd, noApi, ownerThreadId);
    g_minecraftHwnd.store(hwnd, std::memory_order_release);
    if (changed) {
        LogCategory("init", "[WINDOW] SDL3 created the Minecraft HWND; deferring window-bound initialization until a real render backend frame.");
    }
}

// Minecraft 26.3+ keeps a hidden OpenGL utility window open next to the real one, which stays hidden as well until the
// game has started. When that takes longer than the startup wait, the utility window is the one that was adopted. The
// first frame of a visible window shows which one the game draws in.
static bool ReplaceHiddenSdlHelperWindow(HWND trackedHwnd, HWND swapHwnd) {
    if (!swapHwnd || !IsWindowVisible(swapHwnd) || IsWindowVisible(trackedHwnd) || IsRenderedGameWindow(trackedHwnd)) return false;
    const auto getCurrentWindow = sdlGlGetCurrentWindowProc.load(std::memory_order_acquire);
    void* window = getCurrentWindow ? getCurrentWindow() : nullptr;
    if (!window || ResolveSdlWindowHwnd(window) != swapHwnd) return false;
    Log("[WINDOW] The game draws in another window than the hidden one found at startup; switching to it.");
    // A mod's hidden GLFW window would otherwise stay the preferred one.
    void* glfwWindow = nullptr;
    HWND glfwHwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (GetTrackedGlfwWindow(glfwWindow, glfwHwnd, generation, noApi)) ClearTrackedGlfwWindow(glfwWindow, glfwHwnd);
    TrackSdlWindowFromHandle(window);
    return true;
}

static void TrackCreatedSdlWindow(void* window) {
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (IsRenderedGameWindow(g_sdlWindowState.hwnd)) return;
    }
    TrackSdlWindowFromHandle(window);
}

static void ClearTrackedSdlWindow(void* window, HWND hwnd = NULL) {
    std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
    if (g_sdlWindowState.window != window || (hwnd && g_sdlWindowState.hwnd != hwnd)) return;
    ++g_sdlWindowState.generation;
    g_sdlWindowState.window = nullptr;
    g_sdlWindowState.hwnd = NULL;
    g_sdlWindowState.ownerThreadId = 0;
    g_sdlWindowState.noApi = false;
    g_lastSdlCursorWindow.store(nullptr, std::memory_order_release);
    g_deferredGuiSdlRelativeMouseMode.store(kDeferredGuiSdlRelativeMouseModeNone, std::memory_order_release);
    g_nativeCursorGrabbed.store(false, std::memory_order_release);
}

void ClearCapturedSdlWindow(HWND destroyedHwnd) {
    void* window = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (destroyedHwnd && g_sdlWindowState.hwnd != destroyedHwnd) return;
        window = g_sdlWindowState.window;
    }
    if (window) ClearTrackedSdlWindow(window, destroyedHwnd);
}

void* hkSdlCreateWindow(const char* title, int width, int height, uint64_t flags) {
    void* window = oSdlCreateWindow ? oSdlCreateWindow(title, width, height, flags) : nullptr;
    if (window) TrackCreatedSdlWindow(window);
    return window;
}

void* hkSdlCreateWindowWithProperties(SDLPROPERTIESID properties) {
    void* window = oSdlCreateWindowWithProperties ? oSdlCreateWindowWithProperties(properties) : nullptr;
    if (window) TrackCreatedSdlWindow(window);
    return window;
}

void hkSdlDestroyWindow(void* window) {
    HWND hwnd = NULL;
    {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        if (g_sdlWindowState.window == window) hwnd = g_sdlWindowState.hwnd;
    }
    ClearTrackedSdlWindow(window, hwnd);
    if (oSdlDestroyWindow) oSdlDestroyWindow(window);
    if (hwnd) AdoptRemainingGameWindow();
}

// Minecraft places the mouse in the size it renders at: in its center when it grabs or releases the mouse and, from 26.4 on,
// after every resize too. In a mode larger than the window that point can lie outside the window. SDL keeps it as it is,
// decides at the next click that the mouse left the window, and sends clicks and movement without a window from then on,
// which Minecraft ignores. So SDL gets the matching point of the real window, and the game gets its own point back in the
// events. The last point the game asked for. Only used on the thread that handles the game's window.
static std::optional<std::pair<float, float>> s_sdlGameMousePoint;

static void WarpSdlMouseToGamePoint(void* window, float x, float y) {
    s_sdlGameMousePoint = { x, y };
    float windowX = x;
    float windowY = y;
    int mappedX = static_cast<int>(x);
    int mappedY = static_cast<int>(y);
    const HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    if (hwnd && MapGameClientPointToWindowClient(hwnd, mappedX, mappedY) &&
        (mappedX != static_cast<int>(x) || mappedY != static_cast<int>(y))) {
        windowX = static_cast<float>(mappedX);
        windowY = static_cast<float>(mappedY);
    }

    int width = 0;
    int height = 0;
    if (g_nativeCursorGrabbed.load(std::memory_order_acquire) && sdlGetWindowSizeProc && sdlGetWindowSizeProc(window, &width, &height) &&
        width > 0 && height > 0 &&
        (windowX < 0.0f || windowY < 0.0f || windowX >= static_cast<float>(width) || windowY >= static_cast<float>(height))) {
        windowX = static_cast<float>(width) / 2.0f;
        windowY = static_cast<float>(height) / 2.0f;
    }

    ScopedSdlGameMousePoint gamePoint(x, y);
    oSdlWarpMouseInWindow(window, windowX, windowY);
}

static bool ApplySdlRelativeMouseMode_Impl(SDLSETWINDOWRELATIVEMOUSEMODE next, void* window, bool enabled) {
    if (!next) return false;
    const bool previous = g_nativeCursorGrabbed.load(std::memory_order_acquire);
    // Leaving relative mode puts the cursor at SDL's own mouse position.
    std::optional<ScopedSdlGameMousePoint> gamePoint;
    if (!enabled && previous && s_sdlGameMousePoint && oSdlWarpMouseInWindow) {
        WarpSdlMouseToGamePoint(window, s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
        gamePoint.emplace(s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
    }
    g_nativeCursorGrabbed.store(enabled, std::memory_order_release);
    g_capturingMousePos.store(enabled ? CapturingState::DISABLED : CapturingState::NORMAL, std::memory_order_release);
    const bool result = next(window, enabled);
    gamePoint.reset();
    g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
    if (!result) g_nativeCursorGrabbed.store(previous, std::memory_order_release);
    // The point from before the grab may have been outside the window.
    if (result && enabled && !previous && s_sdlGameMousePoint && oSdlWarpMouseInWindow) {
        WarpSdlMouseToGamePoint(window, s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
    }
    return result;
}

bool hkSdlSetWindowRelativeMouseMode(void* window, bool enabled) {
    if (!oSdlSetWindowRelativeMouseMode) return false;
    g_lastSdlCursorWindow.store(window, std::memory_order_release);

    if (g_showGui.load(std::memory_order_acquire)) {
        g_deferredGuiSdlRelativeMouseMode.store(enabled ? 1 : 0, std::memory_order_release);
        UpdateGuiCursorRestoreState(!enabled);
        g_capturingMousePos.store(CapturingState::NONE, std::memory_order_release);
        return true;
    }

    return ApplySdlRelativeMouseMode_Impl(oSdlSetWindowRelativeMouseMode, window, enabled);
}

void hkSdlWarpMouseInWindow(void* window, float x, float y) {
    if (!oSdlWarpMouseInWindow) return;
    WarpSdlMouseToGamePoint(window, x, y);
}

// Minecraft 26.x asks for the cursor's screen position when a screen opens, and takes its distance from the window's corner
// for a point in the size it renders at. Without this the first click lands there until the mouse moves.
uint32_t hkSdlGetGlobalMouseState(float* x, float* y) {
    if (!oSdlGetGlobalMouseState) return 0;
    const uint32_t buttons = oSdlGetGlobalMouseState(x, y);
    const HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    RECT client{};
    if (!x || !y || g_isShuttingDown.load() || g_nativeCursorGrabbed.load(std::memory_order_acquire) || !hwnd ||
        GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId() || !GetWindowClientRectInScreen(hwnd, client)) {
        return buttons;
    }
    const int windowX = static_cast<int>(*x) - client.left;
    const int windowY = static_cast<int>(*y) - client.top;
    int gameX = windowX;
    int gameY = windowY;
    if (MapWindowClientPointToGameClient(hwnd, gameX, gameY) && (gameX != windowX || gameY != windowY)) {
        *x = static_cast<float>(client.left + gameX);
        *y = static_cast<float>(client.top + gameY);
    }
    return buttons;
}

// Minecraft 26.3 leaves the grabbed mouse where it is when the window changes size, which can be outside a smaller window.
static void KeepGrabbedSdlMouseInWindow(void* window) {
    if (g_nativeCursorGrabbed.load(std::memory_order_acquire) && s_sdlGameMousePoint && oSdlWarpMouseInWindow) {
        WarpSdlMouseToGamePoint(window, s_sdlGameMousePoint->first, s_sdlGameMousePoint->second);
    }
}

bool hkSdlSetWindowFullscreenMode(void* window, const void* mode);
bool hkSdlSetWindowSize(void* window, int width, int height);

// The mouse sensitivity multiplier in effect: a sensitivity hotkey's temporary override, else the current mode's
// override, else the global setting.
static void ResolveMouseSensitivity(float& sensitivityX, float& sensitivityY) {
    sensitivityX = 1.0f;
    sensitivityY = 1.0f;
    {
        std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);
        if (g_tempSensitivityOverride.active) {
            sensitivityX = g_tempSensitivityOverride.sensitivityX;
            sensitivityY = g_tempSensitivityOverride.sensitivityY;
            return;
        }
    }

    const ViewportTransitionSnapshot& transitionSnap =
        g_viewportTransitionSnapshots[g_viewportTransitionSnapshotIndex.load(std::memory_order_acquire)];

    std::string modeId;
    if (transitionSnap.active) {
        modeId = transitionSnap.toModeId;
    } else {
        modeId = GetPublishedCurrentModeId();
    }

    auto inputCfgSnap = GetConfigSnapshot();
    const ModeConfig* mode = inputCfgSnap ? GetModeFromSnapshotOrFallback(*inputCfgSnap, modeId) : nullptr;
    if (mode && mode->sensitivityOverrideEnabled) {
        if (mode->separateXYSensitivity) {
            sensitivityX = mode->modeSensitivityX;
            sensitivityY = mode->modeSensitivityY;
        } else {
            sensitivityX = mode->modeSensitivity;
            sensitivityY = mode->modeSensitivity;
        }
    } else if (inputCfgSnap) {
        sensitivityX = inputCfgSnap->mouseSensitivity;
        sensitivityY = inputCfgSnap->mouseSensitivity;
    }
}

// While the settings GUI is open the game must not see input. For GLFW that
// happens in the window procedure, but SDL3's relative mouse mode reads raw
// input on its own thread and never touches the game window's messages. Drop
// input at the SDL event queue instead, which every SDL input path feeds.
// Releases still pass so keys and buttons held when the GUI opens do not stick.
static bool ShouldBlockSdlEventWhileGuiOpen(uint32_t type) {
    switch (type) {
    case 0x300: // SDL_EVENT_KEY_DOWN
    case 0x302: // SDL_EVENT_TEXT_EDITING
    case 0x303: // SDL_EVENT_TEXT_INPUT
    case 0x307: // SDL_EVENT_TEXT_EDITING_CANDIDATES
    case 0x400: // SDL_EVENT_MOUSE_MOTION
    case 0x401: // SDL_EVENT_MOUSE_BUTTON_DOWN
    case 0x403: // SDL_EVENT_MOUSE_WHEEL
        return true;
    default:
        return false;
    }
}

// SDL3's SDL_MouseMotionEvent: the float deltas Minecraft turns the camera by.
struct SdlMouseMotionEventCompat {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp;
    uint32_t windowID;
    uint32_t which;
    uint32_t state;
    float x;
    float y;
    float xrel;
    float yrel;
};
static_assert(offsetof(SdlMouseMotionEventCompat, xrel) == 36 && offsetof(SdlMouseMotionEventCompat, yrel) == 40,
              "SDL_MouseMotionEvent layout");
static_assert(offsetof(SdlMouseMotionEventCompat, x) == 28 && offsetof(SdlMouseMotionEventCompat, y) == 32,
              "SDL_MouseMotionEvent layout");

// GLFW's disabled cursor reads WM_INPUT through GetRawInputData, which hkGetRawInputData scales. SDL3's relative
// mode reads raw input on its own thread through GetRawInputBuffer, so scale the deltas it queues instead.
// Floats need no remainder carried between events.
static void ApplySensitivityToSdlMotion(void* event) {
    if (!g_nativeCursorGrabbed.load(std::memory_order_acquire)) return;
    float sensitivityX = 1.0f;
    float sensitivityY = 1.0f;
    ResolveMouseSensitivity(sensitivityX, sensitivityY);
    if (sensitivityX == 1.0f && sensitivityY == 1.0f) return;
    auto* motion = static_cast<SdlMouseMotionEventCompat*>(event);
    motion->xrel *= sensitivityX;
    motion->yrel *= sensitivityY;
}

// SDL_MouseMotionEvent and SDL_MouseButtonEvent both keep the cursor position at offsets 28 and 32.
static void ApplyTranslatedSdlMousePoint(void* event) {
    float x = 0.0f;
    float y = 0.0f;
    if (!TryGetSdlTranslatedMousePoint(x, y)) return;
    auto* bytes = static_cast<char*>(event);
    std::memcpy(bytes + offsetof(SdlMouseMotionEventCompat, x), &x, sizeof(x));
    std::memcpy(bytes + offsetof(SdlMouseMotionEventCompat, y), &y, sizeof(y));
}

// Runs on whichever thread queues the event, including SDL's raw input thread.
static bool ToolscreenSdlEventFilter(void* userdata, void* event) {
    if (event && g_showGui.load(std::memory_order_acquire) &&
        ShouldBlockSdlEventWhileGuiOpen(*static_cast<const uint32_t*>(event))) {
        return false;
    }
    if (ShouldHideSdlMouseEventFromGame(event)) return false;
    if (event) {
        const uint32_t type = *static_cast<const uint32_t*>(event);
        // SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP
        if (type == 0x400 || type == 0x401 || type == 0x402) ApplyTranslatedSdlMousePoint(event);
    }
    if (event && *static_cast<const uint32_t*>(event) == 0x400) { // SDL_EVENT_MOUSE_MOTION
        ApplySensitivityToSdlMotion(event);
    }
    return g_previousSdlEventFilter ? g_previousSdlEventFilter(g_previousSdlEventFilterUserdata, event) : true;
}

static void InstallSdlGuiInputFilter(HMODULE sdl) {
    const auto setEventFilter = reinterpret_cast<SDLSETEVENTFILTER>(GetProcAddress(sdl, "SDL_SetEventFilter"));
    const auto getEventFilter = reinterpret_cast<SDLGETEVENTFILTER>(GetProcAddress(sdl, "SDL_GetEventFilter"));
    if (!setEventFilter) {
        Log("[WINDOW] SDL3 has no SDL_SetEventFilter; game input will not be blocked behind the settings GUI.");
        return;
    }
    // Chain any filter the game already installed.
    SDLEVENTFILTER previous = nullptr;
    void* previousUserdata = nullptr;
    if (getEventFilter && getEventFilter(&previous, &previousUserdata) && previous != &ToolscreenSdlEventFilter) {
        g_previousSdlEventFilter = previous;
        g_previousSdlEventFilterUserdata = previousUserdata;
    }
    setEventFilter(&ToolscreenSdlEventFilter, nullptr);
    g_sdlMotionScalingInstalled.store(true, std::memory_order_release);
}

static bool TryInstallSdlHooks(HMODULE sdl) {
    if (!sdl || g_sdlHooksInstalled.load(std::memory_order_acquire)) return g_sdlHooksInstalled.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(g_sdlHookInstallMutex);
    if (g_sdlHooksInstalled.load(std::memory_order_relaxed)) return true;

    sdlGetWindowPropertiesProc = reinterpret_cast<SDLGETWINDOWPROPERTIES>(GetProcAddress(sdl, "SDL_GetWindowProperties"));
    sdlGetPointerPropertyProc = reinterpret_cast<SDLGETPOINTERPROPERTY>(GetProcAddress(sdl, "SDL_GetPointerProperty"));
    sdlGetWindowFlagsProc = reinterpret_cast<SDLGETWINDOWFLAGS>(GetProcAddress(sdl, "SDL_GetWindowFlags"));
    sdlGetWindowRelativeMouseModeProc =
        reinterpret_cast<SDLGETWINDOWRELATIVEMOUSEMODE>(GetProcAddress(sdl, "SDL_GetWindowRelativeMouseMode"));
    sdlGlGetCurrentWindowProc.store(reinterpret_cast<SDLGLGETCURRENTWINDOW>(GetProcAddress(sdl, "SDL_GL_GetCurrentWindow")),
                                    std::memory_order_release);
    sdlPushEventProc = reinterpret_cast<SDLPUSHEVENT>(GetProcAddress(sdl, "SDL_PushEvent"));
    sdlGetWindowIdProc = reinterpret_cast<SDLGETWINDOWID>(GetProcAddress(sdl, "SDL_GetWindowID"));
    sdlGetWindowSizeProc = reinterpret_cast<SDLGETWINDOWSIZE>(GetProcAddress(sdl, "SDL_GetWindowSize"));

    if (!sdlGetWindowPropertiesProc || !sdlGetPointerPropertyProc) {
        LogCategory("init", "[WINDOW] SDL3 loaded without the Win32 window-property API; waiting for a compatible SDL3 module.");
        return false;
    }

    void* createWindow = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_CreateWindow"));
    void* createWindowWithProperties = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_CreateWindowWithProperties"));
    bool createHookInstalled = false;
    if (createWindow) {
        createHookInstalled = CreateHookOrDie(createWindow, &hkSdlCreateWindow, &oSdlCreateWindow, "SDL_CreateWindow");
    }
    if (createWindowWithProperties) {
        createHookInstalled =
            CreateHookOrDie(createWindowWithProperties, &hkSdlCreateWindowWithProperties, &oSdlCreateWindowWithProperties,
                            "SDL_CreateWindowWithProperties") || createHookInstalled;
    }
    if (!createHookInstalled) {
        LogCategory("init", "[WINDOW] SDL3 loaded without a hookable create-window API.");
        return false;
    }

    CreateHookOrDie(GetProcAddress(sdl, "SDL_DestroyWindow"), &hkSdlDestroyWindow, &oSdlDestroyWindow, "SDL_DestroyWindow");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_SetWindowRelativeMouseMode"), &hkSdlSetWindowRelativeMouseMode,
                    &oSdlSetWindowRelativeMouseMode, "SDL_SetWindowRelativeMouseMode");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_WarpMouseInWindow"), &hkSdlWarpMouseInWindow, &oSdlWarpMouseInWindow,
                    "SDL_WarpMouseInWindow");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_GetGlobalMouseState"), &hkSdlGetGlobalMouseState, &oSdlGetGlobalMouseState,
                    "SDL_GetGlobalMouseState");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_SetWindowFullscreenMode"), &hkSdlSetWindowFullscreenMode, &oSdlSetWindowFullscreenMode,
                    "SDL_SetWindowFullscreenMode");
    CreateHookOrDie(GetProcAddress(sdl, "SDL_SetWindowSize"), &hkSdlSetWindowSize, &oSdlSetWindowSize, "SDL_SetWindowSize");

    if (g_minHookEnabled.load(std::memory_order_acquire)) {
        EnableCreatedHooks();
    }
    InstallSdlGuiInputFilter(sdl);
    g_sdlHooksInstalled.store(true, std::memory_order_release);
    LogCategory("init", "[WINDOW] Installed SDL3 window lifecycle and relative-mouse hooks.");
    return true;
}

// Window hooks install only after the game window has existed for a while, so
// glfwCreateWindow/SDL_CreateWindow already ran without us. Rebuild the state
// those hooks would have recorded from the live window instead.
static void AdoptExistingGlfwWindow(HMODULE glfw, HWND hwnd) {
    if (!glfw || !hwnd || !glfwGetWin32WindowProc) return;
    // GLFW's Win32 backend stores its window pointer in this property.
    void* window = GetPropW(hwnd, L"GLFW");
    if (!window || glfwGetWin32WindowProc(window) != hwnd) return;

    using GLFWGETWINDOWATTRIB = int (*)(void* window, int attrib);
    using GLFWGETINPUTMODE = int (*)(void* window, int mode);
    const auto getWindowAttrib = reinterpret_cast<GLFWGETWINDOWATTRIB>(GetProcAddress(glfw, "glfwGetWindowAttrib"));
    const auto getInputMode = reinterpret_cast<GLFWGETINPUTMODE>(GetProcAddress(glfw, "glfwGetInputMode"));

    const bool noApi = getWindowAttrib && getWindowAttrib(window, GLFW_CLIENT_API_HINT) == GLFW_NO_API_VALUE;
    TrackGlfwWindow(window, hwnd, noApi, GetWindowThreadProcessId(hwnd, nullptr));
    {
        // GLFW only exposes a callback through its setter, so swap it out and
        // straight back to read the one Minecraft registered.
        std::lock_guard<std::mutex> lock(g_glfwWindowStateMutex);
        if (oglfwSetWindowSizeCallback) {
            const GLFWWINDOWSIZEFUN callback = oglfwSetWindowSizeCallback(window, nullptr);
            oglfwSetWindowSizeCallback(window, callback);
            g_glfwWindowState.windowSizeCallback = callback;
        }
        if (oglfwSetFramebufferSizeCallback) {
            const GLFWFRAMEBUFFERSIZEFUN callback = oglfwSetFramebufferSizeCallback(window, nullptr);
            oglfwSetFramebufferSizeCallback(window, callback);
            g_glfwWindowState.framebufferSizeCallback = callback;
        }
    }
    g_lastGlfwCursorWindow.store(window, std::memory_order_release);
    if (getInputMode) {
        g_nativeCursorGrabbed.store(getInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED, std::memory_order_release);
    }
    g_minecraftHwnd.store(hwnd, std::memory_order_release);
    LogCategory("init", "[WINDOW] Adopted the existing GLFW window (noApi=" + std::string(noApi ? "true" : "false") + ").");
}

static void AdoptExistingSdlWindow(HMODULE sdl, HWND hwnd) {
    if (!sdl || !hwnd || !sdlGetWindowPropertiesProc || !sdlGetPointerPropertyProc) return;
    using SDLGETWINDOWS = void** (*)(int* count);
    using SDLFREE = void (*)(void* memory);
    const auto getWindows = reinterpret_cast<SDLGETWINDOWS>(GetProcAddress(sdl, "SDL_GetWindows"));
    const auto sdlFree = reinterpret_cast<SDLFREE>(GetProcAddress(sdl, "SDL_free"));
    if (!getWindows) return;

    int count = 0;
    void** windows = getWindows(&count);
    if (!windows) return;
    for (int i = 0; i < count; ++i) {
        if (ResolveSdlWindowHwnd(windows[i]) == hwnd) {
            TrackSdlWindowFromHandle(windows[i]);
            break;
        }
    }
    if (sdlFree) sdlFree(windows);
}

// SDL3 has no WM_SIZE handling: it learns sizes from GetClientRect on
// WM_WINDOWPOSCHANGED, and Minecraft 26.x sets its framebuffer size only from
// SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED. Faking GetClientRect would also change
// SDL_GetWindowSizeInPixels, which Minecraft uses to size the swapchain, and a
// Vulkan swapchain must match the real window. So queue the window events
// directly: the swapchain stays physical while the game renders at the mode size.
static constexpr uint32_t SDL_EVENT_WINDOW_RESIZED_TYPE = 0x206;
static constexpr uint32_t SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED_TYPE = 0x207;

// Layout of SDL3's SDL_WindowEvent inside the 128-byte SDL_Event union.
union SdlWindowEventCompat {
    struct {
        uint32_t type;
        uint32_t reserved;
        uint64_t timestamp;
        uint32_t windowID;
        int32_t data1;
        int32_t data2;
    } window;
    uint8_t padding[128];
};

// Must run on the SDL window's thread (the subclassed window procedure).
// SDL logical units per client pixel of the tracked SDL3 window, or false when hwnd is not that window. Mode sizes
// reach Minecraft scaled by the same ratio (see PushSdlGameWindowResize).
bool GetSdlWindowUnitsPerClientPixel(HWND hwnd, int clientWidth, int clientHeight, float& outX, float& outY) {
    if (!sdlGetWindowSizeProc || clientWidth <= 0 || clientHeight <= 0) return false;
    void* window = nullptr;
    HWND trackedHwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (!GetTrackedSdlWindow(window, trackedHwnd, generation, noApi) || trackedHwnd != hwnd) return false;
    int windowWidth = 0;
    int windowHeight = 0;
    if (!sdlGetWindowSizeProc(window, &windowWidth, &windowHeight) || windowWidth <= 0 || windowHeight <= 0) return false;
    outX = static_cast<float>(windowWidth) / static_cast<float>(clientWidth);
    outY = static_cast<float>(windowHeight) / static_cast<float>(clientHeight);
    return true;
}

// The last size queued for the SDL window. Only used on that window's thread.
struct LastSdlPush {
    uint64_t generation = 0;
    int width = 0, height = 0, clientWidth = 0, clientHeight = 0;
    int logicalWidth = 0, logicalHeight = 0;
};
static LastSdlPush s_lastSdlPush;

// Makes the next PushSdlGameWindowResize queue its size even if it is the same, for when Minecraft may have dropped the last
// one. False if hwnd is not the tracked SDL window.
bool ForgetLastSdlGameWindowResize(HWND hwnd) {
    void* window = nullptr;
    HWND trackedHwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (!GetTrackedSdlWindow(window, trackedHwnd, generation, noApi) || trackedHwnd != hwnd) return false;
    s_lastSdlPush = {};
    return true;
}

bool PushSdlGameWindowResize(HWND hwnd, int width, int height, int clientWidth, int clientHeight) {
    if (!sdlPushEventProc || !sdlGetWindowIdProc || width <= 0 || height <= 0) return false;

    void* window = nullptr;
    HWND trackedHwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (!GetTrackedSdlWindow(window, trackedHwnd, generation, noApi) || trackedHwnd != hwnd) return false;

    // Minecraft's borderless fullscreen window is one pixel wider than the
    // monitor, and Window.onFramebufferResize subtracts that pixel again.
    int padding = 0;
    if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == 0) {
        MONITORINFO monitorInfo{ sizeof(monitorInfo) };
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitorInfo) &&
            clientWidth == monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left + 1 &&
            clientHeight == monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top) {
            padding = 1;
        }
    }

    // SDL_EVENT_WINDOW_RESIZED carries the logical size Minecraft uses to map
    // mouse coordinates; scale the mode size by the window's pixel density.
    int logicalWidth = width;
    int logicalHeight = height;
    int windowWidth = 0;
    int windowHeight = 0;
    if (sdlGetWindowSizeProc && sdlGetWindowSizeProc(window, &windowWidth, &windowHeight) && windowWidth > 0 && windowHeight > 0 &&
        clientWidth > 0 && clientHeight > 0) {
        logicalWidth = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(width) * windowWidth / clientWidth)));
        logicalHeight = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(height) * windowHeight / clientHeight)));
    }

    // Every framebuffer event makes Minecraft reconfigure its surface (a full
    // Vulkan swapchain rebuild), so skip repeats that change nothing.
    if (s_lastSdlPush.generation == generation && s_lastSdlPush.width == width && s_lastSdlPush.height == height &&
        s_lastSdlPush.clientWidth == clientWidth && s_lastSdlPush.clientHeight == clientHeight) {
        return true;
    }

    const uint32_t windowId = sdlGetWindowIdProc(window);
    if (windowId == 0) return false;
    KeepGrabbedSdlMouseInWindow(window);

    SdlWindowEventCompat event{};
    event.window.type = SDL_EVENT_WINDOW_RESIZED_TYPE;
    event.window.windowID = windowId;
    event.window.data1 = logicalWidth;
    event.window.data2 = logicalHeight;
    const bool resizedQueued = sdlPushEventProc(&event);

    event = {};
    event.window.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED_TYPE;
    event.window.windowID = windowId;
    event.window.data1 = width + padding;
    event.window.data2 = height;
    const bool pixelSizeQueued = sdlPushEventProc(&event);

    if (!resizedQueued || !pixelSizeQueued) {
        Log("[WINDOW] Failed to queue SDL resize events for " + std::to_string(width) + "x" + std::to_string(height) + ".");
        return false;
    }
    s_lastSdlPush = { generation, width, height, clientWidth, clientHeight, logicalWidth, logicalHeight };
    return true;
}

// Minecraft remembers the last size it was sent as its windowed size when it goes fullscreen. After
// PushSdlGameWindowResize that is the mode size, so keep the real one beside it. Only used on the SDL window's thread.
struct SdlWindowedSize {
    uint64_t generation = 0;
    int width = 0, height = 0;
    int gameWidth = 0, gameHeight = 0;
    bool borderless = false; // Minecraft went into borderless fullscreen and has not left fullscreen since
};
static SdlWindowedSize s_sdlWindowedSize;
static thread_local bool t_sdlGameSizesWindow = false;

// True while Minecraft 26.x itself sets the size of its window.
bool IsSdlGameSizingWindow() { return t_sdlGameSizesWindow; }

static void RememberSdlWindowedSize(void* window) {
    void* trackedWindow = nullptr;
    HWND hwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (!GetTrackedSdlWindow(trackedWindow, hwnd, generation, noApi) || trackedWindow != window) return;

    // Going from one kind of fullscreen to the other: the size from before the first one still counts.
    if (s_sdlWindowedSize.generation == generation && s_sdlWindowedSize.borderless) return;
    if (!sdlGetWindowFlagsProc || (sdlGetWindowFlagsProc(window) & SDL_WINDOW_FULLSCREEN_FLAG) != 0) return;

    s_sdlWindowedSize = {};
    int width = 0;
    int height = 0;
    if (s_lastSdlPush.generation != generation || !sdlGetWindowSizeProc || !sdlGetWindowSizeProc(window, &width, &height)) return;
    s_sdlWindowedSize = { generation, width, height, s_lastSdlPush.logicalWidth, s_lastSdlPush.logicalHeight };
}

// Minecraft 26.x calls this first when it goes fullscreen, borderless or exclusive, and never when it leaves.
bool hkSdlSetWindowFullscreenMode(void* window, const void* mode) {
    RememberSdlWindowedSize(window);
    return oSdlSetWindowFullscreenMode && oSdlSetWindowFullscreenMode(window, mode);
}

// Minecraft 26.x sizes its window to go borderless fullscreen and to get its windowed size back.
bool hkSdlSetWindowSize(void* window, int width, int height) {
    if (!oSdlSetWindowSize) return false;

    void* trackedWindow = nullptr;
    HWND hwnd = NULL;
    uint64_t generation = 0;
    bool noApi = false;
    if (!GetTrackedSdlWindow(trackedWindow, hwnd, generation, noApi) || trackedWindow != window) {
        return oSdlSetWindowSize(window, width, height);
    }

    if (sdlGetWindowFlagsProc && (sdlGetWindowFlagsProc(window) & SDL_WINDOW_BORDERLESS_FLAG) != 0) {
        s_sdlWindowedSize.generation = generation;
        s_sdlWindowedSize.borderless = true;
    } else {
        const SdlWindowedSize windowed = std::exchange(s_sdlWindowedSize, {});
        const auto cfg = GetConfigSnapshot();
        // Window.allowedWindowMinSize raises the remembered size to at least 320x240.
        if (windowed.generation == generation && windowed.gameWidth > 0 && cfg && cfg->restoreWindowedModeOnFullscreenExit &&
            width == (std::max)(windowed.gameWidth, 320) && height == (std::max)(windowed.gameHeight, 240) &&
            (width != windowed.width || height != windowed.height)) {
            Log("[WINDOW] Restoring the " + std::to_string(windowed.width) + "x" + std::to_string(windowed.height) +
                " window after fullscreen instead of the mode size " + std::to_string(width) + "x" + std::to_string(height) + ".");
            width = windowed.width;
            height = windowed.height;
        }
    }

    t_sdlGameSizesWindow = true;
    const bool result = oSdlSetWindowSize(window, width, height);
    t_sdlGameSizesWindow = false;
    return result;
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
// Where a stand-in for SDL3 last put the mouse, and the point its events gave the game. As in SDL3, nothing keeps the mouse
// inside the window.
std::pair<float, float> g_sdlMouseForTest;
std::pair<float, float> g_sdlMouseEventForTest;
static void RecordSdlMouseEventForTest() {
    g_sdlMouseEventForTest = g_sdlMouseForTest;
    (void)TryGetSdlTranslatedMousePoint(g_sdlMouseEventForTest.first, g_sdlMouseEventForTest.second);
}

// Stands in for SDL3 with hwnd as the game window, which is also its SDL window. NULL goes back to no SDL window.
void SetSdlGameWindowForTest(HWND hwnd, bool (*pushEvent)(void* event)) {
    sdlPushEventProc = hwnd ? pushEvent : nullptr;
    sdlGetWindowIdProc = hwnd ? +[](void*) -> uint32_t { return 1; } : nullptr;
    sdlGetWindowSizeProc = hwnd ? +[](void* window, int* width, int* height) {
        RECT client{};
        if (!GetClientRect(static_cast<HWND>(window), &client)) return false;
        *width = client.right;
        *height = client.bottom;
        return true;
    } : nullptr;
    sdlGetWindowFlagsProc = hwnd ? +[](void* window) -> uint64_t {
        return (GetWindowLongPtrW(static_cast<HWND>(window), GWL_STYLE) & WS_CAPTION) == WS_CAPTION ? 0 : SDL_WINDOW_BORDERLESS_FLAG;
    } : nullptr;
    oSdlWarpMouseInWindow = hwnd ? +[](void*, float x, float y) {
        g_sdlMouseForTest = { x, y };
        RecordSdlMouseEventForTest();
    } : nullptr;
    oSdlGetGlobalMouseState = hwnd ? +[](float* x, float* y) -> uint32_t {
        POINT point{ static_cast<LONG>(g_sdlMouseForTest.first), static_cast<LONG>(g_sdlMouseForTest.second) };
        ClientToScreen(g_minecraftHwnd.load(), &point);
        *x = static_cast<float>(point.x);
        *y = static_cast<float>(point.y);
        return 0;
    } : nullptr;
    oSdlSetWindowRelativeMouseMode = hwnd ? +[](void*, bool enabled) {
        if (!enabled) RecordSdlMouseEventForTest(); // SDL warps the cursor when it lets the mouse go
        return true;
    } : nullptr;
    oSdlSetWindowFullscreenMode = hwnd ? +[](void*, const void*) { return true; } : nullptr;
    oSdlSetWindowSize = hwnd ? +[](void* window, int width, int height) {
        const HWND target = static_cast<HWND>(window);
        RECT rect{ 0, 0, width, height };
        AdjustWindowRectEx(&rect, static_cast<DWORD>(GetWindowLongPtrW(target, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongPtrW(target, GWL_EXSTYLE)));
        return SetWindowPos(target, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    } : nullptr;
    if (hwnd) {
        (void)TrackSdlWindow(hwnd, hwnd, false, GetCurrentThreadId());
    } else {
        std::lock_guard<std::mutex> lock(g_sdlWindowStateMutex);
        g_sdlWindowState = {};
    }
}
#endif

static bool HasWindowClass(HWND hwnd, const wchar_t* expected) {
    wchar_t className[64]{};
    return GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) && wcscmp(className, expected) == 0;
}

// LWJGL 2's Display, used before Minecraft 1.13. It has no GLFW or SDL window to track.
static bool IsLegacyLwjglWindow(HWND hwnd) {
    DWORD pid = 0;
    return hwnd && GetWindowThreadProcessId(hwnd, &pid) != 0 && pid == GetCurrentProcessId() && HasWindowClass(hwnd, L"LWJGL");
}

// Top-level window classes that belong to the game itself: GLFW (LWJGL 3),
// SDL3, and LWJGL 2's Display.
static bool IsGameWindowClass(HWND hwnd) {
    return HasWindowClass(hwnd, L"GLFW30") || HasWindowClass(hwnd, L"SDL_app") || HasWindowClass(hwnd, L"LWJGL");
}

static HWND FindGameWindow() {
    struct Search {
        HWND visible = NULL;
        HWND hidden = NULL;
    } search;
    EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != GetCurrentProcessId() || !IsGameWindowClass(hwnd)) return TRUE;
            auto* result = reinterpret_cast<Search*>(param);
            if (IsWindowVisible(hwnd)) {
                result->visible = hwnd;
                return FALSE;
            }
            if (!result->hidden) result->hidden = hwnd;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.visible ? search.visible : search.hidden;
}

static UINT GetRawInputDataHook_Impl(GETRAWINPUTDATAPROC next, HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize,
                                    UINT cbSizeHeader) {
    if (!next) return static_cast<UINT>(-1);

    UINT result = next(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);

    if (result == static_cast<UINT>(-1) || pData == nullptr || uiCommand != RID_INPUT) { return result; }

    if (g_showGui.load() || g_isShuttingDown.load()) { return result; }

    RAWINPUT* raw = reinterpret_cast<RAWINPUT*>(pData);

    // SDL3 scales its motion events in ToolscreenSdlEventFilter instead. Its raw input thread reads through
    // GetRawInputBuffer, and scaling here as well would apply the sensitivity twice to any WM_INPUT it handles.
    if (g_sdlMotionScalingInstalled.load(std::memory_order_acquire)) { return result; }

    if (raw->header.dwType == RIM_TYPEMOUSE) {
        float sensitivityX = 1.0f;
        float sensitivityY = 1.0f;
        ResolveMouseSensitivity(sensitivityX, sensitivityY);

        if (!(raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            static float xAccum = 0.0f;
            static float yAccum = 0.0f;
            static float lastSensitivityX = 1.0f;
            static float lastSensitivityY = 1.0f;
            static bool hasLastSensitivity = false;

            const bool sensitivityChanged = !hasLastSensitivity || (std::fabs(sensitivityX - lastSensitivityX) > 0.000001f) ||
                                          (std::fabs(sensitivityY - lastSensitivityY) > 0.000001f);
            if (sensitivityChanged) {
                xAccum = 0.0f;
                yAccum = 0.0f;
                lastSensitivityX = sensitivityX;
                lastSensitivityY = sensitivityY;
                hasLastSensitivity = true;
            }

            const LONG rawX = raw->data.mouse.lLastX;
            const LONG rawY = raw->data.mouse.lLastY;

            // Prevent stale remainder from one direction delaying opposite-direction output.
            if (rawX != 0 && xAccum != 0.0f && ((rawX > 0) != (xAccum > 0.0f))) { xAccum = 0.0f; }
            if (rawY != 0 && yAccum != 0.0f && ((rawY > 0) != (yAccum > 0.0f))) { yAccum = 0.0f; }

            if (sensitivityX != 1.0f || sensitivityY != 1.0f) {
                xAccum += rawX * sensitivityX;
                yAccum += rawY * sensitivityY;

                float roundedX = std::round(xAccum);
                float roundedY = std::round(yAccum);

                if (roundedX > static_cast<float>(LONG_MAX)) roundedX = static_cast<float>(LONG_MAX);
                if (roundedX < static_cast<float>(LONG_MIN)) roundedX = static_cast<float>(LONG_MIN);
                if (roundedY > static_cast<float>(LONG_MAX)) roundedY = static_cast<float>(LONG_MAX);
                if (roundedY < static_cast<float>(LONG_MIN)) roundedY = static_cast<float>(LONG_MIN);

                LONG outputX = static_cast<LONG>(roundedX);
                LONG outputY = static_cast<LONG>(roundedY);

                xAccum -= static_cast<float>(outputX);
                yAccum -= static_cast<float>(outputY);

                raw->data.mouse.lLastX = outputX;
                raw->data.mouse.lLastY = outputY;
            } else {
                // No scaling: avoid carrying stale fractional remainder across future overrides.
                xAccum = 0.0f;
                yAccum = 0.0f;
            }
        }
    }

    return result;
}

UINT WINAPI hkGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader) {
    return GetRawInputDataHook_Impl(oGetRawInputData, hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);
}

UINT WINAPI hkGetRawInputData_ThirdParty(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader) {
    GETRAWINPUTDATAPROC next = g_oGetRawInputDataThirdParty ? g_oGetRawInputDataThirdParty : oGetRawInputData;
    return GetRawInputDataHook_Impl(next, hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);
}

void APIENTRY hkglNamedFramebufferTexture(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level) {
    (void)framebuffer;
    (void)level;

    void* caller_address = _ReturnAddress();
    if (IsDynamicMemoryCaller(caller_address)) {
        TrackNamedFramebufferTextureAttachment(attachment, texture);
    }

    if (oglNamedFramebufferTexture) {
        oglNamedFramebufferTexture(framebuffer, attachment, texture, level);
    }
}

static bool ResolvePresentedGameViewportGeometry(int& outModeWidth,
                                                 int& outModeHeight,
                                                 bool& outStretchEnabled,
                                                 int& outStretchX,
                                                 int& outStretchY,
                                                 int& outStretchWidth,
                                                 int& outStretchHeight) {
    const ViewportTransitionGeometry transitionSnap = GetViewportTransitionGeometry();
    bool hideAnimationsInGame = false;
    if (transitionSnap.active) {
        auto hookConfigSnap = GetConfigSnapshot();
        hideAnimationsInGame = hookConfigSnap ? hookConfigSnap->hideAnimationsInGame : g_config.hideAnimationsInGame;
    }
    const bool cutGameViewportTransition = transitionSnap.active && hideAnimationsInGame;
    const CachedModeViewport& cachedMode = g_viewportModeCache[g_viewportModeCacheIndex.load(std::memory_order_acquire)];
    int modeWidth = 0;
    int modeHeight = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchWidth = 0;
    int stretchHeight = 0;

    if (transitionSnap.active && !cutGameViewportTransition) {
        modeWidth = transitionSnap.toNativeWidth;
        modeHeight = transitionSnap.toNativeHeight;
        stretchEnabled = true;
        stretchX = transitionSnap.toX;
        stretchY = transitionSnap.toY;
        stretchWidth = transitionSnap.toWidth;
        stretchHeight = transitionSnap.toHeight;
    } else if (GetLatestViewportForHook(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        // Use live, recalculated dimensions so WM_SIZE-driven relative/expression updates
        // are reflected immediately even before the periodic viewport cache refresh.
    } else if (cachedMode.valid) {
        modeWidth = cachedMode.width;
        modeHeight = cachedMode.height;
        stretchEnabled = cachedMode.stretchEnabled;
        stretchX = cachedMode.stretchX;
        stretchY = cachedMode.stretchY;
        stretchWidth = cachedMode.stretchWidth;
        stretchHeight = cachedMode.stretchHeight;
    } else {
        return false;
    }

    const int screenW = GetCachedWindowWidth();
    const int screenH = GetCachedWindowHeight();
    if (screenW <= 0 || screenH <= 0) { return false; }

    if (transitionSnap.active && !cutGameViewportTransition) {
        if (hideAnimationsInGame) {
            stretchX = transitionSnap.toX;
            stretchY = transitionSnap.toY;
            stretchWidth = transitionSnap.toWidth;
            stretchHeight = transitionSnap.toHeight;
        } else {
            stretchX = transitionSnap.currentX;
            stretchY = transitionSnap.currentY;
            stretchWidth = transitionSnap.currentWidth;
            stretchHeight = transitionSnap.currentHeight;
        }
    } else if (!stretchEnabled) {
        stretchX = GetCenteredAxisOffset(screenW, modeWidth);
        stretchY = GetCenteredAxisOffset(screenH, modeHeight);
        stretchWidth = modeWidth;
        stretchHeight = modeHeight;
    }

    outModeWidth = modeWidth;
    outModeHeight = modeHeight;
    outStretchEnabled = stretchEnabled;
    outStretchX = stretchX;
    outStretchY = stretchY;
    outStretchWidth = stretchWidth;
    outStretchHeight = stretchHeight;

    return true;
}

bool ResolvePresentedGameViewport(ModeViewportInfo& outViewport) {
    int modeWidth = 0;
    int modeHeight = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchWidth = 0;
    int stretchHeight = 0;

    if (!ResolvePresentedGameViewportGeometry(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        return false;
    }

    outViewport.valid = true;
    outViewport.x = 0;
    outViewport.y = 0;
    outViewport.width = modeWidth;
    outViewport.height = modeHeight;
    outViewport.stretchEnabled = stretchEnabled;
    outViewport.stretchX = stretchX;
    outViewport.stretchY = stretchY;
    outViewport.stretchWidth = stretchWidth;
    outViewport.stretchHeight = stretchHeight;
    return true;
}

bool GetLatestGameViewportSize(int& outWidth, int& outHeight) {
    if (g_showGui.load(std::memory_order_acquire)) {
        outWidth = 0;
        outHeight = 0;
        return false;
    }

    int width = 0;
    int height = 0;
    UnpackViewportSize(lastViewportSize.load(std::memory_order_acquire), width, height);
    if (width <= 0 || height <= 0) {
        outWidth = 0;
        outHeight = 0;
        return false;
    }

    outWidth = width;
    outHeight = height;
    return true;
}

void PublishLatestGameViewportSize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    lastViewportSize.store(PackViewportSize(width, height), std::memory_order_release);
}

void InvalidateLatestGameViewportSize() {
    lastViewportSize.store(0, std::memory_order_release);
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetLatestGameViewportSizeForTests(int width, int height) {
    const int safeWidth = (std::max)(0, width);
    const int safeHeight = (std::max)(0, height);
    lastViewportSize.store(PackViewportSize(safeWidth, safeHeight), std::memory_order_release);
}
#endif

bool ResolvePresentedGameBlitRect(int& outDstX0, int& outDstY0, int& outDstX1, int& outDstY1) {
    int modeWidth = 0;
    int modeHeight = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchWidth = 0;
    int stretchHeight = 0;

    if (!ResolvePresentedGameViewportGeometry(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        return false;
    }

    const int screenH = GetCachedWindowHeight();
    if (screenH <= 0) { return false; }

    outDstX0 = stretchX;
    outDstY0 = screenH - stretchY - stretchHeight;
    outDstX1 = stretchX + stretchWidth;
    outDstY1 = screenH - stretchY;
    return true;
}

void APIENTRY hkglBlitFramebuffer(GLint srcX0,
                                  GLint srcY0,
                                  GLint srcX1,
                                  GLint srcY1,
                                  GLint dstX0,
                                  GLint dstY0,
                                  GLint dstX1,
                                  GLint dstY1,
                                  GLbitfield mask,
                                  GLenum filter) {
    if (!oglBlitFramebuffer) {
        return;
    }

    BlitFramebufferHook_Impl(oglBlitFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void APIENTRY hkglBlitFramebuffer_Driver(GLint srcX0,
                                         GLint srcY0,
                                         GLint srcX1,
                                         GLint srcY1,
                                         GLint dstX0,
                                         GLint dstY0,
                                         GLint dstX1,
                                         GLint dstY1,
                                         GLbitfield mask,
                                         GLenum filter) {
    if (!g_oglBlitFramebufferDriver) {
        return;
    }

    BlitFramebufferHook_Impl(g_oglBlitFramebufferDriver, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void APIENTRY hkglBlitFramebuffer_ThirdParty(GLint srcX0,
                                             GLint srcY0,
                                             GLint srcX1,
                                             GLint srcY1,
                                             GLint dstX0,
                                             GLint dstY0,
                                             GLint dstX1,
                                             GLint dstY1,
                                             GLbitfield mask,
                                             GLenum filter) {
    PFNGLBLITFRAMEBUFFERPROC_HOOK next = g_oglBlitFramebufferThirdParty ? g_oglBlitFramebufferThirdParty :
                                         (g_oglBlitFramebufferDriver ? g_oglBlitFramebufferDriver : oglBlitFramebuffer);
    if (!next) {
        return;
    }

    BlitFramebufferHook_Impl(next, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void WINAPI hkglBlitNamedFramebuffer(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                                     GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {
    const bool use26_2Path = IsMinecraft26_2FinalOrNewer(g_gameVersion);
    const bool shouldBypass = use26_2Path ?
        !ShouldRetargetMinecraftBlitFramebuffer(static_cast<GLint>(readFramebuffer), static_cast<GLint>(drawFramebuffer)) :
        drawFramebuffer != 0;
    if (shouldBypass) {
        return oglBlitNamedFramebuffer(readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask,
                                       filter);
    }

    int resolvedDstX0 = 0;
    int resolvedDstY0 = 0;
    int resolvedDstX1 = 0;
    int resolvedDstY1 = 0;
    if (ResolvePresentedGameBlitRect(resolvedDstX0, resolvedDstY0, resolvedDstX1, resolvedDstY1)) {
        ExpandMinecraftPresentSourceRect(readFramebuffer, srcX0, srcY0, srcX1, srcY1);
        return oglBlitNamedFramebuffer(readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, resolvedDstX0, resolvedDstY0,
                                       resolvedDstX1, resolvedDstY1, mask, filter);
    }

    return oglBlitNamedFramebuffer(readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void AttemptAggressiveGlViewportHook() {
    int hooksCreated = 0;

    // We only install ONE additional driver-level hook target at a time.
    if (g_glViewportDriverHookTarget.load(std::memory_order_acquire) != nullptr) {
        return;
    }

    // Strategy 1 (preferred): Hook via wglGetProcAddress (driver-specific implementation)
    if (!g_glViewportHookedViaWGL.load()) {
        typedef PROC(WINAPI * PFN_wglGetProcAddress)(LPCSTR);
        HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
        if (hOpenGL32) {
            PFN_wglGetProcAddress pwglGetProcAddress =
                reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
            if (pwglGetProcAddress) {
                PROC pGlViewportWGL = pwglGetProcAddress("glViewport");
                if (pGlViewportWGL != NULL && reinterpret_cast<void*>(pGlViewportWGL) != reinterpret_cast<void*>(&hkglViewport) &&
                    reinterpret_cast<void*>(pGlViewportWGL) != reinterpret_cast<void*>(&hkglViewport_Driver) &&
                    reinterpret_cast<void*>(pGlViewportWGL) != reinterpret_cast<void*>(oglViewport)) {
                    Log("Attempting glViewport hook via wglGetProcAddress: " + std::to_string(reinterpret_cast<uintptr_t>(pGlViewportWGL)));
                    GLVIEWPORTPROC pViewportFunc = reinterpret_cast<GLVIEWPORTPROC>(pGlViewportWGL);
                    if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pViewportFunc), reinterpret_cast<void*>(&hkglViewport_Driver),
                                               reinterpret_cast<void**>(&g_oglViewportDriver), "glViewport (wglGetProcAddress)")) {
                        g_glViewportHookedViaWGL.store(true);
                        g_glViewportDriverHookTarget.store(reinterpret_cast<void*>(pViewportFunc), std::memory_order_release);
                        hooksCreated++;
                        Log("SUCCESS: glViewport hooked via wglGetProcAddress (driver target)");
                    }
                }
            }
        }
    }

    if (g_glViewportDriverHookTarget.load(std::memory_order_acquire) == nullptr && !g_glViewportHookedViaGLEW.load()) {
        GLVIEWPORTPROC pGlViewportGLEW = glViewport;
        if (pGlViewportGLEW != NULL && reinterpret_cast<void*>(pGlViewportGLEW) != reinterpret_cast<void*>(&hkglViewport) &&
            reinterpret_cast<void*>(pGlViewportGLEW) != reinterpret_cast<void*>(&hkglViewport_Driver) &&
            reinterpret_cast<void*>(pGlViewportGLEW) != reinterpret_cast<void*>(oglViewport)) {
            Log("Attempting glViewport hook via GLEW pointer: " + std::to_string(reinterpret_cast<uintptr_t>(pGlViewportGLEW)));
            if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pGlViewportGLEW), reinterpret_cast<void*>(&hkglViewport_Driver),
                                       reinterpret_cast<void**>(&g_oglViewportDriver), "glViewport (GLEW pointer)")) {
                g_glViewportHookedViaGLEW.store(true);
                g_glViewportDriverHookTarget.store(reinterpret_cast<void*>(pGlViewportGLEW), std::memory_order_release);
                hooksCreated++;
                Log("SUCCESS: glViewport hooked via GLEW pointer (driver target)");
            }
        }
    }

    g_glViewportHookCount.fetch_add(hooksCreated);
    Log("Aggressive glViewport hooking complete. Total additional hooks created: " + std::to_string(hooksCreated));
    Log("Total glViewport hook count: " + std::to_string(g_glViewportHookCount.load()));
}

static void AttemptHookGlBindTextureViaWgl() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) return;

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) return;

    PROC pBindTexWGL = pwglGetProcAddress("glBindTexture");
    if (pBindTexWGL != NULL &&
        reinterpret_cast<void*>(pBindTexWGL) != reinterpret_cast<void*>(&hkglBindTexture) &&
        reinterpret_cast<void*>(pBindTexWGL) != reinterpret_cast<void*>(&hkglBindTexture_Driver) &&
        reinterpret_cast<void*>(pBindTexWGL) != reinterpret_cast<void*>(oglBindTexture)) {
        LogCategory("init", "Attempting glBindTexture hook via wglGetProcAddress: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBindTexWGL)));
        if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pBindTexWGL),
                                              reinterpret_cast<void*>(&hkglBindTexture_Driver),
                                              reinterpret_cast<void**>(&g_oglBindTextureDriver),
                                              "glBindTexture (wglGetProcAddress)")) {
            s_hooked.store(true, std::memory_order_release);
            LogCategory("init", "SUCCESS: glBindTexture hooked via wglGetProcAddress (driver target)");
        }
    }
}

static void AttemptHookGlBindFramebufferViaWgl() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) return;

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) return;

    PROC pBindFramebufferWGL = pwglGetProcAddress("glBindFramebuffer");
    if (pBindFramebufferWGL != NULL &&
        reinterpret_cast<void*>(pBindFramebufferWGL) != reinterpret_cast<void*>(&hkglBindFramebuffer) &&
        reinterpret_cast<void*>(pBindFramebufferWGL) != reinterpret_cast<void*>(&hkglBindFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBindFramebufferWGL) != reinterpret_cast<void*>(oglBindFramebuffer)) {
        LogCategory("init", "Attempting glBindFramebuffer hook via wglGetProcAddress: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBindFramebufferWGL)));
        if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pBindFramebufferWGL),
                                              reinterpret_cast<void*>(&hkglBindFramebuffer_Driver),
                                              reinterpret_cast<void**>(&g_oglBindFramebufferDriver),
                                              "glBindFramebuffer (wglGetProcAddress)")) {
            s_hooked.store(true, std::memory_order_release);
            LogCategory("init", "SUCCESS: glBindFramebuffer hooked via wglGetProcAddress (driver target)");
            return;
        }
    }

    GLBINDFRAMEBUFFERPROC pBindFramebufferGLEW = glBindFramebuffer;
    if (pBindFramebufferGLEW != NULL &&
        reinterpret_cast<void*>(pBindFramebufferGLEW) != reinterpret_cast<void*>(&hkglBindFramebuffer) &&
        reinterpret_cast<void*>(pBindFramebufferGLEW) != reinterpret_cast<void*>(&hkglBindFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBindFramebufferGLEW) != reinterpret_cast<void*>(oglBindFramebuffer)) {
        LogCategory("init", "Attempting glBindFramebuffer hook via GLEW pointer: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBindFramebufferGLEW)));
        if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pBindFramebufferGLEW),
                                              reinterpret_cast<void*>(&hkglBindFramebuffer_Driver),
                                              reinterpret_cast<void**>(&g_oglBindFramebufferDriver),
                                              "glBindFramebuffer (GLEW pointer)")) {
            s_hooked.store(true, std::memory_order_release);
            LogCategory("init", "SUCCESS: glBindFramebuffer hooked via GLEW pointer (driver target)");
        }
    }
}

// Runs from a destructor during exception unwind, so a fault here must not escape (-> terminate).
static void RestoreGLStateNoThrow(const GLState& s) {
    __try {
        RestoreGLState(s);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Called once per frame on the render thread, right before the game presents. Returns the time spent waiting.
std::chrono::duration<double, std::milli> LimitFrameRate(int targetFPS) {
    if (targetFPS > 0 && g_highResTimer) {
        PROFILE_SCOPE_CAT("FPS Limit Sleep", "Timing");

        const double targetFrameTimeUs = 1000000.0 / targetFPS;
        const bool isHighFPS = targetFPS > 500;

        std::lock_guard<std::mutex> lock(g_fpsLimitMutex);

        auto targetTime = g_lastFrameEndTime + std::chrono::microseconds(static_cast<long long>(targetFrameTimeUs));
        auto now = std::chrono::high_resolution_clock::now();

        if (now < targetTime) {
            auto timeToWaitUs = std::chrono::duration_cast<std::chrono::microseconds>(targetTime - now).count();

            if (isHighFPS) {
                if (timeToWaitUs > 1000) {
                    // The due time is in 100 ns units, so this waits a tenth of the time. Keep it: the schedule then runs about
                    // ten waits ahead, which evens out late timer wake-ups and short spikes.
                    LARGE_INTEGER dueTime;
                    dueTime.QuadPart = -static_cast<LONGLONG>(timeToWaitUs);

                    if (SetWaitableTimer(g_highResTimer, &dueTime, 0, NULL, NULL, FALSE)) {
                        WaitForSingleObject(g_highResTimer, 1000);
                    }
                }
            } else {
                if (timeToWaitUs > 10) {
                    LARGE_INTEGER dueTime;
                    dueTime.QuadPart = -static_cast<LONGLONG>(timeToWaitUs * 10LL);

                    if (SetWaitableTimer(g_highResTimer, &dueTime, 0, NULL, NULL, FALSE)) { WaitForSingleObject(g_highResTimer, 1000); }
                }
            }

            g_lastFrameEndTime = targetTime;
            return std::chrono::high_resolution_clock::now() - now;
        } else {
            g_lastFrameEndTime = now;
        }
    }
    return {};
}

static BOOL SwapBuffersHook_Impl(WGLSWAPBUFFERS next, HDC hDc) {
    if (!next) return FALSE;

    // 26.2+ creates a short-lived WGL bootstrap surface before its real Vulkan
    // instance/device. It is not a rendered Minecraft OpenGL frame. Passing it
    // through before even querying the WGL context prevents the legacy backend
    // from latching, initializing GLEW, creating GL objects, or activating the
    // OpenGL OBS redirect in native Vulkan mode. Older OpenGL versions keep the
    // original path byte-for-byte below this gate.
    if ((IsTrackedGlfwNoApiWindow() && !ClearGlfwNoApiIfWindowReportsClientApi()) || IsTrackedSdlNoApiWindow()) {
        static std::atomic<bool> loggedVulkanBootstrapPassThrough{false};
        if (!loggedVulkanBootstrapPassThrough.exchange(
                true, std::memory_order_acq_rel)) {
            LogCategory(
                "init",
                "[VULKAN][NO-GL] Passed through the 26.2+ WGL bootstrap swap "
                "before any WGL context query, GLEW initialization, GL object "
                "creation, or OpenGL OBS redirect.");
        }
        return next(hDc);
    }

    // Merely loading opengl32.dll is not backend detection. A real swap from a
    // live WGL context is the first authoritative OpenGL frame.
    thread_local int s_swapBuffersHookDepth = 0;
    struct SwapBuffersHookDepthScope {
        int& depth;
        explicit SwapBuffersHookDepthScope(int& value) : depth(value) { ++depth; }
        ~SwapBuffersHookDepthScope() { --depth; }
    } depthScope(s_swapBuffersHookDepth);
    if (s_swapBuffersHookDepth > 1) {
        return next(hDc);
    }
    GameTest::OnRenderThreadFrame();

    auto startTime = std::chrono::high_resolution_clock::now();
    _set_se_translator(SEHTranslator);

    const GLuint trackedFramebufferTextureId = g_lastTrackedGameFramebufferTextureId.load(std::memory_order_acquire);
    const GLuint trackedGameTextureId = (trackedFramebufferTextureId != UINT_MAX)
                                            ? trackedFramebufferTextureId
                                            : g_lastTrackedGameTextureBindId.load(std::memory_order_acquire);
    const DWORD currentSwapThreadId = GetCurrentThreadId();
    const DWORD previousSwapThreadId = g_lastSwapBuffersThreadId.exchange(currentSwapThreadId, std::memory_order_acq_rel);
    if (previousSwapThreadId != 0 && previousSwapThreadId != currentSwapThreadId) {
        InvalidateTrackedGameTextureId(false);
    }

    {
        PROFILE_SCOPE_CAT("Calculate Game Texture ID", "SwapBuffers");
        const GLuint cachedGameTextureId = g_cachedGameTextureId.load(std::memory_order_acquire);
        if (trackedGameTextureId != UINT_MAX && cachedGameTextureId != trackedGameTextureId) {
            g_cachedGameTextureId.store(trackedGameTextureId, std::memory_order_release);
        }
    }

    try {
        const HGLRC currentContext = wglGetCurrentContext();
        if (!currentContext) return next(hDc);
        void* trackedWindow = nullptr;
        HWND trackedHwnd = NULL;
        uint64_t trackedGeneration = 0;
        bool trackedNoApi = false;
        bool hasTrackedNativeWindow =
            GetTrackedGlfwWindow(trackedWindow, trackedHwnd, trackedGeneration, trackedNoApi) ||
            GetTrackedSdlWindow(trackedWindow, trackedHwnd, trackedGeneration, trackedNoApi);
        if (!hasTrackedNativeWindow) {
            // Late injection can miss the GLFW or SDL3 create-window hook. A
            // current library-owned OpenGL window is a safe recovery signal;
            // a Vulkan bootstrap WGL context has no such window.
            const auto getCurrent = glfwGetCurrentContextProc.load(std::memory_order_acquire);
            if (getCurrent && (trackedWindow = getCurrent()) && glfwGetWin32WindowProc) {
                trackedHwnd = glfwGetWin32WindowProc(trackedWindow);
                DWORD pid = 0;
                if (trackedHwnd && IsWindow(trackedHwnd) &&
                    GetWindowThreadProcessId(trackedHwnd, &pid) != 0 && pid == GetCurrentProcessId()) {
                    TrackGlfwWindow(trackedWindow, trackedHwnd, false, GetCurrentThreadId());
                    trackedNoApi = false;
                }
            }
            if (!trackedHwnd) {
                const auto getCurrentSdlWindow = sdlGlGetCurrentWindowProc.load(std::memory_order_acquire);
                if (getCurrentSdlWindow && (trackedWindow = getCurrentSdlWindow())) {
                    trackedHwnd = ResolveSdlWindowHwnd(trackedWindow);
                    DWORD pid = 0;
                    if (trackedHwnd && IsWindow(trackedHwnd) &&
                        GetWindowThreadProcessId(trackedHwnd, &pid) != 0 && pid == GetCurrentProcessId()) {
                        TrackSdlWindow(trackedWindow, trackedHwnd, false, GetCurrentThreadId());
                        trackedNoApi = false;
                    }
                }
            }
        }
        const HWND swapHwnd = WindowFromDC(hDc);
        if (hasTrackedNativeWindow && swapHwnd != trackedHwnd && ReplaceHiddenSdlHelperWindow(trackedHwnd, swapHwnd)) {
            GetTrackedSdlWindow(trackedWindow, trackedHwnd, trackedGeneration, trackedNoApi);
        }
        const bool isTrackedWindow = trackedWindow && trackedHwnd && !trackedNoApi && swapHwnd == trackedHwnd;
        const bool isLegacyLwjglWindow = !trackedWindow && IsLegacyLwjglWindow(swapHwnd);
        if (!isTrackedWindow && !isLegacyLwjglWindow) return next(hDc);

        {
            std::lock_guard<std::mutex> openGlLock(g_openGlInitializationMutex);
            if (g_glewLoaded.load(std::memory_order_acquire) && g_openGlRenderContext != currentContext) {
                return next(hDc);
            }
            if (!g_glewLoaded.load(std::memory_order_acquire)) {
                PROFILE_SCOPE_CAT("GLEW Initialization", "SwapBuffers");
                glewExperimental = GL_TRUE;
                if (glewInit() != GLEW_OK) {
                    Log("[RENDER] ERROR: Failed to initialize GLEW.");
                    return next(hDc);
                }
                g_openGlRenderContext = currentContext;
                g_glewLoaded.store(true, std::memory_order_release);
                LogCategory("init", "[RENDER] GLEW Initialized successfully.");
                g_welcomeToastVisible.store(true);
                CursorTextures::LoadCursorTextures();
                AttemptHookGlBlitFramebufferViaWgl();
                StartObsHookThread();
                AttemptAggressiveGlViewportHook();
                AttemptHookGlBindTextureViaWgl();
                AttemptHookGlBindFramebufferViaWgl();
                AttemptHookGlNamedFramebufferTextureViaGlew();
                AttemptHookGlBlitNamedFramebufferViaGlew();
            }
            // Latch only after a GLFW-owned WGL context has initialized
            // successfully. Failed and bootstrap swaps remain uncommitted.
            if (!TryLatchRenderBackend(RenderBackend::OpenGL)) return next(hDc);
        }
        if (g_isShuttingDown.load()) { return next(hDc); }

        // Start logic thread if not already running (handles OBS detection, hotkey resets, etc.)
        if (!g_logicThreadRunning.load() && g_configLoaded.load()) { StartLogicThread(); }

        // A config that failed to load is never marked loaded, so the error screen has to be drawn before the early
        // exit below. The window still needs subclassing so the error screen's buttons receive mouse input.
        if (!g_configLoaded.load() && g_configLoadFailed.load()) {
            HWND errorHwnd = WindowFromDC(hDc);
            if (!errorHwnd) { return next(hDc); }
            g_minecraftHwnd.store(errorHwnd);
            SubclassGameWindow(errorHwnd);
            HandleConfigLoadFailed(hDc, next);
            return next(hDc);
        }

        // Early exit if config hasn't been loaded yet (prevents race conditions during startup)
        if (!g_configLoaded.load()) { return next(hDc); }

        auto frameCfgSnap = GetConfigSnapshot();
        if (!frameCfgSnap) { return next(hDc); }
        const Config& frameCfg = *frameCfgSnap;

        HWND hwnd = WindowFromDC(hDc);
        if (!hwnd) { return next(hDc); }
        if (const auto getCurrent = glfwGetCurrentContextProc.load(std::memory_order_acquire);
            getCurrent && getCurrent()) {
            ReplayPendingGlfwResizeCallbacksOnWindowThread(hwnd);
        }
        HWND previousHwnd = g_minecraftHwnd.load();
        if (hwnd != previousHwnd) {
            g_minecraftHwnd.store(hwnd);
            ApplyConfineCursorToGameWindow();
        }

        SyncVirtualCameraRuntimeState(frameCfg.debug.virtualCameraEnabled);

        // This copy is expensive: it blits the full game texture + inserts fences + flushes.
        {
            const bool needCaptureForMirrors = (g_activeMirrorCaptureCount.load(std::memory_order_acquire) > 0);
            const bool needCaptureForEyeZoom = g_showEyeZoom.load(std::memory_order_relaxed) ||
                                               g_isTransitioningFromEyeZoom.load(std::memory_order_relaxed);
            const bool needCaptureForObsOrVc = g_graphicsHookDetected.load(std::memory_order_acquire) || IsVirtualCameraActive() ||
                                               GameTest::ShouldForceSharedObsFrame();

            const long long pickerRequestMs = g_mirrorColorPickerCaptureRequestMs.load(std::memory_order_acquire);
            bool needCaptureForColorPicker = false;
            if (pickerRequestMs != 0) {
                const long long nowMs =
                    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                needCaptureForColorPicker = (nowMs - pickerRequestMs) < kMirrorColorPickerCaptureRequestTimeoutMs;
            }

            const bool needAsyncCaptureCopy = needCaptureForObsOrVc || needCaptureForColorPicker;
            if (needAsyncCaptureCopy) {
                static auto s_lastMirrorOnlyCaptureSubmit = std::chrono::steady_clock::time_point{};
                static int s_lastMirrorOnlyW = 0;
                static int s_lastMirrorOnlyH = 0;
                bool allowCaptureThisFrame = true;

                GLuint gameTexture = g_cachedGameTextureId.load(std::memory_order_acquire);
                if (gameTexture != UINT_MAX) {
                    ModeViewportInfo viewport = GetCurrentModeViewport();
                    int textureWidth = 0;
                    int textureHeight = 0;
                    const bool hasTextureSize = GetTexture2DLevel0Size(gameTexture, textureWidth, textureHeight);
                    const int captureWidth = hasTextureSize ? textureWidth : (viewport.valid ? viewport.width : 0);
                    const int captureHeight = hasTextureSize ? textureHeight : (viewport.valid ? viewport.height : 0);

                    if (captureWidth > 0 && captureHeight > 0) {

                        int throttleFps = 0;
                        if (!needCaptureForObsOrVc && !needCaptureForEyeZoom) {
                            if (needCaptureForMirrors) {
                                const int maxMirrorFps = g_activeMirrorCaptureMaxFps.load(std::memory_order_acquire);
                                if (maxMirrorFps > 0 && !IsMirrorRealtimeFps(maxMirrorFps)) { throttleFps = maxMirrorFps; }
                            } else if (needCaptureForColorPicker) {
                                throttleFps = kMirrorColorPickerCaptureFps;
                            }
                        }
                        if (throttleFps > 0) {
                            const auto now = std::chrono::steady_clock::now();
                            const double intervalMsD = 1000.0 / static_cast<double>((std::max)(1, throttleFps));
                            const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<double, std::milli>(intervalMsD));

                            const bool dimsChanged = (captureWidth != s_lastMirrorOnlyW) || (captureHeight != s_lastMirrorOnlyH);

                            if (!dimsChanged && s_lastMirrorOnlyCaptureSubmit.time_since_epoch().count() != 0) {
                                if ((now - s_lastMirrorOnlyCaptureSubmit) < interval) {
                                    allowCaptureThisFrame = false;
                                }
                            }

                            if (allowCaptureThisFrame) {
                                s_lastMirrorOnlyCaptureSubmit = now;
                                s_lastMirrorOnlyW = captureWidth;
                                s_lastMirrorOnlyH = captureHeight;
                            }
                        }

                        // SubmitFrameCapture already inserts its own fences and flushes after them;
                        // avoid an extra glFlush here (it can reduce FPS by forcing more driver work per frame).
                        if (allowCaptureThisFrame) {
                            EnsureCaptureTextureInitialized(captureWidth, captureHeight);
                            SubmitFrameCapture(gameTexture, captureWidth, captureHeight);
                        }
                    }
                }
            }
        }

        bool shouldCheckSubclass = (g_gameVersion < GameVersion(1, 13, 0)) || (g_originalWndProc == NULL);

        if (shouldCheckSubclass && hwnd != NULL) {
            PROFILE_SCOPE_CAT("Window Subclassing", "SwapBuffers");
            SubclassGameWindow(hwnd);
        }
        ApplyPendingInitialInputState(hwnd);
        ProcessDeferredConfigSave();

        {
            bool showTextureGrid = frameCfg.debug.showTextureGrid;
            ModeViewportInfo viewport = GetCurrentModeViewport();
            // The grid is drawn with the other ImGui content, where the game's GL state is saved and restored
            g_showTextureGrid.store(showTextureGrid, std::memory_order_relaxed);
            g_textureGridModeWidth.store(viewport.width, std::memory_order_relaxed);
            g_textureGridModeHeight.store(viewport.height, std::memory_order_relaxed);
        }

        const int fullW = GetCachedWindowWidth(), fullH = GetCachedWindowHeight();

        int windowWidth = 0, windowHeight = 0;
        {
            RECT rect;
            if (GetClientRect(hwnd, &rect)) {
                windowWidth = rect.right - rect.left;
                windowHeight = rect.bottom - rect.top;
            }
        }

        constexpr int kFullscreenTolPx = 1;
        const bool hasWindowClientSize = (windowWidth > 0 && windowHeight > 0);
        const bool isWindowedPresentation =
            hasWindowClientSize && (windowWidth < (fullW - kFullscreenTolPx) || windowHeight < (fullH - kFullscreenTolPx));

        if (isWindowedPresentation) {
            bool isPre113 = (g_gameVersion < GameVersion(1, 13, 0));
            if (isPre113) {
                ModeViewportInfo viewport = GetCurrentModeViewport();
                int offsetX = 0;
                int offsetY = 0;
                int contentW = windowWidth;
                int contentH = windowHeight;

                if (viewport.valid && viewport.stretchWidth > 0 && viewport.stretchHeight > 0) {
                    offsetX = viewport.stretchX;
                    offsetY = viewport.stretchY;
                    contentW = viewport.stretchWidth;
                    contentH = viewport.stretchHeight;
                } else {
                    offsetX = GetCenteredAxisOffset(fullW, windowWidth);
                    offsetY = GetCenteredAxisOffset(fullH, windowHeight);
                }

                g_obsPre113Windowed.store(true, std::memory_order_release);
                g_obsPre113OffsetX.store(offsetX, std::memory_order_release);
                g_obsPre113OffsetY.store(offsetY, std::memory_order_release);
                g_obsPre113ContentW.store(contentW, std::memory_order_release);
                g_obsPre113ContentH.store(contentH, std::memory_order_release);
            } else {
                g_obsPre113Windowed.store(false, std::memory_order_release);
            }
        } else {
            g_obsPre113Windowed.store(false, std::memory_order_release);
        }

        const bool shouldUseObsOverride = g_graphicsHookDetected.load(std::memory_order_acquire);
        if (shouldUseObsOverride) {
            AttemptHookGlBlitFramebufferThirdParty();
            StartObsHookThread();
            EnableObsOverride();
        } else {
            ClearObsOverride();
        }


        if (g_configLoadFailed.load()) {
            Log("Configuration load failed");
            HandleConfigLoadFailed(hDc, next);
            return next(hDc);
        }

        // Lock-free read of current mode ID from double-buffer
        std::string desiredModeId = GetPublishedCurrentModeId();

        // Lock-free read of last frame mode ID from double-buffer
        std::string lastFrameModeIdCopy = g_lastFrameModeIdBuffers[g_lastFrameModeIdIndex.load(std::memory_order_acquire)];

        if (IsModeTransitionActive()) {
            g_isTransitioningMode = true;
        } else if (lastFrameModeIdCopy != desiredModeId) {
            PROFILE_SCOPE_CAT("Mode Transition Complete", "SwapBuffers");
            g_isTransitioningMode = true;
            Log("Mode transition detected (no animation): " + lastFrameModeIdCopy + " -> " + desiredModeId);

            int modeWidth = 0, modeHeight = 0;
            bool modeValid = false;
            {
                const ModeConfig* newMode = GetModeFromSnapshotOrFallback(frameCfg, desiredModeId);
                if (newMode) {
                    modeWidth = newMode->width;
                    modeHeight = newMode->height;
                    modeValid = true;
                }
            }
            if (modeValid) { RequestWindowClientResize(hwnd, modeWidth, modeHeight, "swapbuffers:mode_transition_complete"); }
        }

        // Note: Video player update is now done in render_thread

        bool showPerformanceOverlay = frameCfg.debug.showPerformanceOverlay;
        bool showProfiler = frameCfg.debug.showProfiler;

        Profiler::GetInstance().SetEnabled(showProfiler);
        if (showProfiler) { Profiler::GetInstance().MarkAsRenderThread(); }

        // Points into frameCfgSnap, which stays alive (and immutable) for the rest of this hook.
        const ModeConfig* modeToRender = GetModeFromSnapshotOrFallback(frameCfg, desiredModeId);
        if (!modeToRender && g_isTransitioningMode) {
            modeToRender = GetModeFromSnapshotOrFallback(frameCfg, lastFrameModeIdCopy);
        }

        if (!modeToRender) {
            Log("ERROR: Could not find mode to render, aborting frame");
            return next(hDc);
        }

        bool isEyeZoom = modeToRender->id == "EyeZoom";
        bool shouldRenderGui = g_showGui.load();
        if (!shouldRenderGui) { SaveConfigAfterGuiClose(); }

        bool isTransitioningFromEyeZoom = false;
        int eyeZoomAnimatedViewportX = -1;

        if (IsModeTransitionActive()) {
            ModeTransitionState eyeZoomTransitionState = GetModeTransitionState();
            std::string fromModeId = eyeZoomTransitionState.fromModeId;
            const bool slideAnimationsEnabled = eyeZoomTransitionState.gameTransition == GameTransitionType::Bounce;
            auto interpolateTransitionX = [&]() {
                return static_cast<int>(eyeZoomTransitionState.fromX +
                                        (eyeZoomTransitionState.targetX - eyeZoomTransitionState.fromX) *
                                            eyeZoomTransitionState.moveProgress);
            };

            if (slideAnimationsEnabled && !isEyeZoom && fromModeId == "EyeZoom") {
                isTransitioningFromEyeZoom = true;
                eyeZoomAnimatedViewportX = interpolateTransitionX();
            } else if (slideAnimationsEnabled && isEyeZoom && fromModeId != "EyeZoom") {
                eyeZoomAnimatedViewportX = eyeZoomTransitionState.x;
            }
        }

        // Set global GUI state for render thread to pick up
        g_shouldRenderGui.store(shouldRenderGui, std::memory_order_relaxed);
        g_showPerformanceOverlay.store(showPerformanceOverlay, std::memory_order_relaxed);
        g_showProfiler.store(showProfiler, std::memory_order_relaxed);
        bool hideAnimOnScreenEyeZoom = frameCfg.hideAnimationsInGame;
        bool showEyeZoomOnScreen = isEyeZoom || (isTransitioningFromEyeZoom && !hideAnimOnScreenEyeZoom);
        g_showEyeZoom.store(showEyeZoomOnScreen, std::memory_order_relaxed);
        g_eyeZoomFadeOpacity.store(1.0f, std::memory_order_relaxed);
        g_eyeZoomAnimatedViewportX.store(eyeZoomAnimatedViewportX, std::memory_order_relaxed);
        // Release ensures all preceding EyeZoom stores are visible when the reader acquires this value
        g_isTransitioningFromEyeZoom.store(isTransitioningFromEyeZoom, std::memory_order_release);

        if (!g_glInitialized.load(std::memory_order_acquire)) {
            PROFILE_SCOPE_CAT("GPU Resource Init Check", "SwapBuffers");
            Log("[RENDER] Conditions met for GPU resource initialization.");
            InitializeGPUResources();

            if (!g_glInitialized.load(std::memory_order_acquire)) {
                Log("FATAL: GPU resource initialization failed. Aborting custom render for this frame.");
                return next(hDc);
            }
        }

        // Note: Game state reset (wall/title/waiting) is now handled by logic_thread

        GLState s;
        {
            PROFILE_SCOPE_CAT("OpenGL State Backup", "SwapBuffers");
            SaveGLState(&s);
        }
        struct GLStateGuard {
            const GLState* st;
            bool armed;
            ~GLStateGuard() { if (armed) RestoreGLStateNoThrow(*st); }
        } glStateGuard{ &s, true };

        {
            PROFILE_SCOPE_CAT("Texture Cleanup", "SwapBuffers");
            if (g_hasTexturesToDelete.load(std::memory_order_acquire)) {
                std::lock_guard<std::mutex> lock(g_texturesToDeleteMutex);
                if (!g_texturesToDelete.empty()) {
                    glDeleteTextures((GLsizei)g_texturesToDelete.size(), g_texturesToDelete.data());
                    g_texturesToDelete.clear();
                }
                g_hasTexturesToDelete.store(false, std::memory_order_release);
            }
        }

        if (g_pendingImageLoad) {
            PROFILE_SCOPE_CAT("Pending Image Load", "SwapBuffers");
            LoadAllImages();
            g_allImagesLoaded = true;
            g_pendingImageLoad = false;
        }

        {
            PROFILE_SCOPE_CAT("Decoded Image Uploads", "SwapBuffers");
            ProcessPendingDecodedImages();
        }

        int current_gameW = modeToRender->width;
        int current_gameH = modeToRender->height;

        g_obsCaptureReady.store(false);


        bool hideAnimOnScreen = frameCfg.hideAnimationsInGame && IsModeTransitionActive();
        {
            PROFILE_SCOPE_CAT("Normal Mode Handling", "Rendering");
            RenderMode(modeToRender, s, current_gameW, current_gameH, hideAnimOnScreen, false);
        }

        // All ImGui rendering is handled by render thread (via FrameRenderRequest ImGui state fields)

        // Render fake cursor overlay if enabled (MUST be after RestoreGLState)
        {
            bool fakeCursorEnabled = frameCfg.debug.fakeCursor;
            if (fakeCursorEnabled) {
                PROFILE_SCOPE_CAT("Fake Cursor Rendering", "Rendering");
                if (IsCursorVisible()) { RenderFakeCursor(hwnd, windowWidth, windowHeight); }
            }
        }

        // OBS capture sampling and the game's SwapBuffers cadence are not
        // phase-locked.  Throttling this compose pass to an independent wall
        // clock can make OBS sample the same published texture twice, even
        // when both OBS and the game are running normally.  Compose once per
        // OpenGL game frame; the OBS consumer remains free to sample at its
        // own rate.
        const bool shouldRenderObsHookFrame =
            g_graphicsHookDetected.load(std::memory_order_acquire) || GameTest::ShouldForceSharedObsFrame();
        const bool shouldRenderVirtualCameraFrame = IsVirtualCameraActive() && ShouldCaptureVirtualCameraFrame();
        const bool shouldRenderSharedObsFrame = shouldRenderObsHookFrame || shouldRenderVirtualCameraFrame;
        bool sharedObsFrameRendered = false;
        if (shouldRenderSharedObsFrame) {
            PROFILE_SCOPE_CAT("Capture Shared OBS/Virtual Camera Frame", "OBS");
            sharedObsFrameRendered = RenderSameThreadObsFrame(modeToRender, s, current_gameW, current_gameH, false);
        }
        if (shouldRenderVirtualCameraFrame && sharedObsFrameRendered) {
            PROFILE_SCOPE_CAT("Capture Virtual Camera Frame", "VirtualCamera");
            CaptureSameThreadVirtualCameraFrame();
        }

        {
            PROFILE_SCOPE_CAT("OpenGL State Restore", "SwapBuffers");
            RestoreGLState(s);
            glStateGuard.armed = false;
        }

        Profiler::GetInstance().EndFrame();

        // Update last frame mode ID using lock-free double-buffer
        // We're the only writer on this thread, so no lock needed - just atomic swap
        {
            int nextIndex = 1 - g_lastFrameModeIdIndex.load(std::memory_order_relaxed);
            g_lastFrameModeIdBuffers[nextIndex] = desiredModeId;
            g_lastFrameModeIdIndex.store(nextIndex, std::memory_order_release);
            g_lastFrameModeId = desiredModeId; // Keep legacy variable in sync (no lock needed - single writer)
        }

        g_isTransitioningMode = false;

        std::chrono::duration<double, std::milli> waitedMs = LimitFrameRate(frameCfg.fpsLimit);

        if (IsModeTransitionActive()) {
            PROFILE_SCOPE_CAT("Mode Transition Animation", "SwapBuffers");
            UpdateModeTransition();
        }

        if (frameCfg.debug.delayRenderingUntilFinished) {
            const auto finishStartTime = std::chrono::high_resolution_clock::now();
            glFinish();
            waitedMs += std::chrono::high_resolution_clock::now() - finishStartTime;
        }

        SyncLegacyLwjglRequestedResizeOnSwapThread(hwnd);

        auto swapStartTime = std::chrono::high_resolution_clock::now();
        BOOL result = next(hDc);
        ResizePerf::OnFrameEnd();

        auto swapEndTime = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double, std::milli> swapDuration = swapEndTime - swapStartTime;
        g_originalFrameTimeMs = swapDuration.count();

        std::chrono::duration<double, std::milli> fp_ms = swapStartTime - startTime - waitedMs;
        g_lastFrameTimeMs = fp_ms.count();

        // Update last frame mode ID for next frame's viewport calculations (lock-free)
        {
            int nextIndex = 1 - g_lastFrameModeIdIndex.load(std::memory_order_relaxed);
            g_lastFrameModeIdBuffers[nextIndex] = desiredModeId;
            g_lastFrameModeIdIndex.store(nextIndex, std::memory_order_release);
            g_lastFrameModeId = desiredModeId;
        }

        return result;
    } catch (const SE_Exception& e) {
        LogException("hkwglSwapBuffers (SEH)", e.getCode(), e.getInfo());
        return next(hDc);
    } catch (const std::exception& e) {
        LogException("hkwglSwapBuffers", e);
        return next(hDc);
    } catch (...) {
        Log("FATAL UNKNOWN EXCEPTION in hkwglSwapBuffers!");
        return next(hDc);
    }
}

BOOL WINAPI hkwglSwapBuffers(HDC hDc) { return SwapBuffersHook_Impl(owglSwapBuffers, hDc); }

BOOL WINAPI hkwglSwapBuffers_ThirdParty(HDC hDc) {
    void* installedHookTarget = g_wglSwapBuffersThirdPartyHookTarget.load(std::memory_order_acquire);
    if (installedHookTarget == reinterpret_cast<void*>(&hkwglSwapBuffers)) {
        const WGLSWAPBUFFERS thirdParty = g_owglSwapBuffersThirdParty.load(std::memory_order_acquire);
        WGLSWAPBUFFERS next = (thirdParty && thirdParty != reinterpret_cast<WGLSWAPBUFFERS>(&hkwglSwapBuffers_ThirdParty))
                                  ? thirdParty
                                  : owglSwapBuffers;
        return next ? next(hDc) : FALSE;
    }

    void* caller_address = _ReturnAddress();
    if (IsDisallowedThirdPartySwapCaller(caller_address)) {
        const WGLSWAPBUFFERS thirdParty = g_owglSwapBuffersThirdParty.load(std::memory_order_acquire);
        WGLSWAPBUFFERS next = (thirdParty && thirdParty != reinterpret_cast<WGLSWAPBUFFERS>(&hkwglSwapBuffers_ThirdParty))
                                  ? thirdParty
                                  : owglSwapBuffers;
        return next ? next(hDc) : FALSE;
    }

    WGLSWAPBUFFERS next = g_owglSwapBuffersThirdParty.load(std::memory_order_acquire);
    if (!next) next = owglSwapBuffers;
    return SwapBuffersHook_Impl(next, hDc);
}

using LOADLIBRARYAPROC = HMODULE(WINAPI*)(LPCSTR);
using LOADLIBRARYWPROC = HMODULE(WINAPI*)(LPCWSTR);
using LOADLIBRARYEXAPROC = HMODULE(WINAPI*)(LPCSTR, HANDLE, DWORD);
using LOADLIBRARYEXWPROC = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
using GETPROCADDRESSPROC = FARPROC(WINAPI*)(HMODULE, LPCSTR);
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

// Runs one part of the startup. An exception that leaves DllMain or a thread ends the game.
template <typename Step> static void RunStartupStep(const char* name, Step&& step) {
    const auto report = [name](const char* reason) {
        const std::string message = std::string("[STARTUP] ERROR: ") + name + " failed: " + SanitizePathForDisplay(std::string(reason));
        Log(message);
        FlushLogsBestEffort(500);
        if (!logFile.is_open()) { OutputDebugStringA(("Toolscreen: " + message + "\n").c_str()); }
    };
    try {
        step();
    } catch (const std::exception& e) {
        try { report(e.what()); } catch (...) {}
    } catch (...) {
        try { report("unknown error"); } catch (...) {}
    }
}

static void LoadConfigAndTexts() {
    RunStartupStep("Loading the config", [] { LoadConfig(); });
    RunStartupStep("Loading the texts", [] {
        LoadLangs();
        LogCategory("init", "Languages list loaded.");

        if (LoadTranslationOrEnglish(g_config.lang)) {
            LogCategory("init", "Loaded translations for language: " + g_config.lang);
        }
    });
}

static void StartConfigThreads() {
    RunStartupStep("Starting the overlay threads", [] {
        if (g_config.ninjabrainOverlay.enabled) {
            StartNinjabrainClient();
        }

        StartWindowCaptureThread();
        StartBrowserOverlayThread();
    });
}

// Set by DllMain when another program kept the config from being read. The game cannot load a DLL or start a thread
// while DllMain waits, so the hook thread loads the config instead. No game-window hook, and so nothing that uses the
// config, exists before that. g_configLoadFailed is set meanwhile, which keeps the defaults from being saved.
static std::string g_heldConfigFile;

static bool HoldConfigLoadIfNeeded() {
    constexpr ULONGLONG kMaxWaitMs = 100;
    const ULONGLONG start = GetTickCount64();
    RunStartupStep("Checking the config files", [] { g_heldConfigFile = FindHeldConfigFile(); });
    while (!g_heldConfigFile.empty() && GetTickCount64() - start < kMaxWaitMs) {
        Sleep(5);
        RunStartupStep("Checking the config files", [] { g_heldConfigFile = FindHeldConfigFile(); });
    }
    if (g_heldConfigFile.empty()) return false;
    Log("[STARTUP] Another program is using " + g_heldConfigFile + ", or it cannot be read. The config loads once it can be read.");
    g_configLoadFailed = true;
    return true;
}

// The last attempt, right before the hooks are installed, waits as long as LoadConfig does and then shows its error.
static void LoadHeldConfig(bool lastAttempt) {
    if (g_heldConfigFile.empty() || (!lastAttempt && !FindHeldConfigFile().empty())) return;
    g_heldConfigFile.clear();
    g_configLoadFailed = false;
    LoadConfigAndTexts();
    StartConfigThreads();
}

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
        LoadHeldConfig(false);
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
    LoadHeldConfig(true);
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

static bool g_inertInThisProcess = false;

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

static void OpenLatestLog() {
    g_toolscreenPath = GetToolscreenPath();
    if (!g_toolscreenPath.empty()) {
        std::wstring logsDir = g_toolscreenPath + L"\\logs";
        std::wstring latestLogPath = logsDir + L"\\latest.log";

        if (GetFileAttributesW(latestLogPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            HANDLE hFile =
                CreateFileW(latestLogPath.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hFile != INVALID_HANDLE_VALUE) {
                FILETIME lastWriteTime;
                if (GetFileTime(hFile, NULL, NULL, &lastWriteTime)) {
                    FILETIME localFileTime;
                    FileTimeToLocalFileTime(&lastWriteTime, &localFileTime);
                    SYSTEMTIME st;
                    FileTimeToSystemTime(&localFileTime, &st);

                    WCHAR timestamp[32];
                    swprintf_s(timestamp, L"%04d%02d%02d_%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

                    std::wstring archivedLogPath = logsDir + L"\\" + timestamp + L".log";

                    CloseHandle(hFile);

                    if (GetFileAttributesW(archivedLogPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        for (int counter = 1; counter < 100; counter++) {
                            std::wstring altPath = logsDir + L"\\" + timestamp + L"_" + std::to_wstring(counter) + L".log";
                            if (GetFileAttributesW(altPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                                archivedLogPath = altPath;
                                break;
                            }
                        }
                    }

                    if (!MoveFileW(latestLogPath.c_str(), archivedLogPath.c_str())) {
                        Log("WARNING: Could not rename old log to " + WideToUtf8(archivedLogPath) +
                            ", error code: " + std::to_string(GetLastError()));
                    } else {
                        // The managed log worker owns compression lifetime;
                        // do not leave detached code running across DLL unload.
                        QueueArchivedLogCompression(archivedLogPath);
                    }
                } else {
                    CloseHandle(hFile);
                }
            }
        }

        if (AcquireLatestLogSession(logsDir, g_logSession)) {
            {
                std::lock_guard<std::mutex> lock(g_logFileMutex);
                logFile.open(std::filesystem::path(g_logSession.logFilePath), std::ios_base::out | std::ios_base::trunc);
                if (logFile.is_open()) {
                    logFile << BuildLogSessionHeader(g_logSession);
                    logFile.flush();
                }
            }

            if (logFile.is_open()) {
                StartLogThread();
            } else {
                ReleaseLatestLogSession(g_logSession);
            }
        }

        g_modeFilePath = g_toolscreenPath + L"\\mode.txt";
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) try {
    if (g_inertInThisProcess) return TRUE;
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(NULL, exePath, MAX_PATH);
        g_inertInThisProcess = ShouldStayInertInProcess(GetEnvironmentVariableWide(VulkanHooks::kLayerHostPidVariable), GetCurrentProcessId(),
                                                        std::filesystem::path(exePath).filename().wstring(), GetModuleHandleW(L"jvm.dll") != NULL);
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

        InstallGlobalExceptionHandlers();

        LogCategory("init", "========================================");
        LogCategory("init", "=== Toolscreen INITIALIZATION START ===");
        LogCategory("init", "========================================");
        PrintVersionToStdout();

        // Create high-resolution waitable timer for FPS limiting (Windows 10 1803+)
        g_highResTimer = CreateWaitableTimerExW(NULL,
                                                NULL,
                                                CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                TIMER_ALL_ACCESS
        );
        if (g_highResTimer) {
            LogCategory("init", "High-resolution waitable timer created successfully for FPS limiting.");
        } else {
            Log("Warning: Failed to create high-resolution waitable timer. FPS limiting may be less precise.");
        }

        RunStartupStep("Opening the log", [] { OpenLatestLog(); });
        if (!logFile.is_open()) { OutputDebugStringA("Toolscreen: Could not open a log file in the toolscreen folder.\n"); }
        LogCategory("init", "--- DLL instance attached ---");
        LogVersionInfo();
        if (g_toolscreenPath.empty()) { Log("FATAL: Could not get toolscreen directory."); }
        
        RunStartupStep("Detecting the game version", [] { g_gameVersion = GetGameVersionFromCommandLine(); });
        // Layer activation is capability-based: it is inert for OpenGL-only
        // clients and works when a launcher omits a Minecraft version flag.
        RunStartupStep("Enabling the Vulkan layer", [hModule] {
            // On failure its newest line says why.
            if (!VulkanHooks::EnableProcessLocalObsRedirectLayer(hModule)) { LogLastHeldInitLine(); }
        });
        GameVersion minVersion(1, 16, 1);
        GameVersion maxVersion(1, 18, 2);

        if (g_gameVersion.valid) {
            bool inRange = IsVersionInRange(g_gameVersion, minVersion, maxVersion);

            std::ostringstream oss;
            oss << "Game version " << g_gameVersion.major << "." << g_gameVersion.minor << "." << g_gameVersion.patch;
            if (inRange) {
                oss << " is in supported range [1.16.1 - 1.18.2].";
            } else {
                oss << " is outside supported range [1.16.1 - 1.18.2].";
            }
            LogCategory("init", oss.str());
        } else {
            LogCategory("init", "No game version detected from command line.");
        }

        const bool configHeld = HoldConfigLoadIfNeeded();
        if (!configHeld) { LoadConfigAndTexts(); }

        WCHAR dir[MAX_PATH];
        if (GetCurrentDirectoryW(MAX_PATH, dir) > 0) {
            g_stateFilePath = std::wstring(dir) + L"\\hermes\\state.json";
            g_hermesAliveFilePath = std::wstring(dir) + L"\\hermes\\alive";
            g_stateOutputFilePath = std::wstring(dir) + L"\\wpstateout.txt";
            LogCategory("init", "Hermes state path: " + WideToUtf8(g_stateFilePath) +
                                    "; State Output path: " + WideToUtf8(g_stateOutputFilePath));

            auto fileExists = [](const std::wstring& path) {
                DWORD attrs = GetFileAttributesW(path.c_str());
                return (attrs != INVALID_FILE_ATTRIBUTES) && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
            };
            const bool hermesPresent = fileExists(g_stateFilePath);
            const bool stateOutputPresent = fileExists(g_stateOutputFilePath);
            g_isStateOutputAvailable.store(hermesPresent || stateOutputPresent, std::memory_order_release);
            if (!hermesPresent && !stateOutputPresent) {
                LogCategory("init",
                            "WARNING: neither hermes/state.json nor wpstateout.txt found. Game-state hotkey restrictions "
                            "will not apply until Hermes (recommended) or State Output is installed.");
            }
        } else {
            Log("FATAL: Could not get current directory for state file path.");
        }

        // Use std::thread instead of CreateThread to ensure proper CRT per-thread
        // initialization (locale facets, errno, etc.). CreateThread skips CRT init which
        RunStartupStep("Starting the monitor threads", [] {
            g_monitorThread = std::thread([]() { FileMonitorThread(nullptr); });
            g_imageMonitorThread = std::thread([]() {
                // Opens every installed font, so it must not hold up DllMain.
                RunStartupStep("Loading the system fonts", [] { LoadSystemFontAssets(); });
                ImageMonitorThread(nullptr);
            });
        });
        if (!configHeld) { StartConfigThreads(); }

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

        // Waits for the game window, installs the remaining hooks, then
        // periodically detects third-party detours (prolog or IAT) and chains behind them.
        g_stopHookCompat.store(false, std::memory_order_release);
        g_hookCompatThread = std::thread([]() {
            _set_se_translator(SEHTranslator);
            RunStartupStep("The hook thread", [] { HookThreadMain(); });
        });

        RunStartupStep("Reading the input settings", [] {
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

        g_isShuttingDown = true;
        Log("DLL Detached. Performing minimal cleanup...");
        GameTest::Shutdown();

        if (g_highResTimer) {
            CloseHandle(g_highResTimer);
            g_highResTimer = NULL;
        }

        // ONLY save config and stop our own threads
        // Do NOT touch hooks, GPU resources, or game state

        // Restore original Windows mouse speed before exiting
        RestoreWindowsMouseSpeed();

        RestoreKeyRepeatSettings();

        // lpReserved is non-NULL when the process is exiting (not a FreeLibrary). By then Windows has terminated
        // every other thread, possibly while one held a lock, so only do what still matters: restore the system
        // settings above, save the config and flush the log without waiting on locks a dead thread may own.
        const bool processExiting = lpReserved != nullptr;
        SaveConfigImmediate(processExiting);
        Log("Config saved.");

        if (processExiting) {
            Log("DLL cleanup complete (process exit).");
            FlushLogsBestEffort(500);
            ReleaseLatestLogSession(g_logSession);
            GameTest::RecordDetachComplete();
            return TRUE;
        }

        LwjglThreadGuard::Stop();

        // Stop monitoring threads
        g_stopMonitoring = true;
        if (g_monitorThread.joinable()) { g_monitorThread.join(); }

        g_stopImageMonitoring = true;
        if (g_imageMonitorThread.joinable()) { g_imageMonitorThread.join(); }

        // Stop hook compatibility monitor thread
        g_stopHookCompat.store(true, std::memory_order_release);
        if (g_hookCompatThread.joinable()) { g_hookCompatThread.join(); }
        StopNinjabrainClient();
        StopSupportersFetch();

        // Stop background threads
        StopBrowserOverlayThread();
        StopWindowCaptureThread();
        StopLowLevelKeyboardHookThread();
        VulkanHooks::Shutdown();

        Log("Background threads stopped.");

        // Clean up CPU-allocated memory that won't be freed by Windows
        {
            std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
            for (auto& decodedImg : g_decodedImagesQueue) {
                if (decodedImg.data) { stbi_image_free(decodedImg.data); }
            }
            g_decodedImagesQueue.clear();
        }

        // DO NOT:
        // - Delete GPU resources (Windows/driver handles this)

        Log("DLL cleanup complete (minimal cleanup strategy).");

        // Stop async logging thread and flush all pending logs
        StopLogThread();
        FlushLogs();

        {
            std::lock_guard<std::mutex> lock(g_logFileMutex);
            if (logFile.is_open()) {
                logFile.flush();
                logFile.close();
            }
        }

        ReleaseLatestLogSession(g_logSession);
        if (g_activeCopyMarker) {
            CloseHandle(g_activeCopyMarker);
            g_activeCopyMarker = NULL;
        }
    }
    return TRUE;
} catch (...) {
    // An exception that leaves DllMain ends the game. FALSE would unload the DLL under its running threads.
    RunStartupStep(ul_reason_for_call == DLL_PROCESS_ATTACH ? "Starting Toolscreen" : "Stopping Toolscreen", [] { throw; });
    return TRUE;
}
