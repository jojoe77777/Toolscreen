#include "gui.h"
#include "gui_internal.h"
#include "imgui_internal.h"
#include "common/font_assets.h"
#include "config/config_toml.h"
#include "common/mode_dimensions.h"
#include "features/fake_cursor.h"
#include "imgui_cache.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_win32.h"
#include "imgui_input_queue.h"
#include "imgui_stdlib.h"
#include "runtime/logic_thread.h"
#include "render/mirror_thread.h"
#include "common/profiler.h"
#include "render/obs_thread.h"
#include "render/render.h"
#include "render/render_backend.h"
#include "render/vulkan/vulkan_renderer.h"
#include "render/background_fit_layout.h"
#include "platform/resource.h"
#include <nlohmann/json.hpp>
#include "common/i18n.h"
#include "third_party/stb_image.h"
#include "common/utils.h"
#include "features/browser_overlay.h"
#include "features/ninjabrain_client.h"
#include "features/virtual_camera.h"
#include "features/window_overlay.h"
#include "hooks/input_hook.h"

#include <GL/glew.h>
#include <ShlObj.h>
#include <shellapi.h>
#include <Shlwapi.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <commdlg.h>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <optional>
#include <set>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <unordered_map>
#include <winhttp.h>
#include <windowsx.h>

#pragma comment(lib, "Shlwapi.lib")
#pragma comment(lib, "Winhttp.lib")

static constexpr const wchar_t* DISCORD_URL = L"https://discord.gg/A2v6bCJg6K";

void ApplyKeyRepeatSettings();
bool ContainsTextIgnoreCase(std::string_view haystack, std::string_view needle);
void RecordConfigSearchSectionInteractionRect(const char* id);

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
bool ConsumeGuiTestConfigSearchQueryRequest(std::string& outQuery);
#endif

extern std::atomic<bool> g_gameWindowActive;

static constexpr float spinnerHoldDelay = 0.2f;
static constexpr float spinnerHoldInterval = 0.01f;

ImFont* g_keyboardLayoutPrimaryFont = nullptr;
ImFont* g_keyboardLayoutSecondaryFont = nullptr;

#define SliderFloat SliderFloatDoubleClickInput
#define SliderInt SliderIntDoubleClickInput

// This function MUST be defined before the JSON serialization functions that call it
EyeZoomConfig GetDefaultEyeZoomConfig() { return GetDefaultEyeZoomConfigFromEmbedded(); }

extern std::string s_hoveredMirrorName;
extern std::string s_draggedMirrorName;
extern bool s_isMirrorDragging;

namespace {

const char* s_forcedSettingsTopTabLabel = nullptr;
const char* s_forcedSettingsNestedTabLabel = nullptr;
const char* s_forcedSettingsInputsSubTabLabel = nullptr;

struct SettingsTopTabBounceState {
    std::string activeLabel;
    double animationStartTime = 0.0;
    bool initialized = false;
};

SettingsTopTabBounceState s_settingsTopTabBounceState;

constexpr float kSettingsTopTabBounceDurationSeconds = 1.0f;
constexpr float kSettingsTopTabBounceOvershoot = 0.0f;
constexpr float kSettingsTopTabBounceMinOffset = 0.0f;
constexpr float kSettingsTopTabBounceLineHeightScale = 0.0f;

enum class FontPickerOptionSection {
    Special,
    Bundled,
    System,
};

struct FontPickerOption {
    std::string path;
    const char* labelKey = nullptr;
    std::string label;
    FontPickerOptionSection section = FontPickerOptionSection::Bundled;
};

struct FontPickerUiState {
    std::string lastSeenPath;
    bool editingCustom = false;
    std::string customPath;
    std::string customPathDisplay;
    bool editingCustomPathInput = false;
    std::string searchQuery;
    bool comboOpen = false;
    bool focusSearch = false;
};

FontPickerUiState s_mainGuiFontPickerState;
FontPickerUiState s_eyeZoomFontPickerState;
FontPickerUiState s_ninjabrainFontPickerState;

struct ConfigGuiSearchState {
    std::string query;
    std::string lastResolvedQuery;
    bool lastResolvedBasicModeEnabled = false;
    bool focusInput = false;
    bool initialized = false;
};

ConfigGuiSearchState s_configGuiSearchState;

enum class ConfigTopTabId {
    BasicGeneral,
    BasicOther,
    Supporters,
    Modes,
    Overlays,
    Hotkeys,
    Inputs,
    Settings,
    Appearance,
    Misc,
};

enum class ConfigNestedTabId {
    None,
    Mirrors,
    Images,
    WindowOverlays,
    BrowserOverlays,
    Ninjabrain,
};

enum class ConfigInputsSubTabId {
    None,
    Mouse,
    Keyboard,
};

struct ConfigGuiSearchMatch {
    ConfigTopTabId topTab = ConfigTopTabId::Modes;
    ConfigNestedTabId nestedTab = ConfigNestedTabId::None;
    ConfigInputsSubTabId inputsSubTab = ConfigInputsSubTabId::None;
};

std::string GetProfileButtonGlyph(const std::string& profileName) {
    if (profileName.empty()) {
        return "P";
    }

    const std::wstring wideName = Utf8ToWide(profileName);
    if (wideName.empty()) {
        return "P";
    }

    return WideToUtf8(wideName.substr(0, 1));
}

float ComputeSettingsTopTabBounceOffsetY() {
    if (!s_settingsTopTabBounceState.initialized) {
        return 0.0f;
    }

    const float startOffset =
        (std::max)(kSettingsTopTabBounceMinOffset, ImGui::GetTextLineHeightWithSpacing() * kSettingsTopTabBounceLineHeightScale);
    if (startOffset <= 0.0f || kSettingsTopTabBounceDurationSeconds <= 0.0f) {
        return 0.0f;
    }

    const float elapsedSeconds = static_cast<float>(ImGui::GetTime() - s_settingsTopTabBounceState.animationStartTime);
    if (elapsedSeconds <= 0.0f) {
        return startOffset;
    }

    const float progress = (std::clamp)(elapsedSeconds / kSettingsTopTabBounceDurationSeconds, 0.0f, 1.0f);
    if (progress >= 1.0f) {
        return 0.0f;
    }

    const float t = progress - 1.0f;
    const float c1 = kSettingsTopTabBounceOvershoot;
    const float c3 = c1 + 1.0f;
    const float eased = 1.0f + c3 * t * t * t + c1 * t * t;
    return startOffset * (1.0f - eased);
}

void ApplySettingsTopTabBounceAnimation(const char* label) {
    if (label == nullptr || label[0] == '\0') {
        return;
    }

    if (!s_settingsTopTabBounceState.initialized) {
        s_settingsTopTabBounceState.activeLabel = label;
        s_settingsTopTabBounceState.initialized = true;
        return;
    }

    if (s_settingsTopTabBounceState.activeLabel != label) {
        s_settingsTopTabBounceState.activeLabel = label;
        s_settingsTopTabBounceState.animationStartTime = ImGui::GetTime();
    }

    const float offsetY = ComputeSettingsTopTabBounceOffsetY();
    if (std::fabs(offsetY) > 0.01f) {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offsetY);
    }
}


ImVec2 GetSettingsGuiCenterPosition() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (viewport != nullptr) {
        return ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f);
    }

    const ImGuiIO& io = ImGui::GetIO();
    return ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
}

ImVec2 GetSettingsModalCenterPosition() {
    const ImVec2 windowPos = ImGui::GetWindowPos();
    const ImVec2 windowSize = ImGui::GetWindowSize();
    if (windowSize.x > 0.0f && windowSize.y > 0.0f) {
        return ImVec2(windowPos.x + windowSize.x * 0.5f, windowPos.y + windowSize.y * 0.5f);
    }

    return GetSettingsGuiCenterPosition();
}

