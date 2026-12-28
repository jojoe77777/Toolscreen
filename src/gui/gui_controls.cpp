#include "gui_internal.h"

#include "common/i18n.h"
#include "common/utils.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

void RecordConfigSearchSectionInteractionRect(const char* id);

static constexpr float spinnerHoldDelay = 0.2f;
static constexpr float spinnerHoldInterval = 0.01f;

static bool ShouldForceSliderTextInputFromMouseShortcut(bool* shouldSpoofLeftClick) {
    ImGuiIO& io = ImGui::GetIO();
    const bool leftDoubleClick = io.MouseClickedCount[ImGuiMouseButton_Left] == 2;
    const bool rightClick = io.MouseClicked[ImGuiMouseButton_Right];
    if (!leftDoubleClick && !rightClick) { return false; }
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) { return false; }

    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const float width = ImGui::CalcItemWidth();
    const float height = ImGui::GetFrameHeight();
    const ImVec2 mouse = io.MousePos;

    const bool inSliderRect = mouse.x >= cursor.x && mouse.x <= (cursor.x + width) && mouse.y >= cursor.y && mouse.y <= (cursor.y + height);
    if (!inSliderRect) { return false; }

    if (shouldSpoofLeftClick) { *shouldSpoofLeftClick = rightClick && !io.MouseClicked[ImGuiMouseButton_Left]; }
    return true;
}

static bool SliderFloatDoubleClickInputImpl(const char* label, float* v, float v_min, float v_max, const char* format,
                                            ImGuiSliderFlags flags) {
    ImGuiIO& io = ImGui::GetIO();
    bool spoofLeftClick = false;
    const bool forceTextInput = ShouldForceSliderTextInputFromMouseShortcut(&spoofLeftClick);
    const bool prevCtrl = io.KeyCtrl;
    const bool prevMouseClickedLeft = io.MouseClicked[ImGuiMouseButton_Left];
    const bool prevMouseDownLeft = io.MouseDown[ImGuiMouseButton_Left];
    const float prevMouseDownDurationLeft = io.MouseDownDuration[ImGuiMouseButton_Left];
    if (forceTextInput) { io.KeyCtrl = true; }
    if (spoofLeftClick) {
        io.MouseClicked[ImGuiMouseButton_Left] = true;
        io.MouseDown[ImGuiMouseButton_Left] = true;
        io.MouseDownDuration[ImGuiMouseButton_Left] = 0.0f;
    }

    bool changed = ImGui::SliderScalar(label, ImGuiDataType_Float, v, &v_min, &v_max, format, flags);
    RecordConfigSearchSectionInteractionRect(label);

    if (forceTextInput) { io.KeyCtrl = prevCtrl; }
    if (spoofLeftClick) {
        io.MouseClicked[ImGuiMouseButton_Left] = prevMouseClickedLeft;
        io.MouseDown[ImGuiMouseButton_Left] = prevMouseDownLeft;
        io.MouseDownDuration[ImGuiMouseButton_Left] = prevMouseDownDurationLeft;
    }
    if (ImGui::IsItemHovered()) { ImGui::SetTooltip(trc("tooltip.right_click_edit")); }
    return changed;
}

static bool SliderIntDoubleClickInputImpl(const char* label, int* v, int v_min, int v_max, const char* format, ImGuiSliderFlags flags) {
    ImGuiIO& io = ImGui::GetIO();
    bool spoofLeftClick = false;
    const bool forceTextInput = ShouldForceSliderTextInputFromMouseShortcut(&spoofLeftClick);
    const bool prevCtrl = io.KeyCtrl;
    const bool prevMouseClickedLeft = io.MouseClicked[ImGuiMouseButton_Left];
    const bool prevMouseDownLeft = io.MouseDown[ImGuiMouseButton_Left];
    const float prevMouseDownDurationLeft = io.MouseDownDuration[ImGuiMouseButton_Left];
    if (forceTextInput) { io.KeyCtrl = true; }
    if (spoofLeftClick) {
        io.MouseClicked[ImGuiMouseButton_Left] = true;
        io.MouseDown[ImGuiMouseButton_Left] = true;
        io.MouseDownDuration[ImGuiMouseButton_Left] = 0.0f;
    }

    bool changed = ImGui::SliderScalar(label, ImGuiDataType_S32, v, &v_min, &v_max, format, flags);
    RecordConfigSearchSectionInteractionRect(label);

    if (forceTextInput) { io.KeyCtrl = prevCtrl; }
    if (spoofLeftClick) {
        io.MouseClicked[ImGuiMouseButton_Left] = prevMouseClickedLeft;
        io.MouseDown[ImGuiMouseButton_Left] = prevMouseDownLeft;
        io.MouseDownDuration[ImGuiMouseButton_Left] = prevMouseDownDurationLeft;
    }
    if (ImGui::IsItemHovered()) { ImGui::SetTooltip(trc("tooltip.right_click_edit")); }
    return changed;
}

namespace ImGui {
bool SliderFloatDoubleClickInput(const char* label, float* v, float v_min, float v_max, const char* format, ImGuiSliderFlags flags) {
    return ::SliderFloatDoubleClickInputImpl(label, v, v_min, v_max, format, flags);
}

bool SliderIntDoubleClickInput(const char* label, int* v, int v_min, int v_max, const char* format, ImGuiSliderFlags flags) {
    return ::SliderIntDoubleClickInputImpl(label, v, v_min, v_max, format, flags);
}
}

std::string GetKeyRepeatSliderFormat(int value, int autoValueMs, bool useSystemDefaultLabel) {
    if (value >= 0) {
        return "%d ms";
    }
    if (useSystemDefaultLabel) {
        return trc("label.system_default");
    }
    return std::string(trc("label.auto")) + " (" + std::to_string((std::max)(autoValueMs, 1)) + "ms)";
}

std::string GetKeyRepeatDelaySliderFormat(int value, int autoValueMs, bool useSystemDefaultLabel) {
    if (value >= 0) {
        return "%d ms";
    }

    if (useSystemDefaultLabel) {
        return trc("label.system_default");
    }

    return std::string(trc("label.auto")) + " (" + std::to_string((std::max)(autoValueMs, 1)) + "ms)";
}

