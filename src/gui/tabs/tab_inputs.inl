if (BeginSelectableSettingsTopTabItem(trc("tabs.inputs"))) {
    g_currentlyEditingMirror = "";

    if (ImGui::BeginTabBar("InputsSubTabs")) {
        if (ShouldRenderConfigInputsSubTab(ConfigInputsSubTabId::Mouse)) {
            if (BeginSelectableSettingsInputsSubTabItem(trc("inputs.mouse"))) {
                SliderCtrlClickTip();

                const bool showAllMouseSections = MatchesConfigInputsSubTabCategorySearch(ConfigInputsSubTabId::Mouse, s_configGuiSearchState.query);
                const bool showMouseSettingsSection = ShouldRenderConfigSearchSection(showAllMouseSections, {
                    trc("inputs.mouse_settings"),
                    trc("label.mouse_sensitivity"),
                    SearchTerm(ShowPointerSpeed(), trc("label.windows_mouse_speed")),
                    SearchTerm(platform::GetUiFeatures().trackingSpeed, trc("label.tracking_speed")),
                    SearchTerm(ShowCursorEscape(), trc("label.let_cursor_escape_window")),
                    trc("label.confine_cursor"),
                    "mouse settings",
                    "mouse sensitivity",
                    "confine cursor"
                });
                const bool showCursorConfigurationSection = ShouldRenderConfigSearchSection(showAllMouseSections, {
                    trc("inputs.cursor_configuration"),
                    trc("inputs.enable_custom_cursors"),
                    trc("button.open_cursor_folder"),
                    trc("inputs.cursor"),
                    trc("inputs.cursor_size"),
                    "cursor",
                    "custom cursor",
                    "crosshair"
                });
                const bool showCursorTrailSection = ShouldRenderConfigSearchSection(showAllMouseSections, {
                    trc("cursor_trail.section_title"),
                    trc("cursor_trail.enabled"),
                    SearchTerm(ShowSeparateCapture(g_config.cursorTrail.onlyOnMyScreen), trc("cursor_trail.only_on_my_screen")),
                    SearchTerm(ShowSeparateCapture(g_config.cursorTrail.onlyOnObs), trc("cursor_trail.only_on_obs")),
                    trc("cursor_trail.lifetime_ms"),
                    trc("cursor_trail.stamp_spacing"),
                    trc("cursor_trail.color"),
                    trc("cursor_trail.opacity"),
                    trc("cursor_trail.blend_mode"),
                    trc("cursor_trail.sprite_path"),
                    trc("cursor_trail.use_gradient"),
                    "cursor trail",
                    "trail",
                    "mouse trail",
                    "gradient"
                });

                if (showMouseSettingsSection) {
                    ImGui::SeparatorText(trc("inputs.mouse_settings"));
                    RecordConfigSearchSectionInteractionRect("config.section.inputs.mouse.mouse_settings");

                    RawInputSensitivityNote();
                    ImGui::Text(trc("label.mouse_sensitivity"));
                    ImGui::SetNextItemWidth(600);
                    if (ImGui::SliderFloat("##mouseSensitivity", &g_config.mouseSensitivity, 0.001f, 10.0f, "%.3fx")) { g_configIsDirty = true; }
                    ImGui::SameLine();
                    HelpMarker(trc("tooltip.mouse_sensitivity"));

                    if (ShowPointerSpeed()) {
                        ImGui::Text(trc("label.windows_mouse_speed"));
                        ImGui::SetNextItemWidth(600);
                        int windowsSpeedValue = g_config.windowsMouseSpeed;
                        if (ImGui::SliderInt("##windowsMouseSpeed", &windowsSpeedValue, 0, 20, windowsSpeedValue == 0 ? trc("label.disabled") : "%d")) {
                            g_config.windowsMouseSpeed = windowsSpeedValue;
                            g_configIsDirty = true;
                        }
                        ImGui::SameLine();
                        HelpMarker(trc("tooltip.windows_mouse_speed"));
                    }
                    if (platform::GetUiFeatures().trackingSpeed) {
                        ImGui::Text(trc("label.tracking_speed"));
                        ImGui::SetNextItemWidth(600);
                        if (ImGui::SliderInt("##trackingSpeed", &g_config.trackingSpeed, 0, 10, g_config.trackingSpeed == 0 ? trc("label.disabled") : "%d",
                                             ImGuiSliderFlags_AlwaysClamp)) {
                            g_configIsDirty = true;
                        }
                        ImGui::SameLine();
                        HelpMarker(trc("tooltip.tracking_speed"));
                    }

                    if (g_gameVersion < GameVersion(1, 13, 0) && ShowCursorEscape()) {
                        if (ImGui::Checkbox(trc("label.let_cursor_escape_window"), &g_config.allowCursorEscape)) { g_configIsDirty = true; }
                        ImGui::SameLine();
                        HelpMarker(trc("tooltip.let_cursor_escape_window"));
                    }

                    if (ImGui::Checkbox(trc("label.confine_cursor"), &g_config.confineCursor)) {
                        g_configIsDirty = true;
                        if (g_config.confineCursor) {
                            platform::ApplyCursorConfinement();
                        } else {
                            platform::ReleaseCursorConfinement();
                        }
                    }
                    ImGui::SameLine();
                    HelpMarker(trc("tooltip.confine_cursor"));
                }
 
                if (showCursorConfigurationSection) {
                    ImGui::Spacing();
                    ImGui::SeparatorText(trc("inputs.cursor_configuration"));
                    RecordConfigSearchSectionInteractionRect("config.section.inputs.mouse.cursor_configuration");

                    if (ImGui::Checkbox(trc("inputs.enable_custom_cursors"), &g_config.cursors.enabled)) {
                        g_configIsDirty = true;
                        g_cursorsNeedReload = true;
                    }
                    ImGui::SameLine();
                    HelpMarker(trc("tooltip.cursor_change"));

                    if (ImGui::Button(trc("button.open_cursor_folder"))) {
                        if (g_toolscreenPath.empty()) {
                            Log("ERROR: Unable to open custom cursor folder because toolscreen path is empty.");
                        } else {
                            std::wstring cursorsPath = platform::JoinPath(g_toolscreenPath, L"cursors");
                            std::error_code ec;
                            if (!std::filesystem::exists(cursorsPath, ec)) { std::filesystem::create_directories(cursorsPath, ec); }

                            if (!platform::OpenFolder(cursorsPath)) { Log("ERROR: Failed to open custom cursor folder."); }
                        }
                    }
                    ImGui::SameLine();
                    HelpMarker(trc("tooltip.open_cursor_folder"));

                    ImGui::Spacing();

                    if (g_config.cursors.enabled) {
                        ImGui::Text(trc("inputs.configure_cursors_for_different_game_states"));
                        ImGui::Spacing();

                        struct CursorOption {
                            std::string key;
                            std::string name;
                            std::string description;
                        };

                        static std::vector<CursorOption> availableCursors;
                        static bool cursorListInitialized = false;
                        static auto lastCursorListRefreshTime = std::chrono::steady_clock::now() - std::chrono::seconds(2);

                        auto now = std::chrono::steady_clock::now();
                        if (!cursorListInitialized || now - lastCursorListRefreshTime >= std::chrono::seconds(2)) {
                            CursorTextures::RefreshCursorDefinitions();

                            availableCursors.clear();

                            auto cursorNames = CursorTextures::GetAvailableCursorNames();
                            availableCursors.reserve(cursorNames.size());

                            for (const auto& cursorName : cursorNames) {
                                std::string displayName = cursorName;

                                if (!displayName.empty()) {
                                    displayName[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(displayName[0])));
                                    for (auto& c : displayName) {
                                        if (c == '_' || c == '-') c = ' ';
                                    }
                                }

                                std::string description;
                                if (cursorName.find("Cross") != std::string::npos) {
                                    description = tr("inputs.crosshair_cursor");
                                } else if (cursorName.find("Arrow") != std::string::npos) {
                                    description = tr("inputs.arrow_pointer_cursor");
                                } else {
                                    description = tr("inputs.custom_cursor");
                                }

                                availableCursors.push_back({ cursorName, displayName, description });
                            }

                            cursorListInitialized = true;
                            lastCursorListRefreshTime = now;
                        }

                        struct CursorConfigUI {
                            const char* name;
                            CursorConfig* config;
                        };

                        CursorConfigUI cursors[] = { { trc("game_state.title"), &g_config.cursors.title },
                                                     { trc("game_state.wall"), &g_config.cursors.wall },
                                                     { trc("game_state.inworld_free"), &g_config.cursors.ingame } };

                        for (int i = 0; i < 3; ++i) {
                            auto& cursorUI = cursors[i];
                            auto& cursorConfig = *cursorUI.config;
                            ImGui::PushID(i);

                            ImGui::SeparatorText(cursorUI.name);

                            const char* currentCursorName = cursorConfig.cursorName.c_str();
                            std::string currentDescription = "";
                            for (const auto& option : availableCursors) {
                                if (cursorConfig.cursorName == option.key) {
                                    currentCursorName = option.name.c_str();
                                    currentDescription = option.description;
                                    break;
                                }
                            }

                            ImGui::Text(trc("inputs.cursor"));
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.35f);
                            if (ImGui::BeginCombo("##cursor", currentCursorName)) {
                                for (const auto& option : availableCursors) {
                                    ImGui::PushID(option.key.c_str());

                                    bool is_selected = (cursorConfig.cursorName == option.key);

                                    if (ImGui::Selectable(option.name.c_str(), is_selected)) {
                                        cursorConfig.cursorName = option.key;
                                        g_configIsDirty = true;
                                        g_cursorsNeedReload = true;

                                        CursorTextures::PreviewCursor(option.key, cursorConfig.cursorSize);
                                    }

                                    if (ImGui::IsItemHovered()) {
                                        ImGui::BeginTooltip();
                                        ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.6f, 1.0f), "%s", option.name.c_str());
                                        ImGui::Separator();
                                        ImGui::TextUnformatted(option.description.c_str());
                                        ImGui::EndTooltip();
                                    }

                                    if (is_selected) { ImGui::SetItemDefaultFocus(); }

                                    ImGui::PopID();
                                }
                                ImGui::EndCombo();
                            }

                            if (!currentDescription.empty() && ImGui::IsItemHovered()) {
                                ImGui::BeginTooltip();
                                ImGui::TextUnformatted(currentDescription.c_str());
                                ImGui::EndTooltip();
                            }

                            ImGui::SameLine();
                            ImGui::Spacing();
                            ImGui::SameLine();
                            ImGui::Text(trc("inputs.cursor_size"));
                            ImGui::SameLine();

                            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.8f);
                            int sliderValue = cursorConfig.cursorSize;
                            if (ImGui::SliderInt("##cursorSize", &sliderValue, ConfigDefaults::CURSOR_MIN_SIZE,
                                                 ConfigDefaults::CURSOR_MAX_SIZE, "%d px", ImGuiSliderFlags_AlwaysClamp)) {
                                int newSize = sliderValue;
                                if (newSize != cursorConfig.cursorSize) {
                                    cursorConfig.cursorSize = newSize;
                                    g_configIsDirty = true;

                                    CursorTextures::PreviewCursor(cursorConfig.cursorName, newSize);
                                }
                            }

                            ImGui::PopID();
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        if (ImGui::Button((tr("button.reset_defaults") + "##cursors").c_str())) { ImGui::OpenPopup(trc("inputs.reset_cursors_to_defaults")); }

                        if (ImGui::BeginPopupModal(trc("inputs.reset_cursors_to_defaults"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
                            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.0f, 1.0f), trc("label.warning"));
                            ImGui::Text(trc("inputs.reset_cursors_to_defaults_tip"));
                            ImGui::Text(trc("label.action_cannot_be_undone"));
                            ImGui::Separator();
                            if (ImGui::Button(trc("button.confirm_reset"), ImVec2(120, 0))) {
                                g_config.cursors = GetDefaultCursors();
                                g_configIsDirty = true;
                                g_cursorsNeedReload = true;
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::SetItemDefaultFocus();
                            ImGui::SameLine();
                            if (ImGui::Button(trc("label.cancel"), ImVec2(120, 0))) { ImGui::CloseCurrentPopup(); }
                            ImGui::EndPopup();
                        }
                    }
                }

                if (showCursorTrailSection) {
                    ImGui::Spacing();
                    ImGui::SeparatorText(trc("cursor_trail.section_title"));
                    RecordConfigSearchSectionInteractionRect("config.section.inputs.mouse.cursor_trail");

                    auto& trail = g_config.cursorTrail;

                    if (ImGui::Checkbox(trc("cursor_trail.enabled"), &trail.enabled)) { g_configIsDirty = true; }
                    ImGui::SameLine();
                    HelpMarker(trc("cursor_trail.tooltip.enabled"));

                    if (trail.enabled) {
                        if (ShowSeparateCapture(trail.onlyOnMyScreen)) {
                            if (ImGui::Checkbox(trc("cursor_trail.only_on_my_screen"), &trail.onlyOnMyScreen)) {
                                if (trail.onlyOnMyScreen) trail.onlyOnObs = false;
                                g_configIsDirty = true;
                            }
                            ImGui::SameLine();
                            HelpMarker(trc("cursor_trail.tooltip.only_on_my_screen"));
                        }

                        if (ShowSeparateCapture(trail.onlyOnObs)) {
                            if (ImGui::Checkbox(trc("cursor_trail.only_on_obs"), &trail.onlyOnObs)) {
                                if (trail.onlyOnObs) trail.onlyOnMyScreen = false;
                                g_configIsDirty = true;
                            }
                            ImGui::SameLine();
                            HelpMarker(trc("cursor_trail.tooltip.only_on_obs"));
                        }

                    
                        const float sliderW = 300.0f;

                        ImGui::Text(trc("cursor_trail.lifetime_ms"));
                        ImGui::SetNextItemWidth(sliderW);
                        if (ImGui::SliderInt("##cursor_trail_lifetime", &trail.lifetimeMs, 50, 500, "%d ms",
                                             ImGuiSliderFlags_AlwaysClamp)) {
                            trail.linearFade = false;
                            g_configIsDirty = true;
                        }

                        ImGui::Text(trc("cursor_trail.opacity"));
                        ImGui::SetNextItemWidth(sliderW);
                        if (ImGui::SliderFloat("##cursor_trail_opacity", &trail.opacity, 0.0f, 1.0f, "%.2f",
                                               ImGuiSliderFlags_AlwaysClamp)) {
                            trail.linearFade = false;
                            g_configIsDirty = true;
                        }

                        ImGui::Text(trc("cursor_trail.blend_mode"));
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(sliderW);
                        const char* blendModes[] = { "Alpha", "Additive" };
                        const char* blendModeLabels[] = { trc("cursor_trail.blend_mode.alpha"),
                                                          trc("cursor_trail.blend_mode.additive") };
                        int blendIdx = 0;
                        for (int i = 0; i < 2; ++i) {
                            if (trail.blendMode == blendModes[i]) { blendIdx = i; break; }
                        }
                        if (ImGui::BeginCombo("##cursor_trail_blend_mode", blendModeLabels[blendIdx])) {
                            for (int i = 0; i < 2; ++i) {
                                const bool selected = (blendIdx == i);
                                if (ImGui::Selectable(blendModeLabels[i], selected)) {
                                    trail.blendMode = blendModes[i];
                                    g_configIsDirty = true;
                                }
                                if (selected) { ImGui::SetItemDefaultFocus(); }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine();
                        HelpMarker(trc("cursor_trail.tooltip.blend_mode"));

                        if (ImGui::Checkbox(trc("cursor_trail.use_velocity_size"), &trail.useVelocitySize)) { g_configIsDirty = true; }
                        ImGui::SameLine();
                        HelpMarker(trc("cursor_trail.tooltip.use_velocity_size"));

                        if (trail.useVelocitySize) {
                            ImGui::Text(trc("cursor_trail.velocity_size_intensity"));
                            ImGui::SetNextItemWidth(sliderW);
                            if (ImGui::SliderFloat("##cursor_trail_velocity_intensity", &trail.velocitySizeIntensity, 0.0f, 1.0f, "%.2f",
                                                   ImGuiSliderFlags_AlwaysClamp)) { g_configIsDirty = true; }
                        }

                        ImGui::Text(trail.useGradient ? trc("cursor_trail.head_color") : trc("cursor_trail.color"));
                        float trailColor[3] = { trail.color.r, trail.color.g, trail.color.b };
                        if (ImGui::ColorEdit3("##cursor_trail_color", trailColor)) {
                            trail.color.r = trailColor[0];
                            trail.color.g = trailColor[1];
                            trail.color.b = trailColor[2];
                            g_configIsDirty = true;
                        }

                        if (ImGui::Checkbox(trc("cursor_trail.use_gradient"), &trail.useGradient)) { g_configIsDirty = true; }
                        ImGui::SameLine();
                        HelpMarker(trc("cursor_trail.tooltip.use_gradient"));

                        if (trail.useGradient) {
                            ImGui::Text(trc("cursor_trail.tail_color"));
                            float trailTailColor[3] = { trail.tailColor.r, trail.tailColor.g, trail.tailColor.b };
                            if (ImGui::ColorEdit3("##cursor_trail_tail_color", trailTailColor)) {
                                trail.tailColor.r = trailTailColor[0];
                                trail.tailColor.g = trailTailColor[1];
                                trail.tailColor.b = trailTailColor[2];
                                g_configIsDirty = true;
                            }
                        }

                        const bool advancedOpen = ImGui::CollapsingHeader(trc("cursor_trail.advanced"));
                        RecordConfigSearchSectionInteractionRect("cursor_trail.advanced");
                        if (advancedOpen) {
                            ImGui::Text(trc("cursor_trail.stamp_spacing"));
                            ImGui::SetNextItemWidth(sliderW);
                            if (ImGui::SliderInt("##cursor_trail_spacing", &trail.stampSpacingPx, 1, 64, "%d px",
                                                 ImGuiSliderFlags_AlwaysClamp)) {
                                trail.carryStampSpacing = true;
                                g_configIsDirty = true;
                            }
                            ImGui::SameLine();
                            HelpMarker(trc("cursor_trail.tooltip.stamp_spacing"));

                            ImGui::Text(trc("cursor_trail.sprite_size"));
                            ImGui::SetNextItemWidth(sliderW);
                            if (ImGui::SliderInt("##cursor_trail_sprite_size", &trail.spriteSizePx, 4, 256, "%d px",
                                                 ImGuiSliderFlags_AlwaysClamp)) { g_configIsDirty = true; }

                            ImGui::Text(trc("cursor_trail.tail_size_scale"));
                            ImGui::SetNextItemWidth(sliderW);
                            if (ImGui::SliderFloat("##cursor_trail_tail_scale", &trail.tailSizeScale, 0.0f, 2.0f, "%.2fx",
                                                   ImGuiSliderFlags_AlwaysClamp)) { g_configIsDirty = true; }
                            ImGui::SameLine();
                            HelpMarker(trc("cursor_trail.tooltip.tail_size_scale"));

                            ImGui::Text(trc("cursor_trail.sprite_path"));
                            ImGui::SetNextItemWidth(sliderW);
                            if (RenderMaskedPathInput("##cursor_trail_sprite_path", trail.spritePath)) {
                                ClearImageError("cursor_trail_sprite");
                                g_configIsDirty = true;
                            }
                            ImGui::SameLine();
                            if (ImGui::Button((tr("button.browse") + "##cursor_trail_browse").c_str())) {
                                ImagePickerResult result = OpenImagePickerAndValidate(g_toolscreenPath, g_toolscreenPath);
                                if (result.completed && result.success) {
                                    trail.spritePath = result.path;
                                    ClearImageError("cursor_trail_sprite");
                                    g_configIsDirty = true;
                                } else if (result.completed && !result.error.empty()) {
                                    SetImageError("cursor_trail_sprite", result.error);
                                }
                            }
                            ImGui::SameLine();
                            if (ImGui::Button((tr("button.clear") + "##cursor_trail_clear").c_str())) {
                                ClearImageError("cursor_trail_sprite");
                                if (!trail.spritePath.empty()) {
                                    trail.spritePath.clear();
                                    g_configIsDirty = true;
                                }
                            }
                            ImGui::SameLine();
                            HelpMarker(trc("cursor_trail.tooltip.sprite_path"));

                            static std::string s_lastValidatedPath;
                            static std::string s_lastValidationError;
                            if (trail.spritePath != s_lastValidatedPath) {
                                s_lastValidatedPath = trail.spritePath;
                                s_lastValidationError = trail.spritePath.empty()
                                    ? std::string{}
                                    : ValidateImageFile(trail.spritePath, g_toolscreenPath, 256);
                            }
                            if (!s_lastValidationError.empty()) {
                                ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", s_lastValidationError.c_str());
                            }
                            if (const std::string pickerError = GetImageError("cursor_trail_sprite"); !pickerError.empty()) {
                                ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", pickerError.c_str());
                            }
                        }
                    }
                }

                ImGui::EndTabItem();
            }
        }

        if (ShouldRenderConfigInputsSubTab(ConfigInputsSubTabId::Keyboard)) {
            if (BeginSelectableSettingsInputsSubTabItem(trc("inputs.keyboard"))) {
                SliderCtrlClickTip();

                const bool showAllKeyboardSections = MatchesConfigInputsSubTabCategorySearch(ConfigInputsSubTabId::Keyboard, s_configGuiSearchState.query);
                const bool showKeyRepeatRateSection = ShouldRenderConfigSearchSection(showAllKeyboardSections, {
                    trc("inputs.key_repeat_rate"),
                    trc("inputs.key_repeat_start_delay"),
                    trc("inputs.key_repeat_delay"),
                    "key repeat",
                    "repeat delay"
                });
                const bool showKeyRebindingSection = ShouldRenderConfigSearchSection(showAllKeyboardSections, {
                    trc("inputs.key_rebinding"),
                    trc("inputs.enable_key_rebinding"),
                    trc("inputs.resolve_rebind_targets_for_hotkeys"),
                    SearchTerm(ShowSystemAltTab(), trc("inputs.allow_system_alt_tab")),
                    SearchTerm(ShowSystemAltF4(), trc("inputs.allow_system_alt_f4")),
                    SearchTerm(ShowCapsLockSuppression(), trc("inputs.suppress_caps_lock_toggle")),
                    trc("inputs.rebind_indicator"),
                    trc("inputs.indicator_position"),
                    trc("inputs.rebind_toggle_hotkey"),
                    trc("inputs.rebinds"),
                    trc("inputs.open_keyboard_layout"),
                    trc("inputs.custom_unicode"),
                    trc("inputs.disable_key"),
                    trc("inputs.uppercase_label"),
                    "key rebinding",
                    "rebind",
                    "keybind",
                    "typing",
                    "keyboard layout",
                    "unicode",
                    "swap keys",
                    "disable key",
                    "caps lock",
                    "toggle hotkey"
                });

                if (showKeyRepeatRateSection) {
                    ImGui::SeparatorText(trc("inputs.key_repeat_rate"));
                    RecordConfigSearchSectionInteractionRect("config.section.inputs.keyboard.key_repeat_rate");

                    constexpr bool useSystemKeyRepeat = true;

                    auto clampKeyRepeatStartDelayValue = [useSystemKeyRepeat](int value) {
                        if (value < 0) {
                            return -1;
                        }
                        if (value < 100) {
                            return 100;
                        }

                        value = (std::min)(value, 300);
                        if (useSystemKeyRepeat) {
                            return value;
                        }
                        return 100 + (((value - 100) + 2) / 5) * 5;
                    };

                    auto clampKeyRepeatDelayValue = [useSystemKeyRepeat](int value) {
                        if (value < 0) {
                            return -1;
                        }

                        value = (std::max)(value, 1);
                        return (std::min)(value, useSystemKeyRepeat ? 300 : 50);
                    };

                    // Moving a set value must not change what the other slider's Auto means, even if the drag passes Auto.
                    static bool dragKeepsLegacyAuto = false;
                    const auto updateLegacyAuto = [](bool changed, int oldValue, int newValue) {
                        if (ImGui::IsItemActivated()) dragKeepsLegacyAuto = g_config.keyRepeatLegacyAuto && oldValue >= 0;
                        if (changed) g_config.keyRepeatLegacyAuto = dragKeepsLegacyAuto && newValue >= 0;
                    };

                    ImGui::Text(trc("inputs.key_repeat_start_delay"));
                    ImGui::SetNextItemWidth(600);
                    int startDelayValue = clampKeyRepeatStartDelayValue(g_config.keyRepeatStartDelay);
                    constexpr int kStartDelayAutoSliderValue = 99;
                    int startDelaySliderValue = (startDelayValue < 0) ? kStartDelayAutoSliderValue : startDelayValue;
                    const std::string startDelayFormat =
                        GetKeyRepeatSliderFormat(startDelayValue, ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_START_DELAY_MS, useSystemKeyRepeat);
                    const bool startDelayChanged =
                        ImGui::SliderIntDoubleClickInput("##keyRepeatStartDelay", &startDelaySliderValue, kStartDelayAutoSliderValue, 300,
                                                         startDelayFormat.c_str(), ImGuiSliderFlags_AlwaysClamp);
                    startDelayValue = (startDelaySliderValue == kStartDelayAutoSliderValue) ? -1 : startDelaySliderValue;
                    startDelayValue = clampKeyRepeatStartDelayValue(startDelayValue);
                    updateLegacyAuto(startDelayChanged, g_config.keyRepeatStartDelay, startDelayValue);
                    if (startDelayChanged) {
                        g_config.keyRepeatStartDelay = startDelayValue;
                        g_configIsDirty = true;
                        platform::ApplyKeyRepeat();
                    }
                    RecordConfigSearchSectionInteractionRect("config.control.inputs.keyboard.key_repeat_start_delay");
                    ImGui::SameLine();
                    HelpMarker(trc("inputs.tooltip.key_repeat_start_delay"));

                    ImGui::Text(trc("inputs.key_repeat_delay"));
                    ImGui::SetNextItemWidth(600);
                    int repeatDelayValue = clampKeyRepeatDelayValue(g_config.keyRepeatDelay);
                    const std::string repeatDelayFormat =
                        GetKeyRepeatDelaySliderFormat(repeatDelayValue, ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_DELAY_MS, useSystemKeyRepeat);
                    const bool repeatDelayChanged =
                        ImGui::SliderIntDoubleClickInput("##keyRepeatDelay", &repeatDelayValue, -1, useSystemKeyRepeat ? 300 : 50,
                                                         repeatDelayFormat.c_str(), ImGuiSliderFlags_AlwaysClamp);
                    repeatDelayValue = clampKeyRepeatDelayValue(repeatDelayValue);
                    updateLegacyAuto(repeatDelayChanged, g_config.keyRepeatDelay, repeatDelayValue);
                    if (repeatDelayChanged) {
                        g_config.keyRepeatDelay = repeatDelayValue;
                        g_configIsDirty = true;
                        platform::ApplyKeyRepeat();
                    }
                    RecordConfigSearchSectionInteractionRect("config.control.inputs.keyboard.key_repeat_delay");
                    ImGui::SameLine();
                    HelpMarker(trc("inputs.tooltip.key_repeat_delay"));

                    ImGui::Spacing();
                }

                if (showKeyRebindingSection) {
                    ImGui::SeparatorText(trc("inputs.key_rebinding"));
                    RecordConfigSearchSectionInteractionRect("config.section.inputs.keyboard.key_rebinding");
                    ImGui::TextWrapped(trc("inputs.tooltip.key_rebinding"));
                    ImGui::Spacing();

                    if (ImGui::Checkbox(trc("inputs.enable_key_rebinding"), &g_config.keyRebinds.enabled)) {
                        if (!g_config.keyRebinds.enabled) {
                            ReleaseRebindOutputs(platform::GetGameWindow());
                        } else {
                            ReleaseHeldPassthroughRebindSources(platform::GetGameWindow());
                        }
                        g_configIsDirty = true;
                        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                        RebuildHotkeyMainKeys_Internal();
                    }
                    ImGui::SameLine();
                    HelpMarker(trc("inputs.tooltip.enable_key_rebinding"));
                    ImGui::SameLine();
                    {
                        const ImVec4 rebindActiveGreen = ImVec4(0.20f, 1.00f, 0.20f, 1.00f);
                        const ImVec4 rebindDisabledRed = ImVec4(1.00f, 0.20f, 0.20f, 1.00f);
                        ImGui::TextColored(g_config.keyRebinds.enabled ? rebindActiveGreen : rebindDisabledRed, "(%s)",
                                           g_config.keyRebinds.enabled ? trc("label.enabled") : trc("label.disabled"));
                    }

            if (ImGui::Checkbox(trc("inputs.resolve_rebind_targets_for_hotkeys"), &g_config.keyRebinds.resolveRebindTargetsForHotkeys)) {
                g_configIsDirty = true;
            }
            ImGui::SameLine();
            HelpMarker(trc("inputs.tooltip.resolve_rebind_targets"));

            if (ShowSystemAltTab()) {
                if (ImGui::Checkbox(trc("inputs.allow_system_alt_tab"), &g_config.keyRebinds.allowSystemAltTab)) {
                    g_configIsDirty = true;
                }
                ImGui::SameLine();
                HelpMarker(trc("inputs.tooltip.allow_system_alt_tab"));
            }

            if (ShowSystemAltF4()) {
                if (ImGui::Checkbox(trc("inputs.allow_system_alt_f4"), &g_config.keyRebinds.allowSystemAltF4)) {
                    g_configIsDirty = true;
                }
                ImGui::SameLine();
                HelpMarker(trc("inputs.tooltip.allow_system_alt_f4"));
            }

            if (ShowCapsLockSuppression()) {
                if (ImGui::Checkbox(trc("inputs.suppress_caps_lock_toggle"), &g_config.keyRebinds.suppressCapsLockToggle)) {
                    g_configIsDirty = true;
                }
                ImGui::SameLine();
                HelpMarker(trc("inputs.tooltip.suppress_caps_lock_toggle"));
            }

            {
                const char* modeLabels[] = {
                    trc("label.off"), trc("inputs.indicator_when_active"),
                    trc("inputs.indicator_when_inactive"), trc("inputs.indicator_both_states")
                };
                ImGui::SetNextItemWidth(200);
                if (ImGui::Combo(trc("inputs.rebind_indicator"), &g_config.keyRebinds.indicatorMode, modeLabels, 4)) {
                    g_configIsDirty = true;
                }
                ImGui::SameLine();
                HelpMarker(trc("inputs.tooltip.show_rebind_indicator"));
            }

            if (g_config.keyRebinds.indicatorMode > 0) {
                const char* positionLabels[] = {
                    trc("label.top_left"), trc("label.top_right"),
                    trc("label.bottom_left"), trc("label.bottom_right")
                };
                ImGui::SetNextItemWidth(150);
                const int position = std::clamp(g_config.keyRebinds.indicatorPosition, 0, 3);
                if (ImGui::BeginCombo(trc("inputs.indicator_position"), positionLabels[position])) {
                    for (int i = 0; i < 4; ++i) {
                        if (ImGui::Selectable(positionLabels[i], i == position)) {
                            g_config.keyRebinds.indicatorPosition = i;
                            g_config.keyRebinds.indicatorTopLeftAtBottomRight = false;
                            g_configIsDirty = true;
                        }
                        RecordConfigSearchSectionInteractionRect(positionLabels[i]);
                    }
                    ImGui::EndCombo();
                }
                RecordConfigSearchSectionInteractionRect("inputs.indicator_position");

                auto indicatorImageField = [&](const char* label, std::string& path, const char* browseId, const char* resetId) {
                    const std::string errorKey = std::string("rebind_indicator") + browseId;
                    std::string displayName = path.empty() ? tr("label.default") : FileNameForDisplay(path);
                    float btnW = ImGui::CalcTextSize(displayName.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                    btnW = (std::max)(btnW, 80.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, path.empty() ? 0.5f : 1.0f);
                    if (ImGui::Button((displayName + browseId).c_str(), ImVec2(btnW, 0))) {
                        ImagePickerResult result = OpenImagePickerAndValidate(g_toolscreenPath, g_toolscreenPath);
                        if (result.completed && result.success) {
                            if (DetectVisualMediaKindFromPath(result.path) == VisualMediaKind::VideoMpeg1) {
                                SetImageError(errorKey, trc("inputs.indicator_error.video_unsupported"));
                            } else {
                                path = result.path;
                                ClearImageError(errorKey);
                                g_configIsDirty = true;
                                InvalidateRebindIndicatorTexture();
                            }
                        } else if (result.completed && !result.error.empty()) {
                            SetImageError(errorKey, result.error);
                        }
                    }
                    ImGui::PopStyleVar();
                    if (ImGui::IsItemHovered()) {
                        std::string tooltipPath = FileNameForDisplay(path);
                        ImGui::SetTooltip("%s", path.empty() ? trc("inputs.tooltip.default_indicator_image") : tooltipPath.c_str());
                    }
                    ImGui::SameLine();
                    ImGui::Text("%s", label);
                    if (!path.empty()) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton(resetId)) {
                            path.clear();
                            ClearImageError(errorKey);
                            g_configIsDirty = true;
                            InvalidateRebindIndicatorTexture();
                        }
                    }
                    if (const std::string pickerError = GetImageError(errorKey); !pickerError.empty()) {
                        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", pickerError.c_str());
                    }
                };

                if (g_config.keyRebinds.indicatorMode == 1 || g_config.keyRebinds.indicatorMode == 3) {
                    indicatorImageField(trc("inputs.indicator_image_enabled"), g_config.keyRebinds.indicatorImageEnabled,
                                        "##rebind_ind_on", "X##rebind_img_on");
                }

                if (g_config.keyRebinds.indicatorMode == 2 || g_config.keyRebinds.indicatorMode == 3) {
                    indicatorImageField(trc("inputs.indicator_image_disabled"), g_config.keyRebinds.indicatorImageDisabled,
                                        "##rebind_ind_off", "X##rebind_img_off");
                }
            }

            ImGui::Spacing();
            ImGui::SeparatorText(trc("inputs.rebind_toggle_hotkey"));
            std::string rebindToggleHotkeyStr = GetKeyComboString(g_config.keyRebinds.toggleHotkey);
            const bool isBindingRebindToggle = (s_mainHotkeyToBind == -995);
            const char* rebindToggleHotkeyButtonLabel =
                isBindingRebindToggle ? trc("hotkeys.press_keys")
                                      : (rebindToggleHotkeyStr.empty() ? trc("hotkeys.click_to_bind") : rebindToggleHotkeyStr.c_str());
            if (ImGui::Button(rebindToggleHotkeyButtonLabel, ImVec2(150, 0))) {
                s_mainHotkeyToBind = -995;
                s_altHotkeyToBind = { -1, -1 };
                s_exclusionToBind = { -1, -1 };
                MarkHotkeyBindingActive();
            }
            ImGui::SameLine();
            HelpMarker(trc("inputs.tooltip.rebind_toggle_hotkey"));

            {
                ImGui::Separator();
                ImGui::Spacing();

                static int s_rebindFromKeyToBind = -1;
                static int s_rebindOutputVKToBind = -1;
                static int s_rebindTextOverrideVKToBind = -1;
                static int s_rebindOutputScanToBind = -1;

                enum class LayoutBindTarget {
                    None,
                    FullOutputVk,
                    TypesVk,
                    TypesVkShift,
                    TriggersVk,
                };
                enum class LayoutDisableTarget {
                    All,
                    Types,
                    TypesVkShift,
                    Triggers,
                };
                static LayoutBindTarget s_layoutBindTarget = LayoutBindTarget::None;
                static int s_layoutBindIndex = -1;
                static uint64_t s_layoutBindLastSeq = 0;
                static int s_layoutAddedRebindIndex = -1; // Added by starting the current edit, so cancelling removes it.
                static LayoutBindTarget s_layoutRejectedBindTarget = LayoutBindTarget::None; // The last key pressed for it cannot type.

                enum class LayoutKeyMode {
                    Full,
                    Split,
                    Disabled,
                };
                struct LayoutKeyModeSnapshot {
                    std::vector<KeyRebind> rebinds;
                    int index = -1;
                };
                // What each mode looked like before the open menu switched away from it.
                static std::array<std::optional<LayoutKeyModeSnapshot>, 3> s_layoutKeyModeSnapshots;
                static std::vector<KeyRebind> s_layoutRebindsAfterModeSwitch;

                enum class LayoutUnicodeEditTarget {
                    None,
                    TypesBase,
                    TypesShift,
                };

                static int s_layoutUnicodeEditIndex = -1;
                static std::string s_layoutUnicodeEditText;
                static bool s_layoutUnicodeEditInvalid = false;
                static LayoutUnicodeEditTarget s_layoutUnicodeEditTarget = LayoutUnicodeEditTarget::None;

                static std::vector<std::string> s_rebindUnicodeTextEdit;

                auto isValidUnicodeScalar = [](uint32_t cp) -> bool {
                    if (cp == 0) return false;
                    if (cp > 0x10FFFFu) return false;
                    if (cp >= 0xD800u && cp <= 0xDFFFu) return false;
                    return true;
                };

                auto codepointToUtf8 = [&](uint32_t cp) -> std::string {
                    if (!isValidUnicodeScalar(cp)) return std::string();
                    std::wstring w;
                    if (cp <= 0xFFFFu) {
                        w.push_back((wchar_t)cp);
                    } else {
                        uint32_t v = cp - 0x10000u;
                        wchar_t high = (wchar_t)(0xD800u + (v >> 10));
                        wchar_t low = (wchar_t)(0xDC00u + (v & 0x3FFu));
                        w.push_back(high);
                        w.push_back(low);
                    }
                    return WideToUtf8(w);
                };

                auto formatCodepointUPlus = [&](uint32_t cp) -> std::string {
                    char buf[32] = {};
                    if (cp <= 0xFFFFu) {
                        snprintf(buf, sizeof(buf), "U+%04X", (unsigned)cp);
                    } else {
                        snprintf(buf, sizeof(buf), "U+%06X", (unsigned)cp);
                    }
                    return std::string(buf);
                };

                auto codepointToDisplay = [&](uint32_t cp) -> std::string {
                    if (!isValidUnicodeScalar(cp)) return std::string("[None]");
                    if (cp < 0x20u || cp == 0x7Fu) return formatCodepointUPlus(cp);
                    std::string s = codepointToUtf8(cp);
                    if (s.empty()) return formatCodepointUPlus(cp);
                    return s;
                };

                auto tryParseUnicodeInput = [&](const std::string& in, uint32_t& outCp) -> bool {
                    auto isSpace = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
                    std::string s = in;
                    while (!s.empty() && isSpace((unsigned char)s.front())) s.erase(s.begin());
                    while (!s.empty() && isSpace((unsigned char)s.back())) s.pop_back();
                    if (s.empty()) return false;

                    auto startsWithI = [&](const char* pfx) {
                        size_t n = std::char_traits<char>::length(pfx);
                        if (s.size() < n) return false;
                        for (size_t i = 0; i < n; ++i) {
                            char a = s[i];
                            char b = pfx[i];
                            if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
                            if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
                            if (a != b) return false;
                        }
                        return true;
                    };

                    std::string hex;
                    if (startsWithI("U+")) hex = s.substr(2);
                    else if (startsWithI("\\u")) hex = s.substr(2);
                    else if (startsWithI("0X")) hex = s.substr(2);

                    if (!hex.empty()) {
                        if (!hex.empty() && hex.front() == '{' && hex.back() == '}') hex = hex.substr(1, hex.size() - 2);
                        try {
                            size_t idx = 0;
                            unsigned long v = std::stoul(hex, &idx, 16);
                            if (idx == 0) return false;
                            if (!isValidUnicodeScalar((uint32_t)v)) return false;
                            outCp = (uint32_t)v;
                            return true;
                        } catch (...) {
                            return false;
                        }
                    }

                    std::wstring w = Utf8ToWide(s);
                    if (!w.empty()) {
                        uint32_t cp = 0;
                        if (w.size() >= 2 && w[0] >= 0xD800 && w[0] <= 0xDBFF && w[1] >= 0xDC00 && w[1] <= 0xDFFF) {
                            cp = 0x10000u + (((uint32_t)w[0] - 0xD800u) << 10) + ((uint32_t)w[1] - 0xDC00u);
                        } else {
                            cp = (uint32_t)w[0];
                        }
                        if (isValidUnicodeScalar(cp)) {
                            outCp = cp;
                            return true;
                        }
                    }

                    try {
                        size_t idx = 0;
                        unsigned long v = std::stoul(s, &idx, 16);
                        if (idx == 0) return false;
                        if (!isValidUnicodeScalar((uint32_t)v)) return false;
                        outCp = (uint32_t)v;
                        return true;
                    } catch (...) {
                        return false;
                    }
                };

                auto syncUnicodeEditBuffers = [&]() {
                    if (s_rebindUnicodeTextEdit.size() != g_config.keyRebinds.rebinds.size()) {
                        s_rebindUnicodeTextEdit.resize(g_config.keyRebinds.rebinds.size());
                    }
                };

                const float kDefaultKeyboardLayoutScale = KeyRebindsConfig{}.layoutScale;
                constexpr int kKeyboardLayoutCursorStateViewAny = 0;
                constexpr int kKeyboardLayoutCursorStateViewCursorFree = 1;
                constexpr int kKeyboardLayoutCursorStateViewCursorGrabbed = 2;
                static bool s_keyboardLayoutOpen = false;
                static float s_keyboardLayoutScale = kDefaultKeyboardLayoutScale; // The saved scale, made smaller if it does not fit.
                static float s_keyboardLayoutSavedScale = kDefaultKeyboardLayoutScale;
                static int s_keyboardLayoutCursorStateView = kKeyboardLayoutCursorStateViewAny;
                static bool s_layoutAddCustomKeyPending = false;
                static uint64_t s_layoutAddCustomKeyLastSeq = 0;
                static bool s_layoutCustomInputCapturePending = false;
                static uint64_t s_layoutCustomInputCaptureLastSeq = 0;
                static KeyCode s_layoutPendingCustomKeyRemovalVk = 0;
                static int s_layoutPendingCustomKeyRemovalRebindCount = 0;
                static bool s_layoutEscapeRequiresRelease = false;
                static bool s_layoutContextSplitMode = false;
                static bool s_layoutContextPopupWasOpenLastFrame = false;
                static bool s_keyboardLayoutWasOpenLastFrame = false;
                static ImVec2 s_lastKeyboardLayoutWindowSize = ImVec2(-1.0f, -1.0f);
                static float s_lastKeyboardLayoutGuiScaleFactor = -1.0f;
                static KeyCode s_layoutContextVk = 0;
                static int s_layoutContextPreferredIndex = -1;
                static bool s_layoutContextOpenedFromCustomKey = false;
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                if (ConsumeGuiTestOpenKeyboardLayoutRequest()) {
                    s_keyboardLayoutOpen = true;
                }
#endif
                if (s_layoutEscapeRequiresRelease && !ImGui::IsKeyDown(ImGuiKey_Escape)) {
                    s_layoutEscapeRequiresRelease = false;
                }

                if (ImGui::Button(trc("inputs.open_keyboard_layout"))) { s_keyboardLayoutOpen = true; }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                RecordGuiTestInteractionRect("inputs.open_keyboard_layout", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                ImGui::SameLine();
                HelpMarker(trc("inputs.tooltip.open_keyboard_layout"));

                if (s_keyboardLayoutOpen) {
                    const ImGuiViewport* vp = ImGui::GetMainViewport();
                    const ImVec2 workSize = vp ? vp->WorkSize : ImVec2(1600.0f, 900.0f);
                    ImVec2 target = ImVec2(workSize.x * 0.92f, workSize.y * 0.88f);
                    if (!vp || workSize.x >= 1100.0f) target.x = (std::max)(target.x, 1100.0f);
                    if (!vp || workSize.y >= 680.0f) target.y = (std::max)(target.y, 680.0f);
                    if (vp) {
                        const float maxTargetW = (workSize.x > 32.0f) ? (workSize.x - 32.0f) : workSize.x;
                        const float maxTargetH = (workSize.y > 32.0f) ? (workSize.y - 32.0f) : workSize.y;
                        if (target.x > maxTargetW) target.x = maxTargetW;
                        if (target.y > maxTargetH) target.y = maxTargetH;
                    }
                    ImGui::SetNextWindowSize(target, ImGuiCond_Appearing);
                    const ImVec2 center = vp ? ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f)
                                              : ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
                    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
                }

                auto isScrollWheelVk = [](KeyCode vk) -> bool {
                    return vk == Key::ScrollUp || vk == Key::ScrollDown;
                };

                auto canAcceptTypesVkCaptureFor = [&](const KeyRebind* rb, KeyCode originalVk, KeyCode capturedVk) -> bool {
                    if (capturedVk != 0) {
                        KeyRebind capturedCandidate;
                        capturedCandidate.enabled = true;
                        capturedCandidate.fromKey = capturedVk;
                        if (DoesKeyRebindTriggerCannotType(capturedCandidate)) return false;
                    }

                    KeyRebind candidate;
                    if (rb != nullptr) {
                        candidate = *rb;
                    }
                    if (candidate.fromKey == 0) {
                        candidate.fromKey = originalVk;
                        candidate.enabled = true;
                    }

                    return !DoesKeyRebindTriggerCannotType(candidate);
                };

                auto normalizeModifierVkForDisplay = [](KeyCode vk, ScanCode scanCodeWithFlags) -> KeyCode {
                    const ScanCode scanLow = (scanCodeWithFlags & 0xFF);
                    const bool isExtended = (scanCodeWithFlags & 0xFF00) != 0;

                    switch (vk) {
                    case Key::Shift:
                        if (scanLow == 0x36) return Key::RightShift;
                        if (scanLow == 0x2A) return Key::LeftShift;
                        return vk;
                    case Key::Control:
                        return isExtended ? Key::RightControl : Key::LeftControl;
                    case Key::Alt:
                        return isExtended ? Key::RightAlt : Key::LeftAlt;
                    default:
                        return vk;
                    }
                };

                auto usesSpecificModifierDisplayName = [](KeyCode vk) -> bool {
                    return vk == Key::LeftShift || vk == Key::RightShift || vk == Key::LeftControl || vk == Key::RightControl || vk == Key::LeftAlt ||
                           vk == Key::RightAlt || vk == Key::LeftSuper || vk == Key::RightSuper;
                };

                auto scanCodeToDisplayName = [&](ScanCode scan, KeyCode fallbackVk) -> std::string {
                    const KeyCode normalizedFallbackVk = normalizeModifierVkForDisplay(fallbackVk, scan);

                    if (fallbackVk == Key::MouseLeft || fallbackVk == Key::MouseRight || fallbackVk == Key::MouseMiddle || fallbackVk == Key::MouseX1 ||
                        fallbackVk == Key::MouseX2 || isScrollWheelVk(fallbackVk)) {
                        return VkToString(fallbackVk);
                    }

                    if (scan == 0) {
                        if (usesSpecificModifierDisplayName(normalizedFallbackVk)) {
                            return VkToString(normalizedFallbackVk);
                        }
                        return std::string(tr("inputs.keyboard_layout_unbound"));
                    }

                    const ScanCode scanLow = (scan & 0xFF);
                    if (scanLow == 0x45) {
                        if (fallbackVk == Key::NumLock) return VkToString(Key::NumLock);
                        if (fallbackVk == Key::Pause) return VkToString(Key::Pause);
                    }
                    // KeyToScanCode gives Print Screen a code that Windows has no name for.
                    if (fallbackVk == Key::PrintScreen && scan == 0xE054) { return VkToString(Key::PrintScreen); }

                    if (usesSpecificModifierDisplayName(normalizedFallbackVk)) {
                        return VkToString(normalizedFallbackVk);
                    }
                    const std::string keyName = platform::GetScanCodeName(scan, false);
                    if (!keyName.empty()) { return keyName; }

                    KeyCode scanDisplayVK = platform::ScanCodeToKey(scan);
                    scanDisplayVK = normalizeModifierVkForDisplay(scanDisplayVK, scan);
                    if (scanDisplayVK != 0) {
                        if (scanLow == 0x45 && (fallbackVk == Key::NumLock || fallbackVk == Key::Pause) &&
                            (scanDisplayVK == Key::NumLock || scanDisplayVK == Key::Pause) && scanDisplayVK != fallbackVk) {
                            scanDisplayVK = fallbackVk;
                        }
                        return VkToString(scanDisplayVK);
                    }
                    return std::string(tr("inputs.keyboard_layout_unknown"));
                };

                auto getKeyboardLayoutCursorStateViewIdFor = [&](int view) -> const char* {
                    switch (view) {
                    case kKeyboardLayoutCursorStateViewCursorFree:
                        return kKeyRebindCursorStateCursorFree;
                    case kKeyboardLayoutCursorStateViewCursorGrabbed:
                        return kKeyRebindCursorStateCursorGrabbed;
                    case kKeyboardLayoutCursorStateViewAny:
                    default:
                        return kKeyRebindCursorStateAny;
                    }
                };

                auto getKeyboardLayoutCursorStateViewId = [&]() -> const char* { return getKeyboardLayoutCursorStateViewIdFor(s_keyboardLayoutCursorStateView); };

                auto getKeyboardLayoutCursorStateViewLabel = [&](const char* cursorStateId) -> const char* {
                    if (cursorStateId == nullptr) {
                        return trc("label.default");
                    }
                    if (strcmp(cursorStateId, kKeyRebindCursorStateCursorFree) == 0) {
                        return trc("inputs.rebind_layout_cursor_free");
                    }
                    if (strcmp(cursorStateId, kKeyRebindCursorStateCursorGrabbed) == 0) {
                        return trc("inputs.rebind_layout_cursor_grabbed");
                    }
                    return trc("label.default");
                };

                auto getKeyboardLayoutCursorStateViewTooltip = [&](int view) -> const char* {
                    switch (view) {
                    case kKeyboardLayoutCursorStateViewCursorFree:
                        return trc("inputs.tooltip.rebind_layout_cursor_free_button");
                    case kKeyboardLayoutCursorStateViewCursorGrabbed:
                        return trc("inputs.tooltip.rebind_layout_cursor_grabbed_button");
                    case kKeyboardLayoutCursorStateViewAny:
                    default:
                        return trc("inputs.tooltip.rebind_layout_default_button");
                    }
                };

                auto drawKeyboardLayoutCursorStateButton = [&](const char* id, int view) {
                    const bool selected = s_keyboardLayoutCursorStateView == view;
                    const float buttonSize = ImGui::GetFrameHeight() * 1.08f;
                    const ImGuiStyle& style = ImGui::GetStyle();

                    ImGui::PushID(id);
                    ImGui::InvisibleButton("##cursorStateLayoutButton", ImVec2(buttonSize, buttonSize));
                    const bool hovered = ImGui::IsItemHovered();
                    const bool held = ImGui::IsItemActive();
                    if (ImGui::IsItemClicked()) {
                        s_keyboardLayoutCursorStateView = view;
                    }

                    const ImVec2 buttonMin = ImGui::GetItemRectMin();
                    const ImVec2 buttonMax = ImGui::GetItemRectMax();
                    const float width = buttonMax.x - buttonMin.x;
                    const float height = buttonMax.y - buttonMin.y;
                    const float rounding = 6.0f;
                    const float stroke = selected ? 2.0f : 1.6f;
                    ImDrawList* drawList = ImGui::GetWindowDrawList();

                    ImVec4 fillColor = style.Colors[ImGuiCol_FrameBg];
                    if (selected) {
                        fillColor = style.Colors[ImGuiCol_ButtonActive];
                    } else if (held) {
                        fillColor = style.Colors[ImGuiCol_ButtonActive];
                    } else if (hovered) {
                        fillColor = style.Colors[ImGuiCol_ButtonHovered];
                    }

                    ImVec4 borderColor = selected ? style.Colors[ImGuiCol_CheckMark]
                                                  : (hovered ? style.Colors[ImGuiCol_ButtonHovered] : style.Colors[ImGuiCol_Border]);
                    ImVec4 iconColor = selected ? style.Colors[ImGuiCol_Text]
                                                : (hovered ? style.Colors[ImGuiCol_Text] : style.Colors[ImGuiCol_TextDisabled]);

                    drawList->AddRectFilled(buttonMin, buttonMax, ImGui::ColorConvertFloat4ToU32(fillColor), rounding);
                    drawList->AddRect(buttonMin, buttonMax, ImGui::ColorConvertFloat4ToU32(borderColor), rounding, 0,
                                      selected ? 2.0f : 1.0f);

                    const float inset = width * 0.22f;
                    const float centerX = buttonMin.x + width * 0.5f;
                    const float centerY = buttonMin.y + height * 0.5f;
                    const ImU32 iconColorU32 = ImGui::ColorConvertFloat4ToU32(iconColor);

                    if (view == kKeyboardLayoutCursorStateViewAny) {
                        const float barHeight = height * 0.11f;
                        const float barGap = height * 0.11f;
                        const float left = buttonMin.x + inset;
                        const float right = buttonMax.x - inset;
                        for (int barIndex = 0; barIndex < 3; ++barIndex) {
                            const float y = buttonMin.y + height * 0.25f + barIndex * (barHeight + barGap);
                            drawList->AddRectFilled(ImVec2(left, y), ImVec2(right, y + barHeight), iconColorU32, barHeight * 0.45f);
                        }
                    } else if (view == kKeyboardLayoutCursorStateViewCursorFree) {
                        const CursorTextures::CursorData* cursorData = CursorTextures::LoadOrFindArrowCursor();
                        if (cursorData && cursorData->texture != 0 && cursorData->bitmapWidth > 0 && cursorData->bitmapHeight > 0) {
                            const int contentLeft = cursorData->contentRight > cursorData->contentLeft ? cursorData->contentLeft : 0;
                            const int contentTop = cursorData->contentBottom > cursorData->contentTop ? cursorData->contentTop : 0;
                            const int contentRight = cursorData->contentRight > cursorData->contentLeft ? cursorData->contentRight
                                                                                                           : cursorData->bitmapWidth;
                            const int contentBottom = cursorData->contentBottom > cursorData->contentTop ? cursorData->contentBottom
                                                                                                           : cursorData->bitmapHeight;
                            const float contentWidth = static_cast<float>((std::max)(1, contentRight - contentLeft));
                            const float contentHeight = static_cast<float>((std::max)(1, contentBottom - contentTop));
                            const float maxImageWidth = width;
                            const float maxImageHeight = height * 0.8f;
                            const float imageScale = (std::min)(maxImageWidth / contentWidth, maxImageHeight / contentHeight);
                            const float drawWidth = floorf(contentWidth * imageScale);
                            const float drawHeight = floorf(contentHeight * imageScale);
                            const ImVec2 imageMin(floorf(buttonMin.x + (width - drawWidth) * 0.5f),
                                                  floorf(buttonMin.y + (height - drawHeight) * 0.5f));
                            const ImVec2 imageMax(imageMin.x + drawWidth, imageMin.y + drawHeight);
                            const ImVec2 uvMin(static_cast<float>(contentLeft) / static_cast<float>(cursorData->bitmapWidth),
                                               static_cast<float>(contentTop) / static_cast<float>(cursorData->bitmapHeight));
                            const ImVec2 uvMax(static_cast<float>(contentRight) / static_cast<float>(cursorData->bitmapWidth),
                                               static_cast<float>(contentBottom) / static_cast<float>(cursorData->bitmapHeight));
                            const float imageAlpha = selected ? 1.0f : (hovered ? 0.96f : 0.88f);
                            drawList->AddImage((ImTextureID)(intptr_t)cursorData->texture, imageMin, imageMax, uvMin, uvMax,
                                               ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, imageAlpha)));
                        } else {
                            const ImVec2 tip(buttonMin.x + width * 0.34f, buttonMin.y + height * 0.28f);
                            const ImVec2 tail(buttonMin.x + width * 0.62f, buttonMin.y + height * 0.68f);
                            drawList->AddLine(tip, tail, iconColorU32, stroke);
                            drawList->AddLine(tip, ImVec2(buttonMin.x + width * 0.34f, buttonMin.y + height * 0.58f), iconColorU32, stroke);
                            drawList->AddLine(tip, ImVec2(buttonMin.x + width * 0.54f, buttonMin.y + height * 0.42f), iconColorU32, stroke);
                        }
                    } else {
                        const float crossHalfWidth = width * 0.35f;
                        const float crossHalfHeight = height * 0.35f;
                        drawList->AddLine(ImVec2(centerX - crossHalfWidth, centerY), ImVec2(centerX + crossHalfWidth, centerY), iconColorU32,
                                          stroke);
                        drawList->AddLine(ImVec2(centerX, centerY - crossHalfHeight), ImVec2(centerX, centerY + crossHalfHeight), iconColorU32,
                                          stroke);
                    }

                    if (selected) {
                        drawList->AddLine(ImVec2(buttonMin.x + 4.0f, buttonMax.y - 2.0f), ImVec2(buttonMax.x - 4.0f, buttonMax.y - 2.0f),
                                          iconColorU32, 2.0f);
                    }

                    if (hovered) {
                        ImGui::SetTooltip("%s", getKeyboardLayoutCursorStateViewTooltip(view));
                    }

                    ImGui::PopID();
                };

                auto findBestRebindIndexForCursorState = [&](KeyCode fromVk, const char* cursorStateId) -> int {
                    int first = -1;
                    int enabledAny = -1;
                    int enabledConfigured = -1;
                    int configuredAny = -1;

                    for (int ri = 0; ri < (int)g_config.keyRebinds.rebinds.size(); ++ri) {
                        const auto& r = g_config.keyRebinds.rebinds[ri];
                        if (r.fromKey != fromVk || r.cursorState != cursorStateId) continue;
                        if (first == -1) first = ri;

                        const bool configured = (r.fromKey != 0 && r.toKey != 0);
                        if (configured && configuredAny == -1) configuredAny = ri;
                        if (r.enabled && enabledAny == -1) enabledAny = ri;
                        if (r.enabled && configured) {
                            enabledConfigured = ri;
                            break;
                        }
                    }

                    if (enabledConfigured != -1) return enabledConfigured;
                    if (configuredAny != -1) return configuredAny;
                    if (enabledAny != -1) return enabledAny;
                    return first;
                };

                ImGui::SetNextWindowBgAlpha(1.0f);
                if (s_keyboardLayoutOpen) {
                    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(18, 19, 22, 255));
                    const bool keyboardLayoutWindowVisible =
                        ImGui::Begin(trc("inputs.keyboard_layout"), &s_keyboardLayoutOpen,
                                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoCollapse);
                    if (keyboardLayoutWindowVisible) {
                    MarkRebindBindingActive();
                    const bool keyboardLayoutOpenedThisFrame = ImGui::IsWindowAppearing() || !s_keyboardLayoutWasOpenLastFrame;
                    const ImVec2 keyboardLayoutWindowSize = ImGui::GetWindowSize();
                    const float keyboardLayoutGuiScaleFactor = ComputeGuiScaleFactorFromCachedWindowSize();
                    const bool keyboardLayoutWindowResized = fabsf(keyboardLayoutWindowSize.x - s_lastKeyboardLayoutWindowSize.x) > 0.5f ||
                                                           fabsf(keyboardLayoutWindowSize.y - s_lastKeyboardLayoutWindowSize.y) > 0.5f;
                    const bool keyboardLayoutGuiScaleChanged = s_lastKeyboardLayoutGuiScaleFactor < 0.0f ||
                                                               fabsf(keyboardLayoutGuiScaleFactor - s_lastKeyboardLayoutGuiScaleFactor) > 0.001f;
                    bool keyboardLayoutScaleChanged = false;
                    if (g_config.keyRebinds.layoutScale != s_keyboardLayoutSavedScale) {
                        s_keyboardLayoutSavedScale = g_config.keyRebinds.layoutScale;
                        s_keyboardLayoutScale = std::clamp(s_keyboardLayoutSavedScale, 0.6f, 3.0f);
                        keyboardLayoutScaleChanged = true;
                    }
                    const bool escapePressedThisFrame = ImGui::IsKeyPressed(ImGuiKey_Escape);
                    bool layoutEscapeConsumedThisFrame = false;

                    const bool anyPopupOpenNow = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
                    const bool contextPopupOpenNow = ImGui::IsPopupOpen(trc("inputs.rebind_config")) || ImGui::IsPopupOpen(trc("inputs.triggers_custom")) ||
                                                     ImGui::IsPopupOpen(trc("inputs.custom_unicode"));
                    bool blockLayoutEscapeThisFrame = false;
                    if (escapePressedThisFrame && (anyPopupOpenNow || contextPopupOpenNow || s_layoutContextPopupWasOpenLastFrame)) {
                        s_layoutEscapeRequiresRelease = true;
                        blockLayoutEscapeThisFrame = true;
                        layoutEscapeConsumedThisFrame = true;
                    }

                    if (s_layoutEscapeRequiresRelease) {
                        blockLayoutEscapeThisFrame = true;
                        layoutEscapeConsumedThisFrame = true;
                    }

                    {
                        if (!g_config.keyRebinds.enabled) {
                            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "%s", trc("inputs.rebinds_not_active"));
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.not_active");
                        }

                        float scalePct = s_keyboardLayoutScale * 100.0f;
                        ImGui::TextUnformatted(trc("inputs.keyboard_layout_scale"));
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(220.0f);
                        if (ImGui::SliderFloat("##keyboardLayoutScalePct", &scalePct, 60.0f, 300.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
                            s_keyboardLayoutScale = scalePct / 100.0f;
                            s_keyboardLayoutSavedScale = s_keyboardLayoutScale;
                            g_config.keyRebinds.layoutScale = s_keyboardLayoutScale;
                            g_configIsDirty = true;
                            keyboardLayoutScaleChanged = true;
                        }
                        ImGui::SameLine();
                        HelpMarker(trc("inputs.tooltip.keyboard_layout_scale"));

                        ImGui::SameLine();
                        ImGui::TextUnformatted(trc("inputs.physical_layout"));
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(100.0f);
                        {
                            const char* physicalLayoutItems[] = { trc("label.auto"), "ANSI", "ISO" };
                            if (ImGui::Combo("##physicalLayout", &g_config.keyRebinds.layoutPhysicalKeys, physicalLayoutItems,
                                             IM_ARRAYSIZE(physicalLayoutItems))) {
                                g_configIsDirty = true;
                            }
                        }
                        ImGui::SameLine();
                        HelpMarker(trc("inputs.tooltip.physical_layout"));

                        ImGui::SameLine();
                        ImGui::TextUnformatted(trc("inputs.key_labels"));
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(120.0f);
                        {
                            const char* keyLabelItems[] = { trc("label.system"), "QWERTY" };
                            if (ImGui::Combo("##keyLabelLayout", &g_config.keyRebinds.layoutKeyLabels, keyLabelItems,
                                             IM_ARRAYSIZE(keyLabelItems))) {
                                g_configIsDirty = true;
                            }
                        }
                        ImGui::SameLine();
                        HelpMarker(trc("inputs.tooltip.key_labels"));

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        if (const int requestedCursorStateView = ConsumeGuiTestKeyboardLayoutCursorStateViewRequest();
                            requestedCursorStateView >= kKeyboardLayoutCursorStateViewAny &&
                            requestedCursorStateView <= kKeyboardLayoutCursorStateViewCursorGrabbed) {
                            s_keyboardLayoutCursorStateView = requestedCursorStateView;
                        }
#endif

                        ImGui::TextUnformatted(trc("inputs.rebind_layout_state"));
                        ImGui::SameLine();
                        drawKeyboardLayoutCursorStateButton("default", kKeyboardLayoutCursorStateViewAny);
                        ImGui::SameLine(0.0f, 6.0f);
                        drawKeyboardLayoutCursorStateButton("cursorFree", kKeyboardLayoutCursorStateViewCursorFree);
                        ImGui::SameLine(0.0f, 6.0f);
                        drawKeyboardLayoutCursorStateButton("cursorGrabbed", kKeyboardLayoutCursorStateViewCursorGrabbed);
                        ImGui::SameLine();
                        HelpMarker(trc("inputs.tooltip.rebind_layout_state"));
                        ImGui::SameLine();
                        ImGui::TextDisabled("%s", getKeyboardLayoutCursorStateViewLabel(getKeyboardLayoutCursorStateViewId()));

                        ImGui::TextDisabled(trc("inputs.keyboard_layout_state_note"));
                        ImGui::TextDisabled(trc("inputs.keyboard_layout_tip"));
                        ImGui::TextDisabled(trc("label.not_all_rebinds_supported"));

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                    }

                    // Make the keyboard region scrollable (both axes) to fit on smaller windows.
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(14, 15, 18, 255));
                    ImGui::BeginChild("##keyboardLayoutChild", ImVec2(0, 0), true,
                                     ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysVerticalScrollbar);

                    struct KeyCell {
                        KeyCode vk;
                        const char* labelOverride;
                        float w;
                    };

                    auto Spacer = [](float wUnits) -> KeyCell { return KeyCell{ 0, nullptr, wUnits }; };
                    auto KeyCellFor = [](KeyCode vk, float wUnits = 1.0f, const char* overrideLabel = nullptr) -> KeyCell {
                        return KeyCell{ vk, overrideLabel, wUnits };
                    };

                    static std::uintptr_t s_cachedLayoutId = 0;
                    static bool s_cachedUseISO = false;
                    static std::unordered_map<KeyCode, KeyCode> s_cachedVkSwap;
                    static std::unordered_map<KeyCode, std::string> s_cachedOemLabels;
                    static int s_cachedPhysicalLayout = -1;
                    static int s_cachedKeyLabelLayout = -1;

                    const std::uintptr_t currentLayoutId = platform::GetKeyboardLayoutId();
                    const bool layoutChanged = currentLayoutId != s_cachedLayoutId ||
                                               g_config.keyRebinds.layoutPhysicalKeys != s_cachedPhysicalLayout ||
                                               g_config.keyRebinds.layoutKeyLabels != s_cachedKeyLabelLayout;
                    if (layoutChanged) {
                        s_cachedLayoutId = currentLayoutId;
                        s_cachedPhysicalLayout = g_config.keyRebinds.layoutPhysicalKeys;
                        s_cachedKeyLabelLayout = g_config.keyRebinds.layoutKeyLabels;

                        const bool withLabels = g_config.keyRebinds.layoutKeyLabels != 1;
                        platform::KeyboardLayoutInfo layoutInfo = platform::GetKeyboardLayoutInfo(withLabels);
                        if (g_config.keyRebinds.layoutPhysicalKeys == 1) s_cachedUseISO = false;
                        else if (g_config.keyRebinds.layoutPhysicalKeys == 2) s_cachedUseISO = true;
                        else s_cachedUseISO = layoutInfo.iso;

                        s_cachedVkSwap.clear();
                        s_cachedOemLabels.clear();
                        if (withLabels) {
                            s_cachedVkSwap = std::move(layoutInfo.usToLayout);
                            s_cachedOemLabels = std::move(layoutInfo.punctuationLabels);
                        }
                    }

                    const bool useISO = s_cachedUseISO;
                    const auto& vkSwap = s_cachedVkSwap;
                    const auto& oemLabels = s_cachedOemLabels;

                    std::vector<std::vector<KeyCell>> rows = {
                                                { KeyCellFor(Key::Escape), Spacer(1.0f), KeyCellFor(Key::F1), KeyCellFor(Key::F2), KeyCellFor(Key::F3), KeyCellFor(Key::F4), Spacer(0.5f), KeyCellFor(Key::F5),
                          KeyCellFor(Key::F6), KeyCellFor(Key::F7), KeyCellFor(Key::F8), Spacer(0.5f), KeyCellFor(Key::F9), KeyCellFor(Key::F10), KeyCellFor(Key::F11), KeyCellFor(Key::F12),
                                                    Spacer(0.5f), KeyCellFor(Key::PrintScreen, 1.25f, "PRTSC"), KeyCellFor(Key::ScrollLock, 1.25f, "SCRLK"), KeyCellFor(Key::Pause, 1.25f, "PAUSE") },

                        { KeyCellFor(Key::Grave, 1.0f, "`") , KeyCellFor('1'), KeyCellFor('2'), KeyCellFor('3'), KeyCellFor('4'), KeyCellFor('5'), KeyCellFor('6'), KeyCellFor('7'), KeyCellFor('8'), KeyCellFor('9'),
                          KeyCellFor('0'), KeyCellFor(Key::Minus, 1.0f, "-"), KeyCellFor(Key::Equal, 1.0f, "="), KeyCellFor(Key::Backspace, 2.0f, "BACK"), Spacer(0.5f),
                                                    KeyCellFor(Key::Insert, 1.25f, "INS"), KeyCellFor(Key::Home, 1.25f, "HOME"), KeyCellFor(Key::PageUp, 1.25f, "PGUP"), Spacer(0.5f),
                                                    KeyCellFor(Key::NumLock, 1.25f, "NUMLK"), KeyCellFor(Key::NumpadDivide, 1.25f, "/"), KeyCellFor(Key::NumpadMultiply, 1.25f, "*"), KeyCellFor(Key::NumpadSubtract, 1.25f, "-") },

                        { KeyCellFor(Key::Tab, 1.5f, "TAB"), KeyCellFor('Q'), KeyCellFor('W'), KeyCellFor('E'), KeyCellFor('R'), KeyCellFor('T'), KeyCellFor('Y'), KeyCellFor('U'), KeyCellFor('I'), KeyCellFor('O'), KeyCellFor('P'),
                          KeyCellFor(Key::LeftBracket, 1.0f, "["), KeyCellFor(Key::RightBracket, 1.0f, "]"), KeyCellFor(Key::Backslash, 1.5f, "\\"), Spacer(0.5f),
                                                    KeyCellFor(Key::Delete, 1.25f, "DEL"), KeyCellFor(Key::End, 1.25f, "END"), KeyCellFor(Key::PageDown, 1.25f, "PGDN"), Spacer(0.5f),
                                                    KeyCellFor(Key::Numpad7, 1.25f, "NUM7"), KeyCellFor(Key::Numpad8, 1.25f, "NUM8"), KeyCellFor(Key::Numpad9, 1.25f, "NUM9"), KeyCellFor(Key::NumpadAdd, 1.25f, "+") },

                        { KeyCellFor(Key::CapsLock, 1.75f, "CAPS"), KeyCellFor('A'), KeyCellFor('S'), KeyCellFor('D'), KeyCellFor('F'), KeyCellFor('G'), KeyCellFor('H'), KeyCellFor('J'), KeyCellFor('K'), KeyCellFor('L'),
                          KeyCellFor(Key::Semicolon, 1.0f, ";"), KeyCellFor(Key::Quote, 1.0f, "'"), KeyCellFor(Key::Enter, 2.25f, "ENTER"), Spacer(0.5f),
                                                                                                        Spacer(1.25f), Spacer(1.25f), Spacer(1.25f), Spacer(0.5f),
                                                                                                        KeyCellFor(Key::Numpad4, 1.25f, "NUM4"), KeyCellFor(Key::Numpad5, 1.25f, "NUM5"), KeyCellFor(Key::Numpad6, 1.25f, "NUM6"),
                                                    Spacer(1.25f) },

                        useISO
                        ? std::vector<KeyCell>{ KeyCellFor(Key::LeftShift, 1.25f, "LSHIFT"), KeyCellFor(Key::IsoExtra, 1.0f), KeyCellFor('Z'), KeyCellFor('X'), KeyCellFor('C'), KeyCellFor('V'), KeyCellFor('B'), KeyCellFor('N'), KeyCellFor('M'),
                          KeyCellFor(Key::Comma, 1.0f, ","), KeyCellFor(Key::Period, 1.0f, "."), KeyCellFor(Key::Slash, 1.0f, "/"), KeyCellFor(Key::RightShift, 2.75f, "RSHIFT"),
                                                    Spacer(0.5f), Spacer(1.25f), KeyCellFor(Key::Up, 1.25f, "UP"), Spacer(1.25f), Spacer(0.5f),
                                                    KeyCellFor(Key::Numpad1, 1.25f, "NUM1"), KeyCellFor(Key::Numpad2, 1.25f, "NUM2"), KeyCellFor(Key::Numpad3, 1.25f, "NUM3"), KeyCellFor(Key::Enter, 1.25f, "ENTER") }
                        : std::vector<KeyCell>{ KeyCellFor(Key::LeftShift, 2.25f, "LSHIFT"), KeyCellFor('Z'), KeyCellFor('X'), KeyCellFor('C'), KeyCellFor('V'), KeyCellFor('B'), KeyCellFor('N'), KeyCellFor('M'),
                          KeyCellFor(Key::Comma, 1.0f, ","), KeyCellFor(Key::Period, 1.0f, "."), KeyCellFor(Key::Slash, 1.0f, "/"), KeyCellFor(Key::RightShift, 2.75f, "RSHIFT"),
                                                    Spacer(0.5f), Spacer(1.25f), KeyCellFor(Key::Up, 1.25f, "UP"), Spacer(1.25f), Spacer(0.5f),
                                                    KeyCellFor(Key::Numpad1, 1.25f, "NUM1"), KeyCellFor(Key::Numpad2, 1.25f, "NUM2"), KeyCellFor(Key::Numpad3, 1.25f, "NUM3"), KeyCellFor(Key::Enter, 1.25f, "ENTER") },

                                                { KeyCellFor(Key::LeftControl, 1.25f, "LCTRL"), KeyCellFor(Key::LeftSuper, 1.25f, "LWIN"), KeyCellFor(Key::LeftAlt, 1.25f, "LALT"),
                                                    KeyCellFor(Key::Space, 6.25f, "SPACE"), KeyCellFor(Key::RightAlt, 1.25f, "RALT"), KeyCellFor(Key::RightSuper, 1.25f, "RWIN"), KeyCellFor(Key::ContextMenu, 1.25f, "APPS"),
                                                    KeyCellFor(Key::RightControl, 1.25f, "RCTRL"), Spacer(0.5f), KeyCellFor(Key::Left, 1.25f, "LEFT"), KeyCellFor(Key::Down, 1.25f, "DOWN"), KeyCellFor(Key::Right, 1.25f, "RIGHT"),
                                                    Spacer(0.5f), KeyCellFor(Key::Numpad0, 2.5f, "NUM0"), KeyCellFor(Key::NumpadDecimal, 1.25f, "NUM."), Spacer(1.25f) },
                    };
                    if (!platform::GetUiFeatures().pcKeyboardLayout) {
                        const auto replaceRowEnd = [&rows](size_t row, const std::vector<KeyCell>& cells) {
                            std::copy(cells.begin(), cells.end(), rows[row].end() - cells.size());
                        };
                        replaceRowEnd(0, { KeyCellFor(Key::F13, 1.25f, "F13"), KeyCellFor(Key::F14, 1.25f, "F14"), KeyCellFor(Key::F15, 1.25f, "F15") });
                        replaceRowEnd(1, { KeyCellFor(Key::Backspace, 2.0f, "DELETE"), Spacer(0.5f),
                                           KeyCellFor(Key::Insert, 1.25f, "HELP"), KeyCellFor(Key::Home, 1.25f, "HOME"), KeyCellFor(Key::PageUp, 1.25f, "PGUP"), Spacer(0.5f),
                                           KeyCellFor(Key::NumLock, 1.25f, "CLEAR"), KeyCellFor(Key::NumpadEqual, 1.25f, "="), KeyCellFor(Key::NumpadDivide, 1.25f, "/"), KeyCellFor(Key::NumpadMultiply, 1.25f, "*") });
                        replaceRowEnd(2, { KeyCellFor(Key::Delete, 1.25f, "FWD DEL"), KeyCellFor(Key::End, 1.25f, "END"), KeyCellFor(Key::PageDown, 1.25f, "PGDN"), Spacer(0.5f),
                                           KeyCellFor(Key::Numpad7, 1.25f, "NUM7"), KeyCellFor(Key::Numpad8, 1.25f, "NUM8"), KeyCellFor(Key::Numpad9, 1.25f, "NUM9"), KeyCellFor(Key::NumpadSubtract, 1.25f, "-") });
                        replaceRowEnd(3, { KeyCellFor(Key::NumpadAdd, 1.25f, "+") });
                        rows[5] = { KeyCellFor(Key::LeftControl, 1.25f, "LCTRL"), KeyCellFor(Key::LeftAlt, 1.25f, "LOPTION"), KeyCellFor(Key::LeftSuper, 1.25f, "LCMD"),
                                    KeyCellFor(Key::Space, 7.5f, "SPACE"), KeyCellFor(Key::RightSuper, 1.25f, "RCMD"), KeyCellFor(Key::RightAlt, 1.25f, "ROPTION"),
                                    KeyCellFor(Key::RightControl, 1.25f, "RCTRL"), Spacer(0.5f), KeyCellFor(Key::Left, 1.25f, "LEFT"), KeyCellFor(Key::Down, 1.25f, "DOWN"), KeyCellFor(Key::Right, 1.25f, "RIGHT"),
                                    Spacer(0.5f), KeyCellFor(Key::Numpad0, 2.5f, "NUM0"), KeyCellFor(Key::NumpadDecimal, 1.25f, "NUM."), Spacer(1.25f) };
                    }

                    auto containsLayoutSourceKey = [](const std::vector<KeyCode>& keys, KeyCode vk) {
                        return std::find(keys.begin(), keys.end(), vk) != keys.end();
                    };

                    std::vector<KeyCode> builtInLayoutKeys;
                    builtInLayoutKeys.reserve(96);
                    auto appendBuiltInLayoutKey = [&](KeyCode sourceVk) {
                        if (sourceVk == 0 || containsLayoutSourceKey(builtInLayoutKeys, sourceVk)) return;
                        builtInLayoutKeys.push_back(sourceVk);
                    };

                    for (const auto& row : rows) {
                        for (const KeyCell& cell : row) {
                            if (cell.vk == 0) continue;
                            KeyCode displayVk = cell.vk;
                            if (auto it = vkSwap.find(cell.vk); it != vkSwap.end()) {
                                displayVk = it->second;
                            }
                            appendBuiltInLayoutKey(displayVk);
                        }
                    }
                    appendBuiltInLayoutKey(Key::MouseLeft);
                    appendBuiltInLayoutKey(Key::MouseRight);
                    appendBuiltInLayoutKey(Key::MouseMiddle);
                    appendBuiltInLayoutKey(Key::MouseX1);
                    appendBuiltInLayoutKey(Key::MouseX2);
                    appendBuiltInLayoutKey(Key::ScrollUp);
                    appendBuiltInLayoutKey(Key::ScrollDown);

                    auto collectCustomLayoutKeys = [&]() {
                        std::vector<KeyCode> customLayoutKeys;
                        customLayoutKeys.reserve(g_config.keyRebinds.layoutExtraKeys.size() + g_config.keyRebinds.rebinds.size());

                        auto appendStoredCustomLayoutKey = [&](KeyCode vk) {
                            if (vk == 0 || containsLayoutSourceKey(customLayoutKeys, vk)) return;
                            customLayoutKeys.push_back(vk);
                        };

                        auto appendFallbackCustomLayoutKey = [&](KeyCode vk) {
                            if (vk == 0 || containsLayoutSourceKey(builtInLayoutKeys, vk) || containsLayoutSourceKey(customLayoutKeys, vk)) return;
                            customLayoutKeys.push_back(vk);
                        };

                        for (KeyCode vk : g_config.keyRebinds.layoutExtraKeys) {
                            appendStoredCustomLayoutKey(vk);
                        }

                        for (const auto& rebind : g_config.keyRebinds.rebinds) {
                            appendFallbackCustomLayoutKey(rebind.fromKey);
                        }

                        return customLayoutKeys;
                    };

                    auto findRebindForKey = [&](KeyCode fromVk) -> const KeyRebind* {
                        const int idx = findBestRebindIndexForCursorState(fromVk, getKeyboardLayoutCursorStateViewId());
                        if (idx < 0 || idx >= (int)g_config.keyRebinds.rebinds.size()) {
                            return nullptr;
                        }
                        return &g_config.keyRebinds.rebinds[idx];
                    };

                    auto adjustTrackedRebindIndicesAfterErase = [&](int eraseIdx) {
                        auto decIfAfter = [&](int& value) {
                            if (value == -1) return;
                            if (value == eraseIdx) {
                                value = -1;
                            } else if (value > eraseIdx) {
                                value -= 1;
                            }
                        };

                        decIfAfter(s_rebindFromKeyToBind);
                        decIfAfter(s_rebindOutputVKToBind);
                        decIfAfter(s_rebindTextOverrideVKToBind);
                        decIfAfter(s_rebindOutputScanToBind);
                        decIfAfter(s_layoutBindIndex);
                        decIfAfter(s_layoutAddedRebindIndex);
                        decIfAfter(s_layoutContextPreferredIndex);
                        decIfAfter(s_layoutUnicodeEditIndex);

                        if (s_layoutBindIndex == -1) {
                            s_layoutBindTarget = LayoutBindTarget::None;
                        }
                        if (s_layoutUnicodeEditIndex == -1) {
                            s_layoutUnicodeEditTarget = LayoutUnicodeEditTarget::None;
                            s_layoutUnicodeEditText.clear();
                        }
                    };

                    auto countRebindsForSourceKey = [&](KeyCode sourceVk) -> int {
                        int count = 0;
                        for (const auto& rebind : g_config.keyRebinds.rebinds) {
                            if (rebind.fromKey == sourceVk) {
                                ++count;
                            }
                        }
                        return count;
                    };

                    auto removeCustomLayoutKeyOnly = [&](KeyCode sourceVk) {
                        bool removedLayoutKey = false;
                        auto layoutExtraKeyIt = std::remove(g_config.keyRebinds.layoutExtraKeys.begin(),
                                                            g_config.keyRebinds.layoutExtraKeys.end(), sourceVk);
                        if (layoutExtraKeyIt != g_config.keyRebinds.layoutExtraKeys.end()) {
                            g_config.keyRebinds.layoutExtraKeys.erase(layoutExtraKeyIt, g_config.keyRebinds.layoutExtraKeys.end());
                            removedLayoutKey = true;
                        }

                        if (removedLayoutKey) {
                            g_configIsDirty = true;
                        }

                        return removedLayoutKey;
                    };

                    auto removeCustomLayoutKeyAndRebinds = [&](KeyCode sourceVk) {
                        bool removedLayoutKey = removeCustomLayoutKeyOnly(sourceVk);

                        int removedRebindCount = 0;
                        for (int rebindIndex = (int)g_config.keyRebinds.rebinds.size() - 1; rebindIndex >= 0; --rebindIndex) {
                            if (g_config.keyRebinds.rebinds[rebindIndex].fromKey != sourceVk) continue;
                            g_config.keyRebinds.rebinds.erase(g_config.keyRebinds.rebinds.begin() + rebindIndex);
                            adjustTrackedRebindIndicesAfterErase(rebindIndex);
                            ++removedRebindCount;
                        }

                        if (!removedLayoutKey && removedRebindCount == 0) {
                            return;
                        }

                        if (s_layoutContextVk == sourceVk) {
                            s_layoutContextVk = 0;
                            s_layoutContextPreferredIndex = -1;
                            s_layoutContextOpenedFromCustomKey = false;
                        }

                        if (s_layoutPendingCustomKeyRemovalVk == sourceVk) {
                            s_layoutPendingCustomKeyRemovalVk = 0;
                            s_layoutPendingCustomKeyRemovalRebindCount = 0;
                        }

                        syncUnicodeEditBuffers();
                        g_configIsDirty = true;
                        if (removedRebindCount > 0) {
                            std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                            RebuildHotkeyMainKeys_Internal();
                        }
                    };

                    auto roundPx = [](float v) -> float { return (float)(int)(v + 0.5f); };

                    constexpr float kKeyboardScaleMult = 1.0f;
                    constexpr float kKeyHeightMul = 1.68f;
                    constexpr float kKeyUnitMul = 0.96f;
                    constexpr float kKeyGapMul = 1.08f;
                    constexpr float kKeyCapInsetXMul = 0.55f;
                    constexpr float kKeyCapInsetYMul = 0.45f;
                    constexpr float kKeyRoundingPx = 5.0f;

                    float keyboardScale = s_keyboardLayoutScale * kKeyboardScaleMult;

                    float keyH = roundPx(ImGui::GetFrameHeight() * kKeyHeightMul * keyboardScale);
                    float unit = roundPx(keyH * kKeyUnitMul);
                    unit = (float)(((int)(unit + 2.0f) / 4) * 4);
                    if (unit < 20.0f) unit = 20.0f;
                    float gap = roundPx(ImGui::GetStyle().ItemInnerSpacing.x * keyboardScale * kKeyGapMul);
                    if (gap < 1.0f) gap = 1.0f;
                    if (keyboardLayoutOpenedThisFrame || keyboardLayoutWindowResized || keyboardLayoutScaleChanged ||
                        keyboardLayoutGuiScaleChanged) {
                        RequestKeyboardLayoutFontRefresh(keyboardLayoutWindowSize, keyH, keyboardScale,
                                                         keyboardLayoutOpenedThisFrame || keyboardLayoutScaleChanged);
                        s_lastKeyboardLayoutWindowSize = keyboardLayoutWindowSize;
                    }
                    s_lastKeyboardLayoutGuiScaleFactor = keyboardLayoutGuiScaleFactor;
                    const float rounding = roundPx(kKeyRoundingPx * keyboardScale);
                    ImDrawList* dl = ImGui::GetWindowDrawList();

                    const float pitchX = unit;
                    const float keyPadX = roundPx(gap * kKeyCapInsetXMul);
                    const float keyPadY = roundPx(gap * kKeyCapInsetYMul);

                    float keyboardMaxRowW = 0.0f;
                    for (const auto& row : rows) {
                        float w = 0.0f;
                        for (size_t c = 0; c < row.size(); ++c) {
                            w += row[c].w * pitchX;
                        }
                        if (w > keyboardMaxRowW) keyboardMaxRowW = w;
                    }

                    if (keyboardLayoutOpenedThisFrame && keyboardMaxRowW > 0.0f) {
                        const float mousePanelExtra = unit * 4.5f;
                        const float totalLayoutW = keyboardMaxRowW + mousePanelExtra;
                        const float platePad = 10.0f * s_keyboardLayoutScale;
                        const float availW = ImGui::GetContentRegionAvail().x - platePad * 2.0f;
                        if (availW > 0.0f && totalLayoutW > 0.0f) {
                            float fitScale = s_keyboardLayoutScale;
                            if (totalLayoutW > availW) {
                                fitScale = s_keyboardLayoutScale * (availW / totalLayoutW);
                            }
                            fitScale = std::clamp(fitScale, 0.6f, 3.0f);
                            if (fabsf(fitScale - s_keyboardLayoutScale) > 0.01f) {
                                s_keyboardLayoutScale = fitScale;
                                keyboardLayoutScaleChanged = true;

                                const float ks2 = s_keyboardLayoutScale * kKeyboardScaleMult;
                                const float kH2 = roundPx(ImGui::GetFrameHeight() * kKeyHeightMul * ks2);
                                float u2 = roundPx(kH2 * kKeyUnitMul);
                                u2 = (float)(((int)(u2 + 2.0f) / 4) * 4);
                                if (u2 < 20.0f) u2 = 20.0f;
                                float g2 = roundPx(ImGui::GetStyle().ItemInnerSpacing.x * ks2 * kKeyGapMul);
                                if (g2 < 1.0f) g2 = 1.0f;
                                keyboardScale = ks2;
                                keyH = kH2;
                                unit = u2; gap = g2;
                                keyboardMaxRowW = 0.0f;
                                for (const auto& row : rows) {
                                    float w = 0.0f;
                                    for (size_t c = 0; c < row.size(); ++c) { w += row[c].w * u2; }
                                    if (w > keyboardMaxRowW) keyboardMaxRowW = w;
                                }
                            }
                        }
                    }

                    const ImVec2 layoutStart = ImGui::GetCursorPos();
                    const ImVec2 layoutStartScreen = ImGui::GetCursorScreenPos();
                    const float keyboardTotalH = (float)rows.size() * (keyH + gap);

                    {
                        const float platePad = 10.0f * keyboardScale;
                        const float plateRound = 10.0f * keyboardScale;
                        const ImVec2 plateMin = ImVec2(layoutStartScreen.x - platePad, layoutStartScreen.y - platePad);
                        const ImVec2 plateMax =
                            ImVec2(layoutStartScreen.x + keyboardMaxRowW + platePad, layoutStartScreen.y + keyboardTotalH - gap + platePad);

                        dl->AddRectFilled(ImVec2(plateMin.x + 5, plateMin.y + 6), ImVec2(plateMax.x + 5, plateMax.y + 6),
                                          IM_COL32(0, 0, 0, 130), plateRound);

                        const ImU32 plateTop = IM_COL32(35, 38, 46, 255);
                        const ImU32 plateBot = IM_COL32(18, 20, 26, 255);
                        dl->AddRectFilled(plateMin, plateMax, plateBot, plateRound);
                        const float plateSplit = 0.55f;
                        const ImVec2 plateMid = ImVec2(plateMax.x, plateMin.y + (plateMax.y - plateMin.y) * plateSplit);
                        dl->AddRectFilled(plateMin, plateMid, plateTop, plateRound, ImDrawFlags_RoundCornersTop);
                        dl->AddRect(plateMin, plateMax, IM_COL32(10, 10, 12, 255), plateRound);
                        dl->AddLine(ImVec2(plateMin.x + 6, plateMin.y + 6), ImVec2(plateMax.x - 6, plateMin.y + 6), IM_COL32(255, 255, 255, 25),
                                    1.0f);
                    }
                    bool openRemoveCustomKeyConfirmPopup = false;

                    const ImGuiID rebindPopupId = ImGui::GetID(trc("inputs.rebind_config"));
                    bool layoutContextOpenedThisFrame = false;
                    auto openRebindContextFor = [&](KeyCode vk, bool openedFromCustomKey) {
                        layoutContextOpenedThisFrame = true;
                        s_layoutContextVk = vk;
                        s_layoutContextPreferredIndex = -1;
                        s_layoutContextOpenedFromCustomKey = openedFromCustomKey;
                        for (auto& snapshot : s_layoutKeyModeSnapshots) { snapshot.reset(); }
                        ImGui::OpenPopup(rebindPopupId);
                    };

                    // Whether the key drawn last was clicked with either button.
                    auto wasLayoutKeyClicked = []() -> bool {
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                            // The right button is captured as a new custom key itself, the left one is not.
                            s_layoutAddCustomKeyPending = false;
                            return true;
                        }
                        return ImGui::IsItemClicked(ImGuiMouseButton_Right);
                    };

                    auto normalizeMouseButtonLabel = [](std::string s) -> std::string {
                        if (s == "MOUSE1") return "MB1";
                        if (s == "MOUSE2") return "MB2";
                        if (s == "MOUSE3") return "MB3";
                        if (s == "MOUSE4") return "MB4";
                        if (s == "MOUSE5") return "MB5";
                        return s;
                    };

                    auto isModifierVk = [](KeyCode vk) -> bool {
                        return vk == Key::Control || vk == Key::LeftControl || vk == Key::RightControl || vk == Key::Shift || vk == Key::LeftShift ||
                               vk == Key::RightShift || vk == Key::Alt || vk == Key::LeftAlt || vk == Key::RightAlt || vk == Key::LeftSuper || vk == Key::RightSuper;
                    };

                    auto isConsumeOnlyLayoutRebind = [](const KeyRebind* rb) -> bool {
                        return rb != nullptr && rb->enabled && rb->fromKey != 0 && rb->toKey == 0;
                    };

                    const char* layoutNoneLabel = trc("label.none");
                    const char* disableKeyLabel = trc("inputs.disable_key");

                    auto isTriggerOutputDisabled = [&](const KeyRebind* rb) -> bool {
                        return rb != nullptr && rb->enabled && rb->fromKey != 0 && rb->triggerOutputDisabled &&
                               !isConsumeOnlyLayoutRebind(rb);
                    };

                    auto isBaseTypesOutputDisabled = [&](const KeyRebind* rb) -> bool {
                        return rb != nullptr && rb->enabled && rb->fromKey != 0 && rb->baseOutputDisabled &&
                               !isConsumeOnlyLayoutRebind(rb);
                    };

                    auto isShiftTypesOutputDisabled = [&](const KeyRebind* rb) -> bool {
                        return rb != nullptr && rb->enabled && rb->fromKey != 0 && rb->shiftLayerEnabled &&
                               rb->shiftLayerOutputDisabled && !isConsumeOnlyLayoutRebind(rb);
                    };

                    auto hasShiftLayerOverride = [&](const KeyRebind* rb, KeyCode originalVk) -> bool {
                        if (!rb || !rb->shiftLayerEnabled) return false;
                        if (isShiftTypesOutputDisabled(rb)) return true;
                        if (rb->shiftLayerOutputUnicode != 0) return true;
                        if (rb->shiftLayerOutputVK == 0) return false;
                        if (rb->useCustomOutput && rb->customOutputUnicode != 0) return true;

                        KeyCode baseTextVk = (rb->useCustomOutput && rb->customOutputVK != 0) ? rb->customOutputVK : originalVk;
                        if (baseTextVk == 0) baseTextVk = originalVk;
                        if (rb->shiftLayerOutputVK != baseTextVk) return true;
                        // Keep explicit Shift-layer settings visible/configured even when VK matches base output.
                        return true;
                    };

                    auto isNoOpRebindForKey = [&](const KeyRebind& r, KeyCode originalVk) -> bool {
                        if (r.fromKey != originalVk) return false;
                        if (r.triggerOutputDisabled) return false;
                        if (r.baseOutputDisabled) return false;
                        if (r.shiftLayerOutputDisabled) return false;
                        if (r.toKey != originalVk) return false;
                        if (r.customOutputVK != 0 && r.customOutputVK != r.toKey) return false;
                        if (r.customOutputUnicode != 0) return false;
                        if (r.customOutputScanCode != 0) return false;
                        if (r.baseOutputShifted) return false;
                        if (r.shiftLayerUsesCapsLock) return false;
                        if (hasShiftLayerOverride(&r, originalVk)) return false;
                        return true;
                    };

                    auto isMouseButtonVk = [](KeyCode vk) -> bool {
                        return vk == Key::MouseLeft || vk == Key::MouseRight || vk == Key::MouseMiddle || vk == Key::MouseX1 || vk == Key::MouseX2;
                    };

                    auto normalizeCapturedLayoutSourceVk = [&](KeyCode vk, ScanCode scanWithFlags) -> KeyCode {
                        if (isMouseButtonVk(vk) || isScrollWheelVk(vk)) return vk;

                        return normalizeModifierVkForDisplay(vk, scanWithFlags);
                    };

                    auto getLayoutSourceButtonLabel = [&](KeyCode vk) -> std::string {
                        if (isMouseButtonVk(vk) || isScrollWheelVk(vk)) {
                            return normalizeMouseButtonLabel(VkToString(vk));
                        }

                        const ScanCode displayScan = platform::KeyToScanCode(vk);
                        return normalizeMouseButtonLabel(scanCodeToDisplayName(displayScan, vk));
                    };

                    auto getCompactLayoutSourceButtonLabel = [&](KeyCode vk) -> std::string {
                        if (vk == Key::ScrollUp) return "UP";
                        if (vk == Key::ScrollDown) return "DN";
                        return getLayoutSourceButtonLabel(vk);
                    };

                    auto customLayoutSourceVkFromScan = [&](ScanCode scan) -> KeyCode {
                        KeyCode vkFromScan = platform::ScanCodeToKey(scan);
                        if ((scan & 0xFF00) == 0) {
                            switch (scan) {
                            case 0x47: vkFromScan = Key::Numpad7; break;
                            case 0x48: vkFromScan = Key::Numpad8; break;
                            case 0x49: vkFromScan = Key::Numpad9; break;
                            case 0x4B: vkFromScan = Key::Numpad4; break;
                            case 0x4C: vkFromScan = Key::Numpad5; break;
                            case 0x4D: vkFromScan = Key::Numpad6; break;
                            case 0x4F: vkFromScan = Key::Numpad1; break;
                            case 0x50: vkFromScan = Key::Numpad2; break;
                            case 0x51: vkFromScan = Key::Numpad3; break;
                            case 0x4A: vkFromScan = Key::NumpadSubtract; break;
                            case 0x4E: vkFromScan = Key::NumpadAdd; break;
                            case 0x52: vkFromScan = Key::Numpad0; break;
                            case 0x53: vkFromScan = Key::NumpadDecimal; break;
                            default: break;
                            }
                        }
                        return normalizeModifierVkForDisplay(vkFromScan, scan);
                    };

                    auto canMoveCustomLayoutSourceKey = [&](KeyCode sourceVk, KeyCode newSourceVk) {
                        if (sourceVk == 0 || newSourceVk == 0) return false;
                        if (sourceVk == newSourceVk) return true;
                        if (containsLayoutSourceKey(g_config.keyRebinds.layoutExtraKeys, newSourceVk)) return false;
                        return countRebindsForSourceKey(newSourceVk) == 0;
                    };

                    auto moveCustomLayoutSourceKey = [&](KeyCode sourceVk, KeyCode newSourceVk) {
                        if (!canMoveCustomLayoutSourceKey(sourceVk, newSourceVk)) return false;
                        if (sourceVk == newSourceVk) return true;

                        bool changed = false;
                        bool movedStoredCustomKey = false;
                        for (KeyCode& storedVk : g_config.keyRebinds.layoutExtraKeys) {
                            if (storedVk != sourceVk) continue;
                            storedVk = newSourceVk;
                            movedStoredCustomKey = true;
                            changed = true;
                        }

                        if (!movedStoredCustomKey && !containsLayoutSourceKey(g_config.keyRebinds.layoutExtraKeys, newSourceVk)) {
                            g_config.keyRebinds.layoutExtraKeys.push_back(newSourceVk);
                            changed = true;
                        }

                        int movedRebindCount = 0;
                        for (auto& rebind : g_config.keyRebinds.rebinds) {
                            if (rebind.fromKey != sourceVk) continue;
                            // A key set to itself stays that. It must not start to press the old key.
                            if (isNoOpRebindForKey(rebind, sourceVk)) {
                                rebind.toKey = newSourceVk;
                                if (rebind.customOutputVK != 0) { rebind.customOutputVK = newSourceVk; }
                            }
                            rebind.fromKey = newSourceVk;
                            rebind.sourceCountsForHotkeys = true;
                            ++movedRebindCount;
                            changed = true;
                        }

                        if (!changed) return false;

                        if (s_layoutContextVk == sourceVk) {
                            s_layoutContextVk = newSourceVk;
                            s_layoutContextPreferredIndex = -1;
                        }

                        if (s_layoutPendingCustomKeyRemovalVk == sourceVk) {
                            s_layoutPendingCustomKeyRemovalVk = newSourceVk;
                        }

                        s_layoutContextOpenedFromCustomKey = true;
                        s_layoutAddedRebindIndex = -1;
                        for (auto& snapshot : s_layoutKeyModeSnapshots) { snapshot.reset(); }
                        syncUnicodeEditBuffers();
                        g_configIsDirty = true;
                        if (movedRebindCount > 0) {
                            std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                            RebuildHotkeyMainKeys_Internal();
                        }
                        return true;
                    };

                    auto queueCustomLayoutKeyRemoval = [&](KeyCode sourceVk) {
                        const bool builtInSourceKey = containsLayoutSourceKey(builtInLayoutKeys, sourceVk);
                        const bool isStoredCustomKey = containsLayoutSourceKey(g_config.keyRebinds.layoutExtraKeys, sourceVk);
                        const bool isFallbackOnlyCustomKey = !builtInSourceKey && countRebindsForSourceKey(sourceVk) > 0;
                        if (sourceVk == 0 || (!isStoredCustomKey && !isFallbackOnlyCustomKey)) {
                            return;
                        }

                        const int savedRebindCount = countRebindsForSourceKey(sourceVk);
                        if (builtInSourceKey) {
                            (void)removeCustomLayoutKeyOnly(sourceVk);
                            return;
                        }

                        if (savedRebindCount <= 0) {
                            removeCustomLayoutKeyAndRebinds(sourceVk);
                            return;
                        }

                        s_layoutPendingCustomKeyRemovalVk = sourceVk;
                        s_layoutPendingCustomKeyRemovalRebindCount = savedRebindCount;
                        openRemoveCustomKeyConfirmPopup = true;
                    };

                    auto isNonTypableTextVk = [&](KeyCode vk) -> bool {
                        if (vk == 0) return false;
                        KeyRebind candidate;
                        candidate.enabled = true;
                        candidate.fromKey = vk;
                        return DoesKeyRebindTriggerCannotType(candidate);
                    };

                    auto resolveBaseTypesVkFor = [&](const KeyRebind* rb, KeyCode originalVk) -> KeyCode {
                        if (isBaseTypesOutputDisabled(rb)) return 0;

                        KeyCode textVk = (rb && rb->useCustomOutput && rb->customOutputVK != 0) ? rb->customOutputVK : originalVk;
                        if (textVk == 0) textVk = originalVk;
                        return textVk;
                    };

                    auto resolveTypesVkFor = [&](const KeyRebind* rb, KeyCode originalVk, bool useShiftLayer) -> KeyCode {
                        KeyCode textVk = resolveBaseTypesVkFor(rb, originalVk);
                        if (rb && useShiftLayer && rb->shiftLayerEnabled) {
                            if (isShiftTypesOutputDisabled(rb)) return 0;
                            if (rb->shiftLayerOutputVK != 0) {
                                textVk = rb->shiftLayerOutputVK;
                            }
                        }
                        return textVk;
                    };

                    auto resolveTriggerVkFor = [&](const KeyRebind* rb, KeyCode originalVk) -> KeyCode {
                        if (isTriggerOutputDisabled(rb)) return 0;
                        KeyCode triggerVk = rb ? rb->toKey : originalVk;
                        if (triggerVk == 0) triggerVk = originalVk;
                        return triggerVk;
                    };

                    auto resolveTriggerScanFor = [&](const KeyRebind* rb, KeyCode originalVk) -> ScanCode {
                        const KeyCode triggerVk = resolveTriggerVkFor(rb, originalVk);
                        if (triggerVk == 0) return 0;
                        ScanCode displayScan = (rb && rb->useCustomOutput && rb->customOutputScanCode != 0) ? rb->customOutputScanCode
                                                                                                            : platform::KeyToScanCode(triggerVk);
                        if (displayScan != 0 && (displayScan & 0xFF00) == 0) {
                            ScanCode derived = platform::KeyToScanCode(triggerVk);
                            if ((derived & 0xFF00) != 0 && ((derived & 0xFF) == (displayScan & 0xFF))) { displayScan = derived; }
                        }
                        return displayScan;
                    };

                    auto cannotTypeFor = [&](const KeyRebind* rb, KeyCode originalVk) -> bool {
                        KeyRebind candidate;
                        if (rb != nullptr) {
                            candidate = *rb;
                        }
                        if (candidate.fromKey == 0) {
                            candidate.fromKey = originalVk;
                            candidate.enabled = true;
                        }
                        return DoesKeyRebindTriggerCannotType(candidate);
                    };

                    auto typesValueForDisplay = [&](const KeyRebind* rb, KeyCode originalVk) -> std::string {
                        if (isConsumeOnlyLayoutRebind(rb)) return tr("label.none");
                        if (isBaseTypesOutputDisabled(rb)) return tr("label.none");
                        if (cannotTypeFor(rb, originalVk)) return tr("inputs.cannot_type");
                        if (rb && rb->useCustomOutput && rb->customOutputUnicode != 0) {
                            return codepointToDisplay((uint32_t)rb->customOutputUnicode);
                        }

                        KeyCode textVk = resolveTypesVkFor(rb, originalVk, false);
                        if (isNonTypableTextVk(textVk)) return tr("inputs.cannot_type");
                        return normalizeMouseButtonLabel(VkToString(textVk));
                    };

                    auto typesShiftValueForDisplay = [&](const KeyRebind* rb, KeyCode originalVk) -> std::string {
                        if (isConsumeOnlyLayoutRebind(rb)) return tr("label.none");
                        if (isShiftTypesOutputDisabled(rb)) return tr("label.none");
                        if (cannotTypeFor(rb, originalVk)) return tr("inputs.cannot_type");
                        if (!hasShiftLayerOverride(rb, originalVk)) return typesValueForDisplay(rb, originalVk);
                        if (rb->shiftLayerEnabled && rb->shiftLayerOutputUnicode != 0) {
                            return codepointToDisplay((uint32_t)rb->shiftLayerOutputUnicode);
                        }

                        KeyCode textVk = resolveTypesVkFor(rb, originalVk, true);
                        if (isNonTypableTextVk(textVk)) return tr("inputs.cannot_type");
                        return normalizeMouseButtonLabel(VkToString(textVk));
                    };

                    const std::string cannotTypeText = tr("inputs.cannot_type");
                    auto keyboardLayoutIndicatorText = [&](const std::string& text) -> std::string {
                        return text == cannotTypeText ? std::string("CT") : text;
                    };

                    auto defaultLayoutChangesKey = [&](KeyCode vk) {
                        return std::any_of(g_config.keyRebinds.rebinds.begin(), g_config.keyRebinds.rebinds.end(), [&](const KeyRebind& other) {
                            return other.enabled && other.cursorState == kKeyRebindCursorStateAny &&
                                   MatchesConfiguredInputKeyEvent(vk, vk, other.fromKey) && !isNoOpRebindForKey(other, other.fromKey);
                        });
                    };

                    // In a cursor-state layout, a key set to itself undoes what the default layout does to it.
                    auto overridesDefaultLayout = [&](const KeyRebind& r) {
                        return r.cursorState != kKeyRebindCursorStateAny && defaultLayoutChangesKey(r.fromKey);
                    };

                    auto isConfiguredLayoutRebind = [&](const KeyRebind* rb, KeyCode originalVk) -> bool {
                        if (!rb || rb->fromKey == 0) return false;
                        if (isConsumeOnlyLayoutRebind(rb)) return true;
                        if (isTriggerOutputDisabled(rb)) return true;
                        if (isBaseTypesOutputDisabled(rb)) return true;
                        if (rb->toKey != 0 && rb->toKey != originalVk) return true;
                        if (rb->customOutputScanCode != 0) return true;
                        if (rb->customOutputUnicode != 0) return true;
                        if (rb->customOutputVK != 0 && rb->customOutputVK != originalVk) return true;
                        if (rb->baseOutputShifted) return true;
                        if (rb->shiftLayerUsesCapsLock) return true;
                        if (hasShiftLayerOverride(rb, originalVk)) return true;
                        return rb->enabled && isNoOpRebindForKey(*rb, originalVk) && overridesDefaultLayout(*rb);
                    };

                    // The rebind of the default layout that the key uses in a cursor-state layout without an entry of its own.
                    auto findInheritedRebindForKey = [&](KeyCode vk) -> const KeyRebind* {
                        if (s_keyboardLayoutCursorStateView == kKeyboardLayoutCursorStateViewAny || findRebindForKey(vk)) return nullptr;
                        for (const auto& r : g_config.keyRebinds.rebinds) {
                            if (!r.enabled || r.cursorState != kKeyRebindCursorStateAny ||
                                !MatchesConfiguredInputKeyEvent(vk, vk, r.fromKey)) {
                                continue;
                            }
                            return isConfiguredLayoutRebind(&r, r.fromKey) ? &r : nullptr;
                        }
                        return nullptr;
                    };

                    auto findShownRebindForKey = [&](KeyCode vk, bool& inherited) -> const KeyRebind* {
                        const KeyRebind* own = findRebindForKey(vk);
                        const KeyRebind* fromDefault = own ? nullptr : findInheritedRebindForKey(vk);
                        inherited = fromDefault != nullptr;
                        return own ? own : fromDefault;
                    };

                    const ImVec4 inheritedTextColor(0.50f, 0.72f, 1.00f, 1.00f);
                    constexpr ImU32 kInheritedOutline = IM_COL32(100, 150, 225, 200);

                    auto renderLayoutKeyTooltip = [&](KeyCode vk, const std::string& keyName, const KeyRebind* rb, bool inherited,
                                                      const char* hint) {
                        ImGui::BeginTooltip();
                        ImGui::Text("%s (%u)", keyName.c_str(), static_cast<unsigned>(vk));
                        if (isConfiguredLayoutRebind(rb, vk)) {
                            if (isConsumeOnlyLayoutRebind(rb)) {
                                ImGui::TextUnformatted(trc("label.disabled"));
                            } else {
                                const KeyCode triggerVk = resolveTriggerVkFor(rb, vk);
                                const std::string triggers =
                                    (triggerVk == 0) ? std::string(layoutNoneLabel)
                                                     : normalizeMouseButtonLabel(scanCodeToDisplayName(resolveTriggerScanFor(rb, vk), triggerVk));
                                ImGui::TextUnformatted(tr("inputs.types_format", typesValueForDisplay(rb, vk)).c_str());
                                if (hasShiftLayerOverride(rb, vk)) {
                                    ImGui::TextUnformatted(tr("inputs.types_shift_format", typesShiftValueForDisplay(rb, vk)).c_str());
                                }
                                ImGui::TextUnformatted(tr("inputs.triggers_format", triggers).c_str());
                            }
                            if (!rb->enabled) { ImGui::TextDisabled("%s", trc("inputs.rebind_is_off")); }
                        }
                        if (inherited) { ImGui::TextColored(inheritedTextColor, "%s", trc("inputs.inherited_from_default")); }
                        ImGui::TextUnformatted(hint);
                        ImGui::EndTooltip();
                    };

                    extern std::atomic<bool> g_isGameFocused;
                    const bool keyboardLayoutGameFocused = g_isGameFocused.load(std::memory_order_acquire);

                    auto drawKeyCell = [&](KeyCode vk, const char* label, const ImVec2& pMin, const ImVec2& pMax, const KeyRebind* rb,
                                           bool inherited) {
                        const bool hovered = ImGui::IsItemHovered();
                        const bool physDown = keyboardLayoutGameFocused && !isScrollWheelVk(vk) && platform::IsKeyDownNow(vk);
                        const bool active = ImGui::IsItemActive() || physDown;

                        struct KeyTheme {
                            ImU32 top;
                            ImU32 bottom;
                            ImU32 border;
                            ImU32 text;
                        };

                        auto clamp255 = [](int v) -> int { return v < 0 ? 0 : (v > 255 ? 255 : v); };
                        auto adjust = [&](ImU32 c, int add) -> ImU32 {
                            int r = (int)(c & 0xFF);
                            int g = (int)((c >> 8) & 0xFF);
                            int b = (int)((c >> 16) & 0xFF);
                            int a = (int)((c >> 24) & 0xFF);
                            r = clamp255(r + add);
                            g = clamp255(g + add);
                            b = clamp255(b + add);
                            return (ImU32)(r | (g << 8) | (b << 16) | (a << 24));
                        };

                        auto themeForVk = [&](KeyCode v) -> KeyTheme {
                            const bool isMouse = (v == Key::MouseLeft || v == Key::MouseRight || v == Key::MouseMiddle || v == Key::MouseX1 || v == Key::MouseX2);
                            const bool isFn = (v == Key::Escape || (v >= Key::F1 && v <= Key::F24) || v == Key::PrintScreen || v == Key::ScrollLock || v == Key::Pause);
                            const bool isMod = (v == Key::Shift || v == Key::LeftShift || v == Key::RightShift || v == Key::Control || v == Key::LeftControl ||
                                                v == Key::RightControl || v == Key::Alt || v == Key::LeftAlt || v == Key::RightAlt || v == Key::LeftSuper || v == Key::RightSuper ||
                                                v == Key::Tab || v == Key::CapsLock || v == Key::Backspace || v == Key::Enter || v == Key::Space || v == Key::ContextMenu);
                            const bool isNav = (v == Key::Insert || v == Key::Delete || v == Key::Home || v == Key::End || v == Key::PageUp || v == Key::PageDown ||
                                                v == Key::Up || v == Key::Down || v == Key::Left || v == Key::Right);
                            const bool isNum = (v >= Key::Numpad0 && v <= Key::Numpad9) || v == Key::NumpadAdd || v == Key::NumpadSubtract || v == Key::NumpadMultiply ||
                                                v == Key::NumpadDivide || v == Key::NumpadDecimal || v == Key::NumLock;

                            KeyTheme t{ IM_COL32(80, 86, 98, 255), IM_COL32(45, 49, 60, 255), IM_COL32(18, 18, 20, 255),
                                        IM_COL32(245, 245, 245, 255) };
                            if (isMod) {
                                t.top = IM_COL32(72, 78, 92, 255);
                                t.bottom = IM_COL32(38, 42, 52, 255);
                            }
                            if (isFn) {
                                t.top = IM_COL32(92, 80, 74, 255);
                                t.bottom = IM_COL32(52, 42, 38, 255);
                            }
                            if (isNav) {
                                t.top = IM_COL32(78, 86, 104, 255);
                                t.bottom = IM_COL32(40, 45, 56, 255);
                            }
                            if (isNum) {
                                t.top = IM_COL32(72, 88, 90, 255);
                                t.bottom = IM_COL32(36, 46, 48, 255);
                            }
                            if (isMouse) {
                                t.top = IM_COL32(88, 90, 108, 255);
                                t.bottom = IM_COL32(44, 46, 60, 255);
                            }
                            return t;
                        };

                        KeyTheme theme = themeForVk(vk);
                        theme.bottom = adjust(theme.bottom, 10);
                        if (hovered) {
                            theme.top = adjust(theme.top, 12);
                            theme.bottom = adjust(theme.bottom, 10);
                        }
                        if (active) {
                            theme.top = adjust(theme.top, -8);
                            theme.bottom = adjust(theme.bottom, -16);
                        }

                        const ImVec2 size = ImVec2(pMax.x - pMin.x, pMax.y - pMin.y);
                        const float shadow = 2.0f * keyboardScale;
                        const ImVec2 pressOff = active ? ImVec2(0.0f, 1.2f * keyboardScale) : ImVec2(0, 0);

                        dl->AddRectFilled(ImVec2(pMin.x + shadow, pMin.y + shadow), ImVec2(pMax.x + shadow, pMax.y + shadow),
                                          IM_COL32(0, 0, 0, 90), rounding);

                        const ImVec2 kMin = ImVec2(pMin.x + pressOff.x, pMin.y + pressOff.y);
                        const ImVec2 kMax = ImVec2(pMax.x + pressOff.x, pMax.y + pressOff.y);

                        dl->AddRectFilled(kMin, kMax, theme.bottom, rounding);
                        const float split = 0.70f;
                        const ImVec2 kMid = ImVec2(kMax.x, kMin.y + (kMax.y - kMin.y) * split);
                        dl->AddRectFilled(kMin, kMid, theme.top, rounding, ImDrawFlags_RoundCornersTop);

                        dl->AddLine(ImVec2(kMin.x + 2, kMin.y + 1), ImVec2(kMax.x - 2, kMin.y + 1), IM_COL32(255, 255, 255, 18), 1.0f);

                        dl->AddRect(kMin, kMax, theme.border, rounding, 0, 1.0f);

                        const bool disabledOutput = isConsumeOnlyLayoutRebind(rb);
                        const bool hasConfigured = isConfiguredLayoutRebind(rb, vk);
                        if (hasConfigured) {
                            const bool warningState = disabledOutput || isTriggerOutputDisabled(rb) ||
                                                      isBaseTypesOutputDisabled(rb) || isShiftTypesOutputDisabled(rb) || !rb->enabled;
                            const ImU32 outline = inherited      ? kInheritedOutline
                                                  : warningState ? IM_COL32(255, 170, 0, 255)
                                                                 : IM_COL32(0, 220, 110, 255);
                            dl->AddRect(kMin, kMax, outline, rounding, 0, inherited ? 1.5f : 3.0f);
                            const ImU32 tint = inherited      ? IM_COL32(100, 150, 225, 20)
                                               : warningState ? IM_COL32(255, 165, 0, 35)
                                                              : IM_COL32(0, 190, 95, 30);
                            dl->AddRectFilled(kMin, kMax, tint, rounding);
                        }

                        const float padX = 6.0f * keyboardScale;
                        const float padY = 4.0f * keyboardScale;

                        const bool isNoOp = [&]() -> bool {
                            if (!hasConfigured) return false;
                            if (disabledOutput) return false;
                            if (isTriggerOutputDisabled(rb) || isBaseTypesOutputDisabled(rb) || isShiftTypesOutputDisabled(rb)) return false;
                            if (rb->toKey != vk) return false;
                            if (rb->customOutputVK != 0 && rb->customOutputVK != rb->toKey) return false;
                            if (rb->customOutputUnicode != 0) return false;
                            if (rb->customOutputScanCode != 0) return false;
                            if (rb->baseOutputShifted) return false;
                            if (hasShiftLayerOverride(rb, vk)) return false;
                            return true;
                        }();
                        const bool showRebindInfo = hasConfigured && !isNoOp;
                        KeyCode triggerVK = (showRebindInfo && !disabledOutput) ? resolveTriggerVkFor(rb, vk) : vk;
                        ScanCode outScan = (showRebindInfo && !disabledOutput) ? resolveTriggerScanFor(rb, vk) : 0;
                        const std::string primaryText = disabledOutput
                                                            ? std::string(layoutNoneLabel)
                                                            : (showRebindInfo ? keyboardLayoutIndicatorText(typesValueForDisplay(rb, vk))
                                                                              : std::string(label));
                        const std::string secondaryText = (showRebindInfo && !disabledOutput)
                                                              ? ((triggerVK == 0) ? std::string(layoutNoneLabel)
                                                                                  : normalizeMouseButtonLabel(scanCodeToDisplayName(outScan, triggerVK)))
                                                              : std::string();
                        const bool showShiftLayerText = showRebindInfo && !disabledOutput && hasShiftLayerOverride(rb, vk);
                        const std::string shiftLayerText = showShiftLayerText
                                                               ? keyboardLayoutIndicatorText(normalizeMouseButtonLabel(typesShiftValueForDisplay(rb, vk)))
                                                               : std::string();
                        const bool showSecondaryText = showRebindInfo && !secondaryText.empty();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyLabels(vk, primaryText, secondaryText, shiftLayerText);
#endif

                        ImFont* fLabel = g_keyboardLayoutPrimaryFont ? g_keyboardLayoutPrimaryFont : ImGui::GetFont();
                        ImFont* fSecondary = g_keyboardLayoutSecondaryFont ? g_keyboardLayoutSecondaryFont : fLabel;
                        auto snapPxText = [](float v) -> float { return floorf(v + 0.5f); };
                        auto snapFontSize = [](float v) -> float {
                            float s = floorf(v + 0.5f);
                            if (s < 8.0f) s = 8.0f;
                            return s;
                        };
                        auto fitTextToWidth = [&](ImFont* font, float desiredFontSize, const std::string& text, float availWidth,
                                                  float minFontSize) {
                            float fontSize = desiredFontSize;
                            ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text.c_str());

                            if (availWidth > 1.0f && textSize.x > availWidth) {
                                const float widthScale = availWidth / (textSize.x + 0.001f);
                                fontSize = desiredFontSize * widthScale;
                                if (fontSize < minFontSize) fontSize = minFontSize;
                                textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text.c_str());

                                if (textSize.x > availWidth && fontSize > minFontSize) {
                                    const float exactScale = availWidth / (textSize.x + 0.001f);
                                    float refinedFontSize = fontSize * exactScale;
                                    if (refinedFontSize < minFontSize) refinedFontSize = minFontSize;
                                    if (refinedFontSize < fontSize) {
                                        fontSize = refinedFontSize;
                                        textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text.c_str());
                                    }
                                }
                            }

                            return std::pair<float, ImVec2>(fontSize, textSize);
                        };
                        auto centerTextXWithin = [&](float minX, float maxX, float textWidth) {
                            const float availWidth = maxX - minX;
                            float x = snapPxText(minX + (availWidth - textWidth) * 0.5f);
                            const float maxStartX = maxX - textWidth;
                            if (maxStartX >= minX) {
                                if (x < minX) x = snapPxText(minX);
                                if (x > maxStartX) x = snapPxText(maxStartX);
                            }
                            return x;
                        };

                        const float textAvailW = size.x - padX * 2.0f;
                        const float textAvailH = size.y - padY * 2.0f;
                        const float textMinX = kMin.x + padX;
                        const float textMaxX = kMax.x - padX;
                        float layoutTextBoost = 0.85f + 0.35f * s_keyboardLayoutScale;
                        if (layoutTextBoost < 0.85f) layoutTextBoost = 0.85f;
                        if (layoutTextBoost > 1.85f) layoutTextBoost = 1.85f;

                        float shiftLayerFs = 0.0f;
                        ImVec2 shiftLayerSz = ImVec2(0.0f, 0.0f);
                        float shiftLayerBodyOffset = 0.0f;
                        float shiftLayerBodyMinX = textMinX;
                        if (showShiftLayerText) {
                            shiftLayerFs = snapFontSize(fSecondary->LegacySize * (0.70f + 0.10f * s_keyboardLayoutScale));
                            shiftLayerSz = fSecondary->CalcTextSizeA(shiftLayerFs, FLT_MAX, 0.0f, shiftLayerText.c_str());
                            const float shiftAvailW = textAvailW * (showSecondaryText ? 0.42f : 0.50f);
                            if (shiftAvailW > 6.0f) {
                                const auto fittedShift = fitTextToWidth(fSecondary, shiftLayerFs, shiftLayerText, shiftAvailW, 6.0f);
                                shiftLayerFs = fittedShift.first;
                                shiftLayerSz = fittedShift.second;
                            }

                            const float bodyOffsetCap = textAvailH * (showSecondaryText ? 0.10f : 0.06f);
                            if (bodyOffsetCap > 0.0f && shiftLayerSz.y > 0.0f) {
                                shiftLayerBodyOffset = snapPxText(shiftLayerSz.y * (showSecondaryText ? 0.28f : 0.18f));
                                if (shiftLayerBodyOffset > bodyOffsetCap) shiftLayerBodyOffset = snapPxText(bodyOffsetCap);
                            }

                            const float shiftTextGapX = snapPxText((showSecondaryText ? 4.0f : 5.0f) * keyboardScale);
                            const float candidateBodyMinX = snapPxText(textMinX + shiftLayerSz.x + shiftTextGapX);
                            const float maxBodyMinX = textMaxX - 6.0f;
                            if (candidateBodyMinX < maxBodyMinX) shiftLayerBodyMinX = candidateBodyMinX;
                        }

                        const float bodyTextAvailH = (shiftLayerBodyOffset < textAvailH) ? (textAvailH - shiftLayerBodyOffset) : textAvailH;
                        const float bodyTextTopY = kMin.y + padY + ((shiftLayerBodyOffset < textAvailH) ? shiftLayerBodyOffset : 0.0f);
                        const float bodyTextMinX = showShiftLayerText ? shiftLayerBodyMinX : textMinX;
                        const float bodyTextAvailW = textMaxX - bodyTextMinX;

                        float labelFontSize = fLabel->LegacySize * layoutTextBoost;
                        ImVec2 labelSz = fLabel->CalcTextSizeA(labelFontSize, FLT_MAX, 0.0f, primaryText.c_str());

                        if (bodyTextAvailW > 8.0f) {
                            const auto fittedPrimary = fitTextToWidth(fLabel, snapFontSize(labelFontSize), primaryText, bodyTextAvailW, 6.0f);
                            labelFontSize = fittedPrimary.first;
                            labelSz = fittedPrimary.second;
                        }

                        const ImU32 shiftCol = (rb && !rb->enabled) ? IM_COL32(255, 220, 170, 215) : IM_COL32(220, 238, 255, 220);
                        const ImU32 infoCol = (rb && !rb->enabled) ? IM_COL32(255, 220, 170, 235) : IM_COL32(245, 245, 245, 235);

                        if (showShiftLayerText && showSecondaryText) {
                            ImFont* fTopRow = fLabel;
                            const float topRowBoost = 1.12f;
                            const float pairTopPadY = snapPxText((padY * 0.40f) - (0.5f * keyboardScale));
                            const float pairBottomPadY = snapPxText(padY * 0.55f);
                            const float pairTextAvailH = size.y - pairTopPadY - pairBottomPadY;

                            float topRowFs = snapFontSize(fTopRow->LegacySize * layoutTextBoost * topRowBoost);
                            ImVec2 shiftSz = ImVec2(0.0f, 0.0f);
                            ImVec2 primarySz = ImVec2(0.0f, 0.0f);
                            auto recalcTopPair = [&]() {
                                shiftSz = fTopRow->CalcTextSizeA(topRowFs, FLT_MAX, 0.0f, shiftLayerText.c_str());
                                primarySz = fTopRow->CalcTextSizeA(topRowFs, FLT_MAX, 0.0f, primaryText.c_str());
                            };
                            recalcTopPair();

                            float secondaryFs = snapFontSize(fSecondary->LegacySize * layoutTextBoost);
                            ImVec2 secondarySz = fSecondary->CalcTextSizeA(secondaryFs, FLT_MAX, 0.0f, secondaryText.c_str());
                            if (textAvailW > 8.0f) {
                                const auto fittedSecondary =
                                    fitTextToWidth(fSecondary, secondaryFs, secondaryText, textAvailW, 6.0f);
                                secondaryFs = fittedSecondary.first;
                                secondarySz = fittedSecondary.second;
                            }

                            float topGapX = snapPxText(2.0f * keyboardScale);
                            if (topGapX < 1.0f) topGapX = 1.0f;

                            auto fitTopPair = [&]() {
                                float combinedW = shiftSz.x + topGapX + primarySz.x;
                                if (textAvailW > 8.0f && combinedW > textAvailW) {
                                    float fit = textAvailW / (combinedW + 0.001f);
                                    if (fit < 1.0f) {
                                        topRowFs = (topRowFs * fit < 6.0f) ? 6.0f : topRowFs * fit;
                                        recalcTopPair();
                                        combinedW = shiftSz.x + topGapX + primarySz.x;
                                    }

                                    if (combinedW > textAvailW) {
                                        const float widestTopLabel = (shiftSz.x > primarySz.x) ? shiftSz.x : primarySz.x;
                                        if (widestTopLabel > 0.0f) {
                                            const float maxWidthFit = (textAvailW - topGapX) / (widestTopLabel + 0.001f);
                                            if (maxWidthFit < 1.0f) {
                                                topRowFs = (topRowFs * maxWidthFit < 6.0f) ? 6.0f : topRowFs * maxWidthFit;
                                                recalcTopPair();
                                            }
                                        }
                                    }
                                }
                            };

                            fitTopPair();

                            float lineGap = snapPxText(1.0f * keyboardScale);
                            if (lineGap < 1.0f) lineGap = 1.0f;

                            float topRowH = (shiftSz.y > primarySz.y) ? shiftSz.y : primarySz.y;
                            float totalH = topRowH + lineGap + secondarySz.y;
                            if (pairTextAvailH > 0.0f && totalH > pairTextAvailH) {
                                const float fit = pairTextAvailH / (totalH + 0.001f);
                                if (fit < 1.0f) {
                                    topRowFs = (topRowFs * fit < 6.0f) ? 6.0f : topRowFs * fit;
                                    secondaryFs = (secondaryFs * fit < 6.0f) ? 6.0f : secondaryFs * fit;

                                    recalcTopPair();
                                    if (textAvailW > 8.0f) {
                                        const auto fittedSecondary =
                                            fitTextToWidth(fSecondary, secondaryFs, secondaryText, textAvailW, 6.0f);
                                        secondaryFs = fittedSecondary.first;
                                        secondarySz = fittedSecondary.second;
                                    } else {
                                        secondarySz = fSecondary->CalcTextSizeA(secondaryFs, FLT_MAX, 0.0f, secondaryText.c_str());
                                    }

                                    fitTopPair();
                                    topRowH = (shiftSz.y > primarySz.y) ? shiftSz.y : primarySz.y;
                                    totalH = topRowH + lineGap + secondarySz.y;
                                }
                            }

                            const float combinedTopW = shiftSz.x + topGapX + primarySz.x;
                            float topY = snapPxText(kMin.y + pairTopPadY);
                            float secondaryY = snapPxText(kMax.y - pairBottomPadY - secondarySz.y);
                            if (secondaryY < topY + topRowH + lineGap) {
                                float startY = snapPxText(kMin.y + pairTopPadY + (pairTextAvailH - totalH) * 0.5f);
                                if (startY < kMin.y + pairTopPadY) startY = snapPxText(kMin.y + pairTopPadY);
                                topY = startY;
                                secondaryY = snapPxText(topY + topRowH + lineGap);
                            }

                            const float pairStartX = centerTextXWithin(textMinX, textMaxX, combinedTopW);
                            const float shiftX = pairStartX;
                            const float primaryX = snapPxText(shiftX + shiftSz.x + topGapX);
                            const float shiftY = snapPxText(topY + (topRowH - shiftSz.y) * 0.5f);
                            const float primaryY = snapPxText(topY + (topRowH - primarySz.y) * 0.5f);
                            const float secondaryX = centerTextXWithin(textMinX, textMaxX, secondarySz.x);

                            dl->AddText(fTopRow, topRowFs, ImVec2(shiftX, shiftY), shiftCol, shiftLayerText.c_str());
                            dl->AddText(fTopRow, topRowFs, ImVec2(primaryX, primaryY), theme.text, primaryText.c_str());
                            dl->AddText(fSecondary, secondaryFs, ImVec2(secondaryX, secondaryY), infoCol, secondaryText.c_str());
                        } else if (!showRebindInfo || !showSecondaryText) {
                            if (showShiftLayerText) {
                                float shiftX = snapPxText(textMinX);
                                const float shiftMaxX = textMaxX - shiftLayerSz.x;
                                if (shiftMaxX >= textMinX && shiftX > shiftMaxX) shiftX = snapPxText(shiftMaxX);

                                float shiftY = snapPxText(kMin.y + padY - 1.0f * keyboardScale);
                                const float shiftMaxY = kMax.y - padY - shiftLayerSz.y;
                                if (shiftMaxY >= kMin.y + padY && shiftY > shiftMaxY) shiftY = snapPxText(shiftMaxY);

                                dl->AddText(fSecondary, shiftLayerFs, ImVec2(shiftX, shiftY), shiftCol, shiftLayerText.c_str());
                            }

                            const float maxByHeight = bodyTextAvailH * 0.98f;
                            if (maxByHeight > 0.0f && labelFontSize > maxByHeight) {
                                labelFontSize = maxByHeight;
                                labelSz = fLabel->CalcTextSizeA(labelFontSize, FLT_MAX, 0.0f, primaryText.c_str());
                                if (bodyTextAvailW > 8.0f) {
                                    const auto fittedPrimary = fitTextToWidth(fLabel, labelFontSize, primaryText, bodyTextAvailW, 6.0f);
                                    labelFontSize = fittedPrimary.first;
                                    labelSz = fittedPrimary.second;
                                }
                            }

                            float x = centerTextXWithin(bodyTextMinX, textMaxX, labelSz.x);
                            float y = snapPxText(bodyTextTopY + (bodyTextAvailH - labelSz.y) * 0.5f);
                            if (showShiftLayerText) {
                                const float shiftAlignedY = snapPxText(kMin.y + padY - 1.0f * keyboardScale + (shiftLayerSz.y - labelSz.y) * 0.5f);
                                const float shiftMaxY = kMax.y - padY - labelSz.y;
                                y = shiftAlignedY;
                                if (shiftMaxY >= bodyTextTopY && y > shiftMaxY) y = snapPxText(shiftMaxY);
                            }
                            if (y < bodyTextTopY) y = snapPxText(bodyTextTopY);
                            dl->AddText(fLabel, labelFontSize, ImVec2(x, y), theme.text, primaryText.c_str());
                        } else {
                            ImFont* f = fLabel;

                            float primaryFs = labelFontSize;
                            ImVec2 primarySz = f->CalcTextSizeA(primaryFs, FLT_MAX, 0.0f, primaryText.c_str());

                            float secondaryFs = fSecondary->LegacySize * layoutTextBoost;
                            ImVec2 secondarySz = fSecondary->CalcTextSizeA(secondaryFs, FLT_MAX, 0.0f, secondaryText.c_str());
                            if (bodyTextAvailW > 8.0f) {
                                const auto fittedSecondary =
                                    fitTextToWidth(fSecondary, snapFontSize(secondaryFs), secondaryText, bodyTextAvailW, 6.0f);
                                secondaryFs = fittedSecondary.first;
                                secondarySz = fittedSecondary.second;
                            }

                            float lineGap = snapPxText(1.0f * keyboardScale);
                            if (lineGap < 1.0f) lineGap = 1.0f;

                            float totalH = primarySz.y + lineGap + secondarySz.y;
                            if (bodyTextAvailH > 0.0f && totalH > bodyTextAvailH) {
                                float fit = bodyTextAvailH / (totalH + 0.001f);
                                if (fit < 1.0f) {
                                    primaryFs *= fit;
                                    secondaryFs *= fit;
                                    if (bodyTextAvailW > 8.0f) {
                                        const auto fittedPrimary = fitTextToWidth(f, primaryFs, primaryText, bodyTextAvailW, 6.0f);
                                        primaryFs = fittedPrimary.first;
                                        primarySz = fittedPrimary.second;

                                        const auto fittedSecondary = fitTextToWidth(fSecondary, secondaryFs, secondaryText, bodyTextAvailW, 6.0f);
                                        secondaryFs = fittedSecondary.first;
                                        secondarySz = fittedSecondary.second;
                                    } else {
                                        primarySz = f->CalcTextSizeA(primaryFs, FLT_MAX, 0.0f, primaryText.c_str());
                                        secondarySz = fSecondary->CalcTextSizeA(secondaryFs, FLT_MAX, 0.0f, secondaryText.c_str());
                                    }
                                    totalH = primarySz.y + lineGap + secondarySz.y;
                                }
                            }

                            float startY = snapPxText(bodyTextTopY + (bodyTextAvailH - totalH) * 0.5f);
                            if (startY < bodyTextTopY) startY = snapPxText(bodyTextTopY);

                            float x1 = centerTextXWithin(bodyTextMinX, textMaxX, primarySz.x);
                            dl->AddText(f, primaryFs, ImVec2(x1, startY), theme.text, primaryText.c_str());

                            float y2 = snapPxText(startY + primarySz.y + lineGap);
                            float x2 = centerTextXWithin(bodyTextMinX, textMaxX, secondarySz.x);

                            dl->AddText(fSecondary, secondaryFs, ImVec2(x2, y2), infoCol, secondaryText.c_str());
                        }

                        if (wasLayoutKeyClicked()) {
                            openRebindContextFor(vk, false);
                        }
                    };

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                    if (const KeyCode requestedContextVk = ConsumeGuiTestOpenKeyboardLayoutContextRequest(); requestedContextVk != 0) {
                        const bool requestOpenedFromCustomKey =
                            containsLayoutSourceKey(g_config.keyRebinds.layoutExtraKeys, requestedContextVk) ||
                            !containsLayoutSourceKey(builtInLayoutKeys, requestedContextVk);
                        openRebindContextFor(requestedContextVk, requestOpenedFromCustomKey);
                    }
