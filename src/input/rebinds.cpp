#include "input/rebinds.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "input/hotkey_match.h"
#include "input/hotkeys.h"
#include "input/key_rules.h"
#include "platform/game_input.h"
#include "platform/keyboard.h"
#include "platform/log_names.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct HeldRebindOutput {
    KeyCode msgVk = 0;
    ScanCode outputScanCode = 0;
    bool altContext = false;
    // Non-zero when the rebind output is a mouse button rather than a key.
    KeyCode mouseButtonVk = 0;
    // game_input::GetMouseRoute at the press.
    std::uint32_t mouseRoute = 0;
};

struct PassedThroughKey {
    KeyCode rawVk = 0;
    ScanCode scanCodeWithFlags = 0;
    bool altContext = false;
};

// The settings page and a change of the profile call ReleaseRebindOutputs, which can happen on another thread.
static std::atomic<bool> s_systemAltTabPassthroughActive{ false };
static std::unordered_set<KeyCode> s_unreboundKeyDownVks;
static std::unordered_map<KeyCode, PassedThroughKey> s_passthroughHeldWhileDisabled;
static std::mutex s_passthroughHeldWhileDisabledMutex;

static std::unordered_map<uint64_t, ScanCode> s_activeSyntheticRebindOutputsBySource;
static std::unordered_map<ScanCode, size_t> s_activeSyntheticRebindOutputRefCounts;
static std::mutex s_activeSyntheticRebindOutputsMutex;

static std::unordered_map<KeyCode, HeldRebindOutput> s_heldShiftRebindOutputs;
static std::mutex s_heldShiftRebindOutputsMutex;

static std::unordered_map<uint64_t, HeldRebindOutput> s_heldKeyRebindOutputs;
static std::unordered_map<uint64_t, HeldKeyRebind> s_heldKeyRebinds;
static std::mutex s_heldKeyRebindOutputsMutex;

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
static std::unordered_map<KeyCode, bool> s_physicalModifierDownOverridesForTests;
#endif

static void ReleaseAllHeldShiftRebindOutputs(platform::WindowHandle window);
static void ReleaseAllHeldKeyRebindOutputs(platform::WindowHandle window);

void MarkKeyPassedThrough(KeyCode key) { s_unreboundKeyDownVks.insert(key); }

void ForgetHeldRebinds() {
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        s_heldKeyRebinds.clear();
    }

    {
        std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
        s_passthroughHeldWhileDisabled.clear();
    }
}

void ForgetPassedThroughKeys() {
    s_unreboundKeyDownVks.clear();
    {
        std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
        s_passthroughHeldWhileDisabled.clear();
    }
}

bool IsPhysicalShiftKeyDown(KeyCode vk) {
    if (vk == 0) {
        return false;
    }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (const auto overrideIt = s_physicalModifierDownOverridesForTests.find(vk);
        overrideIt != s_physicalModifierDownOverridesForTests.end()) {
        return overrideIt->second;
    }
#endif

    return platform::IsKeyDownNow(vk) || platform::IsKeyHidden(vk);
}

bool IsAltCurrentlyDown() {
    return platform::IsKeyDownNow(Key::Alt) || platform::IsKeyDownNow(Key::LeftAlt) ||
           platform::IsKeyDownNow(Key::RightAlt);
}

static bool IsTabCurrentlyDown() {
    return platform::IsKeyDownNow(Key::Tab);
}

static void UpdateSystemAltTabPassthroughState() {
    if (!s_systemAltTabPassthroughActive.load(std::memory_order_relaxed)) return;

    if (IsAltCurrentlyDown() || IsTabCurrentlyDown()) {
        return;
    }

    s_systemAltTabPassthroughActive.store(false, std::memory_order_relaxed);
}

static void ApplyPreferredOutputShiftState(const KeyRebind& rebind, bool shiftLayerActive, platform::RebindTextRequest& request) {
    request.ignoreCapsLock = ShouldIgnoreCapsLockForRebindText(rebind);

    if (shiftLayerActive && HasShiftLayerOutputVk(rebind)) {
        request.shift = rebind.shiftLayerOutputShifted;
    } else if (rebind.baseOutputShifted) {
        request.shift = true;
    }
}

// The character of a key that a rebind types, or 0. sourceKey is the key whose modifier does not count as held.
static char32_t ResolveRebindChar(const KeyRebind& rebind, bool shiftLayerActive, KeyCode textVK, bool preferShiftedText, KeyCode sourceKey) {
    if (textVK == Key::Enter) {
        return U'\r';
    } else if (textVK == Key::Tab) {
        return U'\t';
    } else if (textVK == Key::Backspace) {
        return U'\b';
    }

    platform::RebindTextRequest request;
    request.key = textVK;
    request.ignoredModifier = sourceKey;
    request.preferShifted = preferShiftedText;
    ApplyPreferredOutputShiftState(rebind, shiftLayerActive, request);
    return platform::GetRebindText(request);
}

