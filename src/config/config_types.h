#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

#include "config/config_defaults.h"
#include "platform/key_codes.h"
#include "platform/keyboard.h"
#include "platform/paths.h"
#include "version.h"

struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
};

enum class GradientAnimationType {
    None,
    Rotate,
    Slide,
    Wave,
    Spiral,
    Fade
};

struct GradientColorStop {
    Color color = { 0.0f, 0.0f, 0.0f };
    float position = 0.0f;
};

inline void SortGradientStops(std::vector<GradientColorStop>& stops) {
    std::stable_sort(stops.begin(), stops.end(),
                     [](const GradientColorStop& a, const GradientColorStop& b) { return a.position < b.position; });
}

struct GradientConfig {
    std::vector<GradientColorStop> gradientStops = {
        { { 0.0f, 0.0f, 0.0f }, 0.0f },
        { { 1.0f, 1.0f, 1.0f }, 1.0f },
    };
    float gradientAngle = 0.0f;

    GradientAnimationType gradientAnimation = GradientAnimationType::None;
    float gradientAnimationSpeed = 1.0f;
    bool gradientColorFade = false;
};

struct BackgroundConfig {
    std::string selectedMode = "color";
    std::string image;
    std::string imageFit = ConfigDefaults::BACKGROUND_IMAGE_FIT;
    float imageCenterScale = ConfigDefaults::BACKGROUND_IMAGE_CENTER_SCALE;
    float imageTileScale = ConfigDefaults::BACKGROUND_IMAGE_TILE_SCALE;
    int imageTileSpacing = ConfigDefaults::BACKGROUND_IMAGE_TILE_SPACING;
    Color color;

    std::vector<GradientColorStop> gradientStops;
    float gradientAngle = 0.0f;
    bool gradientFromTop = false; // Vulkan only: keeps the upside-down gradient of configs saved before it was fixed

    GradientAnimationType gradientAnimation = GradientAnimationType::None;
    float gradientAnimationSpeed = 1.0f;
    bool gradientColorFade = false;
};

struct MirrorCaptureConfig {
    int x = 0, y = 0;
    std::string relativeTo = "topLeftScreen";
};
struct MirrorRenderConfig {
    int x = 0, y = 0;
    bool useRelativePosition = false;
    float relativeX = 0.5f;
    float relativeY = 0.5f;
    float scale = 1.0f;
    bool separateScale = false;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    std::string relativeTo = "topLeftScreen";
};
struct MirrorColors {
    std::vector<Color> targetColors;
    Color output, border;
};

enum class MirrorGammaMode {
    Auto = 0,
    AssumeSRGB = 1,
    AssumeLinear = 2
};

enum class MirrorBorderType {
    Dynamic,
    Static
};

enum class MirrorBorderShape {
    Rectangle,
    Circle
};

struct MirrorBorderConfig {
    MirrorBorderType type = MirrorBorderType::Dynamic;

    int dynamicThickness = 1;
    bool vulkanUnpadded = false; // Vulkan only: keeps the old size, with no room added around the capture for the border

    MirrorBorderShape staticShape = MirrorBorderShape::Rectangle;
    Color staticColor = { 1.0f, 1.0f, 1.0f };
    int staticThickness = 2;
    int staticRadius = 0;
    int staticOffsetX = 0;
    int staticOffsetY = 0;
    int staticWidth = 0;
    int staticHeight = 0;
};

