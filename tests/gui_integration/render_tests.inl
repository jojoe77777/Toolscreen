void RunModeMirrorRenderScreenAnchorsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_render_screen_anchors");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Screen Anchors Mode";

    MirrorConfig topLeftMirror = MakeMirrorRenderTestConfig("Top Left Mirror", 18, 12, "topLeftScreen", 30, 40, 4.0f);
    MirrorConfig topRightMirror = MakeMirrorRenderTestConfig("Top Right Mirror", 15, 15, "topRightScreen", 55, 35, 4.0f);
    MirrorConfig bottomLeftMirror = MakeMirrorRenderTestConfig("Bottom Left Mirror", 20, 10, "bottomLeftScreen", 70, 45, 4.0f);
    MirrorConfig bottomRightMirror = MakeMirrorRenderTestConfig("Bottom Right Mirror", 21, 14, "bottomRightScreen", 50, 60, 4.0f);

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::Mirror, topLeftMirror.name }, { ModeSourceType::Mirror, topRightMirror.name },
                     { ModeSourceType::Mirror, bottomLeftMirror.name }, { ModeSourceType::Mirror, bottomRightMirror.name } };

    g_config.defaultMode = kModeId;
    g_config.mirrors = { topLeftMirror, topRightMirror, bottomLeftMirror, bottomRightMirror };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    InitializeMirrorRenderTestResources();

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    ScopedTexture2D sourceTexture(surface.width, surface.height, MakeSolidRgbaPixels(surface.width, surface.height, 0, 255, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), sourceTexture.id());
        if (runMode == TestRunMode::Automated) {
            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays);

            Expect(activeMirrors.size() == 4, "Expected all direct mirror sources to resolve for the screen-anchor test.");
            Expect(activeMirrors[0].name == topLeftMirror.name, "Expected the first direct mirror source to remain ordered.");
            Expect(activeMirrors[1].name == topRightMirror.name, "Expected the second direct mirror source to remain ordered.");
            Expect(activeMirrors[2].name == bottomLeftMirror.name, "Expected the third direct mirror source to remain ordered.");
            Expect(activeMirrors[3].name == bottomRightMirror.name, "Expected the fourth direct mirror source to remain ordered.");

            const ExpectedMirrorRect expectedTopLeftRect = ComputeExpectedMirrorRect(activeMirrors[0], surface.width, surface.height,
                                                                                     0, 0, surface.width, surface.height);
            const ExpectedMirrorRect expectedTopRightRect = ComputeExpectedMirrorRect(activeMirrors[1], surface.width, surface.height,
                                                                                      0, 0, surface.width, surface.height);
            const ExpectedMirrorRect expectedBottomLeftRect = ComputeExpectedMirrorRect(activeMirrors[2], surface.width, surface.height,
                                                                                        0, 0, surface.width, surface.height);
            const ExpectedMirrorRect expectedBottomRightRect = ComputeExpectedMirrorRect(activeMirrors[3], surface.width,
                                                                                         surface.height, 0, 0, surface.width,
                                                                                         surface.height);
            const ExpectedMirrorRect topLeftRect = GetCachedMirrorRect(activeMirrors[0].name);
            const ExpectedMirrorRect topRightRect = GetCachedMirrorRect(activeMirrors[1].name);
            const ExpectedMirrorRect bottomLeftRect = GetCachedMirrorRect(activeMirrors[2].name);
            const ExpectedMirrorRect bottomRightRect = GetCachedMirrorRect(activeMirrors[3].name);

            ExpectMirrorRectNear(topLeftRect, expectedTopLeftRect, "Top-left mirror cached bounds");
            ExpectMirrorRectNear(topRightRect, expectedTopRightRect, "Top-right mirror cached bounds");
            ExpectMirrorRectNear(bottomLeftRect, expectedBottomLeftRect, "Bottom-left mirror cached bounds");
            ExpectMirrorRectNear(bottomRightRect, expectedBottomRightRect, "Bottom-right mirror cached bounds");

            ExpectSolidColorRect(topLeftRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the top-left screen mirror to draw the staged game texture.");
            ExpectSolidColorRect(topRightRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the top-right screen mirror to draw the staged game texture.");
            ExpectSolidColorRect(bottomLeftRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the bottom-left screen mirror to draw the staged game texture.");
            ExpectSolidColorRect(bottomRightRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the bottom-right screen mirror to draw the staged game texture.");

            ExpectBackgroundPixel(topLeftRect.x - 2, topLeftRect.y + topLeftRect.height / 2, surface.height,
                                  "Expected pixels just left of the top-left mirror to remain background.");
            ExpectBackgroundPixel(topRightRect.x + topRightRect.width + 2, topRightRect.y + topRightRect.height / 2, surface.height,
                                  "Expected pixels just right of the top-right mirror to remain background.");
            ExpectBackgroundPixel(bottomLeftRect.x - 2, bottomLeftRect.y + bottomLeftRect.height / 2, surface.height,
                                  "Expected pixels just left of the bottom-left mirror to remain background.");
            ExpectBackgroundPixel(bottomRightRect.x + bottomRightRect.width / 2, bottomRightRect.y - 2, surface.height,
                                  "Expected pixels just above the bottom-right mirror to remain background.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-mirror-render-screen-anchors", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorRenderViewportAnchorsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_render_viewport_anchors");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Viewport Anchors Mode";

    MirrorConfig centerMirror = MakeMirrorRenderTestConfig("Center Viewport Mirror", 15, 12, "centerViewport", 25, -30, 5.0f);
    MirrorConfig topRightMirror = MakeMirrorRenderTestConfig("Top Right Viewport Mirror", 12, 10, "topRightViewport", 35, 24, 6.0f);

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::Mirror, centerMirror.name }, { ModeSourceType::Mirror, topRightMirror.name } };

    g_config.defaultMode = kModeId;
    g_config.mirrors = { centerMirror, topRightMirror };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    InitializeMirrorRenderTestResources();

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    ScopedTexture2D sourceTexture(surface.width, surface.height, MakeSolidRgbaPixels(surface.width, surface.height, 0, 255, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), sourceTexture.id());
        if (runMode == TestRunMode::Automated) {
            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays);

            Expect(activeMirrors.size() == 2, "Expected both viewport-relative mirrors to resolve for the viewport-anchor test.");

            const ExpectedMirrorRect expectedCenterRect = ComputeExpectedMirrorRect(activeMirrors[0], surface.width, surface.height,
                                                                                    0, 0, surface.width, surface.height);
            const ExpectedMirrorRect expectedTopRightRect = ComputeExpectedMirrorRect(activeMirrors[1], surface.width,
                                                                                      surface.height, 0, 0, surface.width,
                                                                                      surface.height);
            const ExpectedMirrorRect centerRect = GetCachedMirrorRect(activeMirrors[0].name);
            const ExpectedMirrorRect topRightRect = GetCachedMirrorRect(activeMirrors[1].name);

            ExpectMirrorRectNear(centerRect, expectedCenterRect, "Center-viewport mirror cached bounds", 3);
            ExpectMirrorRectNear(topRightRect, expectedTopRightRect, "Top-right viewport mirror cached bounds", 3);

            ExpectSolidColorRect(centerRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the center-viewport mirror to render at the viewport center offset.");
            ExpectSolidColorRect(topRightRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the top-right viewport mirror to render at the viewport anchor.");

            ExpectBackgroundPixel(centerRect.x + centerRect.width / 2, centerRect.y - 2, surface.height,
                                  "Expected pixels above the center-viewport mirror to remain background.");
            ExpectBackgroundPixel(topRightRect.x - 2, topRightRect.y + topRightRect.height / 2, surface.height,
                                  "Expected pixels left of the top-right viewport mirror to remain background.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-mirror-render-viewport-anchors", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorRenderScreenAnchorSizeMatrixTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_render_screen_anchor_size_matrix");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Screen Anchor Size Matrix Mode";

    const std::vector<MirrorAnchorRenderScenario> scenarios = {
        {
            { "screen-medium", 257, 193, 0, 0, 257, 193 },
            {
                { "Screen Medium Top Left", "topLeftScreen", 7, 5, 9, 11, 3.0f },
                { "Screen Medium Top Right Pixel", "topRightScreen", 1, 1, 13, 17, 2.0f },
                { "Screen Medium Bottom Left", "bottomLeftScreen", 2, 5, 7, 9, 2.0f },
                { "Screen Medium Bottom Right", "bottomRightScreen", 5, 2, 15, 14, 3.0f },
                { "Screen Medium Center", "centerScreen", 4, 3, 5, -7, 4.0f },
            },
            true,
        },
        {
            { "screen-small", 149, 113, 0, 0, 149, 113 },
            {
                { "Screen Small Top Left", "topLeftScreen", 1, 1, 2, 2, 4.0f },
                { "Screen Small Top Right", "topRightScreen", 1, 1, 3, 2, 4.0f },
                { "Screen Small Bottom Left", "bottomLeftScreen", 1, 1, 2, 2, 4.0f },
                { "Screen Small Bottom Right", "bottomRightScreen", 1, 1, 2, 2, 4.0f },
                { "Screen Small Center", "centerScreen", 1, 1, 0, 0, 5.0f },
            },
            true,
        },
        {
            { "screen-single-pixel", 1, 1, 0, 0, 1, 1 },
            {
                { "Screen Pixel Top Left", "topLeftScreen", 1, 1, 0, 0, 1.0f },
                { "Screen Pixel Top Right", "topRightScreen", 1, 1, 0, 0, 1.0f },
                { "Screen Pixel Bottom Left", "bottomLeftScreen", 1, 1, 0, 0, 1.0f },
                { "Screen Pixel Bottom Right", "bottomRightScreen", 1, 1, 0, 0, 1.0f },
                { "Screen Pixel Center", "centerScreen", 1, 1, 0, 0, 1.0f },
            },
            false,
        },
    };

    for (const MirrorAnchorRenderScenario& scenario : scenarios) {
        g_config = Config();

        ModeConfig mode;
        mode.id = kModeId;
        mode.width = (std::max)(1, scenario.geometry.gameW);
        mode.height = (std::max)(1, scenario.geometry.gameH);
        mode.manualWidth = mode.width;
        mode.manualHeight = mode.height;

        g_config.defaultMode = kModeId;
        g_config.mirrors.clear();
        g_config.mirrors.reserve(scenario.mirrors.size());
        mode.sources.reserve(scenario.mirrors.size());
        for (const MirrorAnchorCaseDefinition& mirrorCase : scenario.mirrors) {
            g_config.mirrors.push_back(MakeMirrorRenderTestConfig(mirrorCase.name, mirrorCase.captureWidth,
                                                                  mirrorCase.captureHeight, mirrorCase.relativeTo,
                                                                  mirrorCase.outputX, mirrorCase.outputY, mirrorCase.scale));
            mode.sources.push_back({ ModeSourceType::Mirror, mirrorCase.name });
        }

        g_config.modes = { mode };
        g_configLoaded.store(true, std::memory_order_release);

        auto assertScenario = [&](const SimulatedOverlayGeometry& geometry, const SurfaceSize& surface) {
            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays);

            Expect(activeMirrors.size() == scenario.mirrors.size(),
                   geometry.label + " should resolve every screen-anchor mirror in the scenario.");

            for (const MirrorConfig& activeMirror : activeMirrors) {
                ExpectMirrorRenderMatchesExpectedPlacement(activeMirror, geometry, surface,
                                                           geometry.label + " render output for " + activeMirror.name,
                                                           scenario.expectVisibleRender);
            }
        };

        if (scenario.expectVisibleRender) {
            DummyWindow scenarioWindow(scenario.geometry.fullW, scenario.geometry.fullH, false);
            // The window has its own OpenGL context, so the render resources must be created in it.
            InitializeMirrorRenderTestResources();
            const SurfaceSize surface = GetWindowClientSize(scenarioWindow.hwnd());
            SimulatedOverlayGeometry geometry = scenario.geometry;
            geometry.fullW = surface.width;
            geometry.fullH = surface.height;
            geometry.gameW = surface.width;
            geometry.gameH = surface.height;

            ScopedTexture2D sourceTexture(surface.width, surface.height,
                                          MakeSolidRgbaPixels(surface.width, surface.height, 0, 255, 0));

            RenderModeOverlayFrameWithGeometry(scenarioWindow, g_config, g_config.modes.front(), geometry,
                                               sourceTexture.id(), [&](const SurfaceSize& renderSurface) {
                assertScenario(geometry, renderSurface);
            });
            CleanupGPUResources();
            CleanupShaders();
        } else {
            InitializeMirrorRenderTestResources();
            ScopedTexture2D sourceTexture((std::max)(1, scenario.geometry.fullW), (std::max)(1, scenario.geometry.fullH),
                                          MakeSolidRgbaPixels((std::max)(1, scenario.geometry.fullW),
                                                              (std::max)(1, scenario.geometry.fullH), 0, 255, 0));

            RenderModeOverlayFrameToSimulatedSurface(window, g_config, g_config.modes.front(), scenario.geometry,
                                                     sourceTexture.id(), [&](const SurfaceSize& surface) {
                assertScenario(scenario.geometry, surface);
            });
        }
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorRenderViewportAnchorSizeMatrixTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_render_viewport_anchor_size_matrix");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Viewport Anchor Size Matrix Mode";

    const std::vector<MirrorAnchorRenderScenario> scenarios = {
        {
            { "viewport-medium", 301, 211, 47, 39, 167, 109 },
            {
                { "Viewport Medium Top Left", "topLeftViewport", 7, 5, 6, 8, 3.0f },
                { "Viewport Medium Top Right Pixel", "topRightViewport", 1, 1, 11, 9, 2.0f },
                { "Viewport Medium Bottom Left", "bottomLeftViewport", 3, 4, 7, 6, 2.0f },
                { "Viewport Medium Bottom Right", "bottomRightViewport", 4, 2, 9, 5, 3.0f },
                { "Viewport Medium Center", "centerViewport", 5, 3, 4, -6, 2.0f },
            },
            true,
        },
        {
            { "viewport-small", 171, 139, 23, 19, 83, 61 },
            {
                { "Viewport Small Top Left", "topLeftViewport", 1, 1, 2, 2, 4.0f },
                { "Viewport Small Top Right", "topRightViewport", 1, 1, 2, 2, 4.0f },
                { "Viewport Small Bottom Left", "bottomLeftViewport", 1, 1, 2, 2, 4.0f },
                { "Viewport Small Bottom Right", "bottomRightViewport", 1, 1, 2, 2, 4.0f },
                { "Viewport Small Center", "centerViewport", 1, 1, 0, 0, 5.0f },
            },
            true,
        },
        {
            { "viewport-single-pixel", 17, 15, 8, 7, 1, 1 },
            {
                { "Viewport Pixel Top Left", "topLeftViewport", 1, 1, 0, 0, 1.0f },
                { "Viewport Pixel Top Right", "topRightViewport", 1, 1, 0, 0, 1.0f },
                { "Viewport Pixel Bottom Left", "bottomLeftViewport", 1, 1, 0, 0, 1.0f },
                { "Viewport Pixel Bottom Right", "bottomRightViewport", 1, 1, 0, 0, 1.0f },
                { "Viewport Pixel Center", "centerViewport", 1, 1, 0, 0, 1.0f },
            },
            false,
        },
    };

    for (const MirrorAnchorRenderScenario& scenario : scenarios) {
        g_config = Config();

        ModeConfig mode;
        mode.id = kModeId;
        mode.width = (std::max)(1, scenario.geometry.gameW);
        mode.height = (std::max)(1, scenario.geometry.gameH);
        mode.manualWidth = mode.width;
        mode.manualHeight = mode.height;

        g_config.defaultMode = kModeId;
        g_config.mirrors.clear();
        g_config.mirrors.reserve(scenario.mirrors.size());
        mode.sources.reserve(scenario.mirrors.size());
        for (const MirrorAnchorCaseDefinition& mirrorCase : scenario.mirrors) {
            g_config.mirrors.push_back(MakeMirrorRenderTestConfig(mirrorCase.name, mirrorCase.captureWidth,
                                                                  mirrorCase.captureHeight, mirrorCase.relativeTo,
                                                                  mirrorCase.outputX, mirrorCase.outputY, mirrorCase.scale));
            mode.sources.push_back({ ModeSourceType::Mirror, mirrorCase.name });
        }

        g_config.modes = { mode };
        g_configLoaded.store(true, std::memory_order_release);

        auto assertScenario = [&](const SimulatedOverlayGeometry& geometry, const SurfaceSize& surface) {
            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays);

            Expect(activeMirrors.size() == scenario.mirrors.size(),
                   geometry.label + " should resolve every viewport-anchor mirror in the scenario.");

            for (const MirrorConfig& activeMirror : activeMirrors) {
                ExpectMirrorRenderMatchesExpectedPlacement(activeMirror, geometry, surface,
                                                           geometry.label + " render output for " + activeMirror.name,
                                                           scenario.expectVisibleRender);
            }
        };

        if (scenario.expectVisibleRender) {
            DummyWindow scenarioWindow(scenario.geometry.fullW, scenario.geometry.fullH, false);
            // The window has its own OpenGL context, so the render resources must be created in it.
            InitializeMirrorRenderTestResources();
            const SurfaceSize surface = GetWindowClientSize(scenarioWindow.hwnd());
            SimulatedOverlayGeometry geometry = scenario.geometry;
            geometry.fullW = surface.width;
            geometry.fullH = surface.height;

            ScopedTexture2D sourceTexture(surface.width, surface.height,
                                          MakeSolidRgbaPixels(surface.width, surface.height, 0, 255, 0));

            RenderModeOverlayFrameWithGeometry(scenarioWindow, g_config, g_config.modes.front(), geometry,
                                               sourceTexture.id(), [&](const SurfaceSize& renderSurface) {
                assertScenario(geometry, renderSurface);
            });
            CleanupGPUResources();
            CleanupShaders();
        } else {
            InitializeMirrorRenderTestResources();
            ScopedTexture2D sourceTexture((std::max)(1, scenario.geometry.fullW), (std::max)(1, scenario.geometry.fullH),
                                          MakeSolidRgbaPixels((std::max)(1, scenario.geometry.fullW),
                                                              (std::max)(1, scenario.geometry.fullH), 0, 255, 0));

            RenderModeOverlayFrameToSimulatedSurface(window, g_config, g_config.modes.front(), scenario.geometry,
                                                     sourceTexture.id(), [&](const SurfaceSize& surface) {
                assertScenario(scenario.geometry, surface);
            });
        }
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorRenderRawOutputDynamicBorderSizeTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_render_raw_output_dynamic_border_size");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Raw Output Dynamic Border Size";

    MirrorConfig mirror = MakeMirrorRenderTestConfig("Raw Output Dynamic Border Mirror", 17, 11, "topLeftScreen", 28, 24, 1.0f);
    mirror.output.separateScale = true;
    mirror.output.scaleX = 3.0f;
    mirror.output.scaleY = 2.0f;
    mirror.border.dynamicThickness = 5;

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = 257;
    mode.height = 211;
    mode.manualWidth = mode.width;
    mode.manualHeight = mode.height;
    mode.sources = { { ModeSourceType::Mirror, mirror.name } };

    g_config.defaultMode = kModeId;
    g_config.mirrors = { mirror };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    InitializeMirrorRenderTestResources();

    const SimulatedOverlayGeometry geometry{ "raw-output-dynamic-border", 257, 211, 0, 0, 257, 211 };
    ScopedTexture2D sourceTexture(geometry.fullW, geometry.fullH,
                                  MakeSolidRgbaPixels(geometry.fullW, geometry.fullH, 0, 255, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrameToSimulatedSurface(targetWindow, g_config, g_config.modes.front(), geometry, sourceTexture.id(),
                                                 [&](const SurfaceSize& surface) {
            if (runMode != TestRunMode::Automated) {
                return;
            }

            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays, geometry.fullW, geometry.fullH);

            Expect(activeMirrors.size() == 1,
                   "Expected the raw-output regression test to resolve exactly one active mirror.");
            const ExpectedMirrorRect expectedRect = ComputeExpectedMirrorRect(activeMirrors[0], surface.width, surface.height,
                                                                              geometry.gameX, geometry.gameY, geometry.gameW,
                                                                              geometry.gameH);
            const ExpectedMirrorRect actualRect = GetCachedMirrorRect(activeMirrors[0].name);

            ExpectMirrorRectNear(actualRect, expectedRect,
                                 "Raw-output dynamic-border mirror cached bounds should ignore border padding.", 0);
            ExpectSolidColorRect(expectedRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the raw-output dynamic-border mirror interior to remain unstretched.");

            const int outsideX = expectedRect.x + expectedRect.width + 3;
            if (outsideX < surface.width) {
                ExpectBackgroundPixel(outsideX, expectedRect.y + expectedRect.height / 2, surface.height,
                                      "Expected pixels just outside the raw-output mirror width to remain background.");
            }
        });
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-mirror-render-raw-output-dynamic-border-size",
                      [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorRenderLowAlphaVisibilityTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_render_low_alpha_visibility");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Low Alpha Visibility";

    MirrorConfig compositeMirror = MakeMirrorRenderTestConfig("Low Opacity Composite Mirror", 18, 12, "topLeftScreen", 24, 32, 4.0f);
    compositeMirror.rawOutput = false;
    compositeMirror.opacity = 0.4f;
    compositeMirror.border.dynamicThickness = 1;
    compositeMirror.colors.targetColors = { { 0.0f, 1.0f, 0.0f, 1.0f } };
    compositeMirror.colors.output = { 0.0f, 1.0f, 0.0f, 1.0f };
    compositeMirror.colors.border = { 1.0f, 0.2f, 0.2f, 1.0f };
    compositeMirror.colorSensitivity = 0.2f;

    MirrorConfig finalTargetMirror = MakeMirrorRenderTestConfig("Low Alpha Final Target Mirror", 18, 12, "topLeftScreen", 170, 32, 4.0f);
    finalTargetMirror.rawOutput = false;
    finalTargetMirror.opacity = 1.0f;
    finalTargetMirror.border.dynamicThickness = 2;
    finalTargetMirror.colors.targetColors = { { 0.0f, 1.0f, 0.0f, 1.0f } };
    finalTargetMirror.colors.output = { 0.0f, 1.0f, 0.0f, 0.4f };
    finalTargetMirror.colors.border = { 1.0f, 0.8f, 0.1f, 1.0f };
    finalTargetMirror.colorSensitivity = 0.2f;

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = 320;
    mode.height = 200;
    mode.manualWidth = mode.width;
    mode.manualHeight = mode.height;
    mode.sources = { { ModeSourceType::Mirror, compositeMirror.name }, { ModeSourceType::Mirror, finalTargetMirror.name } };

    g_config.defaultMode = kModeId;
    g_config.mirrors = { compositeMirror, finalTargetMirror };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    InitializeMirrorRenderTestResources();

    const SimulatedOverlayGeometry geometry{ "low-alpha-mirrors", 320, 200, 0, 0, 320, 200 };
    ScopedTexture2D sourceTexture(geometry.fullW, geometry.fullH,
                                  MakeSolidRgbaPixels(geometry.fullW, geometry.fullH, 0, 255, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrameToSimulatedSurface(targetWindow, g_config, g_config.modes.front(), geometry, sourceTexture.id(),
                                                 [&](const SurfaceSize& surface) {
            if (runMode != TestRunMode::Automated) {
                return;
            }

            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays, geometry.fullW, geometry.fullH);

            Expect(activeMirrors.size() == 2,
                   "Expected both low-alpha mirrors to resolve for the low-alpha visibility regression test.");

            const ExpectedMirrorRect compositeRect = GetCachedMirrorRect(compositeMirror.name);
            const ExpectedMirrorRect finalTargetRect = GetCachedMirrorRect(finalTargetMirror.name);

            Expect(compositeRect.width > 0 && compositeRect.height > 0,
                   "Expected the low-opacity composite mirror to cache a positive output size.");
            Expect(finalTargetRect.width > 0 && finalTargetRect.height > 0,
                   "Expected the low-alpha final-target mirror to cache a positive output size.");

            ExpectFramebufferPixelChannelDominance(compositeRect.x + compositeRect.width / 2,
                                                   compositeRect.y + compositeRect.height / 2, surface.height, 1, 0.32f,
                                                   0.18f,
                                                   "Expected the dynamic-composite low-opacity mirror center to remain visible.");
            ExpectFramebufferPixelChannelDominance(finalTargetRect.x + finalTargetRect.width / 2,
                                                   finalTargetRect.y + finalTargetRect.height / 2, surface.height, 1, 0.32f,
                                                   0.18f,
                                                   "Expected the final-target low-alpha mirror center to remain visible.");

            if (compositeRect.x > 2) {
                ExpectBackgroundPixel(compositeRect.x - 2, compositeRect.y + compositeRect.height / 2, surface.height,
                                      "Expected pixels left of the low-opacity composite mirror to remain background.");
            }
            const int finalTargetOutsideX = finalTargetRect.x + finalTargetRect.width + 2;
            if (finalTargetOutsideX < surface.width) {
                ExpectBackgroundPixel(finalTargetOutsideX, finalTargetRect.y + finalTargetRect.height / 2, surface.height,
                                      "Expected pixels right of the low-alpha final-target mirror to remain background.");
            }
        });
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-mirror-render-low-alpha-visibility",
                      [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

// A 160 x 100 game stretched to 320 x 200 with relative stretching on.
void RunModeMirrorRenderRelativeStretchingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_mirror_render_relative_stretching"));

    constexpr int kFullW = 400, kFullH = 260, kGameX = 40, kGameY = 30, kRenderW = 160, kRenderH = 100;
    const ExpectedMirrorRect unstretched{ "Mirror", 0, 0, 40, 20 }, stretched{ "Mirror", 0, 0, 80, 40 };
    for (const char* anchor : { "topLeftViewport", "bottomRightViewport", "centerViewport", "topLeftScreen" }) {
        const bool screenAnchored = std::string_view(anchor).ends_with("Screen");
        for (const bool ignoreStretching : { false, true }) {
            MirrorConfig mirror = MakeMirrorRenderTestConfig("Mirror", 20, 10, anchor, 10, 8, 2.0f);
            ModeConfig mode;
            mode.id = std::string("Stretch ") + anchor;
            mode.width = kRenderW;
            mode.height = kRenderH;
            mode.relativeStretching = true;
            mode.mirrorsIgnoreStretching = ignoreStretching;
            mode.sources = { { ModeSourceType::Mirror, mirror.name } };
            g_config.defaultMode = mode.id;
            g_config.mirrors = { mirror };
            g_config.modes = { mode };
            g_configLoaded.store(true, std::memory_order_release);
            InitializeMirrorRenderTestResources();
            Expect(window.PrepareRenderSurface(), "GUI integration test window closed unexpectedly.");

            ScopedTexture2D source(kRenderW, kRenderH, MakeSolidRgbaPixels(kRenderW, kRenderH, 0, 255, 0));
            ScopedFramebufferSurface surface(kFullW, kFullH);
            surface.BindAndClear();
            GLState state{};
            SaveGLState(&state);
            Expect(RenderModeOverlaysForIntegrationTest(g_config, mode, state, kFullW, kFullH, kGameX, kGameY, kRenderW * 2, kRenderH * 2,
                                                        false, source.id(), false, kRenderW, kRenderH),
                   "Expected the stretched mode to draw its mirror.");
            glFinish();

            const std::string label = std::string("Mirror at ") + anchor + (ignoreStretching ? " (old)" : " (fixed)");
            const ExpectedMirrorRect rect = GetCachedMirrorRect(mirror.name);
            const ExpectedMirrorRect& size = ignoreStretching || screenAnchored ? unstretched : stretched;
            Expect(rect.width == size.width && rect.height == size.height,
                   label + " has the wrong size: " + std::to_string(rect.width) + "x" + std::to_string(rect.height) + ".");
            ExpectSolidColorRect(rect, kFullH, kExpectedMirrorRenderGreen, label);
            ExpectBackgroundPixel(rect.x - 2, rect.y + rect.height / 2, kFullH, label + " should end at its left edge.");
            ExpectBackgroundPixel(rect.x + rect.width + 2, rect.y + rect.height / 2, kFullH, label + " should end at its right edge.");
            ExpectBackgroundPixel(rect.x + rect.width / 2, rect.y + rect.height + 2, kFullH, label + " should end at its bottom edge.");
        }
    }

    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorRenderTransparentOutputBorderTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_mirror_render_transparent_output_border"));

    const SimulatedOverlayGeometry geometry{ "transparent-output", 320, 200, 0, 0, 320, 200 };
    // The left half of the capture matches, so the border runs down its middle.
    std::vector<unsigned char> pixels = MakeSolidRgbaPixels(geometry.fullW, geometry.fullH, 0, 0, 255);
    for (int y = 0; y < geometry.fullH; ++y) {
        for (int x = 0; x < 10; ++x) {
            unsigned char* pixel = &pixels[(static_cast<size_t>(y) * geometry.fullW + x) * 4];
            pixel[1] = 255;
            pixel[2] = 0;
        }
    }

    for (const bool hide : { false, true }) {
        MirrorConfig mirror = MakeMirrorRenderTestConfig("Outline", 20, 10, "topLeftScreen", 40, 40, 4.0f);
        mirror.rawOutput = false;
        mirror.border.dynamicThickness = 2;
        mirror.colors.targetColors = { { 0.0f, 1.0f, 0.0f, 1.0f } };
        mirror.colors.output = { 1.0f, 1.0f, 0.0f, 0.0f };
        mirror.colors.border = { 1.0f, 0.0f, 0.0f, 1.0f };
        mirror.colorSensitivity = 0.2f;
        mirror.hideWhenOutputTransparent = hide;
        ModeConfig mode;
        mode.id = hide ? "Transparent Output (old)" : "Transparent Output";
        mode.width = geometry.fullW;
        mode.height = geometry.fullH;
        mode.sources = { { ModeSourceType::Mirror, mirror.name } };
        g_config.defaultMode = mode.id;
        g_config.mirrors = { mirror };
        g_config.modes = { mode };
        g_configLoaded.store(true, std::memory_order_release);
        InitializeMirrorRenderTestResources();

        ScopedTexture2D source(geometry.fullW, geometry.fullH, pixels);
        RenderModeOverlayFrameToSimulatedSurface(window, g_config, mode, geometry, source.id(), [&](const SurfaceSize& surface) {
            const ExpectedMirrorRect rect = GetCachedMirrorRect(mirror.name);
            // 2 pixels of padding and 10 matched pixels, each 4 pixels wide on the screen, and then a border of 2 screen pixels.
            const int y = rect.y + rect.height / 2;
            ExpectFramebufferPixelColorNear(rect.x + 4 * 12 + 1, y, surface.height,
                                            hide ? kExpectedRenderSurfaceClear : Color{ 1.0f, 0.0f, 0.0f, 1.0f },
                                            hide ? "An old transparent output color should hide the border too."
                                                 : "A transparent output color should leave the border.",
                                            0.05f);
            ExpectBackgroundPixel(rect.x + 4 * 7, y, surface.height, "A transparent output color should show nothing inside the border.");
        });
    }

    CleanupGPUResources();
    CleanupShaders();
}

// Compares each pixel of a mirror with a slow and simple calculation: a pixel belongs to the border when a matched one is within its width.
void RunModeMirrorRenderBorderVariantsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_mirror_render_border_variants"));

    constexpr int kCaptureW = 13, kCaptureH = 9;
    const SimulatedOverlayGeometry geometry{ "border-variants", 420, 300, 0, 0, 420, 300 };
    std::vector<unsigned char> pixels = MakeSolidRgbaPixels(geometry.fullW, geometry.fullH, 0, 0, 255);
    const auto matches = [](int x, int y) { // From the top left of the capture area
        return x >= 0 && y >= 0 && x < kCaptureW && y < kCaptureH && (x * 7 + y * 5 + x * y) % 11 == 0;
    };
    for (int y = 0; y < kCaptureH; ++y) {
        for (int x = 0; x < kCaptureW; ++x) {
            if (!matches(x, y)) { continue; }
            unsigned char* const pixel = &pixels[(static_cast<size_t>(geometry.fullH - 1 - y) * geometry.fullW + x) * 4];
            pixel[1] = 255;
            pixel[2] = 0;
        }
    }
    ScopedTexture2D source(geometry.fullW, geometry.fullH, pixels);

    struct Variant { int thickness; float scaleX, scaleY; };
    const Variant variants[] = { { 1, 1, 1 }, { 1, 4, 4 }, { 2, 1, 1 }, { 2, 2, 2 }, { 2, 3, 2 }, { 2, 2.3f, 1.7f }, { 2, 8, 8 }, { 3, 1, 4 },
                                 { 3, 4.4f, 3.3f }, { 5, 2, 2 }, { 5, 5, 5 }, { 6, 4, 4 }, { 7, 3, 3 }, { 9, 1, 1 }, { 12, 4, 4 } };
    int number = 0;
    for (const Variant& variant : variants) {
        for (const bool passthrough : { false, true }) {
            MirrorConfig mirror = MakeMirrorRenderTestConfig("Variant " + std::to_string(++number), kCaptureW, kCaptureH, "topLeftScreen", 20, 30, 1.0f);
            mirror.rawOutput = false;
            mirror.colorPassthrough = passthrough;
            mirror.output.separateScale = true;
            mirror.output.scaleX = variant.scaleX;
            mirror.output.scaleY = variant.scaleY;
            mirror.border.dynamicThickness = variant.thickness;
            mirror.colors.targetColors = { { 0.0f, 1.0f, 0.0f, 1.0f } };
            mirror.colors.output = { 1.0f, 1.0f, 0.0f, 1.0f };
            mirror.colors.border = { 1.0f, 0.0f, 0.0f, 1.0f };
            mirror.colorSensitivity = 0.2f;
            ModeConfig mode;
            mode.id = "Border " + std::to_string(number);
            mode.width = geometry.fullW;
            mode.height = geometry.fullH;
            mode.sources = { { ModeSourceType::Mirror, mirror.name } };
            g_config.defaultMode = mode.id;
            g_config.mirrors = { mirror };
            g_config.modes = { mode };
            g_configLoaded.store(true, std::memory_order_release);
            InitializeMirrorRenderTestResources();

            const std::string name = "thickness " + std::to_string(variant.thickness) + ", scale " + std::to_string(variant.scaleX) + " x " +
                                     std::to_string(variant.scaleY) + (passthrough ? ", own colors" : "");
            RenderModeOverlayFrameToSimulatedSurface(window, g_config, mode, geometry, source.id(), [&](const SurfaceSize& surface) {
                std::vector<unsigned char> shown(static_cast<size_t>(surface.width) * surface.height * 4);
                glReadPixels(0, 0, surface.width, surface.height, GL_RGBA, GL_UNSIGNED_BYTE, shown.data());
                const int n = variant.thickness;
                const int textureW = kCaptureW + 2 * n, textureH = kCaptureH + 2 * n;
                const int width = static_cast<int>(textureW * variant.scaleX), height = static_cast<int>(textureH * variant.scaleY);
                const ExpectedMirrorRect rect = GetCachedMirrorRect(mirror.name);
                Expect(rect.width == width && rect.height == height, name + ": unexpected size.");

                // The place in the texture. Exactly between two of its pixels, a graphics card may choose either.
                bool unclear = false;
                const auto toTexture = [&](int position, int size, int textureSize) {
                    const double place = (position + 0.5) * textureSize / size;
                    if (std::abs(place - std::round(place)) < 1e-3) { unclear = true; }
                    return static_cast<int>(std::floor(place)) - n;
                };
                int compared = 0;
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        unclear = false;
                        const bool inside = matches(toTexture(x, width, textureW), toTexture(y, height, textureH));
                        bool border = false;
                        for (int dy = -n; dy <= n && !border; ++dy) {
                            for (int dx = -n; dx <= n && !border; ++dx) {
                                border = matches(toTexture(x + dx, width, textureW), toTexture(y + dy, height, textureH));
                            }
                        }
                        if (unclear) { continue; }
                        ++compared;
                        const unsigned char* const pixel =
                            &shown[(static_cast<size_t>(surface.height - 1 - (rect.y + y)) * surface.width + rect.x + x) * 4];
                        const Color expected = inside   ? (passthrough ? Color{ 0.0f, 1.0f, 0.0f, 1.0f } : mirror.colors.output)
                                               : border ? mirror.colors.border
                                                        : kExpectedRenderSurfaceClear;
                        const Color actual{ pixel[0] / 255.0f, pixel[1] / 255.0f, pixel[2] / 255.0f, 1.0f };
                        Expect(IsColorNear(actual, expected, 0.02f),
                               name + ": wrong color at " + std::to_string(x) + "," + std::to_string(y) + (inside ? " inside." : border ? " in the border." : " outside."));
                    }
                }
                Expect(compared > width * height / 2, name + ": too few pixels were compared.");
            });
        }
    }
    CleanupGPUResources();
    CleanupShaders();
}

// A static border shows only while the mirror has a matched pixel.
void RunModeMirrorRenderStaticBorderContentTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_mirror_render_static_border_content"));

    const SimulatedOverlayGeometry geometry{ "static-border", 320, 200, 0, 0, 320, 200 };
    std::vector<unsigned char> onePixel = MakeSolidRgbaPixels(geometry.fullW, geometry.fullH, 0, 0, 255);
    unsigned char* const matched = &onePixel[(static_cast<size_t>(geometry.fullH - 1 - 5) * geometry.fullW + 13) * 4];
    matched[1] = 255;
    matched[2] = 0;
    ScopedTexture2D withContent(geometry.fullW, geometry.fullH, onePixel);
    ScopedTexture2D withoutContent(geometry.fullW, geometry.fullH, MakeSolidRgbaPixels(geometry.fullW, geometry.fullH, 0, 0, 255));

    int number = 0;
    for (const bool passthrough : { false, true }) {
        for (const float outputAlpha : { 1.0f, 0.0f }) {
            for (const bool hide : { false, true }) {
                MirrorConfig mirror = MakeMirrorRenderTestConfig("Static " + std::to_string(++number), 20, 10, "topLeftScreen", 60, 60, 4.0f);
                mirror.rawOutput = false;
                mirror.colorPassthrough = passthrough;
                mirror.hideWhenOutputTransparent = hide;
                mirror.border.type = MirrorBorderType::Static;
                mirror.border.staticShape = MirrorBorderShape::Rectangle;
                mirror.border.staticThickness = 6;
                mirror.border.staticColor = { 1.0f, 0.0f, 0.0f, 1.0f };
                mirror.colors.targetColors = { { 0.0f, 1.0f, 0.0f, 1.0f } };
                mirror.colors.output = { 1.0f, 1.0f, 0.0f, outputAlpha };
                mirror.colorSensitivity = 0.2f;
                ModeConfig mode;
                mode.id = "Static " + std::to_string(number);
                mode.width = geometry.fullW;
                mode.height = geometry.fullH;
                mode.sources = { { ModeSourceType::Mirror, mirror.name } };
                g_config.defaultMode = mode.id;
                g_config.mirrors = { mirror };
                g_config.modes = { mode };
                g_configLoaded.store(true, std::memory_order_release);
                InitializeMirrorRenderTestResources();

                const auto showsBorder = [&](GLuint texture) {
                    bool shown = false;
                    for (int frame = 0; frame < 5; ++frame) { // The answer of the graphics card comes some frames later.
                        RenderModeOverlayFrameToSimulatedSurface(window, g_config, mode, geometry, texture, [&](const SurfaceSize& surface) {
                            const ExpectedMirrorRect rect = GetCachedMirrorRect(mirror.name);
                            shown = IsColorNear(ReadFramebufferPixelColor(rect.x - 3, rect.y + rect.height / 2, surface.height),
                                                mirror.border.staticColor, 0.05f);
                            glFinish();
                        });
                    }
                    return shown;
                };
                const std::string name = "Static border " + std::to_string(number);
                const bool visible = passthrough || outputAlpha > 0.0f || !hide;
                Expect(!showsBorder(withoutContent.id()), name + ": expected none without a matched pixel.");
                Expect(showsBorder(withContent.id()) == visible, name + ": expected it for a single matched pixel, unless the color hides it.");
                Expect(!showsBorder(withoutContent.id()), name + ": expected it to go away again.");
            }
        }
    }
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeEyeZoomSlideZoomInTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_eyezoom_slide_zoom_in"));
    InitializeMirrorRenderTestResources();

    constexpr int kFullW = 800, kFullH = 400;
    EyeZoomConfig zoom;
    zoom.cloneWidth = 20;
    zoom.cloneHeight = 100;
    zoom.windowWidth = 200;
    zoom.useCustomSizePosition = true;
    zoom.positionX = 40;
    zoom.positionY = 40;
    zoom.zoomAreaWidth = 200;
    zoom.zoomAreaHeight = 200;

    ScopedTexture2D source(200, 400, MakeSolidRgbaPixels(200, 400, 0, 255, 0));
    auto drawnAtTransitionStart = [&](bool slide, bool alwaysSlide) {
        zoom.slideZoomIn = slide;
        zoom.openGlAlwaysSlideZoomIn = alwaysSlide;
        Expect(window.PrepareRenderSurface(), "GUI integration test window closed unexpectedly.");
        ScopedFramebufferSurface surface(kFullW, kFullH);
        surface.BindAndClear();
        GLState state{};
        SaveGLState(&state);
        handleEyeZoomMode(state, zoom, kFullW, kFullH, 1.0f, 0, false, source.id(), 200, 400);
        glFinish();
        for (int x = 45; x < 240; x += 10) {
            if (!IsColorNear(ReadFramebufferPixelColor(x, 60, kFullH), kExpectedRenderSurfaceClear, 0.02f)) { return true; }
        }
        return false;
    };
    Expect(!drawnAtTransitionStart(true, false), "Expected a sliding zoom to start outside the screen.");
    Expect(drawnAtTransitionStart(false, false), "Expected the zoom to be in place at once with sliding turned off.");
    Expect(!drawnAtTransitionStart(false, true), "Expected an old config to keep sliding with the setting turned off.");

    CleanupGPUResources();
    CleanupShaders();
}

void RunCursorTrailStampSpacingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    constexpr float kSpacing = 6.0f;

    // The old spacing spreads the stamps evenly over one frame's movement and forgets anything shorter.
    for (const float distance : { 0.0f, 5.9f, 6.0f, 20.0f, 100.0f, 5000.0f }) {
        float carry = 3.0f;
        const CursorTrailSteps steps = PlaceCursorTrailStamps(distance, kSpacing, 128, false, carry);
        const int count = distance < kSpacing ? 0 : (std::min)(128, static_cast<int>(distance / kSpacing));
        Expect(steps.count == count, "Wrong old stamp count for a distance of " + std::to_string(distance) + ".");
        for (int i = 0; i < count; ++i) {
            Expect(steps.At(i) == static_cast<float>(i + 1) / static_cast<float>(count), "Old stamps should be spread evenly.");
        }
    }

    // The new spacing gives the same stamps at any frame rate.
    for (const float perFrame : { 0.7f, 2.0f, 5.0f, 6.0f, 17.0f, 240.0f }) {
        float carry = 0.0f, moved = 0.0f;
        int stamps = 0;
        while (moved < 1200.0f) {
            const CursorTrailSteps steps = PlaceCursorTrailStamps(perFrame, kSpacing, 128, true, carry);
            for (int i = 0; i < steps.count; ++i) {
                ++stamps;
                Expect(std::fabs(moved + steps.At(i) * perFrame - static_cast<float>(stamps) * kSpacing) < 0.05f,
                       "Expected a stamp every 6 pixels when the cursor moves " + std::to_string(perFrame) + " pixels a frame.");
            }
            moved += perFrame;
        }
        Expect(std::abs(stamps - static_cast<int>(moved / kSpacing)) <= 1, "Expected slow and fast movement to leave the same trail.");
    }

    float carry = 0.0f;
    const CursorTrailSteps jump = PlaceCursorTrailStamps(5000.0f, kSpacing, 128, true, carry);
    Expect(jump.count == 128 && jump.At(127) == 1.0f && carry == 0.0f, "Expected a long jump to be spread over the largest stamp count.");
}

void RunGradientStopSortTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    std::vector<GradientColorStop> stops = { { { 1.0f, 0.0f, 0.0f }, 0.8f }, { { 0.0f, 1.0f, 0.0f }, 0.2f }, { { 0.0f, 0.0f, 1.0f }, 0.8f } };
    SortGradientStops(stops);
    Expect(stops[0].color.g == 1.0f && stops[1].color.r == 1.0f && stops[2].color.b == 1.0f,
           "Expected stops in order of position, and equal positions to keep their order.");
}

void RunModeMirrorGroupRenderTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_group_render");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Group Render Mode";
    constexpr char kGroupName[] = "Mirror Group Under Test";

    MirrorConfig leftMirror = MakeMirrorRenderTestConfig("Group Left Mirror", 24, 16, "topLeftScreen", 0, 0, 4.0f);
    MirrorConfig disabledMirror = MakeMirrorRenderTestConfig("Disabled Group Mirror", 14, 14, "topLeftScreen", 0, 0, 6.0f);

    MirrorGroupConfig group;
    group.name = kGroupName;
    group.output.x = 300;
    group.output.y = 220;
    group.output.relativeTo = "topLeftScreen";
    group.output.separateScale = true;
    group.output.scaleX = 1.0f;
    group.output.scaleY = 1.0f;
    group.mirrors = {
        { leftMirror.name, true, 0.5f, 0.5f, 10, 20 },
        { disabledMirror.name, false, 1.0f, 1.0f, 210, 30 },
    };

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::MirrorGroup, kGroupName } };

    g_config.defaultMode = kModeId;
    g_config.mirrors = { leftMirror, disabledMirror };
    g_config.mirrorGroups = { group };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    InitializeMirrorRenderTestResources();

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    ScopedTexture2D sourceTexture(surface.width, surface.height, MakeSolidRgbaPixels(surface.width, surface.height, 0, 255, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), sourceTexture.id());
        if (runMode == TestRunMode::Automated) {
            std::vector<MirrorConfig> activeMirrors;
            std::vector<ImageConfig> unusedImages;
            std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
            std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
            CollectActiveElementsForMode(g_config, kModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                         unusedBrowserOverlays);

            Expect(activeMirrors.size() == 1, "Expected only enabled group mirrors to resolve for the mirror-group render test.");
            Expect(activeMirrors[0].name == leftMirror.name, "Expected the enabled group mirror to preserve group order.");
            ExpectFloatNear(activeMirrors[0].output.scaleX, group.mirrors[0].widthPercent,
                            "Expected a grouped mirror to take its width from the group item alone, not its own 4x output scale.");
            ExpectFloatNear(activeMirrors[0].output.scaleY, group.mirrors[0].heightPercent,
                            "Expected a grouped mirror to take its height from the group item alone, not its own 4x output scale.");

            const ExpectedMirrorRect expectedLeftRect = ComputeExpectedMirrorRect(activeMirrors[0], surface.width, surface.height, 0, 0,
                                                                                  surface.width, surface.height);
            const ExpectedMirrorRect leftRect = GetCachedMirrorRect(leftMirror.name);
            const MirrorConfig disabledGroupMirror = BuildExpectedGroupedMirrorConfig(disabledMirror, group, group.mirrors[1]);
            const ExpectedMirrorRect disabledRect = ComputeExpectedMirrorRect(disabledGroupMirror, surface.width, surface.height,
                                                                              0, 0, surface.width, surface.height);

            Expect(leftRect.x == expectedLeftRect.x && leftRect.y == expectedLeftRect.y && leftRect.width == expectedLeftRect.width &&
                       leftRect.height == expectedLeftRect.height,
                   "Expected the first mirror-group member cached bounds to match the grouped placement math.");

            ExpectSolidColorRect(leftRect, surface.height, kExpectedMirrorRenderGreen,
                                 "Expected the enabled mirror-group member to render its staged texture.");

            ExpectBackgroundPixel(leftRect.x - 2, leftRect.y + leftRect.height / 2, surface.height,
                                  "Expected pixels left of the enabled group mirror to remain background.");
            ExpectBackgroundPixel(disabledRect.x + disabledRect.width / 2, disabledRect.y + disabledRect.height / 2, surface.height,
                                  "Expected the disabled mirror-group item to remain absent from the render output.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-mirror-group-render", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeMirrorGroupRelativePositionResolutionTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_group_relative_position_resolution");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Mirror Group Relative Position Resolution";
    constexpr char kGroupName[] = "Relative Screen Mirror Group";
    constexpr int kOffsetX = 12;
    constexpr int kOffsetY = -8;

    MirrorConfig mirror = MakeMirrorRenderTestConfig("Relative Group Mirror", 24, 16, "topLeftScreen", 0, 0, 4.0f);

    MirrorGroupConfig group;
    group.name = kGroupName;
    group.output.relativeTo = "topLeftScreen";
    group.output.useRelativePosition = true;
    group.output.relativeX = 0.25f;
    group.output.relativeY = 0.5f;
    group.mirrors = {
        { mirror.name, true, 1.0f, 1.0f, kOffsetX, kOffsetY },
    };

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = 200;
    mode.height = 100;
    mode.manualWidth = 200;
    mode.manualHeight = 100;
    mode.sources = { { ModeSourceType::MirrorGroup, kGroupName } };

    g_config.defaultMode = kModeId;
    g_config.mirrors = { mirror };
    g_config.mirrorGroups = { group };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    std::vector<MirrorConfig> sourceMirrors;
    std::vector<ImageConfig> unusedSourceImages;
    std::vector<const WindowOverlayConfig*> unusedSourceWindowOverlays;
    std::vector<const BrowserOverlayConfig*> unusedSourceBrowserOverlays;
    CollectActiveElementsForMode(g_config, kModeId, false, 0, sourceMirrors, unusedSourceImages, unusedSourceWindowOverlays,
                                 unusedSourceBrowserOverlays, 200, 100);

    std::vector<MirrorConfig> targetMirrors;
    std::vector<ImageConfig> unusedTargetImages;
    std::vector<const WindowOverlayConfig*> unusedTargetWindowOverlays;
    std::vector<const BrowserOverlayConfig*> unusedTargetBrowserOverlays;
    CollectActiveElementsForMode(g_config, kModeId, false, 0, targetMirrors, unusedTargetImages, unusedTargetWindowOverlays,
                                 unusedTargetBrowserOverlays, 400, 200);

    Expect(sourceMirrors.size() == 1,
           "Expected one grouped mirror to resolve for the source relative-position collection.");
    Expect(targetMirrors.size() == 1,
           "Expected one grouped mirror to resolve for the target relative-position collection.");

    Expect(sourceMirrors[0].output.x == 62,
           "Expected source grouped mirror X to use the explicit source screen width before adding the item offset.");
    Expect(sourceMirrors[0].output.y == 42,
           "Expected source grouped mirror Y to use the explicit source screen height before adding the item offset.");
    Expect(targetMirrors[0].output.x == 112,
           "Expected target grouped mirror X to use the explicit target screen width before adding the item offset.");
    Expect(targetMirrors[0].output.y == 92,
           "Expected target grouped mirror Y to use the explicit target screen height before adding the item offset.");
    Expect(sourceMirrors[0].output.relativeTo == group.output.relativeTo,
           "Expected grouped mirrors to preserve the mirror-group anchor when resolving explicit screen sizes.");
}

    void RunModeMirrorGroupSlideUnitTransitionTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

        const std::filesystem::path root = PrepareCaseDirectory("mode_mirror_group_slide_unit_transition");
        ResetGlobalTestState(root);

        constexpr char kSourceModeId[] = "Mirror Group Slide Source";
        constexpr char kTargetModeId[] = "Mirror Group Slide Target";
        constexpr char kGroupName[] = "Sliding Mirror Group";
        constexpr float kTransitionProgress = 0.5f;

        MirrorConfig leftMirror = MakeMirrorRenderTestConfig("Sliding Group Left Mirror", 20, 12, "topLeftViewport", 0, 0, 4.0f);
        MirrorConfig rightMirror = MakeMirrorRenderTestConfig("Sliding Group Right Mirror", 20, 12, "topLeftViewport", 0, 0, 4.0f);
        leftMirror.input = { { 0, 0, "topLeftScreen" } };
        rightMirror.input = { { 40, 0, "topLeftScreen" } };

        MirrorGroupConfig group;
        group.name = kGroupName;
        group.output.x = 80;
        group.output.y = 60;
        group.output.relativeTo = "topLeftViewport";
        group.mirrors = {
         { leftMirror.name, true, 1.0f, 1.0f, 0, 0 },
         { rightMirror.name, true, 1.0f, 1.0f, 120, 0 },
        };

        ModeConfig sourceMode;
        sourceMode.id = kSourceModeId;
        sourceMode.width = 700;
        sourceMode.height = 420;
        sourceMode.manualWidth = 700;
        sourceMode.manualHeight = 420;

        ModeConfig targetMode;
        targetMode.id = kTargetModeId;
        targetMode.width = 1000;
        targetMode.height = 600;
        targetMode.manualWidth = 1000;
        targetMode.manualHeight = 600;
        targetMode.slideMirrorsIn = true;
        targetMode.sources = { { ModeSourceType::MirrorGroup, kGroupName } };

        g_config.defaultMode = kTargetModeId;
        g_config.mirrors = { leftMirror, rightMirror };
        g_config.mirrorGroups = { group };
        g_config.modes = { sourceMode, targetMode };
        g_configLoaded.store(true, std::memory_order_release);
        PublishConfigSnapshot();

        InitializeMirrorRenderTestResources();

        const SurfaceSize surface = GetWindowClientSize(window.hwnd());
        std::vector<unsigned char> sourcePixels(static_cast<size_t>(surface.width) * static_cast<size_t>(surface.height) * 4u, 0);
        auto fillVerticalStripe = [&](int startX, int stripeWidth, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
            for (int y = 0; y < surface.height; ++y) {
                for (int x = startX; x < (std::min)(surface.width, startX + stripeWidth); ++x) {
                    const size_t pixelIndex = (static_cast<size_t>(y) * static_cast<size_t>(surface.width) + static_cast<size_t>(x)) * 4u;
                    sourcePixels[pixelIndex + 0] = r;
                    sourcePixels[pixelIndex + 1] = g;
                    sourcePixels[pixelIndex + 2] = b;
                    sourcePixels[pixelIndex + 3] = 255;
                }
            }
        };
        fillVerticalStripe(0, 20, 0, 255, 0);
        fillVerticalStripe(40, 20, 0, 0, 255);
        ScopedTexture2D sourceTexture(surface.width, surface.height, sourcePixels);

        struct ScopedCachedGameTextureOverride {
         GLuint previousTextureId = 0;

         explicit ScopedCachedGameTextureOverride(GLuint textureId) {
             previousTextureId = g_cachedGameTextureId.load(std::memory_order_acquire);
             g_cachedGameTextureId.store(textureId, std::memory_order_release);
         }

         ~ScopedCachedGameTextureOverride() {
             g_cachedGameTextureId.store(previousTextureId, std::memory_order_release);
         }
        } scopedGameTexture(sourceTexture.id());

        const int fromX = GetCenteredAxisOffset(surface.width, sourceMode.width);
        const int fromY = GetCenteredAxisOffset(surface.height, sourceMode.height);
        const int toX = GetCenteredAxisOffset(surface.width, targetMode.width);
        const int toY = GetCenteredAxisOffset(surface.height, targetMode.height);

        ViewportTransitionSnapshot snapshot;
        snapshot.active = true;
        snapshot.isBounceTransition = true;
        snapshot.fromModeId = kSourceModeId;
        snapshot.toModeId = kTargetModeId;
        snapshot.fromWidth = sourceMode.width;
        snapshot.fromHeight = sourceMode.height;
        snapshot.fromX = fromX;
        snapshot.fromY = fromY;
        snapshot.currentWidth = static_cast<int>(sourceMode.width + (targetMode.width - sourceMode.width) * kTransitionProgress);
        snapshot.currentHeight = static_cast<int>(sourceMode.height + (targetMode.height - sourceMode.height) * kTransitionProgress);
        snapshot.currentX = static_cast<int>(fromX + (toX - fromX) * kTransitionProgress);
        snapshot.currentY = static_cast<int>(fromY + (toY - fromY) * kTransitionProgress);
        snapshot.toWidth = targetMode.width;
        snapshot.toHeight = targetMode.height;
        snapshot.toX = toX;
        snapshot.toY = toY;
        snapshot.fromNativeWidth = surface.width;
        snapshot.fromNativeHeight = surface.height;
        snapshot.toNativeWidth = surface.width;
        snapshot.toNativeHeight = surface.height;
        snapshot.gameTransition = GameTransitionType::Bounce;
        snapshot.overlayTransition = OverlayTransitionType::Cut;
        snapshot.backgroundTransition = BackgroundTransitionType::Cut;
        snapshot.progress = kTransitionProgress;
        snapshot.moveProgress = kTransitionProgress;

        struct ScopedViewportTransitionSnapshot {
         ViewportTransitionSnapshot previousSnapshots[2];
         int previousIndex = 0;

         explicit ScopedViewportTransitionSnapshot(const ViewportTransitionSnapshot& activeSnapshot) {
             previousSnapshots[0] = g_viewportTransitionSnapshots[0];
             previousSnapshots[1] = g_viewportTransitionSnapshots[1];
             previousIndex = g_viewportTransitionSnapshotIndex.load(std::memory_order_acquire);
             g_viewportTransitionSnapshots[0] = activeSnapshot;
             g_viewportTransitionSnapshots[1] = activeSnapshot;
             g_viewportTransitionSnapshotIndex.store(0, std::memory_order_release);
         }

         ~ScopedViewportTransitionSnapshot() {
             g_viewportTransitionSnapshots[0] = previousSnapshots[0];
             g_viewportTransitionSnapshots[1] = previousSnapshots[1];
             g_viewportTransitionSnapshotIndex.store(previousIndex, std::memory_order_release);
         }
        } scopedTransitionSnapshot(snapshot);

        auto renderAndAssert = [&](DummyWindow& targetWindow) {
         Expect(targetWindow.PrepareRenderSurface(),
             "GUI integration test window closed unexpectedly while rendering the grouped slide transition case.");

         GLState state{};
         SaveGLState(&state);
         RenderMode(&targetMode, state, surface.width, surface.height, false, false);
         glFinish();

         if (runMode == TestRunMode::Automated) {
             std::vector<MirrorConfig> activeMirrors;
             std::vector<ImageConfig> unusedImages;
             std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
             std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
             CollectActiveElementsForMode(g_config, kTargetModeId, false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                              unusedBrowserOverlays, surface.width, surface.height);

             Expect(activeMirrors.size() == 2,
                 "Expected both grouped mirrors to resolve for the grouped slide transition regression test.");
             Expect(activeMirrors[0].name == leftMirror.name,
                 "Expected the grouped slide regression to preserve the first mirror ordering.");
             Expect(activeMirrors[1].name == rightMirror.name,
                 "Expected the grouped slide regression to preserve the second mirror ordering.");

             const ExpectedMirrorRect expectedLeftRect = ComputeExpectedMirrorRect(activeMirrors[0], surface.width, surface.height,
                                                     toX, toY, targetMode.width, targetMode.height);
             const ExpectedMirrorRect expectedRightRect = ComputeExpectedMirrorRect(activeMirrors[1], surface.width, surface.height,
                                                      toX, toY, targetMode.width, targetMode.height);
                 const Color expectedRightColor{ 0.0f, 0.0f, 1.0f, 1.0f };
                 struct ColorSpan {
                  int start = -1;
                  int end = -1;
                 };

                 auto findHorizontalSpan = [&](const Color& expectedColor, int scanY, const std::string& label) {
                  ColorSpan span;
                  for (int x = 0; x < surface.width; ++x) {
                      if (IsColorNear(ReadFramebufferPixelColor(x, scanY, surface.height), expectedColor)) {
                       if (span.start < 0) {
                        span.start = x;
                       }
                       span.end = x;
                      } else if (span.start >= 0) {
                       break;
                      }
                  }

                  Expect(span.start >= 0 && span.end >= span.start,
                      "Expected to find a visible horizontal color span for " + label + ".");
                  return span;
                 };

                 auto findVerticalSpan = [&](const Color& expectedColor, int scanX, const std::string& label) {
                  ColorSpan span;
                  for (int y = 0; y < surface.height; ++y) {
                      if (IsColorNear(ReadFramebufferPixelColor(scanX, y, surface.height), expectedColor)) {
                       if (span.start < 0) {
                        span.start = y;
                       }
                       span.end = y;
                      } else if (span.start >= 0) {
                       break;
                      }
                  }

                  Expect(span.start >= 0 && span.end >= span.start,
                      "Expected to find a visible vertical color span for " + label + ".");
                  return span;
                 };

                 const int scanY = expectedLeftRect.y + expectedLeftRect.height / 2;
                 const ColorSpan leftHorizontalSpan = findHorizontalSpan(kExpectedMirrorRenderGreen, scanY, leftMirror.name);
                 const ColorSpan rightHorizontalSpan = findHorizontalSpan(expectedRightColor, scanY, rightMirror.name);
                 const int leftCenterX = leftHorizontalSpan.start + (leftHorizontalSpan.end - leftHorizontalSpan.start) / 2;
                 const int rightCenterX = rightHorizontalSpan.start + (rightHorizontalSpan.end - rightHorizontalSpan.start) / 2;
                 const ColorSpan leftVerticalSpan = findVerticalSpan(kExpectedMirrorRenderGreen, leftCenterX, leftMirror.name);
                 const ColorSpan rightVerticalSpan = findVerticalSpan(expectedRightColor, rightCenterX, rightMirror.name);

                 const ExpectedMirrorRect actualLeftRect{
                  leftMirror.name,
                  leftHorizontalSpan.start,
                  leftVerticalSpan.start,
                  leftHorizontalSpan.end - leftHorizontalSpan.start + 1,
                  leftVerticalSpan.end - leftVerticalSpan.start + 1,
                 };
                 const ExpectedMirrorRect actualRightRect{
                  rightMirror.name,
                  rightHorizontalSpan.start,
                  rightVerticalSpan.start,
                  rightHorizontalSpan.end - rightHorizontalSpan.start + 1,
                  rightVerticalSpan.end - rightVerticalSpan.start + 1,
                 };

                 Expect(std::abs(actualLeftRect.y - expectedLeftRect.y) <= 2,
                     "Expected the left grouped mirror to keep its target Y position during slide-in.");
                 Expect(std::abs(actualRightRect.y - expectedRightRect.y) <= 2,
                     "Expected the right grouped mirror to keep its target Y position during slide-in.");
                 Expect(std::abs(actualLeftRect.width - expectedLeftRect.width) <= 2,
                     "Expected the left grouped mirror width to stay stable during slide-in.");
                 Expect(std::abs(actualRightRect.width - expectedRightRect.width) <= 2,
                     "Expected the right grouped mirror width to stay stable during slide-in.");
                 Expect(std::abs(actualLeftRect.height - expectedLeftRect.height) <= 2,
                     "Expected the left grouped mirror height to stay stable during slide-in.");
                 Expect(std::abs(actualRightRect.height - expectedRightRect.height) <= 2,
                     "Expected the right grouped mirror height to stay stable during slide-in.");

             const int leftDeltaX = actualLeftRect.x - expectedLeftRect.x;
             const int rightDeltaX = actualRightRect.x - expectedRightRect.x;
             Expect(leftDeltaX < -10,
                 "Expected the left grouped mirror to still be sliding in from off-screen at mid-transition.");
             Expect(rightDeltaX < -10,
                 "Expected the right grouped mirror to still be sliding in from off-screen at mid-transition.");
             Expect(std::abs(leftDeltaX - rightDeltaX) <= 2,
                 "Expected grouped mirrors to share the same slide translation during a mode transition.");

             const int actualSpacing = actualRightRect.x - actualLeftRect.x;
             const int expectedSpacing = expectedRightRect.x - expectedLeftRect.x;
             Expect(std::abs(actualSpacing - expectedSpacing) <= 2,
                 "Expected grouped mirrors to preserve their relative X spacing while the group slides in.");
         }
        };

        if (runMode == TestRunMode::Visual) {
         RunVisualLoop(window, "mode-mirror-group-slide-unit-transition",
                 [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
        } else {
         renderAndAssert(window);
        }

        CleanupBrowserOverlayCache();
        CleanupWindowOverlayCache();
        CleanupGPUResources();
        CleanupShaders();
    }

// During the bounces of a transition, fps-limited mirrors have to follow the game like the other mirrors do.
void RunModeMirrorTransitionPlacementTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_mirror_transition_placement"));

    MirrorConfig mirror = MakeMirrorRenderTestConfig("Transition Mirror", 20, 12, "topLeftViewport", 30, 20, 4.0f);
    mirror.fps = 1;

    ModeConfig mode;
    mode.id = "Transition Target";
    mode.width = mode.manualWidth = 1000;
    mode.height = mode.manualHeight = 600;
    mode.sources = { { ModeSourceType::Mirror, mirror.name } };
    ModeConfig source;
    source.id = "Transition Source";
    source.width = source.manualWidth = 600;
    source.height = source.manualHeight = 400;

    g_config.defaultMode = mode.id;
    g_config.mirrors = { mirror };
    g_config.modes = { mode, source };
    g_configLoaded.store(true, std::memory_order_release);
    PublishConfigSnapshot();
    InitializeMirrorRenderTestResources();

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    ScopedTexture2D sourceTexture(mode.width, mode.height, MakeSolidRgbaPixels(mode.width, mode.height, 0, 255, 0));
    g_cachedGameTextureId.store(sourceTexture.id(), std::memory_order_release);

    ViewportTransitionSnapshot snapshot;
    snapshot.active = snapshot.isBounceTransition = true;
    snapshot.fromModeId = source.id;
    snapshot.toModeId = mode.id;
    snapshot.fromWidth = source.width;
    snapshot.fromHeight = source.height;
    snapshot.fromX = GetCenteredAxisOffset(surface.width, source.width);
    snapshot.fromY = GetCenteredAxisOffset(surface.height, source.height);
    snapshot.toWidth = mode.width;
    snapshot.toHeight = mode.height;
    snapshot.toX = GetCenteredAxisOffset(surface.width, mode.width);
    snapshot.toY = GetCenteredAxisOffset(surface.height, mode.height);
    snapshot.fromNativeWidth = snapshot.toNativeWidth = surface.width;
    snapshot.fromNativeHeight = snapshot.toNativeHeight = surface.height;
    snapshot.gameTransition = GameTransitionType::Bounce;
    snapshot.overlayTransition = OverlayTransitionType::Cut;
    snapshot.backgroundTransition = BackgroundTransitionType::Cut;
    snapshot.progress = 0.9f;
    snapshot.moveProgress = 1.0f; // the bounces after the movement

    struct MirrorSpan { int x = -1, width = 0; };
    // Returns where the mirror is on a frame that uses its cache and on one that does not.
    auto findMirror = [&](bool oldTransitions) {
        g_config.modes.front().oldMirrorTransitions = oldTransitions;
        PublishConfigSnapshot();
        std::vector<MirrorSpan> frames;
        {
            std::unique_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
            g_mirrorInstances[mirror.name].lastUpdateTime = {}; // the first frame captures the mirror
        }
        // The mirror is not captured again after the last change of the game's size.
        for (int width : { 900, 900, 800 }) {
            snapshot.currentWidth = width;
            snapshot.currentHeight = width / 2;
            snapshot.currentX = GetCenteredAxisOffset(surface.width, snapshot.currentWidth);
            snapshot.currentY = GetCenteredAxisOffset(surface.height, snapshot.currentHeight);
            g_viewportTransitionSnapshots[0] = g_viewportTransitionSnapshots[1] = snapshot;
            Expect(window.PrepareRenderSurface(), "The test window closed unexpectedly.");
            GLState state{};
            SaveGLState(&state);
            RenderMode(&g_config.modes.front(), state, mode.width, mode.height, false, false);
            glFinish();

            std::vector<unsigned char> pixels(static_cast<size_t>(surface.width) * surface.height * 4);
            glReadPixels(0, 0, surface.width, surface.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            int left = surface.width, right = -1;
            for (int i = 0; i < surface.width * surface.height; ++i) {
                const unsigned char* p = &pixels[static_cast<size_t>(i) * 4];
                if (p[0] >= 20 || p[1] <= 235 || p[2] >= 20) { continue; }
                left = (std::min)(left, i % surface.width);
                right = (std::max)(right, i % surface.width);
            }
            frames.push_back(right < 0 ? MirrorSpan{} : MirrorSpan{ left, right - left + 1 });
        }
        std::shared_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
        const auto& cache = g_mirrorInstances[mirror.name].cachedRenderState;
        Expect(cache.isValid && cache.finalW == 900 && cache.outputRelativeTo == g_config.mirrors.front().output.relativeTo,
               "Only the first frame should capture the mirror.");
        return std::pair{ frames[1], frames[2] };
    };
    const int oldX = findMirror(true).second.x;
    const int newX = findMirror(false).second.x;

    // Mirrors that ignore relative stretching keep their size on both kinds of frames.
    std::string stretchErrors;
    g_config.modes.front().relativeStretching = g_config.modes.front().mirrorsIgnoreStretching = true;
    for (const char* anchor : { "topLeftViewport", "topLeftScreen" }) {
        g_config.mirrors.front().output.relativeTo = anchor;
        for (const bool oldTransitions : { true, false }) {
            const auto [cached, uncached] = findMirror(oldTransitions);
            if (cached.width != 80 || uncached.width != 80) {
                stretchErrors += std::string(" ") + anchor + (oldTransitions ? " (old): " : ": ") + std::to_string(cached.width) + " and " +
                                 std::to_string(uncached.width) + ".";
            }
        }
    }

    g_viewportTransitionSnapshots[0] = g_viewportTransitionSnapshots[1] = ViewportTransitionSnapshot{};
    g_cachedGameTextureId.store(0, std::memory_order_release);
    CleanupGPUResources();

    const std::string found = " Found it at " + std::to_string(oldX) + " and " + std::to_string(newX) + ".";
    Expect(oldX == snapshot.toX + 30, "An unedited setup should keep where its fps-limited mirrors are during the bounces." + found);
    Expect(newX == snapshot.currentX + 30, "An fps-limited mirror should follow the game during the bounces." + found);
    Expect(stretchErrors.empty(), "A mirror that ignores stretching should stay 80 pixels wide during the bounces." + stretchErrors);
}

void RunModeRemovedItemsFreeTexturesTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_removed_items_free_textures"));

    MirrorConfig mirror = MakeMirrorRenderTestConfig("Before", 20, 12, "topLeftScreen", 0, 0, 2.0f);
    ModeConfig mode;
    mode.id = "Removed Items";
    mode.width = mode.manualWidth = kWindowWidth;
    mode.height = mode.manualHeight = kWindowHeight;
    mode.background.selectedMode = "image";
    mode.background.image = "background.png";
    mode.sources = { { ModeSourceType::Mirror, mirror.name } };

    g_config.defaultMode = mode.id;
    g_config.mirrors = { mirror };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);
    PublishConfigSnapshot();
    InitializeMirrorRenderTestResources();
    SetRenderBackendForTests(RenderBackend::OpenGL);

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    ScopedTexture2D sourceTexture(surface.width, surface.height, MakeSolidRgbaPixels(surface.width, surface.height, 0, 255, 0));
    g_cachedGameTextureId.store(sourceTexture.id(), std::memory_order_release);

    auto render = [&]() {
        PublishConfigSnapshot();
        for (int frame = 0; frame < 2; ++frame) {
            Expect(window.PrepareRenderSurface(), "The test window closed unexpectedly.");
            GLState state{};
            SaveGLState(&state);
            RenderMode(&g_config.modes.front(), state, surface.width, surface.height, false, false);
        }
    };
    auto addBackground = [](const std::string& modeId) {
        GLuint texture = 0;
        glGenTextures(1, &texture);
        std::lock_guard<std::mutex> lock(g_backgroundTexturesMutex);
        g_backgroundTextures[modeId].textureId = texture;
    };
    auto hasBackground = [](const std::string& modeId) {
        std::lock_guard<std::mutex> lock(g_backgroundTexturesMutex);
        return g_backgroundTextures.contains(modeId);
    };
    auto hasMirror = [](const std::string& name) {
        std::shared_lock<std::shared_mutex> lock(g_mirrorInstancesMutex);
        return g_mirrorInstances.contains(name);
    };

    render();
    const size_t oneMirror = GetMirrorCaptureResourceCountForTests();
    Expect(hasMirror("Before") && oneMirror > 0, "The mirror should have textures after it is drawn.");

    addBackground(mode.id);
    addBackground("Deleted Mode");
    g_config.mirrors.front().name = "After";
    g_config.modes.front().sources = { { ModeSourceType::Mirror, "After" } };
    render();
    Expect(!hasMirror("Before") && hasMirror("After") && GetMirrorCaptureResourceCountForTests() == oneMirror,
           "A renamed mirror should not leave textures under its old name.");
    Expect(hasBackground(mode.id) && !hasBackground("Deleted Mode"), "Only the background of a deleted mode should be freed.");

    {
        std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
        DecodedImageData removed{};
        removed.type = DecodedImageData::Type::Background;
        removed.id = mode.id;
        g_decodedImagesQueue.push_back(removed);
    }
    ProcessPendingDecodedImages();
    Expect(!hasBackground(mode.id), "A background whose picture cannot be loaded should be removed.");

    g_config.mirrors.clear();
    g_config.modes.front().sources.clear();
    render();
    Expect(!hasMirror("After") && GetMirrorCaptureResourceCountForTests() == 0, "A deleted mirror should free its textures.");

    Expect(IsImageWithinTextureLimit(16384, 16384, 16384) && !IsImageWithinTextureLimit(16385, 10, 16384) &&
               !IsImageWithinTextureLimit(10, 16385, 16384),
           "A picture that is larger than the graphics card allows should be skipped.");

    g_cachedGameTextureId.store(0, std::memory_order_release);
    CleanupGPUResources();
    SetRenderBackendForTests(RenderBackend::Unknown);
}

void RunModeBorderCornerLimitTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("mode_border_corner_limit"));
    ResetOverlayRenderTestResources();

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    auto drawBorder = [&](int radius, bool oldCorners) {
        Expect(window.PrepareRenderSurface(), "The test window closed unexpectedly.");
        RenderGameBorder(200, 200, 100, 100, 20, radius, { 1.0f, 0.0f, 0.0f, 1.0f }, surface.width, surface.height, oldCorners);
        glFinish();
        std::vector<unsigned char> pixels(160 * 160 * 4);
        glReadPixels(170, surface.height - 330, 160, 160, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        return pixels;
    };
    Expect(drawBorder(500, false) == drawBorder(50, false), "A corner radius should end at half the size of the framed area.");
    Expect(drawBorder(500, true) == drawBorder(70, true), "An unedited border should keep its old corner limit.");
    Expect(drawBorder(500, true) != drawBorder(500, false), "The old corner limit should differ for a radius that is too large.");
    Expect(drawBorder(30, true) == drawBorder(30, false), "A radius that fits should look the same with both corner limits.");
    CleanupGPUResources();
}

void RunModeWindowOverlayRenderTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_window_overlay_render");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Window Overlay Render Mode";
    constexpr char kOverlayName[] = "Window Overlay Render";
    constexpr int kOverlayX = 48;
    constexpr int kOverlayY = 64;

    WindowOverlayConfig overlay;
    overlay.name = kOverlayName;
    overlay.x = kOverlayX;
    overlay.y = kOverlayY;
    overlay.scale = 16.0f;
    overlay.relativeTo = "topLeftScreen";
    overlay.opacity = 1.0f;
    overlay.onlyOnMyScreen = false;
    overlay.pixelatedScaling = true;
    overlay.background.enabled = false;
    overlay.border.enabled = false;

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::WindowOverlay, kOverlayName } };

    g_config.defaultMode = kModeId;
    g_config.windowOverlays = { overlay };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    ResetOverlayRenderTestResources();
    Expect(StageWindowOverlayTestFrame(overlay, MakeSolidRgbaPixels(2, 2, 255, 64, 32), 2, 2),
           "Failed to stage synthetic window overlay pixels for integration testing.");

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front());
        if (runMode == TestRunMode::Automated) {
            ExpectFramebufferPixelColorNear(kOverlayX + 12, kOverlayY + 12, GetCachedWindowHeight(),
                                            { 1.0f, 64.0f / 255.0f, 32.0f / 255.0f, 1.0f },
                                            "Expected the mode-assigned window overlay to render its staged texture color.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-window-overlay-render", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeBrowserOverlayRenderTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_browser_overlay_render");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Browser Overlay Render Mode";
    constexpr char kOverlayName[] = "Browser Overlay Render";
    constexpr int kOverlayX = 132;
    constexpr int kOverlayY = 96;

    BrowserOverlayConfig overlay;
    overlay.name = kOverlayName;
    overlay.url = "https://example.com/render-test";
    overlay.browserWidth = 2;
    overlay.browserHeight = 2;
    overlay.x = kOverlayX;
    overlay.y = kOverlayY;
    overlay.scale = 18.0f;
    overlay.relativeTo = "topLeftScreen";
    overlay.opacity = 1.0f;
    overlay.onlyOnMyScreen = false;
    overlay.pixelatedScaling = true;
    overlay.background.enabled = false;
    overlay.border.enabled = false;

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::BrowserOverlay, kOverlayName } };

    g_config.defaultMode = kModeId;
    g_config.browserOverlays = { overlay };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    ResetOverlayRenderTestResources();
    Expect(StageBrowserOverlayTestFrame(overlay, MakeSolidRgbaPixels(2, 2, 32, 192, 96), 2, 2),
           "Failed to stage synthetic browser overlay pixels for integration testing.");

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front());
        if (runMode == TestRunMode::Automated) {
            ExpectFramebufferPixelColorNear(kOverlayX + 12, kOverlayY + 12, GetCachedWindowHeight(),
                                            { 32.0f / 255.0f, 192.0f / 255.0f, 96.0f / 255.0f, 1.0f },
                                            "Expected the mode-assigned browser overlay to render its staged texture color.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-browser-overlay-render", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeWindowOverlayRenderResetsBlendEquationTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_window_overlay_render_resets_blend_equation");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Window Overlay Hostile Blend Mode";
    constexpr char kOverlayName[] = "Window Overlay Hostile Blend";
    constexpr int kOverlayX = 88;
    constexpr int kOverlayY = 120;

    WindowOverlayConfig overlay;
    overlay.name = kOverlayName;
    overlay.x = kOverlayX;
    overlay.y = kOverlayY;
    overlay.scale = 20.0f;
    overlay.relativeTo = "topLeftScreen";
    overlay.opacity = 1.0f;
    overlay.onlyOnMyScreen = false;
    overlay.pixelatedScaling = true;
    overlay.background.enabled = false;
    overlay.border.enabled = false;

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::WindowOverlay, kOverlayName } };

    g_config.defaultMode = kModeId;
    g_config.windowOverlays = { overlay };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    ResetOverlayRenderTestResources();
    Expect(StageWindowOverlayTestFrame(overlay, MakeSolidRgbaPixels(2, 2, 255, 64, 32), 2, 2),
           "Failed to stage hostile-blend window overlay pixels for integration testing.");

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);

        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front());
        if (runMode == TestRunMode::Automated) {
            ExpectFramebufferPixelColorNear(kOverlayX + 12, kOverlayY + 12, GetCachedWindowHeight(),
                                            { 1.0f, 64.0f / 255.0f, 32.0f / 255.0f, 1.0f },
                                            "Expected the overlay pass to reset hostile blend equations before drawing overlays.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-window-overlay-render-resets-blend-equation",
                      [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeWindowOverlayRenderUnbindsSamplerTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    if (!(GLEW_VERSION_3_3 || GLEW_ARB_sampler_objects)) {
        std::cout << "SKIP (no sampler object support)" << std::endl;
        return;
    }

    const std::filesystem::path root = PrepareCaseDirectory("mode_window_overlay_render_unbinds_sampler");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Window Overlay Hostile Sampler Mode";
    constexpr char kOverlayName[] = "Window Overlay Hostile Sampler";
    constexpr int kOverlayX = 104;
    constexpr int kOverlayY = 136;

    WindowOverlayConfig overlay;
    overlay.name = kOverlayName;
    overlay.x = kOverlayX;
    overlay.y = kOverlayY;
    overlay.scale = 20.0f;
    overlay.relativeTo = "topLeftScreen";
    overlay.opacity = 1.0f;
    overlay.onlyOnMyScreen = false;
    overlay.pixelatedScaling = true;
    overlay.background.enabled = false;
    overlay.border.enabled = false;

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::WindowOverlay, kOverlayName } };

    g_config.defaultMode = kModeId;
    g_config.windowOverlays = { overlay };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    ResetOverlayRenderTestResources();
    Expect(StageWindowOverlayTestFrame(overlay, MakeSolidRgbaPixels(2, 2, 255, 64, 32), 2, 2),
           "Failed to stage hostile-sampler window overlay pixels for integration testing.");

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        GLuint hostileSampler = 0;
        glGenSamplers(1, &hostileSampler);
        Expect(hostileSampler != 0, "Failed to create a hostile sampler object for integration testing.");

        glSamplerParameteri(hostileSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glSamplerParameteri(hostileSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindSampler(0, hostileSampler);

        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front());

        glBindSampler(0, 0);
        glDeleteSamplers(1, &hostileSampler);

        if (runMode == TestRunMode::Automated) {
            ExpectFramebufferPixelColorNear(kOverlayX + 12, kOverlayY + 12, GetCachedWindowHeight(),
                                            { 1.0f, 64.0f / 255.0f, 32.0f / 255.0f, 1.0f },
                                            "Expected the overlay pass to unbind hostile sampler objects before sampling textures.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-window-overlay-render-unbinds-sampler",
                      [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeImageOverlayRenderPngTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_image_overlay_render_png");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Image Overlay Render PNG Mode";
    constexpr char kImageName[] = "PNG Overlay Render";
    constexpr char kMirrorName[] = "PNG Overlay Mirror";
    constexpr int kImageX = 84;
    constexpr int kImageY = 72;

    const std::filesystem::path relativeFixturePath = std::filesystem::path("fixtures") / "render-fixture.png";
    WriteEmbeddedFixtureToDisk(root, relativeFixturePath, kEmbeddedPngFixtureBase64);

    ImageConfig image = MakeTopLeftImageRenderTestConfig(kImageName, relativeFixturePath.generic_string(), kImageX, kImageY, 20.0f);

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::Mirror, kMirrorName }, { ModeSourceType::Image, kImageName } };

    MirrorConfig mirror = MakeMirrorRenderTestConfig(kMirrorName, 1, 1, "bottomRightScreen", 0, 0, 1.0f);

    g_config.defaultMode = kModeId;
    g_config.mirrors = { mirror };
    g_config.images = { image };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    LoadImageFixtureForRenderTest(window, image);
    ScopedTexture2D sourceTexture(1, 1, MakeSolidRgbaPixels(1, 1, 0, 0, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), sourceTexture.id());
        if (runMode == TestRunMode::Automated) {
            ExpectFramebufferPixelColorNear(kImageX + 10, kImageY + 10, GetCachedWindowHeight(), kExpectedPngFixtureColor,
                                            "Expected the PNG image overlay fixture to render its decoded texture color.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-image-overlay-render-png", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunModeImageOverlayRenderMpegTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_image_overlay_render_mpeg");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Image Overlay Render MPEG Mode";
    constexpr char kImageName[] = "MPEG Overlay Render";
    constexpr char kMirrorName[] = "MPEG Overlay Mirror";
    constexpr int kImageX = 156;
    constexpr int kImageY = 118;

    const std::filesystem::path relativeFixturePath = std::filesystem::path("fixtures") / "render-fixture.mpg";
    WriteEmbeddedFixtureToDisk(root, relativeFixturePath, kEmbeddedMpegFixtureBase64);

    ImageConfig image = MakeTopLeftImageRenderTestConfig(kImageName, relativeFixturePath.generic_string(), kImageX, kImageY, 12.0f);

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;
    mode.sources = { { ModeSourceType::Mirror, kMirrorName }, { ModeSourceType::Image, kImageName } };

    MirrorConfig mirror = MakeMirrorRenderTestConfig(kMirrorName, 1, 1, "bottomRightScreen", 0, 0, 1.0f);

    g_config.defaultMode = kModeId;
    g_config.mirrors = { mirror };
    g_config.images = { image };
    g_config.modes = { mode };
    g_configLoaded.store(true, std::memory_order_release);

    LoadImageFixtureForRenderTest(window, image);
    ScopedTexture2D sourceTexture(1, 1, MakeSolidRgbaPixels(1, 1, 0, 0, 0));

    auto renderAndAssert = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), sourceTexture.id());
        if (runMode == TestRunMode::Automated) {
            ExpectFramebufferPixelChannelDominance(kImageX + 8, kImageY + 8, GetCachedWindowHeight(), 0, 0.35f, 0.10f,
                                                   "Expected the first MPEG fixture frame to remain red-dominant.");

            Sleep(650);

            RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), sourceTexture.id());
            ExpectFramebufferPixelChannelDominance(kImageX + 8, kImageY + 8, GetCachedWindowHeight(), 2, 0.35f, 0.10f,
                                                   "Expected the MPEG fixture playback to advance to a blue-dominant frame.");
        }
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-image-overlay-render-mpeg", [&](DummyWindow& visualWindow) { renderAndAssert(visualWindow); });
    } else {
        renderAndAssert(window);
    }

    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunVideoOddSizeEdgesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("video_odd_size_edges");
    const std::filesystem::path path = root / "odd.mpg";
    const std::vector<unsigned char> fixture = DecodeBase64(kEmbeddedMpegFixtureBase64);
    std::string video(fixture.begin(), fixture.end());
    // The fixture is one 16x16 block, so other sizes only change its headers.
    const std::string size16("\0\0\1\xB3\x01\x00\x10", 7);
    const std::string size15("\0\0\1\xB3\x00\xF0\x0F", 7);
    for (size_t at = 0; (at = video.find(size16, at)) != std::string::npos; ++at) { video.replace(at, size15.size(), size15); }
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(video.data(), static_cast<std::streamsize>(video.size()));

    VideoProbeResult result;
    Expect(ProbeMpegVideoFile(Narrow(path.wstring()), result) && result.width == 15 && result.height == 15,
           "Expected a 15x15 video: " + result.error);
    for (int i = 0; i < 15 * 15; ++i) {
        const std::uint8_t* pixel = &result.firstFrameRgba[static_cast<size_t>(i) * 4];
        Expect(pixel[0] > 150 && pixel[1] < 90 && pixel[2] < 90 && pixel[3] == 255,
               "Expected a red pixel at " + std::to_string(i % 15) + "," + std::to_string(i / 15) + ".");
    }
}

void RunModeNinjabrainOverlayRenderTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("mode_ninjabrain_overlay_render");
    ResetGlobalTestState(root);

    constexpr char kModeId[] = "Ninjabrain Overlay Render Mode";

    ModeConfig mode;
    mode.id = kModeId;
    mode.width = kWindowWidth;
    mode.height = kWindowHeight;
    mode.manualWidth = kWindowWidth;
    mode.manualHeight = kWindowHeight;

    g_config.defaultMode = kModeId;
    g_config.modes = { mode };
    g_ninjabrainOverlayVisible.store(true, std::memory_order_release);

    auto& nb = g_config.ninjabrainOverlay;
    nb.enabled = true;
    nb.allowedModes = { kModeId };
    nb.relativeTo = "topLeftScreen";
    nb.x = 48;
    nb.y = 40;
    nb.overlayScale = 0.72f;
    nb.overlayOpacity = 1.0f;
    nb.bgEnabled = true;
    nb.bgOpacity = 1.0f;
    nb.showThrowDetails = true;
    nb.staticColumnWidths = true;
    nb.shownPredictions = 5;
    nb.onlyOnMyScreen = false;
    nb.onlyOnObs = false;

    g_configLoaded.store(true, std::memory_order_release);
    PublishConfigSnapshot();

    NinjabrainData data;
    data.resultType = "TRIANGULATION";
    data.validPrediction = true;
    data.predictionCount = 5;
    data.eyeCount = 2;
    data.hasPlayerPos = true;
    data.playerX = 50.33;
    data.playerZ = 319.07;
    data.playerHorizontalAngle = 20.72;

    data.predictions[0] = { -46, 148, 0.601, 2202.0 };
    data.predictions[1] = { -32, 111, 0.399, 1569.0 };
    data.predictions[2] = { -49, 156, 0.0, 2339.0 };
    data.predictions[3] = { -35, 119, 0.0, 1706.0 };
    data.predictions[4] = { -43, 140, 0.0, 2065.0 };

    data.predictionAngles[0] = { 20.26, -106.8, true };
    data.predictionAngles[1] = { 20.07, -106.9, true };
    data.predictionAngles[2] = { 20.27, -106.7, true };
    data.predictionAngles[3] = { 20.11, -106.9, true };
    data.predictionAngles[4] = { 20.24, -106.8, true };

    data.throws[0].xInOverworld = 50.33;
    data.throws[0].zInOverworld = 319.07;
    data.throws[0].hasPosition = true;
    data.throws[0].angle = 20.97;
    data.throws[0].angleWithoutCorrection = 20.72;
    data.throws[0].correction = 0.25;
    data.throws[0].error = -0.0032;
    data.throws[0].correctionIncrements = 2;
    data.throws[0].hasCorrectionIncrements = true;
    data.throws[0].type = "NORMAL";

    data.throws[1].xInOverworld = 59.91;
    data.throws[1].zInOverworld = 470.84;
    data.throws[1].hasPosition = true;
    data.throws[1].angle = 21.34;
    data.throws[1].angleWithoutCorrection = 21.09;
    data.throws[1].correction = -0.25;
    data.throws[1].error = 0.0015;
    data.throws[1].correctionIncrements = -2;
    data.throws[1].hasCorrectionIncrements = true;
    data.throws[1].type = "NORMAL";

    data.lastAngle = data.throws[1].angle;
    data.prevAngle = data.throws[0].angle;
    data.hasAngleChange = true;
    data.lastAngleWithoutCorrection = data.throws[1].angleWithoutCorrection;
    data.lastCorrection = data.throws[1].correction;
    data.lastThrowError = data.throws[1].error;
    data.hasCorrection = true;
    data.hasThrowError = true;
    data.hasNetherAngle = true;
    data.netherAngle = data.throws[1].angle;
    data.netherAngleDiff = data.throws[1].angle - data.throws[0].angle;
    data.strongholdX = data.predictions[0].chunkX * 16 + 4;
    data.strongholdZ = data.predictions[0].chunkZ * 16 + 4;
    data.distance = data.predictions[0].overworldDistance;
    data.certainty = data.predictions[0].certainty;

    data.informationMessageCount = 2;
    data.informationMessages[0].severity = "WARNING";
    data.informationMessages[0].type = "MISMEASURE";
    data.informationMessages[0].message =
        "Detected unusually large errors, you probably mismeasured or your standard deviation is too low.";
    data.informationMessages[1].severity = "INFO";
    data.informationMessages[1].type = "NEXT_THROW_DIRECTION";
    data.informationMessages[1].message =
        "Go left 1 blocks, or right 1 blocks, for ~95% certainty after next measurement.";

    PublishNinjabrainData(data);

        auto configSnapshot = GetConfigSnapshot();
        Expect(configSnapshot != nullptr, "Expected the Ninjabrain render fixture to publish a config snapshot.");
        Expect(configSnapshot->ninjabrainOverlay.enabled,
            "Expected the published Ninjabrain overlay config snapshot to stay enabled.");
        Expect(configSnapshot->ninjabrainOverlay.allowedModes.size() == 1 &&
             configSnapshot->ninjabrainOverlay.allowedModes.front() == kModeId,
            "Expected the published Ninjabrain overlay config snapshot to keep its allowed mode.");

        auto dataSnapshot = GetNinjabrainDataSnapshot();
        Expect(dataSnapshot != nullptr, "Expected the Ninjabrain render fixture to publish a data snapshot.");
        Expect(dataSnapshot->validPrediction && dataSnapshot->resultType == "TRIANGULATION",
            "Expected the published Ninjabrain render fixture data to contain triangulation results.");
        Expect(dataSnapshot->lastUpdateTime != std::chrono::steady_clock::time_point{},
            "Expected the published Ninjabrain render fixture data to record a freshness timestamp.");
        if (const char* renderFailure = GetNinjabrainOverlayRenderEligibilityFailureForIntegrationTest(kModeId)) {
            Expect(false, std::string("Expected the Ninjabrain render fixture to be eligible for rendering, but it was blocked: ") +
                              renderFailure);
        }

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    const int sampleX = nb.x + 24;
    const int sampleY = nb.y + 24;

    auto renderAndSample = [&](DummyWindow& targetWindow) {
        RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front());
        glFinish();
        return ReadFramebufferPixelColor(sampleX, sampleY, surface.height);
    };

    auto renderWithoutOverlayAndSample = [&](DummyWindow& targetWindow) {
        const bool rendered = RenderModeOverlayFrame(targetWindow, g_config, g_config.modes.front(), 0, false, false);
        Expect(!rendered, "Expected stale Ninjabrain overlay data to skip overlay rendering.");
        glFinish();
        return ReadFramebufferPixelColor(sampleX, sampleY, surface.height);
    };

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "mode-ninjabrain-overlay-render", [&](DummyWindow& visualWindow) {
            (void)renderAndSample(visualWindow);
            visualWindow.PresentSurface();
        });
    } else {
        const Color sample = renderAndSample(window);
        Expect(!IsColorNear(sample, kExpectedRenderSurfaceClear),
               "Expected the NinjaBrain overlay preview fixture to draw an opaque panel into the test surface.");

        nb.hideIfStale = true;
        nb.hideIfStaleDelaySeconds = 5;
        PublishConfigSnapshot();

        NinjabrainData staleData = data;
        staleData.lastUpdateTime = std::chrono::steady_clock::now() - std::chrono::seconds(nb.hideIfStaleDelaySeconds + 1);
        PublishNinjabrainData(std::move(staleData));

        const Color staleSample = renderWithoutOverlayAndSample(window);
        Expect(IsColorNear(staleSample, kExpectedRenderSurfaceClear),
               "Expected the Ninjabrain overlay preview fixture to hide when its data is stale.");

        nb.hideIfStale = false;
        PublishConfigSnapshot();
        (void)renderAndSample(window);
        Expect(IsNinjabrainOverlayGrabbableForIntegrationTest(), "A Ninjabrain overlay that is drawn should be grabbable.");
        nb.enabled = false;
        PublishConfigSnapshot();
        GLState state{};
        SaveGLState(&state);
        RenderMode(&g_config.modes.front(), state, surface.width, surface.height, false, false);
        Expect(!IsNinjabrainOverlayGrabbableForIntegrationTest(), "A Ninjabrain overlay that is gone should not be grabbable.");
    }

    PublishNinjabrainData(NinjabrainData{});
    CleanupBrowserOverlayCache();
    CleanupWindowOverlayCache();
    CleanupGPUResources();
    CleanupShaders();
}

