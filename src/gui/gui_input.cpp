#include "gui_internal.h"

#include "common/i18n.h"
#include "common/video_media.h"
#include "common/utils.h"
#include "platform/paths.h"
#include "platform/shell.h"
#include "platform/timing.h"
#include "platform/ui_support.h"
#include "third_party/stb_image.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <map>
#include <mutex>

static std::atomic<uint64_t> g_bindingInputEventSequence{ 0 };
static std::atomic<KeyCode> g_bindingInputEventVk{ 0 };
static std::atomic<ScanCode> g_bindingInputEventScanCode{ 0 };
static std::atomic<long long> g_bindingInputEventNativeParam{ 0 };
static std::atomic<bool> g_bindingInputEventIsMouse{ false };
static std::mutex g_recentBindingInputEventsMutex;
static std::array<BindingInputEvent, 32> g_recentBindingInputEvents; // The event with sequence n is at n % size.

static std::map<std::string, std::string> g_imageErrorMessages;
static std::map<std::string, std::chrono::steady_clock::time_point> g_imageErrorTimes;

int s_mainHotkeyToBind = -1;
int s_sensHotkeyToBind = -1;
ExclusionBindState s_exclusionToBind = { -1, -1 };
AltBindState s_altHotkeyToBind = { -1, -1 };

static constexpr uint64_t kBindingActiveGraceMs = 250;
static std::atomic<uint64_t> s_lastHotkeyBindingMarkMs{ 0 };
static std::atomic<uint64_t> s_lastRebindBindingMarkMs{ 0 };
static std::atomic<uint64_t> s_lastMirrorColorPickerPopupMarkMs{ 0 };
static std::atomic<bool> s_hotkeyBindingUiActive{ false };
static std::atomic<bool> s_rebindBindingUiActive{ false };
static std::atomic<bool> s_rebindCaptureActive{ false };
static std::atomic<uint64_t> s_lastRebindCaptureMarkMs{ 0 };

static inline uint64_t NowMs() { return platform::GetTickMs(); }

bool IsHotkeyBindingActive_UiState() {
    return s_mainHotkeyToBind != -1 || s_sensHotkeyToBind != -1 || s_exclusionToBind.hotkey_idx != -1 || s_altHotkeyToBind.hotkey_idx != -1;
}

void RecordBindingInput(KeyCode vk, ScanCode scanCode, bool isMouseButton) { RecordBindingInput(vk, scanCode, isMouseButton, 0); }

void RecordBindingInput(KeyCode vk, ScanCode scanCode, bool isMouseButton, long long nativeParam) {
    std::lock_guard<std::mutex> lock(g_recentBindingInputEventsMutex);
    const uint64_t sequence = g_bindingInputEventSequence.load(std::memory_order_relaxed) + 1;
    g_recentBindingInputEvents[sequence % g_recentBindingInputEvents.size()] = { vk, scanCode, isMouseButton };
    g_bindingInputEventVk.store(vk, std::memory_order_relaxed);
    g_bindingInputEventScanCode.store(scanCode, std::memory_order_relaxed);
    g_bindingInputEventNativeParam.store(nativeParam, std::memory_order_relaxed);
    g_bindingInputEventIsMouse.store(isMouseButton, std::memory_order_relaxed);
    g_bindingInputEventSequence.fetch_add(1, std::memory_order_release);
}

uint64_t GetLatestBindingInputSequence() { return g_bindingInputEventSequence.load(std::memory_order_acquire); }

bool ConsumeBindingInputEventSince(uint64_t& lastSeenSequence, KeyCode& outVk, ScanCode& outScanCode, bool& outIsMouseButton,
                                   long long* outNativeParam) {
    uint64_t currentSequence = g_bindingInputEventSequence.load(std::memory_order_acquire);
    if (currentSequence == 0 || currentSequence == lastSeenSequence) { return false; }

    outVk = g_bindingInputEventVk.load(std::memory_order_relaxed);
    outScanCode = g_bindingInputEventScanCode.load(std::memory_order_relaxed);
    if (outNativeParam != nullptr) { *outNativeParam = g_bindingInputEventNativeParam.load(std::memory_order_relaxed); }
    outIsMouseButton = g_bindingInputEventIsMouse.load(std::memory_order_relaxed);
    lastSeenSequence = currentSequence;
    return outVk != 0;
}