void RenderTransitionSettingsHorizontalNoBackground(ModeConfig& mode, const std::string& idSuffix) {
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(10, 5));

    if (ImGui::BeginTable(("TransitionTableNoBg" + idSuffix).c_str(), 1, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();

        ImGui::TableNextRow();

        ImGui::TableSetColumnIndex(0);
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.3f, 0.5f, 0.7f, 0.8f));
        ImGui::Text(trc("transition.viewport_animation"));
        ImGui::PopStyleColor();
        ImGui::Separator();

        ImGui::Text(trc("transition.type"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        const char* gameOptions[] = { trc("transition.cut"), trc("transition.bounce") };
        int gameType = (mode.gameTransition == GameTransitionType::Cut) ? 0 : 1;
        if (ImGui::Combo(("##GameTrans" + idSuffix).c_str(), &gameType, gameOptions, IM_ARRAYSIZE(gameOptions))) {
            mode.gameTransition = (gameType == 0) ? GameTransitionType::Cut : GameTransitionType::Bounce;
            mode.oldMirrorTransitions = false;
            g_configIsDirty = true;
        }

        if (mode.gameTransition == GameTransitionType::Bounce) {
            ImGui::Spacing();
            ImGui::Text(trc("transition.duration"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (Spinner(("##GameDur" + idSuffix).c_str(), &mode.transitionDurationMs, 10, 50, 5000)) {
                mode.oldMirrorTransitions = false;
                g_configIsDirty = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled(trc("transition.ms"));

            ImGui::Spacing();
            ImGui::Text(trc("transition.ease_in"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloatDoubleClickInput(("##EaseIn" + idSuffix).c_str(), &mode.easeInPower, 1.0f, 6.0f, "%.1f")) {
                g_configIsDirty = true;
            }

            ImGui::Text(trc("transition.ease_out"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloatDoubleClickInput(("##EaseOut" + idSuffix).c_str(), &mode.easeOutPower, 1.0f, 6.0f, "%.1f")) {
                g_configIsDirty = true;
            }

            ImGui::Spacing();
            ImGui::Text(trc("transition.bounces"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (Spinner(("##BounceCount" + idSuffix).c_str(), &mode.bounceCount, 1, 0, 10)) {
                mode.oldMirrorTransitions = false;
                g_configIsDirty = true;
            }

            if (mode.bounceCount > 0) {
                ImGui::Text(trc("transition.intensity"));
                ImGui::SetNextItemWidth(-FLT_MIN);
                float displayIntensity = mode.bounceIntensity * 100.0f;
                if (ImGui::SliderFloatDoubleClickInput(("##BounceInt" + idSuffix).c_str(), &displayIntensity, 0.0f, 5.0f, "%.2f")) {
                    mode.bounceIntensity = displayIntensity / 100.0f;
                    g_configIsDirty = true;
                }

                ImGui::Text(trc("transition.bounce_ms"));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (Spinner(("##BounceDur" + idSuffix).c_str(), &mode.bounceDurationMs, 10, 20, 500)) { g_configIsDirty = true; }
            }

            ImGui::Spacing();
            ImGui::Separator();
            if (ImGui::Checkbox((tr("transition.relative_stretching") + "##" + idSuffix).c_str(), &mode.relativeStretching)) {
                mode.mirrorsIgnoreStretching = false;
                g_configIsDirty = true;
            }
            RecordConfigSearchSectionInteractionRect(("modes.relative_stretching." + idSuffix).c_str());
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(trc("transition.tooltip.relative_stretching"));
            }
        }

        ImGui::EndTable();
    }

    ImGui::PopStyleVar();

    ImGui::TextDisabled(trc("transition.note.fullscreen_background"));
}

void RenderTransitionSettingsHorizontal(ModeConfig& mode, const std::string& idSuffix) {
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(10, 5));

    if (ImGui::BeginTable(("TransitionTable" + idSuffix).c_str(), 1, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();

        ImGui::TableNextRow();

        ImGui::TableSetColumnIndex(0);
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.3f, 0.5f, 0.7f, 0.8f));
        ImGui::Text(trc("transition.viewport_animation"));
        ImGui::PopStyleColor();
        ImGui::Separator();

        ImGui::Text(trc("transition.type"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        const char* gameOptions[] = { trc("transition.cut"), trc("transition.bounce") };
        int gameType = (mode.gameTransition == GameTransitionType::Cut) ? 0 : 1;
        if (ImGui::Combo(("##GameTrans" + idSuffix).c_str(), &gameType, gameOptions, IM_ARRAYSIZE(gameOptions))) {
            mode.gameTransition = (gameType == 0) ? GameTransitionType::Cut : GameTransitionType::Bounce;
            mode.oldMirrorTransitions = false;
            g_configIsDirty = true;
        }

        if (mode.gameTransition == GameTransitionType::Bounce) {
            ImGui::Spacing();
            ImGui::Text(trc("transition.duration"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (Spinner(("##GameDur" + idSuffix).c_str(), &mode.transitionDurationMs, 10, 50, 5000)) {
                mode.oldMirrorTransitions = false;
                g_configIsDirty = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled(trc("transition.ms"));

            ImGui::Spacing();
            ImGui::Text(trc("transition.ease_in"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloatDoubleClickInput(("##EaseIn" + idSuffix).c_str(), &mode.easeInPower, 1.0f, 6.0f, "%.1f")) {
                g_configIsDirty = true;
            }

            ImGui::Text(trc("transition.ease_out"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloatDoubleClickInput(("##EaseOut" + idSuffix).c_str(), &mode.easeOutPower, 1.0f, 6.0f, "%.1f")) {
                g_configIsDirty = true;
            }

            ImGui::Spacing();
            ImGui::Text(trc("transition.bounces"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (Spinner(("##BounceCount" + idSuffix).c_str(), &mode.bounceCount, 1, 0, 10)) {
                mode.oldMirrorTransitions = false;
                g_configIsDirty = true;
            }

            if (mode.bounceCount > 0) {
                ImGui::Text(trc("transition.intensity"));
                ImGui::SetNextItemWidth(-FLT_MIN);
                float displayIntensity = mode.bounceIntensity * 100.0f;
                if (ImGui::SliderFloatDoubleClickInput(("##BounceInt" + idSuffix).c_str(), &displayIntensity, 0.0f, 5.0f, "%.2f")) {
                    mode.bounceIntensity = displayIntensity / 100.0f;
                    g_configIsDirty = true;
                }

                ImGui::Text(trc("transition.bounce_ms"));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (Spinner(("##BounceDur" + idSuffix).c_str(), &mode.bounceDurationMs, 10, 20, 500)) { g_configIsDirty = true; }
            }

            ImGui::Spacing();
            ImGui::Separator();
            if (ImGui::Checkbox((tr("transition.relative_stretching") + "##" + idSuffix).c_str(), &mode.relativeStretching)) {
                mode.mirrorsIgnoreStretching = false;
                g_configIsDirty = true;
            }
            RecordConfigSearchSectionInteractionRect(("modes.relative_stretching." + idSuffix).c_str());
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(trc("transition.tooltip.relative_stretching"));
            }

            if (ImGui::Checkbox((tr("transition.skip_x_animation") + "##" + idSuffix).c_str(), &mode.skipAnimateX)) { g_configIsDirty = true; }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(trc("transition.tooltip.skip_x_animation"));
            }

            if (ImGui::Checkbox((tr("transition.skip_y_animation") + "##" + idSuffix).c_str(), &mode.skipAnimateY)) { g_configIsDirty = true; }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(trc("transition.tooltip.skip_y_animation"));
            }
        }

        ImGui::EndTable();
    }

    ImGui::PopStyleVar();

    ImGui::Spacing();
    if (ImGui::Button((tr("transition.preview_transition") + "##" + idSuffix).c_str())) {
        std::lock_guard<std::mutex> pendingLock(g_pendingModeSwitchMutex);
        g_pendingModeSwitch.pending = true;
        g_pendingModeSwitch.isPreview = true;
        g_pendingModeSwitch.previewFromModeId = g_config.defaultMode;
        g_pendingModeSwitch.modeId = mode.id;
        g_pendingModeSwitch.source = "Preview button";
        Log("[GUI] Queued transition preview: " + g_config.defaultMode + " -> " + mode.id);
    }
    ImGui::SameLine();
    HelpMarker(trc("transition.tooltip.preview", g_config.defaultMode));
}

static std::string& ToUpper(std::string& s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::toupper(c); });
    return s;
}

std::string VkToString(KeyCode vk) {
    if (vk == 0) return "[None]";
    if (const char* name = platform::GetKeyNameOverride(vk)) { return name; }

    static std::map<KeyCode, std::string> specialKeys = { { Key::MouseLeft, "MOUSE1" },
                                                        { Key::MouseRight, "MOUSE2" },
                                                        { Key::MouseMiddle, "MOUSE3" },
                                                        { Key::MouseX1, "MOUSE4" },
                                                        { Key::MouseX2, "MOUSE5" },
                                                        { Key::ScrollUp, "SCROLL UP" },
                                                        { Key::ScrollDown, "SCROLL DOWN" },
                                                        { Key::Shift, "SHIFT" },
                                                        { Key::LeftShift, "LSHIFT" },
                                                        { Key::RightShift, "RSHIFT" },
                                                        { Key::Control, "CTRL" },
                                                        { Key::LeftControl, "LCTRL" },
                                                        { Key::RightControl, "RCTRL" },
                                                        { Key::Alt, "ALT" },
                                                        { Key::LeftAlt, "LALT" },
                                                        { Key::RightAlt, "RALT" },
                                                        { Key::LeftSuper, "LWIN" },
                                                        { Key::RightSuper, "RWIN" },
                                                        { Key::F1, "F1" },
                                                        { Key::F2, "F2" },
                                                        { Key::F3, "F3" },
                                                        { Key::F4, "F4" },
                                                        { Key::F5, "F5" },
                                                        { Key::F6, "F6" },
                                                        { Key::F7, "F7" },
                                                        { Key::F8, "F8" },
                                                        { Key::F9, "F9" },
                                                        { Key::F10, "F10" },
                                                        { Key::F11, "F11" },
                                                        { Key::F12, "F12" },
                                                        { Key::F13, "F13" },
                                                        { Key::F14, "F14" },
                                                        { Key::F15, "F15" },
                                                        { Key::F16, "F16" },
                                                        { Key::F17, "F17" },
                                                        { Key::F18, "F18" },
                                                        { Key::F19, "F19" },
                                                        { Key::F20, "F20" },
                                                        { Key::F21, "F21" },
                                                        { Key::F22, "F22" },
                                                        { Key::F23, "F23" },
                                                        { Key::F24, "F24" },
                                                        { Key::Backspace, "BACKSPACE" },
                                                        { Key::Tab, "TAB" },
                                                        { Key::Enter, "ENTER" },
                                                        { Key::CapsLock, "CAPS LOCK" },
                                                        { Key::Escape, "ESC" },
                                                        { Key::Space, "SPACE" },
                                                        { Key::PageUp, "PAGE UP" },
                                                        { Key::PageDown, "PAGE DOWN" },
                                                        { Key::End, "END" },
                                                        { Key::Home, "HOME" },
                                                        { Key::Left, "LEFT" },
                                                        { Key::Up, "UP" },
                                                        { Key::Right, "RIGHT" },
                                                        { Key::Down, "DOWN" },
                                                        { Key::Insert, "INSERT" },
                                                        { Key::Delete, "DELETE" },
                                                        { Key::NumLock, "NUM LOCK" },
                                                        { Key::Pause, "PAUSE" },
                                                        { Key::PrintScreen, "PRINT SCREEN" },
                                                        { Key::Numpad0, "NUM 0" },
                                                        { Key::Numpad1, "NUM 1" },
                                                        { Key::Numpad2, "NUM 2" },
                                                        { Key::Numpad3, "NUM 3" },
                                                        { Key::Numpad4, "NUM 4" },
                                                        { Key::Numpad5, "NUM 5" },
                                                        { Key::Numpad6, "NUM 6" },
                                                        { Key::Numpad7, "NUM 7" },
                                                        { Key::Numpad8, "NUM 8" },
                                                        { Key::Numpad9, "NUM 9" },
                                                        { Key::NumpadMultiply, "NUM *" },
                                                        { Key::NumpadAdd, "NUM +" },
                                                        { Key::NumpadSeparator, "NUM SEP" },
                                                        { Key::NumpadSubtract, "NUM -" },
                                                        { Key::NumpadDecimal, "NUM ." },
                                                        { Key::NumpadDivide, "NUM /" },
                                                        { Key::Semicolon, ";" },
                                                        { Key::Equal, "=" },
                                                        { Key::Comma, "," },
                                                        { Key::Minus, "-" },
                                                        { Key::Period, "." },
                                                        { Key::Slash, "/" },
                                                        { Key::Grave, "`" },
                                                        { Key::LeftBracket, "[" },
                                                        { Key::Backslash, "\\" },
                                                        { Key::RightBracket, "]" },
                                                        { Key::Quote, "'" } };
    if (specialKeys.count(vk)) { return specialKeys.at(vk); }

    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { return std::string(1, (char)vk); }

    const std::string keyName = platform::GetScanCodeName(platform::KeyToScanCode(vk) & 0xFF, true);
    if (!keyName.empty()) { return keyName; }

    std::stringstream ss;
    ss << "0x" << std::hex << std::uppercase << vk;
    return ss.str();
}

KeyCode StringToVk(const std::string& keyStr) {
    std::string cleanKey = keyStr;

    cleanKey.erase(0, cleanKey.find_first_not_of(" \t\r\n"));
    cleanKey.erase(cleanKey.find_last_not_of(" \t\r\n") + 1);

    ToUpper(cleanKey);

    if (cleanKey.empty()) return 0;

    static std::map<std::string, KeyCode> keyMap = {
        {"MOUSE1", Key::MouseLeft}, {"LBUTTON", Key::MouseLeft}, {"LEFTMOUSE", Key::MouseLeft},
        {"MOUSE2", Key::MouseRight}, {"RBUTTON", Key::MouseRight}, {"RIGHTMOUSE", Key::MouseRight},
        {"MOUSE3", Key::MouseMiddle}, {"MBUTTON", Key::MouseMiddle}, {"MIDDLEMOUSE", Key::MouseMiddle},
        {"MOUSE4", Key::MouseX1}, {"XBUTTON1", Key::MouseX1}, {"MOUSE BUTTON 4", Key::MouseX1}, {"MOUSEBUTTON4", Key::MouseX1},
        {"MOUSE5", Key::MouseX2}, {"XBUTTON2", Key::MouseX2}, {"MOUSE BUTTON 5", Key::MouseX2}, {"MOUSEBUTTON5", Key::MouseX2},
        {"SCROLL UP", Key::ScrollUp}, {"SCROLLUP", Key::ScrollUp}, {"WHEEL UP", Key::ScrollUp},
        {"WHEELUP", Key::ScrollUp}, {"MOUSE WHEEL UP", Key::ScrollUp},
        {"MOUSEWHEELUP", Key::ScrollUp}, {"SCROLL DOWN", Key::ScrollDown},
        {"SCROLLDOWN", Key::ScrollDown}, {"WHEEL DOWN", Key::ScrollDown},
        {"WHEELDOWN", Key::ScrollDown}, {"MOUSE WHEEL DOWN", Key::ScrollDown},
        {"MOUSEWHEELDOWN", Key::ScrollDown},

        {"SHIFT", Key::Shift}, {"LSHIFT", Key::LeftShift}, {"RSHIFT", Key::RightShift},
        {"CTRL", Key::Control}, {"CONTROL", Key::Control}, {"LCTRL", Key::LeftControl}, {"RCTRL", Key::RightControl},
        {"LCONTROL", Key::LeftControl}, {"RCONTROL", Key::RightControl},
        {"ALT", Key::Alt}, {"MENU", Key::Alt}, {"LALT", Key::LeftAlt}, {"RALT", Key::RightAlt}, {"LMENU", Key::LeftAlt}, {"RMENU", Key::RightAlt},
        {"WIN", Key::LeftSuper}, {"WINDOWS", Key::LeftSuper}, {"LWIN", Key::LeftSuper}, {"RWIN", Key::RightSuper}, {"WINKEY", Key::LeftSuper}, {"WINDOWSKEY", Key::LeftSuper},

        {"F1", Key::F1}, {"F2", Key::F2}, {"F3", Key::F3}, {"F4", Key::F4}, {"F5", Key::F5}, {"F6", Key::F6},
        {"F7", Key::F7}, {"F8", Key::F8}, {"F9", Key::F9}, {"F10", Key::F10}, {"F11", Key::F11}, {"F12", Key::F12},
        {"F13", Key::F13}, {"F14", Key::F14}, {"F15", Key::F15}, {"F16", Key::F16}, {"F17", Key::F17}, {"F18", Key::F18},
        {"F19", Key::F19}, {"F20", Key::F20}, {"F21", Key::F21}, {"F22", Key::F22}, {"F23", Key::F23}, {"F24", Key::F24},

        {"BACKSPACE", Key::Backspace}, {"BACK", Key::Backspace}, {"BKSP", Key::Backspace},
        {"TAB", Key::Tab}, {"TABULATOR", Key::Tab},
        {"ENTER", Key::Enter}, {"RETURN", Key::Enter}, {"CR", Key::Enter},
        {"CAPS LOCK", Key::CapsLock}, {"CAPSLOCK", Key::CapsLock}, {"CAPS", Key::CapsLock}, {"CAPITAL", Key::CapsLock},
        {"ESCAPE", Key::Escape}, {"ESC", Key::Escape},
        {"SPACE", Key::Space}, {"SPACEBAR", Key::Space}, {"SPC", Key::Space},

        {"PAGE UP", Key::PageUp}, {"PAGEUP", Key::PageUp}, {"PGUP", Key::PageUp}, {"PRIOR", Key::PageUp},
        {"PAGE DOWN", Key::PageDown}, {"PAGEDOWN", Key::PageDown}, {"PGDN", Key::PageDown}, {"NEXT", Key::PageDown},
        {"END", Key::End}, {"HOME", Key::Home},
        {"LEFT", Key::Left}, {"RIGHT", Key::Right}, {"UP", Key::Up}, {"DOWN", Key::Down},
        {"ARROW LEFT", Key::Left}, {"ARROWLEFT", Key::Left}, {"LEFT ARROW", Key::Left}, {"LEFTARROW", Key::Left},
        {"ARROW RIGHT", Key::Right}, {"ARROWRIGHT", Key::Right}, {"RIGHT ARROW", Key::Right}, {"RIGHTARROW", Key::Right},
        {"ARROW UP", Key::Up}, {"ARROWUP", Key::Up}, {"UP ARROW", Key::Up}, {"UPARROW", Key::Up},
        {"ARROW DOWN", Key::Down}, {"ARROWDOWN", Key::Down}, {"DOWN ARROW", Key::Down}, {"DOWNARROW", Key::Down},
        {"INSERT", Key::Insert}, {"INS", Key::Insert},
        {"DELETE", Key::Delete}, {"DEL", Key::Delete},

        {"NUMPAD 0", Key::Numpad0}, {"NUMPAD0", Key::Numpad0}, {"NUM 0", Key::Numpad0}, {"NUM0", Key::Numpad0},
        {"NUMPAD 1", Key::Numpad1}, {"NUMPAD1", Key::Numpad1}, {"NUM 1", Key::Numpad1}, {"NUM1", Key::Numpad1},
        {"NUMPAD 2", Key::Numpad2}, {"NUMPAD2", Key::Numpad2}, {"NUM 2", Key::Numpad2}, {"NUM2", Key::Numpad2},
        {"NUMPAD 3", Key::Numpad3}, {"NUMPAD3", Key::Numpad3}, {"NUM 3", Key::Numpad3}, {"NUM3", Key::Numpad3},
        {"NUMPAD 4", Key::Numpad4}, {"NUMPAD4", Key::Numpad4}, {"NUM 4", Key::Numpad4}, {"NUM4", Key::Numpad4},
        {"NUMPAD 5", Key::Numpad5}, {"NUMPAD5", Key::Numpad5}, {"NUM 5", Key::Numpad5}, {"NUM5", Key::Numpad5},
        {"NUMPAD 6", Key::Numpad6}, {"NUMPAD6", Key::Numpad6}, {"NUM 6", Key::Numpad6}, {"NUM6", Key::Numpad6},
        {"NUMPAD 7", Key::Numpad7}, {"NUMPAD7", Key::Numpad7}, {"NUM 7", Key::Numpad7}, {"NUM7", Key::Numpad7},
        {"NUMPAD 8", Key::Numpad8}, {"NUMPAD8", Key::Numpad8}, {"NUM 8", Key::Numpad8}, {"NUM8", Key::Numpad8},
        {"NUMPAD 9", Key::Numpad9}, {"NUMPAD9", Key::Numpad9}, {"NUM 9", Key::Numpad9}, {"NUM9", Key::Numpad9},
        {"NUMPAD *", Key::NumpadMultiply}, {"NUMPAD*", Key::NumpadMultiply}, {"NUM *", Key::NumpadMultiply}, {"NUM*", Key::NumpadMultiply},
        {"NUMPAD +", Key::NumpadAdd}, {"NUMPAD+", Key::NumpadAdd}, {"NUM +", Key::NumpadAdd}, {"NUM+", Key::NumpadAdd},
        {"NUMPAD -", Key::NumpadSubtract}, {"NUMPAD-", Key::NumpadSubtract}, {"NUM -", Key::NumpadSubtract}, {"NUM-", Key::NumpadSubtract},
        {"NUMPAD .", Key::NumpadDecimal}, {"NUMPAD.", Key::NumpadDecimal}, {"NUM .", Key::NumpadDecimal}, {"NUM.", Key::NumpadDecimal},
        {"NUMPAD /", Key::NumpadDivide}, {"NUMPAD/", Key::NumpadDivide}, {"NUM /", Key::NumpadDivide}, {"NUM/", Key::NumpadDivide},
        {"NUMPAD SEP", Key::NumpadSeparator}, {"NUMPADSEP", Key::NumpadSeparator}, {"NUM SEP", Key::NumpadSeparator}, {"NUMSEP", Key::NumpadSeparator},

        {";", Key::Semicolon}, {"SEMICOLON", Key::Semicolon},
        {"=", Key::Equal}, {"EQUALS", Key::Equal}, {"PLUS", Key::Equal},
        {",", Key::Comma}, {"COMMA", Key::Comma},
        {"-", Key::Minus}, {"MINUS", Key::Minus}, {"DASH", Key::Minus}, {"HYPHEN", Key::Minus},
        {".", Key::Period}, {"PERIOD", Key::Period}, {"DOT", Key::Period},
        {"/", Key::Slash}, {"SLASH", Key::Slash}, {"FORWARDSLASH", Key::Slash},
        {"`", Key::Grave}, {"GRAVE", Key::Grave}, {"BACKTICK", Key::Grave}, {"TILDE", Key::Grave},
        {"[", Key::LeftBracket}, {"LEFTBRACKET", Key::LeftBracket}, {"OPENBRACKET", Key::LeftBracket},
        {"\\", Key::Backslash}, {"BACKSLASH", Key::Backslash},
        {"]", Key::RightBracket}, {"RIGHTBRACKET", Key::RightBracket}, {"CLOSEBRACKET", Key::RightBracket},
        {"'", Key::Quote}, {"QUOTE", Key::Quote}, {"APOSTROPHE", Key::Quote}, {"SINGLEQUOTE", Key::Quote},

        {"SCROLL LOCK", Key::ScrollLock}, {"SCROLLLOCK", Key::ScrollLock}, {"SCROLL", Key::ScrollLock},
        {"NUM LOCK", Key::NumLock}, {"NUMLOCK", Key::NumLock},

        {"PRINT SCREEN", Key::PrintScreen}, {"PRINTSCREEN", Key::PrintScreen}, {"PRTSC", Key::PrintScreen}, {"SNAPSHOT", Key::PrintScreen},
        {"PAUSE", Key::Pause}, {"BREAK", Key::Pause}, {"PAUSE BREAK", Key::Pause}, {"PAUSEBREAK", Key::Pause},
        {"APPS", Key::ContextMenu}, {"APPLICATION", Key::ContextMenu}, {"CONTEXT", Key::ContextMenu}, {"CONTEXTMENU", Key::ContextMenu}
    };

    if (keyMap.count(cleanKey)) { return keyMap[cleanKey]; }

    if (cleanKey.length() == 1) {
        char c = cleanKey[0];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) { return (KeyCode)c; }
        return platform::CharacterToKey(c);
    }

    if (cleanKey.rfind("0X", 0) == 0 && cleanKey.length() > 2) {
        try {
            return std::stoul(cleanKey.substr(2), nullptr, 16);
        } catch (...) { return 0; }
    }

    if (std::all_of(cleanKey.begin(), cleanKey.end(), ::isdigit)) {
        try {
            KeyCode val = std::stoul(cleanKey);
            return (val > 0 && val < 256) ? val : 0;
        } catch (...) { return 0; }
    }

    return 0;
}

std::vector<KeyCode> ParseHotkeyString(const std::string& hotkeyStr) {
    std::vector<KeyCode> keys;

    if (hotkeyStr.empty()) return keys;

    std::string cleanStr = hotkeyStr;

    cleanStr.erase(0, cleanStr.find_first_not_of(" \t\r\n"));
    cleanStr.erase(cleanStr.find_last_not_of(" \t\r\n") + 1);

    if (cleanStr.empty()) return keys;

    std::vector<char> separators = { '+', '-', '_', ',', '|', '&' };
    char usedSeparator = '\0';

    for (char sep : separators) {
        if (cleanStr.find(sep) != std::string::npos) {
            usedSeparator = sep;
            if (sep == '+') break;
        }
    }

    std::vector<std::string> keyParts;
    if (usedSeparator != '\0') {
        std::stringstream ss(cleanStr);
        std::string keyPart;
        while (std::getline(ss, keyPart, usedSeparator)) { keyParts.push_back(keyPart); }
    } else {
        if (cleanStr.find(' ') != std::string::npos) {
            std::stringstream ss(cleanStr);
            std::string word;
            std::string current_key;

            while (ss >> word) {
                if (!current_key.empty()) {
                    KeyCode testVk = StringToVk(current_key);
                    if (testVk != 0) {
                        keyParts.push_back(current_key);
                        current_key = word;
                    } else {
                        current_key += " " + word;
                    }
                } else {
                    current_key = word;
                }
            }

            if (!current_key.empty()) { keyParts.push_back(current_key); }
        } else {
            keyParts.push_back(cleanStr);
        }
    }

    for (const std::string& keyPart : keyParts) {
        KeyCode vk = StringToVk(keyPart);
        if (vk != 0) { keys.push_back(vk); }
    }

    return keys;
}

ImGuiKey VkToImGuiKey(int vk) {
    switch (vk) {
    case Key::Tab:
        return ImGuiKey_Tab;
    case Key::Left:
        return ImGuiKey_LeftArrow;
    case Key::Right:
        return ImGuiKey_RightArrow;
    case Key::Up:
        return ImGuiKey_UpArrow;
    case Key::Down:
        return ImGuiKey_DownArrow;
    case Key::PageUp:
        return ImGuiKey_PageUp;
    case Key::PageDown:
        return ImGuiKey_PageDown;
    case Key::Home:
        return ImGuiKey_Home;
    case Key::End:
        return ImGuiKey_End;
    case Key::Insert:
        return ImGuiKey_Insert;
    case Key::Delete:
        return ImGuiKey_Delete;
    case Key::Backspace:
        return ImGuiKey_Backspace;
    case Key::Space:
        return ImGuiKey_Space;
    case Key::Enter:
        return ImGuiKey_Enter;
    case Key::Escape:
        return ImGuiKey_Escape;
    case Key::Quote:
        return ImGuiKey_Apostrophe;
    case Key::Comma:
        return ImGuiKey_Comma;
    case Key::Minus:
        return ImGuiKey_Minus;
    case Key::Period:
        return ImGuiKey_Period;
    case Key::Slash:
        return ImGuiKey_Slash;
    case Key::Semicolon:
        return ImGuiKey_Semicolon;
    case Key::Equal:
        return ImGuiKey_Equal;
    case Key::LeftBracket:
        return ImGuiKey_LeftBracket;
    case Key::Backslash:
        return ImGuiKey_Backslash;
    case Key::RightBracket:
        return ImGuiKey_RightBracket;
    case Key::Grave:
        return ImGuiKey_GraveAccent;
    case Key::CapsLock:
        return ImGuiKey_CapsLock;
    case Key::ScrollLock:
        return ImGuiKey_ScrollLock;
    case Key::NumLock:
        return ImGuiKey_NumLock;
    case Key::PrintScreen:
        return ImGuiKey_PrintScreen;
    case Key::Pause:
        return ImGuiKey_Pause;
    case Key::Numpad0:
        return ImGuiKey_Keypad0;
    case Key::Numpad1:
        return ImGuiKey_Keypad1;
    case Key::Numpad2:
        return ImGuiKey_Keypad2;
    case Key::Numpad3:
        return ImGuiKey_Keypad3;
    case Key::Numpad4:
        return ImGuiKey_Keypad4;
    case Key::Numpad5:
        return ImGuiKey_Keypad5;
    case Key::Numpad6:
        return ImGuiKey_Keypad6;
    case Key::Numpad7:
        return ImGuiKey_Keypad7;
    case Key::Numpad8:
        return ImGuiKey_Keypad8;
    case Key::Numpad9:
        return ImGuiKey_Keypad9;
    case Key::NumpadDecimal:
        return ImGuiKey_KeypadDecimal;
    case Key::NumpadDivide:
        return ImGuiKey_KeypadDivide;
    case Key::NumpadMultiply:
        return ImGuiKey_KeypadMultiply;
    case Key::NumpadSubtract:
        return ImGuiKey_KeypadSubtract;
    case Key::NumpadAdd:
        return ImGuiKey_KeypadAdd;
    case Key::LeftShift:
        return ImGuiKey_LeftShift;
    case Key::LeftControl:
        return ImGuiKey_LeftCtrl;
    case Key::LeftAlt:
        return ImGuiKey_LeftAlt;
    case Key::LeftSuper:
        return ImGuiKey_LeftSuper;
    case Key::RightShift:
        return ImGuiKey_RightShift;
    case Key::RightControl:
        return ImGuiKey_RightCtrl;
    case Key::RightAlt:
        return ImGuiKey_RightAlt;
    case Key::RightSuper:
        return ImGuiKey_RightSuper;
    case Key::ContextMenu:
        return ImGuiKey_Menu;
    case Key::F1:
        return ImGuiKey_F1;
    case Key::F2:
        return ImGuiKey_F2;
    case Key::F3:
        return ImGuiKey_F3;
    case Key::F4:
        return ImGuiKey_F4;
    case Key::F5:
        return ImGuiKey_F5;
    case Key::F6:
        return ImGuiKey_F6;
    case Key::F7:
        return ImGuiKey_F7;
    case Key::F8:
        return ImGuiKey_F8;
    case Key::F9:
        return ImGuiKey_F9;
    case Key::F10:
        return ImGuiKey_F10;
    case Key::F11:
        return ImGuiKey_F11;
    case Key::F12:
        return ImGuiKey_F12;
    }
    if (vk >= '0' && vk <= '9') return (ImGuiKey)(ImGuiKey_0 + (vk - '0'));
    if (vk >= 'A' && vk <= 'Z') return (ImGuiKey)(ImGuiKey_A + (vk - 'A'));
    return ImGuiKey_None;
}

bool HasDuplicateModeName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.modes.size(); i++) {
        // Mode lookups ignore case.
        if (i != currentIndex && EqualsIgnoreCase(g_config.modes[i].id, name)) { return true; }
    }
    return false;
}

bool HasDuplicateMirrorName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.mirrors.size(); i++) {
        if (i != currentIndex && g_config.mirrors[i].name == name) { return true; }
    }
    return false;
}

bool HasDuplicateMirrorGroupName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.mirrorGroups.size(); i++) {
        if (i != currentIndex && g_config.mirrorGroups[i].name == name) { return true; }
    }
    return false;
}

bool HasDuplicateImageName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.images.size(); i++) {
        if (i != currentIndex && g_config.images[i].name == name) { return true; }
    }
    return false;
}

