// A config from a version that did not have the drawing fixes, with every setting that they change in use.
constexpr std::string_view kOldDrawingConfigToml = R"(configVersion = 5
defaultMode = "Old"

[eyezoom]
slideZoomIn = false

[keyRebinds]
indicatorMode = 1
indicatorPosition = 0

[cursorTrail]
enabled = true

[[mirror]]
name = "Old"
captureWidth = 40
captureHeight = 30
[mirror.border]
type = "Dynamic"
dynamicThickness = 2
[mirror.colors]
output = [255, 0, 0, 0]

[[image]]
name = "Old"
path = "C:/temp/old.png"
enableColorKey = true
colorKeys = [{ color = [255, 0, 255], sensitivity = 0.1 }, { color = [0, 255, 0], sensitivity = 0.1 }]
[image.border]
enabled = true
width = 6
radius = 12

[[windowOverlay]]
name = "Old"
[windowOverlay.border]
enabled = true
width = 6
radius = 12

[[browserOverlay]]
name = "Old"
url = "https://example.com"
enableColorKey = true
colorKeys = [{ color = [255, 0, 255], sensitivity = 0.1 }, { color = [0, 255, 0], sensitivity = 0.1 }]
[browserOverlay.border]
enabled = true
width = 6
radius = 12

[[mode]]
id = "Old"
width = 400
height = 300
relativeStretching = true
gameTransition = "Bounce"
[mode.border]
enabled = true
width = 6
radius = 12
[mode.background]
selectedMode = "gradient"
gradientAngle = 90
gradientStops = [{ color = [255, 0, 0], position = 0 }, { color = [0, 0, 255], position = 1 }]
)";

enum class DrawingBehavior { Fixed, Old };

void SetDrawingSettings(Config& config, bool old) {
    config.eyezoom.openGlAlwaysSlideZoomIn = old;
    config.keyRebinds.indicatorTopLeftAtBottomRight = old;
    config.cursorTrail.carryStampSpacing = !old;
    config.cursorTrail.linearFade = old;
    for (auto& mirror : config.mirrors) {
        mirror.clampCaptureToFrame = mirror.hideWhenOutputTransparent = mirror.border.vulkanUnpadded = old;
    }
    for (auto& image : config.images) {
        image.border.vulkanOldPlacement = image.border.openGlOldCorners = old;
        for (auto& key : image.colorKeys) { key.vulkanEncoded = old; }
    }
    for (auto& overlay : config.windowOverlays) { overlay.captureWindowFrame = overlay.border.vulkanOldPlacement = overlay.border.openGlOldCorners = old; }
    for (auto& overlay : config.browserOverlays) {
        overlay.border.vulkanOldPlacement = overlay.border.openGlOldCorners = old;
        for (auto& key : overlay.colorKeys) { key.vulkanEncoded = old; }
    }
    for (auto& mode : config.modes) {
        mode.mirrorsIgnoreStretching = mode.border.vulkanOldPlacement = mode.background.gradientFromTop = old;
        mode.oldMirrorTransitions = mode.border.openGlOldCorners = old;
    }
}

// Every setting that a drawing fix changed, and whether it still has its old behavior.
std::map<std::string, bool> GetOldDrawingSettings(const Config& config) {
    std::map<std::string, bool> old;
    old["eyezoom.slideZoomIn"] = config.eyezoom.openGlAlwaysSlideZoomIn;
    old["keyRebinds.indicatorPosition"] = config.keyRebinds.indicatorTopLeftAtBottomRight;
    old["cursorTrail.stampSpacingPx"] = !config.cursorTrail.carryStampSpacing;
    old["the cursor trail's look"] = config.cursorTrail.linearFade;
    for (const auto& mirror : config.mirrors) {
        old["captures at the frame's edge of mirror " + mirror.name] = mirror.clampCaptureToFrame;
        old["the output color of mirror " + mirror.name] = mirror.hideWhenOutputTransparent;
        old["the border of mirror " + mirror.name] = mirror.border.vulkanUnpadded;
    }
    auto addColorKeys = [&](const std::vector<ColorKeyConfig>& keys, const std::string& owner) {
        for (size_t i = 0; i < keys.size(); ++i) { old["color key " + std::to_string(i + 1) + " of " + owner] = keys[i].vulkanEncoded; }
    };
    for (const auto& image : config.images) {
        addColorKeys(image.colorKeys, "image " + image.name);
        old["the border of image " + image.name] = image.border.vulkanOldPlacement;
        old["the border corners of image " + image.name] = image.border.openGlOldCorners;
    }
    for (const auto& overlay : config.windowOverlays) {
        old["the capture of window overlay " + overlay.name] = overlay.captureWindowFrame;
        old["the border of window overlay " + overlay.name] = overlay.border.vulkanOldPlacement;
        old["the border corners of window overlay " + overlay.name] = overlay.border.openGlOldCorners;
    }
    for (const auto& overlay : config.browserOverlays) {
        addColorKeys(overlay.colorKeys, "browser overlay " + overlay.name);
        old["the border of browser overlay " + overlay.name] = overlay.border.vulkanOldPlacement;
        old["the border corners of browser overlay " + overlay.name] = overlay.border.openGlOldCorners;
    }
    for (const auto& mode : config.modes) {
        old["relative stretching in mode " + mode.id] = mode.mirrorsIgnoreStretching;
        old["the border of mode " + mode.id] = mode.border.vulkanOldPlacement;
        old["the border corners of mode " + mode.id] = mode.border.openGlOldCorners;
        old["mirrors during a transition to mode " + mode.id] = mode.oldMirrorTransitions;
        old["the gradient of mode " + mode.id] = mode.background.gradientFromTop;
    }
    return old;
}

void ExpectDrawingSettings(DrawingBehavior behavior, const std::string& context, const Config& config) {
    const bool old = behavior == DrawingBehavior::Old;
    for (const auto& [name, isOld] : GetOldDrawingSettings(config)) {
        // Loading adds the built-in modes that a config lacks, and those are new.
        if (old && name.find(" mode ") != std::string::npos && !name.ends_with(" mode Old")) { continue; }
        Expect(isOld == old, context + (old ? " should keep the old behavior of " : " should have the fix for ") + name + ".");
    }
}

void ExpectDrawingSettings(DrawingBehavior behavior, const std::string& context) { ExpectDrawingSettings(behavior, context, g_config); }

void RunConfigLoadOldDrawingSettingsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_old_drawing_settings", []() { WriteRawConfigTomlToDisk(kOldDrawingConfigToml); },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-old-drawing-settings");
                          Expect(g_config.mirrors.size() == 1 && g_config.images.size() == 1 && g_config.windowOverlays.size() == 1 &&
                                     g_config.browserOverlays.size() == 1,
                                 "Expected the old config to load its items.");
                          ExpectDrawingSettings(DrawingBehavior::Old, "An old config");
                          SaveAndReloadCurrentConfig();
                          ExpectDrawingSettings(DrawingBehavior::Old, "An old config that was saved and loaded again");

                          // Fixed values are saved too, or the settings in use would turn old again.
                          SetDrawingSettings(g_config, false);
                          SaveAndReloadCurrentConfig();
                          ExpectDrawingSettings(DrawingBehavior::Fixed, "An edited config that was saved and loaded again");
                      },
                      runMode);
}

void RunConfigLoadUnusedDrawingSettingsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_unused_drawing_settings",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 5
defaultMode = "Plain"

[eyezoom]
slideZoomIn = true

[keyRebinds]
indicatorMode = 1
indicatorPosition = 1

[cursorTrail]
enabled = false

[[mirror]]
name = "Plain"
captureWidth = 40
captureHeight = 30
[mirror.border]
type = "Dynamic"
dynamicThickness = 0
[mirror.colors]
output = [255, 0, 0]

[[image]]
name = "Plain"
[image.border]
enabled = false
width = 6
radius = 12

[[windowOverlay]]
name = "Plain"
captureMethod = "BitBlt"

[[browserOverlay]]
name = "Plain"

[[mode]]
id = "Plain"
width = 400
height = 300
relativeStretching = false
gameTransition = "Cut"
[mode.background]
selectedMode = "color"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-unused-drawing-settings");
                          // A capture can reach past the frame's edge in any game size, so this one is kept for every old mirror.
                          Expect(g_config.mirrors.size() == 1 && g_config.mirrors.front().clampCaptureToFrame,
                                 "Expected an old mirror to keep how it captures at the frame's edge.");
                          g_config.mirrors.front().clampCaptureToFrame = false;
                          ExpectDrawingSettings(DrawingBehavior::Fixed, "A setting that an old config does not use");
                      },
                      runMode);
}

void RunConfigLoadCursorTrailLookTest(TestRunMode runMode = TestRunMode::Automated) {
    struct Case {
        const char* toml;
        bool carryStampSpacing, linearFade;
    };
    const Case cases[] = {
        { "enabled = false", true, false },
        { "enabled = true", false, true },
        { "enabled = false\nstampSpacingPx = 9", false, false },
        { "enabled = false\nlifetimeMs = 777", true, true },
        { "enabled = true\ncarryStampSpacing = true\nlinearFade = false", true, false },
    };
    for (const Case& test : cases) {
        RunConfigLoadCase("config_load_cursor_trail_look",
                          [&]() { WriteRawConfigTomlToDisk(std::string("configVersion = 5\n[cursorTrail]\n") + test.toml + "\n"); },
                          [&]() {
                              ExpectConfigLoadSucceeded("config-load-cursor-trail-look");
                              Expect(g_config.cursorTrail.carryStampSpacing == test.carryStampSpacing &&
                                         g_config.cursorTrail.linearFade == test.linearFade,
                                     std::string("Wrong cursor trail behavior for a config with ") + test.toml + ".");
                          },
                          runMode);
    }
}

void RunConfigDefaultLoadTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const std::filesystem::path root = PrepareCaseDirectory("config_default_load");
    ResetGlobalTestState(root);

    LoadConfig();

    const std::filesystem::path configPath = root / "config.toml";
    Expect(std::filesystem::exists(configPath), "Expected LoadConfig to create config.toml when it is missing.");
    Expect(!g_configLoadFailed.load(std::memory_order_acquire), "Expected default config load to succeed.");
    Expect(g_configLoaded.load(std::memory_order_acquire), "Expected default config load to mark configuration as ready.");
    Expect(!g_config.modes.empty(), "Expected loaded config to contain at least one mode.");
    Expect(!g_config.hotkeys.empty(), "Expected loaded config to contain at least one hotkey.");
    Expect(!g_config.defaultMode.empty(), "Expected loaded config to have a default mode.");
    Expect(g_config.keyRebinds.indicatorMode == 0,
           "Expected default config load to leave the key rebind indicator disabled.");
        Expect(g_config.ninjabrainOverlay.relativeTo == "topLeftScreen",
            "Expected default config load to take the Ninjabrain overlay anchor from embedded default.toml.");
        Expect(g_config.ninjabrainOverlay.x == 0 && g_config.ninjabrainOverlay.y == 0,
            "Expected default config load to reset the Ninjabrain overlay position to the preset defaults.");
        Expect(g_config.ninjabrainOverlay.customFontPath == "fonts/OpenSans-Regular.ttf",
            "Expected default config load to use the bundled OpenSans Ninjabrain overlay font.");
        ExpectFloatNear(g_config.ninjabrainOverlay.overlayScale, 0.30000001192092896f,
                  "Expected default config load to apply the Ninjabrain Bot preset overlay scale.");
        Expect(!g_config.ninjabrainOverlay.onlyOnMyScreen && !g_config.ninjabrainOverlay.onlyOnObs,
            "Expected default config load to leave both Ninjabrain visibility filters disabled.");
        Expect(!g_config.ninjabrainOverlay.hideIfStale && g_config.ninjabrainOverlay.hideIfStaleDelaySeconds == 30,
            "Expected default config load to use the default stale-hide Ninjabrain settings.");

    // The embedded default.toml has no outputScaleAppliesInGroups keys, so its mirrors keep multiplying their own
    // scale by the group item % and the Preemptive Pie group keeps its size.
    const auto pieGroup = std::find_if(g_config.mirrorGroups.begin(), g_config.mirrorGroups.end(),
                                       [](const MirrorGroupConfig& group) { return group.name == "Preemptive Pie"; });
    Expect(pieGroup != g_config.mirrorGroups.end(), "Expected the default config to contain the Preemptive Pie mirror group.");
    if (pieGroup != g_config.mirrorGroups.end()) {
        for (const MirrorGroupItem& item : pieGroup->mirrors) {
            const auto mirror = std::find_if(g_config.mirrors.begin(), g_config.mirrors.end(),
                                             [&](const MirrorConfig& candidate) { return candidate.name == item.mirrorId; });
            if (mirror == g_config.mirrors.end()) continue;
            Expect(mirror->outputScaleAppliesInGroups, "Expected default mirrors to keep their output scale inside groups.");
            const MirrorConfig grouped = BuildGroupedMirrorConfig(*mirror, *pieGroup, item, kWindowWidth, kWindowHeight);
            if (item.mirrorId == "Pie") {
                ExpectFloatNear(grouped.output.scaleX, 0.76f, "Expected the default grouped Pie mirror to keep its X scale.");
                ExpectFloatNear(grouped.output.scaleY, 1.5f, "Expected the default grouped Pie mirror to keep its Y scale.");
            } else if (item.mirrorId == "blockentities left") {
                ExpectFloatNear(grouped.output.scaleX, 8.0f, "Expected the default grouped block entities mirror to keep its scale.");
            }
        }
    }

    ExpectDrawingSettings(DrawingBehavior::Fixed, "A new config");

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "config-default-load", &RenderInteractiveSettingsFrame);
    }
}

void RunConfigRoundtripTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip", []() {
        VerifyRichGlobalSettings();
        VerifyRichModes();
        VerifyRichMirrors();
        VerifyRichMirrorGroups();
        VerifyRichImages();
        VerifyRichWindowOverlays();
        VerifyRichBrowserOverlays();
        VerifyRichHotkeys();
        VerifyRichSensitivityHotkeys();
        VerifyRichCursorsAndEyeZoom();
        VerifyRichKeyRebindsAndAppearance();
        VerifyRichDebugSettings();
    }, runMode);
}

void RunConfigRoundtripGlobalSettingsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_global_settings", &VerifyRichGlobalSettings, runMode);
}

void RunConfigRoundtripModesTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_modes", &VerifyRichModes, runMode);
}

void RunConfigRoundtripMirrorsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_mirrors", &VerifyRichMirrors, runMode);
}

void RunConfigRoundtripMirrorGroupsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_mirror_groups", &VerifyRichMirrorGroups, runMode);
}

void RunConfigRoundtripImagesTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_images", &VerifyRichImages, runMode);
}

void RunConfigRoundtripWindowOverlaysTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_window_overlays", &VerifyRichWindowOverlays, runMode);
}

void RunConfigRoundtripBrowserOverlaysTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_browser_overlays", &VerifyRichBrowserOverlays, runMode);
}

void RunConfigRoundtripHotkeysTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_hotkeys", &VerifyRichHotkeys, runMode);
}

void RunConfigRoundtripSensitivityHotkeysTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_sensitivity_hotkeys", &VerifyRichSensitivityHotkeys, runMode);
}

void RunConfigRoundtripCursorsAndEyeZoomTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_cursors_eyezoom", &VerifyRichCursorsAndEyeZoom, runMode);
}

void RunConfigRoundtripKeyRebindsAndAppearanceTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_key_rebinds_appearance", &VerifyRichKeyRebindsAndAppearance, runMode);
}

void RunConfigRoundtripDebugSettingsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunRichConfigRoundtripCase("config_roundtrip_debug_settings", &VerifyRichDebugSettings, runMode);
}

void RunConfigLoadEmbeddedNinjabrainPresetsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const std::filesystem::path root = PrepareCaseDirectory("config_load_embedded_ninjabrain_presets");
    ResetGlobalTestState(root);

    const std::vector<NinjabrainPresetDefinition> presets = GetEmbeddedNinjabrainPresets();
    Expect(presets.size() == 2, "Expected two embedded Ninjabrain presets.");

    const auto findPreset = [&](const std::string& presetId) -> const NinjabrainPresetDefinition* {
     for (const NinjabrainPresetDefinition& preset : presets) {
         if (preset.id == presetId) {
          return &preset;
         }
     }
     return nullptr;
    };

    const NinjabrainPresetDefinition* compactPreset = findPreset("compact");
    const NinjabrainPresetDefinition* ninjabrainBotPreset = findPreset("ninjabrainbot");
    Expect(compactPreset != nullptr, "Expected the embedded compact preset to be available.");
    Expect(ninjabrainBotPreset != nullptr, "Expected the embedded Ninjabrain Bot preset to be available.");

    Expect(compactPreset->translationKey == "ninjabrain.preset_compact",
        "Expected the compact preset to carry its translation key.");
    Expect(compactPreset->preserveCurrentPlacement,
        "Expected the compact preset to preserve placement-specific runtime fields.");
    Expect(compactPreset->overlay.layoutStyle == "compact",
        "Expected the compact preset overlay to stay on the compact layout.");
    Expect(compactPreset->overlay.shownPredictions == 1,
        "Expected the compact preset to show a single prediction row.");
    Expect(compactPreset->overlay.columns.size() == 5,
        "Expected the compact preset to define the current five-column layout.");
    Expect(!compactPreset->overlay.showBoatStateInTopBar,
        "Expected the compact preset to keep the top-bar boat state disabled by default.");
    Expect(!compactPreset->overlay.hideIfStale && compactPreset->overlay.hideIfStaleDelaySeconds == 10,
        "Expected the compact preset to define the stale-hide defaults.");
    Expect(compactPreset->overlay.columns.front().header == "Location",
        "Expected the compact preset to rename the coords column header to Location.");

    Expect(ninjabrainBotPreset->translationKey == "ninjabrain.preset_ninjabrainbot",
        "Expected the Ninjabrain Bot preset to carry its translation key.");
    Expect(!ninjabrainBotPreset->preserveCurrentPlacement,
        "Expected the Ninjabrain Bot preset to replace placement-specific runtime fields.");
        Expect(ninjabrainBotPreset->overlay.titleText == "Ninjabrain Bot",
            "Expected embedded presets to load directly from config-style ninjabrainOverlay TOML.");
    Expect(ninjabrainBotPreset->overlay.relativeTo == "topLeftScreen",
        "Expected the Ninjabrain Bot preset to anchor to the top-left screen corner.");
    Expect(ninjabrainBotPreset->overlay.x == 0 && ninjabrainBotPreset->overlay.y == 0,
        "Expected the Ninjabrain Bot preset to reset its position.");
    Expect(!ninjabrainBotPreset->overlay.fontAntialiasing,
        "Expected the Ninjabrain Bot preset to disable font antialiasing.");
    ExpectFloatNear(ninjabrainBotPreset->overlay.informationMessagesMinWidth, 285.0f,
              "Expected the Ninjabrain Bot preset information-message width to come from TOML.");
    ExpectFloatNear(ninjabrainBotPreset->overlay.failureMarginLeft, 24.0f,
              "Expected the Ninjabrain Bot preset failed-result left margin to come from TOML.");
    Expect(!ninjabrainBotPreset->overlay.onlyOnMyScreen,
        "Expected the Ninjabrain Bot preset to render outside the local-only path.");
    Expect(!ninjabrainBotPreset->overlay.onlyOnObs,
        "Expected the Ninjabrain Bot preset to keep the OBS-only filter disabled by default.");
    Expect(!ninjabrainBotPreset->overlay.hideIfStale && ninjabrainBotPreset->overlay.hideIfStaleDelaySeconds == 10,
        "Expected the Ninjabrain Bot preset to define the stale-hide defaults.");

    if (runMode == TestRunMode::Visual) {
     RunVisualLoop(window, "config-load-embedded-ninjabrain-presets", &RenderInteractiveSettingsFrame);
    }
}

void RunConfigLoadBundledFontPathsNormalizedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_bundled_font_paths_normalized",
                      []() {
                          Config config;
                          const std::filesystem::path root(g_toolscreenPath);

                          config.fontPath = Narrow((root / "fonts" / "OpenSans-Regular.ttf").wstring());
                          config.eyezoom.textFontPath = Narrow((root / "fonts" / "Monocraft.ttf").wstring());
                          config.ninjabrainOverlay.customFontPath = Narrow((root / "Minecraft.ttf").wstring());

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-bundled-font-paths-normalized");
                          Expect(g_config.fontPath == "fonts/OpenSans-Regular.ttf",
                                 "Expected absolute bundled GUI font path to normalize to the preset-relative path.");
                          Expect(g_config.eyezoom.textFontPath == "fonts/Monocraft.ttf",
                                 "Expected absolute bundled EyeZoom font path to normalize to the preset-relative path.");
                          Expect(g_config.ninjabrainOverlay.customFontPath == "fonts/Minecraft.ttf",
                                 "Expected legacy bundled Ninjabrain font path to normalize to the preset-relative path.");
                      },
                      runMode);
}