std::vector<BindingInputEvent> TakeBindingInputEventsSince(uint64_t& lastSeenSequence) {
    std::lock_guard<std::mutex> lock(g_recentBindingInputEventsMutex);
    const uint64_t latest = g_bindingInputEventSequence.load(std::memory_order_acquire);
    const uint64_t count = (std::min<uint64_t>)(latest - lastSeenSequence, g_recentBindingInputEvents.size());

    std::vector<BindingInputEvent> events;
    for (uint64_t sequence = latest - count + 1; sequence <= latest; ++sequence) {
        events.push_back(g_recentBindingInputEvents[sequence % g_recentBindingInputEvents.size()]);
    }
    lastSeenSequence = latest;
    return events;
}

static std::wstring GetImagePickerInitialDirectory(const std::wstring& fallbackInitialDir) {
    std::error_code existsError;
    const std::wstring downloads = platform::GetDownloadsDirectory();
    if (!downloads.empty() && std::filesystem::exists(downloads, existsError)) { return downloads; }

    if (!fallbackInitialDir.empty() && std::filesystem::exists(fallbackInitialDir, existsError)) { return fallbackInitialDir; }

    return L"";
}

std::string ValidateImageFile(const std::string& path, const std::wstring& toolscreenPath, int maxDimension) {
    if (path.empty()) { return "Path is empty"; }

    const std::wstring final_path = platform::ResolveConfiguredPath(toolscreenPath, Utf8ToWide(path));

    std::error_code existsError;
    if (!std::filesystem::exists(final_path, existsError)) { return "File does not exist"; }

    std::string path_utf8 = WideToUtf8(final_path);

    int w = 0;
    int h = 0;
    int c = 0;
    if (DetectVisualMediaKindFromPath(path_utf8) == VisualMediaKind::VideoMpeg1) {
        VideoProbeResult probe;
        if (!ProbeMpegVideoFile(path_utf8, probe)) {
            return probe.error.empty() ? "Invalid MPEG-1 video" : probe.error;
        }
        w = probe.width;
        h = probe.height;
    } else if (stbi_info(path_utf8.c_str(), &w, &h, &c) == 0) {
        const char* reason = stbi_failure_reason();
        return std::string("Invalid visual media: ") + (reason ? reason : DescribeSupportedVisualMediaFormats());
    }

    if (w <= 0 || h <= 0) { return "Invalid image dimensions"; }
    if (w > maxDimension || h > maxDimension) {
        return "Image too large (max " + std::to_string(maxDimension) + "x" + std::to_string(maxDimension) + ")";
    }

    return "";
}

ImagePickerResult OpenImagePickerAndValidate(const std::wstring& initialDir, const std::wstring& toolscreenPath) {
    ImagePickerResult result;

    platform::FileDialogOptions options;
    options.filters = {
        { L"Visual Media Files (*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.mpg;*.mpeg)", { L"png", L"jpg", L"jpeg", L"bmp", L"gif", L"mpg", L"mpeg" } },
        { L"Image Files (*.png;*.jpg;*.jpeg;*.bmp;*.gif)", { L"png", L"jpg", L"jpeg", L"bmp", L"gif" } },
        { L"Video Files (*.mpg;*.mpeg)", { L"mpg", L"mpeg" } },
        { L"All Files (*.*)", {} },
    };
    options.initialDirectory = GetImagePickerInitialDirectory(initialDir);

    const platform::FileDialogResult selection = platform::ShowFileDialog(options);
    if (selection.chosen) {
        result.path = WideToUtf8(selection.path);

        std::string error = ValidateImageFile(result.path, toolscreenPath);
        if (error.empty()) {
            result.success = true;
        } else {
            result.success = false;
            result.error = error;
            result.path.clear();
        }
    } else {
        result.success = false;
        // 0 means the user cancelled.
        if (selection.error != 0) {
            result.error = "Could not open the file dialog (error " + std::to_string(selection.error) + ")";
            Log("ERROR: " + result.error);
        }
    }

    result.completed = true;
    return result;
}

void ClearExpiredImageErrors() {
    auto now = std::chrono::steady_clock::now();
    std::vector<std::string> keysToRemove;

    for (const auto& [key, time] : g_imageErrorTimes) {
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - time).count();
        if (elapsed >= 5) { keysToRemove.push_back(key); }
    }

    for (const auto& key : keysToRemove) {
        g_imageErrorMessages.erase(key);
        g_imageErrorTimes.erase(key);
    }
}

void SetImageError(const std::string& key, const std::string& error) {
    g_imageErrorMessages[key] = error;
    g_imageErrorTimes[key] = std::chrono::steady_clock::now();
}

std::string GetImageError(const std::string& key) {
    ClearExpiredImageErrors();
    auto it = g_imageErrorMessages.find(key);
    return (it != g_imageErrorMessages.end()) ? it->second : "";
}

