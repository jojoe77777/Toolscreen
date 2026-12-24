// Needs the fake mouse from vulkan_tests.inl and the settings helpers from ui_and_log_tests.inl.

void RunUxBrowserOverlayEditorTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    RegisterWindowClass();
    constexpr int kScreenW = 1000, kScreenH = 700;
    const HWND hwnd = CreateWindowExW(0, kWindowClassName, L"Toolscreen Browser Editor Test", WS_POPUP, 0, 0, kScreenW, kScreenH, nullptr,
                                      nullptr, GetModuleHandleW(nullptr), nullptr);
    Expect(hwnd != nullptr, "Failed to create the editor test window.");
    g_minecraftHwnd.store(hwnd, std::memory_order_release);
    HeadlessImGuiContext context;

    const MH_STATUS initialized = MH_Initialize();
    void* const targets[] = { reinterpret_cast<void*>(&GetCursorPos), reinterpret_cast<void*>(&GetAsyncKeyState) };
    ScopeExit cleanup([&] {
        for (void* target : targets) { MH_RemoveHook(target); }
        if (initialized == MH_OK) { MH_Uninitialize(); }
        g_browserOverlayDragMode = false;
        g_browserOverlayCropMode = false;
        g_selectedBrowserOverlayName.clear();
        SetRenderBackendForTests(RenderBackend::Unknown);
        CleanupBrowserOverlayCache();
        g_minecraftHwnd.store(nullptr, std::memory_order_release);
        DestroyWindow(hwnd);
    });
    void* original = nullptr;
    Expect(MH_CreateHook(targets[0], reinterpret_cast<void*>(&FakeGetCursorPos), &original) == MH_OK &&
               MH_CreateHook(targets[1], reinterpret_cast<void*>(&FakeGetAsyncKeyState), &original) == MH_OK &&
               MH_EnableHook(targets[0]) == MH_OK && MH_EnableHook(targets[1]) == MH_OK,
           "Failed to replace the mouse.");

    ResetGlobalTestState(PrepareCaseDirectory("vulkan_browser_overlay_editor"));
    SetRenderBackendForTests(RenderBackend::Vulkan);

    BrowserOverlayConfig overlay;
    overlay.name = "Page";
    overlay.relativeTo = "topLeftScreen";
    overlay.x = 300;
    overlay.y = 100;
    ModeConfig mode;
    mode.id = "Editor";
    mode.width = 400;
    mode.height = 300;
    mode.sources = { { ModeSourceType::BrowserOverlay, overlay.name } };
    g_config.defaultMode = mode.id;
    g_config.modes = { mode };
    g_config.browserOverlays = { overlay };
    PublishConfigSnapshot();
    g_configLoaded = true;
    {
        std::lock_guard<std::mutex> lock(g_geometryMutex);
        g_lastFrameGeometry = { 400, 300, 300, 200, 400, 300 };
    }
    BrowserOverlayPixelFrame frame;
    Expect(StageBrowserOverlayTestFrame(overlay, MakeSolidRgbaPixels(200, 100, 255, 64, 32), 200, 100) &&
               AcquireBrowserOverlayPixelFrame(overlay, frame),
           "Failed to stage a browser overlay frame.");

    auto editorFrame = [&](int x, int y, bool leftButton) {
        g_fakeCursor = { x, y };
        ClientToScreen(hwnd, &g_fakeCursor);
        g_fakeLeftButton = leftButton;
        context.NewFrame();
        ProcessNativeEditorInteractions(&g_config.modes.front(), 400, 300);
        ImGui::Render();
        PublishConfigSnapshot();
    };
    auto drag = [&](int x, int y, int dx, int dy) {
        editorFrame(x, y, false);
        editorFrame(x, y, true);
        editorFrame(x + dx, y + dy, true);
        editorFrame(x + dx, y + dy, true);
        editorFrame(x + dx, y + dy, false);
        editorFrame(x + dx, y + dy, false);
    };
    const BrowserOverlayConfig& page = g_config.browserOverlays.front();

    g_browserOverlayDragMode = true;
    drag(400, 150, 0, 0);
    Expect(g_selectedBrowserOverlayName == overlay.name, "Expected a click to select the browser overlay.");
    drag(500, 200, 0, 0);
    Expect(page.scale == 1.0f && page.x == 300 && page.y == 100, "A click on a corner should change nothing.");
    drag(300, 100, -200, -100);
    Expect(std::abs(page.scale - 2.0f) < 0.02f, "Expected the corner to resize the overlay, got scale " + std::to_string(page.scale));
    Expect(std::abs(page.x - 100) <= 3 && std::abs(page.y) <= 3, "Expected the opposite corner to stay in place.");
    Expect(page.browserWidth == overlay.browserWidth && page.browserHeight == overlay.browserHeight,
           "Resizing should not change the size of the page.");

    g_browserOverlayCropMode = true;
    drag(500, 200, -20, -40);
    Expect(std::abs(page.crop_right - 10) <= 1 && std::abs(page.crop_bottom - 20) <= 1 && page.crop_left == 0 && page.crop_top == 0,
           "Expected the corner to crop the page.");
    g_browserOverlayCropMode = false;

    const int x = page.x;
    drag(300, 80, 15, 0);
    Expect(page.x == x + 15 && g_selectedBrowserOverlayName == overlay.name, "Expected a drag to move the overlay and keep it selected.");
    drag(900, 600, 0, 0);
    Expect(g_selectedBrowserOverlayName.empty(), "Expected a click next to the overlay to deselect it.");

    // Offsets from the bottom right corner count inwards on Vulkan. The overlay covers 450,350 to 650,450 here.
    overlay.relativeTo = "bottomRightViewport";
    overlay.x = overlay.y = 50;
    g_config.browserOverlays = { overlay };
    PublishConfigSnapshot();
    drag(550, 400, 0, 0);
    drag(650, 450, 100, 50);
    const BrowserOverlayConfig& anchored = g_config.browserOverlays.front();
    Expect(std::abs(anchored.scale - 1.5f) < 0.02f && std::abs(anchored.x + 50) <= 3 && std::abs(anchored.y) <= 3,
           "Expected the opposite corner to stay in place with a bottom right anchor too.");
}

void RunUxWindowBrowserTabsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_window_browser_tabs", false);
    ModeConfig& mode = g_config.modes.front();
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = mode.id;
        PublishCurrentModeIdBuffer(g_currentModeId);
    }
    const std::string overlays = tr("label.overlays");

    WindowOverlayConfig windowOverlay;
    windowOverlay.name = "Window";
    windowOverlay.windowTitle = "No Such Window";
    windowOverlay.crop_left = 7;
    g_config.windowOverlays = { windowOverlay };
    AddModeSource(mode, ModeSourceType::WindowOverlay, windowOverlay.name);
    DragSettingsControl(window, overlays, tr("tabs.window_overlays"), "window_overlay.duplicate");
    Expect(g_config.windowOverlays.size() == 2 && g_config.windowOverlays[1].windowTitle == windowOverlay.windowTitle &&
               g_config.windowOverlays[1].crop_left == 7,
           "Expected a copy of the window overlay.");
    Expect(g_config.windowOverlays[1].name != windowOverlay.name &&
               ModeHasSource(mode, ModeSourceType::WindowOverlay, g_config.windowOverlays[1].name),
           "Expected the copy to have its own name and to be in the current mode.");

    // The name field of the last overlay records its place last.
    DragSettingsControl(window, overlays, tr("tabs.window_overlays"), "window_overlay.name");
    ImGui::GetIO().AddInputCharactersUTF8("abc");
    for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, overlays, tr("tabs.window_overlays")); }
    const std::string& name = g_config.windowOverlays[1].name;
    Expect(name.find("abc") == std::string::npos, "Expected typing not to rename the overlay yet.");
    PressSettingsKey(window, overlays, tr("tabs.window_overlays"), ImGuiKey_Enter);
    Expect(name.find("abc") != std::string::npos && ModeHasSource(mode, ModeSourceType::WindowOverlay, name),
           "Expected Enter to rename the overlay in its mode too, got " + name);

    ReconcileWindowOverlays(g_config);
    WindowOverlayStatus status = WindowOverlayStatus::Unknown;
    const bool known = TryGetWindowOverlayStatus(g_config.windowOverlays[0], status);
    CleanupWindowOverlayCache();
    Expect(known && status == WindowOverlayStatus::Searching, "Expected a missing window to be reported as being searched for.");

    BrowserOverlayConfig browserOverlay;
    browserOverlay.name = "Page";
    browserOverlay.url = "https://example.com/a";
    g_config.browserOverlays = { browserOverlay };
    AddModeSource(mode, ModeSourceType::BrowserOverlay, browserOverlay.name);
    DragSettingsControl(window, overlays, tr("tabs.browser_overlays"), "browser_overlay.duplicate");
    Expect(g_config.browserOverlays.size() == 2 && g_config.browserOverlays[1].url == browserOverlay.url &&
               ModeHasSource(mode, ModeSourceType::BrowserOverlay, g_config.browserOverlays[1].name),
           "Expected a copy of the browser overlay in the current mode.");
}

void RunUxNinjabrainModesAndReasonsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_ninjabrain_modes_and_reasons", false);
    NinjabrainOverlayConfig& nb = g_config.ninjabrainOverlay;
    nb.enabled = true;
    nb.allowedModes.clear();
    nb.apiBaseUrl = "http://127.0.0.1:60001";
    PublishConfigSnapshot();
    Expect(g_config.modes.size() >= 2, "Expected the default config to have several modes.");
    const std::string first = g_config.modes[0].id, second = g_config.modes[1].id;

    const std::string tab = tr("label.overlays"), subTab = tr("ninjabrain.title");
    DragSettingsControl(window, tab, subTab, "ninjabrain.all_modes");
    Expect(nb.allowedModes.size() == g_config.modes.size(), "Expected unticking All to list every mode.");
    DragSettingsControl(window, tab, subTab, "ninjabrain.all_modes");
    Expect(nb.allowedModes.empty(), "Expected ticking All to allow every mode.");
    DragSettingsControl(window, tab, subTab, "ninjabrain.allowed_mode." + second);
    Expect(nb.allowedModes.size() == g_config.modes.size() - 1 &&
               std::find(nb.allowedModes.begin(), nb.allowedModes.end(), second) == nb.allowedModes.end(),
           "Expected unticking a mode while All is on to leave out only that mode.");

    const bool wasVisible = g_ninjabrainOverlayVisible.exchange(true);
    ScopeExit cleanup([&] {
        g_ninjabrainOverlayVisible.store(wasVisible);
        PublishNinjabrainData({});
    });
    nb.onlyOnObs = nb.hideIfStale = nb.alwaysShow = nb.alwaysShowBoat = false;
    PublishNinjabrainData({});
    const auto reason = [&](const std::string& modeId) {
        PublishConfigSnapshot();
        return GetNinjabrainOverlayHiddenReason(modeId);
    };
    Expect(reason(second) == NinjabrainOverlayHiddenReason::ModeNotAllowed, "Expected the mode as the reason.");
    Expect(reason(first) == NinjabrainOverlayHiddenReason::NoResult, "Expected the missing result as the reason.");
    nb.alwaysShow = true;
    Expect(reason(first) == NinjabrainOverlayHiddenReason::None, "Expected Always Show to show the overlay.");
    nb.hideIfStale = true;
    nb.hideIfStaleDelaySeconds = 1;
    NinjabrainData old;
    old.lastUpdateTime = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    PublishNinjabrainData(old);
    Expect(reason(first) == NinjabrainOverlayHiddenReason::Stale, "Expected old results to hide the overlay despite Always Show.");
    nb.onlyOnObs = true;
    Expect(reason(first) == NinjabrainOverlayHiddenReason::OnlyOnObs, "Expected Only on OBS as the reason.");
    g_ninjabrainOverlayVisible.store(false);
    Expect(reason(first) == NinjabrainOverlayHiddenReason::ToggledOff, "Expected the hotkey as the reason.");
}