void RunConfigLoadNinjabrainOverlaySliderRangeTest(TestRunMode runMode = TestRunMode::Automated) {
    constexpr float kOverlayScale = 0.3f;
    constexpr float kInfoFontScale = 150.0f / (kNinjabrainOverlayBaseFontSize * kOverlayScale);
    constexpr float kInfoIconScale = 120.0f;
    RunConfigLoadCase("config_load_ninjabrain_overlay_slider_range",
                      []() {
                          Config config;
                          auto& nb = config.ninjabrainOverlay;
                          nb.overlayScale = kOverlayScale;
                          nb.informationMessagesFontScale = kInfoFontScale;
                          nb.informationMessagesIconScale = kInfoIconScale;
                          nb.sidePadding = kNinjabrainOverlayPaddingMax;
                          nb.contentPaddingTop = kNinjabrainOverlayPaddingMax;
                          nb.contentPaddingBottom = kNinjabrainOverlayPaddingMax;
                          nb.resultsMarginTop = kNinjabrainOverlayPaddingMax;
                          nb.resultsMarginBottom = kNinjabrainOverlayPaddingMax;
                          nb.informationMessagesMarginTop = kNinjabrainOverlayPaddingMax;
                          nb.informationMessagesMarginBottom = kNinjabrainOverlayPaddingMax;
                          nb.throwsMarginTop = kNinjabrainOverlayPaddingMax;
                          nb.throwsMarginBottom = kNinjabrainOverlayPaddingMax;
                          nb.failureMarginTop = kNinjabrainOverlayPaddingMax;
                          nb.failureMarginBottom = kNinjabrainOverlayPaddingMax;
                          nb.blindMarginTop = kNinjabrainOverlayPaddingMax;
                          nb.blindMarginBottom = kNinjabrainOverlayPaddingMax;

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-ninjabrain-overlay-slider-range");
                          const auto& nb = g_config.ninjabrainOverlay;
                          ExpectFloatNear(nb.informationMessagesFontScale, kInfoFontScale,
                                          "Expected a 150 px info message font at 30% overlay scale to survive a reload.");
                          ExpectFloatNear(nb.informationMessagesIconScale, kInfoIconScale,
                                          "Expected a slider-reachable info message icon scale to survive a reload.");
                          const float paddings[] = {nb.sidePadding,
                                                    nb.contentPaddingTop,
                                                    nb.contentPaddingBottom,
                                                    nb.resultsMarginTop,
                                                    nb.resultsMarginBottom,
                                                    nb.informationMessagesMarginTop,
                                                    nb.informationMessagesMarginBottom,
                                                    nb.throwsMarginTop,
                                                    nb.throwsMarginBottom,
                                                    nb.failureMarginTop,
                                                    nb.failureMarginBottom,
                                                    nb.blindMarginTop,
                                                    nb.blindMarginBottom};
                          for (float padding : paddings) {
                              ExpectFloatNear(padding, kNinjabrainOverlayPaddingMax,
                                              "Expected Ninjabrain overlay paddings at the slider maximum to survive a reload.");
                          }
                      },
                      runMode);
}

void RunConfigLoadMirrorGroupScaleFlagTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_mirror_group_scale_flag",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 6
defaultMode = "Grouped"

[[mirror]]
name = "Older Mirror"
captureWidth = 20
captureHeight = 10
output = { relativeTo = "topLeftScreen", scale = 4.0, scaleX = 1.0, scaleY = 1.0, separateScale = false, x = 0, y = 0 }

[[mirror]]
name = "Newer Mirror"
captureWidth = 20
captureHeight = 10
outputScaleAppliesInGroups = false
output = { relativeTo = "topLeftScreen", scale = 4.0, scaleX = 1.0, scaleY = 1.0, separateScale = false, x = 0, y = 0 }

[[mirrorGroup]]
name = "Group"
mirrors = [
    { enabled = true, heightPercent = 0.5, mirrorId = "Older Mirror", offsetX = 0, offsetY = 0, widthPercent = 0.5 },
    { enabled = true, heightPercent = 0.5, mirrorId = "Newer Mirror", offsetX = 0, offsetY = 40, widthPercent = 0.5 }
]
output = { relativeTo = "topLeftScreen", scale = 1.0, scaleX = 1.0, scaleY = 1.0, separateScale = false, x = 0, y = 0 }

[[mode]]
id = "Grouped"
width = 800
height = 600
sources = [ { type = "mirrorGroup", id = "Group" } ]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-mirror-group-scale-flag");
                          Expect(g_config.mirrors.size() == 2, "Expected both mirrors to load.");
                          Expect(g_config.mirrors[0].outputScaleAppliesInGroups,
                                 "Expected a mirror without outputScaleAppliesInGroups to keep its scale inside groups.");
                          Expect(!g_config.mirrors[1].outputScaleAppliesInGroups,
                                 "Expected outputScaleAppliesInGroups = false to load as written.");
                          Expect(!MirrorConfig{}.outputScaleAppliesInGroups,
                                 "Expected a newly created mirror to be sized by the group item alone.");

                          std::vector<MirrorConfig> activeMirrors;
                          std::vector<ImageConfig> unusedImages;
                          std::vector<const WindowOverlayConfig*> unusedWindowOverlays;
                          std::vector<const BrowserOverlayConfig*> unusedBrowserOverlays;
                          CollectActiveElementsForMode(g_config, "Grouped", false, 0, activeMirrors, unusedImages, unusedWindowOverlays,
                                                       unusedBrowserOverlays);
                          Expect(activeMirrors.size() == 2, "Expected both grouped mirrors to resolve.");
                          ExpectFloatNear(activeMirrors[0].output.scaleX, 2.0f,
                                          "Expected the older mirror to multiply its 4x scale by the 50% item width.");
                          ExpectFloatNear(activeMirrors[1].output.scaleX, 0.5f,
                                          "Expected the newer mirror to take its width from the 50% item alone.");
                      },
                      runMode);
}

// Gives every color in the table a value and an opacity of its own.
static int ChangeEveryColor(toml::table& table, int& seed) {
    int changed = 0;
    for (auto&& [key, node] : table) {
        if (toml::table* child = node.as_table()) {
            changed += ChangeEveryColor(*child, seed);
        } else if (toml::array* array = node.as_array()) {
            const bool isColor = std::string_view(key.str()).ends_with("olor") && array->size() >= 3 && array->is_homogeneous<int64_t>();
            if (isColor) {
                seed = (seed + 7) % 200;
                *array = toml::array{ seed + 1, seed + 2, seed + 3, seed + 4 };
                ++changed;
            } else {
                for (toml::node& element : *array) {
                    if (toml::table* child = element.as_table()) changed += ChangeEveryColor(*child, seed);
                }
            }
        }
    }
    return changed;
}

void RunConfigLoadKeepsColorsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    Config config;
    Expect(LoadEmbeddedDefaultConfig(config), "Failed to load the default config.");
    toml::table edited;
    ConfigToToml(config, edited);
    int seed = 0;
    Expect(ChangeEveryColor(edited, seed) > 30, "Expected the config to contain many colors.");

    Config reloaded;
    ConfigFromToml(edited, reloaded);
    toml::table saved;
    ConfigToToml(reloaded, saved);
    const auto print = [](const toml::table& table) {
        std::ostringstream text;
        text << table;
        return text.str();
    };
    std::istringstream expected(print(edited));
    std::istringstream actual(print(saved));
    std::string expectedLine;
    std::string actualLine;
    while (std::getline(expected, expectedLine)) {
        std::getline(actual, actualLine);
        Expect(actualLine == expectedLine, "A color changed on reload: " + expectedLine + " became " + actualLine);
    }
}

void RunConfigSaveKeepsNinjabrainHeaderColorTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    ResetGlobalTestState(PrepareCaseDirectory("config_save_keeps_ninjabrain_header_color"));
    LoadConfig();
    for (const bool storedInProfile : { true, false }) {
        for (ProfileMetadata& profile : g_profilesConfig.profiles) profile.sections.ninjabrainOverlay = storedInProfile;
        SaveProfilesConfig();
        const Color chosen = storedInProfile ? Color{ 0.8f, 0.2f, 0.4f, 0.4f } : Color{ 0.2f, 0.6f, 0.0f, 0.0f };
        g_config.ninjabrainOverlay.headerFillColor = chosen;
        g_configIsDirty.store(true);
        SaveConfigImmediate(true);
        for (int restart = 0; restart < 2; ++restart) {
            g_config = Config();
            LoadConfig();
            const Color& loaded = g_config.ninjabrainOverlay.headerFillColor;
            ExpectFloatNear(loaded.r, chosen.r, "Expected the header color to survive a restart.", 0.003f);
            ExpectFloatNear(loaded.g, chosen.g, "Expected the header color to survive a restart.", 0.003f);
            ExpectFloatNear(loaded.b, chosen.b, "Expected the header color to survive a restart.", 0.003f);
            ExpectFloatNear(loaded.a, chosen.a, "Expected the header opacity to survive a restart.", 0.003f);
            // An unrelated change must not lose it either.
            g_config.ninjabrainOverlay.x += 1;
            g_configIsDirty.store(true);
            SaveConfigImmediate(true);
        }
    }
}

void RunConfigLoadMissingRequiredModesTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_missing_required_modes",
                      []() {
                          Config config;
                          config.defaultMode = kPrimaryModeId;
                          config.modes.clear();

                          ModeConfig primaryMode;
                          primaryMode.id = kPrimaryModeId;
                          primaryMode.width = 1111;
                          primaryMode.height = 666;
                          primaryMode.manualWidth = 1111;
                          primaryMode.manualHeight = 666;
                          config.modes.push_back(primaryMode);

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-missing-required-modes");
                          const ModeConfig& fullscreen = FindModeOrThrow("Fullscreen");
                          const ModeConfig& eyezoom = FindModeOrThrow("EyeZoom");
                          const ModeConfig& preemptive = FindModeOrThrow("Preemptive");
                          const ModeConfig& thin = FindModeOrThrow("Thin");
                          const ModeConfig& wide = FindModeOrThrow("Wide");
                          (void)thin;
                          (void)wide;
                          Expect(fullscreen.stretch.enabled, "Expected missing Fullscreen mode to be recreated with stretch enabled.");
                          Expect(fullscreen.width > 0 && fullscreen.height > 0,
                                 "Expected recreated Fullscreen mode to receive valid dimensions.");
                          Expect(eyezoom.width > 0 && eyezoom.height > 0, "Expected missing EyeZoom mode to be recreated.");
                          Expect(preemptive.width == eyezoom.width && preemptive.height == eyezoom.height,
                                 "Expected missing Preemptive mode to inherit EyeZoom dimensions.");
                          Expect(!preemptive.useRelativeSize, "Expected recreated Preemptive mode to use absolute sizing.");
                      },
                      runMode);
}

void RunConfigLoadInvalidHotkeyModeReferencesTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_invalid_hotkey_mode_references",
                      []() {
                          Config config;
                          config.defaultMode = kPrecisionModeId;
                          config.modes.clear();

                          ModeConfig precisionMode;
                          precisionMode.id = kPrecisionModeId;
                          precisionMode.width = 900;
                          precisionMode.height = 500;
                          precisionMode.manualWidth = 900;
                          precisionMode.manualHeight = 500;
                          config.modes.push_back(precisionMode);

                          HotkeyConfig invalidHotkey;
                          invalidHotkey.keys = { VK_F2 };
                          invalidHotkey.mainMode = "Missing Main";
                          invalidHotkey.secondaryMode = "Missing Secondary";
                          invalidHotkey.altSecondaryModes = {
                              { { 'A' }, "Missing Alt" },
                              { { 'B' }, kPrecisionModeId },
                          };
                          config.hotkeys = { invalidHotkey };

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-invalid-hotkey-mode-references");
                          Expect(!g_config.hotkeys.empty(), "Expected hotkey fixture to load.");
                          const HotkeyConfig& hotkey = g_config.hotkeys.front();
                          Expect(hotkey.mainMode == kPrecisionModeId,
                                 "Expected invalid hotkey main mode to reset to the existing default mode.");
                          Expect(hotkey.secondaryMode.empty(), "Expected invalid hotkey secondary mode to be cleared.");
                          Expect(hotkey.altSecondaryModes.size() == 1, "Expected invalid alt secondary modes to be removed.");
                          Expect(hotkey.altSecondaryModes.front().mode == kPrecisionModeId,
                                 "Expected valid alt secondary mode to remain after sanitization.");
                      },
                      runMode);
}

void RunConfigLoadRelativeModeDimensionsTest(TestRunMode runMode = TestRunMode::Automated) {
    int expectedWidth = 1000;
    int expectedHeight = 600;

    RunConfigLoadCase("config_load_relative_mode_dimensions",
                      [&]() {
                          Config config;
                          config.defaultMode = kRelativeModeId;
                          config.modes.clear();

                          ModeConfig relativeMode;
                          relativeMode.id = kRelativeModeId;
                          relativeMode.useRelativeSize = true;
                          relativeMode.relativeWidth = 0.625f;
                          relativeMode.relativeHeight = 0.4f;
                          relativeMode.width = 1000;
                          relativeMode.height = 600;
                          relativeMode.manualWidth = 1000;
                          relativeMode.manualHeight = 600;
                          config.modes.push_back(relativeMode);

                          const int loadScreenWidth = (std::max)(1, GetCachedWindowWidth());
                          const int loadScreenHeight = (std::max)(1, GetCachedWindowHeight());
                          expectedWidth = (std::max)(1, static_cast<int>(std::lround(0.625f * static_cast<float>(loadScreenWidth))));
                          expectedHeight = (std::max)(1, static_cast<int>(std::lround(0.4f * static_cast<float>(loadScreenHeight))));

                          WriteConfigFixtureToDisk(config);
                      },
                      [&]() {
                          ExpectConfigLoadSucceeded("config-load-relative-mode-dimensions");
                          const ModeConfig& relativeMode = FindModeOrThrow(kRelativeModeId);
                          Expect(relativeMode.useRelativeSize, "Expected relative mode to stay marked as relative.");
                          ExpectFloatNear(relativeMode.relativeWidth, 0.625f, "Expected relative mode relativeWidth to roundtrip.");
                          ExpectFloatNear(relativeMode.relativeHeight, 0.4f, "Expected relative mode relativeHeight to roundtrip.");
                          Expect(relativeMode.width == expectedWidth, "Expected relative mode width to be recomputed from cached client width.");
                          Expect(relativeMode.height == expectedHeight,
                                 "Expected relative mode height to be recomputed from cached client height.");
                          Expect(relativeMode.manualWidth == 1000 && relativeMode.manualHeight == 600,
                                 "Expected relative mode manual dimensions to preserve their persisted values.");
                      },
                      runMode);
}

void RunConfigLoadExpressionModeDimensionsTest(TestRunMode runMode = TestRunMode::Automated) {
    int expectedWidth = 123;
    int expectedHeight = 456;

    RunConfigLoadCase("config_load_expression_mode_dimensions",
                      [&]() {
                          Config config;
                          config.defaultMode = kExpressionModeId;
                          config.modes.clear();

                          ModeConfig expressionMode;
                          expressionMode.id = kExpressionModeId;
                          expressionMode.widthExpr = "screenWidth / 3";
                          expressionMode.heightExpr = "screenHeight - 111";
                          expressionMode.width = 123;
                          expressionMode.height = 456;
                          expressionMode.manualWidth = 123;
                          expressionMode.manualHeight = 456;
                          config.modes.push_back(expressionMode);

                          const int loadScreenWidth = (std::max)(1, GetCachedWindowWidth());
                          const int loadScreenHeight = (std::max)(1, GetCachedWindowHeight());
                          expectedWidth = (std::max)(1, loadScreenWidth / 3);
                          expectedHeight = (std::max)(1, loadScreenHeight - 111);

                          WriteConfigFixtureToDisk(config);
                      },
                      [&]() {
                          ExpectConfigLoadSucceeded("config-load-expression-mode-dimensions");
                          const ModeConfig& expressionMode = FindModeOrThrow(kExpressionModeId);
                          Expect(expressionMode.widthExpr == "screenWidth / 3", "Expected width expression to roundtrip.");
                          Expect(expressionMode.heightExpr == "screenHeight - 111", "Expected height expression to roundtrip.");
                          Expect(expressionMode.width == expectedWidth, "Expected width expression to be evaluated during load.");
                          Expect(expressionMode.height == expectedHeight, "Expected height expression to be evaluated during load.");
                      },
                      runMode);
}

void RunConfigLoadLegacyVersionUpgradeTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_legacy_version_upgrade",
                      []() {
                          Config config;
                          config.configVersion = 1;
                          config.disableHookChaining = true;
                          config.defaultMode = kPrecisionModeId;
                          config.keyRepeatStartDelay = 10;
                          config.keyRepeatDelay = 0;
                          config.modes.clear();

                          ModeConfig precisionMode;
                          precisionMode.id = kPrecisionModeId;
                          precisionMode.width = 800;
                          precisionMode.height = 450;
                          precisionMode.manualWidth = 800;
                          precisionMode.manualHeight = 450;
                          config.modes.push_back(precisionMode);

                          WriteConfigFixtureToDisk(config);

                             const std::filesystem::path configPath = GetCurrentConfigPath();
                             std::ifstream in(configPath, std::ios::binary);
                             Expect(in.is_open(), "Failed to reopen legacy config fixture for keyRepeatDelay migration rewrite.");
                             std::string rawToml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                             in.close();

                                 const std::string currentDelayLinePrefix = "keyRepeatDelay = ";
                                 const size_t delayLineStart = rawToml.find(currentDelayLinePrefix);
                                 Expect(delayLineStart != std::string::npos,
                                     "Expected serialized legacy config fixture to contain the keyRepeatDelay line.");
                                 size_t delayLineEnd = rawToml.find('\n', delayLineStart);
                                 if (delayLineEnd == std::string::npos) {
                                  delayLineEnd = rawToml.size();
                                 }
                                 rawToml.replace(delayLineStart, delayLineEnd - delayLineStart, "keyRepeatDelay = 0");
                             WriteRawConfigTomlToDisk(rawToml);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-legacy-version-upgrade");
                          Expect(g_config.configVersion == GetConfigVersion(), "Expected legacy config version to upgrade to the current version.");
                          Expect(g_config.disableHookChaining,
                                 "Expected legacy disableHookChaining to remain preserved on the 1.2.1 branch.");
                             Expect(g_config.useSystemKeyRepeat,
                                 "Expected legacy configs without the useSystemKeyRepeat flag to load with system key repeat forced on.");
                             Expect(g_config.keyRepeatStartDelay == 100,
                                 "Expected legacy non-auto keyRepeatStartDelay to normalize to the minimum supported value.");
                             Expect(g_config.keyRepeatDelay == ConfigDefaults::CONFIG_KEY_REPEAT_DELAY,
                                 "Expected legacy zero keyRepeatDelay to normalize to the default value.");
                      },
                      runMode);
}

void RunConfigLoadClampGlobalValuesTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_clamp_global_values",
                      []() {
                          Config config;
                          config.defaultMode = "Fullscreen";
                          config.obsFramerate = 999;
                          config.keyRepeatStartDelay = 97;
                          config.keyRepeatDelay = 999;
                          config.cursors.enabled = true;
                          config.cursors.title.cursorSize = 9999;
                          config.cursors.wall.cursorSize = 2;
                          config.cursors.ingame.cursorSize = 321;
                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-clamp-global-values");
                          Expect(g_config.obsFramerate == 120, "Expected obsFramerate to clamp to the configured maximum.");
                         Expect(g_config.keyRepeatStartDelay == 100,
                             "Expected keyRepeatStartDelay to clamp to the minimum supported non-auto value.");
                         Expect(g_config.keyRepeatDelay == 300,
                             "Expected keyRepeatDelay to clamp to the system-repeat maximum.");
                          Expect(g_config.cursors.title.cursorSize == ConfigDefaults::CURSOR_MAX_SIZE,
                                 "Expected title cursor size to clamp to CURSOR_MAX_SIZE.");
                          Expect(g_config.cursors.wall.cursorSize == ConfigDefaults::CURSOR_MIN_SIZE,
                                 "Expected wall cursor size to clamp to CURSOR_MIN_SIZE.");
                          Expect(g_config.cursors.ingame.cursorSize == ConfigDefaults::CURSOR_MAX_SIZE,
                                 "Expected ingame cursor size to clamp to CURSOR_MAX_SIZE.");
                      },
                      runMode);
}

void RunConfigLoadClampGlobalValuesSystemKeyRepeatTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_clamp_global_values_system_key_repeat",
                      []() {
                          Config config;
                          config.useSystemKeyRepeat = true;
                          config.keyRepeatStartDelay = 97;
                          config.keyRepeatDelay = 999;
                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-clamp-global-values-system-key-repeat");
                          Expect(g_config.useSystemKeyRepeat,
                                 "Expected useSystemKeyRepeat to remain enabled while loading the system repeat clamp case.");
                          Expect(g_config.keyRepeatStartDelay == 100,
                                 "Expected system-repeat keyRepeatStartDelay to clamp to the minimum supported non-auto value.");
                          Expect(g_config.keyRepeatDelay == 300,
                                 "Expected system-repeat keyRepeatDelay to clamp to the legacy 300ms maximum.");
                      },
                      runMode);
}

void RunConfigLoadModeDefaultDimensionsRestoredTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_mode_default_dimensions_restored",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Wide"

