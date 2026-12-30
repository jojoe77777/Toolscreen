void RunUxModesPixelSizeTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("ux_modes_pixel_size", false);
    ModeConfig& thin = const_cast<ModeConfig&>(FindModeOrThrow("Thin"));
    thin.useRelativeSize = false;
    thin.relativeWidth = thin.relativeHeight = -1.0f;
    thin.widthExpr.clear();
    thin.heightExpr.clear();
    thin.width = 400;
    thin.height = 16384;

    const std::string tab = tr("tabs.modes");
    DragSettingsControl(window, tab, "", "modes.thin_width");
    Expect(thin.width == 401, "Expected the plus button to apply at once, got " + std::to_string(thin.width));

    // The value field is left of the plus button.
    const GuiTestInteractionRect plus = ExpectGuiInteractionRect("modes.thin_width", "Thin width");
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(plus.minX - 20.0f, (plus.minY + plus.maxY) * 0.5f);
    RenderOpenSettingsTab(window, tab, "");
    for (const bool down : { true, false }) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        RenderOpenSettingsTab(window, tab, "");
    }
    io.AddInputCharactersUTF8("450");
    for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, ""); }
    Expect(thin.width == 401, "Expected typing not to change the width yet, got " + std::to_string(thin.width));
    PressSettingsKey(window, tab, "", ImGuiKey_Enter);
    Expect(thin.width == 450, "Expected Enter to apply the typed width, got " + std::to_string(thin.width));

    thin.width = 400;
    thin.height = 16384;
    DragSettingsControl(window, tab, "", "modes.thin_manual_pixel_size");
    Expect(thin.useRelativeSize, "Expected the size to become a percentage.");
    DragSettingsControl(window, tab, "", "modes.thin_manual_pixel_size");
    Expect(!thin.useRelativeSize && thin.width == 400 && thin.height == 16384,
           "Expected the old pixel size back, got " + std::to_string(thin.width) + "x" + std::to_string(thin.height));

    // From before the window got its current size
    thin.widthExpr = "screenWidth / 2";
    thin.heightExpr = "screenHeight";
    thin.width = 5000;
    thin.height = 4000;
    const int windowWidth = GetCachedWindowWidth();
    const int windowHeight = GetCachedWindowHeight();
    DragSettingsControl(window, tab, "", "modes.thin_manual_pixel_size");
    Expect(std::abs(thin.relativeWidth - 0.5f) < 0.01f && thin.relativeHeight == 1.0f, "Expected the percentages of the current window.");
    thin.width = 5000;
    thin.height = 4000;
    DragSettingsControl(window, tab, "", "modes.thin_manual_pixel_size");
    Expect(thin.width == windowWidth / 2 && thin.height == windowHeight,
           "Expected the pixel size in the current window, got " + std::to_string(thin.width) + "x" + std::to_string(thin.height));
}

void RunUxModesEyeZoomCustomPositionTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("ux_modes_eyezoom_custom_position", false);
    EyeZoomConfig& zoom = g_config.eyezoom;
    const auto toggle = [&] { DragSettingsControl(window, tr("tabs.modes"), "", "modes.eyezoom_custom_position"); };
    const auto expectPlacement = [&](int x, int y, int width, int height, const std::string& message) {
        Expect(zoom.positionX == x && zoom.positionY == y && zoom.zoomAreaWidth == width && zoom.zoomAreaHeight == height,
               message + " Got " + std::to_string(zoom.positionX) + "," + std::to_string(zoom.positionY) + " " +
                   std::to_string(zoom.zoomAreaWidth) + "x" + std::to_string(zoom.zoomAreaHeight));
    };

    // What a new profile gets before the game has a window
    int monitorW = 0, monitorH = 0;
    GetScreenSizeWithoutWindow(monitorW, monitorH);
    zoom.useCustomSizePosition = false;
    SetAutomaticEyeZoomPlacement(zoom, 384, monitorW, monitorH);
    const EyeZoomConfig written = zoom;
    toggle();
    const int left = (GetCachedWindowWidth() - FindModeOrThrow("EyeZoom").width) / 2;
    const int height = GetCachedWindowHeight();
    Expect(zoom.useCustomSizePosition, "Expected the click to turn the custom position on.");
    expectPlacement(left / 10, height / 8, left - 2 * (left / 10), height - 2 * (height / 8),
                    "Expected the custom position to start from the automatic one in this window.");

    // From before 1.1
    zoom = written;
    zoom.positionX = zoom.positionY = 0;
    toggle();
    expectPlacement(left / 10, height / 8, left - 2 * (left / 10), height - 2 * (height / 8),
                    "Expected an old profile without a position to start from the automatic one too.");

    zoom.zoomAreaWidth -= 3;
    const EyeZoomConfig typed = zoom;
    toggle();
    toggle();
    expectPlacement(typed.positionX, typed.positionY, typed.zoomAreaWidth, typed.zoomAreaHeight,
                    "Expected a size that was typed in to stay, even close to the automatic one.");

    zoom.positionX = 11;
    zoom.positionY = 22;
    zoom.zoomAreaWidth = 333;
    zoom.zoomAreaHeight = 444;
    toggle();
    toggle();
    Expect(zoom.useCustomSizePosition, "Expected two clicks to leave the custom position on.");
    expectPlacement(11, 22, 333, 444, "Expected a position that was set by hand to stay.");

    zoom = GetDefaultEyeZoomConfig();
    expectPlacement(left / 10, height / 8, left - 2 * (left / 10), height - 2 * (height / 8),
                    "Expected the reset to use the automatic position too.");
}

void RunUxModesDuplicateTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("ux_modes_duplicate", false);

    const size_t modeCount = g_config.modes.size();
    for (size_t added = 1; added <= 2; ++added) {
        DragSettingsControl(window, tr("tabs.modes"), "", "modes.duplicate.Thin");
        Expect(g_config.modes.size() == modeCount + added, "Expected Duplicate to add one mode.");
        const std::string copyId = g_config.modes.back().id;
        Expect(!IsHardcodedMode(copyId) && !HasDuplicateModeName(copyId, g_config.modes.size() - 1),
               "Expected the copy to have its own name, got " + copyId);
        Expect(g_config.modes.back().sources.size() == FindModeOrThrow("Thin").sources.size(), "Expected the copy to show the same overlays.");
    }

    ModeConfig& fullscreen = const_cast<ModeConfig&>(FindModeOrThrow("Fullscreen"));
    fullscreen.useRelativeSize = true;
    fullscreen.relativeWidth = fullscreen.relativeHeight = 1.0f;
    fullscreen.width = 320; // From before the window got its current size
    fullscreen.height = 240;
    DragSettingsControl(window, tr("tabs.modes"), "", "modes.duplicate.Fullscreen");
    const ModeConfig& fullscreenCopy = g_config.modes.back();
    Expect(g_config.modes.size() == modeCount + 3 && !fullscreenCopy.stretch.enabled && fullscreenCopy.width == GetCachedWindowWidth() &&
               fullscreenCopy.height == GetCachedWindowHeight(),
           "Expected a copy of a full-size Fullscreen to follow the window without a fixed stretch size.");

    HotkeyConfig hotkey;
    hotkey.keys = { 'H' };
    hotkey.mainMode = "Fullscreen";
    hotkey.secondaryMode = "Thin";
    hotkey.debounce = 250;
    hotkey.altSecondaryModes.push_back({ { 'X' }, "Wide" });
    g_config.hotkeys = { hotkey };
    ResetAllHotkeySecondaryModes();
    SensitivityHotkeyConfig sensitivityHotkey;
    sensitivityHotkey.keys = { 'F' };
    sensitivityHotkey.sensitivity = 0.6f;
    g_config.sensitivityHotkeys = { sensitivityHotkey };

    const std::string tab = tr("tabs.hotkeys");
    DragSettingsControl(window, tab, "", "hotkeys.duplicate");
    Expect(g_config.hotkeys.size() == 2, "Expected Duplicate to add one hotkey.");
    const HotkeyConfig& copy = g_config.hotkeys.back();
    Expect(copy.keys.empty() && copy.altSecondaryModes.size() == 1 && copy.altSecondaryModes.front().keys.empty(),
           "Expected the copied hotkey to have no keys.");
    Expect(copy.secondaryMode == "Thin" && copy.altSecondaryModes.front().mode == "Wide" && copy.debounce == 250 &&
               GetHotkeySecondaryMode(1) == "Thin",
           "Expected the copied hotkey to keep its modes and options.");
    Expect(g_config.hotkeys.front().keys == std::vector<DWORD>{ 'H' }, "Expected the first hotkey to keep its key.");

    DragSettingsControl(window, tab, "", "hotkeys.sens_duplicate");
    Expect(g_config.sensitivityHotkeys.size() == 2 && g_config.sensitivityHotkeys.back().keys.empty() &&
               g_config.sensitivityHotkeys.back().sensitivity == 0.6f,
           "Expected the copied sensitivity hotkey to keep its value but no key.");
}

void RunUxHotkeysBindAndDeleteTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("ux_hotkeys_bind_and_delete", false);
    const std::string tab = tr("tabs.hotkeys");
    const std::vector<DWORD> defaultKeys = ConfigDefaults::GetDefaultGuiHotkey();

    HotkeyConfig hotkey;
    hotkey.keys = defaultKeys;
    hotkey.mainMode = "Fullscreen";
    hotkey.secondaryMode = "Thin";
    hotkey.altSecondaryModes.push_back({ { 'X' }, "Wide" });
    g_config.hotkeys = { hotkey };
    g_config.guiHotkey = { 'G' };

    DragSettingsControl(window, tab, "", "hotkeys.gui_bind");
    DragSettingsControl(window, tab, "", "hotkeys.bind_clear");
    Expect(g_config.guiHotkey == std::vector<DWORD>{ 'G' } && IsHotkeyBindingActive(),
           "Expected Clear not to give the GUI a key that another hotkey uses.");
    g_config.hotkeys.front().keys = { 'H' };
    DragSettingsControl(window, tab, "", "hotkeys.bind_clear");
    Expect(g_config.guiHotkey == defaultKeys, "Expected Clear to bring the default GUI hotkey back.");

    Expect(FindHotkeyConflict({ 'H' }, "").find("Thin") != std::string::npos, "Expected the conflict to name the target mode.");
    Expect(FindHotkeyConflict({ 'X' }, "").find("Wide") != std::string::npos, "Expected the conflict to name the alternative mode.");
    Expect(FindHotkeyConflict({ 'H' }, "Mode Hotkey #1").empty(), "Expected a hotkey not to conflict with itself.");

    DragSettingsControl(window, tab, "", "hotkeys.alt_delete");
    Expect(g_config.hotkeys.front().altSecondaryModes.size() == 1, "Expected deleting an alternative mode to ask first.");
    DragSettingsControl(window, tab, "", "hotkeys.alt_delete_confirm");
    Expect(g_config.hotkeys.front().altSecondaryModes.empty(), "Expected the alternative mode to be deleted.");
}

void RunUxHotkeysOldGameVersionTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("ux_hotkeys_old_game_version", false);
    const GameVersion previousVersion = g_gameVersion;
    ScopeExit restoreVersion([&] { g_gameVersion = previousVersion; });
    g_gameVersion = GameVersion(1, 12, 2);

    HotkeyConfig hotkey;
    hotkey.keys = { 'H' };
    hotkey.mainMode = "Fullscreen";
    hotkey.secondaryMode = "Thin";
    g_config.hotkeys = { hotkey };
    g_config.guiHotkey = { 'G' };

    const std::string tab = tr("tabs.hotkeys");
    DragSettingsControl(window, tab, "", "hotkeys.block_key_from_game");
    Expect(!g_config.hotkeys.front().blockKeyFromGame, "Expected mode hotkeys to be disabled before 1.13.");
    DragSettingsControl(window, tab, "", "hotkeys.gui_bind");
    Expect(IsHotkeyBindingActive(), "Expected the GUI hotkey to stay editable before 1.13.");
    DragSettingsControl(window, tab, "", "hotkeys.bind_clear");
    Expect(g_config.guiHotkey == ConfigDefaults::GetDefaultGuiHotkey(), "Expected Clear to bring the default GUI hotkey back.");
}

void RunUxBasicUseGlobalSensitivityTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("ux_basic_use_global_sensitivity", true);
    g_config.basicModeEnabled = true;
    ModeConfig& mode = const_cast<ModeConfig&>(FindModeOrThrow("EyeZoom"));
    mode.sensitivityOverrideEnabled = true;
    mode.separateXYSensitivity = false;
    mode.modeSensitivity = 0.5f;

    ClickGeneralTabRect(window, "general.eyezoom_use_global", "Use Global");
    Expect(!mode.sensitivityOverrideEnabled, "Expected Use Global to turn the mode sensitivity off.");
    ExpectFloatNear(mode.modeSensitivity, 0.5f, "Expected Use Global to keep the value.");
}
