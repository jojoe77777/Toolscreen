// The shared code behind the neutral headers of src/platform. Needs the settings helpers from ux_shell_tests.inl.

struct HttpRequestSeenByTestServer {
    std::string body;
    std::string contentType;
    std::string accept;
};

void RunPlatformHttpClientTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    httplib::Server server;
    HttpRequestSeenByTestServer seen;
    server.Get("/text", [](const httplib::Request& request, httplib::Response& response) {
        response.set_content("query " + request.get_param_value("name"), "text/plain");
    });
    server.Get("/long", [](const httplib::Request&, httplib::Response& response) {
        response.set_content(std::string(100000, 'x'), "application/octet-stream");
    });
    server.Post("/upload", [&seen](const httplib::Request& request, httplib::Response& response) {
        seen = { request.body, request.get_header_value("Content-Type"), request.get_header_value("Accept") };
        response.status = request.body.empty() ? 400 : 201;
        response.set_content("{\"success\":true}", "application/json");
    });
    const int port = server.bind_to_any_port("127.0.0.1");
    Expect(port > 0, "Expected a free port for the test server.");
    std::thread serverThread([&server] { server.listen_after_bind(); });
    ScopeExit stopServer([&] {
        server.stop();
        serverThread.join();
    });
    server.wait_until_ready();

    const auto send = [&](const char* path, platform::HttpRequest request, platform::HttpResponse& response, std::string& error) {
        request.url = "http://127.0.0.1:" + std::to_string(port) + path;
        response = {};
        error.clear();
        return platform::SendHttpRequest(request, response, error);
    };
    platform::HttpResponse response;
    std::string error;

    Expect(send("/text?name=steve", {}, response, error), "Expected a download to work: " + error);
    Expect(response.statusCode == 200 && response.body == "query steve" && response.contentType.starts_with("text/plain"),
           "Unexpected answer to the download: " + std::to_string(response.statusCode) + " " + response.contentType + " " + response.body);

    Expect(send("/missing", {}, response, error), "Expected an answer with an error status to count as an answer: " + error);
    Expect(response.statusCode == 404 && error.empty(), "Expected the status of a missing page.");

    platform::HttpRequest limited;
    limited.maxResponseBytes = 100000;
    Expect(send("/long", limited, response, error) && response.body.size() == 100000, "Expected a body as long as the limit to pass.");
    limited.maxResponseBytes = 99999;
    Expect(!send("/long", limited, response, error) && error == "HTTP response exceeded the allowed size of 99999 bytes",
           "Expected a longer body to be refused: " + error);

    platform::HttpRequest upload;
    upload.method = "POST";
    upload.headers = { { "Content-Type", "application/x-www-form-urlencoded" }, { "Accept", "application/json" } };
    upload.body = "content=" + std::string(8000, 'a') + "%0A";
    Expect(send("/upload", upload, response, error), "Expected an upload to work: " + error);
    Expect(response.statusCode == 201 && response.contentType == "application/json" && response.body == "{\"success\":true}",
           "Unexpected answer to the upload: " + std::to_string(response.statusCode) + " " + response.contentType + " " + response.body);
    Expect(seen.body == upload.body, "Expected the server to get the whole body.");
    Expect(seen.contentType == "application/x-www-form-urlencoded" && seen.accept == "application/json",
           "Expected the server to get the headers: " + seen.contentType + " " + seen.accept);

    Expect(!platform::SendHttpRequest({ .url = "not a url" }, response, error) && !error.empty(), "Expected a broken address to fail.");
}

void RunPlatformImGuiInputQueueTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("platform_imgui_input_queue"));
    ImGuiContext* const previousContext = ImGui::GetCurrentContext();
    ImGuiContext* const context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ScopeExit restoreContext([&] {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previousContext);
        ImGuiInputQueue_Clear();
    });
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.IniFilename = nullptr;
    io.ConfigInputTrickleEventQueue = false;
    ImGuiInputQueue_Clear();

    InputModifiers modifiers;
    modifiers.control = true;
    ImGuiInputQueue_EnqueueFocus(true);
    ImGuiInputQueue_EnqueueMousePos(modifiers, 120.0f, 45.0f);
    ImGuiInputQueue_EnqueueMouseButton(modifiers, ImGuiMouseButton_Right, true);
    ImGuiInputQueue_EnqueueMouseWheel(modifiers, 0.5f, -2.0f);
    ImGuiInputQueue_EnqueueKey(modifiers, VkToImGuiKey(static_cast<int>(Key::Home)), true, static_cast<int>(Key::Home), 0xE047);
    // The same emoji as one character and as the two halves that Windows sends.
    ImGuiInputQueue_EnqueueText(U'a');
    ImGuiInputQueue_EnqueueText(U'\U0001F600');
    ImGuiInputQueue_EnqueueText(0xD83D);
    ImGuiInputQueue_EnqueueText(0xDE00);
    ImGuiInputQueue_DrainToImGui();
    ImGui::NewFrame();
    const ImVec2 mouse = io.MousePos;
    const bool rightHeld = io.MouseDown[ImGuiMouseButton_Right];
    const ImVec2 wheel(io.MouseWheelH, io.MouseWheel);
    const bool homeHeld = ImGui::IsKeyDown(ImGuiKey_Home);
    const bool onlyControl = io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper;
    const std::vector<ImWchar> text(io.InputQueueCharacters.begin(), io.InputQueueCharacters.end());
    ImGui::EndFrame();

    Expect(mouse.x == 120.0f && mouse.y == 45.0f, "Expected the mouse position to arrive.");
    Expect(rightHeld, "Expected the mouse button to arrive.");
    Expect(wheel.x == 0.5f && wheel.y == -2.0f, "Expected the wheel to arrive.");
    Expect(homeHeld, "Expected the key to arrive.");
    Expect(onlyControl, "Expected the modifiers of the events to arrive.");
    const ImWchar emoji = sizeof(ImWchar) == 4 ? static_cast<ImWchar>(0x1F600) : static_cast<ImWchar>(IM_UNICODE_CODEPOINT_INVALID);
    Expect(text == std::vector<ImWchar>{ 'a', emoji, emoji }, "Expected the text to arrive.");

    ImGuiInputQueue_EnqueueKey({}, ImGuiKey_Home, false, static_cast<int>(Key::Home), 0xE047);
    ImGuiInputQueue_EnqueueMouseButton({}, ImGuiMouseButton_Right, false);
    ImGuiInputQueue_DrainToImGui();
    ImGui::NewFrame();
    const bool released = !ImGui::IsKeyDown(ImGuiKey_Home) && !io.MouseDown[ImGuiMouseButton_Right] && !io.KeyCtrl;
    ImGui::EndFrame();
    Expect(released, "Expected the releases to arrive.");
}

// Every text that the settings draw in one frame, clipped ones too, with all tree nodes open.
std::string GetTextOfSettings(DummyWindow& window, const std::filesystem::path& logPath, const std::string& tab, const std::string& subTab,
                              const std::string& search = std::string()) {
    std::string text;
    // A search from before, the tab and the tab in it take a frame or two each to change.
    for (int frame = 0; frame < 6; ++frame) {
        std::optional<ScopedTabSelection> selection;
        if (!tab.empty()) { selection.emplace(tab.c_str(), subTab.empty() ? nullptr : subTab.c_str()); }
        RequestGuiTestSetConfigSearchQuery(search);
        std::error_code ignored;
        std::filesystem::remove(logPath, ignored);
        Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly.");
        ImGui::LogToFile(20, logPath.string().c_str());
        RenderSettingsGUI();
        ImGui::LogFinish();
        window.EndFrame();
    }
    std::ifstream file(logPath, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(file), {});
    Expect(!text.empty(), "Expected the settings to draw text.");
    return text;
}

void RunSettingsHideUnsupportedOptionsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRichConfigForGui("settings_hide_unsupported_options");
    g_config.lang = "en";
    Expect(LoadTranslation("en"), "Expected the English texts to load.");
    const GameVersion previousVersion = g_gameVersion;
    ScopeExit restore([&] {
        g_gameVersion = previousVersion;
        SetUiFeaturesForTest(nullptr);
        RequestGuiTestSetConfigSearchQuery(std::string());
    });
    g_gameVersion = GameVersion(1, 12, 2); // later versions do not have the cursor escape option
    const std::filesystem::path logPath = std::filesystem::path(g_toolscreenPath) / "settings_text.txt";

    struct Option {
        const char* label;
        const char* tab;
        const char* subTab;
        bool shownWhileOn; // an option that does nothing on the other system stays hidden
    };
    const std::vector<Option> options = {
        { "images.only_on_my_screen", "label.overlays", "tabs.images", true },
        { "window.overlays_only_on_my_screen", "label.overlays", "tabs.window_overlays", true },
        { "window.overlays_capture_method", "label.overlays", "tabs.window_overlays", false },
        { "window.overlays_force_update", "label.overlays", "tabs.window_overlays", true },
        { "window.overlays_enable_interaction", "label.overlays", "tabs.window_overlays", false },
        { "browser.overlays_only_on_my_screen", "label.overlays", "tabs.browser_overlays", true },
        { "browser.overlays_hardware_acceleration", "label.overlays", "tabs.browser_overlays", false },
        { "browser.overlays_allow_system_media_keys", "label.overlays", "tabs.browser_overlays", false },
        { "ninjabrain.only_on_my_screen", "label.overlays", "ninjabrain.title", true },
        { "label.windows_mouse_speed", "tabs.inputs", "inputs.mouse", true },
        { "label.let_cursor_escape_window", "tabs.inputs", "inputs.mouse", false },
        { "cursor_trail.only_on_my_screen", "tabs.inputs", "inputs.mouse", true },
        { "inputs.allow_system_alt_tab", "tabs.inputs", "inputs.keyboard", true },
        { "inputs.allow_system_alt_f4", "tabs.inputs", "inputs.keyboard", true },
        { "inputs.suppress_caps_lock_toggle", "tabs.inputs", "inputs.keyboard", true },
        { "settings.hide_animations_in_game", "tabs.other", "", true },
        { "settings.disable_hook_chaining", nullptr, "", true }, // behind the passcode of the debug options
    };
    const auto setOptions = [](bool on) {
        for (ImageConfig& image : g_config.images) { image.onlyOnMyScreen = on; }
        for (WindowOverlayConfig& overlay : g_config.windowOverlays) {
            overlay.onlyOnMyScreen = overlay.forceUpdate = overlay.enableInteraction = on;
        }
        for (BrowserOverlayConfig& overlay : g_config.browserOverlays) {
            overlay.onlyOnMyScreen = overlay.hardwareAcceleration = overlay.allowSystemMediaKeys = on;
        }
        g_config.ninjabrainOverlay.enabled = true;
        g_config.ninjabrainOverlay.onlyOnMyScreen = on;
        g_config.ninjabrainOverlay.onlyOnObs = false;
        g_config.windowsMouseSpeed = on ? 13 : 0;
        g_config.allowCursorEscape = on;
        g_config.cursorTrail.enabled = true;
        g_config.cursorTrail.onlyOnMyScreen = on;
        g_config.cursorTrail.onlyOnObs = false;
        g_config.keyRebinds.enabled = true;
        g_config.keyRebinds.allowSystemAltTab = g_config.keyRebinds.allowSystemAltF4 = g_config.keyRebinds.suppressCapsLockToggle = on;
        g_config.hideAnimationsInGame = on;
        g_config.disableHookChaining = on;
        g_config.debug.virtualCameraEnabled = false;
        g_config.basicModeEnabled = false;
    };
    const auto subTabText = [](const Option& option) { return *option.subTab ? tr(option.subTab) : std::string(); };
    const std::string noResults = tr("config.search_no_results");
    const auto check = [&](const char* state, const auto& isExpected) {
        for (const Option& option : options) {
            if (!option.tab) { continue; }
            const std::string text = GetTextOfSettings(window, logPath, tr(option.tab), subTabText(option));
            Expect((text.find(tr(option.label)) != std::string::npos) == isExpected(option),
                   std::string("Unexpected visibility of ") + option.label + " with " + state + ".");
        }
        // Several options have the same label, so one that shows is enough for a result.
        for (const Option& option : options) {
            const bool expected = std::any_of(options.begin(), options.end(), [&](const Option& other) {
                return tr(other.label) == tr(option.label) && isExpected(other);
            });
            const std::string text = GetTextOfSettings(window, logPath, std::string(), std::string(), tr(option.label));
            Expect((text.find(noResults) == std::string::npos) == expected,
                   std::string("Unexpected search result for ") + option.label + " with " + state + ".");
        }
    };

    setOptions(false);
    check("all features", [](const Option&) { return true; });

    const platform::UiFeatures noFeatures{ .windowOverlays = true }; // Keeps the tab, for the options in it
    SetUiFeaturesForTest(&noFeatures);
    check("no features", [](const Option&) { return false; });
    Expect(GetTextOfSettings(window, logPath, tr("label.overlays"), tr("tabs.window_overlays")).find(tr("window.overlays_interaction")) ==
               std::string::npos,
           "Expected an empty section to go away with its options.");
    const std::string windowTab = tr("tabs.window_overlays");
    const auto showsWindowTab = [&] {
        return GetTextOfSettings(window, logPath, tr("label.overlays"), tr("tabs.images")).find(windowTab) != std::string::npos;
    };
    const auto findsWindowTab = [&] {
        return GetTextOfSettings(window, logPath, std::string(), std::string(), windowTab).find(noResults) == std::string::npos;
    };
    Expect(showsWindowTab() && findsWindowTab(), "Expected the tab of the window overlays.");
    const platform::UiFeatures noWindowOverlays;
    SetUiFeaturesForTest(&noWindowOverlays);
    Expect(!showsWindowTab() && !findsWindowTab(), "Expected no tab for window overlays on a system without them.");
    SetUiFeaturesForTest(&noFeatures);
    const auto basicShowsDisplaySettings = [&] {
        g_config.basicModeEnabled = true;
        return GetTextOfSettings(window, logPath, tr("tabs.other"), std::string()).find(tr("label.display_settings")) != std::string::npos;
    };
    Expect(!basicShowsDisplaySettings(), "Expected no display section in Basic.");
    SetUiFeaturesForTest(nullptr);
    Expect(basicShowsDisplaySettings(), "Expected the display section in Basic with all features.");
    SetUiFeaturesForTest(&noFeatures);

    setOptions(true);
    check("no features and stored values", [](const Option& option) { return option.shownWhileOn; });
    Expect(g_config.browserOverlays.front().hardwareAcceleration && g_config.allowCursorEscape && g_config.windowsMouseSpeed == 13,
           "Expected hidden options to keep their values.");
}