static void EmitRebindTypedChar(platform::WindowHandle window, const KeyRebind& rebind, bool shiftLayerActive, KeyCode textVK,
                                bool preferShiftedText, const platform::game_input::KeyOutput& typedBy, const InputEvent* source) {
    const uint32_t configuredUnicodeText =
        (shiftLayerActive && HasShiftLayerOutputUnicode(rebind))
            ? static_cast<uint32_t>(rebind.shiftLayerOutputUnicode)
            : ((!shiftLayerActive && rebind.useCustomOutput && rebind.customOutputUnicode != 0)
                   ? static_cast<uint32_t>(rebind.customOutputUnicode)
                   : 0u);

    if (configuredUnicodeText != 0) {
        (void)platform::game_input::SendText(window, configuredUnicodeText, typedBy, source);
        return;
    }

    if (textVK == 0) {
        return;
    }

    if (const char32_t outChar = ResolveRebindChar(rebind, shiftLayerActive, textVK, preferShiftedText, rebind.fromKey); outChar != 0) {
        (void)platform::game_input::SendText(window, outChar, typedBy, source);
    }
}

// Whether a rebind presses this key while the player does not.
bool IsKeyHeldOnlyByRebind(KeyCode key) {
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);
        const bool isOutput = std::any_of(
            s_activeSyntheticRebindOutputRefCounts.begin(), s_activeSyntheticRebindOutputRefCounts.end(),
            [&](const auto& output) { return output.second != 0 && platform::ScanCodeToKey(output.first) == key; });
        if (!isOutput) return false;
    }
    if (platform::IsKeyHidden(key)) return false;
    // The low-level hook skips what rebinds press.
    return !IsTrackedSpecificModifierVk(key) || !platform::IsModifierPhysicallyDown(key);
}

uint64_t BuildSyntheticRebindOutputSourceId(KeyCode rawVkCode, ScanCode scanCodeWithFlags, bool isMouseButton) {
    const uint64_t sourceKindBit = isMouseButton ? (1ull << 32) : 0ull;
    const KeyCode sourceVk = isMouseButton ? rawVkCode : NormalizeModifierVkFromKeyEvent(rawVkCode, scanCodeWithFlags);
    return sourceKindBit | static_cast<uint64_t>(sourceVk);
}

static void TrackSyntheticRebindOutputHold(uint64_t sourceId, ScanCode outputScanCode) {
    if (sourceId == 0 || outputScanCode == 0) return;

    ScanCode releaseScanCode = 0;
    bool sendKeyDown = false;
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);

        auto existing = s_activeSyntheticRebindOutputsBySource.find(sourceId);
        if (existing != s_activeSyntheticRebindOutputsBySource.end()) {
            if (existing->second == outputScanCode) {
                return;
            }

            auto oldRef = s_activeSyntheticRebindOutputRefCounts.find(existing->second);
            if (oldRef != s_activeSyntheticRebindOutputRefCounts.end()) {
                if (oldRef->second <= 1) {
                    releaseScanCode = existing->second;
                    s_activeSyntheticRebindOutputRefCounts.erase(oldRef);
                } else {
                    --oldRef->second;
                }
            }

            existing->second = outputScanCode;
        } else {
            s_activeSyntheticRebindOutputsBySource[sourceId] = outputScanCode;
        }

        size_t& refCount = s_activeSyntheticRebindOutputRefCounts[outputScanCode];
        sendKeyDown = (refCount == 0);
        ++refCount;
    }

    if (releaseScanCode != 0) {
        (void)platform::game_input::SendModifier(releaseScanCode, false);
    }
    if (sendKeyDown) {
        (void)platform::game_input::SendModifier(outputScanCode, true);
    }
}

static bool ReleaseTrackedSyntheticRebindOutputHold(uint64_t sourceId) {
    if (sourceId == 0) return false;

    ScanCode releaseScanCode = 0;
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);

        const auto existing = s_activeSyntheticRebindOutputsBySource.find(sourceId);
        if (existing == s_activeSyntheticRebindOutputsBySource.end()) {
            return false;
        }

        releaseScanCode = existing->second;
        s_activeSyntheticRebindOutputsBySource.erase(existing);

        auto refCount = s_activeSyntheticRebindOutputRefCounts.find(releaseScanCode);
        if (refCount == s_activeSyntheticRebindOutputRefCounts.end()) {
            releaseScanCode = 0;
        } else if (refCount->second <= 1) {
            s_activeSyntheticRebindOutputRefCounts.erase(refCount);
        } else {
            --refCount->second;
            releaseScanCode = 0;
        }
    }

    if (releaseScanCode != 0) {
        (void)platform::game_input::SendModifier(releaseScanCode, false);
    }
    return true;
}

