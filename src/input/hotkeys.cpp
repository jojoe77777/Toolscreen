#include "input/hotkeys.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "features/window_overlay.h"
#include "gui/gui.h"
#include "gui/imgui_cache.h"
#include "gui/imgui_input_queue.h"
#include "input/hotkey_match.h"
#include "input/key_rules.h"
#include "input/rebinds.h"
#include "platform/cursor.h"
#include "platform/game_input.h"
#include "platform/game_window.h"
#include "platform/keyboard.h"
#include "platform/paths.h"
#include "platform/timing.h"
#include "render/render.h"
#include "render/render_backend.h"
#include "runtime/app_state.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

static size_t s_bestMatchKeyCount = 0;
// The current key press is the GUI hotkey, and no longer hotkey takes it.
static bool s_isGuiHotkeyPress = false;
static std::unordered_map<KeyCode, size_t> s_bestMatchKeyCountByMainVk;
// The low-level hook saw the GUI hotkey go down on Vulkan.
static std::atomic<bool> s_vulkanGuiHotkeyPending{ false };
// On Vulkan both the frame poll and the window procedure see a GUI hotkey press. These tell one what the other handled.
static std::atomic<bool> s_guiHotkeyHandledByWindow{ false };
static std::atomic<std::uint32_t> s_guiHotkeyPolledTick{ 0 };

// What the thread that draws has to do, because input arrives on another one.
static std::atomic<bool> s_isSettingsCloseRequested{ false };
static std::atomic<bool> s_isRebindsToggleRequested{ false };

struct ActiveHoldHotkeyState {
    std::string hotkeyId;
    std::vector<KeyCode> keys; // The physical keys that keep the hold active.
};
static std::optional<ActiveHoldHotkeyState> s_activeHoldHotkey;
static HotkeyKeyDownDisposition s_hotkeyPressDispositions[256];

// A trigger-on-release key combo whose keys went down. The release decides which hotkey fires, by the game state and the
// exclusions at that time.
struct ArmedReleaseHotkey {
    KeyCode vk = 0;
    size_t hotkeyIndex = 0; // In Config::hotkeys.
    std::string hotkeyId;
    bool cancelOnAnyKey = false; // HotkeyConfig::cancelReleaseOnAnyKey
    bool cancelable = false;
    bool canceled = false;
};
static std::vector<ArmedReleaseHotkey> s_armedReleaseHotkeys;

HotkeyKeyDownDisposition GetHotkeyPressDisposition(KeyCode vk) {
    return vk < 256 ? s_hotkeyPressDispositions[vk] : HotkeyKeyDownDisposition::None;
}

void SetHotkeyPressDisposition(KeyCode vk, HotkeyKeyDownDisposition disposition) {
    if (vk < 256) { s_hotkeyPressDispositions[vk] = disposition; }
}

// Only for the press itself. A repeat must not hide the key-up of a press the game got.
void MarkHotkeyPressBlocked(KeyCode vk) { SetHotkeyPressDisposition(vk, HotkeyKeyDownDisposition::Blocked); }

void ResetHotkeyPressRecords() {
    std::fill(std::begin(s_hotkeyPressDispositions), std::end(s_hotkeyPressDispositions), HotkeyKeyDownDisposition::None);
    s_armedReleaseHotkeys.clear();
}

static bool MatchesPhysicalGuiHotkey(const InputEvent& event, size_t minKeyCount);

std::shared_ptr<const Config> GetInputConfigSnapshotCachedForThread() {
    static thread_local uint64_t cachedVersion = ~uint64_t{ 0 };
    static thread_local std::shared_ptr<const Config> cachedSnapshot;
    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cachedVersion != version) {
        cachedSnapshot = GetConfigSnapshot();
        cachedVersion = version;
    }
    return cachedSnapshot;
}

static bool MatchesConfiguredGameStateCondition(const HotkeyConditions& conditions, const std::string& gameState) {
    const std::vector<std::string>& configuredStates = conditions.gameState;
    if (configuredStates.empty()) {
        return true;
    }

    const bool cursorVisible = IsGameCursorFree();
    const bool ignoreGameStates = conditions.ignoreStatesWithoutSource && !g_isStateOutputAvailable.load(std::memory_order_acquire);
    for (const std::string& configuredState : configuredStates) {
        if (configuredState == gameState) {
            return true;
        }
        if (configuredState == "generating" && g_isModernLoadingScreen.load(std::memory_order_acquire)) {
            return true;
        }
        // Without a game state source nobody can tell these states apart, so they do not restrict the hotkey (the
        // Hotkeys tab says so). The cursor states below are read from the system and still apply.
        if (ignoreGameStates && configuredState != "any,cursor_free" && configuredState != "any,cursor_grabbed") {
            return true;
        }
        if (configuredState == "any,cursor_free" && cursorVisible) {
            return true;
        }
        if (configuredState == "any,cursor_grabbed" && !cursorVisible) {
            return true;
        }
    }

    return false;
}

bool IsLongerHotkeyThanGuiHotkeyHeld(const Config& cfg) {
    const std::vector<KeyCode>& guiKeys = cfg.guiHotkey;
    if (guiKeys.empty()) return false;

    const auto isHeld = [&](const std::vector<KeyCode>& keys) {
        return keys.size() > guiKeys.size() && keys.back() == guiKeys.back() &&
               std::all_of(keys.begin(), keys.end() - 1, [](KeyCode key) {
                   return key == 0 || platform::IsModifierPhysicallyDown(key) || platform::IsKeyDownNow(key);
               });
    };
    if (isHeld(cfg.borderlessHotkey) || isHeld(cfg.imageOverlaysHotkey) || isHeld(cfg.windowOverlaysHotkey) ||
        isHeld(cfg.ninjabrainOverlayHotkey) || isHeld(cfg.keyRebinds.toggleHotkey)) {
        return true;
    }
    for (const auto& hotkey : cfg.hotkeys) {
        if (isHeld(hotkey.keys)) return true;
        for (const auto& alt : hotkey.altSecondaryModes) {
            if (isHeld(alt.keys)) return true;
        }
    }
    return std::any_of(cfg.sensitivityHotkeys.begin(), cfg.sensitivityHotkeys.end(),
                       [&](const auto& hotkey) { return isHeld(hotkey.keys); });
}