void RunDefaultConfigWithoutSeparateCaptureTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("default_config_without_separate_capture"));
    ScopeExit restore([] { SetUiFeaturesForTest(nullptr); });
    const auto loadDefault = [] {
        Config config;
        Expect(LoadEmbeddedDefaultConfig(config), "Expected the default config to load.");
        return config;
    };
    Expect(loadDefault().hideAnimationsInGame, "Expected the animations to be only on OBS where OBS gets its own picture.");
    const platform::UiFeatures noFeatures;
    SetUiFeaturesForTest(&noFeatures);
    Expect(!loadDefault().hideAnimationsInGame, "Expected the animations on the screen where OBS records the screen.");
}

void RunHotkeyPopupWithSuperKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    std::set<KeyCode> held;
    ScopeExit restore([] {
        SetUiFeaturesForTest(nullptr);
        SetHeldKeysForTest(nullptr);
    });
    const auto frame = [&] {
        Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly.");
        RenderSettingsGUI();
        window.EndFrame();
    };
    const auto press = [&](KeyCode key) {
        held.insert(key);
        RecordBindingInput(key, 0, false);
        frame();
    };
    const auto open = [&](const char* name) {
        PrepareRichConfigForGui(name);
        g_config.borderlessHotkey.clear();
        SetHeldKeysForTest(&held);
        s_mainHotkeyToBind = -998;
        frame();
        frame();
    };

    const platform::UiFeatures macFeatures{ .superInHotkeys = true };
    SetUiFeaturesForTest(&macFeatures);
    open("hotkey_popup_with_command_key");
    press(Key::LeftSuper);
    frame();
    Expect(s_mainHotkeyToBind == -998, "Expected the popup to wait for the second key.");
    press('G');
    Expect(s_mainHotkeyToBind == -998, "Expected the popup to wait for the releases.");
    held.erase('G');
    frame();
    held.clear();
    frame();
    Expect(s_mainHotkeyToBind == -1, "Expected the releases to confirm.");
    Expect(g_config.borderlessHotkey == std::vector<KeyCode>{ Key::LeftSuper, 'G' }, "Expected Cmd and G.");

    open("hotkey_popup_with_command_key_alone");
    press(Key::RightSuper);
    held.clear();
    frame();
    Expect(g_config.borderlessHotkey == std::vector<KeyCode>{ Key::RightSuper }, "Expected Cmd alone after its release.");

    SetUiFeaturesForTest(nullptr);
    open("hotkey_popup_with_windows_key");
    press(Key::LeftSuper);
    Expect(s_mainHotkeyToBind == -1 && g_config.borderlessHotkey == std::vector<KeyCode>{ Key::LeftSuper },
           "Expected the Windows key to be bound at once.");
    held.clear();
}