static void ReleaseAllTrackedSyntheticRebindOutputHolds() {
    std::vector<ScanCode> scanCodesToRelease;
    {
        std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);
        if (s_activeSyntheticRebindOutputRefCounts.empty()) {
            s_activeSyntheticRebindOutputsBySource.clear();
            return;
        }

        scanCodesToRelease.reserve(s_activeSyntheticRebindOutputRefCounts.size());
        for (const auto& [scanCodeWithFlags, refCount] : s_activeSyntheticRebindOutputRefCounts) {
            if (refCount != 0) {
                scanCodesToRelease.push_back(scanCodeWithFlags);
            }
        }

        s_activeSyntheticRebindOutputsBySource.clear();
        s_activeSyntheticRebindOutputRefCounts.clear();
    }

    for (const ScanCode scanCodeWithFlags : scanCodesToRelease) {
        (void)platform::game_input::SendModifier(scanCodeWithFlags, false);
    }
}

void ReleaseHeldPassthroughRebindSources(platform::WindowHandle window) {
    std::vector<PassedThroughKey> toRelease;
    {
        // A source held since before the rebinds went off: its repeats may have pressed the raw key in the game.
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        for (const auto& [sourceId, held] : s_heldKeyRebinds) {
            const KeyCode sourceVk = static_cast<std::uint32_t>(sourceId); // KeyCode has 64 bits on macOS
            const bool isMouseButton = sourceId != sourceVk;
            if (held.outputReleased && !isMouseButton) { toRelease.push_back({ sourceVk, platform::KeyToScanCode(sourceVk) }); }
        }
    }
    {
        std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
        // Only the keys a rebind now takes over. The game keeps getting the others, so they stay held.
        for (const auto& [vk, state] : s_passthroughHeldWhileDisabled) {
            const auto matches = [&, heldVk = vk](const KeyRebind& rebind) {
                return MatchesRebindSourceKey(heldVk, state.rawVk, rebind.fromKey);
            };
            if (FindPreferredEnabledKeyRebind(g_config.keyRebinds.rebinds, false, matches) ||
                FindPreferredEnabledKeyRebind(g_config.keyRebinds.rebinds, true, matches)) {
                toRelease.push_back(state);
            }
        }
        s_passthroughHeldWhileDisabled.clear();
    }

    if (!window) { return; }
    for (const auto& state : toRelease) {
        (void)platform::game_input::SendKey(window, { state.rawVk, state.scanCodeWithFlags, state.altContext }, false, nullptr);
    }
}

void ReleaseRebindOutputs(platform::WindowHandle window) {
    s_systemAltTabPassthroughActive.store(false, std::memory_order_relaxed);

    ReleaseAllTrackedSyntheticRebindOutputHolds();
    ReleaseAllHeldShiftRebindOutputs(window);
    ReleaseAllHeldKeyRebindOutputs(window);

    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    for (auto& [sourceId, held] : s_heldKeyRebinds) {
        (void)sourceId;
        held.outputReleased = true;
    }
}

// The mouse button is a source that a rebind replaces, or a hotkey or the settings kept its press.
bool IsMouseButtonKeptFromGame(KeyCode buttonVk) {
    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    return s_heldKeyRebinds.contains(BuildSyntheticRebindOutputSourceId(buttonVk, 0, true)) ||
           GetHotkeyPressDisposition(buttonVk) == HotkeyKeyDownDisposition::Blocked;
}

bool IsMouseButtonHeldByRebind(KeyCode buttonVk) {
    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    return std::any_of(s_heldKeyRebindOutputs.begin(), s_heldKeyRebindOutputs.end(), [&](const auto& held) {
        return held.second.mouseButtonVk == buttonVk && held.second.mouseRoute == 0;
    });
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
size_t GetActiveSyntheticRebindOutputCountForTest() {
    std::lock_guard<std::mutex> lock(s_activeSyntheticRebindOutputsMutex);
    return s_activeSyntheticRebindOutputsBySource.size();
}

size_t GetUnreboundKeyDownCountForTest() { return s_unreboundKeyDownVks.size(); }

void SetPhysicalModifierDownForTest(KeyCode vk, bool isDown) { s_physicalModifierDownOverridesForTests[vk] = isDown; }

void ResetPhysicalModifierStateForTest() { s_physicalModifierDownOverridesForTests.clear(); }

std::optional<bool> GetPhysicalModifierOverrideForTest(KeyCode vk) {
    const auto overrideIt = s_physicalModifierDownOverridesForTests.find(vk);
    if (overrideIt == s_physicalModifierDownOverridesForTests.end()) { return std::nullopt; }
    return overrideIt->second;
}
#endif

static void TrackHeldShiftRebindOutput(KeyCode sourceVk, const HeldRebindOutput& out) {
    std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
    s_heldShiftRebindOutputs[sourceVk] = out;
}

static void UntrackHeldShiftRebindOutput(KeyCode sourceVk) {
    std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
    s_heldShiftRebindOutputs.erase(sourceVk);
}

static bool IsHeldShiftRebindOutputTracked(KeyCode sourceVk) {
    std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
    return s_heldShiftRebindOutputs.contains(sourceVk);
}

static std::intptr_t ReleaseHeldRebindOutput(platform::WindowHandle window, const HeldRebindOutput& out) {
    if (out.mouseButtonVk != 0) { return platform::game_input::SendMouseButton(window, out.mouseButtonVk, false, out.mouseRoute, nullptr); }
    return platform::game_input::SendKey(window, { out.msgVk, out.outputScanCode, out.altContext }, false, nullptr);
}

static void TrackHeldKeyRebindOutput(platform::WindowHandle window, uint64_t sourceId, const HeldRebindOutput& out, bool isAutoRepeat) {
    if (sourceId == 0 || (out.outputScanCode == 0 && out.mouseButtonVk == 0)) { return; }
    std::optional<HeldRebindOutput> replaced;
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        const auto [it, inserted] = s_heldKeyRebindOutputs.try_emplace(sourceId, out);
        if (!inserted) {
            if (isAutoRepeat && (it->second.msgVk != out.msgVk || it->second.outputScanCode != out.outputScanCode ||
                                 it->second.mouseButtonVk != out.mouseButtonVk)) {
                replaced = it->second;
            }
            it->second = out;
        }
    }
    // A shift layer can change the output while the source stays held; the old output would never be released.
    if (replaced) { ReleaseHeldRebindOutput(window, *replaced); }
}