struct MirrorConfig {
    std::string name;
    int captureWidth = 50;
    int captureHeight = 50;
    // Vulkan only: keeps the old behaviour where a capture area that leaves the game frame is moved and cut to fit it
    bool clampCaptureToFrame = false;
    std::vector<MirrorCaptureConfig> input;
    MirrorRenderConfig output;
    MirrorColors colors;
    // OpenGL only: keeps the old behaviour where a fully transparent output color also hides the border
    bool hideWhenOutputTransparent = false;
    float colorSensitivity = 0.001f;
    MirrorBorderConfig border;
    int fps = 30;
    float opacity = 1.0f;
    bool rawOutput = false;
    bool colorPassthrough = false;
    bool gradientOutput = false;
    GradientConfig gradient;
    bool onlyOnMyScreen = false;
    // Inside a mirror group, multiply this mirror's own output scale by the group item's width/height %. Mirrors
    // loaded from configs written before this setting existed keep that behaviour; new mirrors use the item % alone.
    bool outputScaleAppliesInGroups = false;
    bool runtimeGrouped = false;
    std::string runtimeGroupName;
};
struct MirrorGroupItem {
    std::string mirrorId;
    bool enabled = true;
    float widthPercent = 1.0f;
    float heightPercent = 1.0f;
    int offsetX = 0;
    int offsetY = 0;
};
struct MirrorGroupConfig {
    std::string name;
    MirrorRenderConfig output;
    std::vector<MirrorGroupItem> mirrors;
};
struct ImageBackgroundConfig {
    bool enabled = false;
    Color color = { 0.0f, 0.0f, 0.0f };
    float opacity = 1.0f;
};
struct StretchConfig {
    bool enabled = false;
    int width = 0, height = 0, x = 0, y = 0;
};
struct BorderConfig {
    bool enabled = false;
    Color color = { 1.0f, 1.0f, 1.0f };
    int width = 4;
    int radius = 0;
    bool vulkanOldPlacement = false; // Vulkan only: keeps the border where older versions drew it
    bool openGlOldCorners = false;   // OpenGL only: keeps how older versions drew a radius that is too big for the overlay
};
struct ColorKeyConfig {
    Color color;
    float sensitivity = 0.05f;
    bool vulkanEncoded = false; // Vulkan images and browser overlays: keeps the old matching that this sensitivity was set for
};
struct ImageConfig {
    std::string name;
    std::string path;
    int x = 0, y = 0;
    float scale = 1.0f;
    bool relativeSizing = true;
    int width = 0;
    int height = 0;
    std::string relativeTo = "topLeftScreen";
    int crop_top = 0, crop_bottom = 0, crop_left = 0, crop_right = 0;
    bool cropToWidth = false;
    bool cropToHeight = false;
    bool enableColorKey = false;
    std::vector<ColorKeyConfig> colorKeys;
    Color colorKey;
    float colorKeySensitivity = 0.001f;
    float opacity = 1.0f;
    ImageBackgroundConfig background;
    bool pixelatedScaling = false;
    bool onlyOnMyScreen = false;
    BorderConfig border;
};
struct WindowOverlayConfig {
    std::string name;
    std::string windowTitle;
    std::string windowClass;
    std::string executableName;
    std::string windowMatchPriority = "title";
    int x = 0, y = 0;
    float scale = 1.0f;
    bool separateScale = false;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    std::string relativeTo = "topLeftScreen";
    int crop_top = 0, crop_bottom = 0, crop_left = 0, crop_right = 0;
    bool cropToWidth = false;
    bool cropToHeight = false;
    bool enableColorKey = false;
    std::vector<ColorKeyConfig> colorKeys;
    Color colorKey;
    float colorKeySensitivity = 0.001f;
    float opacity = 1.0f;
    ImageBackgroundConfig background;
    bool pixelatedScaling = false;
    bool onlyOnMyScreen = false;
    int fps = 30;
    bool fpsExact = true; // False keeps the lower rate that older versions reached for this value. Editing the value sets it.
    int searchInterval = 1000;
    std::string captureMethod = "Windows 10+"; // Capture method: "Windows 10+" (default) or "BitBlt"
    bool captureWindowFrame = false; // Keeps the old capture that includes the title bar, for overlays saved before it was removed
    bool forceUpdate = false;
    bool enableInteraction = false;
    BorderConfig border;
};
struct BrowserOverlayConfig {
    std::string name;
    std::string url = "https://example.com";
    std::string customCss;
    int browserWidth = 1280;
    int browserHeight = 720;
    int x = 0, y = 0;
    float scale = 1.0f;
    std::string relativeTo = "topLeftScreen";
    int crop_top = 0, crop_bottom = 0, crop_left = 0, crop_right = 0;
    bool cropToWidth = false;
    bool cropToHeight = false;
    bool enableColorKey = false;
    std::vector<ColorKeyConfig> colorKeys;
    float opacity = 1.0f;
    ImageBackgroundConfig background;
    bool pixelatedScaling = false;
    bool onlyOnMyScreen = false;
    int fps = 15;
    bool transparentBackground = false;
    bool muteAudio = true;
    bool hardwareAcceleration = true;
    bool allowSystemMediaKeys = true;
    bool reloadOnUpdate = false;
    int reloadInterval = 0;
    BorderConfig border;
};

struct ResolvedCrop {
    int top, bottom, left, right;
};

inline bool HasWindowOverlayCrop(const WindowOverlayConfig& overlay) {
    return overlay.crop_top > 0 || overlay.crop_bottom > 0 || overlay.crop_left > 0 || overlay.crop_right > 0 || overlay.cropToWidth ||
           overlay.cropToHeight;
}

inline ResolvedCrop ResolveCrop(int crop_top, int crop_bottom, int crop_left, int crop_right,
                                bool cropToWidth, bool cropToHeight, int sourceW, int sourceH) {
    int rt = crop_top, rb = crop_bottom, rl = crop_left, rr = crop_right;
    if (cropToHeight && sourceH > 0) rb = (std::max)(0, sourceH - crop_top - crop_bottom);
    if (cropToWidth && sourceW > 0) rr = (std::max)(0, sourceW - crop_left - crop_right);
    return { rt, rb, rl, rr };
}

enum class GameTransitionType {
    Cut,
    Bounce
};

enum class OverlayTransitionType {
    Cut
};

enum class BackgroundTransitionType {
    Cut
};

enum class EasingType {
    Linear,
    EaseOut,
    EaseIn,
    EaseInOut
};

enum class ModeSourceType {
    Mirror,
    MirrorGroup,
    Image,
    WindowOverlay,
    BrowserOverlay
};

struct ModeSourceRef {
    ModeSourceType type = ModeSourceType::Mirror;
    std::string id;
};

struct ModeConfig {
    std::string id;
    int width = 0, height = 0;
    int manualWidth = 0, manualHeight = 0;
    bool useRelativeSize = false;
    float relativeWidth = 0.5f;
    float relativeHeight = 0.5f;
    std::string widthExpr;
    std::string heightExpr;

    BackgroundConfig background;
    std::vector<ModeSourceRef> sources;
    StretchConfig stretch;

    GameTransitionType gameTransition = GameTransitionType::Cut;
    OverlayTransitionType overlayTransition = OverlayTransitionType::Cut;
    BackgroundTransitionType backgroundTransition = BackgroundTransitionType::Cut;
    int transitionDurationMs = 150;