void RunKeyRebindGuiKeyboardLayoutOfOtherSystemTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_of_other_system", {});
    ScopeExit restore([] { SetUiFeaturesForTest(nullptr); });

    const auto expectKeys = [&](std::initializer_list<KeyCode> shown, std::initializer_list<KeyCode> hidden, const char* keyboard) {
        ResetGuiTestInteractionRects();
        for (int frame = 0; frame < 2; ++frame) { RenderKeyboardInputsFrame(window); }
        const auto isShown = [](KeyCode vk) {
            return HasGuiInteractionRect(("inputs.keyboard_layout.key." + std::to_string(vk)).c_str());
        };
        for (const KeyCode vk : shown) { Expect(isShown(vk), "Expected key " + std::to_string(vk) + " on " + keyboard + "."); }
        for (const KeyCode vk : hidden) { Expect(!isShown(vk), "Expected no key " + std::to_string(vk) + " on " + keyboard + "."); }
    };
    const auto rectOf = [](KeyCode vk) {
        const std::string id = "inputs.keyboard_layout.key." + std::to_string(vk);
        return ExpectGuiInteractionRect(id.c_str(), id.c_str());
    };

    OpenKeyboardLayout(window);
    expectKeys({ Key::PrintScreen, Key::ScrollLock, Key::Pause, Key::ContextMenu, Key::LeftSuper, Key::RightAlt },
               { Key::F13, Key::F14, Key::F15, Key::NumpadEqual }, "a PC keyboard");
    Expect(rectOf(Key::LeftSuper).minX < rectOf(Key::LeftAlt).minX, "Expected the Windows key left of Alt.");
    const float rightEdge = rectOf(Key::NumpadMultiply).maxX;

    const platform::UiFeatures noFeatures;
    SetUiFeaturesForTest(&noFeatures);
    expectKeys({ Key::F13, Key::F14, Key::F15, Key::NumpadEqual, Key::NumpadAdd, Key::NumpadSubtract, Key::LeftSuper, Key::RightSuper },
               { Key::PrintScreen, Key::ScrollLock, Key::Pause, Key::ContextMenu }, "a Mac keyboard");
    Expect(rectOf(Key::LeftAlt).minX < rectOf(Key::LeftSuper).minX, "Expected Option left of Command.");
    Expect(rectOf(Key::NumpadDivide).maxX <= rightEdge + 1.0f && rectOf(Key::NumpadMultiply).minX >= rightEdge,
           "Expected the number pad's = to push / and * one key to the right.");
    Expect(rectOf(Key::NumpadSubtract).minY < rectOf(Key::NumpadAdd).minY, "Expected - above +.");
}

// OBS copies the frame with a blit from framebuffer 0 and gets the published picture. After a resize a new texture can have
// the name of a deleted one, and the redirect framebuffer must not keep the old picture then.
void RunHookObsRedirectReusedTextureNameTest(TestRunMode runMode = TestRunMode::Automated) {
    constexpr int kSize = 8;
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("hook_obs_redirect_reused_texture_name"));

    GLuint texture = 0;
    glGenTextures(1, &texture);
    const auto withdraw = [&] {
        WaitForObsOverrideTextureConsumer(texture);
        ClearObsOverride();
        glDeleteTextures(1, &texture);
    };
    const auto publish = [&](unsigned char red, unsigned char blue) {
        std::vector<unsigned char> pixels;
        for (int i = 0; i < kSize * kSize; ++i) { pixels.insert(pixels.end(), { red, 0, blue, 255 }); }
        BindTextureDirect(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kSize, kSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        BindTextureDirect(GL_TEXTURE_2D, 0);
        SetObsOverrideTexture(texture, kSize, kSize);
    };
    ScopedFramebufferSurface surface(kSize, kSize);
    surface.BindAndClear();
    GLint surfaceFramebuffer = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &surfaceFramebuffer);
    const auto capture = [&](GLint readFramebuffer) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        return platform::gl_capture::RedirectBlit(readFramebuffer, 0, 0, kSize, kSize, 0, 0, kSize, kSize, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    };
    const auto expectPicture = [&](const Color& expected, const char* message) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(surfaceFramebuffer));
        ExpectFramebufferPixelColorNear(kSize / 2, kSize / 2, kSize, expected, message);
    };

    publish(255, 0);
    Expect(!capture(surfaceFramebuffer), "Only a blit from the default framebuffer is OBS's.");
    Expect(capture(0), "OBS should get the published picture.");
    expectPicture({ 1.0f, 0.0f, 0.0f, 1.0f }, "The redirected blit should copy the published picture.");

    withdraw();
    Expect(!capture(0), "OBS should get the frame itself while no picture is published.");

    // The name is free again, and this context creates a texture for whatever name is bound.
    publish(0, 255);
    Expect(capture(0), "OBS should get the second picture.");
    expectPicture({ 0.0f, 0.0f, 1.0f, 1.0f }, "A new texture with the name of a deleted one should be attached again.");
    withdraw();
}