[[mode]]
id = "Wide"
width = 1
height = 0
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-mode-default-dimensions-restored");
                          const ModeConfig& wideMode = FindModeOrThrow("Wide");
                          Expect(wideMode.useRelativeSize, "Expected repaired Wide mode to remain relative-sized.");
                          Expect(!wideMode.widthExpr.empty(), "Expected repaired Wide mode width expression to come from embedded defaults.");
                          ExpectFloatNear(wideMode.relativeHeight, 0.25f,
                                          "Expected repaired Wide mode relativeHeight to come from embedded defaults.");
                          Expect(wideMode.width > 1, "Expected repaired Wide mode width to be recomputed from the restored default expression.");
                          Expect(wideMode.height > 1, "Expected repaired Wide mode height to be recomputed from the restored default percentage.");
                      },
                      runMode);
}

void RunConfigLoadModeSourceListsLoadedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_mode_source_lists_loaded",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Source Lists"

[[mode]]
id = "Source Lists"
width = 800
height = 600
mirrorIds = ["Mirror One"]
mirrorGroupIds = ["Group One"]
imageIds = ["Image One"]
windowOverlayIds = ["Window One"]
browserOverlayIds = ["Browser One"]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-mode-source-lists-loaded");
                          const ModeConfig& mode = FindModeOrThrow("Source Lists");
                          ExpectVectorEquals(SourceIdsOfType(mode, ModeSourceType::Mirror), std::vector<std::string>{ "Mirror One" },
                                             "Expected legacy mirrorIds to migrate into mirror sources.");
                          ExpectVectorEquals(SourceIdsOfType(mode, ModeSourceType::MirrorGroup), std::vector<std::string>{ "Group One" },
                                             "Expected legacy mirrorGroupIds to migrate into mirror-group sources.");
                          ExpectVectorEquals(SourceIdsOfType(mode, ModeSourceType::Image), std::vector<std::string>{ "Image One" },
                                             "Expected legacy imageIds to migrate into image sources.");
                          ExpectVectorEquals(SourceIdsOfType(mode, ModeSourceType::WindowOverlay), std::vector<std::string>{ "Window One" },
                                             "Expected legacy windowOverlayIds to migrate into window-overlay sources.");
                          ExpectVectorEquals(SourceIdsOfType(mode, ModeSourceType::BrowserOverlay), std::vector<std::string>{ "Browser One" },
                                             "Expected legacy browserOverlayIds to migrate into browser-overlay sources.");
                      },
                      runMode);
}

void RunConfigMigrateVersionAppliesTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    Config config;
    config.configVersion = 2;
    config.fpsLimit = 144;
    config.limitCaptureFramerate = true;

    Expect(MigrateConfigToCurrentVersion(config), "Expected an old-version config to report a migration.");
    Expect(config.configVersion == GetConfigVersion(), "Expected the config version to be stamped to current.");
    Expect(config.fpsLimit == 0, "Expected the v3 migration to reset fpsLimit.");
    Expect(!config.limitCaptureFramerate, "Expected the v3 migration to clear limitCaptureFramerate.");

    config.fpsLimit = 144;
    Expect(!MigrateConfigToCurrentVersion(config), "Expected an already-current config to need no migration.");
    Expect(config.fpsLimit == 144, "Expected a no-op migration to leave fields untouched.");
    Expect(config.configVersion == GetConfigVersion(), "Expected the version to remain current after a no-op migration.");
}

void RunConfigDowngradeSourcesCompatTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    Config config;
    ModeConfig mode;
    mode.id = "Downgrade Mode";
    mode.width = 800;
    mode.height = 600;
    AddModeSource(mode, ModeSourceType::Mirror, "Mirror One");
    AddModeSource(mode, ModeSourceType::Image, "Image One");
    AddModeSource(mode, ModeSourceType::Mirror, "Mirror Two");
    AddModeSource(mode, ModeSourceType::MirrorGroup, "Group One");
    AddModeSource(mode, ModeSourceType::WindowOverlay, "Window One");
    AddModeSource(mode, ModeSourceType::BrowserOverlay, "Browser One");
    config.modes.push_back(mode);

    toml::table serialized;
    ConfigToToml(config, serialized);

    auto modeArr = serialized.get_as<toml::array>("mode");
    Expect(modeArr != nullptr && modeArr->size() == 1, "Expected exactly one serialized mode.");
    toml::table* modeTbl = modeArr->get(0)->as_table();
    Expect(modeTbl != nullptr, "Expected the serialized mode to be a table.");

    const auto legacyList = [&](const char* key) {
        std::vector<std::string> ids;
        if (auto arr = modeTbl->get_as<toml::array>(key)) {
            for (auto& elem : *arr) {
                if (auto val = elem.value<std::string>()) { ids.push_back(*val); }
            }
        }
        return ids;
    };
    ExpectVectorEquals(legacyList("mirrorIds"), std::vector<std::string>{ "Mirror One", "Mirror Two" },
                       "Expected sources to also serialize legacy mirrorIds in order for downgrade.");
    ExpectVectorEquals(legacyList("mirrorGroupIds"), std::vector<std::string>{ "Group One" },
                       "Expected sources to also serialize legacy mirrorGroupIds for downgrade.");
    ExpectVectorEquals(legacyList("imageIds"), std::vector<std::string>{ "Image One" },
                       "Expected sources to also serialize legacy imageIds for downgrade.");
    ExpectVectorEquals(legacyList("windowOverlayIds"), std::vector<std::string>{ "Window One" },
                       "Expected sources to also serialize legacy windowOverlayIds for downgrade.");
    ExpectVectorEquals(legacyList("browserOverlayIds"), std::vector<std::string>{ "Browser One" },
                       "Expected sources to also serialize legacy browserOverlayIds for downgrade.");
}

void RunStartupIndicatorConfigTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    auto baseTable = []() {
        Config base;
        toml::table tbl;
        ConfigToToml(base, tbl);
        return tbl;
    };

    {
        toml::table tbl = baseTable();
        tbl.erase("startupIndicatorMode");
        tbl.erase("startupIndicatorImagePath");
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorMode == 1, "Expected a missing startupIndicatorMode key to default to 1.");
        Expect(config.startupIndicatorImagePath.empty(), "Expected a missing startupIndicatorImagePath key to default to empty.");
    }

    for (bool legacy : { true, false }) {
        toml::table tbl = baseTable();
        tbl.erase("startupIndicatorMode");
        tbl.insert_or_assign("disableConfigurePrompt", legacy);
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorMode == 1, "Expected the legacy disableConfigurePrompt value to be ignored (mode 1).");
    }

    for (int bad : { -1, 3, 7 }) {
        toml::table tbl = baseTable();
        tbl.insert_or_assign("startupIndicatorMode", bad);
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorMode == 1, "Expected an out-of-range startupIndicatorMode to clamp to 1.");
    }

    {
        toml::table tbl = baseTable();
        tbl.insert_or_assign("startupIndicatorMode", "foo");
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorMode == 1, "Expected a non-integer startupIndicatorMode to fall back to 1.");
    }

    for (int good : { 0, 1, 2 }) {
        toml::table tbl = baseTable();
        tbl.insert_or_assign("startupIndicatorMode", good);
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorMode == good, "Expected a valid startupIndicatorMode to load verbatim.");
    }

    {
        toml::table tbl = baseTable();
        tbl.erase("startupIndicatorScale");
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorScale == 1.0f, "Expected a missing startupIndicatorScale key to default to 1.0.");
    }

    const std::pair<double, float> scaleCases[] = {
        { -1.0, 0.01f }, { 0.0, 0.01f }, { 0.01, 0.01f }, { 2.5, 2.5f }, { 5.0, 5.0f }, { 9.0, 5.0f },
        { std::numeric_limits<double>::quiet_NaN(), 1.0f }, { std::numeric_limits<double>::infinity(), 1.0f },
    };
    for (const auto& [stored, expected] : scaleCases) {
        toml::table tbl = baseTable();
        tbl.insert_or_assign("startupIndicatorScale", stored);
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorScale == expected, "Expected startupIndicatorScale to clamp to [0.01, 5] and reject non-finite values.");
    }

    {
        toml::table tbl = baseTable();
        tbl.insert_or_assign("startupIndicatorScale", 3);
        Config config;
        ConfigFromToml(tbl, config);
        Expect(config.startupIndicatorScale == 3.0f, "Expected an integer startupIndicatorScale to load as a float.");
    }

    {
        Config config;
        config.startupIndicatorScale = 2.5f;
        toml::table serialized;
        ConfigToToml(config, serialized);
        Expect(serialized.contains("startupIndicatorScale"), "Expected startupIndicatorScale to always serialize.");
        Config loaded;
        ConfigFromToml(serialized, loaded);
        Expect(loaded.startupIndicatorScale == 2.5f, "Expected startupIndicatorScale to roundtrip.");
    }

    {
        Config config;
        config.startupIndicatorMode = 0;
        config.startupIndicatorImagePath.clear();
        toml::table serialized;
        ConfigToToml(config, serialized);
        Expect(serialized.contains("startupIndicatorMode"), "Expected startupIndicatorMode to always serialize.");
        Expect(!serialized.contains("startupIndicatorImagePath"), "Expected an empty image path to be omitted from serialization.");
        Expect(!serialized.contains("disableConfigurePrompt"), "Expected the legacy disableConfigurePrompt key to no longer serialize.");
        Config loaded;
        ConfigFromToml(serialized, loaded);
        Expect(loaded.startupIndicatorMode == 0, "Expected None to roundtrip to 0.");
    }

    {
        Config config;
        config.startupIndicatorMode = 2;
        config.startupIndicatorImagePath = "C:\\images\\startup.gif";
        toml::table serialized;
        ConfigToToml(config, serialized);
        Expect(serialized.contains("startupIndicatorImagePath"), "Expected a non-empty image path to serialize.");
        Config loaded;
        ConfigFromToml(serialized, loaded);
        Expect(loaded.startupIndicatorMode == 2, "Expected Custom mode to roundtrip to 2.");
        Expect(loaded.startupIndicatorImagePath == "C:\\images\\startup.gif", "Expected the custom image path to roundtrip byte-exact.");
    }

    {
        const std::string unicodePath = std::string("D:\\") + "\xC3\x9C" "n" "\xC3\xAF" "c" "\xC3\xB6" "d" "\xC3\xA9" + "\\ziel.gif";
        Config config;
        config.startupIndicatorMode = 2;
        config.startupIndicatorImagePath = unicodePath;
        toml::table serialized;
        ConfigToToml(config, serialized);
        Config loaded;
        ConfigFromToml(serialized, loaded);
        Expect(loaded.startupIndicatorImagePath == unicodePath, "Expected a Unicode custom image path to roundtrip byte-exact.");
    }
}

void RunConfigLoadModePercentageDimensionsDetectedTest(TestRunMode runMode = TestRunMode::Automated) {
    int expectedWidth = 1;
    int expectedHeight = 1;

    RunConfigLoadCase("config_load_mode_percentage_dimensions_detected",
                      [&]() {
                          const int screenWidth = (std::max)(1, GetCachedWindowWidth());
                          const int screenHeight = (std::max)(1, GetCachedWindowHeight());
                          expectedWidth = (std::max)(1, static_cast<int>(std::lround(0.5f * static_cast<float>(screenWidth))));
                          expectedHeight = (std::max)(1, static_cast<int>(std::lround(0.25f * static_cast<float>(screenHeight))));

                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Percentage Mode"

[[mode]]
id = "Percentage Mode"
width = 0.5
height = 0.25
)");
                      },
                      [&]() {
                          ExpectConfigLoadSucceeded("config-load-mode-percentage-dimensions-detected");
                          const ModeConfig& mode = FindModeOrThrow("Percentage Mode");
                          Expect(mode.useRelativeSize, "Expected percentage width/height values to mark the mode as relative-sized.");
                          ExpectFloatNear(mode.relativeWidth, 0.5f, "Expected percentage width to map to relativeWidth.");
                          ExpectFloatNear(mode.relativeHeight, 0.25f, "Expected percentage height to map to relativeHeight.");
                          Expect(mode.width == expectedWidth, "Expected percentage width to resolve against the cached window width.");
                          Expect(mode.height == expectedHeight, "Expected percentage height to resolve against the cached window height.");
                      },
                      runMode);
}

void RunConfigLoadModeTypedSourcesLoadedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_mode_typed_sources_loaded",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Typed Sources"

[[mode]]
id = "Typed Sources"
width = 800
height = 600
sources = [
    { type = "Mirror", id = "" },
    { type = "Mirror", id = "Valid Mirror" },
    { type = "Image", id = "" }
]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-mode-typed-sources-loaded");
                          const ModeConfig& mode = FindModeOrThrow("Typed Sources");
                          ExpectVectorEquals(SourceIdsOfType(mode, ModeSourceType::Mirror), std::vector<std::string>{ "Valid Mirror" },
                                             "Expected typed mirror sources to load, skipping empty ids.");
                          Expect(SourceIdsOfType(mode, ModeSourceType::Image).empty(),
                                 "Expected the empty-id image source to be skipped.");
                          Expect(mode.sources.size() == 1, "Expected only the one valid typed source to load.");
                      },
                      runMode);
}

void RunConfigLoadEmptyMainHotkeyFallbackTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_empty_main_hotkey_fallback",
                      []() {
                          Config config;
                          config.defaultMode = kPrecisionModeId;

                          ModeConfig precisionMode;
                          precisionMode.id = kPrecisionModeId;
                          precisionMode.width = 900;
                          precisionMode.height = 500;
                          precisionMode.manualWidth = 900;
                          precisionMode.manualHeight = 500;
                          config.modes.push_back(precisionMode);

                          HotkeyConfig hotkey;
                          hotkey.keys = { VK_F2 };
                          hotkey.mainMode.clear();
                          hotkey.secondaryMode = kPrecisionModeId;
                          config.hotkeys.push_back(hotkey);

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-empty-main-hotkey-fallback");
                          const HotkeyConfig& hotkey = FindHotkeyByKeysOrThrow({ VK_F2 });
                          Expect(hotkey.mainMode == kPrecisionModeId,
                                 "Expected a hotkey with an empty main mode to fall back to the default mode.");
                      },
                      runMode);
}

void RunConfigLoadMissingGuiHotkeyDefaultedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_missing_gui_hotkey_defaulted",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-missing-gui-hotkey-defaulted");
                          ExpectVectorEquals(g_config.guiHotkey, ConfigDefaults::GetDefaultGuiHotkey(),
                                             "Expected a missing guiHotkey to default to the configured hotkey.");
                      },
                      runMode);
}

void RunConfigLoadEmptyGuiHotkeyDefaultedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_empty_gui_hotkey_defaulted",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"
guiHotkey = []
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-empty-gui-hotkey-defaulted");
                          ExpectVectorEquals(g_config.guiHotkey, ConfigDefaults::GetDefaultGuiHotkey(),
                                             "Expected an empty guiHotkey array to fall back to the configured default hotkey.");
                      },
                      runMode);
}

void RunConfigLoadLegacyMirrorGammaMigratedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_legacy_mirror_gamma_migrated",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[mirror]]
name = "Legacy Gamma"
gammaMode = "Linear"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-legacy-mirror-gamma-migrated");
                          Expect(g_config.mirrorGammaMode == MirrorGammaMode::AssumeLinear,
                                 "Expected legacy per-mirror gammaMode to migrate into the global mirror gamma mode.");
                      },
                      runMode);
}

void RunConfigLoadMirrorCaptureDimensionsClampedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_mirror_capture_dimensions_clamped",
                      []() {
                          Config config;
                          config.defaultMode = "Fullscreen";

                          MirrorConfig mirror;
                          mirror.name = "Clamp Mirror";
                          mirror.captureWidth = ConfigDefaults::MIRROR_CAPTURE_MAX_DIMENSION + 200;
                          mirror.captureHeight = 0;
                          config.mirrors.push_back(mirror);

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-mirror-capture-dimensions-clamped");
                          const MirrorConfig& mirror = FindMirrorOrThrow("Clamp Mirror");
                          Expect(mirror.captureWidth == ConfigDefaults::MIRROR_CAPTURE_MAX_DIMENSION,
                                 "Expected mirror captureWidth to clamp to MIRROR_CAPTURE_MAX_DIMENSION.");
                          Expect(mirror.captureHeight == ConfigDefaults::MIRROR_CAPTURE_MIN_DIMENSION,
                                 "Expected mirror captureHeight to clamp to MIRROR_CAPTURE_MIN_DIMENSION.");
                      },
                      runMode);
}

void RunConfigLoadEyeZoomCloneWidthNormalizedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_eyezoom_clone_width_normalized",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[eyezoom]
cloneWidth = 15
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-eyezoom-clone-width-normalized");
                          Expect(g_config.eyezoom.cloneWidth == 14,
                                 "Expected odd eyezoom cloneWidth values to normalize to the nearest even width.");
                      },
                      runMode);
}

void RunConfigLoadEyeZoomOverlayWidthDefaultedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_eyezoom_overlay_width_defaulted",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[eyezoom]
cloneWidth = 14
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-eyezoom-overlay-width-defaulted");
                          Expect(g_config.eyezoom.overlayWidth == 7,
                                 "Expected a missing eyezoom overlayWidth to default to half of cloneWidth.");
                      },
                      runMode);
}

void RunConfigLoadEyeZoomOverlayWidthClampedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_eyezoom_overlay_width_clamped",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[eyezoom]
cloneWidth = 10
overlayWidth = 99
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-eyezoom-overlay-width-clamped");
                          Expect(g_config.eyezoom.overlayWidth == 5,
                                 "Expected eyezoom overlayWidth to clamp to half of cloneWidth.");
                      },
                      runMode);
}

void RunConfigLoadEyeZoomLegacyMarginsMigratedTest(TestRunMode runMode = TestRunMode::Automated) {
    int expectedWidth = 1;
    int expectedHeight = 1;

    RunConfigLoadCase("config_load_eyezoom_legacy_margins_migrated",
                      [&]() {
                          const int screenWidth = (std::max)(1, GetCachedWindowWidth());
                          const int screenHeight = (std::max)(1, GetCachedWindowHeight());
                          const int viewportX = (screenWidth - 400) / 2;
                          expectedWidth = (viewportX > 0) ? (viewportX - (2 * 20)) : screenWidth;
                          expectedHeight = screenHeight - (2 * 30);

                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[eyezoom]
windowWidth = 400
horizontalMargin = 20
verticalMargin = 30
)");
                      },
                      [&]() {
                          ExpectConfigLoadSucceeded("config-load-eyezoom-legacy-margins-migrated");
                          Expect(g_config.eyezoom.zoomAreaWidth == expectedWidth,
                                 "Expected legacy eyezoom horizontalMargin to migrate into zoomAreaWidth.");
                          Expect(g_config.eyezoom.zoomAreaHeight == expectedHeight,
                                 "Expected legacy eyezoom verticalMargin to migrate into zoomAreaHeight.");
                      },
                      runMode);
}

void RunConfigLoadEyeZoomLegacyCustomPositionMigratedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_eyezoom_legacy_custom_position_migrated",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[eyezoom]
useCustomPosition = true
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-eyezoom-legacy-custom-position-migrated");
                          Expect(g_config.eyezoom.useCustomSizePosition,
                                 "Expected legacy eyezoom useCustomPosition to map to useCustomSizePosition.");
                      },
                      runMode);
}