static void ActivateHoldHotkeyState(const std::vector<KeyCode>& keys, const std::string& hotkeyId) {
    if (keys.empty() || hotkeyId.empty()) return;

    s_activeHoldHotkey = ActiveHoldHotkeyState{ hotkeyId, keys };
}

static void EndHoldHotkey(const Config& cfg, bool enableHotkeyDebug) {
    if (enableHotkeyDebug) {
        Log("[Hotkey] HOLD RELEASE: " + s_activeHoldHotkey->hotkeyId + " -> " + cfg.defaultMode);
    }

    s_activeHoldHotkey.reset();
    if (!cfg.defaultMode.empty()) {
        SwitchToMode(cfg.defaultMode, "hotkey (hold release)");
    }
}

// Ends the active hold hotkey once one of its keys is up. releasedVk is the key this event releases, or 0.
void ReleaseBrokenHoldHotkey(KeyCode releasedVk, const Config& cfg, bool enableHotkeyDebug) {
    if (!s_activeHoldHotkey.has_value()) return;

    const ActiveHoldHotkeyState activeHold = *s_activeHoldHotkey;
    if (std::all_of(activeHold.keys.begin(), activeHold.keys.end(), [&](KeyCode key) { return IsHotkeyKeyHeld(key, releasedVk); })) {
        return;
    }

    EndHoldHotkey(cfg, enableHotkeyDebug);
}

bool IsToolscreenRoutingKey(KeyCode vk) {
    if (vk > 0xFF) {
        std::lock_guard<std::mutex> lock(g_hotkeyMainKeysMutex);
        return g_hotkeyMainKeys.contains(vk);
    }

    struct CachedRoutingKeys {
        uint64_t configVersion = ~uint64_t{ 0 };
        std::array<uint8_t, 256> keys{};
    };
    static thread_local CachedRoutingKeys cache;

    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    if (cache.configVersion != version) {
        cache.keys.fill(0);
        if (const auto cfg = GetInputConfigSnapshotCachedForThread()) {
            const auto addKey = [&](KeyCode key) {
                if (key <= 0xFF) cache.keys[key] = 1;
            };
            const auto addMainKey = [&](const std::vector<KeyCode>& keys) {
                if (keys.empty()) return;
                const KeyCode mainKey = keys.back();
                addKey(mainKey);
                if (mainKey == Key::Control || mainKey == Key::LeftControl || mainKey == Key::RightControl) {
                    addKey(Key::Control);
                    addKey(Key::LeftControl);
                    addKey(Key::RightControl);
                } else if (mainKey == Key::Shift || mainKey == Key::LeftShift || mainKey == Key::RightShift) {
                    addKey(Key::Shift);
                    addKey(Key::LeftShift);
                    addKey(Key::RightShift);
                } else if (mainKey == Key::Alt || mainKey == Key::LeftAlt || mainKey == Key::RightAlt) {
                    addKey(Key::Alt);
                    addKey(Key::LeftAlt);
                    addKey(Key::RightAlt);
                }
            };

            for (const auto& hotkey : cfg->hotkeys) {
                addMainKey(hotkey.keys);
                for (const auto& alt : hotkey.altSecondaryModes) addMainKey(alt.keys);
            }
            for (const auto& hotkey : cfg->sensitivityHotkeys) addMainKey(hotkey.keys);
            addMainKey(cfg->guiHotkey);
            addMainKey(cfg->borderlessHotkey);
            addMainKey(cfg->imageOverlaysHotkey);
            addMainKey(cfg->windowOverlaysHotkey);
            addMainKey(cfg->ninjabrainOverlayHotkey);
            addMainKey(cfg->keyRebinds.toggleHotkey);
            addKey(Key::Escape);

            if (cfg->keyRebinds.enabled) {
                for (const auto& rebind : cfg->keyRebinds.rebinds) {
                    if (!rebind.enabled || rebind.fromKey == 0) continue;
                    addKey(rebind.fromKey);
                    if (rebind.fromKey == Key::Control || rebind.fromKey == Key::LeftControl || rebind.fromKey == Key::RightControl) {
                        addKey(Key::Control);
                        addKey(Key::LeftControl);
                        addKey(Key::RightControl);
                    } else if (rebind.fromKey == Key::Shift || rebind.fromKey == Key::LeftShift || rebind.fromKey == Key::RightShift) {
                        addKey(Key::Shift);
                        addKey(Key::LeftShift);
                        addKey(Key::RightShift);
                    } else if (rebind.fromKey == Key::Alt || rebind.fromKey == Key::LeftAlt || rebind.fromKey == Key::RightAlt) {
                        addKey(Key::Alt);
                        addKey(Key::LeftAlt);
                        addKey(Key::RightAlt);
                    }
                }
            }
        }
        cache.configVersion = version;
    }

    return cache.keys[vk] != 0;
}

// The key-up of a hold hotkey released in another window never arrives here, and the key state can still report it down.
void ReleaseHoldHotkeyLetGoInBackground(const Config& cfg) {
    if (s_activeHoldHotkey && !std::all_of(s_activeHoldHotkey->keys.begin(), s_activeHoldHotkey->keys.end(), IsPhysicalShiftKeyDown)) {
        EndHoldHotkey(cfg, cfg.debug.showHotkeyDebug);
    }
}