bool HasDuplicateWindowOverlayName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.windowOverlays.size(); i++) {
        if (i != currentIndex && g_config.windowOverlays[i].name == name) { return true; }
    }
    return false;
}

bool HasDuplicateBrowserOverlayName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.browserOverlays.size(); i++) {
        if (i != currentIndex && g_config.browserOverlays[i].name == name) { return true; }
    }
    return false;
}

bool HasDuplicateEyeZoomOverlayName(const std::string& name, size_t currentIndex) {
    for (size_t i = 0; i < g_config.eyezoom.overlays.size(); i++) {
        if (i != currentIndex && g_config.eyezoom.overlays[i].name == name) { return true; }
    }
    return false;
}

std::string MakeUniqueItemName(const std::string& prefix, size_t itemCount, bool (*isDuplicate)(const std::string&, size_t)) {
    size_t number = itemCount + 1;
    std::string name = prefix + " " + std::to_string(number);
    while (isDuplicate(name, itemCount)) { name = prefix + " " + std::to_string(++number); }
    return name;
}

// In the spinners, a repeat count above 0 on release means the hold has already changed the value.
bool Spinner(const char* id_label, int* v, int step, int min_val, int max_val, float inputWidth, float margin) {
    ImGui::PushID(id_label);
    bool value_changed = false;
    float button_size = ImGui::GetFrameHeight();

    ImGuiStorage* storage = ImGui::GetStateStorage();
    ImGuiID minus_id = ImGui::GetID("-btn");
    ImGuiID plus_id = ImGui::GetID("+btn");

    if (ImGui::Button("-", { button_size, button_size }) && storage->GetInt(ImGui::GetID("-cnt"), 0) == 0) {
        *v -= step;
        value_changed = true;
    }
    if (ImGui::IsItemActive()) {
        float hold_time = storage->GetFloat(minus_id, 0.0f);
        hold_time += ImGui::GetIO().DeltaTime;
        storage->SetFloat(minus_id, hold_time);

        if (hold_time > spinnerHoldDelay) {
            int repeat_count = (int)((hold_time - spinnerHoldDelay) / spinnerHoldInterval);
            int last_repeat_count = storage->GetInt(ImGui::GetID("-cnt"), 0);
            if (repeat_count > last_repeat_count) {
                *v -= step;
                value_changed = true;
                storage->SetInt(ImGui::GetID("-cnt"), repeat_count);
            }
        }
    } else {
        storage->SetFloat(minus_id, 0.0f);
        storage->SetInt(ImGui::GetID("-cnt"), 0);
    }

    ImGui::SameLine(0, margin);
    ImGui::SetNextItemWidth(inputWidth);
    if (ImGui::InputInt("##value", v, 0, 0)) { value_changed = true; }
    ImGui::SameLine(0, margin);

    if (ImGui::Button("+", { button_size, button_size }) && storage->GetInt(ImGui::GetID("+cnt"), 0) == 0) {
        *v += step;
        value_changed = true;
    }
    RecordConfigSearchSectionInteractionRect(id_label);
    if (ImGui::IsItemActive()) {
        float hold_time = storage->GetFloat(plus_id, 0.0f);
        hold_time += ImGui::GetIO().DeltaTime;
        storage->SetFloat(plus_id, hold_time);

        if (hold_time > spinnerHoldDelay) {
            int repeat_count = (int)((hold_time - spinnerHoldDelay) / spinnerHoldInterval);
            int last_repeat_count = storage->GetInt(ImGui::GetID("+cnt"), 0);
            if (repeat_count > last_repeat_count) {
                *v += step;
                value_changed = true;
                storage->SetInt(ImGui::GetID("+cnt"), repeat_count);
            }
        }
    } else {
        storage->SetFloat(plus_id, 0.0f);
        storage->SetInt(ImGui::GetID("+cnt"), 0);
    }

    int clamped_v = *v;
    if (clamped_v < min_val) clamped_v = min_val;
    if (clamped_v > max_val) clamped_v = max_val;
    if (*v != clamped_v) {
        *v = clamped_v;
        value_changed = true;
    }

    ImGui::PopID();
    return value_changed;
}