void SetNextSettingsModalCentered(ImGuiCond condition = ImGuiCond_Always) {
    ImGui::SetNextWindowPos(GetSettingsModalCenterPosition(), condition, ImVec2(0.5f, 0.5f));
}

    std::string_view TrimSearchQuery(std::string_view value) {
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())) != 0) {
            value.remove_prefix(1);
        }
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
            value.remove_suffix(1);
        }
        return value;
    }

    // Terms after this one keep a page visible, but the search first opens a page that matches without them.
    constexpr std::string_view kSearchDetails = "\x01";
    bool s_searchDetailsCount = true;

    bool MatchesSearchTerms(std::string_view query, std::initializer_list<std::string_view> searchTerms) {
        query = TrimSearchQuery(query);
        while (!query.empty()) {
            size_t separator = 0;
            while (separator < query.size() && std::isspace(static_cast<unsigned char>(query[separator])) == 0) {
                ++separator;
            }

            const std::string_view token = query.substr(0, separator);
            bool tokenMatched = false;
            for (const std::string_view searchTerm : searchTerms) {
                if (searchTerm.empty()) {
                    continue;
                }
                if (searchTerm == kSearchDetails) {
                    if (!s_searchDetailsCount) {
                        break;
                    }
                    continue;
                }
                if (ContainsTextIgnoreCase(searchTerm, token)) {
                    tokenMatched = true;
                    break;
                }
            }

            if (!tokenMatched) {
                return false;
            }

            query.remove_prefix(separator);
            while (!query.empty() && std::isspace(static_cast<unsigned char>(query.front())) != 0) {
                query.remove_prefix(1);
            }
        }

        return true;
    }

    bool MatchesConfigTopTabCategorySearch(ConfigTopTabId topTab, std::string_view query) {
        switch (topTab) {
        case ConfigTopTabId::BasicGeneral:
            return MatchesSearchTerms(query, { trc("tabs.general"), "general" });
        case ConfigTopTabId::BasicOther:
            return MatchesSearchTerms(query, { trc("tabs.other"), trc("tabs.settings"), "other", "settings" });
        case ConfigTopTabId::Supporters:
            return MatchesSearchTerms(query, { trc("tabs.supporters"), "supporters", "supporter", "support" });
        case ConfigTopTabId::Modes:
            return MatchesSearchTerms(query, { trc("tabs.modes"), "mode", "modes" });
        case ConfigTopTabId::Overlays:
            return MatchesSearchTerms(query, { trc("label.overlays"), "overlay", "overlays" });
        case ConfigTopTabId::Hotkeys:
            return MatchesSearchTerms(query, { trc("tabs.hotkeys"), "hotkey", "hotkeys" });
        case ConfigTopTabId::Inputs:
            return MatchesSearchTerms(query, { trc("tabs.inputs"), "input", "inputs" });
        case ConfigTopTabId::Settings:
            return MatchesSearchTerms(query, { trc("tabs.other"), trc("tabs.settings"), "other", "settings" });
        case ConfigTopTabId::Appearance:
            return MatchesSearchTerms(query, { trc("tabs.appearance"), "appearance", "theme", "themes" });
        case ConfigTopTabId::Misc:
            return MatchesSearchTerms(query, { trc("tabs.misc"), "misc" });
        }

        return false;
    }

    const char* GetConfigTopTabLabel(ConfigTopTabId topTab) {
        switch (topTab) {
        case ConfigTopTabId::BasicGeneral:
            return trc("tabs.general");
        case ConfigTopTabId::BasicOther:
            return trc("tabs.other");
        case ConfigTopTabId::Supporters:
            return trc("tabs.supporters");
        case ConfigTopTabId::Modes:
            return trc("tabs.modes");
        case ConfigTopTabId::Overlays:
            return trc("label.overlays");
        case ConfigTopTabId::Hotkeys:
            return trc("tabs.hotkeys");
        case ConfigTopTabId::Inputs:
            return trc("tabs.inputs");
        case ConfigTopTabId::Settings:
            return trc("tabs.other");
        case ConfigTopTabId::Appearance:
            return trc("tabs.appearance");
        case ConfigTopTabId::Misc:
            return trc("tabs.misc");
        }

        return "";
    }

    const char* GetConfigNestedTabLabel(ConfigNestedTabId nestedTab) {
        switch (nestedTab) {
        case ConfigNestedTabId::None:
            return nullptr;
        case ConfigNestedTabId::Mirrors:
            return trc("tabs.mirrors");
        case ConfigNestedTabId::Images:
            return trc("tabs.images");
        case ConfigNestedTabId::WindowOverlays:
            return trc("tabs.window_overlays");
        case ConfigNestedTabId::BrowserOverlays:
            return trc("tabs.browser_overlays");
        case ConfigNestedTabId::Ninjabrain:
            return trc("ninjabrain.title");
        }

        return nullptr;
    }

    const char* GetConfigInputsSubTabLabel(ConfigInputsSubTabId inputsSubTab) {
        switch (inputsSubTab) {
        case ConfigInputsSubTabId::None:
            return nullptr;
        case ConfigInputsSubTabId::Mouse:
            return trc("inputs.mouse");
        case ConfigInputsSubTabId::Keyboard:
            return trc("inputs.keyboard");
        }

        return nullptr;
    }

    bool MatchesConfigInputsSubTabCategorySearch(ConfigInputsSubTabId inputsSubTab, std::string_view query) {
        switch (inputsSubTab) {
        case ConfigInputsSubTabId::None:
            return false;
        case ConfigInputsSubTabId::Mouse:
            return MatchesSearchTerms(query, { trc("inputs.mouse"), "mouse", "cursor", "cursors" });
        case ConfigInputsSubTabId::Keyboard:
            return MatchesSearchTerms(query, { trc("inputs.keyboard"), "keyboard", "rebind", "rebinds" });
        }

        return false;
    }

    bool IsConfigTopTabAvailable(ConfigTopTabId topTab, bool basicModeEnabled) {
        switch (topTab) {
        case ConfigTopTabId::BasicGeneral:
        case ConfigTopTabId::BasicOther:
            return basicModeEnabled;
        case ConfigTopTabId::Supporters:
            return true;
        case ConfigTopTabId::Modes:
        case ConfigTopTabId::Overlays:
        case ConfigTopTabId::Hotkeys:
        case ConfigTopTabId::Inputs:
        case ConfigTopTabId::Settings:
        case ConfigTopTabId::Appearance:
        case ConfigTopTabId::Misc:
            return !basicModeEnabled;
        }

        return false;
    }

    bool MatchesConfigNestedTabSearch(ConfigNestedTabId nestedTab, std::string_view query) {
        switch (nestedTab) {
        case ConfigNestedTabId::None:
            return false;
        case ConfigNestedTabId::Mirrors:
            return MatchesSearchTerms(query, {
                trc("tabs.mirrors"),
                trc("mirrors.capture"),
                trc("mirrors.matching"),
                trc("mirrors.rendering"),
                trc("mirrors.gradient_settings"),
                trc("mirrors.border_settings"),
                trc("mirrors.output_position"),
                trc("mirrors.input_or_capture_zones"),
                trc("mirrors.mirror_groups"),
                trc("mirrors.group_output_position"),
                trc("mirrors.per_item_sizing"),
                "mirror",
                "mirrors",
                "mirror group",
                "gradient",
                "capture zone",
                kSearchDetails,
                trc("mirrors.name"),
                trc("label.fps"),
                trc("label.realtime"),
                trc("mirrors.capture_width"),
                trc("mirrors.capture_height"),
                trc("mirrors.target_color"),
                trc("mirrors.color_picker"),
                trc("mirrors.add_target_color"),
                trc("mirrors.color_sensitivity"),
                trc("mirrors.opacity"),
                trc("mirrors.raw_output"),
                trc("mirrors.color_passthrough"),
                trc("mirrors.gradient_output"),
                trc("mirrors.output_color"),
                trc("modes.gradient_angle"),
                trc("modes.color_stops"),
                trc("modes.gradient_animation"),
                trc("modes.gradient_animation_speed"),
                trc("modes.gradient_animation_rotate"),
                trc("modes.gradient_animation_slide"),
                trc("modes.gradient_animation_wave"),
                trc("modes.gradient_animation_spiral"),
                trc("modes.gradient_animation_fade"),
                trc("mirrors.shape.rectangle"),
                trc("mirrors.shape.circle_ellipse"),
                trc("mirrors.dynamic_border"),
                trc("mirrors.static_border"),
                trc("mirrors.border_thickness"),
                trc("mirrors.border_color"),
                trc("mirrors.border_shape"),
                trc("mirrors.border_radius"),
                trc("mirrors.x_offset"),
                trc("mirrors.y_offset"),
                trc("mirrors.width"),
                trc("mirrors.height"),
                trc("mirrors.output_scale"),
                trc("mirrors.separate_x_y"),
                trc("mirrors.relative_to_screen"),
                trc("mirrors.relative_to"),
                trc("mirrors.add_new_capture_zone"),
                trc("mirrors.add_new_mirror"),
                trc("mirrors.create_interactively"),
                trc("mirrors.reset_to_defaults"),
                trc("mirrors.delete_mirror"),
                trc("mirrors.delete_group"),
                trc("mirrors.add_mirror"),
                trc("mirrors.add_new_group"),
                trc("overlays.edit_overlays"),
                trc("overlays.shown_in_modes"),
                trc("button.duplicate"),
                "color picker",
                "opacity",
                "fps",
                "scale",
                "position",
                "edit overlays",
                "shown in modes",
                "duplicate"
            });
        case ConfigNestedTabId::Images:
            return MatchesSearchTerms(query, {
                trc("tabs.images"),
                trc("images.rendering"),
                trc("images.cropping"),
                trc("images.background"),
                trc("images.color_keying"),
                trc("images.border"),
                "image",
                "images",
                "image overlay",
                "opacity",
                "color key",
                kSearchDetails,
                trc("images.name"),
                trc("images.path"),
                trc("button.browse"),
                trc("button.validate"),
                trc("label.opacity"),
                trc("images.pixelated_scaling"),
                trc("images.only_on_my_screen"),
                trc("label.width"),
                trc("label.height"),
                trc("images.relative_sizing"),
                trc("label.scale"),
                trc("label.relative_to"),
                trc("images.crop_top"),
                trc("images.crop_bottom"),
                trc("images.crop_left"),
                trc("images.crop_right"),
                trc("label.crop_to_width"),
                trc("label.crop_to_height"),
                trc("images.enable_background"),
                trc("images.bg_color"),
                trc("images.bg_opacity"),
                trc("images.enable_color_key"),
                trc("images.add_color_key"),
                trc("images.enable_border"),
                trc("images.border_radius"),
                trc("button.add_image"),
                trc("button.reset_defaults"),
                trc("images.delete_images"),
                trc("overlays.edit_overlays"),
                trc("overlays.shown_in_modes"),
                trc("button.duplicate"),
                "sensitivity",
                "crop",
                "position",
                "edit overlays",
                "shown in modes",
                "duplicate"
            });
        case ConfigNestedTabId::WindowOverlays:
            return MatchesSearchTerms(query, {
                trc("tabs.window_overlays"),
                trc("window.overlays_rendering"),
                trc("window.overlays_cropping"),
                trc("window.overlays_capture_settings"),
                trc("window.overlays_interaction"),
                trc("window.overlays_background"),
                trc("window.overlays_color_keying"),
                trc("window.overlays_border"),
                "window overlay",
                "window overlays",
                "capture window",
                "interaction",
                kSearchDetails,
                trc("window.overlays_name"),
                trc("window.overlays_choose_window"),
                trc("window.overlays_match_priority"),
                trc("window.overlays_match_priority_title"),
                trc("window.overlays_match_priority_title_executable"),
                trc("label.opacity"),
                trc("window.overlays_pixelated_scaling"),
                trc("window.overlays_only_on_my_screen"),
                trc("label.scale"),
                trc("mirrors.separate_x_y"),
                trc("label.relative_to"),
                trc("window.overlays_crop_top"),
                trc("window.overlays_crop_bottom"),
                trc("window.overlays_crop_left"),
                trc("window.overlays_crop_right"),
                trc("label.crop_to_width"),
                trc("label.crop_to_height"),
                trc("label.fps"),
                trc("window.overlays_search_interval"),
                trc("window.overlays_capture_method"),
                trc("window.overlays_force_update"),
                trc("window.overlays_enable_interaction"),
                trc("window.overlays_enable_background"),
                trc("window.overlays_bg_color"),
                trc("window.overlays_bg_opacity"),
                trc("window.overlays_enable_color_keying"),
                trc("window.overlays_add_color_key"),
                trc("window.overlays_enable_border"),
                trc("images.border_width"),
                trc("images.border_radius"),
                trc("button.add_overlay"),
                trc("button.reset_defaults"),
                trc("window.overlays_delete"),
                trc("overlays.edit_overlays"),
                trc("overlays.shown_in_modes"),
                trc("button.duplicate"),
                "opacity",
                "fps",
                "crop",
                "position",
                "edit overlays",
                "shown in modes",
                "duplicate"
            });
        case ConfigNestedTabId::BrowserOverlays:
            return MatchesSearchTerms(query, {
                trc("tabs.browser_overlays"),
                trc("browser.overlays_source"),
                trc("browser.overlays_rendering"),
                trc("browser.overlays_cropping"),
                trc("browser.overlays_capture_settings"),
                trc("browser.overlays_background"),
                trc("window.overlays_color_keying"),
                trc("browser.overlays_border"),
                "browser overlay",
                "browser overlays",
                "url",
                "css",
                "reload",
                "fps",
                kSearchDetails,
                trc("browser.overlays_name"),
                trc("browser.overlays_url"),
                trc("button.refresh"),
                trc("browser.overlays_edit_custom_css"),
                trc("label.width"),
                trc("label.height"),
                trc("label.opacity"),
                trc("browser.overlays_pixelated_scaling"),
                trc("browser.overlays_only_on_my_screen"),
                trc("label.scale"),
                trc("label.relative_to"),
                trc("window.overlays_crop_top"),
                trc("window.overlays_crop_bottom"),
                trc("window.overlays_crop_left"),
                trc("window.overlays_crop_right"),
                trc("label.crop_to_width"),
                trc("label.crop_to_height"),
                trc("label.fps"),
                trc("browser.overlays_reload_interval"),
                trc("browser.overlays_transparent_background"),
                trc("browser.overlays_reload_on_update"),
                trc("browser.overlays_mute_audio"),
                trc("browser.overlays_hardware_acceleration"),
                trc("browser.overlays_allow_system_media_keys"),
                trc("browser.overlays_enable_background"),
                trc("browser.overlays_bg_color"),
                trc("browser.overlays_bg_opacity"),
                trc("window.overlays_enable_color_keying"),
                trc("window.overlays_add_color_key"),
                trc("browser.overlays_enable_border"),
                trc("images.border_radius"),
                trc("browser.overlays_add_new_browser_overlay"),
                trc("button.reset_defaults"),
                trc("browser.overlays_delete"),
                trc("overlays.edit_overlays"),
                trc("overlays.shown_in_modes"),
                trc("button.duplicate"),
                "opacity",
                "crop",
                "sound",
                "position",
                "edit overlays",
                "shown in modes",
                "duplicate"
            });
        case ConfigNestedTabId::Ninjabrain:
            return MatchesSearchTerms(query, {
                trc("ninjabrain.title"),
                trc("ninjabrain.api"),
                trc("ninjabrain.presets"),
                trc("ninjabrain.rendering"),
                trc("ninjabrain.appearance"),
                trc("ninjabrain.background"),
                trc("ninjabrain.colors"),
                trc("ninjabrain.columns"),
                trc("ninjabrain.layout"),
                trc("ninjabrain.section_results"),
                trc("ninjabrain.manual_sections"),
                trc("ninjabrain.information_messages"),
                trc("ninjabrain.throws_layout"),
                trc("ninjabrain.failure_layout"),
                trc("ninjabrain.blind_layout"),
                "ninjabrain",
                "blind",
                "throws",
                "presets",
                kSearchDetails,
                trc("ninjabrain.enable"),
                trc("label.status"),
                trc("ninjabrain.retry_button"),
                trc("ninjabrain.all_modes"),
                trc("ninjabrain.opacity"),
                trc("ninjabrain.bg_opacity"),
                trc("ninjabrain.only_on_my_screen"),
                trc("ninjabrain.only_on_obs"),
                trc("ninjabrain.hide_if_stale"),
                trc("ninjabrain.hide_if_stale_delay"),
                trc("ninjabrain.font"),
                trc("ninjabrain.custom_font_path"),
                trc("ninjabrain.scale"),
                trc("ninjabrain.relative_to"),
                trc("ninjabrain.predictions"),
                trc("ninjabrain.eye_throw_rows"),
                trc("ninjabrain.coords_display"),
                trc("ninjabrain.coords_display_chunk"),
                trc("ninjabrain.coords_display_block"),
                trc("ninjabrain.outline_width"),
                trc("ninjabrain.text_outline_color"),
                trc("ninjabrain.always_show"),
                trc("ninjabrain.show_direction_to_stronghold"),
                trc("ninjabrain.show_boat_state_top_bar"),
                trc("ninjabrain.boat_state_size"),
                trc("ninjabrain.border_width"),
                trc("ninjabrain.border_radius"),
                trc("ninjabrain.corner_radius"),
                trc("ninjabrain.bg_color"),
                trc("ninjabrain.header_fill"),
                trc("ninjabrain.throws_background"),
                trc("ninjabrain.border_color"),
                trc("ninjabrain.divider_color"),
                trc("ninjabrain.color_headers"),
                trc("ninjabrain.color_data"),
                trc("ninjabrain.throws_text_color"),
                trc("ninjabrain.divine_text_color"),
                trc("ninjabrain.coord_positive_color"),
                trc("ninjabrain.subpixel_positive_color"),
                trc("ninjabrain.certainty_color"),
                trc("label.width"),
                trc("ninjabrain.show_throw_details"),
                trc("ninjabrain.static_column_widths"),
                trc("ninjabrain.section_layout_mode"),
                trc("ninjabrain.section_layout_manual"),
                trc("ninjabrain.section_layout_flow"),
                trc("ninjabrain.side_padding"),
                trc("ninjabrain.content_padding_top"),
                trc("ninjabrain.content_padding_bottom"),
                trc("ninjabrain.results_margin_left"),
                trc("ninjabrain.results_margin_right"),
                trc("ninjabrain.results_margin_top"),
                trc("ninjabrain.results_margin_bottom"),
                trc("ninjabrain.row_spacing"),
                trc("ninjabrain.results_column_gap"),
                trc("ninjabrain.manual_section_anchor"),
                trc("ninjabrain.manual_section_offset_x"),
                trc("ninjabrain.manual_section_draw_order"),
                trc("ninjabrain.section_failed_result"),
                trc("ninjabrain.info_messages_placement"),
                trc("ninjabrain.info_messages_font_size"),
                trc("ninjabrain.info_messages_icon_size"),
                trc("ninjabrain.failure_line_gap"),
                trc("ninjabrain.reset_button"),
                trc("overlays.edit_overlays"),
                "opacity",
                "position",
                "colors",
                "eye throws",
                "edit overlays"
            });
        }

        return false;
    }

    bool MatchesConfigInputsSubTabSearch(ConfigInputsSubTabId inputsSubTab, std::string_view query) {
        switch (inputsSubTab) {
        case ConfigInputsSubTabId::None:
            return false;
        case ConfigInputsSubTabId::Mouse:
            return MatchesSearchTerms(query, {
                trc("inputs.mouse"),
                trc("inputs.mouse_settings"),
                trc("inputs.cursor_configuration"),
                trc("label.mouse_sensitivity"),
                trc("label.windows_mouse_speed"),
                trc("label.let_cursor_escape_window"),
                trc("label.confine_cursor"),
                trc("inputs.enable_custom_cursors"),
                trc("inputs.cursor"),
                trc("inputs.cursor_size"),
                trc("button.open_cursor_folder"),
                "mouse",
                "cursor",
                "custom cursor",
                "mouse sensitivity",
                "crosshair",
                "windows mouse speed",
                "confine cursor",
                kSearchDetails,
                trc("inputs.configure_cursors_for_different_game_states"),
                trc("inputs.crosshair_cursor"),
                trc("inputs.arrow_pointer_cursor"),
                trc("inputs.custom_cursor"),
                trc("game_state.title"),
                trc("game_state.wall"),
                trc("game_state.inworld_free"),
                trc("button.reset_defaults"),
                trc("cursor_trail.section_title"),
                trc("cursor_trail.enabled"),
                trc("cursor_trail.only_on_my_screen"),
                trc("cursor_trail.only_on_obs"),
                trc("cursor_trail.lifetime_ms"),
                trc("cursor_trail.stamp_spacing"),
                trc("cursor_trail.color"),
                trc("cursor_trail.opacity"),
                trc("cursor_trail.blend_mode"),
                trc("cursor_trail.blend_mode.alpha"),
                trc("cursor_trail.blend_mode.additive"),
                trc("cursor_trail.sprite_path"),
                trc("cursor_trail.sprite_size"),
                trc("cursor_trail.use_gradient"),
                trc("cursor_trail.head_color"),
                trc("cursor_trail.tail_color"),
                trc("cursor_trail.tail_size_scale"),
                trc("cursor_trail.use_velocity_size"),
                trc("cursor_trail.velocity_size_intensity"),
                trc("cursor_trail.advanced"),
                "cursor trail",
                "mouse trail",
                "gradient",
                "blend"
            });
        case ConfigInputsSubTabId::Keyboard:
            return MatchesSearchTerms(query, {
                trc("inputs.keyboard"),
                trc("inputs.key_repeat_rate"),
                trc("inputs.key_rebinding"),
                trc("inputs.rebind_toggle_hotkey"),
                trc("inputs.rebinds"),
                trc("inputs.key_repeat_start_delay"),
                trc("inputs.key_repeat_delay"),
                trc("inputs.enable_key_rebinding"),
                trc("inputs.resolve_rebind_targets_for_hotkeys"),
                trc("inputs.allow_system_alt_tab"),
                trc("inputs.allow_system_alt_f4"),
                trc("inputs.rebind_indicator"),
                trc("inputs.indicator_position"),
                "keyboard",
                "key repeat",
                "rebind",
                "rebinds",
                "keybind",
                "typing",
                kSearchDetails,
                trc("inputs.suppress_caps_lock_toggle"),
                trc("inputs.indicator_when_active"),
                trc("inputs.indicator_when_inactive"),
                trc("inputs.indicator_both_states"),
                trc("inputs.indicator_image_enabled"),
                trc("inputs.indicator_image_disabled"),
                trc("inputs.open_keyboard_layout"),
                trc("inputs.keyboard_layout"),
                trc("inputs.physical_layout"),
                trc("inputs.key_labels"),
                trc("inputs.custom_unicode"),
                trc("inputs.disable_key"),
                trc("inputs.cannot_type"),
                trc("inputs.rebind_applies_when"),
                trc("inputs.rebind_layout_cursor_free"),
                trc("inputs.rebind_layout_cursor_grabbed"),
                trc("inputs.full_rebind_label"),
                trc("inputs.split_rebind_label"),
                trc("inputs.uppercase_label"),
                trc("inputs.shift_layer_label"),
                trc("inputs.shift_layer_caps_lock_label"),
                trc("inputs.types_label"),
                trc("inputs.triggers_label"),
                trc("inputs.custom_layout_keys"),
                trc("inputs.add_custom_bind"),
                trc("inputs.remove_custom_bind"),
                trc("inputs.scroll_up_label"),
                trc("inputs.scroll_down_label"),
                trc("inputs.scan_group_numpad"),
                trc("inputs.bind_text_override_vk"),
                trc("inputs.bind_output_scan"),
                trc("inputs.keyboard_layout_scale"),
                trc("inputs.input_label"),
                "scroll wheel",
                "position",
                "keyboard layout",
                "repeat delay",
                "unicode",
                "swap keys",
                "disable key",
                "caps lock",
                "toggle hotkey"
            });
        }

        return false;
    }

    bool MatchesConfigTopTabOwnSearch(ConfigTopTabId topTab, std::string_view query) {
        switch (topTab) {
        case ConfigTopTabId::BasicGeneral:
            return MatchesSearchTerms(query, {
                trc("tabs.general"),
                trc("label.window"),
                trc("label.modes"),
                trc("label.sensitivity"),
                trc("label.overlays"),
                trc("general.mirrors"),
                "general",
                "window",
                "borderless",
                "fullscreen",
                "eyezoom",
                "preemptive",
                "mirror",
                "sensitivity",
                kSearchDetails,
                trc("general.go_borderless"),
                trc("general.mode_table.mode"),
                trc("general.mode_table.width"),
                trc("general.mode_table.height"),
                trc("general.mode_table.hotkey"),
                trc("general.mode_table.eyezoom_settings"),
                trc("eyezoom.clone_width"),
                trc("eyezoom.overlay_pixels"),
                trc("general.global_sensitivity"),
                trc("general.eyezoom_sensitivity"),
                trc("general.preemptive_sensitivity"),
                trc("general.ninjabrainbot_overlay_image"),
                trc("general.ninjabrainbot_overlay_api"),
                trc("general.group"),
                trc("general.add_mirror_or_group"),
                "thin",
                "wide",
                "hotkey",
                "bind",
                "size",
                "resolution",
                "ninjabrain",
                "ninb",
                "overlay"
            });
        case ConfigTopTabId::BasicOther:
            return MatchesSearchTerms(query, {
                trc("tabs.other"),
                trc("hotkeys.gui_hotkey"),
                trc("label.overlay_visibility_hotkeys"),
                trc("hotkeys.window_hotkeys"),
                trc("label.display_settings"),
                trc("label.font"),
                "other",
                "settings",
                "hotkey",
                "font",
                "display",
                "animation",
                kSearchDetails,
                trc("hotkeys.gui_hotkey_open_close"),
                trc("label.toggle_image_overlays"),
                trc("label.toggle_window_overlays"),
                trc("label.toggle_ninjabrain_overlay"),
                trc("label.toggle_borderless"),
                trc("label.status"),
                trc("general.go_borderless"),
                trc("settings.auto_borderless"),
                trc("label.hide_animations_in_game"),
                trc("startup_indicator.section"),
                trc("startup_indicator.none"),
                trc("startup_indicator.shortcut_reminder"),
                trc("startup_indicator.custom"),
                trc("startup_indicator.image_path"),
                trc("startup_indicator.scale"),
                trc("startup_indicator.preview"),
                trc("label.font_path"),
                trc("label.scale"),
                "bind",
                "borderless",
                "hide animations",
                "ninjabrain",
                "startup indicator",
                "launch",
                "welcome",
                "toast",
                "scale",
                "text size"
            });
        case ConfigTopTabId::Supporters:
            return MatchesSearchTerms(query, {
                trc("tabs.supporters"),
                trc("supporters.thanks"),
                trc("supporters.donate"),
                "supporters",
                "supporter",
                "support",
                "patreon",
                "donate",
                "credits"
            });
        case ConfigTopTabId::Modes:
            return MatchesSearchTerms(query, {
                trc("tabs.modes"),
                trc("modes.status.default_modes"),
                trc("modes.custom_modes"),
                trc("modes.transition_settings"),
                trc("modes.border_settings"),
                trc("modes.mirrors"),
                trc("modes.mirror_groups"),
                trc("modes.images"),
                trc("modes.window_overlays"),
                trc("modes.browser_overlays"),
                trc("modes.background"),
                trc("modes.sensitivity_override"),
                "mode",
                "modes",
                "fullscreen",
                "eyezoom",
                "preemptive",
                "thin",
                "wide",
                "stretch",
                "transition",
                "background",
                kSearchDetails,
                trc("modes.game_width"),
                trc("modes.game_height"),
                trc("modes.label.manual_pixel_size"),
                trc("modes.switch_to_this_mode"),
                trc("modes.status.default_mode"),
                trc("modes.add_new_mode"),
                trc("modes.delete_mode"),
                trc("modes.reset_to_defaults"),
                trc("modes.sources"),
                trc("modes.add_source"),
                trc("modes.background_color"),
                trc("modes.color"),
                trc("modes.gradient"),
                trc("modes.color_stops"),
                trc("modes.gradient_angle"),
                trc("modes.gradient_animation"),
                trc("modes.gradient_animation_speed"),
                trc("modes.gradient_animation_rotate"),
                trc("modes.gradient_animation_slide"),
                trc("modes.gradient_animation_wave"),
                trc("modes.gradient_animation_spiral"),
                trc("modes.gradient_animation_fade"),
                trc("modes.image_fit.fill"),
                trc("button.duplicate"),
                trc("modes.bg_image_path"),
                trc("modes.image_fit"),
                trc("modes.image_fit.tile"),
                trc("modes.image_scale"),
                trc("modes.image_tile_size"),
                trc("modes.image_tile_spacing"),
                trc("modes.enable_border"),
                trc("modes.border_width"),
                trc("images.border_radius"),
                trc("modes.override_sensitivity"),
                trc("modes.separate_xy_sensitivity"),
                trc("modes.sensitivity_x"),
                trc("modes.sensitivity_y"),
                trc("transition.preview_transition"),
                trc("transition.relative_stretching"),
                trc("transition.skip_x_animation"),
                trc("transition.skip_y_animation"),
                trc("modes.eyezoom.slide_zoom_in"),
                trc("modes.slide_mirrors_in"),
                trc("modes.eyezoom.settings"),
                trc("modes.eyezoom.clone_settings_source"),
                trc("modes.eyezoom.clone_width"),
                trc("modes.eyezoom.clone_height"),
                trc("modes.eyezoom.overlay_pixels"),
                trc("modes.eyezoom.add_overlay"),
                trc("modes.eyezoom.clip_to_zoom_area"),
                trc("modes.eyezoom.use_custom_position"),
                trc("modes.eyezoom.zoom_area_output"),
                trc("modes.eyezoom.zoom_area_width"),
                trc("modes.eyezoom.zoom_area_height"),
                trc("modes.eyezoom.color_settings"),
                trc("modes.eyezoom.grid_color_1"),
                trc("modes.eyezoom.center_line_color"),
                trc("modes.eyezoom.text_color"),
                trc("modes.eyezoom.text_settings"),
                trc("modes.eyezoom.auto_font_size"),
                trc("modes.eyezoom.per_square_auto_font_size"),
                trc("modes.eyezoom.text_font_size"),
                trc("modes.eyezoom.text_font"),
                trc("modes.eyezoom.link_rect_to_font"),
                trc("modes.eyezoom.override_rect_height"),
                trc("label.font_path"),
                trc("label.display_mode"),
                trc("label.placement"),
                trc("label.position_x"),
                trc("label.position_y"),
                trc("label.opacity"),
                "width",
                "height",
                "size",
                "resolution",
                "clone",
                "animation",
                "bounce"
            });
        case ConfigTopTabId::Overlays:
            return MatchesSearchTerms(query, {
                trc("label.overlays"),
                "overlay",
                "overlays"
            });
        case ConfigTopTabId::Hotkeys:
            return MatchesSearchTerms(query, {
                trc("tabs.hotkeys"),
                trc("hotkeys.gui_hotkey"),
                trc("hotkeys.window_hotkeys"),
                trc("hotkeys.mode_hotkeys"),
                trc("hotkeys.target_mode"),
                trc("hotkeys.alt_secondary_modes"),
                trc("hotkeys.required_game_states"),
                trc("hotkeys.exclusion_keys"),
                trc("hotkeys.sensitivity_hotkeys"),
                trc("hotkeys.sensitivity_section"),
                "hotkey",
                "hotkeys",
                "bind",
                "keybind",
                "toggle",
                "debounce",
                kSearchDetails,
                trc("hotkeys.gui_hotkey_open_close"),
                trc("hotkeys.toggle_borderless_prefix"),
                trc("hotkeys.toggle_image_overlays_prefix"),
                trc("hotkeys.toggle_window_overlays_prefix"),
                trc("hotkeys.toggle_ninjabrain_overlay_prefix"),
                trc("hotkeys.state_source.active"),
                trc("hotkeys.modes"),
                trc("hotkeys.add_alt_mode"),
                trc("hotkeys.debounce_ms"),
                trc("hotkeys.trigger_on_release"),
                trc("hotkeys.trigger_only_when_holding"),
                trc("hotkeys.block_key_from_game"),
                trc("hotkeys.allow_exit_to_default_mode_regardless_of_game_state"),
                trc("hotkeys.add_exclusion"),
                trc("hotkeys.add_new_hotkey"),
                trc("hotkeys.delete_hotkey"),
                trc("hotkeys.reset_to_defaults"),
                trc("hotkeys.sensitivity_prefix"),
                trc("hotkeys.sensitivity_x"),
                trc("hotkeys.sensitivity_y"),
                trc("mirrors.separate_x_y"),
                trc("hotkeys.toggle"),
                trc("hotkeys.add_sensitivity_hotkey"),
                trc("hotkeys.state_source.hermes"),
                trc("hotkeys.state_source.stateoutput"),
                trc("button.duplicate"),
                "borderless",
                "ninjabrain",
                "overlay visibility",
                "alternative mode",
                "hold",
                "conditions"
            });
        case ConfigTopTabId::Inputs:
            return MatchesSearchTerms(query, {
                trc("tabs.inputs"),
                "input",
                "inputs"
            });
        case ConfigTopTabId::Settings:
            return MatchesSearchTerms(query, {
                trc("tabs.other"),
                trc("tabs.settings"),
                trc("settings.capture_streaming"),
                trc("config_mode.advanced"),
                trc("settings.performance"),
                trc("label.font"),
                trc("settings.debug_options"),
                trc("settings.debug_mpeg_video_memory"),
                trc("settings.advanced_logging"),
                trc("settings.hide_animations_in_game"),
                trc("settings.enable_virtual_camera"),
                trc("settings.capture_fake_cursor_overlay"),
                trc("settings.auto_borderless"),
                trc("settings.restore_windowed_mode_on_fullscreen_exit"),
                trc("label.fps_limit"),
                trc("settings.video_cache_budget_mib"),
                trc("label.font_path"),
                trc("label.scale"),
                trc("settings.limit_capture_framerate"),
                trc("settings.delay_rendering_until_finished"),
                trc("settings.show_performance_overlay"),
                trc("settings.show_profiler"),
                trc("settings.profiler_scale"),
                trc("settings.show_hotkey_debug"),
                trc("settings.fake_cursor_overlay"),
                trc("settings.show_texture_grid"),
                trc("settings.log_mode_switch"),
                trc("settings.log_hotkey"),
                trc("settings.log_texture_ops"),
                trc("settings.log_gui"),
                "settings",
                "other",
                "virtual camera",
                "capture",
                "streaming",
                "fps",
                "fps limit",
                "video cache",
                "font",
                "logging",
                "debug",
                kSearchDetails,
                trc("startup_indicator.section"),
                trc("startup_indicator.none"),
                trc("startup_indicator.shortcut_reminder"),
                trc("startup_indicator.custom"),
                trc("startup_indicator.image_path"),
                trc("startup_indicator.scale"),
                trc("startup_indicator.preview"),
                trc("settings.mirrors_match_colorspace"),
                trc("settings.mirrors_assume_srgb"),
                trc("settings.mirrors_assume_linear"),
                trc("settings.disable_hook_chaining"),
                trc("settings.debug_mpeg_video_memory_uploaded_clips"),
                trc("settings.debug_mpeg_video_memory_uploaded_textures"),
                trc("settings.debug_mpeg_video_memory_vram"),
                trc("settings.enable_verbose_logging"),
                trc("settings.log_animation"),
                trc("settings.log_obs"),
                trc("settings.log_window_overlay"),
                trc("settings.log_browser_overlay"),
                trc("settings.log_ninjabrain"),
                trc("settings.log_file_monitor"),
                trc("settings.log_image_monitor"),
                trc("settings.log_performance"),
                trc("settings.log_init"),
                trc("settings.log_cursor_textures"),
                "startup indicator",
                "launch",
                "welcome",
                "toast",
                "reminder",
                "hotkey",
                "fullscreen",
                "discord",
                "obs",
                "gamma",
                "profiler",
                "verbose",
                "text size"
            });
        case ConfigTopTabId::Appearance:
            return MatchesSearchTerms(query, {
                trc("tabs.appearance"),
                trc("appearance.color_scheme"),
                trc("appearance.preset_themes"),
                trc("appearance.custom_colors"),
                trc("appearance.window"),
                trc("appearance.text"),
                trc("appearance.frame"),
                trc("appearance.title_bar"),
                trc("appearance.buttons"),
                trc("appearance.headers"),
                trc("appearance.tabs"),
                trc("appearance.sliders_scrollbars"),
                trc("appearance.checkboxes_selections"),
                trc("appearance.separators_resize_grips"),
                trc("appearance.window_background"),
                trc("appearance.child_background"),
                trc("appearance.popup_background"),
                trc("appearance.button"),
                trc("appearance.button_hovered"),
                trc("appearance.tab_selected"),
                trc("appearance.slider_grab"),
                trc("appearance.slider_grab_active"),
                trc("appearance.separator"),
                trc("appearance.resize_grip"),
                "appearance",
                "theme",
                "themes",
                "color",
                "colors",
                "windowbg",
                "button",
                "tab",
                kSearchDetails,
                trc("appearance.dark"),
                trc("appearance.light"),
                trc("appearance.classic"),
                trc("appearance.dracula"),
                trc("appearance.nord"),
                trc("appearance.solarized"),
                trc("appearance.monokai"),
                trc("appearance.catppuccin"),
                trc("appearance.one_dark"),
                trc("appearance.gruvbox"),
                trc("appearance.tokyo_night"),
                trc("appearance.purple"),
                trc("appearance.pink"),
                trc("appearance.blue"),
                trc("appearance.teal"),
                trc("appearance.red"),
                trc("appearance.green"),
                trc("appearance.custom"),
                trc("appearance.reset_to_default_dark"),
                trc("appearance.border"),
                trc("appearance.text_disabled"),
                trc("appearance.frame_background"),
                trc("appearance.frame_hovered"),
                trc("appearance.frame_active"),
                trc("appearance.title_background"),
                trc("appearance.title_active"),
                trc("appearance.title_collapsed"),
                trc("appearance.button_active"),
                trc("appearance.header"),
                trc("appearance.header_hovered"),
                trc("appearance.header_active"),
                trc("appearance.tab_hovered"),
                trc("appearance.scrollbar_bg"),
                trc("appearance.scrollbar_grab"),
                trc("appearance.scrollbar_grab_hovered"),
                trc("appearance.scrollbar_grab_active"),
                trc("appearance.check_mark"),
                trc("appearance.text_selected_bg"),
                trc("appearance.separator_hovered"),
                trc("appearance.separator_active"),
                trc("appearance.resize_grip_hovered"),
                trc("appearance.resize_grip_active"),
                "childbg",
                "popupbg",
                "checkbox",
                "selection",
                "scrollbar"
            });
        case ConfigTopTabId::Misc:
            return MatchesSearchTerms(query, {
                trc("tabs.misc"),
                trc("label.about"),
                trc("label.toolscreen"),
                trc("button.licenses"),
                trc("button.open_config"),
                trc("button.upload_debug_info"),
                "misc",
                "about",
                "license",
                "licenses",
                "config folder",
                "debug info",
                "share link",
                kSearchDetails,
                trc("button.join_discord"),
                "discord",
                "logs"
            });
        }

        return false;
    }

    bool MatchesConfigTopTabSearch(ConfigTopTabId topTab, std::string_view query) {
        if (MatchesConfigTopTabOwnSearch(topTab, query)) {
            return true;
        }

        switch (topTab) {
        case ConfigTopTabId::Overlays:
            return MatchesConfigNestedTabSearch(ConfigNestedTabId::Mirrors, query) ||
                   MatchesConfigNestedTabSearch(ConfigNestedTabId::Images, query) ||
                   MatchesConfigNestedTabSearch(ConfigNestedTabId::WindowOverlays, query) ||
                   MatchesConfigNestedTabSearch(ConfigNestedTabId::BrowserOverlays, query) ||
                   MatchesConfigNestedTabSearch(ConfigNestedTabId::Ninjabrain, query);
        case ConfigTopTabId::Inputs:
            return MatchesConfigInputsSubTabSearch(ConfigInputsSubTabId::Mouse, query) ||
                   MatchesConfigInputsSubTabSearch(ConfigInputsSubTabId::Keyboard, query);
        default:
            return false;
        }
    }

    bool IsConfigGuiSearchActive() {
        return !TrimSearchQuery(s_configGuiSearchState.query).empty();
    }

    bool DoesActiveConfigSearchMatch(std::initializer_list<std::string_view> searchTerms) {
        return MatchesSearchTerms(s_configGuiSearchState.query, searchTerms);
    }

    ImGuiID s_searchedPage = 0; // whose sections this frame checked
    bool s_searchSectionsMatched = false;
    ImGuiID s_pageWithoutMatches = 0;
    std::string s_queryWithoutMatches;

    bool ShouldRenderConfigSearchSection(bool parentSearchMatch, std::initializer_list<std::string_view> searchTerms) {
        if (!IsConfigGuiSearchActive()) {
            return true;
        }

        // Every page asks right at its start, where the ID is the one of its tab.
        s_searchedPage = ImGui::GetID("##searched_page");
        const bool matches = parentSearchMatch || DoesActiveConfigSearchMatch(searchTerms);
        s_searchSectionsMatched |= matches;
        return matches || (s_searchedPage == s_pageWithoutMatches && s_configGuiSearchState.query == s_queryWithoutMatches);
    }

    // A page that is found by its own terms, but has no section that matches, shows all its sections instead of nothing.
    void UpdateSearchSectionFallback() {
        s_pageWithoutMatches = s_searchSectionsMatched ? 0 : s_searchedPage;
        if (s_pageWithoutMatches != 0) { s_queryWithoutMatches = s_configGuiSearchState.query; }
        s_searchedPage = 0;
        s_searchSectionsMatched = false;
    }

    ImGuiTreeNodeFlags GetConfigSearchSectionOpenFlags(bool parentSearchMatch,
                                                       std::initializer_list<std::string_view> searchTerms,
                                                       ImGuiTreeNodeFlags baseFlags = ImGuiTreeNodeFlags_None) {
        if (!IsConfigGuiSearchActive() || parentSearchMatch) {
            return baseFlags;
        }

        if (DoesActiveConfigSearchMatch(searchTerms)) {
            baseFlags |= ImGuiTreeNodeFlags_DefaultOpen;
        }

        return baseFlags;
    }

    bool ShouldRenderConfigTopTab(ConfigTopTabId topTab, bool basicModeEnabled) {
        if (!IsConfigTopTabAvailable(topTab, basicModeEnabled)) {
            return false;
        }
        if (!IsConfigGuiSearchActive()) {
            return true;
        }

        return MatchesConfigTopTabSearch(topTab, s_configGuiSearchState.query);
    }

    bool ShouldRenderConfigNestedTab(ConfigNestedTabId nestedTab) {
        if (!IsConfigGuiSearchActive()) {
            return true;
        }

        return MatchesConfigTopTabCategorySearch(ConfigTopTabId::Overlays, s_configGuiSearchState.query) ||
               MatchesConfigNestedTabSearch(nestedTab, s_configGuiSearchState.query);
    }

    bool ShouldRenderConfigInputsSubTab(ConfigInputsSubTabId inputsSubTab) {
        if (!IsConfigGuiSearchActive()) {
            return true;
        }

        return MatchesConfigTopTabCategorySearch(ConfigTopTabId::Inputs, s_configGuiSearchState.query) ||
               MatchesConfigInputsSubTabSearch(inputsSubTab, s_configGuiSearchState.query);
    }

    bool HasVisibleConfigTopTabs(bool basicModeEnabled) {
        if (basicModeEnabled) {
            return ShouldRenderConfigTopTab(ConfigTopTabId::BasicGeneral, true) ||
                   ShouldRenderConfigTopTab(ConfigTopTabId::BasicOther, true) ||
                   ShouldRenderConfigTopTab(ConfigTopTabId::Supporters, true);
        }

        return ShouldRenderConfigTopTab(ConfigTopTabId::Modes, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Overlays, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Hotkeys, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Inputs, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Settings, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Appearance, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Misc, false) ||
               ShouldRenderConfigTopTab(ConfigTopTabId::Supporters, false);
    }

    std::optional<ConfigGuiSearchMatch> FindConfigGuiSearchMatch(bool basicModeEnabled) {
        if (!IsConfigGuiSearchActive()) {
            return std::nullopt;
        }

        if (basicModeEnabled) {
            if (ShouldRenderConfigTopTab(ConfigTopTabId::BasicGeneral, true)) {
                return ConfigGuiSearchMatch{ ConfigTopTabId::BasicGeneral };
            }
            if (ShouldRenderConfigTopTab(ConfigTopTabId::BasicOther, true)) {
                return ConfigGuiSearchMatch{ ConfigTopTabId::BasicOther };
            }
            if (ShouldRenderConfigTopTab(ConfigTopTabId::Supporters, true)) {
                return ConfigGuiSearchMatch{ ConfigTopTabId::Supporters };
            }
            return std::nullopt;
        }

        const ConfigGuiSearchMatch preferredMatches[] = {
            { ConfigTopTabId::Overlays, ConfigNestedTabId::Mirrors, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Overlays, ConfigNestedTabId::Images, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Overlays, ConfigNestedTabId::WindowOverlays, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Overlays, ConfigNestedTabId::BrowserOverlays, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Overlays, ConfigNestedTabId::Ninjabrain, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Inputs, ConfigNestedTabId::None, ConfigInputsSubTabId::Mouse },
            { ConfigTopTabId::Inputs, ConfigNestedTabId::None, ConfigInputsSubTabId::Keyboard },
            { ConfigTopTabId::Modes, ConfigNestedTabId::None, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Hotkeys, ConfigNestedTabId::None, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Settings, ConfigNestedTabId::None, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Appearance, ConfigNestedTabId::None, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Misc, ConfigNestedTabId::None, ConfigInputsSubTabId::None },
            { ConfigTopTabId::Supporters, ConfigNestedTabId::None, ConfigInputsSubTabId::None },
        };

        for (const ConfigGuiSearchMatch& match : preferredMatches) {
            if (!IsConfigTopTabAvailable(match.topTab, false)) {
                continue;
            }

            if (match.nestedTab != ConfigNestedTabId::None && MatchesConfigNestedTabSearch(match.nestedTab, s_configGuiSearchState.query)) {
                return match;
            }

            if (match.inputsSubTab != ConfigInputsSubTabId::None &&
                MatchesConfigInputsSubTabSearch(match.inputsSubTab, s_configGuiSearchState.query)) {
                return match;
            }

            if (match.nestedTab == ConfigNestedTabId::None && match.inputsSubTab == ConfigInputsSubTabId::None &&
                MatchesConfigTopTabOwnSearch(match.topTab, s_configGuiSearchState.query)) {
                return match;
            }
        }

        return std::nullopt;
    }

    void ApplyConfigGuiSearchSelectionOverride(bool basicModeEnabled) {
        const std::string trimmedQuery(TrimSearchQuery(s_configGuiSearchState.query));
        if (s_configGuiSearchState.initialized && trimmedQuery == s_configGuiSearchState.lastResolvedQuery &&
            basicModeEnabled == s_configGuiSearchState.lastResolvedBasicModeEnabled) {
            return;
        }

        s_configGuiSearchState.initialized = true;
        s_configGuiSearchState.lastResolvedQuery = trimmedQuery;
        s_configGuiSearchState.lastResolvedBasicModeEnabled = basicModeEnabled;
        s_forcedSettingsNestedTabLabel = nullptr;

        if (trimmedQuery.empty()) {
            ClearGuiTabSelectionOverride();
            return;
        }

        s_searchDetailsCount = false;
        std::optional<ConfigGuiSearchMatch> searchMatch = FindConfigGuiSearchMatch(basicModeEnabled);
        s_searchDetailsCount = true;
        if (!searchMatch.has_value()) { searchMatch = FindConfigGuiSearchMatch(basicModeEnabled); }
        if (!searchMatch.has_value()) {
            ClearGuiTabSelectionOverride();
            return;
        }

        s_forcedSettingsTopTabLabel = GetConfigTopTabLabel(searchMatch->topTab);
        s_forcedSettingsNestedTabLabel = GetConfigNestedTabLabel(searchMatch->nestedTab);
        s_forcedSettingsInputsSubTabLabel = GetConfigInputsSubTabLabel(searchMatch->inputsSubTab);
    }

    ImTextureID ResolveHeaderIconTexture(GLuint& glTexture, HGLRC& lastContext, int resourceId) {
        if (GetRenderBackend() == RenderBackend::Vulkan) {
            uintptr_t texture = 0;
            return VulkanRenderer::GetBundledGuiTexture(resourceId, texture) ? static_cast<ImTextureID>(texture) : ImTextureID(0);
        }

        const HGLRC currentContext = wglGetCurrentContext();
        if (currentContext != lastContext) {
            glTexture = 0;
            lastContext = currentContext;
        }
        LoadEmbeddedResourceTexture(glTexture, resourceId);
        return static_cast<ImTextureID>(glTexture);
    }

    const char* const kHeaderEllipsis = "...";

    std::string EllipsizeToWidth(const std::string& text, float maxWidth) {
        if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth) {
            return text;
        }

        std::vector<size_t> cutPoints;
        for (size_t i = 0; i <= text.size(); ++i) {
            if (i == text.size() || (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
                cutPoints.push_back(i);
            }
        }

        size_t low = 0;
        size_t high = cutPoints.size() - 1;
        while (low < high) {
            const size_t middle = (low + high + 1) / 2;
            const std::string candidate = text.substr(0, cutPoints[middle]) + kHeaderEllipsis;
            if (ImGui::CalcTextSize(candidate.c_str()).x <= maxWidth) {
                low = middle;
            } else {
                high = middle - 1;
            }
        }
        return text.substr(0, cutPoints[low]) + kHeaderEllipsis;
    }

    const std::string& GetHeaderProfileDisplayName(const std::string& name, float maxWidth) {
        static std::string s_cachedName;
        static std::string s_cachedResult;
        static float s_cachedMaxWidth = -1.0f;
        static float s_cachedFontSize = -1.0f;
        static const ImFont* s_cachedFont = nullptr;

        const float fontSize = ImGui::GetFontSize();
        const ImFont* font = ImGui::GetFont();
        if (name != s_cachedName || maxWidth != s_cachedMaxWidth || fontSize != s_cachedFontSize || font != s_cachedFont) {
            s_cachedResult = EllipsizeToWidth(name, maxWidth);
            s_cachedName = name;
            s_cachedMaxWidth = maxWidth;
            s_cachedFontSize = fontSize;
            s_cachedFont = font;
        }
        return s_cachedResult;
    }

    constexpr float kSearchBarWidthFraction = 0.3f;
    constexpr float kSearchBarMinWidth = 160.0f;
    constexpr float kSearchBarMaxWidth = 360.0f;

    void RenderConfigGuiSearchBar(bool basicModeEnabled, float totalWidth) {
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
        std::string requestedQuery;
        if (ConsumeGuiTestConfigSearchQueryRequest(requestedQuery)) {
            s_configGuiSearchState.query = std::move(requestedQuery);
        }
#endif

        ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            s_configGuiSearchState.focusInput = true;
        }

        const bool queryHasText = !s_configGuiSearchState.query.empty();
        const float clearButtonWidth = queryHasText
            ? ImGui::CalcTextSize(trc("button.clear")).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x
            : 0.0f;

        if (s_configGuiSearchState.focusInput) {
            ImGui::SetKeyboardFocusHere();
            s_configGuiSearchState.focusInput = false;
        }

        ImGui::SetNextItemWidth((std::max)(ImGui::GetFrameHeight(), totalWidth - clearButtonWidth));
        const bool changed = ImGui::InputTextWithHint("##ConfigGuiSearch", trc("config.search_hint"), &s_configGuiSearchState.query);
        RecordConfigSearchSectionInteractionRect("config.search_bar");

        if (queryHasText) {
            ImGui::SameLine();
            if (ImGui::SmallButton(trc("button.clear"))) {
                s_configGuiSearchState.query.clear();
            }
        }

        if (changed || queryHasText != !s_configGuiSearchState.query.empty()) {
            s_configGuiSearchState.lastResolvedQuery.clear();
        }

        ApplyConfigGuiSearchSelectionOverride(basicModeEnabled);
    }
}

