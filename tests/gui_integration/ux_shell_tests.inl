// Needs the settings helpers from rebind_tests.inl and ui_and_log_tests.inl.

void ClickSettingsRect(DummyWindow& window, const char* id) {
    for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }
    const GuiTestInteractionRect rect = ExpectGuiInteractionRect(id, id);
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDoubleClickTime = 0.0f; // a double click would select a word of a text field
    io.AddMousePosEvent(std::floor((rect.minX + rect.maxX) * 0.5f), std::floor((rect.minY + rect.maxY) * 0.5f));
    RenderInteractiveSettingsFrame(window);
    for (const bool down : { true, false }) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        RenderInteractiveSettingsFrame(window);
    }
    for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }
}

void TypeIntoSettingsRect(DummyWindow& window, const char* id, const std::string& text) {
    ClickSettingsRect(window, id);
    ImGuiIO& io = ImGui::GetIO();
    const auto press = [&](ImGuiKey key) {
        for (const bool down : { true, false }) {
            io.AddKeyEvent(key, down);
            RenderInteractiveSettingsFrame(window);
        }
    };
    press(ImGuiKey_End);
    for (int count = 0; count < 20; ++count) { press(ImGuiKey_Backspace); }
    io.AddInputCharactersUTF8(text.c_str());
    // Typed characters are handled one by one.
    for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }
}

void RunUxSearchFindsLabelsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_ux_search_finds_labels", true);
    const auto search = [&](const char* query) {
        RequestGuiTestSetConfigSearchQuery(query);
        for (int frame = 0; frame < 4; ++frame) { RenderInteractiveSettingsFrame(window); }
    };

    search("thin");
    ExpectGuiInteractionRectPresence("config.search_open_advanced", false, "Expected Basic to find its own mode names.");
    search("nothing has this text");
    ExpectGuiInteractionRectPresence("config.search_open_advanced", false, "Expected no button when Advanced has no match either.");
    search("video cache");
    ClickSettingsRect(window, "config.search_open_advanced");
    Expect(!g_config.basicModeEnabled, "Expected the button to switch to Advanced.");
    ExpectGuiInteractionRectPresence("config.section.settings.performance", true, "Expected the search to stay after the switch.");

    const std::pair<const char*, const char*> searches[] = {
        { "toast", "config.section.settings.startup_indicator" },
        { "discord", "config.section.settings.capture_streaming" },
        { "tokyo", "config.section.appearance.color_scheme" },
        { "swap keys", "config.section.inputs.keyboard.key_rebinding" },
        { "mouse trail", "config.section.inputs.mouse.cursor_trail" },
    };
    for (const auto& [query, section] : searches) {
        search(query);
        ExpectGuiInteractionRectPresence(section, true, std::string("Expected '") + query + "' to show " + section + ".");
    }
    search("");
}

void RunUxWindowPlacementTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_ux_window_placement", false);
    ResetSettingsWindowPlacementForTest();
    g_guiNeedsRecenter.store(true);
    for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }

    ImGuiWindow* settings = nullptr;
    for (ImGuiWindow* candidate : ImGui::GetCurrentContext()->Windows) {
        if (std::string_view(candidate->Name).starts_with("Toolscreen v") && candidate->ParentWindow == nullptr) { settings = candidate; }
    }
    Expect(settings != nullptr, "Expected to find the settings window.");
    const ImVec2 firstPos = settings->Pos;
    const ImVec2 firstSize = settings->Size;
    const auto reopen = [&]() {
        g_guiNeedsRecenter.store(true);
        for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }
    };
    const auto isAt = [&](const ImVec2& pos, const ImVec2& size) {
        return std::fabs(settings->Pos.x - pos.x) <= 1.0f && std::fabs(settings->Pos.y - pos.y) <= 1.0f &&
               std::fabs(settings->Size.x - size.x) <= 1.0f && std::fabs(settings->Size.y - size.y) <= 1.0f;
    };
    reopen();
    Expect(isAt(firstPos, firstSize), "Expected an untouched window to open at the same place.");

    // Shrinks the window with its bottom right corner.
    ImGuiIO& io = ImGui::GetIO();
    const float x = settings->Pos.x + settings->Size.x - 3.0f, y = settings->Pos.y + settings->Size.y - 3.0f;
    io.AddMousePosEvent(x, y);
    RenderInteractiveSettingsFrame(window);
    RenderInteractiveSettingsFrame(window);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    RenderInteractiveSettingsFrame(window);
    io.AddMousePosEvent(x - 40.0f, y - 30.0f);
    RenderInteractiveSettingsFrame(window);
    RenderInteractiveSettingsFrame(window);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    RenderInteractiveSettingsFrame(window);
    const ImVec2 userPos = settings->Pos;
    const ImVec2 userSize = settings->Size;
    Expect(userSize.x < firstSize.x - 20.0f && userSize.y < firstSize.y - 15.0f, "Expected the drag to shrink the window.");
    reopen();
    Expect(isAt(userPos, userSize), "Expected the window to come back at the size and position from the user.");

    ResetSettingsWindowPlacementForTest();
    reopen();
    Expect(isAt(firstPos, firstSize), "Expected the default placement after the reset.");
}

void RunUxThemeCustomTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_ux_theme_custom", false);
    const std::string tab = tr("tabs.appearance");
    AppearanceConfig& appearance = g_config.appearance;
    appearance.theme = "Custom";
    appearance.customColors.clear();
    appearance.customColors["Text"] = { 0.25f, 0.5f, 0.75f, 1.0f };
    RenderOpenSettingsTab(window, tab, "");
    ApplyAppearanceConfig();

    DragSettingsControl(window, tab, "", "appearance.theme.Nord");
    Expect(appearance.theme == "Nord" && appearance.customColors.size() == 1, "Expected a preset to keep the custom colors.");
    DragSettingsControl(window, tab, "", "appearance.theme.Custom");
    Expect(appearance.theme == "Custom" && std::fabs(ImGui::GetStyle().Colors[ImGuiCol_Text].x - 0.25f) < 0.01f,
           "Expected Custom to bring the custom colors back.");

    DragSettingsControl(window, tab, "", "appearance.reset");
    Expect(appearance.theme == "Custom" && appearance.customColors.size() == 1, "Expected the reset to ask first.");
    for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, ""); }
    ClickSettingsRect(window, "appearance.reset_confirm");
    Expect(appearance.theme == "Dark" && appearance.customColors.empty(), "Expected the confirmation to reset the theme.");
}

void RunUxSaveFailedWarningTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_ux_save_failed_warning", false);
    const auto save = []() {
        g_configIsDirty = true;
        SaveConfigImmediate();
    };
    save();
    Expect(!g_configSaveFailed.load(), "Expected the first save to work.");

    const HANDLE locked = LockFileForTests(std::filesystem::path(g_toolscreenPath) / "config.toml");
    save();
    CloseHandle(locked);
    Expect(g_configSaveFailed.load(), "Expected a locked config.toml to be reported.");
    g_configIsDirty = false; // keeps the frame from saving again
    RenderInteractiveSettingsFrame(window);
    ExpectGuiInteractionRectPresence("config.save_failed", true, "Expected a warning while the last save failed.");

    save();
    RenderInteractiveSettingsFrame(window);
    ExpectGuiInteractionRectPresence("config.save_failed", false, "Expected the next save to remove the warning.");
}

void RunUxConfigErrorRedactionTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::string text = RedactBrowserOverlayLines(
        "fpsLimit = 77\r\n"
        "[[browserOverlay]]\r\n"
        "url = 'https://example.com/?a=hidden1'\r\n"
        "customCss = \"\"\"\n"
        "hidden2 = 1\n"
        "\\\"\"\" hidden3\n"
        "\"\"\"\n"
        "name = 'kept1'\n"
        "\"URL\" = \"https://hidden4\n"
        "hidden5=1\n"
        "opacity = 0.5\n"
        "other = { url = \"hidden6\", x = 1 }\n"
        "apiBaseUrl = 'kept2'\n"
        "customCss = '''hidden7");
    Expect(text.find("hidden") == std::string::npos, "Expected no browser overlay url or css in the copied text:\n" + text);
    for (const char* kept : { "fpsLimit = 77\r\n", "[[browserOverlay]]\r\n", "name = 'kept1'\n", "opacity = 0.5\n", "apiBaseUrl = 'kept2'\n",
                              "url = \"<redacted>\"\r\n" }) {
        Expect(text.find(kept) != std::string::npos, std::string("Expected the copied text to keep: ") + kept + "\n" + text);
    }
    const std::string plain = "a = 1\n\n# note\nb = 2";
    Expect(RedactBrowserOverlayLines(plain) == plain, "Expected other text to stay the same.");
}

void RunUxProfileNameTakenTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    ResetProfileTestState("profile_ux_name_taken");
    Expect(CreateNewProfile("Other"), "Expected to create the second profile.");
    Expect(IsProfileNameTaken("oTHER") && !IsProfileNameTaken("oTHER", "Other") && !IsProfileNameTaken("Third"),
           "Expected profile names to compare like file names.");
    Expect(!SwitchProfile("Missing"), "Expected a profile without a file to be reported.");

    ClickSettingsRect(window, "profiles.header_button");
    TypeIntoSettingsRect(window, "profiles.new_name", "OTHER");
    ExpectGuiInteractionRectPresence("profiles.new_name_taken", true, "Expected a message for a name that is taken.");
    ClickSettingsRect(window, "profiles.new_button");
    Expect(g_profilesConfig.profiles.size() == 2, "Expected a taken name not to create a profile.");
    TypeIntoSettingsRect(window, "profiles.new_name", "");

    const std::string active = g_profilesConfig.activeProfile;
    const auto activeModes = [&]() {
        for (const ProfileMetadata& profile : g_profilesConfig.profiles) {
            if (profile.name == active) { return profile.sections.modes; }
        }
        return false;
    };
    const bool before = activeModes();
    ExpectGuiInteractionRectPresence("profiles.unsaved_changes", false, "Expected no unsaved changes at first.");
    ClickSettingsRect(window, "profiles.section.modes");
    ExpectGuiInteractionRectPresence("profiles.unsaved_changes", true, "Expected a message about the unsaved change.");

    ClickSettingsRect(window, "profiles.item.Other");
    Expect(g_profilesConfig.activeProfile == active, "Expected switching to ask about the unsaved change.");
    ClickSettingsRect(window, "profiles.unsaved_keep_editing");
    ExpectGuiInteractionRectPresence("profiles.unsaved_changes", true, "Expected Keep editing to keep the change.");

    const auto clickOutside = [&]() {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(1.0f, static_cast<float>(io.DisplaySize.y) - 2.0f); // the corner
        RenderInteractiveSettingsFrame(window);
        for (const bool down : { true, false }) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            RenderInteractiveSettingsFrame(window);
        }
        for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }
    };
    clickOutside();
    ExpectGuiInteractionRectPresence("profiles.unsaved_apply", true, "Expected closing to ask about the unsaved change.");
    Expect(activeModes() == before, "Expected nothing to be saved yet.");

    ClickSettingsRect(window, "profiles.item.Other");
    ClickSettingsRect(window, "profiles.unsaved_apply");
    Expect(activeModes() != before, "Expected Apply to save the change.");
    Expect(g_profilesConfig.activeProfile == "Other", "Expected the switch to go on after Apply.");
    ExpectGuiInteractionRectPresence("profiles.error", false, "Expected no error.");

    // Another game instance can change the profile list while the popup is closed.
    clickOutside();
    ExpectGuiInteractionRectPresence("profiles.apply", false, "Expected the popup to close without unsaved changes.");
    for (ProfileMetadata& profile : g_profilesConfig.profiles) { profile.color[0] = 0.125f; }
    ClickSettingsRect(window, "profiles.header_button");
    ExpectGuiInteractionRectPresence("profiles.apply", true, "Expected the popup to open again.");
    ExpectGuiInteractionRectPresence("profiles.unsaved_changes", false, "Expected no unsaved changes without an edit.");
}