#endif

                    bool haveNumpadPlusAnchor = false;
                    ImVec2 numpadPlusAnchorMin = ImVec2(0, 0);
                    ImVec2 numpadPlusAnchorMax = ImVec2(0, 0);
                    bool haveNumpadEnterAnchor = false;
                    ImVec2 numpadEnterAnchorMin = ImVec2(0, 0);
                    ImVec2 numpadEnterAnchorMax = ImVec2(0, 0);

                    auto snapPx = [](float v) -> float { return (float)(int)(v + 0.5f); };

                    for (size_t rowIdx = 0; rowIdx < rows.size(); ++rowIdx) {
                        float xCursor = layoutStart.x;
                        float yCursor = layoutStart.y + (float)rowIdx * (keyH + gap);

                        for (size_t colIdx = 0; colIdx < rows[rowIdx].size(); ++colIdx) {
                            const KeyCell& kc = rows[rowIdx][colIdx];
                            const float keyW = kc.w * pitchX;

                            ImGui::SetCursorPos(ImVec2(snapPx(xCursor), snapPx(yCursor)));
                            if (kc.vk == 0) {
                                ImGui::Dummy(ImVec2(keyW, keyH));
                                xCursor += keyW;
                                xCursor = snapPx(xCursor);
                                continue;
                            }

                            if (kc.vk == Key::NumpadAdd && rowIdx == 2) {
                                const ImVec2 aMin = ImGui::GetCursorScreenPos();
                                ImGui::Dummy(ImVec2(keyW, keyH));
                                const ImVec2 aMax = ImVec2(aMin.x + keyW, aMin.y + keyH);
                                haveNumpadPlusAnchor = true;
                                numpadPlusAnchorMin = aMin;
                                numpadPlusAnchorMax = aMax;
                                xCursor += keyW;
                                xCursor = snapPx(xCursor);
                                continue;
                            }

                            if (kc.vk == Key::Enter && rowIdx == 4 && kc.w < 1.6f) {
                                const ImVec2 aMin = ImGui::GetCursorScreenPos();
                                ImGui::Dummy(ImVec2(keyW, keyH));
                                const ImVec2 aMax = ImVec2(aMin.x + keyW, aMin.y + keyH);
                                haveNumpadEnterAnchor = true;
                                numpadEnterAnchorMin = aMin;
                                numpadEnterAnchorMax = aMax;
                                xCursor += keyW;
                                xCursor = snapPx(xCursor);
                                continue;
                            }

                            ImGui::PushID((int)(rowIdx * 1000 + colIdx));
                            ImGui::InvisibleButton("##key", ImVec2(keyW, keyH),
                                                  ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

                            const ImVec2 pMin = ImGui::GetItemRectMin();
                            const ImVec2 pMax = ImGui::GetItemRectMax();
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            RecordGuiTestKeyboardLayoutKeyRect(kc.vk, pMin, pMax);
#endif

                            KeyCode displayVk = kc.vk;
                            if (auto it = vkSwap.find(kc.vk); it != vkSwap.end()) {
                                displayVk = it->second;
                            }
                            const char* displayLabel = (displayVk != kc.vk) ? nullptr : kc.labelOverride;

                            bool inherited = false;
                            const KeyRebind* rb = findShownRebindForKey(displayVk, inherited);
                            auto oemIt = oemLabels.find(kc.vk);
                            const char* oemLabel = oemIt != oemLabels.end() ? oemIt->second.c_str() : nullptr;
                            std::string keyName = oemLabel ? std::string(oemLabel) :
                                                  (displayLabel ? std::string(displayLabel) : VkToString(displayVk));
                            ImVec2 capMin = ImVec2(pMin.x + keyPadX, pMin.y + keyPadY);
                            ImVec2 capMax = ImVec2(pMax.x - keyPadX, pMax.y - keyPadY);
                            if (capMax.x <= capMin.x + 2.0f) { capMin.x = pMin.x; capMax.x = pMax.x; }
                            if (capMax.y <= capMin.y + 2.0f) { capMin.y = pMin.y; capMax.y = pMax.y; }
                            drawKeyCell(displayVk, keyName.c_str(), capMin, capMax, rb, inherited);

                            if (ImGui::IsItemHovered()) {
                                renderLayoutKeyTooltip(displayVk, oemLabel ? std::string(oemLabel) : VkToString(displayVk), rb, inherited,
                                                       trc("inputs.tooltip.right_click_to_configure"));
                            }

                            ImGui::PopID();
                            xCursor += keyW;
                            xCursor = snapPx(xCursor);
                        }

                    }

                    auto drawTallKey = [&](KeyCode vk, const char* label, const ImVec2& anchorMin, const ImVec2& anchorMax) {
                        const float w = anchorMax.x - anchorMin.x;
                        const float h = keyH * 2.0f + gap;

                        ImGui::PushID((int)vk);
                        ImGui::SetCursorScreenPos(anchorMin);
                        ImGui::InvisibleButton("##tall", ImVec2(w, h),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                        const ImVec2 pMin = ImGui::GetItemRectMin();
                        const ImVec2 pMax = ImVec2(pMin.x + w, pMin.y + h);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(vk, pMin, pMax);
#endif

                        bool inherited = false;
                        const KeyRebind* rb = findShownRebindForKey(vk, inherited);
                        ImVec2 capMin = ImVec2(pMin.x + keyPadX, pMin.y + keyPadY);
                        ImVec2 capMax = ImVec2(pMax.x - keyPadX, pMax.y - keyPadY);
                        if (capMax.x <= capMin.x + 2.0f) { capMin.x = pMin.x; capMax.x = pMax.x; }
                        if (capMax.y <= capMin.y + 2.0f) { capMin.y = pMin.y; capMax.y = pMax.y; }
                        drawKeyCell(vk, label, capMin, capMax, rb, inherited);

                        if (ImGui::IsItemHovered()) {
                            renderLayoutKeyTooltip(vk, VkToString(vk), rb, inherited, trc("inputs.tooltip.right_click_to_configure"));
                        }

                        ImGui::PopID();
                    };

                    if (haveNumpadPlusAnchor) {
                        drawTallKey(Key::NumpadAdd, "+", numpadPlusAnchorMin, numpadPlusAnchorMax);
                    }
                    if (haveNumpadEnterAnchor) {
                        drawTallKey(Key::Enter, "ENTER", numpadEnterAnchorMin, numpadEnterAnchorMax);
                    }

                    const float mousePanelX = layoutStart.x + keyboardMaxRowW + unit * 0.9f;
                    const float mousePanelY = layoutStart.y;
                    ImGui::SetCursorPos(ImVec2(mousePanelX, mousePanelY));

                    const float mouseHeaderH = 0.0f;

                    float mouseDiagramTotalH = mouseHeaderH;

                    {
                        const float mouseW = unit * 3.6f;
                        const float mouseH = (keyboardTotalH - mouseHeaderH - gap);
                        mouseDiagramTotalH = mouseHeaderH + mouseH;
                        const float pad = 6.0f * keyboardScale;

                        ImGui::SetCursorPos(ImVec2(mousePanelX, mousePanelY + mouseHeaderH));
                        ImGui::Dummy(ImVec2(mouseW, mouseH));
                        const ImVec2 bodyMin = ImGui::GetItemRectMin();
                        const ImVec2 bodyMax = ImGui::GetItemRectMax();

                        const float bodyR = (mouseW < mouseH ? mouseW : mouseH) * 0.45f;
                        dl->AddRectFilled(bodyMin, bodyMax, IM_COL32(24, 26, 33, 255), bodyR);
                        dl->AddRect(bodyMin, bodyMax, IM_COL32(10, 10, 12, 255), bodyR, 0, 1.5f);

                        const ImVec2 innerMin = ImVec2(bodyMin.x + pad, bodyMin.y + pad);
                        const ImVec2 innerMax = ImVec2(bodyMax.x - pad, bodyMax.y - pad);
                        const float midX = (innerMin.x + innerMax.x) * 0.5f;
                        const float topH = (innerMax.y - innerMin.y) * 0.52f;
                        const float splitY = innerMin.y + topH;

                        auto drawMouseSegment = [&](KeyCode vk, const char* label, const ImVec2& segMin, const ImVec2& segMax, float segR, ImDrawFlags segFlags) {
                            const bool hovered = ImGui::IsItemHovered();
                            const bool active = ImGui::IsItemActive();

                            struct KeyTheme {
                                ImU32 top;
                                ImU32 bottom;
                                ImU32 border;
                                ImU32 text;
                            };
                            auto clamp255 = [](int v) -> int { return v < 0 ? 0 : (v > 255 ? 255 : v); };
                            auto adjust = [&](ImU32 c, int add) -> ImU32 {
                                int r = (int)(c & 0xFF);
                                int g = (int)((c >> 8) & 0xFF);
                                int b = (int)((c >> 16) & 0xFF);
                                int a = (int)((c >> 24) & 0xFF);
                                r = clamp255(r + add);
                                g = clamp255(g + add);
                                b = clamp255(b + add);
                                return (ImU32)(r | (g << 8) | (b << 16) | (a << 24));
                            };
                            KeyTheme theme{ IM_COL32(88, 90, 108, 255), IM_COL32(44, 46, 60, 255), IM_COL32(18, 18, 20, 255),
                                            IM_COL32(245, 245, 245, 255) };
                            theme.bottom = adjust(theme.bottom, 10);
                            if (hovered) {
                                theme.top = adjust(theme.top, 12);
                                theme.bottom = adjust(theme.bottom, 10);
                            }
                            if (active) {
                                theme.top = adjust(theme.top, -8);
                                theme.bottom = adjust(theme.bottom, -16);
                            }

                            dl->AddRectFilled(segMin, segMax, theme.bottom, segR, segFlags);
                            const ImVec2 segMid = ImVec2(segMax.x, segMin.y + (segMax.y - segMin.y) * 0.72f);
                            ImDrawFlags topFlags = segFlags;
                            if (segFlags == ImDrawFlags_RoundCornersAll) {
                                topFlags = ImDrawFlags_RoundCornersTop;
                            } else {
                                topFlags &= (ImDrawFlags_RoundCornersTopLeft | ImDrawFlags_RoundCornersTopRight);
                            }
                            dl->AddRectFilled(segMin, segMid, theme.top, segR, topFlags);
                            dl->AddRect(segMin, segMax, theme.border, segR, segFlags, 1.0f);

                            bool inherited = false;
                            const KeyRebind* rb = findShownRebindForKey(vk, inherited);
                            const bool configured = isConfiguredLayoutRebind(rb, vk);
                            std::string outputLabel;
                            if (configured && !isScrollWheelVk(vk)) { // The scroll buttons are too small for a second line.
                                const KeyCode triggerVk = resolveTriggerVkFor(rb, vk);
                                if (isConsumeOnlyLayoutRebind(rb)) {
                                    outputLabel = layoutNoneLabel;
                                } else if (triggerVk == 0) {
                                    outputLabel = keyboardLayoutIndicatorText(typesValueForDisplay(rb, vk));
                                } else {
                                    outputLabel = normalizeMouseButtonLabel(scanCodeToDisplayName(resolveTriggerScanFor(rb, vk), triggerVk));
                                }
                                if (outputLabel == label) { outputLabel.clear(); }
                            }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            RecordGuiTestKeyboardLayoutKeyLabels(vk, label, outputLabel, std::string());
#endif
                            if (configured) {
                                const bool warningState = isConsumeOnlyLayoutRebind(rb) || isTriggerOutputDisabled(rb) ||
                                                          isBaseTypesOutputDisabled(rb) || isShiftTypesOutputDisabled(rb) || !rb->enabled;
                                const ImU32 outline = inherited      ? kInheritedOutline
                                                      : warningState ? IM_COL32(255, 170, 0, 255)
                                                                     : IM_COL32(0, 220, 110, 255);
                                dl->AddRect(segMin, segMax, outline, segR, segFlags, inherited ? 1.5f : 3.0f);
                            }

                            ImFont* f = ImGui::GetFont();
                            const float segW = segMax.x - segMin.x;
                            const float segH = segMax.y - segMin.y;
                            const float fs = ImGui::GetFontSize() * 0.85f;
                            if (outputLabel.empty()) {
                                const ImVec2 tsz = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
                                const ImVec2 tpos = ImVec2(segMin.x + (segW - tsz.x) * 0.5f, segMin.y + (segH - tsz.y) * 0.5f);
                                dl->AddText(f, fs, tpos, theme.text, label);
                            } else {
                                const float lineH = (std::max)(6.0f, (std::min)(fs, (segH - 4.0f) * 0.5f));
                                const float firstLineY = segMin.y + (segH - lineH * 2.0f) * 0.5f;
                                auto drawLine = [&](const char* text, float y) {
                                    float lineFs = lineH;
                                    ImVec2 lineSize = f->CalcTextSizeA(lineFs, FLT_MAX, 0.0f, text);
                                    const float availW = segW - 6.0f;
                                    if (availW > 0.0f && lineSize.x > availW) {
                                        lineFs = (std::max)(6.0f, lineFs * availW / lineSize.x);
                                        lineSize = f->CalcTextSizeA(lineFs, FLT_MAX, 0.0f, text);
                                    }
                                    dl->AddText(f, lineFs, ImVec2(segMin.x + (segW - lineSize.x) * 0.5f, y + (lineH - lineSize.y) * 0.5f),
                                                theme.text, text);
                                };
                                drawLine(label, firstLineY);
                                drawLine(outputLabel.c_str(), firstLineY + lineH);
                            }

                            if (ImGui::IsItemHovered()) {
                                renderLayoutKeyTooltip(vk, getLayoutSourceButtonLabel(vk), rb, inherited,
                                                       trc("inputs.tooltip.right_click_to_configure"));
                            }
                            if (wasLayoutKeyClicked()) {
                                openRebindContextFor(vk, false);
                            }
                        };

                        const float wheelW = (innerMax.x - innerMin.x) * 0.16f;
                        const float wheelH = topH * 0.55f;
                        const ImVec2 wheelMin = ImVec2(midX - wheelW * 0.5f, innerMin.y + topH * 0.18f);
                        const ImVec2 wheelMax = ImVec2(midX + wheelW * 0.5f, wheelMin.y + wheelH);
                        const float wheelSideGap = 2.0f * keyboardScale;

                        const ImVec2 leftMin = innerMin;
                        const ImVec2 leftMax = ImVec2(wheelMin.x - wheelSideGap, splitY);
                        const ImVec2 rightMin = ImVec2(wheelMax.x + wheelSideGap, innerMin.y);
                        const ImVec2 rightMax = ImVec2(innerMax.x, splitY);

                        const float sideW = (innerMax.x - innerMin.x) * 0.32f;
                        const float sideH = (innerMax.y - innerMin.y) * 0.12f;
                        const float sideX0 = innerMin.x + (innerMax.x - innerMin.x) * 0.07f;
                        const float sideY0 = innerMin.y + topH + (innerMax.y - innerMin.y - topH) * 0.26f;
                        const float sideGap = sideH * 0.35f;
                        const ImVec2 side1Min = ImVec2(sideX0, sideY0);
                        const ImVec2 side1Max = ImVec2(sideX0 + sideW, sideY0 + sideH);
                        const ImVec2 side2Min = ImVec2(sideX0, sideY0 + sideH + sideGap);
                        const ImVec2 side2Max = ImVec2(sideX0 + sideW, sideY0 + sideH + sideGap + sideH);
                        const float scrollButtonGap = 3.0f * keyboardScale;
                        float scrollButtonW = wheelW - 4.0f * keyboardScale;
                        if (scrollButtonW < 20.0f * keyboardScale) scrollButtonW = 20.0f * keyboardScale;
                        const float scrollButtonHAvailTop = (wheelMin.y - innerMin.y) - scrollButtonGap;
                        const float scrollButtonHAvailBottom = (splitY - wheelMax.y) - scrollButtonGap;
                        float scrollButtonH = 10.0f * keyboardScale;
                        if (scrollButtonH > scrollButtonHAvailTop) scrollButtonH = scrollButtonHAvailTop;
                        if (scrollButtonH > scrollButtonHAvailBottom) scrollButtonH = scrollButtonHAvailBottom;
                        if (scrollButtonH < 8.0f * keyboardScale) scrollButtonH = 8.0f * keyboardScale;
                        const ImVec2 scrollUpMin =
                            ImVec2(midX - scrollButtonW * 0.5f, wheelMin.y - scrollButtonGap - scrollButtonH);
                        const ImVec2 scrollUpMax = ImVec2(midX + scrollButtonW * 0.5f, wheelMin.y - scrollButtonGap);
                        const ImVec2 scrollDownMin = ImVec2(midX - scrollButtonW * 0.5f, wheelMax.y + scrollButtonGap);
                        const ImVec2 scrollDownMax = ImVec2(midX + scrollButtonW * 0.5f, wheelMax.y + scrollButtonGap + scrollButtonH);

                        dl->AddLine(ImVec2(midX, innerMin.y + 2), ImVec2(midX, splitY - 2), IM_COL32(10, 10, 12, 255), 1.0f);
                        dl->AddLine(ImVec2(innerMin.x + 2, splitY), ImVec2(innerMax.x - 2, splitY), IM_COL32(10, 10, 12, 255), 1.0f);

                        ImGui::SetCursorScreenPos(leftMin);
                        ImGui::InvisibleButton("##mouse_left", ImVec2(leftMax.x - leftMin.x, leftMax.y - leftMin.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::MouseLeft, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::MouseLeft, "MB1", leftMin, leftMax, bodyR * 0.75f, ImDrawFlags_RoundCornersTopLeft);

                        ImGui::SetCursorScreenPos(rightMin);
                        ImGui::InvisibleButton("##mouse_right", ImVec2(rightMax.x - rightMin.x, rightMax.y - rightMin.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::MouseRight, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::MouseRight, "MB2", rightMin, rightMax, bodyR * 0.75f, ImDrawFlags_RoundCornersTopRight);

                        ImGui::SetCursorScreenPos(wheelMin);
                        ImGui::InvisibleButton("##mouse_mid", ImVec2(wheelMax.x - wheelMin.x, wheelMax.y - wheelMin.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::MouseMiddle, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::MouseMiddle, "MB3", wheelMin, wheelMax, 6.0f * keyboardScale, ImDrawFlags_RoundCornersAll);

                        ImGui::SetCursorScreenPos(side1Min);
                        ImGui::InvisibleButton("##mouse_x1", ImVec2(side1Max.x - side1Min.x, side1Max.y - side1Min.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::MouseX2, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::MouseX2, "MB5", side1Min, side1Max, 6.0f * keyboardScale, ImDrawFlags_RoundCornersAll);

                        ImGui::SetCursorScreenPos(side2Min);
                        ImGui::InvisibleButton("##mouse_x2", ImVec2(side2Max.x - side2Min.x, side2Max.y - side2Min.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::MouseX1, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::MouseX1, "MB4", side2Min, side2Max, 6.0f * keyboardScale, ImDrawFlags_RoundCornersAll);

                        ImGui::SetCursorScreenPos(scrollUpMin);
                        ImGui::InvisibleButton("##mouse_scroll_up", ImVec2(scrollUpMax.x - scrollUpMin.x, scrollUpMax.y - scrollUpMin.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::ScrollUp, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::ScrollUp, "UP", scrollUpMin, scrollUpMax, 6.0f * keyboardScale,
                                         ImDrawFlags_RoundCornersAll);

                        ImGui::SetCursorScreenPos(scrollDownMin);
                        ImGui::InvisibleButton("##mouse_scroll_down",
                                              ImVec2(scrollDownMax.x - scrollDownMin.x, scrollDownMax.y - scrollDownMin.y),
                                              ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestKeyboardLayoutKeyRect(Key::ScrollDown, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                        drawMouseSegment(Key::ScrollDown, "DN", scrollDownMin, scrollDownMax, 6.0f * keyboardScale,
                                         ImDrawFlags_RoundCornersAll);
                    }

                    const float popupUiScale = std::clamp(s_keyboardLayoutScale / kDefaultKeyboardLayoutScale, 0.85f, 2.0f);
                    ImGui::SetNextWindowPos(ImGui::GetMousePos(), ImGuiCond_Appearing);
                    ImGui::SetNextWindowSizeConstraints(ImVec2(520.0f * popupUiScale, 0.0f), ImVec2(760.0f * popupUiScale, FLT_MAX));
                    auto eraseRebindIndex = [&](int eraseIdx) {
                        if (eraseIdx < 0 || eraseIdx >= (int)g_config.keyRebinds.rebinds.size()) return;
                        g_config.keyRebinds.rebinds.erase(g_config.keyRebinds.rebinds.begin() + eraseIdx);
                        g_configIsDirty = true;
                        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                        RebuildHotkeyMainKeys_Internal();

                        adjustTrackedRebindIndicesAfterErase(eraseIdx);
                        syncUnicodeEditBuffers();
                    };

                    // Ends a key capture or unicode edit. Once an output was applied, the added rebind is no longer marked.
                    auto endLayoutEdit = [&]() {
                        s_layoutBindTarget = LayoutBindTarget::None;
                        s_layoutBindIndex = -1;
                        s_layoutUnicodeEditIndex = -1;
                        s_layoutUnicodeEditTarget = LayoutUnicodeEditTarget::None;
                        s_layoutUnicodeEditText.clear();
                        s_layoutUnicodeEditInvalid = false;
                        s_layoutRejectedBindTarget = LayoutBindTarget::None;
                        const int addedIdx = s_layoutAddedRebindIndex;
                        s_layoutAddedRebindIndex = -1;
                        // It was added last. Anything else means that the list has been replaced since, by a profile switch for example.
                        if (addedIdx >= 0 && addedIdx + 1 == (int)g_config.keyRebinds.rebinds.size()) { eraseRebindIndex(addedIdx); }
                    };

                    // Old configs can hold rebinds that are turned off, and nothing else in this window turns them on.
                    auto enableLayoutRebind = [&](KeyRebind& r) {
                        if (r.enabled) return;
                        r.enabled = true;
                        if (r.toKey == 0) { r.toKey = r.fromKey; }
                        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                        RebuildHotkeyMainKeys_Internal();
                    };

                    // True when the rebind did nothing and is gone.
                    auto removeEmptyLayoutRebind = [&](int rebindIdx) {
                        auto& r = g_config.keyRebinds.rebinds[rebindIdx];
                        if (!isNoOpRebindForKey(r, r.fromKey)) return false;
                        if (overridesDefaultLayout(r)) {
                            r.OnOutputKeyEdited();
                            enableLayoutRebind(r);
                            return false;
                        }
                        eraseRebindIndex(rebindIdx);
                        return true;
                    };

                    // Clicking outside the popup closes it without going through its cancel paths. A capture left armed
                    // would write the next key pressed in the popup into the old rebind.
                    if (layoutContextOpenedThisFrame || !ImGui::IsPopupOpen(trc("inputs.rebind_config"))) {
                        endLayoutEdit();
                        s_layoutCustomInputCapturePending = false;
                    }

                    if (ImGui::BeginPopup(trc("inputs.rebind_config"))) {
                        // Also block global ESC-to-close-GUI while editing inside this popup.
                        MarkRebindBindingActive();
                        ImGui::SetWindowFontScale(popupUiScale);
                        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * popupUiScale, 4.0f * popupUiScale));
                        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7.0f * popupUiScale, 6.0f * popupUiScale));
                        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f * popupUiScale, 3.0f * popupUiScale));

                        const bool nestedLayoutPopupOpen = ImGui::IsPopupOpen(trc("inputs.triggers_custom")) ||
                                                           ImGui::IsPopupOpen(trc("inputs.custom_key_input_picker")) ||
                                                           ImGui::IsPopupOpen(trc("inputs.custom_unicode"));
                        if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !nestedLayoutPopupOpen) {
                            if (s_layoutCustomInputCapturePending) {
                                s_layoutEscapeRequiresRelease = true;
                                layoutEscapeConsumedThisFrame = true;
                                s_layoutCustomInputCapturePending = false;
                            } else {
                            s_layoutEscapeRequiresRelease = true;
                            layoutEscapeConsumedThisFrame = true;
                            endLayoutEdit();
                            ImGui::CloseCurrentPopup();
                            }
                        }

                        syncUnicodeEditBuffers();

                        auto eraseRebindsForKeyAndCursorState = [&](KeyCode fromVk, const char* cursorStateId) {
                            for (int eraseIdx = (int)g_config.keyRebinds.rebinds.size() - 1; eraseIdx >= 0; --eraseIdx) {
                                const auto& rebind = g_config.keyRebinds.rebinds[eraseIdx];
                                if (rebind.fromKey != fromVk || rebind.cursorState != cursorStateId) continue;
                                eraseRebindIndex(eraseIdx);
                            }
                        };

                        auto findBestRebindIndexForKey = [&](KeyCode fromVk) -> int {
                            return findBestRebindIndexForCursorState(fromVk, getKeyboardLayoutCursorStateViewId());
                        };

                        // Do not create a rebind on right-click.
                        int idx = s_layoutContextPreferredIndex;
                        const char* currentCursorStateId = getKeyboardLayoutCursorStateViewId();
                        if (idx < 0 || idx >= (int)g_config.keyRebinds.rebinds.size() || g_config.keyRebinds.rebinds[idx].fromKey != s_layoutContextVk ||
                            g_config.keyRebinds.rebinds[idx].cursorState != currentCursorStateId) {
                            idx = findBestRebindIndexForKey(s_layoutContextVk);
                            s_layoutContextPreferredIndex = idx;
                        }

                        auto createRebindForKeyIfMissing = [&](KeyCode fromVk) -> int {
                            s_layoutAddedRebindIndex = -1;
                            const char* cursorStateId = getKeyboardLayoutCursorStateViewId();
                            // An old config can hold several for one key. Edit the one that the menu shows.
                            if (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size() && g_config.keyRebinds.rebinds[idx].fromKey == fromVk) {
                                return idx;
                            }
                            int e = findBestRebindIndexForCursorState(fromVk, cursorStateId);
                            if (e >= 0) return e;

                            KeyRebind r;
                            if (strcmp(cursorStateId, kKeyRebindCursorStateAny) != 0) {
                                const int anyIdx = findBestRebindIndexForCursorState(fromVk, kKeyRebindCursorStateAny);
                                // One that is turned off does nothing here, so its outputs must not come back with the copy.
                                if (const KeyRebind* inherited = findInheritedRebindForKey(fromVk)) {
                                    r = *inherited; // Its source can be Shift, Ctrl or Alt without a side.
                                } else if (anyIdx >= 0 && anyIdx < (int)g_config.keyRebinds.rebinds.size() &&
                                           g_config.keyRebinds.rebinds[anyIdx].enabled) {
                                    r = g_config.keyRebinds.rebinds[anyIdx];
                                }
                            }
                            if (r.fromKey == 0) {
                                r.fromKey = fromVk;
                                r.toKey = fromVk;
                                r.enabled = true;
                            }
                            r.fromKey = fromVk;
                            r.cursorState = cursorStateId;
                            g_config.keyRebinds.rebinds.push_back(r);
                            g_configIsDirty = true;
                            std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                            RebuildHotkeyMainKeys_Internal();
                            syncUnicodeEditBuffers();
                            return (int)g_config.keyRebinds.rebinds.size() - 1;
                        };

                        // For edits that can still be cancelled. They must not change the rebind before they are applied.
                        auto createRebindForPendingEdit = [&](KeyCode fromVk) -> int {
                            s_layoutCustomInputCapturePending = false; // One key press must not answer both.
                            const int addedIdx = s_layoutAddedRebindIndex;
                            const size_t oldCount = g_config.keyRebinds.rebinds.size();
                            const int editIdx = createRebindForKeyIfMissing(fromVk);
                            if (editIdx == addedIdx || g_config.keyRebinds.rebinds.size() > oldCount) { s_layoutAddedRebindIndex = editIdx; }
                            return editIdx;
                        };

                        auto typesValueFor = [&](const KeyRebind* rb, KeyCode originalVk) -> std::string {
                            return typesValueForDisplay(rb, originalVk);
                        };

                        auto typesShiftValueFor = [&](const KeyRebind* rb, KeyCode originalVk) -> std::string {
                            const std::string shiftValue = typesShiftValueForDisplay(rb, originalVk);
                            if (!hasShiftLayerOverride(rb, originalVk)) {
                                return tr("inputs.types_shift_inherits_format", shiftValue.c_str());
                            }
                            return shiftValue;
                        };

                        auto triggersValueFor = [&](const KeyRebind* rb, KeyCode originalVk) -> std::string {
                            if (isConsumeOnlyLayoutRebind(rb)) return tr("label.disabled");
                            if (isConsumeOnlyLayoutRebind(rb)) return tr("label.none");
                            if (isTriggerOutputDisabled(rb)) return tr("label.none");
                            KeyCode triggerVk = resolveTriggerVkFor(rb, originalVk);
                            if (triggerVk == 0) return tr("label.none");
                            ScanCode displayScan = resolveTriggerScanFor(rb, originalVk);
                            return scanCodeToDisplayName(displayScan, triggerVk);
                        };

                        auto syncCustomOutputState = [&](KeyRebind& r) {
                            r.useCustomOutput = (r.customOutputVK != 0) || (r.customOutputUnicode != 0) || (r.customOutputScanCode != 0);
                        };

                        auto clearBaseTypesOverrideIfDefault = [&](KeyRebind& r, KeyCode originalVk) {
                            if (r.baseOutputDisabled) {
                                syncCustomOutputState(r);
                                return;
                            }
                            if (r.customOutputUnicode == 0 && r.customOutputVK == originalVk && !r.baseOutputShifted) {
                                r.customOutputVK = 0;
                            }
                            syncCustomOutputState(r);
                        };

                        auto clearShiftLayerOverrideIfDefault = [&](KeyRebind& r, KeyCode originalVk) {
                            if (!r.shiftLayerEnabled) {
                                r.shiftLayerUsesCapsLock = false;
                                r.shiftLayerOutputDisabled = false;
                                r.shiftLayerOutputVK = 0;
                                r.shiftLayerOutputUnicode = 0;
                                r.shiftLayerOutputShifted = false;
                                return;
                            }

                            if (r.shiftLayerOutputDisabled) {
                                r.shiftLayerOutputVK = 0;
                                r.shiftLayerOutputUnicode = 0;
                                r.shiftLayerOutputShifted = false;
                                return;
                            }

                            if (r.shiftLayerOutputUnicode != 0) {
                                if (r.shiftLayerOutputVK == 0) {
                                    r.shiftLayerOutputVK = resolveTypesVkFor(&r, originalVk, false);
                                }
                                return;
                            }

                            const KeyCode baseTypesVk = resolveTypesVkFor(&r, originalVk, false);
                            if (r.shiftLayerOutputVK == 0) {
                                r.shiftLayerOutputVK = baseTypesVk;
                            }
                        };

                        auto resetLayoutRebindToDefault = [&](KeyRebind& r, bool enabled) {
                            r.toKey = r.fromKey;
                            r.triggerOutputDisabled = false;
                            r.OnOutputKeyEdited();
                            r.baseOutputDisabled = false;
                            r.customOutputVK = 0;
                            r.customOutputUnicode = 0;
                            r.customOutputScanCode = 0;
                            r.baseOutputShifted = false;
                            r.shiftLayerEnabled = false;
                            r.shiftLayerUsesCapsLock = false;
                            r.shiftLayerOutputDisabled = false;
                            r.shiftLayerOutputVK = 0;
                            r.shiftLayerOutputUnicode = 0;
                            r.shiftLayerOutputShifted = false;
                            r.useCustomOutput = false;
                            r.enabled = enabled;
                        };

                        auto setFullRebindState = [&](KeyRebind& r, KeyCode originalVk) {
                            KeyCode unifiedVk = resolveTriggerVkFor(&r, originalVk);
                            if (unifiedVk == 0) unifiedVk = originalVk;

                            r.toKey = unifiedVk;
                            r.triggerOutputDisabled = false;
                            r.baseOutputDisabled = false;
                            r.customOutputUnicode = 0;
                            r.baseOutputShifted = false;
                            r.shiftLayerEnabled = false;
                            r.shiftLayerUsesCapsLock = false;
                            r.shiftLayerOutputDisabled = false;
                            r.shiftLayerOutputVK = 0;
                            r.shiftLayerOutputUnicode = 0;
                            r.shiftLayerOutputShifted = false;
                            r.customOutputVK = unifiedVk;
                            clearBaseTypesOverrideIfDefault(r, originalVk);
                        };

                        auto isSplitRebindUiMode = [&](const KeyRebind* rb, KeyCode originalVk) -> bool {
                            if (!rb) return false;
                            if (rb->triggerOutputDisabled) return true;
                            if (rb->baseOutputDisabled) return true;
                            if (rb->shiftLayerOutputDisabled) return true;
                            if (rb->customOutputUnicode != 0) return true;
                            if (rb->shiftLayerOutputUnicode != 0) return true;
                            if (rb->baseOutputShifted) return true;
                            if (rb->shiftLayerUsesCapsLock) return true;
                            if (hasShiftLayerOverride(rb, originalVk)) return true;
                            return resolveTypesVkFor(rb, originalVk, false) != resolveTriggerVkFor(rb, originalVk);
                        };

                        struct KnownScanCode { ScanCode scan; std::string name; int group; };
                        enum ScanGroup { SG_Alpha=0, SG_Digit, SG_Function, SG_Nav, SG_Numpad, SG_Modifier, SG_Other, SG_Raw, SG_COUNT };

                        static std::vector<KnownScanCode> s_knownScanCodes;
                        static bool s_knownScanCodesBuilt = false;
                        static std::uintptr_t s_knownScanCodesLayoutId = 0;
                        if (!s_knownScanCodesBuilt || s_knownScanCodesLayoutId != currentLayoutId) {
                            struct ScanMenuEntry {
                                ScanCode scan = 0;
                                std::string name;
                                std::string sortName;
                                int group = 0;
                                int order = 0;
                            };

                            s_knownScanCodes.clear();
                            s_knownScanCodes.reserve(0x1FE);
                            std::vector<ScanMenuEntry> entries;
                            entries.reserve(0x1FE);

                            auto toUpperAscii = [](std::string s) -> std::string {
                                for (char& ch : s) {
                                    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
                                }
                                return s;
                            };

                            auto navOrderForVk = [](KeyCode vk) -> int {
                                switch (vk) {
                                case Key::Insert: return 0;
                                case Key::Home: return 1;
                                case Key::PageUp: return 2;
                                case Key::Delete: return 3;
                                case Key::End: return 4;
                                case Key::PageDown: return 5;
                                case Key::Up: return 6;
                                case Key::Left: return 7;
                                case Key::Down: return 8;
                                case Key::Right: return 9;
                                case Key::PrintScreen: return 10;
                                case Key::ScrollLock: return 11;
                                case Key::Pause: return 12;
                                default: return 1000 + (int)vk;
                                }
                            };

                            auto numpadOrderFor = [](KeyCode vk, ScanCode scan) -> int {
                                switch (vk) {
                                case Key::NumLock: return 0;
                                case Key::NumpadDivide: return 1;
                                case Key::NumpadMultiply: return 2;
                                case Key::NumpadSubtract: return 3;
                                case Key::Numpad7: return 4;
                                case Key::Numpad8: return 5;
                                case Key::Numpad9: return 6;
                                case Key::NumpadAdd: return 7;
                                case Key::Numpad4: return 8;
                                case Key::Numpad5: return 9;
                                case Key::Numpad6: return 10;
                                case Key::Numpad1: return 11;
                                case Key::Numpad2: return 12;
                                case Key::Numpad3: return 13;
                                case Key::Enter: return ((scan & 0xFF00) != 0) ? 14 : 1000;
                                case Key::Numpad0: return 15;
                                case Key::NumpadDecimal: return 16;
                                default: return 1000 + (int)vk;
                                }
                            };

                            auto modifierOrderForVk = [](KeyCode vk) -> int {
                                switch (vk) {
                                case Key::Escape: return 0;
                                case Key::Tab: return 1;
                                case Key::CapsLock: return 2;
                                case Key::Shift:
                                case Key::LeftShift:
                                case Key::RightShift:
                                    return 3;
                                case Key::Control:
                                case Key::LeftControl:
                                case Key::RightControl:
                                    return 4;
                                case Key::Alt:
                                case Key::LeftAlt:
                                case Key::RightAlt:
                                    return 5;
                                case Key::LeftSuper:
                                case Key::RightSuper:
                                    return 6;
                                case Key::Space: return 7;
                                case Key::Enter: return 8;
                                case Key::Backspace: return 9;
                                case Key::ContextMenu: return 10;
                                default: return 1000 + (int)vk;
                                }
                            };


                            auto classifyGroupOrder = [&](ScanCode scan, KeyCode vk) -> std::pair<int, int> {
                                if (vk >= 'A' && vk <= 'Z') {
                                    return { SG_Alpha, (int)(vk - 'A') };
                                }
                                if (vk >= '0' && vk <= '9') {
                                    return { SG_Digit, (int)(vk - '0') };
                                }
                                if (vk >= Key::F1 && vk <= Key::F24) {
                                    return { SG_Function, (int)(vk - Key::F1) };
                                }

                                switch (vk) {
                                case Key::Insert:
                                case Key::Home:
                                case Key::PageUp:
                                case Key::Delete:
                                case Key::End:
                                case Key::PageDown:
                                case Key::Up:
                                case Key::Left:
                                case Key::Down:
                                case Key::Right:
                                case Key::PrintScreen:
                                case Key::ScrollLock:
                                case Key::Pause:
                                    return { SG_Nav, navOrderForVk(vk) };
                                default:
                                    break;
                                }

                                const bool isNumpad =
                                    (vk >= Key::Numpad0 && vk <= Key::Numpad9) || vk == Key::NumLock || vk == Key::NumpadDivide ||
                                    vk == Key::NumpadMultiply || vk == Key::NumpadSubtract || vk == Key::NumpadAdd || vk == Key::NumpadDecimal ||
                                    (vk == Key::Enter && ((scan & 0xFF00) != 0));
                                if (isNumpad) {
                                    return { SG_Numpad, numpadOrderFor(vk, scan) };
                                }

                                switch (vk) {
                                case Key::Escape:
                                case Key::Tab:
                                case Key::CapsLock:
                                case Key::Shift:
                                case Key::LeftShift:
                                case Key::RightShift:
                                case Key::Control:
                                case Key::LeftControl:
                                case Key::RightControl:
                                case Key::Alt:
                                case Key::LeftAlt:
                                case Key::RightAlt:
                                case Key::LeftSuper:
                                case Key::RightSuper:
                                case Key::Space:
                                case Key::Enter:
                                case Key::Backspace:
                                case Key::ContextMenu:
                                    return { SG_Modifier, modifierOrderForVk(vk) };
                                default:
                                    break;
                                }

                                if (vk == 0) {
                                    return { SG_Raw, (int)scan };
                                }

                                return { SG_Other, (int)vk };
                            };

                            auto numpadVkForNonExtendedScan = [](ScanCode scan) -> KeyCode {
                                switch (scan) {
                                case 0x47: return Key::Numpad7;
                                case 0x48: return Key::Numpad8;
                                case 0x49: return Key::Numpad9;
                                case 0x4B: return Key::Numpad4;
                                case 0x4C: return Key::Numpad5;
                                case 0x4D: return Key::Numpad6;
                                case 0x4F: return Key::Numpad1;
                                case 0x50: return Key::Numpad2;
                                case 0x51: return Key::Numpad3;
                                case 0x4A: return Key::NumpadSubtract;
                                case 0x4E: return Key::NumpadAdd;
                                case 0x52: return Key::Numpad0;
                                case 0x53: return Key::NumpadDecimal;
                                default: return 0;
                                }
                            };

                            auto appendScan = [&](ScanCode scan) {
                                KeyCode vkFromScan = platform::ScanCodeToKey(scan);
                                if ((scan & 0xFF00) == 0) {
                                    KeyCode npVk = numpadVkForNonExtendedScan(scan);
                                    if (npVk != 0) vkFromScan = npVk;
                                }
                                vkFromScan = normalizeModifierVkForDisplay(vkFromScan, scan);
                                std::string name = scanCodeToDisplayName(scan, vkFromScan);
                                const auto [group, order] = classifyGroupOrder(scan, vkFromScan);
                                ScanMenuEntry e;
                                e.scan = scan;
                                e.name = name;
                                e.sortName = toUpperAscii(name);
                                e.group = group;
                                e.order = order;
                                entries.push_back(std::move(e));
                            };

                            for (ScanCode low = 1; low <= 0xFF; ++low) {
                                appendScan(low);
                            }

                            for (ScanCode low = 1; low <= 0xFF; ++low) {
                                appendScan(0xE000 | low);
                            }

                            std::sort(entries.begin(), entries.end(), [](const ScanMenuEntry& a, const ScanMenuEntry& b) {
                                if (a.group != b.group) return a.group < b.group;
                                if (a.order != b.order) return a.order < b.order;
                                if (a.sortName != b.sortName) return a.sortName < b.sortName;
                                return a.scan < b.scan;
                            });

                            for (const auto& e : entries) {
                                s_knownScanCodes.push_back({ e.scan, e.name, e.group });
                            }

                            s_knownScanCodesBuilt = true;
                            s_knownScanCodesLayoutId = currentLayoutId;
                        }

                        auto formatScanHex = [](ScanCode scan) -> std::string {
                            auto hex2 = [](unsigned v) -> std::string {
                                static const char* kHex = "0123456789ABCDEF";
                                std::string s;
                                s.push_back(kHex[(v >> 4) & 0xF]);
                                s.push_back(kHex[v & 0xF]);
                                return s;
                            };

                            const unsigned low = (unsigned)(scan & 0xFF);
                            if ((scan & 0xFF00) != 0) {
                                return std::string("E0 ") + hex2(low);
                            }
                            return hex2(low);
                        };

                        if (s_layoutBindTarget != LayoutBindTarget::None && s_layoutBindIndex >= 0 &&
                            s_layoutBindIndex < (int)g_config.keyRebinds.rebinds.size()) {
                            MarkRebindCaptureActive();

                            KeyCode capturedVk = 0;
                            ScanCode capturedScanCode = 0;
                            bool capturedIsMouse = false;
                            if (ConsumeBindingInputEventSince(s_layoutBindLastSeq, capturedVk, capturedScanCode, capturedIsMouse)) {
                                if (capturedVk == Key::Escape) {
                                    endLayoutEdit();
                                } else {
                                    auto& r = g_config.keyRebinds.rebinds[s_layoutBindIndex];
                                    bool captureAccepted = true;
                                    if (s_layoutBindTarget == LayoutBindTarget::FullOutputVk) {
                                        r.customOutputScanCode = 0;
                                        r.toKey = capturedVk;
                                        r.OnOutputKeyEdited();
                                        setFullRebindState(r, r.fromKey);
                                        if (s_layoutBindIndex >= 0 && s_layoutBindIndex < (int)s_rebindUnicodeTextEdit.size()) {
                                            s_rebindUnicodeTextEdit[s_layoutBindIndex].clear();
                                        }
                                        g_configIsDirty = true;
                                    } else if (s_layoutBindTarget == LayoutBindTarget::TypesVk) {
                                        if (!canAcceptTypesVkCaptureFor(&r, r.fromKey, capturedVk)) {
                                            captureAccepted = false;
                                        } else {
                                            r.baseOutputDisabled = false;
                                            r.useCustomOutput = true;
                                            r.customOutputVK = capturedVk;
                                            if (capturedVk == Key::Pause) r.legacyPauseScanCode = false;
                                            if (isScrollWheelVk(capturedVk)) r.scrollsAgainOnRelease = false;
                                            r.customOutputUnicode = 0;
                                            if (s_layoutBindIndex >= 0 && s_layoutBindIndex < (int)s_rebindUnicodeTextEdit.size()) {
                                                s_rebindUnicodeTextEdit[s_layoutBindIndex].clear();
                                            }

                                            clearBaseTypesOverrideIfDefault(r, r.fromKey);
                                            g_configIsDirty = true;
                                        }
                                    } else if (s_layoutBindTarget == LayoutBindTarget::TypesVkShift) {
                                        if (!canAcceptTypesVkCaptureFor(&r, r.fromKey, capturedVk)) {
                                            captureAccepted = false;
                                        } else {
                                            r.shiftLayerEnabled = true;
                                            r.shiftLayerOutputDisabled = false;
                                            r.shiftLayerOutputVK = capturedVk;
                                            if (capturedVk == Key::Pause) r.legacyPauseScanCode = false;
                                            if (isScrollWheelVk(capturedVk)) r.scrollsAgainOnRelease = false;
                                            r.shiftLayerOutputUnicode = 0;

                                            clearShiftLayerOverrideIfDefault(r, r.fromKey);
                                            g_configIsDirty = true;
                                        }
                                    } else if (s_layoutBindTarget == LayoutBindTarget::TriggersVk) {
                                        r.toKey = capturedVk;
                                        r.OnOutputKeyEdited();
                                        r.triggerOutputDisabled = false;
                                        r.customOutputScanCode = 0;

                                        if (s_layoutContextSplitMode) {
                                            syncCustomOutputState(r);
                                        } else {
                                            setFullRebindState(r, r.fromKey);
                                        }
                                        g_configIsDirty = true;
                                    }

                                    s_layoutRejectedBindTarget = captureAccepted ? LayoutBindTarget::None : s_layoutBindTarget;
                                    if (captureAccepted) {
                                        s_layoutAddedRebindIndex = -1;
                                        enableLayoutRebind(r);
                                        const int boundIdx = s_layoutBindIndex;
                                        s_layoutBindTarget = LayoutBindTarget::None;
                                        s_layoutBindIndex = -1;
                                        (void)capturedScanCode;
                                        (void)capturedIsMouse;
                                        removeEmptyLayoutRebind(boundIdx);
                                    }
                                }
                            }
                        }

                        if (s_layoutUnicodeEditIndex != -1) {
                            MarkRebindBindingActive();
                            ImGui::OpenPopup(trc("inputs.custom_unicode"));
                        }

                        if (ImGui::BeginPopupModal(trc("inputs.custom_unicode"), NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                            MarkRebindBindingActive();
                            ImGui::SetWindowFontScale(popupUiScale);
                            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                                s_layoutEscapeRequiresRelease = true;
                                layoutEscapeConsumedThisFrame = true;
                                endLayoutEdit();
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::TextUnformatted(trc("inputs.tooltip.enter_unicode_or_codepoint"));
                            ImGui::TextDisabled(trc("inputs.tooltip.unicode_examples"));
                            ImGui::Separator();
                            ImGui::SetNextItemWidth(260.0f * popupUiScale);
                            if (ImGui::InputTextWithHint("##unicode", trc("inputs.tooltip.unicode_hint"), &s_layoutUnicodeEditText)) {
                                s_layoutUnicodeEditInvalid = false;
                            }
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.unicode_text");
                            ImGui::TextDisabled("%s", trc("inputs.unicode_one_character"));
                            if (s_layoutUnicodeEditInvalid) {
                                ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", trc("inputs.unicode_invalid"));
                                RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.unicode_invalid");
                            }
                            ImGui::Spacing();

                            const bool applyUnicode = ImGui::Button(trc("button.apply"), ImVec2(120.0f * popupUiScale, 0));
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.unicode_apply");
                            if (applyUnicode) {
                                uint32_t cp = 0; // An empty box removes the character.
                                const bool validText = s_layoutUnicodeEditText.empty() || tryParseUnicodeInput(s_layoutUnicodeEditText, cp);
                                if (validText && s_layoutUnicodeEditIndex >= 0 &&
                                    s_layoutUnicodeEditIndex < (int)g_config.keyRebinds.rebinds.size()) {
                                    auto& r = g_config.keyRebinds.rebinds[s_layoutUnicodeEditIndex];
                                    s_layoutAddedRebindIndex = -1;
                                    if (cp != 0) { enableLayoutRebind(r); }
                                    if (s_layoutUnicodeEditTarget == LayoutUnicodeEditTarget::TypesShift) {
                                        r.shiftLayerEnabled = true;
                                        r.shiftLayerOutputDisabled = false;
                                        if (r.shiftLayerOutputVK == 0) {
                                            r.shiftLayerOutputVK = resolveTypesVkFor(&r, r.fromKey, false);
                                        }
                                        r.shiftLayerOutputUnicode = (KeyCode)cp;
                                        if (cp == 0) { clearShiftLayerOverrideIfDefault(r, r.fromKey); }
                                    } else {
                                        r.baseOutputDisabled = false;
                                        r.customOutputUnicode = (KeyCode)cp;
                                        if (cp != 0) {
                                            r.useCustomOutput = true;
                                        } else if (r.customOutputVK == 0 && r.customOutputScanCode == 0) {
                                            r.useCustomOutput = false;
                                        }
                                    }
                                    g_configIsDirty = true;

                                    removeEmptyLayoutRebind(s_layoutUnicodeEditIndex);
                                }

                                if (validText) {
                                    endLayoutEdit();
                                    ImGui::CloseCurrentPopup();
                                } else {
                                    s_layoutUnicodeEditInvalid = true;
                                }
                            }
                            ImGui::SameLine();
                            const bool cancelUnicode = ImGui::Button(trc("label.cancel"), ImVec2(120.0f * popupUiScale, 0));
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.unicode_cancel");
                            if (cancelUnicode) {
                                endLayoutEdit();
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::EndPopup();
                        }

                        idx = s_layoutContextPreferredIndex; // The edits above may have removed the entry.
                        KeyRebind* rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                        // What the key does in this layout. Only for display, edits go to an entry of this layout.
                        auto shownRebind = [&]() -> const KeyRebind* {
                            return rbPtr ? rbPtr : findInheritedRebindForKey(s_layoutContextVk);
                        };
                        if (ImGui::IsWindowAppearing()) {
                            s_layoutContextSplitMode = isSplitRebindUiMode(shownRebind(), s_layoutContextVk);
                        }

                        auto cancelLayoutCapture = [&]() {
                            s_layoutCustomInputCapturePending = false;
                            endLayoutEdit();
                            idx = s_layoutContextPreferredIndex;
                            rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                        };

                        // The Toolscreen hotkeys that use a key, for information only.
                        auto listHotkeysUsingKey = [&](KeyCode vk, bool mainKeyOnly, bool isPhysicalKey) -> std::string {
                            std::string names;
                            const auto isKey = [&](KeyCode key) { return MatchesConfiguredInputKeyEvent(vk, vk, key); };
                            const auto check = [&](const std::vector<KeyCode>& keys, bool isGuiHotkey = false) {
                                if (keys.empty()) return;
                                if (mainKeyOnly && !isGuiHotkey ? !isKey(keys.back()) : std::none_of(keys.begin(), keys.end(), isKey)) return;
                                const std::string label = FindHotkeyConflict(keys, "");
                                if (label.empty()) return;
                                const std::string entry = label + " (" + GetKeyComboString(keys) + ")";
                                if (names.find(entry) != std::string::npos) return;
                                names += (names.empty() ? "" : ", ") + entry;
                            };
                            // Rebinds do not affect the GUI hotkey.
                            if (isPhysicalKey) { check(g_config.guiHotkey, true); }
                            check(g_config.borderlessHotkey);
                            check(g_config.imageOverlaysHotkey);
                            check(g_config.windowOverlaysHotkey);
                            check(g_config.ninjabrainOverlayHotkey);
                            check(g_config.keyRebinds.toggleHotkey);
                            for (const auto& hotkey : g_config.hotkeys) {
                                check(hotkey.keys);
                                for (const auto& alt : hotkey.altSecondaryModes) { check(alt.keys); }
                            }
                            for (const auto& hotkey : g_config.sensitivityHotkeys) { check(hotkey.keys); }
                            return names;
                        };

                        ImGui::TextUnformatted(tr("inputs.rebind_key_format", getLayoutSourceButtonLabel(s_layoutContextVk)).c_str());
                        ImGui::TextDisabled("%s %s", trc("inputs.rebind_applies_when"),
                                            getKeyboardLayoutCursorStateViewLabel(getKeyboardLayoutCursorStateViewId()));
                        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 500.0f * popupUiScale);
                        if (const KeyRebind* shown = shownRebind(); !rbPtr && shown) {
                            ImGui::TextColored(inheritedTextColor, "%s", trc("inputs.inherited_from_default_popup"));
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.inherited");
                        } else if (rbPtr && !rbPtr->enabled) {
                            ImGui::TextDisabled("%s", trc("inputs.rebind_is_off"));
                        }
                        {
                            const KeyRebind* shown = shownRebind();
                            // An old rebind can hide its held modifier key from key combos.
                            const bool sourceIsMainKeyOnly =
                                g_config.keyRebinds.enabled && shown && shown->enabled && !shown->sourceCountsForHotkeys;
                            if (const std::string names = listHotkeysUsingKey(s_layoutContextVk, sourceIsMainKeyOnly, true); !names.empty()) {
                                ImGui::TextUnformatted(
                                    tr("inputs.key_used_by_hotkeys", getLayoutSourceButtonLabel(s_layoutContextVk), names).c_str());
                                RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.source_hotkeys");
                            }
                            if (g_config.keyRebinds.resolveRebindTargetsForHotkeys && shown && shown->enabled &&
                                !isConsumeOnlyLayoutRebind(shown)) {
                                const KeyCode targetVk = resolveTriggerVkFor(shown, s_layoutContextVk);
                                if (targetVk != 0 && targetVk != s_layoutContextVk) {
                                    if (const std::string names = listHotkeysUsingKey(targetVk, true, false); !names.empty()) {
                                        ImGui::TextUnformatted(
                                            tr("inputs.triggered_key_used_by_hotkeys", getLayoutSourceButtonLabel(targetVk), names).c_str());
                                        RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.target_hotkeys");
                                    }
                                }
                            }
                        }
                        ImGui::PopTextWrapPos();
                        ImGui::Separator();

                        const float bindButtonW = 132.0f * popupUiScale;
                        const float auxButtonW = 82.0f * popupUiScale;
                        const float labelColumnW = 142.0f * popupUiScale;
                        const float popupInlineGap = 6.0f * popupUiScale;
                        bool openTriggersCustomPopup = false;
                        ImVec2 triggersCustomPopupAnchor = ImVec2(0.0f, 0.0f);
                        const std::string typesValue = typesValueFor(shownRebind(), s_layoutContextVk);
                        const std::string typesShiftValue = typesShiftValueFor(shownRebind(), s_layoutContextVk);
                        const std::string triggersValue = triggersValueFor(shownRebind(), s_layoutContextVk);
                        const bool disableTypeControls = cannotTypeFor(shownRebind(), s_layoutContextVk);
                        const bool layoutContextIsScrollWheel = isScrollWheelVk(s_layoutContextVk);
                        const bool layoutContextKeyIsCustom = containsLayoutSourceKey(g_config.keyRebinds.layoutExtraKeys, s_layoutContextVk) ||
                                                              (!containsLayoutSourceKey(builtInLayoutKeys, s_layoutContextVk) &&
                                                               countRebindsForSourceKey(s_layoutContextVk) > 0);
                        const bool allowCustomLayoutInputPicker = layoutContextKeyIsCustom && s_layoutContextOpenedFromCustomKey;
                        bool openCustomInputPickerPopup = false;
                        ImVec2 customInputPickerPopupAnchor = ImVec2(0.0f, 0.0f);
                        auto beginCustomInputCapture = [&]() {
                            cancelLayoutCapture();
                            s_layoutCustomInputCapturePending = true;
                            s_layoutCustomInputCaptureLastSeq = GetLatestBindingInputSequence();
                            MarkRebindBindingActive();
                        };

                        auto getScrollWheelPopupLabel = [&](KeyCode vk) -> const char* {
                            return (vk == Key::ScrollDown) ? trc("inputs.scroll_down_label") : trc("inputs.scroll_up_label");
                        };

                        auto setLayoutDisabledState = [&](LayoutDisableTarget target, bool disabled) {
                            if (target == LayoutDisableTarget::All) {
                                eraseRebindsForKeyAndCursorState(s_layoutContextVk, currentCursorStateId);
                                s_layoutContextPreferredIndex = -1;
                                idx = -1;

                                // A cursor-state layout needs an entry of its own to turn the key back on.
                                if (disabled || (strcmp(currentCursorStateId, kKeyRebindCursorStateAny) != 0 &&
                                                 defaultLayoutChangesKey(s_layoutContextVk))) {
                                    idx = createRebindForKeyIfMissing(s_layoutContextVk);
                                    s_layoutContextPreferredIndex = idx;
                                    if (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) {
                                        auto& r = g_config.keyRebinds.rebinds[idx];
                                        resetLayoutRebindToDefault(r, true);
                                        if (disabled) { r.toKey = 0; }
                                        g_configIsDirty = true;
                                        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                                        RebuildHotkeyMainKeys_Internal();
                                    }
                                }

                                rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                                return;
                            }

                            if (!disabled && (idx < 0 || idx >= (int)g_config.keyRebinds.rebinds.size()) &&
                                !findInheritedRebindForKey(s_layoutContextVk)) {
                                rbPtr = nullptr;
                                return;
                            }

                            idx = createRebindForKeyIfMissing(s_layoutContextVk);
                            s_layoutContextPreferredIndex = idx;
                            if (idx < 0 || idx >= (int)g_config.keyRebinds.rebinds.size()) {
                                rbPtr = nullptr;
                                return;
                            }

                            auto& r = g_config.keyRebinds.rebinds[idx];
                            switch (target) {
                            case LayoutDisableTarget::Types:
                                r.baseOutputDisabled = disabled;
                                if (disabled) {
                                    r.customOutputVK = 0;
                                    r.customOutputUnicode = 0;
                                    r.baseOutputShifted = false;
                                }
                                clearBaseTypesOverrideIfDefault(r, r.fromKey);
                                break;
                            case LayoutDisableTarget::TypesVkShift:
                                if (disabled) {
                                    r.shiftLayerEnabled = true;
                                    r.shiftLayerOutputDisabled = true;
                                    r.shiftLayerOutputVK = 0;
                                    r.shiftLayerOutputUnicode = 0;
                                    r.shiftLayerOutputShifted = false;
                                } else {
                                    r.shiftLayerOutputDisabled = false;
                                    if (!r.shiftLayerUsesCapsLock && r.shiftLayerOutputVK == 0 && r.shiftLayerOutputUnicode == 0 &&
                                        !r.shiftLayerOutputShifted) {
                                        r.shiftLayerEnabled = false;
                                    }
                                }
                                clearShiftLayerOverrideIfDefault(r, r.fromKey);
                                break;
                            case LayoutDisableTarget::Triggers:
                                r.triggerOutputDisabled = disabled;
                                r.OnOutputKeyEdited();
                                if (disabled) {
                                    r.toKey = r.fromKey;
                                    r.customOutputScanCode = 0;
                                } else if (r.toKey == 0) {
                                    r.toKey = r.fromKey;
                                }
                                break;
                            case LayoutDisableTarget::All:
                                break;
                            }

                            g_configIsDirty = true;
                            if (removeEmptyLayoutRebind(idx)) {
                                s_layoutContextPreferredIndex = -1;
                                idx = -1;
                            }

                            rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                        };

                        // Switching back brings back exactly what the switch replaced, unless a rebind was edited in between.
                        auto switchLayoutKeyMode = [&](LayoutKeyMode target) {
                            cancelLayoutCapture();
                            auto& rebinds = g_config.keyRebinds.rebinds;
                            const bool wasDisabled = isConsumeOnlyLayoutRebind(shownRebind());
                            const LayoutKeyMode current = wasDisabled                ? LayoutKeyMode::Disabled
                                                          : s_layoutContextSplitMode ? LayoutKeyMode::Split
                                                                                     : LayoutKeyMode::Full;
                            if (target == current) return;

                            if (rebinds != s_layoutRebindsAfterModeSwitch) {
                                for (auto& snapshot : s_layoutKeyModeSnapshots) { snapshot.reset(); }
                            }
                            s_layoutKeyModeSnapshots[static_cast<size_t>(current)] = LayoutKeyModeSnapshot{ rebinds, idx };
                            if (target != LayoutKeyMode::Disabled) { s_layoutContextSplitMode = target == LayoutKeyMode::Split; }

                            if (const auto& saved = s_layoutKeyModeSnapshots[static_cast<size_t>(target)]; saved.has_value()) {
                                if (rebinds != saved->rebinds) {
                                    rebinds = saved->rebinds;
                                    syncUnicodeEditBuffers();
                                    g_configIsDirty = true;
                                    std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                                    RebuildHotkeyMainKeys_Internal();
                                }
                                idx = saved->index;
                                s_layoutContextPreferredIndex = idx;
                            } else if (target == LayoutKeyMode::Disabled) {
                                setLayoutDisabledState(LayoutDisableTarget::All, true);
                            } else if (idx < 0 || idx >= (int)rebinds.size()) {
                                // The default layout disables the key, so it needs an entry of its own to work again.
                                if (wasDisabled) { setLayoutDisabledState(LayoutDisableTarget::All, false); }
                            } else {
                                if (target == LayoutKeyMode::Full) {
                                    setFullRebindState(rebinds[idx], rebinds[idx].fromKey);
                                    g_configIsDirty = true;
                                } else if (wasDisabled) {
                                    resetLayoutRebindToDefault(rebinds[idx], true);
                                    g_configIsDirty = true;
                                }
                                if ((target == LayoutKeyMode::Full || wasDisabled) && removeEmptyLayoutRebind(idx)) {
                                    s_layoutContextPreferredIndex = -1;
                                    idx = -1;
                                }
                            }
                            rbPtr = (idx >= 0 && idx < (int)rebinds.size()) ? &rebinds[idx] : nullptr;
                            s_layoutRebindsAfterModeSwitch = rebinds;
                        };

                        // The key that the output replaces, when it could take over the source key. 0 when there is nothing to offer.
                        auto findSwapVk = [&]() -> KeyCode {
                            if (!rbPtr || !rbPtr->enabled || s_layoutBindTarget != LayoutBindTarget::None || isConsumeOnlyLayoutRebind(rbPtr)) return 0;
                            // Nothing here may be set to press left click.
                            if (s_layoutContextVk == Key::MouseLeft) return 0;
                            const KeyCode outputVk = resolveTriggerVkFor(rbPtr, s_layoutContextVk);
                            if (outputVk == 0 || outputVk > 0xFF || outputVk == s_layoutContextVk) return 0;
                            if (rbPtr->customOutputScanCode != 0 && rbPtr->customOutputScanCode != platform::KeyToScanCode(outputVk)) return 0;
                            // A modifier without a side is not a key of its own.
                            if (outputVk == Key::Shift || outputVk == Key::Control || outputVk == Key::Alt) return 0;
                            if (findInheritedRebindForKey(outputVk)) return 0;
                            const bool hasRebind = std::any_of(
                                g_config.keyRebinds.rebinds.begin(), g_config.keyRebinds.rebinds.end(), [&](const KeyRebind& other) {
                                    return other.cursorState == currentCursorStateId && MatchesConfiguredInputKeyEvent(outputVk, outputVk, other.fromKey);
                                });
                            return hasRebind ? 0 : outputVk;
                        };

                        // The original key counts as an own choice where the default layout changes the key.
                        auto restoreOriginalOutputKey = [&]() {
                            if (idx < 0 && !defaultLayoutChangesKey(s_layoutContextVk)) return;
                            idx = createRebindForKeyIfMissing(s_layoutContextVk);
                            s_layoutContextPreferredIndex = idx;
                            auto& rebind = g_config.keyRebinds.rebinds[idx];
                            enableLayoutRebind(rebind);
                            rebind.toKey = rebind.fromKey;
                            rebind.triggerOutputDisabled = false;
                            rebind.customOutputScanCode = 0;
                            rebind.OnOutputKeyEdited();
                            if (s_layoutContextSplitMode) {
                                syncCustomOutputState(rebind);
                            } else {
                                setFullRebindState(rebind, rebind.fromKey);
                            }
                            g_configIsDirty = true;
                            if (removeEmptyLayoutRebind(idx)) {
                                s_layoutContextPreferredIndex = -1;
                                idx = -1;
                            }
                            rbPtr = (idx >= 0) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                        };

                        auto containsFilterText = [](const std::string& text, const std::string& filter) -> bool {
                            const auto lower = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
                            return filter.empty() || std::search(text.begin(), text.end(), filter.begin(), filter.end(), [&](char a, char b) {
                                                         return lower(a) == lower(b);
                                                     }) != text.end();
                        };

                        if (allowCustomLayoutInputPicker && s_layoutCustomInputCapturePending) {
                            MarkRebindCaptureActive();

                            KeyCode capturedVk = 0;
                            ScanCode capturedScanCode = 0;
                            bool capturedIsMouse = false;
                            if (ConsumeBindingInputEventSince(s_layoutCustomInputCaptureLastSeq, capturedVk, capturedScanCode, capturedIsMouse)) {
                                (void)capturedIsMouse;
                                if (capturedVk == Key::Escape) {
                                    s_layoutCustomInputCapturePending = false;
                                } else {
                                    const KeyCode sourceVk = normalizeCapturedLayoutSourceVk(capturedVk, capturedScanCode);
                                    s_layoutCustomInputCapturePending = false;
                                    (void)moveCustomLayoutSourceKey(s_layoutContextVk, sourceVk);
                                }
                            }
                        }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        auto recordPopupInteractionRect = [&](const char* id, const ImVec2& fallbackMin, const ImVec2& fallbackMax) {
                            ImVec2 min = ImGui::GetItemRectMin();
                            ImVec2 max = ImGui::GetItemRectMax();
                            if (max.x <= min.x || max.y <= min.y) {
                                min = fallbackMin;
                                max = fallbackMax;
                            }
                            RecordGuiTestInteractionRect(id, min, max);
                        };

                        auto popupButtonFallbackMax = [&](const ImVec2& min, float width) {
                            return ImVec2(min.x + width, min.y + ImGui::GetFrameHeight());
                        };

                        auto popupToggleFallbackMax = [&](const char* label, const ImVec2& min) {
                            const ImGuiStyle& style = ImGui::GetStyle();
                            const float boxSize = ImGui::GetFrameHeight();
                            const float textWidth = ImGui::CalcTextSize(label).x;
                            return ImVec2(min.x + boxSize + style.ItemInnerSpacing.x + textWidth, min.y + boxSize);
                        };

                        if (const int requestedSplitMode = ConsumeGuiTestKeyboardLayoutSplitModeRequest(); requestedSplitMode != -1) {
                            const bool splitMode = requestedSplitMode != 0;
                            s_layoutContextSplitMode = splitMode;
                            if (!splitMode && idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) {
                                auto& r = g_config.keyRebinds.rebinds[idx];
                                setFullRebindState(r, r.fromKey);
                                g_configIsDirty = true;

                                if (removeEmptyLayoutRebind(idx)) {
                                    s_layoutContextPreferredIndex = -1;
                                    idx = -1;
                                }
                            }
                            rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                        }

                        GuiTestKeyboardLayoutDisableTarget requestedDisableTarget = GuiTestKeyboardLayoutDisableTarget::None;
                        bool requestedDisableState = false;
                        if (ConsumeGuiTestKeyboardLayoutDisableTargetRequest(requestedDisableTarget, requestedDisableState)) {
                            if (layoutContextIsScrollWheel) {
                                if (requestedDisableTarget == GuiTestKeyboardLayoutDisableTarget::All) {
                                    setLayoutDisabledState(LayoutDisableTarget::All, requestedDisableState);
                                }
                            } else {
                                switch (requestedDisableTarget) {
                                case GuiTestKeyboardLayoutDisableTarget::All:
                                    setLayoutDisabledState(LayoutDisableTarget::All, requestedDisableState);
                                    break;
                                case GuiTestKeyboardLayoutDisableTarget::Types:
                                    setLayoutDisabledState(LayoutDisableTarget::Types, requestedDisableState);
                                    break;
                                case GuiTestKeyboardLayoutDisableTarget::TypesVkShift:
                                    setLayoutDisabledState(LayoutDisableTarget::TypesVkShift, requestedDisableState);
                                    break;
                                case GuiTestKeyboardLayoutDisableTarget::Triggers:
                                    setLayoutDisabledState(LayoutDisableTarget::Triggers, requestedDisableState);
                                    break;
                                default:
                                    break;
                                }
                            }
                        } else if (const int requestedOutputDisabled = ConsumeGuiTestKeyboardLayoutOutputDisabledRequest();
                                   !layoutContextIsScrollWheel && requestedOutputDisabled != -1) {
                            setLayoutDisabledState(LayoutDisableTarget::All, requestedOutputDisabled != 0);
                        }

                        if (const int requestedScrollWheelEnabled = ConsumeGuiTestKeyboardLayoutScrollWheelEnabledRequest();
                            layoutContextIsScrollWheel && requestedScrollWheelEnabled != -1) {
                            setLayoutDisabledState(LayoutDisableTarget::All, requestedScrollWheelEnabled == 0);
                        }

                        if (const GuiTestKeyboardLayoutBindTarget requestedBindTarget = ConsumeGuiTestKeyboardLayoutBindTargetRequest();
                            requestedBindTarget != GuiTestKeyboardLayoutBindTarget::None) {
                            idx = createRebindForPendingEdit(s_layoutContextVk);
                            s_layoutContextPreferredIndex = idx;
                            if (idx >= 0) {
                                switch (requestedBindTarget) {
                                case GuiTestKeyboardLayoutBindTarget::FullOutputVk:
                                    s_layoutBindTarget = LayoutBindTarget::FullOutputVk;
                                    break;
                                case GuiTestKeyboardLayoutBindTarget::TypesVk:
                                    s_layoutBindTarget = LayoutBindTarget::TypesVk;
                                    break;
                                case GuiTestKeyboardLayoutBindTarget::TypesVkShift:
                                    s_layoutBindTarget = LayoutBindTarget::TypesVkShift;
                                    break;
                                case GuiTestKeyboardLayoutBindTarget::TriggersVk:
                                    s_layoutBindTarget = LayoutBindTarget::TriggersVk;
                                    break;
                                default:
                                    break;
                                }
                                s_layoutBindIndex = idx;
                                s_layoutBindLastSeq = GetLatestBindingInputSequence();
                                MarkRebindBindingActive();
                            }
                        }

                        if (const int requestedShiftUppercase = ConsumeGuiTestKeyboardLayoutShiftUppercaseRequest(); requestedShiftUppercase != -1) {
                            idx = createRebindForKeyIfMissing(s_layoutContextVk);
                            s_layoutContextPreferredIndex = idx;
                            if (idx >= 0) {
                                auto& r = g_config.keyRebinds.rebinds[idx];
                                r.shiftLayerEnabled = true;
                                r.shiftLayerOutputDisabled = false;
                                if (r.shiftLayerOutputVK == 0) {
                                    r.shiftLayerOutputVK = resolveTypesVkFor(&r, r.fromKey, false);
                                }
                                r.shiftLayerOutputShifted = requestedShiftUppercase != 0;
                                clearShiftLayerOverrideIfDefault(r, r.fromKey);
                                g_configIsDirty = true;

                                if (removeEmptyLayoutRebind(idx)) {
                                    s_layoutContextPreferredIndex = -1;
                                    idx = -1;
                                }
                            }
                        }

                        if (const int requestedShiftCapsLock = ConsumeGuiTestKeyboardLayoutShiftCapsLockRequest(); requestedShiftCapsLock != -1) {
                            idx = createRebindForKeyIfMissing(s_layoutContextVk);
                            s_layoutContextPreferredIndex = idx;
                            if (idx >= 0) {
                                auto& r = g_config.keyRebinds.rebinds[idx];
                                r.shiftLayerEnabled = true;
                                if (r.shiftLayerOutputVK == 0) {
                                    r.shiftLayerOutputVK = resolveTypesVkFor(&r, r.fromKey, false);
                                }
                                r.shiftLayerUsesCapsLock = requestedShiftCapsLock != 0;
                                clearShiftLayerOverrideIfDefault(r, r.fromKey);
                                g_configIsDirty = true;

                                if (removeEmptyLayoutRebind(idx)) {
                                    s_layoutContextPreferredIndex = -1;
                                    idx = -1;
                                }
                            }
                        }

                        if (ConsumeGuiTestKeyboardLayoutOpenScanPickerRequest()) {
                            openTriggersCustomPopup = true;
                            triggersCustomPopupAnchor = ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + ImGui::GetFrameHeight());
                        }
#endif

                        if (layoutContextIsScrollWheel) {
                            const bool scrollWheelDisabled = isConsumeOnlyLayoutRebind(shownRebind());
                            const std::string scrollWheelLabel = getScrollWheelPopupLabel(s_layoutContextVk);
                            const ImVec2 scrollEnabledRectMin = ImGui::GetCursorScreenPos();
                            if (ImGui::RadioButton(scrollWheelLabel.c_str(), !scrollWheelDisabled)) {
                                setLayoutDisabledState(LayoutDisableTarget::All, false);
                            }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            recordPopupInteractionRect("inputs.keyboard_layout.popup.scroll_enabled", scrollEnabledRectMin,
                                                       popupToggleFallbackMax(scrollWheelLabel.c_str(), scrollEnabledRectMin));
#endif
                            const ImVec2 scrollDisabledRectMin = ImGui::GetCursorScreenPos();
                            if (ImGui::RadioButton(disableKeyLabel, scrollWheelDisabled)) {
                                setLayoutDisabledState(LayoutDisableTarget::All, true);
                            }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            recordPopupInteractionRect("inputs.keyboard_layout.popup.scroll_disabled", scrollDisabledRectMin,
                                                       popupToggleFallbackMax(disableKeyLabel, scrollDisabledRectMin));
#endif
                            ImGui::TextDisabled("%s", trc("inputs.scroll_only_disable"));
                        } else {
                            const bool outputDisabled = isConsumeOnlyLayoutRebind(shownRebind());
                            const ImVec2 fullRebindRectMin = ImGui::GetCursorScreenPos();
                            if (ImGui::RadioButton(trc("inputs.full_rebind_label"), !s_layoutContextSplitMode && !outputDisabled)) {
                                switchLayoutKeyMode(LayoutKeyMode::Full);
                            }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            recordPopupInteractionRect("inputs.keyboard_layout.popup.full_rebind", fullRebindRectMin,
                                                       popupToggleFallbackMax(trc("inputs.full_rebind_label"), fullRebindRectMin));
#endif
                            const ImVec2 splitRebindRectMin = ImGui::GetCursorScreenPos();
                            if (ImGui::RadioButton(trc("inputs.split_rebind_label"), s_layoutContextSplitMode && !outputDisabled)) {
                                switchLayoutKeyMode(LayoutKeyMode::Split);
                            }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            recordPopupInteractionRect("inputs.keyboard_layout.popup.split_rebind", splitRebindRectMin,
                                                       popupToggleFallbackMax(trc("inputs.split_rebind_label"), splitRebindRectMin));
#endif
                            const ImVec2 disabledOutputRectMin = ImGui::GetCursorScreenPos();
                            if (ImGui::RadioButton(disableKeyLabel, outputDisabled)) {
                                switchLayoutKeyMode(LayoutKeyMode::Disabled);
                            }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            recordPopupInteractionRect("inputs.keyboard_layout.popup.output_disabled", disabledOutputRectMin,
                                                       popupToggleFallbackMax(disableKeyLabel, disabledOutputRectMin));
#endif

                            rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                            if (!outputDisabled) {
                                ImGui::Dummy(ImVec2(0.0f, 4.0f * popupUiScale));
                                ImGui::Separator();

                                auto drawPopupRowLabel = [&](const char* tooltip, const char* label) {
                                const float rowBaseY = ImGui::GetCursorPosY();
                                const float markerYOffset = 2.0f * popupUiScale;
                                const float labelYOffset = -1.0f * popupUiScale;
                                ImGui::SetCursorPosY(rowBaseY + markerYOffset);
                                HelpMarker(tooltip);
                                ImGui::SameLine(0.0f, popupInlineGap);
                                ImGui::SetCursorPosY(rowBaseY + labelYOffset);
                                ImGui::AlignTextToFramePadding();
                                ImGui::TextUnformatted(label);
                            };

                            if (ImGui::BeginTable("##rebind_config_rows", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoPadOuterX)) {
                            ImGui::TableSetupColumn("##rebind_label", ImGuiTableColumnFlags_WidthFixed, labelColumnW);
                            ImGui::TableSetupColumn("##rebind_value", ImGuiTableColumnFlags_WidthStretch);

                            if (allowCustomLayoutInputPicker) {
                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                drawPopupRowLabel(trc("inputs.tooltip.custom_key_input"), trc("inputs.input_label"));
                                ImGui::TableSetColumnIndex(1);
                                {
                                    const std::string customInputValue = s_layoutCustomInputCapturePending
                                        ? std::string(trc("hotkeys.press_keys"))
                                        : getLayoutSourceButtonLabel(s_layoutContextVk);
                                    const ImVec2 customInputRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Button((customInputValue + "##custom_input_source").c_str(), ImVec2(bindButtonW, 0))) {
                                        beginCustomInputCapture();
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.custom_input", customInputRectMin,
                                                               popupButtonFallbackMax(customInputRectMin, bindButtonW));
                                    if (ConsumeGuiTestKeyboardLayoutBeginCustomInputCaptureRequest()) {
                                        beginCustomInputCapture();
                                    }
#endif
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    const ImVec2 customInputPickRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Button((tr("label.pick") + "##custom_input_pick").c_str(), ImVec2(auxButtonW, 0))) {
                                        cancelLayoutCapture();
                                        openCustomInputPickerPopup = true;
                                        customInputPickerPopupAnchor =
                                            ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4.0f * popupUiScale);
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.custom_input_pick", customInputPickRectMin,
                                                               popupButtonFallbackMax(customInputPickRectMin, auxButtonW));
                                    if (ConsumeGuiTestKeyboardLayoutOpenCustomInputPickerRequest()) {
                                        openCustomInputPickerPopup = true;
                                        customInputPickerPopupAnchor =
                                            ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4.0f * popupUiScale);
                                    }
#endif
                                }
                            }

                            if (!s_layoutContextSplitMode) {
                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                drawPopupRowLabel(trc("inputs.tooltip.rebind_output"), trc("inputs.output_label"));
                                ImGui::TableSetColumnIndex(1);
                                {
                                    std::string label = (s_layoutBindTarget == LayoutBindTarget::FullOutputVk)
                                        ? std::string(trc("hotkeys.press_keys"))
                                        : triggersValue;
                                    const ImVec2 outputRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Button((label + "##output_full").c_str(), ImVec2(bindButtonW, 0))) {
                                        idx = createRebindForPendingEdit(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            s_layoutBindTarget = LayoutBindTarget::FullOutputVk;
                                            s_layoutBindIndex = idx;
                                            s_layoutBindLastSeq = GetLatestBindingInputSequence();
                                            MarkRebindBindingActive();
                                        }
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.output", outputRectMin,
                                                               popupButtonFallbackMax(outputRectMin, bindButtonW));
#endif
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    if (ImGui::Button((tr("label.pick") + "##output_scan_pick").c_str(), ImVec2(auxButtonW, 0))) {
                                        cancelLayoutCapture();
                                        openTriggersCustomPopup = true;
                                        triggersCustomPopupAnchor =
                                            ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4.0f * popupUiScale);
                                    }
                                    RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.output_pick");
                                }

                                if (const KeyCode swapVk = findSwapVk(); swapVk != 0) {
                                    ImGui::TableNextRow();
                                    ImGui::TableSetColumnIndex(1);
                                    const std::string swapLabel = tr("inputs.swap_also_set_format", getLayoutSourceButtonLabel(swapVk),
                                                                     getLayoutSourceButtonLabel(s_layoutContextVk));
                                    const bool swapPressed = ImGui::SmallButton((swapLabel + "##swap").c_str());
                                    RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.swap");
                                    if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", trc("inputs.tooltip.swap_also_set")); }
                                    if (swapPressed) {
                                        KeyRebind swapped;
                                        swapped.fromKey = swapVk;
                                        swapped.toKey = s_layoutContextVk;
                                        swapped.cursorState = currentCursorStateId;
                                        setFullRebindState(swapped, swapped.fromKey);
                                        g_config.keyRebinds.rebinds.push_back(swapped);
                                        rbPtr = &g_config.keyRebinds.rebinds[idx];
                                        syncUnicodeEditBuffers();
                                        g_configIsDirty = true;
                                        std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                                        RebuildHotkeyMainKeys_Internal();
                                    }
                                }
                            } else {
                                const bool typesDisabled = isBaseTypesOutputDisabled(shownRebind());
                                const bool shiftTypesDisabled = isShiftTypesOutputDisabled(shownRebind());
                                const bool triggersDisabled = isTriggerOutputDisabled(shownRebind());
                                const auto renderRejectedKeyNote = [&](LayoutBindTarget target) {
                                    if (s_layoutBindTarget != target || s_layoutRejectedBindTarget != target) return;
                                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "%s", trc("inputs.key_cannot_type"));
                                    RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.key_cannot_type");
                                };
                                const auto renderUppercaseTooltip = []() {
                                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                                        ImGui::SetTooltip("%s", trc("inputs.tooltip.uppercase"));
                                    }
                                };

                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                drawPopupRowLabel(trc("inputs.tooltip.rebind_types"), trc("inputs.types_label"));
                                ImGui::TableSetColumnIndex(1);
                                {
                                    ImGui::BeginDisabled(disableTypeControls);
                                    std::string label = (s_layoutBindTarget == LayoutBindTarget::TypesVk)
                                        ? std::string(trc("hotkeys.press_keys"))
                                        : typesValue;
                                    const ImVec2 typesRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Button((label + "##types").c_str(), ImVec2(bindButtonW, 0))) {
                                        idx = createRebindForPendingEdit(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            s_layoutBindTarget = LayoutBindTarget::TypesVk;
                                            s_layoutBindIndex = idx;
                                            s_layoutBindLastSeq = GetLatestBindingInputSequence();
                                            MarkRebindBindingActive();
                                        }
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.types", typesRectMin,
                                                               popupButtonFallbackMax(typesRectMin, bindButtonW));
