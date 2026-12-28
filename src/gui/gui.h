#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/video_media.h"
#include "config/config_types.h"
#include "features/ninjabrain_data.h"
#include "imgui.h"
#include "platform/key_codes.h"
#include "platform/platform_types.h"
#include "version.h"

typedef unsigned int GLuint;

struct DecodedImageData {
    enum Type { Background, UserImage };
    Type type = UserImage;
    std::string id;
    std::string path; // the configured path, empty for a bundled image
    int width = 0, height = 0, channels = 0;
    unsigned char* data = nullptr;

    bool isAnimated = false;
    bool isVideo = false;
    int frameCount = 0;
    int frameHeight = 0;
    std::vector<int> frameDelays;
    uint64_t request = 0; // Set by LoadImageAsync.
};

void ParseColorString(const std::string& input, Color& outColor);
KeyCode StringToVk(const std::string& keyStr);
std::string VkToString(KeyCode vk);
ImGuiKey VkToImGuiKey(int vk);
void WriteCurrentModeToFile(const std::string& modeId);
void LoadImageAsync(DecodedImageData::Type type, std::string id, std::string path, const std::wstring& toolscreenPath);
std::string WideToUtf8(const std::wstring& wide_string);
void HandleImGuiContextReset();
void InitializeImGuiContext(platform::WindowHandle window);
void SyncImGuiMouseCursorOwnership();
std::recursive_mutex& GetImGuiContextMutex();
void StartSupportersFetch();
void StopSupportersFetch();
bool IsHotkeyBindingActive();
bool IsRebindBindingActive();
// Narrower: true only while a rebind waits for the key the user presses next, not while its windows are merely open.
bool IsRebindCaptureActive();
bool IsMirrorColorPickerPopupActive();
void ResetTransientBindingUiState();
void MarkRebindBindingActive();
void MarkRebindCaptureActive();
void MarkHotkeyBindingActive();
void MarkMirrorColorPickerPopupActive();
std::vector<KeyCode> ParseHotkeyString(const std::string& hotkeyStr);
// For the "press a key" popups of the settings. Input thread, only while IsHotkeyBindingActive() or IsRebindBindingActive().
void RecordBindingInput(KeyCode vk, ScanCode scanCode, bool isMouseButton);
// nativeParam is for the log only: the LPARAM on Windows.
void RecordBindingInput(KeyCode vk, ScanCode scanCode, bool isMouseButton, long long nativeParam);
struct BindingInputEvent {
    KeyCode vk = 0;
    ScanCode scanCode = 0;
    bool isMouseButton = false;
};
// Every event after lastSeenSequence, oldest first. ConsumeBindingInputEventSince returns only the newest one.
std::vector<BindingInputEvent> TakeBindingInputEventsSince(uint64_t& lastSeenSequence);
uint64_t GetLatestBindingInputSequence();
bool ConsumeBindingInputEventSince(uint64_t& lastSeenSequence, KeyCode& outVk, ScanCode& outScanCode, bool& outIsMouseButton,
                                   long long* outNativeParam = nullptr);
void RequestDynamicGuiFontRefresh(bool forceRefresh = false);
void ApplyDynamicGuiFontRefresh();
void RequestKeyboardLayoutFontRefresh(const ImVec2& windowSize, float keyHeight, float keyboardScale, bool forceRefresh = false);
void ApplyPendingKeyboardLayoutFontRefresh();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
struct GuiTestInteractionRect {
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
};

struct GuiTestKeyboardLayoutKeyLabels {
    std::string primaryText;
    std::string secondaryText;
    std::string shiftLayerText;
};

enum class GuiTestKeyboardLayoutDisableTarget {
    None,
    All,
    Types,
    TypesVkShift,
    Triggers,
};

enum class GuiTestKeyboardLayoutBindTarget {
    None,
    FullOutputVk,
    TypesVk,
    TypesVkShift,
    TriggersVk,
};

enum class GuiTestKeyboardLayoutScanFilterGroup {
    All = -1,
    Alpha = 0,
    Digit,
    Function,
    Nav,
    Numpad,
    Modifier,
    Other,
};

enum class GuiTestKeyboardLayoutCursorStateView {
    Any = 0,
    CursorFree,
    CursorGrabbed,
};