static InputHandlerResult ExecuteMatchedKeyRebind(const InputEvent& event, KeyCode rawVkCode, KeyCode vkCode, bool isMouseButton, bool isKeyDown,
                                                  bool isAutoRepeatKeyDown, const KeyRebind& rebind) {
    if (IsConsumeOnlyKeyRebind(rebind)) {
        return { true, 0 };
    }

    const bool shiftLayerActive = IsShiftLayerActiveForRebind(rebind, vkCode, rawVkCode, isKeyDown);
    const KeyCode defaultTextVK = NormalizeModifierVkFromConfig(rebind.fromKey);
    const KeyCode effectiveCustomOutputVk = ResolveEffectiveCustomOutputVk(rebind, shiftLayerActive);
    const KeyCode textVK = NormalizeModifierVkFromConfig((effectiveCustomOutputVk != 0) ? effectiveCustomOutputVk : defaultTextVK);
    const bool typedOutputDisabled = IsEffectiveTypedOutputDisabled(rebind, shiftLayerActive);
    const bool preferShiftedText =
        ResolvePreferredOutputShiftState(rebind, shiftLayerActive, IsShiftDownForIncomingEvent(vkCode, rawVkCode, isKeyDown));
    const bool sourceIsScrollWheel =
        IsMouseWheelPseudoVk(rebind.fromKey) || IsMouseWheelPseudoVk(vkCode) || IsMouseWheelPseudoVk(rawVkCode);

    const KeyCode triggerVK = NormalizeModifierVkFromConfig(ResolveRebindTriggerVk(rebind, shiftLayerActive),
                                                          (rebind.useCustomOutput ? rebind.customOutputScanCode : 0));

    const bool sourceIsAlt = IsAltVk(vkCode) || IsAltVk(rawVkCode);
    const bool altContextActive = event.altContext && !sourceIsAlt;
    const bool outputIsAlt = IsAltVk(triggerVK);
    const bool outputHasAltContext = altContextActive || outputIsAlt;

    if (ShouldMaskMenuModifierForRebind(rebind, vkCode, rawVkCode, isKeyDown, isAutoRepeatKeyDown, triggerVK)) {
        platform::SuppressMenuActivation();
    }

    ScanCode outputScanCode = platform::KeyToScanCode(triggerVK);
    if (rebind.useCustomOutput && rebind.customOutputScanCode != 0) {
        outputScanCode = ResolveOutputScanCode(triggerVK, rebind.customOutputScanCode);
    } else if (rebind.legacyPauseScanCode && triggerVK == Key::Pause) {
        outputScanCode = kLegacyPauseScanCode; // E1 1D, which the game reads as Right Ctrl.
    }
    const bool outputScanIsModifier = IsModifierScanCode(outputScanCode);

    const bool fromKeyIsNonChar = isMouseButton || IsNonCharKeyVk(rebind.fromKey);
    auto emitTypedCharForSource = [&](const platform::game_input::KeyOutput& typedBy, const InputEvent* source) {
        if (typedOutputDisabled) {
            return;
        }
        EmitRebindTypedChar(event.window, rebind, shiftLayerActive, textVK, preferShiftedText, typedBy, source);
    };

    if (triggerVK == 0) {
        if (isKeyDown && fromKeyIsNonChar) {
            const ScanCode textScanCode = platform::KeyToScanCode((effectiveCustomOutputVk != 0) ? textVK : defaultTextVK);
            emitTypedCharForSource({ textVK, textScanCode, outputHasAltContext }, nullptr);
        }
        return { true, 0 };
    }

    if (IsMouseLikeVk(triggerVK)) {
        std::intptr_t mouseResult = 0;
        const bool fromKeyIsNonCharMouse = fromKeyIsNonChar;
        const std::uint32_t mouseRoute = platform::game_input::GetMouseRoute();

        // Letting the key go is not another notch.
        if (IsMouseWheelPseudoVk(triggerVK) && !isKeyDown && !rebind.scrollsAgainOnRelease) { return { true, 0 }; }

        if (IsMouseWheelPseudoVk(triggerVK)) {
            mouseResult = platform::game_input::SendScroll(event.window, triggerVK == Key::ScrollDown ? -1 : 1, mouseRoute, &event);
        } else {
            auto dispatchMouseButton = [&](bool buttonDown) {
                mouseResult = platform::game_input::SendMouseButton(event.window, triggerVK, buttonDown, mouseRoute, &event);
            };

            if (sourceIsScrollWheel) {
                dispatchMouseButton(true);
                dispatchMouseButton(false);
            } else if (!isAutoRepeatKeyDown || mouseRoute == 0) {
                // SDL ignores a press of a button that is already down, but takes every queued event as a new one, so repeats queue
                // none.
                //
                // Track the pressed button like a held key output, so the source's release (or a focus loss, GUI
                // open or rebind change in between) releases it even when this rebind no longer matches the keyup.
                // A repeat sends another press, which can follow such a release, so repeats are tracked as well.
                if (isKeyDown) {
                    HeldRebindOutput held;
                    held.mouseButtonVk = triggerVK;
                    held.mouseRoute = mouseRoute;
                    TrackHeldKeyRebindOutput(event.window, BuildSyntheticRebindOutputSourceId(rawVkCode, event.scanCode, isMouseButton), held,
                                             isAutoRepeatKeyDown);
                }
                dispatchMouseButton(isKeyDown);
            }
        }

        if (isKeyDown && fromKeyIsNonCharMouse) {
            const ScanCode textScanCode = platform::KeyToScanCode(textVK);
            emitTypedCharForSource({ textVK, textScanCode, outputHasAltContext }, nullptr);
        }

        return { true, mouseResult };
    }

    if (IsModifierVk(triggerVK) || outputScanIsModifier) {
        const uint64_t syntheticOutputSourceId = BuildSyntheticRebindOutputSourceId(rawVkCode, event.scanCode, isMouseButton);
        const bool sourceIsModifier = IsModifierVk(rebind.fromKey) || IsModifierVk(vkCode) || IsModifierVk(rawVkCode);
        if (isAutoRepeatKeyDown && !sourceIsModifier) {
            return { true, 0 };
        }

        if (sourceIsScrollWheel) {
            (void)platform::game_input::SendModifier(outputScanCode, true);
            (void)platform::game_input::SendModifier(outputScanCode, false);
        } else {
            if (isKeyDown) {
                if (!isMouseButton) { platform::MarkHiddenKeyOutputsModifier(static_cast<KeyCode>(syntheticOutputSourceId)); }
                TrackSyntheticRebindOutputHold(syntheticOutputSourceId, outputScanCode);
            } else if (!ReleaseTrackedSyntheticRebindOutputHold(syntheticOutputSourceId)) {
                (void)platform::game_input::SendModifier(outputScanCode, false);
            }
        }

        if (isKeyDown && fromKeyIsNonChar && !outputScanIsModifier) {
            const ScanCode textScanCode = platform::KeyToScanCode(textVK);
            emitTypedCharForSource({ textVK, textScanCode, outputHasAltContext }, &event);
        }

        return { true, 0 };
    }

    const platform::game_input::KeyOutput output{ triggerVK, outputScanCode, outputHasAltContext };

    if (sourceIsScrollWheel) {
        (void)platform::game_input::SendKey(event.window, output, true, &event);
        const std::intptr_t keyResult = platform::game_input::SendKey(event.window, output, false, &event);

        if (fromKeyIsNonChar) {
            emitTypedCharForSource(output, &event);
        }

        return { true, keyResult };
    }

    const KeyCode shiftSourceVk = isMouseButton ? 0 : NormalizeModifierVkFromKeyEvent(rawVkCode, event.scanCode);
    if (shiftSourceVk == Key::LeftShift || shiftSourceVk == Key::RightShift) {
        if (isKeyDown) {
            TrackHeldShiftRebindOutput(shiftSourceVk, { triggerVK, outputScanCode, outputHasAltContext });
        } else {
            UntrackHeldShiftRebindOutput(shiftSourceVk);
        }
    } else {
        // The game takes a repeat of a key it does not consider down as a press, so repeats are tracked as well.
        if (isKeyDown) {
            const uint64_t heldKeySourceId = BuildSyntheticRebindOutputSourceId(rawVkCode, event.scanCode, isMouseButton);
            TrackHeldKeyRebindOutput(event.window, heldKeySourceId, { triggerVK, outputScanCode, outputHasAltContext }, isAutoRepeatKeyDown);
        }
    }

    std::intptr_t keyResult = platform::game_input::SendKey(event.window, output, isKeyDown, &event);

    if (isKeyDown && fromKeyIsNonChar) {
        emitTypedCharForSource(output, &event);
    }

    return { true, keyResult };
}