#endif
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    const bool customTypesPressed = ImGui::Button((tr("label.custom") + "##types_custom").c_str(), ImVec2(auxButtonW, 0));
                                    RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.types_custom");
                                    if (customTypesPressed) {
                                        idx = createRebindForPendingEdit(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            s_layoutUnicodeEditIndex = idx;
                                            s_layoutUnicodeEditTarget = LayoutUnicodeEditTarget::TypesBase;
                                            const auto& r = g_config.keyRebinds.rebinds[idx];
                                            s_layoutUnicodeEditText =
                                                (r.customOutputUnicode != 0) ? formatCodepointUPlus((uint32_t)r.customOutputUnicode) : std::string();
                                            MarkRebindBindingActive();
                                        }
                                    }
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    ImGui::BeginDisabled(typesDisabled);
                                    ImGui::AlignTextToFramePadding();
                                    bool baseOutputShifted = shownRebind() ? shownRebind()->baseOutputShifted : false;
                                    const ImVec2 typesUppercaseRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Checkbox((std::string(trc("inputs.uppercase_label")) + "##types_uppercase").c_str(), &baseOutputShifted)) {
                                        idx = createRebindForKeyIfMissing(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            auto& r = g_config.keyRebinds.rebinds[idx];
                                            r.baseOutputDisabled = false;
                                            r.baseOutputShifted = baseOutputShifted;
                                            clearBaseTypesOverrideIfDefault(r, r.fromKey);
                                            g_configIsDirty = true;

                                            if (removeEmptyLayoutRebind(idx)) {
                                                s_layoutContextPreferredIndex = -1;
                                                idx = -1;
                                            }
                                        }
                                    }
                                    ImGui::EndDisabled();
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.types_uppercase", typesUppercaseRectMin,
                                                               popupToggleFallbackMax(trc("inputs.uppercase_label"), typesUppercaseRectMin));