std::vector<FontPickerOption> BuildFontPickerOptions(std::initializer_list<FontPickerOption> leadingOptions = {}) {
    const std::vector<SystemFontAsset>& systemFonts = GetSystemFontAssets();
    const std::string& defaultGuiFontPath = ConfigDefaults::CONFIG_DEFAULT_GUI_FONT_PATH;

    std::vector<FontPickerOption> options;
    options.reserve(leadingOptions.size() + 1 + GetBundledFontAssets().size() + systemFonts.size());
    for (const FontPickerOption& leadingOption : leadingOptions) {
        FontPickerOption option = leadingOption;
        option.section = FontPickerOptionSection::Special;
        options.push_back(std::move(option));
    }

    options.push_back({ defaultGuiFontPath, "font.preset.arial", {}, FontPickerOptionSection::Bundled });

    for (const BundledFontAsset& asset : GetBundledFontAssets()) {
        options.push_back({ asset.relativePath, asset.translationKey, {}, FontPickerOptionSection::Bundled });
    }

    for (const SystemFontAsset& asset : systemFonts) {
        if (PathsEqualIgnoreCase(asset.path, defaultGuiFontPath)) {
            continue;
        }
        options.push_back({ asset.path, nullptr, asset.displayName, FontPickerOptionSection::System });
    }

    return options;
}

const std::vector<FontPickerOption>& GetFontPickerOptions() {
    static const std::vector<FontPickerOption> options = BuildFontPickerOptions();
    return options;
}

const std::vector<FontPickerOption>& GetUseMainGuiFontPickerOptions() {
    static const std::vector<FontPickerOption> options =
        BuildFontPickerOptions({ { "", "font.preset.use_main_gui" } });
    return options;
}

const std::vector<NinjabrainPresetDefinition>& GetSortedEmbeddedNinjabrainPresets() {
    static const std::vector<NinjabrainPresetDefinition> presets = []() {
        std::vector<NinjabrainPresetDefinition> sortedPresets = GetEmbeddedNinjabrainPresets();
        std::stable_sort(sortedPresets.begin(), sortedPresets.end(),
                         [](const NinjabrainPresetDefinition& left, const NinjabrainPresetDefinition& right) {
                             auto presetRank = [](const std::string& presetId) {
                                 if (presetId == "compact") return 0;
                                 if (presetId == "ninjabrainbot") return 1;
                                 return 100;
                             };

                             const int leftRank = presetRank(left.id);
                             const int rightRank = presetRank(right.id);
                             if (leftRank != rightRank) {
                                 return leftRank < rightRank;
                             }

                             if (left.translationKey != right.translationKey) {
                                 return left.translationKey < right.translationKey;
                             }

                             return left.id < right.id;
                         });
        return sortedPresets;
    }();
    return presets;
}

std::string GetFontPickerOptionLabel(const FontPickerOption& option) {
    if (option.labelKey != nullptr) {
        return tr(option.labelKey);
    }

    return option.label;
}

std::string GetFontPickerCustomPreviewLabel(const std::string& currentPath) {
    if (currentPath.empty()) {
        return tr("font.preset.custom");
    }

    try {
        const std::filesystem::path path(Utf8ToWide(currentPath));
        const std::wstring filename = path.filename().wstring();
        if (!filename.empty()) {
            return WideToUtf8(filename);
        }
    } catch (const std::exception&) {
    }

    return currentPath;
}

bool ContainsTextIgnoreCase(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }

    const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char left, char right) {
        return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right));
    });
    return it != haystack.end();
}

bool DoesFontPickerOptionMatchSearch(const FontPickerOption& option, const std::string& searchQuery) {
    if (searchQuery.empty()) {
        return true;
    }

    const std::string label = GetFontPickerOptionLabel(option);
    return ContainsTextIgnoreCase(label, searchQuery) || ContainsTextIgnoreCase(option.path, searchQuery);
}

const FontPickerOption* FindMatchingFontPickerOption(const std::vector<FontPickerOption>& options, const std::string& path) {
    if (path.empty()) {
        for (const FontPickerOption& option : options) {
            if (option.path.empty()) {
                return &option;
            }
        }
    }

    const std::string normalizedPath = NormalizeBundledFontPath(path, g_toolscreenPath);
    for (const FontPickerOption& option : options) {
        if (option.path.empty()) {
            continue;
        }
        if (PathsEqualIgnoreCase(option.path, normalizedPath)) {
            return &option;
        }
    }

    return nullptr;
}

bool IsFontPickerUsingCustomSelection(const std::vector<FontPickerOption>& options, const FontPickerUiState& state,
                                      const std::string& currentPath) {
    return state.editingCustom || FindMatchingFontPickerOption(options, currentPath) == nullptr;
}

void SyncFontPickerUiState(FontPickerUiState& state, const std::vector<FontPickerOption>& options, const std::string& currentPath) {
    if (state.lastSeenPath != currentPath) {
        // Changed outside the picker, for example by a profile switch.
        state.lastSeenPath = currentPath;
        state.editingCustom = false;
        state.customPath.clear();
        state.editingCustomPathInput = false;
    }
    if (FindMatchingFontPickerOption(options, currentPath) == nullptr) {
        state.editingCustom = true;
        if (state.customPath != currentPath) {
            state.customPath = currentPath;
        }
    }
}

bool ApplyFontPickerPathValue(FontPickerUiState& state, const std::vector<FontPickerOption>& options, std::string& targetPath,
                              const std::string& rawPath, const std::function<void()>& onChanged) {
    const std::string normalizedPath = NormalizeBundledFontPath(rawPath, g_toolscreenPath);
    state.customPath = normalizedPath;
    state.editingCustom = (FindMatchingFontPickerOption(options, normalizedPath) == nullptr);

    if (PathsEqualIgnoreCase(targetPath, normalizedPath)) {
        if (targetPath != normalizedPath) {
            targetPath = normalizedPath;
            state.lastSeenPath = targetPath;
            onChanged();
            return true;
        }
        return false;
    }

    targetPath = normalizedPath;
    state.lastSeenPath = targetPath;
    onChanged();
    return true;
}

HWND GetSafeFileDialogOwner(HWND ownerHwnd) {
    if (ownerHwnd == nullptr || !IsWindow(ownerHwnd)) {
        return nullptr;
    }

    HWND foreground = GetForegroundWindow();
    DWORD ownerThreadId = GetWindowThreadProcessId(ownerHwnd, nullptr);
    DWORD currentThreadId = GetCurrentThreadId();
    if (foreground == ownerHwnd || ownerThreadId == currentThreadId) {
        return ownerHwnd;
    }

    return nullptr;
}

std::optional<std::string> BrowseForFontPath(const char* dialogTitle, const std::string& currentPath, const std::string& draftPath) {
    auto resolveCandidatePath = [](const std::string& rawPath) -> std::filesystem::path {
        if (rawPath.empty()) {
            return {};
        }

        return std::filesystem::path(Utf8ToWide(ResolveToolscreenRelativePath(rawPath, g_toolscreenPath)));
    };

    auto tryUseCandidateAsSelectedFile = [](const std::filesystem::path& candidatePath, std::wstring& outSelectedFile) {
        if (candidatePath.empty()) {
            return false;
        }

        std::error_code error;
        if (!std::filesystem::is_regular_file(candidatePath, error) || error) {
            return false;
        }

        outSelectedFile = candidatePath.wstring();
        return true;
    };

    auto tryUseCandidateAsInitialDirectory = [](const std::filesystem::path& candidatePath, std::wstring& outInitialDir) {
        if (candidatePath.empty()) {
            return false;
        }

        std::error_code error;
        if (std::filesystem::is_regular_file(candidatePath, error) && !error) {
            outInitialDir = candidatePath.parent_path().wstring();
            return true;
        }

        error.clear();
        if (std::filesystem::is_directory(candidatePath, error) && !error) {
            outInitialDir = candidatePath.wstring();
            return true;
        }

        const std::filesystem::path parentPath = candidatePath.parent_path();
        if (parentPath.empty()) {
            return false;
        }

        error.clear();
        if (std::filesystem::is_directory(parentPath, error) && !error) {
            outInitialDir = parentPath.wstring();
            return true;
        }

        return false;
    };

    const std::filesystem::path resolvedDraftPath = resolveCandidatePath(draftPath);
    const std::filesystem::path resolvedCurrentPath = resolveCandidatePath(currentPath);

    std::wstring selectedFile;
    if (!tryUseCandidateAsSelectedFile(resolvedDraftPath, selectedFile)) {
        tryUseCandidateAsSelectedFile(resolvedCurrentPath, selectedFile);
    }

    std::wstring initialDir = L"C:\\Windows\\Fonts";
    if (!g_toolscreenPath.empty()) {
        initialDir = (std::filesystem::path(g_toolscreenPath) / "fonts").wstring();
    }

    std::wstring candidateInitialDir;
    if (tryUseCandidateAsInitialDirectory(resolvedDraftPath, candidateInitialDir) ||
        tryUseCandidateAsInitialDirectory(resolvedCurrentPath, candidateInitialDir)) {
        initialDir = candidateInitialDir;
    }

    OPENFILENAMEW ofn = {};
    std::vector<wchar_t> selectedFileBuffer(32768, L'\0');
    if (!selectedFile.empty() && selectedFile.size() < selectedFileBuffer.size()) {
        wcsncpy_s(selectedFileBuffer.data(), selectedFileBuffer.size(), selectedFile.c_str(), _TRUNCATE);
    }

    std::wstring dialogTitleWide = Utf8ToWide(dialogTitle == nullptr ? "Select Font" : std::string(dialogTitle));
    static constexpr wchar_t kFilter[] = L"Font Files (*.ttf;*.otf;*.ttc)\0*.ttf;*.otf;*.ttc\0All Files (*.*)\0*.*\0";

    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetSafeFileDialogOwner(g_minecraftHwnd.load());
    ofn.lpstrFile = selectedFileBuffer.data();
    ofn.nMaxFile = static_cast<DWORD>(selectedFileBuffer.size());
    ofn.lpstrFilter = kFilter;
    ofn.nFilterIndex = 1;
    ofn.lpstrTitle = dialogTitleWide.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrInitialDir = initialDir.empty() ? nullptr : initialDir.c_str();

    if (!GetOpenFileNameW(&ofn)) {
        DWORD dialogError = CommDlgExtendedError();
        if (dialogError == FNERR_INVALIDFILENAME && !selectedFileBuffer.empty() && selectedFileBuffer[0] != L'\0') {
            selectedFileBuffer[0] = L'\0';
            if (GetOpenFileNameW(&ofn)) {
                return WideToUtf8(selectedFileBuffer.data());
            }
            dialogError = CommDlgExtendedError();
        }
        if (dialogError != 0) {
            Log("Font picker dialog failed for '" + std::string(dialogTitle == nullptr ? "Select Font" : dialogTitle) +
                "' with CommDlgExtendedError=" + std::to_string(dialogError));
        }
        return std::nullopt;
    }

    return WideToUtf8(selectedFileBuffer.data());
}