bool SpinnerDeferredTextInput(const char* id_label, int* v, int step, int min_val, int max_val, float inputWidth, float margin) {
    ImGui::PushID(id_label);
    bool value_changed = false;
    float button_size = ImGui::GetFrameHeight();

    ImGuiStorage* storage = ImGui::GetStateStorage();
    ImGuiID minus_id = ImGui::GetID("-btn");
    ImGuiID plus_id = ImGui::GetID("+btn");
    ImGuiID pending_id = ImGui::GetID("pending_value");
    ImGuiID editing_id = ImGui::GetID("pending_editing");

    const auto clamp_value = [&](int value) {
        if (value < min_val) value = min_val;
        if (value > max_val) value = max_val;
        return value;
    };

    auto sync_pending_from_committed = [&]() {
        storage->SetInt(pending_id, *v);
        storage->SetInt(editing_id, 0);
    };

    if (storage->GetInt(editing_id, 0) == 0) { storage->SetInt(pending_id, *v); }

    if (ImGui::Button("-", { button_size, button_size }) && storage->GetInt(ImGui::GetID("-cnt"), 0) == 0) {
        *v = clamp_value(*v - step);
        value_changed = true;
        sync_pending_from_committed();
    }
    if (ImGui::IsItemActive()) {
        float hold_time = storage->GetFloat(minus_id, 0.0f);
        hold_time += ImGui::GetIO().DeltaTime;
        storage->SetFloat(minus_id, hold_time);

        if (hold_time > spinnerHoldDelay) {
            int repeat_count = (int)((hold_time - spinnerHoldDelay) / spinnerHoldInterval);
            int last_repeat_count = storage->GetInt(ImGui::GetID("-cnt"), 0);
            if (repeat_count > last_repeat_count) {
                *v = clamp_value(*v - step);
                value_changed = true;
                sync_pending_from_committed();
                storage->SetInt(ImGui::GetID("-cnt"), repeat_count);
            }
        }
    } else {
        storage->SetFloat(minus_id, 0.0f);
        storage->SetInt(ImGui::GetID("-cnt"), 0);
    }

    ImGui::SameLine(0, margin);
    ImGui::SetNextItemWidth(inputWidth);
    int pending_value = storage->GetInt(pending_id, *v);
    ImGui::InputInt("##value", &pending_value, 0, 0);
    const bool input_active = ImGui::IsItemActive();
    const bool input_committed = ImGui::IsItemDeactivatedAfterEdit();

    if (input_committed) {
        pending_value = clamp_value(pending_value);
        if (*v != pending_value) {
            *v = pending_value;
            value_changed = true;
        }
        sync_pending_from_committed();
    } else if (input_active) {
        storage->SetInt(pending_id, pending_value);
        storage->SetInt(editing_id, 1);
    } else {
        sync_pending_from_committed();
    }

    ImGui::SameLine(0, margin);

    if (ImGui::Button("+", { button_size, button_size }) && storage->GetInt(ImGui::GetID("+cnt"), 0) == 0) {
        *v = clamp_value(*v + step);
        value_changed = true;
        sync_pending_from_committed();
    }
    if (ImGui::IsItemActive()) {
        float hold_time = storage->GetFloat(plus_id, 0.0f);
        hold_time += ImGui::GetIO().DeltaTime;
        storage->SetFloat(plus_id, hold_time);

        if (hold_time > spinnerHoldDelay) {
            int repeat_count = (int)((hold_time - spinnerHoldDelay) / spinnerHoldInterval);
            int last_repeat_count = storage->GetInt(ImGui::GetID("+cnt"), 0);
            if (repeat_count > last_repeat_count) {
                *v = clamp_value(*v + step);
                value_changed = true;
                sync_pending_from_committed();
                storage->SetInt(ImGui::GetID("+cnt"), repeat_count);
            }
        }
    } else {
        storage->SetFloat(plus_id, 0.0f);
        storage->SetInt(ImGui::GetID("+cnt"), 0);
    }

    ImGui::PopID();
    return value_changed;
}

