#include "platform/ui_support.h"

namespace platform {

const UiFeatures& GetUiFeatures() {
    static const UiFeatures features = [] {
        UiFeatures result{ .trackingSpeed = true, .superInHotkeys = true };
        if (__builtin_available(macOS 12.3, *)) result.windowOverlays = true; // The first with ScreenCaptureKit
        return result;
    }();
    return features;
}

std::span<const TextOverride> GetTextOverrides() {
    static constexpr TextOverride kOverrides[] = {
        { "browser.status_webview_failed", "browser.status_webview_failed.macos" },
        { "font.section.system", "font.section.system.macos" },
        { "hotkeys.bind_hotkey.ignored_inputs", "hotkeys.bind_hotkey.ignored_inputs.macos" },
        { "inputs.tooltip.key_repeat_delay", "inputs.tooltip.key_repeat_delay.macos" },
        { "inputs.tooltip.key_repeat_start_delay", "inputs.tooltip.key_repeat_start_delay.macos" },
        { "inputs.tooltip.physical_layout", "inputs.tooltip.physical_layout.macos" },
        { "settings.capture_fake_cursor_overlay", "settings.capture_fake_cursor_overlay.macos" },
        { "settings.tooltip.capture_fake_cursor", "settings.tooltip.capture_fake_cursor.macos" },
        { "settings.tooltip.limit_capture_framerate", "settings.tooltip.limit_capture_framerate.macos" },
        { "settings.tooltip.virtual_camera", "settings.tooltip.virtual_camera.macos" },
        { "settings.virtual.camera_not_installed", "settings.virtual.camera_not_installed.macos" },
        { "tooltip.font", "tooltip.font.macos" },
        { "tooltip.fps_limit.advanced", "tooltip.fps_limit.advanced.macos" },
        { "window.overlays_match_priority_title_executable", "window.overlays_match_priority_title_executable.macos" },
        { "window.status_failed", "window.status_failed.macos" },
        { "window.tooltip_match_priority", "window.tooltip_match_priority.macos" },
    };
    return kOverrides;
}

// The macOS build bundles no library that the Windows build lacks.
std::span<const LicenseText> GetPlatformLicenses() { return {}; }

} // namespace platform
