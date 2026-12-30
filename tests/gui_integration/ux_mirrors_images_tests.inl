// Needs WriteRedOverBlueBmp from vulkan_tests.inl and the settings helpers from ui_and_log_tests.inl.

// Opens a text field, removes its text and types another one, without leaving the field.
void TypeIntoSettingsField(DummyWindow& window, const std::string& tab, const std::string& subTab, const std::string& id,
                           const std::string& text) {
    DragSettingsControl(window, tab, subTab, id);
    PressSettingsKey(window, tab, subTab, ImGuiKey_End);
    for (int press = 0; press < 40; ++press) { PressSettingsKey(window, tab, subTab, ImGuiKey_Backspace); }
    if (!text.empty()) { ImGui::GetIO().AddInputCharactersUTF8(text.c_str()); }
    // Typed characters are handled one by one.
    for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, tab, subTab); }
}

void MakeFirstModeCurrentForTest() {
    std::lock_guard<std::mutex> lock(g_modeIdMutex);
    g_currentModeId = g_config.modes.front().id;
    PublishCurrentModeIdBuffer(g_currentModeId);
}

void RunUxOverlayRenameTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_overlay_rename", false);
    ModeConfig& mode = g_config.modes.front();
    const std::string overlays = tr("label.overlays");

    // The section of the last item records the control last.
    const auto checkRename = [&](const std::string& subTab, const std::string& field, ModeSourceType type, const std::string& name) {
        AddModeSource(mode, type, "Two");
        for (const std::string rejected : { "One", "" }) {
            TypeIntoSettingsField(window, overlays, subTab, field, rejected);
            PressSettingsKey(window, overlays, subTab, ImGuiKey_Enter);
            Expect(name == "Two", field + ": expected a used or empty name to be refused, got '" + name + "'.");
        }
        TypeIntoSettingsField(window, overlays, subTab, field, "New");
        Expect(name == "Two", field + ": expected typing not to rename yet.");
        PressSettingsKey(window, overlays, subTab, ImGuiKey_Enter);
        Expect(name == "New", field + ": expected Enter to rename, got '" + name + "'.");
        TypeIntoSettingsField(window, overlays, subTab, field, "Closed");
        CloseSettingsGuiWindow();
        g_showGui.store(true, std::memory_order_release);
        Expect(name == "Closed", field + ": expected closing the settings to keep the typed name, got '" + name + "'.");
        Expect(ModeHasSource(mode, type, "Closed") && !ModeHasSource(mode, type, "Two") && !ModeHasSource(mode, type, "New"),
               field + ": expected the mode to follow the renames.");
    };

    MirrorConfig mirror;
    mirror.input.emplace_back();
    g_config.mirrors.assign(2, mirror);
    g_config.mirrors[0].name = "One";
    g_config.mirrors[1].name = "Two";
    g_config.mirrorGroups.assign(2, {});
    g_config.mirrorGroups[0].name = "One";
    g_config.mirrorGroups[1].name = "Two";
    MirrorGroupItem item;
    item.mirrorId = "Two";
    g_config.mirrorGroups[0].mirrors = { item };
    checkRename(tr("tabs.mirrors"), "mirrors.name", ModeSourceType::Mirror, g_config.mirrors[1].name);
    Expect(g_config.mirrorGroups[0].mirrors[0].mirrorId == "Closed", "Expected the mirror group to follow the renames.");
    checkRename(tr("tabs.mirrors"), "mirrors.group_name", ModeSourceType::MirrorGroup, g_config.mirrorGroups[1].name);

    g_config.images.assign(2, {});
    g_config.images[0].name = "One";
    g_config.images[1].name = "Two";
    checkRename(tr("tabs.images"), "images.name", ModeSourceType::Image, g_config.images[1].name);
}

void RunUxOverlayDuplicateTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_overlay_duplicate", false);
    MakeFirstModeCurrentForTest();
    // The copied mirror belongs to the GL context of this window.
    ScopeExit cleanup([] {
        std::unique_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
        g_mirrorInstances.clear();
    });
    const ModeConfig& mode = g_config.modes.front();
    const std::string overlays = tr("label.overlays"), mirrors = tr("tabs.mirrors");

    MirrorConfig mirror;
    mirror.name = "Original";
    mirror.captureWidth = 77;
    mirror.rawOutput = true;
    mirror.output.x = 12;
    mirror.input.emplace_back();
    g_config.mirrors = { mirror };
    MirrorGroupConfig group;
    group.name = "Original";
    group.output.x = 34;
    MirrorGroupItem item;
    item.mirrorId = "Original";
    item.widthPercent = 2.0f;
    group.mirrors = { item };
    g_config.mirrorGroups = { group };
    ImageConfig image;
    image.name = "Original";
    image.opacity = 0.25f;
    g_config.images = { image };
    const std::string copyName = tr("overlays.copy_name", std::string("Original"));

    DragSettingsControl(window, overlays, mirrors, "mirrors.duplicate");
    Expect(g_config.mirrors.size() == 2 && g_config.mirrors[1].name == copyName && g_config.mirrors[1].captureWidth == 77 &&
               g_config.mirrors[1].rawOutput && g_config.mirrors[1].output.x == 12 && g_config.mirrors[1].input.size() == 1,
           "Expected a copy of the mirror with all of its settings.");
    Expect(ModeHasSource(mode, ModeSourceType::Mirror, copyName), "Expected the copied mirror in the current mode.");

    DragSettingsControl(window, overlays, mirrors, "mirrors.duplicate_group");
    Expect(g_config.mirrorGroups.size() == 2 && g_config.mirrorGroups[1].name == copyName && g_config.mirrorGroups[1].output.x == 34 &&
               g_config.mirrorGroups[1].mirrors.size() == 1 && g_config.mirrorGroups[1].mirrors[0].widthPercent == 2.0f,
           "Expected a copy of the group with all of its settings.");
    Expect(ModeHasSource(mode, ModeSourceType::MirrorGroup, copyName), "Expected the copied group in the current mode.");

    DragSettingsControl(window, overlays, mirrors, "mirrors.add_group");
    Expect(g_config.mirrorGroups.size() == 3 && ModeHasSource(mode, ModeSourceType::MirrorGroup, g_config.mirrorGroups[2].name),
           "Expected a new group in the current mode.");

    DragSettingsControl(window, overlays, tr("tabs.images"), "images.duplicate");
    Expect(g_config.images.size() == 2 && g_config.images[1].name == copyName && g_config.images[1].opacity == 0.25f,
           "Expected a copy of the image with all of its settings.");
    Expect(ModeHasSource(mode, ModeSourceType::Image, copyName), "Expected the copied image in the current mode.");
}

void RunUxImageTypedPathTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_image_typed_path", false);
    WriteRedOverBlueBmp(std::filesystem::path(g_toolscreenPath) / "typed.bmp");
    ImageConfig image;
    image.name = "Typed";
    g_config.images = { image };
    CancelAllImageLoads();

    const std::string overlays = tr("label.overlays"), images = tr("tabs.images"), field = "masked_path." + tr("images.path");
    const auto typePath = [&](const char* path) {
        DragSettingsControl(window, overlays, images, field);
        for (int frame = 0; frame < 3; ++frame) { RenderOpenSettingsTab(window, overlays, images); }
        ImGui::GetIO().AddInputCharactersUTF8(path);
        RenderOpenSettingsTab(window, overlays, images);
        PressSettingsKey(window, overlays, images, ImGuiKey_Enter);
        Expect(g_config.images.front().path == path, "Expected the typed path to be used, got " + g_config.images.front().path);
    };
    const auto wasLoaded = [&](int attempts) {
        bool loaded = false;
        for (int attempt = 0; attempt < attempts && !loaded; ++attempt) {
            Sleep(10);
            std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
            std::erase_if(g_decodedImagesQueue, [&](DecodedImageData& decoded) {
                if (decoded.id != "Typed") { return false; }
                loaded = loaded || decoded.data != nullptr;
                if (decoded.data) { stbi_image_free(decoded.data); }
                return true;
            });
        }
        return loaded;
    };

    typePath("missing.bmp");
    Expect(!GetImageError("img_Typed").empty(), "Expected an error for a missing file.");
    typePath("typed.bmp");
    Expect(GetImageError("img_Typed").empty(), "Expected no error for a good file, got " + GetImageError("img_Typed"));
    Expect(wasLoaded(200), "Expected a typed path to load the image.");
    typePath("typed.bmp");
    Expect(!wasLoaded(20), "Expected an unchanged path not to load the image again.");
}

void RunUxRawOutputDisablesMatchingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("settings_raw_output_disables_matching", false);
    MirrorConfig mirror;
    mirror.name = "Raw";
    mirror.rawOutput = true;
    mirror.input.emplace_back();
    g_config.mirrors = { mirror };

    const std::string overlays = tr("label.overlays"), mirrors = tr("tabs.mirrors");
    const float before = g_config.mirrors.front().colorSensitivity;
    DragSettingsControl(window, overlays, mirrors, "mirrors.color_sensitivity");
    Expect(g_config.mirrors.front().colorSensitivity == before, "Expected Raw Output to disable the color sensitivity.");
    DragSettingsControl(window, overlays, mirrors, "mirrors.raw_output");
    Expect(!g_config.mirrors.front().rawOutput, "Expected Raw Output to be turned off.");
    DragSettingsControl(window, overlays, mirrors, "mirrors.color_sensitivity");
    Expect(g_config.mirrors.front().colorSensitivity != before, "Expected the color sensitivity to work without Raw Output.");
}

// Pixel positions can be from before the game had a window.
void RunMirrorRelativePositionFollowsWindowTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareDefaultConfigForGui("mirror_relative_position_follows_window", false);
    const int expectedX = static_cast<int>(std::lround(GetCachedWindowWidth() * 0.25f));
    const int expectedY = static_cast<int>(std::lround(GetCachedWindowHeight() * 0.5f));
    MirrorConfig relative = MakeMirrorRenderTestConfig("Relative Mirror", 24, 16, "topLeftScreen", 1280, 720, 1.0f);
    relative.output.useRelativePosition = true;
    relative.output.relativeX = 0.25f;
    relative.output.relativeY = 0.5f;
    MirrorConfig fixed = MakeMirrorRenderTestConfig("Fixed Mirror", 24, 16, "topLeftScreen", 1280, 720, 1.0f);
    g_config.mirrors = { relative, fixed };

    PublishGuiConfigSnapshot();
    const auto snapshot = GetConfigSnapshot();
    Expect(snapshot->mirrors[0].output.x == expectedX && snapshot->mirrors[0].output.y == expectedY,
           "Expected a relative position to follow the window, got " + std::to_string(snapshot->mirrors[0].output.x) + "," +
               std::to_string(snapshot->mirrors[0].output.y));
    Expect(snapshot->mirrors[1].output.x == 1280 && snapshot->mirrors[1].output.y == 720, "Expected a position in pixels to stay.");

    // Dragging a mirror stores its pixel position as a percentage, which must lead back to the same pixel.
    Config config = g_config;
    for (int x = -300; x <= 2000; ++x) {
        config.mirrors[0].output.relativeX = static_cast<float>(x) / 1707;
        RecalculateModeDimensions(config, 1707, 960);
        Expect(config.mirrors[0].output.x == x, "Expected pixel " + std::to_string(x) + ", got " + std::to_string(config.mirrors[0].output.x));
    }

    g_scrollToMirrorName = "Relative Mirror";
    DragSettingsControl(window, tr("label.overlays"), tr("tabs.mirrors"), "mirrors.relative_position.Relative Mirror");
    const MirrorRenderConfig& output = g_config.mirrors[0].output;
    Expect(!output.useRelativePosition && output.x == expectedX && output.y == expectedY,
           "Expected a mirror to stay in place when its position becomes pixels, got " + std::to_string(output.x) + "," +
               std::to_string(output.y));
}