// releasedVk is the key the current event releases, or 0. HandleKeyRebinding releases its own output.
static void ReconcileHeldShiftRebindOutputs(platform::WindowHandle window, KeyCode releasedVk) {
    for (const KeyCode shiftVk : { Key::LeftShift, Key::RightShift }) {
        if (shiftVk != releasedVk && !IsPhysicalShiftKeyDown(shiftVk)) { (void)ReleaseTrackedSyntheticRebindOutputHold(shiftVk); }
    }

    std::vector<HeldRebindOutput> toRelease;
    {
        std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
        if (s_heldShiftRebindOutputs.empty()) { return; }
        for (auto it = s_heldShiftRebindOutputs.begin(); it != s_heldShiftRebindOutputs.end();) {
            if (IsPhysicalShiftKeyDown(it->first)) {
                ++it;
            } else {
                toRelease.push_back(it->second);
                it = s_heldShiftRebindOutputs.erase(it);
            }
        }
    }
    for (const HeldRebindOutput& out : toRelease) {
        ReleaseHeldRebindOutput(window, out);
    }
}

static void ReleaseAllHeldShiftRebindOutputs(platform::WindowHandle window) {
    std::vector<HeldRebindOutput> toRelease;
    {
        std::lock_guard<std::mutex> lock(s_heldShiftRebindOutputsMutex);
        if (s_heldShiftRebindOutputs.empty()) { return; }
        for (const auto& entry : s_heldShiftRebindOutputs) { toRelease.push_back(entry.second); }
        s_heldShiftRebindOutputs.clear();
    }
    for (const HeldRebindOutput& out : toRelease) {
        ReleaseHeldRebindOutput(window, out);
    }
}