void RunConfigLoadEyeZoomInvalidActiveOverlayResetTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_eyezoom_invalid_active_overlay_reset",
                      []() {
                          Config config;
                          config.defaultMode = "Fullscreen";
                          config.eyezoom.activeOverlayIndex = 4;
                          config.eyezoom.overlays = {
                              { "Only Overlay", "C:\\temp\\overlay.png", EyeZoomOverlayDisplayMode::Fit, 120, 80, false, 0.75f },
                          };
                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-eyezoom-invalid-active-overlay-reset");
                          Expect(g_config.eyezoom.activeOverlayIndex == -1,
                                 "Expected out-of-range eyezoom activeOverlayIndex values to reset to -1.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayCaptureMethodMigratedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_window_overlay_capture_method_migrated",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[windowOverlay]]
name = "Legacy Capture"
captureMethod = "Auto"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-capture-method-migrated");
                          const WindowOverlayConfig& overlay = FindWindowOverlayOrThrow("Legacy Capture");
                          Expect(overlay.captureMethod == "Windows 10+",
                                 "Expected legacy window overlay captureMethod values to migrate to Windows 10+.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayFrameCropKeptTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_window_overlay_frame_crop_kept",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 5
defaultMode = "Fullscreen"

[[windowOverlay]]
name = "Cropped"
crop_top = 31

[[windowOverlay]]
name = "Uncropped"

[[windowOverlay]]
name = "Cropped BitBlt"
crop_top = 31
captureMethod = "BitBlt"

[[windowOverlay]]
name = "Cropped Client"
crop_top = 31
captureWindowFrame = false
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-frame-crop-kept");
                          Expect(FindWindowOverlayOrThrow("Cropped").captureWindowFrame,
                                 "A crop saved while captures still had the title bar should keep that capture.");
                          Expect(FindWindowOverlayOrThrow("Uncropped").captureWindowFrame,
                                 "An overlay saved while captures still had the title bar should keep it without a crop too.");
                          Expect(!FindWindowOverlayOrThrow("Cropped BitBlt").captureWindowFrame, "BitBlt never captured the title bar.");
                          Expect(!FindWindowOverlayOrThrow("Cropped Client").captureWindowFrame, "A saved captureWindowFrame value should be kept.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayFpsExactTest(TestRunMode runMode = TestRunMode::Automated) {
    const auto expectValues = [](const std::string& context) {
        Expect(!FindWindowOverlayOrThrow("Older").fpsExact, context + ": an overlay of an older version should keep its capture rate.");
        Expect(FindWindowOverlayOrThrow("Exact").fpsExact, context + ": a saved fpsExact value should be kept.");
    };
    RunConfigLoadCase("config_load_window_overlay_fps_exact",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 5
defaultMode = "Fullscreen"

[[windowOverlay]]
name = "Older"
fps = 60

[[windowOverlay]]
name = "Exact"
fps = 60
fpsExact = true
)");
                      },
                      [&]() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-fps-exact");
                          expectValues("First start");
                          SaveAndReloadCurrentConfig();
                          expectValues("Second start");
                          Expect(WindowOverlayConfig{}.fpsExact, "A new window overlay should keep the FPS it is set to.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayAnsiTitleMatchesTest(TestRunMode runMode = TestRunMode::Automated) {
    static const std::string kTitle = "Caf\xC3\xA9 - \xE8\xA6\x81\xE5\xA1\x9E Player";
    RunConfigLoadCase("config_load_window_overlay_ansi_title_matches",
                      []() {
                          // What versions that used GetWindowTextA put in the config.
                          const std::wstring wide = Utf8ToWide(kTitle);
                          char ansi[128] = {};
                          WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, ansi, sizeof(ansi), nullptr, nullptr);

                          Config config;
                          WindowOverlayConfig overlay;
                          overlay.name = "Ansi";
                          overlay.windowTitle = ansi;
                          config.windowOverlays.push_back(overlay);
                          overlay.name = "Utf8";
                          overlay.windowTitle = kTitle;
                          config.windowOverlays.push_back(overlay);
                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-ansi-title-matches");
                          Expect(MatchesSavedWindowText(FindWindowOverlayOrThrow("Ansi").windowTitle, kTitle),
                                 "A window title saved as ANSI bytes should still match its window.");
                          Expect(MatchesSavedWindowText(FindWindowOverlayOrThrow("Utf8").windowTitle, kTitle), "A UTF-8 window title should match.");
                          Expect(!MatchesSavedWindowText(FindWindowOverlayOrThrow("Ansi").windowTitle, "Cafe - Player"),
                                 "A different window title should not match.");
                          Expect(!MatchesSavedWindowText("", ""), "An empty saved title should not match any window.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayCropMigratedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_window_overlay_crop_migrated",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[windowOverlay]]
name = "Legacy Crop"
crop_top = 4
crop_bottom = 5
crop_left = 6
crop_right = 7
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-crop-migrated");
                          const WindowOverlayConfig& overlay = FindWindowOverlayOrThrow("Legacy Crop");
                          Expect(overlay.crop_top == 8 && overlay.crop_bottom == 10 && overlay.crop_left == 12 &&
                                     overlay.crop_right == 14,
                                 "Expected legacy window overlay crop values to migrate to the v5 scale.");
                          Expect(!overlay.cropToWidth && !overlay.cropToHeight,
                                 "Expected crop-to toggles to stay disabled for migrated legacy window overlays.");
                          Expect(g_config.configVersion == GetConfigVersion(),
                                 "Expected legacy crop migration to upgrade the config to the current version.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindUnicodeStringParsedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_unicode_string_parsed",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[keyRebinds]
enabled = true
resolveRebindTargetsForHotkeys = false
toggleHotkey = []

[[keyRebinds.rebinds]]
fromKey = 74
toKey = 75
enabled = true
useCustomOutput = true
customOutputUnicode = "U+00F8"
shiftLayerEnabled = true
shiftLayerOutputUnicode = "{00D8}"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-unicode-string-parsed");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.customOutputUnicode == 0x00F8,
                                 "Expected customOutputUnicode strings to parse into Unicode code points.");
                          Expect(rebind.shiftLayerOutputUnicode == 0x00D8,
                                 "Expected shiftLayerOutputUnicode strings to parse into Unicode code points.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindEscapedUnicodeStringParsedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_escaped_unicode_string_parsed",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[keyRebinds]
enabled = true
resolveRebindTargetsForHotkeys = false
toggleHotkey = []

[[keyRebinds.rebinds]]
fromKey = 74
toKey = 75
enabled = true
useCustomOutput = true
customOutputUnicode = "\\u00f8"
shiftLayerEnabled = true
shiftLayerOutputUnicode = "\\U00D8"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-escaped-unicode-string-parsed");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.customOutputUnicode == 0x00F8,
                                 "Expected escaped customOutputUnicode strings to parse into Unicode code points.");
                          Expect(rebind.shiftLayerOutputUnicode == 0x00D8,
                                 "Expected escaped shiftLayerOutputUnicode strings to parse into Unicode code points.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindHexUnicodeStringParsedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_hex_unicode_string_parsed",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[keyRebinds]
enabled = true
resolveRebindTargetsForHotkeys = false
toggleHotkey = []

[[keyRebinds.rebinds]]
fromKey = 74
toKey = 75
enabled = true
useCustomOutput = true
customOutputUnicode = " 0x00f8 "
shiftLayerEnabled = true
shiftLayerOutputUnicode = " 0X00D8 "
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-hex-unicode-string-parsed");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.customOutputUnicode == 0x00F8,
                                 "Expected hexadecimal customOutputUnicode strings to parse into Unicode code points.");
                          Expect(rebind.shiftLayerOutputUnicode == 0x00D8,
                                 "Expected hexadecimal shiftLayerOutputUnicode strings to parse into Unicode code points.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindInvalidUnicodeDefaultedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_invalid_unicode_defaulted",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[keyRebinds]
enabled = true
resolveRebindTargetsForHotkeys = false
toggleHotkey = []

[[keyRebinds.rebinds]]
fromKey = 74
toKey = 75
enabled = true
useCustomOutput = true
customOutputUnicode = "bogus"
shiftLayerEnabled = true
shiftLayerOutputUnicode = "U+D800"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-invalid-unicode-defaulted");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.customOutputUnicode == ConfigDefaults::KEY_REBIND_CUSTOM_OUTPUT_UNICODE,
                                 "Expected invalid customOutputUnicode strings to fall back to the configured default.");
                          Expect(rebind.shiftLayerOutputUnicode == ConfigDefaults::KEY_REBIND_SHIFT_LAYER_OUTPUT_UNICODE,
                                 "Expected invalid shiftLayerOutputUnicode strings to fall back to the configured default.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindLegacyShowIndicatorMigratedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_legacy_show_indicator_migrated",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[keyRebinds]
showIndicator = true
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-legacy-show-indicator-migrated");
                          Expect(g_config.keyRebinds.indicatorMode == 1,
                                 "Expected legacy showIndicator=true to migrate to the active-only indicator mode.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindCannotTypeClearsTypedOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_cannot_type_clears_typed_output",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[keyRebinds]
enabled = true
resolveRebindTargetsForHotkeys = false
toggleHotkey = []

[[keyRebinds.rebinds]]
fromKey = 74
toKey = 36
enabled = true
useCustomOutput = true
baseOutputDisabled = true
customOutputVK = 75
customOutputUnicode = "U+00F8"
customOutputScanCode = 30
baseOutputShifted = true
shiftLayerEnabled = true
shiftLayerUsesCapsLock = true
shiftLayerOutputDisabled = true
shiftLayerOutputVK = 76
shiftLayerOutputUnicode = "U+00D8"
shiftLayerOutputShifted = true
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-cannot-type-clears-typed-output");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");

                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.useCustomOutput,
                                 "Expected cannot-type sanitization to preserve trigger-side scan overrides.");
                          Expect(rebind.customOutputScanCode == 30,
                                 "Expected cannot-type sanitization to keep the trigger-side scan override.");
                          Expect(!rebind.baseOutputDisabled,
                                 "Expected cannot-type sanitization to clear the base typed-output disabled flag.");
                          Expect(rebind.customOutputVK == 0,
                                 "Expected cannot-type sanitization to clear invalid base typed-output VK overrides.");
                          Expect(rebind.customOutputUnicode == 0,
                                 "Expected cannot-type sanitization to clear invalid base typed-output Unicode overrides.");
                          Expect(!rebind.baseOutputShifted,
                                 "Expected cannot-type sanitization to clear invalid base shifted text state.");
                          Expect(!rebind.shiftLayerEnabled,
                                 "Expected cannot-type sanitization to disable invalid shift-layer typed output.");
                          Expect(!rebind.shiftLayerUsesCapsLock,
                                 "Expected cannot-type sanitization to clear invalid shift-layer Caps Lock state.");
                          Expect(!rebind.shiftLayerOutputDisabled,
                                 "Expected cannot-type sanitization to clear invalid shift-layer disabled state.");
                          Expect(rebind.shiftLayerOutputVK == 0,
                                 "Expected cannot-type sanitization to clear invalid shift-layer VK overrides.");
                          Expect(rebind.shiftLayerOutputUnicode == 0,
                                 "Expected cannot-type sanitization to clear invalid shift-layer Unicode overrides.");
                          Expect(!rebind.shiftLayerOutputShifted,
                                 "Expected cannot-type sanitization to clear invalid shift-layer shifted text state.");

                          SaveAndReloadCurrentConfig();
                          ExpectConfigLoadSucceeded("config-load-key-rebind-cannot-type-clears-typed-output reload");
                          Expect(g_config.keyRebinds.rebinds.size() == 1,
                                 "Expected the sanitized key rebind to survive the save-and-reload roundtrip.");

                          const KeyRebind& reloadedRebind = g_config.keyRebinds.rebinds.front();
                          Expect(reloadedRebind.useCustomOutput,
                                 "Expected save sanitization to preserve trigger-side scan overrides after reload.");
                          Expect(reloadedRebind.customOutputScanCode == 30,
                                 "Expected save sanitization to preserve the trigger-side scan override after reload.");
                          Expect(reloadedRebind.customOutputVK == 0 && reloadedRebind.customOutputUnicode == 0,
                                 "Expected save sanitization to keep typed-output overrides cleared after reload.");
                          Expect(!reloadedRebind.baseOutputDisabled && !reloadedRebind.baseOutputShifted,
                                 "Expected save sanitization to keep base typed-output flags cleared after reload.");
                          Expect(!reloadedRebind.shiftLayerEnabled && !reloadedRebind.shiftLayerUsesCapsLock &&
                                     !reloadedRebind.shiftLayerOutputDisabled && !reloadedRebind.shiftLayerOutputShifted &&
                                     reloadedRebind.shiftLayerOutputVK == 0 && reloadedRebind.shiftLayerOutputUnicode == 0,
                                 "Expected save sanitization to keep shift-layer typed-output state cleared after reload.");

                          const std::string savedToml = ReadTextFileUtf8(GetCurrentConfigPath());
                          Expect(savedToml.find("customOutputVK = 0") != std::string::npos,
                                 "Expected the saved config TOML to persist a cleared base typed-output VK.");
                          Expect(savedToml.find("customOutputUnicode = 0") != std::string::npos,
                                 "Expected the saved config TOML to persist a cleared base typed-output Unicode value.");
                          Expect(savedToml.find("baseOutputDisabled = false") != std::string::npos,
                                 "Expected the saved config TOML to persist a cleared base typed-output disabled flag.");
                          Expect(savedToml.find("shiftLayerEnabled = false") != std::string::npos,
                                 "Expected the saved config TOML to persist a cleared shift-layer typed-output flag.");
                          Expect(savedToml.find("shiftLayerOutputUnicode = 0") != std::string::npos,
                                 "Expected the saved config TOML to persist a cleared shift-layer Unicode value.");
                      },
                      runMode);
}

void RunConfigPublishKeyRebindCannotTypeClearsTypedOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const std::filesystem::path root = PrepareCaseDirectory("config_publish_key_rebind_cannot_type_clears_typed_output");
    ResetGlobalTestState(root);

    Config config;
    config.keyRebinds.enabled = true;
    config.keyRebinds.resolveRebindTargetsForHotkeys = false;

    KeyRebind rebind;
    rebind.fromKey = 'J';
    rebind.toKey = VK_HOME;
    rebind.enabled = true;
    rebind.useCustomOutput = true;
    rebind.baseOutputDisabled = true;
    rebind.customOutputVK = 'K';
    rebind.customOutputUnicode = 0x00F8;
    rebind.customOutputScanCode = 30;
    rebind.baseOutputShifted = true;
    rebind.shiftLayerEnabled = true;
    rebind.shiftLayerUsesCapsLock = true;
    rebind.shiftLayerOutputDisabled = true;
    rebind.shiftLayerOutputVK = 'L';
    rebind.shiftLayerOutputUnicode = 0x00D8;
    rebind.shiftLayerOutputShifted = true;
    config.keyRebinds.rebinds.push_back(rebind);

    PublishConfigSnapshot(config);

    auto publishedConfig = GetConfigSnapshot();
    Expect(publishedConfig != nullptr,
           "Expected config publish sanitization test to publish a config snapshot.");
    Expect(publishedConfig->keyRebinds.rebinds.size() == 1,
           "Expected config publish sanitization test to publish exactly one key rebind.");

    const KeyRebind& publishedRebind = publishedConfig->keyRebinds.rebinds.front();
    Expect(publishedRebind.useCustomOutput,
           "Expected config publish sanitization to preserve trigger-side scan overrides.");
    Expect(publishedRebind.customOutputScanCode == 30,
           "Expected config publish sanitization to keep the trigger-side scan override.");
    Expect(!publishedRebind.baseOutputDisabled && !publishedRebind.baseOutputShifted,
           "Expected config publish sanitization to clear base typed-output flags.");
    Expect(publishedRebind.customOutputVK == 0 && publishedRebind.customOutputUnicode == 0,
           "Expected config publish sanitization to clear base typed-output overrides.");
    Expect(!publishedRebind.shiftLayerEnabled && !publishedRebind.shiftLayerUsesCapsLock &&
               !publishedRebind.shiftLayerOutputDisabled && !publishedRebind.shiftLayerOutputShifted &&
               publishedRebind.shiftLayerOutputVK == 0 && publishedRebind.shiftLayerOutputUnicode == 0,
           "Expected config publish sanitization to clear shift-layer typed-output state.");

    if (runMode == TestRunMode::Visual) {
        RunVisualLoop(window, "config-publish-key-rebind-cannot-type-clears-typed-output", &RenderInteractiveSettingsFrame);
    }
}

void RunConfigLoadFullscreenStretchRepairedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_fullscreen_stretch_repaired",
                      []() {
                          Config config;
                          config.defaultMode = "Fullscreen";

                          ModeConfig fullscreenMode;
                          fullscreenMode.id = "Fullscreen";
                          fullscreenMode.width = 0;
                          fullscreenMode.height = 0;
                          fullscreenMode.manualWidth = 0;
                          fullscreenMode.manualHeight = 0;
                          fullscreenMode.stretch.enabled = false;
                          fullscreenMode.stretch.x = 33;
                          fullscreenMode.stretch.y = 44;
                          fullscreenMode.stretch.width = 55;
                          fullscreenMode.stretch.height = 66;
                          config.modes.push_back(fullscreenMode);

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-fullscreen-stretch-repaired");
                          const ModeConfig& fullscreenMode = FindModeOrThrow("Fullscreen");
                          Expect(fullscreenMode.width > 0 && fullscreenMode.height > 0,
                                 "Expected Fullscreen mode dimensions to repair to valid values.");
                          Expect(fullscreenMode.manualWidth == fullscreenMode.width && fullscreenMode.manualHeight == fullscreenMode.height,
                                 "Expected Fullscreen manual dimensions to repair alongside the live dimensions.");
                          Expect(fullscreenMode.stretch.enabled, "Expected Fullscreen stretch to be forced on during load.");
                          Expect(fullscreenMode.stretch.x == 0 && fullscreenMode.stretch.y == 0,
                                 "Expected Fullscreen stretch origin to reset to the top-left corner.");
                          Expect(fullscreenMode.stretch.width == fullscreenMode.width &&
                                     fullscreenMode.stretch.height == fullscreenMode.height,
                                 "Expected Fullscreen stretch bounds to match the repaired mode dimensions.");
                      },
                      runMode);
}

        void RunConfigLoadFullscreenManualDimensionsPreservedTest(TestRunMode runMode = TestRunMode::Automated) {
            RunConfigLoadCase("config_load_fullscreen_manual_dimensions_preserved",
                     []() {
                         Config config;
                         config.defaultMode = "Fullscreen";

                         ModeConfig fullscreenMode;
                         fullscreenMode.id = "Fullscreen";
                         fullscreenMode.useRelativeSize = false;
                         fullscreenMode.relativeWidth = -1.0f;
                         fullscreenMode.relativeHeight = -1.0f;
                         fullscreenMode.width = 1280;
                         fullscreenMode.height = 720;
                         fullscreenMode.manualWidth = 1280;
                         fullscreenMode.manualHeight = 720;
                         fullscreenMode.stretch.enabled = false;
                         fullscreenMode.stretch.x = 33;
                         fullscreenMode.stretch.y = 44;
                         fullscreenMode.stretch.width = 55;
                         fullscreenMode.stretch.height = 66;
                         config.modes.push_back(fullscreenMode);

                         WriteConfigFixtureToDisk(config);
                     },
                     []() {
                         ExpectConfigLoadSucceeded("config-load-fullscreen-manual-dimensions-preserved");
                         const ModeConfig& fullscreenMode = FindModeOrThrow("Fullscreen");

                         Expect(!fullscreenMode.useRelativeSize,
                             "Expected Fullscreen manual sizing to stay in manual-pixel mode after recalculation.");
                         Expect(fullscreenMode.relativeWidth < 0.0f && fullscreenMode.relativeHeight < 0.0f,
                             "Expected Fullscreen manual sizing to keep relative dimensions disabled.");
                         Expect(fullscreenMode.width == 1280 && fullscreenMode.height == 720,
                             "Expected Fullscreen manual render dimensions to preserve the configured internal size.");
                         Expect(fullscreenMode.manualWidth == 1280 && fullscreenMode.manualHeight == 720,
                             "Expected Fullscreen manual dimensions to preserve their persisted values.");
                         Expect(fullscreenMode.stretch.enabled, "Expected Fullscreen stretch to remain forced on.");
                         Expect(fullscreenMode.stretch.x == 0 && fullscreenMode.stretch.y == 0,
                             "Expected Fullscreen stretch origin to stay pinned to the top-left corner.");
                     },
                     runMode);
        }

        // A new profile is written before the game has a window, when the only size to know is that of the monitor.
        void RunConfigLoadFullscreenFormulasFollowWindowTest(TestRunMode runMode = TestRunMode::Automated) {
            RunConfigLoadCase("config_load_fullscreen_formulas_follow_window",
                     []() {
                         WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[mode]]
id = "Fullscreen"
width = "screenWidth"
height = "screenHeight"
useRelativeSize = false
)");
                     },
                     []() {
                         ExpectConfigLoadSucceeded("config-load-fullscreen-formulas-follow-window");
                         Config config = g_config;
                         ModeConfig& mode = config.modes[static_cast<size_t>(&FindModeOrThrow("Fullscreen") - g_config.modes.data())];
                         Expect(mode.useRelativeSize && mode.relativeWidth == 1.0f && mode.relativeHeight == 1.0f,
                             "Expected the formulas for the whole window to become 100%.");
                         RecalculateModeDimensions(config, 801, 603);
                         Expect(mode.width == 801 && mode.height == 603, "Expected Fullscreen to get the size of the window.");

                         toml::table table = toml::parse("id = 'Fullscreen'\nwidth = 'screenWidth / 2'\nheight = 'screenHeight - 3'");
                         ModeConfigFromToml(table, mode);
                         RecalculateModeDimensions(config, 800, 603);
                         Expect(mode.width == 400 && mode.height == 600, "Expected other formulas of Fullscreen to follow the window too.");
                         RecalculateModeDimensions(config, 400, 303);
                         Expect(mode.width == 200 && mode.height == 300, "Expected them to follow it again after a resize.");
                     },
                     runMode);
        }

        void RunConfigLoadFullscreenRelativeDimensionsPreservedTest(TestRunMode runMode = TestRunMode::Automated) {
            constexpr float kRelativeWidth = 0.625f;
            constexpr float kRelativeHeight = 0.4f;
            int expectedWidth = 1;
            int expectedHeight = 1;

            RunConfigLoadCase("config_load_fullscreen_relative_dimensions_preserved",
                     [&]() {
                         Config config;
                         config.defaultMode = "Fullscreen";

                         ModeConfig fullscreenMode;
                         fullscreenMode.id = "Fullscreen";
                         fullscreenMode.useRelativeSize = true;
                         fullscreenMode.relativeWidth = kRelativeWidth;
                         fullscreenMode.relativeHeight = kRelativeHeight;
                         fullscreenMode.width = 999;
                         fullscreenMode.height = 555;
                         fullscreenMode.manualWidth = 1234;
                         fullscreenMode.manualHeight = 678;
                         fullscreenMode.stretch.enabled = false;
                         fullscreenMode.stretch.x = 33;
                         fullscreenMode.stretch.y = 44;
                         fullscreenMode.stretch.width = 55;
                         fullscreenMode.stretch.height = 66;
                         config.modes.push_back(fullscreenMode);

                         const int liveScreenWidth = (std::max)(1, GetCachedWindowWidth());
                         const int liveScreenHeight = (std::max)(1, GetCachedWindowHeight());
                         expectedWidth = (std::max)(1, static_cast<int>(std::lround(kRelativeWidth * static_cast<float>(liveScreenWidth))));
                         expectedHeight = (std::max)(1, static_cast<int>(std::lround(kRelativeHeight * static_cast<float>(liveScreenHeight))));

                         WriteConfigFixtureToDisk(config);
                     },
                     [&]() {
                         ExpectConfigLoadSucceeded("config-load-fullscreen-relative-dimensions-preserved");
                         const ModeConfig& fullscreenMode = FindModeOrThrow("Fullscreen");

                         Expect(fullscreenMode.useRelativeSize,
                             "Expected Fullscreen percentage sizing to stay marked as relative after recalculation.");
                         ExpectFloatNear(fullscreenMode.relativeWidth, kRelativeWidth,
                                "Expected Fullscreen relativeWidth to preserve the configured percentage.");
                         ExpectFloatNear(fullscreenMode.relativeHeight, kRelativeHeight,
                                "Expected Fullscreen relativeHeight to preserve the configured percentage.");
                         Expect(fullscreenMode.width == expectedWidth,
                             "Expected Fullscreen relative width to be recomputed from the live client width.");
                         Expect(fullscreenMode.height == expectedHeight,
                             "Expected Fullscreen relative height to be recomputed from the live client height.");
                         Expect(fullscreenMode.manualWidth == 1234 && fullscreenMode.manualHeight == 678,
                             "Expected Fullscreen relative sizing to preserve the persisted manual fallback dimensions.");
                         Expect(fullscreenMode.stretch.enabled, "Expected Fullscreen stretch to remain forced on.");
                         Expect(fullscreenMode.stretch.x == 0 && fullscreenMode.stretch.y == 0,
                             "Expected Fullscreen stretch origin to stay pinned to the top-left corner.");
                     },
                     runMode);
        }

        struct CapturedConfigOriginalWindowMessage {
            UINT message = 0;
            WPARAM wParam = 0;
            LPARAM lParam = 0;
        };

        static std::vector<CapturedConfigOriginalWindowMessage> g_capturedConfigOriginalWindowMessages;

        static LRESULT CALLBACK CaptureConfigOriginalWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
            (void)hwnd;
            g_capturedConfigOriginalWindowMessages.push_back({ message, wParam, lParam });
            return 0;
        }

        void RunFullscreenRelativeExternalResizeSkipsStaleResendTest(TestRunMode runMode = TestRunMode::Automated) {
            DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
            const std::filesystem::path root = PrepareCaseDirectory("fullscreen_relative_external_resize_skips_stale_resend");
            ResetGlobalTestState(root);

            RECT initialClientRect{};
            Expect(GetClientRect(window.hwnd(), &initialClientRect) != FALSE,
                "Expected to read the initial client rect for the Fullscreen external-resize regression test.");
            const int initialClientW = initialClientRect.right - initialClientRect.left;
            const int initialClientH = initialClientRect.bottom - initialClientRect.top;
            Expect(initialClientW > 0 && initialClientH > 0,
                "Expected the Fullscreen external-resize regression test window to have a valid initial client size.");
            UpdateCachedWindowMetricsFromSize(initialClientW, initialClientH);

            g_config = Config();
            g_config.defaultMode = "Fullscreen";
            g_config.restoreWindowedModeOnFullscreenExit = false;

            ModeConfig fullscreenMode;
            fullscreenMode.id = "Fullscreen";
            fullscreenMode.useRelativeSize = true;
            fullscreenMode.relativeWidth = 0.8f;
            fullscreenMode.relativeHeight = 0.7f;
            fullscreenMode.width = (std::max)(1, static_cast<int>(std::lround(fullscreenMode.relativeWidth * static_cast<float>(initialClientW))));
            fullscreenMode.height = (std::max)(1, static_cast<int>(std::lround(fullscreenMode.relativeHeight * static_cast<float>(initialClientH))));
            fullscreenMode.manualWidth = fullscreenMode.width;
            fullscreenMode.manualHeight = fullscreenMode.height;
            fullscreenMode.stretch.enabled = true;
            fullscreenMode.stretch.x = 0;
            fullscreenMode.stretch.y = 0;
            fullscreenMode.stretch.width = initialClientW;
            fullscreenMode.stretch.height = initialClientH;
            g_config.modes.push_back(fullscreenMode);
            PublishConfigSnapshot();
            g_configLoaded.store(true, std::memory_order_release);

            {
             std::lock_guard<std::mutex> lock(g_modeIdMutex);
             g_currentModeId = "Fullscreen";
             const int nextIndex = 1 - g_currentModeIdIndex.load(std::memory_order_relaxed);
             g_modeIdBuffers[nextIndex] = "Fullscreen";
             g_currentModeIdIndex.store(nextIndex, std::memory_order_release);
            }

            constexpr int kSentinelRequestedW = 321;
            constexpr int kSentinelRequestedH = 654;
            Expect(RequestWindowClientResize(window.hwnd(), kSentinelRequestedW, kSentinelRequestedH, "test:prime_resize_state"),
                "Expected to prime requested resize state for the Fullscreen external-resize regression test.");
            Expect(window.PumpMessages(), "Expected the Fullscreen external-resize regression test window to stay open after priming.");

            const int staleCachedW = (std::max)(1, initialClientW - 37);
            const int staleCachedH = (std::max)(1, initialClientH - 23);
            Expect(staleCachedW != initialClientW || staleCachedH != initialClientH,
                "Expected the Fullscreen external-resize regression test to stage a stale cached client size.");
            UpdateCachedWindowMetricsFromSize(staleCachedW, staleCachedH);

            // Minecraft 26.2's Vulkan startup can leave the windowed WGL
            // bootstrap viewport here. Native Vulkan will not issue a later
            // glViewport call to replace it after the client becomes fullscreen.
            g_showGui.store(false, std::memory_order_release);
            SetLatestGameViewportSizeForTests(854, 480);
            int stagedViewportW = 0;
            int stagedViewportH = 0;
            Expect(GetLatestGameViewportSize(stagedViewportW, stagedViewportH) &&
                       stagedViewportW == 854 && stagedViewportH == 480,
                "Expected the Fullscreen external-resize regression test to stage a stale windowed game viewport.");

            WINDOWPOS pos{};
            pos.hwnd = window.hwnd();
            pos.cx = initialClientW;
            pos.cy = initialClientH;
            pos.flags = SWP_NOACTIVATE | SWP_NOMOVE;

            const HWND previousSubclassedHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
            const WNDPROC previousOriginalWndProc = g_originalWndProc;
            g_subclassedHwnd.store(window.hwnd(), std::memory_order_release);
            g_originalWndProc = &DefWindowProcW;

            try {
             (void)SubclassedWndProc(window.hwnd(), WM_WINDOWPOSCHANGED, 0, reinterpret_cast<LPARAM>(&pos));
            } catch (...) {
             g_originalWndProc = previousOriginalWndProc;
             g_subclassedHwnd.store(previousSubclassedHwnd, std::memory_order_release);
             throw;
            }

            g_originalWndProc = previousOriginalWndProc;
            g_subclassedHwnd.store(previousSubclassedHwnd, std::memory_order_release);

            int viewportAfterResizeW = 0;
            int viewportAfterResizeH = 0;
            Expect(!GetLatestGameViewportSize(viewportAfterResizeW, viewportAfterResizeH),
                "Expected a confirmed client resize to invalidate stale windowed viewport dimensions before translating fullscreen mouse input.");

            struct ScopedCursorOverrideReset {
                ~ScopedCursorOverrideReset() { SetCursorVisibilityOverrideForTests(false, false); }
            } cursorOverrideReset;
            SetCursorVisibilityOverrideForTests(true, true);

            const int mouseClientX = initialClientW / 2;
            const int mouseClientY = initialClientH / 2;
            LPARAM translatedMouse = MAKELPARAM(mouseClientX, mouseClientY);
            const InputHandlerResult mouseResult =
                HandleMouseCoordinateTranslationPhase(window.hwnd(), WM_MOUSEMOVE, 0, translatedMouse);
            const int translatedMouseX = static_cast<int>(static_cast<short>(LOWORD(translatedMouse)));
            const int translatedMouseY = static_cast<int>(static_cast<short>(HIWORD(translatedMouse)));
            const int expectedMouseX = static_cast<int>(static_cast<float>(mouseClientX) *
                (static_cast<float>(fullscreenMode.width) / static_cast<float>(initialClientW)));
            const int expectedMouseY = static_cast<int>(static_cast<float>(mouseClientY) *
                (static_cast<float>(fullscreenMode.height) / static_cast<float>(initialClientH)));

            Expect(!mouseResult.consumed,
                "Expected fullscreen mouse translation to rewrite the client coordinates without consuming the message.");
            Expect(translatedMouseX == expectedMouseX && translatedMouseY == expectedMouseY,
                "Expected fullscreen mouse translation to use the current mode after invalidating the stale windowed viewport.");
            Expect(translatedMouseX != 427 || translatedMouseY != 240,
                "Expected fullscreen mouse translation to stop mapping through the stale 854x480 Vulkan bootstrap viewport.");

            int requestedW = 0;
            int requestedH = 0;
            int previousRequestedW = 0;
            int previousRequestedH = 0;
            Expect(GetRecentRequestedWindowClientResizes(requestedW, requestedH, previousRequestedW, previousRequestedH),
                "Expected requested resize history to be available for the Fullscreen external-resize regression test.");
            Expect(requestedW == kSentinelRequestedW && requestedH == kSentinelRequestedH,
                "Expected external resize handling to avoid reposting stale Fullscreen relative WM_SIZE before logic-thread recalculation.");

            if (runMode == TestRunMode::Visual) {
             RunVisualLoop(window, "fullscreen-relative-external-resize-skips-stale-resend", &RenderInteractiveSettingsFrame);
            }
        }

        void RunFullscreenRelativeOsWmSizeOverridesComputedDimensionsTest(TestRunMode runMode = TestRunMode::Automated) {
            (void)runMode;

            DummyWindow window(kWindowWidth, kWindowHeight, false);
            const std::filesystem::path root = PrepareCaseDirectory("fullscreen_relative_os_wmsize_overrides_computed_dimensions");
            ResetGlobalTestState(root);

            RECT clientRect{};
            Expect(GetClientRect(window.hwnd(), &clientRect) != FALSE,
                "Expected the Fullscreen WM_SIZE override regression test window to expose a client rect.");
            const int clientW = clientRect.right - clientRect.left;
            const int clientH = clientRect.bottom - clientRect.top;
            Expect(clientW > 0 && clientH > 0,
                "Expected the Fullscreen WM_SIZE override regression test window to expose a positive client size.");
            UpdateCachedWindowMetricsFromSize(clientW, clientH);

            constexpr float kRelativeWidth = 0.8f;
            constexpr float kRelativeHeight = 0.7f;
            constexpr int kSentinelRequestedW = 321;
            constexpr int kSentinelRequestedH = 654;

            g_config = Config();
            g_config.defaultMode = "Fullscreen";
            g_config.restoreWindowedModeOnFullscreenExit = false;

            ModeConfig fullscreenMode;
            fullscreenMode.id = "Fullscreen";
            fullscreenMode.useRelativeSize = true;
            fullscreenMode.relativeWidth = kRelativeWidth;
            fullscreenMode.relativeHeight = kRelativeHeight;
            fullscreenMode.width = 111;
            fullscreenMode.height = 222;
            fullscreenMode.manualWidth = 111;
            fullscreenMode.manualHeight = 222;
            fullscreenMode.stretch.enabled = true;
            fullscreenMode.stretch.x = 0;
            fullscreenMode.stretch.y = 0;
            fullscreenMode.stretch.width = clientW;
            fullscreenMode.stretch.height = clientH;
            g_config.modes.push_back(fullscreenMode);
            PublishConfigSnapshot();
            g_configLoaded.store(true, std::memory_order_release);

            {
             std::lock_guard<std::mutex> lock(g_modeIdMutex);
             g_currentModeId = "Fullscreen";
             const int nextIndex = 1 - g_currentModeIdIndex.load(std::memory_order_relaxed);
             g_modeIdBuffers[nextIndex] = "Fullscreen";
             g_currentModeIdIndex.store(nextIndex, std::memory_order_release);
            }

            const int expectedWidth = (std::max)(1, static_cast<int>(std::lround(kRelativeWidth * static_cast<float>(clientW))));
            const int expectedHeight = (std::max)(1, static_cast<int>(std::lround(kRelativeHeight * static_cast<float>(clientH))));
            Expect(expectedWidth != clientW || expectedHeight != clientH,
                "Expected the Fullscreen WM_SIZE override regression test to use an internal render size different from the live client size.");

            RememberRequestedWindowClientResize(kSentinelRequestedW, kSentinelRequestedH);

            const HWND previousSubclassedHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
            const WNDPROC previousOriginalWndProc = g_originalWndProc;
            g_subclassedHwnd.store(window.hwnd(), std::memory_order_release);
            g_originalWndProc = &CaptureConfigOriginalWndProc;
            g_capturedConfigOriginalWindowMessages.clear();

            try {
             (void)SubclassedWndProc(window.hwnd(), WM_SIZE, SIZE_RESTORED, MAKELPARAM(clientW, clientH));

             Expect(g_capturedConfigOriginalWindowMessages.size() == 1,
                 "Expected the Fullscreen WM_SIZE override regression test to forward exactly one WM_SIZE to the original window proc.");
             Expect(g_capturedConfigOriginalWindowMessages.front().message == WM_SIZE,
                 "Expected the Fullscreen WM_SIZE override regression test to forward a WM_SIZE message.");
             Expect(LOWORD(g_capturedConfigOriginalWindowMessages.front().lParam) == expectedWidth &&
                        HIWORD(g_capturedConfigOriginalWindowMessages.front().lParam) == expectedHeight,
                 "Expected OS-originated Fullscreen WM_SIZE to be overridden with the computed internal render size.");

             int requestedW = 0;
             int requestedH = 0;
             int previousRequestedW = 0;
             int previousRequestedH = 0;
             Expect(GetRecentRequestedWindowClientResizes(requestedW, requestedH, previousRequestedW, previousRequestedH),
                 "Expected the Fullscreen WM_SIZE override regression test to populate requested resize history.");
             Expect(requestedW == expectedWidth && requestedH == expectedHeight,
                 "Expected OS-originated Fullscreen WM_SIZE overrides to update the requested resize history to the computed size.");
             Expect(previousRequestedW == kSentinelRequestedW && previousRequestedH == kSentinelRequestedH,
                 "Expected OS-originated Fullscreen WM_SIZE overrides to replace the previous requested resize history entry.");

             g_capturedConfigOriginalWindowMessages.clear();
             (void)SubclassedWndProc(window.hwnd(), WM_SIZE, SIZE_RESTORED, MAKELPARAM(expectedWidth, expectedHeight));

             Expect(g_capturedConfigOriginalWindowMessages.size() == 1,
                 "Expected the Fullscreen WM_SIZE override regression test to forward the synthetic WM_SIZE once.");
             Expect(LOWORD(g_capturedConfigOriginalWindowMessages.front().lParam) == expectedWidth &&
                        HIWORD(g_capturedConfigOriginalWindowMessages.front().lParam) == expectedHeight,
                 "Expected Toolscreen-posted Fullscreen WM_SIZE to pass through without being recomputed again.");
            } catch (...) {
             g_originalWndProc = previousOriginalWndProc;
             g_subclassedHwnd.store(previousSubclassedHwnd, std::memory_order_release);
             g_capturedConfigOriginalWindowMessages.clear();
             throw;
            }

            g_originalWndProc = previousOriginalWndProc;
            g_subclassedHwnd.store(previousSubclassedHwnd, std::memory_order_release);
            g_capturedConfigOriginalWindowMessages.clear();
        }

        void RunFullscreenRelativeDisplayDimensionsFollowWindowResizeTest(TestRunMode runMode = TestRunMode::Automated) {
            (void)runMode;

            ModeConfig fullscreenMode;
            fullscreenMode.id = "Fullscreen";
            fullscreenMode.useRelativeSize = true;
            fullscreenMode.relativeWidth = 0.75f;
            fullscreenMode.relativeHeight = 0.6f;
            fullscreenMode.width = 1200;
            fullscreenMode.height = 700;

            const int initialScreenW = 1600;
            const int initialScreenH = 900;
            const int resizedScreenW = 1937;
            const int resizedScreenH = 1113;

            const int initialDisplayedWidth = ResolveModeDisplayWidth(fullscreenMode, initialScreenW, initialScreenH);
            const int initialDisplayedHeight = ResolveModeDisplayHeight(fullscreenMode, initialScreenW, initialScreenH);
            const int resizedDisplayedWidth = ResolveModeDisplayWidth(fullscreenMode, resizedScreenW, resizedScreenH);
            const int resizedDisplayedHeight = ResolveModeDisplayHeight(fullscreenMode, resizedScreenW, resizedScreenH);

            Expect(initialDisplayedWidth == static_cast<int>(std::lround(fullscreenMode.relativeWidth * static_cast<float>(initialScreenW))),
                "Expected Fullscreen relative display width to resolve from the initial client width.");
            Expect(initialDisplayedHeight == static_cast<int>(std::lround(fullscreenMode.relativeHeight * static_cast<float>(initialScreenH))),
                "Expected Fullscreen relative display height to resolve from the initial client height.");
            Expect(resizedDisplayedWidth == static_cast<int>(std::lround(fullscreenMode.relativeWidth * static_cast<float>(resizedScreenW))),
                "Expected Fullscreen relative display width to follow the resized client width immediately.");
            Expect(resizedDisplayedHeight == static_cast<int>(std::lround(fullscreenMode.relativeHeight * static_cast<float>(resizedScreenH))),
                "Expected Fullscreen relative display height to follow the resized client height immediately.");
            Expect(fullscreenMode.width == 1200 && fullscreenMode.height == 700,
                "Expected display-only relative dimension resolution to avoid mutating the stored Fullscreen GUI dimensions.");
        }

        void RunFullscreenRelativeGuiPublishPreservesRecalculatedSizeTest(TestRunMode runMode = TestRunMode::Automated) {
            DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
            const std::filesystem::path root = PrepareCaseDirectory("fullscreen_relative_gui_publish_preserves_recalculated_size");
            ResetGlobalTestState(root);

            RECT initialClientRect{};
            Expect(GetClientRect(window.hwnd(), &initialClientRect) != FALSE,
                "Expected to read the initial client rect for the Fullscreen GUI publish regression test.");
            const int initialClientW = initialClientRect.right - initialClientRect.left;
            const int initialClientH = initialClientRect.bottom - initialClientRect.top;
            Expect(initialClientW > 0 && initialClientH > 0,
                "Expected the Fullscreen GUI publish regression test window to have a valid initial client size.");
            UpdateCachedWindowMetricsFromSize(initialClientW, initialClientH);

            constexpr float kRelativeWidth = 0.8f;
            constexpr float kRelativeHeight = 0.7f;

            g_config = Config();
            g_sharedConfig = Config();
            g_config.defaultMode = "Fullscreen";

            ModeConfig fullscreenMode;
            fullscreenMode.id = "Fullscreen";
            fullscreenMode.useRelativeSize = true;
            fullscreenMode.relativeWidth = kRelativeWidth;
            fullscreenMode.relativeHeight = kRelativeHeight;
            fullscreenMode.width = (std::max)(1, static_cast<int>(std::lround(kRelativeWidth * static_cast<float>(initialClientW))));
            fullscreenMode.height = (std::max)(1, static_cast<int>(std::lround(kRelativeHeight * static_cast<float>(initialClientH))));
            fullscreenMode.manualWidth = fullscreenMode.width;
            fullscreenMode.manualHeight = fullscreenMode.height;
            fullscreenMode.stretch.enabled = true;
            fullscreenMode.stretch.x = 0;
            fullscreenMode.stretch.y = 0;
            fullscreenMode.stretch.width = initialClientW;
            fullscreenMode.stretch.height = initialClientH;
            g_config.modes.push_back(fullscreenMode);

            PublishGuiConfigSnapshot();

            const int resizedClientW = initialClientW + 137;
            const int resizedClientH = initialClientH + 91;
            UpdateCachedWindowMetricsFromSize(resizedClientW, resizedClientH);

            auto publishedBeforeGuiEdit = GetConfigSnapshot();
            Expect(publishedBeforeGuiEdit != nullptr,
                "Expected a published config snapshot before staging the Fullscreen GUI publish regression.");

            Config runtimeResolvedConfig = *publishedBeforeGuiEdit;
            RecalculateModeDimensions(runtimeResolvedConfig, resizedClientW, resizedClientH);
            PublishConfigSnapshot(runtimeResolvedConfig);

            const int staleWidth = g_config.modes.front().width;
            const int staleHeight = g_config.modes.front().height;
            const int expectedWidth = (std::max)(1, static_cast<int>(std::lround(kRelativeWidth * static_cast<float>(resizedClientW))));
            const int expectedHeight = (std::max)(1, static_cast<int>(std::lround(kRelativeHeight * static_cast<float>(resizedClientH))));
            Expect(staleWidth != expectedWidth || staleHeight != expectedHeight,
                "Expected the editable GUI config to keep stale Fullscreen dimensions before the unrelated GUI publish.");

            WindowOverlayConfig overlay;
            overlay.name = "GUI Publish Overlay";
            overlay.relativeTo = "centerViewport";
            g_config.windowOverlays.push_back(overlay);
            g_configIsDirty.store(true, std::memory_order_release);

            PublishGuiConfigSnapshot();

            auto publishedAfterGuiEdit = GetConfigSnapshot();
            Expect(publishedAfterGuiEdit != nullptr,
                "Expected a published config snapshot after the unrelated GUI publish.");

            const ModeConfig* publishedFullscreen = GetModeFromSnapshotOrFallback(*publishedAfterGuiEdit, "Fullscreen");
            Expect(publishedFullscreen != nullptr,
                "Expected the published config snapshot to still contain the Fullscreen mode after the unrelated GUI publish.");
            Expect(publishedFullscreen->useRelativeSize,
                "Expected the unrelated GUI publish to preserve Fullscreen relative sizing.");
            ExpectFloatNear(publishedFullscreen->relativeWidth, kRelativeWidth,
                "Expected the unrelated GUI publish to preserve the Fullscreen relative width percentage.");
            ExpectFloatNear(publishedFullscreen->relativeHeight, kRelativeHeight,
                "Expected the unrelated GUI publish to preserve the Fullscreen relative height percentage.");
            Expect(publishedFullscreen->width == expectedWidth,
                "Expected the unrelated GUI publish to keep the logic-thread-recalculated Fullscreen width.");
            Expect(publishedFullscreen->height == expectedHeight,
                "Expected the unrelated GUI publish to keep the logic-thread-recalculated Fullscreen height.");
            Expect(publishedFullscreen->stretch.enabled,
                "Expected the unrelated GUI publish to preserve Fullscreen stretch output.");
            Expect(publishedFullscreen->stretch.x == 0 && publishedFullscreen->stretch.y == 0,
                "Expected the unrelated GUI publish to keep the Fullscreen stretch origin pinned to the top-left corner.");
            Expect(publishedFullscreen->stretch.width == resizedClientW && publishedFullscreen->stretch.height == resizedClientH,
                "Expected the unrelated GUI publish to keep the Fullscreen stretch size aligned with the resized client area.");
            Expect(publishedAfterGuiEdit->windowOverlays.size() == 1 && publishedAfterGuiEdit->windowOverlays.front().name == overlay.name,
                "Expected the unrelated GUI publish to still apply the overlay edit while preserving recalculated Fullscreen dimensions.");

            if (runMode == TestRunMode::Visual) {
             RunVisualLoop(window, "fullscreen-relative-gui-publish-preserves-recalculated-size", &RenderInteractiveSettingsFrame);
            }
        }