#endif
                                    renderUppercaseTooltip();
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    ImGui::AlignTextToFramePadding();
                                    bool typesDisabledToggle = typesDisabled;
                                    const ImVec2 typesDisabledRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Checkbox((std::string(disableKeyLabel) + "##types_disabled").c_str(), &typesDisabledToggle)) {
                                        setLayoutDisabledState(LayoutDisableTarget::Types, typesDisabledToggle);
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.types_disabled", typesDisabledRectMin,
                                                               popupToggleFallbackMax(disableKeyLabel, typesDisabledRectMin));
#endif
                                    ImGui::EndDisabled();
                                    renderRejectedKeyNote(LayoutBindTarget::TypesVk);
                                }

                                rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;

                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                drawPopupRowLabel(trc("inputs.tooltip.rebind_types_shift"), trc("inputs.types_shift_label"));
                                ImGui::TableSetColumnIndex(1);
                                {
                                    ImGui::BeginDisabled(disableTypeControls);
                                    std::string label = (s_layoutBindTarget == LayoutBindTarget::TypesVkShift)
                                        ? std::string(trc("hotkeys.press_keys"))
                                        : typesShiftValue;
                                    const ImVec2 typesShiftRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Button((label + "##types_shift").c_str(), ImVec2(bindButtonW, 0))) {
                                        idx = createRebindForPendingEdit(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            s_layoutBindTarget = LayoutBindTarget::TypesVkShift;
                                            s_layoutBindIndex = idx;
                                            s_layoutBindLastSeq = GetLatestBindingInputSequence();
                                            MarkRebindBindingActive();
                                        }
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.types_shift", typesShiftRectMin,
                                                               popupButtonFallbackMax(typesShiftRectMin, bindButtonW));