void ResetGuiTestInteractionRects();
bool GetGuiTestInteractionRect(const char* id, GuiTestInteractionRect& outRect);
void GetGuiTestMainFontPickerState(bool& outEditingCustom, std::string& outCustomPath);
void RequestGuiTestMainFontPickerCustom();
void SetConfigSavingForTest(bool saving);
std::unique_lock<std::mutex> LockProfilesForTest();
void RecordGuiTestKeyboardLayoutKeyLabels(KeyCode vk, const std::string& primaryText, const std::string& secondaryText,
                                          const std::string& shiftLayerText);
bool GetGuiTestKeyboardLayoutKeyLabels(KeyCode vk, GuiTestKeyboardLayoutKeyLabels& outLabels);
void RequestGuiTestOpenKeyboardLayout();
void RequestGuiTestOpenKeyboardLayoutContext(KeyCode vk);
void RequestGuiTestSetConfigSearchQuery(const std::string& query);
void RequestGuiTestOpenRebindTextOverrideBind(int rebindIndex);
void RequestGuiTestKeyboardLayoutBeginAddCustomBind();
void RequestGuiTestKeyboardLayoutBeginCustomInputCapture();
void RequestGuiTestKeyboardLayoutRemoveCustomKey(KeyCode vk);
void RequestGuiTestKeyboardLayoutConfirmRemoveCustomKey();
void RequestGuiTestKeyboardLayoutOpenCustomInputPicker();
void RequestGuiTestKeyboardLayoutSelectCustomInputScan(ScanCode scan);
void RequestGuiTestKeyboardLayoutSetDisabledTarget(GuiTestKeyboardLayoutDisableTarget target, bool disabled);
void RequestGuiTestKeyboardLayoutSetOutputDisabled(bool disabled);
void RequestGuiTestKeyboardLayoutSetSplitMode(bool splitMode);
void RequestGuiTestKeyboardLayoutSetScrollWheelEnabled(bool enabled);
void RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView view);
void RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget target);
void RequestGuiTestKeyboardLayoutSetShiftLayerUppercase(bool enabled);
void RequestGuiTestKeyboardLayoutSetShiftLayerUsesCapsLock(bool enabled);
void RequestGuiTestKeyboardLayoutOpenScanPicker();
void RequestGuiTestKeyboardLayoutSetScanFilter(GuiTestKeyboardLayoutScanFilterGroup group);
void RequestGuiTestKeyboardLayoutSelectScan(ScanCode scan);
void RequestGuiTestKeyboardLayoutResetScanToDefault();
#endif

extern ImFont* g_keyboardLayoutPrimaryFont;
extern ImFont* g_keyboardLayoutSecondaryFont;

struct GameViewportGeometry {
    int gameW = 0, gameH = 0;
    int finalX = 0, finalY = 0, finalW = 0, finalH = 0;
};

struct ModeTransitionAnimation {
    bool active = false;
    std::chrono::steady_clock::time_point startTime;
    float duration = 0.3f;

    GameTransitionType gameTransition = GameTransitionType::Cut;
    OverlayTransitionType overlayTransition = OverlayTransitionType::Cut;
    BackgroundTransitionType backgroundTransition = BackgroundTransitionType::Cut;

    float easeInPower = 1.0f;
    float easeOutPower = 3.0f;
    int bounceCount = 0;
    float bounceIntensity = 0.15f;
    int bounceDurationMs = 100;
    bool skipAnimateX = false;
    bool skipAnimateY = false;

    std::string fromModeId;
    int fromWidth = 0;
    int fromHeight = 0;
    int fromX = 0;
    int fromY = 0;

    std::string toModeId;
    int toWidth = 0;
    int toHeight = 0;
    int toX = 0;
    int toY = 0;

    int fromNativeWidth = 0;
    int fromNativeHeight = 0;
    int toNativeWidth = 0;
    int toNativeHeight = 0;

    int currentWidth = 0;
    int currentHeight = 0;
    int currentX = 0;
    int currentY = 0;
    float progress = 0.0f;
    float moveProgress = 0.0f;
};

extern Config g_config;
extern Config g_sharedConfig;
extern std::atomic<bool> g_configIsDirty;

// g_config is the mutable draft, only touched by the GUI/main thread.
// After any mutation, call PublishConfigSnapshot() to atomically publish an
// immutable snapshot. Reader threads call GetConfigSnapshot() to get a
// shared_ptr<const Config> they can safely use without locking.
// Hot-path readers (render thread, logic thread, input hook) grab a snapshot
// once per frame/tick and work from that — zero contention, zero mutex.