bool RenderFontPickerCombo(const char* comboId, float width, const std::vector<FontPickerOption>& options, std::string& currentPath,
                           FontPickerUiState& state, const std::function<void()>& onChanged) {
    SyncFontPickerUiState(state, options, currentPath);

    const FontPickerOption* selectedOption = FindMatchingFontPickerOption(options, currentPath);
    const bool usingCustomSelection = IsFontPickerUsingCustomSelection(options, state, currentPath);
    const std::string previewLabel = usingCustomSelection || selectedOption == nullptr
        ? GetFontPickerCustomPreviewLabel(currentPath)
        : GetFontPickerOptionLabel(*selectedOption);

    ImGui::SetNextItemWidth(width);
    const float popupWidth = (std::max)(width, 360.0f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(popupWidth, 0.0f), ImVec2(popupWidth, 420.0f));
    if (ImGui::BeginCombo(comboId, previewLabel.c_str())) {
        const bool comboJustOpened = !state.comboOpen;
        state.comboOpen = true;
        if (comboJustOpened) {
            state.searchQuery.clear();
            state.focusSearch = true;
        }

        const std::string searchInputId = std::string("##FontPickerSearch") + comboId;
        if (state.focusSearch) {
            ImGui::SetKeyboardFocusHere();
            state.focusSearch = false;
        }

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::InputTextWithHint(searchInputId.c_str(), trc("font.search_hint"), &state.searchQuery);
        ImGui::Spacing();

        bool anyFilteredOptions = false;

        auto renderSection = [&](FontPickerOptionSection section, const char* headerKey) {
            bool renderedHeader = false;

            for (const FontPickerOption& option : options) {
                if (option.section != section || !DoesFontPickerOptionMatchSearch(option, state.searchQuery)) {
                    continue;
                }

                if (!renderedHeader) {
                    ImGui::SeparatorText(trc(headerKey));
                    renderedHeader = true;
                }

                anyFilteredOptions = true;
                const bool isSelected = !usingCustomSelection && selectedOption != nullptr && PathsEqualIgnoreCase(option.path, selectedOption->path);
                const std::string itemLabel = GetFontPickerOptionLabel(option);
                const std::string selectableLabel = itemLabel + "##" + option.path;
                if (ImGui::Selectable(selectableLabel.c_str(), isSelected, 0, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                    state.searchQuery.clear();
                    ApplyFontPickerPathValue(state, options, currentPath, option.path, onChanged);
                }
                if (isSelected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
        };

        renderSection(FontPickerOptionSection::Special, "font.section.special");
        renderSection(FontPickerOptionSection::Bundled, "font.section.predefined");

        ImGui::SeparatorText(trc("font.section.custom"));
        if (ImGui::Selectable(trc("font.preset.custom"), usingCustomSelection, 0, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
            state.searchQuery.clear();
            state.editingCustom = true;
            if (state.customPath.empty() && selectedOption == nullptr) {
                state.customPath = currentPath;
            }
        }

        if (usingCustomSelection) {
            ImGui::SetItemDefaultFocus();
        }

        renderSection(FontPickerOptionSection::System, "font.section.system");

        if (!anyFilteredOptions && !state.searchQuery.empty()) {
            ImGui::TextDisabled("%s", trc("font.search_no_results"));
        }

        ImGui::EndCombo();
    } else {
        state.comboOpen = false;
        state.focusSearch = false;
        state.searchQuery.clear();
    }

    return IsFontPickerUsingCustomSelection(options, state, currentPath);
}

void RenderCustomFontPathEditor(const char* inputId, const char* browseButtonSuffix, float inputWidth,
                                const std::vector<FontPickerOption>& options, std::string& currentPath, FontPickerUiState& state,
                                const char* dialogTitle, const std::function<void()>& onChanged, const char* hintKey = nullptr) {
    SyncFontPickerUiState(state, options, currentPath);
    if (!IsFontPickerUsingCustomSelection(options, state, currentPath)) {
        return;
    }

    if (state.customPath.empty() && FindMatchingFontPickerOption(options, currentPath) == nullptr) {
        state.customPath = currentPath;
    }

    ImGui::SetNextItemWidth(inputWidth);
    if (state.editingCustomPathInput) {
        if (ImGui::InputText(inputId, &state.customPath)) {
            ApplyFontPickerPathValue(state, options, currentPath, state.customPath, onChanged);
        }
        state.editingCustomPathInput = ImGui::IsItemActive();
    } else {
        state.customPathDisplay = FileNameForDisplay(state.customPath);
        ImGui::InputText(inputId, &state.customPathDisplay, ImGuiInputTextFlags_ReadOnly);
        if (ImGui::IsItemActivated()) {
            state.editingCustomPathInput = true;
            ImGui::SetKeyboardFocusHere(-1);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button((tr("button.browse") + browseButtonSuffix).c_str())) {
        if (const std::optional<std::string> selectedPath = BrowseForFontPath(dialogTitle, currentPath, state.customPath)) {
            state.customPath = *selectedPath;
            ApplyFontPickerPathValue(state, options, currentPath, state.customPath, onChanged);
        }
    }
    if (hintKey != nullptr) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trc(hintKey));
    }
}

struct MaskedPathEdit {
    std::string buffer;
    bool focusPending = false;
};

std::atomic<uint32_t> s_settingsGuiCloseCount{ 0 };

bool RenderMaskedPathInput(const char* label, std::string& path) {
    static std::unordered_map<ImGuiID, MaskedPathEdit> s_edits;
    // A path that was still being typed when the settings closed must not come back later.
    static uint32_t s_editsCloseCount = 0;
    const uint32_t closeCount = s_settingsGuiCloseCount.load(std::memory_order_acquire);
    if (s_editsCloseCount != closeCount) {
        s_edits.clear();
        s_editsCloseCount = closeCount;
    }
    const ImGuiID id = ImGui::GetID(label);
    const auto it = s_edits.find(id);
    bool changed = false;
    if (it != s_edits.end()) {
        ImGui::PushID("##maskedpathedit");
        if (it->second.focusPending) {
            ImGui::SetKeyboardFocusHere();
            it->second.focusPending = false;
        }
        const bool committed = ImGui::InputTextWithHint(label, trc("label.path_hint"), &it->second.buffer,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
        const bool deactivated = ImGui::IsItemDeactivated();
        ImGui::PopID();
        if (committed || deactivated) {
            if (!it->second.buffer.empty()) {
                path = it->second.buffer;
                changed = true;
            }
            s_edits.erase(id);
        }
    } else {
        std::string fileName = FileNameForDisplay(path);
        ImGui::InputText(label, &fileName, ImGuiInputTextFlags_ReadOnly);
        if (ImGui::IsItemActivated()) {
            s_edits[id] = MaskedPathEdit{ std::string(), true };
        }
    }
    RecordConfigSearchSectionInteractionRect(("masked_path." + std::string(label)).c_str());
    return changed;
}

// A name that is being typed. It is applied once typing has finished.
struct PendingNameEdit {
    int index = -1;
    std::string oldName;
    std::string newName;
};

PendingNameEdit s_browserOverlayNameEdit; // A new name reloads the page.
PendingNameEdit s_modeNameEdit;           // Hotkeys and other settings refer to the mode by name.

// Call after drawing the text field of the item with this index. finish applies the name when the field is no longer active.
template <typename Finish>
void UpdatePendingNameEdit(PendingNameEdit& edit, int index, const std::string& oldName, const std::string& typedName, Finish finish) {
    const bool active = ImGui::IsItemActive();
    if (active && edit.index != index) {
        finish();
        edit = { index, oldName, typedName };
    }
    if (edit.index == index) {
        edit.newName = typedName;
        if (!active) { finish(); }
    }
}

void FinishModeNameEdit() {
    const PendingNameEdit edit = std::exchange(s_modeNameEdit, {});
    // Another name means that the list has been replaced since, by a profile switch for example.
    if (edit.index < 0 || edit.index >= (int)g_config.modes.size() || g_config.modes[edit.index].id != edit.oldName ||
        edit.newName.empty() || edit.newName == edit.oldName || HasDuplicateModeName(edit.newName, edit.index) ||
        IsHardcodedMode(edit.newName)) {
        return;
    }
    RenameMode(edit.index, edit.newName);
}

// Returns true if it renamed the overlay.
bool FinishBrowserOverlayNameEdit() {
    const PendingNameEdit edit = std::exchange(s_browserOverlayNameEdit, {});
    if (edit.index < 0 || edit.index >= (int)g_config.browserOverlays.size()) { return false; }

    // Another name means that the list has been replaced since, by a profile switch for example.
    BrowserOverlayConfig& overlay = g_config.browserOverlays[edit.index];
    if (overlay.name != edit.oldName || edit.newName.empty() || edit.newName == edit.oldName ||
        HasDuplicateBrowserOverlayName(edit.newName, edit.index)) {
        return false;
    }

    RemoveBrowserOverlayFromCache(edit.oldName);
    for (auto& mode : g_config.modes) { RenameModeSource(mode, ModeSourceType::BrowserOverlay, edit.oldName, edit.newName); }
    overlay.name = edit.newName;
    g_configIsDirty = true;
    return true;
}

// The highlighted rows of the Mirrors tab.
std::string s_mirrorsTabSelectedMirror;
std::string s_mirrorsTabSelectedGroup;

// Renames an overlay of any type except browser overlays, with everything that refers to it by name.
void RenameOverlay(ModeSourceType type, std::string& name, const std::string& newName) {
    const std::string oldName = std::exchange(name, newName);
    for (auto& mode : g_config.modes) { RenameModeSource(mode, type, oldName, newName); }
    g_configIsDirty = true;

    if (type == ModeSourceType::Mirror) {
        for (auto& group : g_config.mirrorGroups) {
            for (auto& item : group.mirrors) {
                if (item.mirrorId == oldName) { item.mirrorId = newName; }
            }
        }
        {
            std::unique_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
            auto it = g_mirrorInstances.find(oldName);
            if (it != g_mirrorInstances.end()) {
                auto node = g_mirrorInstances.extract(it);
                node.key() = newName;
                node.mapped().cachedRenderState.isValid = false;
                node.mapped().forceUpdateFrames = 3;
                g_mirrorInstances.insert(std::move(node));
            }
        }
        {
            // The capture thread has to use the new name too.
            std::lock_guard<std::mutex> lock(g_threadedMirrorConfigMutex);
            for (auto& conf : g_threadedMirrorConfigs) {
                if (conf.name == oldName) {
                    conf.name = newName;
                    break;
                }
            }
        }
        if (s_mirrorsTabSelectedMirror == oldName) { s_mirrorsTabSelectedMirror = newName; }
    } else if (type == ModeSourceType::MirrorGroup) {
        if (s_mirrorsTabSelectedGroup == oldName) { s_mirrorsTabSelectedGroup = newName; }
    } else if (type == ModeSourceType::Image) {
        // Render looks images up by name; re-key the loaded texture so it stays visible.
        std::lock_guard<std::mutex> lock(g_userImagesMutex);
        auto it = g_userImages.find(oldName);
        if (it != g_userImages.end() && g_userImages.find(newName) == g_userImages.end()) {
            auto node = g_userImages.extract(it);
            node.key() = newName;
            g_userImages.insert(std::move(node));
        }
    } else if (type == ModeSourceType::WindowOverlay) {
        // Render and capture look overlays up by name; re-key the cache entry so it stays visible.
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto it = g_windowOverlayCache.find(oldName);
        if (it != g_windowOverlayCache.end() && g_windowOverlayCache.find(newName) == g_windowOverlayCache.end()) {
            auto node = g_windowOverlayCache.extract(it);
            node.key() = newName;
            g_windowOverlayCache.insert(std::move(node));
        }
    }
}

// Name edits by ModeSourceType. Browser overlays have their own above.
PendingNameEdit s_overlayNameEdits[4];

// Returns true if it renamed the overlay. Also call it when the section of the edited overlay is collapsed.
bool FinishOverlayNameEdit(ModeSourceType type) {
    const PendingNameEdit edit = std::exchange(s_overlayNameEdits[static_cast<size_t>(type)], {});
    if (edit.index < 0) { return false; }

    const auto finish = [&](auto& overlays, bool (*isDuplicate)(const std::string&, size_t)) {
        const size_t index = static_cast<size_t>(edit.index);
        // Another name means that the list has been replaced since, by a profile switch for example.
        if (index >= overlays.size() || overlays[index].name != edit.oldName || edit.newName.empty() ||
            edit.newName == edit.oldName || isDuplicate(edit.newName, index)) {
            return false;
        }
        RenameOverlay(type, overlays[index].name, edit.newName);
        return true;
    };
    switch (type) {
    case ModeSourceType::Mirror:
        return finish(g_config.mirrors, &HasDuplicateMirrorName);
    case ModeSourceType::MirrorGroup:
        return finish(g_config.mirrorGroups, &HasDuplicateMirrorGroupName);
    case ModeSourceType::Image:
        return finish(g_config.images, &HasDuplicateImageName);
    case ModeSourceType::WindowOverlay:
        return finish(g_config.windowOverlays, &HasDuplicateWindowOverlayName);
    default:
        return false;
    }
}

// The text for the name field: what is being typed, or else the current name.
std::string GetOverlayNameEditText(ModeSourceType type, int index, const std::string& name) {
    const PendingNameEdit& edit = s_overlayNameEdits[static_cast<size_t>(type)];
    return edit.index == index ? edit.newName : name;
}

// Call right after drawing the name field.
void UpdateOverlayNameEdit(ModeSourceType type, int index, const std::string& oldName, const std::string& typedName) {
    UpdatePendingNameEdit(s_overlayNameEdits[static_cast<size_t>(type)], index, oldName, typedName,
                          [type] { FinishOverlayNameEdit(type); });
}

// A free name for a copy.
std::string MakeCopyItemName(const std::string& name, size_t itemCount, bool (*isDuplicate)(const std::string&, size_t)) {
    const std::string copyName = tr("overlays.copy_name", name.c_str());
    std::string freeName = copyName;
    for (int number = 2; isDuplicate(freeName, itemCount); ++number) { freeName = copyName + " " + std::to_string(number); }
    return freeName;
}

void AddOverlayToCurrentMode(ModeSourceType type, const std::string& id) {
    const std::string currentModeId = GetPublishedCurrentModeId();
    for (auto& mode : g_config.modes) {
        if (mode.id == currentModeId) {
            AddModeSource(mode, type, id);
            break;
        }
    }
}

// Whether an enabled part of the mode draws this overlay. Mirrors can also be drawn by a group.
bool DoesModeShowOverlay(const ModeConfig& mode, ModeSourceType type, const std::string& id) {
    return std::any_of(mode.sources.begin(), mode.sources.end(), [&](const ModeSourceRef& source) {
        if (source.type == type) { return source.id == id; }
        if (type != ModeSourceType::Mirror || source.type != ModeSourceType::MirrorGroup) { return false; }
        return std::any_of(g_config.mirrorGroups.begin(), g_config.mirrorGroups.end(), [&](const MirrorGroupConfig& group) {
            return group.name == source.id && std::any_of(group.mirrors.begin(), group.mirrors.end(),
                                                          [&](const MirrorGroupItem& item) { return item.enabled && item.mirrorId == id; });
        });
    });
}

std::string ListModesShowingOverlay(ModeSourceType type, const std::string& id) {
    std::string names;
    for (const auto& mode : g_config.modes) {
        if (DoesModeShowOverlay(mode, type, id)) { names += (names.empty() ? "" : ", ") + mode.id; }
    }
    return names;
}

// Call right after the collapsible row of the overlay, on the same line.
void RenderOverlayUnusedNote(ModeSourceType type, const std::string& id) {
    for (const auto& mode : g_config.modes) {
        if (DoesModeShowOverlay(mode, type, id)) { return; }
    }
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "%s", trc("overlays.not_in_any_mode"));
}

// The same choice as the Sources list of each mode in the Modes tab.
void RenderOverlayModesEditor(ModeSourceType type, const std::string& id) {
    if (id.empty()) { return; }
    const std::string names = ListModesShowingOverlay(type, id);
    const std::string label = tr("overlays.shown_in_modes", names.empty() ? trc("overlays.no_modes") : names.c_str());
    const bool open = ImGui::TreeNodeEx("##shown_in_modes", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str());
    RecordConfigSearchSectionInteractionRect(("overlays.shown_in_modes." + id).c_str());
    if (!open) { return; }

    for (auto& mode : g_config.modes) {
        bool listed = std::any_of(mode.sources.begin(), mode.sources.end(),
                                  [&](const ModeSourceRef& source) { return source.type == type && source.id == id; });
        if (ImGui::Checkbox((mode.id + "##shown_in_mode").c_str(), &listed)) {
            if (listed) {
                AddModeSource(mode, type, id);
            } else {
                RemoveAllModeSources(mode, type, id);
            }
            g_configIsDirty = true;
        }
        RecordConfigSearchSectionInteractionRect(("overlays.shown_in_mode." + mode.id).c_str());
        if (!listed && DoesModeShowOverlay(mode, type, id)) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", trc("overlays.shown_by_group"));
        }
    }
    ImGui::TreePop();
}

// For delete prompts. Call after the question.
void RenderOverlayDeleteDetails(ModeSourceType type, const std::string& id) {
    const std::string modes = ListModesShowingOverlay(type, id);
    if (!modes.empty()) { ImGui::TextUnformatted(tr("overlays.delete_used_in_modes", modes.c_str()).c_str()); }
    if (type == ModeSourceType::Mirror) {
        std::string groups;
        for (const auto& group : g_config.mirrorGroups) {
            if (std::any_of(group.mirrors.begin(), group.mirrors.end(), [&](const MirrorGroupItem& item) { return item.mirrorId == id; })) {
                groups += (groups.empty() ? "" : ", ") + group.name;
            }
        }
        if (!groups.empty()) { ImGui::TextUnformatted(tr("overlays.delete_used_in_groups", groups.c_str()).c_str()); }
    }
    ImGui::TextUnformatted(trc("overlays.delete_cannot_undo"));
}

// The switch is also the "Edit overlays" icon in the title bar.
void RenderOverlayDragHint() {
    ImGui::TextWrapped("%s", trc("overlays.drag_hint"));
    bool editorOn = g_overlayEditorMode.load(std::memory_order_relaxed);
    if (ImGui::Checkbox(trc("overlays.edit_overlays"), &editorOn)) { g_overlayEditorMode.store(editorOn, std::memory_order_relaxed); }
    RecordConfigSearchSectionInteractionRect("overlays.edit_overlays");
}

// Overlays of one kind that their hotkey has hidden.
void RenderOverlaysHiddenWarning(std::atomic<bool>& visible) {
    if (visible.load(std::memory_order_acquire)) { return; }
    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "%s", trc("overlays.hidden_by_hotkey"));
    ImGui::SameLine();
    if (ImGui::SmallButton(trc("overlays.show_now"))) { visible.store(true, std::memory_order_release); }
    RecordConfigSearchSectionInteractionRect("overlays.show_now");
}

enum class UploadStatus {
    Idle,
    Uploading,
    Success,
    Error,
};

enum class UploadClipboardTarget {
    None,
    ShareUrl,
};

struct UploadUiState {
    UploadStatus status = UploadStatus::Idle;
    std::string shareUrl;
    std::string error;
    bool shareUrlAutoCopied = false;
    UploadClipboardTarget clipboardTarget = UploadClipboardTarget::None;
};

struct MclogsUploadEndpoint {
    const wchar_t* apiUrl = nullptr;
    const char* serviceName = nullptr;
};

std::mutex s_uploadUiMutex;
UploadUiState s_debugInfoUploadUiState;

constexpr MclogsUploadEndpoint kPrimaryMclogsUploadEndpoint{ L"https://api.mclo.gs/1/log", "api.mclo.gs" };
constexpr MclogsUploadEndpoint kFallbackMclogsUploadEndpoint{ L"https://api.mclogs.minestrator.com/1/log",
                                                              "api.mclogs.minestrator.com" };
constexpr size_t kMclogsMaxContentBytes = 10u * 1024u * 1024u;
constexpr size_t kMclogsMaxContentLines = 25000u;
constexpr size_t kMclogsMaxResponseBytes = 1u * 1024u * 1024u;

struct HttpJsonResponse {
    DWORD statusCode = 0;
    std::string contentType;
    std::string body;
};

size_t CountTextLines(const std::string& text) {
    if (text.empty()) {
        return 0;
    }
    return static_cast<size_t>(std::count(text.begin(), text.end(), '\n')) + 1;
}

std::string QueryWinHttpHeaderString(HINTERNET request, DWORD headerQuery) {
    DWORD bufferSize = 0;
    if (WinHttpQueryHeaders(request, headerQuery, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &bufferSize,
                            WINHTTP_NO_HEADER_INDEX)) {
        return std::string();
    }

    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bufferSize == 0) {
        return std::string();
    }

    std::wstring buffer(bufferSize / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, headerQuery, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &bufferSize,
                             WINHTTP_NO_HEADER_INDEX)) {
        return std::string();
    }

    if (!buffer.empty() && buffer.back() == L'\0') {
        buffer.pop_back();
    }
    return WideToUtf8(buffer);
}

std::string UrlEncodeFormField(const std::string& value) {
    static constexpr char kHexDigits[] = "0123456789ABCDEF";

    std::string encoded;
    encoded.reserve(value.size() * 3);
    for (unsigned char ch : value) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
            ch == '.' || ch == '~') {
            encoded.push_back(static_cast<char>(ch));
        } else if (ch == ' ') {
            encoded.push_back('+');
        } else {
            encoded.push_back('%');
            encoded.push_back(kHexDigits[(ch >> 4) & 0x0F]);
            encoded.push_back(kHexDigits[ch & 0x0F]);
        }
    }
    return encoded;
}

std::string FormatResponseBodyForLog(const std::string& responseBody) {
    if (responseBody.empty()) {
        return "<empty>";
    }
    return RedactMclogsResponse(responseBody);
}

bool IsSuccessfulHttpStatusCode(DWORD statusCode) {
    return statusCode >= 200 && statusCode < 300;
}

void LogMclogsHttpResponse(const char* serviceName, const HttpJsonResponse& response) {
    Log(std::string(serviceName) + " response HTTP status: " +
        (response.statusCode == 0 ? std::string("<unavailable>") : std::to_string(response.statusCode)));
    Log(std::string(serviceName) + " response content type: " +
        (response.contentType.empty() ? std::string("<unavailable>") : response.contentType));
    Log(std::string(serviceName) + " response body: " + FormatResponseBodyForLog(response.body));
}

UploadUiState GetDebugInfoUploadUiState() {
    std::lock_guard<std::mutex> lock(s_uploadUiMutex);
    return s_debugInfoUploadUiState;
}

void SetDebugInfoUploadUiStateUploading() {
    std::lock_guard<std::mutex> lock(s_uploadUiMutex);
    s_debugInfoUploadUiState = {};
    s_debugInfoUploadUiState.status = UploadStatus::Uploading;
}

void SetDebugInfoUploadUiStateSuccess(std::string shareUrl) {
    std::lock_guard<std::mutex> lock(s_uploadUiMutex);
    s_debugInfoUploadUiState = {};
    s_debugInfoUploadUiState.status = UploadStatus::Success;
    s_debugInfoUploadUiState.shareUrl = std::move(shareUrl);
}

void SetDebugInfoUploadUiStateError(std::string error) {
    std::lock_guard<std::mutex> lock(s_uploadUiMutex);
    s_debugInfoUploadUiState = {};
    s_debugInfoUploadUiState.status = UploadStatus::Error;
    s_debugInfoUploadUiState.error = std::move(error);
}

void MarkDebugInfoUploadShareUrlAutoCopied() {
    std::lock_guard<std::mutex> lock(s_uploadUiMutex);
    s_debugInfoUploadUiState.shareUrlAutoCopied = true;
    s_debugInfoUploadUiState.clipboardTarget = UploadClipboardTarget::ShareUrl;
}

void SetDebugInfoUploadClipboardTarget(UploadClipboardTarget target) {
    std::lock_guard<std::mutex> lock(s_uploadUiMutex);
    s_debugInfoUploadUiState.clipboardTarget = target;
}

std::string ExtractMclogsErrorMessage(const std::string& responseBody) {
    if (responseBody.empty()) {
        return std::string();
    }

    try {
        const nlohmann::json parsed = nlohmann::json::parse(responseBody);
        if (parsed.is_object()) {
            const std::string error = parsed.value("error", std::string());
            if (!error.empty()) {
                return error;
            }
        }
    } catch (...) {
    }

    constexpr size_t kMaxErrorLength = 240;
    if (responseBody.size() <= kMaxErrorLength) {
        return responseBody;
    }
    return responseBody.substr(0, kMaxErrorLength) + "...";
}

bool HttpPostToString(const std::wstring& url, const std::wstring& requestHeaders, const std::string& requestBody,
                      HttpJsonResponse& outResponse, std::string& outError) {
    outResponse = {};
    URL_COMPONENTS urlComp{};
    urlComp.dwStructSize = sizeof(urlComp);
    urlComp.dwSchemeLength = static_cast<DWORD>(-1);
    urlComp.dwHostNameLength = static_cast<DWORD>(-1);
    urlComp.dwUrlPathLength = static_cast<DWORD>(-1);
    urlComp.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &urlComp)) {
        outError = "WinHttpCrackUrl failed";
        return false;
    }
    if (!urlComp.lpszHostName || urlComp.dwHostNameLength == 0 ||
        (urlComp.nScheme != INTERNET_SCHEME_HTTP && urlComp.nScheme != INTERNET_SCHEME_HTTPS)) {
        outError = "URL must contain an HTTP or HTTPS host";
        return false;
    }

    const std::wstring host(urlComp.lpszHostName, urlComp.dwHostNameLength);
    std::wstring path(urlComp.lpszUrlPath ? std::wstring(urlComp.lpszUrlPath, urlComp.dwUrlPathLength) : L"/");
    if (urlComp.lpszExtraInfo && urlComp.dwExtraInfoLength > 0) {
        path.append(urlComp.lpszExtraInfo, urlComp.dwExtraInfoLength);
    }

    HINTERNET hSession = WinHttpOpen(L"Toolscreen/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        outError = "WinHttpOpen failed";
        return false;
    }

    WinHttpSetTimeouts(hSession, 5000, 5000, 10000, 10000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), urlComp.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        outError = "WinHttpConnect failed";
        return false;
    }

    DWORD requestFlags = 0;
    if (urlComp.nScheme == INTERNET_SCHEME_HTTPS) {
        requestFlags |= WINHTTP_FLAG_SECURE;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, requestFlags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        outError = "WinHttpOpenRequest failed";
        return false;
    }

    bool ok = false;
    do {
        if (requestBody.size() > std::numeric_limits<DWORD>::max()) {
            outError = "HTTP request body is too large";
            break;
        }
        const DWORD requestSize = static_cast<DWORD>(requestBody.size());
        if (!WinHttpSendRequest(hRequest, requestHeaders.c_str(), static_cast<DWORD>(-1L), const_cast<char*>(requestBody.data()), requestSize,
                                requestSize, 0)) {
            outError = "WinHttpSendRequest failed";
            break;
        }

        if (!WinHttpReceiveResponse(hRequest, nullptr)) {
            outError = "WinHttpReceiveResponse failed";
            break;
        }

        DWORD statusCode = 0;
        DWORD statusCodeSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &statusCode, &statusCodeSize, WINHTTP_NO_HEADER_INDEX)) {
            outError = "WinHttpQueryHeaders(status) failed";
            break;
        }

        outResponse.statusCode = statusCode;
        outResponse.contentType = QueryWinHttpHeaderString(hRequest, WINHTTP_QUERY_CONTENT_TYPE);

        outResponse.body.clear();
        while (true) {
            DWORD bytesAvailable = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &bytesAvailable)) {
                outError = "WinHttpQueryDataAvailable failed";
                break;
            }
            if (bytesAvailable == 0) {
                break;
            }
            if (outResponse.body.size() > kMclogsMaxResponseBytes ||
                bytesAvailable > kMclogsMaxResponseBytes - outResponse.body.size()) {
                outError = "HTTP response exceeded the size limit";
                break;
            }

            std::string chunk;
            chunk.resize(bytesAvailable);
            DWORD bytesRead = 0;
            if (!WinHttpReadData(hRequest, chunk.data(), bytesAvailable, &bytesRead)) {
                outError = "WinHttpReadData failed";
                break;
            }

            chunk.resize(bytesRead);
            outResponse.body += chunk;
        }

        if (!outError.empty()) {
            break;
        }

        if (statusCode < 200 || statusCode >= 300) {
            const std::string responseError = ExtractMclogsErrorMessage(outResponse.body);
            outError = "HTTP status " + std::to_string(statusCode);
            if (!outResponse.contentType.empty()) {
                outError += " (" + outResponse.contentType + ")";
            }
            if (!responseError.empty()) {
                outError += ": " + responseError;
            }
            break;
        }

        ok = true;
    } while (false);

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool ReadTextFileToString(const std::wstring& path, std::string& outContents, std::string& outError) {
    outContents.clear();
    outError.clear();

    try {
        std::ifstream in(std::filesystem::path(path), std::ios::binary | std::ios::ate);
        if (!in.is_open()) {
            outError = "Failed to open file: " + WideToUtf8(path);
            return false;
        }

        const std::streamoff size = in.tellg();
        if (size < 0) {
            outError = "Failed to determine file size: " + WideToUtf8(path);
            return false;
        }

        outContents.resize(static_cast<size_t>(size));
        in.seekg(0, std::ios::beg);
        if (!outContents.empty()) {
            in.read(outContents.data(), size);
            if (!in) {
                outError = "Failed to read file: " + WideToUtf8(path);
                return false;
            }
        }

        return true;
    } catch (const std::exception& e) {
        outError = std::string("Failed to read file '") + WideToUtf8(path) + "': " + e.what();
        return false;
    }
}

bool GetMinecraftInstanceDirectory(std::wstring& outDirectory, std::string& outError) {
    outDirectory.clear();
    outError.clear();

    outDirectory = GetEnvironmentVariableWide(L"INST_MC_DIR");
    if (!outDirectory.empty()) {
        return true;
    }

    // Launchers that do not set it still start the game in its own folder.
    std::error_code error;
    const std::filesystem::path workingDirectory = std::filesystem::current_path(error);
    if (!error && std::filesystem::exists(workingDirectory / L"logs" / L"latest.log", error)) {
        outDirectory = workingDirectory.wstring();
        return true;
    }

    outError = "INST_MC_DIR is not set and the working directory has no logs/latest.log.";
    return false;
}

void AppendDebugInfoSection(std::string& outBundle, const std::string& title, const std::string& path, const std::string& body) {
    outBundle += "========================================\n";
    outBundle += title + "\n";
    if (!path.empty()) {
        outBundle += "Path: " + path + "\n";
    }
    outBundle += "========================================\n";
    outBundle += body.empty() ? std::string("<empty>\n") : body;
    if (outBundle.empty() || outBundle.back() != '\n') {
        outBundle.push_back('\n');
    }
    outBundle.push_back('\n');
}

std::string RedactUrlForUpload(const std::string& url) {
    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) { return url.empty() ? url : "<redacted>"; }

    const size_t authorityStart = schemeEnd + 3;
    const size_t authorityEnd = url.find_first_of("/\\?#", authorityStart);
    std::string host = url.substr(authorityStart, authorityEnd == std::string::npos ? std::string::npos : authorityEnd - authorityStart);
    const size_t loginEnd = host.rfind('@');
    if (loginEnd != std::string::npos) { host.erase(0, loginEnd + 1); }

    std::string redacted = url.substr(0, authorityStart) + host;
    if (authorityEnd != std::string::npos && authorityEnd + 1 < url.size()) { redacted += "/<redacted>"; }
    return redacted;
}

// Minecraft before 1.13 writes "(Session ID is token:...)" to its log, which holds the login token.
void HideSessionId(std::string& log) {
    constexpr std::string_view kMarker = "Session ID is ";
    for (size_t at = log.find(kMarker); at != std::string::npos; at = log.find(kMarker, at)) {
        at += kMarker.size();
        const size_t end = (std::min)(log.find_first_of(")\r\n", at), log.size());
        log.replace(at, end - at, "<hidden>");
    }
}

// Only looks at the values, so that a player called "mode" does not make the config unreadable.
std::string HidePlayerInConfig(const std::string& toml, const std::set<std::string>& names, const std::set<std::string>& uuids) {
    std::string result;
    std::istringstream lines(toml);
    for (std::string line; std::getline(lines, line);) {
        const size_t equals = line.find(" = ");
        const size_t valueStart = line.starts_with('[') ? line.size() : (equals == std::string::npos ? 0 : equals + 3);
        result += line.substr(0, valueStart) + HidePlayer(line.substr(valueStart), names, uuids) + "\n";
    }
    return result;
}

