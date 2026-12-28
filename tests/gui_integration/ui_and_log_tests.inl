void RunConfigErrorGuiTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const std::filesystem::path root = PrepareCaseDirectory("config_error_gui");
    ResetGlobalTestState(root);

    const std::filesystem::path configPath = root / "config.toml";
    std::ofstream out(configPath, std::ios::binary | std::ios::trunc);
    Expect(out.is_open(), "Failed to open config.toml for invalid-config test setup.");
    out << "configVersion = 4\n[[modes]]\nid = \"Fullscreen\"\nwidth =\n";
    out.close();

    LoadConfig();

    Expect(g_configLoadFailed.load(std::memory_order_acquire), "Expected invalid TOML to mark config loading as failed.");
    {
        std::lock_guard<std::mutex> lock(g_configErrorMutex);
        Expect(!g_configLoadError.empty(), "Expected invalid TOML to populate a config error message.");
    }

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "config-error-gui", &RenderInteractiveConfigErrorFrame);
        return;
    }

    RenderConfigErrorFrame(window);
}

void RunSettingsGuiBasicTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const std::filesystem::path root = PrepareCaseDirectory("settings_gui_basic");
    ResetGlobalTestState(root);

    LoadConfig();
    Expect(!g_configLoadFailed.load(std::memory_order_acquire), "Expected config load to succeed before basic GUI rendering.");

    g_config.basicModeEnabled = true;
    g_configIsDirty.store(false, std::memory_order_release);

    if (runMode == TestRunMode::Visual) {
        RunVisualLoopWithNinjabrainPreview(window, "settings-gui-basic", &RenderInteractiveSettingsFrame);
        return;
    }

    const std::vector<std::string> tabs = {
        tr("tabs.general"),
        tr("tabs.other"),
        tr("tabs.supporters"),
    };
    for (const std::string& tab : tabs) {
        RenderSettingsFrame(window, tab.c_str());
    }
}

void RunSettingsGuiAdvancedTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const std::filesystem::path root = PrepareCaseDirectory("settings_gui_advanced");
    ResetGlobalTestState(root);

    LoadConfig();
    Expect(!g_configLoadFailed.load(std::memory_order_acquire), "Expected config load to succeed before advanced GUI rendering.");

    g_config.basicModeEnabled = false;
    g_configIsDirty.store(false, std::memory_order_release);

    if (runMode == TestRunMode::Visual) {
        RunVisualLoopWithNinjabrainPreview(window, "settings-gui-advanced", &RenderInteractiveSettingsFrame);
        return;
    }

    const std::string inputsTab = tr("tabs.inputs");
    const std::string mouseSubTab = tr("inputs.mouse");
    const std::string keyboardSubTab = tr("inputs.keyboard");

    const std::vector<std::string> tabs = {
        tr("tabs.modes"),
        tr("tabs.mirrors"),
        tr("tabs.images"),
        tr("tabs.window_overlays"),
        tr("tabs.browser_overlays"),
        tr("tabs.hotkeys"),
        inputsTab,
        tr("tabs.settings"),
        tr("tabs.appearance"),
        tr("tabs.misc"),
        tr("tabs.supporters"),
    };

    for (const std::string& tab : tabs) {
        if (tab == inputsTab) {
            RenderSettingsFrame(window, tab.c_str(), mouseSubTab.c_str());
            RenderSettingsFrame(window, tab.c_str(), keyboardSubTab.c_str());
            continue;
        }

        RenderSettingsFrame(window, tab.c_str());
    }
}

void RunSettingsSearchSubcategoryFilteringTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareDefaultConfigForGui("settings_search_subcategory_filtering", false);

    if (runMode == TestRunMode::Visual) {
        RunVisualLoopWithNinjabrainPreview(window, "settings-search-subcategory-filtering", [&](DummyWindow& visualWindow) {
            RenderSettingsSearchFrame(visualWindow, trc("inputs.cursor_configuration"), tr("tabs.inputs").c_str(), tr("inputs.mouse").c_str());
        });
        return;
    }

    RenderSettingsSearchFrame(window, trc("settings.capture_streaming"), tr("tabs.other").c_str());
    ExpectGuiInteractionRectPresence("config.search_bar", true, "Expected the config search bar to be rendered while filtering settings.");
    ExpectGuiInteractionRectPresence("config.section.settings.capture_streaming", true,
                                     "Expected capture and streaming settings to remain visible for the matching section query.");
    ExpectGuiInteractionRectPresence("config.section.settings.performance", false,
                                     "Expected unrelated settings sections to be hidden for a capture and streaming query.");

    RenderSettingsSearchFrame(window, trc("inputs.cursor_configuration"), tr("tabs.inputs").c_str(), tr("inputs.mouse").c_str());
    ExpectGuiInteractionRectPresence("config.section.inputs.mouse.cursor_configuration", true,
                                     "Expected the mouse cursor configuration section to remain visible for a matching query.");
    ExpectGuiInteractionRectPresence("config.section.inputs.keyboard.key_rebinding", false,
                                     "Expected keyboard sections to be hidden while filtering to mouse cursor configuration.");

    RenderSettingsSearchFrame(window, trc("appearance.title_bar"), tr("tabs.appearance").c_str());
    ExpectGuiInteractionRectPresence("config.section.appearance.title_bar", true,
                                     "Expected the appearance title bar color section to remain visible for a matching appearance subsection query.");
    ExpectGuiInteractionRectPresence("config.section.appearance.sliders_scrollbars", false,
                                     "Expected unrelated appearance sections to be hidden for a title bar subsection query.");

    Expect(!g_config.images.empty(), "Expected the default config to have an image.");
    g_scrollToImageName = g_config.images.front().name;
    for (int frame = 0; frame < 3; ++frame) { RenderInteractiveSettingsFrame(window); }
    ExpectGuiInteractionRectPresence("images.reset", true, "Expected going to an image to end the search that hides it.");
}

void RunSettingsSearchSpecificOptionsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareDefaultConfigForGui("settings_search_specific_options", false);

    if (runMode == TestRunMode::Visual) {
        RunVisualLoopWithNinjabrainPreview(window, "settings-search-specific-options", [&](DummyWindow& visualWindow) {
            RenderSettingsSearchFrame(visualWindow, trc("appearance.slider_grab_active"), tr("tabs.appearance").c_str());
        });
        return;
    }

    RenderSettingsSearchFrame(window, trc("label.fps_limit"), tr("tabs.other").c_str());
    ExpectGuiInteractionRectPresence("config.section.settings.performance", true,
                                     "Expected the performance section to remain visible for the FPS limit option query.");
    ExpectGuiInteractionRectPresence("config.section.settings.capture_streaming", false,
                                     "Expected non-matching settings sections to be hidden for the FPS limit option query.");

    RenderSettingsSearchFrame(window, trc("inputs.enable_key_rebinding"), tr("tabs.inputs").c_str(), tr("inputs.keyboard").c_str());
    ExpectGuiInteractionRectPresence("config.section.inputs.keyboard.key_rebinding", true,
                                     "Expected the keyboard rebind section to remain visible for the enable key rebinding option query.");
    ExpectGuiInteractionRectPresence("config.section.inputs.keyboard.key_repeat_rate", false,
                                     "Expected key repeat controls to be hidden for the enable key rebinding option query.");

    RenderSettingsSearchFrame(window, trc("appearance.slider_grab_active"), tr("tabs.appearance").c_str());
    ExpectGuiInteractionRectPresence("config.section.appearance.sliders_scrollbars", true,
                                     "Expected the sliders and scrollbars section to remain visible for the slider grab active option query.");
    ExpectGuiInteractionRectPresence("config.section.appearance.window", false,
                                     "Expected unrelated appearance sections to be hidden for the slider grab active option query.");
}

void RunSettingsFontPickerFollowsConfigTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareDefaultConfigForGui("settings_font_picker_follows_config", false);

    bool editingCustom = false;
    std::string customPath;
    auto render = [&]() {
        RenderSettingsFrame(window, tr("tabs.other").c_str());
        GetGuiTestMainFontPickerState(editingCustom, customPath);
    };
    const std::string listedPath = g_config.fontPath;
    render();
    Expect(!editingCustom, "A font from the list should not open the custom path box.");
    RequestGuiTestMainFontPickerCustom();
    render();
    Expect(editingCustom, "The custom path box should stay open while the font does not change.");

    // What a profile switch does.
    const std::filesystem::path fonts = std::filesystem::path(g_toolscreenPath) / "fonts";
    for (const char* name : { "first.ttf", "second.ttf" }) {
        std::filesystem::copy_file(fonts / "OpenSans-Regular.ttf", std::filesystem::path(g_toolscreenPath) / name);
    }
    g_config.fontPath = Narrow((std::filesystem::path(g_toolscreenPath) / "first.ttf").wstring());
    render();
    Expect(editingCustom && customPath == g_config.fontPath, "A font outside the list should show its path.");
    g_config.fontPath = Narrow((std::filesystem::path(g_toolscreenPath) / "second.ttf").wstring());
    render();
    Expect(editingCustom && customPath == g_config.fontPath, "The box should not keep the path of the previous profile.");
    g_config.fontPath = listedPath;
    render();
    Expect(!editingCustom && customPath.empty(), "Going back to a listed font should close the custom path box.");
}

void RunSettingsSearchResetOnCloseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareDefaultConfigForGui("settings_search_reset_on_close", false);

    if (runMode == TestRunMode::Visual) {
        RunVisualLoopWithNinjabrainPreview(window, "settings-search-reset-on-close", [&](DummyWindow& visualWindow) {
            RenderSettingsSearchFrame(visualWindow, trc("appearance.title_bar"), tr("tabs.appearance").c_str());
        });
        return;
    }

    RenderSettingsSearchFrame(window, trc("appearance.title_bar"), tr("tabs.appearance").c_str());
    ExpectGuiInteractionRectPresence("config.section.appearance.title_bar", true,
                                     "Expected the title bar section to remain visible while the config search is active.");
    ExpectGuiInteractionRectPresence("config.section.appearance.sliders_scrollbars", false,
                                     "Expected the search filter to hide unrelated appearance sections before closing the GUI.");

    CloseSettingsGuiWindow();
    Expect(!g_showGui.load(std::memory_order_acquire), "Expected closing the settings GUI to hide the config window.");

    g_showGui.store(true, std::memory_order_release);
    g_guiNeedsRecenter.store(true, std::memory_order_release);
    RenderSettingsFrame(window, tr("tabs.appearance").c_str());
    ExpectGuiInteractionRectPresence("config.section.appearance.sliders_scrollbars", true,
                                     "Expected reopening the settings GUI after closing it to clear the config search filter.");
}

void RunSettingsCloseReleasesHeldKeysTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    ResetGlobalTestState(PrepareCaseDirectory("settings_close_releases_held_keys"));
    g_wasCursorVisible.store(true);

    ImGuiContext* const previousContext = ImGui::GetCurrentContext();
    ImGuiContext* const context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGui::GetIO().DisplaySize = ImVec2(800.0f, 600.0f);
    ImGui::GetIO().IniFilename = nullptr;
    const auto isHeldNextFrame = [] {
        ImGuiInputQueue_DrainToImGui();
        ImGui::NewFrame();
        const bool held = ImGui::IsKeyDown(ImGuiKey_A);
        ImGui::EndFrame();
        return held;
    };

    // The release goes to the game once the settings are closed.
    (void)ImGuiInputQueue_EnqueueWin32Message(window.hwnd(), WM_KEYDOWN, 'A', 0x001E0001);
    const bool heldWhileOpen = isHeldNextFrame();
    g_imguiWantCaptureKeyboard.store(true);
    g_imguiWantTextInput.store(true);
    CloseSettingsGuiWindow();
    const bool captureCleared = !g_imguiWantCaptureKeyboard.load() && !g_imguiWantTextInput.load();
    const bool heldAfterReopening = isHeldNextFrame();
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previousContext);

    Expect(heldWhileOpen, "Expected a key pressed in the settings to be held there.");
    Expect(captureCleared, "Expected closed settings not to claim the keyboard.");
    Expect(!heldAfterReopening, "Expected reopened settings not to remember the held key.");
}

void RunProfilerUnspecifiedBreakdownTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::filesystem::path root = PrepareCaseDirectory("profiler_unspecified_breakdown");
    ResetGlobalTestState(root);

    Profiler& profiler = Profiler::GetInstance();
    Profiler::ThreadRingBuffer& threadBuffer = Profiler::GetThreadBuffer();
    const bool wasRenderThread = threadBuffer.isRenderThread;

    profiler.Clear();
    profiler.SetEnabled(true);
    profiler.MarkAsRenderThread();

    {
        PROFILE_SCOPE("Parent Scope");
        {
            PROFILE_SCOPE("Tracked Child Scope");
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    profiler.EndFrame();
    profiler.SetEnabled(false);

    const auto displayData = profiler.GetProfileData();
    const auto& renderEntries = displayData.renderThread;
    Expect(!renderEntries.empty(), "Expected profiler display data after ending a profiled frame.");

    const auto parentIt = std::find_if(renderEntries.begin(), renderEntries.end(), [](const auto& item) {
        return item.second.displayName == "Parent Scope";
    });
    Expect(parentIt != renderEntries.end(), "Expected the parent profiler scope to appear in the render-thread tree.");

    const int parentDepth = parentIt->second.depth;
    const auto subtreeEnd = std::find_if(parentIt + 1, renderEntries.end(), [parentDepth](const auto& item) {
        return item.second.depth <= parentDepth;
    });

    const auto childIt = std::find_if(parentIt + 1, subtreeEnd, [](const auto& item) {
        return item.second.displayName == "Tracked Child Scope";
    });
    Expect(childIt != subtreeEnd, "Expected the tracked child profiler scope to appear below the parent scope.");

    const auto unspecifiedIt = std::find_if(parentIt + 1, subtreeEnd, [](const auto& item) {
        return item.second.displayName == "Unspecified";
    });
    Expect(unspecifiedIt != subtreeEnd, "Expected an Unspecified profiler row for parent self time.");
    Expect(unspecifiedIt->second.depth == parentDepth + 1, "Expected the Unspecified row to be emitted as a child of the parent scope.");
    Expect(unspecifiedIt->second.rollingAverageTime > 0.01,
           "Expected the Unspecified profiler row to respect the 0.01ms visibility threshold.");
    Expect(unspecifiedIt->second.parentPercentage > 0.0,
           "Expected the Unspecified profiler row to report a non-zero share of the parent scope.");

    profiler.Clear();
    profiler.SetEnabled(false);
    threadBuffer.isRenderThread = wasRenderThread;
}

// The game frame stayed in the window's corner on 1.17 to 1.21.1 when a mod such as Sodium left a texture bound.
void RunHookPresentViewportIgnoresBoundTextureTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    for (const GameVersion& version : { GameVersion(1, 16, 1), GameVersion(1, 17, 1), GameVersion(1, 18, 2), GameVersion(1, 19, 4),
                                        GameVersion(1, 20, 6), GameVersion(1, 21, 1), GameVersion(26, 2, 0) }) {
        const std::string label = std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch);
        Expect(IsMinecraftPresentViewport(version, 0, 0), "Expected the final draw to be recognized on " + label);
        Expect(IsMinecraftPresentViewport(version, 0, 5), "Expected a bound texture not to hide the final draw on " + label);
        Expect(!IsMinecraftPresentViewport(version, 3, 0), "Expected offscreen draws to be left alone on " + label);
    }
    for (const GameVersion& version : { GameVersion(1, 21, 2), GameVersion(1, 21, 11) }) {
        Expect(IsMinecraftPresentViewport(version, 0, 0) && !IsMinecraftPresentViewport(version, 0, 5),
               "Expected versions that blit the frame to keep their rule.");
    }
}

void RunProfilerSummaryTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    std::vector<std::pair<std::string, Profiler::ProfileEntry>> entries;
    const auto add = [&](const char* name, int depth, double average, double peak) {
        Profiler::ProfileEntry entry;
        entry.displayName = name;
        entry.depth = depth;
        entry.rollingAverageTime = average;
        entry.maxTimeInLastSecond = peak;
        entries.emplace_back(name, entry);
    };
    add("FPS Limit Sleep", 0, 5.0, 6.0);
    add("Wrapper", 0, 1.00, 1.2);
    add("Real Work", 1, 0.98, 1.2);
    add("Mirrors", 2, 0.60, 0.8);
    add("Tiny", 2, 0.001, 0.002);
    add("Unspecified", 2, 0.30, 0.0);
    add("Rare Hitch", 0, 0.01, 4.0);
    add("Noise", 0, 0.002, 0.003);
    add("Mostly Self", 0, 0.20, 0.3);
    add("Unspecified", 1, 0.18, 0.0);

    const auto names = [](const Profiler::Summary& summary) {
        std::string joined;
        for (const auto& row : summary.rows) { joined += std::to_string(row.depth) + row.name + "|"; }
        return joined;
    };
    const Profiler::Summary summary = Profiler::BuildSummary(entries, 10);
    Expect(names(summary) == "0Real Work|1Mirrors|1Other|0Rare Hitch|0Mostly Self|", "Unexpected profiler summary rows: " + names(summary));
    Expect(summary.hiddenCount == 2, "Expected the two tiny entries to be counted as hidden.");
    ExpectFloatNear(static_cast<float>(summary.waitMs), 5.0f, "Expected the FPS limiter to be reported as waiting.");
    ExpectFloatNear(static_cast<float>(summary.totalMs), 1.212f, "Expected the total to leave out the FPS limiter.");

    const Profiler::Summary capped = Profiler::BuildSummary(entries, 2);
    Expect(names(capped) == "0Real Work|1Mirrors|", "Expected the row limit to keep the heaviest rows: " + names(capped));
    Expect(capped.hiddenCount == 4, "Expected each row over the limit to be counted as hidden.");
    Expect(Profiler::BuildSummary({}, 10).rows.empty(), "Expected no rows without data.");

    // The only named row under "Hook" arrives through a dropped wrapper, and "Hook" still explains its own time.
    entries.clear();
    add("Hook", 0, 2.40, 2.5);
    add("Upload", 1, 2.00, 2.1);
    add("Generation", 2, 1.99, 2.1);
    add("Unspecified", 1, 0.40, 0.0);
    const Profiler::Summary promoted = Profiler::BuildSummary(entries, 10);
    Expect(names(promoted) == "0Hook|1Generation|1Other|", "Unexpected rows below a dropped wrapper: " + names(promoted));

    entries.clear();
    add("Vulkan GPU overlay completion", 0, 0.50, 0.6);
    add("Vulkan GPU final blit", 0, 0.30, 0.4);
    const Profiler::Summary gpu = Profiler::BuildSummary(entries, 5);
    Expect(names(gpu) == "0Final blit|", "Unexpected GPU summary rows: " + names(gpu));
    ExpectFloatNear(static_cast<float>(gpu.totalMs), 0.5f, "Expected the GPU total to be the measured span.");
}

void RunProfilerExternalTimingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("profiler_external_timing"));
    Profiler& profiler = Profiler::GetInstance();
    Profiler::ThreadRingBuffer& threadBuffer = Profiler::GetThreadBuffer();
    const bool wasRenderThread = threadBuffer.isRenderThread;
    profiler.Clear();
    profiler.SetEnabled(true);
    profiler.MarkAsRenderThread();
    // The display refreshes once a second, and another test may have refreshed it moments ago.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    {
        PROFILE_SCOPE("Cpu Scope");
        profiler.SubmitExternalTiming("Vulkan GPU final blit", 50.0);
        profiler.SubmitExternalTiming("Vulkan GPU general uploads", 25.0);
    }
    profiler.EndFrame();
    profiler.SetEnabled(false);
    const auto data = profiler.GetProfileData();
    profiler.Clear();
    threadBuffer.isRenderThread = wasRenderThread;

    Expect(data.renderThread.size() == 1 && data.renderThread[0].second.displayName == "Cpu Scope",
           "Expected GPU timings to leave the CPU scope they were submitted in alone.");
    Expect(data.renderThread[0].second.rollingAverageTime < 25.0, "Expected the CPU scope not to include GPU time.");
    Expect(data.gpu.size() == 2, "Expected each GPU timing to have its own entry.");
}

void RunProfilerFrameAveragesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("profiler_frame_averages"));
    Profiler& profiler = Profiler::GetInstance();
    Profiler::ThreadRingBuffer& threadBuffer = Profiler::GetThreadBuffer();
    const bool wasRenderThread = threadBuffer.isRenderThread;
    profiler.Clear();
    profiler.SetEnabled(true);
    profiler.MarkAsRenderThread();
    const auto sleepMs = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };

    // Start a fresh window: the first EndFrame a second after the last refresh publishes and resets.
    sleepMs(1100);
    profiler.EndFrame();
    for (int frame = 0; frame < 9; ++frame) {
        { PROFILE_SCOPE("Every Frame"); }
        profiler.EndFrame();
    }
    sleepMs(1100);
    {
        PROFILE_SCOPE("Late Scope");
        for (int call = 0; call < 4; ++call) {
            PROFILE_SCOPE("Repeated Call");
            sleepMs(10);
        }
        {
            Profiler::ScopedPause pause(profiler);
            sleepMs(200);
        }
    }
    profiler.EndFrame();
    profiler.SetEnabled(false);
    const auto data = profiler.GetProfileData();
    profiler.Clear();
    threadBuffer.isRenderThread = wasRenderThread;

    const auto find = [&](const std::string& name) {
        const auto it = std::find_if(data.renderThread.begin(), data.renderThread.end(),
                                     [&](const auto& item) { return item.second.displayName == name; });
        Expect(it != data.renderThread.end(), "Expected a profiler entry named " + name);
        return it->second;
    };
    const auto late = find("Late Scope");
    const auto repeated = find("Repeated Call");
    Expect(repeated.maxTimeInLastSecond >= 40.0, "Expected the peak to add up all calls of a frame.");
    ExpectFloatNear(static_cast<float>(repeated.rollingAverageTime * 10.0), static_cast<float>(repeated.maxTimeInLastSecond),
                    "Expected a scope that ran in one of ten frames to be averaged over all ten.");
    Expect(late.maxTimeInLastSecond < 200.0, "Expected paused time not to be counted.");
}

void RunSettingsTabGeneralPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_general_populated", tr("tabs.general"), std::string(), runMode);
}

void RunSettingsTabOtherPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_other_populated", tr("tabs.other"), std::string(), runMode);
}

void RunSettingsTabModesPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_modes_populated", tr("tabs.modes"), std::string(), runMode);
}

void RunSettingsTabMirrorsPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_mirrors_populated", tr("tabs.mirrors"), std::string(), runMode);
}

void RunSettingsTabImagesPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_images_populated", tr("tabs.images"), std::string(), runMode);
}

void RunSettingsTabWindowOverlaysPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_window_overlays_populated", tr("tabs.window_overlays"), std::string(), runMode);
}

void RunSettingsTabBrowserOverlaysPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_browser_overlays_populated", tr("tabs.browser_overlays"), std::string(), runMode);
}

void RunSettingsTabHotkeysPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_hotkeys_populated", tr("tabs.hotkeys"), std::string(), runMode);
}

void RunSettingsTabInputsMousePopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_inputs_mouse_populated", tr("tabs.inputs"), tr("inputs.mouse"), runMode);
}

void RunSettingsTabInputsKeyboardPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_inputs_keyboard_populated", tr("tabs.inputs"), tr("inputs.keyboard"), runMode);
}

void RunSettingsTabSettingsPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_settings_populated", tr("tabs.settings"), std::string(), runMode);
}

void RunSettingsTabAppearancePopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_appearance_populated", tr("tabs.appearance"), std::string(), runMode);
}

void RunSettingsTabMiscPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_misc_populated", tr("tabs.misc"), std::string(), runMode);
}

void RunSettingsTabSupportersPopulatedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunPopulatedSettingsTabCase("settings_tab_supporters_populated", tr("tabs.supporters"), std::string(), runMode);
}

void RunSettingsTabGeneralDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_general_default", tr("tabs.general"), std::string(), true, runMode);
}

void RunSettingsTabOtherDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_other_default", tr("tabs.other"), std::string(), true, runMode);
}

void RunSettingsTabSupportersDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_supporters_default", tr("tabs.supporters"), std::string(), true, runMode);
}

void RunSettingsTabModesDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_modes_default", tr("tabs.modes"), std::string(), false, runMode);
}

void RunSettingsTabMirrorsDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_mirrors_default", tr("tabs.mirrors"), std::string(), false, runMode);
}

void RunSettingsTabImagesDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_images_default", tr("tabs.images"), std::string(), false, runMode);
}

void RunSettingsTabWindowOverlaysDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_window_overlays_default", tr("tabs.window_overlays"), std::string(), false, runMode);
}

void RunSettingsTabBrowserOverlaysDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_browser_overlays_default", tr("tabs.browser_overlays"), std::string(), false,
                              runMode);
}

void RunSettingsTabHotkeysDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_hotkeys_default", tr("tabs.hotkeys"), std::string(), false, runMode);
}

void RunSettingsTabInputsMouseDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_inputs_mouse_default", tr("tabs.inputs"), tr("inputs.mouse"), false, runMode);
}

void RunSettingsTabInputsKeyboardDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_inputs_keyboard_default", tr("tabs.inputs"), tr("inputs.keyboard"), false, runMode);
}

void RunSettingsKeyRepeatSystemRepeatHidesLocalControlsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareDefaultConfigForGui("settings_key_repeat_system_repeat_hides_local_controls", false);

    if (runMode == TestRunMode::Visual) {
     RunVisualLoopWithNinjabrainPreview(window, "settings-key-repeat-system-repeat-hides-local-controls", [&](DummyWindow& visualWindow) {
         g_config.useSystemKeyRepeat = true;
         RenderSettingsFrame(visualWindow, tr("tabs.inputs").c_str(), tr("inputs.keyboard").c_str());
     });
     return;
    }

    int startDelayMs = 0;
    int repeatDelayMs = 0;
    const FILTERKEYS savedOriginalFilterKeys = g_originalFilterKeys;
    const bool savedOriginalFilterKeysCaptured = g_originalFilterKeysCaptured.load(std::memory_order_acquire);

    g_originalFilterKeys = FILTERKEYS{ sizeof(FILTERKEYS) };
    g_originalFilterKeys.dwFlags = FKF_FILTERKEYSON;
    g_originalFilterKeys.iDelayMSec = 275;
    g_originalFilterKeys.iRepeatMSec = 33;
    g_originalFilterKeysCaptured.store(true, std::memory_order_release);

    g_config.useSystemKeyRepeat = true;
    g_config.keyRepeatStartDelay = ConfigDefaults::CONFIG_KEY_REPEAT_START_DELAY;
    g_config.keyRepeatDelay = ConfigDefaults::CONFIG_KEY_REPEAT_DELAY;
    RenderSettingsSearchFrame(window, trc("inputs.key_repeat_delay"), tr("tabs.inputs").c_str(), tr("inputs.keyboard").c_str());
    ExpectGuiInteractionRectPresence("config.section.inputs.keyboard.key_repeat_rate", true,
                      "Expected the key repeat settings section to remain visible for a matching query when system key repeat is enabled.");

    Expect(GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs), "Expected key repeat timings to resolve for Auto values.");
    Expect(startDelayMs == 275,
        "Expected system key repeat Auto start delay to resolve to the captured system default.");
    Expect(repeatDelayMs == 33,
        "Expected system key repeat Auto delay to resolve to the captured system default.");
    Expect(GetKeyRepeatSliderFormat(-1, ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_START_DELAY_MS, true) == "System default",
        "Expected the system key repeat start delay slider to label Auto as System default.");
    Expect(GetKeyRepeatDelaySliderFormat(-1, ConfigDefaults::CONFIG_KEY_REPEAT_AUTO_DELAY_MS, true) == "System default",
        "Expected the system key repeat delay slider to label Auto as System default.");

    g_originalFilterKeys.dwFlags = FKF_AVAILABLE;
    g_originalFilterKeys.iDelayMSec = 1234;
    g_originalFilterKeys.iRepeatMSec = 567;
    Expect(GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs), "Expected key repeat timings to resolve while FilterKeys is off.");
    Expect(startDelayMs != 1234 && repeatDelayMs != 567,
        "Expected the unused timings of a turned-off FilterKeys not to be taken for the system default.");

    g_config.keyRepeatLegacyAuto = true;
    Expect(GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs), "Expected key repeat timings to resolve for an older config.");
    Expect(startDelayMs == 1234 && repeatDelayMs == 567, "Expected a config of an older version to keep the timings that version used.");
    g_config.keyRepeatLegacyAuto = false;

    g_config.keyRepeatDelay = 240;
    Expect(GetEffectiveKeyRepeatTimings(startDelayMs, repeatDelayMs), "Expected key repeat timings to resolve for a 1ms delay value.");
    Expect(repeatDelayMs == 240, "Expected system key repeat delay to preserve the legacy 300ms slider range.");

    g_originalFilterKeys = savedOriginalFilterKeys;
    g_originalFilterKeysCaptured.store(savedOriginalFilterKeysCaptured, std::memory_order_release);
}

void RunSettingsTabSettingsDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_settings_default", tr("tabs.settings"), std::string(), false, runMode);
}

void RunSettingsTabAppearanceDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_appearance_default", tr("tabs.appearance"), std::string(), false, runMode);
}

void RunSettingsTabMiscDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
    RunDefaultSettingsTabCase("settings_tab_misc_default", tr("tabs.misc"), std::string(), false, runMode);
}

void ResetProfileTestState(std::string_view caseName) {
    const std::filesystem::path root = PrepareCaseDirectory(caseName);
    ResetGlobalTestState(root);
    g_profilesConfig = ProfilesConfig();
    LoadConfig();
    ExpectConfigLoadSucceeded(std::string(caseName) + " initial load");
}

class ScopedLatestGameViewportSizeOverride {
  public:
    ScopedLatestGameViewportSizeOverride(int width, int height) {
        m_hadOriginal = GetLatestGameViewportSize(m_originalWidth, m_originalHeight);
        SetLatestGameViewportSizeForTests(width, height);
    }

    ~ScopedLatestGameViewportSizeOverride() {
        if (m_hadOriginal) {
            SetLatestGameViewportSizeForTests(m_originalWidth, m_originalHeight);
        } else {
            SetLatestGameViewportSizeForTests(0, 0);
        }
    }

  private:
    int m_originalWidth = 0;
    int m_originalHeight = 0;
    bool m_hadOriginal = false;
};

std::filesystem::path GetProfilesDirectoryForTests() {
    return std::filesystem::path(g_toolscreenPath) / "profiles";
}

std::filesystem::path GetProfilesMetadataPathForTests() {
    return std::filesystem::path(g_toolscreenPath) / "profiles.toml";
}

bool ContainsFileNameIgnoreCase(const std::vector<std::string>& fileNames, std::string_view expectedName) {
    for (const auto& fileName : fileNames) {
        if (EqualsIgnoreCase(fileName, std::string(expectedName))) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> GetTrackedProfileNamesSorted() {
    std::vector<std::string> names;
    names.reserve(g_profilesConfig.profiles.size());
    for (const auto& profile : g_profilesConfig.profiles) {
        names.push_back(profile.name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

Config LoadProfileConfigForTests(std::string_view profileName) {
    const std::filesystem::path profilePath = GetProfilesDirectoryForTests() / (std::string(profileName) + ".toml");
    Expect(std::filesystem::exists(profilePath),
           "Expected profile file to exist for '" + std::string(profileName) + "'.");

    Config profileConfig;
    Expect(LoadConfigFromTomlFile(profilePath.wstring(), profileConfig),
           "Expected profile TOML to remain loadable for '" + std::string(profileName) + "'.");
    return profileConfig;
}

void ExpectProfilesMetadataMatchesDisk(const std::vector<std::string>& expectedProfiles, const std::string& context) {
    Expect(LoadProfilesConfig(), context + " should keep profiles metadata loadable.");

    std::vector<std::string> diskProfiles;
    const std::filesystem::path profilesDir = GetProfilesDirectoryForTests();
    if (std::filesystem::exists(profilesDir)) {
        for (const auto& fileName : ListDirectoryFileNamesSorted(profilesDir)) {
            const std::filesystem::path path(fileName);
            if (EqualsIgnoreCase(path.extension().string(), ".toml")) {
                diskProfiles.push_back(path.stem().string());
            }
        }
    }
    std::sort(diskProfiles.begin(), diskProfiles.end());

    std::vector<std::string> trackedProfiles = GetTrackedProfileNamesSorted();
    ExpectVectorEquals(trackedProfiles, diskProfiles,
                       context + " should keep tracked profile metadata aligned with on-disk profile files.");

    std::vector<std::string> expectedSorted = expectedProfiles;
    std::sort(expectedSorted.begin(), expectedSorted.end());
    ExpectVectorEquals(trackedProfiles, expectedSorted, context + " should preserve the expected profile set.");

    bool foundActiveProfile = false;
    for (const auto& profileName : trackedProfiles) {
        if (EqualsIgnoreCase(profileName, g_profilesConfig.activeProfile)) {
            foundActiveProfile = true;
        }
        (void)LoadProfileConfigForTests(profileName);
    }

    Expect(foundActiveProfile, context + " should keep the active profile present in tracked metadata.");
}

Config MakeSingleModeProfileSnapshot(const std::string& modeId, int width, int height, const std::string& defaultMode = std::string()) {
    Config snapshot;
    Expect(LoadEmbeddedDefaultConfig(snapshot), "LoadEmbeddedDefaultConfig should succeed for single-mode profile fixtures.");

    snapshot.configVersion = GetConfigVersion();
    snapshot.modes.clear();

    ModeConfig mode;
    mode.id = modeId;
    mode.width = width;
    mode.height = height;
    mode.manualWidth = width;
    mode.manualHeight = height;
    snapshot.modes.push_back(mode);

    snapshot.defaultMode = defaultMode.empty() ? modeId : defaultMode;
    return snapshot;
}

void PublishCurrentModeForTests(const std::string& modeId) {
    std::lock_guard<std::mutex> lock(g_modeIdMutex);
    g_currentModeId = modeId;
    const int nextIndex = 1 - g_currentModeIdIndex.load(std::memory_order_relaxed);
    g_modeIdBuffers[nextIndex] = modeId;
    g_currentModeIdIndex.store(nextIndex, std::memory_order_release);
}

void ExpectPublishedViewportMatchesMode(const std::string& expectedModeId, const std::string& context) {
    auto cfgSnap = GetConfigSnapshot();
    Expect(cfgSnap != nullptr, context + " should have a published config snapshot.");

    const ModeConfig* expectedMode = GetModeFromSnapshot(*cfgSnap, expectedModeId);
    Expect(expectedMode != nullptr, context + " should resolve the expected mode in the published snapshot.");

    const ModeViewportInfo viewport = GetCurrentModeViewport_Internal();
    Expect(viewport.valid, context + " should expose a valid current viewport.");
    Expect(viewport.width == expectedMode->width, context + " should expose the expected viewport width.");
    Expect(viewport.height == expectedMode->height, context + " should expose the expected viewport height.");

    UpdateCachedViewportMode();
    const CachedModeViewport& cachedViewport = g_viewportModeCache[g_viewportModeCacheIndex.load(std::memory_order_acquire)];
    Expect(cachedViewport.valid, context + " should keep the cached viewport valid.");
    Expect(cachedViewport.width == expectedMode->width, context + " should cache the expected viewport width.");
    Expect(cachedViewport.height == expectedMode->height, context + " should cache the expected viewport height.");
}

    void RunSettingsMouseTranslationPrefersLiveViewportTest(TestRunMode runMode = TestRunMode::Automated) {
        (void)runMode;

        DummyWindow window(kWindowWidth, kWindowHeight, false);
        const std::filesystem::path root = PrepareCaseDirectory("settings_mouse_translation_prefers_live_viewport");
        ResetGlobalTestState(root);

        RECT clientRect{};
        Expect(GetClientRect(window.hwnd(), &clientRect) != FALSE,
            "Expected mouse translation regression test window to expose a client rect.");
        const int clientWidth = clientRect.right - clientRect.left;
        const int clientHeight = clientRect.bottom - clientRect.top;
        Expect(clientWidth > 0 && clientHeight > 0,
            "Expected mouse translation regression test window to expose a positive client size.");

        g_config = MakeSingleModeProfileSnapshot("MouseTranslate", 800, 600);
        g_configLoaded.store(true, std::memory_order_release);
        PublishConfigSnapshot();
        PublishCurrentModeForTests("MouseTranslate");

        UpdateCachedWindowMetricsFromSize(clientWidth + 240, clientHeight + 180);
        Expect(GetCachedWindowWidth() == clientWidth + 240,
            "Expected the mouse translation regression test to stage a stale cached client width.");
        Expect(GetCachedWindowHeight() == clientHeight + 180,
            "Expected the mouse translation regression test to stage a stale cached client height.");

        {
            ScopedCursorVisibilityOverride cursorVisible(true);
            ScopedLatestGameViewportSizeOverride liveViewport(640, 480);

            g_showGui.store(false, std::memory_order_release);

            LPARAM translatedLParam = MAKELPARAM(clientWidth / 2, clientHeight / 2);
            const InputHandlerResult result = HandleMouseCoordinateTranslationPhase(window.hwnd(), WM_MOUSEMOVE, 0, translatedLParam);
            const int translatedX = static_cast<int>(static_cast<short>(LOWORD(translatedLParam)));
            const int translatedY = static_cast<int>(static_cast<short>(HIWORD(translatedLParam)));

            Expect(!result.consumed,
                "Expected mouse coordinate translation to adjust WM_MOUSEMOVE in-place without consuming the message.");
            Expect(translatedX == 320,
                "Expected mouse coordinate translation to use the live game viewport width instead of a stale cached mode width.");
            Expect(translatedY == 240,
                "Expected mouse coordinate translation to use the live game viewport height instead of a stale cached mode height.");

            ScopedLatestGameViewportSizeOverride staleGuiViewport(1024, 768);

            g_showGui.store(true, std::memory_order_release);
            CloseSettingsGuiWindow();

            int viewportAfterCloseW = 0;
            int viewportAfterCloseH = 0;
            Expect(!GetLatestGameViewportSize(viewportAfterCloseW, viewportAfterCloseH),
                "Expected closing the settings GUI to invalidate any GUI-era latest game viewport size.");

            LPARAM translatedAfterClose = MAKELPARAM(clientWidth / 2, clientHeight / 2);
            const InputHandlerResult resultAfterClose =
                HandleMouseCoordinateTranslationPhase(window.hwnd(), WM_MOUSEMOVE, 0, translatedAfterClose);
            const int translatedAfterCloseX = static_cast<int>(static_cast<short>(LOWORD(translatedAfterClose)));
            const int translatedAfterCloseY = static_cast<int>(static_cast<short>(HIWORD(translatedAfterClose)));

            Expect(!resultAfterClose.consumed,
                "Expected post-close mouse translation to keep adjusting WM_MOUSEMOVE in-place without consuming the message.");
            Expect(translatedAfterCloseX == 400,
                "Expected post-close mouse translation to fall back to the mode width instead of a stale GUI-era viewport width.");
            Expect(translatedAfterCloseY == 300,
                "Expected post-close mouse translation to fall back to the mode height instead of a stale GUI-era viewport height.");
        }
    }

        void RunModeSwitchInvalidatesLatestViewportSizeTest(TestRunMode runMode = TestRunMode::Automated) {
            (void)runMode;

            DummyWindow window(kWindowWidth, kWindowHeight, false);
            const std::filesystem::path root = PrepareCaseDirectory("mode_switch_invalidates_latest_viewport_size");
            ResetGlobalTestState(root);

            RECT clientRect{};
            Expect(GetClientRect(window.hwnd(), &clientRect) != FALSE,
                "Expected mode-switch viewport invalidation test window to expose a client rect.");
            const int clientWidth = clientRect.right - clientRect.left;
            const int clientHeight = clientRect.bottom - clientRect.top;
            Expect(clientWidth > 0 && clientHeight > 0,
                "Expected mode-switch viewport invalidation test window to expose a positive client size.");

            Config snapshot;
            Expect(LoadEmbeddedDefaultConfig(snapshot),
                "LoadEmbeddedDefaultConfig should succeed for the mode-switch viewport invalidation fixture.");

            snapshot.configVersion = GetConfigVersion();
            snapshot.modes.clear();
            snapshot.defaultMode = "Fullscreen";

            ModeConfig fullscreenMode;
            fullscreenMode.id = "Fullscreen";
            fullscreenMode.width = 1600;
            fullscreenMode.height = 900;
            fullscreenMode.manualWidth = 1600;
            fullscreenMode.manualHeight = 900;
            fullscreenMode.stretch.enabled = true;
            fullscreenMode.stretch.x = 0;
            fullscreenMode.stretch.y = 0;
            fullscreenMode.stretch.width = 1600;
            fullscreenMode.stretch.height = 900;
            snapshot.modes.push_back(fullscreenMode);

            ModeConfig previousMode;
            previousMode.id = "MouseTranslate";
            previousMode.width = 800;
            previousMode.height = 600;
            previousMode.manualWidth = 800;
            previousMode.manualHeight = 600;
            snapshot.modes.push_back(previousMode);

            g_config = snapshot;
            g_configLoaded.store(true, std::memory_order_release);
            PublishConfigSnapshot();
            PublishCurrentModeForTests("MouseTranslate");

            {
             ScopedCursorVisibilityOverride cursorVisible(true);
             ScopedLatestGameViewportSizeOverride staleViewport(1280, 720);

             g_showGui.store(false, std::memory_order_release);

             Expect(SwitchToMode("Fullscreen", "test mode switch invalidates viewport", /*forceCut=*/true),
                 "Expected mode-switch viewport invalidation regression to switch to Fullscreen.");

             int viewportAfterSwitchW = 0;
             int viewportAfterSwitchH = 0;
             Expect(!GetLatestGameViewportSize(viewportAfterSwitchW, viewportAfterSwitchH),
                 "Expected SwitchToMode to invalidate the previous mode's live viewport size.");

             ModeViewportInfo resolvedViewport;
             Expect(ResolvePresentedGameViewport(resolvedViewport),
                 "Expected post-switch mouse translation regression to resolve the presented viewport.");
             Expect(resolvedViewport.width > 0 && resolvedViewport.height > 0,
                 "Expected post-switch mouse translation regression to resolve positive viewport dimensions.");

             const int mouseClientX = clientWidth / 2;
             const int mouseClientY = clientHeight / 2;
             const int expectedTranslatedX = static_cast<int>(static_cast<float>(mouseClientX) *
                 (static_cast<float>(resolvedViewport.width) / static_cast<float>(clientWidth)));
             const int expectedTranslatedY = static_cast<int>(static_cast<float>(mouseClientY) *
                 (static_cast<float>(resolvedViewport.height) / static_cast<float>(clientHeight)));

             LPARAM translatedLParam = MAKELPARAM(mouseClientX, mouseClientY);
             const InputHandlerResult result = HandleMouseCoordinateTranslationPhase(window.hwnd(), WM_MOUSEMOVE, 0, translatedLParam);
             const int translatedX = static_cast<int>(static_cast<short>(LOWORD(translatedLParam)));
             const int translatedY = static_cast<int>(static_cast<short>(HIWORD(translatedLParam)));

             Expect(!result.consumed,
                 "Expected post-switch mouse translation to adjust WM_MOUSEMOVE in-place without consuming the message.");
             Expect(translatedX == expectedTranslatedX,
                 "Expected post-switch mouse translation to use the resolved post-switch viewport width instead of a stale pre-switch viewport width.");
             Expect(translatedY == expectedTranslatedY,
                 "Expected post-switch mouse translation to use the resolved post-switch viewport height instead of a stale pre-switch viewport height.");
             Expect(translatedX != 640 || translatedY != 360,
                 "Expected post-switch mouse translation to stop using the stale pre-switch live viewport size.");
            }
        }

void RunProfileApplyFieldsRoundtripTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_apply_fields_roundtrip");

    g_config.defaultMode = "TestMode";
    g_config.mirrorGammaMode = MirrorGammaMode::AssumeLinear;
    g_config.mouseSensitivity = 3.5f;
    g_config.windowsMouseSpeed = 7;
    g_config.trackingSpeed = 9;
    g_config.allowCursorEscape = true;
    g_config.confineCursor = true;
    g_config.useSystemKeyRepeat = true;
    g_config.keyRepeatStartDelay = 42;
    g_config.keyRepeatDelay = 2;
    g_config.autoBorderless = true;
    g_config.hideAnimationsInGame = true;
    g_config.limitCaptureFramerate = false;
    g_config.obsFramerate = 15;
    g_config.fpsLimit = 144;
    g_config.disableHookChaining = true;
    g_config.basicModeEnabled = true;
    g_config.fontPath = "fonts/TestFont.ttf";
    g_config.lang = "zh_CN";
    g_config.appearance.theme = "Monokai";
    g_config.guiHotkey = { VK_F8 };
    g_config.ninjabrainOverlay.enabled = false;
    g_config.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60000";

    ModeConfig mode;
    mode.id = "TestMode";
    mode.width = 800;
    mode.height = 600;
    g_config.modes.push_back(mode);

    MirrorConfig mirror;
    mirror.name = "TestMirror";
    g_config.mirrors.push_back(mirror);

    Config dst;
    ApplyProfileFields(g_config, dst);

    Expect(dst.defaultMode == "TestMode", "defaultMode should roundtrip via ApplyProfileFields.");
    Expect(dst.mirrorGammaMode == MirrorGammaMode::AssumeLinear, "mirrorGammaMode should roundtrip.");
    Expect(std::abs(dst.mouseSensitivity - 3.5f) < 0.01f, "mouseSensitivity should roundtrip.");
    Expect(dst.windowsMouseSpeed == 7, "windowsMouseSpeed should roundtrip.");
    Expect(dst.trackingSpeed == 9, "trackingSpeed should roundtrip.");
    Expect(dst.allowCursorEscape, "allowCursorEscape should roundtrip.");
    Expect(dst.confineCursor, "confineCursor should roundtrip.");
    Expect(dst.useSystemKeyRepeat, "useSystemKeyRepeat should roundtrip.");
    Expect(dst.keyRepeatStartDelay == 42, "keyRepeatStartDelay should roundtrip.");
    Expect(dst.keyRepeatDelay == 2, "keyRepeatDelay should roundtrip.");
    Expect(dst.autoBorderless == true, "autoBorderless should roundtrip.");
    Expect(dst.hideAnimationsInGame == true, "hideAnimationsInGame should roundtrip.");
    Expect(dst.limitCaptureFramerate == false, "limitCaptureFramerate should roundtrip.");
    Expect(dst.obsFramerate == 15, "obsFramerate should roundtrip.");
    Expect(dst.fpsLimit == 144, "fpsLimit should roundtrip.");
    Expect(dst.disableHookChaining, "disableHookChaining should roundtrip.");
    Expect(dst.modes.size() == g_config.modes.size(), "modes should roundtrip.");
    Expect(dst.mirrors.size() == g_config.mirrors.size(), "mirrors should roundtrip.");
    Expect(dst.basicModeEnabled, "basicModeEnabled should roundtrip.");
    Expect(dst.fontPath == "fonts/TestFont.ttf", "fontPath should roundtrip.");
    Expect(dst.lang == "zh_CN", "lang should roundtrip.");
    Expect(dst.appearance.theme == "Monokai", "appearance should roundtrip.");
    Expect(dst.guiHotkey.size() == 1 && dst.guiHotkey[0] == VK_F8, "guiHotkey should roundtrip.");
    Expect(!dst.ninjabrainOverlay.enabled, "ninjabrainOverlay should roundtrip.");
    Expect(dst.ninjabrainOverlay.apiBaseUrl == "http://127.0.0.1:60000", "ninjabrainOverlay settings should roundtrip.");

    ProfileSectionSelection mirrorsOnly;
    mirrorsOnly.modes = false;
    mirrorsOnly.images = false;
    mirrorsOnly.windowOverlays = false;
    mirrorsOnly.browserOverlays = false;
    mirrorsOnly.ninjabrainOverlay = false;
    mirrorsOnly.hotkeys = false;
    mirrorsOnly.inputsMouse = false;
    mirrorsOnly.captureWindow = false;
    mirrorsOnly.settings = false;
    mirrorsOnly.appearance = false;

    Config mirrorsOnlyDst;
    ApplyProfileFields(g_config, mirrorsOnlyDst, mirrorsOnly);

    Expect(mirrorsOnlyDst.mirrors.size() == g_config.mirrors.size(), "Selected mirror fields should copy with section filtering.");
    Expect(mirrorsOnlyDst.modes.empty(), "Unselected modes should not copy with section filtering.");
    Expect(mirrorsOnlyDst.windowOverlays.empty(), "Unselected window overlays should not copy with section filtering.");
    Expect(mirrorsOnlyDst.mouseSensitivity == 1.0f, "Unselected input/mouse settings should remain at defaults.");
    Expect(mirrorsOnlyDst.fpsLimit == Config().fpsLimit, "Unselected settings should remain at defaults.");
    Expect(mirrorsOnlyDst.basicModeEnabled == Config().basicModeEnabled, "Unselected appearance settings should remain at defaults.");
    Expect(mirrorsOnlyDst.ninjabrainOverlay.apiBaseUrl == Config().ninjabrainOverlay.apiBaseUrl,
        "Unselected Ninjabrain overlay settings should remain at defaults.");
}

void RunProfilesConfigRoundtripTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profiles_config_roundtrip");

    g_profilesConfig.activeProfile = "Custom";
    g_profilesConfig.profiles.clear();
    ProfileMetadata pm1;
    pm1.name = "Default";
    pm1.color[0] = 0.1f;
    pm1.color[1] = 0.2f;
    pm1.color[2] = 0.3f;
    pm1.sections.browserOverlays = false;
    pm1.sections.windowOverlays = false;
    pm1.sections.ninjabrainOverlay = false;
    g_profilesConfig.profiles.push_back(pm1);
    ProfileMetadata pm2;
    pm2.name = "Custom";
    pm2.color[0] = 0.9f;
    pm2.color[1] = 0.8f;
    pm2.color[2] = 0.7f;
    pm2.sections.mirrors = false;
    pm2.sections.inputsMouse = false;
    pm2.sections.appearance = false;
    g_profilesConfig.profiles.push_back(pm2);

    SaveProfilesConfig();

    g_profilesConfig = ProfilesConfig();

    const bool loaded = LoadProfilesConfig();
    Expect(loaded, "LoadProfilesConfig should succeed after SaveProfilesConfig.");
    Expect(g_profilesConfig.activeProfile == "Custom", "activeProfile should roundtrip.");
    Expect(g_profilesConfig.profiles.size() == 2, "profiles count should roundtrip.");
    Expect(g_profilesConfig.profiles[0].name == "Default", "First profile name should roundtrip.");
    Expect(std::abs(g_profilesConfig.profiles[0].color[0] - 0.1f) < 0.01f, "First profile color[0] should roundtrip.");
        Expect(!g_profilesConfig.profiles[0].sections.browserOverlays,
            "First profile browser overlay selection should roundtrip.");
        Expect(!g_profilesConfig.profiles[0].sections.windowOverlays,
            "First profile window overlay selection should roundtrip.");
        Expect(!g_profilesConfig.profiles[0].sections.ninjabrainOverlay,
            "First profile Ninjabrain overlay selection should roundtrip.");
    Expect(g_profilesConfig.profiles[1].name == "Custom", "Second profile name should roundtrip.");
    Expect(std::abs(g_profilesConfig.profiles[1].color[2] - 0.7f) < 0.01f, "Second profile color[2] should roundtrip.");
        Expect(!g_profilesConfig.profiles[1].sections.mirrors, "Second profile mirror selection should roundtrip.");
        Expect(!g_profilesConfig.profiles[1].sections.inputsMouse,
            "Second profile input/mouse selection should roundtrip.");
        Expect(!g_profilesConfig.profiles[1].sections.appearance,
            "Second profile appearance selection should roundtrip.");
}

void RunProfileNameValidationTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    Expect(!IsValidProfileName(""), "Empty name should be invalid.");
    Expect(!IsValidProfileName("a/b"), "Name with / should be invalid.");
    Expect(!IsValidProfileName("a\\b"), "Name with \\ should be invalid.");
    Expect(!IsValidProfileName("a:b"), "Name with : should be invalid.");
    Expect(!IsValidProfileName("a*b"), "Name with * should be invalid.");
    Expect(!IsValidProfileName("a?b"), "Name with ? should be invalid.");
    Expect(!IsValidProfileName("CON"), "Windows reserved name should be invalid.");
    Expect(!IsValidProfileName("nul"), "Windows reserved name (lowercase) should be invalid.");
    Expect(!IsValidProfileName(".."), "Double dot should be invalid.");
    Expect(!IsValidProfileName("a..b"), "Name containing .. should be invalid.");
    Expect(!IsValidProfileName(" leading"), "Leading space should be invalid.");
    Expect(!IsValidProfileName("trailing "), "Trailing space should be invalid.");
    Expect(!IsValidProfileName("trailing."), "Trailing dot should be invalid.");
    Expect(IsValidProfileName("Default"), "Normal name should be valid.");
    Expect(IsValidProfileName("My Profile 2"), "Name with spaces and digits should be valid.");
    Expect(IsValidProfileName("PvP-Config"), "Name with hyphen should be valid.");
}

void RunProfileKeepsOldBehaviorTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_keeps_old_behavior");
    ConfigFromToml(toml::parse(OlderVersionConfigToml()), g_config);
    g_config.keyRepeatStartDelay = -1; // Switching profiles would apply this to Windows.
    const std::set<std::string>& old = kOlderVersionConfigOldSettings;

    Expect(CreateNewProfile("Created"), "CreateNewProfile should succeed.");
    Expect(DuplicateProfile(kDefaultProfileName, "Copied"), "DuplicateProfile should succeed.");
    ProfileSectionSelection noInputs;
    noInputs.inputsMouse = noInputs.settings = false;
    const float color[3] = { 0.5f, 0.5f, 0.5f };
    SwitchProfile("Copied");
    ExpectSettingsWithOldBehavior(g_config, old, "A copied profile");
    // From now on this profile shares the FPS limit with the others that do.
    Expect(UpdateProfileMetadata("Copied", "Copied", color, noInputs), "UpdateProfileMetadata should succeed.");

    SwitchProfile("Created");
    ExpectSettingsWithOldBehavior(g_config, old, "A created profile");
    g_config.fpsLimitOnVulkan = true;
    std::set<std::string> created = old;
    created.erase("fpsLimit");
    ExpectSettingsWithOldBehavior(g_config, created, "Settings changed in the created profile");

    SwitchProfile(kDefaultProfileName);
    ExpectSettingsWithOldBehavior(g_config, old, "The default profile");
    SwitchProfile("Created");
    SaveAndReloadCurrentConfig();
    ExpectSettingsWithOldBehavior(g_config, created, "The created profile after a restart");
    SwitchProfile(kDefaultProfileName);
    SwitchProfile("Copied");
    ExpectSettingsWithOldBehavior(g_config, old, "A copied profile with shared inputs");
    SaveAndReloadCurrentConfig();
    ExpectSettingsWithOldBehavior(g_config, old, "The copied profile after a restart");
}

void RunProfileCreateDuplicateDeleteTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_create_dup_delete");

    Expect(g_profilesConfig.profiles.size() == 1, "Should start with 1 profile after LoadConfig migration.");
    Expect(g_profilesConfig.profiles[0].name == kDefaultProfileName, "First profile should be Default.");
    g_config.defaultMode = "CurrentProfileMode";

    const bool created = CreateNewProfile("Second");
    Expect(created, "CreateNewProfile should succeed.");
    Expect(g_profilesConfig.profiles.size() == 2, "Should have 2 profiles after create.");

    SwitchProfile("Second");
    Expect(g_config.defaultMode == "CurrentProfileMode",
        "CreateNewProfile should seed the new profile from the current merged config so switching is non-destructive.");

    g_configIsDirty.store(true, std::memory_order_release);
    SaveConfigImmediate();

    std::ifstream configIn(GetCurrentConfigPath(), std::ios::binary);
    Expect(configIn.is_open(), "Saved config.toml should remain readable after switching to a new profile.");
    std::ostringstream configBuffer;
    configBuffer << configIn.rdbuf();
    const std::string savedConfigToml = configBuffer.str();
    Expect(savedConfigToml.find("\nmode = []") == std::string::npos && savedConfigToml.rfind("mode = []", 0) != 0,
           "Saving with an active profile should not emit an empty top-level mode array assignment.");

    SwitchProfile(kDefaultProfileName);

    const bool dupCreated = CreateNewProfile("Second");
    Expect(!dupCreated, "CreateNewProfile with duplicate name should fail.");
    Expect(g_profilesConfig.profiles.size() == 2, "Profile count should not change on duplicate create.");

    const bool duped = DuplicateProfile("Second", "Third");
    Expect(duped, "DuplicateProfile should succeed.");
    Expect(g_profilesConfig.profiles.size() == 3, "Should have 3 profiles after duplicate.");

    const bool dupDuped = DuplicateProfile("Second", "Third");
    Expect(!dupDuped, "DuplicateProfile with existing dest name should fail.");

    g_profilesConfig.activeProfile = "Second";
    DeleteProfile(kDefaultProfileName);
    Expect(g_profilesConfig.profiles.size() == 2, "Should have 2 profiles after delete (not active).");

    const bool invalidCreated = CreateNewProfile("a/b");
    Expect(!invalidCreated, "CreateNewProfile with invalid name should fail.");
}

void RunProfileMigrateTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("profile_migrate");
    ResetGlobalTestState(root);
    g_profilesConfig = ProfilesConfig();

    g_config.defaultMode = "MigrateTest";
    g_config.mouseSensitivity = 5.0f;

    const bool migrated = MigrateToProfiles();
    Expect(migrated, "MigrateToProfiles should succeed on first call.");
    Expect(g_profilesConfig.profiles.size() == 1, "Should have 1 profile after migration.");
    Expect(g_profilesConfig.activeProfile == kDefaultProfileName, "Active profile should be Default.");

    const std::wstring profilePath = g_toolscreenPath + L"\\profiles\\" + Utf8ToWide(std::string(kDefaultProfileName)) + L".toml";
    Expect(std::filesystem::exists(profilePath), "Default profile file should exist on disk.");

    const bool migratedAgain = MigrateToProfiles();
    Expect(!migratedAgain, "MigrateToProfiles should return false if profiles dir already exists.");
}

void RunProfileDeleteGuardsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_delete_guards");

    MigrateToProfiles();
    LoadProfilesConfig();

    Expect(g_profilesConfig.profiles.size() == 1, "Should start with 1 profile.");
    DeleteProfile(kDefaultProfileName);
    Expect(g_profilesConfig.profiles.size() == 1, "Should not delete last profile.");

    CreateNewProfile("Other");
    g_profilesConfig.activeProfile = kDefaultProfileName;
    DeleteProfile(kDefaultProfileName);
    Expect(g_profilesConfig.profiles.size() == 2, "Should not delete active profile.");

    DeleteProfile("Other");
    Expect(g_profilesConfig.profiles.size() == 1, "Should delete non-active profile.");
}

void RunProfileRenameTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_rename");

    MigrateToProfiles();
    LoadProfilesConfig();
    CreateNewProfile("OldName");

    g_profilesConfig.activeProfile = "OldName";
    const bool renamed = RenameProfile("OldName", "NewName");
    Expect(renamed, "RenameProfile should succeed.");
    Expect(g_profilesConfig.activeProfile == "NewName", "Active profile should be updated after rename.");

    bool found = false;
    for (const auto& pm : g_profilesConfig.profiles) {
        if (pm.name == "NewName") {
            found = true;
            break;
        }
    }
    Expect(found, "Renamed profile should exist in metadata.");

    const float renamedColor[3] = { 0.25f, 0.5f, 0.75f };
    ProfileSectionSelection renamedSections;
    renamedSections.browserOverlays = false;
    renamedSections.captureWindow = false;
    renamedSections.settings = false;
    const bool updated = UpdateProfileMetadata("NewName", "newname", renamedColor, renamedSections);
    Expect(updated, "UpdateProfileMetadata should allow case-only rename, color changes, and section updates.");
    Expect(g_profilesConfig.activeProfile == "newname", "Active profile should follow case-only rename updates.");

    bool foundUpdated = false;
    for (const auto& pm : g_profilesConfig.profiles) {
        if (pm.name == "newname") {
            foundUpdated = true;
            Expect(std::abs(pm.color[0] - renamedColor[0]) < 0.01f, "Updated profile color[0] should persist.");
            Expect(std::abs(pm.color[1] - renamedColor[1]) < 0.01f, "Updated profile color[1] should persist.");
            Expect(std::abs(pm.color[2] - renamedColor[2]) < 0.01f, "Updated profile color[2] should persist.");
            Expect(!pm.sections.browserOverlays, "Updated profile browser overlay selection should persist.");
            Expect(!pm.sections.captureWindow, "Updated profile capture/window selection should persist.");
            Expect(!pm.sections.settings, "Updated profile settings selection should persist.");
            break;
        }
    }
    Expect(foundUpdated, "Updated profile should exist after case-only rename.");

    const bool dupRename = RenameProfile("newname", kDefaultProfileName);
    Expect(!dupRename, "Rename to existing name should fail.");

    const bool invalidRename = RenameProfile("newname", "a/b");
    Expect(!invalidRename, "Rename to invalid name should fail.");
}

    void RunProfileSelectiveSwitchSharedFallbackTest(TestRunMode runMode = TestRunMode::Automated) {
        (void)runMode;
        ResetProfileTestState("profile_selective_switch_shared_fallback");

        auto setSingleMirror = [](const std::string& name) {
         g_config.mirrors.clear();
         MirrorConfig mirror;
         mirror.name = name;
         g_config.mirrors.push_back(mirror);
        };

        auto setSingleWindowOverlay = [](const std::string& name) {
         g_config.windowOverlays.clear();
         WindowOverlayConfig overlay;
         overlay.name = name;
         overlay.windowTitle = name;
         g_config.windowOverlays.push_back(overlay);
        };

        setSingleMirror("MirrorA");
        setSingleWindowOverlay("SharedOverlayA");
        g_config.ninjabrainOverlay.enabled = false;
        g_config.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:52533";

        const float defaultColor[3] = { kDefaultProfileColor[0], kDefaultProfileColor[1], kDefaultProfileColor[2] };
        ProfileSectionSelection mirrorsOnly;
        mirrorsOnly.modes = false;
        mirrorsOnly.images = false;
        mirrorsOnly.windowOverlays = false;
        mirrorsOnly.browserOverlays = false;
        mirrorsOnly.ninjabrainOverlay = false;
        mirrorsOnly.hotkeys = false;
        mirrorsOnly.inputsMouse = false;
        mirrorsOnly.captureWindow = false;
        mirrorsOnly.settings = false;
        mirrorsOnly.appearance = false;
        Expect(UpdateProfileMetadata(kDefaultProfileName, kDefaultProfileName, defaultColor, mirrorsOnly),
            "Default profile should support narrowing its override sections.");
        Expect(g_sharedConfig.windowOverlays.size() == 1 && g_sharedConfig.windowOverlays[0].name == "SharedOverlayA",
            "Unselected window overlays should move into the shared config.");
        Expect(!g_sharedConfig.ninjabrainOverlay.enabled,
            "Unselected Ninjabrain overlay settings should stay in the shared config.");

        Expect(CreateNewProfile("OverlayOnly"), "CreateNewProfile should create the selective overlay profile.");
        SwitchProfile("OverlayOnly");

        setSingleMirror("MirrorSharedB");
        setSingleWindowOverlay("OverlayB");
        g_config.ninjabrainOverlay.enabled = true;
        g_config.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60000";

        const float overlayColor[3] = { 0.6f, 0.7f, 0.8f };
        ProfileSectionSelection overlayOnly;
        overlayOnly.modes = false;
        overlayOnly.mirrors = false;
        overlayOnly.images = false;
        overlayOnly.windowOverlays = true;
        overlayOnly.browserOverlays = false;
        overlayOnly.ninjabrainOverlay = true;
        overlayOnly.hotkeys = false;
        overlayOnly.inputsMouse = false;
        overlayOnly.captureWindow = false;
        overlayOnly.settings = false;
        overlayOnly.appearance = false;
        Expect(UpdateProfileMetadata("OverlayOnly", "OverlayOnly", overlayColor, overlayOnly),
            "Overlay-only profile should support selective overlay overrides.");

        Expect(g_sharedConfig.mirrors.size() == 1 && g_sharedConfig.mirrors[0].name == "MirrorSharedB",
            "Mirrors excluded from the active profile should remain in the shared config.");
        Expect(g_sharedConfig.windowOverlays.size() == 1 && g_sharedConfig.windowOverlays[0].name == "SharedOverlayA",
            "Window overlays still owned by the active profile should keep their shared fallback values.");
        Expect(!g_sharedConfig.ninjabrainOverlay.enabled,
            "Shared Ninjabrain overlay settings should remain untouched when the active profile owns them.");

        SwitchProfile(kDefaultProfileName);
        Expect(g_config.mirrors.size() == 1 && g_config.mirrors[0].name == "MirrorA",
            "Switching back to the mirrors-only profile should restore its mirror override.");
        Expect(g_config.windowOverlays.size() == 1 && g_config.windowOverlays[0].name == "SharedOverlayA",
            "Switching back to the mirrors-only profile should keep shared window overlays.");
        Expect(!g_config.ninjabrainOverlay.enabled,
            "Switching back to the mirrors-only profile should keep shared Ninjabrain overlay settings.");

        SwitchProfile("OverlayOnly");
        Expect(g_config.mirrors.size() == 1 && g_config.mirrors[0].name == "MirrorSharedB",
            "Switching to the overlay-only profile should fall back to shared mirrors.");
        Expect(g_config.windowOverlays.size() == 1 && g_config.windowOverlays[0].name == "OverlayB",
            "Switching to the overlay-only profile should apply its window overlay override.");
        Expect(g_config.ninjabrainOverlay.enabled, "Switching to the overlay-only profile should apply its Ninjabrain override.");
        Expect(g_config.ninjabrainOverlay.apiBaseUrl == "http://127.0.0.1:60000",
            "Switching to the overlay-only profile should restore its Ninjabrain overlay settings.");

        auto loadProfileSnapshot = [](const std::string& profileName) {
            Config snapshot;
            const std::wstring profilePath = g_toolscreenPath + L"\\profiles\\" + Utf8ToWide(profileName) + L".toml";
            Expect(LoadConfigFromTomlFile(profilePath, snapshot),
                "Profile TOML should remain loadable for '" + profileName + "'.");
            return snapshot;
        };

        Config defaultProfileSnapshot = loadProfileSnapshot(kDefaultProfileName);
        Expect(defaultProfileSnapshot.modes.empty(),
            "Mirrors-only profile TOML should not persist mode overrides.");
        Expect(defaultProfileSnapshot.mirrors.size() == 1 && defaultProfileSnapshot.mirrors[0].name == "MirrorA",
            "Mirrors-only profile TOML should persist its mirror override.");
        Expect(defaultProfileSnapshot.windowOverlays.empty(),
            "Mirrors-only profile TOML should not persist shared window overlays.");

        Config overlayProfileSnapshot = loadProfileSnapshot("OverlayOnly");
        Expect(overlayProfileSnapshot.mirrors.empty(),
            "Overlay-only profile TOML should not persist shared mirrors.");
        Expect(overlayProfileSnapshot.windowOverlays.size() == 1 && overlayProfileSnapshot.windowOverlays[0].name == "OverlayB",
            "Overlay-only profile TOML should persist its window overlay override.");
        Expect(overlayProfileSnapshot.ninjabrainOverlay.enabled,
            "Overlay-only profile TOML should persist its Ninjabrain overlay override.");
        Expect(overlayProfileSnapshot.ninjabrainOverlay.apiBaseUrl == "http://127.0.0.1:60000",
            "Overlay-only profile TOML should persist its Ninjabrain overlay settings.");

        SaveConfigImmediate();

        Config diskConfig;
        Expect(LoadConfigFromTomlFile(GetCurrentConfigPath().wstring(), diskConfig), "Shared config TOML should remain loadable.");
        Expect(diskConfig.mirrors.size() == 1 && diskConfig.mirrors[0].name == "MirrorSharedB",
            "config.toml should persist shared mirror values rather than the active profile override.");
        Expect(diskConfig.windowOverlays.size() == 1 && diskConfig.windowOverlays[0].name == "SharedOverlayA",
            "config.toml should persist shared window overlay values.");
        Expect(!diskConfig.ninjabrainOverlay.enabled,
            "config.toml should persist shared Ninjabrain overlay values.");

        ReloadConfigFromDisk();
        Expect(g_profilesConfig.activeProfile == "OverlayOnly", "Reload should preserve the active profile.");
        Expect(g_config.mirrors.size() == 1 && g_config.mirrors[0].name == "MirrorSharedB",
            "Reload should keep shared mirrors visible in the overlay-only profile.");
        Expect(g_config.windowOverlays.size() == 1 && g_config.windowOverlays[0].name == "OverlayB",
            "Reload should restore the overlay-only profile window overlay override.");
        Expect(g_config.ninjabrainOverlay.enabled,
            "Reload should restore the overlay-only profile Ninjabrain overlay override.");

        SwitchProfile(kDefaultProfileName);
        Expect(g_config.mirrors.size() == 1 && g_config.mirrors[0].name == "MirrorA",
            "Switching after reload should still restore the mirrors-only profile override.");
        Expect(g_config.windowOverlays.size() == 1 && g_config.windowOverlays[0].name == "SharedOverlayA",
            "Switching after reload should still use shared window overlays for the mirrors-only profile.");
        Expect(!g_config.ninjabrainOverlay.enabled,
            "Switching after reload should still use shared Ninjabrain overlay settings for the mirrors-only profile.");
    }

void RunProfileCaseInsensitiveCollisionTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_case_insensitive_collisions");

    Expect(!CreateNewProfile("default"), "CreateNewProfile should reject names that collide by case with an existing profile.");
    Expect(CreateNewProfile("Alpha"), "CreateNewProfile should allow a new unique profile.");
    Expect(!DuplicateProfile(kDefaultProfileName, "alpha"), "DuplicateProfile should reject case-insensitive destination collisions.");
    Expect(!RenameProfile(kDefaultProfileName, "ALPHA"), "RenameProfile should reject case-insensitive collisions with another profile.");

    // Windows also ignores the case of accented letters, so these two names share one file.
    const std::string upper = "\xC3\x89t\xC3\xA9";
    const std::string lower = "\xC3\xA9t\xC3\xA9";
    Expect(CreateNewProfile(upper), "CreateNewProfile should allow accented names.");
    Expect(!CreateNewProfile(lower), "CreateNewProfile should reject an accented name that differs only by case.");
    Expect(!RenameProfile("Alpha", lower), "RenameProfile should not replace a profile whose accented name differs only by case.");
    SwitchProfile(upper);
    Expect(RenameProfile(upper, lower), "A profile should be able to change the case of its own accented name.");
    g_config.fpsLimit = 71;
    SaveAndReloadCurrentConfig();
    Expect(g_profilesConfig.profiles.size() == 3 && g_profilesConfig.activeProfile == lower, "The renamed profile should stay active.");
    Expect(g_config.fpsLimit == 71, "The renamed profile should keep saving.");
}

void RunProfileRecoverMissingMetadataTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_recover_missing_metadata");

    Expect(CreateNewProfile("Second"), "CreateNewProfile should succeed before metadata recovery test.");
    const std::filesystem::path metadataPath = GetProfilesMetadataPathForTests();
    Expect(std::filesystem::exists(metadataPath), "profiles.toml should exist before removal.");
    std::filesystem::remove(metadataPath);
    Expect(!std::filesystem::exists(metadataPath), "profiles.toml should be removed before recovery load.");

    g_profilesConfig = ProfilesConfig();
    LoadConfig();
    ExpectConfigLoadSucceeded("profile_recover_missing_metadata reload");

    Expect(std::filesystem::exists(metadataPath), "LoadConfig should rebuild missing profiles metadata.");
    Expect(g_profilesConfig.profiles.size() == 2, "Recovered metadata should include both on-disk profiles.");

    bool foundDefault = false;
    bool foundSecond = false;
    for (const auto& pm : g_profilesConfig.profiles) {
        if (pm.name == kDefaultProfileName) foundDefault = true;
        if (pm.name == "Second") foundSecond = true;
    }
    Expect(foundDefault, "Recovered metadata should include the Default profile.");
    Expect(foundSecond, "Recovered metadata should include the additional profile.");
    Expect(g_profilesConfig.activeProfile == kDefaultProfileName, "Recovered metadata should fall back to the Default active profile.");
}

void RunProfileWriteProtectedFileTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_write_protected_file");
    Expect(CreateNewProfile("Locked"), "CreateNewProfile should create the profile under test.");
    for (auto& profile : g_profilesConfig.profiles) {
        if (profile.name == "Locked") { profile.sections.hotkeys = false; }
    }
    SaveProfilesConfig();

    // As an older version left it: the sections are in profiles.toml only.
    const std::filesystem::path path = GetProfilesDirectoryForTests() / "Locked.toml";
    WriteRawBytesToDisk(path, "fpsLimit = 77\n");
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);
    const ULONGLONG start = GetTickCount64();
    LoadConfig();
    const ULONGLONG elapsed = GetTickCount64() - start;
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    ExpectConfigLoadSucceeded("profile_write_protected_file");
    Expect(ReadRawBytesFromDisk(path) == "fpsLimit = 77\n", "A write-protected profile should stay as it is.");
    Expect(elapsed < 250, "A write-protected profile should not hold up the start of the game, but took " + std::to_string(elapsed) + " ms.");
    const auto locked = [] {
        return std::find_if(g_profilesConfig.profiles.begin(), g_profilesConfig.profiles.end(),
                            [](const ProfileMetadata& profile) { return profile.name == "Locked"; });
    };
    Expect(locked() != g_profilesConfig.profiles.end() && !locked()->sections.hotkeys, "The profile should keep its list of sections.");

    LoadConfig();
    Expect(ReadRawBytesFromDisk(path).find("profileSections") != std::string::npos, "An unlocked profile should get its list of sections.");
    Expect(!locked()->sections.hotkeys, "The list of sections should not change when the profile file gets it.");
}

void RunProfileRecoverDamagedProfileFileTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_recover_damaged_profile_file");
    ClearConfigRecoveryNotices();

    Expect(CreateNewProfile("Recoverable"), "CreateNewProfile should create the profile under test.");
    Config first = g_config;
    first.fpsLimit = 77;
    Expect(SaveProfileSnapshot("Recoverable", first), "First profile save should succeed.");
    Config second = g_config;
    second.fpsLimit = 88;
    Expect(SaveProfileSnapshot("Recoverable", second), "Second profile save should succeed.");

    const std::filesystem::path profilePath = GetProfilesDirectoryForTests() / "Recoverable.toml";
    Expect(std::filesystem::exists(profilePath.wstring() + L".bak"), "Saving over a profile should keep its previous version as .bak.");
    {
        std::ofstream out(profilePath, std::ios::binary | std::ios::trunc);
        out << "[[modes]\nid = ";
    }

    Expect(LoadProfile("Recoverable"), "LoadProfile should restore a damaged profile from its .bak.");
    Expect(g_config.fpsLimit == 77, "The restored profile should carry the values from its last good save.");
    Expect(LoadProfileConfigForTests("Recoverable").fpsLimit == 77, "The restored profile should be written back to disk.");

    const std::vector<ConfigRecoveryNotice> notices = GetConfigRecoveryNotices();
    Expect(notices.size() == 1 && notices[0].restoredFrom == "Recoverable.toml.bak",
           "Restoring a profile should record a notice naming its backup.");
    ClearConfigRecoveryNotices();
}

void RunProfileRecoverDamagedMetadataTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_recover_damaged_metadata");
    ClearConfigRecoveryNotices();

    Expect(CreateNewProfile("Colored"), "CreateNewProfile should create the colored profile.");
    const float color[3] = { 0.25f, 0.5f, 0.75f };
    Expect(UpdateProfileMetadata("Colored", "Colored", color, ProfileSectionSelection{}),
           "UpdateProfileMetadata should store the profile color.");
    Expect(CreateNewProfile("Later"), "CreateNewProfile should rewrite profiles.toml after the colored save.");

    const std::filesystem::path metadataPath = GetProfilesMetadataPathForTests();
    {
        std::ofstream out(metadataPath, std::ios::binary | std::ios::trunc);
        out << std::string(64, '\0');
    }

    g_profilesConfig = ProfilesConfig();
    LoadConfig();
    ExpectConfigLoadSucceeded("profile_recover_damaged_metadata reload");

    bool foundColored = false;
    for (const auto& pm : g_profilesConfig.profiles) {
        if (pm.name == "Colored") {
            foundColored = true;
            Expect(pm.color[0] == color[0] && pm.color[1] == color[1] && pm.color[2] == color[2],
                   "Profile colors should survive a damaged profiles.toml through its .bak.");
        }
    }
    Expect(foundColored, "The colored profile should still be tracked after recovery.");
    ExpectProfilesMetadataMatchesDisk({ kDefaultProfileName, "Colored", "Later" }, "profile_recover_damaged_metadata");
    ClearConfigRecoveryNotices();
}

void RunProfileBackupFollowsRenameAndDeleteTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_backup_follows_rename_and_delete");

    Expect(CreateNewProfile("Before"), "CreateNewProfile should create the profile to rename.");
    Expect(SaveProfileSnapshot("Before", g_config), "A second save should produce a .bak for the profile.");
    Config changed = g_config;
    changed.fpsLimit = 42;
    Expect(SaveProfileSnapshot("Before", changed), "A changed save should keep the previous version as .bak.");

    const std::filesystem::path profilesDir = GetProfilesDirectoryForTests();
    Expect(std::filesystem::exists(profilesDir / "Before.toml.bak"), "The profile should have a .bak before renaming.");

    Expect(RenameProfile("Before", "After"), "RenameProfile should succeed.");
    Expect(!std::filesystem::exists(profilesDir / "Before.toml.bak"), "Renaming should not leave the old .bak behind.");
    Expect(std::filesystem::exists(profilesDir / "After.toml.bak"), "Renaming should carry the .bak to the new name.");

    DeleteProfile("After");
    Expect(!std::filesystem::exists(profilesDir / "After.toml.bak"), "Deleting a profile should remove its .bak.");

    Expect(CreateNewProfile("Active"), "CreateNewProfile should create the profile to rename while it is active.");
    SwitchProfile("Active");
    for (const int fps : { 11, 12 }) {
        g_config.fpsLimit = fps;
        g_configIsDirty = true;
        SaveConfigImmediate();
    }
    g_config.fpsLimit = 13;
    ProfileSectionSelection sections;
    sections.browserOverlays = false;
    const float color[3] = { 0.25f, 0.5f, 0.75f };
    Expect(UpdateProfileMetadata("Active", "Renamed", color, sections), "Renaming with other sections should succeed.");
    Expect(LoadProfileConfigForTests("Renamed").fpsLimit == 13, "The renamed profile should hold the current settings.");
    Config backup;
    Expect(LoadConfigFromTomlFile((profilesDir / "Renamed.toml.bak").wstring(), backup), "The renamed profile's .bak should load.");
    Expect(backup.fpsLimit == 12, "The .bak should be the version from before the rename, not an older one.");
}

HANDLE LockFileForTests(const std::filesystem::path& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Expect(file != INVALID_HANDLE_VALUE, "The test should be able to lock " + path.string() + ".");
    return file;
}

void RunProfileUnloadedFileKeptTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_unloaded_file_kept");
    const std::filesystem::path profilesDir = GetProfilesDirectoryForTests();
    const std::string typo = "fpsLimit = 77\nfontPath = \n";
    auto breakProfile = [&](const std::string& name) {
        std::filesystem::remove(profilesDir / (name + ".toml.bak"));
        WriteRawBytesToDisk(profilesDir / (name + ".toml"), typo);
        ClearConfigRecoveryNotices();
        ReloadConfigFromDisk();
        ExpectConfigLoadSucceeded("profile_unloaded_file_kept reload");
        const std::vector<ConfigRecoveryNotice> notices = GetConfigRecoveryNotices();
        Expect(notices.size() == 1 && notices[0].restoredFrom.empty() && notices[0].movedAsideAs.empty(),
               "A profile that could not be loaded should be reported.");
        Expect(ReadRawBytesFromDisk(profilesDir / (name + ".toml")) == typo, "Loading should leave the broken profile in place.");
    };
    auto expectCopies = [&](const std::string& name, size_t count) {
        const std::vector<std::string> copies = FileNamesWithPrefix(profilesDir, name + ".toml.corrupt-");
        Expect(copies.size() == count, "Expected " + std::to_string(count) + " copies of the broken profile " + name + ".");
        for (const std::string& copy : copies) {
            Expect(ReadRawBytesFromDisk(profilesDir / copy) == typo, "The copy should hold the original text.");
        }
    };
    auto save = [](int fps) {
        g_config.fpsLimit = fps;
        g_configIsDirty = true;
        SaveConfigImmediate();
    };

    breakProfile("Default");
    const HANDLE locked = LockFileForTests(profilesDir / "Default.toml");
    save(81);
    CloseHandle(locked);
    Expect(g_configIsDirty.load() && ReadRawBytesFromDisk(profilesDir / "Default.toml") == typo,
           "Without a copy the broken profile should not be replaced.");
    save(82);
    save(83);
    expectCopies("Default", 1);
    ReloadConfigFromDisk();
    Expect(g_config.fpsLimit == 83, "Edits made without the profile should be saved.");

    // Switching away without an edit leaves the file for the user to fix.
    Expect(CreateNewProfile("Other"), "CreateNewProfile should create the second profile.");
    breakProfile("Default");
    g_configIsDirty = false;
    SwitchProfile("Other");
    Expect(ReadRawBytesFromDisk(profilesDir / "Default.toml") == typo, "Switching without an edit should not replace the broken profile.");
    expectCopies("Default", 1);

    breakProfile("Other");
    Expect(RenameProfile("Other", "Renamed"), "A profile that could not be loaded should still be renamable.");
    save(84);
    expectCopies("Renamed", 1);
    Expect(LoadProfileConfigForTests("Renamed").fpsLimit == 84, "The renamed profile should be saved.");
    ClearConfigRecoveryNotices();
}

void RunProfileDirectoryCannotBeCreatedTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_directory_cannot_be_created");
    const std::filesystem::path profilesDir = GetProfilesDirectoryForTests();
    std::filesystem::remove_all(profilesDir);
    WriteRawBytesToDisk(profilesDir, "not a folder");

    for (const int fps : { 71, 72 }) {
        // The second round also has no profiles.toml.
        if (fps == 72) { std::filesystem::remove(GetProfilesMetadataPathForTests()); }
        g_profilesConfig = ProfilesConfig();
        ReloadConfigFromDisk();
        ExpectConfigLoadSucceeded("profile_directory_cannot_be_created");
        g_config.fpsLimit = fps;
        SaveAndReloadCurrentConfig();
        ExpectConfigLoadSucceeded("profile_directory_cannot_be_created reload");
        Expect(g_config.fpsLimit == fps, "Without a profiles folder the settings should be kept in config.toml.");
        Expect(!CreateNewProfile("Other"), "Creating a profile without a profiles folder should fail.");
    }

    std::filesystem::remove(profilesDir);
    ReloadConfigFromDisk();
    Expect(g_config.fpsLimit == 72 && g_profilesConfig.profiles.size() == 1, "The settings should move to a profile once the folder works.");
}

void RunProfileSeedFromOldConfigMigratesOnceTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("profile_seed_from_old_config_migrates_once");
    ResetGlobalTestState(root);
    g_profilesConfig = ProfilesConfig();
    std::filesystem::create_directories(root / "profiles");
    WriteRawConfigTomlToDisk("configVersion = 4\ndefaultMode = \"Fullscreen\"\n[[windowOverlay]]\nname = \"Old\"\ncrop_top = 10\n");

    for (int load = 0; load < 2; ++load) {
        ReloadConfigFromDisk();
        ExpectConfigLoadSucceeded("profile_seed_from_old_config_migrates_once");
        Expect(FindWindowOverlayOrThrow("Old").crop_top == 20, "The old crop should be converted exactly once.");
    }
}

void RunProfileActiveFileRemovedTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_active_file_removed");
    Expect(CreateNewProfile("Second") && CreateNewProfile("Third"), "CreateNewProfile should create the other profiles.");

    SwitchProfile("Second");
    std::filesystem::remove(GetProfilesDirectoryForTests() / "Second.toml");
    std::filesystem::remove(GetProfilesDirectoryForTests() / "Second.toml.bak");
    ReloadConfigFromDisk();
    Expect(g_profilesConfig.activeProfile == kDefaultProfileName, "Default should take over when the active profile's file is gone.");
    g_config.fpsLimit = 71;
    SaveAndReloadCurrentConfig();
    Expect(g_config.fpsLimit == 71, "Edits should be saved after another profile took over.");
    ExpectProfilesMetadataMatchesDisk({ kDefaultProfileName, "Third" }, "profile_active_file_removed");

    SwitchProfile("Third");
    std::erase_if(g_profilesConfig.profiles, [](const ProfileMetadata& pm) { return pm.name == "Third"; });
    SaveProfilesConfig();
    ReloadConfigFromDisk();
    Expect(g_profilesConfig.activeProfile == "Third", "A profile with a file should stay active when profiles.toml does not list it.");
}

void RunProfileSaveFailureKeepsDirtyTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_save_failure_keeps_dirty");
    g_config.fpsLimit = 71;
    g_configIsDirty = true;
    const HANDLE locked = LockFileForTests(GetProfilesDirectoryForTests() / "Default.toml");
    SaveConfigImmediate();
    CloseHandle(locked);
    Expect(g_configIsDirty.load(), "A profile that could not be written should be saved again later.");
    SaveConfigImmediate();
    Expect(!g_configIsDirty.load() && LoadProfileConfigForTests(kDefaultProfileName).fpsLimit == 71, "The next save should write the profile.");
}

void RunProfileExitSaveIgnoresHeldLockTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_exit_save_ignores_held_lock");
    std::atomic<bool> held{ false };
    std::atomic<bool> release{ false };
    std::thread holder([&]() {
        const auto lock = LockProfilesForTest();
        held = true;
        // The time limit makes a save that waits for the lock fail instead of hanging.
        for (int i = 0; i < 300 && !release; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        held = false;
    });
    while (!held) { std::this_thread::yield(); }

    g_config.fpsLimit = 71;
    g_configIsDirty = true;
    SaveConfigImmediate(true);
    const bool savedWhileHeld = held.load();
    release = true;
    holder.join();
    Expect(savedWhileHeld, "The exit save should not wait for a lock whose thread is gone.");
    Expect(LoadProfileConfigForTests(kDefaultProfileName).fpsLimit == 71, "The exit save should still write the profile.");
}

void RunProfileSwitchWaitsForBackgroundSaveTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_waits_for_background_save");
    Expect(CreateNewProfile("Other"), "CreateNewProfile should create the second profile.");

    std::atomic<bool> saveFinished{ false };
    SetConfigSavingForTest(true);
    std::thread save([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        saveFinished = true;
        // A failed background save marks the config as changed again.
        g_configIsDirty = true;
        SetConfigSavingForTest(false);
    });
    g_configIsDirty = false;
    SwitchProfile("Other");
    const bool waited = saveFinished.load();
    save.join();
    Expect(waited && g_profilesConfig.activeProfile == "Other", "Switching should wait for a running save.");
    Expect(g_configIsDirty.load(), "Switching should not drop the retry of a failed save.");

    g_config.fpsLimit = 71;
    SetConfigSavingForTest(true);
    SwitchProfile(kDefaultProfileName);
    SetConfigSavingForTest(false);
    Expect(g_profilesConfig.activeProfile == "Other" && g_config.fpsLimit == 71 && g_configIsDirty.load(),
           "A switch that cannot wait any longer should leave the profile and its edits alone.");
}

void RunProfileSwitchAppliesRuntimeStateTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    ResetProfileTestState("profile_switch_applies_runtime_state");
    g_showGui = false;
    g_config.keyRebinds.rebinds = { MakeEnabledRebind(VK_LCONTROL, 'Z') };
    g_config.keyRebinds.enabled = true;
    g_config.eyezoom.textFontSize = 37;
    Expect(CreateNewProfile("Rebinds"), "CreateNewProfile should create the second profile.");
    g_config.keyRebinds.enabled = false;
    g_config.eyezoom.textFontSize = 21;
    SetOverlayTextFontSize(21);
    PublishConfigSnapshot();
    g_tempSensitivityOverride.active = true;

    ScopedRebindMessageCapture capture(window.hwnd());
    auto pressControl = [&]() {
        return HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_CONTROL, BuildTestKeyboardMessageLParam(VK_LCONTROL, true)).consumed;
    };
    auto countKeyUps = [&](WPARAM vk) {
        return std::count_if(capture.messages.begin(), capture.messages.end(),
                             [&](const CapturedWindowMessage& message) { return message.message == WM_KEYUP && message.wParam == vk; });
    };

    Expect(!pressControl(), "The key should reach the game while rebinds are off.");
    SwitchProfile("Rebinds");
    Expect(countKeyUps(VK_CONTROL) == 1, "Switching to a profile with rebinds should release the held source key.");
    Expect(GetOverlayTextFontSize() == 37.0f, "Switching profiles should apply the EyeZoom text size.");
    Expect(!g_tempSensitivityOverride.active, "Switching profiles should end the old profile's temporary sensitivity.");

    Expect(pressControl(), "The key should be rebound in the new profile.");
    capture.Clear();
    SwitchProfile(kDefaultProfileName);
    Expect(countKeyUps('Z') == 1, "Switching to a profile without rebinds should release the held output key.");
}

ProfileSectionSelection MakeMirrorsOnlySections() {
    ProfileSectionSelection sections;
    sections.modes = false;
    sections.images = false;
    sections.windowOverlays = false;
    sections.browserOverlays = false;
    sections.ninjabrainOverlay = false;
    sections.hotkeys = false;
    sections.inputsMouse = false;
    sections.captureWindow = false;
    sections.settings = false;
    sections.appearance = false;
    return sections;
}

const ProfileMetadata& FindProfileMetadataOrThrow(const std::string& name) {
    for (const auto& pm : g_profilesConfig.profiles) {
        if (pm.name == name) { return pm; }
    }
    throw std::runtime_error("Missing profile metadata for '" + name + "'.");
}

// Leaves Default active and "Partial" owning only its mirrors, with a shared fpsLimit of 123.
void CreateMirrorsOnlyProfileForTests() {
    g_config.fpsLimit = 123;
    const float color[3] = { 0.25f, 0.5f, 0.75f };
    Expect(CreateNewProfile("Partial"), "CreateNewProfile should create the partial profile.");
    ProfileSectionSelection noSettings;
    noSettings.settings = false;
    Expect(UpdateProfileMetadata(kDefaultProfileName, kDefaultProfileName, color, noSettings),
           "Default should be able to share its settings section.");
    SwitchProfile("Partial");
    Expect(UpdateProfileMetadata("Partial", "Partial", color, MakeMirrorsOnlySections()),
           "UpdateProfileMetadata should narrow the partial profile.");
    SwitchProfile(kDefaultProfileName);
    g_configIsDirty = true;
    SaveConfigImmediate();
}

void ExpectPartialProfileKeepsSharedSettings(const std::string& context) {
    Expect(FindProfileMetadataOrThrow("Partial").sections == MakeMirrorsOnlySections(),
           context + ": the partial profile should keep its section selection.");
    SwitchProfile("Partial");
    Expect(g_config.fpsLimit == 123, context + ": shared settings should not be replaced by the profile file's defaults.");
    Expect(!g_config.modes.empty(), context + ": shared modes should not be replaced by the profile file's empty list.");
}

void RunProfileSectionsSurviveDroppedMetadataTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_sections_survive_dropped_metadata");
    CreateMirrorsOnlyProfileForTests();

    // Another instance rewrote profiles.toml without the partial profile.
    std::erase_if(g_profilesConfig.profiles, [](const ProfileMetadata& pm) { return pm.name == "Partial"; });
    SaveProfilesConfig();

    ReloadConfigFromDisk();
    ExpectConfigLoadSucceeded("profile_sections_survive_dropped_metadata reload");
    ExpectPartialProfileKeepsSharedSettings("dropped metadata");
}

void RunProfileSectionsRecordedForOlderFilesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_sections_recorded_for_older_files");
    CreateMirrorsOnlyProfileForTests();

    // Older versions wrote the profile file without its section list.
    const std::filesystem::path profilePath = GetProfilesDirectoryForTests() / "Partial.toml";
    Expect(SaveConfigToTomlFile(LoadProfileConfigForTests("Partial"), profilePath.wstring()),
           "Rewriting the profile in the older format should succeed.");
    ReloadConfigFromDisk();

    std::erase_if(g_profilesConfig.profiles, [](const ProfileMetadata& pm) { return pm.name == "Partial"; });
    SaveProfilesConfig();
    ReloadConfigFromDisk();
    ExpectPartialProfileKeepsSharedSettings("older profile file");
}

void RunProfileLockedMetadataKeptTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_locked_metadata_kept");
    CreateMirrorsOnlyProfileForTests();
    SwitchProfile("Partial");

    auto readMetadata = []() {
        std::ifstream in(GetProfilesMetadataPathForTests(), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string before = readMetadata();

    auto reloadWithLockedMetadata = [&]() {
        // Readers are refused, but the file can still be replaced, so only Toolscreen's own check protects it.
        const HANDLE locked = CreateFileW(GetProfilesMetadataPathForTests().c_str(), GENERIC_READ, FILE_SHARE_DELETE, nullptr,
                                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Expect(locked != INVALID_HANDLE_VALUE, "The test should be able to lock profiles.toml.");
        ReloadConfigFromDisk();
        CloseHandle(locked);
        ExpectConfigLoadSucceeded("profile_locked_metadata_kept reload");
    };
    reloadWithLockedMetadata();

    Expect(readMetadata() == before, "A profiles.toml that could not be read should not be overwritten.");
    ExpectPartialProfileKeepsSharedSettings("locked metadata");
    Expect(FindProfileMetadataOrThrow("Partial").color[2] == 0.75f,
           "The next profile operation should pick up the colors from the now readable profiles.toml.");

    // The first launch after an update: Default shares its settings, but only profiles.toml says so.
    SwitchProfile(kDefaultProfileName);
    ProfileSectionSelection noSettings;
    noSettings.settings = false;
    const std::filesystem::path defaultPath = GetProfilesDirectoryForTests() / (std::string(kDefaultProfileName) + ".toml");
    auto launchOlderDefaultWithLockedMetadata = [&]() {
        Expect(SaveConfigToTomlFile(LoadProfileConfigForTests(kDefaultProfileName), defaultPath.wstring()),
               "Rewriting the profile in the older format should succeed.");
        reloadWithLockedMetadata();
        g_config.imageOverlaysHotkey = { VK_F8 };
        g_configIsDirty = true;
        SaveConfigImmediate();
    };
    auto expectDefaultSharesSettings = [&](const std::string& context) {
        ReloadConfigFromDisk();
        ExpectConfigLoadSucceeded(context);
        Expect(FindProfileMetadataOrThrow(kDefaultProfileName).sections == noSettings,
               context + ": a guessed section list should not replace the one in profiles.toml.");
        Expect(g_config.fpsLimit == 123, context + ": Default should use the shared settings again.");
        Expect(g_config.imageOverlaysHotkey == std::vector<DWORD>({ VK_F8 }), context + ": the edit should have been saved.");
    };

    launchOlderDefaultWithLockedMetadata();
    expectDefaultSharesSettings("save after a locked launch");

    launchOlderDefaultWithLockedMetadata();
    const float color[3] = { 0.5f, 0.5f, 0.5f };
    const ProfileSectionSelection shownSections = FindProfileMetadataOrThrow(kDefaultProfileName).sections;
    Expect(UpdateProfileMetadata(kDefaultProfileName, kDefaultProfileName, color, shownSections),
           "Changing the color of the active profile should succeed.");
    expectDefaultSharesSettings("color change after a locked launch");

    launchOlderDefaultWithLockedMetadata();
    Expect(DuplicateProfile(kDefaultProfileName, "Copy"), "Duplicating the active profile should succeed.");
    Expect(FindProfileMetadataOrThrow("Copy").sections == noSettings, "A copy should own the sections profiles.toml lists.");
    ExpectPartialProfileKeepsSharedSettings("switch after a locked launch");
    SwitchProfile(kDefaultProfileName);
    expectDefaultSharesSettings("switch after a locked launch");
}

void RunProfileOtherInstanceMetadataMergedTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_other_instance_metadata_merged");
    Expect(CreateNewProfile("Second"), "CreateNewProfile should create the second profile.");
    Expect(CreateNewProfile("Removed"), "CreateNewProfile should create the profile to remove.");
    const ProfilesConfig staleInstance = g_profilesConfig;

    const float color[3] = { 0.25f, 0.5f, 0.75f };
    Expect(CreateNewProfile("FromOther"), "The other instance should create its profile.");
    Expect(UpdateProfileMetadata("FromOther", "FromOther", color, ProfileSectionSelection{}), "The other instance should set a color.");
    DeleteProfile("Removed");

    g_profilesConfig = staleInstance;
    SwitchProfile("Second");

    ExpectProfilesMetadataMatchesDisk({ kDefaultProfileName, "Second", "FromOther" }, "profile-other-instance-metadata-merged");
    Expect(FindProfileMetadataOrThrow("FromOther").color[2] == color[2], "The other instance's profile should keep its color.");
    Expect(g_profilesConfig.activeProfile == "Second", "The switch itself should still be saved.");
}

void RunProfileSwitchKeepsSharedHotkeyTargetsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    ResetProfileTestState("profile_switch_keeps_shared_hotkey_targets");

    ModeConfig foo;
    foo.id = "Foo";
    foo.width = foo.manualWidth = 640;
    foo.height = foo.manualHeight = 480;
    g_config.modes.push_back(foo);
    HotkeyConfig fooHotkey;
    fooHotkey.keys = { VK_F9 };
    fooHotkey.mainMode = "Foo";
    fooHotkey.secondaryMode = "Foo";
    fooHotkey.altSecondaryModes = { { { VK_F10 }, "Foo" } };
    fooHotkey.triggerOnHold = true;
    fooHotkey.debounce = 0;
    g_config.hotkeys = { fooHotkey };

    const float color[3] = { kDefaultProfileColor[0], kDefaultProfileColor[1], kDefaultProfileColor[2] };
    ProfileSectionSelection sharedHotkeys;
    sharedHotkeys.hotkeys = false;
    ProfileSectionSelection sharedModesAndHotkeys = sharedHotkeys;
    sharedModesAndHotkeys.modes = false;
    Expect(UpdateProfileMetadata(kDefaultProfileName, kDefaultProfileName, color, sharedHotkeys), "Default should share its hotkeys.");

    auto expectFooKept = [](const std::string& context) {
        Expect(g_config.hotkeys.size() == 1 && g_config.hotkeys[0].mainMode == "Foo" && g_config.hotkeys[0].secondaryMode == "Foo" &&
                   g_config.hotkeys[0].altSecondaryModes.size() == 1,
               context + ": the shared hotkey should keep its targets.");
    };

    Expect(CreateNewProfile("NoFoo"), "CreateNewProfile should create the profile without the mode.");
    SwitchProfile("NoFoo");
    Expect(UpdateProfileMetadata("NoFoo", "NoFoo", color, sharedHotkeys), "NoFoo should share its hotkeys.");
    std::erase_if(g_config.modes, [](const ModeConfig& mode) { return mode.id == "Foo"; });
    SwitchProfile(kDefaultProfileName);
    SwitchProfile("NoFoo");
    expectFooKept("switch away");

    const auto snapshot = GetConfigSnapshot();
    Expect(snapshot && snapshot->hotkeys.size() == 1 && snapshot->hotkeys[0].secondaryMode.empty() &&
               snapshot->hotkeys[0].altSecondaryModes.empty(),
           "Readers should not see a hotkey target the active profile does not have.");
    const std::string modeBefore = GetPublishedCurrentModeId();
    Expect(!SwitchToMode("Foo", "test") && GetPublishedCurrentModeId() == modeBefore,
           "Switching to a mode the active profile does not have should do nothing.");

    InputPlayer input(window.hwnd());
    auto holdFooHotkeyInThin = [&](const std::string& context, const char* modeWhileHeld, const char* modeAfterwards) {
        g_showGui.store(false, std::memory_order_release);
        Expect(SwitchToMode("Thin", "test", true), context + ": Thin should be available.");
        input.Down(VK_F9);
        Expect(GetPublishedCurrentModeId() == modeWhileHeld, context + ": holding the shared hotkey should give " + modeWhileHeld + ".");
        input.Up(VK_F9);
        Expect(GetPublishedCurrentModeId() == modeAfterwards, context + ": releasing it should give " + modeAfterwards + ".");
    };
    holdFooHotkeyInThin("missing mode", "Thin", "Thin");

    g_configIsDirty = true;
    SaveConfigImmediate();
    ReloadConfigFromDisk();
    ExpectConfigLoadSucceeded("profile_switch_keeps_shared_hotkey_targets reload");
    expectFooKept("launch");
    Expect(!g_configIsDirty.load(), "Launching without the mode should not queue a save.");

    // The same loss happened when the active profile shares its modes as well.
    Expect(UpdateProfileMetadata("NoFoo", "NoFoo", color, sharedModesAndHotkeys), "NoFoo should share its modes too.");
    SwitchProfile(kDefaultProfileName);
    SwitchProfile("NoFoo");
    expectFooKept("shared modes");

    SwitchProfile(kDefaultProfileName);
    expectFooKept("switch back");
    Expect(GetHotkeySecondaryMode(0) == "Foo", "The hotkey should work again after switching back.");
    holdFooHotkeyInThin("switch back", "Foo", "Fullscreen");
}

void RunProfileSwitchRequestsGameResizeTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    DummyWindow window(kWindowWidth, kWindowHeight, false);
    ResetProfileTestState("profile_switch_requests_game_resize");

    Expect(CreateNewProfile("Smaller"), "CreateNewProfile should create the second profile.");
    Expect(SaveProfileSnapshot("Smaller", MakeSingleModeProfileSnapshot("Fullscreen", 1111, 777)),
           "Saving the profile with another Fullscreen size should succeed.");
    PublishCurrentModeForTests("Fullscreen");
    RememberRequestedWindowClientResize(321, 654);

    SwitchProfile("Smaller");

    int requestedW = 0;
    int requestedH = 0;
    int previousW = 0;
    int previousH = 0;
    Expect(GetRecentRequestedWindowClientResizes(requestedW, requestedH, previousW, previousH) && requestedW == 1111 && requestedH == 777,
           "Switching profiles should ask the game to render at the new mode's size.");
}

void RunProfileAsyncSaveSkipDeletedProfileTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_async_save_skip_deleted_profile");

    Expect(CreateNewProfile("Other"), "CreateNewProfile should create the fallback profile.");

    g_config.defaultMode = "QueuedAsyncSave";
    g_configIsDirty = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    SaveConfig();

    SwitchProfile("Other");
    DeleteProfile(kDefaultProfileName);
    Expect(WaitForConfigSaveIdle(3000), "Background save should finish within the timeout.");

    const std::vector<std::string> profileFiles = ListDirectoryFileNamesSorted(GetProfilesDirectoryForTests());
    Expect(!ContainsFileNameIgnoreCase(profileFiles, "Default.toml"), "Async save should not recreate a deleted profile file.");

    Expect(LoadProfilesConfig(), "Profiles metadata should remain loadable after async save/delete interplay.");
    Expect(g_profilesConfig.profiles.size() == 1, "Only the surviving profile should remain in metadata after delete.");
    Expect(g_profilesConfig.profiles[0].name == "Other", "The remaining profile should be the fallback profile.");
}

void RunProfileSwitchNinjabrainAsyncStopTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_ninjabrain_async_stop");

    Expect(CreateNewProfile("EnabledAsyncStop"), "CreateNewProfile should create the async-stop profile.");
    Expect(CreateNewProfile("DisabledAsyncStop"), "CreateNewProfile should create the disabled async-stop profile.");

    Config disabledSnapshot = g_config;
    disabledSnapshot.ninjabrainOverlay.enabled = false;
    disabledSnapshot.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:52533";

    Config enabledSnapshot = disabledSnapshot;
    enabledSnapshot.ninjabrainOverlay.enabled = true;
    enabledSnapshot.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60000";

    Expect(SaveProfileSnapshot("EnabledAsyncStop", enabledSnapshot),
           "Saving the enabled Ninjabrain profile snapshot should succeed.");
    Expect(SaveProfileSnapshot("DisabledAsyncStop", disabledSnapshot),
           "Saving the disabled Ninjabrain profile snapshot should succeed.");

    g_config = enabledSnapshot;
    g_profilesConfig.activeProfile = "EnabledAsyncStop";
    PublishGuiConfigSnapshot();
    PublishCurrentModeForTests(g_config.defaultMode);

    StartNinjabrainClient();
    const NinjabrainApiStatus beforeStatus = GetNinjabrainClientStatus();
    Expect(beforeStatus.connectionState != NinjabrainApiConnectionState::Stopped,
           "The enabled profile should start the Ninjabrain client before switching away.");
    Expect(beforeStatus.apiBaseUrl == "http://127.0.0.1:60000",
           "The enabled profile should configure the expected Ninjabrain API URL before switching away.");

    SwitchProfile("DisabledAsyncStop");

    const NinjabrainApiStatus afterStatus = GetNinjabrainClientStatus();
    Expect(!g_config.ninjabrainOverlay.enabled,
           "Switching to the disabled profile should disable the Ninjabrain overlay.");
    Expect(afterStatus.connectionState == NinjabrainApiConnectionState::Stopped,
           "Switching to the disabled profile should stop the Ninjabrain client immediately.");
}

void RunProfileSwitchNinjabrainAsyncRestartTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_ninjabrain_async_restart");

    Expect(CreateNewProfile("AsyncUrlA"), "CreateNewProfile should create the first Ninjabrain URL profile.");
    Expect(CreateNewProfile("AsyncUrlB"), "CreateNewProfile should create the second Ninjabrain URL profile.");

    Config baseSnapshot = g_config;
    baseSnapshot.ninjabrainOverlay.enabled = true;

    Config firstUrlSnapshot = baseSnapshot;
    firstUrlSnapshot.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60000";

    Config secondUrlSnapshot = baseSnapshot;
    secondUrlSnapshot.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60001";

    Expect(SaveProfileSnapshot("AsyncUrlA", firstUrlSnapshot),
           "Saving the first enabled Ninjabrain URL profile snapshot should succeed.");
    Expect(SaveProfileSnapshot("AsyncUrlB", secondUrlSnapshot),
           "Saving the second enabled Ninjabrain URL profile snapshot should succeed.");

    g_config = firstUrlSnapshot;
    g_profilesConfig.activeProfile = "AsyncUrlA";
    PublishGuiConfigSnapshot();
    PublishCurrentModeForTests(g_config.defaultMode);

    StartNinjabrainClient();
    const NinjabrainApiStatus beforeStatus = GetNinjabrainClientStatus();
    Expect(beforeStatus.connectionState != NinjabrainApiConnectionState::Stopped,
           "The first enabled profile should start the Ninjabrain client before the restart switch.");
    Expect(beforeStatus.apiBaseUrl == "http://127.0.0.1:60000",
           "The first enabled profile should configure the initial Ninjabrain API URL.");

    SwitchProfile("AsyncUrlB");

    const NinjabrainApiStatus afterStatus = GetNinjabrainClientStatus();
    Expect(g_config.ninjabrainOverlay.enabled,
           "Switching between enabled profiles should keep the Ninjabrain overlay enabled.");
    Expect(g_config.ninjabrainOverlay.apiBaseUrl == "http://127.0.0.1:60001",
           "Switching between enabled profiles should apply the destination Ninjabrain API URL.");
    Expect(afterStatus.connectionState != NinjabrainApiConnectionState::Stopped,
           "Switching between enabled profiles should leave the Ninjabrain client running.");
    Expect(afterStatus.apiBaseUrl == "http://127.0.0.1:60001",
           "Switching between enabled profiles should restart the client with the destination API URL.");

    g_config.ninjabrainOverlay.enabled = false;
    PublishGuiConfigSnapshot();
    StopNinjabrainClientAsync();
    std::this_thread::sleep_for(std::chrono::milliseconds(6500));
    StopNinjabrainClient();
}

void RunNinjabrainOfflineKeepsDataStaleTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("ninjabrain_offline_keeps_data_stale");

    g_config.ninjabrainOverlay.enabled = true;
    g_config.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60000";
    PublishGuiConfigSnapshot();
    StartNinjabrainClient();

    NinjabrainData oldData;
    oldData.validPrediction = true;
    oldData.resultType = "TRIANGULATION";
    oldData.lastUpdateTime = std::chrono::steady_clock::now() - std::chrono::seconds(30);
    PublishNinjabrainData(oldData);

    // The failed connection clears the old result.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (GetNinjabrainDataSnapshot()->validPrediction && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto snapshot = GetNinjabrainDataSnapshot();

    g_config.ninjabrainOverlay.enabled = false;
    PublishGuiConfigSnapshot();
    StopNinjabrainClient();
    PublishNinjabrainData(NinjabrainData{});

    Expect(!snapshot->validPrediction, "A failed Ninjabrain connection should clear the old result.");
    Expect(snapshot->lastUpdateTime == oldData.lastUpdateTime,
           "A failed Ninjabrain connection should not count as new data for hide-if-stale.");
}