    float easeInPower = 1.0f;
    float easeOutPower = 3.0f;
    int bounceCount = 0;
    float bounceIntensity = 0.15f;
    int bounceDurationMs = 100;
    bool relativeStretching = false;
    bool mirrorsIgnoreStretching = false; // OpenGL only: keeps the old behaviour where mirrors stretch only during transitions
    bool oldMirrorTransitions = false; // OpenGL only: keeps where older versions drew mirrors during a transition
    bool skipAnimateX = false;
    bool skipAnimateY = false;

    BorderConfig border;

    bool sensitivityOverrideEnabled = false;
    float modeSensitivity = 1.0f;
    bool separateXYSensitivity = false;
    float modeSensitivityX = 1.0f;
    float modeSensitivityY = 1.0f;

    bool slideMirrorsIn = false;
};
struct HotkeyConditions {
    std::vector<std::string> gameState;
    // False keeps the old rule: selected states do not match while no game state source is available.
    bool ignoreStatesWithoutSource = true;
    std::vector<KeyCode> exclusions;
};
struct AltSecondaryMode {
    std::vector<KeyCode> keys;
    std::string mode;
};
struct HotkeyConfig {
    std::vector<KeyCode> keys;

    std::string mainMode;
    std::string secondaryMode;
    std::vector<AltSecondaryMode> altSecondaryModes;

    HotkeyConditions conditions;
    int debounce = 100;
    bool triggerOnRelease = false; // When true, hotkey triggers on key release instead of key press
    bool cancelReleaseOnAnyKey = true; // False: another hotkey or rebind key does not cancel the release
    bool triggerOnHold = false;    // When true, hotkey activates on key press and deactivates on key release

    bool blockKeyFromGame = false;
    // False: while an SDL3 game grabs the cursor, it still gets the mouse button of this hotkey, blocked or rebound.
    bool blockGrabbedMouseButton = true;

    bool allowExitToFullscreenRegardlessOfGameState = false;

    bool HasMouseButtonAltMode() const; // Whether the last key of an alternative mode is a mouse button
};

struct SensitivityHotkeyConfig {
    std::vector<KeyCode> keys;
    float sensitivity = 1.0f;
    bool separateXY = false;
    float sensitivityX = 1.0f;
    float sensitivityY = 1.0f;
    bool toggle = false;
    HotkeyConditions conditions;
    int debounce = 100;
};
struct DebugGlobalConfig {
    bool showPerformanceOverlay = false;
    bool showProfiler = false;
    float profilerScale = 0.8f;
    bool showHotkeyDebug = false;
    bool fakeCursor = false;
    bool showTextureGrid = false;
    bool delayRenderingUntilFinished = false;
    bool virtualCameraEnabled = false;        // Output to OBS Virtual Camera driver
    int videoCacheBudgetMiB = ConfigDefaults::DEBUG_GLOBAL_VIDEO_CACHE_BUDGET_MIB;

    bool logModeSwitch = false;
    bool logAnimation = false;
    bool logHotkey = false;
    bool logObs = false;
    bool logWindowOverlay = false;
    bool logBrowserOverlay = false;
    bool logNinjabrain = false;
    bool logFileMonitor = false;
    bool logImageMonitor = false;
    bool logPerformance = false;
    bool logTextureOps = false;
    bool logGui = false;
    bool logInit = false;
    bool logCursorTextures = false;
};
struct CursorConfig {
    std::string cursorName = "";
    int cursorSize = 64;
};
struct CursorsConfig {
    bool enabled = false;
    CursorConfig title;
    CursorConfig wall;
    CursorConfig ingame;
};
struct CursorTrailConfig {
    bool enabled = ConfigDefaults::CURSOR_TRAIL_ENABLED;
    bool onlyOnMyScreen = ConfigDefaults::CURSOR_TRAIL_ONLY_ON_MY_SCREEN;
    bool onlyOnObs = ConfigDefaults::CURSOR_TRAIL_ONLY_ON_OBS;
    int lifetimeMs = ConfigDefaults::CURSOR_TRAIL_LIFETIME_MS;
    int stampSpacingPx = ConfigDefaults::CURSOR_TRAIL_STAMP_SPACING_PX;
    bool carryStampSpacing = true; // Counts the distance left over from the last frame; off in configs saved before this
    int spriteSizePx = ConfigDefaults::CURSOR_TRAIL_SPRITE_SIZE_PX;
    float tailSizeScale = ConfigDefaults::CURSOR_TRAIL_TAIL_SIZE_SCALE;
    bool useVelocitySize = ConfigDefaults::CURSOR_TRAIL_USE_VELOCITY_SIZE;
    float velocitySizeIntensity = ConfigDefaults::CURSOR_TRAIL_VELOCITY_SIZE_INTENSITY;
    Color color = { ConfigDefaults::CURSOR_TRAIL_COLOR_R, ConfigDefaults::CURSOR_TRAIL_COLOR_G, ConfigDefaults::CURSOR_TRAIL_COLOR_B };
    bool useGradient = ConfigDefaults::CURSOR_TRAIL_USE_GRADIENT;
    Color tailColor = { ConfigDefaults::CURSOR_TRAIL_TAIL_COLOR_R, ConfigDefaults::CURSOR_TRAIL_TAIL_COLOR_G, ConfigDefaults::CURSOR_TRAIL_TAIL_COLOR_B };
    float opacity = ConfigDefaults::CURSOR_TRAIL_OPACITY;
    bool linearFade = false; // Vulkan only: keeps the hard dot and the slower fade of configs saved before they matched OpenGL
    std::string blendMode = ConfigDefaults::CURSOR_TRAIL_BLEND_MODE;
    std::string spritePath = ConfigDefaults::CURSOR_TRAIL_SPRITE_PATH;
};
enum class EyeZoomOverlayDisplayMode { Manual, Fit, Stretch };