// Every image of the cursors that come with Windows, one at a time and in its own size, so that nothing has to scale it.
void RunPlatformCursorDecoderMatchesWindowsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("platform_cursor_decoder_matches_windows");
    ResetGlobalTestState(root);
    std::error_code directoryError;
    std::filesystem::directory_iterator files(L"C:/Windows/Cursors", directoryError);
    if (directoryError) { std::cout << "SKIP (no cursors of Windows)" << std::endl; return; }

    const auto read32 = [](const std::vector<unsigned char>& bytes, size_t offset) {
        uint32_t value = 0;
        memcpy(&value, &bytes[offset], sizeof(value));
        return value;
    };
    int compared = 0;
    std::string differences;
    for (const auto& entry : files) {
        if (_wcsicmp(entry.path().extension().c_str(), L".cur") != 0) { continue; }
        std::ifstream input(entry.path(), std::ios::binary);
        const std::vector<unsigned char> file((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        for (size_t i = 0; file.size() > 6 && i < file[4] && 22 + i * 16 <= file.size(); ++i) {
            const size_t length = read32(file, 14 + i * 16);
            const size_t offset = read32(file, 18 + i * 16);
            if (length < 40 || offset + length > file.size() || file[offset] == 0x89) { continue; }
            const int size = static_cast<int>(read32(file, offset + 4));
            const bool hasAlpha = file[offset + 14] == 32;

            std::vector<unsigned char> single(file.begin(), file.begin() + 6);
            single[4] = 1;
            single.insert(single.end(), file.begin() + 6 + i * 16, file.begin() + 22 + i * 16);
            single[18] = 22;
            single[19] = single[20] = single[21] = 0;
            single.insert(single.end(), file.begin() + offset, file.begin() + offset + length);
            // Windows smooths cursors with alpha when it loads them, but not icons.
            if (hasAlpha) { single[2] = 1; }
            const std::filesystem::path path = root / (hasAlpha ? L"single.ico" : L"single.cur");
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(single.data()), static_cast<std::streamsize>(single.size()));

            const HANDLE handle = LoadImageW(nullptr, path.c_str(), hasAlpha ? IMAGE_ICON : IMAGE_CURSOR, 0, 0, LR_LOADFROMFILE);
            platform::DecodedCursor expected;
            const bool loaded = platform::DecodeCursorHandle(handle, expected);
            platform::DestroyCursorHandle(handle, hasAlpha);
            CursorFileImage actual;
            std::string error;
            const bool decoded = DecodeCursorFile(single, size, actual, error);
            ++compared;
            bool same = loaded && decoded && expected.width == actual.width && expected.height == actual.height &&
                        expected.hotspotX == actual.hotspotX && expected.hotspotY == actual.hotspotY &&
                        expected.invertBgra == actual.invertBgra && expected.bgra.size() == actual.bgra.size();
            for (size_t pixel = 0; same && pixel < actual.bgra.size(); pixel += 4) {
                // The colour of a clear pixel does not matter.
                same = expected.bgra[pixel + 3] == actual.bgra[pixel + 3] &&
                       (actual.bgra[pixel + 3] == 0 || memcmp(&expected.bgra[pixel], &actual.bgra[pixel], 3) == 0);
            }
            if (!same) { differences += " " + Narrow(entry.path().filename().wstring()) + "/" + std::to_string(size) + " " + error; }
        }
    }
    Expect(compared > 0, "Expected cursors to compare.");
    Expect(differences.empty(), "These cursors look different when Windows loads them:" + differences);
}

// Gives CaptureWindowContent whatever the test wants.
class FakeWindowCapturer final : public platform::WindowCapturer {
  public:
    platform::WindowCaptureResult result = platform::WindowCaptureResult::Captured;
    platform::WindowCaptureImage image;
    int suspended = 0;

    platform::WindowCaptureResult Capture(platform::ForeignWindowId, const platform::WindowCaptureOptions&, platform::WindowCaptureImage& out) override {
        out = image;
        return result;
    }
    void Suspend() override { ++suspended; }
};

void RunModeWindowOverlayCaptureResultsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_window_overlay_capture_results"));
    using enum platform::WindowCaptureResult;

    static constexpr unsigned char kPixels[] = { 10, 20, 30, 40, 0, 0, 255, 200 }; // BGRA
    WindowOverlayConfig overlay;
    overlay.name = "Results";
    overlay.captureMethod = "Windows 10+";
    WindowOverlayCacheEntry entry;
    // Windows of this process are not captured, so this uses the desktop.
    entry.targetWindow.store(reinterpret_cast<platform::ForeignWindowId>(GetDesktopWindow()));
    auto ownedCapturer = std::make_unique<FakeWindowCapturer>();
    FakeWindowCapturer& capturer = *ownedCapturer;
    entry.capturer = std::move(ownedCapturer);

    struct Outcome {
        bool captured = false;
        WindowOverlayStatus status = WindowOverlayStatus::Unknown;
        int frameWidth = 0; // 0: no new frame
    };
    const auto capture = [&](platform::WindowCaptureResult result, bool drawn = false, bool minimized = false, int width = 2, int height = 1) {
        capturer.result = result;
        capturer.image = { kPixels, width, height, drawn, minimized, false };
        entry.needsUpdate.store(true);
        entry.hasNewFrame.store(false);
        entry.notRespondingUntil = {};
        Outcome outcome;
        outcome.captured = CaptureWindowContent(entry, overlay);
        outcome.status = entry.captureStatus.load();
        outcome.frameWidth = entry.hasNewFrame.load() ? entry.readyBuffer->width : 0;
        return outcome;
    };
    const auto expect = [&](const Outcome& outcome, bool captured, WindowOverlayStatus status, int frameWidth, const std::string& what) {
        Expect(outcome.captured == captured && outcome.status == status && outcome.frameWidth == frameWidth,
               what + ": captured " + std::to_string(outcome.captured) + ", status " + std::to_string(static_cast<int>(outcome.status)) +
                   ", frame width " + std::to_string(outcome.frameWidth));
    };
    constexpr int kErrorFrame = 64;
    expect(capture(Captured, true), true, WindowOverlayStatus::Capturing, 2, "a captured window");
    expect(capture(Captured, false), true, WindowOverlayStatus::Failed, 2, "a window that did not draw");
    expect(capture(Captured, true, true), true, WindowOverlayStatus::NotShown, 2, "a minimized window with pixels");
    expect(capture(NothingToCapture, false, true, 0, 0), false, WindowOverlayStatus::NotShown, 0, "a minimized window");
    expect(capture(NothingToCapture, false, false, 0, 0), false, WindowOverlayStatus::Failed, 0, "an empty window");
    expect(capture(Failed), false, WindowOverlayStatus::Failed, kErrorFrame, "unreadable pixels");
    expect(capture(TooLarge, false, false, 9000, 9000), false, WindowOverlayStatus::TooLarge, kErrorFrame, "a large window");
    expect(capture(Unchanged), true, WindowOverlayStatus::Capturing, 0, "an unchanged window");
    expect(capture(Pending), false, WindowOverlayStatus::Unknown, 0, "a capture that starts");
    expect(capture(NotShown), false, WindowOverlayStatus::NotShown, 0, "a hidden window");
    expect(capture(PermissionDenied), false, WindowOverlayStatus::PermissionDenied, 0, "a missing permission");
    expect(capture(NotResponding), false, WindowOverlayStatus::NotResponding, 0, "a hung window");
    Expect(entry.notRespondingUntil > std::chrono::steady_clock::now(), "A hung window should be left alone for a while.");
    overlay.captureMethod = "BitBlt";
    expect(capture(Failed), false, WindowOverlayStatus::Failed, 0, "unreadable pixels with BitBlt");
    expect(capture(TooLarge, false, false, 9000, 9000), false, WindowOverlayStatus::TooLarge, 0, "a large window with BitBlt");

    // Red is keyed out. A window without alpha of its own is opaque elsewhere.
    overlay.enableColorKey = true;
    overlay.colorKeys = { { { 1.0f, 0.0f, 0.0f }, 0.05f } };
    const auto pixels = [&] { return std::vector<unsigned char>(entry.readyBuffer->pixelData, entry.readyBuffer->pixelData + 8); };
    capture(Captured, true);
    Expect(pixels() == std::vector<unsigned char>({ 30, 20, 10, 255, 255, 0, 0, 0 }), "The color key should make red pixels clear.");
    capture(Captured, false);
    Expect(pixels() == std::vector<unsigned char>({ 30, 20, 10, 255, 255, 0, 0, 255 }), "A window that did not draw should have no color key.");
    capturer.image = { kPixels, 2, 1, true, false, true };
    capturer.result = Captured;
    entry.needsUpdate.store(true);
    overlay.enableColorKey = false;
    CaptureWindowContent(entry, overlay);
    Expect(pixels() == std::vector<unsigned char>({ 30, 20, 10, 40, 255, 0, 0, 200 }), "The window's own alpha should be kept.");

    Expect(capturer.suspended == 0, "A window that exists should keep its capture.");
    entry.targetWindow.store(platform::kNoForeignWindow);
    Expect(!CaptureWindowContent(entry, overlay) && capturer.suspended == 1, "The capture should stop once the window is gone.");
}

void RunPlatformBrowserOverlayFramesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("platform_browser_overlay_frames"));
    namespace frames = browser_overlay_frames;
    const auto resetConfig = [](std::vector<BrowserOverlayConfig> overlays) {
        g_config.browserOverlays = std::move(overlays);
        PublishConfigSnapshot();
    };
    std::vector<std::pair<BrowserOverlaySettings, frames::Change>> changed;
    std::vector<std::string> removed;
    const auto reconcile = [&] {
        changed.clear();
        removed.clear();
        frames::Reconcile([&](const BrowserOverlaySettings& settings, const frames::Change& change) { changed.emplace_back(settings, change); },
                          [&](const std::string& name) { removed.push_back(name); });
    };
    ScopeExit cleanUp([&] {
        frames::SetBackendFailure(0);
        resetConfig({});
        reconcile();
    });

    BrowserOverlayConfig page;
    page.name = "Page";
    page.url = "https://example.com";
    page.customCss = "p { color: red; }";
    page.browserWidth = 0;
    page.browserHeight = 1;
    page.fps = 0;
    page.reloadInterval = -5;
    page.transparentBackground = true;
    Expect(GetBrowserOverlayStatus(page.name).status == BrowserOverlayStatus::Unknown, "An overlay that nobody has seen has no status.");
    resetConfig({ page });
    reconcile();
    Expect(changed.size() == 1 && changed[0].second.isNew && removed.empty(), "Expected one new overlay.");
    const BrowserOverlaySettings& settings = changed[0].first;
    Expect(settings.name == "Page" && settings.url == page.url && settings.width == 1 && settings.height == 1 && settings.fps == 1 &&
               settings.reloadIntervalMs == 0,
           "Expected the settings with limited numbers.");
    Expect(frames::BuildInjectedCss(settings) == "html, body { background: transparent !important; }\np { color: red; }",
           "Unexpected style: " + frames::BuildInjectedCss(settings));
    Expect(GetBrowserOverlayStatus(page.name).status == BrowserOverlayStatus::Starting, "A new overlay is starting.");

    frames::SetStatus(page.name, { BrowserOverlayStatus::InvalidAddress, 7 });
    frames::SetLoadStatus(page.name, { BrowserOverlayStatus::Loaded, 0 });
    Expect(GetBrowserOverlayStatus(page.name).status == BrowserOverlayStatus::InvalidAddress && GetBrowserOverlayStatus(page.name).code == 7,
           "Loads of the old page say nothing about an invalid address.");
    frames::SetStatus(page.name, { BrowserOverlayStatus::Loading, 0 });
    frames::SetLoadStatus(page.name, { BrowserOverlayStatus::Loaded, 0 });
    Expect(GetBrowserOverlayStatus(page.name).status == BrowserOverlayStatus::Loaded, "Expected the page to be loaded.");

    Expect(!frames::TakeReloadRequest(page.name), "Nobody asked for a reload.");
    RequestBrowserOverlayRefresh(page.name);
    Expect(frames::TakeReloadRequest(page.name) && !frames::TakeReloadRequest(page.name), "A refresh should be reported once.");

    const auto submit = [&](unsigned char red, bool fromTransparentCapture) {
        const std::vector<unsigned char> pixels = { red, 0, 0, 255 };
        frames::SubmitFrame(page.name, pixels.data(), 1, 1, fromTransparentCapture);
    };
    const auto shownRed = [&] {
        BrowserOverlayPixelFrame frame;
        return AcquireBrowserOverlayPixelFrame(page, frame) ? static_cast<int>(frame.pixels->front()) : -1;
    };
    submit(11, true);
    Expect(shownRed() == 11, "Expected the transparent page.");
    page.transparentBackground = false;
    page.browserWidth = 640;
    page.url = "https://example.org";
    resetConfig({ page });
    reconcile();
    Expect(changed.size() == 1 && !changed[0].second.isNew && changed[0].second.transparency && changed[0].second.size && changed[0].second.url &&
               !changed[0].second.css && !changed[0].second.mediaKeys && !changed[0].second.hardwareAcceleration,
           "Expected only the changed settings to be reported.");
    submit(22, false);
    submit(33, true);
    Expect(shownRed() == 22, "A late picture of the transparent page should not replace the opaque one.");
    reconcile();
    Expect(changed.size() == 1 && !changed[0].second.url && !changed[0].second.size && !changed[0].second.transparency,
           "An overlay without a change should be reported too.");

    RemoveBrowserOverlayFromCache(page.name);
    Expect(GetBrowserOverlayStatus(page.name).status == BrowserOverlayStatus::Unknown, "A deleted overlay has no status.");
    resetConfig({});
    reconcile();
    Expect(changed.empty() && removed == std::vector<std::string>{ "Page" }, "Expected the backend to hear of the deleted overlay.");
    submit(44, false);
    Expect(shownRed() == -1, "A deleted overlay should take no pictures.");

    frames::SetBackendFailure(-5);
    Expect(GetBrowserOverlayStatus("Another").status == BrowserOverlayStatus::WebViewFailed && GetBrowserOverlayStatus("Another").code == -5,
           "Every overlay should report that no browser can start.");
}