void RunProfileSwitchInvalidDefaultModeFallbackTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_invalid_default_mode_fallback");

    Expect(CreateNewProfile("ProfileA"), "CreateNewProfile should create the custom profile.");

    const Config defaultSnapshot = MakeSingleModeProfileSnapshot("Fullscreen", 1600, 900);
    Config invalidProfileSnapshot = MakeSingleModeProfileSnapshot("ProfileAOnly", 1111, 777, "MissingMode");

    Expect(SaveProfileSnapshot(kDefaultProfileName, defaultSnapshot), "Saving the default single-mode profile snapshot should succeed.");
    Expect(SaveProfileSnapshot("ProfileA", invalidProfileSnapshot), "Saving the invalid-default profile snapshot should succeed.");

    SwitchProfile("ProfileA");
    Expect(g_config.defaultMode == "MissingMode",
           "SwitchProfile should preserve the profile snapshot even when its stored default mode is missing.");
    Expect(GetPublishedCurrentModeId() == "MissingMode",
           "SwitchProfile should keep publishing the profile's stored mode ID even when readers need a fallback.");
    ExpectPublishedViewportMatchesMode("ProfileAOnly", "profile-switch-invalid-default-mode-fallback initial switch");

    SwitchProfile(kDefaultProfileName);
    Expect(g_config.defaultMode == "Fullscreen", "Switching back to Default should restore the Default profile mode.");
    ExpectPublishedViewportMatchesMode("Fullscreen", "profile-switch-invalid-default-mode-fallback default switch");

    SwitchProfile("ProfileA");
    Expect(g_config.defaultMode == "MissingMode",
           "Switching back to the invalid-default profile should still preserve its stored default mode.");
    Expect(GetPublishedCurrentModeId() == "MissingMode",
           "Switching back to the invalid-default profile should keep publishing the stored stale mode ID.");
    ExpectPublishedViewportMatchesMode("ProfileAOnly", "profile-switch-invalid-default-mode-fallback repeat switch");
}

void RunProfileSwitchReaderModeFallbackTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_reader_mode_fallback");

    Expect(CreateNewProfile("ProfileA"), "CreateNewProfile should create the custom profile.");

    const Config defaultSnapshot = MakeSingleModeProfileSnapshot("Fullscreen", 1600, 900);
    const Config profileASnapshot = MakeSingleModeProfileSnapshot("ProfileAOnly", 1111, 777);

    Expect(SaveProfileSnapshot(kDefaultProfileName, defaultSnapshot), "Saving the default single-mode profile snapshot should succeed.");
    Expect(SaveProfileSnapshot("ProfileA", profileASnapshot), "Saving the custom single-mode profile snapshot should succeed.");

    SwitchProfile("ProfileA");
    SwitchProfile(kDefaultProfileName);
    SwitchProfile("ProfileA");

    Expect(g_config.defaultMode == "ProfileAOnly", "Switching back to ProfileA should restore its default mode.");
    Expect(GetPublishedCurrentModeId() == "ProfileAOnly", "Switching back to ProfileA should publish its default mode.");
    ExpectPublishedViewportMatchesMode("ProfileAOnly", "profile-switch-reader-mode-fallback steady state");

    PublishCurrentModeForTests("Fullscreen");

    auto cfgSnap = GetConfigSnapshot();
    Expect(cfgSnap != nullptr, "profile-switch-reader-mode-fallback should have a published config snapshot after switching.");
    std::string resolvedModeId;
    const ModeConfig* resolvedMode = GetModeFromSnapshotOrFallback(*cfgSnap, "Fullscreen", &resolvedModeId);
    Expect(resolvedMode != nullptr, "Reader mode fallback should resolve a mode from the active profile snapshot.");
    Expect(resolvedModeId == "ProfileAOnly",
           "Reader mode fallback should resolve the active profile's default mode when the published mode ID is stale.");

    ExpectPublishedViewportMatchesMode("ProfileAOnly", "profile-switch-reader-mode-fallback stale mode publish");

    PublishCurrentModeForTests("ProfileAOnly");
    Expect(GetPublishedCurrentModeId() == "ProfileAOnly", "The test should restore the published mode ID after the fallback assertion.");
}

void RunProfileSwitchConcurrentReadersTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_concurrent_readers");

    Expect(CreateNewProfile("Second"), "CreateNewProfile should create the second profile.");
    Expect(CreateNewProfile("Third"), "CreateNewProfile should create the third profile.");

    const std::filesystem::path profilesDir = GetProfilesDirectoryForTests();
    const std::filesystem::path metadataPath = GetProfilesMetadataPathForTests();
    std::atomic<bool> stopReaders{ false };
    std::atomic<int> readFailures{ 0 };

    auto reader = [&]() {
        while (!stopReaders.load(std::memory_order_acquire)) {
            try {
                if (std::filesystem::exists(metadataPath)) {
                    std::ifstream metadataIn(metadataPath, std::ios::binary);
                    if (metadataIn.is_open()) {
                        auto tbl = toml::parse(metadataIn);
                        (void)tbl;
                    }
                }

                for (const char* name : { kDefaultProfileName, "Second", "Third" }) {
                    const std::filesystem::path profilePath = profilesDir / (std::string(name) + ".toml");
                    if (!std::filesystem::exists(profilePath)) {
                        continue;
                    }

                    std::ifstream profileIn(profilePath, std::ios::binary);
                    if (!profileIn.is_open()) {
                        continue;
                    }

                    auto tbl = toml::parse(profileIn);
                    (void)tbl;
                }
            } catch (...) {
                readFailures.fetch_add(1, std::memory_order_relaxed);
            }

            std::this_thread::yield();
        }
    };

    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i) {
        readers.emplace_back(reader);
    }

    const std::array<std::string, 3> switchOrder = { kDefaultProfileName, "Second", "Third" };
    for (int i = 0; i < 24; ++i) {
        SwitchProfile(switchOrder[i % static_cast<int>(switchOrder.size())]);
    }

    stopReaders.store(true, std::memory_order_release);
    for (auto& readerThread : readers) {
        readerThread.join();
    }

    Expect(readFailures.load(std::memory_order_acquire) == 0,
        "Concurrent profile readers should not observe malformed TOML while switching profiles.");
    Expect(LoadProfilesConfig(), "Profiles metadata should remain loadable after concurrent switching.");
    Expect(g_profilesConfig.profiles.size() == 3, "All profiles should still be present after concurrent switching.");
    Expect(g_profilesConfig.activeProfile == "Third", "The final active profile should match the last switch target.");
}

void RunProfileSwitchConcurrentLifecycleTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_concurrent_lifecycle");

    Expect(CreateNewProfile("Second"), "CreateNewProfile should create the second profile.");
    Expect(CreateNewProfile("Third"), "CreateNewProfile should create the third profile.");
    Expect(CreateNewProfile("ScratchSource"), "CreateNewProfile should create the scratch source profile.");

    std::atomic<bool> stopWorkers{ false };
    std::atomic<int> failureCount{ 0 };
    std::mutex failureMutex;
    std::string failureMessage;

    auto recordFailure = [&](const std::string& message) {
        if (failureCount.fetch_add(1, std::memory_order_relaxed) == 0) {
            std::lock_guard<std::mutex> lock(failureMutex);
            failureMessage = message;
        }
        stopWorkers.store(true, std::memory_order_release);
    };

    auto switcher = [&]() {
        try {
            const std::array<std::string, 3> switchOrder = { kDefaultProfileName, "Second", "Third" };
            for (int i = 0; i < 48 && !stopWorkers.load(std::memory_order_acquire); ++i) {
                SwitchProfile(switchOrder[i % static_cast<int>(switchOrder.size())]);
                std::this_thread::yield();
            }
        } catch (const std::exception& e) {
            recordFailure(std::string("Switch thread failed: ") + e.what());
        } catch (...) {
            recordFailure("Switch thread failed with an unknown exception.");
        }
    };

    auto lifecycleWorker = [&]() {
        try {
            for (int i = 0; i < 12 && !stopWorkers.load(std::memory_order_acquire); ++i) {
                const std::string duplicateName = "Scratch Copy " + std::to_string(i);
                const std::string renamedName = "Scratch Temp " + std::to_string(i);
                if (!DuplicateProfile("ScratchSource", duplicateName)) {
                    throw std::runtime_error("DuplicateProfile should succeed for lifecycle stress copy '" + duplicateName + "'.");
                }

                const float color[3] = {
                    0.1f + (0.02f * static_cast<float>(i)),
                    0.2f + (0.01f * static_cast<float>(i)),
                    0.3f + (0.015f * static_cast<float>(i)),
                };
                if (!UpdateProfileMetadata(duplicateName, renamedName, color, ProfileSectionSelection{})) {
                    throw std::runtime_error("UpdateProfileMetadata should succeed for lifecycle stress rename '" + renamedName + "'.");
                }

                DeleteProfile(renamedName);

                const std::vector<std::string> profileFiles = ListDirectoryFileNamesSorted(GetProfilesDirectoryForTests());
                if (ContainsFileNameIgnoreCase(profileFiles, renamedName + ".toml")) {
                    throw std::runtime_error("Deleted scratch lifecycle profile file should not remain on disk.");
                }

                std::this_thread::yield();
            }
        } catch (const std::exception& e) {
            recordFailure(std::string("Lifecycle worker failed: ") + e.what());
        } catch (...) {
            recordFailure("Lifecycle worker failed with an unknown exception.");
        }
    };

    std::thread switchThread(switcher);
    std::thread lifecycleThread(lifecycleWorker);
    switchThread.join();
    lifecycleThread.join();

    Expect(failureCount.load(std::memory_order_acquire) == 0,
           "Concurrent profile lifecycle operations should not fail while switching profiles." +
               (failureMessage.empty() ? std::string() : (" First failure: " + failureMessage)));
    ExpectProfilesMetadataMatchesDisk({ kDefaultProfileName, "Second", "Third", "ScratchSource" },
                                      "profile-switch-concurrent-lifecycle");
    Expect(EqualsIgnoreCase(g_profilesConfig.activeProfile, "Third"),
           "The final active profile should match the last switch target after lifecycle stress.");
}

void RunProfileSwitchConcurrentMetadataRebuildTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_concurrent_metadata_rebuild");

    Expect(CreateNewProfile("Second"), "CreateNewProfile should create the second profile.");
    Expect(CreateNewProfile("Third"), "CreateNewProfile should create the third profile.");
    Expect(CreateNewProfile("Fourth"), "CreateNewProfile should create the fourth profile.");

    std::atomic<bool> stopWorkers{ false };
    std::atomic<int> failureCount{ 0 };
    std::mutex failureMutex;
    std::string failureMessage;

    auto recordFailure = [&](const std::string& message) {
        if (failureCount.fetch_add(1, std::memory_order_relaxed) == 0) {
            std::lock_guard<std::mutex> lock(failureMutex);
            failureMessage = message;
        }
        stopWorkers.store(true, std::memory_order_release);
    };

    auto switcher = [&]() {
        try {
            const std::array<std::string, 3> switchOrder = { kDefaultProfileName, "Second", "Third" };
            for (int i = 0; i < 48 && !stopWorkers.load(std::memory_order_acquire); ++i) {
                SwitchProfile(switchOrder[i % static_cast<int>(switchOrder.size())]);
                std::this_thread::yield();
            }
        } catch (const std::exception& e) {
            recordFailure(std::string("Switch thread failed: ") + e.what());
        } catch (...) {
            recordFailure("Switch thread failed with an unknown exception.");
        }
    };

    auto rebuildWorker = [&]() {
        try {
            const std::filesystem::path metadataPath = GetProfilesMetadataPathForTests();
            for (int i = 0; i < 16 && !stopWorkers.load(std::memory_order_acquire); ++i) {
                std::error_code removeError;
                std::filesystem::remove(metadataPath, removeError);

                if (!EnsureProfilesConfigReady()) {
                    throw std::runtime_error("EnsureProfilesConfigReady should rebuild metadata from on-disk profiles.");
                }
                if (!LoadProfilesConfig()) {
                    throw std::runtime_error("LoadProfilesConfig should succeed after metadata rebuild.");
                }

                std::this_thread::yield();
            }
        } catch (const std::exception& e) {
            recordFailure(std::string("Metadata rebuild worker failed: ") + e.what());
        } catch (...) {
            recordFailure("Metadata rebuild worker failed with an unknown exception.");
        }
    };

    std::thread switchThread(switcher);
    std::thread rebuildThread(rebuildWorker);
    switchThread.join();
    rebuildThread.join();

    Expect(failureCount.load(std::memory_order_acquire) == 0,
           "Concurrent metadata rebuilds should not fail while switching profiles." +
               (failureMessage.empty() ? std::string() : (" First failure: " + failureMessage)));
    ExpectProfilesMetadataMatchesDisk({ kDefaultProfileName, "Second", "Third", "Fourth" },
                                      "profile-switch-concurrent-metadata-rebuild");
    Expect(EqualsIgnoreCase(g_profilesConfig.activeProfile, "Third"),
           "The final active profile should match the last switch target after metadata rebuild stress.");
}

void RunProfileSwitchConcurrentSnapshotWritesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("profile_switch_concurrent_snapshot_writes");

    Expect(CreateNewProfile("Second"), "CreateNewProfile should create the second profile.");
    Expect(CreateNewProfile("Third"), "CreateNewProfile should create the third profile.");
    Expect(CreateNewProfile("Snapshot Target"), "CreateNewProfile should create the snapshot target profile.");

    std::atomic<bool> stopWorkers{ false };
    std::atomic<int> failureCount{ 0 };
    std::mutex failureMutex;
    std::string failureMessage;

    auto recordFailure = [&](const std::string& message) {
        if (failureCount.fetch_add(1, std::memory_order_relaxed) == 0) {
            std::lock_guard<std::mutex> lock(failureMutex);
            failureMessage = message;
        }
        stopWorkers.store(true, std::memory_order_release);
    };

    auto switcher = [&]() {
        try {
            const std::array<std::string, 3> switchOrder = { kDefaultProfileName, "Second", "Third" };
            for (int i = 0; i < 48 && !stopWorkers.load(std::memory_order_acquire); ++i) {
                SwitchProfile(switchOrder[i % static_cast<int>(switchOrder.size())]);
                std::this_thread::yield();
            }
        } catch (const std::exception& e) {
            recordFailure(std::string("Switch thread failed: ") + e.what());
        } catch (...) {
            recordFailure("Switch thread failed with an unknown exception.");
        }
    };

    constexpr int kSnapshotWriteCount = 18;
    auto snapshotWriter = [&]() {
        try {
            for (int i = 0; i < kSnapshotWriteCount && !stopWorkers.load(std::memory_order_acquire); ++i) {
                Config snapshot;
                if (!LoadEmbeddedDefaultConfig(snapshot)) {
                    throw std::runtime_error("LoadEmbeddedDefaultConfig should succeed for snapshot stress fixtures.");
                }

                snapshot.configVersion = GetConfigVersion();
                snapshot.defaultMode = "Fullscreen";
                snapshot.mouseSensitivity = 1.25f + (0.125f * static_cast<float>(i));
                snapshot.windowsMouseSpeed = 6 + (i % 5);
                snapshot.autoBorderless = (i % 2) == 0;
                snapshot.hideAnimationsInGame = (i % 3) == 0;

                if (!SaveProfileSnapshotIfTracked("Snapshot Target", snapshot)) {
                    throw std::runtime_error("SaveProfileSnapshotIfTracked should keep writing the tracked inactive profile.");
                }

                std::this_thread::yield();
            }
        } catch (const std::exception& e) {
            recordFailure(std::string("Snapshot writer failed: ") + e.what());
        } catch (...) {
            recordFailure("Snapshot writer failed with an unknown exception.");
        }
    };

    std::thread switchThread(switcher);
    std::thread snapshotThread(snapshotWriter);
    switchThread.join();
    snapshotThread.join();

    Expect(failureCount.load(std::memory_order_acquire) == 0,
           "Concurrent snapshot writes should not fail while switching profiles." +
               (failureMessage.empty() ? std::string() : (" First failure: " + failureMessage)));
    ExpectProfilesMetadataMatchesDisk({ kDefaultProfileName, "Second", "Third", "Snapshot Target" },
                                      "profile-switch-concurrent-snapshot-writes");
    Expect(EqualsIgnoreCase(g_profilesConfig.activeProfile, "Third"),
           "The final active profile should match the last switch target after snapshot stress.");

    const Config snapshotTarget = LoadProfileConfigForTests("Snapshot Target");
    const float expectedSensitivity = 1.25f + (0.125f * static_cast<float>(kSnapshotWriteCount - 1));
    Expect(std::abs(snapshotTarget.mouseSensitivity - expectedSensitivity) < 0.0001f,
           "The snapshot target should retain the last concurrent snapshot's mouse sensitivity.");
    Expect(snapshotTarget.windowsMouseSpeed == 6 + ((kSnapshotWriteCount - 1) % 5),
           "The snapshot target should retain the last concurrent snapshot's Windows mouse speed.");
    Expect(snapshotTarget.autoBorderless == (((kSnapshotWriteCount - 1) % 2) == 0),
           "The snapshot target should retain the last concurrent snapshot's autoBorderless flag.");
    Expect(snapshotTarget.hideAnimationsInGame == (((kSnapshotWriteCount - 1) % 3) == 0),
           "The snapshot target should retain the last concurrent snapshot's hideAnimationsInGame flag.");
    Expect(snapshotTarget.configVersion == GetConfigVersion(),
           "Concurrent snapshot writes should persist the current config version.");
}

void RunLogMultiInstanceLatestSuffixTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ProcessQueuedArchivedLogCompressions();

    const std::filesystem::path root = PrepareCaseDirectory("log_multi_instance_latest_suffix");
    ResetGlobalTestState(root);
    const std::filesystem::path logsDirectory = root / "logs";

    ScopedLogSessionClaim first(logsDirectory);
    ScopedLogSessionClaim second(logsDirectory);
    ScopedLogSessionClaim third(logsDirectory);

    Expect(std::filesystem::path(first.session().logFilePath).filename() == "latest.log",
           "Expected the first claimed session to use latest.log.");
    Expect(std::filesystem::path(second.session().logFilePath).filename() == "latest-1.log",
           "Expected the second claimed session to use latest-1.log.");
    Expect(std::filesystem::path(third.session().logFilePath).filename() == "latest-2.log",
           "Expected the third claimed session to use latest-2.log.");

    Expect(first.session().otherOpenInstances.empty(),
           "Expected the first claimed session to observe no earlier open instances.");
    Expect(second.session().otherOpenInstances.size() == 1,
           "Expected the second claimed session to observe the first open instance.");
    Expect(third.session().otherOpenInstances.size() == 2,
           "Expected the third claimed session to observe the two earlier open instances.");

    std::vector<std::string> thirdPeerNames;
    for (const LogInstanceInfo& peer : third.session().otherOpenInstances) {
        thirdPeerNames.push_back(std::filesystem::path(peer.logFilePath).filename().string());
    }
    std::sort(thirdPeerNames.begin(), thirdPeerNames.end());
    ExpectVectorEquals(thirdPeerNames, std::vector<std::string>{ "latest-1.log", "latest.log" },
                       "Expected the third claimed session to list both lower-numbered latest logs.");
}

void RunLogHeaderIncludesPeerInfoTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ProcessQueuedArchivedLogCompressions();

    const std::filesystem::path root = PrepareCaseDirectory("log_header_includes_peer_info");
    ResetGlobalTestState(root);
    const std::filesystem::path logsDirectory = root / "logs";

    ScopedLogSessionClaim first(logsDirectory);
    WriteTextFileUtf8(std::filesystem::path(first.session().logFilePath), BuildLogSessionHeader(first.session()));

    ScopedLogSessionClaim second(logsDirectory);
    WriteTextFileUtf8(std::filesystem::path(second.session().logFilePath), BuildLogSessionHeader(second.session()));

    const std::string firstHeader = ReadTextFileUtf8(std::filesystem::path(first.session().logFilePath));
    const std::string secondHeader = ReadTextFileUtf8(std::filesystem::path(second.session().logFilePath));

    Expect(firstHeader.find("Other open instances at startup: 0") != std::string::npos,
           "Expected the first log header to report zero other open instances.");
    Expect(secondHeader.find("Other open instances at startup: 1") != std::string::npos,
           "Expected the second log header to report the earlier open instance.");
    Expect(secondHeader.find("latest.log") != std::string::npos,
           "Expected the second log header to include the other instance's latest.log path.");
    Expect(secondHeader.find("Process ID: " + std::to_string(second.session().processId)) != std::string::npos,
           "Expected the log header to include the current process ID.");
}

void RunLogArchiveCollisionHandlingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ProcessQueuedArchivedLogCompressions();

    const std::filesystem::path root = PrepareCaseDirectory("log_archive_collision_handling");
    ResetGlobalTestState(root);
    const std::filesystem::path logsDirectory = root / "logs";
    std::error_code error;
    std::filesystem::create_directories(logsDirectory, error);
    Expect(!error, "Failed to create log fixture directory.");

    const std::filesystem::path orphanLatest = logsDirectory / "latest.log";
    WriteTextFileUtf8(orphanLatest, "orphan latest log");
    SetLocalFileLastWriteTime(orphanLatest, 2024, 1, 2, 3, 4, 5);

    const std::filesystem::path staleOwnedLatest = logsDirectory / "latest-1.log";
    WriteTextFileUtf8(staleOwnedLatest, "stale owned latest log");
    SetLocalFileLastWriteTime(staleOwnedLatest, 2024, 1, 2, 3, 4, 5);

    WriteTextFileUtf8(logsDirectory / "latest-1.log.owner",
                      "pid=999999\nprocessStartFileTime=1\nlogFile=" + Narrow(staleOwnedLatest.wstring()) + "\n");

    const std::filesystem::path existingArchive0 = logsDirectory / "20240102_030405.log.gz";
    const std::filesystem::path existingArchive1 = logsDirectory / "20240102_030405_1.log.gz";
    WriteTextFileUtf8(existingArchive0, "existing-archive-zero");
    WriteTextFileUtf8(existingArchive1, "existing-archive-one");

    ScopedLogSessionClaim claim(logsDirectory);
    ProcessQueuedArchivedLogCompressions();

    const std::vector<std::string> fileNames = ListDirectoryFileNamesSorted(logsDirectory);
    Expect(ContainsFileName(fileNames, "20240102_030405.log.gz"),
           "Expected the existing base archive gzip to remain present.");
    Expect(ContainsFileName(fileNames, "20240102_030405_1.log.gz"),
           "Expected the existing suffixed archive gzip to remain present.");
    Expect(ContainsFileName(fileNames, "20240102_030405_2.log.gz"),
           "Expected the first archived latest log to move to the next free gzip suffix.");
    Expect(ContainsFileName(fileNames, "20240102_030405_3.log.gz"),
           "Expected the second archived latest log to avoid both existing and newly queued names.");

    Expect(ReadTextFileUtf8(existingArchive0) == "existing-archive-zero",
           "Expected archive collision handling to avoid overwriting the existing base gzip.");
    Expect(ReadTextFileUtf8(existingArchive1) == "existing-archive-one",
           "Expected archive collision handling to avoid overwriting the existing suffixed gzip.");
    Expect(std::filesystem::path(claim.session().logFilePath).filename() == "latest.log",
           "Expected a new active claim to still reuse latest.log after archiving stale files.");
}

// Reads the gzip files that CompressFileToGzip writes: one block with fixed Huffman codes.
std::string ReadFixedHuffmanGzip(const std::filesystem::path& path) {
    const std::string file = ReadTextFileUtf8(path);
    Expect(file.size() > 18, "Expected a gzip file.");
    size_t bitPosition = 10 * 8;
    const auto readBit = [&]() {
        Expect(bitPosition / 8 < file.size(), "The gzip data ended early.");
        const int bit = (static_cast<unsigned char>(file[bitPosition / 8]) >> (bitPosition % 8)) & 1;
        bitPosition++;
        return bit;
    };
    const auto readBits = [&](int count) {
        int value = 0;
        for (int i = 0; i < count; ++i) value |= readBit() << i;
        return value;
    };
    const auto readCode = [&](int count, int value = 0) {
        for (int i = 0; i < count; ++i) value = (value << 1) | readBit();
        return value;
    };
    Expect(readBits(3) == 3, "Expected a single block with fixed Huffman codes.");

    std::string text;
    while (true) {
        int symbol = readCode(7);
        if (symbol < 24) {
            symbol += 256;
        } else {
            symbol = readCode(1, symbol);
            if (symbol < 0xC0) symbol -= 0x30;
            else if (symbol < 0xC8) symbol += 280 - 0xC0;
            else symbol = readCode(1, symbol) - 0x190 + 144;
        }
        if (symbol == 256) break;
        if (symbol < 256) {
            text.push_back(static_cast<char>(symbol));
            continue;
        }
        int length = symbol - 254;
        if (symbol == 285) {
            length = 258;
        } else if (symbol >= 265) {
            const int extraBits = (symbol - 261) / 4;
            length = ((4 + (symbol - 261) % 4) << extraBits) + 3;
            length += readBits(extraBits);
        }
        int distance = readCode(5);
        if (distance >= 4) {
            const int extraBits = distance / 2 - 1;
            distance = (2 + distance % 2) << extraBits;
            distance += readBits(extraBits);
        }
        distance++;
        Expect(static_cast<size_t>(distance) <= text.size(), "A match points before the start of the text.");
        for (int i = 0; i < length; ++i) text.push_back(text[text.size() - distance]);
    }
    return text;
}

void RunLogCompressionRoundtripTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("log_compression_roundtrip");
    std::string log;
    unsigned random = 1;
    for (int line = 0; log.size() < 4 * 1024 * 1024; ++line) {
        random = random * 1103515245u + 12345u;
        log += "[12:34:" + std::to_string(line % 60) + "] [HOTKEY] key " + std::to_string(random >> 16) + " state " +
               std::to_string(line) + " mode Fullscreen\n";
    }
    log += std::string(1000, 'a') + std::string("\x00\xFF\x90", 3);

    for (const std::string& text : { log, std::string("ab"), std::string("abcabcabc"), std::string(70000, 'x') }) {
        WriteTextFileUtf8(root / "test.log", text);
        const auto start = std::chrono::steady_clock::now();
        Expect(CompressFileToGzip((root / "test.log").wstring(), (root / "test.log.gz").wstring()), "The log should be compressed.");
        const auto elapsed = std::chrono::steady_clock::now() - start;
        Expect(ReadFixedHuffmanGzip(root / "test.log.gz") == text, "The compressed log should contain the same text.");
        Expect(elapsed < std::chrono::seconds(3), "Compressing a log should not take seconds.");
    }
    WriteTextFileUtf8(root / "test.log", log);
    CompressFileToGzip((root / "test.log").wstring(), (root / "test.log.gz").wstring());
    Expect(std::filesystem::file_size(root / "test.log.gz") * 3 < log.size(), "The compressed log should be much smaller.");
}

void RunLogConcurrentFlushKeepsLinesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("log_concurrent_flush_keeps_lines");
    ResetGlobalTestState(root);
    FlushLogs();
    {
        std::lock_guard<std::mutex> lock(g_logFileMutex);
        logFile.close();
        logFile.clear();
        logFile.open(root / "flush.log", std::ios::binary | std::ios::trunc);
    }
    // Drop what earlier code logged before this file was open.
    FlushLogs();

    constexpr int kLines = 6000;
    std::atomic<bool> stop{ false };
    std::vector<std::thread> flushers;
    for (int i = 0; i < 4; ++i) {
        flushers.emplace_back([&]() {
            while (!stop.load()) { FlushLogs(); }
        });
    }
    for (int i = 0; i < kLines; ++i) { Log("line <" + std::to_string(i) + ">"); }
    stop.store(true);
    for (std::thread& flusher : flushers) { flusher.join(); }
    FlushLogs();
    {
        std::lock_guard<std::mutex> lock(g_logFileMutex);
        logFile.close();
    }

    const std::string text = ReadTextFileUtf8(root / "flush.log");
    int expected = 0;
    for (size_t position = text.find("line <"); position != std::string::npos; position = text.find("line <", position + 1)) {
        const int line = std::stoi(text.substr(position + 6));
        Expect(line == expected, "Expected log line " + std::to_string(expected) + " but found line " + std::to_string(line) + ".");
        expected++;
    }
    Expect(expected == kLines, "Every log line should be written, but only " + std::to_string(expected) + " were.");
}

void RunLogWindowsErrorTextTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::string text = platform::GetSystemErrorText(ERROR_FILE_NOT_FOUND);
    Expect(!text.empty() && text.find_first_of("\r\n") == std::string::npos, "Expected the Windows message on one line.");
    Expect(WideToUtf8(Utf8ToWide(text)) == text, "Expected the Windows message as UTF-8.");
    Expect(platform::GetSystemErrorText(static_cast<int>(0xDEADBEEF)).empty(), "Unknown errors have no message.");
}

void RunLogReleasedSlotReuseTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ProcessQueuedArchivedLogCompressions();

    const std::filesystem::path root = PrepareCaseDirectory("log_released_slot_reuse");
    ResetGlobalTestState(root);
    const std::filesystem::path logsDirectory = root / "logs";

    ScopedLogSessionClaim first(logsDirectory);
    WriteTextFileUtf8(std::filesystem::path(first.session().logFilePath), "released instance log contents");
    SetLocalFileLastWriteTime(std::filesystem::path(first.session().logFilePath), 2024, 1, 3, 4, 5, 6);

    ScopedLogSessionClaim second(logsDirectory);
    WriteTextFileUtf8(std::filesystem::path(second.session().logFilePath), "still-active instance log contents");

    first.Release();

    ScopedLogSessionClaim third(logsDirectory);
    ProcessQueuedArchivedLogCompressions();

    Expect(std::filesystem::path(third.session().logFilePath).filename() == "latest.log",
           "Expected the next claimed session to reuse latest.log after the old owner released it.");
    Expect(third.session().otherOpenInstances.size() == 1,
           "Expected the reused latest.log claim to still observe the other active instance.");
    Expect(std::filesystem::path(third.session().otherOpenInstances.front().logFilePath).filename() == "latest-1.log",
           "Expected the surviving active instance to remain on latest-1.log.");

    const std::vector<std::string> fileNames = ListDirectoryFileNamesSorted(logsDirectory);
    Expect(ContainsFileName(fileNames, "20240103_040506.log.gz"),
           "Expected the released latest.log file to be archived and compressed before reuse.");
    Expect(ContainsFileName(fileNames, "latest-1.log.owner"),
           "Expected the other active instance to retain its owner file.");
    Expect(!ContainsFileName(fileNames, "latest-2.log.owner"),
           "Expected slot reuse to avoid allocating a higher-numbered latest log unnecessarily.");
}

void RunLogHeldLatestLogStaysTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ProcessQueuedArchivedLogCompressions();

    const std::filesystem::path root = PrepareCaseDirectory("log_held_latest_log_stays");
    ResetGlobalTestState(root);
    const std::filesystem::path logsDirectory = root / "logs";
    std::filesystem::create_directories(logsDirectory);
    std::ofstream otherGame(logsDirectory / "latest.log", std::ios::binary);
    otherGame << "log of a game that is still running" << std::flush;

    uint64_t ticks = 0;
    Expect(!platform::GetSettledFileWriteTicks((logsDirectory / "latest.log").wstring(), ticks), "A file that is being written is not settled.");

    // Waiting for the held file would take 300 ms or more on top of the same work without one, which is slow by itself on a
    // busy disk.
    const std::filesystem::path freeDirectory = root / "free_logs";
    const auto fastestClaim = [](const std::filesystem::path& directory) {
        auto fastest = std::chrono::steady_clock::duration::max();
        for (int i = 0; i < 5; ++i) {
            const auto start = std::chrono::steady_clock::now();
            ScopedLogSessionClaim claim(directory);
            fastest = (std::min)(fastest, std::chrono::steady_clock::now() - start);
        }
        return fastest;
    };
    const auto withoutOtherGame = fastestClaim(freeDirectory);
    const auto withOtherGame = fastestClaim(logsDirectory);
    const auto toMs = [](auto duration) { return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(duration).count()); };
    Expect(withOtherGame < withoutOtherGame + std::chrono::milliseconds(200),
           "A log that another program holds must not hold up the start of the game: " + toMs(withOtherGame) + " ms, and " +
               toMs(withoutOtherGame) + " ms without it.");

    ProcessQueuedArchivedLogCompressions();
    const std::vector<std::string> fileNames = ListDirectoryFileNamesSorted(logsDirectory);
    Expect(fileNames.size() == 1 && fileNames.front() == "latest.log", "A log that another program holds should not be archived.");

    otherGame.close();
    Expect(platform::GetSettledFileWriteTicks((logsDirectory / "latest.log").wstring(), ticks), "Expected the write time of the closed log.");
}

void RunLogOpenNextToOtherGameTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ProcessQueuedArchivedLogCompressions();

    const std::filesystem::path root = PrepareCaseDirectory("log_open_next_to_other_game");
    const std::filesystem::path logsDirectory = root / "toolscreen" / "logs";
    std::filesystem::create_directories(logsDirectory);
    ResetGlobalTestState(root / "toolscreen");
    const std::filesystem::path previousDirectory = std::filesystem::current_path();
    std::filesystem::current_path(root);
    ScopeExit cleanup([&] {
        std::filesystem::current_path(previousDirectory);
        logFile.clear();
    });

    ScopedLogSessionClaim otherGame(logsDirectory);
    const std::filesystem::path otherLog(otherGame.session().logFilePath);
    std::ofstream otherStream(otherLog, std::ios::binary);
    otherStream << "log of a game that is still running" << std::flush;
    FlushLogs();

    OpenLatestLog();
    Expect(logFile.is_open(), "Expected a log file.");
    Expect(std::filesystem::path(g_modeFilePath) == root / "toolscreen" / "mode.txt", "Expected mode.txt in the toolscreen folder.");
    Log("line of this game");
    lifecycle::CloseLog();
    otherStream.close();

    const std::string ownLog = ReadRawBytesFromDisk(logsDirectory / "latest-1.log");
    Expect(ownLog.find("line of this game") != std::string::npos && ownLog.find("Toolscreen log session") != std::string::npos,
           "Expected the lines of this game in latest-1.log.");
    Expect(ownLog.find("Could not rename old log") == std::string::npos, "The log of another running game is no reason for a warning.");
    Expect(ReadRawBytesFromDisk(otherLog) == "log of a game that is still running", "The log of the other game must stay as it is.");
    ExpectVectorEquals(ListDirectoryFileNamesSorted(logsDirectory),
                       std::vector<std::string>{ "latest-1.log", "latest.log", "latest.log.owner" },
                       "Expected no archive and no owner file of the closed log.");

    // The other game ends. Its log moves to the archive and this game takes the name.
    otherGame.Release();
    OpenLatestLog();
    lifecycle::CloseLog();
    Expect(ReadRawBytesFromDisk(otherLog).find("Toolscreen log session") != std::string::npos, "Expected latest.log to belong to this game.");
    Expect(!std::filesystem::exists(logsDirectory / "latest-1.log"), "Expected the old logs in the archive.");
}

void RunImageLoadOutdatedDecodeDroppedTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("image_load_outdated_decode_dropped");
    ResetGlobalTestState(root);
    WriteSolidBmpFixtureToDisk(root, "old.bmp", 8, 8, 255, 0, 0);
    WriteSolidBmpFixtureToDisk(root, "new.bmp", 16, 16, 0, 255, 0);
    const std::string oldBytes = ReadRawBytesFromDisk(root / "old.bmp");
    constexpr auto kType = DecodedImageData::UserImage;

    // A pipe gives a decode that waits until the test sends the picture.
    const std::string pipePath = "\\\\.\\pipe\\toolscreen-test-" + std::to_string(GetCurrentProcessId()) + ".bmp";
    auto startSlowLoad = [&]() {
        const HANDLE pipe = CreateNamedPipeW(Utf8ToWide(pipePath).c_str(), PIPE_ACCESS_OUTBOUND, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 0, 0, nullptr);
        Expect(pipe != INVALID_HANDLE_VALUE, "The test should be able to create its pipe.");
        LoadImageAsync(kType, "picture", pipePath, g_toolscreenPath);
        Expect(ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED, "The slow load should open the pipe.");
        return pipe;
    };
    auto finishSlowLoad = [&](HANDLE pipe) {
        DWORD written = 0;
        Expect(WriteFile(pipe, oldBytes.data(), static_cast<DWORD>(oldBytes.size()), &written, nullptr) == TRUE, "Sending the picture should work.");
        FlushFileBuffers(pipe);
        CloseHandle(pipe);
    };
    auto queuedWidths = []() {
        std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
        std::vector<int> widths;
        for (const auto& decoded : g_decodedImagesQueue) { widths.push_back(decoded.width); }
        return widths;
    };
    auto waitForWidths = [&](const std::vector<int>& expected) {
        for (int i = 0; i < 200 && queuedWidths() != expected; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        return queuedWidths() == expected;
    };
    auto staysAt = [&](const std::vector<int>& expected) {
        for (int i = 0; i < 50 && queuedWidths() == expected; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        return queuedWidths() == expected;
    };

    HANDLE pipe = startSlowLoad();
    LoadImageAsync(kType, "picture", "new.bmp", g_toolscreenPath);
    Expect(waitForWidths({ 16 }), "The newer picture should be decoded first.");
    finishSlowLoad(pipe);
    Expect(staysAt({ 16 }), "A slow older decode should not replace the newer picture.");

    pipe = startSlowLoad();
    CancelImageLoad(kType, "picture");
    finishSlowLoad(pipe);
    Expect(staysAt({}), "Removing an image should drop its queued and running loads.");

    pipe = startSlowLoad();
    CancelAllImageLoads();
    finishSlowLoad(pipe);
    Expect(staysAt({}), "Cancelling all loads should drop the running one.");

    pipe = startSlowLoad();
    finishSlowLoad(pipe);
    Expect(waitForWidths({ 8 }), "A load started after a cancel should be delivered.");
    CancelAllImageLoads();
}

void RunProfilerExitedThreadLifetimeTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::filesystem::path root = PrepareCaseDirectory("profiler_exited_thread_lifetime");
    ResetGlobalTestState(root);

    Profiler& profiler = Profiler::GetInstance();
    profiler.Clear();
    profiler.SetEnabled(true);
    profiler.StartProcessingThread();

    std::atomic<bool> releaseWorker{ false };
    std::thread worker([&] {
        while (!releaseWorker.load(std::memory_order_acquire)) {
            PROFILE_SCOPE("Short-lived worker scope");
            std::this_thread::yield();
        }
    });
    for (int iteration = 0; iteration < 20; ++iteration) {
        profiler.Clear();
        std::this_thread::yield();
    }
    releaseWorker.store(true, std::memory_order_release);
    worker.join();

    // Processing after the worker's thread-local storage is destroyed must
    // not dereference a stale registry pointer.
    profiler.EndFrame();
    profiler.EndFrame();

    profiler.StopProcessingThread();
    profiler.Clear();
    profiler.SetEnabled(false);
}

void RunNinjabrainExtremePredictionPayloadTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    NinjabrainData data;
    ApplyNinjabrainStrongholdEvent(
        R"({"resultType":"TRIANGULATION","playerPosition":{"xInOverworld":0.0,"zInOverworld":0.0,"horizontalAngle":1e300},"predictions":[{"chunkX":2147483647,"chunkZ":-2147483648,"certainty":0.5,"overworldDistance":1.0}]})",
        data,
        {});

    Expect(data.validPrediction, "Expected the extreme prediction payload to remain parseable.");
    Expect(data.strongholdX == (std::numeric_limits<int>::max)(),
           "Expected an overflowing positive chunk coordinate to saturate.");
    Expect(data.strongholdZ == (std::numeric_limits<int>::min)(),
           "Expected an overflowing negative chunk coordinate to saturate.");
    Expect(data.predictionAngles[0].valid && std::isfinite(data.predictionAngles[0].neededCorrection),
           "Expected huge angles to normalize to a finite value without an unbounded loop.");
}

void RunNinjabrainKeepsNewestThrowsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const auto payload = [](int throwCount) {
        std::string throws;
        for (int i = 1; i <= throwCount; ++i) {
            throws += std::string(i > 1 ? "," : "") + R"({"angle":)" + std::to_string(i) + R"(.0,"angleWithoutCorrection":)" +
                      std::to_string(i) + R"(.0,"correction":0.1,"type":"NORMAL"})";
        }
        return R"({"resultType":"TRIANGULATION","eyeThrows":[)" + throws + R"(],"predictions":[]})";
    };

    NinjabrainData data;
    ApplyNinjabrainStrongholdEvent(payload(static_cast<int>(kNinjabrainThrowLimit) + 2), data, {});
    Expect(data.eyeCount == static_cast<int>(kNinjabrainThrowLimit), "Expected as many throws as fit.");
    ExpectFloatNear(static_cast<float>(data.lastAngle), static_cast<float>(kNinjabrainThrowLimit + 2), "Expected the angle of the newest throw.");
    ExpectFloatNear(static_cast<float>(data.throws[0].angle), 3.0f, "Expected the oldest throws to be left out.");

    // A throw past the limit is a new throw, so the adjustments of the one before it no longer count.
    data.correctionIncrements151 = 3;
    ApplyNinjabrainStrongholdEvent(payload(static_cast<int>(kNinjabrainThrowLimit) + 3), data, {});
    Expect(data.correctionIncrements151 == 0, "Expected a new throw to start without adjustments.");
}

void RunNinjabrainInvalidAddressReportsOfflineTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("ninjabrain_invalid_address_reports_offline"));
    for (const char* address : { "https://127.0.0.1:60000", "http://127.0.0.1:99999", "ftp://x" }) {
        std::atomic<int> disconnects{ 0 };
        NinjabrainApiSessionCallbacks callbacks;
        callbacks.onStrongholdDisconnect = [&](const std::string&) { ++disconnects; };
        {
            NinjabrainApiSession session(address, callbacks);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (disconnects.load() == 0 && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        Expect(disconnects.load() > 0, std::string("Expected an address that cannot work to be reported as offline: ") + address);
    }
}

void RunValidateImageFileNonAsciiPathTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    static const unsigned char kOnePixelPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4,
        0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
        0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99, 0x3D, 0x1D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
        0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};

    const std::filesystem::path root = PrepareCaseDirectory("validate_image_file_non_ascii_path");
    const std::filesystem::path unicodeDir = root / L"caf\u00E9_\u65E5\u672C";
    std::error_code error;
    std::filesystem::create_directories(unicodeDir, error);
    Expect(!error, "Failed to create the non-ASCII test directory.");

    const std::filesystem::path imagePath = unicodeDir / L"pixel.png";
    {
        std::ofstream out(imagePath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(kOnePixelPng), sizeof(kOnePixelPng));
    }
    Expect(std::filesystem::exists(imagePath), "Failed to write the PNG into the non-ASCII directory.");

    const std::string result = ValidateImageFile(WideToUtf8(imagePath.wstring()), L"");
    Expect(result.empty(), "Expected ValidateImageFile to accept a PNG under a non-ASCII directory, got: " + result);
}

void RunValidateImageFileMissingShareTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::string result = ValidateImageFile("\\\\localhost\\toolscreen_missing_share\\image.png", L"");
    Expect(result == "File does not exist", "Expected a path on a missing share to be reported as missing, got: " + result);
}

void RunUploadRedactsBrowserOverlaysTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::pair<const char*, const char*> urls[] = {
        { "https://alerts.example.com/box/abc123?key=abc123#abc123", "https://alerts.example.com/<redacted>" },
        { "https://user:abc123@alerts.example.com:8080?key=abc123", "https://alerts.example.com:8080/<redacted>" },
        { "https://example.com", "https://example.com" },
        { "file:///C:/widgets/abc123.html", "file:///<redacted>" },
        { "alerts.example.com/abc123", "<redacted>" },
        { "data:text/html,abc123", "<redacted>" },
        { "", "" },
    };

    Config config;
    for (const auto& [url, expected] : urls) {
        BrowserOverlayConfig overlay;
        overlay.url = url;
        config.browserOverlays.push_back(overlay);
    }
    config.browserOverlays.front().customCss = "body { background: url(https://example.com/abc123); }";

    RedactBrowserOverlaySecrets(config);

    for (size_t i = 0; i < std::size(urls); ++i) {
        Expect(config.browserOverlays[i].url == urls[i].second,
               std::string("Unexpected redaction of ") + urls[i].first + ": " + config.browserOverlays[i].url);
    }
    std::string toml;
    Expect(SerializeConfigToTomlString(config, toml), "Expected the redacted config to serialize.");
    Expect(toml.find("abc123") == std::string::npos, "Expected no part of a browser overlay secret in the uploaded config.");

    const std::string response = RedactMclogsResponse(R"({"success":true,"url":"https://mclo.gs/x","token":"abc123"})");
    Expect(response.find("abc123") == std::string::npos && response.find("https://mclo.gs/x") != std::string::npos,
           "Expected the logged upload answer to keep the link and drop the delete token, got: " + response);
    Expect(RedactMclogsResponse(R"({"token":"abc123)").find("abc123") == std::string::npos,
           "Expected no token from an upload answer that was cut off.");
    Expect(RedactMclogsResponse("Bad gateway") == "Bad gateway", "Expected other answers to be logged as they are.");
}

void RunUploadTrimsLogMiddleTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    std::string log;
    for (int i = 1; i <= 1000; ++i) { log += "line " + std::to_string(i) + "\n"; }
    Expect(TrimLogMiddle(log, 1001, log.size()) == log, "Expected a log within the limits to stay whole.");

    for (const auto& [maxLines, maxBytes] : { std::pair<size_t, size_t>{ 100, log.size() }, std::pair<size_t, size_t>{ 1000, 2000 } }) {
        const std::string trimmed = TrimLogMiddle(log, maxLines, maxBytes);
        Expect(static_cast<size_t>(std::count(trimmed.begin(), trimmed.end(), '\n')) <= maxLines && trimmed.size() <= maxBytes,
               "Expected the trimmed log to fit the limits.");
        Expect(trimmed.starts_with("line 1\n") && trimmed.ends_with("\nline 1000\n"), "Expected both ends of the log to be kept.");
        Expect(trimmed.find("line 950\n") != std::string::npos && trimmed.find("line 500\n") == std::string::npos &&
                   trimmed.find(" lines removed ...]\n") != std::string::npos,
               "Expected lines to be removed from the middle.");
    }
    Expect(TrimLogMiddle(std::string(5000, 'x'), 10, 1000).size() <= 1000, "Expected one very long line to fit the limits.");
}

void RunBrowserOverlayHelpersTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::pair<const char*, const char*> urls[] = {
        { "twitch.tv/name", "https://twitch.tv/name" },
        { "example.com", "https://example.com" },
        { "127.0.0.1:8080/chat", "http://127.0.0.1:8080/chat" },
        { "localhost/chat", "http://localhost/chat" },
        { "https://example.com", "" },
        { "about:blank", "" },
        { "C:\\overlay.html", "" },
        { "C:/overlay.html", "" },
        { "h", "" },
        { "", "" },
    };
    for (const auto& [url, expected] : urls) {
        const std::string actual = GetBrowserOverlayRetryUrl(url);
        Expect(actual == expected, std::string("Wrong address to retry for \"") + url + "\": " + actual);
    }

    Expect(ShouldReloadBrowserOverlay(true, 0, 0) && ShouldReloadBrowserOverlay(true, 60000, 10),
           "A requested reload should not wait for the reload interval.");
    Expect(!ShouldReloadBrowserOverlay(false, 0, 1000000), "Without a reload interval nothing should reload by itself.");
    Expect(!ShouldReloadBrowserOverlay(false, 60000, 59999) && ShouldReloadBrowserOverlay(false, 60000, 60000),
           "The reload interval should reload the page when it has passed.");

    // Every overlay always has a new frame, as when the pages change faster than frames can be decoded.
    std::map<std::string, int> pending{ { "a", 0 }, { "b", 0 }, { "c", 0 } };
    std::string served, order;
    for (int i = 0; i < 6; ++i) {
        const auto next = NextBrowserOverlayInTurn(pending, served);
        served = next->first;
        order += served;
    }
    Expect(order == "abcabc", "Every browser overlay should get its turn, got: " + order);
    pending.erase("c");
    Expect(NextBrowserOverlayInTurn(pending, "c")->first == "a", "A removed overlay should not end the turns.");
}

void RunCustomCursorNamesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("custom_cursor_names");
    ResetGlobalTestState(root);
    // The game's folder comes first in the search for the Toolscreen folder.
    const std::filesystem::path cursorsPath = root / "toolscreen" / "cursors";
    std::filesystem::create_directories(cursorsPath);
    const std::vector<std::wstring> names = { L"Caf\u00E9", L"\u8981\u585E", L"zz plain" };
    for (const std::wstring& name : names) { WriteTestCursorFile(cursorsPath / (name + L".CUR")); }
    const std::filesystem::path previousDirectory = std::filesystem::current_path();
    std::filesystem::current_path(root);
    CursorTextures::RefreshCursorDefinitions();
    const std::vector<std::string> available = CursorTextures::GetAvailableCursorNames();

    std::vector<std::string> missing;
    for (const std::wstring& name : names) {
        std::wstring path;
        bool isIcon = false;
        const std::string utf8 = Narrow(name);
        if (std::find(available.begin(), available.end(), utf8) == available.end() ||
            !CursorTextures::GetCursorPathByName(utf8, path, isIcon) || !std::filesystem::exists(path)) {
            missing.push_back(utf8);
        }
    }

    // The name also has to survive in the config.
    Config config;
    config.cursors.title.cursorName = Narrow(names[1]);
    toml::table table;
    ConfigToToml(config, table);
    std::ostringstream text;
    text << table;
    Config loaded;
    ConfigFromToml(toml::parse(text.str()), loaded);

    std::filesystem::current_path(previousDirectory);
    CursorTextures::RefreshCursorDefinitions();
    Expect(missing.empty(), "Expected every cursor file to be available by its name, missing: " + (missing.empty() ? "" : missing[0]));
    Expect(loaded.cursors.title.cursorName == Narrow(names[1]), "Expected a cursor name in another language to be kept in the config.");
}

void RunCustomThemeKeepsPresetColorsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareDefaultConfigForGui("settings_custom_theme_keeps_preset_colors", false);
    RenderSettingsFrame(window, trc("tabs.appearance"));

    g_config.appearance.theme = "Light";
    g_config.appearance.customColors = { { "Text", { 1.0f, 0.0f, 0.0f, 1.0f } } };
    ApplyAppearanceConfig();
    const ImGuiStyle preset = ImGui::GetStyle();

    // The same steps as editing one color in the tab.
    const Color edited{ 0.25f, 0.5f, 0.75f, 1.0f };
    SwitchToCustomTheme();
    g_config.appearance.customColors["Button"] = edited;
    SaveAndReloadCurrentConfig();
    ExpectConfigLoadSucceeded("settings_custom_theme_keeps_preset_colors reload");
    Expect(g_config.appearance.theme == "Custom", "Expected a color edit to select the custom theme.");

    ImGui::GetStyle() = ImGuiStyle();
    ApplyAppearanceConfig();
    for (const ImGuiCol index : { ImGuiCol_WindowBg, ImGuiCol_Text, ImGuiCol_FrameBg, ImGuiCol_Tab, ImGuiCol_TabDimmed, ImGuiCol_TextLink,
                                  ImGuiCol_TableBorderStrong, ImGuiCol_InputTextCursor }) {
        const ImVec4& expected = preset.Colors[index];
        const ImVec4& actual = ImGui::GetStyle().Colors[index];
        Expect(std::fabs(expected.x - actual.x) < 0.01f && std::fabs(expected.y - actual.y) < 0.01f && std::fabs(expected.z - actual.z) < 0.01f,
               std::string("Expected editing one color to keep the preset's ") + ImGui::GetStyleColorName(index) + ".");
    }
    Expect(std::fabs(ImGui::GetStyle().Colors[ImGuiCol_Button].x - edited.r) < 0.01f, "Expected the edited color to be kept.");

    // A new font size reads the theme file again, which can happen before the edit was written to it.
    SaveTheme();
    g_config.appearance.customColors["Button"] = { 0.75f, 0.5f, 0.25f, 1.0f };
    RequestDeferredThemeSave();
    ConfigureImGuiFontsAndStyleForCurrentContext(1.0f);
    Expect(std::fabs(g_config.appearance.customColors["Button"].r - 0.75f) < 0.01f, "Expected a font change to keep a new color.");
}

void RunImageAppearsLaterTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("image_appears_later");
    ResetGlobalTestState(root);
    WriteTextFileUtf8(root / "present.png", "image");
    std::vector<ImageConfig> images(2);
    images[0].name = "Present";
    images[0].path = "present.png";
    images[1].name = "Later";
    images[1].path = "later.png";
    const auto check = [&]() {
        std::string names;
        for (const ImageConfig& image : FindImagesToReload(images)) { names += image.name + ";"; }
        return names;
    };

    g_allImagesLoaded.store(true);
    Expect(check() == "", "Images that exist at startup are already loaded.");
    WriteTextFileUtf8(root / "later.png", "image");
    g_allImagesLoaded.store(false);
    Expect(check() == "", "Loading all images also loads a file that appears before it.");
    g_allImagesLoaded.store(true);
    Expect(check() == "Later;", "An image should be loaded when its file appears.");
    Expect(check() == "", "An unchanged image should not be loaded again.");
    SetLocalFileLastWriteTime(root / "present.png", 2024, 1, 2, 3, 4, 5);
    Expect(check() == "Present;", "A changed image should be loaded again.");
    g_allImagesLoaded.store(false);
}

void RunTranslationFallbackTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("translation_fallback"));
    const std::vector<const char*> keys = { "button.close", "settings.delay_rendering_until_finished", "font.preset.open_sans" };
    std::vector<const char*> englishTexts;
    std::vector<std::string> englishCopies;
    for (const char* key : keys) {
        englishTexts.push_back(trc(key));
        englishCopies.push_back(englishTexts.back());
    }

    Expect(LoadTranslationOrEnglish("zh_CN"), "Expected the Chinese translation to load.");
    Expect(tr(keys[1]) != englishCopies[1], "Expected a translated text.");
    for (size_t i = 0; i < keys.size(); ++i) {
        Expect(englishCopies[i] == englishTexts[i], "Texts of the current frame should stay valid after switching the language.");
    }
    Expect(!LoadTranslationOrEnglish("xx_XX"), "Expected an unknown language to be reported.");
    for (size_t i = 0; i < keys.size(); ++i) {
        Expect(tr(keys[i]) == englishCopies[i], "An unknown language should fall back to English.");
    }
}

void RunMinecraftVersionIdsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const auto parse = [](const std::string& id) {
        const GameVersion version = ParseMinecraftVersionId(id);
        if (!version.valid) return std::string("unknown");
        return std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch) +
               (version.prerelease ? " pre" : "");
    };
    const std::vector<std::pair<std::string, std::string>> cases = {
        { "1.16.1", "1.16.1" },
        { "1.21.4-pre1", "1.21.4 pre" },
        { "26.4-snapshot-2", "26.4.0 pre" },
        { "17w06a", "unknown" },
        { "17w43a", "1.13.0 pre" },
        { "20w14infinite", "1.16.0 pre" },
        { "24w14a", "1.20.5 pre" },
        { "25w14craftmine", "1.21.5 pre" },
        { "25w46a", "1.21.11 pre" },
        { "fabric-loader-0.16.14-1.21.4", "1.21.4" },
        { "fabric-loader-0.16.14-24w14a", "1.20.5 pre" },
        { "quilt-loader-0.20.0-beta.9-1.19.2", "1.19.2" },
        { "latest", "unknown" },
        { "26.2-pre-2", "26.2.0 pre" },
        { "1.21.4-rc3", "1.21.4 pre" },
        { "26.2-forge-64.0.1", "26.2.0" },
        { "1.20.1-forge-47.2.0", "1.20.1" },
        { "26.2-OptiFine_HD_U_J8", "26.2.0" },
        { "neoforge-21.1.77", "1.21.1" },
        { "neoforge-20.4.237", "1.20.4" },
        { "neoforge-21.0.167-beta", "1.21.0" },
        { "neoforge-26.1.2.7-beta", "26.1.2" },
        { "neoforge-26.2.0.0-alpha.1+snapshot-3", "26.2.0 pre" },
        { "neoforge-0.25w14craftmine.3-beta", "unknown" },
    };
    for (const auto& [id, expected] : cases) {
        Expect(parse(id) == expected, "Expected " + id + " to be " + expected + ", but it was " + parse(id) + ".");
    }

    const std::filesystem::path root = PrepareCaseDirectory("minecraft_version_ids");
    WriteTextFileUtf8(root / "mmc-pack.json", R"({"components":[{"cachedName":"Minecraft","version":"24w14a"}]})");
    Expect(IsResolutionChangeSupported(ParseMinecraftVersionFromMMCPack((root / "mmc-pack.json").wstring())),
           "Modes should work in a snapshot instance.");

    WriteTextFileUtf8(root / "mmc-pack.json",
                      R"({"components":[{"uid":"org.lwjgl3","version":"3.3.3"},{"uid":"net.minecraft","version":"1.21.1"}]})");
    const GameVersion unnamed = ParseMinecraftVersionFromMMCPack((root / "mmc-pack.json").wstring());
    Expect(unnamed.valid && unnamed.minor == 21 && unnamed.patch == 1, "Expected the version of an instance without cached names.");
    WriteTextFileUtf8(root / "mmc-pack.json", R"({"components":[{"uid":"net.minecraft","version":"1.8.9"},)"
                                              R"({"cachedName":"Minecraft","uid":"custom.minecraft","version":"1.16.1"}]})");
    Expect(ParseMinecraftVersionFromMMCPack((root / "mmc-pack.json").wstring()).minor == 16, "Expected the cached name to decide first.");

    const std::filesystem::path arguments = root / "java arguments.txt";
    WriteTextFileUtf8(arguments, "-cp \"a.jar\"\nnet.minecraft.client.main.Main\n--version\n\"1.21.4\"\n");
    const std::wstring read = ReadJavaArgumentFiles({ L"C:\\Java\\bin\\java.exe", L"-Xmx2G", L"@" + arguments.wstring(), L"@missing.txt", L"@@escaped" });
    Expect(read.find(L"--version\n1.21.4\n") != std::wstring::npos, "Expected the version flag from the argument file.");
    Expect(ReadJavaArgumentFiles({ L"java.exe", L"--version", L"1.21.4" }).empty(), "Expected nothing without an argument file.");
}

void RunLogEarlyInitLinesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("log_early_init_lines");
    ResetGlobalTestState(root);
    FlushLogs();
    const auto logged = [&](const std::function<void()>& write) {
        {
            std::lock_guard<std::mutex> lock(g_logFileMutex);
            logFile.close();
            logFile.clear();
            logFile.open(root / "init.log", std::ios::binary | std::ios::trunc);
        }
        HoldInitLinesForTest();
        LogCategory("init", "early line one");
        LogCategory("init", "early line two");
        write();
        FlushLogs();
        std::lock_guard<std::mutex> lock(g_logFileMutex);
        logFile.close();
        return ReadTextFileUtf8(root / "init.log");
    };
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };

    std::string text = logged([] { ReleaseHeldInitLines(true); });
    Expect(has(text, "early line one") && has(text, "early line two"), "Expected early lines in the log when init logging is on.");
    text = logged([] { ReleaseHeldInitLines(false); });
    Expect(!has(text, "early line"), "Expected no early lines when init logging is off.");
    text = logged([] {
        LogLastHeldInitLine();
        ReleaseHeldInitLines(false);
    });
    Expect(!has(text, "early line one") && has(text, "early line two"), "Expected the failure line without the lines before it.");

    text = logged([] {
        g_config.debug.logInit = true;
        Expect(SaveConfigToTomlFile(g_config, (std::filesystem::path(g_toolscreenPath) / "config.toml").wstring()),
               "Expected to write the config.");
        LoadConfig();
    });
    ReleaseHeldInitLines(false);
    Expect(has(text, "early line one"), "Expected loading a config with init logging on to write the early lines.");
}

void RunNewItemNameSkipsUsedNamesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("settings_new_item_name_skips_used_names"));

    g_config.mirrors.clear();
    Expect(MakeUniqueItemName("New Mirror", g_config.mirrors.size(), &HasDuplicateMirrorName) == "New Mirror 1",
           "Expected the first mirror to be number 1.");

    // Mirrors 1 to 3 were added and the first one was deleted.
    g_config.mirrors.resize(2);
    g_config.mirrors[0].name = "New Mirror 2";
    g_config.mirrors[1].name = "New Mirror 3";
    Expect(MakeUniqueItemName("New Mirror", g_config.mirrors.size(), &HasDuplicateMirrorName) == "New Mirror 4",
           "Expected a new mirror to skip a name that is still in use.");
}

void RunModeFileKeepsNewestModeTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("mode_file_keeps_newest_mode");
    ResetGlobalTestState(root);
    for (int round = 0; round < 30; ++round) {
        const std::string newest = "newest" + std::to_string(round);
        for (const char* mode : { "A", "B", "C", "D" }) { WriteCurrentModeToFile(mode); }
        WriteCurrentModeToFile(newest);
        // Every switch writes the newest mode, so a late write can empty the file for a moment. An older mode would stay.
        const auto becomesNewest = [&] {
            for (int wait = 0; wait < 1000; ++wait) {
                std::ifstream file(root / "mode.txt", std::ios::binary); // Not there before the first write
                if (std::string(std::istreambuf_iterator<char>(file), {}) == newest) return true;
                Sleep(5);
            }
            return false;
        };
        Expect(becomesNewest(), "The mode file should get the newest mode.");
        Sleep(10);
        Expect(becomesNewest(), "The mode file should keep the newest mode.");
    }
}

void RunModeSwitchPostsSizeAfterPublishTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    DummyWindow window(kWindowWidth, kWindowHeight, false);
    ResetGlobalTestState(PrepareCaseDirectory("mode_switch_posts_size_after_publish"));
    ModeConfig thin;
    thin.id = "Thin";
    thin.width = 300;
    thin.height = 700;
    ModeConfig wide = thin;
    wide.id = "Wide";
    wide.width = 900;
    wide.height = 200;
    g_config.modes = { thin, wide };
    g_config.defaultMode = "Wide";
    PublishConfigSnapshot();
    PublishCurrentModeForTests("Wide");

    const auto takeResize = [&]() -> LPARAM {
        MSG message{};
        LPARAM size = 0;
        while (PeekMessageW(&message, window.hwnd(), WM_SIZE, WM_SIZE, PM_REMOVE)) { size = message.lParam; }
        return size;
    };
    takeResize();
    // The window thread uses the published mode for this message, so it must not arrive before the mode is published.
    StartModeTransition("Wide", "Thin", 900, 200, 0, 0, 300, 700, 0, 0, thin);
    Expect(takeResize() == 0, "Preparing the transition should not resize the game yet.");
    Expect(SwitchToMode("Thin", "test", true), "Expected the switch to work.");
    Expect(takeResize() == MAKELPARAM(300, 700), "The switch should resize the game to the new mode.");
    Expect(GetPublishedCurrentModeId() == "Thin", "The switch should publish the new mode.");

    // Marks the hidden window as minimised without showing it. GLFW keeps its fullscreen window topmost.
    SetWindowLongPtrW(window.hwnd(), GWL_STYLE, GetWindowLongPtrW(window.hwnd(), GWL_STYLE) | WS_MINIMIZE);
    Expect(SwitchToMode("Wide", "test", true), "Expected the switch to work while minimised.");
    Expect(takeResize() == MAKELPARAM(900, 200), "A minimised window should be resized at once.");
    SetWindowPos(window.hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    takeResize();
    Expect(SwitchToMode("Thin", "test", true), "Expected the switch to work while minimised in fullscreen.");
    Expect(takeResize() == 0, "A minimised fullscreen window should be left alone.");
}

void RunModeTransitionSnapshotLockTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_transition_snapshot_lock"));
    const auto waitsForLock = [](auto lock, const std::function<void()>& run) {
        std::atomic<bool> done{ false };
        std::thread thread([&]() {
            run();
            done.store(true);
        });
        Sleep(100);
        const bool waited = !done.load();
        lock.unlock();
        thread.join();
        return waited;
    };
    ModeConfig mode;
    mode.id = "A mode with a long name that needs its own memory";
    mode.width = 300;
    mode.height = 700;
    Expect(waitsForLock(std::shared_lock(g_viewportTransitionSnapshotLock),
                        [&]() { StartModeTransition("Fullscreen", mode.id, 10, 10, 0, 0, 300, 700, 5, 6, mode); }),
           "A new transition should not be published while another thread reads the last one.");

    std::string modeId;
    Expect(waitsForLock(std::unique_lock(g_viewportTransitionSnapshotLock), [&]() { GetViewportTransitionTargetModeId(modeId); }) &&
               waitsForLock(std::unique_lock(g_viewportTransitionSnapshotLock), []() { GetViewportTransitionGeometry(); }) &&
               waitsForLock(std::unique_lock(g_viewportTransitionSnapshotLock), []() { GetModeTransitionState(); }),
           "Readers should wait while a transition is published.");
    const ViewportTransitionGeometry geometry = GetViewportTransitionGeometry();
    Expect(modeId == mode.id && geometry.active && geometry.toWidth == 300 && geometry.toHeight == 700 && geometry.toX == 5 &&
               geometry.toY == 6,
           "Readers should get the published transition.");

    std::lock_guard<std::mutex> lock(g_modeTransitionMutex);
    g_modeTransition = {};
    g_viewportTransitionSnapshots[0] = {};
    g_viewportTransitionSnapshots[1] = {};
}

void RunModeBorderlessFollowsWindowTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    // Fully transparent, because restoring a minimised window shows it.
    HWND hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 50, 50, 300, 200,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Expect(hwnd != nullptr, "Failed to create the borderless test window.");
    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    MONITORINFO monitor{ sizeof(monitor) };
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
    const auto isBorderless = [&]() {
        RECT rect{};
        GetWindowRect(hwnd, &rect);
        return !IsIconic(hwnd) && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == 0 && EqualRect(&rect, &monitor.rcMonitor);
    };

    ToggleBorderlessWindowedFullscreen(hwnd);
    Expect(isBorderless(), "The first toggle should make the window borderless.");
    ToggleBorderlessWindowedFullscreen(hwnd);
    Expect(!isBorderless(), "The second toggle should restore the window.");
    ToggleBorderlessWindowedFullscreen(hwnd);
    Expect(isBorderless(), "The third toggle should make the window borderless again.");

    // What the game does when it leaves its own fullscreen.
    SetWindowLongPtrW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW);
    SetWindowPos(hwnd, nullptr, 50, 50, 300, 200, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ToggleBorderlessWindowedFullscreen(hwnd);
    Expect(isBorderless(), "A toggle should make a window with a border borderless.");
    ToggleBorderlessWindowedFullscreen(hwnd);

    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    Expect(IsIconic(hwnd) != FALSE, "Expected the test window to be minimised.");
    ToggleBorderlessWindowedFullscreen(hwnd);
    Expect(isBorderless(), "A minimised window should be restored and made borderless.");
    DestroyWindow(hwnd);
}

void RunModePlatformWindowQueriesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    // Fully transparent, as in the test above.
    HWND hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 50, 50, 300, 200,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Expect(hwnd != nullptr, "Failed to create the test window.");
    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    const WNDPROC previousOriginalWndProc = g_originalWndProc;
    ScopeExit cleanup([&] {
        g_originalWndProc = previousOriginalWndProc;
        if (IsWindow(hwnd)) { DestroyWindow(hwnd); }
    });

    RECT client{};
    GetClientRect(hwnd, &client);
    POINT origin{};
    ClientToScreen(hwnd, &origin);
    MONITORINFO monitor{ sizeof(monitor) };
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);

    int width = 0;
    int height = 0;
    Expect(platform::GetClientSize(hwnd, width, height) && width == client.right && height == client.bottom, "Expected the size of the client area.");
    ScreenRect rect;
    Expect(platform::GetClientRectOnScreen(hwnd, rect) && rect.left == origin.x && rect.top == origin.y && rect.right == origin.x + width &&
               rect.bottom == origin.y + height,
           "Expected the client area in screen positions.");
    Expect(platform::GetDisplayRect(hwnd, rect) && rect.left == monitor.rcMonitor.left && rect.top == monitor.rcMonitor.top &&
               rect.right == monitor.rcMonitor.right && rect.bottom == monitor.rcMonitor.bottom,
           "Expected the whole display of the window.");
    int displayWidth = 0;
    int displayHeight = 0;
    Expect(GetMonitorSizeForWindow(hwnd, displayWidth, displayHeight) && displayWidth == rect.right - rect.left && displayHeight == rect.bottom - rect.top,
           "Expected the size of that display.");

    Expect(platform::IsWindowUsable(hwnd) && platform::IsWindowOfThisProcess(hwnd), "Expected a new window to be usable.");
    Expect(platform::IsWindowUsable(GetDesktopWindow()) && !platform::IsWindowOfThisProcess(GetDesktopWindow()),
           "The desktop belongs to another process.");
    bool isWindowThread = true;
    std::thread([&] { isWindowThread = platform::IsWindowThread(hwnd); }).join();
    Expect(platform::IsWindowThread(hwnd) && !isWindowThread, "Only the thread that created the window handles its events.");

    Expect(platform::HasWindowFrame(hwnd), "Expected a window with a title bar.");
    platform::ToggleBorderless(hwnd);
    Expect(!platform::HasWindowFrame(hwnd), "A borderless window has no title bar.");
    platform::ToggleBorderless(hwnd);

    const UINT toggleMessage = GetToolscreenBorderlessToggleMessageId();
    MSG message{};
    g_originalWndProc = nullptr;
    Expect(!platform::QueueBorderlessToggle(hwnd) && !PeekMessageW(&message, hwnd, toggleMessage, toggleMessage, PM_REMOVE),
           "Nothing would handle the request before Toolscreen has the window's messages.");
    g_originalWndProc = &DefWindowProcW;
    Expect(platform::QueueBorderlessToggle(hwnd) && PeekMessageW(&message, hwnd, toggleMessage, toggleMessage, PM_REMOVE),
           "Expected the request to wait in the window's queue.");

    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    Expect(platform::GetClientSize(hwnd, width, height) && width == 0 && height == 0, "A minimised window has no client area.");
    Expect(!platform::GetClientRectOnScreen(hwnd, rect), "An empty client area has no place on the screen.");

    DestroyWindow(hwnd);
    for (const platform::WindowHandle window : { platform::WindowHandle(hwnd), platform::WindowHandle(nullptr) }) {
        Expect(!platform::IsWindowUsable(window) && !platform::IsWindowOfThisProcess(window) && !platform::IsWindowThread(window) &&
                   !platform::HasWindowFrame(window) && !platform::IsWindowFocused(window) && !platform::GetClientSize(window, width, height) &&
                   !platform::GetClientRectOnScreen(window, rect) && !platform::RequestGameResize(window, 300, 200, "test"),
               "A missing window should answer no to everything.");
    }
}

void RunModeRenameUpdatesReferencesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetProfileTestState("mode_rename_updates_references");

    ModeConfig mode;
    mode.id = "Old Name";
    mode.width = 400;
    mode.height = 300;
    g_config.modes.push_back(mode);
    const size_t modeIndex = g_config.modes.size() - 1;

    HotkeyConfig asSecondary;
    asSecondary.keys = { 'H' };
    asSecondary.mainMode = "Fullscreen";
    asSecondary.secondaryMode = "old name";
    asSecondary.altSecondaryModes.push_back({ { 'J' }, "Old Name" });
    HotkeyConfig asMain;
    asMain.keys = { 'K' };
    asMain.mainMode = "Old Name";
    asMain.secondaryMode = "Thin";
    g_config.hotkeys = { asSecondary, asMain };
    g_config.defaultMode = "Old Name";
    g_config.ninjabrainOverlay.allowedModes = { "Fullscreen", "Old Name" };
    PublishConfigSnapshot();
    ResetAllHotkeySecondaryModes();
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = "Old Name";
        PublishCurrentModeIdBuffer(g_currentModeId);
    }

    RenameMode(modeIndex, "New Name");

    Expect(g_config.modes[modeIndex].id == "New Name", "Expected the mode to be renamed.");
    Expect(!RemoveInvalidHotkeyModeReferences(g_config), "Expected no hotkey to point at the old name.");
    Expect(g_config.hotkeys.size() == 2 && g_config.hotkeys[0].mainMode == "Fullscreen" && g_config.hotkeys[0].secondaryMode == "New Name" &&
               g_config.hotkeys[0].altSecondaryModes.size() == 1 && g_config.hotkeys[0].altSecondaryModes[0].mode == "New Name",
           "Expected secondary and alternate modes to follow the rename.");
    Expect(g_config.hotkeys[1].mainMode == "New Name" && g_config.hotkeys[1].secondaryMode == "Thin",
           "Expected main modes to follow the rename.");
    Expect(g_config.defaultMode == "New Name", "Expected the default mode to follow the rename.");
    Expect(g_config.ninjabrainOverlay.allowedModes == std::vector<std::string>({ "Fullscreen", "New Name" }),
           "Expected the Ninjabrain overlay modes to follow the rename.");
    Expect(GetHotkeySecondaryMode(0) == "New Name" && GetHotkeySecondaryMode(1) == "Thin",
           "Expected the running hotkey state to follow the rename.");
    Expect(GetPublishedCurrentModeId() == "New Name", "Expected the active mode to follow the rename.");
    const auto snapshot = GetConfigSnapshot();
    Expect(snapshot && GetModeFromSnapshot(*snapshot, GetPublishedCurrentModeId()) != nullptr,
           "Expected other threads to find the active mode in the published config.");

    // References lead to the first of two names that differ only by case, so renaming the second must not move them.
    ModeConfig second = g_config.modes[modeIndex];
    second.id = "new name";
    g_config.modes.push_back(second);
    PublishConfigSnapshot();
    RenameMode(modeIndex + 1, "Other");
    Expect(g_config.defaultMode == "New Name" && g_config.hotkeys[1].mainMode == "New Name" && GetHotkeySecondaryMode(0) == "New Name" &&
               GetPublishedCurrentModeId() == "New Name",
           "Expected references to stay with the first of two similar names.");
}

// Draws a settings tab with all of its sections open.
void RenderOpenSettingsTab(DummyWindow& window, const std::string& tab, const std::string& subTab) {
    ScopedTabSelection selection(tab.c_str(), subTab.empty() ? nullptr : subTab.c_str());
    RequestGuiTestSetConfigSearchQuery(std::string()); // a search left by another test would hide sections
    Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly.");
    ImGui::LogToBuffer(20);
    RenderSettingsGUI();
    ImGui::LogFinish();
    window.EndFrame();
}

// Scrolls to a control, presses the mouse on its middle and drags a little to the right.
void DragSettingsControl(DummyWindow& window, const std::string& tab, const std::string& subTab, const std::string& id) {
    ResetGuiTestInteractionRects();
    for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, subTab); }
    ImGuiWindow* scrolled = nullptr;
    for (ImGuiWindow* candidate : ImGui::GetCurrentContext()->Windows) {
        if (candidate->WasActive && candidate->ScrollMax.y > (scrolled ? scrolled->ScrollMax.y : 0.0f)) { scrolled = candidate; }
    }
    if (scrolled) {
        auto scrollTo = [&](float y) {
            ImGui::SetScrollY(scrolled, y);
            RenderOpenSettingsTab(window, tab, subTab);
            RenderOpenSettingsTab(window, tab, subTab);
        };
        // Tables leave out their controls while they are out of view.
        for (float y = 0.0f; !HasGuiInteractionRect(id.c_str()) && y <= scrolled->ScrollMax.y; y += 200.0f) { scrollTo(y); }
        const GuiTestInteractionRect found = ExpectGuiInteractionRect(id.c_str(), id);
        scrollTo(scrolled->Scroll.y + found.minY - scrolled->InnerRect.GetCenter().y);
    }
    const GuiTestInteractionRect rect = ExpectGuiInteractionRect(id.c_str(), id);

    ImGuiIO& io = ImGui::GetIO();
    io.MouseDoubleClickTime = 0.0f; // a double click would open a text field
    const float x = std::floor((rect.minX + rect.maxX) * 0.5f), y = std::floor((rect.minY + rect.maxY) * 0.5f);
    io.AddMousePosEvent(x, y);
    RenderOpenSettingsTab(window, tab, subTab);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    RenderOpenSettingsTab(window, tab, subTab);
    io.AddMousePosEvent(x + 6.0f, y);
    RenderOpenSettingsTab(window, tab, subTab);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    RenderOpenSettingsTab(window, tab, subTab);
}

void RunSettingsEditsFixOldDrawingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    ResetGlobalTestState(PrepareCaseDirectory("settings_edits_fix_old_drawing"));
    WriteRawConfigTomlToDisk(kOldDrawingConfigToml);
    LoadConfig();
    ExpectConfigLoadSucceeded("settings-edits-fix-old-drawing");
    g_config.basicModeEnabled = false;
    // The built-in modes have their own copies of the controls.
    const BackgroundConfig oldGradient = FindModeOrThrow("Old").background;
    for (auto& mode : g_config.modes) {
        mode.border.enabled = true;
        mode.border.width = 6;
        mode.background = oldGradient;
        mode.gameTransition = GameTransitionType::Bounce;
    }
    SetDrawingSettings(g_config, true);
    const Config oldConfig = g_config;

    const std::string modes = tr("tabs.modes"), overlays = tr("label.overlays"), mirrors = tr("tabs.mirrors"), images = tr("tabs.images"),
                      windowOverlays = tr("tabs.window_overlays"), browserOverlays = tr("tabs.browser_overlays"),
                      inputs = tr("tabs.inputs"), angle = tr("modes.gradient_angle");
    struct Edit {
        std::string tab, subTab, control;
        std::vector<std::string> fixed;
    };
    const std::vector<Edit> edits = {
        { modes, "", "modes.eyezoom.slide_zoom_in", { "eyezoom.slideZoomIn" } },
        { modes, "", "modes.relative_stretching.CustomMode", { "relative stretching in mode Old" } },
        { modes, "", "modes.relative_stretching.Fullscreen", { "relative stretching in mode Fullscreen" } },
        { modes, "", "##BorderWidth", { "the border of mode Fullscreen" } },
        { modes, "", "##BorderRadius", { "the border of mode Fullscreen", "the border corners of mode Fullscreen" } },
        { modes, "", "##BorderWidthEyeZoom", { "the border of mode EyeZoom" } },
        { modes, "", "##BorderRadiusEyeZoom", { "the border of mode EyeZoom", "the border corners of mode EyeZoom" } },
        { modes, "", "##BorderWidthPreemptive", { "the border of mode Preemptive" } },
        { modes, "", "##BorderRadiusPreemptive", { "the border of mode Preemptive", "the border corners of mode Preemptive" } },
        { modes, "", "##BorderWidthThin", { "the border of mode Thin" } },
        { modes, "", "##BorderRadiusThin", { "the border of mode Thin", "the border corners of mode Thin" } },
        { modes, "", "##BorderWidthWide", { "the border of mode Wide" } },
        { modes, "", "##BorderRadiusWide", { "the border of mode Wide", "the border corners of mode Wide" } },
        { modes, "", "##BorderWidthCustom", { "the border of mode Old" } },
        { modes, "", "##BorderRadiusCustom", { "the border of mode Old", "the border corners of mode Old" } },
        { modes, "", "Angle##bgGradAngle", { "the gradient of mode EyeZoom" } },
        { modes, "", angle + "##bgGradAnglePreemptive", { "the gradient of mode Preemptive" } },
        { modes, "", angle + "##bgGradAngleThin", { "the gradient of mode Thin" } },
        { modes, "", angle + "##bgGradAngleWide", { "the gradient of mode Wide" } },
        { modes, "", angle + "##bgGrad_Old", { "the gradient of mode Old" } },
        { overlays, mirrors, "##cap_w", { "captures at the frame's edge of mirror Old" } },
        { overlays, mirrors, "##cap_h", { "captures at the frame's edge of mirror Old" } },
        { overlays, mirrors, "mirrors.output_color", { "the output color of mirror Old" } },
        // A border that is being edited has to be visible.
        { overlays, mirrors, "##dynamicThickness", { "the border of mirror Old", "the output color of mirror Old" } },
        { overlays, images, "##sens", { "color key 2 of image Old" } },
        { overlays, images, "##BorderWidthImage", { "the border of image Old" } },
        { overlays, images, "##BorderRadiusImage", { "the border of image Old", "the border corners of image Old" } },
        { overlays, windowOverlays, "##overlay_crop_t", { "the capture of window overlay Old" } },
        { overlays, windowOverlays, "window.overlays_capture_method", { "the capture of window overlay Old" } },
        { overlays, windowOverlays, "##BorderWidthWindowOverlay", { "the border of window overlay Old" } },
        { overlays, windowOverlays, "##BorderRadiusWindowOverlay", { "the border of window overlay Old", "the border corners of window overlay Old" } },
        { overlays, browserOverlays, "##browser_sens", { "color key 2 of browser overlay Old" } },
        { overlays, browserOverlays, "##BrowserOverlayBorderWidth", { "the border of browser overlay Old" } },
        { overlays, browserOverlays, "##BrowserOverlayBorderRadius", { "the border of browser overlay Old", "the border corners of browser overlay Old" } },
        { inputs, tr("inputs.mouse"), "##cursor_trail_lifetime", { "the cursor trail's look" } },
        { inputs, tr("inputs.mouse"), "##cursor_trail_opacity", { "the cursor trail's look" } },
        { inputs, tr("inputs.mouse"), "##cursor_trail_sprite_size", {} },
        { inputs, tr("inputs.mouse"), "##cursor_trail_spacing", { "cursorTrail.stampSpacingPx" } },
        { inputs, tr("inputs.keyboard"), "inputs.indicator_position", { "keyRebinds.indicatorPosition" } },
    };
    const auto clickLastComboItem = [&](const std::string& tab, const std::string& subTab) {
        RenderOpenSettingsTab(window, tab, subTab);
        const ImGuiWindow* popup = ImGui::FindWindowByName("##Combo_00");
        Expect(popup && popup->WasActive, "Expected the list to be open.");
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(popup->ContentRegionRect.GetCenter().x, popup->DC.CursorMaxPos.y - 4.0f);
        RenderOpenSettingsTab(window, tab, subTab);
        for (const bool down : { true, false }) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            RenderOpenSettingsTab(window, tab, subTab);
        }
    };
    DragSettingsControl(window, inputs, tr("inputs.mouse"), "cursor_trail.advanced");
    for (const Edit& edit : edits) {
        g_config = oldConfig;
        PublishConfigSnapshot();
        std::map<std::string, bool> expected = GetOldDrawingSettings(g_config);
        for (const std::string& name : edit.fixed) {
            Expect(expected.contains(name), "Unknown drawing setting: " + name);
            expected[name] = false;
        }

        DragSettingsControl(window, edit.tab, edit.subTab, edit.control);
        if (edit.control == "inputs.indicator_position") { DragSettingsControl(window, edit.tab, edit.subTab, tr("label.top_right")); }
        if (edit.control == "window.overlays_capture_method") { clickLastComboItem(edit.tab, edit.subTab); }

        for (const auto& [name, isOld] : GetOldDrawingSettings(g_config)) {
            Expect(isOld == expected[name],
                   "Editing " + edit.control + (isOld ? " should fix " : " should keep the old behavior of ") + name + ".");
        }
    }

    g_config = oldConfig;
    g_config.windowOverlays.front().crop_top = 31;
    PublishConfigSnapshot();
    DragSettingsControl(window, overlays, windowOverlays, "window.overlays_capture_method");
    clickLastComboItem(overlays, windowOverlays);
    Expect(g_config.windowOverlays.front().captureMethod == "BitBlt" && g_config.windowOverlays.front().captureWindowFrame,
           "A new capture method should not move a crop that was tuned to the title bar.");

    for (const std::string mode : { "EyeZoom", "Preemptive", "Thin", "Wide", "Old" }) {
        g_config = oldConfig;
        PublishConfigSnapshot();
        DragSettingsControl(window, modes, "", "modes.gradient_animation_type." + mode);
        clickLastComboItem(modes, "");
        Expect(FindModeOrThrow(mode).background.gradientAnimation == GradientAnimationType::Fade, "Expected the animation of mode " + mode + " to change.");
        Expect(FindModeOrThrow(mode).background.gradientFromTop, "A new animation should not turn over the gradient of mode " + mode + ".");
    }
}

