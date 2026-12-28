// An ImGui context without a window or renderer, for the parts of the Vulkan overlay pass that only build draw data.
class HeadlessImGuiContext {
  public:
    HeadlessImGuiContext() : m_previous(ImGui::GetCurrentContext()), m_context(ImGui::CreateContext()) {
        ImGui::SetCurrentContext(m_context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    }
    ~HeadlessImGuiContext() {
        ImGui::DestroyContext(m_context);
        ImGui::SetCurrentContext(m_previous);
    }
    HeadlessImGuiContext(const HeadlessImGuiContext&) = delete;
    HeadlessImGuiContext& operator=(const HeadlessImGuiContext&) = delete;

    void NewFrame() {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
    }

  private:
    ImGuiContext* m_previous;
    ImGuiContext* m_context;
};

void RunVulkanOverlayBorderOutsideRectangleTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    HeadlessImGuiContext context;
    context.NewFrame();

    const ImVec2 minimum(100.0f, 120.0f), maximum(300.0f, 260.0f);
    for (const int radius : { 0, 20 }) {
        for (const int width : { 1, 4, 9 }) {
            ImDrawList list(ImGui::GetDrawListSharedData());
            list._ResetForNewFrame();
            list.PushClipRectFullScreen();
            // Without anti-aliasing every vertex lies on an edge of the border.
            list.Flags = ImDrawListFlags_None;
            VulkanRenderer::AddOutsideBorder(&list, minimum, maximum, IM_COL32_WHITE, width, radius);

            const std::string label = "width " + std::to_string(width) + ", radius " + std::to_string(radius);
            Expect(list.VtxBuffer.Size > 0, "Expected border geometry for " + label + ".");
            float left = FLT_MAX, top = FLT_MAX, right = -FLT_MAX, bottom = -FLT_MAX;
            for (const ImDrawVert& vertex : list.VtxBuffer) {
                left = (std::min)(left, vertex.pos.x);
                top = (std::min)(top, vertex.pos.y);
                right = (std::max)(right, vertex.pos.x);
                bottom = (std::max)(bottom, vertex.pos.y);
                if (radius == 0) {
                    Expect(!(vertex.pos.x > minimum.x + 0.1f && vertex.pos.x < maximum.x - 0.1f &&
                             vertex.pos.y > minimum.y + 0.1f && vertex.pos.y < maximum.y - 0.1f),
                           "Expected the border to leave the rectangle's content uncovered for " + label + ".");
                }
            }
            const float thickness = static_cast<float>(width);
            Expect(std::fabs(left - (minimum.x - thickness)) < 0.1f && std::fabs(top - (minimum.y - thickness)) < 0.1f &&
                       std::fabs(right - (maximum.x + thickness)) < 0.1f && std::fabs(bottom - (maximum.y + thickness)) < 0.1f,
                   "Expected the border to reach its full width outside the rectangle for " + label + ".");
        }
    }
    ImGui::Render();
}

void RunVulkanOldBorderPlacementTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    HeadlessImGuiContext context;
    context.NewFrame();

    const ImVec2 minimum(100.0f, 120.0f), maximum(300.0f, 260.0f);
    auto vertices = [](auto&& draw) {
        ImDrawList list(ImGui::GetDrawListSharedData());
        list._ResetForNewFrame();
        list.PushClipRectFullScreen();
        draw(&list);
        std::vector<std::pair<float, float>> result;
        for (const ImDrawVert& vertex : list.VtxBuffer) { result.emplace_back(vertex.pos.x, vertex.pos.y); }
        return result;
    };
    for (const int radius : { 0, 20 }) {
        for (const int width : { 1, 4, 9 }) {
            const std::string label = " for width " + std::to_string(width) + ", radius " + std::to_string(radius) + ".";
            BorderConfig border;
            border.width = width;
            border.radius = radius;
            const float thickness = static_cast<float>(width), rounding = static_cast<float>(radius), inset = thickness * 0.5f;
            auto overlay = [&](ImDrawList* list) { VulkanRenderer::AddOverlayBorder(list, minimum, maximum, IM_COL32_WHITE, border); };
            auto viewport = [&](ImDrawList* list) { VulkanRenderer::AddViewportBorder(list, minimum, maximum, IM_COL32_WHITE, border); };
            const auto outside = vertices(
                [&](ImDrawList* list) { VulkanRenderer::AddOutsideBorder(list, minimum, maximum, IM_COL32_WHITE, width, radius); });

            border.vulkanOldPlacement = true;
            Expect(vertices(overlay) == vertices([&](ImDrawList* list) {
                       list->AddRect(minimum, maximum, IM_COL32_WHITE, rounding, 0, thickness);
                   }),
                   "An old overlay border should stay centered on the edge" + label);
            Expect(vertices(viewport) == vertices([&](ImDrawList* list) {
                       list->AddRect(ImVec2(minimum.x + inset, minimum.y + inset), ImVec2(maximum.x - inset, maximum.y - inset),
                                     IM_COL32_WHITE, rounding, 0, thickness);
                   }),
                   "An old game border should stay inside the game" + label);

            border.vulkanOldPlacement = false;
            Expect(vertices(overlay) == outside && vertices(viewport) == outside, "A new border should be drawn outside" + label);
        }
    }
    ImGui::Render();
}

void RunVulkanMirrorCaptureTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    MirrorConfig mirror;
    mirror.captureWidth = 60;
    mirror.captureHeight = 40;
    mirror.border.type = MirrorBorderType::Dynamic;
    mirror.border.dynamicThickness = 3;
    Expect(VulkanRenderer::GetMirrorBorderPadding(mirror) == 3, "Expected room for the border around a mirror.");
    mirror.border.vulkanUnpadded = true;
    Expect(VulkanRenderer::GetMirrorBorderPadding(mirror) == 0, "Expected an old mirror border to keep its place inside the mirror.");

    struct Case {
        int x, y;
        bool visible;
        int oldX, oldY, oldW, oldH;
    };
    // The game frame is 200 x 100.
    const Case cases[] = {
        { 20, 10, true, 20, 10, 60, 40 },   { -15, -5, true, 0, 0, 60, 40 }, { 170, 80, true, 170, 80, 30, 20 },
        { 200, 10, false, 200, 10, 0, 40 }, { 20, 100, false, 20, 100, 60, 0 },
    };
    for (const Case& test : cases) {
        const MirrorCaptureConfig input{ test.x, test.y, "topLeftScreen" };
        const std::string label = " for a capture at " + std::to_string(test.x) + ", " + std::to_string(test.y) + ".";
        int x, y, width, height;
        mirror.clampCaptureToFrame = true;
        Expect(VulkanRenderer::GetMirrorCaptureRect(mirror, input, 200, 100, x, y, width, height) == test.visible && x == test.oldX &&
                   y == test.oldY && width == test.oldW && height == test.oldH,
               "An old mirror should stay cut off at the frame's edge" + label);
        mirror.clampCaptureToFrame = false;
        Expect(VulkanRenderer::GetMirrorCaptureRect(mirror, input, 200, 100, x, y, width, height) == test.visible && x == test.x &&
                   y == test.y && width == 60 && height == 40,
               "A mirror should keep its size at the frame's edge" + label);
    }
    int x, y, width, height;
    Expect(!VulkanRenderer::GetMirrorCaptureRect(mirror, { -60, 0, "topLeftScreen" }, 200, 100, x, y, width, height),
           "Expected no capture completely left of the frame.");
}

void RunVulkanGradientDirectionTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    BackgroundConfig background;
    background.selectedMode = "gradient";
    background.gradientStops = { { { 1.0f, 0.0f, 0.0f }, 0.0f }, { { 0.0f, 0.0f, 1.0f }, 1.0f } };
    background.gradientAngle = 90.0f;
    auto color = [&](float u, float v) { return VulkanRenderer::GetBackgroundGradientColor(background, u, v, 1.5f); };

    // OpenGL puts the first color of a 90 degree gradient at the bottom.
    Expect(color(0.5f, 1.0f) == IM_COL32(255, 0, 0, 255) && color(0.5f, 0.0f) == IM_COL32(0, 0, 255, 255),
           "Expected Vulkan gradients to run in the same direction as OpenGL gradients.");
    background.gradientFromTop = true;
    Expect(color(0.5f, 0.0f) == IM_COL32(255, 0, 0, 255) && color(0.5f, 1.0f) == IM_COL32(0, 0, 255, 255),
           "Expected an old gradient to keep starting at the top.");

    background.gradientAngle = 30.0f;
    background.gradientAnimationSpeed = 1.0f;
    for (const GradientAnimationType animation : { GradientAnimationType::None, GradientAnimationType::Rotate, GradientAnimationType::Slide,
                                                   GradientAnimationType::Wave, GradientAnimationType::Spiral }) {
        background.gradientAnimation = animation;
        for (const float u : { 0.1f, 0.75f }) {
            for (const float v : { 0.25f, 0.75f }) {
                background.gradientFromTop = true;
                const unsigned int old = color(u, v);
                background.gradientFromTop = false;
                Expect(color(u, 1.0f - v) == old, "Expected the fix to turn the gradient over and change nothing else.");
            }
        }
    }
}

void RunVulkanRebindIndicatorCornerTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    KeyRebindsConfig rebinds;
    auto expectAt = [&](int position, float x, float y) {
        rebinds.indicatorPosition = position;
        const ImVec2 at = VulkanRenderer::GetRebindIndicatorPosition(rebinds, 800.0f, 600.0f, 50.0f, 40.0f, 10.0f);
        Expect(at.x == x && at.y == y, "The rebind indicator is in the wrong corner for position " + std::to_string(position) + ".");
    };
    for (const bool old : { false, true }) {
        rebinds.indicatorTopLeftAtBottomRight = old;
        expectAt(0, old ? 740.0f : 10.0f, old ? 550.0f : 10.0f);
        expectAt(1, 740.0f, 10.0f);
        expectAt(2, 10.0f, 550.0f);
        expectAt(3, 740.0f, 550.0f);
    }
}

void RunVulkanTextureSourcesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    using namespace VulkanRenderer;
    Expect(GetTextureAssetKey(true, "Thin") != GetTextureAssetKey(false, "Thin"),
           "A mode background and an image with the same name must not share a texture.");

    TextureSources sources;
    const auto start = std::chrono::steady_clock::now();
    const std::string id = "indicator";
    Expect(RequestTextureSource(sources, id, "a.png", 1, false, start), "Expected a new image to load.");
    Expect(!RequestTextureSource(sources, id, "a.png", 1, false, start + std::chrono::seconds(1)), "Expected no second load during the first.");
    Expect(RequestTextureSource(sources, id, "a.png", 1, true, start + std::chrono::seconds(1)),
           "Expected a profile switch to load an unfinished image again.");
    Expect(AcceptDecodedTexture(sources, id, "") && RequestTextureSource(sources, id, "a.png", 1, false, start + std::chrono::seconds(7)),
           "Expected an image that did not load to be tried again after the bundled one took its place.");
    Expect(AcceptDecodedTexture(sources, id, "a.png"), "Expected the configured image to be used.");
    Expect(!RequestTextureSource(sources, id, "a.png", 1, false, start + std::chrono::hours(1)), "Expected a config change to keep a loaded image.");
    Expect(!RequestTextureSource(sources, id, "a.png", 1, true, start), "Expected a profile switch to keep a loaded image.");
    Expect(RequestTextureSource(sources, id, "a.png", 2, false, start), "Expected a replaced file to load.");
    Expect(RequestTextureSource(sources, id, "b.png", 2, false, start), "Expected a new path to load.");
    Expect(!AcceptDecodedTexture(sources, id, "a.png"), "Expected a late image of the old path to be dropped.");
    Expect(RequestTextureSource(sources, id, "", 0, false, start) && AcceptDecodedTexture(sources, id, ""), "Expected the bundled image to load.");
    Expect(!RequestTextureSource(sources, id, "", 0, false, start + std::chrono::hours(1)), "Expected the bundled image to load once.");
    Expect(AcceptDecodedTexture(sources, "Some Image", "c.png"), "Expected images with no recorded source to be used.");
}

POINT g_fakeCursor{};
bool g_fakeLeftButton = false;
BOOL WINAPI FakeGetCursorPos(POINT* point) {
    *point = g_fakeCursor;
    return TRUE;
}
SHORT WINAPI FakeGetAsyncKeyState(int vk) { return vk == VK_LBUTTON && g_fakeLeftButton ? static_cast<SHORT>(0x8000) : 0; }

// A 16x16 image with a red upper half and a blue lower half.
void WriteRedOverBlueBmp(const std::filesystem::path& path) {
    std::vector<unsigned char> bytes(54 + 16 * 16 * 3, 0);
    bytes[0] = 'B';
    bytes[1] = 'M';
    bytes[10] = 54;
    bytes[14] = 40;
    bytes[18] = bytes[22] = 16;
    bytes[26] = 1;
    bytes[28] = 24;
    for (size_t pixel = 0; pixel < 16 * 16; ++pixel) {
        // BMP rows run from the bottom up, in BGR.
        bytes[54 + pixel * 3 + (pixel < 16 * 8 ? 0 : 2)] = 255;
    }
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void RunCursorTrailSpriteUprightTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    const std::filesystem::path root = PrepareCaseDirectory("cursor_trail_sprite_upright");
    ResetGlobalTestState(root);
    WriteRedOverBlueBmp(root / "sprite.bmp");

    const HWND hwnd = g_minecraftHwnd.load(std::memory_order_acquire);
    const MH_STATUS initialized = MH_Initialize();
    void* const target = reinterpret_cast<void*>(&GetCursorPos);
    ScopeExit cleanup([&] {
        MH_RemoveHook(target);
        if (initialized == MH_OK) { MH_Uninitialize(); }
        stbi_set_flip_vertically_on_load(false);
    });
    void* original = nullptr;
    Expect(MH_CreateHook(target, reinterpret_cast<void*>(&FakeGetCursorPos), &original) == MH_OK && MH_EnableHook(target) == MH_OK,
           "Failed to replace the mouse position for the trail test.");

    CursorTrailConfig trail;
    trail.enabled = true;
    trail.spritePath = WideToUtf8((root / "sprite.bmp").wstring());
    trail.spriteSizePx = 64;
    trail.stampSpacingPx = 20;
    trail.lifetimeMs = 60000;
    trail.opacity = 1.0f;
    trail.color = { 1.0f, 1.0f, 1.0f };
    trail.useGradient = trail.useVelocitySize = false;

    // Loading the configured images leaves this on.
    stbi_set_flip_vertically_on_load(true);
    const SurfaceSize client = GetWindowClientSize(hwnd);
    ScopedFramebufferSurface surface(client.width, client.height);
    surface.BindAndClear();
    for (const int x : { 100, 120 }) {
        g_fakeCursor = { x, 100 };
        ClientToScreen(hwnd, &g_fakeCursor);
        RenderCursorTrail(hwnd, client.width, client.height, trail);
    }
    glFinish();
    Expect(IsColorNear(ReadFramebufferPixelColor(120, 84, client.height), Color{ 1.0f, 0.0f, 0.0f, 1.0f }, 0.05f) &&
               IsColorNear(ReadFramebufferPixelColor(120, 116, client.height), Color{ 0.0f, 0.0f, 1.0f, 1.0f }, 0.05f),
           "Expected the trail sprite to be upright.");
}

void RunImageLoadBottomRowFirstTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("image_load_bottom_row_first");
    ResetGlobalTestState(root);
    WriteRedOverBlueBmp(root / "image.bmp");

    // The Vulkan indicators and trail can load before LoadAllImages turns the global flag on.
    stbi_set_flip_vertically_on_load(false);
    LoadImageAsync(DecodedImageData::Type::UserImage, "Row Order", "image.bmp", root.wstring());
    std::vector<DecodedImageData> decoded;
    for (int attempt = 0; attempt < 200 && decoded.empty(); ++attempt) {
        Sleep(10);
        std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
        decoded.swap(g_decodedImagesQueue);
    }
    Expect(decoded.size() == 1 && decoded[0].data && decoded[0].height == 16, "Expected the image to be decoded.");
    const bool bottomRowFirst = decoded[0].data[2] == 255;
    const std::string path = decoded[0].path;
    stbi_image_free(decoded[0].data);
    Expect(bottomRowFirst, "Expected the bottom row of the image first, whatever the global flag says.");
    Expect(path == "image.bmp", "Expected the decoded image to carry its configured path.");
}

void RunVulkanEditorDragsFixOldDrawingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    RegisterWindowClass();
    constexpr int kScreenW = 1000, kScreenH = 700;
    const HWND hwnd = CreateWindowExW(0, kWindowClassName, L"Toolscreen Editor Test", WS_POPUP, 0, 0, kScreenW, kScreenH, nullptr, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
    Expect(hwnd != nullptr, "Failed to create the editor test window.");
    g_minecraftHwnd.store(hwnd, std::memory_order_release);
    HeadlessImGuiContext context;

    // The editor polls the real mouse, so the test answers for it.
    const MH_STATUS initialized = MH_Initialize();
    void* const targets[] = { reinterpret_cast<void*>(&GetCursorPos), reinterpret_cast<void*>(&GetAsyncKeyState) };
    ScopeExit cleanup([&] {
        for (void* target : targets) { MH_RemoveHook(target); }
        if (initialized == MH_OK) { MH_Uninitialize(); }
        g_mirrorDragMode = g_windowOverlayDragMode = false;
        g_windowOverlayCropMode = false;
        SetRenderBackendForTests(RenderBackend::Unknown);
        CleanupWindowOverlayCache();
        {
            std::unique_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
            g_mirrorInstances.clear();
        }
        g_minecraftHwnd.store(nullptr, std::memory_order_release);
        DestroyWindow(hwnd);
    });
    void* original = nullptr;
    Expect(MH_CreateHook(targets[0], reinterpret_cast<void*>(&FakeGetCursorPos), &original) == MH_OK &&
               MH_CreateHook(targets[1], reinterpret_cast<void*>(&FakeGetAsyncKeyState), &original) == MH_OK &&
               MH_EnableHook(targets[0]) == MH_OK && MH_EnableHook(targets[1]) == MH_OK,
           "Failed to replace the mouse.");

    ResetGlobalTestState(PrepareCaseDirectory("vulkan_editor_drags_fix_old_drawing"));
    SetRenderBackendForTests(RenderBackend::Vulkan);

    MirrorConfig mirror;
    mirror.name = "Old";
    mirror.captureWidth = 60;
    mirror.captureHeight = 40;
    mirror.input = { { -20, 50, "topLeftScreen" } };
    WindowOverlayConfig overlay;
    overlay.name = "Old";
    overlay.relativeTo = "topLeftScreen";
    overlay.x = 700;
    overlay.y = 100;
    ModeConfig mode;
    mode.id = "Editor";
    mode.width = 400;
    mode.height = 300;
    mode.sources = { { ModeSourceType::Mirror, mirror.name }, { ModeSourceType::WindowOverlay, overlay.name } };
    g_config.defaultMode = mode.id;
    g_config.modes = { mode };
    g_config.mirrors = { mirror };
    g_config.windowOverlays = { overlay };
    SetDrawingSettings(g_config, true);
    PublishConfigSnapshot();
    g_configLoaded = true;
    {
        std::lock_guard<std::mutex> lock(g_geometryMutex);
        g_lastFrameGeometry = { 400, 300, 300, 200, 400, 300 };
    }
    {
        std::unique_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
        auto& cache = g_mirrorInstances[mirror.name].cachedRenderState;
        cache.isValid = true;
        cache.mirrorScreenX = 100;
        cache.mirrorScreenY = 500;
        cache.mirrorScreenW = cache.mirrorScreenH = 80;
    }
    WindowOverlayPixelFrame frame;
    Expect(StageWindowOverlayTestFrame(overlay, MakeSolidRgbaPixels(200, 100, 255, 64, 32), 200, 100) &&
               AcquireWindowOverlayPixelFrame(overlay, frame),
           "Failed to stage a window overlay frame.");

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
    };
    MirrorConfig& oldMirror = g_config.mirrors.front();
    WindowOverlayConfig& oldOverlay = g_config.windowOverlays.front();

    g_mirrorDragMode = true;
    drag(140, 540, 0, 0);
    Expect(g_selectedMirrorName == mirror.name, "Expected a click to select the mirror.");
    // The capture area is at 280, 250 on the screen.
    drag(283, 252, 0, 0);
    Expect(oldMirror.clampCaptureToFrame && oldMirror.captureWidth == 60, "A click on a corner of the capture area should change nothing.");
    drag(310, 270, 0, 0);
    Expect(oldMirror.clampCaptureToFrame && oldMirror.input.front().x == -20, "A click on the capture area should change nothing.");
    drag(283, 252, 5, 0);
    Expect(!oldMirror.clampCaptureToFrame && oldMirror.captureWidth == 55, "Resizing the capture area should fix it at the frame's edge.");
    oldMirror.clampCaptureToFrame = true;
    drag(315, 270, 0, 7);
    Expect(!oldMirror.clampCaptureToFrame && oldMirror.input.front().y == 57, "Moving the capture area should fix it at the frame's edge.");

    g_mirrorDragMode = false;
    g_windowOverlayDragMode = true;
    drag(800, 150, 0, 0);
    Expect(g_selectedWindowOverlayName == overlay.name, "Expected a click to select the window overlay.");
    g_windowOverlayCropMode = true;
    drag(702, 102, 0, 0);
    Expect(oldOverlay.captureWindowFrame && !HasWindowOverlayCrop(oldOverlay), "A click on a crop corner should change nothing.");
    drag(702, 102, 10, 0);
    Expect(!oldOverlay.captureWindowFrame && oldOverlay.crop_left == 10, "A first crop should drop the title bar.");
    oldOverlay.captureWindowFrame = true;
    drag(702, 102, 10, 0);
    Expect(oldOverlay.captureWindowFrame && oldOverlay.crop_left == 20, "A crop that was tuned to the title bar should keep it.");
}

void RunVulkanObsSettingsGuiWindowsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    HeadlessImGuiContext context;
    // The settings window comes last, because a window that appears later would close its popup.
    for (int frame = 0; frame < 2; ++frame) {
        context.NewFrame();
        ImGui::Begin("keyboard");
        ImGui::BeginChild("keyboard-child", ImVec2(50.0f, 50.0f));
        ImGui::EndChild();
        ImGui::End();
        ImGui::Begin("profiler");
        ImGui::BeginChild("profiler-child", ImVec2(50.0f, 50.0f));
        ImGui::EndChild();
        ImGui::End();
        ImGui::Begin("settings");
        ImGui::BeginChild("settings-child", ImVec2(50.0f, 50.0f));
        ImGui::EndChild();
        if (frame == 0) ImGui::OpenPopup("settings-popup");
        if (ImGui::BeginPopup("settings-popup")) {
            ImGui::BeginChild("popup-child", ImVec2(50.0f, 50.0f));
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        ImGui::End();
        ImGui::Render();
    }

    const ImGuiWindow* settings = ImGui::FindWindowByName("settings");
    const ImGuiWindow* keyboard = ImGui::FindWindowByName("keyboard");
    int included = 0, excluded = 0;
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (!window->Active || window->IsFallbackWindow) continue;
        const bool isProfiler = std::string_view(window->Name).starts_with("profiler");
        Expect(VulkanRenderer::IsSettingsGuiWindow(window, settings, keyboard) == !isProfiler,
               std::string("Wrong OBS visibility for the window ") + window->Name + ".");
        ++(isProfiler ? excluded : included);
    }
    Expect(included == 6 && excluded == 2, "Expected three GUI windows and the profiler, each with its child window.");
    Expect(!VulkanRenderer::IsSettingsGuiWindow(ImGui::FindWindowByName("profiler"), settings, nullptr),
           "Expected a closed keyboard layout window to match nothing.");
}

void RunVulkanOverlayExceptionKeepsFrameTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    HeadlessImGuiContext context;
    ImGuiContext& state = *ImGui::GetCurrentContext();

    context.NewFrame();
    const bool completed = VulkanRenderer::RunImGuiContent("test content", [] {
        ImGui::Begin("settings");
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.5f);
        ImGui::PushID("row");
        ImGui::BeginDisabled();
        ImGui::BeginTable("table", 2);
        ImGui::TableNextColumn();
        ImGui::BeginChild("child", ImVec2(50.0f, 50.0f));
        throw std::filesystem::filesystem_error("exists", std::make_error_code(std::errc::io_error));
    });
    Expect(!completed, "Expected the exception to be reported.");
    Expect(state.CurrentWindowStack.Size == state.StackSizesInNewFrame.SizeOfWindowStack,
           "Expected the windows left open by the exception to be closed.");
    Expect(state.ColorStack.Size == 0 && state.StyleVarStack.Size == 0 && state.DisabledStackSize == 0,
           "Expected the style and disabled stacks to be restored.");
    ImGui::Render();
    Expect(ImGui::GetDrawData() && ImGui::GetDrawData()->Valid, "Expected the frame to end with valid draw data.");

    context.NewFrame();
    bool ran = false;
    Expect(VulkanRenderer::RunImGuiContent("test content", [&] {
               ImGui::Begin("settings");
               ImGui::End();
               ran = true;
           }) && ran,
           "Expected the next frame to draw normally.");
    ImGui::Render();
}

void RunVulkanWindowOverlayAnchorsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("vulkan_window_overlay_anchors"));
    ScopeExit cleanup([] {
        SetRenderBackendForTests(RenderBackend::Unknown);
        CleanupWindowOverlayCache();
    });

    // 180 x 90 after cropping, 360 x 90 after scaling and 720 x 90 when it also stretches with the game viewport.
    WindowOverlayConfig overlay;
    overlay.name = "Anchored";
    overlay.crop_left = 20;
    overlay.crop_top = 10;
    overlay.separateScale = true;
    overlay.scaleX = 2.0f;
    overlay.scaleY = 1.0f;
    overlay.enableInteraction = true;

    ModeConfig mode;
    mode.id = "Anchors";
    mode.width = 400;
    mode.height = 300;
    mode.stretch.enabled = true;
    mode.stretch.x = 100;
    mode.stretch.y = 50;
    mode.stretch.width = 800;
    mode.stretch.height = 300;
    mode.relativeStretching = true;
    mode.sources = { { ModeSourceType::WindowOverlay, overlay.name } };

    g_config.defaultMode = mode.id;
    g_config.modes = { mode };
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = mode.id;
        g_modeIdBuffers[0] = mode.id;
        g_modeIdBuffers[1] = mode.id;
    }
    WindowOverlayPixelFrame frame;
    Expect(StageWindowOverlayTestFrame(overlay, MakeSolidRgbaPixels(200, 100, 255, 64, 32), 200, 100) &&
               AcquireWindowOverlayPixelFrame(overlay, frame),
           "Failed to stage a window overlay frame.");

    constexpr int kScreenW = 1000, kScreenH = 700;
    struct Case {
        RenderBackend backend;
        const char* anchor;
        int left, top, width;
    };
    // Vulkan draws at container - size - offset for right and bottom anchors, OpenGL at container - size + offset.
    const Case cases[] = {
        { RenderBackend::Vulkan, "topLeftViewport", 120, 60, 720 },
        { RenderBackend::Vulkan, "topRightViewport", 160, 60, 720 },
        { RenderBackend::Vulkan, "bottomLeftViewport", 120, 250, 720 },
        { RenderBackend::Vulkan, "bottomRightViewport", 160, 250, 720 },
        { RenderBackend::Vulkan, "centerViewport", 160, 165, 720 },
        { RenderBackend::Vulkan, "topLeftScreen", 20, 10, 360 },
        { RenderBackend::Vulkan, "topRightScreen", 620, 10, 360 },
        { RenderBackend::Vulkan, "bottomLeftScreen", 20, 600, 360 },
        { RenderBackend::Vulkan, "bottomRightScreen", 620, 600, 360 },
        { RenderBackend::Vulkan, "centerScreen", 340, 315, 360 },
        { RenderBackend::OpenGL, "bottomRightViewport", 200, 270, 720 },
        { RenderBackend::OpenGL, "bottomRightScreen", 660, 620, 360 },
    };
    for (const Case& test : cases) {
        SetRenderBackendForTests(test.backend);
        overlay.relativeTo = test.anchor;
        overlay.x = 20;
        overlay.y = 10;

        auto expectRectAt = [&](int left, int top, const std::string& when) {
            g_config.windowOverlays = { overlay };
            PublishConfigSnapshot();
            const std::string label =
                std::string(" (") + GetRenderBackendName(test.backend) + ", " + test.anchor + ", " + when + ")";
            const int right = left + test.width, bottom = top + 90;
            auto hit = [&](int x, int y) { return GetWindowOverlayAtPoint(x, y, kScreenW, kScreenH) == overlay.name; };
            Expect(hit(left, top) && hit(right - 1, bottom - 1), "The overlay should be clickable where it is drawn" + label + ".");
            Expect(!hit(left - 1, top) && !hit(left, top - 1) && !hit(right, bottom - 1) && !hit(right - 1, bottom),
                   "The overlay should not be clickable beside where it is drawn" + label + ".");
            int x = 0, y = 0;
            Expect(TranslateToWindowOverlayCoords(overlay.name, left + test.width / 2, top + 45, kScreenW, kScreenH, x, y) &&
                       x == 20 + 90 && y == 10 + 45,
                   "The middle of the overlay should map to the middle of the cropped window" + label + ".");
        };
        expectRectAt(test.left, test.top, "placed");
        MoveOverlayByScreenDelta(overlay.relativeTo, -15, 7, overlay.x, overlay.y);
        expectRectAt(test.left - 15, test.top + 7, "dragged");
    }
}

void RunVulkanImageBrowserAnchorsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ScopeExit cleanup([] { SetRenderBackendForTests(RenderBackend::Unknown); });

    // 180 x 90 after cropping. A 400 x 300 game stretched to 800 x 300 doubles the width, except for OpenGL images, which keep
    // their shape.
    ImageConfig image;
    BrowserOverlayConfig browser;
    image.crop_left = browser.crop_left = 20;
    image.crop_top = browser.crop_top = 10;
    image.relativeSizing = true;
    image.scale = browser.scale = 1.0f;

    ModeConfig mode;
    mode.relativeStretching = true;
    GameViewportGeometry geo;
    geo.gameW = 400;
    geo.gameH = 300;
    geo.finalX = 100;
    geo.finalY = 50;
    geo.finalW = 800;
    geo.finalH = 300;

    struct Case {
        RenderBackend backend;
        const char* anchor;
        int imageLeft, imageWidth, browserLeft, browserWidth, top;
    };
    const Case cases[] = {
        { RenderBackend::Vulkan, "topLeftViewport", 120, 360, 120, 360, 60 },
        { RenderBackend::Vulkan, "topRightViewport", 520, 360, 520, 360, 60 },
        { RenderBackend::Vulkan, "bottomLeftViewport", 120, 360, 120, 360, 250 },
        { RenderBackend::Vulkan, "bottomRightViewport", 520, 360, 520, 360, 250 },
        { RenderBackend::Vulkan, "centerViewport", 340, 360, 340, 360, 165 },
        { RenderBackend::Vulkan, "topLeftScreen", 20, 180, 20, 180, 10 },
        { RenderBackend::Vulkan, "topRightScreen", 800, 180, 800, 180, 10 },
        { RenderBackend::Vulkan, "bottomLeftScreen", 20, 180, 20, 180, 600 },
        { RenderBackend::Vulkan, "bottomRightScreen", 800, 180, 800, 180, 600 },
        { RenderBackend::Vulkan, "centerScreen", 430, 180, 430, 180, 315 },
        { RenderBackend::OpenGL, "topLeftViewport", 120, 180, 120, 360, 60 },
        { RenderBackend::OpenGL, "bottomRightViewport", 740, 180, 560, 360, 270 },
        { RenderBackend::OpenGL, "bottomRightScreen", 840, 180, 840, 180, 620 },
    };
    for (const Case& test : cases) {
        SetRenderBackendForTests(test.backend);
        image.relativeTo = browser.relativeTo = test.anchor;
        image.x = browser.x = 20;
        image.y = browser.y = 10;

        auto expectRects = [&](int dx, int dy, const std::string& when) {
            auto check = [&](const ScreenRect& rect, int left, int width, const char* what) {
                const ScreenRect expected{ left + dx, test.top + dy, left + dx + width, test.top + dy + 90 };
                Expect(rect.left == expected.left && rect.top == expected.top && rect.right == expected.right && rect.bottom == expected.bottom,
                       std::string(what) + " should be hit where it is drawn (" +
                                                        GetRenderBackendName(test.backend) + ", " + test.anchor + ", " + when + "), got " +
                                                        std::to_string(rect.left) + "," + std::to_string(rect.top) + " to " +
                                                        std::to_string(rect.right) + "," + std::to_string(rect.bottom) + ".");
            };
            check(GetImageScreenRect(image, mode, geo, 200, 100, 1000, 700), test.imageLeft, test.imageWidth, "An image");
            check(GetBrowserOverlayScreenRect(browser, mode, geo, 200, 100, 1000, 700), test.browserLeft, test.browserWidth,
                  "A browser overlay");
        };
        expectRects(0, 0, "placed");
        MoveOverlayByScreenDelta(image.relativeTo, -15, 7, image.x, image.y);
        MoveOverlayByScreenDelta(browser.relativeTo, -15, 7, browser.x, browser.y);
        expectRects(-15, 7, "dragged");
    }
}

// A Vulkan driver with one device that lacks VK_EXT_external_memory_host.
namespace fake_vulkan {
uintptr_t lastHandle = 0x1000;

template <typename Handle>
VkResult VKAPI_CALL Create(Handle* handle) {
    *handle = (Handle)(lastHandle += 0x10);
    return VK_SUCCESS;
}
VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* instance) { return Create(instance); }
void VKAPI_CALL DestroyInstance(VkInstance, const VkAllocationCallbacks*) {}
VkResult VKAPI_CALL CreateSurface(VkInstance, const VkWin32SurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR* surface) {
    return Create(surface);
}
void VKAPI_CALL DestroySurface(VkInstance, VkSurfaceKHR, const VkAllocationCallbacks*) {}
// What the driver offers and what the last created device asked for.
bool offersDynamicRendering = false;
bool refusesDynamicRendering = false;
uint32_t apiVersion = VK_API_VERSION_1_3;
int createDeviceCalls = 0;
int dynamicRenderingExtensions = 0;
int dynamicRenderingStructures = 0;
bool dynamicRenderingEnabled = false;
uint32_t enabledExtensions = 0;

VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info, const VkAllocationCallbacks*, VkDevice* device) {
    ++createDeviceCalls;
    dynamicRenderingExtensions = 0;
    dynamicRenderingStructures = 0;
    dynamicRenderingEnabled = false;
    enabledExtensions = info->enabledExtensionCount;
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        if (std::string_view(info->ppEnabledExtensionNames[i]) == VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) ++dynamicRenderingExtensions;
    }
    for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext) {
        if (next->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES) continue;
        ++dynamicRenderingStructures;
        dynamicRenderingEnabled = reinterpret_cast<const VkPhysicalDeviceDynamicRenderingFeatures*>(next)->dynamicRendering == VK_TRUE;
    }
    if (refusesDynamicRendering && dynamicRenderingExtensions > 0) return VK_ERROR_FEATURE_NOT_PRESENT;
    return Create(device);
}
VkResult VKAPI_CALL EnumerateDeviceExtensions(VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties* properties) {
    if (properties && *count > 0) strcpy_s(properties->extensionName, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    *count = 1;
    return VK_SUCCESS;
}
void VKAPI_CALL GetDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* properties) { properties->apiVersion = apiVersion; }
void VKAPI_CALL GetDeviceFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2* features) {
    static_cast<VkPhysicalDeviceDynamicRenderingFeatures*>(features->pNext)->dynamicRendering = VK_TRUE;
}
void VKAPI_CALL DestroyDevice(VkDevice, const VkAllocationCallbacks*) {}
void VKAPI_CALL GetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue* queue) { Create(queue); }
VkResult VKAPI_CALL CreateSwapchain(VkDevice, const VkSwapchainCreateInfoKHR*, const VkAllocationCallbacks*, VkSwapchainKHR* swapchain) {
    return Create(swapchain);
}
VkResult VKAPI_CALL QueuePresent(VkQueue, const VkPresentInfoKHR*) {
    Sleep(20);
    return VK_SUCCESS;
}
VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* image) { return Create(image); }
void VKAPI_CALL DestroyImage(VkDevice, VkImage, const VkAllocationCallbacks*) {}
VkResult VKAPI_CALL CreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* pool) {
    return Create(pool);
}
VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* buffers) {
    for (uint32_t i = 0; i < info->commandBufferCount; ++i) Create(&buffers[i]);
    return VK_SUCCESS;
}
VkResult VKAPI_CALL QueueSubmit2(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) { return VK_SUCCESS; }
std::vector<VkImage> blitDestinations;
void VKAPI_CALL CmdBlitImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage destination, VkImageLayout, uint32_t, const VkImageBlit*, VkFilter) {
    blitDestinations.push_back(destination);
}
void VKAPI_CALL MissingExtensionFunction() {}

PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char* name) {
    const std::string_view function = name;
    if (function == "vkDestroyDevice") return reinterpret_cast<PFN_vkVoidFunction>(&DestroyDevice);
    if (function == "vkGetDeviceQueue") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceQueue);
    if (function == "vkCreateSwapchainKHR") return reinterpret_cast<PFN_vkVoidFunction>(&CreateSwapchain);
    if (function == "vkQueuePresentKHR") return reinterpret_cast<PFN_vkVoidFunction>(&QueuePresent);
    if (function == "vkCreateImage") return reinterpret_cast<PFN_vkVoidFunction>(&CreateImage);
    if (function == "vkDestroyImage") return reinterpret_cast<PFN_vkVoidFunction>(&DestroyImage);
    if (function == "vkCreateCommandPool") return reinterpret_cast<PFN_vkVoidFunction>(&CreateCommandPool);
    if (function == "vkAllocateCommandBuffers") return reinterpret_cast<PFN_vkVoidFunction>(&AllocateCommandBuffers);
    if (function == "vkQueueSubmit2KHR") return reinterpret_cast<PFN_vkVoidFunction>(&QueueSubmit2);
    if (function == "vkCmdBlitImage") return reinterpret_cast<PFN_vkVoidFunction>(&CmdBlitImage);
    return nullptr;
}

PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name) {
    const std::string_view function = name;
    if (function == "vkCreateInstance") return reinterpret_cast<PFN_vkVoidFunction>(&CreateInstance);
    if (!instance) return nullptr;
    if (function == "vkDestroyInstance") return reinterpret_cast<PFN_vkVoidFunction>(&DestroyInstance);
    if (function == "vkCreateWin32SurfaceKHR") return reinterpret_cast<PFN_vkVoidFunction>(&CreateSurface);
    if (function == "vkDestroySurfaceKHR") return reinterpret_cast<PFN_vkVoidFunction>(&DestroySurface);
    if (function == "vkCreateDevice") return reinterpret_cast<PFN_vkVoidFunction>(&CreateDevice);
    if (function == "vkGetDeviceProcAddr") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProcAddr);
    if (offersDynamicRendering) {
        if (function == "vkEnumerateDeviceExtensionProperties") return reinterpret_cast<PFN_vkVoidFunction>(&EnumerateDeviceExtensions);
        if (function == "vkGetPhysicalDeviceProperties") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceProperties);
        if (function == "vkGetPhysicalDeviceFeatures2") return reinterpret_cast<PFN_vkVoidFunction>(&GetDeviceFeatures2);
    }
    // The Vulkan loader also returns a function here for extensions that the device does not have.
    if (function == "vkGetMemoryHostPointerPropertiesEXT") return reinterpret_cast<PFN_vkVoidFunction>(&MissingExtensionFunction);
    return nullptr;
}
} // namespace fake_vulkan

void RunVulkanFakeDriverTrackingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    HMODULE loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader) { std::cout << "SKIP (no Vulkan loader)" << std::endl; return; }
    ScopeExit freeLoader([&]() { FreeLibrary(loader); });

    const auto getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(VulkanHooks::InterceptLoaderGetProcAddress(
        loader, "vkGetInstanceProcAddr", reinterpret_cast<FARPROC>(&fake_vulkan::GetInstanceProcAddr)));
    const auto load = [&]<typename Function>(VkInstance instance, const char* name, Function& function) {
        function = reinterpret_cast<Function>(getInstanceProcAddr(instance, name));
        Expect(function != nullptr, std::string("Expected a hooked function for ") + name + ".");
    };

    PFN_vkCreateInstance createInstance;
    PFN_vkDestroyInstance destroyInstance;
    PFN_vkCreateDevice createDevice;
    PFN_vkGetDeviceProcAddr getDeviceProcAddr;
    PFN_vkCreateWin32SurfaceKHR createSurface;
    PFN_vkDestroySurfaceKHR destroySurface;
    load(VK_NULL_HANDLE, "vkCreateInstance", createInstance);
    VkInstance gameInstance = VK_NULL_HANDLE, otherInstance = VK_NULL_HANDLE;
    createInstance(nullptr, nullptr, &gameInstance);
    load(gameInstance, "vkDestroyInstance", destroyInstance);
    load(gameInstance, "vkCreateDevice", createDevice);
    load(gameInstance, "vkGetDeviceProcAddr", getDeviceProcAddr);
    load(gameInstance, "vkCreateWin32SurfaceKHR", createSurface);
    load(gameInstance, "vkDestroySurfaceKHR", destroySurface);

    createInstance(nullptr, nullptr, &otherInstance);
    destroyInstance(otherInstance, nullptr);
    Expect(VulkanHooks::GetSnapshot()->instance == gameInstance, "The game's instance should be used again after another one is destroyed.");

    VkDeviceCreateInfo deviceInfo{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    VkDevice device = VK_NULL_HANDLE;
    createDevice(reinterpret_cast<VkPhysicalDevice>(0x10), &deviceInfo, nullptr, &device);
    Expect(VulkanHooks::LoadRealFunction("vkGetMemoryHostPointerPropertiesEXT", device) != nullptr,
           "The fake loader should return a function for a missing extension.");
    Expect(VulkanHooks::LoadDeviceExtensionFunction("vkGetMemoryHostPointerPropertiesEXT", device) == nullptr,
           "A function of an extension that the device lacks should not be used.");

    // Minecraft 26.4 leaves dynamic rendering off, and the overlay needs it.
    {
        using namespace fake_vulkan;
        const auto create = [&](const char* expectation, bool succeeds = true) {
            createDeviceCalls = 0;
            VkDevice created = VK_NULL_HANDLE;
            const VkResult result = createDevice(reinterpret_cast<VkPhysicalDevice>(0x10), &deviceInfo, nullptr, &created);
            Expect((result == VK_SUCCESS && created != VK_NULL_HANDLE) == succeeds, expectation);
        };
        const char* const gameExtensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME };
        deviceInfo.enabledExtensionCount = 1;
        deviceInfo.ppEnabledExtensionNames = gameExtensions;

        create("A driver without dynamic rendering should still create the device.");
        Expect(dynamicRenderingExtensions == 0 && enabledExtensions == 1, "An extension that the driver lacks should not be requested.");

        offersDynamicRendering = true;
        ScopeExit restoreDriver([&]() { offersDynamicRendering = refusesDynamicRendering = false; apiVersion = VK_API_VERSION_1_3; });
        create("Dynamic rendering should not stop the device from being created.");
        Expect(dynamicRenderingExtensions == 1 && dynamicRenderingEnabled && enabledExtensions == 2,
               "Dynamic rendering should be enabled when the game leaves it off, next to the game's own extensions.");

        // Minecraft up to 26.3 enables it itself.
        VkPhysicalDeviceDynamicRenderingFeatures gameFeatures{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES };
        gameFeatures.dynamicRendering = VK_TRUE;
        deviceInfo.pNext = &gameFeatures;
        deviceInfo.enabledExtensionCount = 2;
        create("A game that enables dynamic rendering itself should get its device.");
        Expect(dynamicRenderingExtensions == 1 && dynamicRenderingStructures == 1, "Dynamic rendering should not be requested twice.");
        deviceInfo.pNext = nullptr;
        deviceInfo.enabledExtensionCount = 1;

        apiVersion = VK_API_VERSION_1_1;
        create("A Vulkan 1.1 driver should still create the device.");
        Expect(dynamicRenderingExtensions == 0, "Dynamic rendering should stay off where the extensions it depends on may be missing.");
        apiVersion = VK_API_VERSION_1_3;

        refusesDynamicRendering = true;
        create("The game should get its device when the driver refuses what Toolscreen adds.");
        Expect(createDeviceCalls == 2 && dynamicRenderingExtensions == 0 && enabledExtensions == 1,
               "The second attempt should be the game's own request.");
        deviceInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    }

    // Presenting to the game window should update the times in the performance overlay.
    DummyWindow window(kWindowWidth, kWindowHeight);
    VkWin32SurfaceCreateInfoKHR surfaceInfo{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
    surfaceInfo.hwnd = window.hwnd();
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    createSurface(gameInstance, &surfaceInfo, nullptr, &surface);
    {
        VkSurfaceKHR foreignSurface = VK_NULL_HANDLE;
        surfaceInfo.hwnd = GetDesktopWindow();
        Expect(createSurface(gameInstance, &surfaceInfo, nullptr, &foreignSurface) == VK_SUCCESS, "A surface of another window should be created.");
        const auto surfaces = VulkanHooks::GetSnapshot()->surfaces;
        Expect(surfaces.contains(surface) && surfaces.at(surface).window == window.hwnd() && surfaces.at(surface).instance == gameInstance,
               "The game's surface should be tracked with its window.");
        Expect(foreignSurface != surface && !surfaces.contains(foreignSurface), "A window of another program should not be tracked.");
    }
    VkSwapchainCreateInfoKHR swapchainInfo{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    swapchainInfo.surface = surface;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    reinterpret_cast<PFN_vkCreateSwapchainKHR>(getDeviceProcAddr(device, "vkCreateSwapchainKHR"))(device, &swapchainInfo, nullptr, &swapchain);
    VkQueue queue = VK_NULL_HANDLE;
    reinterpret_cast<PFN_vkGetDeviceQueue>(getDeviceProcAddr(device, "vkGetDeviceQueue"))(device, 0, 0, &queue);

    const uint32_t imageIndex = 0;
    VkPresentInfoKHR presentInfo{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &swapchain;
    presentInfo.pImageIndices = &imageIndex;
    g_lastFrameTimeMs.store(-1.0);
    g_originalFrameTimeMs.store(-1.0);
    const bool previousHooksReady = g_gameWindowHooksReady.exchange(true);
    reinterpret_cast<PFN_vkQueuePresentKHR>(getDeviceProcAddr(device, "vkQueuePresentKHR"))(queue, &presentInfo);
    g_gameWindowHooksReady.store(previousHooksReady);
    Expect(g_originalFrameTimeMs.load() >= 15.0, "The time the driver needs to present should be measured.");
    Expect(g_lastFrameTimeMs.load() >= 0.0 && g_lastFrameTimeMs.load() < 15.0, "Toolscreen's own time should be measured without the present.");

    // Minecraft 26.4 with "prefer DXGI present": no Vulkan swapchain, the final blit goes into a Direct3D 12 image.
    {
        const auto deviceFunction = [&]<typename Function>(const char* name, Function& function) {
            function = reinterpret_cast<Function>(getDeviceProcAddr(device, name));
            Expect(function != nullptr, std::string("Expected a hooked function for ") + name + ".");
        };
        PFN_vkCreateImage createImage;
        PFN_vkDestroyImage destroyImage;
        PFN_vkCreateCommandPool createCommandPool;
        PFN_vkAllocateCommandBuffers allocateCommandBuffers;
        PFN_vkQueueSubmit2KHR queueSubmit2;
        PFN_vkCmdBlitImage cmdBlitImage;
        deviceFunction("vkCreateImage", createImage);
        deviceFunction("vkDestroyImage", destroyImage);
        deviceFunction("vkCreateCommandPool", createCommandPool);
        deviceFunction("vkAllocateCommandBuffers", allocateCommandBuffers);
        deviceFunction("vkQueueSubmit2KHR", queueSubmit2);
        deviceFunction("vkCmdBlitImage", cmdBlitImage);

        VkExternalMemoryImageCreateInfo external{ VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
        external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        imageInfo.pNext = &external;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        imageInfo.extent = { 640, 360, 1 };
        imageInfo.mipLevels = imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        Expect(VulkanHooks::IsDxgiPresentImage(imageInfo), "Minecraft's Direct3D 12 image should be recognised.");
        VkImage presented = VK_NULL_HANDLE;
        createImage(device, &imageInfo, nullptr, &presented);
        const auto tracked = VulkanHooks::GetSnapshot()->indirectPresentImages;
        Expect(tracked.size() == 1 && tracked.contains(presented), "The image should be tracked as what the game presents.");
        const auto& target = tracked.at(presented);
        Expect(target.presentedIndirectly && target.device == device && target.extent.width == 640 && target.extent.height == 360 &&
                   target.format == VK_FORMAT_R8G8B8A8_UNORM,
               "The tracked image should have the size and format of the game's image.");

        // OBS exports its capture through a Direct3D 11 texture, and mods share textures that shaders read.
        external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
        Expect(!VulkanHooks::IsDxgiPresentImage(imageInfo), "A Direct3D 11 image is not what the game presents.");
        external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        imageInfo.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        Expect(!VulkanHooks::IsDxgiPresentImage(imageInfo), "An image that shaders read is not what the game presents.");
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imageInfo.pNext = nullptr;
        Expect(!VulkanHooks::IsDxgiPresentImage(imageInfo), "An ordinary image is not what the game presents.");
        VkImage ordinary = VK_NULL_HANDLE;
        createImage(device, &imageInfo, nullptr, &ordinary);
        Expect(VulkanHooks::GetSnapshot()->indirectPresentImages.size() == 1, "An ordinary image should not be tracked as presented.");

        VkCommandPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        VkCommandPool pool = VK_NULL_HANDLE;
        createCommandPool(device, &poolInfo, nullptr, &pool);
        VkCommandBufferAllocateInfo bufferInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        bufferInfo.commandPool = pool;
        bufferInfo.commandBufferCount = 2;
        VkCommandBuffer buffers[2]{};
        allocateCommandBuffers(device, &bufferInfo, buffers);
        VkImageBlit region{};
        region.srcSubresource = region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.srcOffsets[1] = { 640, 360, 1 };
        region.dstOffsets[0] = { 0, 360, 0 };
        region.dstOffsets[1] = { 640, 0, 1 };
        const auto submit = [&](VkCommandBuffer buffer) {
            VkCommandBufferSubmitInfo submitted{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
            submitted.commandBuffer = buffer;
            VkSubmitInfo2 submitInfo{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
            submitInfo.commandBufferInfoCount = 1;
            submitInfo.pCommandBufferInfos = &submitted;
            g_lastFrameTimeMs.store(-1.0);
            queueSubmit2(queue, 1, &submitInfo, VK_NULL_HANDLE);
            return g_lastFrameTimeMs.load() >= 0.0;
        };
        g_gameWindowHooksReady.store(true);
        ScopeExit restoreHooksReady([&]() { g_gameWindowHooksReady.store(previousHooksReady); });
        fake_vulkan::blitDestinations.clear();
        cmdBlitImage(buffers[0], ordinary, VK_IMAGE_LAYOUT_GENERAL, ordinary, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
        Expect(!submit(buffers[0]), "A blit into another image should not count as a frame.");
        // The fake driver cannot draw overlays, so the game's own blit has to reach the presented image.
        cmdBlitImage(buffers[0], ordinary, VK_IMAGE_LAYOUT_GENERAL, presented, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
        Expect(fake_vulkan::blitDestinations == std::vector<VkImage>{ ordinary, presented },
               "The game's frame should reach the presented image once when no overlay can be drawn.");
        Expect(!submit(buffers[1]), "Submitting other work should not count as a frame.");
        Expect(submit(buffers[0]), "Submitting the final blit should count as a frame, as a Vulkan present does.");
        Expect(!submit(buffers[0]), "A frame should count once.");

        // A mod that opens its own window must not take over from the one Toolscreen renders in.
        {
            DummyWindow modWindow(kWindowWidth, kWindowHeight);
            const HWND previousSubclassed = g_subclassedHwnd.exchange(window.hwnd());
            const HWND previousGame = g_minecraftHwnd.exchange(modWindow.hwnd());
            ScopeExit restoreWindows([&]() {
                g_subclassedHwnd.store(previousSubclassed);
                g_minecraftHwnd.store(previousGame);
            });
            Expect(VulkanHooks::FindDxgiPresentWindow() == window.hwnd(), "The window that Toolscreen renders in should be kept.");
            g_subclassedHwnd.store(NULL);
            Expect(VulkanHooks::FindDxgiPresentWindow() == modWindow.hwnd(), "The tracked window should be used before the first frame.");
        }

        destroyImage(device, presented, nullptr);
        Expect(VulkanHooks::GetSnapshot()->indirectPresentImages.empty(), "The image should not be tracked after the game destroys it.");
        imageInfo.pNext = &external;
        createImage(device, &imageInfo, nullptr, &presented);
    }

    reinterpret_cast<PFN_vkDestroyDevice>(getDeviceProcAddr(device, "vkDestroyDevice"))(device, nullptr);
    Expect(VulkanHooks::GetSnapshot()->indirectPresentImages.empty(), "No presented image should be left after its device is destroyed.");
    destroySurface(gameInstance, surface, nullptr);
    destroyInstance(gameInstance, nullptr);
    Expect(VulkanHooks::GetSnapshot()->instance == VK_NULL_HANDLE, "No instance should be left.");
}

// The functions that the Vulkan layer looks up in Toolscreen.dll, and when a second picture is drawn for OBS.
void RunVulkanObsCaptureExportsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    using platform::vulkan_capture::WantsComposition;
    if (GetModuleHandleW(L"graphics-hook64.dll")) { std::cout << "SKIP (OBS records this program)" << std::endl; return; }
    const auto device = reinterpret_cast<VkDevice>(0x20);
    const auto image = reinterpret_cast<VkImage>(0x30);
    ScopeExit reset([] { platform::vulkan_capture::OnRendererShutdown(); });

    const auto countsBefore = VulkanRenderer::GetCompositionReadCounts();
    ToolscreenVulkanObsComposition composition;
    composition.serial = 5;
    composition.slot = 1;
    Expect(!ToolscreenVulkanGetObsComposition(device, image, VK_FORMAT_R8G8B8A8_UNORM, { 640, 360 }, nullptr), "A missing result should be refused.");
    Expect(!ToolscreenVulkanGetObsComposition(device, image, VK_FORMAT_R8G8B8A8_UNORM, { 640, 360 }, &composition),
           "Nothing should be handed out before a frame was drawn.");
    Expect(composition.serial == 0 && composition.slot == UINT32_MAX && composition.image == VK_NULL_HANDLE, "The result should be emptied.");
    ToolscreenVulkanObsRedirectSubmitted(0, 7, VK_NULL_HANDLE);
    ToolscreenVulkanObsRedirectRetired(0, 7, VK_NULL_HANDLE, VK_SUCCESS);
    ToolscreenVulkanObsRedirectAbandoned(UINT32_MAX, 7, nullptr);
    const auto counts = VulkanRenderer::GetCompositionReadCounts();
    Expect(counts.fallback == countsBefore.fallback + 1 && counts.submitted == countsBefore.submitted && counts.retired == countsBefore.retired,
           "Only the refused picture should be counted.");

    const auto setAvailable = [&](bool available) {
        ToolscreenVulkanObsCaptureAvailability(device, available, image, VK_FORMAT_R8G8B8A8_UNORM, { 640, 360 });
    };
    setAvailable(true);
    Expect(!WantsComposition(), "No second picture should be drawn without OBS.");

    // Any library will do, only the names count.
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::filesystem::path source = std::filesystem::path(self).parent_path() / L"fake_vulkan" / L"vulkan-1.dll";
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / (L"toolscreen_obs_capture_" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    HMODULE modules[2]{};
    ScopeExit cleanup([&] {
        for (HMODULE module : modules) {
            if (module) FreeLibrary(module);
        }
        std::error_code error;
        std::filesystem::remove_all(folder, error);
    });
    const wchar_t* const names[] = { L"graphics-hook64.dll", L"Toolscreen.dll" };
    for (int i = 0; i < 2; ++i) {
        std::filesystem::copy_file(source, folder / names[i], std::filesystem::copy_options::overwrite_existing);
        modules[i] = LoadLibraryW((folder / names[i]).c_str());
        Expect(modules[i] != nullptr, "Failed to load a stand-in library.");
    }
    Expect(WantsComposition(), "A second picture should be drawn once OBS is ready to copy it.");
    Expect(platform::vulkan::GetRendererDeviceProcAddr(device) == nullptr && !platform::vulkan::DefersRendererTeardown(device),
           "A library without the layer should not take over a device.");
    setAvailable(false);
    Expect(!WantsComposition(), "No second picture should be drawn after OBS stopped.");
    setAvailable(true);
    platform::vulkan_capture::OnRendererShutdown();
    Expect(!WantsComposition(), "No second picture should be drawn before OBS is ready for the next renderer.");
}

HMODULE LoadFakeVulkanLoader() {
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    HMODULE loader = LoadLibraryW((std::filesystem::path(self).parent_path() / L"fake_vulkan" / L"vulkan-1.dll").c_str());
    Expect(loader != nullptr, "Failed to load the stand-in Vulkan loader.");
    return loader;
}

void RunVulkanMissedByToolscreenWarningTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ScopeExit cleanup([] { SetRenderBackendForTests(RenderBackend::Unknown); });
    SetRenderBackendForTests(RenderBackend::Unknown);
    const auto start = std::chrono::steady_clock::now();
    const auto check = [&](bool vulkanWindow, int second) {
        return VulkanHooks::WarnIfGameVulkanWasMissed(vulkanWindow, start + std::chrono::seconds(second));
    };

    if (GetModuleHandleW(L"vulkan-1.dll")) { std::cout << "SKIP (the Vulkan loader is already loaded)" << std::endl; return; }
    Expect(!check(true, 0) && !check(true, 100), "A game that did not load Vulkan should not be reported.");
    HMODULE loader = LoadFakeVulkanLoader();
    ScopeExit freeLoader([&]() { FreeLibrary(loader); });
    Expect(!check(false, 200) && !check(false, 300), "An OpenGL window should not be reported although Vulkan is loaded.");
    SetRenderBackendForTests(RenderBackend::OpenGL);
    Expect(!check(true, 400) && !check(true, 500), "Nothing should be reported once the game has drawn OpenGL frames.");
    SetRenderBackendForTests(RenderBackend::Unknown);
    Expect(!check(true, 600) && !check(true, 605), "A Vulkan window should get some seconds before it is reported.");
    Expect(!check(false, 606) && !check(true, 612), "A window that went away should start the wait again.");
    Expect(check(true, 625), "A Vulkan window without a tracked instance should be reported.");
    Expect(!check(true, 700), "The report should come once.");
}

// Answers lookups in the Vulkan loader with other functions, as another Toolscreen copy in the same game does.
decltype(&GetProcAddress) g_getProcAddressBelowOtherCopy = nullptr;
FARPROC WINAPI GetProcAddressOfOtherCopy(HMODULE module, LPCSTR name) {
    const FARPROC real = g_getProcAddressBelowOtherCopy(module, name);
    const bool vulkan = reinterpret_cast<uintptr_t>(name) > 0xFFFFu && std::string_view(name).starts_with("vk");
    return vulkan ? reinterpret_cast<FARPROC>(+[](VkInstance, const char*) -> PFN_vkVoidFunction { return nullptr; }) : real;
}

// LWJGL has read the addresses of the loader's functions before Toolscreen is loaded.
void RunVulkanLoaderBeforeToolscreenTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    if (GetModuleHandleW(L"vulkan-1.dll")) { std::cout << "SKIP (the Vulkan loader is already loaded)" << std::endl; return; }
    Expect(!VulkanHooks::HookLoadedVulkanLoader(), "Nothing should be hooked before the Vulkan loader is there.");
    HMODULE loader = LoadFakeVulkanLoader();
    const auto isLoaderFunction = [&](auto function) {
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(function), &module);
        return module == loader;
    };
    const auto calls = reinterpret_cast<int (*)()>(GetProcAddress(loader, "FakeVulkanCalls"));
    const auto getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
    const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(getInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
    VkInstance earlyInstance = VK_NULL_HANDLE, instance = VK_NULL_HANDLE;
    createInstance(nullptr, nullptr, &earlyInstance);

    const MH_STATUS initialized = MH_Initialize();
    Expect(initialized == MH_OK || initialized == MH_ERROR_ALREADY_INITIALIZED, "MinHook should be ready.");
    void* const lookup = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcAddress"));
    Expect(MH_CreateHook(lookup, reinterpret_cast<void*>(&GetProcAddressOfOtherCopy), reinterpret_cast<void**>(&g_getProcAddressBelowOtherCopy)) == MH_OK &&
               MH_EnableHook(lookup) == MH_OK, "Failed to stand in for another Toolscreen copy.");
    const bool hooked = VulkanHooks::HookLoadedVulkanLoader();
    MH_RemoveHook(lookup);
    Expect(hooked, "A loaded Vulkan loader should be hooked.");

    // Minecraft 26.x compares the address that SDL got with the one that LWJGL gets.
    const FARPROC plain = reinterpret_cast<FARPROC>(getInstanceProcAddr);
    Expect(VulkanHooks::InterceptLoaderGetProcAddress(loader, "vkGetInstanceProcAddr", plain) == plain,
           "Lookups before and after Toolscreen should give the same address.");
    Expect(isLoaderFunction(getInstanceProcAddr(earlyInstance, "vkCreateDevice")) && isLoaderFunction(getInstanceProcAddr(earlyInstance, "vkCreateImage")),
           "An instance from before Toolscreen should keep the loader's functions.");
    Expect(VulkanHooks::GetSnapshot()->instance == VK_NULL_HANDLE, "The early instance should not be tracked.");

    const int callsBefore = calls();
    Expect(createInstance(nullptr, nullptr, &instance) == VK_SUCCESS && calls() == callsBefore + 1, "The loader should create the instance once.");
    Expect(VulkanHooks::GetSnapshot()->instance == instance, "An instance created through an old address should be tracked.");
    const auto createDevice = reinterpret_cast<PFN_vkCreateDevice>(getInstanceProcAddr(instance, "vkCreateDevice"));
    const auto getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(getInstanceProcAddr(instance, "vkGetDeviceProcAddr"));
    VkDeviceCreateInfo deviceInfo{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    VkDevice device = VK_NULL_HANDLE;
    createDevice(reinterpret_cast<VkPhysicalDevice>(0x10), &deviceInfo, nullptr, &device);
    Expect(VulkanHooks::GetSnapshot()->devices.contains(device), "The device should be tracked.");

    // A device from before Toolscreen must keep working.
    const auto earlyDevice = reinterpret_cast<VkDevice>(0x20);
    const auto earlyQueue = reinterpret_cast<VkQueue>(0x30);
    Expect(!isLoaderFunction(getDeviceProcAddr(device, "vkCreateImage")), "A tracked device should get Toolscreen's functions.");
    Expect(isLoaderFunction(getDeviceProcAddr(earlyDevice, "vkCreateImage")), "An untracked device should get the loader's functions.");
    const auto expectPassThrough = [&]<typename Function, typename... Args>(Function, const char* name, Args... args) {
        const auto function = reinterpret_cast<Function>(getInstanceProcAddr(instance, name));
        Expect(!isLoaderFunction(function), std::string(name) + " should be hooked.");
        const int before = calls();
        if constexpr (std::is_void_v<decltype(function(args...))>) {
            function(args...);
        } else {
            Expect(function(args...) == VK_SUCCESS, std::string(name) + " should succeed for an untracked device.");
        }
        Expect(calls() == before + 1, std::string(name) + " should reach the loader for an untracked device.");
    };
    const VkAllocationCallbacks* allocator = nullptr;
    VkSwapchainCreateInfoKHR swapchainInfo{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    VkImage image = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t count = 0;
#define EXPECT_PASS_THROUGH(name, ...) expectPassThrough(PFN_##name{}, #name, __VA_ARGS__)
    EXPECT_PASS_THROUGH(vkGetDeviceQueue, earlyDevice, 0u, 0u, &queue);
    EXPECT_PASS_THROUGH(vkGetDeviceQueue2, earlyDevice, static_cast<const VkDeviceQueueInfo2*>(nullptr), &queue);
    EXPECT_PASS_THROUGH(vkCreateSwapchainKHR, earlyDevice, &swapchainInfo, allocator, static_cast<VkSwapchainKHR*>(nullptr));
    EXPECT_PASS_THROUGH(vkGetSwapchainImagesKHR, earlyDevice, VkSwapchainKHR{}, &count, &image);
    EXPECT_PASS_THROUGH(vkDestroySwapchainKHR, earlyDevice, VkSwapchainKHR{}, allocator);
    EXPECT_PASS_THROUGH(vkCreateImage, earlyDevice, &imageInfo, allocator, &image);
    EXPECT_PASS_THROUGH(vkDestroyImage, earlyDevice, VkImage{}, allocator);
    EXPECT_PASS_THROUGH(vkCreateImageView, earlyDevice, static_cast<const VkImageViewCreateInfo*>(nullptr), allocator, static_cast<VkImageView*>(nullptr));
    EXPECT_PASS_THROUGH(vkDestroyImageView, earlyDevice, VkImageView{}, allocator);
    EXPECT_PASS_THROUGH(vkCreateCommandPool, earlyDevice, static_cast<const VkCommandPoolCreateInfo*>(nullptr), allocator, static_cast<VkCommandPool*>(nullptr));
    EXPECT_PASS_THROUGH(vkDestroyCommandPool, earlyDevice, VkCommandPool{}, allocator);
    EXPECT_PASS_THROUGH(vkAllocateCommandBuffers, earlyDevice, static_cast<const VkCommandBufferAllocateInfo*>(nullptr), static_cast<VkCommandBuffer*>(nullptr));
    EXPECT_PASS_THROUGH(vkFreeCommandBuffers, earlyDevice, VkCommandPool{}, 0u, static_cast<const VkCommandBuffer*>(nullptr));
    EXPECT_PASS_THROUGH(vkQueueSubmit, earlyQueue, 1u, &submit, VkFence{});
    EXPECT_PASS_THROUGH(vkQueueSubmit2, earlyQueue, 0u, static_cast<const VkSubmitInfo2*>(nullptr), VkFence{});
    EXPECT_PASS_THROUGH(vkQueueSubmit2KHR, earlyQueue, 0u, static_cast<const VkSubmitInfo2*>(nullptr), VkFence{});
    EXPECT_PASS_THROUGH(vkQueuePresentKHR, earlyQueue, &present);
    EXPECT_PASS_THROUGH(vkCmdBlitImage, reinterpret_cast<VkCommandBuffer>(0x40), image, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_GENERAL, 0u,
                        static_cast<const VkImageBlit*>(nullptr), VK_FILTER_LINEAR);
    EXPECT_PASS_THROUGH(vkCreateFence, earlyDevice, static_cast<const VkFenceCreateInfo*>(nullptr), allocator, static_cast<VkFence*>(nullptr));
    EXPECT_PASS_THROUGH(vkDestroyFence, earlyDevice, VkFence{}, allocator);
    EXPECT_PASS_THROUGH(vkCreateSemaphore, earlyDevice, static_cast<const VkSemaphoreCreateInfo*>(nullptr), allocator, static_cast<VkSemaphore*>(nullptr));
    EXPECT_PASS_THROUGH(vkDestroySemaphore, earlyDevice, VkSemaphore{}, allocator);
    EXPECT_PASS_THROUGH(vkDestroyDevice, earlyDevice, allocator);
#undef EXPECT_PASS_THROUGH

    VulkanHooks::Shutdown();
    Expect(isLoaderFunction(getInstanceProcAddr(instance, "vkCreateDevice")), "The loader's functions should be restored when Toolscreen is unloaded.");
}

void RunVulkanGuiHotkeyMouseButtonsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    for (const DWORD button : { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON }) {
        Expect(VulkanRenderer::GuiHotkeyIsClickInGui(button), "A button that clicks in the settings should not close them.");
    }
    for (const DWORD key : { VK_XBUTTON1, VK_XBUTTON2, static_cast<int>('I') }) {
        Expect(!VulkanRenderer::GuiHotkeyIsClickInGui(key), "Side buttons and keys should close the settings.");
    }
}

void RunVulkanCameraReleasesImportsBeforeUnmapTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    static uint8_t* frameData = nullptr;
    static int calls = 0;
    static bool mappedDuringCall = false;
    static const auto isMapped = [] {
        MEMORY_BASIC_INFORMATION info{};
        return VirtualQuery(frameData, &info, sizeof(info)) != 0 && info.State == MEM_COMMIT && info.Type == MEM_MAPPED;
    };

    if (!StartVirtualCamera(640, 360)) {
        std::cout << "SKIP (virtual camera is not available: " << GetVirtualCameraError() << ")" << std::endl;
        return;
    }
    VirtualCameraGpuFrame frame;
    const bool acquired = AcquireVirtualCameraGpuFrame(1, frame);
    frameData = frame.data;
    SetVirtualCameraBeforeUnmapCallback([] {
        ++calls;
        mappedDuringCall = isMapped();
    });
    StopVirtualCamera();
    const int callsWhileInUse = calls;
    if (acquired) { AbandonVirtualCameraGpuFrame(frame); }
    SetVirtualCameraBeforeUnmapCallback(nullptr);

    Expect(acquired, "Expected a virtual camera frame for the GPU.");
    Expect(callsWhileInUse == 0, "The memory should not be released while the GPU still writes to it.");
    Expect(calls == 1 && mappedDuringCall && !isMapped(), "The renderer should release its imports right before the memory is unmapped.");
}

void RunVulkanGuiHotkeyPollIgnoresGapsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    using namespace std::chrono_literals;
    VulkanRenderer::GuiHotkeyPollState state;
    auto now = std::chrono::steady_clock::now();
    auto poll = [&](std::chrono::milliseconds sinceLastPoll, bool isForeground, bool chordDown, bool chordPressedSinceLastPoll,
                    bool handledByWindow = false) {
        now += sinceLastPoll;
        return VulkanRenderer::UpdateGuiHotkeyPoll(state, now, isForeground, chordDown, chordPressedSinceLastPoll, handledByWindow);
    };

    Expect(!poll(0ms, true, true, true), "The first poll should only record the key state.");
    Expect(!poll(16ms, true, false, false), "Releasing the chord should not count as a press.");
    Expect(poll(16ms, true, true, true), "A chord press should count.");
    Expect(!poll(16ms, true, true, true), "A held chord should count once.");
    Expect(!poll(16ms, true, false, false), "Releasing the chord should not count as a press.");
    Expect(poll(200ms, true, true, true), "A chord held at 5 FPS should count.");
    Expect(!poll(200ms, true, false, false), "Releasing the chord should not count as a press.");
    Expect(poll(200ms, true, false, true), "A chord tapped between two frames at 5 FPS should count.");

    Expect(!poll(16ms, true, true, true, true) && !poll(16ms, true, true, true),
           "A press the window procedure already handled should not count again.");
    Expect(!poll(16ms, true, false, false) && poll(16ms, true, true, true), "The press after a handled one should count.");
    Expect(!poll(16ms, true, false, false), "Releasing the chord should not count as a press.");

    // A minimized game presents no frames, so the last poll before the gap still saw it in front.
    Expect(!poll(3000ms, true, false, true), "Keys typed while no frames were presented should not count.");
    Expect(poll(16ms, true, true, true), "A chord press should count again after the gap.");
    Expect(!poll(3000ms, true, true, true), "A chord already held when frames resume should not count.");
    Expect(!poll(16ms, true, true, true), "A chord still held after frames resume should not count.");

    Expect(!poll(16ms, false, false, false) && !poll(16ms, false, true, true), "A press in the background should not count.");
    Expect(!poll(16ms, true, false, true), "A press in the background should not count once the game is in front again.");
}