#endif
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    const bool customShiftTypesPressed = ImGui::Button((tr("label.custom") + "##types_shift_custom").c_str(), ImVec2(auxButtonW, 0));
                                    RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.types_shift_custom");
                                    if (customShiftTypesPressed) {
                                        idx = createRebindForPendingEdit(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            const auto& r = g_config.keyRebinds.rebinds[idx];
                                            s_layoutUnicodeEditIndex = idx;
                                            s_layoutUnicodeEditTarget = LayoutUnicodeEditTarget::TypesShift;
                                            s_layoutUnicodeEditText =
                                                (r.shiftLayerOutputUnicode != 0)
                                                    ? formatCodepointUPlus((uint32_t)r.shiftLayerOutputUnicode)
                                                    : std::string();
                                            MarkRebindBindingActive();
                                        }
                                    }
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    ImGui::BeginDisabled(shiftTypesDisabled);
                                    ImGui::AlignTextToFramePadding();
                                    bool shiftLayerOutputShifted = shownRebind() ? shownRebind()->shiftLayerOutputShifted : false;
                                    const ImVec2 typesShiftUppercaseRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Checkbox((std::string(trc("inputs.uppercase_label")) + "##types_shift_uppercase").c_str(),
                                                        &shiftLayerOutputShifted)) {
                                        idx = createRebindForKeyIfMissing(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            auto& r = g_config.keyRebinds.rebinds[idx];
                                            r.shiftLayerEnabled = true;
                                            r.shiftLayerOutputDisabled = false;
                                            if (r.shiftLayerOutputVK == 0) {
                                                r.shiftLayerOutputVK = resolveTypesVkFor(&r, r.fromKey, false);
                                            }
                                            r.shiftLayerOutputShifted = shiftLayerOutputShifted;
                                            clearShiftLayerOverrideIfDefault(r, r.fromKey);
                                            g_configIsDirty = true;

                                            if (removeEmptyLayoutRebind(idx)) {
                                                s_layoutContextPreferredIndex = -1;
                                                idx = -1;
                                            }
                                        }
                                    }
                                    ImGui::EndDisabled();
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.types_shift_uppercase", typesShiftUppercaseRectMin,
                                                               popupToggleFallbackMax(trc("inputs.uppercase_label"), typesShiftUppercaseRectMin));