static InputHandlerResult ApplySettingsGuiToggle(platform::WindowHandle window, bool isEscape) {
    if (isEscape && !g_showGui.load()) { return { false, 0 }; }
    // The keys pressed for a new hotkey or rebind can contain the GUI hotkey.
    if (!isEscape && g_showGui.load() && (IsHotkeyBindingActive() || IsRebindCaptureActive())) { return { false, 0 }; }

    const auto now = std::chrono::steady_clock::now();
    const int64_t nowMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch())
            .count();
    const int64_t lastMs =
        g_lastGuiToggleTimeMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 200) {
        return { true, 1 };
    }
    g_lastGuiToggleTimeMs.store(nowMs, std::memory_order_relaxed);

    if (!IsRenderBackendReady()) {
        Log("GUI toggle ignored - renderer has not observed a game frame yet");
        return { true, 1 };
    }

    bool isClosing = g_showGui.load();
    if (isEscape && g_imguiAnyItemActive.load(std::memory_order_acquire)) {
        isClosing = false;
    }
    if (isEscape && IsHotkeyBindingActive()) { isClosing = false; }
    if (isEscape && IsRebindBindingActive()) { isClosing = false; }
    if (isEscape && IsMirrorColorPickerPopupActive()) { isClosing = false; }

    if (isClosing) {
        if (platform::game_input::IsInputOnOtherThread()) {
            s_isSettingsCloseRequested.store(true, std::memory_order_release);
        } else {
            CloseSettingsGuiWindow();
        }
    } else if (!isEscape) {
        g_showGui = true;
        ReleaseRebindOutputs(window);
        InvalidateImGuiCache();
        // Closing the settings confines a grabbed cursor, but not one that a menu of the game hides.
        g_wasCursorVisible = IsGameCursorFree();
        g_guiNeedsRecenter = true;
        platform::ShowCursorForGui();

        g_configurePromptDismissedThisSession.store(
            true, std::memory_order_release);
        if (!g_toolscreenPath.empty()) {
            const std::ofstream file(std::filesystem::path(platform::JoinPath(g_toolscreenPath, L"has_opened")), std::ios::app);
        }
    }
    return { true, 1 };
}

void ToggleSettingsGuiFromRenderer(platform::WindowHandle window) {
    s_guiHotkeyPolledTick.store(static_cast<std::uint32_t>(platform::GetTickMs()), std::memory_order_release);
    (void)ApplySettingsGuiToggle(window, false);
}

void NoteVulkanGuiHotkeyPress() { s_vulkanGuiHotkeyPending.store(true, std::memory_order_release); }

bool ConsumeVulkanGuiHotkeyPress() {
    return s_vulkanGuiHotkeyPending.exchange(
        false, std::memory_order_acq_rel);
}

bool ConsumeGuiHotkeyHandledByWindow() { return s_guiHotkeyHandledByWindow.exchange(false, std::memory_order_acq_rel); }

// Whether the renderer's poll already toggled the GUI for a press made at eventTime. Vulkan can deliver it much later.
static bool ConsumePolledGuiHotkeyPress(std::uint32_t eventTime) {
    const std::uint32_t polledTick = s_guiHotkeyPolledTick.exchange(0, std::memory_order_acq_rel);
    constexpr std::uint32_t kMaxDelayMs = 10000;
    return polledTick != 0 && static_cast<std::uint32_t>(polledTick - eventTime) <= kMaxDelayMs;
}

InputHandlerResult HandleGuiToggle(const InputEvent& event) {
    if (!IsPress(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleGuiToggle");

    const bool isAutoRepeatKeyDown = event.repeat;

    const KeyCode vkCode = event.key;
    const bool isEscape = event.type == InputEventType::KeyDown && event.rawKey == Key::Escape;

    if (!isEscape && !MatchesPhysicalGuiHotkey(event, s_isGuiHotkeyPress ? 0 : s_bestMatchKeyCount)) { return { false, 0 }; }

    if (!isEscape && ShouldMaskWindowsKeyForHotkey(g_config.guiHotkey, true, isAutoRepeatKeyDown)) {
        platform::SuppressMenuActivation();
    }

    if (!isEscape && ConsumePolledGuiHotkeyPress(event.timeMs)) {
        if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }
        return { true, 1 };
    }

    if (g_showGui.load(std::memory_order_acquire) && !isEscape && event.type == InputEventType::MouseDown) { return { false, 0 }; }

    const InputHandlerResult result = ApplySettingsGuiToggle(event.window, isEscape);
    if (result.consumed) {
        if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }
        if (!isEscape) {
            s_vulkanGuiHotkeyPending.store(false, std::memory_order_release);
            s_guiHotkeyHandledByWindow.store(true, std::memory_order_release);
        }
    }
    return result;
}

// While the user types into a settings text field, keys are text. F keys type nothing, so they still toggle.
static bool IsTypingIntoSettings(const InputEvent& event) {
    if (event.type != InputEventType::KeyDown) return false;
    if (event.rawKey >= Key::F1 && event.rawKey <= Key::F24) return false;
    return g_showGui.load(std::memory_order_acquire) && g_imguiWantTextInput.load(std::memory_order_acquire);
}

