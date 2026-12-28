#include "runtime/app_state.h"

#include "common/atomic_shared_ptr.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "input/hotkey_match.h"
#include "render/render.h"

#include <climits>
#include <fstream>

Config g_config;
Config g_sharedConfig;
std::atomic<bool> g_configIsDirty{ false };

std::atomic<uint64_t> g_configSnapshotVersion{ 0 };

// CONFIG SNAPSHOT (RCU) - Lock-free immutable config for reader threads
// The mutable g_config is only touched by the GUI/main thread.
// Reader threads call GetConfigSnapshot() for a safe, lock-free snapshot.
static AtomicSharedPtr<const Config> g_configSnapshot;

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
std::atomic<int> g_deferredGuiSdlRelativeMouseMode{ kDeferredGuiSdlRelativeMouseModeNone };
std::atomic<void*> g_lastSdlCursorWindow{ nullptr };
// Lock-free GUI toggle debounce timestamp
std::atomic<int64_t> g_lastGuiToggleTimeMs{ 0 };

std::atomic<CapturingState> g_capturingMousePos{ CapturingState::NONE };

std::unordered_set<KeyCode> g_hotkeyMainKeys;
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
GameVersion g_gameVersion;

std::atomic<bool> g_glewLoaded{ false };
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

std::string g_lastFrameModeId = "";
// Lock-free last frame mode ID for viewport hook
std::string g_lastFrameModeIdBuffers[2] = { "", "" };
std::atomic<int> g_lastFrameModeIdIndex{ 0 };
std::string g_gameStateBuffers[2] = { "title", "title" };
std::atomic<int> g_currentGameStateIndex{ 0 };

std::atomic<bool> g_gameWindowActive{ false };

// Thread objects and what their threads use are never destroyed. When the process exits, Windows has already ended the
// threads, and destroying a std::thread that was not joined calls abort().
std::thread& g_monitorThread = *new std::thread;
std::thread& g_imageMonitorThread = *new std::thread;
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
std::atomic<unsigned long> g_lastSwapBuffersThreadId{ 0 };

std::atomic<bool> g_graphicsHookDetected{ false };

std::atomic<bool> g_obsCaptureReady{ false };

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

// REQUIRES: g_configMutex and g_hotkeyMainKeysMutex must already be held by caller
void RebuildHotkeyMainKeys_Internal() {
    g_hotkeyMainKeys.clear();

    auto isModifier = [](KeyCode key) {
        return key == Key::Control || key == Key::LeftControl || key == Key::RightControl || key == Key::Shift || key == Key::LeftShift ||
               key == Key::RightShift || key == Key::Alt || key == Key::LeftAlt || key == Key::RightAlt;
    };

    auto addMainKey = [&](const std::vector<KeyCode>& keys) {
        if (keys.empty()) return;
        KeyCode mainKey = keys.back();
        g_hotkeyMainKeys.insert(mainKey);

        // For modifier keys, also add the generic version since Windows sends
        if (mainKey == Key::LeftControl || mainKey == Key::RightControl) {
            g_hotkeyMainKeys.insert(Key::Control);
        } else if (mainKey == Key::Control) {
            g_hotkeyMainKeys.insert(Key::LeftControl);
            g_hotkeyMainKeys.insert(Key::RightControl);
        } else if (mainKey == Key::LeftShift || mainKey == Key::RightShift) {
            g_hotkeyMainKeys.insert(Key::Shift);
        } else if (mainKey == Key::Shift) {
            g_hotkeyMainKeys.insert(Key::LeftShift);
            g_hotkeyMainKeys.insert(Key::RightShift);
        } else if (mainKey == Key::LeftAlt || mainKey == Key::RightAlt) {
            g_hotkeyMainKeys.insert(Key::Alt);
        } else if (mainKey == Key::Alt) {
            g_hotkeyMainKeys.insert(Key::LeftAlt);
            g_hotkeyMainKeys.insert(Key::RightAlt);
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

    g_hotkeyMainKeys.insert(Key::Escape);

    if (g_config.keyRebinds.enabled) {
        for (const auto& rebind : g_config.keyRebinds.rebinds) {
            if (rebind.enabled && rebind.fromKey != 0) {
                g_hotkeyMainKeys.insert(rebind.fromKey);

                // Windows may deliver VK_SHIFT in wParam (and vice-versa).
                if (rebind.fromKey == Key::LeftControl || rebind.fromKey == Key::RightControl) {
                    g_hotkeyMainKeys.insert(Key::Control);
                } else if (rebind.fromKey == Key::Control) {
                    g_hotkeyMainKeys.insert(Key::LeftControl);
                    g_hotkeyMainKeys.insert(Key::RightControl);
                } else if (rebind.fromKey == Key::LeftShift || rebind.fromKey == Key::RightShift) {
                    g_hotkeyMainKeys.insert(Key::Shift);
                } else if (rebind.fromKey == Key::Shift) {
                    g_hotkeyMainKeys.insert(Key::LeftShift);
                    g_hotkeyMainKeys.insert(Key::RightShift);
                } else if (rebind.fromKey == Key::LeftAlt || rebind.fromKey == Key::RightAlt) {
                    g_hotkeyMainKeys.insert(Key::Alt);
                } else if (rebind.fromKey == Key::Alt) {
                    g_hotkeyMainKeys.insert(Key::LeftAlt);
                    g_hotkeyMainKeys.insert(Key::RightAlt);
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

// Both GLFW's disabled cursor mode and SDL3's relative mouse mode represent
// Minecraft owning the cursor. Keep the Win32 input path backend-neutral.
std::atomic<bool> g_nativeCursorGrabbed{ false };

void UpdateGuiCursorRestoreState(bool cursorVisibleAfterClose) {
    if (!g_showGui.load(std::memory_order_acquire)) { return; }

    g_wasCursorVisible.store(cursorVisibleAfterClose, std::memory_order_release);
}