bool BuildDebugInfoUploadText(std::string& outBundle, std::string& outError) {
    outBundle.clear();
    outError.clear();

    Config configSnapshot = g_config;
    configSnapshot.configVersion = GetConfigVersion();
    RedactBrowserOverlaySecrets(configSnapshot);

    std::string configToml;
    if (!SerializeConfigToTomlString(configSnapshot, configToml)) {
        outError = "Failed to generate config TOML.";
        return false;
    }

    Log("Preparing debug info upload bundle.");
    FlushLogs();

    std::wstring toolscreenLogPath;
    std::string toolscreenLogText;
    if (g_toolscreenPath.empty()) {
        toolscreenLogText = "[Unavailable] Toolscreen path is empty.\n";
    } else {
        const std::wstring toolscreenLogsDirectory = (std::filesystem::path(g_toolscreenPath) / L"logs").wstring();
        if (!GetCurrentProcessLogFilePath(toolscreenLogsDirectory, toolscreenLogPath)) {
            toolscreenLogText = "[Unavailable] Could not resolve the active Toolscreen log file for this process.\n";
        } else {
            std::string readError;
            if (!ReadTextFileToString(toolscreenLogPath, toolscreenLogText, readError)) {
                toolscreenLogText = "[Unavailable] " + readError + "\n";
            }
        }
    }

    std::wstring minecraftInstanceDirectory;
    std::wstring minecraftLogPath;
    std::string minecraftLogText;
    std::string minecraftInstanceError;
    if (!GetMinecraftInstanceDirectory(minecraftInstanceDirectory, minecraftInstanceError)) {
        minecraftLogText = "[Unavailable] " + minecraftInstanceError + "\n";
    } else {
        minecraftLogPath = (std::filesystem::path(minecraftInstanceDirectory) / L"logs" / L"latest.log").wstring();
        std::string readError;
        if (!ReadTextFileToString(minecraftLogPath, minecraftLogText, readError)) {
            minecraftLogText = "[Unavailable] " + readError + "\n";
        }
    }

    // Before anything is hidden or cut out. Most launchers pass the name on the command line, the others leave it to the log.
    std::set<std::string> playerNames;
    std::set<std::string> playerUuids;
    FindPlayer(WideToUtf8(GetCommandLineW()), playerNames, playerUuids);
    FindPlayer(minecraftLogText, playerNames, playerUuids);
    const auto hidePlayer = [&](const std::string& text) { return HidePlayer(text, playerNames, playerUuids); };

    outBundle += "========================================\n";
    outBundle += "Toolscreen Debug Info Upload\n";
    outBundle += "Toolscreen Version: " + GetToolscreenVersionString() + "\n";
    outBundle += "Config Version: " + std::to_string(GetConfigVersion()) + "\n";
    outBundle += "Toolscreen Directory: " + (g_toolscreenPath.empty() ? std::string("<unavailable>") : hidePlayer(WideToUtf8(g_toolscreenPath))) + "\n";
    outBundle += "Minecraft Instance Directory: " +
                 (minecraftInstanceDirectory.empty() ? std::string("<unavailable>") : hidePlayer(WideToUtf8(minecraftInstanceDirectory))) + "\n";
    outBundle += "========================================\n\n";

    // The config comes first and the logs share the rest, because the service cuts off what is over its limits.
    AppendDebugInfoSection(outBundle, "Effective Config State", std::string(), HidePlayerInConfig(configToml, playerNames, playerUuids));

    HideSessionId(minecraftLogText);
    toolscreenLogText = hidePlayer(HideAccountArguments(toolscreenLogText));
    minecraftLogText = hidePlayer(HideAccountArguments(minecraftLogText));
    constexpr size_t kHeaderLines = 32;
    constexpr size_t kHeaderBytes = 8192;
    const size_t usedLines = CountTextLines(outBundle) + kHeaderLines;
    const size_t usedBytes = outBundle.size() + kHeaderBytes;
    const size_t linesLeft = kMclogsMaxContentLines - (std::min)(kMclogsMaxContentLines, usedLines);
    const size_t bytesLeft = kMclogsMaxContentBytes - (std::min)(kMclogsMaxContentBytes, usedBytes);
    const auto shareOf = [](size_t left, size_t otherLog) { return (std::max)(left / 2, left - (std::min)(left, otherLog)); };
    const size_t toolscreenLines = CountTextLines(toolscreenLogText);
    const size_t minecraftLines = CountTextLines(minecraftLogText);
    AppendDebugInfoSection(outBundle, "Toolscreen Log", hidePlayer(WideToUtf8(toolscreenLogPath)),
                           TrimLogMiddle(toolscreenLogText, shareOf(linesLeft, minecraftLines), shareOf(bytesLeft, minecraftLogText.size())));
    AppendDebugInfoSection(outBundle, "Minecraft latest.log", hidePlayer(WideToUtf8(minecraftLogPath)),
                           TrimLogMiddle(minecraftLogText, shareOf(linesLeft, toolscreenLines), shareOf(bytesLeft, toolscreenLogText.size())));
    return true;
}

bool ParseMclogsUploadResponse(const HttpJsonResponse& response, std::string& outShareUrl, std::string& outError) {
    try {
        const nlohmann::json responseJson = nlohmann::json::parse(response.body);
        if (!responseJson.value("success", false)) {
            outError = responseJson.value("error", std::string("Upload failed."));
            return false;
        }

        outShareUrl = responseJson.value("url", std::string());
        if (outShareUrl.empty()) {
            outError = "Upload succeeded but no URL was returned.";
            return false;
        }

        return true;
    } catch (const std::exception& e) {
        outError = std::string("Failed to parse upload response: ") + e.what();
        return false;
    }
}

bool UploadTextToMclogsEndpoint(const MclogsUploadEndpoint& endpoint, const std::string& uploadLabel, const std::string& requestBody,
                                const std::wstring& requestHeaders, size_t contentBytes, size_t contentLines, std::string& outShareUrl,
                                std::string& outError, DWORD& outStatusCode) {
    outStatusCode = 0;
    Log("Uploading " + uploadLabel + " to " + std::string(endpoint.serviceName) + " (content " + std::to_string(contentBytes) +
        " bytes, " + std::to_string(contentLines) + " lines; HTTP payload " + std::to_string(requestBody.size()) + " bytes).");

    HttpJsonResponse response;
    std::string requestError;
    if (!HttpPostToString(endpoint.apiUrl, requestHeaders, requestBody, response, requestError)) {
        outStatusCode = response.statusCode;
        LogMclogsHttpResponse(endpoint.serviceName, response);
        outError = std::move(requestError);
        return false;
    }

    outStatusCode = response.statusCode;
    LogMclogsHttpResponse(endpoint.serviceName, response);
    return ParseMclogsUploadResponse(response, outShareUrl, outError);
}

bool UploadTextToMclogs(const std::string& uploadLabel, const std::string& textContent, std::string& outShareUrl, std::string& outError) {
    try {
        const size_t textLineCount = CountTextLines(textContent);
        if (textContent.size() > kMclogsMaxContentBytes || textLineCount > kMclogsMaxContentLines) {
            Log("WARNING: " + uploadLabel + " exceeds documented " + std::string(kPrimaryMclogsUploadEndpoint.serviceName) + " limits (" +
                std::to_string(textContent.size()) +
                " bytes, " + std::to_string(textLineCount) + " lines; documented limits are " +
                std::to_string(kMclogsMaxContentBytes) + " bytes and " + std::to_string(kMclogsMaxContentLines) + " lines).");
        }

        const std::string requestBody = "content=" + UrlEncodeFormField(textContent);
        const std::wstring requestHeaders = L"Content-Type: application/x-www-form-urlencoded\r\nAccept: application/json\r\n";

        DWORD primaryStatusCode = 0;
        if (UploadTextToMclogsEndpoint(kPrimaryMclogsUploadEndpoint, uploadLabel, requestBody, requestHeaders, textContent.size(),
                                       textLineCount, outShareUrl, outError, primaryStatusCode)) {
            return true;
        }

        if (!IsSuccessfulHttpStatusCode(primaryStatusCode)) {
            Log("WARNING: " + uploadLabel + " upload to " + std::string(kPrimaryMclogsUploadEndpoint.serviceName) + " returned HTTP status " +
                (primaryStatusCode == 0 ? std::string("<unavailable>") : std::to_string(primaryStatusCode)) +
                "; retrying with " + std::string(kFallbackMclogsUploadEndpoint.serviceName) + ".");

            DWORD fallbackStatusCode = 0;
            if (UploadTextToMclogsEndpoint(kFallbackMclogsUploadEndpoint, uploadLabel, requestBody, requestHeaders,
                                           textContent.size(), textLineCount, outShareUrl, outError, fallbackStatusCode)) {
                return true;
            }
        }

        return false;
    } catch (const std::exception& e) {
        outError = std::string("Failed to upload text: ") + SanitizePathForDisplay(std::string(e.what()));
        return false;
    }
}

bool UploadDebugInfoToMclogs(const std::string& debugInfoText, std::string& outShareUrl, std::string& outError) {
    return UploadTextToMclogs("debug info bundle", debugInfoText, outShareUrl, outError);
}