void RunConfigLoadPreemptiveSyncExistingModeTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_preemptive_sync_existing_mode",
                      []() {
                          Config config;
                          config.defaultMode = "EyeZoom";

                          ModeConfig eyezoomMode;
                          eyezoomMode.id = "EyeZoom";
                          eyezoomMode.width = 640;
                          eyezoomMode.height = 1200;
                          eyezoomMode.manualWidth = 640;
                          eyezoomMode.manualHeight = 1200;
                          config.modes.push_back(eyezoomMode);

                          ModeConfig preemptiveMode;
                          preemptiveMode.id = "Preemptive";
                          preemptiveMode.width = 123;
                          preemptiveMode.height = 456;
                          preemptiveMode.manualWidth = 123;
                          preemptiveMode.manualHeight = 456;
                          preemptiveMode.useRelativeSize = true;
                          preemptiveMode.relativeWidth = 0.5f;
                          preemptiveMode.relativeHeight = 0.25f;
                          config.modes.push_back(preemptiveMode);

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-preemptive-sync-existing-mode");
                          const ModeConfig& eyezoomMode = FindModeOrThrow("EyeZoom");
                          const ModeConfig& preemptiveMode = FindModeOrThrow("Preemptive");
                          Expect(preemptiveMode.width == eyezoomMode.width && preemptiveMode.height == eyezoomMode.height,
                                 "Expected Preemptive mode dimensions to sync to EyeZoom during load.");
                          Expect(preemptiveMode.manualWidth == eyezoomMode.manualWidth &&
                                     preemptiveMode.manualHeight == eyezoomMode.manualHeight,
                                 "Expected Preemptive manual dimensions to sync to EyeZoom during load.");
                          Expect(!preemptiveMode.useRelativeSize && preemptiveMode.relativeWidth < 0.0f &&
                                     preemptiveMode.relativeHeight < 0.0f,
                                 "Expected Preemptive relative sizing to clear when it is resynced from EyeZoom.");
                      },
                      runMode);
}

void RunConfigLoadThinMinWidthEnforcedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_thin_min_width_enforced",
                      []() {
                          Config config;
                          config.defaultMode = "Thin";

                          ModeConfig thinMode;
                          thinMode.id = "Thin";
                          thinMode.width = 100;
                          thinMode.height = 700;
                          thinMode.manualWidth = 100;
                          thinMode.manualHeight = 700;
                          config.modes.push_back(thinMode);

                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-thin-min-width-enforced");
                          const ModeConfig& thinMode = FindModeOrThrow("Thin");
                          Expect(thinMode.width == 330, "Expected Thin mode width to clamp to the hard minimum during load.");
                      },
                      runMode);
}

// INST_MC_DIR must survive characters outside the ANSI code page and paths longer than MAX_PATH.
void RunInstanceDirectoryUnicodePathTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path instance = PrepareCaseDirectory("instance_directory_unicode_path") / L"\u65e5\u672c\u8a9e \u0159";
    std::filesystem::create_directories(instance);
    std::ofstream(instance / L"mmc-pack.json", std::ios::binary)
        << R"({"components":[{"cachedName":"Minecraft","version":"1.16.1"}]})";

    const std::wstring previous = GetEnvironmentVariableWide(L"INST_MC_DIR");
    const std::wstring minecraftDir = (instance / L".minecraft").wstring();
    SetEnvironmentVariableW(L"INST_MC_DIR", minecraftDir.c_str());
    const std::wstring readBack = GetEnvironmentVariableWide(L"INST_MC_DIR");
    const GameVersion version = GetGameVersionFromCommandLine();

    const std::wstring longDir = L"C:\\" + std::wstring(400, L'\u65e5');
    SetEnvironmentVariableW(L"INST_MC_DIR", longDir.c_str());
    const std::wstring longReadBack = GetEnvironmentVariableWide(L"INST_MC_DIR");
    SetEnvironmentVariableW(L"INST_MC_DIR", nullptr);
    const std::wstring unset = GetEnvironmentVariableWide(L"INST_MC_DIR");
    if (!previous.empty()) SetEnvironmentVariableW(L"INST_MC_DIR", previous.c_str());

    Expect(readBack == minecraftDir, "Expected INST_MC_DIR to keep its non-ASCII characters.");
    Expect(version.valid && version.major == 1 && version.minor == 16 && version.patch == 1,
           "Expected the game version to be read from mmc-pack.json in a non-ASCII instance folder.");
    Expect(longReadBack == longDir, "Expected INST_MC_DIR to be read in full when it is longer than MAX_PATH.");
    Expect(unset.empty(), "Expected an unset INST_MC_DIR to read as empty.");
}

// Builds the upload for a game in root / "game" that has this latest.log.
static std::string BuildUploadForGameLog(const std::filesystem::path& root, const std::string& minecraftLog) {
    const std::filesystem::path game = root / "game";
    std::filesystem::create_directories(game / "logs");
    std::ofstream(game / "logs" / "latest.log", std::ios::binary) << minecraftLog;

    const std::wstring previous = GetEnvironmentVariableWide(L"INST_MC_DIR");
    const std::filesystem::path previousDirectory = std::filesystem::current_path();
    SetEnvironmentVariableW(L"INST_MC_DIR", nullptr);
    std::filesystem::current_path(game);
    std::string bundle;
    std::string error;
    const bool built = BuildDebugInfoUploadText(bundle, error);
    std::filesystem::current_path(previousDirectory);
    if (!previous.empty()) SetEnvironmentVariableW(L"INST_MC_DIR", previous.c_str());

    Expect(built, "Expected the upload text to be built: " + error);
    return bundle;
}

void RunUploadWithoutInstanceDirectoryTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("upload_without_instance_directory");
    ResetGlobalTestState(root);
    std::string log = "[Client thread/INFO]: (Session ID is token:abc123:0123)\r\n(Session ID is token:abc123\n";
    for (int i = 1; i <= 40000; ++i) { log += "game line " + std::to_string(i) + "\n"; }
    const std::string bundle = BuildUploadForGameLog(root, log);

    Expect(bundle.find("game line 40000\n") != std::string::npos, "Expected the game's log to be found without INST_MC_DIR.");
    Expect(bundle.find("abc123") == std::string::npos && bundle.find("(Session ID is <hidden>)\r\n(Session ID is <hidden>\n") != std::string::npos,
           "Expected the login token to be hidden in the game's log.");
    Expect(std::count(bundle.begin(), bundle.end(), '\n') <= 25000, "Expected the upload to fit the line limit of the service.");
    const size_t config = bundle.find("configVersion");
    Expect(config != std::string::npos && config < bundle.find("game line 1\n"), "Expected the config to come before the logs.");
}

void RunUploadHidesPlayerTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::string uuid = "0123abcd-4567-89ef-0123-456789abcdef";
    const std::string uuidDigits = "0123abcd456789ef0123456789abcdef";
    struct GameLog {
        std::string caseName;
        std::vector<std::pair<std::string, std::string>> lines; // Minecraft's text and what is uploaded
    };
    const std::vector<GameLog> logs = {
        { "1.8",
          { { "[12:00:00] [Client thread/INFO]: Setting user: Steve_77\r\n", "[12:00:00] [Client thread/INFO]: Setting user: <player>\r\n" },
            { "[12:00:00] [Client thread/INFO]: (Session ID is token:abc123:" + uuidDigits + ")\r\n",
              "[12:00:00] [Client thread/INFO]: (Session ID is <hidden>)\r\n" },
            { "[12:00:09] [Server thread/INFO]: Steve_77[local:E:1a2b3c4d] logged in with entity id 253 at (0.5, 64.0, -12.5)\r\n",
              "[12:00:09] [Server thread/INFO]: <player>[local:E:1a2b3c4d] logged in with entity id 253 at (0.5, 64.0, -12.5)\r\n" },
            { "[12:00:09] [Client thread/INFO]: [CHAT] Steve_77 joined the game\r\n",
              "[12:00:09] [Client thread/INFO]: [CHAT] <player> joined the game\r\n" },
            { "[12:00:10] [Client thread/INFO]: [CHAT] <Steve_77> hi, I am not Steve_777\r\n",
              "[12:00:10] [Client thread/INFO]: [CHAT] <<player>> hi, I am not Steve_777\r\n" },
            { "[12:00:11] [Server thread/INFO]: com.mojang.authlib.GameProfile@1f[id=" + uuid + ",name=Steve_77,legacy=false] (/10.0.0.7:50000) lost connection: x\r\n",
              "[12:00:11] [Server thread/INFO]: com.mojang.authlib.GameProfile@1f[id=<hidden>,name=<player>,legacy=false] (<hidden>) lost connection: x\r\n" } } },
        { "1.16.1",
          { { "[12:00:00] [Render thread/INFO]: Setting user: Render\n", "[12:00:00] [Render thread/INFO]: Setting user: <player>\n" },
            { "[12:00:08] [User Authenticator #1/INFO]: UUID of player Render is " + uuid + "\n",
              "[12:00:08] [User Authenticator #1/INFO]: UUID of player <player> is <hidden>\n" },
            { "[12:00:09] [Server thread/INFO]: Render[/192.168.1.5:54321] logged in with entity id 217 at (214.5, 66.0, -262.5)\n",
              "[12:00:09] [Server thread/INFO]: <player>[<hidden>] logged in with entity id 217 at (214.5, 66.0, -262.5)\n" },
            { "[12:00:09] [Server thread/INFO]: [Render: Set own game mode to Creative Mode]\n",
              "[12:00:09] [Server thread/INFO]: [<player>: Set own game mode to Creative Mode]\n" },
            { "[12:00:10] [Render thread/WARN]: Missing playerdata/" + uuid + ".dat\n", "[12:00:10] [Render thread/WARN]: Missing playerdata/<hidden>.dat\n" },
            { "\tat net.minecraft.Render.run(Render.java:12)\n", "\tat net.minecraft.Render.run(Render.java:12)\n" } } },
        // Without the start of the game, as in a log that was continued after midnight.
        { "26.3",
          { { "[00:00:01] [Server thread/INFO]: System chat: Steve_77 joined the game\n", "[00:00:01] [Server thread/INFO]: System chat: <player> joined the game\n" },
            { "[00:00:01] [Server thread/INFO]: Steve_77[local:E:6d2417ba] logged in with entity id 104 at (-53.3, 63.0, 23.7)\n",
              "[00:00:01] [Server thread/INFO]: <player>[local:E:6d2417ba] logged in with entity id 104 at (-53.3, 63.0, 23.7)\n" },
            { "[00:00:02] [Server thread/INFO]: Saving chunks for level 'ServerLevel[New World]'/minecraft:the_end\n",
              "[00:00:02] [Server thread/INFO]: Saving chunks for level 'ServerLevel[New World]'/minecraft:the_end\n" } } },
    };
    for (const GameLog& game : logs) {
        const std::filesystem::path root = PrepareCaseDirectory("upload_hides_player");
        ResetGlobalTestState(root);
        std::string log;
        for (const auto& [written, uploaded] : game.lines) { log += written; }
        const std::string bundle = BuildUploadForGameLog(root, log);
        for (const auto& [written, uploaded] : game.lines) {
            Expect(bundle.find("\n" + uploaded) != std::string::npos, "Expected this line in the upload of a " + game.caseName + " log: " + uploaded);
        }
        Expect(bundle.find(uuid) == std::string::npos && bundle.find(uuidDigits) == std::string::npos,
               "Expected no UUID in the upload of a " + game.caseName + " log.");
    }

    // The line that gives the name away is cut out of this long log. Toolscreen's log, the paths and the config hold the name too.
    const std::filesystem::path root = PrepareCaseDirectory("upload_hides_player_long") / "Steve_77";
    ResetGlobalTestState(root);
    g_config.defaultMode = "Fullscreen";
    ImageConfig image;
    image.name = "Picture";
    image.path = "C:\\Users\\Steve_77\\picture.png";
    g_config.images = { image };
    const ScopedLogSessionClaim claim(root / "logs");
    std::ofstream(std::filesystem::path(claim.session().logFilePath), std::ios::binary)
        << "[2026-12-23 12:00:00.000] Loading image C:\\Users\\Steve_77\\picture.png\n";
    std::string log;
    for (int i = 1; i <= 40000; ++i) {
        log += i == 12000 ? std::string("[12:00:00] [Render thread/INFO]: Setting user: Steve_77\n") : "game line " + std::to_string(i) + "\n";
    }
    log += "[12:30:00] [Render thread/INFO]: [CHAT] Steve_77 was slain by Zombie\n";
    const std::string bundle = BuildUploadForGameLog(root, log);
    Expect(bundle.find("Setting user: ") == std::string::npos && bundle.find("[CHAT] <player> was slain by Zombie\n") != std::string::npos,
           "Expected the name to be read from the part of the log that is cut out.");
    Expect(bundle.find("Loading image C:\\Users\\<player>\\picture.png") != std::string::npos, "Expected Toolscreen's own log to be covered.");
    Expect(bundle.find("defaultMode") != std::string::npos && bundle.find("Fullscreen") != std::string::npos, "Expected the config to stay readable.");
    const size_t left = bundle.find("Steve_77");
    Expect(left == std::string::npos, "Expected no player name anywhere in the upload, found: " +
                                          (left == std::string::npos ? std::string() : bundle.substr(left < 80 ? 0 : left - 80, 160)));
}

void RunConfigLoadBrowserOverlayDefaultsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_browser_overlay_defaults",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[browserOverlay]]
name = "Default Browser"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-browser-overlay-defaults");
                          const BrowserOverlayConfig& overlay = FindBrowserOverlayOrThrow("Default Browser");
                          Expect(overlay.url == "https://example.com", "Expected browser overlay URL to default when omitted.");
                          Expect(overlay.browserWidth == ConfigDefaults::BROWSER_OVERLAY_WIDTH,
                                 "Expected browser overlay width to default when omitted.");
                          Expect(overlay.browserHeight == ConfigDefaults::BROWSER_OVERLAY_HEIGHT,
                                 "Expected browser overlay height to default when omitted.");
                          Expect(overlay.transparentBackground == ConfigDefaults::BROWSER_OVERLAY_TRANSPARENT_BACKGROUND,
                                 "Expected browser overlay transparentBackground to default when omitted.");
                          Expect(overlay.reloadInterval == ConfigDefaults::BROWSER_OVERLAY_RELOAD_INTERVAL,
                                 "Expected browser overlay reloadInterval to default when omitted.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayDefaultsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_window_overlay_defaults",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[windowOverlay]]
name = "Default Window"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-defaults");
                          const WindowOverlayConfig& overlay = FindWindowOverlayOrThrow("Default Window");
                          Expect(overlay.windowMatchPriority == ConfigDefaults::WINDOW_OVERLAY_MATCH_PRIORITY,
                                 "Expected window overlay match priority to default when omitted.");
                          Expect(overlay.captureMethod == ConfigDefaults::WINDOW_OVERLAY_CAPTURE_METHOD,
                                 "Expected window overlay captureMethod to default when omitted.");
                          Expect(overlay.fps == ConfigDefaults::WINDOW_OVERLAY_FPS,
                                 "Expected window overlay FPS to default when omitted.");
                          Expect(overlay.searchInterval == ConfigDefaults::WINDOW_OVERLAY_SEARCH_INTERVAL,
                                 "Expected window overlay searchInterval to default when omitted.");
                          Expect(overlay.enableInteraction == ConfigDefaults::WINDOW_OVERLAY_ENABLE_INTERACTION,
                                 "Expected window overlay enableInteraction to default when omitted.");
                      },
                      runMode);
}

void RunConfigLoadImageDefaultsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_image_defaults",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[image]]
name = "Default Image"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-image-defaults");
                          const ImageConfig& image = FindImageOrThrow("Default Image");
                          ExpectFloatNear(image.scale, ConfigDefaults::IMAGE_SCALE, "Expected image scale to default when omitted.");
                          Expect(image.relativeSizing == ConfigDefaults::IMAGE_RELATIVE_SIZING,
                                 "Expected image relativeSizing to default when omitted.");
                          Expect(image.relativeTo == ConfigDefaults::IMAGE_RELATIVE_TO,
                                 "Expected image relativeTo to default when omitted.");
                          ExpectFloatNear(image.opacity, ConfigDefaults::IMAGE_OPACITY,
                                          "Expected image opacity to default when omitted.");
                          Expect(image.onlyOnMyScreen == ConfigDefaults::IMAGE_ONLY_ON_MY_SCREEN,
                                 "Expected image onlyOnMyScreen to default when omitted.");
                      },
                      runMode);
}

void RunConfigLoadHotkeyDefaultFlagsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_hotkey_default_flags",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[mode]]
id = "Target Mode"
width = 800
height = 600

[[hotkey]]
keys = [65]
mainMode = "Fullscreen"
secondaryMode = "Target Mode"
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-hotkey-default-flags");
                          const HotkeyConfig& hotkey = FindHotkeyByKeysOrThrow({ 65 });
                          Expect(hotkey.debounce == ConfigDefaults::HOTKEY_DEBOUNCE,
                                 "Expected hotkey debounce to default when omitted.");
                          Expect(!hotkey.triggerOnRelease && !hotkey.triggerOnHold,
                                 "Expected hotkey trigger flags to default to false when omitted.");
                          Expect(!hotkey.blockKeyFromGame && !hotkey.allowExitToFullscreenRegardlessOfGameState,
                                 "Expected hotkey behavior flags to default to false when omitted.");
                          Expect(hotkey.conditions.gameState.empty() && hotkey.conditions.exclusions.empty(),
                                 "Expected omitted hotkey conditions to remain empty.");
                      },
                      runMode);
}

// Answers for the real mouse: which physical buttons are down and whether Windows swaps left and right.
class FakeMouseButtons {
  public:
    static inline std::set<int> physicalDown;
    static inline bool swapped = false;

    FakeMouseButtons() {
        physicalDown.clear();
        swapped = false;
        m_initialized = MH_Initialize();
        Expect(MH_CreateHook(kAsyncKeyState, reinterpret_cast<void*>(&AsyncKeyState), nullptr) == MH_OK &&
                   MH_CreateHook(kSystemMetrics, reinterpret_cast<void*>(&SystemMetrics),
                                 reinterpret_cast<void**>(&s_systemMetrics)) == MH_OK &&
                   MH_EnableHook(kAsyncKeyState) == MH_OK && MH_EnableHook(kSystemMetrics) == MH_OK,
               "Failed to replace the mouse buttons.");
    }
    ~FakeMouseButtons() {
        MH_RemoveHook(kAsyncKeyState);
        MH_RemoveHook(kSystemMetrics);
        if (m_initialized == MH_OK) { MH_Uninitialize(); }
    }
    FakeMouseButtons(const FakeMouseButtons&) = delete;
    FakeMouseButtons& operator=(const FakeMouseButtons&) = delete;