enum class EyeZoomFontSizeMode {
    Auto,
    PerSquareAuto,
    Manual
};

struct EyeZoomOverlayConfig {
    std::string name;
    std::string path;
    EyeZoomOverlayDisplayMode displayMode = EyeZoomOverlayDisplayMode::Fit;
    int manualWidth = 100;
    int manualHeight = 100;
    bool clipToZoomArea = false;
    float opacity = 1.0f;
};

struct EyeZoomConfig {
    int cloneWidth = 24;
    int overlayWidth = 12;
    int cloneHeight = 2080;
    int stretchWidth = 810;
    int windowWidth = 384;
    int windowHeight = 16384;
    int zoomAreaWidth = 0;
    int zoomAreaHeight = 0;
    bool useCustomSizePosition = false;
    int positionX = 0;
    int positionY = 0;
    EyeZoomFontSizeMode fontSizeMode = static_cast<EyeZoomFontSizeMode>(ConfigDefaults::EYEZOOM_FONT_SIZE_MODE);
    int textFontSize = 24;
    std::string textFontPath;
    int rectHeight = 24;
    bool linkRectToFont = true;
    Color gridColor1 = { 1.0f, 0.714f, 0.757f };
    float gridColor1Opacity = 1.0f;
    Color gridColor2 = { 0.678f, 0.847f, 0.902f };
    float gridColor2Opacity = 1.0f;
    Color centerLineColor = { 1.0f, 1.0f, 1.0f };
    float centerLineColorOpacity = 1.0f;
    Color textColor = { 0.0f, 0.0f, 0.0f };
    float textColorOpacity = 1.0f;
    bool slideZoomIn = false;
    bool openGlAlwaysSlideZoomIn = false; // OpenGL only: keeps sliding with slideZoomIn off, as older versions did
    bool slideMirrorsIn = false;
    int activeOverlayIndex = -1; // -1 = Default (numbered boxes), 0+ = custom overlay index
    std::vector<EyeZoomOverlayConfig> overlays;
};
struct AppearanceConfig {
    std::string theme = "Dark";
    float guiFontScale = ConfigDefaults::CONFIG_GUI_FONT_SCALE;
    std::map<std::string, Color> customColors;
};

inline constexpr const char* kKeyRebindCursorStateAny = "any";
inline constexpr const char* kKeyRebindCursorStateCursorFree = "cursor_free";
inline constexpr const char* kKeyRebindCursorStateCursorGrabbed = "cursor_grabbed";