void PressSettingsKey(DummyWindow& window, const std::string& tab, const std::string& subTab, ImGuiKey key) {
    for (const bool down : { true, false }) {
        ImGui::GetIO().AddKeyEvent(key, down);
        RenderOpenSettingsTab(window, tab, subTab);
    }
}

void RunSettingsMaskedPathResetOnCloseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_masked_path_reset_on_close", false);
    g_config.images.resize(1);
    g_config.images.front().path = "C:/images/old.png";

    const std::string tab = tr("label.overlays"), subTab = tr("tabs.images"), field = "masked_path." + tr("images.path");
    const auto openField = [&]() {
        DragSettingsControl(window, tab, subTab, field);
        for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, subTab); }
    };
    openField();
    ImGui::GetIO().AddInputCharactersUTF8("half typed");
    RenderOpenSettingsTab(window, tab, subTab);
    Expect(g_config.images.front().path == "C:/images/old.png", "Expected the path to change only when the edit ends.");

    CloseSettingsGuiWindow();
    for (int frame = 0; frame < 2; ++frame) {
        Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly.");
        ImGui::GetForegroundDrawList()->AddRectFilled({ 0.0f, 0.0f }, { 10.0f, 10.0f }, IM_COL32_WHITE);
        window.EndFrame();
    }
    g_showGui.store(true, std::memory_order_release);

    openField();
    PressSettingsKey(window, tab, subTab, ImGuiKey_Enter);
    Expect(g_config.images.front().path == "C:/images/old.png",
           "Expected closing the settings to drop a half typed path, got " + g_config.images.front().path);
}

void RunSettingsSpinnerHoldTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_spinner_hold", false);
    BrowserOverlayConfig overlay;
    overlay.name = "Test";
    overlay.x = 0;
    g_config.browserOverlays = { overlay };

    const std::string tab = tr("label.overlays"), subTab = tr("tabs.browser_overlays");
    const int& x = g_config.browserOverlays.front().x;
    DragSettingsControl(window, tab, subTab, "##browser_overlay_x");
    Expect(x == 1, "Expected a click to add one step, got " + std::to_string(x));

    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    for (int frame = 0; frame < 200 && x < 5; ++frame) {
        RenderOpenSettingsTab(window, tab, subTab);
        Sleep(10);
    }
    Expect(x >= 5, "Expected holding the button to repeat.");
    const int held = x;
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    RenderOpenSettingsTab(window, tab, subTab);
    Expect(x == held, "Expected letting go of the button to add nothing.");
}

void RunSettingsBrowserOverlayRenameTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_browser_overlay_rename", false);
    BrowserOverlayConfig overlay;
    overlay.name = "Test";
    g_config.browserOverlays = { overlay };
    ModeConfig& mode = g_config.modes.front();
    AddModeSource(mode, ModeSourceType::BrowserOverlay, "Test");

    const std::string tab = tr("label.overlays"), subTab = tr("tabs.browser_overlays");
    const std::string& name = g_config.browserOverlays.front().name;
    DragSettingsControl(window, tab, subTab, "browser_overlay.name");
    ImGui::GetIO().AddInputCharactersUTF8("abc");
    for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, subTab); }
    Expect(name == "Test" && ModeHasSource(mode, ModeSourceType::BrowserOverlay, "Test"), "Expected typing not to rename the overlay yet.");
    PressSettingsKey(window, tab, subTab, ImGuiKey_Enter);
    Expect(name.find("abc") != std::string::npos, "Expected Enter to rename the overlay, got " + name);
    Expect(ModeHasSource(mode, ModeSourceType::BrowserOverlay, name), "Expected the mode to follow the rename.");

    const auto typeName = [&](const char* text) {
        DragSettingsControl(window, tab, subTab, "browser_overlay.name");
        ImGui::GetIO().AddInputCharactersUTF8(text);
        for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, subTab); }
        Expect(name.find(text) == std::string::npos, "Expected typing not to rename the overlay yet.");
    };
    typeName("undone");
    PressSettingsKey(window, tab, subTab, ImGuiKey_Escape);
    Expect(name.find("undone") == std::string::npos, "Expected Escape to keep the old name, got " + name);

    typeName("def");
    {
        // Only RenderOpenSettingsTab holds the sections open, so this frame collapses them.
        ScopedTabSelection selection(tab.c_str(), subTab.c_str());
        Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly.");
        RenderSettingsGUI();
        window.EndFrame();
    }
    Expect(name.find("def") != std::string::npos, "Expected collapsing the section to keep the new name, got " + name);

    typeName("ghi");
    CloseSettingsGuiWindow();
    Expect(name.find("ghi") != std::string::npos, "Expected closing the settings to keep the new name, got " + name);
    Expect(ModeHasSource(mode, ModeSourceType::BrowserOverlay, name), "Expected the mode to follow every rename.");

    // The list can be replaced during an edit, by a profile switch for example.
    g_showGui.store(true, std::memory_order_release);
    typeName("jkl");
    overlay.name = "Other";
    g_config.browserOverlays = { overlay };
    CloseSettingsGuiWindow();
    Expect(name == "Other", "Expected the edit not to rename another overlay, got " + name);
}

void RunSettingsModeRenameTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_mode_rename", false);
    ModeConfig mode;
    mode.id = "Test";
    mode.width = 400;
    mode.height = 300;
    g_config.modes.push_back(mode);
    g_config.defaultMode = "Test";
    PublishConfigSnapshot();

    const std::string tab = tr("tabs.modes");
    const auto typeName = [&](const char* text) {
        DragSettingsControl(window, tab, "", "modes.name");
        ImGui::GetIO().AddInputCharactersUTF8(text);
        for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, ""); }
        Expect(g_config.modes.back().id.find(text) == std::string::npos, "Expected typing not to rename the mode yet.");
    };
    const auto expectRenamed = [&](const char* text, const std::string& context) {
        const std::string& id = g_config.modes.back().id;
        Expect(id.find(text) != std::string::npos, "Expected " + context + " to keep the new name, got " + id);
        Expect(g_config.defaultMode == id, "Expected the default mode to follow the rename after " + context + ".");
        const auto snapshot = GetConfigSnapshot();
        Expect(snapshot && GetModeFromSnapshot(*snapshot, id) != nullptr, "Expected the new name to be published after " + context + ".");
    };
    typeName("abc");
    PressSettingsKey(window, tab, "", ImGuiKey_Enter);
    expectRenamed("abc", "Enter");

    typeName("undone");
    PressSettingsKey(window, tab, "", ImGuiKey_Escape);
    Expect(g_config.modes.back().id.find("undone") == std::string::npos, "Expected Escape to keep the old name.");

    typeName("def");
    {
        // Only RenderOpenSettingsTab holds the sections open, so this frame collapses them.
        ScopedTabSelection selection(tab.c_str(), nullptr);
        Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly.");
        RenderSettingsGUI();
        window.EndFrame();
    }
    expectRenamed("def", "collapsing the section");

    typeName("ghi");
    CloseSettingsGuiWindow();
    expectRenamed("ghi", "closing the settings");
}

void RunSettingsHotkeyButtonsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_hotkey_buttons", false);
    HotkeyConfig hotkey;
    hotkey.keys = { 'H' };
    hotkey.mainMode = "Fullscreen";
    hotkey.secondaryMode = "Thin";
    hotkey.altSecondaryModes.push_back({ { 'X' }, "Wide" });
    g_config.hotkeys = { hotkey };
    SensitivityHotkeyConfig sensitivityHotkey;
    sensitivityHotkey.keys = { 'F' };
    sensitivityHotkey.sensitivity = 0.6f;
    g_config.sensitivityHotkeys = { sensitivityHotkey };

    DragSettingsControl(window, tr("tabs.hotkeys"), "", "hotkeys.sens_separate_xy");
    const SensitivityHotkeyConfig& edited = g_config.sensitivityHotkeys.front();
    Expect(edited.separateXY, "Expected the click to separate X and Y.");
    Expect(edited.sensitivityX == 0.6f && edited.sensitivityY == 0.6f,
           "Expected X and Y to start with the sensitivity that was in use.");

    g_config.hotkeys.front().blockGrabbedMouseButton = false;
    DragSettingsControl(window, tr("tabs.hotkeys"), "", "hotkeys.block_key_from_game");
    Expect(g_config.hotkeys.front().blockKeyFromGame && g_config.hotkeys.front().blockGrabbedMouseButton,
           "Expected a click on the block setting to include a mouse button while the cursor is grabbed.");

    // New keys do the same, unless another mouse button of the hotkey still has the old behaviour.
    const auto bindAgain = [&](const std::string& button, std::vector<DWORD> keys, std::vector<DWORD> altKeys) {
        HotkeyConfig& edited = g_config.hotkeys.front();
        edited.keys = std::move(keys);
        edited.altSecondaryModes.front().keys = std::move(altKeys);
        edited.blockGrabbedMouseButton = false;
        DragSettingsControl(window, tr("tabs.hotkeys"), "", button);
        Expect(IsHotkeyBindingActive(), "Expected " + button + " to start binding.");
        DragSettingsControl(window, tr("tabs.hotkeys"), "", "hotkeys.bind_clear");
        Expect((button == "hotkeys.bind" ? edited.keys : edited.altSecondaryModes.front().keys).empty(), "Expected the keys to change.");
        return edited.blockGrabbedMouseButton;
    };
    Expect(bindAgain("hotkeys.bind", { VK_XBUTTON1 }, { 'X' }) && bindAgain("hotkeys.alt_bind", { 'H' }, { VK_XBUTTON1 }),
           "Expected new keys to include a mouse button while the cursor is grabbed.");
    Expect(!bindAgain("hotkeys.bind", { 'H' }, { VK_XBUTTON1 }) && !bindAgain("hotkeys.alt_bind", { VK_XBUTTON1 }, { 'X' }),
           "Expected new keys to leave another mouse button of the hotkey as it was.");
    g_config.hotkeys.front().keys = { 'H' };
    g_config.hotkeys.front().altSecondaryModes.front().keys = { 'X' };

    DragSettingsControl(window, tr("tabs.hotkeys"), "", "hotkeys.alt_bind");
    Expect(g_config.hotkeys.front().altSecondaryModes.size() == 1, "Expected the key button not to delete the alternative mode.");
    Expect(IsHotkeyBindingActive(), "Expected the button of a mode bound to X to start binding.");
}

void RunSettingsResetsUpdateModesTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_resets_update_modes", false);

    Expect(!g_config.images.empty(), "Expected the default config to have an image.");
    const std::string defaultImage = g_config.images.front().name;
    ImageConfig image;
    image.name = "Extra";
    g_config.images.push_back(image);
    WindowOverlayConfig windowOverlay;
    windowOverlay.name = "Extra";
    g_config.windowOverlays.push_back(windowOverlay);
    ModeConfig mode;
    mode.id = "Mine";
    mode.width = 400;
    mode.height = 300;
    AddModeSource(mode, ModeSourceType::Image, defaultImage);
    AddModeSource(mode, ModeSourceType::Image, "Extra");
    AddModeSource(mode, ModeSourceType::WindowOverlay, "Extra");
    g_config.modes.push_back(mode);
    g_config.defaultMode = "Mine";
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = "Mine";
        PublishCurrentModeIdBuffer(g_currentModeId);
    }

    const auto reset = [&](const std::string& tab, const std::string& subTab, const std::string& button) {
        DragSettingsControl(window, tab, subTab, button);
        DragSettingsControl(window, tab, subTab, "reset.confirm");
    };
    reset(tr("label.overlays"), tr("tabs.images"), "images.reset");
    Expect(g_config.images.size() == 1 && g_config.images.front().name == defaultImage, "Expected the images to be reset.");
    Expect(ModeHasSource(FindModeOrThrow("Mine"), ModeSourceType::Image, defaultImage), "Expected a default image to stay in the mode.");
    Expect(!ModeHasSource(FindModeOrThrow("Mine"), ModeSourceType::Image, "Extra"), "Expected the removed image to leave the mode.");
    reset(tr("label.overlays"), tr("tabs.window_overlays"), "window_overlays.reset");
    Expect(!ModeHasSource(FindModeOrThrow("Mine"), ModeSourceType::WindowOverlay, "Extra"),
           "Expected the removed window overlay to leave the mode.");

    {
        std::lock_guard<std::mutex> lock(g_pendingModeSwitchMutex);
        g_pendingModeSwitch = {};
    }
    reset(tr("tabs.modes"), "", "modes.reset");
    Expect(g_config.defaultMode == "Fullscreen", "Expected a removed default mode to be replaced, got " + g_config.defaultMode);
    std::lock_guard<std::mutex> lock(g_pendingModeSwitchMutex);
    Expect(g_pendingModeSwitch.pending && g_pendingModeSwitch.modeId == "Fullscreen", "Expected the game to leave the removed mode.");
}

void RunSettingsNinjabrainModesAndResetTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_ninjabrain_modes_and_reset", false);
    g_config.ninjabrainOverlay.enabled = true;
    g_config.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60001";
    g_config.ninjabrainOverlay.allowedModes = { "Deleted", "Thin" };
    PublishConfigSnapshot();

    const std::string tab = tr("label.overlays"), subTab = tr("ninjabrain.title");
    DragSettingsControl(window, tab, subTab, "ninjabrain.allowed_mode.Deleted");
    Expect(g_config.ninjabrainOverlay.allowedModes == std::vector<std::string>({ "Thin" }), "Expected a deleted mode to be removable.");

    StartNinjabrainClient();
    // See RunSettingsBasicNinjabrainToggleStartsClientTest.
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    DragSettingsControl(window, tab, subTab, "ninjabrain.reset");
    DragSettingsControl(window, tab, subTab, "reset.confirm");
    const NinjabrainApiConnectionState state = GetNinjabrainClientStatus().connectionState;
    StopNinjabrainClient();
    Expect(!g_config.ninjabrainOverlay.enabled, "Expected the reset to turn the overlay off.");
    Expect(state == NinjabrainApiConnectionState::Stopped, "Expected the reset to stop the client.");
}

// Opens every settings tab.
void RunSettingsTabsKeepOldDrawingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    ResetGlobalTestState(PrepareCaseDirectory("settings_tabs_keep_old_drawing"));
    WriteRawConfigTomlToDisk(kOldDrawingConfigToml);
    LoadConfig();
    ExpectConfigLoadSucceeded("settings-tabs-keep-old-drawing");
    g_config.basicModeEnabled = false;

    const std::pair<std::string, std::string> tabs[] = {
        { tr("tabs.modes"), std::string() },
        { tr("label.overlays"), tr("tabs.mirrors") },
        { tr("label.overlays"), tr("tabs.images") },
        { tr("label.overlays"), tr("tabs.window_overlays") },
        { tr("label.overlays"), tr("tabs.browser_overlays") },
        { tr("tabs.inputs"), tr("inputs.mouse") },
        { tr("tabs.inputs"), tr("inputs.keyboard") },
    };
    for (const auto& [tab, subTab] : tabs) {
        for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, subTab); }
        ExpectDrawingSettings(DrawingBehavior::Old, "Opening the settings tab " + tab + " " + subTab);
    }
}

void RunProfileKeepsDrawingSettingsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("profile_keeps_drawing_settings"));
    g_profilesConfig = ProfilesConfig();
    WriteRawConfigTomlToDisk(kOldDrawingConfigToml);
    LoadConfig();
    ExpectConfigLoadSucceeded("profile-keeps-drawing-settings");
    ExpectDrawingSettings(DrawingBehavior::Old, "An old config turned into a profile");

    Expect(CreateNewProfile("Second"), "Expected a new profile.");
    SwitchProfile("Second");
    ExpectDrawingSettings(DrawingBehavior::Old, "A new profile made from an old one");
    Expect(DuplicateProfile("Second", "Third"), "Expected a copied profile.");
    SwitchProfile("Third");
    ExpectDrawingSettings(DrawingBehavior::Old, "A copied profile");

    SetDrawingSettings(g_config, false);
    g_configIsDirty.store(true, std::memory_order_release);
    SaveConfigImmediate();
    SwitchProfile("Second");
    ExpectDrawingSettings(DrawingBehavior::Old, "A profile whose copy was edited");
    SwitchProfile("Third");
    ExpectDrawingSettings(DrawingBehavior::Fixed, "An edited profile");
}

void ClickGeneralTabRect(DummyWindow& window, const char* id, const std::string& label) {
    RenderSettingsFrame(window, trc("tabs.general"));
    RenderSettingsFrame(window, trc("tabs.general"));
    const GuiTestInteractionRect rect = ExpectGuiInteractionRect(id, label);
    // Mouse messages would not do: Windows sends WM_MOUSELEAVE at once because the real cursor is somewhere else.
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((rect.minX + rect.maxX) * 0.5f, (rect.minY + rect.maxY) * 0.5f);
    RenderSettingsFrame(window, trc("tabs.general"));
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    RenderSettingsFrame(window, trc("tabs.general"));
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    RenderSettingsFrame(window, trc("tabs.general"));
}

void RunSettingsSensitivityAboveSliderLimitTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_sensitivity_above_slider_limit", true);
    g_config.basicModeEnabled = true;

    const auto type = [&](const char* slider, const char* text) {
        // A second click in the same place opens the field for typing.
        ClickGeneralTabRect(window, slider, slider);
        ClickGeneralTabRect(window, slider, slider);
        ImGuiIO& io = ImGui::GetIO();
        io.AddInputCharactersUTF8(text);
        RenderSettingsFrame(window, trc("tabs.general"));
        for (const bool down : { true, false }) {
            io.AddKeyEvent(ImGuiKey_Enter, down);
            RenderSettingsFrame(window, trc("tabs.general"));
        }
        // Keep the next click from counting as part of this double click.
        Sleep(400);
    };
    type("##globalSensBasic", "50");
    type("##eyezoomSensBasic", "25");
    const auto expectTyped = [](const std::string& when) {
        ExpectFloatNear(g_config.mouseSensitivity, 50.0f, "Expected a global sensitivity above the slider limit " + when + ".");
        const ModeConfig& mode = FindModeOrThrow("EyeZoom");
        ExpectFloatNear(mode.modeSensitivity, 25.0f, "Expected a mode sensitivity above the slider limit " + when + ".");
        Expect(mode.sensitivityOverrideEnabled, "Expected the mode sensitivity to be in use " + when + ".");
    };
    expectTyped("after typing it");
    SaveAndReloadCurrentConfig();
    expectTyped("after a restart");
}

void RunSettingsKeyRepeatDragKeepsOtherAutoTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_key_repeat_drag_keeps_other_auto", true);
    g_config.basicModeEnabled = false;

    const std::string tab = tr("tabs.inputs");
    const std::string subTab = tr("inputs.keyboard");
    const auto renderFrame = [&]() { RenderSettingsFrame(window, tab.c_str(), subTab.c_str()); };
    // Positions from the left end (0) to the right end (1) of the slider.
    const auto drag = [&](const std::string& rectId, const std::vector<float>& positions) {
        // The first frames open the tab and the sub tab.
        for (int i = 0; i < 5; ++i) { renderFrame(); }
        const GuiTestInteractionRect rect = ExpectGuiInteractionRect(rectId.c_str(), rectId);
        ImGuiIO& io = ImGui::GetIO();
        for (size_t i = 0; i < positions.size(); ++i) {
            io.AddMousePosEvent(rect.minX + 1.0f + (rect.maxX - rect.minX - 2.0f) * positions[i], (rect.minY + rect.maxY) * 0.5f);
            renderFrame();
            if (i == 0) {
                io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
                renderFrame();
            }
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        renderFrame();
        // Keep the next click from counting as part of a double click.
        Sleep(400);
    };

    const std::string control = "config.control.inputs.keyboard.";
    for (const auto& [rectId, moved, other] : { std::tuple{ control + "key_repeat_delay", &g_config.keyRepeatDelay, &g_config.keyRepeatStartDelay },
                                              std::tuple{ control + "key_repeat_start_delay", &g_config.keyRepeatStartDelay, &g_config.keyRepeatDelay } }) {
        *moved = 150;
        *other = -1;
        g_config.keyRepeatLegacyAuto = true;
        drag(rectId, { 0.5f, 0.0f });
        Expect(*moved == -1 && !g_config.keyRepeatLegacyAuto, "Setting " + rectId + " to Auto should use the Windows timing.");
        drag(rectId, { 0.0f, 0.7f });
        Expect(*moved > 0 && !g_config.keyRepeatLegacyAuto, "Moving " + rectId + " away from Auto should not bring the old timing back.");

        g_config.keyRepeatLegacyAuto = true;
        drag(rectId, { 0.5f, 0.0f, 0.3f });
        Expect(*moved > 0 && g_config.keyRepeatLegacyAuto, "Dragging " + rectId + " across Auto changed the timing of the other slider.");
        drag(rectId, { 0.0f, 0.3f });
        Expect(*moved > 0 && g_config.keyRepeatLegacyAuto, "A drag of " + rectId + " that starts with a click on Auto changed the other slider.");

        *moved = -1;
        *other = 150;
        drag(rectId, { 0.5f });
        Expect(*moved > 0 && !g_config.keyRepeatLegacyAuto, "Changing the Auto value of " + rectId + " should end the old timing.");
    }
}

void RunSettingsBasicActiveModeResizeTest(TestRunMode runMode = TestRunMode::Automated) {
    for (const char* activeMode : { "EyeZoom", "Preemptive" }) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareDefaultConfigForGui("settings_basic_active_mode_resize", true);
        {
            std::lock_guard<std::mutex> lock(g_modeIdMutex);
            g_currentModeId = activeMode;
            PublishCurrentModeIdBuffer(g_currentModeId);
        }

        RememberRequestedWindowClientResize(321, 654);

        const int widthBefore = FindModeOrThrow("EyeZoom").width;
        ClickGeneralTabRect(window, "general.mode_width.EyeZoom", "EyeZoom width");
        const int widthAfter = FindModeOrThrow("EyeZoom").width;
        Expect(widthAfter == widthBefore + 10, "Expected the plus button to widen EyeZoom.");
        Expect(g_config.eyezoom.windowWidth == widthAfter, "Expected the EyeZoom layout width to follow the mode width.");

        int requestedW = 0;
        int requestedH = 0;
        int previousW = 0;
        int previousH = 0;
        Expect(GetRecentRequestedWindowClientResizes(requestedW, requestedH, previousW, previousH) && requestedW == widthAfter,
               std::string("Expected the game to be resized while ") + activeMode + " is active.");
    }

    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_basic_active_mode_resize", true);
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = "Thin";
        PublishCurrentModeIdBuffer(g_currentModeId);
    }
    // The config is loaded before the game window exists, so an expression height starts out resolved for the monitor.
    ModeConfig* thin = GetModeMutable("Thin");
    Expect(thin != nullptr, "Expected the default config to have Thin.");
    thin->relativeHeight = -1.0f;
    thin->heightExpr = "roundEven(screenHeight * 0.95)";
    thin->height = GetCachedWindowHeight() + 500;
    RememberRequestedWindowClientResize(321, 654);

    ClickGeneralTabRect(window, "general.mode_width.Thin", "Thin width");
    const auto snapshot = GetConfigSnapshot();
    const ModeConfig* published = snapshot ? GetModeFromSnapshot(*snapshot, "Thin") : nullptr;
    Expect(published != nullptr && published->useRelativeSize && published->height < GetCachedWindowHeight(),
           "Expected the slider to publish a Thin size that fits the window.");
    int requestedW = 0;
    int requestedH = 0;
    int previousW = 0;
    int previousH = 0;
    (void)GetRecentRequestedWindowClientResizes(requestedW, requestedH, previousW, previousH);
    Expect(requestedW == published->width && requestedH == published->height,
           "Expected the game to be resized to the published Thin size, got " + std::to_string(requestedW) + "x" +
               std::to_string(requestedH) + " instead of " + std::to_string(published->width) + "x" + std::to_string(published->height) + ".");
}

void RunSettingsBasicNinjabrainToggleStartsClientTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_basic_ninjabrain_toggle_starts_client", true);
    g_config.ninjabrainOverlay.enabled = false;
    g_config.ninjabrainOverlay.apiBaseUrl = "http://127.0.0.1:60001";
    PublishConfigSnapshot();
    Expect(GetNinjabrainClientStatus().connectionState == NinjabrainApiConnectionState::Stopped, "Expected the client to start out stopped.");

    ClickGeneralTabRect(window, "general.ninjabrainbot_overlay_api", "Ninjabrain Bot checkbox");
    Expect(g_config.ninjabrainOverlay.enabled, "Expected the checkbox to enable the overlay.");
    const NinjabrainApiConnectionState state = GetNinjabrainClientStatus().connectionState;
    // A stop request that arrives before the stream threads are running gets lost, and the join would then never return.
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    StopNinjabrainClient();
    Expect(state != NinjabrainApiConnectionState::Stopped, "Expected enabling the overlay on the General tab to start the client.");
}