#endif
                                    renderUppercaseTooltip();
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    ImGui::AlignTextToFramePadding();
                                    bool shiftTypesDisabledToggle = shiftTypesDisabled;
                                    const ImVec2 typesShiftDisabledRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Checkbox((std::string(disableKeyLabel) + "##types_shift_disabled").c_str(),
                                                        &shiftTypesDisabledToggle)) {
                                        setLayoutDisabledState(LayoutDisableTarget::TypesVkShift, shiftTypesDisabledToggle);
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.types_shift_disabled", typesShiftDisabledRectMin,
                                                               popupToggleFallbackMax(disableKeyLabel, typesShiftDisabledRectMin));
#endif
                                    ImGui::EndDisabled();
                                    renderRejectedKeyNote(LayoutBindTarget::TypesVkShift);
                                }

                                rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;

                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                drawPopupRowLabel(trc("inputs.tooltip.rebind_types_shift_caps_lock"), trc("inputs.shift_layer_label"));
                                ImGui::TableSetColumnIndex(1);
                                {
                                    ImGui::BeginDisabled(disableTypeControls);
                                    bool shiftLayerUsesCapsLock = shownRebind() ? shownRebind()->shiftLayerUsesCapsLock : false;
                                    const ImVec2 shiftCapsLockRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Checkbox(trc("inputs.shift_layer_caps_lock_label"), &shiftLayerUsesCapsLock)) {
                                        idx = createRebindForKeyIfMissing(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            auto& r = g_config.keyRebinds.rebinds[idx];
                                            r.shiftLayerEnabled = true;
                                            if (r.shiftLayerOutputVK == 0) {
                                                r.shiftLayerOutputVK = resolveTypesVkFor(&r, r.fromKey, false);
                                            }
                                            r.shiftLayerUsesCapsLock = shiftLayerUsesCapsLock;
                                            clearShiftLayerOverrideIfDefault(r, r.fromKey);
                                            g_configIsDirty = true;

                                            if (removeEmptyLayoutRebind(idx)) {
                                                s_layoutContextPreferredIndex = -1;
                                                idx = -1;
                                            }
                                        }
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.shift_caps_lock", shiftCapsLockRectMin,
                                                               popupToggleFallbackMax(trc("inputs.shift_layer_caps_lock_label"), shiftCapsLockRectMin));