bool SpinnerFloat(const char* id_label, float* v, float step, float min_val, float max_val, const char* format) {
    ImGui::PushID(id_label);
    bool value_changed = false;
    float button_size = ImGui::GetFrameHeight();

    ImGuiStorage* storage = ImGui::GetStateStorage();
    ImGuiID minus_id = ImGui::GetID("-btn");
    ImGuiID plus_id = ImGui::GetID("+btn");

    if (ImGui::Button("-", { button_size, button_size }) && storage->GetInt(ImGui::GetID("-cnt"), 0) == 0) {
        *v -= step;
        value_changed = true;
    }
    if (ImGui::IsItemActive()) {
        float hold_time = storage->GetFloat(minus_id, 0.0f);
        hold_time += ImGui::GetIO().DeltaTime;
        storage->SetFloat(minus_id, hold_time);

        if (hold_time > spinnerHoldDelay) {
            int repeat_count = (int)((hold_time - spinnerHoldDelay) / spinnerHoldInterval);
            int last_repeat_count = storage->GetInt(ImGui::GetID("-cnt"), 0);
            if (repeat_count > last_repeat_count) {
                *v -= step;
                value_changed = true;
                storage->SetInt(ImGui::GetID("-cnt"), repeat_count);
            }
        }
    } else {
        storage->SetFloat(minus_id, 0.0f);
        storage->SetInt(ImGui::GetID("-cnt"), 0);
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    if (ImGui::InputFloat("##value", v, 0.0f, 0.0f, format)) { value_changed = true; }
    ImGui::SameLine();

    if (ImGui::Button("+", { button_size, button_size }) && storage->GetInt(ImGui::GetID("+cnt"), 0) == 0) {
        *v += step;
        value_changed = true;
    }
    RecordConfigSearchSectionInteractionRect(id_label);
    if (ImGui::IsItemActive()) {
        float hold_time = storage->GetFloat(plus_id, 0.0f);
        hold_time += ImGui::GetIO().DeltaTime;
        storage->SetFloat(plus_id, hold_time);

        if (hold_time > spinnerHoldDelay) {
            int repeat_count = (int)((hold_time - spinnerHoldDelay) / spinnerHoldInterval);
            int last_repeat_count = storage->GetInt(ImGui::GetID("+cnt"), 0);
            if (repeat_count > last_repeat_count) {
                *v += step;
                value_changed = true;
                storage->SetInt(ImGui::GetID("+cnt"), repeat_count);
            }
        }
    } else {
        storage->SetFloat(plus_id, 0.0f);
        storage->SetInt(ImGui::GetID("+cnt"), 0);
    }

    float clamped_v = *v;
    if (clamped_v < min_val) clamped_v = min_val;
    if (clamped_v > max_val) clamped_v = max_val;
    if (*v != clamped_v) {
        *v = clamped_v;
        value_changed = true;
    }

    ImGui::PopID();
    return value_changed;
}