inline std::string NormalizeKeyRebindCursorStateId(std::string cursorState) {
    std::transform(cursorState.begin(), cursorState.end(), cursorState.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    if (cursorState == kKeyRebindCursorStateCursorFree) {
        return kKeyRebindCursorStateCursorFree;
    }
    if (cursorState == kKeyRebindCursorStateCursorGrabbed) {
        return kKeyRebindCursorStateCursorGrabbed;
    }
    return kKeyRebindCursorStateAny;
}

struct KeyRebind {
    KeyCode fromKey = 0;
    KeyCode toKey = 0;
    bool enabled = true;
    std::string cursorState = kKeyRebindCursorStateAny;

    // Old behaviour kept for saved rebinds.
    bool sourceCountsForHotkeys = true; // False: a held Ctrl/Shift/Alt/Win source is not seen by key combos
    bool legacyPauseScanCode = false;   // True: a Pause output is sent with Right Ctrl's scan code
    bool scrollsAgainOnRelease = false; // True: a scroll output also scrolls when the key is let go
    void OnOutputKeyEdited() {
        sourceCountsForHotkeys = true;
        legacyPauseScanCode = false;
        scrollsAgainOnRelease = false;
    }

    bool triggerOutputDisabled = false;
    bool useCustomOutput = false;
    bool baseOutputDisabled = false;
    KeyCode customOutputVK = 0;
    KeyCode customOutputUnicode = 0;
    KeyCode customOutputScanCode = 0;
    bool baseOutputShifted = false;
    bool shiftLayerEnabled = false;
    bool shiftLayerUsesCapsLock = false;
    bool shiftLayerOutputDisabled = false;
    KeyCode shiftLayerOutputVK = 0;
    KeyCode shiftLayerOutputUnicode = 0;
    bool shiftLayerOutputShifted = false;

    bool operator==(const KeyRebind&) const = default;
};
struct KeyRebindsConfig {
    bool enabled = false;
    bool resolveRebindTargetsForHotkeys = ConfigDefaults::KEY_REBINDS_RESOLVE_REBIND_TARGETS_FOR_HOTKEYS;
    bool allowSystemAltTab = ConfigDefaults::KEY_REBINDS_ALLOW_SYSTEM_ALT_TAB;
    int indicatorMode = ConfigDefaults::KEY_REBINDS_INDICATOR_MODE;
    int indicatorPosition = ConfigDefaults::KEY_REBINDS_INDICATOR_POSITION;
    bool indicatorTopLeftAtBottomRight = false; // Vulkan only: keeps "Top Left" where older versions drew it
    std::string indicatorImageEnabled;
    std::string indicatorImageDisabled;
    bool allowSystemAltF4 = ConfigDefaults::KEY_REBINDS_ALLOW_SYSTEM_ALT_F4;
    bool suppressCapsLockToggle = ConfigDefaults::KEY_REBINDS_SUPPRESS_CAPS_LOCK_TOGGLE;
    std::vector<KeyCode> toggleHotkey = {};
    // How the Keyboard Layout window is drawn. None of it changes what a key does.
    float layoutScale = 1.35f;
    int layoutPhysicalKeys = 0; // 0 = Auto, 1 = ANSI, 2 = ISO
    int layoutKeyLabels = 0;    // 0 = System, 1 = QWERTY
    std::vector<KeyCode> layoutExtraKeys;
    std::vector<KeyRebind> rebinds;
};

inline bool IsKeyRebindMouseButtonVk(KeyCode vk) {
    return vk == Key::MouseLeft || vk == Key::MouseRight || vk == Key::MouseMiddle || vk == Key::MouseX1 || vk == Key::MouseX2;
}

inline bool IsKeyRebindMouseWheelPseudoVk(KeyCode vk) {
    return vk == Key::ScrollUp || vk == Key::ScrollDown;
}

inline bool IsKeyRebindMouseLikeVk(KeyCode vk) {
    return IsKeyRebindMouseButtonVk(vk) || IsKeyRebindMouseWheelPseudoVk(vk);
}

inline bool IsKeyRebindModifierVk(KeyCode vk) {
    return vk == Key::Control || vk == Key::LeftControl || vk == Key::RightControl || vk == Key::Shift || vk == Key::LeftShift || vk == Key::RightShift ||
           vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt || vk == Key::LeftSuper || vk == Key::RightSuper;
}

inline KeyCode NormalizeKeyRebindModifierVkFromConfig(KeyCode vk, ScanCode scanCodeWithFlags = 0) {
    const ScanCode scanLow = scanCodeWithFlags & 0xFF;
    const bool isExtended = (scanCodeWithFlags & 0xFF00) != 0;

    switch (vk) {
    case Key::Shift:
        if (scanLow == 0x36) return Key::RightShift;
        return Key::LeftShift;
    case Key::Control:
        return isExtended ? Key::RightControl : Key::LeftControl;
    case Key::Alt:
        return isExtended ? Key::RightAlt : Key::LeftAlt;
    default:
        return vk;
    }
}

inline KeyCode ResolveKeyRebindModifierVkFromScanCode(ScanCode scanCodeWithFlags) {
    const ScanCode scanLow = scanCodeWithFlags & 0xFF;
    if (scanLow == 0) return 0;

    KeyCode mappedVk = platform::ScanCodeToKey(scanCodeWithFlags);
    if (mappedVk == 0 && (scanCodeWithFlags & 0xFF00) != 0) {
        mappedVk = platform::ScanCodeToKey(scanLow);
    }
    if (mappedVk != 0) {
        mappedVk = NormalizeKeyRebindModifierVkFromConfig(mappedVk, scanCodeWithFlags);
    }
    if (!IsKeyRebindModifierVk(mappedVk)) {
        return 0;
    }
    return mappedVk;
}

inline bool IsKeyRebindModifierScanCode(ScanCode scanCodeWithFlags) {
    return ResolveKeyRebindModifierVkFromScanCode(scanCodeWithFlags) != 0;
}

inline bool IsKeyRebindConsumeOnly(const KeyRebind& rebind) {
    return rebind.enabled && rebind.fromKey != 0 && rebind.toKey == 0;
}

inline bool IsKeyRebindTriggerOutputDisabled(const KeyRebind& rebind) {
    return !IsKeyRebindConsumeOnly(rebind) && rebind.triggerOutputDisabled;
}

inline bool DoesKeyRebindTriggerCannotType(const KeyRebind& rebind) {
    if (IsKeyRebindTriggerOutputDisabled(rebind)) {
        return false;
    }

    KeyCode triggerVk = rebind.toKey;
    if (triggerVk == 0) triggerVk = rebind.fromKey;
    if (triggerVk == 0) return false;

    ScanCode triggerScan = (rebind.useCustomOutput && rebind.customOutputScanCode != 0)
        ? static_cast<ScanCode>(rebind.customOutputScanCode)
        : platform::KeyToScanCode(triggerVk);

    if (triggerScan != 0 && (triggerScan & 0xFF00) == 0) {
        const ScanCode vkScan = platform::KeyToScanCode(triggerVk);
        if ((vkScan & 0xFF00) != 0 && ((vkScan & 0xFF) == (triggerScan & 0xFF))) {
            triggerScan = vkScan;
        }
    }

    // A custom 0x1D on Pause can still type: it used to read as part of Pause's own E1 1D, not as Ctrl.
    if (triggerVk == Key::Pause && triggerScan == (kLegacyPauseScanCode & 0xFF)) return false;

    if (IsKeyRebindModifierVk(triggerVk) || IsKeyRebindModifierScanCode(triggerScan)) return true;
    if (IsKeyRebindMouseLikeVk(triggerVk)) return true;

    switch (triggerVk) {
    case Key::Backspace:
    case Key::CapsLock:
    case Key::Delete:
    case Key::Home:
    case Key::Insert:
    case Key::End:
    case Key::PageUp:
    case Key::PageDown:
        return true;
    default:
        return false;
    }
}

inline bool SyncKeyRebindUseCustomOutput(KeyRebind& rebind) {
    const bool desiredUseCustomOutput = rebind.customOutputVK != 0 || rebind.customOutputUnicode != 0 || rebind.customOutputScanCode != 0;
    if (rebind.useCustomOutput == desiredUseCustomOutput) {
        return false;
    }
    rebind.useCustomOutput = desiredUseCustomOutput;
    return true;
}

inline bool SanitizeKeyRebindTypedOutputsForCannotTypeTrigger(KeyRebind& rebind) {
    if (!DoesKeyRebindTriggerCannotType(rebind)) {
        return false;
    }

    bool changed = false;
    auto clearBool = [&](bool& value) {
        if (value) {
            value = false;
            changed = true;
        }
    };
    auto clearDword = [&](KeyCode& value) {
        if (value != 0) {
            value = 0;
            changed = true;
        }
    };

    clearBool(rebind.baseOutputDisabled);
    clearDword(rebind.customOutputVK);
    clearDword(rebind.customOutputUnicode);
    clearBool(rebind.baseOutputShifted);
    clearBool(rebind.shiftLayerEnabled);
    clearBool(rebind.shiftLayerUsesCapsLock);
    clearBool(rebind.shiftLayerOutputDisabled);
    clearDword(rebind.shiftLayerOutputVK);
    clearDword(rebind.shiftLayerOutputUnicode);
    clearBool(rebind.shiftLayerOutputShifted);

    if (SyncKeyRebindUseCustomOutput(rebind)) {
        changed = true;
    }

    return changed;
}

inline bool SanitizeKeyRebindsForCannotTypeTriggers(KeyRebindsConfig& config) {
    bool changed = false;
    for (KeyRebind& rebind : config.rebinds) {
        if (SanitizeKeyRebindTypedOutputsForCannotTypeTrigger(rebind)) {
            changed = true;
        }
    }
    return changed;
}

// NinjabrainBot overlay.
struct NinjabrainColumn {
    std::string id;
    std::string header;
    bool show = true;
    int staticWidth = 0;
};

constexpr float kNinjabrainOverlayBaseFontSize = 64.0f;
constexpr float kNinjabrainOverlayScaleMin = 0.05f;
constexpr float kNinjabrainOverlayScaleMax = 1.0f;
constexpr float kNinjabrainInfoMessagesFontSizeMinPx = 12.0f;
constexpr float kNinjabrainInfoMessagesFontSizeMaxPx = 160.0f;
constexpr float kNinjabrainInfoMessagesIconSizeMinPx = 8.0f;
constexpr float kNinjabrainInfoMessagesIconSizeMaxPx = 160.0f;
constexpr float kNinjabrainInfoMessagesIconLineRatio = 1.2f * 0.82f;
// The info message sizes are stored as ratios of the scaled base font (and the icon as a ratio of the info font),
// so these limits cover every pixel size the sliders can pick at any overlay scale.
constexpr float kNinjabrainInfoMessagesFontScaleMin =
    kNinjabrainInfoMessagesFontSizeMinPx / (kNinjabrainOverlayBaseFontSize * kNinjabrainOverlayScaleMax);
constexpr float kNinjabrainInfoMessagesFontScaleMax =
    kNinjabrainInfoMessagesFontSizeMaxPx / (kNinjabrainOverlayBaseFontSize * kNinjabrainOverlayScaleMin);
constexpr float kNinjabrainInfoMessagesIconScaleMin =
    kNinjabrainInfoMessagesIconSizeMinPx / (kNinjabrainOverlayBaseFontSize * kNinjabrainOverlayScaleMax *
                                            kNinjabrainInfoMessagesFontScaleMax * kNinjabrainInfoMessagesIconLineRatio);
constexpr float kNinjabrainInfoMessagesIconScaleMax = kNinjabrainInfoMessagesIconSizeMaxPx;
constexpr float kNinjabrainOverlayPaddingMax = 300.0f;

struct NinjabrainOverlayConfig {
    bool enabled = false;
    int x = 4;
    int y = -5;
    std::string relativeTo = "bottomLeftScreen";
    std::string customFontPath = ConfigDefaults::CONFIG_FONT_PATH;
    std::string apiBaseUrl = ConfigDefaults::CONFIG_NINJABRAIN_API_BASE_URL;
    bool fontAntialiasing = true;
    bool bgEnabled = true;
    float bgOpacity = 1.0f;
    Color bgColor = { 0.2157f, 0.2353f, 0.2588f, 1.0f };
    std::string layoutStyle = "compact";
    std::string titleText = "Ninjabrain Bot";
    bool showTitleBar = false;
    bool showWindowControls = false;
    bool showThrowDetails = true;
    bool showDirectionToStronghold = true;
    bool staticColumnWidths = true;
    bool showSeparators = true;
    bool showRowStripes = true;
    int borderWidth = 0;
    float borderRadius = 0.0f;
    float cornerRadius = 0.0f;
    Color headerFillColor = { 0.1765f, 0.1961f, 0.2196f, 1.0f };
    std::string coordsDisplay = "chunk";
    Color chromeColor = { 0.1804f, 0.2000f, 0.2392f, 1.0f };
    Color borderColor = { 0.2784f, 0.2902f, 0.3098f, 1.0f };
    Color dividerColor = { 0.1647f, 0.1804f, 0.1961f, 1.0f };
    Color headerDividerColor = { 0.1294f, 0.1451f, 0.1608f, 1.0f };
    Color accentColor = { 0.0f, 1.0f, 0.0f, 1.0f };
    Color buttonColor = { 0.2314f, 0.2588f, 0.3020f, 1.0f };
    int outlineWidth = 0;
    Color outlineColor = { 0.0f, 0.0f, 0.0f, 0.8627f };
    Color textColor = { 0.8980f, 0.8980f, 0.8980f, 1.0f };
    Color dataColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    Color titleTextColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    Color throwsTextColor = { 0.7529f, 0.7529f, 0.7529f, 1.0f };
    Color divineTextColor = { 0.8980f, 0.8980f, 0.8980f, 1.0f };
    Color versionTextColor = { 0.7608f, 0.7608f, 0.7608f, 1.0f };
    Color throwsBackgroundColor = { 0.2000f, 0.2196f, 0.2392f, 1.0f };
    Color coordPositiveColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    Color coordNegativeColor = { 1.0f, 0.4510f, 0.4510f, 1.0f };
    Color certaintyColor = { 0.0f, 0.8078f, 0.1608f, 1.0f };
    Color certaintyMidColor = { 1.0f, 1.0f, 0.0f, 1.0f };
    Color certaintyLowColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    Color subpixelPositiveColor = { 0.4588f, 0.8000f, 0.4235f, 1.0f };
    Color subpixelNegativeColor = { 0.8000f, 0.4314f, 0.4471f, 1.0f };
    std::vector<std::string> allowedModes;
    float overlayOpacity = 1.0f;
    float overlayScale = 0.56f;
    bool onlyOnMyScreen = false;
    bool onlyOnObs = false;
    bool hideIfStale = false;
    int hideIfStaleDelaySeconds = 30;
    bool showEyeOverlay = true;
    int shownPredictions = 5;
    bool showAllPreds = false;
    bool alwaysShow = false;
    int angleDisplay = 1;
    float rowSpacing = 4.0f;
    float colSpacing = 36.0f;
    float sidePadding = 20.0f;
    std::string sectionLayoutMode = "flow";
    float contentPaddingTop = 0.0f;
    float contentPaddingBottom = 0.0f;
    float resultsMarginLeft = 0.0f;
    float resultsMarginRight = 0.0f;
    float resultsMarginTop = 0.0f;
    float resultsMarginBottom = 0.0f;
    float resultsHeaderPaddingY = 2.0f;
    float resultsColumnGap = 0.0f;
    std::string resultsAnchor = "topLeft";
    float resultsOffsetX = 0.0f;
    float resultsOffsetY = 0.0f;
    int resultsDrawOrder = 0;
    std::string informationMessagesPlacement = "middle";
    float informationMessagesFontScale = 1.0f;
    float informationMessagesMinWidth = 420.0f;
    float informationMessagesMarginLeft = 0.0f;
    float informationMessagesMarginRight = 0.0f;
    float informationMessagesMarginTop = 0.0f;
    float informationMessagesMarginBottom = 0.0f;
    float informationMessagesIconTextMargin = 8.0f;
    float informationMessagesIconScale = 1.0f;
    std::string informationMessagesAnchor = "topLeft";
    float informationMessagesOffsetX = 0.0f;
    float informationMessagesOffsetY = 0.0f;
    int informationMessagesDrawOrder = 1;
    float throwsMarginLeft = 0.0f;
    float throwsMarginRight = 0.0f;
    float throwsMarginTop = 4.0f;
    float throwsMarginBottom = 0.0f;
    float throwsHeaderPaddingY = 3.0f;
    float throwsRowPaddingY = 3.0f;
    int eyeThrowRows = 3;
    std::string throwsAnchor = "topLeft";
    float throwsOffsetX = 0.0f;
    float throwsOffsetY = 0.0f;
    int throwsDrawOrder = 2;
    float failureMarginLeft = 0.0f;
    float failureMarginRight = 0.0f;
    float failureMarginTop = 0.0f;
    float failureMarginBottom = 0.0f;
    float failureLineGap = 8.0f;
    std::string failureAnchor = "topLeft";
    float failureOffsetX = 0.0f;
    float failureOffsetY = 0.0f;
    int failureDrawOrder = 0;
    float blindMarginLeft = 0.0f;
    float blindMarginRight = 0.0f;
    float blindMarginTop = 0.0f;
    float blindMarginBottom = 0.0f;
    float blindLineGap = 8.0f;
    std::string blindAnchor = "topLeft";
    float blindOffsetX = 0.0f;
    float blindOffsetY = 0.0f;
    int blindDrawOrder = 0;
    bool alwaysShowBoat = false;
    bool showBoatStateInTopBar = false;
    float boatStateSize = 64.0f;
    float boatStateMarginRight = 8.0f;
    std::vector<NinjabrainColumn> columns = {
        {"coords", "Chunk", true},
        {"certainty", "%",        true},
        {"distance", "Dist.", true},
        {"nether", "Nether", true},
        {"angle", "Angle", true},
    };
};
struct Config {
    int configVersion = GetConfigVersion();
    std::vector<MirrorConfig> mirrors;
    std::vector<MirrorGroupConfig> mirrorGroups;
    std::vector<ImageConfig> images;
    std::vector<WindowOverlayConfig> windowOverlays;
    std::vector<BrowserOverlayConfig> browserOverlays;
    std::vector<ModeConfig> modes;
    std::vector<HotkeyConfig> hotkeys;
    std::vector<SensitivityHotkeyConfig> sensitivityHotkeys;
    EyeZoomConfig eyezoom;
    std::string defaultMode = "fullscreen";
    DebugGlobalConfig debug;
    std::vector<KeyCode> guiHotkey = ConfigDefaults::GetDefaultGuiHotkey();
    std::vector<KeyCode> borderlessHotkey = {};
    bool autoBorderless = false;
    std::vector<KeyCode> imageOverlaysHotkey = {};
    std::vector<KeyCode> windowOverlaysHotkey = {};
    std::vector<KeyCode> ninjabrainOverlayHotkey = {};
    CursorsConfig cursors;
    CursorTrailConfig cursorTrail;
    std::string fontPath = platform::GetDefaultFontPath();
    std::string lang = "en";
    int fpsLimit = 0;
    bool fpsLimitOnVulkan = true; // False for a limit saved when it had no effect on Vulkan
    int fpsLimitSleepThreshold = 1000;
    MirrorGammaMode mirrorGammaMode = MirrorGammaMode::Auto;
    // Useful if a specific overlay/driver hook layer is unstable when chained.
    bool disableHookChaining = false;
    bool allowCursorEscape = false;
    bool confineCursor = false;
    float mouseSensitivity = 1.0f;
    int windowsMouseSpeed = 0;                              // Windows mouse speed override (0 = disabled, 1-20 = override)
    int trackingSpeed = 0;                                  // The same for macOS (0 = disabled, 1-10 = steps of System Settings)
    bool hideAnimationsInGame = false;
    bool captureFakeCursor = ConfigDefaults::CONFIG_CAPTURE_FAKE_CURSOR;
    bool limitCaptureFramerate = ConfigDefaults::CONFIG_LIMIT_CAPTURE_FRAMERATE;
    int obsFramerate = ConfigDefaults::CONFIG_OBS_FRAMERATE;
    KeyRebindsConfig keyRebinds;
    AppearanceConfig appearance;
    bool useSystemKeyRepeat = ConfigDefaults::CONFIG_USE_SYSTEM_KEY_REPEAT;
    int keyRepeatStartDelay = ConfigDefaults::CONFIG_KEY_REPEAT_START_DELAY;
    int keyRepeatDelay = ConfigDefaults::CONFIG_KEY_REPEAT_DELAY;
    bool keyRepeatLegacyAuto = false; // Auto means the FilterKeys timing when only the other value is set
    bool basicModeEnabled = false;
    bool restoreWindowedModeOnFullscreenExit = ConfigDefaults::CONFIG_RESTORE_WINDOWED_MODE_ON_FULLSCREEN_EXIT;
    bool disableFullscreenPrompt = false;
    bool disableConfigurePrompt = false;
    int startupIndicatorMode = ConfigDefaults::STARTUP_INDICATOR_MODE;
    std::string startupIndicatorImagePath = ConfigDefaults::STARTUP_INDICATOR_IMAGE_PATH;
    float startupIndicatorScale = ConfigDefaults::STARTUP_INDICATOR_SCALE;
    NinjabrainOverlayConfig ninjabrainOverlay;
};

inline bool SanitizeConfigKeyRebindsForCannotTypeTriggers(Config& config) {
    return SanitizeKeyRebindsForCannotTypeTriggers(config.keyRebinds);
}

inline constexpr const char* kDefaultProfileName = "Default";
inline constexpr float kDefaultProfileColor[3] = { 0.4f, 0.8f, 0.4f };

struct ProfileSectionSelection {
    bool modes = true;
    bool mirrors = true;
    bool images = true;
    bool windowOverlays = true;
    bool browserOverlays = true;
    bool ninjabrainOverlay = true;
    bool hotkeys = true;
    bool inputsMouse = true;
    bool captureWindow = true;
    bool settings = true;
    bool appearance = true;

    bool operator==(const ProfileSectionSelection&) const = default;
};

struct ProfileMetadata {
    std::string name;
    float color[3] = { kDefaultProfileColor[0], kDefaultProfileColor[1], kDefaultProfileColor[2] };
    ProfileSectionSelection sections;
    // Set when neither the profile file nor profiles.toml could say which sections the profile owns. The active profile
    // keeps the guess for the session, and sectionsOnDisk holds what profiles.toml says once it can be read.
    bool sectionsGuessed = false;
    ProfileSectionSelection sectionsOnDisk;
};

struct ProfilesConfig {
    std::string activeProfile = kDefaultProfileName;
    std::vector<ProfileMetadata> profiles;
};

extern ProfilesConfig g_profilesConfig;

bool IsValidProfileName(const std::string& name);
// Ignores case, like the file system. exceptName is the profile that is being renamed. GUI thread only.
bool IsProfileNameTaken(const std::string& name, const std::string& exceptName = std::string());
void SaveProfile(const std::string& name);
bool LoadProfile(const std::string& name);
bool SwitchProfile(const std::string& newProfileName);
void ApplyProfileFields(const Config& src, Config& dst);
void ApplyProfileFields(const Config& src, Config& dst, const ProfileSectionSelection& sections);
bool LoadProfilesConfig();
// Names config.toml, profiles.toml or the active profile when it cannot be read right now, for example because another
// program has it open. Empty when LoadConfig would not have to wait.
std::string FindHeldConfigFile();
void SaveProfilesConfig();
bool EnsureProfilesConfigReady();
bool CreateNewProfile(const std::string& name);
bool DuplicateProfile(const std::string& srcName, const std::string& dstName);
bool DeleteProfile(const std::string& name);
bool RenameProfile(const std::string& oldName, const std::string& newName);
bool UpdateProfileMetadata(const std::string& currentName, const std::string& newName, const float color[3],
                           const ProfileSectionSelection& sections);
bool SaveProfileSnapshot(const std::string& name, const Config& configSnapshot);
// outTracked tells a removed or renamed profile from a failed write. processExiting: see SaveConfigImmediate.
bool SaveProfileSnapshotIfTracked(const std::string& name, const Config& configSnapshot, bool* outTracked = nullptr,
                                  bool processExiting = false);
bool MigrateToProfiles();