#endif
                                    ImGui::EndDisabled();
                                }

                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                drawPopupRowLabel(trc("inputs.tooltip.rebind_triggers"), trc("inputs.triggers_label"));
                                ImGui::TableSetColumnIndex(1);
                                {
                                    std::string label = (s_layoutBindTarget == LayoutBindTarget::TriggersVk)
                                        ? std::string(trc("hotkeys.press_keys"))
                                        : triggersValue;
                                    const ImVec2 triggersRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Button((label + "##triggers").c_str(), ImVec2(bindButtonW, 0))) {
                                        idx = createRebindForPendingEdit(s_layoutContextVk);
                                        s_layoutContextPreferredIndex = idx;
                                        if (idx >= 0) {
                                            s_layoutBindTarget = LayoutBindTarget::TriggersVk;
                                            s_layoutBindIndex = idx;
                                            s_layoutBindLastSeq = GetLatestBindingInputSequence();
                                            MarkRebindBindingActive();
                                        }
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.triggers", triggersRectMin,
                                                               popupButtonFallbackMax(triggersRectMin, bindButtonW));
#endif
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    if (ImGui::Button((tr("label.pick") + "##triggers_scan_pick").c_str(), ImVec2(auxButtonW, 0))) {
                                        cancelLayoutCapture();
                                        openTriggersCustomPopup = true;
                                        triggersCustomPopupAnchor =
                                            ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4.0f * popupUiScale);
                                    }
                                    ImGui::SameLine(0.0f, popupInlineGap);
                                    ImGui::AlignTextToFramePadding();
                                    bool triggersDisabledToggle = triggersDisabled;
                                    const ImVec2 triggersDisabledRectMin = ImGui::GetCursorScreenPos();
                                    if (ImGui::Checkbox((std::string(disableKeyLabel) + "##triggers_disabled").c_str(),
                                                        &triggersDisabledToggle)) {
                                        setLayoutDisabledState(LayoutDisableTarget::Triggers, triggersDisabledToggle);
                                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                    recordPopupInteractionRect("inputs.keyboard_layout.popup.triggers_disabled", triggersDisabledRectMin,
                                                               popupToggleFallbackMax(disableKeyLabel, triggersDisabledRectMin));
#endif
                                }
                            }

                                ImGui::EndTable();
                            }
                            }
                        }

                        if (openCustomInputPickerPopup) {
                            ImGui::SetNextWindowPos(customInputPickerPopupAnchor, ImGuiCond_Appearing);
                            ImGui::OpenPopup(trc("inputs.custom_key_input_picker"));
                        }
                        ImGui::SetNextWindowSizeConstraints(ImVec2(340.0f * popupUiScale, 220.0f * popupUiScale),
                                                            ImVec2(520.0f * popupUiScale, 460.0f * popupUiScale));

                        if (ImGui::BeginPopup(trc("inputs.custom_key_input_picker"))) {
                                MarkRebindBindingActive();
                                ImGui::SetWindowFontScale(popupUiScale);
                                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                                    s_layoutEscapeRequiresRelease = true;
                                    layoutEscapeConsumedThisFrame = true;
                                    ImGui::CloseCurrentPopup();
                                }

                                const std::string currentSourceText = tr("inputs.current_format", getLayoutSourceButtonLabel(s_layoutContextVk).c_str());
                                ImGui::TextUnformatted(currentSourceText.c_str());
                                ImGui::Separator();

                                static int s_customInputFilterGroup = -1;
                                static std::string s_customInputFilterText;
                                if (ImGui::IsWindowAppearing()) {
                                    s_customInputFilterGroup = -1;
                                    s_customInputFilterText.clear();
                                    ImGui::SetKeyboardFocusHere();
                                }
                                ImGui::SetNextItemWidth(-FLT_MIN);
                                ImGui::InputTextWithHint("##custom_input_filter", trc("inputs.key_list_filter_hint"), &s_customInputFilterText);

                                const char* groupLabels[SG_COUNT + 1] = {
                                    trc("inputs.scan_group_all"), trc("inputs.scan_group_alpha"), trc("inputs.scan_group_digit"),
                                    trc("inputs.scan_group_function"), trc("inputs.scan_group_nav"), trc("inputs.scan_group_numpad"),
                                    trc("inputs.scan_group_modifier"), trc("inputs.scan_group_other")
                                };
                                for (int g = -1; g < SG_Raw; ++g) {
                                    if (g > -1) ImGui::SameLine();
                                    bool active = (s_customInputFilterGroup == g);
                                    if (active) {
                                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                                    }
                                    if (ImGui::Button(groupLabels[g + 1])) { s_customInputFilterGroup = g; }
                                    if (active) { ImGui::PopStyleColor(2); }
                                }
                                ImGui::Spacing();

                                auto tryApplyCustomInputSource = [&](KeyCode requestedVk) -> bool {
                                    if (!moveCustomLayoutSourceKey(s_layoutContextVk, requestedVk)) return false;
                                    ImGui::CloseCurrentPopup();
                                    return true;
                                };

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                if (const ScanCode requestedScan = ConsumeGuiTestKeyboardLayoutSelectCustomInputScanRequest(); requestedScan != 0) {
                                    (void)tryApplyCustomInputSource(customLayoutSourceVkFromScan(requestedScan));
                                }
#endif

                                ImGui::BeginChild("##custom_input_source_list", ImVec2(0.0f, 260.0f * popupUiScale), true);
                                std::unordered_set<KeyCode> shownCustomInputVks;
                                auto appendCustomInputOption = [&](KeyCode optionVk, const std::string& optionLabel, int optionGroup) {
                                    if (optionVk == 0) return;
                                    if (s_customInputFilterGroup >= 0 && optionGroup != s_customInputFilterGroup) return;
                                    if (!containsFilterText(optionLabel, s_customInputFilterText)) return;
                                    if (!shownCustomInputVks.insert(optionVk).second) return;
                                    if (optionVk != s_layoutContextVk && !canMoveCustomLayoutSourceKey(s_layoutContextVk, optionVk)) return;

                                    const bool selected = optionVk == s_layoutContextVk;
                                    const std::string itemLabel = optionLabel + "##custom_input_option_" + std::to_string((unsigned)optionVk);
                                    if (ImGui::Selectable(itemLabel.c_str(), selected)) {
                                        (void)tryApplyCustomInputSource(optionVk);
                                    }
                                };

                                for (const auto& it : s_knownScanCodes) {
                                    if (it.group == SG_Raw) continue;
                                    const KeyCode optionVk = customLayoutSourceVkFromScan(it.scan);
                                    if (optionVk == 0) continue;
                                    appendCustomInputOption(optionVk, getLayoutSourceButtonLabel(optionVk), it.group);
                                }

                                appendCustomInputOption(Key::MouseLeft, getLayoutSourceButtonLabel(Key::MouseLeft), SG_Other);
                                appendCustomInputOption(Key::MouseRight, getLayoutSourceButtonLabel(Key::MouseRight), SG_Other);
                                appendCustomInputOption(Key::MouseMiddle, getLayoutSourceButtonLabel(Key::MouseMiddle), SG_Other);
                                appendCustomInputOption(Key::MouseX1, getLayoutSourceButtonLabel(Key::MouseX1), SG_Other);
                                appendCustomInputOption(Key::MouseX2, getLayoutSourceButtonLabel(Key::MouseX2), SG_Other);
                                appendCustomInputOption(Key::ScrollUp, getLayoutSourceButtonLabel(Key::ScrollUp), SG_Other);
                                appendCustomInputOption(Key::ScrollDown, getLayoutSourceButtonLabel(Key::ScrollDown), SG_Other);
                                ImGui::EndChild();

                                ImGui::EndPopup();
                        }

                        idx = (idx >= 0) ? idx : findBestRebindIndexForKey(s_layoutContextVk);
                        KeyRebind* r = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;

                        if (openTriggersCustomPopup) {
                            ImGui::SetNextWindowPos(triggersCustomPopupAnchor, ImGuiCond_Appearing);
                            ImGui::OpenPopup(trc("inputs.triggers_custom"));
                        }
                        ImGui::SetNextWindowSizeConstraints(ImVec2(340.0f * popupUiScale, 220.0f * popupUiScale),
                                                            ImVec2(520.0f * popupUiScale, 460.0f * popupUiScale));

                        if (ImGui::BeginPopup(trc("inputs.triggers_custom"))) {
                                MarkRebindBindingActive();
                                ImGui::SetWindowFontScale(popupUiScale);
                                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                                    s_layoutEscapeRequiresRelease = true;
                                    layoutEscapeConsumedThisFrame = true;
                                    ImGui::CloseCurrentPopup();
                                }

                                const KeyRebind* shown = r ? r : findInheritedRebindForKey(s_layoutContextVk);
                                KeyCode curTriggerVk = shown ? shown->toKey : s_layoutContextVk;
                                if (curTriggerVk == 0) curTriggerVk = s_layoutContextVk;
                                ScanCode curScan = (shown && shown->useCustomOutput && shown->customOutputScanCode != 0) ? shown->customOutputScanCode
                                                                                                          : platform::KeyToScanCode(curTriggerVk);
                                std::string preview = scanCodeToDisplayName(curScan, curTriggerVk);
                                const ScanCode defaultScan = platform::KeyToScanCode(curTriggerVk);
                                const std::string defaultPreview = scanCodeToDisplayName(defaultScan, curTriggerVk);

                                const std::string currentPreviewText = tr("inputs.current_format", preview.c_str());
                                ImGui::TextUnformatted(currentPreviewText.c_str());
                                ImGui::Separator();

                                static int s_scanFilterGroup = -1; // -1 = All
                                static std::string s_scanFilterText;
                                if (ImGui::IsWindowAppearing()) {
                                    s_scanFilterGroup = -1;
                                    s_scanFilterText.clear();
                                    ImGui::SetKeyboardFocusHere();
                                }
                                ImGui::SetNextItemWidth(-FLT_MIN);
                                ImGui::InputTextWithHint("##scan_filter", trc("inputs.key_list_filter_hint"), &s_scanFilterText);
                                RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.scan_filter");
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                if (const int requestedScanFilterGroup = ConsumeGuiTestKeyboardLayoutScanFilterRequest();
                                    requestedScanFilterGroup >= -1 && requestedScanFilterGroup < SG_Raw) {
                                    s_scanFilterGroup = requestedScanFilterGroup;
                                }
#endif

                                auto clearTriggerCustomScan = [&]() {
                                    if (idx < 0 || idx >= (int)g_config.keyRebinds.rebinds.size()) return;
                                    auto& rr = g_config.keyRebinds.rebinds[idx];
                                    s_layoutAddedRebindIndex = -1;
                                    rr.triggerOutputDisabled = false;
                                    rr.customOutputScanCode = 0;
                                    rr.OnOutputKeyEdited();
                                    if (rr.customOutputVK == 0 && rr.customOutputUnicode == 0) rr.useCustomOutput = false;
                                    g_configIsDirty = true;
                                    r = &rr;
                                };

                                auto tryApplyTriggerCustomScan = [&](ScanCode requestedScan) -> bool {
                                    const auto found = std::find_if(s_knownScanCodes.begin(), s_knownScanCodes.end(),
                                                                    [&](const KnownScanCode& known) { return known.scan == requestedScan; });
                                    if (found == s_knownScanCodes.end()) return false;
                                    if (found->group == SG_Raw) return false;
                                    if (s_scanFilterGroup >= 0 && found->group != s_scanFilterGroup) return false;

                                    const KeyCode requestedVk = customLayoutSourceVkFromScan(requestedScan);
                                    if (requestedVk == 0) return false;

                                    idx = createRebindForKeyIfMissing(s_layoutContextVk);
                                    s_layoutContextPreferredIndex = idx;
                                    if (idx < 0) return false;

                                    auto& rr = g_config.keyRebinds.rebinds[idx];
                                    enableLayoutRebind(rr);
                                    rr.toKey = requestedVk;
                                    rr.OnOutputKeyEdited();
                                    rr.triggerOutputDisabled = false;
                                    rr.useCustomOutput = true;
                                    rr.customOutputScanCode = requestedScan;
                                    if (!s_layoutContextSplitMode) {
                                        setFullRebindState(rr, rr.fromKey);
                                        if (idx >= 0 && idx < (int)s_rebindUnicodeTextEdit.size()) {
                                            s_rebindUnicodeTextEdit[idx].clear();
                                        }
                                    }
                                    g_configIsDirty = true;
                                    r = &rr;
                                    return true;
                                };

                                const bool isOriginalKey = !shown || (curScan == defaultScan && !isConsumeOnlyLayoutRebind(shown) &&
                                                                      resolveTriggerVkFor(shown, s_layoutContextVk) == s_layoutContextVk);
                                const bool restoreOriginalKey = ImGui::Selectable(
                                    tr("inputs.pick_original_key_format", getLayoutSourceButtonLabel(s_layoutContextVk)).c_str(), isOriginalKey);
                                RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.pick_original");
                                if (restoreOriginalKey) {
                                    restoreOriginalOutputKey();
                                    r = rbPtr;
                                }
                                if (r && r->useCustomOutput && r->customOutputScanCode != 0 && curScan != defaultScan) {
                                    if (ImGui::Selectable(tr("inputs.scan_reset_default_format", defaultPreview.c_str()).c_str())) {
                                        clearTriggerCustomScan();
                                    }
                                    if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", trc("inputs.tooltip.scan_reset_default")); }
                                }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                if (ConsumeGuiTestKeyboardLayoutResetScanToDefaultRequest()) {
                                    clearTriggerCustomScan();
                                }