// Atomically publish current g_config as an immutable snapshot.
void PublishConfigSnapshot();

// Synchronize the shared/base GUI config from the current draft and publish
// the merged runtime snapshot for reader threads.
void PublishGuiConfigSnapshot();

// Atomically publish a specific config instance as an immutable snapshot.
// Use this for derived/runtime snapshots built off the latest published config.
void PublishConfigSnapshot(const Config& config);

// Get the latest published config snapshot. Lock-free, safe from any thread.
std::shared_ptr<const Config> GetConfigSnapshot();

// Lock-free read of the published current mode id.
// Render/input readers should prefer this over reading g_currentModeId directly.
std::string GetPublishedCurrentModeId();
// Publishes a new active mode ID to the lock-guarded double buffer read by GetPublishedCurrentModeId().
void PublishCurrentModeIdBuffer(const std::string& modeId);
// Copies the latest published game state (e.g. "inworld,unpaused").
std::string GetPublishedGameState();
void PublishGameStateBufferIfChanged(const std::string& state);

// HOTKEY SECONDARY MODE STATE (separated from Config for thread safety)
// state mutated by the hotkeys, the settings and logic_thread while Config is read elsewhere.
// This separate structure is guarded by its own lightweight mutex.

// Get the current secondary mode for a hotkey by index. Thread-safe.
std::string GetHotkeySecondaryMode(size_t hotkeyIndex);

// Set the current secondary mode for a hotkey by index. Thread-safe.
void SetHotkeySecondaryMode(size_t hotkeyIndex, const std::string& mode);

// Reset all hotkey secondary modes to their config defaults. Thread-safe.
void ResetAllHotkeySecondaryModes();

// Reset all hotkey secondary modes using a specific config snapshot. Thread-safe.
void ResetAllHotkeySecondaryModes(const Config& config);

void ResizeHotkeySecondaryModes(size_t count);

extern std::mutex g_hotkeySecondaryModesMutex;
extern std::atomic<bool> g_cursorsNeedReload;
extern std::atomic<bool> g_showGui;
extern std::atomic<bool> g_wasCursorVisible;
extern std::atomic<bool> g_forceVisibleCursorWhileGuiOpen;
extern std::atomic<bool> g_imageOverlaysVisible;
extern std::atomic<bool> g_windowOverlaysVisible;
extern std::atomic<bool> g_ninjabrainOverlayVisible;
extern std::atomic<bool> g_browserOverlaysVisible;
extern std::string g_currentlyEditingMirror;
extern std::string g_selectedMirrorName;
extern int g_selectedMirrorOutW, g_selectedMirrorOutH;
extern int g_selectedMirrorScreenX, g_selectedMirrorScreenY;
extern int g_selectedMirrorScreenW, g_selectedMirrorScreenH;
extern std::string g_scrollToMirrorName;
extern std::string g_scrollToMirrorGroupName;
extern std::string g_selectedWindowOverlayName;
extern int g_selectedWindowOverlayScreenX, g_selectedWindowOverlayScreenY;
extern int g_selectedWindowOverlayScreenW, g_selectedWindowOverlayScreenH;
extern std::string g_scrollToWindowOverlayName;
extern bool g_windowOverlayCropMode;
extern std::string g_selectedBrowserOverlayName;
extern std::string g_scrollToBrowserOverlayName;
extern bool g_browserOverlayCropMode;
extern std::string g_selectedImageName;
extern int g_selectedImageScreenX, g_selectedImageScreenY;
extern int g_selectedImageScreenW, g_selectedImageScreenH;
extern std::string g_scrollToImageName;
extern bool g_imageCropMode;
extern std::wstring g_toolscreenPath;
extern std::string g_currentModeId;
extern std::mutex g_modeIdMutex;
// Lock-free mode ID access (double-buffered). Readers should prefer
// GetPublishedCurrentModeId() over touching g_currentModeId directly.
extern std::string g_modeIdBuffers[2];
extern std::atomic<int> g_currentModeIdIndex;
extern GameVersion g_gameVersion;
extern std::atomic<bool> g_screenshotRequested;
extern std::atomic<bool> g_pendingImageLoad;
extern std::atomic<bool> g_allImagesLoaded;
extern std::atomic<uint64_t> g_configSnapshotVersion;
extern std::string g_configLoadError;
extern std::mutex g_configErrorMutex;
extern std::wstring g_modeFilePath;
extern std::atomic<bool> g_configLoadFailed;
extern std::unordered_map<std::string, std::chrono::steady_clock::time_point> g_hotkeyTimestamps;
extern std::mutex g_hotkeyTimestampsMutex;
extern std::atomic<bool> g_guiNeedsRecenter;
// Lock-free GUI toggle debounce timestamp (milliseconds since epoch)
extern std::atomic<int64_t> g_lastGuiToggleTimeMs;

