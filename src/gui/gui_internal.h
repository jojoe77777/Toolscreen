#pragma once

#include "gui.h"

#include <atomic>
#include <cfloat>
#include <climits>
#include <shared_mutex>
#include <string>
#include <vector>

struct SupporterRoleEntry {
    std::string name;
    Color color = { 1.0f, 1.0f, 1.0f, 1.0f };
    std::string imageUrl;
    int tierIconWidth = 0;
    int tierIconHeight = 0;
    uint64_t tierIconGeneration = 0;
    std::vector<unsigned char> tierIconPixels;
    std::vector<std::string> members;
};

struct ImagePickerResult {
    bool completed = false;
    bool success = false;
    std::string path;
    std::string error;
};

struct ExclusionBindState {
    int hotkey_idx = -1;
    int exclusion_idx = -1;
};

struct AltBindState {
    int hotkey_idx = -1;
    int alt_idx = -1;
};

extern std::shared_mutex g_supportersMutex;
extern std::vector<SupporterRoleEntry> g_supporterRoles;
extern std::atomic<bool> g_supportersLoaded;
extern std::atomic<bool> g_supportersFetchEverFailed;
extern std::atomic<bool> g_supporterTierTexturesDirty;
extern int s_mainHotkeyToBind;
extern int s_sensHotkeyToBind;
extern ExclusionBindState s_exclusionToBind;
extern AltBindState s_altHotkeyToBind;

float ComputeGuiScaleFactorFromCachedWindowSize();
void LoadEmbeddedResourceTexture(GLuint& tex, int resourceId, int filterMode = 0x2601);
bool EnsureSupporterTierTexture(const SupporterRoleEntry& role, uintptr_t& outTextureId, int& outWidth, int& outHeight);
void ClearSupporterTierTextureCache();

std::string ValidateImageFile(const std::string& path, const std::wstring& toolscreenPath, int maxDimension = 16384);
ImagePickerResult OpenImagePickerAndValidate(const std::wstring& initialDir, const std::wstring& toolscreenPath);
void ClearExpiredImageErrors();
void SetImageError(const std::string& key, const std::string& error);
std::string GetImageError(const std::string& key);
void ClearImageError(const std::string& key);

// Drops everything but the site name from browser overlay URLs, and their CSS, before a public upload.
void RedactBrowserOverlaySecrets(Config& config);
// Hides the url and customCss values in the text of a config.toml that may not parse.
std::string RedactBrowserOverlayLines(const std::string& toml);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
// Forgets the size and position that the settings window got from the user.
void ResetSettingsWindowPlacementForTest();
#endif
// The upload answer without the token that lets anyone delete the paste.
std::string RedactMclogsResponse(const std::string& responseBody);
// Cuts whole lines from the middle of a log that is too long. Most of the room goes to the newest lines.
std::string TrimLogMiddle(const std::string& text, size_t maxLines, size_t maxBytes);
bool BuildDebugInfoUploadText(std::string& outBundle, std::string& outError);
// First free "<prefix> <number>" from itemCount + 1 up; isDuplicate is the matching HasDuplicate*Name.
std::string MakeUniqueItemName(const std::string& prefix, size_t itemCount, bool (*isDuplicate)(const std::string&, size_t));
// Renames a custom mode along with every config and runtime reference to it.
void RenameMode(size_t modeIndex, const std::string& newId);
// Publishes g_config after an edit to the active mode's size, then resizes the game to the published size.
void PublishConfigAndResizeActiveMode(platform::WindowHandle window, const char* resizeSource);
void ApplyNinjabrainOverlayEnabledChange();
// An option without a purpose on this system is hidden, except while its stored value is on: the player has to be able to turn it
// off. Pass false for storedValueIsOn when the value has no effect there either.
inline bool ShowOption(bool supported, bool storedValueIsOn) { return supported || storedValueIsOn; }
void HelpMarker(const char* desc);
void RenderStartupIndicatorScaleAndPreview();
void SliderCtrlClickTip();
void RawInputSensitivityNote();
bool IsHotkeyBindingActive_UiState();
bool Spinner(const char* id_label, int* v, int step = 1, int min_val = INT_MIN, int max_val = INT_MAX, float inputWidth = 80.0f,
             float margin = 0.0f);
bool SpinnerDeferredTextInput(const char* id_label, int* v, int step = 1, int min_val = INT_MIN, int max_val = INT_MAX,
                              float inputWidth = 80.0f, float margin = 0.0f);
bool SpinnerFloat(const char* id_label, float* v, float step = 0.1f, float min_val = 0.0f, float max_val = FLT_MAX,
                  const char* format = "%.1f");
std::string GetKeyRepeatSliderFormat(int value, int autoValueMs, bool useSystemDefaultLabel = false);
std::string GetKeyRepeatDelaySliderFormat(int value, int autoValueMs, bool useSystemDefaultLabel = false);
void RenderTransitionSettingsHorizontalNoBackground(ModeConfig& mode, const std::string& idSuffix);
void RenderTransitionSettingsHorizontal(ModeConfig& mode, const std::string& idSuffix);
bool HasDuplicateModeName(const std::string& name, size_t currentIndex);
bool HasDuplicateMirrorName(const std::string& name, size_t currentIndex);
bool HasDuplicateImageName(const std::string& name, size_t currentIndex);
bool HasDuplicateWindowOverlayName(const std::string& name, size_t currentIndex);
bool HasDuplicateBrowserOverlayName(const std::string& name, size_t currentIndex);
bool HasDuplicateEyeZoomOverlayName(const std::string& name, size_t currentIndex);
EyeZoomConfig GetDefaultEyeZoomConfig();

namespace ImGui {
bool SliderFloatDoubleClickInput(const char* label, float* v, float v_min, float v_max, const char* format = "%.3f",
                                 ImGuiSliderFlags flags = 0);
bool SliderIntDoubleClickInput(const char* label, int* v, int v_min, int v_max, const char* format = "%d", ImGuiSliderFlags flags = 0);
}

std::vector<ModeConfig> GetDefaultModes();
std::vector<MirrorConfig> GetDefaultMirrors();
std::vector<MirrorGroupConfig> GetDefaultMirrorGroups();
std::vector<ImageConfig> GetDefaultImages();
std::vector<WindowOverlayConfig> GetDefaultWindowOverlays();
std::vector<BrowserOverlayConfig> GetDefaultBrowserOverlays();
std::vector<HotkeyConfig> GetDefaultHotkeys();
CursorsConfig GetDefaultCursors();
bool HasDuplicateMirrorGroupName(const std::string& name, size_t currentIndex);