#endif
                                ImGui::Separator();

                                const char* groupLabels[SG_COUNT + 1] = {
                                    trc("inputs.scan_group_all"), trc("inputs.scan_group_alpha"), trc("inputs.scan_group_digit"),
                                    trc("inputs.scan_group_function"), trc("inputs.scan_group_nav"), trc("inputs.scan_group_numpad"),
                                    trc("inputs.scan_group_modifier"), trc("inputs.scan_group_other")
                                };
                                for (int g = -1; g < SG_Raw; ++g) {
                                    if (g > -1) ImGui::SameLine();
                                    bool active = (s_scanFilterGroup == g);
                                    if (active) {
                                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                                    }
                                    if (ImGui::Button(groupLabels[g + 1])) { s_scanFilterGroup = g; }
                                    if (active) { ImGui::PopStyleColor(2); }
                                }
                                ImGui::Spacing();

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                                if (const ScanCode requestedScan = ConsumeGuiTestKeyboardLayoutSelectScanRequest(); requestedScan != 0) {
                                    (void)tryApplyTriggerCustomScan(requestedScan);
                                }
#endif

                                ImGui::BeginChild("##triggers_custom_list", ImVec2(0.0f, 260.0f * popupUiScale), true);
                                for (const auto& it : s_knownScanCodes) {
                                    if (it.group == SG_Raw) continue;
                                    if (s_scanFilterGroup >= 0 && it.group != s_scanFilterGroup) continue;
                                    const ScanCode scan = it.scan;
                                    const std::string& name = it.name;
                                    const std::string itemText = name + "  (" + formatScanHex(scan) + ")";
                                    if (!containsFilterText(itemText, s_scanFilterText)) continue;
                                    const std::string itemLabel = itemText + "##scan_" + std::to_string((unsigned)scan);

                                    const bool selected = (r && r->useCustomOutput && r->customOutputScanCode == scan);
                                    if (ImGui::Selectable(itemLabel.c_str(), selected) && tryApplyTriggerCustomScan(scan)) {
                                        ImGui::CloseCurrentPopup();
                                    }
                                }
                                ImGui::EndChild();

                                ImGui::EndPopup();
                        }

                        rbPtr = (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) ? &g_config.keyRebinds.rebinds[idx] : nullptr;
                        if (!layoutContextIsScrollWheel && cannotTypeFor(shownRebind(), s_layoutContextVk)) {
                            ImGui::TextDisabled(trc("inputs.cannot_type"));
                        }

                        if (!layoutContextIsScrollWheel) {
                            ImGui::Spacing();
                        }

                        const bool resetPressed = !layoutContextIsScrollWheel &&
                                                  ImGui::Button((tr("label.reset") + "##layout_reset").c_str(), ImVec2(102.0f * popupUiScale, 0));
                        if (!layoutContextIsScrollWheel) { RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.reset"); }
                        if (resetPressed) {
                            if (idx >= 0 && idx < (int)g_config.keyRebinds.rebinds.size()) {
                                auto& r = g_config.keyRebinds.rebinds[idx];
                                resetLayoutRebindToDefault(r, true);
                                g_configIsDirty = true;

                                if (idx >= 0 && idx < (int)s_rebindUnicodeTextEdit.size()) s_rebindUnicodeTextEdit[idx].clear();

                                if (isNoOpRebindForKey(r, r.fromKey)) {
                                    eraseRebindIndex(idx);
                                    s_layoutContextPreferredIndex = -1;
                                } else {
                                    std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                                    RebuildHotkeyMainKeys_Internal();
                                }
                            }
                        }

                        if (layoutContextKeyIsCustom) {
                            if (!layoutContextIsScrollWheel) { ImGui::SameLine(); }
                            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.36f, 0.14f, 0.14f, 0.90f));
                            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.50f, 0.16f, 0.16f, 0.95f));
                            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.28f, 0.10f, 0.10f, 1.00f));
                            if (ImGui::Button((tr("inputs.remove_custom_bind") + "##layout_remove_custom_key").c_str(),
                                              ImVec2(194.0f * popupUiScale, 0))) {
                                queueCustomLayoutKeyRemoval(s_layoutContextVk);
                                ImGui::CloseCurrentPopup();
                            }
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.popup.remove_custom_key");
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s", trc("inputs.tooltip.remove_custom_bind"));
                            }
                            ImGui::PopStyleColor(3);
                        }

                        ImGui::PopStyleVar(3);
                        ImGui::EndPopup();
                    }

                    const float totalH = (keyboardTotalH > mouseDiagramTotalH) ? keyboardTotalH : mouseDiagramTotalH;

                    auto hasCustomLayoutSourceKey = [&](KeyCode vk) {
                        if (containsLayoutSourceKey(g_config.keyRebinds.layoutExtraKeys, vk)) return true;
                        for (const auto& rebind : g_config.keyRebinds.rebinds) {
                            if (rebind.fromKey == vk && !containsLayoutSourceKey(builtInLayoutKeys, vk)) {
                                return true;
                            }
                        }
                        return false;
                    };

                    if (s_layoutAddCustomKeyPending) {
                        MarkRebindCaptureActive();

                        KeyCode capturedVk = 0;
                        ScanCode capturedScanCode = 0;
                        bool capturedIsMouse = false;
                        if (ConsumeBindingInputEventSince(s_layoutAddCustomKeyLastSeq, capturedVk, capturedScanCode, capturedIsMouse)) {
                            (void)capturedIsMouse;
                            const bool cancelled = capturedVk == Key::Escape;
                            if (cancelled) {
                                s_layoutEscapeRequiresRelease = true;
                                layoutEscapeConsumedThisFrame = true;
                            }
                            const KeyCode sourceVk = cancelled ? 0 : normalizeCapturedLayoutSourceVk(capturedVk, capturedScanCode);
                            const bool existingCustomSourceKey = hasCustomLayoutSourceKey(sourceVk);

                            // A key of the picture needs no second button below it.
                            const bool shownInPicture = !existingCustomSourceKey && containsLayoutSourceKey(builtInLayoutKeys, sourceVk);

                            s_layoutAddCustomKeyPending = false;
                            if (sourceVk != 0 && !existingCustomSourceKey && !shownInPicture) {
                                g_config.keyRebinds.layoutExtraKeys.push_back(sourceVk);
                                g_configIsDirty = true;
                            }

                            if (sourceVk != 0) {
                                openRebindContextFor(sourceVk, !shownInPicture);
                            }
                        }
                    }

                    const std::vector<KeyCode> customLayoutKeys = collectCustomLayoutKeys();

                    ImGui::SetCursorPos(ImVec2(layoutStart.x, layoutStart.y + totalH + gap));

                    ImGui::Spacing();
                    ImGui::SeparatorText(trc("inputs.custom_layout_keys"));
                    auto beginAddCustomBindCapture = [&]() {
                        s_layoutAddCustomKeyPending = true;
                        s_layoutAddCustomKeyLastSeq = GetLatestBindingInputSequence();
                        MarkRebindBindingActive();
                    };
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                    if (ConsumeGuiTestKeyboardLayoutBeginAddCustomBindRequest()) {
                        beginAddCustomBindCapture();
                    }
#endif
                    const char* addCustomBindLabel = s_layoutAddCustomKeyPending ? trc("hotkeys.press_keys") : trc("inputs.add_custom_bind");
                    if (ImGui::Button(addCustomBindLabel, ImVec2(190.0f * popupUiScale, 0.0f))) {
                        beginAddCustomBindCapture();
                    }
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                    RecordGuiTestInteractionRect("inputs.keyboard_layout_add_custom_bind", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
#endif
                    ImGui::SameLine();
                    HelpMarker(trc("inputs.tooltip.add_custom_bind"));
                    if (s_layoutAddCustomKeyPending) {
                        ImGui::SameLine();
                        if (ImGui::Button((tr("label.cancel") + "##layoutAddCustomBindCancel").c_str())) {
                            s_layoutAddCustomKeyPending = false;
                        }
                    }

                    if (!customLayoutKeys.empty()) {
                        float customKeyX = layoutStart.x;
                        float customKeyY = ImGui::GetCursorPosY() + gap * 0.5f;
                        const float customKeyWrapWidth =
                            (std::max)(keyboardMaxRowW + unit * 4.5f, ImGui::GetContentRegionAvail().x);
                        const float customKeyWrapX = layoutStart.x + customKeyWrapWidth;
                        float customKeyBottomY = customKeyY;

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        if (const KeyCode requestedRemoveCustomKey = ConsumeGuiTestKeyboardLayoutRemoveCustomKeyRequest(); requestedRemoveCustomKey != 0) {
                            queueCustomLayoutKeyRemoval(requestedRemoveCustomKey);
                        }
#endif

                        for (KeyCode vk : customLayoutKeys) {
                            const std::string keyLabel = getCompactLayoutSourceButtonLabel(vk);
                            const float keyW = unit;
                            const float customKeyGroupW = keyW;

                            if (customKeyX > layoutStart.x && customKeyX + customKeyGroupW > customKeyWrapX) {
                                customKeyX = layoutStart.x;
                                customKeyY += keyH + gap;
                            }

                            ImGui::SetCursorPos(ImVec2(customKeyX, customKeyY));
                            ImGui::PushID(static_cast<int>(vk));
                            ImGui::InvisibleButton("##customLayoutKey", ImVec2(keyW, keyH),
                                                  ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

                            const ImVec2 pMin = ImGui::GetItemRectMin();
                            const ImVec2 pMax = ImGui::GetItemRectMax();
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                            RecordGuiTestInteractionRect(std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(vk)),
                                                         pMin, pMax);
#endif

                            bool inherited = false;
                            const KeyRebind* rb = findShownRebindForKey(vk, inherited);
                            ImVec2 capMin = ImVec2(pMin.x + keyPadX, pMin.y + keyPadY);
                            ImVec2 capMax = ImVec2(pMax.x - keyPadX, pMax.y - keyPadY);
                            if (capMax.x <= capMin.x + 2.0f) {
                                capMin.x = pMin.x;
                                capMax.x = pMax.x;
                            }
                            if (capMax.y <= capMin.y + 2.0f) {
                                capMin.y = pMin.y;
                                capMax.y = pMax.y;
                            }
                            drawKeyCell(vk, keyLabel.c_str(), capMin, capMax, rb, inherited);

                            if (ImGui::IsItemHovered()) {
                                renderLayoutKeyTooltip(vk, getLayoutSourceButtonLabel(vk), rb, inherited, trc("inputs.tooltip.custom_layout_key"));
                            }

                            if (wasLayoutKeyClicked()) {
                                openRebindContextFor(vk, true);
                            }

                            ImGui::PopID();
                            customKeyBottomY = (std::max)(customKeyBottomY, customKeyY + keyH);
                            customKeyX += customKeyGroupW + gap;
                        }

                        ImGui::SetCursorPos(ImVec2(layoutStart.x, customKeyBottomY + gap));
                    } else {
                        ImGui::Spacing();
                    }

                    if (openRemoveCustomKeyConfirmPopup) {
                        ImGui::OpenPopup(trc("inputs.remove_custom_bind_confirm"));
                    }

                    if (s_layoutPendingCustomKeyRemovalVk != 0) {
                        MarkRebindBindingActive();
                    }

                    if (ImGui::BeginPopupModal(trc("inputs.remove_custom_bind_confirm"), NULL,
                                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                        MarkRebindBindingActive();
                        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                            s_layoutEscapeRequiresRelease = true;
                            layoutEscapeConsumedThisFrame = true;
                            s_layoutPendingCustomKeyRemovalVk = 0;
                            s_layoutPendingCustomKeyRemovalRebindCount = 0;
                            ImGui::CloseCurrentPopup();
                        }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        const bool confirmRemovalRequested = ConsumeGuiTestKeyboardLayoutConfirmRemoveCustomKeyRequest();
#else
                        const bool confirmRemovalRequested = false;
#endif

                        const std::string pendingRemovalLabel =
                            (s_layoutPendingCustomKeyRemovalVk != 0) ? getLayoutSourceButtonLabel(s_layoutPendingCustomKeyRemovalVk)
                                                                      : std::string();
                        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.20f, 1.0f), "%s", trc("label.warning"));
                        ImGui::TextUnformatted(trc("inputs.remove_custom_bind_description"));
                        if (!pendingRemovalLabel.empty()) {
                            ImGui::Text("%s", pendingRemovalLabel.c_str());
                        }
                        if (s_layoutPendingCustomKeyRemovalRebindCount > 0) {
                            const std::string warningText =
                                tr("inputs.remove_custom_bind_rebinds_warning", s_layoutPendingCustomKeyRemovalRebindCount);
                            ImGui::TextWrapped("%s", warningText.c_str());
                        }
                        ImGui::TextUnformatted(trc("label.action_cannot_be_undone"));
                        ImGui::Separator();

                        const bool confirmClicked =
                            ImGui::Button(trc("inputs.remove_custom_bind"), ImVec2(190.0f * popupUiScale, 0.0f));
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                        RecordGuiTestInteractionRect("inputs.keyboard_layout.remove_custom_key_confirm", ImGui::GetItemRectMin(),
                                                     ImGui::GetItemRectMax());
#endif
                        if (confirmClicked || confirmRemovalRequested) {
                            removeCustomLayoutKeyAndRebinds(s_layoutPendingCustomKeyRemovalVk);
                            s_layoutPendingCustomKeyRemovalVk = 0;
                            s_layoutPendingCustomKeyRemovalRebindCount = 0;
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::SameLine();
                        if (ImGui::Button(trc("label.cancel"), ImVec2(120.0f * popupUiScale, 0.0f))) {
                            s_layoutPendingCustomKeyRemovalVk = 0;
                            s_layoutPendingCustomKeyRemovalRebindCount = 0;
                            ImGui::CloseCurrentPopup();
                        }

                        ImGui::EndPopup();
                    }

                    {
                        ImGui::Spacing();
                        ImGui::SeparatorText(trc("inputs.rebinds"));
                        auto isConsumeOnlySummaryRebind = [&](const KeyRebind& r) -> bool {
                            return r.enabled && r.fromKey != 0 && r.toKey == 0;
                        };
                        auto isNoOp = [&](const KeyRebind& r) -> bool {
                            if (r.fromKey == 0) return true;
                            if (isConsumeOnlySummaryRebind(r)) return false;
                            if (r.triggerOutputDisabled) return false;
                            if (r.baseOutputDisabled) return false;
                            if (r.shiftLayerOutputDisabled) return false;
                            if (r.toKey == 0) return true;
                            if (r.toKey != r.fromKey) return false;
                            if (r.customOutputVK != 0 && r.customOutputVK != r.toKey) return false;
                            if (r.customOutputUnicode != 0) return false;
                            if (r.customOutputScanCode != 0) return false;
                            if (r.baseOutputShifted) return false;
                            if (hasShiftLayerOverride(&r, r.fromKey)) return false;
                            return !r.enabled || !overridesDefaultLayout(r);
                        };
                        auto rebindSummaryText = [&](const KeyRebind& r) -> std::string {
                            const std::string fromStr = getLayoutSourceButtonLabel(r.fromKey);
                            if (isConsumeOnlySummaryRebind(r)) return tr("inputs.rebind_row_disabled_format", fromStr);

                            const KeyCode triggerVk = resolveTriggerVkFor(&r, r.fromKey);
                            const std::string triggersStr =
                                (triggerVk == 0) ? std::string(layoutNoneLabel)
                                                 : normalizeMouseButtonLabel(scanCodeToDisplayName(resolveTriggerScanFor(&r, r.fromKey), triggerVk));
                            if (cannotTypeFor(&r, r.fromKey)) return tr("inputs.rebind_row_triggers_format", fromStr, triggersStr);

                            const std::string typesStr = typesValueForDisplay(&r, r.fromKey);
                            if (hasShiftLayerOverride(&r, r.fromKey)) {
                                return tr("inputs.rebind_row_shift_format", fromStr, typesStr, typesShiftValueForDisplay(&r, r.fromKey), triggersStr);
                            }
                            return tr("inputs.rebind_row_format", fromStr, typesStr, triggersStr);
                        };

                        int rebindToOpen = -1;
                        int rebindToRemove = -1;
                        auto renderRebindSummarySection = [&](const char* cursorStateId, const char* label) -> bool {
                            bool sectionShown = false;
                            for (int i = 0; i < (int)g_config.keyRebinds.rebinds.size(); ++i) {
                                const KeyRebind& r = g_config.keyRebinds.rebinds[i];
                                if (r.fromKey == 0) continue;
                                if (r.toKey == 0 && !isConsumeOnlySummaryRebind(r)) continue;
                                if (isNoOp(r)) continue;
                                if (NormalizeKeyRebindCursorStateId(r.cursorState) != cursorStateId) continue;

                                if (!sectionShown) {
                                    ImGui::TextDisabled("%s", label);
                                    ImGui::Indent();
                                    sectionShown = true;
                                }

                                ImGui::PushID(i);
                                if (ImGui::SmallButton("X")) { rebindToRemove = i; }
                                RecordConfigSearchSectionInteractionRect(("inputs.keyboard_layout.rebind_remove." + std::to_string(i)).c_str());
                                if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", trc("inputs.tooltip.remove_rebind")); }
                                ImGui::SameLine();

                                std::string rowText = rebindSummaryText(r);
                                if (!r.enabled) {
                                    rowText += std::string(" (") + trc("label.off") + ")";
                                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                                }
                                // The text can hold a typed "#", so it is not the label.
                                const ImVec2 rowTextPos = ImGui::GetCursorScreenPos();
                                if (ImGui::Selectable("##rebind_row")) { rebindToOpen = i; }
                                RecordConfigSearchSectionInteractionRect(("inputs.keyboard_layout.rebind_row." + std::to_string(i)).c_str());
                                if (ImGui::IsItemHovered()) {
                                    ImGui::SetTooltip("%s", r.enabled ? trc("inputs.tooltip.rebind_row") : trc("inputs.rebind_is_off"));
                                }
                                ImGui::GetWindowDrawList()->AddText(rowTextPos, ImGui::GetColorU32(ImGuiCol_Text), rowText.c_str());
                                if (!r.enabled) { ImGui::PopStyleColor(); }
                                ImGui::PopID();
                            }

                            if (sectionShown) {
                                ImGui::Unindent();
                            }

                            return sectionShown;
                        };

                        bool anyShown = false;
                        const struct {
                            const char* cursorStateId;
                            const char* label;
                            int view;
                        } summarySections[] = {
                            { kKeyRebindCursorStateAny, trc("label.default"), kKeyboardLayoutCursorStateViewAny },
                            { kKeyRebindCursorStateCursorGrabbed, trc("inputs.rebind_layout_cursor_grabbed"),
                              kKeyboardLayoutCursorStateViewCursorGrabbed },
                            { kKeyRebindCursorStateCursorFree, trc("inputs.rebind_layout_cursor_free"), kKeyboardLayoutCursorStateViewCursorFree },
                        };

                        for (const auto& section : summarySections) {
                            const bool openPending = rebindToOpen >= 0;
                            if (!renderRebindSummarySection(section.cursorStateId, section.label)) {
                                continue;
                            }

                            if (!openPending && rebindToOpen >= 0) { s_keyboardLayoutCursorStateView = section.view; }
                            anyShown = true;
                            ImGui::Spacing();
                        }

                        if (!anyShown) {
                            ImGui::TextDisabled(trc("inputs.no_active_rebinds"));
                        } else {
                            ImGui::PushTextWrapPos(0.0f);
                            ImGui::TextDisabled("%s", trc("inputs.rebind_list_note"));
                            ImGui::PopTextWrapPos();
                            const bool removeAllPressed = ImGui::Button(trc("inputs.remove_all_rebinds"));
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.remove_all_rebinds");
                            if (removeAllPressed) { ImGui::OpenPopup(trc("inputs.remove_all_rebinds_confirm")); }
                        }

                        if (rebindToOpen >= 0) {
                            const KeyCode fromVk = g_config.keyRebinds.rebinds[rebindToOpen].fromKey;
                            s_layoutAddCustomKeyPending = false;
                            openRebindContextFor(fromVk, !containsLayoutSourceKey(builtInLayoutKeys, fromVk));
                            s_layoutContextPreferredIndex = rebindToOpen;
                        } else if (rebindToRemove >= 0) {
                            endLayoutEdit();
                            eraseRebindIndex(rebindToRemove);
                        }

                        if (ImGui::BeginPopupModal(trc("inputs.remove_all_rebinds_confirm"), NULL,
                                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                            MarkRebindBindingActive();
                            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                                s_layoutEscapeRequiresRelease = true;
                                layoutEscapeConsumedThisFrame = true;
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.20f, 1.0f), "%s", trc("label.warning"));
                            ImGui::TextUnformatted(trc("inputs.remove_all_rebinds_description"));
                            ImGui::TextUnformatted(trc("label.action_cannot_be_undone"));
                            ImGui::Separator();
                            const bool removeAllConfirmed = ImGui::Button(trc("inputs.remove_all_rebinds"));
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.remove_all_rebinds_confirm");
                            if (removeAllConfirmed) {
                                endLayoutEdit();
                                g_config.keyRebinds.rebinds.clear();
                                s_rebindFromKeyToBind = -1;
                                s_rebindOutputVKToBind = -1;
                                s_rebindTextOverrideVKToBind = -1;
                                s_rebindOutputScanToBind = -1;
                                s_layoutContextPreferredIndex = -1;
                                syncUnicodeEditBuffers();
                                g_configIsDirty = true;
                                {
                                    std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                                    RebuildHotkeyMainKeys_Internal();
                                }
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::SameLine();
                            if (ImGui::Button(trc("label.cancel"), ImVec2(120.0f * popupUiScale, 0.0f))) { ImGui::CloseCurrentPopup(); }
                            RecordConfigSearchSectionInteractionRect("inputs.keyboard_layout.remove_all_rebinds_cancel");
                            ImGui::EndPopup();
                        }
                    }

                    ImGui::EndChild();
                    ImGui::PopStyleColor();

                    const bool anyRebindBindUiActiveAfter = (s_rebindFromKeyToBind != -1) || (s_rebindOutputVKToBind != -1) ||
                                                            (s_rebindTextOverrideVKToBind != -1) || (s_rebindOutputScanToBind != -1) ||
                                                            s_layoutAddCustomKeyPending ||
                                                            s_layoutCustomInputCapturePending ||
                                                            (s_layoutPendingCustomKeyRemovalVk != 0) ||
                                                            (s_layoutBindTarget != LayoutBindTarget::None) || (s_layoutUnicodeEditIndex != -1) ||
                                                            ImGui::IsPopupOpen(trc("inputs.rebind_config")) || ImGui::IsPopupOpen(trc("inputs.triggers_custom")) ||
                                                            ImGui::IsPopupOpen(trc("inputs.custom_key_input_picker")) ||
                                                            ImGui::IsPopupOpen(trc("inputs.custom_unicode")) ||
                                                            ImGui::IsPopupOpen(trc("inputs.remove_custom_bind_confirm")) ||
                                                            ImGui::IsPopupOpen(trc("inputs.remove_all_rebinds_confirm"));
                    if (!blockLayoutEscapeThisFrame && !layoutEscapeConsumedThisFrame && escapePressedThisFrame && !anyRebindBindUiActiveAfter) {
                        s_keyboardLayoutOpen = false;
                    }

                    s_layoutContextPopupWasOpenLastFrame = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
                    s_keyboardLayoutWasOpenLastFrame = s_keyboardLayoutOpen;
                    } else {
                        s_layoutContextPopupWasOpenLastFrame = false;
                        s_keyboardLayoutWasOpenLastFrame = false;
                        s_layoutAddCustomKeyPending = false;
                        s_layoutCustomInputCapturePending = false;
                        s_layoutPendingCustomKeyRemovalVk = 0;
                        s_layoutPendingCustomKeyRemovalRebindCount = 0;
                        s_layoutContextOpenedFromCustomKey = false;
                        s_lastKeyboardLayoutWindowSize = ImVec2(-1.0f, -1.0f);
                        s_lastKeyboardLayoutGuiScaleFactor = -1.0f;
                    }
                    ImGui::End();
                    ImGui::PopStyleColor();
                } else {
                    s_layoutContextPopupWasOpenLastFrame = false;
                    s_keyboardLayoutWasOpenLastFrame = false;
                    s_layoutAddCustomKeyPending = false;
                    s_layoutCustomInputCapturePending = false;
                    s_layoutPendingCustomKeyRemovalVk = 0;
                    s_layoutPendingCustomKeyRemovalRebindCount = 0;
                    s_layoutContextOpenedFromCustomKey = false;
                    s_lastKeyboardLayoutWindowSize = ImVec2(-1.0f, -1.0f);
                    s_lastKeyboardLayoutGuiScaleFactor = -1.0f;
                }

                bool is_rebind_from_binding = (s_rebindFromKeyToBind != -1);
                if (is_rebind_from_binding) { MarkRebindCaptureActive(); }
                if (is_rebind_from_binding) { ImGui::OpenPopup(trc("inputs.bind_from_key")); }

                if (ImGui::BeginPopupModal(trc("inputs.bind_from_key"), NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                    ImGui::Text(trc("inputs.bind_from_key.tooltip.prompt"));
                    ImGui::Text(trc("inputs.bind_from_key.tooltip.cancel"));
                    ImGui::Separator();

                    static uint64_t s_lastBindingInputSeqInputs1 = 0;
                    if (ImGui::IsWindowAppearing()) { s_lastBindingInputSeqInputs1 = GetLatestBindingInputSequence(); }

                    KeyCode capturedVk = 0;
                    ScanCode capturedScanCode = 0;
                    bool capturedIsMouse = false;
                    if (ConsumeBindingInputEventSince(s_lastBindingInputSeqInputs1, capturedVk, capturedScanCode, capturedIsMouse)) {
                        if (capturedVk == Key::Escape) {
                            s_rebindFromKeyToBind = -1;
                            ImGui::CloseCurrentPopup();
                        } else {
                            if (s_rebindFromKeyToBind != -1 && s_rebindFromKeyToBind < (int)g_config.keyRebinds.rebinds.size()) {
                                g_config.keyRebinds.rebinds[s_rebindFromKeyToBind].fromKey = capturedVk;
                                g_config.keyRebinds.rebinds[s_rebindFromKeyToBind].sourceCountsForHotkeys = true;
                                g_configIsDirty = true;
                                std::lock_guard<std::mutex> hotkeyLock(g_hotkeyMainKeysMutex);
                                RebuildHotkeyMainKeys_Internal();
                                (void)capturedScanCode;
                                (void)capturedIsMouse;
                            }
                            s_rebindFromKeyToBind = -1;
                            ImGui::CloseCurrentPopup();
                        }
                    }

                    ImGui::EndPopup();
                }

                bool is_vk_binding = (s_rebindOutputVKToBind != -1);
                if (is_vk_binding) { MarkRebindCaptureActive(); }
                if (is_vk_binding) { ImGui::OpenPopup(trc("inputs.bind_output_vk")); }

                if (ImGui::BeginPopupModal(trc("inputs.bind_output_vk"), NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                    ImGui::Text(trc("inputs.bind_output_vk.tooltip.prompt"));
                    ImGui::Text(trc("inputs.bind_output_vk.tooltip.cancel"));
                    ImGui::Separator();

                    static uint64_t s_lastBindingInputSeqInputs2 = 0;
                    if (ImGui::IsWindowAppearing()) { s_lastBindingInputSeqInputs2 = GetLatestBindingInputSequence(); }

                    KeyCode capturedVk = 0;
                    ScanCode capturedScanCode = 0;
                    bool capturedIsMouse = false;
                    if (ConsumeBindingInputEventSince(s_lastBindingInputSeqInputs2, capturedVk, capturedScanCode, capturedIsMouse)) {
                        if (capturedVk == Key::Escape) {
                            s_rebindOutputVKToBind = -1;
                            ImGui::CloseCurrentPopup();
                        } else {
                            if (s_rebindOutputVKToBind >= 0 && s_rebindOutputVKToBind < (int)g_config.keyRebinds.rebinds.size()) {
                                auto& rebind = g_config.keyRebinds.rebinds[s_rebindOutputVKToBind];
                                rebind.toKey = capturedVk;
                                rebind.OnOutputKeyEdited();
                                // Do not touch custom text override here.
                                g_configIsDirty = true;
                                (void)capturedScanCode;
                                (void)capturedIsMouse;
                            }
                            s_rebindOutputVKToBind = -1;
                            ImGui::CloseCurrentPopup();
                        }
                    }

                    ImGui::EndPopup();
                }

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
                if (const int requestedTextOverrideBind = ConsumeGuiTestOpenRebindTextOverrideBindRequest();
                    requestedTextOverrideBind >= 0 && requestedTextOverrideBind < (int)g_config.keyRebinds.rebinds.size()) {
                    s_rebindTextOverrideVKToBind = requestedTextOverrideBind;
                }
#endif

                bool is_text_vk_binding = (s_rebindTextOverrideVKToBind != -1);
                if (is_text_vk_binding) { MarkRebindCaptureActive(); }
                if (is_text_vk_binding) { ImGui::OpenPopup(trc("inputs.bind_text_override_vk")); }

                if (ImGui::BeginPopupModal(trc("inputs.bind_text_override_vk"), NULL,
                                           ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                    ImGui::Text(trc("inputs.bind_text_override_vk.tooltip.prompt"));
                    ImGui::Text(trc("inputs.bind_text_override_vk.tooltip.cancel"));
                    ImGui::Separator();

                    static uint64_t s_lastBindingInputSeqInputs2b = 0;
                    if (ImGui::IsWindowAppearing()) { s_lastBindingInputSeqInputs2b = GetLatestBindingInputSequence(); }

                    KeyCode capturedVk = 0;
                    ScanCode capturedScanCode = 0;
                    bool capturedIsMouse = false;
                    if (ConsumeBindingInputEventSince(s_lastBindingInputSeqInputs2b, capturedVk, capturedScanCode, capturedIsMouse)) {
                        if (capturedVk == Key::Escape) {
                            s_rebindTextOverrideVKToBind = -1;
                            ImGui::CloseCurrentPopup();
                        } else {
                            bool closePopup = true;
                            if (s_rebindTextOverrideVKToBind >= 0 &&
                                s_rebindTextOverrideVKToBind < (int)g_config.keyRebinds.rebinds.size()) {
                                auto& rebind = g_config.keyRebinds.rebinds[s_rebindTextOverrideVKToBind];
                                if (canAcceptTypesVkCaptureFor(&rebind, rebind.fromKey, capturedVk)) {
                                    rebind.useCustomOutput = true;
                                    rebind.customOutputVK = capturedVk;
                                    if (capturedVk == Key::Pause) rebind.legacyPauseScanCode = false;
                                    if (isScrollWheelVk(capturedVk)) rebind.scrollsAgainOnRelease = false;
                                    g_configIsDirty = true;
                                } else {
                                    closePopup = false;
                                }
                                (void)capturedScanCode;
                                (void)capturedIsMouse;
                            }
                            if (closePopup) {
                                s_rebindTextOverrideVKToBind = -1;
                                ImGui::CloseCurrentPopup();
                            }
                        }
                    }

                    ImGui::EndPopup();
                }

                bool is_scan_binding = (s_rebindOutputScanToBind != -1);
                if (is_scan_binding) { MarkRebindCaptureActive(); }
                if (is_scan_binding) { ImGui::OpenPopup(trc("inputs.bind_output_scan")); }

                if (ImGui::BeginPopupModal(trc("inputs.bind_output_scan"), NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                    ImGui::Text(trc("inputs.bind_output_scan.tooltip.prompt"));
                    ImGui::Text(trc("inputs.bind_output_scan.tooltip.cancel"));
                    ImGui::Separator();

                    static uint64_t s_lastBindingInputSeqInputs3 = 0;
                    if (ImGui::IsWindowAppearing()) { s_lastBindingInputSeqInputs3 = GetLatestBindingInputSequence(); }

                    KeyCode capturedVk = 0;
                    ScanCode capturedScanCode = 0;
                    bool capturedIsMouse = false;
                    long long capturedLParam = 0;
                    if (ConsumeBindingInputEventSince(s_lastBindingInputSeqInputs3, capturedVk, capturedScanCode, capturedIsMouse,
                                                      &capturedLParam)) {
                        if (capturedVk == Key::Escape) {
                            s_rebindOutputScanToBind = -1;
                            ImGui::CloseCurrentPopup();
                        } else {
                            if (s_rebindOutputScanToBind >= 0 && s_rebindOutputScanToBind < (int)g_config.keyRebinds.rebinds.size()) {
                                auto& rebind = g_config.keyRebinds.rebinds[s_rebindOutputScanToBind];
                                rebind.OnOutputKeyEdited();

                                if (capturedVk == Key::MouseLeft || capturedVk == Key::MouseRight || capturedVk == Key::MouseMiddle ||
                                    capturedVk == Key::MouseX1 || capturedVk == Key::MouseX2) {
                                    rebind.toKey = capturedVk;
                                    rebind.customOutputScanCode = 0;
                                } else {
                                    ScanCode scanCode = capturedScanCode;
                                    if ((scanCode & 0xFF00) == 0) { scanCode = platform::KeyToScanCode(capturedVk); }

                                    rebind.customOutputScanCode = scanCode;
                                    rebind.useCustomOutput = true;

                                    Log("[Rebind][GameKeybind] capturedVk=" + std::to_string(capturedVk) +
                                        " capturedLParam=" + std::to_string(capturedLParam) +
                                        " storedScan=" + std::to_string(scanCode) + " ext=" + std::string((scanCode & 0xFF00) ? "1" : "0"));
                                }

                                g_configIsDirty = true;
                                (void)capturedIsMouse;
                            }
                            s_rebindOutputScanToBind = -1;
                            ImGui::CloseCurrentPopup();
                        }
                    }

                    ImGui::EndPopup();
                }

                ImGui::Spacing();
                ImGui::TextDisabled(trc("inputs.tooltip.configure_key_rebinds"));
            }

                }

                ImGui::EndTabItem();
            }
        }

        ImGui::EndTabBar();
    }

    ImGui::EndTabItem();
}