struct TempSensitivityOverride {
    bool active = false;
    float sensitivityX = 1.0f;
    float sensitivityY = 1.0f;
    int activeSensHotkeyIndex = -1;
};
extern TempSensitivityOverride g_tempSensitivityOverride;
extern std::mutex g_tempSensitivityMutex;

void ClearTempSensitivityOverride();
void OnSensitivityHotkeyRemoved(int index);

extern ModeTransitionAnimation g_modeTransition;
extern std::mutex g_modeTransitionMutex;
extern std::atomic<bool> g_skipViewportAnimation;

struct ViewportTransitionGeometry {
    bool active = false;
    bool isBounceTransition = false;
    int fromWidth = 0;
    int fromHeight = 0;
    int fromX = 0;
    int fromY = 0;
    int currentX = 0;
    int currentY = 0;
    int currentWidth = 0;
    int currentHeight = 0;
    int toX = 0;
    int toY = 0;
    int toWidth = 0;
    int toHeight = 0;
    int fromNativeWidth = 0;
    int fromNativeHeight = 0;
    int toNativeWidth = 0;
    int toNativeHeight = 0;
    GameTransitionType gameTransition = GameTransitionType::Cut;
    OverlayTransitionType overlayTransition = OverlayTransitionType::Cut;
    BackgroundTransitionType backgroundTransition = BackgroundTransitionType::Cut;
    float progress = 1.0f;
    float moveProgress = 1.0f;

    std::chrono::steady_clock::time_point startTime;
};
struct ViewportTransitionSnapshot : ViewportTransitionGeometry {
    std::string fromModeId;
    std::string toModeId;
};
extern ViewportTransitionSnapshot g_viewportTransitionSnapshots[2];
extern std::atomic<int> g_viewportTransitionSnapshotIndex;
extern std::shared_mutex g_viewportTransitionSnapshotLock;
ViewportTransitionGeometry GetViewportTransitionGeometry();
// False when no transition is active.
bool GetViewportTransitionTargetModeId(std::string& outModeId);

extern std::string g_lastFrameModeIdBuffers[2];
extern std::atomic<int> g_lastFrameModeIdIndex;

struct PendingModeSwitch {
    bool pending = false;
    std::string modeId;
    std::string source;

    bool isPreview = false;
    std::string previewFromModeId;

    bool forceInstant = false;
};
extern PendingModeSwitch g_pendingModeSwitch;
extern std::mutex g_pendingModeSwitchMutex;

extern std::atomic<double> g_lastFrameTimeMs;
extern std::atomic<double> g_originalFrameTimeMs;

extern std::atomic<bool> g_showPausedWarning;
extern std::chrono::steady_clock::time_point g_pausedWarningStartTime;
extern std::mutex g_pausedWarningMutex;

extern std::atomic<bool> g_imageDragMode;
extern std::string g_draggedImageName;
extern std::mutex g_imageDragMutex;

extern std::atomic<bool> g_windowOverlayDragMode;
extern std::atomic<bool> g_browserOverlayDragMode;

extern std::atomic<bool> g_mirrorDragMode;
extern std::atomic<bool> g_ninjabrainOverlayDragMode;

extern std::atomic<bool> g_overlayEditorMode;

extern std::atomic<bool> g_interactiveCreateRequested;
extern std::atomic<bool> g_interactiveCreateRelativeToScreen;
extern std::atomic<bool> g_interactiveCreateCancel;
extern std::atomic<int> g_interactiveCreateStage;
inline bool InteractiveCreateActive() { return g_interactiveCreateStage.load(std::memory_order_relaxed) != 0; }
void RenderInteractiveCreateBanner();