// A source's key-up takes its rebind out of the record; a repeat only looks it up.
std::optional<HeldKeyRebind> FindHeldKeyRebind(uint64_t sourceId, bool take) {
    std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
    const auto it = s_heldKeyRebinds.find(sourceId);
    if (it == s_heldKeyRebinds.end()) { return std::nullopt; }
    std::optional<HeldKeyRebind> held = it->second;
    if (take) { s_heldKeyRebinds.erase(it); }
    return held;
}

static bool ReleaseTrackedHeldKeyRebindOutput(platform::WindowHandle window, uint64_t sourceId, std::intptr_t& outResult) {
    if (sourceId == 0) { return false; }
    HeldRebindOutput out;
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        auto it = s_heldKeyRebindOutputs.find(sourceId);
        if (it == s_heldKeyRebindOutputs.end()) { return false; }
        out = it->second;
        s_heldKeyRebindOutputs.erase(it);
    }
    outResult = ReleaseHeldRebindOutput(window, out);
    return true;
}

static void ReleaseAllHeldKeyRebindOutputs(platform::WindowHandle window) {
    std::vector<HeldRebindOutput> toRelease;
    {
        std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
        if (s_heldKeyRebindOutputs.empty()) { return; }
        for (const auto& entry : s_heldKeyRebindOutputs) { toRelease.push_back(entry.second); }
        s_heldKeyRebindOutputs.clear();
    }
    for (const HeldRebindOutput& out : toRelease) {
        ReleaseHeldRebindOutput(window, out);
    }
}