void RunRenderNinjabrainInformationMessageTranslationSpansTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    struct RestoreEnglishTranslation {
        ~RestoreEnglishTranslation() {
            if (!LoadTranslation("en")) {
                std::cerr << "WARN: Failed to reload embedded English translations after the Ninjabrain information-message translation test." << std::endl;
            }
        }
    } restoreEnglishTranslation;

    Expect(LoadTranslation("zh_CN"), "Expected embedded zh_CN translations to load for the Ninjabrain information-message translation test.");

    NinjabrainInformationMessage combinedCertaintyMessage;
    combinedCertaintyMessage.severity = "INFO";
    combinedCertaintyMessage.type = "COMBINED_CERTAINTY";
    combinedCertaintyMessage.message =
        "Nether coords (-221, 223) have <span style=\"color:#00CE29;\">+84.3%</span> chance to hit the stronghold (it is between the top 2 offsets).";

    const NinjabrainFormattedInformationMessage formattedCombinedCertainty =
        FormatNinjabrainInformationMessage(combinedCertaintyMessage);
    Expect(
        formattedCombinedCertainty.plainText == "下界坐标 (-221, 223) 有 +84.3% 的概率命中要塞（这在最大的两个偏移点之间）。",
        "Expected the combined-certainty information message to translate through the overlay formatter while preserving the span text.");
    Expect(formattedCombinedCertainty.runs.size() >= 3,
           "Expected the combined-certainty information message formatter to split the translated text into multiple styled runs.");

    bool foundGreenCertaintyRun = false;
    for (const NinjabrainInformationTextRun& run : formattedCombinedCertainty.runs) {
        if (!run.hasColor || run.text != "+84.3%") {
            continue;
        }

        foundGreenCertaintyRun = run.colorRgb == 0x00CE29;
        if (foundGreenCertaintyRun) {
            break;
        }
    }
    Expect(foundGreenCertaintyRun,
           "Expected the translated combined-certainty information message to preserve the original green span color.");

    NinjabrainInformationMessage nextThrowMessage;
    nextThrowMessage.severity = "INFO";
    nextThrowMessage.type = "NEXT_THROW_DIRECTION";
    nextThrowMessage.message = "Go left 1 blocks, or right 3 blocks, for ~95% certainty after next measurement.";

    const NinjabrainFormattedInformationMessage formattedNextThrow =
        FormatNinjabrainInformationMessage(nextThrowMessage);
    Expect(
        formattedNextThrow.plainText == "向左 1 个方块，或者向右 3 个方块，在下次测量时将有 ~95% 的准确性。",
        "Expected the next-throw information message to translate through the overlay formatter.");
    Expect(formattedNextThrow.runs.size() == 1 && !formattedNextThrow.runs[0].hasColor,
           "Expected the next-throw information message to remain a single unstyled run after translation.");
}

void RunGlStateRestoresPixelStoreTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    struct PixelStoreValues {
        GLint packRowLength;
        GLint packAlignment;
        GLint unpackRowLength;
        GLint unpackSkipPixels;
        GLint unpackSkipRows;
        GLint unpackAlignment;
    };
    auto apply = [](const PixelStoreValues& values) {
        glPixelStorei(GL_PACK_ROW_LENGTH, values.packRowLength);
        glPixelStorei(GL_PACK_ALIGNMENT, values.packAlignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, values.unpackRowLength);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, values.unpackSkipPixels);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, values.unpackSkipRows);
        glPixelStorei(GL_UNPACK_ALIGNMENT, values.unpackAlignment);
    };
    auto read = []() {
        PixelStoreValues values{};
        glGetIntegerv(GL_PACK_ROW_LENGTH, &values.packRowLength);
        glGetIntegerv(GL_PACK_ALIGNMENT, &values.packAlignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &values.unpackRowLength);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &values.unpackSkipPixels);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &values.unpackSkipRows);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &values.unpackAlignment);
        return values;
    };

    const PixelStoreValues gameValues{ 7, 8, 128, 3, 5, 2 };
    const PixelStoreValues scrambledValues{ 0, 1, 0, 0, 0, 4 };

    apply(gameValues);
    GLState saved{};
    SaveGLState(&saved);
    apply(scrambledValues);
    RestoreGLState(saved);
    const PixelStoreValues restored = read();
    apply(PixelStoreValues{ 0, 4, 0, 0, 0, 4 });

    Expect(restored.packRowLength == gameValues.packRowLength, "Expected RestoreGLState to restore GL_PACK_ROW_LENGTH.");
    Expect(restored.packAlignment == gameValues.packAlignment, "Expected RestoreGLState to restore GL_PACK_ALIGNMENT.");
    Expect(restored.unpackRowLength == gameValues.unpackRowLength, "Expected RestoreGLState to restore GL_UNPACK_ROW_LENGTH.");
    Expect(restored.unpackSkipPixels == gameValues.unpackSkipPixels, "Expected RestoreGLState to restore GL_UNPACK_SKIP_PIXELS.");
    Expect(restored.unpackSkipRows == gameValues.unpackSkipRows, "Expected RestoreGLState to restore GL_UNPACK_SKIP_ROWS.");
    Expect(restored.unpackAlignment == gameValues.unpackAlignment, "Expected RestoreGLState to restore GL_UNPACK_ALIGNMENT.");
}

void RunTextureGridRestoresStateTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    InitializeGPUResources();
    const bool previousGlInitialized = g_glInitialized.exchange(true);

    GLuint textures[2] = {};
    glGenTextures(2, textures);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glDisable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_SRC_COLOR, GL_DST_ALPHA, GL_ZERO);

    const auto readState = []() {
        std::array<GLint, 8> state{};
        glGetIntegerv(GL_ACTIVE_TEXTURE, &state[0]);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &state[1]);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &state[2]);
        glActiveTexture(state[0]);
        glGetIntegerv(GL_BLEND_SRC_RGB, &state[3]);
        glGetIntegerv(GL_BLEND_DST_RGB, &state[4]);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &state[5]);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &state[6]);
        state[7] = glIsEnabled(GL_BLEND);
        return state;
    };
    const auto before = readState();
    RenderTextureGridOverlay(true, 64, 32);
    const auto afterGrid = readState();
    RenderTextureGridOverlay(true, 63, 31);
    const auto afterEmptyGrid = readState();

    glActiveTexture(GL_TEXTURE0);
    glDeleteTextures(2, textures);
    g_glInitialized.store(previousGlInitialized);
    Expect(afterGrid == before, "The texture grid should restore texture bindings and blending.");
    Expect(afterEmptyGrid == before, "The texture grid should restore texture bindings when it has no texture to show.");
}

void RunScopedUnpackStateTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    constexpr GLint kGameRowLength = 128;
    constexpr GLint kGameSkipPixels = 3;
    constexpr GLint kGameSkipRows = 5;
    constexpr GLint kGameAlignment = 1;
    constexpr GLint kScopedAlignment = 4;

    auto readUnpack = [](GLint (&values)[4]) {
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &values[0]);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &values[1]);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &values[2]);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &values[3]);
    };

    glPixelStorei(GL_UNPACK_ROW_LENGTH, kGameRowLength);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, kGameSkipPixels);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, kGameSkipRows);
    glPixelStorei(GL_UNPACK_ALIGNMENT, kGameAlignment);

    GLint inside[4] = {};
    {
        gloverlay::ScopedUnpackState scoped(kScopedAlignment);
        readUnpack(inside);
    }
    GLint after[4] = {};
    readUnpack(after);

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, kScopedAlignment);

    Expect(inside[0] == 0 && inside[1] == 0 && inside[2] == 0, "Expected ScopedUnpackState to clear row length and skip values while in scope.");
    Expect(inside[3] == kScopedAlignment, "Expected ScopedUnpackState to apply the requested alignment while in scope.");
    Expect(after[0] == kGameRowLength && after[1] == kGameSkipPixels && after[2] == kGameSkipRows,
           "Expected ScopedUnpackState to restore row length and skip values on scope exit.");
    Expect(after[3] == kGameAlignment, "Expected ScopedUnpackState to restore the unpack alignment on scope exit.");
}

void RunGlCursorLoadKeepsTextureBindingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    const std::filesystem::path root = PrepareCaseDirectory("gl_cursor_load_keeps_texture_binding");
    ResetGlobalTestState(root);

    ScopedTexture2D gameTexture(1, 1, MakeSolidRgbaPixels(1, 1, 0, 0, 0));
    glBindTexture(GL_TEXTURE_2D, gameTexture.id());
    const std::filesystem::path cursorPath = root / "test.cur";
    WriteTestCursorFile(cursorPath);
    const CursorTextures::CursorData* cursor = CursorTextures::LoadOrFindCursor(cursorPath.wstring(), false, 32);
    GLint bound = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    const bool loaded = cursor && cursor->texture != 0;
    glBindTexture(GL_TEXTURE_2D, 0);
    CursorTextures::Cleanup();

    Expect(loaded, "Expected the test cursor to load as an OpenGL texture.");
    Expect(bound == static_cast<GLint>(gameTexture.id()), "Loading a cursor should leave the game's texture bound.");
}

void RunScopedStateUnbindsSamplerTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    if (!(GLEW_VERSION_3_3 || GLEW_ARB_sampler_objects)) { std::cout << "SKIP (no sampler object support)" << std::endl; return; }

    GLuint gameSampler = 0;
    glGenSamplers(1, &gameSampler);
    glBindSampler(0, gameSampler);

    GLint inside = -1, after = -1;
    {
        gloverlay::ScopedState scoped;
        glGetIntegerv(GL_SAMPLER_BINDING, &inside);
    }
    glGetIntegerv(GL_SAMPLER_BINDING, &after);
    glBindSampler(0, 0);
    glDeleteSamplers(1, &gameSampler);

    Expect(inside == 0, "Expected ScopedState to unbind the game's sampler from the texture unit it draws with.");
    Expect(after == static_cast<GLint>(gameSampler), "Expected ScopedState to restore the game's sampler on scope exit.");
}

void RunModeWindowOverlayHitTestMatchesRenderTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_window_overlay_hit_test_matches_render"));

    WindowOverlayConfig stretched;
    stretched.name = "Stretched";
    stretched.x = 10;
    stretched.y = 10;
    stretched.relativeTo = "topLeftViewport";
    stretched.separateScale = true;
    stretched.scaleX = 2.0f;
    stretched.scaleY = 1.0f;
    stretched.enableInteraction = true;

    WindowOverlayConfig screen;
    screen.name = "Screen";
    screen.x = 20;
    screen.y = 500;
    screen.relativeTo = "topLeftScreen";
    screen.enableInteraction = true;

    ModeConfig mode;
    mode.id = "Hit Test";
    mode.width = 400;
    mode.height = 300;
    mode.stretch.enabled = true;
    mode.stretch.x = 100;
    mode.stretch.y = 50;
    mode.stretch.width = 800;
    mode.stretch.height = 300;
    mode.relativeStretching = true;
    mode.sources = { { ModeSourceType::WindowOverlay, stretched.name }, { ModeSourceType::WindowOverlay, screen.name } };

    g_config.defaultMode = mode.id;
    g_config.windowOverlays = { stretched, screen };
    g_config.modes = { mode };
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = mode.id;
        g_modeIdBuffers[0] = mode.id;
        g_modeIdBuffers[1] = mode.id;
    }
    PublishConfigSnapshot();

    for (const auto& overlay : g_config.windowOverlays) {
        WindowOverlayPixelFrame frame;
        Expect(StageWindowOverlayTestFrame(overlay, MakeSolidRgbaPixels(200, 100, 255, 64, 32), 200, 100) &&
                   AcquireWindowOverlayPixelFrame(overlay, frame),
               "Failed to stage a window overlay frame for the hit test.");
    }

    // Drawn at 110,60 and 200*2 (scale) *2 (stretch) = 800 pixels wide, 100 pixels tall.
    Expect(GetWindowOverlayAtPoint(110 + 799, 60 + 99, kWindowWidth, kWindowHeight) == stretched.name,
           "The far corner of a stretched window overlay should be clickable.");
    Expect(GetWindowOverlayAtPoint(110 + 800, 60 + 99, kWindowWidth, kWindowHeight).empty(),
           "A point beside the window overlay should not hit it.");
    int x = 0, y = 0;
    Expect(TranslateToWindowOverlayCoords(stretched.name, 110 + 400, 60 + 50, kWindowWidth, kWindowHeight, x, y) && x == 100 && y == 50,
           "The middle of a stretched window overlay should map to the middle of the window.");

    Expect(GetWindowOverlayAtPoint(20, 500, kWindowWidth, kWindowHeight) == screen.name,
           "A window overlay anchored to the top left of the screen should be clickable where it is drawn.");
    Expect(TranslateToWindowOverlayCoords(screen.name, 25, 507, kWindowWidth, kWindowHeight, x, y) && x == 5 && y == 7,
           "Clicks on a screen-anchored window overlay should map to the pixel under the cursor.");

    CleanupWindowOverlayCache();
}

void RunModeWindowOverlayFollowsConfigTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_window_overlay_follows_config"));

    auto makeOverlay = [](const char* name, const char* title) {
        WindowOverlayConfig overlay;
        overlay.name = name;
        overlay.windowTitle = title;
        return overlay;
    };
    auto getEntry = [](const char* name) {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto it = g_windowOverlayCache.find(name);
        return it != g_windowOverlayCache.end() ? it->second : nullptr;
    };

    Config first;
    first.windowOverlays = { makeOverlay("Kept", "Kept Title"), makeOverlay("Changed", "Old Title"), makeOverlay("Removed", "Removed Title") };
    ReconcileWindowOverlays(first);
    const auto kept = getEntry("Kept");
    Expect(kept && getEntry("Changed") && getEntry("Removed"), "Each configured window overlay should get a cache entry.");

    Config second;
    second.windowOverlays = { makeOverlay("Kept", "Kept Title"), makeOverlay("Changed", "New Title"), makeOverlay("Added", "Added Title") };
    second.windowOverlays[0].fps = 7;
    ReconcileWindowOverlays(second);
    Expect(getEntry("Kept") == kept && kept->fps.load() == 7, "An unchanged window overlay should keep its capture and take the new FPS.");
    Expect(getEntry("Changed") && getEntry("Changed")->windowTitle == "New Title", "A window overlay should follow its new window title.");
    Expect(getEntry("Added") && getEntry("Added")->windowTitle == "Added Title", "A new window overlay should be captured without a restart.");
    Expect(!getEntry("Removed"), "A removed window overlay should stop being captured.");

    CleanupWindowOverlayCache();
}

void RunModeWindowOverlayCaptureScheduleTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    using namespace std::chrono_literals;

    // One second of a capture thread whose captures each take this long.
    const auto countCaptures = [](int fps, std::chrono::microseconds captureTime) {
        const std::chrono::microseconds interval(1000000 / fps);
        const auto start = std::chrono::steady_clock::time_point{} + 1h;
        auto now = start;
        auto lastCapture = start;
        int captures = 0;
        while (now < start + 1s) {
            if (now - lastCapture >= interval) {
                lastCapture = GetScheduledWindowCaptureTime(lastCapture, now, interval);
                now += captureTime;
                ++captures;
            }
            now += GetWindowCapturePause(now, lastCapture + interval);
        }
        return captures;
    };
    for (const int fps : { 10, 30, 45, 60 }) {
        const int captures = countCaptures(fps, 5ms);
        Expect(std::abs(captures - fps) <= 1,
               "Expected about " + std::to_string(fps) + " captures in a second, got " + std::to_string(captures) + ".");
    }
    // Too slow for 60 FPS: the thread still sleeps between captures and does not try to catch up.
    Expect(countCaptures(60, 40ms) <= 23, "Slow captures should leave the capture thread time to sleep.");

    Expect(!IsWindowCaptureTooLarge(3840, 2160) && !IsWindowCaptureTooLarge(5120, 2880), "Common window sizes should be captured.");
    Expect(IsWindowCaptureTooLarge(7680, 4320) && IsWindowCaptureTooLarge(40000, 40000), "Windows over the capture limit should be skipped.");
}

void RunModeWindowOverlayRetriesMissingBuffersTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_window_overlay_retries_missing_buffers"));

    // Windows of this process are not captured, so this uses the desktop.
    const HWND target = GetDesktopWindow();
    RECT client{};
    Expect(GetClientRect(target, &client) && client.right > 0 && client.bottom > 0, "Failed to get the size of the desktop.");
    if (IsWindowCaptureTooLarge(client.right, client.bottom)) { std::cout << "SKIP (desktop too large to capture)" << std::endl; return; }

    WindowOverlayConfig overlay;
    overlay.name = "Desktop";
    overlay.captureMethod = "BitBlt";
    overlay.forceUpdate = false;

    // The state after there was not enough memory for the buffers.
    WindowOverlayCacheEntry entry;
    entry.targetWindow.store(reinterpret_cast<platform::ForeignWindowId>(target));
    entry.capturer = CreateWindowCapturerWithoutBufferForTest(client.right, client.bottom);
    entry.writeBuffer->width = client.right;
    entry.writeBuffer->height = client.bottom;

    Expect(CaptureWindowContent(entry, overlay) && entry.hasNewFrame.load() && entry.readyBuffer->pixelData,
           "The window should be captured again once there is enough memory.");
}

void RunModeWindowOverlayBusyTargetTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    using namespace std::chrono_literals;
    ResetGlobalTestState(PrepareCaseDirectory("mode_window_overlay_busy_target"));
    ImmDisableIME(static_cast<DWORD>(-1)); // Its thread could start while this program exits, which crashes.

    // The window of another program that is busy, so it does not handle its messages.
    std::atomic<HWND> busyWindow{ nullptr };
    std::atomic<bool> release{ false };
    std::atomic<int> wheelMessages{ 0 };
    std::thread busyThread([&] {
        HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 40, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&wheelMessages));
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(+[](HWND window, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (message == WM_MOUSEWHEEL) { ++*reinterpret_cast<std::atomic<int>*>(GetWindowLongPtrW(window, GWLP_USERDATA)); }
            if (message == WM_CLOSE) { PostQuitMessage(0); }
            return DefWindowProcW(window, message, wParam, lParam);
        }));
        busyWindow.store(hwnd);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!release.load() && std::chrono::steady_clock::now() < deadline) { std::this_thread::sleep_for(1ms); }
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) { DispatchMessageW(&message); }
        DestroyWindow(hwnd);
    });
    while (!busyWindow.load()) { std::this_thread::sleep_for(1ms); }

    WindowOverlayConfig overlay;
    overlay.name = "Busy";
    g_config.windowOverlays = { overlay };
    PublishConfigSnapshot();
    ReconcileWindowOverlays(g_config);
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        g_windowOverlayCache.at(overlay.name)->targetWindow.store(reinterpret_cast<platform::ForeignWindowId>(busyWindow.load()));
    }
    FocusWindowOverlay(overlay.name);

    const Win32Message wheelMessage{ nullptr, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0 };
    InputEvent wheel;
    wheel.type = InputEventType::Scroll;
    wheel.native = &wheelMessage;
    const auto start = std::chrono::steady_clock::now();
    const bool forwarded = ForwardMouseToWindowOverlay(wheel, 10, 10, kWindowWidth, kWindowHeight);
    const auto wheelTime = std::chrono::steady_clock::now() - start;
    const bool respondingWhileBusy = IsWindowResponding(busyWindow.load());
    release.store(true);
    const bool respondingAfterwards = IsWindowResponding(busyWindow.load());

    UnfocusWindowOverlay();
    CleanupWindowOverlayCache();
    SendMessageW(busyWindow.load(), WM_CLOSE, 0, 0);
    busyThread.join();

    Expect(forwarded && wheelTime < 1s, "Scrolling over a busy program should not make the game wait for it.");
    Expect(wheelMessages.load() == 1, "The program should get the scroll once it is no longer busy.");
    Expect(!respondingWhileBusy, "A program that does not handle its messages should be reported, so it is not captured.");
    Expect(respondingAfterwards, "A program that handles its messages again should be captured again.");
}

void RunModeWindowOverlayForwardsKeysOnceTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_window_overlay_forwards_keys_once"));
    ImmDisableIME(static_cast<DWORD>(-1)); // Its thread could start while this program exits, which crashes.

    HWND edit = CreateWindowExW(0, L"EDIT", L"abcdef", WS_POPUP, 0, 0, 100, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Expect(edit != nullptr, "Failed to create a text field.");
    WindowOverlayConfig overlay;
    overlay.name = "Text";
    g_config.windowOverlays = { overlay };
    PublishConfigSnapshot();
    ReconcileWindowOverlays(g_config);
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        g_windowOverlayCache.at(overlay.name)->targetWindow.store(reinterpret_cast<platform::ForeignWindowId>(edit));
    }
    FocusWindowOverlay(overlay.name);
    SendMessageW(edit, EM_SETSEL, 6, 6);

    const LPARAM scanCode = static_cast<LPARAM>(MapVirtualKeyW(VK_BACK, MAPVK_VK_TO_VSC)) << 16;
    const auto forwardKey = [](InputEventType type, UINT uMsg, LPARAM lParam) {
        const Win32Message native{ nullptr, uMsg, VK_BACK, lParam };
        InputEvent event;
        event.type = type;
        event.key = event.rawKey = Key::Backspace;
        event.native = &native;
        ForwardKeyboardToWindowOverlay(event);
    };
    forwardKey(InputEventType::KeyDown, WM_KEYDOWN, 1 | scanCode);
    forwardKey(InputEventType::KeyUp, WM_KEYUP, 0xC0000001 | scanCode);
    InputEvent escape;
    escape.rawKey = escape.key = Key::Escape;
    escape.altContext = true;
    const Win32Message harmless{ nullptr, WM_NULL, 0, 0 }; // A real Alt+Escape could switch windows.
    escape.native = &harmless;
    const bool altEscapeForwarded = ForwardKeyboardToWindowOverlay(escape) && IsWindowOverlayFocused();
    escape.altContext = false;
    const bool escapeEndsFocus = ForwardKeyboardToWindowOverlay(escape) && !IsWindowOverlayFocused();
    MSG message;
    while (PeekMessageW(&message, edit, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    wchar_t text[16] = {};
    GetWindowTextW(edit, text, static_cast<int>(std::size(text)));

    UnfocusWindowOverlay();
    CleanupWindowOverlayCache();
    DestroyWindow(edit);
    Expect(altEscapeForwarded && escapeEndsFocus, "Only Escape without Alt should end the interaction.");
    Expect(std::wstring(text) == L"abcde", "One Backspace should delete one character, got: " + Narrow(text));
}

void RunModeImageSizeUnknownUntilLoadedTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("mode_image_size_unknown_until_loaded"));

    ImageConfig image;
    image.name = "Image Size Unknown Until Loaded";
    image.relativeSizing = false;
    image.scale = 0.5f;

    int width = 0, height = 0;
    Expect(!CalculateImageDimensions(image, width, height), "The size of an image that is not loaded should be reported as unknown.");

    {
        std::lock_guard<std::mutex> lock(g_userImagesMutex);
        UserImageInstance& instance = g_userImages[image.name];
        instance.textureId = 1;
        instance.width = 320;
        instance.height = 200;
    }
    const bool known = CalculateImageDimensions(image, width, height);
    {
        std::lock_guard<std::mutex> lock(g_userImagesMutex);
        g_userImages.erase(image.name);
    }
    Expect(known && width == 160 && height == 100, "The size of a loaded image should be known.");
}

void RunVirtualCameraTimestampTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    constexpr uint64_t kSixtyHours = 60ull * 3600;
    for (uint64_t frequency : { 10000000ull, 24000000ull, 3000000000ull }) {
        Expect(CounterToVirtualCameraTimestamp(kSixtyHours * frequency + frequency / 2, frequency) == kSixtyHours * 10000000ull + 5000000ull,
               "Virtual camera timestamps should stay right after days of uptime.");
    }
}

void RunEditorCornerDragTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    // The corner across from the dragged one stays put for every anchor. The renderers count offsets from the right and bottom differently.
    for (RenderBackend backend : { RenderBackend::OpenGL, RenderBackend::Vulkan }) {
        SetRenderBackendForTests(backend);
        const char* anchors[] = { "topLeftScreen",    "topRightScreen",    "bottomLeftScreen",    "bottomRightScreen",   "centerScreen",
                                  "topLeftViewport",  "topRightViewport",  "bottomLeftViewport",  "bottomRightViewport", "centerViewport" };
        for (const char* anchor : anchors) {
            for (int corner = 0; corner < 4; ++corner) {
                auto place = [&](int x, int y, int w, int h) {
                    int left, top;
                    if (backend == RenderBackend::Vulkan) {
                        GetRelativeCoords(anchor, x, y, w, h, 1000, 700, left, top);
                    } else {
                        GetRelativeCoordsForImageWithViewport(anchor, x, y, w, h, 0, 0, 1000, 700, 1000, 700, left, top);
                    }
                    return ScreenRect{ left, top, left + w, top + h };
                };
                auto fixedCorner = [&](const ScreenRect& r) {
                    return ScreenPoint{ (corner == 0 || corner == 2) ? r.right : r.left, corner < 2 ? r.bottom : r.top };
                };
                int x = 40, y = 30;
                const ScreenPoint before = fixedCorner(place(x, y, 101, 60));
                PinOverlayCorner(anchor, place(x, y, 150, 91), corner, before, x, y);
                const ScreenPoint after = fixedCorner(place(x, y, 150, 91));
                Expect(before.x == after.x && before.y == after.y,
                       std::string("Resizing should keep the opposite corner in place for ") + anchor + ".");
            }
        }
    }
    SetRenderBackendForTests(RenderBackend::Unknown);

    auto expectCrop = [](const ResolvedCrop& crop, int top, int bottom, int left, int right, const char* message) {
        Expect(crop.top == top && crop.bottom == bottom && crop.left == left && crop.right == right, message);
    };
    const ResolvedCrop edges{ 10, 20, 30, 40 };
    expectCrop(DragCropCorner(edges, 0, 5, 6, false, false, 200, 100), 16, 20, 35, 40, "The top left corner should move the top and left edge.");
    expectCrop(DragCropCorner(edges, 3, -5, -6, false, false, 200, 100), 10, 26, 30, 45, "The bottom right corner should move the bottom and right edge.");
    expectCrop(DragCropCorner(edges, 0, 5000, 5000, false, false, 200, 100), 79, 20, 159, 40, "A crop should leave at least one pixel.");
    expectCrop(DragCropCorner(edges, 3, 5000, 5000, false, false, 200, 100), 10, 0, 30, 0, "A crop edge should stop at the picture's edge.");
    expectCrop(DragCropCorner(edges, 1, 0, 0, false, false, 50, 25), 10, 20, 30, 40, "A click without a drag should change nothing.");
    // With a crop to a size, right and bottom hold the size that is kept.
    expectCrop(DragCropCorner(edges, 3, 7, 8, true, true, 200, 100), 10, 28, 30, 47, "Dragging the right edge out should keep more of the picture.");
    expectCrop(DragCropCorner(edges, 0, 7, 8, true, true, 200, 100), 18, 12, 37, 33, "Dragging the left edge in should keep the right edge in place.");
    expectCrop(DragCropCorner(edges, 3, 5000, 5000, true, true, 200, 100), 10, 90, 30, 170, "A crop to a size should stop at the picture's edge.");

    ExpectFloatNear(ResizeRelativeImageScale(0.02f, 1.0f), 0.02f, "Clicking the corner of a small image should not make it bigger.");
    ExpectFloatNear(ResizeRelativeImageScale(0.02f, 0.1f), 0.02f, "A small image should not shrink further.");
    ExpectFloatNear(ResizeRelativeImageScale(1.0f, 0.001f), 0.05f, "An image should not shrink below the usual limit.");

    ImageConfig unsized;
    unsized.width = unsized.height = 0;
    Expect(!RestoreImageAspectRatio(unsized, 320, 200) && unsized.width == 0 && unsized.height == 0,
           "An image without a saved size should keep having none.");
    ImageConfig sized;
    sized.width = 640;
    sized.height = 200;
    Expect(RestoreImageAspectRatio(sized, 320, 200) && sized.width == 480 && sized.height == 300,
           "An image should get the shape of its picture again.");
}

void RunEditorMirrorDragTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const char* anchors[] = { "topLeftViewport", "bottomRightViewport", "centerViewport", "topRightScreen" };
    for (const char* anchor : anchors) {
        int dx = 0, dy = 0;
        ScreenDeltaToMirrorOutputDelta(anchor, 12, 8, dx, dy);
        int fromX, fromY, toX, toY;
        GetRelativeCoords(anchor, 40, 30, 60, 50, 1000, 700, fromX, fromY);
        GetRelativeCoords(anchor, 40 + dx, 30 + dy, 60, 50, 1000, 700, toX, toY);
        Expect(toX - fromX == 12 && toY - fromY == 8, std::string("A dragged mirror should follow the mouse for ") + anchor + ".");
    }
}

void RunEditorSelectionPanelPositionTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    constexpr int kPanelW = 220, kPanelH = 120, kScreenW = 1000, kScreenH = 700;
    const ScreenRect overlays[] = { { 100, 100, 300, 200 }, { 700, 100, 950, 200 }, { 50, 100, 950, 200 }, { 50, 500, 950, 690 }, { 100, 650, 300, 690 } };
    for (const ScreenRect& overlay : overlays) {
        const ScreenPoint pos = GetSelectionPanelPosition(overlay, kPanelW, kPanelH, kScreenW, kScreenH);
        Expect(pos.x >= 0 && pos.y >= 0 && pos.x + kPanelW <= kScreenW && pos.y + kPanelH <= kScreenH,
               "The info panel of a selected overlay should stay on the screen.");
        Expect(pos.x >= overlay.right + 16 || pos.x + kPanelW <= overlay.left - 16 || pos.y >= overlay.bottom + 16 ||
                   pos.y + kPanelH <= overlay.top - 16,
               "The info panel of a selected overlay should not cover its resize handles.");
    }
}

void RunModeMirrorCaptureZoneResizeTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    constexpr int kGameW = 1000, kGameH = 700;
    const char* anchors[] = { "topLeftViewport", "topRightViewport", "bottomLeftViewport", "bottomRightViewport", "centerViewport" };
    const ScreenPoint drags[] = { { 15, 9 }, { -15, -9 }, { 500, 500 }, { -500, -500 } };

    for (const char* anchor : anchors) {
        for (int corner = 0; corner < 4; ++corner) {
            for (const ScreenPoint& drag : drags) {
                MirrorCaptureConfig zone;
                zone.relativeTo = anchor;
                zone.x = 40;
                zone.y = 30;
                int width = 61, height = 40;
                int left, top;
                GetRelativeCoords(anchor, zone.x, zone.y, width, height, kGameW, kGameH, left, top);
                const bool dragRight = corner == 1 || corner == 3;
                const bool dragBottom = corner == 2 || corner == 3;
                const int fixedX = dragRight ? left : left + width;
                const int fixedY = dragBottom ? top : top + height;

                ResizeCaptureZone(zone, width, height, corner, drag.x, drag.y, kGameW, kGameH);

                GetRelativeCoords(anchor, zone.x, zone.y, width, height, kGameW, kGameH, left, top);
                Expect(width >= 4 && height >= 4 && fixedX == (dragRight ? left : left + width) && fixedY == (dragBottom ? top : top + height),
                       std::string("Resizing a capture zone should keep the opposite corner in place for ") + anchor + ".");
            }
        }
    }
}

void RunRenderNinjabrainTranslatedGlyphsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("render_ninjabrain_translated_glyphs"));
    PublishConfigSnapshot();

    struct RestoreEnglishTranslation {
        ~RestoreEnglishTranslation() {
            LoadTranslation("en");
            RequestDynamicGuiFontRefresh(true);
        }
    } restoreEnglishTranslation;

    Expect(LoadTranslation("zh_CN"), "Expected embedded zh_CN translations to load.");
    RequestDynamicGuiFontRefresh(true);
    Expect(window.BeginFrame(), "GUI integration test window closed unexpectedly while rebuilding fonts.");
    ImGui::EndFrame();

    const std::wstring text = Utf8ToWide(tr("ninjabrain.failed_line1"));
    ImFont* guiFont = ImGui::GetIO().FontDefault;
    ImFont* ninjabrainFont = GetNinjabrainFont();
    Expect(!text.empty() && guiFont && ninjabrainFont, "Expected the GUI and Ninjabrain fonts to load.");
    for (wchar_t c : text) {
        if (!guiFont->IsGlyphInFont(static_cast<ImWchar>(c))) { std::cout << "SKIP (no Chinese system font)" << std::endl; return; }
        Expect(ninjabrainFont->IsGlyphInFont(static_cast<ImWchar>(c)), "Translated Ninjabrain text should not render as question marks.");
    }
}

void RunRebindIndicatorFollowsProfileSwitchTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    const std::filesystem::path root = PrepareCaseDirectory("rebind_indicator_follows_profile_switch");
    ResetGlobalTestState(root);
    LoadConfig();
    WriteSolidBmpFixtureToDisk(root, "green.bmp", 640, 640, 32, 192, 96);
    WriteSolidBmpFixtureToDisk(root, "red.bmp", 640, 640, 192, 32, 32);

    g_config.keyRebinds.enabled = false;
    g_config.keyRebinds.indicatorMode = 2;
    g_config.keyRebinds.indicatorPosition = 1;
    g_config.keyRebinds.indicatorImageDisabled = "red.bmp";
    Expect(CreateNewProfile("Red"), "CreateNewProfile should create the second profile.");
    g_config.keyRebinds.indicatorImageDisabled = "green.bmp";
    InvalidateRebindIndicatorTexture();

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    auto renderAndSample = [&]() {
        Expect(window.PrepareRenderSurface(), "GUI integration test window closed unexpectedly.");
        RenderRebindIndicator();
        glFinish();
        return ReadFramebufferPixelColor(surface.width - surface.height / 4, surface.height / 4, surface.height);
    };
    const Color before = renderAndSample();
    SwitchProfile("Red");
    const Color after = renderAndSample();
    Expect(before.g > before.r, "The first profile's indicator image should be drawn.");
    Expect(after.r > after.g, "Switching profiles should load the new profile's indicator image.");
}

void RunRebindIndicatorRendersBelowSettingsGuiTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!g_hasModernGL) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    const std::filesystem::path root = PrepareCaseDirectory("rebind_indicator_renders_below_settings_gui");
    ResetGlobalTestState(root);

    LoadConfig();
    Expect(!g_configLoadFailed.load(std::memory_order_acquire),
        "Expected config load to succeed before rendering the rebind indicator below the settings GUI.");

    const std::filesystem::path relativeFixturePath = std::filesystem::path("fixtures") / "rebind-indicator-large.bmp";
    WriteSolidBmpFixtureToDisk(root, relativeFixturePath, 640, 640, 32, 192, 96);

    g_config.basicModeEnabled = false;
    g_config.keyRebinds.enabled = false;
    g_config.keyRebinds.indicatorPosition = 1;
    g_config.keyRebinds.indicatorImageEnabled.clear();
    g_config.keyRebinds.indicatorImageDisabled = relativeFixturePath.generic_string();
    g_configIsDirty.store(false, std::memory_order_release);

    const std::string inputsTab = tr("tabs.inputs");
    const std::string keyboardSubTab = tr("inputs.keyboard");

    const SurfaceSize surface = GetWindowClientSize(window.hwnd());
    const float guiScale = (std::max)(1.0f,
                                      std::round(((std::min)(surface.width / 1920.0f, surface.height / 1080.0f)) * 4.0f) / 4.0f);
    const int guiWidth = static_cast<int>(850.0f * guiScale);
    const int guiHeight = static_cast<int>(650.0f * guiScale);
    const int guiX = (surface.width - guiWidth) / 2;
    const int guiY = (surface.height - guiHeight) / 2;

    const float indicatorScale = static_cast<float>(surface.height) / 1080.0f;
    const int indicatorWidth = static_cast<int>(std::lround(640.0f * indicatorScale));
    const int indicatorHeight = static_cast<int>(std::lround(640.0f * indicatorScale));
    const int indicatorMargin = static_cast<int>(std::lround(10.0f * indicatorScale));
    const int indicatorX = surface.width - indicatorWidth - indicatorMargin;
    const int indicatorY = indicatorMargin;

    const int overlapLeft = (std::max)(guiX, indicatorX);
    const int overlapTop = (std::max)(guiY, indicatorY);
    const int overlapRight = (std::min)(guiX + guiWidth - 1, indicatorX + indicatorWidth - 1);
    const int overlapBottom = (std::min)(guiY + guiHeight - 1, indicatorY + indicatorHeight - 1);
    Expect(overlapLeft <= overlapRight && overlapTop <= overlapBottom,
           "Expected the large rebind indicator fixture to overlap the centered settings GUI.");

    const int sampleX = overlapLeft + (overlapRight - overlapLeft) / 2;
    const int sampleY = overlapTop + (overlapBottom - overlapTop) / 2;

    auto renderAndSample = [&](DummyWindow& targetWindow) {
        g_guiNeedsRecenter.store(true, std::memory_order_release);
        ScopedTabSelection scopedSelection(inputsTab.c_str(), keyboardSubTab.c_str());
        const ModeConfig& fullscreenMode = FindModeOrThrow("Fullscreen");
        RenderModeOverlayFrame(targetWindow, g_config, fullscreenMode, 0, true);
        glFinish();
        return ReadFramebufferPixelColor(sampleX, sampleY, surface.height);
    };

    if (runMode == TestRunMode::Visual) {
        g_config.keyRebinds.indicatorMode = 2;
        InvalidateRebindIndicatorTexture();
        RunVisualLoop(window, "rebind-indicator-renders-below-settings-gui",
                      [&](DummyWindow& visualWindow) {
                          (void)renderAndSample(visualWindow);
                          visualWindow.PresentSurface();
                      });
        return;
    }

    g_config.keyRebinds.indicatorMode = 0;
    InvalidateRebindIndicatorTexture();
    const Color baselineSample = renderAndSample(window);
    Expect(!IsColorNear(baselineSample, kExpectedRenderSurfaceClear),
           "Expected the sampled point to fall within the rendered settings GUI before drawing the rebind indicator overlay.");

    g_config.keyRebinds.indicatorMode = 2;
    InvalidateRebindIndicatorTexture();
    const Color overlaySample = renderAndSample(window);
    Expect(!IsColorNear(overlaySample, kExpectedPngFixtureColor),
            "Expected the overlapping sampled pixel to stay below the raw rebind indicator color once the settings GUI renders above it.");
        Expect(std::fabs(overlaySample.g - baselineSample.g) < 0.12f,
            "Expected the settings GUI to remain visually dominant over the rebind indicator at the overlapping sample point.");
}