extern std::string g_gameStateBuffers[2];
extern std::atomic<int> g_currentGameStateIndex;

void Log(const std::string& message);
void Log(const std::wstring& message);
std::wstring Utf8ToWide(const std::string& utf8_string);

void RenderSettingsGUI();
void CloseSettingsGuiWindow();
void RenderConfigErrorGUI();
void RenderPerformanceOverlay(bool showPerformanceOverlay);
void RenderProfilerOverlay(bool showProfiler, bool showPerformanceOverlay);
void SetGuiTabSelectionOverride(const char* topLevelTabLabel, const char* subTabLabel = nullptr);
void ClearGuiTabSelectionOverride();

extern std::atomic<bool> g_welcomeToastVisible;
extern std::atomic<bool> g_configurePromptDismissedThisSession;
void StartStartupIndicatorPreview();
float ResolveStartupIndicatorOpacity(bool inFullscreenMode, int indicatorMode);
float StartupIndicatorPixelScale(float viewportHeight, float userScale);
void DrawStartupShortcutCard(float opacity, float scale);
bool PrepareStartupIndicatorImage(const std::string& path);
void RenderStartupIndicatorImage(float opacity, float scale);

void RenderRebindIndicator();
bool IsRebindIndicatorVisible();
void InvalidateRebindIndicatorTexture();
void InvalidateStartupIndicatorTexture();

void HandleConfigLoadFailed();
void RenderImGuiWithStateProtection(bool useFullProtection);
void SyncImGuiDisplayMetrics(platform::WindowHandle window);
float ComputeGuiScaleFactorFromCachedWindowSize();
void ConfigureImGuiFontsAndStyleForCurrentContext(float scaleFactor);
// Set while the last save of config.toml or the active profile failed.
extern std::atomic<bool> g_configSaveFailed;
void SaveConfig();
void SaveConfigImmediate();
// For settings changed by a hotkey. ProcessDeferredConfigSave saves them once the last change is a moment ago and the
// settings, which save on their own, are closed. Call it once per frame on the thread that renders the GUI.
void RequestDeferredConfigSave();
void ProcessDeferredConfigSave();
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetDeferredConfigSaveDelayForTest(uint64_t delayMs);
#endif
// processExiting: called from DLL_PROCESS_DETACH at process exit, when every other thread is already gone.
void SaveConfigImmediate(bool processExiting);
bool WaitForConfigSaveIdle(int timeoutMs = 3000);
// SaveConfig runs with the settings window, so edits made just before closing it need one more save from a later frame.
void RequestSaveAfterGuiClose();
void SaveConfigAfterGuiClose();
void ApplyAppearanceConfig();
void SyncDerivedThemeColors();
void SwitchToCustomTheme();
void SaveTheme();
void LoadTheme();
void LoadConfig();
// Cleans the editable config, keeping targets that belong to another profile.
bool RemoveInvalidHotkeyModeReferences(Config& config);
// Drops every hotkey target that is not in config.modes.
bool RemoveMissingHotkeyModes(Config& config, bool logChanges);

std::string GameTransitionTypeToString(GameTransitionType type);
GameTransitionType StringToGameTransitionType(const std::string& str);
std::string OverlayTransitionTypeToString(OverlayTransitionType type);
OverlayTransitionType StringToOverlayTransitionType(const std::string& str);
std::string BackgroundTransitionTypeToString(BackgroundTransitionType type);
BackgroundTransitionType StringToBackgroundTransitionType(const std::string& str);

void RebuildHotkeyMainKeys();
void RebuildHotkeyMainKeys_Internal(); // Internal version - requires locks already held

void StartModeTransition(const std::string& fromModeId, const std::string& toModeId, int fromWidth, int fromHeight, int fromX, int fromY,
                         int toWidth, int toHeight, int toX, int toY, const ModeConfig& toMode);
void RetargetActiveModeTransition(const ModeConfig& mode);
void RenameActiveModeTransitionMode(const std::string& oldId, const std::string& newId);
void UpdateModeTransition();
bool IsModeTransitionActive();
GameTransitionType GetGameTransitionType();
OverlayTransitionType GetOverlayTransitionType();
BackgroundTransitionType GetBackgroundTransitionType();
void GetAnimatedModeViewport(int& outWidth, int& outHeight);