InputHandlerResult HandleKeyRebinding(const InputEvent& event) {
    const bool isKey = event.type == InputEventType::KeyDown || event.type == InputEventType::KeyUp;
    // Only the vertical wheel has a key.
    const bool isWheel = event.type == InputEventType::Scroll && event.key != Key::None;
    if (!IsPress(event) && !IsRelease(event) && !isWheel) { return { false, 0 }; }
    PROFILE_SCOPE("HandleKeyRebinding");

    if (isKey && event.fromToolscreen) { return { false, 0 }; }

    const KeyCode rawVkCode = event.rawKey;
    const KeyCode vkCode = event.key;
    const bool isMouseButton = !isKey;
    const bool isKeyDown = !IsRelease(event);

    const uint64_t syntheticOutputSourceId = BuildSyntheticRebindOutputSourceId(rawVkCode, event.scanCode, isMouseButton);
    const bool isAutoRepeatKeyDown = !isMouseButton && isKeyDown && event.repeat;
    std::optional<HeldKeyRebind> heldRebind = FindHeldKeyRebind(syntheticOutputSourceId, !isAutoRepeatKeyDown);
    if (isKeyDown && !isAutoRepeatKeyDown) { heldRebind.reset(); }
    if (!isMouseButton && (rawVkCode == Key::Shift || rawVkCode == Key::LeftShift || rawVkCode == Key::RightShift)) {
        ReconcileHeldShiftRebindOutputs(event.window, isKeyDown ? 0 : static_cast<KeyCode>(syntheticOutputSourceId));
    }
    if (!isKeyDown && ReleaseTrackedSyntheticRebindOutputHold(syntheticOutputSourceId)) {
        return { true, 0 };
    }
    if (!isKeyDown) {
        std::intptr_t releasedResult = 0;
        if (ReleaseTrackedHeldKeyRebindOutput(event.window, syntheticOutputSourceId, releasedResult)) {
            return { true, releasedResult };
        }
    }

    const KeyCode passthroughVk = isMouseButton ? rawVkCode : NormalizeModifierVkFromKeyEvent(rawVkCode, event.scanCode);
    if (!isKeyDown && s_unreboundKeyDownVks.erase(passthroughVk) != 0) {
        return { false, 0 };
    }

    if (isMouseButton && g_showGui.load(std::memory_order_acquire)) { return { false, 0 }; }

    // Use config snapshot for thread-safe access to key rebinds
    auto rebindCfg = GetInputConfigSnapshotCachedForThread();
    const bool rebindsEnabled = rebindCfg && rebindCfg->keyRebinds.enabled;
    if (!rebindsEnabled) {
        if (!isMouseButton && !isAutoRepeatKeyDown) {
            std::lock_guard<std::mutex> lock(s_passthroughHeldWhileDisabledMutex);
            if (isKeyDown) {
                s_passthroughHeldWhileDisabled[passthroughVk] =
                    { rawVkCode, event.scanCode, event.altContext };
            } else {
                s_passthroughHeldWhileDisabled.erase(passthroughVk);
            }
        }
        return { false, 0 };
    }
    // The output is already up and the game never saw this press. A second release could end another key's hold.
    if (!isKeyDown && heldRebind && heldRebind->outputReleased && !IsHeldShiftRebindOutputTracked(passthroughVk)) {
        return { true, 0 };
    }
    const bool cursorVisible = IsGameCursorFree();

    const bool allowSystemAltTab = !isMouseButton && rebindCfg->keyRebinds.allowSystemAltTab;
    const bool currentIsAlt = !isMouseButton && (IsAltVk(vkCode) || IsAltVk(rawVkCode));
    const bool currentIsTab = !isMouseButton && (IsTabVk(vkCode) || IsTabVk(rawVkCode));

    if (allowSystemAltTab && currentIsTab && isKeyDown && IsAltCurrentlyDown()) {
        s_systemAltTabPassthroughActive.store(true, std::memory_order_relaxed);
    }

    if (allowSystemAltTab && currentIsTab && s_systemAltTabPassthroughActive.load(std::memory_order_relaxed)) {
        if (!isKeyDown) {
            UpdateSystemAltTabPassthroughState();
        }
        return { false, 0 };
    }

    if (isAutoRepeatKeyDown && s_unreboundKeyDownVks.contains(passthroughVk)) { return { false, 0 }; }

    const KeyCode matchVk = isMouseButton ? vkCode : NormalizeModifierVkFromKeyEvent(rawVkCode, event.scanCode);
    const KeyRebind* matchedRebind =
        heldRebind ? &heldRebind->rebind : FindPreferredEnabledKeyRebindForInput(*rebindCfg, cursorVisible, matchVk, rawVkCode);
    const bool sourceStaysDown = isKeyDown && !IsMouseWheelPseudoVk(rawVkCode);
    if (matchedRebind != nullptr) {
        if (isKeyDown && !isAutoRepeatKeyDown) {
            s_unreboundKeyDownVks.erase(passthroughVk);
        }
        if (sourceStaysDown && !heldRebind) {
            std::lock_guard<std::mutex> lock(s_heldKeyRebindOutputsMutex);
            s_heldKeyRebinds[syntheticOutputSourceId] = { *matchedRebind };
        }
        if (isMouseButton && sourceStaysDown && CanHideRebindSourceMouseButton(*rebindCfg, rawVkCode)) {
            platform::game_input::HideMousePress(rawVkCode);
        }
        return ExecuteMatchedKeyRebind(event, rawVkCode, vkCode, isMouseButton, isKeyDown, isAutoRepeatKeyDown, *matchedRebind);
    }

    if (sourceStaysDown && !isAutoRepeatKeyDown) {
        s_unreboundKeyDownVks.insert(passthroughVk);
    }

    if (allowSystemAltTab && !isKeyDown && (currentIsAlt || currentIsTab)) {
        UpdateSystemAltTabPassthroughState();
    }

    return { false, 0 };
}