void ClearImageError(const std::string& key) {
    g_imageErrorMessages.erase(key);
    g_imageErrorTimes.erase(key);
}

void HelpMarker(const char* desc) {
    ImGui::TextDisabled(trc("label.question_mark"));
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void RenderStartupIndicatorScaleAndPreview() {
    if (g_config.startupIndicatorMode == 0) return;

    constexpr float kPercentPerUnit = 100.0f;
    constexpr float kScaleSliderWidth = 250.0f;

    const bool cardMode = g_config.startupIndicatorMode == 1;
    const float minPercent =
        (cardMode ? ConfigDefaults::STARTUP_INDICATOR_CARD_SCALE_MIN : ConfigDefaults::STARTUP_INDICATOR_SCALE_MIN) * kPercentPerUnit;
    const float maxPercent =
        (cardMode ? ConfigDefaults::STARTUP_INDICATOR_CARD_SCALE_MAX : ConfigDefaults::STARTUP_INDICATOR_SCALE_MAX) * kPercentPerUnit;
    float scalePercent = std::clamp(g_config.startupIndicatorScale * kPercentPerUnit, minPercent, maxPercent);

    ImGui::TextUnformatted(trc("startup_indicator.scale"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(kScaleSliderWidth);
    if (ImGui::SliderFloat("##startup_ind_scale", &scalePercent, minPercent, maxPercent, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
        g_config.startupIndicatorScale = scalePercent / kPercentPerUnit;
        g_configIsDirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(trc("startup_indicator.preview"))) { StartStartupIndicatorPreview(); }
}

void SliderCtrlClickTip() {
    ImGui::TextDisabled(trc("label.tip_right_click_slider"));
    ImGui::Spacing();
}

void RawInputSensitivityNote() {
    if (!platform::GetUiFeatures().rawInputNote) { return; }
    ImGui::TextDisabled(trc("label.note_raw_input"));
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void RecordGuiTestInteractionRect(const std::string& id, const ImVec2& min, const ImVec2& max);
#endif

bool IsHotkeyBindingActive() {
    if (g_showGui.load(std::memory_order_acquire) && s_hotkeyBindingUiActive.load(std::memory_order_acquire)) { return true; }
    const uint64_t last = s_lastHotkeyBindingMarkMs.load(std::memory_order_acquire);
    if (last == 0) return false;
    return (NowMs() - last) <= kBindingActiveGraceMs;
}

bool IsRebindBindingActive() {
    if (g_showGui.load(std::memory_order_acquire) && s_rebindBindingUiActive.load(std::memory_order_acquire)) { return true; }
    const uint64_t last = s_lastRebindBindingMarkMs.load(std::memory_order_acquire);
    if (last == 0) return false;
    return (NowMs() - last) <= kBindingActiveGraceMs;
}

bool IsRebindCaptureActive() {
    if (g_showGui.load(std::memory_order_acquire) && s_rebindCaptureActive.load(std::memory_order_acquire)) { return true; }
    const uint64_t last = s_lastRebindCaptureMarkMs.load(std::memory_order_acquire);
    if (last == 0) return false;
    return (NowMs() - last) <= kBindingActiveGraceMs;
}

bool IsMirrorColorPickerPopupActive() {
    const uint64_t last = s_lastMirrorColorPickerPopupMarkMs.load(std::memory_order_acquire);
    if (!g_showGui.load(std::memory_order_acquire) || last == 0) return false;
    return (NowMs() - last) <= kBindingActiveGraceMs;
}

void ResetTransientBindingUiState() {
    s_hotkeyBindingUiActive.store(false, std::memory_order_release);
    s_rebindBindingUiActive.store(false, std::memory_order_release);
    s_rebindCaptureActive.store(false, std::memory_order_release);
}

void MarkRebindBindingActive() {
    s_rebindBindingUiActive.store(true, std::memory_order_release);
    s_lastRebindBindingMarkMs.store(NowMs(), std::memory_order_release);
}

void MarkRebindCaptureActive() {
    MarkRebindBindingActive();
    s_rebindCaptureActive.store(true, std::memory_order_release);
    s_lastRebindCaptureMarkMs.store(NowMs(), std::memory_order_release);
}

void MarkMirrorColorPickerPopupActive() {
    s_lastMirrorColorPickerPopupMarkMs.store(NowMs(), std::memory_order_release);
}

void MarkHotkeyBindingActive() {
    s_hotkeyBindingUiActive.store(true, std::memory_order_release);
    s_lastHotkeyBindingMarkMs.store(NowMs(), std::memory_order_release);
}