void StartDebugInfoUpload() {
    if (GetDebugInfoUploadUiState().status == UploadStatus::Uploading) {
        return;
    }

    std::string debugInfoText;
    std::string buildError;
    if (!BuildDebugInfoUploadText(debugInfoText, buildError)) {
        SetDebugInfoUploadUiStateError(buildError.empty() ? std::string("Failed to generate debug info bundle.") : std::move(buildError));
        return;
    }

    SetDebugInfoUploadUiStateUploading();
    std::thread([debugInfoText = std::move(debugInfoText)]() {
        std::string shareUrl;
        std::string error;
        if (!UploadDebugInfoToMclogs(debugInfoText, shareUrl, error)) {
            Log("ERROR: Failed to upload debug info bundle: " + error);
            SetDebugInfoUploadUiStateError(std::move(error));
            return;
        }

        Log("Uploaded debug info bundle to " + shareUrl);
        SetDebugInfoUploadUiStateSuccess(std::move(shareUrl));
    }).detach();
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
std::unordered_map<std::string, GuiTestInteractionRect> s_guiTestInteractionRects;
std::unordered_map<DWORD, GuiTestKeyboardLayoutKeyLabels> s_guiTestKeyboardLayoutKeyLabels;
bool s_guiTestOpenKeyboardLayoutRequested = false;
DWORD s_guiTestOpenKeyboardLayoutContextVk = 0;
bool s_guiTestConfigSearchQueryRequested = false;
std::string s_guiTestConfigSearchQuery;
int s_guiTestOpenRebindTextOverrideBindRequest = -1;
bool s_guiTestKeyboardLayoutBeginAddCustomBindRequested = false;
bool s_guiTestKeyboardLayoutBeginCustomInputCaptureRequested = false;
DWORD s_guiTestKeyboardLayoutRemoveCustomKeyVk = 0;
bool s_guiTestKeyboardLayoutConfirmRemoveCustomKeyRequested = false;
bool s_guiTestKeyboardLayoutOpenCustomInputPickerRequested = false;
DWORD s_guiTestKeyboardLayoutSelectCustomInputScanRequest = 0;
GuiTestKeyboardLayoutDisableTarget s_guiTestKeyboardLayoutDisableTargetRequest = GuiTestKeyboardLayoutDisableTarget::None;
int s_guiTestKeyboardLayoutDisableTargetEnabledRequest = -1;
int s_guiTestKeyboardLayoutOutputDisabledRequest = -1;
int s_guiTestKeyboardLayoutSplitModeRequest = -1;
int s_guiTestKeyboardLayoutScrollWheelEnabledRequest = -1;
int s_guiTestKeyboardLayoutCursorStateViewRequest = -1;
GuiTestKeyboardLayoutBindTarget s_guiTestKeyboardLayoutBindTargetRequest = GuiTestKeyboardLayoutBindTarget::None;
int s_guiTestKeyboardLayoutShiftUppercaseRequest = -1;
int s_guiTestKeyboardLayoutShiftCapsLockRequest = -1;
bool s_guiTestKeyboardLayoutOpenScanPickerRequested = false;
int s_guiTestKeyboardLayoutScanFilterRequest = 99;
DWORD s_guiTestKeyboardLayoutSelectScanRequest = 0;
bool s_guiTestKeyboardLayoutResetScanToDefaultRequested = false;

void RecordGuiTestInteractionRect(const char* id, const ImVec2& min, const ImVec2& max) {
    if (id == nullptr) {
        return;
    }

    s_guiTestInteractionRects[std::string(id)] = GuiTestInteractionRect{ min.x, min.y, max.x, max.y };
}

void RecordGuiTestInteractionRect(const std::string& id, const ImVec2& min, const ImVec2& max) {
    RecordGuiTestInteractionRect(id.c_str(), min, max);
}

void RecordGuiTestKeyboardLayoutKeyRect(DWORD vk, const ImVec2& min, const ImVec2& max) {
    char id[96] = {};
    sprintf_s(id, "inputs.keyboard_layout.key.%u", static_cast<unsigned>(vk));
    RecordGuiTestInteractionRect(id, min, max);
}

void RecordGuiTestKeyboardLayoutKeyLabels(DWORD vk, const std::string& primaryText, const std::string& secondaryText,
                                          const std::string& shiftLayerText) {
    s_guiTestKeyboardLayoutKeyLabels[vk] = GuiTestKeyboardLayoutKeyLabels{ primaryText, secondaryText, shiftLayerText };
}

bool ConsumeGuiTestOpenKeyboardLayoutRequest() {
    const bool requested = s_guiTestOpenKeyboardLayoutRequested;
    s_guiTestOpenKeyboardLayoutRequested = false;
    return requested;
}

DWORD ConsumeGuiTestOpenKeyboardLayoutContextRequest() {
    const DWORD vk = s_guiTestOpenKeyboardLayoutContextVk;
    s_guiTestOpenKeyboardLayoutContextVk = 0;
    return vk;
}

bool ConsumeGuiTestConfigSearchQueryRequest(std::string& outQuery) {
    if (!s_guiTestConfigSearchQueryRequested) {
        return false;
    }

    s_guiTestConfigSearchQueryRequested = false;
    outQuery = std::move(s_guiTestConfigSearchQuery);
    s_guiTestConfigSearchQuery.clear();
    return true;
}

int ConsumeGuiTestOpenRebindTextOverrideBindRequest() {
    const int request = s_guiTestOpenRebindTextOverrideBindRequest;
    s_guiTestOpenRebindTextOverrideBindRequest = -1;
    return request;
}

bool ConsumeGuiTestKeyboardLayoutBeginAddCustomBindRequest() {
    const bool requested = s_guiTestKeyboardLayoutBeginAddCustomBindRequested;
    s_guiTestKeyboardLayoutBeginAddCustomBindRequested = false;
    return requested;
}

bool ConsumeGuiTestKeyboardLayoutBeginCustomInputCaptureRequest() {
    const bool requested = s_guiTestKeyboardLayoutBeginCustomInputCaptureRequested;
    s_guiTestKeyboardLayoutBeginCustomInputCaptureRequested = false;
    return requested;
}

DWORD ConsumeGuiTestKeyboardLayoutRemoveCustomKeyRequest() {
    const DWORD requestedVk = s_guiTestKeyboardLayoutRemoveCustomKeyVk;
    s_guiTestKeyboardLayoutRemoveCustomKeyVk = 0;
    return requestedVk;
}

bool ConsumeGuiTestKeyboardLayoutConfirmRemoveCustomKeyRequest() {
    const bool requested = s_guiTestKeyboardLayoutConfirmRemoveCustomKeyRequested;
    s_guiTestKeyboardLayoutConfirmRemoveCustomKeyRequested = false;
    return requested;
}

bool ConsumeGuiTestKeyboardLayoutOpenCustomInputPickerRequest() {
    const bool requested = s_guiTestKeyboardLayoutOpenCustomInputPickerRequested;
    s_guiTestKeyboardLayoutOpenCustomInputPickerRequested = false;
    return requested;
}

DWORD ConsumeGuiTestKeyboardLayoutSelectCustomInputScanRequest() {
    const DWORD request = s_guiTestKeyboardLayoutSelectCustomInputScanRequest;
    s_guiTestKeyboardLayoutSelectCustomInputScanRequest = 0;
    return request;
}

bool ConsumeGuiTestKeyboardLayoutDisableTargetRequest(GuiTestKeyboardLayoutDisableTarget& outTarget, bool& outDisabled) {
    if (s_guiTestKeyboardLayoutDisableTargetRequest == GuiTestKeyboardLayoutDisableTarget::None ||
        s_guiTestKeyboardLayoutDisableTargetEnabledRequest == -1) {
        return false;
    }

    outTarget = s_guiTestKeyboardLayoutDisableTargetRequest;
    outDisabled = s_guiTestKeyboardLayoutDisableTargetEnabledRequest != 0;
    s_guiTestKeyboardLayoutDisableTargetRequest = GuiTestKeyboardLayoutDisableTarget::None;
    s_guiTestKeyboardLayoutDisableTargetEnabledRequest = -1;
    return true;
}

int ConsumeGuiTestKeyboardLayoutOutputDisabledRequest() {
    const int request = s_guiTestKeyboardLayoutOutputDisabledRequest;
    s_guiTestKeyboardLayoutOutputDisabledRequest = -1;
    return request;
}

int ConsumeGuiTestKeyboardLayoutSplitModeRequest() {
    const int request = s_guiTestKeyboardLayoutSplitModeRequest;
    s_guiTestKeyboardLayoutSplitModeRequest = -1;
    return request;
}

int ConsumeGuiTestKeyboardLayoutScrollWheelEnabledRequest() {
    const int request = s_guiTestKeyboardLayoutScrollWheelEnabledRequest;
    s_guiTestKeyboardLayoutScrollWheelEnabledRequest = -1;
    return request;
}

int ConsumeGuiTestKeyboardLayoutCursorStateViewRequest() {
    const int request = s_guiTestKeyboardLayoutCursorStateViewRequest;
    s_guiTestKeyboardLayoutCursorStateViewRequest = -1;
    return request;
}

GuiTestKeyboardLayoutBindTarget ConsumeGuiTestKeyboardLayoutBindTargetRequest() {
    const GuiTestKeyboardLayoutBindTarget request = s_guiTestKeyboardLayoutBindTargetRequest;
    s_guiTestKeyboardLayoutBindTargetRequest = GuiTestKeyboardLayoutBindTarget::None;
    return request;
}

int ConsumeGuiTestKeyboardLayoutShiftUppercaseRequest() {
    const int request = s_guiTestKeyboardLayoutShiftUppercaseRequest;
    s_guiTestKeyboardLayoutShiftUppercaseRequest = -1;
    return request;
}

int ConsumeGuiTestKeyboardLayoutShiftCapsLockRequest() {
    const int request = s_guiTestKeyboardLayoutShiftCapsLockRequest;
    s_guiTestKeyboardLayoutShiftCapsLockRequest = -1;
    return request;
}

bool ConsumeGuiTestKeyboardLayoutOpenScanPickerRequest() {
    const bool requested = s_guiTestKeyboardLayoutOpenScanPickerRequested;
    s_guiTestKeyboardLayoutOpenScanPickerRequested = false;
    return requested;
}

int ConsumeGuiTestKeyboardLayoutScanFilterRequest() {
    const int request = s_guiTestKeyboardLayoutScanFilterRequest;
    s_guiTestKeyboardLayoutScanFilterRequest = 99;
    return request;
}

DWORD ConsumeGuiTestKeyboardLayoutSelectScanRequest() {
    const DWORD request = s_guiTestKeyboardLayoutSelectScanRequest;
    s_guiTestKeyboardLayoutSelectScanRequest = 0;
    return request;
}

bool ConsumeGuiTestKeyboardLayoutResetScanToDefaultRequest() {
    const bool requested = s_guiTestKeyboardLayoutResetScanToDefaultRequested;
    s_guiTestKeyboardLayoutResetScanToDefaultRequested = false;
    return requested;
}
#endif

void RecordConfigSearchSectionInteractionRect(const char* id) {
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    RecordGuiTestInteractionRect(id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#else
    (void)id;
#endif
}

bool BeginSelectableSettingsTopTabItem(const char* label) {
    ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
    if (s_forcedSettingsTopTabLabel != nullptr && std::strcmp(s_forcedSettingsTopTabLabel, label) == 0) {
        flags |= ImGuiTabItemFlags_SetSelected;
    }

    const bool open = ImGui::BeginTabItem(label, nullptr, flags);
    if (open) {
        if ((flags & ImGuiTabItemFlags_SetSelected) != 0) {
            s_forcedSettingsTopTabLabel = nullptr;
        }
        ApplySettingsTopTabBounceAnimation(label);
    }
    return open;
}

bool BeginSelectableSettingsNestedTabItem(const char* label) {
    ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
    if (s_forcedSettingsNestedTabLabel != nullptr && std::strcmp(s_forcedSettingsNestedTabLabel, label) == 0) {
        flags |= ImGuiTabItemFlags_SetSelected;
    }

    const bool open = ImGui::BeginTabItem(label, nullptr, flags);
    if (open && (flags & ImGuiTabItemFlags_SetSelected) != 0) {
        s_forcedSettingsNestedTabLabel = nullptr;
    }
    return open;
}

bool BeginSelectableSettingsInputsSubTabItem(const char* label) {
    ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
    if (s_forcedSettingsInputsSubTabLabel != nullptr && std::strcmp(s_forcedSettingsInputsSubTabLabel, label) == 0) {
        flags |= ImGuiTabItemFlags_SetSelected;
    }
    const bool open = ImGui::BeginTabItem(label, nullptr, flags);
    if (open && (flags & ImGuiTabItemFlags_SetSelected) != 0) {
        s_forcedSettingsInputsSubTabLabel = nullptr;
    }
    return open;
}

const std::vector<std::pair<const char*, const char*>>& GetSettingsRelativeToOptions() {
    static std::vector<std::pair<const char*, const char*>> options;
    static uint64_t cachedGeneration = static_cast<uint64_t>(-1);

    const uint64_t generation = GetTranslationGeneration();
    if (cachedGeneration != generation) {
        options = {
            {"topLeftViewport", trc("position.top_left_viewport")},
            {"topRightViewport", trc("position.top_right_viewport")},
            {"bottomLeftViewport", trc("position.bottom_left_viewport")},
            {"bottomRightViewport", trc("position.bottom_right_viewport")},
            {"centerViewport", trc("position.center_viewport")},
            {"pieLeft", trc("position.pie_left")},
            {"pieRight", trc("position.pie_right")},
            {"topLeftScreen", trc("position.top_left_screen")},
            {"topRightScreen", trc("position.top_right_screen")},
            {"bottomLeftScreen", trc("position.bottom_left_screen")},
            {"bottomRightScreen", trc("position.bottom_right_screen")},
            {"centerScreen", trc("position.center_screen")}
        };
        cachedGeneration = generation;
    }

    return options;
}

const std::vector<std::pair<const char*, const char*>>& GetSettingsImageRelativeToOptions() {
    static std::vector<std::pair<const char*, const char*>> options;
    static uint64_t cachedGeneration = static_cast<uint64_t>(-1);

    const uint64_t generation = GetTranslationGeneration();
    if (cachedGeneration != generation) {
        options = {
            {"topLeftViewport", trc("position.top_left_viewport")},
            {"topRightViewport", trc("position.top_right_viewport")},
            {"bottomLeftViewport", trc("position.bottom_left_viewport")},
            {"bottomRightViewport", trc("position.bottom_right_viewport")},
            {"centerViewport", trc("position.center_viewport")},
            {"topLeftScreen", trc("position.top_left_screen")},
            {"topRightScreen", trc("position.top_right_screen")},
            {"bottomLeftScreen", trc("position.bottom_left_screen")},
            {"bottomRightScreen", trc("position.bottom_right_screen")},
            {"centerScreen", trc("position.center_screen")}
        };
        cachedGeneration = generation;
    }

    return options;
}

const std::vector<std::pair<const char*, const char*>>& GetSettingsScreenImageRelativeToOptions() {
    static std::vector<std::pair<const char*, const char*>> options;
    static uint64_t cachedGeneration = static_cast<uint64_t>(-1);

    const uint64_t generation = GetTranslationGeneration();
    if (cachedGeneration != generation) {
        options = {
            {"topLeftScreen", trc("position.top_left_screen")},
            {"topRightScreen", trc("position.top_right_screen")},
            {"bottomLeftScreen", trc("position.bottom_left_screen")},
            {"bottomRightScreen", trc("position.bottom_right_screen")},
            {"centerScreen", trc("position.center_screen")}
        };
        cachedGeneration = generation;
    }

    return options;
}

const char* GetSettingsFriendlyName(const std::string& key, const std::vector<std::pair<const char*, const char*>>& options) {
    for (const auto& option : options) {
        if (key == option.first) {
            return option.second;
        }
    }
    return "Unknown";
}

const std::vector<std::pair<const char*, const char*>>& GetSettingsGameStateDisplayNames() {
    static std::vector<std::pair<const char*, const char*>> names;
    static uint64_t cachedGeneration = static_cast<uint64_t>(-1);

    const uint64_t generation = GetTranslationGeneration();
    if (cachedGeneration != generation) {
        names = {
            {"wall", trc("game_state.wall")},
            {"any,cursor_free", trc("game_state.any_free")},
            {"any,cursor_grabbed", trc("game_state.any_grabbed")},
            {"inworld,cursor_free", trc("game_state.inworld_free")},
            {"inworld,cursor_grabbed", trc("game_state.inworld_grabbed")},
            {"title", trc("game_state.title")},
            {"waiting", trc("game_state.waiting")},
            {"generating", trc("game_state.generating")}
        };
        cachedGeneration = generation;
    }

    return names;
}

const char* GetSettingsGameStateFriendlyName(const std::string& gameState) {
    for (const auto& pair : GetSettingsGameStateDisplayNames()) {
        if (gameState == pair.first) {
            return pair.second;
        }
    }
    return gameState.c_str();
}

void ResetGuiTransientInteractionState() {
    g_currentlyEditingMirror = "";
    g_imageDragMode.store(false);
    g_windowOverlayDragMode.store(false);
    g_browserOverlayDragMode.store(false);
    g_mirrorDragMode.store(false);
    g_ninjabrainOverlayDragMode.store(false);

    g_selectedMirrorName = "";
    g_selectedWindowOverlayName = "";
    g_selectedBrowserOverlayName = "";
    g_selectedImageName = "";
    g_windowOverlayCropMode = false;
    g_browserOverlayCropMode = false;
    g_imageCropMode = false;
    g_overlayEditorMode.store(false);

    s_configGuiSearchState.query.clear();
    s_configGuiSearchState.lastResolvedQuery.clear();
    s_configGuiSearchState.focusInput = false;
    s_configGuiSearchState.initialized = false;
    s_forcedSettingsTopTabLabel = nullptr;
    s_forcedSettingsNestedTabLabel = nullptr;
    s_forcedSettingsInputsSubTabLabel = nullptr;

    s_hoveredImageName = "";
    s_draggedImageName = "";
    s_isDragging = false;

    s_hoveredWindowOverlayName = "";
    s_draggedWindowOverlayName = "";
    s_isWindowOverlayDragging = false;

    s_hoveredBrowserOverlayName = "";
    s_draggedBrowserOverlayName = "";
    s_isBrowserOverlayDragging = false;

    s_hoveredMirrorName = "";
    s_draggedMirrorName = "";
    s_isMirrorDragging = false;
}

void RedactBrowserOverlaySecrets(Config& config) {
    for (auto& overlay : config.browserOverlays) {
        overlay.url = RedactUrlForUpload(overlay.url);
        if (!overlay.customCss.empty()) { overlay.customCss = "<redacted>"; }
    }
}

// Where the value of a url or customCss key starts in this line, or npos.
static size_t FindBrowserSecretValue(std::string_view line) {
    std::string lower(line);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    size_t best = std::string::npos;
    for (const std::string_view key : { std::string_view("url"), std::string_view("customcss") }) {
        for (size_t at = lower.find(key); at != std::string::npos; at = lower.find(key, at + 1)) {
            if (at > 0 && (std::isalnum(static_cast<unsigned char>(lower[at - 1])) || lower[at - 1] == '_' || lower[at - 1] == '-')) { continue; }
            size_t next = at + key.size();
            if (next < lower.size() && (lower[next] == '"' || lower[next] == '\'')) { ++next; }
            next = lower.find_first_not_of(" \t", next);
            if (next != std::string::npos && lower[next] == '=') { best = (std::min)(best, next + 1); }
        }
    }
    return best;
}

// A line such as "name = " or "[table]", which can follow a value whose closing quote is missing.
static bool StartsTomlEntry(std::string_view line) {
    const size_t start = line.find_first_not_of(" \t");
    if (start == std::string_view::npos) { return false; }
    if (line[start] == '[') { return true; }
    size_t end = start;
    while (end < line.size() && (std::isalnum(static_cast<unsigned char>(line[end])) || line[end] == '_' || line[end] == '-')) { ++end; }
    return end > start && line.substr(end).starts_with(" = ");
}

std::string RedactBrowserOverlayLines(const std::string& toml) {
    if (toml.find('\0') != std::string::npos) { return "<not a text file, " + std::to_string(toml.size()) + " bytes>"; }

    const auto endOfLine = [&toml](size_t from) { return (std::min)(toml.find('\n', from), toml.size()); };
    // Position behind the closing quotes, or npos.
    const auto findClose = [&toml](size_t from, const std::string& quotes, size_t limit) {
        for (size_t at = from; at < limit; ++at) {
            if (quotes[0] == '"' && toml[at] == '\\') {
                ++at;
            } else if (toml.compare(at, quotes.size(), quotes) == 0) {
                return at + quotes.size();
            }
        }
        return std::string::npos;
    };

    std::string result;
    size_t pos = 0;
    while (pos < toml.size()) {
        size_t end = endOfLine(pos);
        const std::string_view line = std::string_view(toml).substr(pos, end - pos);
        const size_t valueOffset = FindBrowserSecretValue(line);
        if (valueOffset == std::string::npos) {
            result.append(line);
        } else {
            result.append(line.substr(0, valueOffset)).append(" \"<redacted>\"");

            const size_t value = (std::min)(toml.find_first_not_of(" \t", pos + valueOffset), toml.size());
            const char quote = value < end ? toml[value] : '\0';
            bool closed = false;
            if (quote == '"' || quote == '\'') {
                const std::string tripleQuotes(3, quote);
                if (toml.compare(value, 3, tripleQuotes) == 0) {
                    const size_t close = findClose(value + 3, tripleQuotes, toml.size());
                    end = close == std::string::npos ? toml.size() : endOfLine(close);
                    closed = true;
                } else {
                    closed = findClose(value + 1, std::string(1, quote), end) != std::string::npos;
                }
            }
            // The rest of a value without a closing quote can be on the next lines.
            while (!closed && end < toml.size()) {
                const size_t nextEnd = endOfLine(end + 1);
                if (StartsTomlEntry(std::string_view(toml).substr(end + 1, nextEnd - end - 1))) { break; }
                end = nextEnd;
            }
            if (end < toml.size() && end > 0 && toml[end - 1] == '\r') { result += '\r'; }
        }
        if (end < toml.size()) { result += '\n'; }
        pos = end + 1;
    }
    return result;
}

std::string RedactMclogsResponse(const std::string& responseBody) {
    nlohmann::json response = nlohmann::json::parse(responseBody, nullptr, false);
    if (response.is_discarded()) {
        if (responseBody.find("token") == std::string::npos) { return responseBody; }
        return "<invalid JSON, " + std::to_string(responseBody.size()) + " bytes>";
    }
    if (response.is_object()) { response.erase("token"); }
    return response.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::string TrimLogMiddle(const std::string& text, size_t maxLines, size_t maxBytes) {
    if (text.size() <= maxBytes && CountTextLines(text) <= maxLines) { return text; }

    constexpr size_t kMarkerBytes = 64;
    const size_t lines = maxLines > 2 ? maxLines - 2 : 0;
    const size_t bytes = maxBytes > kMarkerBytes ? maxBytes - kMarkerBytes : 0;
    const size_t headLines = lines / 5;
    const size_t headBytes = bytes / 5;

    size_t headEnd = 0;
    for (size_t line = 0; line < headLines; ++line) {
        const size_t newline = text.find('\n', headEnd);
        if (newline == std::string::npos || newline + 1 > headBytes) { break; }
        headEnd = newline + 1;
    }

    size_t tailStart = text.size();
    for (size_t line = 0; line < lines - headLines && tailStart > headEnd; ++line) {
        const size_t newline = tailStart >= 2 ? text.rfind('\n', tailStart - 2) : std::string::npos;
        const size_t lineStart = newline == std::string::npos ? 0 : newline + 1;
        if (lineStart < headEnd || text.size() - lineStart > bytes - headBytes) { break; }
        tailStart = lineStart;
    }

    const auto removedLines = std::count(text.begin() + headEnd, text.begin() + tailStart, '\n');
    return text.substr(0, headEnd) + "[... " + std::to_string(removedLines) + " lines removed ...]\n" + text.substr(tailStart);
}

void ApplyNinjabrainOverlayEnabledChange() {
    PublishConfigSnapshot();
    if (g_config.ninjabrainOverlay.enabled) {
        StartNinjabrainClient();
    } else {
        StopNinjabrainClientAsync();
    }
}

void RenameMode(size_t modeIndex, const std::string& newId) {
    ModeConfig& mode = g_config.modes[modeIndex];
    const std::string oldId = mode.id;
    // Old configs can hold two names that differ only by case. Every reference then leads to the first of them.
    const bool isReferenced = GetModeFromSnapshot(g_config, oldId) == &mode;
    auto renameReference = [&](std::string& modeId) {
        if (!isReferenced || !EqualsIgnoreCase(modeId, oldId)) { return false; }
        modeId = newId;
        return true;
    };

    mode.id = newId;
    renameReference(g_config.defaultMode);
    for (auto& hotkey : g_config.hotkeys) {
        renameReference(hotkey.mainMode);
        renameReference(hotkey.secondaryMode);
        for (auto& alt : hotkey.altSecondaryModes) { renameReference(alt.mode); }
    }
    for (auto& allowedMode : g_config.ninjabrainOverlay.allowedModes) { renameReference(allowedMode); }
    g_configIsDirty = true;

    // Publish the renamed mode before any runtime state names it, so other threads can always look it up.
    PublishGuiConfigSnapshot();

    for (size_t i = 0; i < g_config.hotkeys.size(); ++i) {
        std::string secondaryMode = GetHotkeySecondaryMode(i);
        if (renameReference(secondaryMode)) { SetHotkeySecondaryMode(i, secondaryMode); }
    }
    {
        std::lock_guard<std::mutex> pendingLock(g_pendingModeSwitchMutex);
        renameReference(g_pendingModeSwitch.modeId);
        renameReference(g_pendingModeSwitch.previewFromModeId);
    }
    if (isReferenced) { RenameActiveModeTransitionMode(oldId, newId); }

    bool renamedActiveMode = false;
    {
        std::lock_guard<std::mutex> modeLock(g_modeIdMutex);
        renamedActiveMode = renameReference(g_currentModeId);
        if (renamedActiveMode) { PublishCurrentModeIdBuffer(newId); }
    }
    if (renamedActiveMode) { WriteCurrentModeToFile(newId); }

    // Background textures are stored under the mode name.
    bool backgroundMoved = false;
    {
        std::lock_guard<std::mutex> backgroundLock(g_backgroundTexturesMutex);
        if (g_backgroundTextures.find(newId) == g_backgroundTextures.end()) {
            auto background = g_backgroundTextures.extract(oldId);
            if (!background.empty()) {
                background.key() = newId;
                g_backgroundTextures.insert(std::move(background));
                backgroundMoved = true;
            }
        }
    }
    if (!backgroundMoved && !mode.background.image.empty()) {
        LoadImageAsync(DecodedImageData::Type::Background, newId, mode.background.image, g_toolscreenPath);
    }
}

// Adds a custom mode that looks like the given one.
static void DuplicateMode(size_t modeIndex) {
    ModeConfig copy = g_config.modes[modeIndex];
    if (EqualsIgnoreCase(copy.id, "Fullscreen")) {
        // A percentage size here can still be from an older window size.
        copy.width = ResolveModeDisplayWidth(copy, copy.stretch.width, copy.stretch.height);
        copy.height = ResolveModeDisplayHeight(copy, copy.stretch.width, copy.stretch.height);
        // Fullscreen is stretched to the whole window at every resize. A copy keeps its stretch size, so leave out one that does nothing now.
        if (copy.width == copy.stretch.width && copy.height == copy.stretch.height) { copy.stretch.enabled = false; }
    }
    copy.id = MakeCopyItemName(copy.id, g_config.modes.size(), &HasDuplicateModeName);
    if (copy.background.selectedMode == "image" && !copy.background.image.empty()) {
        LoadImageAsync(DecodedImageData::Type::Background, copy.id, copy.background.image, g_toolscreenPath);
    }
    g_config.modes.push_back(std::move(copy));
    g_configIsDirty = true;
}

// The keys of every mode hotkey that leads to a mode for which usesMode is true.
template <typename Predicate>
static std::string ListHotkeysLeadingTo(Predicate usesMode, bool includeAlternatives = true) {
    std::string list;
    const auto add = [&](const std::vector<DWORD>& keys, const std::string& modeId) {
        if (modeId.empty() || !usesMode(modeId)) { return; }
        if (!list.empty()) { list += ", "; }
        list += keys.empty() ? tr("hotkeys.none") : GetKeyComboString(keys);
    };
    for (const auto& hotkey : g_config.hotkeys) {
        add(hotkey.keys, hotkey.secondaryMode);
        if (!includeAlternatives) { continue; }
        for (const auto& alt : hotkey.altSecondaryModes) { add(alt.keys, alt.mode); }
    }
    return list;
}

// Why a hotkey does nothing or less than expected with this target, or an empty string.
static std::string GetHotkeyTargetWarning(const std::string& modeId, bool isAlternative) {
    if (modeId.empty()) { return tr(isAlternative ? "hotkeys.warning.no_alt_mode" : "hotkeys.warning.no_target"); }
    if (GetModeFromSnapshot(g_config, modeId) == nullptr) { return tr("hotkeys.warning.missing_mode", modeId); }
    // Alternative keys can still switch between the default mode and the target mode.
    if (!isAlternative && EqualsIgnoreCase(modeId, g_config.defaultMode)) { return tr("hotkeys.warning.default_mode", modeId); }
    return {};
}

static std::string GetSensitivityHotkeyValueText(const SensitivityHotkeyConfig& hotkey) {
    if (hotkey.separateXY) { return std::format("X {:.3f}x / Y {:.3f}x", hotkey.sensitivityX, hotkey.sensitivityY); }
    return std::format("{:.3f}x", hotkey.sensitivity);
}

// The keys of a hotkey that a key rebind also uses as its source.
static std::string ListReboundKeys(const std::vector<DWORD>& keys) {
    std::string list;
    if (!g_config.keyRebinds.enabled) { return list; }
    for (const DWORD key : keys) {
        const bool rebound = std::any_of(g_config.keyRebinds.rebinds.begin(), g_config.keyRebinds.rebinds.end(), [&](const KeyRebind& rebind) {
            return rebind.enabled && MatchesConfiguredInputKeyEvent(key, key, rebind.fromKey);
        });
        if (!rebound) { continue; }
        if (!list.empty()) { list += ", "; }
        list += VkToString(key);
    }
    return list;
}

void CloseSettingsGuiWindow() {
    // The last settings frame published its edits, but not this one.
    bool renamedOverlay = FinishBrowserOverlayNameEdit();
    for (const ModeSourceType type : { ModeSourceType::Mirror, ModeSourceType::MirrorGroup, ModeSourceType::Image, ModeSourceType::WindowOverlay }) {
        renamedOverlay |= FinishOverlayNameEdit(type);
    }
    if (renamedOverlay) { PublishGuiConfigSnapshot(); }
    FinishModeNameEdit();
    g_showGui = false;
    RequestSaveAfterGuiClose();
    s_settingsGuiCloseCount.fetch_add(1, std::memory_order_release);
    InvalidateImGuiCache();
    InvalidateLatestGameViewportSize();

    HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
    ImGuiInputQueue_Clear();
    ImGuiInputQueue_RequestReset();
    ImGuiInputQueue_ResetMouseCapture(hwnd);

    ApplyDeferredGuiCursorModeAfterClose();

    const bool cursorVisibleAfterClose = g_wasCursorVisible.load(std::memory_order_acquire);
    if (ApplyConfineCursorToGameWindow()) {
        // Confining only restricts movement; a menu cursor must stay visible.
        if (!cursorVisibleAfterClose) { SetCursor(NULL); }
    } else if (!cursorVisibleAfterClose) {
        RECT clipRect{};
        if (GetWindowClientRectInScreen(hwnd, clipRect)) {
            ClipCursor(&clipRect);
        } else {
            ClipCursor(NULL);
        }
        SetCursor(NULL);
    }

    FinalizeGuiCursorStateAfterClose();

    ResetGuiTransientInteractionState();
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetGuiTestInteractionRects() {
    s_guiTestInteractionRects.clear();
    s_guiTestKeyboardLayoutKeyLabels.clear();
}

bool GetGuiTestInteractionRect(const char* id, GuiTestInteractionRect& outRect) {
    if (id == nullptr) {
        return false;
    }

    const auto found = s_guiTestInteractionRects.find(id);
    if (found == s_guiTestInteractionRects.end()) {
        return false;
    }

    outRect = found->second;
    return true;
}

void GetGuiTestMainFontPickerState(bool& outEditingCustom, std::string& outCustomPath) {
    outEditingCustom = s_mainGuiFontPickerState.editingCustom;
    outCustomPath = s_mainGuiFontPickerState.customPath;
}

void RequestGuiTestMainFontPickerCustom() { s_mainGuiFontPickerState.editingCustom = true; }

bool GetGuiTestKeyboardLayoutKeyLabels(DWORD vk, GuiTestKeyboardLayoutKeyLabels& outLabels) {
    const auto found = s_guiTestKeyboardLayoutKeyLabels.find(vk);
    if (found == s_guiTestKeyboardLayoutKeyLabels.end()) {
        return false;
    }

    outLabels = found->second;
    return true;
}

void RequestGuiTestOpenKeyboardLayout() {
    s_guiTestOpenKeyboardLayoutRequested = true;
}

void RequestGuiTestOpenKeyboardLayoutContext(DWORD vk) {
    s_guiTestOpenKeyboardLayoutContextVk = vk;
}

void RequestGuiTestSetConfigSearchQuery(const std::string& query) {
    s_guiTestConfigSearchQuery = query;
    s_guiTestConfigSearchQueryRequested = true;
}

void RequestGuiTestOpenRebindTextOverrideBind(int rebindIndex) {
    s_guiTestOpenRebindTextOverrideBindRequest = rebindIndex;
}

void RequestGuiTestKeyboardLayoutBeginAddCustomBind() {
    s_guiTestKeyboardLayoutBeginAddCustomBindRequested = true;
}

void RequestGuiTestKeyboardLayoutBeginCustomInputCapture() {
    s_guiTestKeyboardLayoutBeginCustomInputCaptureRequested = true;
}

void RequestGuiTestKeyboardLayoutRemoveCustomKey(DWORD vk) {
    s_guiTestKeyboardLayoutRemoveCustomKeyVk = vk;
}

void RequestGuiTestKeyboardLayoutConfirmRemoveCustomKey() {
    s_guiTestKeyboardLayoutConfirmRemoveCustomKeyRequested = true;
}

void RequestGuiTestKeyboardLayoutOpenCustomInputPicker() {
    s_guiTestKeyboardLayoutOpenCustomInputPickerRequested = true;
}

void RequestGuiTestKeyboardLayoutSelectCustomInputScan(DWORD scan) {
    s_guiTestKeyboardLayoutSelectCustomInputScanRequest = scan;
}

void RequestGuiTestKeyboardLayoutSetDisabledTarget(GuiTestKeyboardLayoutDisableTarget target, bool disabled) {
    s_guiTestKeyboardLayoutDisableTargetRequest = target;
    s_guiTestKeyboardLayoutDisableTargetEnabledRequest = disabled ? 1 : 0;
}

void RequestGuiTestKeyboardLayoutSetOutputDisabled(bool disabled) {
    RequestGuiTestKeyboardLayoutSetDisabledTarget(GuiTestKeyboardLayoutDisableTarget::All, disabled);
}

void RequestGuiTestKeyboardLayoutSetSplitMode(bool splitMode) {
    s_guiTestKeyboardLayoutSplitModeRequest = splitMode ? 1 : 0;
}

void RequestGuiTestKeyboardLayoutSetScrollWheelEnabled(bool enabled) {
    s_guiTestKeyboardLayoutScrollWheelEnabledRequest = enabled ? 1 : 0;
}

void RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView view) {
    s_guiTestKeyboardLayoutCursorStateViewRequest = static_cast<int>(view);
}

void RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget target) {
    s_guiTestKeyboardLayoutBindTargetRequest = target;
}

void RequestGuiTestKeyboardLayoutSetShiftLayerUppercase(bool enabled) {
    s_guiTestKeyboardLayoutShiftUppercaseRequest = enabled ? 1 : 0;
}

void RequestGuiTestKeyboardLayoutSetShiftLayerUsesCapsLock(bool enabled) {
    s_guiTestKeyboardLayoutShiftCapsLockRequest = enabled ? 1 : 0;
}

void RequestGuiTestKeyboardLayoutOpenScanPicker() {
    s_guiTestKeyboardLayoutOpenScanPickerRequested = true;
}

void RequestGuiTestKeyboardLayoutSetScanFilter(GuiTestKeyboardLayoutScanFilterGroup group) {
    s_guiTestKeyboardLayoutScanFilterRequest = static_cast<int>(group);
}

void RequestGuiTestKeyboardLayoutSelectScan(DWORD scan) {
    s_guiTestKeyboardLayoutSelectScanRequest = scan;
}

void RequestGuiTestKeyboardLayoutResetScanToDefault() {
    s_guiTestKeyboardLayoutResetScanToDefaultRequested = true;
}
#endif

void SetGuiTabSelectionOverride(const char* topLevelTabLabel, const char* subTabLabel) {
    s_forcedSettingsTopTabLabel = topLevelTabLabel;
    s_forcedSettingsNestedTabLabel = subTabLabel;
    s_forcedSettingsInputsSubTabLabel = subTabLabel;
}

void ClearGuiTabSelectionOverride() {
    s_forcedSettingsTopTabLabel = nullptr;
    s_forcedSettingsNestedTabLabel = nullptr;
    s_forcedSettingsInputsSubTabLabel = nullptr;
}

void RenderConfigErrorGUI() {
    ImVec2 center = GetSettingsGuiCenterPosition();
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(600.0f * ComputeGuiScaleFactorFromCachedWindowSize(), 0));
    if (ImGui::Begin(trc("error.configuration_error"), NULL,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove)) {
        static std::chrono::steady_clock::time_point s_lastCopyTime{};
        std::string errorMsg;
        {
            std::lock_guard<std::mutex> lock(g_configErrorMutex);
            errorMsg = g_configLoadError;
        }
        ImGui::TextWrapped("%s", trc("error.config_intro"));
        ImGui::Separator();
        ImGui::TextWrapped("%s", errorMsg.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("%s", trc("error.config_help"));
        ImGui::Separator();

        bool show_feedback =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - s_lastCopyTime).count() < 3;

        float button_width_copy = ImGui::CalcTextSize(trc("button.copy_debug_info")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        float button_width_quit = ImGui::CalcTextSize(trc("button.quit")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        float button_width_folder = ImGui::CalcTextSize(trc("button.open_config")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        float total_button_width = button_width_copy + button_width_folder + button_width_quit + ImGui::GetStyle().ItemSpacing.x * 2.0f;
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - total_button_width) * 0.5f);

        if (ImGui::Button(trc("button.copy_debug_info"))) {
            std::string configContent = "ERROR: Could not read config.toml.";
            std::wstring configPath = g_toolscreenPath + L"\\config.toml";
            std::ifstream f(std::filesystem::path(configPath), std::ios::binary);
            if (f.is_open()) {
                std::ostringstream ss;
                ss << f.rdbuf();
                configContent = RedactBrowserOverlayLines(ss.str());
                f.close();
            }

            std::string fullDebugInfo = "Error Message:\r\n";
            fullDebugInfo += "----------------------------------------\r\n";
            fullDebugInfo += errorMsg;
            fullDebugInfo += "\r\n\r\n\r\nRaw config.toml Content:\r\n";
            fullDebugInfo += "----------------------------------------\r\n";
            fullDebugInfo += configContent;

            CopyToClipboard(g_minecraftHwnd.load(), fullDebugInfo);
            s_lastCopyTime = std::chrono::steady_clock::now();
        }

        ImGui::SameLine();
        if (ImGui::Button(trc("button.open_config"))) {
            const HINSTANCE shellResult = ShellExecuteW(NULL, L"open", g_toolscreenPath.c_str(), NULL, NULL, SW_SHOWNORMAL);
            if ((INT_PTR)shellResult <= 32) { Log("ERROR: Failed to open Toolscreen config folder."); }
        }

        ImGui::SameLine();
        if (ImGui::Button(trc("button.quit"))) { exit(0); }

        if (show_feedback) {
            const char* feedback_text = trc("error.config_copied");
            float feedback_width = ImGui::CalcTextSize(feedback_text).x;
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - feedback_width) * 0.5f);
            ImGui::TextUnformatted(feedback_text);
        }

        ImGui::End();
    }
}