static const KeyRebind* FindPreferredEnabledKeyRebindForChar(const Config& cfg, bool cursorVisible, char32_t inputChar,
                                                             KeyCode sourceVk) {
    struct CachedLookup {
        uint64_t configVersion = ~uint64_t{ 0 };
        std::uintptr_t keyboardLayout = 0;
        char32_t inputChar = 0;
        KeyCode sourceVk = 0;
        bool cursorVisible = false;
        bool valid = false;
        size_t matchedIndex = static_cast<size_t>(-1);
    };
    static thread_local CachedLookup cache;

    const uint64_t version = g_configSnapshotVersion.load(std::memory_order_acquire);
    const std::uintptr_t keyboardLayout = platform::GetKeyboardLayoutId();
    if (cache.valid && cache.configVersion == version && cache.keyboardLayout == keyboardLayout &&
        cache.inputChar == inputChar && cache.sourceVk == sourceVk && cache.cursorVisible == cursorVisible) {
        return cache.matchedIndex < cfg.keyRebinds.rebinds.size()
                   ? &cfg.keyRebinds.rebinds[cache.matchedIndex]
                   : nullptr;
    }

    const KeyRebind* match = FindPreferredEnabledKeyRebind(
        cfg.keyRebinds.rebinds,
        cursorVisible,
        [inputChar, sourceVk](const KeyRebind& rebind) {
            if (rebind.fromKey == 0 || (rebind.toKey == 0 && !IsConsumeOnlyKeyRebind(rebind))) return false;
            // Another key can type the same character, such as 1 on the numpad.
            if (sourceVk != 0 && !MatchesRebindSourceKey(sourceVk, sourceVk, rebind.fromKey)) return false;

            const char32_t fromUnshifted = platform::GetKeyText(rebind.fromKey, false);
            const char32_t fromShifted = platform::GetKeyText(rebind.fromKey, true);
            return (fromUnshifted != 0 && inputChar == fromUnshifted) ||
                   (fromShifted != 0 && inputChar == fromShifted);
        });

    cache.configVersion = version;
    cache.keyboardLayout = keyboardLayout;
    cache.inputChar = inputChar;
    cache.sourceVk = sourceVk;
    cache.cursorVisible = cursorVisible;
    cache.valid = true;
    cache.matchedIndex = match ? static_cast<size_t>(match - cfg.keyRebinds.rebinds.data()) : static_cast<size_t>(-1);
    return match;
}

InputHandlerResult HandleCharRebinding(const InputEvent& event) {
    if (event.type != InputEventType::Text || event.deadKey) { return { false, 0 }; }
    PROFILE_SCOPE("HandleCharRebinding");

    auto charRebindCfg = GetInputConfigSnapshotCachedForThread();
    if (!charRebindCfg || !charRebindCfg->keyRebinds.enabled) { return { false, 0 }; }
    const bool logHotkeyDebug = charRebindCfg->debug.showHotkeyDebug && !event.repeat;
    const bool cursorVisible = IsGameCursorFree();

    const char32_t inputChar = event.text;
    const KeyRebind* matchedRebind =
        FindPreferredEnabledKeyRebindForChar(*charRebindCfg, cursorVisible, inputChar, event.textSourceKey);
    if (matchedRebind != nullptr) {
        const KeyRebind& rebind = *matchedRebind;
        if (IsConsumeOnlyKeyRebind(rebind)) {
            return { true, 0 };
        }

        const bool shiftDown = platform::IsKeyDown(Key::Shift);
        const bool shiftLayerActive = IsShiftLayerActive(rebind, shiftDown, platform::IsCapsLockOn());
        const bool typedOutputDisabled = IsEffectiveTypedOutputDisabled(rebind, shiftLayerActive);
        const bool preferShiftedText = ResolvePreferredOutputShiftState(rebind, shiftLayerActive, shiftDown);

        if (typedOutputDisabled) {
            return { true, 0 };
        }

        const auto replaceText = [&](char32_t text) -> std::intptr_t {
            if (!IsValidUnicodeScalar(text)) { return 0; }
            return platform::game_input::SendText(event.window, text, {}, &event);
        };
        if (shiftLayerActive && HasShiftLayerOutputUnicode(rebind)) {
            return { true, replaceText(static_cast<uint32_t>(rebind.shiftLayerOutputUnicode)) };
        }

        if (!shiftLayerActive && rebind.useCustomOutput && rebind.customOutputUnicode != 0) {
            return { true, replaceText(static_cast<uint32_t>(rebind.customOutputUnicode)) };
        }

        KeyCode outputVK = ResolveEffectiveCustomOutputVk(rebind, shiftLayerActive);

        if (outputVK == 0) {
            if (RebindCannotType(rebind)) {
                if (logHotkeyDebug) {
                    Log(std::string("[REBIND ") + platform::GetLogNames().textInput + "] Consuming char code " + std::to_string(static_cast<unsigned int>(inputChar)) +
                        " (trigger cannot type)");
                }
                return { true, 0 };
            }
            return { false, 0 };
        }

        outputVK = NormalizeModifierVkFromConfig(outputVK);

        const char32_t outputChar = ResolveRebindChar(rebind, shiftLayerActive, outputVK, preferShiftedText, Key::None);

        if (outputChar == 0) {
            if (logHotkeyDebug) {
                Log(std::string("[REBIND ") + platform::GetLogNames().textInput + "] Consuming char code " + std::to_string(static_cast<unsigned int>(inputChar)) +
                    " (output VK has no " + platform::GetLogNames().textInput + ")");
            }
            return { true, 0 };
        }

        if (logHotkeyDebug) {
            Log(std::string("[REBIND ") + platform::GetLogNames().textInput + "] Remapping char code " + std::to_string(static_cast<unsigned int>(inputChar)) + " -> " +
                std::to_string(static_cast<unsigned int>(outputChar)));
        }

        return { true, platform::game_input::SendText(event.window, outputChar, {}, &event) };
    }
    return { false, 0 };
}