  private:
    static SHORT WINAPI AsyncKeyState(int vk) { return physicalDown.contains(vk) ? static_cast<SHORT>(0x8000) : 0; }
    static int WINAPI SystemMetrics(int index) { return index == SM_SWAPBUTTON ? swapped : s_systemMetrics(index); }

    static inline void* const kAsyncKeyState = reinterpret_cast<void*>(&GetAsyncKeyState);
    static inline void* const kSystemMetrics = reinterpret_cast<void*>(&GetSystemMetrics);
    static inline int(WINAPI* s_systemMetrics)(int) = nullptr;
    MH_STATUS m_initialized = MH_ERROR_NOT_INITIALIZED;
};

// Every setting that still behaves as it did in the version that saved it.
static std::set<std::string> SettingsWithOldBehavior(const Config& config) {
    std::set<std::string> settings;
    const auto add = [&](bool isOld, const std::string& name) {
        if (isOld) { settings.insert(name); }
    };
    add(!config.fpsLimitOnVulkan, "fpsLimit");
    add(config.keyRepeatLegacyAuto, "keyRepeat");
    for (const HotkeyConfig& hotkey : config.hotkeys) {
        const std::string name = "hotkey " + GetKeyComboString(hotkey.keys);
        add(!hotkey.conditions.ignoreStatesWithoutSource, name + " states");
        add(!hotkey.cancelReleaseOnAnyKey, name + " release");
        add(!hotkey.blockGrabbedMouseButton, name + " mouse button");
    }
    for (const SensitivityHotkeyConfig& hotkey : config.sensitivityHotkeys) {
        const std::string name = "sensitivity hotkey " + GetKeyComboString(hotkey.keys);
        add(!hotkey.conditions.ignoreStatesWithoutSource, name + " states");
    }
    for (const KeyRebind& rebind : config.keyRebinds.rebinds) {
        add(!rebind.sourceCountsForHotkeys, "rebind " + std::to_string(rebind.fromKey) + " source");
        add(rebind.legacyPauseScanCode, "rebind " + std::to_string(rebind.fromKey) + " pause");
        add(rebind.scrollsAgainOnRelease, "rebind " + std::to_string(rebind.fromKey) + " scroll");
    }
    return settings;
}

static void ExpectSettingsWithOldBehavior(const Config& config, const std::set<std::string>& expected, const std::string& context) {
    std::string difference;
    const std::set<std::string> actual = SettingsWithOldBehavior(config);
    for (const std::string& name : expected) {
        if (!actual.contains(name)) { difference += " missing: " + name + ";"; }
    }
    for (const std::string& name : actual) {
        if (!expected.contains(name)) { difference += " unexpected: " + name + ";"; }
    }
    Expect(difference.empty(), context + ": wrong settings with old behavior:" + difference);
}

// As an older version saved it: half of these settings are in use, the others are at their defaults.
static std::string OlderVersionConfigToml() {
    return "configVersion = " + std::to_string(GetConfigVersion()) + R"(
defaultMode = "Fullscreen"
mouseSensitivity = 0.6
fpsLimit = 60
useSystemKeyRepeat = true
keyRepeatStartDelay = 200
keyRepeatDelay = -1

[[mode]]
id = "Fullscreen"
modeSensitivity = 1.0
modeSensitivityX = 1.0
modeSensitivityY = 1.0

[[mode]]
id = "Old"
width = 800
height = 600
sensitivityOverrideEnabled = true
separateXYSensitivity = true
modeSensitivity = 0.5
modeSensitivityX = -0.3
modeSensitivityY = 1.0

[[hotkey]]
keys = [88]
mainMode = "Fullscreen"
secondaryMode = "Old"
triggerOnRelease = true
conditions = { gameState = ["inworld,cursor_grabbed", "any,cursor_free"], exclusions = [] }

[[hotkey]]
keys = [89]
mainMode = "Fullscreen"
secondaryMode = "Old"
triggerOnRelease = false
conditions = { gameState = ["any,cursor_grabbed"], exclusions = [] }

[[hotkey]]
keys = [162, 5]
mainMode = "Fullscreen"
secondaryMode = "Old"
blockKeyFromGame = true

[[hotkey]]
keys = [90]
mainMode = "Fullscreen"
secondaryMode = "Old"
altSecondaryModes = [{ keys = [6], mode = "Old" }]

[[sensitivityHotkey]]
keys = [70]
sensitivity = 1.0
separateXY = true
sensitivityX = 0.4
sensitivityY = 1.0
conditions = { gameState = ["wall"], exclusions = [] }

[[sensitivityHotkey]]
keys = [71]
sensitivity = 2.0

[keyRebinds]
enabled = true

[[keyRebinds.rebinds]]
fromKey = 162
toKey = 114
enabled = true

[[keyRebinds.rebinds]]
fromKey = 65
toKey = 66
customOutputVK = 19
useCustomOutput = true
enabled = true

[[keyRebinds.rebinds]]
fromKey = 67
toKey = 68
enabled = true

[[keyRebinds.rebinds]]
fromKey = 66
toKey = 4096 # Scroll up
)";
}

static const std::set<std::string> kOlderVersionConfigOldSettings = {
    "fpsLimit",
    "keyRepeat",
    "hotkey " + GetKeyComboString({ 'X' }) + " states",
    "hotkey " + GetKeyComboString({ 'X' }) + " release",
    "hotkey " + GetKeyComboString({ VK_LCONTROL, VK_XBUTTON1 }) + " mouse button",
    "hotkey " + GetKeyComboString({ 'Z' }) + " mouse button",
    "sensitivity hotkey " + GetKeyComboString({ 'F' }) + " states",
    "rebind 162 source",
    "rebind 65 pause",
    "rebind 66 scroll",
};

void RunConfigOldBehaviorRoundTripTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const auto roundTrip = [](const Config& config) {
        toml::table table;
        ConfigToToml(config, table);
        Config loaded;
        ConfigFromToml(table, loaded);
        return loaded;
    };

    Config config;
    ConfigFromToml(toml::parse(OlderVersionConfigToml()), config);
    ExpectSettingsWithOldBehavior(config, kOlderVersionConfigOldSettings, "Loading the config of an older version");
    ExpectSettingsWithOldBehavior(roundTrip(config), kOlderVersionConfigOldSettings, "Saving and loading it");

    // The same values once the user has set all of them again.
    config.fpsLimitOnVulkan = true;
    config.keyRepeatLegacyAuto = false;
    for (HotkeyConfig& hotkey : config.hotkeys) {
        hotkey.conditions.ignoreStatesWithoutSource = hotkey.cancelReleaseOnAnyKey = hotkey.blockGrabbedMouseButton = true;
    }
    for (SensitivityHotkeyConfig& hotkey : config.sensitivityHotkeys) {
        hotkey.conditions.ignoreStatesWithoutSource = true;
    }
    for (KeyRebind& rebind : config.keyRebinds.rebinds) { rebind.OnOutputKeyEdited(); }
    ExpectSettingsWithOldBehavior(config, {}, "Setting everything again");
    ExpectSettingsWithOldBehavior(roundTrip(config), {}, "Saving and loading the new settings");
}

void RunConfigOldBehaviorSwappedMouseButtonsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    FakeMouseButtons mouse;
    const auto savedByOlderVersion = [] {
        return toml::parse("configVersion = " + std::to_string(GetConfigVersion()) + R"(
defaultMode = "Fullscreen"
guiHotkey = [1, 73]
borderlessHotkey = [2, 66]

[[hotkey]]
keys = [2, 1]
mainMode = "Fullscreen"
secondaryMode = "Thin"
altSecondaryModes = [{ keys = [2, 88], mode = "Wide" }]
conditions = { gameState = [], exclusions = [1, 4] }

[[sensitivityHotkey]]
keys = [2, 70]
conditions = { gameState = [], exclusions = [2] }

[keyRebinds]
toggleHotkey = [1, 75]
)");
    };
    using Keys = std::vector<DWORD>;
    const auto expectKeys = [](const Config& config, bool renamed, const std::string& context) {
        const DWORD left = renamed ? VK_RBUTTON : VK_LBUTTON;
        const DWORD right = renamed ? VK_LBUTTON : VK_RBUTTON;
        Expect(config.hotkeys.size() == 1 && config.sensitivityHotkeys.size() == 1, context + ": expected both hotkeys to load.");
        const HotkeyConfig& hotkey = config.hotkeys.front();
        Expect(hotkey.keys == Keys{ right, VK_LBUTTON }, context + ": expected only the held button to change its name.");
        Expect(hotkey.altSecondaryModes.front().keys == Keys{ right, 'X' }, context + ": wrong alternative keys.");
        Expect(hotkey.conditions.exclusions == Keys{ left, VK_MBUTTON }, context + ": wrong exclusions.");
        Expect(config.sensitivityHotkeys.front().keys == Keys{ right, 'F' } &&
                   config.sensitivityHotkeys.front().conditions.exclusions == Keys{ right },
               context + ": wrong sensitivity hotkey.");
        Expect(config.guiHotkey == Keys{ left, 'I' } && config.borderlessHotkey == Keys{ right, 'B' } &&
                   config.keyRebinds.toggleHotkey == Keys{ left, 'K' },
               context + ": wrong toggle hotkeys.");
    };

    Config config;
    ConfigFromToml(savedByOlderVersion(), config);
    expectKeys(config, false, "Loading without swapped buttons");

    mouse.swapped = true;
    config = {};
    ConfigFromToml(savedByOlderVersion(), config);
    expectKeys(config, true, "Loading with swapped buttons");
    // The button the player holds stays the same one: 2 used to mean the physical right button.
    mouse.physicalDown = { VK_RBUTTON };
    Expect((GetLogicalAsyncKeyState(config.hotkeys.front().altSecondaryModes.front().keys.front()) & 0x8000) != 0,
           "Expected the renamed hotkey to follow the same physical button.");

    toml::table saved;
    ConfigToToml(config, saved);
    Config reloaded;
    ConfigFromToml(saved, reloaded);
    expectKeys(reloaded, true, "Loading a config of this version");

    Config defaults;
    Expect(LoadEmbeddedDefaultConfig(defaults), "The embedded default config should load.");
    Expect(defaults.guiHotkey == Keys{ VK_LCONTROL, 'I' }, "Expected the default settings hotkey to stay.");
}

void RunConfigLoadOlderVersionKeepsBehaviorTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_older_version_keeps_behavior",
                      []() { WriteRawConfigTomlToDisk(OlderVersionConfigToml()); },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-older-version-keeps-behavior");
                          ExpectSettingsWithOldBehavior(g_config, kOlderVersionConfigOldSettings, "First start");
                          SaveAndReloadCurrentConfig();
                          ExpectSettingsWithOldBehavior(g_config, kOlderVersionConfigOldSettings, "Second start");
                          SaveAndReloadCurrentConfig();
                          ExpectSettingsWithOldBehavior(g_config, kOlderVersionConfigOldSettings, "Third start");
                      },
                      runMode);
}

void RunConfigDefaultsHaveNoOldBehaviorTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    Config config;
    Expect(LoadEmbeddedDefaultConfig(config), "The embedded default config should load.");
    ExpectSettingsWithOldBehavior(config, {}, "default.toml");
    Expect(config.fontPath == "c:\\Windows\\Fonts\\Arial.ttf", "The default font comes from the system, not from default.toml.");

    // What the settings recreate or add.
    Config added;
    added.modes = GetDefaultModesFromEmbedded();
    added.hotkeys = GetDefaultHotkeysFromEmbedded();
    added.modes.emplace_back();
    added.hotkeys.emplace_back();
    added.sensitivityHotkeys.emplace_back();
    added.keyRebinds.rebinds.emplace_back();
    ExpectSettingsWithOldBehavior(added, {}, "New entries");
}

void RunConfigLoadSensitivityHotkeyDefaultFlagsTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_sensitivity_hotkey_default_flags",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[sensitivityHotkey]]
keys = [70]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-sensitivity-hotkey-default-flags");
                          const SensitivityHotkeyConfig& hotkey = FindSensitivityHotkeyOrThrow({ 70 });
                          ExpectFloatNear(hotkey.sensitivity, 1.0f, "Expected sensitivity hotkey sensitivity to default when omitted.");
                          Expect(!hotkey.separateXY, "Expected sensitivity hotkey separateXY to default to false when omitted.");
                          ExpectFloatNear(hotkey.sensitivityX, 1.0f,
                                          "Expected sensitivity hotkey sensitivityX to default when omitted.");
                          ExpectFloatNear(hotkey.sensitivityY, 1.0f,
                                          "Expected sensitivity hotkey sensitivityY to default when omitted.");
                          Expect(hotkey.debounce == ConfigDefaults::HOTKEY_DEBOUNCE,
                                 "Expected sensitivity hotkey debounce to default when omitted.");
                          Expect(!hotkey.toggle, "Expected sensitivity hotkey toggle to default to false when omitted.");
                      },
                      runMode);
}

void RunConfigLoadRepairsBundledFontTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_repairs_bundled_font");
    const auto extract = [&]() { ExtractBundledFontAssets(root); };
    extract();
    const std::filesystem::path path = root / "fonts" / "OpenSans-Regular.ttf";
    const std::string font = ReadTextFileUtf8(path);
    Expect(font.size() > 1000, "Expected the bundled font to be extracted.");

    for (const size_t size : { size_t{ 0 }, size_t{ 1000 }, font.size() - 1 }) {
        WriteTextFileUtf8(path, font.substr(0, size));
        extract();
        Expect(ReadTextFileUtf8(path) == font, "A font cut off after " + std::to_string(size) + " bytes should be repaired.");
    }
    for (const std::string& ownFont : { std::string("my own font"), font + "longer" }) {
        WriteTextFileUtf8(path, ownFont);
        extract();
        Expect(ReadTextFileUtf8(path) == ownFont, "The user's own font file should be kept.");
    }
    Expect(ListDirectoryFileNamesSorted(root / "fonts").size() == GetBundledFontAssets().size(), "No temporary file should be left.");
}

void RunConfigLoadImageColorKeyDefaultSensitivityTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_image_color_key_default_sensitivity",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[image]]
name = "Color Key Image"
colorKeys = [{ color = [255, 0, 255] }]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-image-color-key-default-sensitivity");
                          const ImageConfig& image = FindImageOrThrow("Color Key Image");
                          Expect(image.colorKeys.size() == 1, "Expected image color key fixture to load.");
                          ExpectFloatNear(image.colorKeys.front().sensitivity, ConfigDefaults::COLOR_KEY_SENSITIVITY,
                                          "Expected image color key sensitivity to default when omitted.");
                      },
                      runMode);
}

void RunConfigLoadWindowOverlayColorKeyDefaultSensitivityTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_window_overlay_color_key_default_sensitivity",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[windowOverlay]]
name = "Color Key Window"
colorKeys = [{ color = [0, 255, 0] }]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-window-overlay-color-key-default-sensitivity");
                          const WindowOverlayConfig& overlay = FindWindowOverlayOrThrow("Color Key Window");
                          Expect(overlay.colorKeys.size() == 1, "Expected window overlay color key fixture to load.");
                          ExpectFloatNear(overlay.colorKeys.front().sensitivity, ConfigDefaults::COLOR_KEY_SENSITIVITY,
                                          "Expected window overlay color key sensitivity to default when omitted.");
                      },
                      runMode);
}

void RunConfigLoadBrowserOverlayColorKeyDefaultSensitivityTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_browser_overlay_color_key_default_sensitivity",
                      []() {
                          WriteRawConfigTomlToDisk(R"(configVersion = 4
defaultMode = "Fullscreen"

[[browserOverlay]]
name = "Color Key Browser"
colorKeys = [{ color = [0, 0, 0] }]
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-browser-overlay-color-key-default-sensitivity");
                          const BrowserOverlayConfig& overlay = FindBrowserOverlayOrThrow("Color Key Browser");
                          Expect(overlay.colorKeys.size() == 1, "Expected browser overlay color key fixture to load.");
                          ExpectFloatNear(overlay.colorKeys.front().sensitivity, ConfigDefaults::COLOR_KEY_SENSITIVITY,
                                          "Expected browser overlay color key sensitivity to default when omitted.");
                      },
                      runMode);
}

void RunConfigModeSourceHelpersTest(TestRunMode /*runMode*/ = TestRunMode::Automated) {
    ModeConfig mode;

    Expect(!ModeHasSource(mode, ModeSourceType::Mirror, "A"),
           "ModeHasSource on empty mode should return false.");

    Expect(AddModeSource(mode, ModeSourceType::Mirror, "A"),
           "AddModeSource of a fresh entry should return true.");
    Expect(mode.sources.size() == 1,
           "AddModeSource of a fresh entry should append exactly one source.");
    Expect(ModeHasSource(mode, ModeSourceType::Mirror, "A"),
           "ModeHasSource should report the added entry.");

    Expect(!AddModeSource(mode, ModeSourceType::Mirror, "A"),
           "AddModeSource of an existing (type, id) should return false (dedup).");
    Expect(mode.sources.size() == 1,
           "Duplicate AddModeSource should not append a second entry.");

    Expect(!AddModeSource(mode, ModeSourceType::Mirror, ""),
           "AddModeSource with empty id should return false.");
    Expect(mode.sources.size() == 1,
           "AddModeSource with empty id should not append.");

    Expect(AddModeSource(mode, ModeSourceType::Image, "A"),
           "Same id with different type is a distinct source and should be added.");
    Expect(mode.sources.size() == 2,
           "Different-type same-id should produce two entries.");
    Expect(ModeHasSource(mode, ModeSourceType::Mirror, "A") && ModeHasSource(mode, ModeSourceType::Image, "A"),
           "Both (Mirror, A) and (Image, A) should be present.");

    Expect(AddModeSource(mode, ModeSourceType::Mirror, "B"),
           "Second distinct mirror should add.");

    Expect(RemoveModeSource(mode, ModeSourceType::Mirror, "A"),
           "RemoveModeSource of an existing entry should return true.");
    Expect(!ModeHasSource(mode, ModeSourceType::Mirror, "A"),
           "After RemoveModeSource, (Mirror, A) should be gone.");
    Expect(ModeHasSource(mode, ModeSourceType::Image, "A"),
           "RemoveModeSource of (Mirror, A) must not remove (Image, A).");
    Expect(ModeHasSource(mode, ModeSourceType::Mirror, "B"),
           "Removing (Mirror, A) must not touch (Mirror, B).");

    Expect(!RemoveModeSource(mode, ModeSourceType::Mirror, "DoesNotExist"),
           "RemoveModeSource of a missing entry should return false.");

    mode.sources.clear();
    AddModeSource(mode, ModeSourceType::Mirror, "A");
    mode.sources.push_back({ ModeSourceType::Mirror, "A" });
    mode.sources.push_back({ ModeSourceType::Mirror, "A" });
    const size_t removed = RemoveAllModeSources(mode, ModeSourceType::Mirror, "A");
    Expect(removed == 3,
           "RemoveAllModeSources should remove every matching (type, id) pair.");
    Expect(mode.sources.empty(),
           "RemoveAllModeSources should leave the sources list empty when no other entries exist.");

    mode.sources.clear();
    AddModeSource(mode, ModeSourceType::Mirror, "OldName");
    AddModeSource(mode, ModeSourceType::Image, "OldName");
    Expect(RenameModeSource(mode, ModeSourceType::Mirror, "OldName", "NewName"),
           "RenameModeSource should report a successful rename.");
    Expect(ModeHasSource(mode, ModeSourceType::Mirror, "NewName"),
           "Renamed entry should be present under the new id.");
    Expect(!ModeHasSource(mode, ModeSourceType::Mirror, "OldName"),
           "Old id should no longer be present after rename.");
    Expect(ModeHasSource(mode, ModeSourceType::Image, "OldName"),
           "RenameModeSource must not touch other types with the same id.");

    Expect(!RenameModeSource(mode, ModeSourceType::Mirror, "NoSuchName", "Anything"),
           "RenameModeSource of a missing entry should return false.");
}

std::vector<std::string> FileNamesWithPrefix(const std::filesystem::path& directory, std::string_view prefix) {
    std::vector<std::string> matches;
    if (!std::filesystem::exists(directory)) {
        return matches;
    }
    for (const auto& fileName : ListDirectoryFileNamesSorted(directory)) {
        if (fileName.rfind(prefix, 0) == 0) {
            matches.push_back(fileName);
        }
    }
    return matches;
}

void WriteRawBytesToDisk(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    Expect(out.is_open(), "Failed to open " + path.string() + " for a raw write.");
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
}