void RenderInteractiveCreateBanner() {
    const int stage = g_interactiveCreateStage.load(std::memory_order_relaxed);
    if (stage == 0) { return; }

    ImGuiIO& io = ImGui::GetIO();
    const float width = (io.DisplaySize.x - 40.0f < 560.0f) ? (io.DisplaySize.x - 40.0f) : 560.0f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 24.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.08f, 0.10f, 0.92f));
    if (ImGui::Begin("##interactive_create_banner", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoFocusOnAppearing)) {
        const char* title = (stage == 2) ? trc("mirrors.interactive.draw_dest") : trc("mirrors.interactive.draw_source");
        const ImVec4 titleColor = (stage == 2) ? ImVec4(1.0f, 0.55f, 0.0f, 1.0f) : ImVec4(0.95f, 0.25f, 0.25f, 1.0f);
        ImGui::TextColored(titleColor, "%s", title);
        ImGui::TextDisabled("%s", trc("mirrors.interactive.hint"));
        if (ImGui::Button(trc("mirrors.interactive.cancel"))) {
            g_interactiveCreateCancel.store(true, std::memory_order_release);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

// Size and position that the user gave the settings window. Kept until the game closes.
struct SettingsWindowPlacement {
    bool valid = false;
    ImVec2 size;         // without the GUI scale
    ImVec2 freeSpacePos; // 0 to 1, where the window sits in the space around it
};
static SettingsWindowPlacement s_settingsWindowPlacement;

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void ResetSettingsWindowPlacementForTest() { s_settingsWindowPlacement = {}; }
#endif

void RenderSettingsGUI() {
    // Start network-backed optional UI data only once the DLL is fully loaded
    // and rendering, never while DllMain holds the Windows loader lock.
#ifndef TOOLSCREEN_GUI_INTEGRATION_TESTS
    StartSupportersFetch();
#endif
    ResetTransientBindingUiState();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    ResetGuiTestInteractionRects();
#endif

    const auto& relativeToOptions = GetSettingsRelativeToOptions();
    const auto& imageRelativeToOptions = GetSettingsImageRelativeToOptions();
    const auto& ninjabrainRelativeToOptions = GetSettingsScreenImageRelativeToOptions();
    auto getFriendlyName = [](const std::string& key, const std::vector<std::pair<const char*, const char*>>& options) {
        return GetSettingsFriendlyName(key, options);
    };

    static std::vector<DWORD> s_bindingKeys;
    static std::unordered_set<DWORD> s_bindingKeySet;
    static bool s_hadKeysPressed = false;
    static std::set<DWORD> s_preHeldKeys;
    static bool s_bindingInitialized = false;

    static const std::vector<const char*> validGameStates = { "wall",
                                                              "any,cursor_free",
                                                              "any,cursor_grabbed",
                                                              "inworld,cursor_free",
                                                              "inworld,cursor_grabbed",
                                                              "title",
                                                              "waiting",
                                                              "generating" };

    static const std::vector<const char*> guiGameStates = { "wall",
                                                            "any,cursor_free",
                                                            "any,cursor_grabbed",
                                                            "inworld,cursor_free",
                                                            "inworld,cursor_grabbed",
                                                            "title",
                                                            "generating" };

    auto getGameStateFriendlyName = [](const std::string& gameState) {
        return GetSettingsGameStateFriendlyName(gameState);
    };

    bool is_binding = IsHotkeyBindingActive_UiState();
    if (is_binding) { MarkHotkeyBindingActive(); }

    if (is_binding) {
        if (!s_bindingInitialized) {
            s_bindingKeys.reserve(8);
            s_bindingKeySet.reserve(8);
            s_preHeldKeys.clear();
            for (int vk = 1; vk < 0xFF; ++vk) {
                if (GetLogicalAsyncKeyState(vk) & 0x8000) {
                    s_preHeldKeys.insert(static_cast<DWORD>(vk));
                }
            }
            s_bindingInitialized = true;
        }
        ImGui::OpenPopup(trc("hotkeys.bind_hotkey"));
    } else {
        s_bindingKeys.clear();
        s_bindingKeySet.clear();
        s_hadKeysPressed = false;
        s_preHeldKeys.clear();
        s_bindingInitialized = false;
    }

    ImGui::SetNextWindowPos(GetSettingsGuiCenterPosition(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(trc("hotkeys.bind_hotkey"), NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        PROFILE_SCOPE_CAT("Settings Hotkey Binding Popup", "ImGui");

        ImGui::Text(trc("hotkeys.bind_hotkey.tooltip.prompt"));
        ImGui::Text(trc("hotkeys.bind_hotkey.tooltip.confirm"));
        ImGui::Text(trc("hotkeys.bind_hotkey.tooltip.cancel"));
        ImGui::TextDisabled("%s", trc("hotkeys.bind_hotkey.ignored_inputs"));
        if (s_exclusionToBind.hotkey_idx != -1) { ImGui::TextDisabled("%s", trc("hotkeys.bind_hotkey.exclusion_one_key")); }
        ImGui::Separator();

        static uint64_t s_lastBindingInputSeqHotkeyBind = 0;
        static std::string s_hotkeyConflictMessage;
        if (ImGui::IsWindowAppearing()) {
            s_lastBindingInputSeqHotkeyBind = GetLatestBindingInputSequence();
            s_hotkeyConflictMessage.clear();
        }

        auto finalize_bind = [&](const std::vector<DWORD>& keys) {
            if (!keys.empty() && s_exclusionToBind.hotkey_idx == -1) {
                std::string excludeLabel;
                if (s_mainHotkeyToBind == -999) excludeLabel = "GUI Toggle";
                else if (s_mainHotkeyToBind == -998) excludeLabel = "Borderless Toggle";
                else if (s_mainHotkeyToBind == -997) excludeLabel = "Image Overlays Toggle";
                else if (s_mainHotkeyToBind == -996) excludeLabel = "Window Overlays Toggle";
                else if (s_mainHotkeyToBind == -994) excludeLabel = "Ninjabrain Overlay Toggle";
                else if (s_mainHotkeyToBind == -995) excludeLabel = "Key Rebinds Toggle";
                else if (s_mainHotkeyToBind >= 0) excludeLabel = "Mode Hotkey #" + std::to_string(s_mainHotkeyToBind + 1);
                else if (s_sensHotkeyToBind != -1) excludeLabel = "Sensitivity Hotkey #" + std::to_string(s_sensHotkeyToBind + 1);
                else if (s_altHotkeyToBind.hotkey_idx != -1) excludeLabel = "Mode Hotkey #" + std::to_string(s_altHotkeyToBind.hotkey_idx + 1) + " Alt #" + std::to_string(s_altHotkeyToBind.alt_idx + 1);

                std::string conflict = FindHotkeyConflict(keys, excludeLabel);
                if (!conflict.empty()) {
                    s_hotkeyConflictMessage = tr("hotkeys.bind_hotkey.already_assigned", conflict);
                    s_bindingKeys.clear();
                    s_bindingKeySet.clear();
                    s_hadKeysPressed = false;
                    return;
                }
            }
            s_hotkeyConflictMessage.clear();

            if (s_mainHotkeyToBind != -1) {
                if (s_mainHotkeyToBind == -999) {
                    g_config.guiHotkey = keys;
                } else if (s_mainHotkeyToBind == -998) {
                    g_config.borderlessHotkey = keys;
                } else if (s_mainHotkeyToBind == -997) {
                    g_config.imageOverlaysHotkey = keys;
                } else if (s_mainHotkeyToBind == -996) {
                    g_config.windowOverlaysHotkey = keys;
                } else if (s_mainHotkeyToBind == -994) {
                    g_config.ninjabrainOverlayHotkey = keys;
                } else if (s_mainHotkeyToBind == -995) {
                    g_config.keyRebinds.toggleHotkey = keys;
                } else {
                    HotkeyConfig& hotkey = g_config.hotkeys[s_mainHotkeyToBind];
                    hotkey.keys = keys;
                    if (!hotkey.HasMouseButtonAltMode()) { hotkey.blockGrabbedMouseButton = true; }
                }
                s_mainHotkeyToBind = -1;
            } else if (s_sensHotkeyToBind != -1) {
                g_config.sensitivityHotkeys[s_sensHotkeyToBind].keys = keys;
                s_sensHotkeyToBind = -1;
            } else if (s_altHotkeyToBind.hotkey_idx != -1) {
                HotkeyConfig& hotkey = g_config.hotkeys[s_altHotkeyToBind.hotkey_idx];
                std::vector<DWORD>& altKeys = hotkey.altSecondaryModes[s_altHotkeyToBind.alt_idx].keys;
                altKeys.clear();
                if (!hotkey.HasMouseButtonAltMode() && (hotkey.keys.empty() || !IsMouseButtonVk(hotkey.keys.back()))) {
                    hotkey.blockGrabbedMouseButton = true;
                }
                altKeys = keys;
                s_altHotkeyToBind = { -1, -1 };
            } else if (s_exclusionToBind.hotkey_idx != -1) {
                if (!keys.empty()) {
                    g_config.hotkeys[s_exclusionToBind.hotkey_idx].conditions.exclusions[s_exclusionToBind.exclusion_idx] = keys.back();
                }
                s_exclusionToBind = { -1, -1 };
            }
            g_configIsDirty = true;

            {
                std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                RebuildHotkeyMainKeys_Internal();
            }

            s_bindingKeys.clear();
            s_bindingKeySet.clear();
            s_hadKeysPressed = false;
            s_preHeldKeys.clear();
            s_bindingInitialized = false;
            ImGui::CloseCurrentPopup();
        };

        auto isModifierVk = [](DWORD key) {
            return key == VK_CONTROL || key == VK_SHIFT || key == VK_MENU || key == VK_LCONTROL || key == VK_RCONTROL ||
                   key == VK_LSHIFT || key == VK_RSHIFT || key == VK_LMENU || key == VK_RMENU;
        };

        for (const auto& [capturedVk, capturedLParam, capturedIsMouse] : TakeBindingInputEventsSince(s_lastBindingInputSeqHotkeyBind)) {
            if (capturedVk == VK_ESCAPE) {
                Log("Binding cancelled from Escape key.");
                s_mainHotkeyToBind = -1;
                s_sensHotkeyToBind = -1;
                s_exclusionToBind = { -1, -1 };
                s_altHotkeyToBind = { -1, -1 };
                s_bindingKeys.clear();
                s_bindingKeySet.clear();
                s_hadKeysPressed = false;
                s_preHeldKeys.clear();
                s_bindingInitialized = false;
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                return;
            }

            const bool canAddCapturedKey = !s_preHeldKeys.count(capturedVk) && (capturedIsMouse || !isModifierVk(capturedVk));
            if (canAddCapturedKey && s_bindingKeySet.insert(capturedVk).second) {
                s_bindingKeys.push_back(capturedVk);
            }
            if (canAddCapturedKey) {
                if (!s_hadKeysPressed) s_hotkeyConflictMessage.clear();
                s_hadKeysPressed = true;
            }
        }

        {
            const bool canClear = (s_exclusionToBind.hotkey_idx == -1);
            if (!canClear) { ImGui::BeginDisabled(); }
            const bool clearPressed = ImGui::Button(trc("button.clear"));
            RecordConfigSearchSectionInteractionRect("hotkeys.bind_clear");
            // The settings must stay reachable, so the GUI hotkey goes back to its default instead.
            const bool isGuiHotkey = s_mainHotkeyToBind == -999;
            if (isGuiHotkey && ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", trc("hotkeys.bind_hotkey.tooltip.clear_gui", GetKeyComboString(ConfigDefaults::GetDefaultGuiHotkey())));
            }
            if (clearPressed) {
                finalize_bind(isGuiHotkey ? ConfigDefaults::GetDefaultGuiHotkey() : std::vector<DWORD>{});
                if (s_hotkeyConflictMessage.empty()) {
                    ImGui::EndPopup();
                    return;
                }
            }
            if (!canClear) { ImGui::EndDisabled(); }

            ImGui::SameLine();
            if (ImGui::Button(trc("button.cancel"))) {
                Log("Binding cancelled from Cancel button.");
                s_mainHotkeyToBind = -1;
                s_sensHotkeyToBind = -1;
                s_exclusionToBind = { -1, -1 };
                s_altHotkeyToBind = { -1, -1 };
                s_bindingKeys.clear();
                s_bindingKeySet.clear();
                s_hadKeysPressed = false;
                s_preHeldKeys.clear();
                s_bindingInitialized = false;
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                return;
            }
            ImGui::Separator();
        }

        // GetAsyncKeyState also reports keys meant for other windows. Ignore those, including the Alt of Alt+Tab, until released.
        const bool switchingWindow = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 && (GetAsyncKeyState(VK_TAB) & 0x8000) != 0;
        const bool capturePaused = switchingWindow || !IsWindowInForegroundTree(g_minecraftHwnd.load());
        if (capturePaused) {
            s_bindingKeys.clear();
            s_bindingKeySet.clear();
            s_hadKeysPressed = false;
            for (int vk = 1; vk < 0xFF; ++vk) {
                if (GetLogicalAsyncKeyState(vk) & 0x8000) { s_preHeldKeys.insert(static_cast<DWORD>(vk)); }
            }
        }

        // Evict pre-held keys once they are physically released
        for (auto it = s_preHeldKeys.begin(); it != s_preHeldKeys.end(); ) {
            if (!(GetLogicalAsyncKeyState(*it) & 0x8000)) {
                it = s_preHeldKeys.erase(it);
            } else {
                ++it;
            }
        }

        std::vector<DWORD> currentlyDownKeys;
        currentlyDownKeys.reserve(8);

        std::vector<DWORD> modifierKeysToInsert;
        modifierKeysToInsert.reserve(8);

        const bool lctrlDown = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
        const bool rctrlDown = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
        const bool lshiftDown = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0;
        const bool rshiftDown = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
        const bool laltDown = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        const bool raltDown = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;

        const bool lctrlPreHeld = s_preHeldKeys.count(VK_LCONTROL) || s_preHeldKeys.count(VK_CONTROL);
        const bool rctrlPreHeld = s_preHeldKeys.count(VK_RCONTROL) || s_preHeldKeys.count(VK_CONTROL);
        const bool lshiftPreHeld = s_preHeldKeys.count(VK_LSHIFT) || s_preHeldKeys.count(VK_SHIFT);
        const bool rshiftPreHeld = s_preHeldKeys.count(VK_RSHIFT) || s_preHeldKeys.count(VK_SHIFT);
        const bool laltPreHeld = s_preHeldKeys.count(VK_LMENU) || s_preHeldKeys.count(VK_MENU);
        const bool raltPreHeld = s_preHeldKeys.count(VK_RMENU) || s_preHeldKeys.count(VK_MENU);

        if (lctrlDown && !lctrlPreHeld) {
            currentlyDownKeys.push_back(VK_LCONTROL);
            modifierKeysToInsert.push_back(VK_LCONTROL);
        }
        if (rctrlDown && !rctrlPreHeld) {
            currentlyDownKeys.push_back(VK_RCONTROL);
            modifierKeysToInsert.push_back(VK_RCONTROL);
        }
        if (lshiftDown && !lshiftPreHeld) {
            currentlyDownKeys.push_back(VK_LSHIFT);
            modifierKeysToInsert.push_back(VK_LSHIFT);
        }
        if (rshiftDown && !rshiftPreHeld) {
            currentlyDownKeys.push_back(VK_RSHIFT);
            modifierKeysToInsert.push_back(VK_RSHIFT);
        }
        if (laltDown && !laltPreHeld) {
            currentlyDownKeys.push_back(VK_LMENU);
            modifierKeysToInsert.push_back(VK_LMENU);
        }
        if (raltDown && !raltPreHeld) {
            currentlyDownKeys.push_back(VK_RMENU);
            modifierKeysToInsert.push_back(VK_RMENU);
        }

        for (int vk = 1; vk < 0xFF; ++vk) {
            // Skip escape (used for cancel), generic modifiers, and Windows keys
            if (vk == VK_ESCAPE || vk == VK_LBUTTON || vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
                vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LMENU || vk == VK_RMENU) {
                continue;
            }
            if (s_preHeldKeys.count(static_cast<DWORD>(vk))) continue;
            if (GetLogicalAsyncKeyState(vk) & 0x8000) { currentlyDownKeys.push_back(vk); }
        }

        for (DWORD key : modifierKeysToInsert) {
            if (s_bindingKeySet.insert(key).second) {
                auto insertPos = s_bindingKeys.begin();
                for (auto it = s_bindingKeys.begin(); it != s_bindingKeys.end(); ++it) {
                    if (!isModifierVk(*it)) {
                        insertPos = it;
                        break;
                    }
                    insertPos = it + 1;
                }
                s_bindingKeys.insert(insertPos, key);
            }
        }

        if (!currentlyDownKeys.empty()) {
            if (!s_hadKeysPressed) s_hotkeyConflictMessage.clear();
            s_hadKeysPressed = true;
        }

        // A key the game window got no message for (PrintScreen, for example) leaves nothing to bind. Only Clear removes a hotkey.
        if (currentlyDownKeys.empty() && s_bindingKeys.empty()) { s_hadKeysPressed = false; }

        if (s_hadKeysPressed && currentlyDownKeys.empty()) {
            finalize_bind(s_bindingKeys);
            if (s_hotkeyConflictMessage.empty()) {
                ImGui::EndPopup();
                return;
            }
        }

        if (!s_bindingKeys.empty()) {
            std::string combo = GetKeyComboString(s_bindingKeys);
            const std::string hotkeyCurrentText = tr("hotkeys.bind_hotkey.current", combo.c_str());
            ImGui::TextUnformatted(hotkeyCurrentText.c_str());
        } else {
            ImGui::Text(trc("hotkeys.bind_hotkey.current_none"));
        }

        if (s_exclusionToBind.hotkey_idx == -1) {
            const std::string reboundKeys = ListReboundKeys(s_bindingKeys);
            if (!reboundKeys.empty()) { ImGui::TextDisabled("%s", trc("hotkeys.rebound_key_note", reboundKeys)); }
        }

        if (!s_hotkeyConflictMessage.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", s_hotkeyConflictMessage.c_str());

        ImGui::EndPopup();
    }

    ImGuiIO& io = ImGui::GetIO();

    const int screenWidth = GetCachedWindowWidth();
    const int screenHeight = GetCachedWindowHeight();

    const float scaleFactor = ComputeGuiScaleFactorFromCachedWindowSize();
    const float guiFontScale = std::clamp(g_config.appearance.guiFontScale, 0.75f, 2.0f);
    const float windowScaleFactor = scaleFactor * (std::max)(1.0f, guiFontScale);
    ImGui::SetNextWindowSizeConstraints(ImVec2(500.0f * windowScaleFactor, 400.0f * windowScaleFactor), ImVec2(FLT_MAX, FLT_MAX));

    static float s_lastWindowScaleFactor = -1.0f;
    bool windowScaleChanged = false;
    if (s_lastWindowScaleFactor < 0.0f || fabsf(windowScaleFactor - s_lastWindowScaleFactor) > 0.001f) {
        windowScaleChanged = true;
        s_lastWindowScaleFactor = windowScaleFactor;
    }

    static ImVec2 s_lastDisplaySize = ImVec2(-1.0f, -1.0f);
    if (io.DisplaySize.x > 0.0f && io.DisplaySize.y > 0.0f) {
        const bool displaySizeChanged =
            fabsf(io.DisplaySize.x - s_lastDisplaySize.x) > 0.5f || fabsf(io.DisplaySize.y - s_lastDisplaySize.y) > 0.5f;
        if (displaySizeChanged) { g_guiNeedsRecenter.store(true, std::memory_order_relaxed); }
        s_lastDisplaySize = io.DisplaySize;
    }

    ImVec2 placedWindowSize(850.0f * windowScaleFactor, 650.0f * windowScaleFactor);
    const ImVec2 userWindowSize(std::round(s_settingsWindowPlacement.size.x * windowScaleFactor),
                                std::round(s_settingsWindowPlacement.size.y * windowScaleFactor));
    const bool userSizeFits = s_settingsWindowPlacement.valid && userWindowSize.x <= io.DisplaySize.x && userWindowSize.y <= io.DisplaySize.y;
    if (userSizeFits) { placedWindowSize = userWindowSize; }

    bool windowPlaced = false;
    if (g_guiNeedsRecenter.exchange(false)) {
        if (userSizeFits) {
            const ImVec2 freeSpacePos = s_settingsWindowPlacement.freeSpacePos;
            ImGui::SetNextWindowPos(ImVec2(std::round((io.DisplaySize.x - placedWindowSize.x) * freeSpacePos.x),
                                           std::round((io.DisplaySize.y - placedWindowSize.y) * freeSpacePos.y)), ImGuiCond_Always);
        } else {
            ImGui::SetNextWindowPos(GetSettingsGuiCenterPosition(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        }
        ImGui::SetNextWindowSize(placedWindowSize, ImGuiCond_Always);
        windowPlaced = true;
    } else if (windowScaleChanged) {
        ImGui::SetNextWindowSize(placedWindowSize, ImGuiCond_Always);
        windowPlaced = true;
    }

    std::string windowTitle = "Toolscreen v" + GetToolscreenVersionString() + " by jojoe77777";

    const float titleBarExtraPad = 6.0f * scaleFactor;
    const ImVec2 baseFramePadding = ImGui::GetStyle().FramePadding;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(baseFramePadding.x, baseFramePadding.y + titleBarExtraPad));
    bool windowOpen = true;
    const bool windowVisible = ImGui::Begin(windowTitle.c_str(), &windowOpen, ImGuiWindowFlags_NoCollapse);
    ImGui::PopStyleVar();
    {
        // Only a drag changes these without windowPlaced.
        static ImVec2 s_lastWindowPos;
        static ImVec2 s_lastWindowSize;
        const ImVec2 windowPos = ImGui::GetWindowPos();
        const ImVec2 windowSize = ImGui::GetWindowSize();
        const bool moved = windowPos.x != s_lastWindowPos.x || windowPos.y != s_lastWindowPos.y ||
                           windowSize.x != s_lastWindowSize.x || windowSize.y != s_lastWindowSize.y;
        if (moved && !windowPlaced && !ImGui::IsWindowAppearing() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const auto freeSpacePos = [](float pos, float freeSpace) {
                return freeSpace > 0.0f ? std::clamp(pos / freeSpace, 0.0f, 1.0f) : 0.5f;
            };
            s_settingsWindowPlacement.valid = true;
            s_settingsWindowPlacement.size = ImVec2(windowSize.x / windowScaleFactor, windowSize.y / windowScaleFactor);
            s_settingsWindowPlacement.freeSpacePos = ImVec2(freeSpacePos(windowPos.x, io.DisplaySize.x - windowSize.x),
                                                            freeSpacePos(windowPos.y, io.DisplaySize.y - windowSize.y));
        }
        s_lastWindowPos = windowPos;
        s_lastWindowSize = windowSize;
    }
    if (!windowOpen) {
        CloseSettingsGuiWindow();
    }

    if (windowVisible && windowOpen) {
        bool openProfileManagerPopup = false;
        ImVec2 profileManagerPopupAnchor(0.0f, 0.0f);
        const ImRect titleBarRect = ImGui::GetCurrentWindow()->TitleBarRect();

        {
            PROFILE_SCOPE_CAT("Settings Header Controls", "ImGui");

            float iconSize = ImGui::GetFrameHeight();
            float margin = ImGui::GetStyle().ItemSpacing.x;

            const std::string activeProfileName = g_profilesConfig.activeProfile;
            std::string currentLangName = g_config.lang;
            for (const auto& [langCode, langNameVal] : GetLangs().items()) {
                if (langCode == g_config.lang) { currentLangName = langNameVal.get<std::string>(); break; }
            }

            const float pillH = iconSize;
            const float pillPadX = margin;
            const float langPillW = pillH;

            const ImGuiStyle& titleStyle = ImGui::GetStyle();
            const float closeButtonReserve = titleStyle.FramePadding.x + ImGui::GetFontSize() + titleStyle.ItemInnerSpacing.x;
            const float titleBarRightX = titleBarRect.Max.x - closeButtonReserve - margin;
            const float titleTextW = ImGui::CalcTextSize(windowTitle.c_str(), nullptr, true).x;
            const float titleBarLeftLimit = titleBarRect.Min.x + titleStyle.FramePadding.x + titleTextW + margin;
            const float profilePillChromeW = pillH + pillPadX * 0.5f + pillPadX;
            const float profileNameMaxW = (std::max)(
                0.0f, titleBarRightX - titleBarLeftLimit - langPillW - iconSize * 2.0f - margin * 3.0f - profilePillChromeW);
            const std::string& profileDisplayName = GetHeaderProfileDisplayName(activeProfileName, profileNameMaxW);
            const float profileNameW = ImGui::CalcTextSize(profileDisplayName.c_str()).x;
            const float profilePillW = profilePillChromeW + profileNameW;
            const float titleBarPillY = titleBarRect.Min.y + (titleBarRect.GetHeight() - pillH) * 0.5f;
            const float profilePillX = titleBarRightX - profilePillW;
            const float discordIconX = profilePillX - margin - iconSize;
            const float langPillX = discordIconX - margin - langPillW;
            const float editorIconX = langPillX - margin - iconSize;

            ImVec2 savedCursor = ImGui::GetCursorPos();
            ImGui::PushClipRect(titleBarRect.Min, titleBarRect.Max, false);

            {
                float activeColor[3] = { kDefaultProfileColor[0], kDefaultProfileColor[1], kDefaultProfileColor[2] };
                for (const auto& pm : g_profilesConfig.profiles) {
                    if (pm.name == g_profilesConfig.activeProfile) {
                        activeColor[0] = pm.color[0];
                        activeColor[1] = pm.color[1];
                        activeColor[2] = pm.color[2];
                        break;
                    }
                }

                const ImVec4 tabColor = ImGui::GetStyle().Colors[ImGuiCol_Tab];
                ImDrawList* drawList = ImGui::GetWindowDrawList();

                ImGui::SetCursorScreenPos(ImVec2(profilePillX, titleBarPillY));
                const bool profileActivated = ImGui::InvisibleButton("##profileManagerIcon", ImVec2(profilePillW, pillH));

                const bool hovered = ImGui::IsItemHovered();
                const bool held = ImGui::IsItemActive();
                const ImVec2 pillMin = ImGui::GetItemRectMin();
                const ImVec2 pillMax = ImGui::GetItemRectMax();

                const float radius = pillH * 0.5f;
                const ImVec2 circleCenter(pillMin.x + radius, pillMin.y + radius);

                const float colorBoost = held ? 0.18f : (hovered ? 0.10f : 0.0f);
                const ImU32 circleColor = ImGui::ColorConvertFloat4ToU32(ImVec4(
                    (std::min)(1.0f, activeColor[0] + colorBoost),
                    (std::min)(1.0f, activeColor[1] + colorBoost),
                    (std::min)(1.0f, activeColor[2] + colorBoost), 1.0f));
                drawList->AddCircleFilled(circleCenter, radius, circleColor);
                drawList->AddCircle(circleCenter, radius, ImGui::ColorConvertFloat4ToU32(
                    hovered ? ImGui::GetStyle().Colors[ImGuiCol_ButtonHovered] : ImGui::GetStyle().Colors[ImGuiCol_Border]));

                const std::string glyph = GetProfileButtonGlyph(g_profilesConfig.activeProfile);
                const ImVec2 glyphSize = ImGui::CalcTextSize(glyph.c_str());
                drawList->AddText(ImVec2(circleCenter.x - glyphSize.x * 0.5f, circleCenter.y - glyphSize.y * 0.5f),
                                  IM_COL32(255, 255, 255, 255), glyph.c_str());

                const float boxX = pillMin.x + pillH + pillPadX * 0.5f;
                const ImVec2 boxMin(boxX, pillMin.y);
                const ImVec2 boxMax(pillMax.x, pillMax.y);
                const ImU32 boxColor = ImGui::ColorConvertFloat4ToU32(ImVec4(
                    (std::min)(1.0f, tabColor.x + colorBoost),
                    (std::min)(1.0f, tabColor.y + colorBoost),
                    (std::min)(1.0f, tabColor.z + colorBoost), tabColor.w));
                drawList->AddRectFilled(boxMin, boxMax, boxColor, 4.0f * scaleFactor);
                drawList->AddRect(boxMin, boxMax, ImGui::ColorConvertFloat4ToU32(
                    hovered ? ImGui::GetStyle().Colors[ImGuiCol_ButtonHovered] : ImGui::GetStyle().Colors[ImGuiCol_Border]),
                    4.0f * scaleFactor);

                const ImVec2 nameSize = ImGui::CalcTextSize(profileDisplayName.c_str());
                drawList->AddText(
                    ImVec2(boxMin.x + (boxMax.x - boxMin.x - nameSize.x) * 0.5f, boxMin.y + (pillH - nameSize.y) * 0.5f),
                    IM_COL32(255, 255, 255, 255), profileDisplayName.c_str());

                RecordConfigSearchSectionInteractionRect("profiles.header_button");
                profileManagerPopupAnchor = ImVec2(pillMin.x, pillMax.y + margin);
                if (profileActivated) { openProfileManagerPopup = true; }
                if (hovered) {
                    ImGui::SetTooltip("%s", tr("profiles.header_button", g_profilesConfig.activeProfile).c_str());
                }
            }

            {
                static GLuint s_languageTexture = 0;
                static HGLRC s_languageLastCtx = NULL;
                const ImTextureID languageTexture = ResolveHeaderIconTexture(s_languageTexture, s_languageLastCtx, IDR_LANGUAGE_PNG);

                if (languageTexture != 0) {
                    float iconSize = ImGui::GetFrameHeight();
                    const ImVec4 tabColor = ImGui::GetStyle().Colors[ImGuiCol_Tab];
                    ImDrawList* langDrawList = ImGui::GetWindowDrawList();

                    ImGui::SetCursorScreenPos(ImVec2(langPillX, titleBarPillY));
                    const bool langActivated = ImGui::InvisibleButton("##languagePill", ImVec2(langPillW, pillH));
                    const bool langHovered = ImGui::IsItemHovered();
                    const bool langHeld = ImGui::IsItemActive();
                    const ImVec2 langPillMin = ImGui::GetItemRectMin();
                    const ImVec2 langPillMax = ImGui::GetItemRectMax();

                    if (langActivated) {
                        ImGui::OpenPopup("##LanguagePopup");
                    }

                    const float colorBoost = langHeld ? 0.18f : (langHovered ? 0.10f : 0.0f);

                    if (langHovered || langHeld) {
                        const ImU32 langHighlightColor = ImGui::ColorConvertFloat4ToU32(ImVec4(
                            (std::min)(1.0f, tabColor.x + colorBoost),
                            (std::min)(1.0f, tabColor.y + colorBoost),
                            (std::min)(1.0f, tabColor.z + colorBoost), tabColor.w));
                        langDrawList->AddRectFilled(langPillMin, langPillMax, langHighlightColor, 4.0f * scaleFactor);
                    }

                    const ImVec2 imgMin(langPillMin.x, langPillMin.y);
                    const ImVec2 imgMax(langPillMin.x + iconSize, langPillMin.y + iconSize);
                    langDrawList->AddImage(languageTexture, imgMin, imgMax);

                    if (langHovered) {
                        ImGui::SetTooltip("%s", currentLangName.c_str());
                    }
                } else {
                    ImGui::SetCursorScreenPos(ImVec2(langPillX, titleBarPillY));
                    if (ImGui::Button("L##language", ImVec2(langPillW, pillH))) {
                        ImGui::OpenPopup("##LanguagePopup");
                    }
                }

                if (ImGui::BeginPopup("##LanguagePopup")) {
                    PROFILE_SCOPE_CAT("Settings Language Popup", "ImGui");

                    const nlohmann::json& langs = GetLangs();
                    for (const auto& [langCode, langName] : langs.items()) {
                        bool isSelected = (g_config.lang == langCode);
                        if (ImGui::Selectable(langName.get<std::string>().c_str(), isSelected)) {
                            if (g_config.lang != langCode) {
                                g_config.lang = langCode;
                                LoadTranslation(langCode);
                                RequestDynamicGuiFontRefresh(true);
                                g_configIsDirty = true;
                            }
                        }
                        if (isSelected) {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndPopup();
                }
            }

            static GLuint s_editorTexture = 0;
            static HGLRC s_editorLastCtx = NULL;
            const ImTextureID editorTexture = ResolveHeaderIconTexture(s_editorTexture, s_editorLastCtx, IDR_EDITOR_PNG);
            if (editorTexture != 0) {
                const bool editorOn = g_overlayEditorMode.load(std::memory_order_relaxed);
                ImGui::SetCursorScreenPos(ImVec2(editorIconX, titleBarPillY));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.1f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 1, 1, 0.2f));
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
                const ImVec4 tint = editorOn ? ImVec4(0.20f, 1.00f, 0.20f, 1.0f) : ImVec4(0.62f, 0.62f, 0.62f, 0.9f);
                if (ImGui::ImageButton("##EditorToggle", editorTexture, ImVec2(iconSize, iconSize),
                                       ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), tint)) {
                    g_overlayEditorMode.store(!editorOn, std::memory_order_relaxed);
                }
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", trc(editorOn ? "editor.tooltip_on" : "editor.tooltip_off"));
                }
            } else {
                const bool editorOn = g_overlayEditorMode.load(std::memory_order_relaxed);
                ImGui::SetCursorScreenPos(ImVec2(editorIconX, titleBarPillY));
                if (ImGui::Button(editorOn ? "E*##EditorToggle" : "E##EditorToggle", ImVec2(iconSize, iconSize))) {
                    g_overlayEditorMode.store(!editorOn, std::memory_order_relaxed);
                }
            }

            {
                static GLuint s_discordTexture = 0;
                static HGLRC s_discordLastCtx = NULL;
                const ImTextureID discordTexture = ResolveHeaderIconTexture(s_discordTexture, s_discordLastCtx, IDR_DISCORD_PNG);
                ImGui::SetCursorScreenPos(ImVec2(discordIconX, titleBarPillY));
                if (discordTexture != 0) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.1f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 1, 1, 0.2f));
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
                    if (ImGui::ImageButton("##discord", discordTexture, ImVec2(iconSize, iconSize))) {
                        ShellExecuteW(NULL, L"open", DISCORD_URL, NULL, NULL, SW_SHOWNORMAL);
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(3);
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", trc("tooltip.join_discord"));
                    }
                } else if (ImGui::Button("D##discord", ImVec2(iconSize, iconSize))) {
                    ShellExecuteW(NULL, L"open", DISCORD_URL, NULL, NULL, SW_SHOWNORMAL);
                }
            }

            ImGui::PopClipRect();
            ImGui::SetCursorPos(savedCursor);
        }

        {
            bool isAdvanced = !g_config.basicModeEnabled;
            if (ImGui::RadioButton(trc("config_mode.basic"), !isAdvanced)) {
                g_config.basicModeEnabled = true;
                g_configIsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton(trc("config_mode.advanced"), isAdvanced)) {
                g_config.basicModeEnabled = false;
                g_configIsDirty = true;
            }

            ImGui::SameLine();
            const float searchBarRightX = ImGui::GetWindowContentRegionMax().x;
            const float searchBarWidth = (std::clamp)(ImGui::GetWindowWidth() * kSearchBarWidthFraction,
                                                      kSearchBarMinWidth * scaleFactor, kSearchBarMaxWidth * scaleFactor);
            const float searchBarX = (std::max)(ImGui::GetCursorPosX(), searchBarRightX - searchBarWidth);
            ImGui::SetCursorPosX(searchBarX);
            RenderConfigGuiSearchBar(g_config.basicModeEnabled, searchBarRightX - searchBarX);
        }

        {
            static std::string s_renameBuffer;
            static std::string s_newProfileName;
            static float s_renameColor[3] = { kDefaultProfileColor[0], kDefaultProfileColor[1], kDefaultProfileColor[2] };
            static ProfileSectionSelection s_editSections;
            static std::string s_loadedProfileName;
            static ImVec2 s_profilePopupAnchor(0.0f, 0.0f);
            static bool s_deleteConfirmationArmed = false;
            // What waits until the user decides about the unsaved changes.
            enum class PendingProfileAction { None, Switch, Create, Close };
            static PendingProfileAction s_pendingProfileAction = PendingProfileAction::None;
            static std::string s_pendingSwitchTo;
            static const char* s_profileErrorKey = nullptr;

            auto loadActiveProfileEditorState = [&]() {
                s_loadedProfileName = g_profilesConfig.activeProfile;
                s_renameBuffer = g_profilesConfig.activeProfile;
                s_deleteConfirmationArmed = false;
                s_pendingProfileAction = PendingProfileAction::None;
                for (const auto& pm : g_profilesConfig.profiles) {
                    if (pm.name == g_profilesConfig.activeProfile) {
                        s_renameColor[0] = pm.color[0];
                        s_renameColor[1] = pm.color[1];
                        s_renameColor[2] = pm.color[2];
                        s_editSections = pm.sections;
                        return;
                    }
                }

                s_renameColor[0] = kDefaultProfileColor[0];
                s_renameColor[1] = kDefaultProfileColor[1];
                s_renameColor[2] = kDefaultProfileColor[2];
                s_editSections = ProfileSectionSelection{};
            };

            auto duplicateActiveProfile = [&]() {
                std::string base = g_profilesConfig.activeProfile + " " + tr("profiles.copy_suffix");
                std::string newName = base;
                for (int i = 2; i <= 100 && IsProfileNameTaken(newName); i++) { newName = base + " " + std::to_string(i); }
                s_profileErrorKey = DuplicateProfile(g_profilesConfig.activeProfile, newName) ? nullptr : "profiles.error.duplicate";
            };

            auto hasPendingProfileEdits = [&]() {
                if (s_renameBuffer != g_profilesConfig.activeProfile) { return true; }
                for (const auto& pm : g_profilesConfig.profiles) {
                    if (pm.name != g_profilesConfig.activeProfile) { continue; }
                    return pm.color[0] != s_renameColor[0] || pm.color[1] != s_renameColor[1] || pm.color[2] != s_renameColor[2] ||
                           !(pm.sections == s_editSections);
                }
                return false;
            };

            auto canUseEditedProfileName = [&]() {
                return s_renameBuffer == g_profilesConfig.activeProfile ||
                       (IsValidProfileName(s_renameBuffer) && !IsProfileNameTaken(s_renameBuffer, g_profilesConfig.activeProfile));
            };

            auto applyProfileEdits = [&]() {
                const bool applied = UpdateProfileMetadata(g_profilesConfig.activeProfile, s_renameBuffer, s_renameColor, s_editSections);
                s_profileErrorKey = applied ? nullptr : "profiles.error.apply";
                if (applied) { loadActiveProfileEditorState(); }
                return applied;
            };

            auto switchToProfile = [&](const std::string& name) {
                const bool switched = SwitchProfile(name);
                s_profileErrorKey = switched ? nullptr : "profiles.error.switch";
                if (switched) { loadActiveProfileEditorState(); }
                return switched;
            };

            auto createNewProfile = [&]() {
                if (!CreateNewProfile(s_newProfileName)) {
                    s_profileErrorKey = "profiles.error.create";
                    return;
                }
                switchToProfile(s_newProfileName);
                s_newProfileName.clear();
            };

            constexpr const char* kProfilePopupId = "##ProfileManagerPopup";
            static bool s_profilePopupWasOpen = false;
            if (s_loadedProfileName != g_profilesConfig.activeProfile) { loadActiveProfileEditorState(); }
            if (openProfileManagerPopup) {
                // Edits are only left if the popup was open until now. Other differences come from a changed profile list.
                if (!s_profilePopupWasOpen || !hasPendingProfileEdits()) { loadActiveProfileEditorState(); }
                s_profileErrorKey = nullptr;
                s_profilePopupAnchor = profileManagerPopupAnchor;
                ImGui::OpenPopup(kProfilePopupId);
            } else if (s_profilePopupWasOpen && !ImGui::IsPopupOpen(kProfilePopupId) && hasPendingProfileEdits()) {
                // A click outside closed it. Bring it back to ask about the changes.
                s_pendingProfileAction = PendingProfileAction::Close;
                s_profilePopupAnchor = profileManagerPopupAnchor;
                ImGui::OpenPopup(kProfilePopupId);
            }
            s_profilePopupWasOpen = false;

            std::string switchTo;
            for (const auto& pm : g_profilesConfig.profiles) {
                if (pm.name != g_profilesConfig.activeProfile) {
                    switchTo = pm.name;
                    break;
                }
            }

            ImGui::SetNextWindowPos(s_profilePopupAnchor, ImGuiCond_Appearing);
            ImGui::SetNextWindowSize(ImVec2(720.0f * windowScaleFactor, 488.0f * windowScaleFactor), ImGuiCond_Appearing);
            if (ImGui::BeginPopup(kProfilePopupId)) {
                s_profilePopupWasOpen = true;
                ImGui::TextUnformatted(tr("profiles.header_button", g_profilesConfig.activeProfile).c_str());
                ImGui::Separator();
                ImGui::BeginChild("##profileManagerPanel", ImVec2(0.0f, 0.0f), false);
                ImGui::TextWrapped("%s", trc("profiles.manage_hint"));
                ImGui::Spacing();

                if (s_profileErrorKey) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
                    ImGui::TextWrapped("%s", trc(s_profileErrorKey));
                    ImGui::PopStyleColor();
                    RecordConfigSearchSectionInteractionRect("profiles.error");
                }

                if (s_pendingProfileAction != PendingProfileAction::None && !hasPendingProfileEdits()) {
                    s_pendingProfileAction = PendingProfileAction::None;
                }
                if (s_pendingProfileAction != PendingProfileAction::None) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
                    ImGui::TextWrapped("%s", trc("profiles.unsaved_prompt", g_profilesConfig.activeProfile));
                    ImGui::PopStyleColor();

                    const PendingProfileAction action = s_pendingProfileAction;
                    bool runAction = false;
                    ImGui::BeginDisabled(!canUseEditedProfileName());
                    if (ImGui::Button(trc("profiles.unsaved_apply"))) { runAction = applyProfileEdits(); }
                    RecordConfigSearchSectionInteractionRect("profiles.unsaved_apply");
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    if (ImGui::Button(trc("profiles.unsaved_discard"))) {
                        loadActiveProfileEditorState();
                        runAction = true;
                    }
                    RecordConfigSearchSectionInteractionRect("profiles.unsaved_discard");
                    ImGui::SameLine();
                    if (ImGui::Button(trc("profiles.unsaved_keep_editing"))) { s_pendingProfileAction = PendingProfileAction::None; }
                    RecordConfigSearchSectionInteractionRect("profiles.unsaved_keep_editing");
                    ImGui::Separator();

                    if (runAction) {
                        s_pendingProfileAction = PendingProfileAction::None;
                        if (action == PendingProfileAction::Switch) {
                            switchToProfile(s_pendingSwitchTo);
                        } else if (action == PendingProfileAction::Create) {
                            createNewProfile();
                        } else {
                            ImGui::CloseCurrentPopup();
                        }
                    }
                }

                if (ImGui::BeginTable("##profileManagerLayout", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV)) {
                    ImGui::TableSetupColumn("##profileManagerListColumn", ImGuiTableColumnFlags_WidthFixed, 220.0f * scaleFactor);
                    ImGui::TableSetupColumn("##profileManagerEditorColumn", ImGuiTableColumnFlags_WidthStretch);

                    ImGui::TableNextColumn();
                    ImGui::BeginChild("##profileManagerListPane", ImVec2(0.0f, 0.0f), false);
                    ImGui::SeparatorText(trc("profiles.list_title"));
                    
                    float newProfileSectionHeight = ImGui::GetTextLineHeightWithSpacing() * 2.0f
                        + ImGui::GetFrameHeightWithSpacing() * 2.0f
                        + ImGui::GetTextLineHeightWithSpacing()
                        + ImGui::GetStyle().ItemSpacing.y * 3.0f;
                    float listHeight = ImGui::GetContentRegionAvail().y - newProfileSectionHeight;
                    if (listHeight < 60.0f * scaleFactor) listHeight = 60.0f * scaleFactor;
                    
                    std::string clickedProfile;
                    if (ImGui::BeginListBox("##profileManagerListBox", ImVec2(-FLT_MIN, listHeight))) {
                        for (const auto& pm : g_profilesConfig.profiles) {
                            bool selected = (pm.name == g_profilesConfig.activeProfile);
                            std::string label = pm.name;
                            if (selected) { label += " " + tr("label.current"); }

                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(pm.color[0], pm.color[1], pm.color[2], 1.0f));
                            if (ImGui::Selectable(label.c_str(), selected)) { clickedProfile = pm.name; }
                            RecordConfigSearchSectionInteractionRect(("profiles.item." + pm.name).c_str());
                            ImGui::PopStyleColor();

                            if (selected) { ImGui::SetItemDefaultFocus(); }
                        }
                        ImGui::EndListBox();
                    }
                    // Switching can replace the profile list, so it waits until the loop above is done.
                    if (!clickedProfile.empty()) {
                        if (clickedProfile != g_profilesConfig.activeProfile) {
                            if (hasPendingProfileEdits()) {
                                s_pendingProfileAction = PendingProfileAction::Switch;
                                s_pendingSwitchTo = clickedProfile;
                            } else {
                                switchToProfile(clickedProfile);
                            }
                        }
                    }

                    ImGui::Spacing();
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::SeparatorText(trc("profiles.new_popup"));
                    ImGui::TextUnformatted(trc("label.name"));
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    ImGui::InputText("##newProfileNameInline", &s_newProfileName);
                    RecordConfigSearchSectionInteractionRect("profiles.new_name");
                    const bool newNameValid = IsValidProfileName(s_newProfileName);
                    const bool newNameTaken = newNameValid && IsProfileNameTaken(s_newProfileName);
                    if (!s_newProfileName.empty() && (!newNameValid || newNameTaken)) {
                        ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s",
                                           newNameTaken ? trc("profiles.name_taken") : trc("profiles.invalid_name"));
                        if (newNameTaken) { RecordConfigSearchSectionInteractionRect("profiles.new_name_taken"); }
                    }
                    ImGui::BeginDisabled(!newNameValid || newNameTaken);
                    if (ImGui::Button(trc("profiles.action.new"), ImVec2(-FLT_MIN, 0.0f))) {
                        if (hasPendingProfileEdits()) {
                            s_pendingProfileAction = PendingProfileAction::Create;
                        } else {
                            createNewProfile();
                        }
                    }
                    RecordConfigSearchSectionInteractionRect("profiles.new_button");
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) { ImGui::SetTooltip("%s", trc("profiles.tooltip.new")); }
                    ImGui::EndChild();

                    ImGui::TableNextColumn();
                    ImGui::BeginChild("##profileManagerEditorPane", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_HorizontalScrollbar);
                    ImGui::SeparatorText(trc("profiles.rename_popup"));
                    ImGui::TextWrapped("%s", tr("profiles.header_button", g_profilesConfig.activeProfile).c_str());
                    ImGui::TextUnformatted(trc("label.name"));
                    ImGui::InputText("##renameProfileNameInline", &s_renameBuffer);
                    RecordConfigSearchSectionInteractionRect("profiles.rename_name");

                    const bool hasEditableChanges = hasPendingProfileEdits();
                    const bool renameValid = canUseEditedProfileName() && hasEditableChanges;

                    if (!canUseEditedProfileName()) {
                        const bool nameTaken = IsValidProfileName(s_renameBuffer);
                        ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s",
                                           nameTaken ? trc("profiles.name_taken") : trc("profiles.invalid_name"));
                        if (nameTaken) { RecordConfigSearchSectionInteractionRect("profiles.rename_name_taken"); }
                    }

                    ImGui::ColorEdit3(trc("profiles.color"), s_renameColor, ImGuiColorEditFlags_NoInputs);

                    if (ImGui::BeginTable("##profileManagerEditorActions", 3, ImGuiTableFlags_SizingStretchSame)) {
                        ImGui::TableNextColumn();
                        ImGui::BeginDisabled(!renameValid);
                        if (ImGui::Button(trc("button.apply"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                            applyProfileEdits();
                        }
                        RecordConfigSearchSectionInteractionRect("profiles.apply");
                        ImGui::EndDisabled();

                        ImGui::TableNextColumn();
                        if (ImGui::Button(trc("profiles.action.duplicate"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                            duplicateActiveProfile();
                        }
                        if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", trc("profiles.tooltip.duplicate")); }

                        ImGui::TableNextColumn();
                        ImGui::BeginDisabled(!hasEditableChanges);
                        if (ImGui::Button(trc("profiles.action.revert"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                            loadActiveProfileEditorState();
                        }
                        ImGui::EndDisabled();

                        ImGui::EndTable();
                    }

                    ImGui::Spacing();
                    ImGui::SeparatorText(trc("profiles.sections"));
                    ImGui::TextWrapped("%s", trc("profiles.sections_hint"));
                    // The empty line keeps the checkboxes in place when the text appears.
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s", hasEditableChanges ? trc("profiles.unsaved_changes") : " ");
                    if (hasEditableChanges) { RecordConfigSearchSectionInteractionRect("profiles.unsaved_changes"); }
                    if (ImGui::BeginTable("##profileSectionsInline", 2, ImGuiTableFlags_SizingStretchSame)) {
                        auto drawSectionCheckbox = [](const char* label, bool* value) {
                            ImGui::TableNextColumn();
                            ImGui::Checkbox(label, value);
                            if (value == &s_editSections.modes) { RecordConfigSearchSectionInteractionRect("profiles.section.modes"); }
                        };

                        drawSectionCheckbox(trc("profiles.section.modes"), &s_editSections.modes);
                        drawSectionCheckbox(trc("profiles.section.mirrors"), &s_editSections.mirrors);
                        drawSectionCheckbox(trc("profiles.section.images"), &s_editSections.images);
                        drawSectionCheckbox(trc("profiles.section.window_overlays"), &s_editSections.windowOverlays);
                        drawSectionCheckbox(trc("profiles.section.browser_overlays"), &s_editSections.browserOverlays);
                        drawSectionCheckbox(trc("profiles.section.ninjabrain_overlay"), &s_editSections.ninjabrainOverlay);
                        drawSectionCheckbox(trc("profiles.section.hotkeys"), &s_editSections.hotkeys);
                        drawSectionCheckbox(trc("profiles.section.inputs_mouse"), &s_editSections.inputsMouse);
                        drawSectionCheckbox(trc("profiles.section.capture_window"), &s_editSections.captureWindow);
                        drawSectionCheckbox(trc("profiles.section.settings"), &s_editSections.settings);
                        drawSectionCheckbox(trc("profiles.section.appearance"), &s_editSections.appearance);

                        ImGui::EndTable();
                    }

                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::BeginDisabled(g_profilesConfig.profiles.size() <= 1);
                    if (!s_deleteConfirmationArmed) {
                        if (ImGui::Button(trc("profiles.action.delete"), ImVec2(-FLT_MIN, 0.0f))) {
                            s_deleteConfirmationArmed = true;
                        }
                    } else {
                        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s",
                                           tr("profiles.confirm_delete", g_profilesConfig.activeProfile).c_str());
                        if (!switchTo.empty()) {
                            ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "%s", tr("profiles.switch_to", switchTo).c_str());
                        }

                        if (ImGui::BeginTable("##profileManagerDeleteActions", 2, ImGuiTableFlags_SizingStretchSame)) {
                            ImGui::TableNextColumn();
                            if (ImGui::Button(trc("profiles.action.confirm_delete"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                                if (!switchTo.empty()) {
                                    const std::string toDelete = g_profilesConfig.activeProfile;
                                    if (switchToProfile(switchTo) && !DeleteProfile(toDelete)) { s_profileErrorKey = "profiles.error.delete"; }
                                } else {
                                    Log("DeleteProfile: no fallback profile found");
                                }
                            }

                            ImGui::TableNextColumn();
                            if (ImGui::Button(trc("button.cancel"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                                s_deleteConfirmationArmed = false;
                            }

                            ImGui::EndTable();
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::EndChild();

                    ImGui::EndTable();
                }
                ImGui::EndChild();
                ImGui::EndPopup();
            }
        }

        ImGui::Separator();

        if (const std::vector<ConfigRecoveryNotice> recoveryNotices = GetConfigRecoveryNotices(); !recoveryNotices.empty()) {
            const ImVec4 warningColor(1.0f, 0.75f, 0.3f, 1.0f);
            for (const auto& notice : recoveryNotices) {
                ImGui::PushStyleColor(ImGuiCol_Text, warningColor);
                if (!notice.restoredFrom.empty()) {
                    ImGui::TextWrapped("%s", tr("config.recovery_restored", notice.fileName, notice.restoredFrom, notice.movedAsideAs).c_str());
                } else if (notice.movedAsideAs.empty()) {
                    ImGui::TextWrapped("%s", tr("config.recovery_profile_not_loaded", notice.fileName).c_str());
                } else {
                    ImGui::TextWrapped("%s", tr("config.recovery_reset", notice.fileName, notice.movedAsideAs).c_str());
                }
                ImGui::PopStyleColor();
            }
            if (ImGui::SmallButton(trc("config.recovery_dismiss"))) { ClearConfigRecoveryNotices(); }
            ImGui::Separator();
        }

        if (g_configSaveFailed.load(std::memory_order_acquire)) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
            ImGui::TextWrapped("%s", trc("config.save_failed"));
            ImGui::PopStyleColor();
            RecordConfigSearchSectionInteractionRect("config.save_failed");
            ImGui::Separator();
        }

        bool wantImageDrag = false;
        bool wantWindowOverlayDrag = false;
        bool wantBrowserOverlayDrag = false;
        bool wantMirrorDrag = false;
        bool wantNinjabrainDrag = false;

        {
            PROFILE_SCOPE_CAT("Settings Tabs", "ImGui");

            SyncDerivedThemeColors();

            if (!g_scrollToMirrorName.empty() || !g_scrollToMirrorGroupName.empty() || !g_scrollToImageName.empty() || !g_scrollToWindowOverlayName.empty() ||
                !g_scrollToBrowserOverlayName.empty()) {
                if (g_config.basicModeEnabled) { g_config.basicModeEnabled = false; g_configIsDirty = true; }
                // A search could be hiding the tab.
                s_configGuiSearchState.query.clear();
                s_configGuiSearchState.lastResolvedQuery.clear();
                s_forcedSettingsTopTabLabel = GetConfigTopTabLabel(ConfigTopTabId::Overlays);
                if (!g_scrollToMirrorName.empty() || !g_scrollToMirrorGroupName.empty()) {
                    s_forcedSettingsNestedTabLabel = GetConfigNestedTabLabel(ConfigNestedTabId::Mirrors);
                } else if (!g_scrollToImageName.empty()) {
                    s_forcedSettingsNestedTabLabel = GetConfigNestedTabLabel(ConfigNestedTabId::Images);
                } else if (!g_scrollToBrowserOverlayName.empty()) {
                    s_forcedSettingsNestedTabLabel = GetConfigNestedTabLabel(ConfigNestedTabId::BrowserOverlays);
                } else {
                    s_forcedSettingsNestedTabLabel = GetConfigNestedTabLabel(ConfigNestedTabId::WindowOverlays);
                }
            }

            if (!HasVisibleConfigTopTabs(g_config.basicModeEnabled)) {
                ImGui::Spacing();
                if (g_config.basicModeEnabled && HasVisibleConfigTopTabs(false)) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(trc("config.search_found_in_advanced"));
                    ImGui::SameLine();
                    if (ImGui::Button(trc("config.search_open_advanced"))) {
                        g_config.basicModeEnabled = false;
                        g_configIsDirty = true;
                    }
                    RecordConfigSearchSectionInteractionRect("config.search_open_advanced");
                } else {
                    ImGui::TextDisabled("%s", trc("config.search_no_results"));
                }
            }

            if (g_config.basicModeEnabled && HasVisibleConfigTopTabs(true)) {
                if (ImGui::BeginTabBar("BasicSettingsTabs")) {
#if 1
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::BasicGeneral, true)) {
#include "tabs/tab_basic_general.inl"
                    }
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::BasicOther, true)) {
#include "tabs/tab_basic_other.inl"
                    }

                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Supporters, true)) {
#include "tabs/tab_supporters.inl"
                    }
#endif

                    ImGui::EndTabBar();
                }
            } else if (!g_config.basicModeEnabled && HasVisibleConfigTopTabs(false)) {
                if (ImGui::BeginTabBar("SettingsTabs")) {
#if 1
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Modes, false)) {
#include "tabs/tab_modes.inl"
                    }
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Overlays, false)) {
#include "tabs/tab_overlays.inl"
                    }
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Hotkeys, false)) {
#include "tabs/tab_hotkeys.inl"
                    }
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Inputs, false)) {
#include "tabs/tab_inputs.inl"
                    }
                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Settings, false)) {
#include "tabs/tab_settings.inl"
                    }

                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Appearance, false)) {
#include "tabs/tab_appearance.inl"
                    }

                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Misc, false)) {
#include "tabs/tab_misc.inl"
                    }

                    if (ShouldRenderConfigTopTab(ConfigTopTabId::Supporters, false)) {
#include "tabs/tab_supporters.inl"
                    }
#endif

                    ImGui::EndTabBar();
                }
            }
            UpdateSearchSectionFallback();
        }

        if (g_overlayEditorMode.load(std::memory_order_relaxed)) {
            wantImageDrag = true;
            wantWindowOverlayDrag = true;
            wantBrowserOverlayDrag = true;
            wantMirrorDrag = true;
            wantNinjabrainDrag = true;
        }

        g_imageDragMode.store(wantImageDrag, std::memory_order_relaxed);
        g_windowOverlayDragMode.store(wantWindowOverlayDrag, std::memory_order_relaxed);
        g_browserOverlayDragMode.store(wantBrowserOverlayDrag, std::memory_order_relaxed);
        g_mirrorDragMode.store(wantMirrorDrag, std::memory_order_relaxed);
        g_ninjabrainOverlayDragMode.store(wantNinjabrainDrag, std::memory_order_relaxed);

    } else if (windowOpen) {
        ResetGuiTransientInteractionState();
    }
    ImGui::End();

    SaveConfig();

    // Ensure config snapshots stay profile-aware for reader threads after GUI mutations.
    if (g_configIsDirty.load()) { PublishGuiConfigSnapshot(); }
}