InputHandlerResult HandleBorderlessToggle(const InputEvent& event) {
    if (!IsPress(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleBorderlessToggle");

    const bool isAutoRepeatKeyDown = event.repeat;

    if (g_showGui.load(std::memory_order_acquire)) { return { false, 0 }; }

    if (g_config.borderlessHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive()) { return { false, 0 }; }

    const KeyCode vkCode = event.key;

    if (!MatchesHotkeyMainKeyEvent(g_config.borderlessHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.borderlessHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.borderlessHotkey, true, isAutoRepeatKeyDown)) {
        platform::SuppressMenuActivation();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    platform::ToggleBorderless(event.window);
    return { true, 1 };
}

InputHandlerResult HandleImageOverlaysToggle(const InputEvent& event) {
    if (!IsPress(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleImageOverlaysToggle");

    const bool isAutoRepeatKeyDown = event.repeat;

    if (g_config.imageOverlaysHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(event)) { return { false, 0 }; }

    const KeyCode vkCode = event.key;

    if (!MatchesHotkeyMainKeyEvent(g_config.imageOverlaysHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.imageOverlaysHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.imageOverlaysHotkey, true, isAutoRepeatKeyDown)) {
        platform::SuppressMenuActivation();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    bool newVisible = !g_imageOverlaysVisible.load(std::memory_order_acquire);
    g_imageOverlaysVisible.store(newVisible, std::memory_order_release);

    return { true, 1 };
}

InputHandlerResult HandleWindowOverlaysToggle(const InputEvent& event) {
    if (!IsPress(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleWindowOverlaysToggle");

    const bool isAutoRepeatKeyDown = event.repeat;

    if (g_config.windowOverlaysHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(event)) { return { false, 0 }; }

    const KeyCode vkCode = event.key;

    if (!MatchesHotkeyMainKeyEvent(g_config.windowOverlaysHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.windowOverlaysHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.windowOverlaysHotkey, true, isAutoRepeatKeyDown)) {
        platform::SuppressMenuActivation();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    bool newVisible = !g_windowOverlaysVisible.load(std::memory_order_acquire);
    g_windowOverlaysVisible.store(newVisible, std::memory_order_release);

    if (!newVisible) {
        UnfocusWindowOverlay();
    }

    return { true, 1 };
}

InputHandlerResult HandleNinjabrainOverlayToggle(const InputEvent& event) {
    if (!IsPress(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleNinjabrainOverlayToggle");

    const bool isAutoRepeatKeyDown = event.repeat;

    if (g_config.ninjabrainOverlayHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(event)) { return { false, 0 }; }

    const KeyCode vkCode = event.key;

    if (!MatchesHotkeyMainKeyEvent(g_config.ninjabrainOverlayHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.ninjabrainOverlayHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.ninjabrainOverlayHotkey, true, isAutoRepeatKeyDown)) {
        platform::SuppressMenuActivation();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    bool newVisible = !g_ninjabrainOverlayVisible.load(std::memory_order_acquire);
    g_ninjabrainOverlayVisible.store(newVisible, std::memory_order_release);

    return { true, 1 };
}

static void ToggleKeyRebinds(platform::WindowHandle window) {
    const bool wasEnabled = g_config.keyRebinds.enabled;
    if (wasEnabled) {
        ReleaseRebindOutputs(window);
    }

    g_config.keyRebinds.enabled = !wasEnabled;
    g_configIsDirty = true;
    RequestDeferredConfigSave();

    if (!wasEnabled) {
        ReleaseHeldPassthroughRebindSources(window);
    }

    {
        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
        RebuildHotkeyMainKeys_Internal();
    }

    PublishGuiConfigSnapshot();
}

void RunRequestedInputActions(platform::WindowHandle window) {
    if (s_isRebindsToggleRequested.exchange(false, std::memory_order_acq_rel)) { ToggleKeyRebinds(window); }
    if (s_isSettingsCloseRequested.exchange(false, std::memory_order_acq_rel) && g_showGui.load(std::memory_order_acquire)) {
        CloseSettingsGuiWindow();
    }
}

InputHandlerResult HandleKeyRebindsToggle(const InputEvent& event) {
    if (!IsPress(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleKeyRebindsToggle");

    const bool isAutoRepeatKeyDown = event.repeat;

    if (g_config.keyRebinds.toggleHotkey.empty()) { return { false, 0 }; }

    if (IsHotkeyBindingActive() || IsRebindBindingActive() || IsTypingIntoSettings(event)) { return { false, 0 }; }

    const KeyCode vkCode = event.key;

    if (!MatchesHotkeyMainKeyEvent(g_config.keyRebinds.toggleHotkey, vkCode) ||
        !CheckHotkeyMatch(g_config.keyRebinds.toggleHotkey, vkCode, {}, false, s_bestMatchKeyCount)) { return { false, 0 }; }

    if (ShouldMaskWindowsKeyForHotkey(g_config.keyRebinds.toggleHotkey, true, isAutoRepeatKeyDown)) {
        platform::SuppressMenuActivation();
    }

    if (!isAutoRepeatKeyDown) { MarkHotkeyPressBlocked(vkCode); }

    static std::atomic<int64_t> s_lastToggleMs{ 0 };
    auto now = std::chrono::steady_clock::now();
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    int64_t lastMs = s_lastToggleMs.load(std::memory_order_relaxed);
    if (nowMs - lastMs < 250) { return { true, 1 }; }
    s_lastToggleMs.store(nowMs, std::memory_order_relaxed);

    if (platform::game_input::IsInputOnOtherThread()) {
        s_isRebindsToggleRequested.store(true, std::memory_order_release);
    } else {
        ToggleKeyRebinds(event.window);
    }

    return { true, 1 };
}

InputHandlerResult HandleHotkeys(const InputEvent& event, const std::string& currentModeId, const std::string& gameState) {
    const bool isKeyDown = IsPress(event);
    if (!isKeyDown && !IsRelease(event)) { return { false, 0 }; }
    PROFILE_SCOPE("HandleHotkeys");

    const KeyCode rawVkCode = event.rawKey;
    const KeyCode vkCode = event.key;
    const bool isAutoRepeatKeyDown = isKeyDown && event.repeat;

    const bool isFreshKeyDown = isKeyDown && !isAutoRepeatKeyDown;
    HotkeyKeyDownDisposition press = HotkeyKeyDownDisposition::None;
    if (!isFreshKeyDown) { press = GetHotkeyPressDisposition(vkCode); }
    // The release hotkeys this key armed. A fresh press starts without any.
    std::vector<ArmedReleaseHotkey> armedByPress;
    // A fresh press starts unhandled; a matching hotkey records its block/forward decision below.
    if (!isAutoRepeatKeyDown) {
        SetHotkeyPressDisposition(vkCode, HotkeyKeyDownDisposition::None);
        for (auto& armed : s_armedReleaseHotkeys) {
            if (!isKeyDown && armed.vk == vkCode) { armedByPress.push_back(std::move(armed)); }
        }
        std::erase_if(s_armedReleaseHotkeys, [&](const ArmedReleaseHotkey& armed) { return armed.vk == vkCode; });
    }

    const auto routeLikePress = [&]() -> InputHandlerResult {
        switch (press) {
        case HotkeyKeyDownDisposition::Blocked:
            return { true, 0 };
        case HotkeyKeyDownDisposition::Forwarded:
            return { true, platform::game_input::Forward(event) };
        default:
            return { false, 0 };
        }
    };
    const auto takePress = [&](bool blockKey) -> InputHandlerResult {
        // The key-up follows the press, so a repeat leaves the record alone.
        if (isAutoRepeatKeyDown) { return blockKey ? InputHandlerResult{ true, 0 } : routeLikePress(); }
        press = blockKey ? HotkeyKeyDownDisposition::Blocked : HotkeyKeyDownDisposition::Forwarded;
        SetHotkeyPressDisposition(vkCode, press);
        return routeLikePress();
    };

    // Even if resolution-change features are unsupported, we must not short-circuit the input pipeline.
    if (!IsResolutionChangeSupported(g_gameVersion)) { return routeLikePress(); }

    // Reuse the immutable snapshot for the lifetime of this config version. An
    // atomic shared_ptr load on every repeat otherwise becomes measurable here.
    auto cfgSnap = GetInputConfigSnapshotCachedForThread();
    if (!cfgSnap) { return routeLikePress(); }
    const Config& cfg = *cfgSnap;

    // Repeat traffic can be tens of events per second. Edge events contain the
    // useful diagnostic information without turning debug logging into another
    // input-thread workload.
    bool s_enableHotkeyDebug = cfg.debug.showHotkeyDebug && !isAutoRepeatKeyDown;

    ReleaseBrokenHoldHotkey(isKeyDown ? 0 : vkCode, cfg, s_enableHotkeyDebug);

    const auto isDebounced = [&](const std::string& hotkeyId, int debounceMs) {
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> tsLock(g_hotkeyTimestampsMutex);
        auto it = g_hotkeyTimestamps.find(hotkeyId);
        if (it != g_hotkeyTimestamps.end() &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second).count() < debounceMs) {
            return true;
        }
        g_hotkeyTimestamps[hotkeyId] = now;
        return false;
    };

    const auto areConditionsMet = [&](size_t hotkeyIdx) {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        if (MatchesConfiguredGameStateCondition(hotkey.conditions, gameState)) return true;
        if (hotkey.allowExitToFullscreenRegardlessOfGameState) {
            const std::string currentSecMode = GetHotkeySecondaryMode(hotkeyIdx);
            if (!currentSecMode.empty() && EqualsIgnoreCase(currentModeId, currentSecMode)) {
                if (s_enableHotkeyDebug) {
                    Log("[Hotkey] BYPASS: Allowing exit even though game state conditions are not met");
                }
                return true;
            }
        }
        if (s_enableHotkeyDebug) { Log("[Hotkey] SKIP: Game state conditions not met"); }
        return false;
    };

    const auto triggerAltHotkey = [&](size_t hotkeyIdx, const AltSecondaryMode& alt, const std::string& hotkeyId) {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        if (isDebounced(hotkeyId, hotkey.debounce)) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Alt hotkey matched but debounced: " + hotkeyId); }
            return;
        }

        std::string currentSecMode = GetHotkeySecondaryMode(hotkeyIdx);
        std::string newSecMode = (currentSecMode == alt.mode) ? hotkey.secondaryMode : alt.mode;
        SetHotkeySecondaryMode(hotkeyIdx, newSecMode);

        if (s_enableHotkeyDebug) { Log("[Hotkey] ✓✓✓ ALT HOTKEY TRIGGERED: " + hotkeyId + " -> " + newSecMode); }

        if (!newSecMode.empty()) { SwitchToMode(newSecMode, "alt hotkey"); }
    };

    const auto triggerMainHotkey = [&](size_t hotkeyIdx, const std::string& hotkeyId) {
        if (isDebounced(hotkeyId, cfg.hotkeys[hotkeyIdx].debounce)) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Main hotkey matched but debounced: " + hotkeyId); }
            return;
        }

        // Lock-free read of current mode ID from double-buffer
        std::string current = GetPublishedCurrentModeId();
        std::string currentSecMode = GetHotkeySecondaryMode(hotkeyIdx);
        std::string targetMode = EqualsIgnoreCase(current, currentSecMode) ? cfg.defaultMode : currentSecMode;

        if (s_enableHotkeyDebug) {
            Log("[Hotkey] ✓✓✓ MAIN HOTKEY TRIGGERED: " + hotkeyId + " (current: " + current + " -> target: " + targetMode + ")");
        }

        if (!targetMode.empty()) { SwitchToMode(targetMode, "main hotkey"); }
    };

    if (!isKeyDown && armedByPress.empty()) { return routeLikePress(); }

    if (isKeyDown && !IsToolscreenRoutingKey(rawVkCode) && !IsToolscreenRoutingKey(vkCode)) {
        if (isAutoRepeatKeyDown) { return routeLikePress(); }
        // Any key press that is not a hotkey cancels the release hotkeys waiting for their release.
        for (auto& armed : s_armedReleaseHotkeys) { armed.canceled |= armed.cancelable; }
        // Do not return "consumed" here.
        return { false, 0 };
    }

    KeyCode rebindTargetVk = 0;
    if (cfg.keyRebinds.enabled && cfg.keyRebinds.resolveRebindTargetsForHotkeys) {
        const KeyRebind* matchedRebind = FindPreferredEnabledKeyRebindForInput(cfg, IsGameCursorFree(), vkCode, rawVkCode);
        if (matchedRebind != nullptr) {
            const bool shiftLayerActive = IsShiftLayerActiveForRebind(*matchedRebind, vkCode, rawVkCode, isKeyDown);
            rebindTargetVk = ResolveRebindTriggerVk(*matchedRebind, shiftLayerActive);
        }
    }

    if (s_enableHotkeyDebug) {
        Log(std::string("[Hotkey] Key/button ") + (isKeyDown ? "pressed: " : "released: ") + std::to_string(vkCode) + " (raw=" + std::to_string(rawVkCode) + ") in mode: " +
            currentModeId);
        Log("[Hotkey] Current game state: " + gameState);
        Log("[Hotkey] Evaluating " + std::to_string(cfg.hotkeys.size()) + " configured hotkeys");
    }

    enum class HotkeyMatch { None, Direct, ViaRebind };
    const auto matchKeys = [&](const std::vector<KeyCode>& keys, const std::vector<KeyCode>& exclusions, bool isReleaseHotkey = false,
                               bool mainKeyOnly = false) {
        if (MatchesHotkeyMainKeyEvent(keys, vkCode) &&
            CheckHotkeyMatch(keys, vkCode, exclusions, mainKeyOnly, s_bestMatchKeyCount, rawVkCode, true, isKeyDown, false,
                             isReleaseHotkey)) {
            return HotkeyMatch::Direct;
        }
        if (rebindTargetVk != 0 && MatchesHotkeyMainKeyEvent(keys, rebindTargetVk) &&
            CheckHotkeyMatch(keys, rebindTargetVk, exclusions, mainKeyOnly, s_bestMatchKeyCount, 0, false, false, false,
                             isReleaseHotkey)) {
            return HotkeyMatch::ViaRebind;
        }
        return HotkeyMatch::None;
    };

    if (!isKeyDown) {
        if (g_showGui.load(std::memory_order_acquire)) { return routeLikePress(); }

        // The first hotkey in the list that applies now gets the release, even if that is not a release hotkey.
        const auto takesRelease = [&](size_t hotkeyIdx, const AltSecondaryMode* alt) {
            const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
            const std::vector<KeyCode>& keys = alt ? alt->keys : hotkey.keys;
            if (hotkey.triggerOnHold) { return matchKeys(keys, {}, false, true) != HotkeyMatch::None; }
            if (!hotkey.triggerOnRelease) { return matchKeys(keys, hotkey.conditions.exclusions) != HotkeyMatch::None; }

            const std::string hotkeyId = GetKeyComboString(keys);
            const auto armed = std::find_if(armedByPress.begin(), armedByPress.end(), [&](const ArmedReleaseHotkey& candidate) {
                return candidate.hotkeyIndex == hotkeyIdx && candidate.hotkeyId == hotkeyId;
            });
            // The press already matched the keys, so only the exclusions can still stop it.
            if (armed == armedByPress.end() || !CheckHotkeyMatch(keys, keys.back(), hotkey.conditions.exclusions, true)) return false;

            if (armed->canceled) {
                if (s_enableHotkeyDebug) { Log("[Hotkey] Release hotkey canceled (another key was pressed): " + hotkeyId); }
            } else if (alt) {
                triggerAltHotkey(hotkeyIdx, *alt, hotkeyId);
            } else {
                triggerMainHotkey(hotkeyIdx, hotkeyId);
            }
            return true;
        };
        for (size_t hotkeyIdx = 0; hotkeyIdx < cfg.hotkeys.size(); ++hotkeyIdx) {
            const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
            // Releasing a hold ends it in any game state.
            if (!hotkey.triggerOnHold && !areConditionsMet(hotkeyIdx)) continue;
            if (std::any_of(hotkey.altSecondaryModes.begin(), hotkey.altSecondaryModes.end(),
                            [&](const AltSecondaryMode& alt) { return takesRelease(hotkeyIdx, &alt); }) ||
                takesRelease(hotkeyIdx, nullptr)) {
                break;
            }
        }
        return routeLikePress();
    }

    // Arm every release hotkey whose keys are down now, whatever the game state is: it may be another one on release.
    for (size_t hotkeyIdx = 0; hotkeyIdx < cfg.hotkeys.size(); ++hotkeyIdx) {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        if (isAutoRepeatKeyDown || !hotkey.triggerOnRelease || hotkey.triggerOnHold) continue;
        const auto arm = [&](const std::vector<KeyCode>& keys) {
            if (matchKeys(keys, {}, true) == HotkeyMatch::None) return;
            armedByPress.push_back({ vkCode, hotkeyIdx, GetKeyComboString(keys), hotkey.cancelReleaseOnAnyKey,
                                     hotkey.cancelReleaseOnAnyKey });
        };
        for (const auto& alt : hotkey.altSecondaryModes) { arm(alt.keys); }
        arm(hotkey.keys);
    }
    // Records the armed hotkeys and cancels earlier ones. takenReleaseId is the release hotkey that takes this press, if any.
    const auto finishArming = [&](const std::string& takenReleaseId) {
        if (isAutoRepeatKeyDown) return;
        for (auto& armed : s_armedReleaseHotkeys) {
            if (takenReleaseId.empty() ? armed.cancelOnAnyKey : (armed.cancelable && armed.hotkeyId != takenReleaseId)) {
                armed.canceled = true;
            }
        }
        for (auto& armed : armedByPress) {
            armed.cancelable |= armed.hotkeyId == takenReleaseId;
            s_armedReleaseHotkeys.push_back(std::move(armed));
        }
        armedByPress.clear();
    };

    // Runs a matched hotkey for this press or repeat. Holding a toggling hotkey toggles it again after every debounce.
    // alt is null for the hotkey's own keys.
    const auto handleMatchedHotkey = [&](size_t hotkeyIdx, const AltSecondaryMode* alt, HotkeyMatch match) -> InputHandlerResult {
        const HotkeyConfig& hotkey = cfg.hotkeys[hotkeyIdx];
        const std::vector<KeyCode>& keys = alt ? alt->keys : hotkey.keys;
        const bool blockKey = hotkey.blockKeyFromGame || match == HotkeyMatch::ViaRebind;
        const std::string hotkeyId = GetKeyComboString(keys);
        finishArming(hotkey.triggerOnRelease && !hotkey.triggerOnHold ? hotkeyId : std::string());

        if (ShouldMaskWindowsKeyForHotkey(keys, true, isAutoRepeatKeyDown)) { platform::SuppressMenuActivation(); }

        if (hotkey.triggerOnHold && isAutoRepeatKeyDown) {
            // The press already started the hold.
        } else if (hotkey.triggerOnHold) {
            const std::string targetMode = alt ? alt->mode : GetHotkeySecondaryMode(hotkeyIdx);
            // A shared hotkey can target a mode this profile lacks. Holding it would do nothing, but its release would end the
            // current mode.
            if (!isDebounced(hotkeyId, hotkey.debounce) && GetModeFromSnapshot(cfg, targetMode)) {
                // The rebind's target is never physically down, so watch the key the player holds instead.
                std::vector<KeyCode> heldKeys = keys;
                if (match == HotkeyMatch::ViaRebind) { heldKeys.back() = vkCode; }
                ActivateHoldHotkeyState(heldKeys, hotkeyId);
                if (s_enableHotkeyDebug) { Log("[Hotkey] HOLD DOWN: " + hotkeyId + " -> " + targetMode); }
                SwitchToMode(targetMode, "hotkey (hold)");
            }
        } else if (hotkey.triggerOnRelease) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Trigger-on-release hotkey pressed, added to pending: " + hotkeyId); }
        } else if (alt) {
            triggerAltHotkey(hotkeyIdx, *alt, hotkeyId);
        } else {
            triggerMainHotkey(hotkeyIdx, hotkeyId);
        }
        if (blockKey && IsMouseButtonVk(vkCode) &&
            (match == HotkeyMatch::Direct ? hotkey.blockGrabbedMouseButton : CanHideRebindSourceMouseButton(cfg, vkCode))) {
            platform::game_input::HideMousePress(vkCode);
        }
        return takePress(blockKey);
    };

    for (size_t hotkeyIdx = 0; hotkeyIdx < cfg.hotkeys.size(); ++hotkeyIdx) {
        const auto& hotkey = cfg.hotkeys[hotkeyIdx];
        const auto eventCouldMatch = [&](const std::vector<KeyCode>& keys) {
            return MatchesHotkeyMainKeyEvent(keys, vkCode) ||
                   (rebindTargetVk != 0 && MatchesHotkeyMainKeyEvent(keys, rebindTargetVk));
        };
        bool hasCandidateBinding = eventCouldMatch(hotkey.keys);
        if (!hasCandidateBinding) {
            for (const auto& alt : hotkey.altSecondaryModes) {
                if (eventCouldMatch(alt.keys)) {
                    hasCandidateBinding = true;
                    break;
                }
            }
        }
        if (!hasCandidateBinding) continue;

        if (s_enableHotkeyDebug) {
            Log("[Hotkey] Checking: " + GetKeyComboString(hotkey.keys) + " (main: " + hotkey.mainMode + ", sec: " + hotkey.secondaryMode +
                ")");
        }

        if (!areConditionsMet(hotkeyIdx)) continue;

        const bool isReleaseHotkey = hotkey.triggerOnRelease && !hotkey.triggerOnHold;
        for (const auto& alt : hotkey.altSecondaryModes) {
            const HotkeyMatch match = matchKeys(alt.keys, hotkey.conditions.exclusions, isReleaseHotkey);
            if (match != HotkeyMatch::None) { return handleMatchedHotkey(hotkeyIdx, &alt, match); }
        }

        const HotkeyMatch match = matchKeys(hotkey.keys, hotkey.conditions.exclusions, isReleaseHotkey);
        if (match != HotkeyMatch::None) { return handleMatchedHotkey(hotkeyIdx, nullptr, match); }
    }

    finishArming({});

    for (size_t sensIdx = 0; sensIdx < cfg.sensitivityHotkeys.size(); ++sensIdx) {
        const auto& sensHotkey = cfg.sensitivityHotkeys[sensIdx];
        if (!MatchesHotkeyMainKeyEvent(sensHotkey.keys, vkCode) &&
            (rebindTargetVk == 0 || !MatchesHotkeyMainKeyEvent(sensHotkey.keys, rebindTargetVk))) {
            continue;
        }
        if (s_enableHotkeyDebug) {
            Log("[Hotkey] Checking sensitivity hotkey: " + GetKeyComboString(sensHotkey.keys) +
                " -> sens=" + std::to_string(sensHotkey.sensitivity));
        }

        bool conditionsMet = MatchesConfiguredGameStateCondition(sensHotkey.conditions, gameState);
        if (!conditionsMet) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] SKIP sensitivity: Game state conditions not met"); }
            continue;
        }

        const HotkeyMatch match = matchKeys(sensHotkey.keys, sensHotkey.conditions.exclusions);
        if (match == HotkeyMatch::None) continue;

        const bool blockKey = match == HotkeyMatch::ViaRebind;
        std::string hotkeyId = "sens_" + GetKeyComboString(sensHotkey.keys);

        if (ShouldMaskWindowsKeyForHotkey(sensHotkey.keys, true, isAutoRepeatKeyDown)) { platform::SuppressMenuActivation(); }

        if (isDebounced(hotkeyId, sensHotkey.debounce)) {
            if (s_enableHotkeyDebug) { Log("[Hotkey] Sensitivity hotkey matched but debounced: " + hotkeyId); }
            return takePress(blockKey);
        }

        {
            extern TempSensitivityOverride g_tempSensitivityOverride;
            extern std::mutex g_tempSensitivityMutex;
            std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);

            if (sensHotkey.toggle && g_tempSensitivityOverride.active &&
                g_tempSensitivityOverride.activeSensHotkeyIndex == static_cast<int>(sensIdx)) {
                g_tempSensitivityOverride.active = false;
                g_tempSensitivityOverride.sensitivityX = 1.0f;
                g_tempSensitivityOverride.sensitivityY = 1.0f;
                g_tempSensitivityOverride.activeSensHotkeyIndex = -1;

                if (s_enableHotkeyDebug) { Log("[Hotkey] ✓✓✓ SENSITIVITY HOTKEY TOGGLED OFF: " + hotkeyId); }
            } else {
                g_tempSensitivityOverride.active = true;
                g_tempSensitivityOverride.sensitivityX = sensHotkey.separateXY ? sensHotkey.sensitivityX : sensHotkey.sensitivity;
                g_tempSensitivityOverride.sensitivityY = sensHotkey.separateXY ? sensHotkey.sensitivityY : sensHotkey.sensitivity;
                g_tempSensitivityOverride.activeSensHotkeyIndex = sensHotkey.toggle ? static_cast<int>(sensIdx) : -1;

                if (s_enableHotkeyDebug) {
                    Log("[Hotkey] ✓✓✓ SENSITIVITY HOTKEY TRIGGERED: " + hotkeyId + " -> sens=" + std::to_string(sensHotkey.sensitivity));
                }
            }
        }
        return takePress(blockKey);
    }

    return routeLikePress();
}

bool IsHotkeyKeyHeld(KeyCode key, KeyCode releasedVk) {
    if (key == Key::Control) return IsHotkeyKeyHeld(Key::LeftControl, releasedVk) || IsHotkeyKeyHeld(Key::RightControl, releasedVk);
    if (key == Key::Shift) return IsHotkeyKeyHeld(Key::LeftShift, releasedVk) || IsHotkeyKeyHeld(Key::RightShift, releasedVk);
    if (key == Key::Alt) return IsHotkeyKeyHeld(Key::LeftAlt, releasedVk) || IsHotkeyKeyHeld(Key::RightAlt, releasedVk);
    if (key == 0 || key == releasedVk) return false;

    if (IsConfiguredInputKeyDown(key)) return true;
    // The modifier it outputs counts instead. Counting both would make one key two modifiers.
    if (platform::HiddenKeyOutputsModifier(key)) return false;
    if (platform::IsKeyHidden(key)) return true;
    return platform::IsKeyHeldForEarlyEvent(key);
}

bool IsHotkeyPrefixKeyHeld(KeyCode key, bool isReleaseHotkey) {
    if (key == Key::Control) return IsHotkeyPrefixKeyHeld(Key::LeftControl, isReleaseHotkey) || IsHotkeyPrefixKeyHeld(Key::RightControl, isReleaseHotkey);
    if (key == Key::Shift) return IsHotkeyPrefixKeyHeld(Key::LeftShift, isReleaseHotkey) || IsHotkeyPrefixKeyHeld(Key::RightShift, isReleaseHotkey);
    if (key == Key::Alt) return IsHotkeyPrefixKeyHeld(Key::LeftAlt, isReleaseHotkey) || IsHotkeyPrefixKeyHeld(Key::RightAlt, isReleaseHotkey);
    // Older versions could not see such a key, except that release hotkeys worked with it.
    if (platform::IsHiddenKeyIgnoredByHotkeys(key)) return isReleaseHotkey || IsConfiguredInputKeyDown(key);
    return IsHotkeyKeyHeld(key);
}

static bool IsKeyPhysicallyHeld(KeyCode key) {
    if (key == Key::Control) return IsKeyPhysicallyHeld(Key::LeftControl) || IsKeyPhysicallyHeld(Key::RightControl);
    if (key == Key::Shift) return IsKeyPhysicallyHeld(Key::LeftShift) || IsKeyPhysicallyHeld(Key::RightShift);
    if (key == Key::Alt) return IsKeyPhysicallyHeld(Key::LeftAlt) || IsKeyPhysicallyHeld(Key::RightAlt);
    return platform::IsKeyHidden(key) || (IsHotkeyKeyHeld(key) && !IsKeyHeldOnlyByRebind(key));
}

// The GUI hotkey looks at the keys the player presses and never at what rebinds turn them into, so that no rebind can
// lock the player out of the settings.
static bool MatchesPhysicalGuiHotkey(const InputEvent& event, size_t minKeyCount) {
    const KeyCode vkCode = event.key;
    const std::vector<KeyCode>& keys = g_config.guiHotkey;
    if (!MatchesHotkeyMainKeyEvent(keys, vkCode) || !CheckHotkeyMatch(keys, vkCode, {}, true, minKeyCount)) return false;
    if (event.fromToolscreen || IsKeyHeldOnlyByRebind(vkCode)) return false;
    if (platform::WasGuiHotkeyPressedAt(event.timeMs)) return true;
    return std::all_of(keys.begin(), keys.end() - 1, [](KeyCode key) { return key == 0 || IsKeyPhysicallyHeld(key); });
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetHotkeyStateForTest() {
    s_bestMatchKeyCount = 0;
    s_bestMatchKeyCountByMainVk.clear();
    s_activeHoldHotkey.reset();
    ResetHotkeyPressRecords();
}
#endif

void ClearHotkeyPriority() { s_bestMatchKeyCount = 0; }

void ResolveHotkeyPriority(const InputEvent& event) {
    s_isGuiHotkeyPress = false;
    const KeyCode vkCode = event.key;

    if (IsRelease(event)) {
        auto it = s_bestMatchKeyCountByMainVk.find(vkCode);
        s_bestMatchKeyCount = (it != s_bestMatchKeyCountByMainVk.end()) ? it->second : 0;
        if (it != s_bestMatchKeyCountByMainVk.end()) {
            s_bestMatchKeyCountByMainVk.erase(it);
        }
        return;
    }

    s_bestMatchKeyCount = 0;
    if (!IsPress(event)) { return; }

    // Skip resolution entirely for keys that aren't bound to any hotkey.
    if (!IsToolscreenRoutingKey(vkCode)) {
        s_bestMatchKeyCountByMainVk.erase(vkCode);
        return;
    }

    auto check = [&](const std::vector<KeyCode>& keys, const std::vector<KeyCode>& exclusions = {}) {
        if (MatchesHotkeyMainKeyEvent(keys, vkCode) && CheckHotkeyMatch(keys, vkCode, exclusions, false))
            s_bestMatchKeyCount = (std::max)(s_bestMatchKeyCount, keys.size());
    };

    const bool guiHotkeyMatches = MatchesPhysicalGuiHotkey(event, 0);
    if (guiHotkeyMatches) { s_bestMatchKeyCount = g_config.guiHotkey.size(); }
    check(g_config.borderlessHotkey);
    check(g_config.imageOverlaysHotkey);
    check(g_config.windowOverlaysHotkey);
    check(g_config.ninjabrainOverlayHotkey);
    check(g_config.keyRebinds.toggleHotkey);

    for (const auto& hk : g_config.hotkeys) {
        check(hk.keys, hk.conditions.exclusions);
        for (const auto& alt : hk.altSecondaryModes)
            check(alt.keys, hk.conditions.exclusions);
    }

    for (const auto& sh : g_config.sensitivityHotkeys)
        check(sh.keys, sh.conditions.exclusions);

    s_bestMatchKeyCountByMainVk[vkCode] = s_bestMatchKeyCount;

    // A rebind can make another hotkey with as many keys match the same press. The GUI hotkey goes first.
    if (guiHotkeyMatches && s_bestMatchKeyCount == g_config.guiHotkey.size()) {
        s_isGuiHotkeyPress = true;
        ++s_bestMatchKeyCount;
    }
}