std::string ReadRawBytesFromDisk(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void ExpectSingleRecoveryNotice(const std::string& context, bool expectRestored) {
    const std::vector<ConfigRecoveryNotice> notices = GetConfigRecoveryNotices();
    Expect(notices.size() == 1, context + " should record exactly one recovery notice.");
    Expect(notices[0].fileName == "config.toml", context + " should name config.toml in the recovery notice.");
    Expect(notices[0].restoredFrom.empty() != expectRestored, context + " recorded the wrong restore source.");
    Expect(notices[0].movedAsideAs.rfind("config.toml.corrupt-", 0) == 0, context + " should name the moved-aside copy.");
}

void RunConfigLoadRecoverFromBakTest(TestRunMode runMode = TestRunMode::Automated) {
    ClearConfigRecoveryNotices();
    RunConfigLoadCase("config_load_recover_from_bak",
                      []() {
                          Config config;
                          config.fpsLimit = 123;
                          WriteConfigFixtureToDisk(config);
                          config.fpsLimit = 456;
                          WriteConfigFixtureToDisk(config);

                          const std::filesystem::path backupPath = GetCurrentConfigPath().wstring() + L".bak";
                          Expect(std::filesystem::exists(backupPath), "Saving over an intact config.toml should keep it as config.toml.bak.");

                          WriteRawConfigTomlToDisk("configVersion = 4\n[[modes]]\nid = \"Fullscreen\"\nwidth =\n");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-recover-from-bak");
                          Expect(g_config.fpsLimit == 123, "A damaged config.toml should be restored from config.toml.bak.");

                          const std::filesystem::path root(g_toolscreenPath);
                          Expect(FileNamesWithPrefix(root, "config.toml.corrupt-").size() == 1,
                                 "The damaged config.toml should be kept next to the restored file.");

                          Config onDisk;
                          Expect(LoadConfigFromTomlFile(GetCurrentConfigPath().wstring(), onDisk) && onDisk.fpsLimit == 123,
                                 "The restored contents should be written back to config.toml.");
                          ExpectSingleRecoveryNotice("config-load-recover-from-bak", true);
                      },
                      runMode);
    ClearConfigRecoveryNotices();
}

void RunConfigLoadRecoverFromSnapshotTest(TestRunMode runMode = TestRunMode::Automated) {
    ClearConfigRecoveryNotices();
    RunConfigLoadCase("config_load_recover_from_snapshot",
                      []() {
                          const std::filesystem::path root(g_toolscreenPath);
                          const std::filesystem::path backupsDir = root / "backups";
                          std::filesystem::create_directories(backupsDir);

                          Config older;
                          older.fpsLimit = 111;
                          Expect(SaveConfigToTomlFile(older, (backupsDir / "config_1000.toml").wstring()), "Failed to write older snapshot.");
                          Config newer;
                          newer.fpsLimit = 222;
                          Expect(SaveConfigToTomlFile(newer, (backupsDir / "config_2000.toml").wstring()), "Failed to write newer snapshot.");
                          // The newest snapshot is damaged too, so recovery must skip it.
                          WriteRawBytesToDisk(backupsDir / "config_3000.toml", "fpsLimit = \n");

                          WriteRawBytesToDisk(GetCurrentConfigPath(), std::string(512, '\0'));
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-recover-from-snapshot");
                          Expect(g_config.fpsLimit == 222, "A damaged config.toml should be restored from the newest intact snapshot.");
                          ExpectSingleRecoveryNotice("config-load-recover-from-snapshot", true);
                          Expect(GetConfigRecoveryNotices()[0].restoredFrom == "config_2000.toml",
                                 "The recovery notice should name the snapshot that was used.");
                      },
                      runMode);
    ClearConfigRecoveryNotices();
}

void RunConfigLoadEmptyFileResetToDefaultsTest(TestRunMode runMode = TestRunMode::Automated) {
    ClearConfigRecoveryNotices();
    RunConfigLoadCase("config_load_empty_file_reset_to_defaults",
                      []() { WriteRawBytesToDisk(GetCurrentConfigPath(), ""); },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-empty-file-reset-to-defaults");
                          Expect(!g_config.modes.empty(), "An empty config.toml with no backup should be replaced by the default config.");

                          std::error_code error;
                          Expect(std::filesystem::file_size(GetCurrentConfigPath(), error) > 0 && !error,
                                 "A fresh default config.toml should be written in place of the empty file.");
                          Expect(FileNamesWithPrefix(std::filesystem::path(g_toolscreenPath), "config.toml.corrupt-").size() == 1,
                                 "The empty config.toml should be moved aside, not deleted.");
                          ExpectSingleRecoveryNotice("config-load-empty-file-reset-to-defaults", false);
                      },
                      runMode);
    ClearConfigRecoveryNotices();
}

void RunConfigLoadInvalidWithoutBackupKeptInPlaceTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_invalid_without_backup_kept_in_place");
    ResetGlobalTestState(root);
    ClearConfigRecoveryNotices();

    const std::string brokenToml = "configVersion = 4\n[[modes]]\nid = \"Fullscreen\"\nwidth =\n";
    WriteRawConfigTomlToDisk(brokenToml);
    LoadConfig();

    Expect(g_configLoadFailed.load(std::memory_order_acquire), "Invalid TOML with no backup should still report a load error.");
    {
        std::lock_guard<std::mutex> lock(g_configErrorMutex);
        Expect(g_configLoadError.find("line ") != std::string::npos, "The load error should point at the broken line.");
    }

    std::ifstream in(GetCurrentConfigPath(), std::ios::binary);
    const std::string onDisk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Expect(onDisk == brokenToml, "A hand-editable config.toml with no backup must stay in place so the user can fix it.");
    Expect(FileNamesWithPrefix(root, "config.toml.corrupt-").empty(), "Nothing should be moved aside when nothing was restored.");
    Expect(FileNamesWithPrefix(root / "backups", "config_").empty(), "An invalid config.toml must not be snapshotted.");
    Expect(GetConfigRecoveryNotices().empty(), "No recovery notice should be recorded when nothing was recovered.");
}

void RunConfigLoadSnapshotDedupTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_snapshot_dedup");
    ResetGlobalTestState(root);

    LoadConfig();
    ExpectConfigLoadSucceeded("config-load-snapshot-dedup first load");
    ReloadConfigFromDisk();
    ExpectConfigLoadSucceeded("config-load-snapshot-dedup second load");

    Expect(FileNamesWithPrefix(root / "backups", "config_").size() == 1,
           "Reloading an unchanged config.toml should not add a duplicate snapshot.");
}

void RunConfigLoadStaleTempFilesRemovedTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_stale_temp_files_removed");
    ResetGlobalTestState(root);

    const std::filesystem::path staleTemp = root / "config.toml.tmp-1234-5678";
    const std::filesystem::path freshTemp = root / "config.toml.tmp-1234-9999";
    const std::filesystem::path staleBackupTemp = root / "config.toml.bak.tmp-1234-5678-1";
    const std::filesystem::path staleSnapshotTemp = root / "backups" / "config_1.toml.tmp-1234-5678";
    const std::filesystem::path backup = root / "config.toml.bak";
    const std::filesystem::path snapshot = root / "backups" / "config_1.toml";
    std::filesystem::create_directories(root / "backups");
    WriteRawBytesToDisk(freshTemp, "in progress");
    for (const auto& path : { staleTemp, staleBackupTemp, staleSnapshotTemp, backup, snapshot }) {
        WriteRawBytesToDisk(path, "partial");
        std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
    }

    LoadConfig();
    ExpectConfigLoadSucceeded("config-load-stale-temp-files-removed");
    Expect(!std::filesystem::exists(staleTemp), "Temp files left by an interrupted save should be removed on load.");
    Expect(std::filesystem::exists(freshTemp), "Recent temp files may belong to another instance's save and must be kept.");
    Expect(!std::filesystem::exists(staleBackupTemp) && !std::filesystem::exists(staleSnapshotTemp),
           "Temp files of interrupted backups should be removed too.");
    Expect(std::filesystem::exists(backup) && std::filesystem::exists(snapshot), "Backups are not temp files and must be kept.");
}

void RunConfigLoadInterruptedSaveRestoredTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_interrupted_save_restored");
    ResetGlobalTestState(root);
    LoadConfig();
    g_config.fpsLimit = 71;
    SaveAndReloadCurrentConfig();

    // A save that stopped after moving the old file aside, next to an older leftover.
    const std::filesystem::path configPath = GetCurrentConfigPath();
    const std::filesystem::path profilePath = root / "profiles" / "Default.toml";
    const std::string configBytes = ReadRawBytesFromDisk(configPath);
    const std::string profileBytes = ReadRawBytesFromDisk(profilePath);
    auto leaveAside = [](const std::filesystem::path& path) {
        const std::filesystem::path older = path.wstring() + L".rename-1-2";
        WriteRawBytesToDisk(older, "fpsLimit = 1\n");
        std::filesystem::last_write_time(older, std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
        std::filesystem::rename(path, path.wstring() + L".rename-1-3-4");
        const std::filesystem::path unfinished = path.wstring() + L".tmp-1-3-3";
        WriteRawBytesToDisk(unfinished, "fpsLimit = 2\n");
        std::filesystem::last_write_time(unfinished, std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
    };
    leaveAside(configPath);
    leaveAside(profilePath);

    ReloadConfigFromDisk();
    ExpectConfigLoadSucceeded("config-load-interrupted-save-restored");
    Expect(g_config.fpsLimit == 71, "Settings moved aside by an interrupted save should come back.");
    Expect(ReadRawBytesFromDisk(configPath) == configBytes, "config.toml should be the newest file that was moved aside.");
    Expect(ReadRawBytesFromDisk(profilePath) == profileBytes, "The profile should be the newest file that was moved aside.");

    // Deleting config.toml on purpose still gives a new one, also with a .bak and the leftover of a finished save next to it.
    g_config.fpsLimit = 72;
    SaveAndReloadCurrentConfig();
    Expect(std::filesystem::exists(root / "config.toml.bak"), "The save should have left a .bak.");
    std::filesystem::rename(configPath, configPath.wstring() + L".rename-1-5-6");
    std::filesystem::remove_all(root / "profiles");
    std::filesystem::create_directories(root / "profiles");
    WriteRawBytesToDisk(root / "profiles" / "Deleted.toml.rename-1-5-6", profileBytes);
    std::filesystem::remove(root / "profiles.toml");
    ReloadConfigFromDisk();
    ExpectConfigLoadSucceeded("config-load-interrupted-save-restored deleted");
    Expect(g_config.fpsLimit != 72, "A deleted config.toml should not come back from its .bak or a leftover.");
    Expect(!std::filesystem::exists(root / "profiles" / "Deleted.toml"), "A deleted profile should not come back from a leftover.");
}

void RunConfigLoadFloatColorsTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("config_load_float_colors"));
    WriteRawConfigTomlToDisk("[eyezoom]\ngridColor1 = [1.0, 0.5, 0.0]\ngridColor2 = [255, 1, 0]\n");

    Config config;
    Expect(LoadConfigFromTomlFile(GetCurrentConfigPath().wstring(), config), "The color fixture should load.");
    ExpectColorNear(config.eyezoom.gridColor1, Color{ 1.0f, 0.5f, 0.0f, 1.0f }, "Float colors should be read as 0 to 1.");
    ExpectColorNear(config.eyezoom.gridColor2, Color{ 1.0f, 1.0f / 255.0f, 0.0f, 1.0f }, "Whole numbers should be read as 0 to 255.");
}

void RunConfigSaveKeepsUnreadableFileTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("config_save_keeps_unreadable_file"));
    const std::string broken = "configVersion = 6\nmouseSensitivity =\n";
    WriteTextFileUtf8(GetCurrentConfigPath(), broken);
    LoadConfig();
    const bool failed = g_configLoadFailed.load();
    g_configIsDirty = true;
    Sleep(1100); // SaveConfig writes at most once a second
    SaveConfig();
    WaitForConfigSaveIdle(3000);
    SaveConfigImmediate();
    SaveConfigImmediate(true);
    const std::string after = ReadRawBytesFromDisk(GetCurrentConfigPath());

    WriteTextFileUtf8(GetCurrentConfigPath(), "configVersion = 6\nmouseSensitivity = 2.0\n");
    ReloadConfigFromDisk();
    g_config.debug.videoCacheBudgetMiB = 123;
    g_configIsDirty = true;
    SaveConfigImmediate();
    ReloadConfigFromDisk();

    Expect(failed, "Expected the broken config to fail to load.");
    Expect(after == broken, "A config that could not be read must stay as it is, so that the user can repair it.");
    Expect(g_config.debug.videoCacheBudgetMiB == 123, "Expected saving to work again once the config loads.");
}

void RunConfigSaveWhileSavingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("config_save_while_saving"));
    LoadConfig();
    SaveAndReloadCurrentConfig();
    const std::string before = ReadRawBytesFromDisk(GetCurrentConfigPath());

    // A background save that does not finish.
    SetConfigSavingForTest(true);
    g_config.debug.videoCacheBudgetMiB = 123;
    g_configIsDirty = true;
    SaveConfigImmediate();
    const bool stillDirty = g_configIsDirty.load();
    const std::string afterTimeout = ReadRawBytesFromDisk(GetCurrentConfigPath());

    // Windows ended the save thread, which had already cleared the dirty flag.
    g_configIsDirty = false;
    SaveConfigImmediate(true);
    SetConfigSavingForTest(false);

    Expect(stillDirty && afterTimeout == before, "A save should wait for the next chance while an older one is still writing.");
    ReloadConfigFromDisk();
    Expect(g_config.debug.videoCacheBudgetMiB == 123, "The exit save should replace a background save that never finished.");
}

void RunConfigSaveAfterGuiCloseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    ResetGlobalTestState(PrepareCaseDirectory("config_save_after_gui_close"));
    LoadConfig();
    SaveAndReloadCurrentConfig();
    auto pollSave = []() {
        for (int i = 0; i < 40 && g_configIsDirty.load(); ++i) {
            SaveConfigAfterGuiClose();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        Expect(WaitForConfigSaveIdle(3000), "The background save should finish.");
        return !g_configIsDirty.load();
    };

    g_config.debug.videoCacheBudgetMiB = 123;
    g_configIsDirty = true;
    g_showGui = false;
    Expect(!pollSave(), "Changes that were not made in the settings window should not start a save.");

    g_showGui = true;
    CloseSettingsGuiWindow();
    const uint64_t publishedVersion = g_configSnapshotVersion.load();
    Expect(pollSave(), "An edit made just before closing the settings window should be saved.");
    Expect(g_configSnapshotVersion.load() == publishedVersion, "The save after closing should not publish the config again.");
    ReloadConfigFromDisk();
    Expect(g_config.debug.videoCacheBudgetMiB == 123, "The saved config should hold the last edit.");

    g_configIsDirty = true;
    Expect(!pollSave(), "One close should only lead to one save.");
}

void RunConfigLoadFullscreenStretchNotDirtyTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetGlobalTestState(PrepareCaseDirectory("config_load_fullscreen_stretch_not_dirty"));
    LoadConfig();
    SaveAndReloadCurrentConfig();
    Expect(!g_configIsDirty.load(), "A config that was just saved should load clean.");

    // A windowed client size saved by an earlier session.
    Config config;
    Expect(LoadConfigFromTomlFile(GetCurrentConfigPath().wstring(), config), "The saved config should load.");
    auto setStretch = [](Config& target) {
        for (auto& mode : target.modes) {
            if (mode.id == "Fullscreen") {
                mode.stretch.width = 123;
                mode.stretch.height = 45;
            }
        }
    };
    setStretch(config);
    Expect(SaveConfigToTomlFile(config, GetCurrentConfigPath().wstring()), "Writing the stretch fixture should succeed.");
    Config profile;
    setStretch(g_config);
    ApplyProfileFields(g_config, profile);
    Expect(SaveProfileSnapshot(kDefaultProfileName, profile), "Writing the profile stretch fixture should succeed.");

    ReloadConfigFromDisk();
    ExpectConfigLoadSucceeded("config-load-fullscreen-stretch-not-dirty");
    for (const auto& mode : g_config.modes) {
        if (mode.id == "Fullscreen") {
            Expect(mode.stretch.width != 123 && mode.stretch.height != 45, "The Fullscreen stretch should be recalculated on load.");
        }
    }
    Expect(!g_configIsDirty.load(), "Recalculating the Fullscreen stretch should not queue a save.");
}

void RunConfigLoadBinaryGarbageResetToDefaultsTest(TestRunMode runMode = TestRunMode::Automated) {
    ClearConfigRecoveryNotices();
    RunConfigLoadCase("config_load_binary_garbage_reset_to_defaults",
                      []() { WriteRawBytesToDisk(GetCurrentConfigPath(), std::string("\xff\xfe\x13\x8bgarbage\xc3", 12)); },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-binary-garbage-reset-to-defaults");
                          Expect(!g_config.modes.empty(), "A binary config.toml with no backup should be replaced by the default config.");
                          Expect(FileNamesWithPrefix(std::filesystem::path(g_toolscreenPath), "config.toml.corrupt-").size() == 1,
                                 "The binary config.toml should be moved aside, not deleted.");
                          ExpectSingleRecoveryNotice("config-load-binary-garbage-reset-to-defaults", false);
                      },
                      runMode);
    ClearConfigRecoveryNotices();
}

void RunConfigLoadUnreadableFolderTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_unreadable_folder");
    ResetGlobalTestState(root);
    WriteTextFileUtf8(root / "config.toml", "configVersion = 7\n# The user's own file\n");
    const std::string before = ReadTextFileUtf8(root / "config.toml");

    std::wstring folder = root.wstring();
    const auto setAccess = [&](const wchar_t* sddl) {
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        BOOL present = FALSE, defaulted = FALSE;
        PACL acl = nullptr;
        const bool set = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &descriptor, nullptr) &&
                         GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted) &&
                         SetNamedSecurityInfoW(folder.data(), SE_FILE_OBJECT,
                                               DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, acl,
                                               nullptr) == ERROR_SUCCESS;
        LocalFree(descriptor);
        return set;
    };
    struct RestoreAccess {
        const decltype(setAccess)& set;
        ~RestoreAccess() { set(L"D:"); }
    } restore{ setAccess };
    // Everyone is denied reading and writing the folder and the files in it. The rights to change this stay.
    Expect(setAccess(L"D:(D;OICI;0x1201bf;;;WD)"), "Expected to change the folder's access.");
    Expect(FindHeldConfigFile() == "config.toml", "Expected the unreadable config to be reported.");
    LoadConfig();
    Expect(g_configLoadFailed.load() && !g_configLoaded.load(), "Expected an unreadable folder to be a load error.");
    {
        std::lock_guard<std::mutex> lock(g_configErrorMutex);
        Expect(g_configLoadError.find("Could not open config.toml") != std::string::npos &&
                   g_configLoadError.find("delete it") == std::string::npos,
               "Expected the error screen to name the access problem, but it was: " + g_configLoadError);
    }
    Expect(setAccess(L"D:"), "Expected to restore the folder's access.");
    Expect(ReadTextFileUtf8(root / "config.toml") == before, "Expected the config file to stay as it was.");
    LoadConfig();
    ExpectConfigLoadSucceeded("config-load-unreadable-folder");
}

void RunConfigLoadHeldFileTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("config_load_held_file");
    ResetGlobalTestState(root);
    Expect(FindHeldConfigFile().empty(), "Missing files are not held.");
    LoadConfig();
    ExpectConfigLoadSucceeded("config-load-held-file");
    Expect(FindHeldConfigFile().empty(), "Expected readable files.");

    const auto heldWhileOpen = [](const std::filesystem::path& path) {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        Expect(file != INVALID_HANDLE_VALUE, "Expected to open " + path.string() + ".");
        const std::string held = FindHeldConfigFile();
        CloseHandle(file);
        return held;
    };
    Expect(heldWhileOpen(root / "config.toml") == "config.toml", "Expected the locked config to be found.");
    Expect(heldWhileOpen(root / "profiles.toml") == "profiles.toml", "Expected the locked profile list to be found.");
    const std::string active = g_profilesConfig.activeProfile;
    Expect(heldWhileOpen(root / "profiles" / (active + ".toml")) == "profile " + active, "Expected the locked active profile to be found.");
    WriteTextFileUtf8(root / "profiles" / "Unused.toml", "");
    Expect(heldWhileOpen(root / "profiles" / "Unused.toml").empty(), "A profile that is not in use does not delay the start.");
    Expect(FindHeldConfigFile().empty(), "Expected the files to be readable again.");

    // A program can also share the file but lock its contents, as Java's FileLock does.
    const std::string before = ReadTextFileUtf8(root / "config.toml");
    const HANDLE locked = CreateFileW((root / "config.toml").c_str(), GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    Expect(locked != INVALID_HANDLE_VALUE && LockFile(locked, 0, 0, MAXDWORD, 0), "Expected to lock the contents of config.toml.");
    const std::string held = FindHeldConfigFile();
    LoadConfig();
    CloseHandle(locked);
    Expect(held == "config.toml", "Expected locked contents to be found.");
    {
        std::lock_guard<std::mutex> lock(g_configErrorMutex);
        Expect(g_configLoadFailed.load() && g_configLoadError.find("delete it") == std::string::npos,
               "Expected no advice to delete a locked config, but the error was: " + g_configLoadError);
    }
    Expect(ReadTextFileUtf8(root / "config.toml") == before, "Expected the locked config to stay as it was.");
    LoadConfig();
    Expect(!g_configLoadFailed.load(), "Expected the config to load once it is unlocked.");
}
