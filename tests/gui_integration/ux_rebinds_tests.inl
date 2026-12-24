// Tests for the Keyboard Layout window, its Rebind Config menu and its list of rebinds.

static void PrepareUxRebindCase(std::string_view caseName, const std::vector<KeyRebind>& rebinds = {}) {
    PrepareRebindGuiCase(caseName, rebinds);
    g_config.keyRebinds.layoutScale = 0.6f; // Leaves room for the list below the keyboard.
    PublishConfigSnapshot();
}

// Like ClickKeyboardLayoutRect, but scrolls the Keyboard Layout window first when the control is too far down.
static void ClickRebindListRect(DummyWindow& window, const std::string& id) {
    ImGuiIO& io = ImGui::GetIO();
    for (int i = 0; i < 40; ++i) {
        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);
        const GuiTestInteractionRect rect = ExpectGuiInteractionRect(id.c_str(), id);
        if (rect.maxY < kWindowHeight * 0.6f) { break; }
        const GuiTestInteractionRect key = ExpectGuiInteractionRect("inputs.keyboard_layout_add_custom_bind", id);
        io.AddMousePosEvent(key.minX + 2.0f, std::clamp(key.minY, kWindowHeight * 0.35f, kWindowHeight * 0.5f));
        io.AddMouseWheelEvent(0.0f, -1.0f);
        RenderKeyboardInputsFrame(window);
    }
    ClickKeyboardLayoutRect(window, id);
}

static bool HasUxRect(DummyWindow& window, const char* id) {
    ResetGuiTestInteractionRects();
    RenderKeyboardInputsFrame(window);
    GuiTestInteractionRect rect;
    return GetGuiTestInteractionRect(id, rect);
}

void RunUxKeyRebindListTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    KeyRebind grabbed = MakeEnabledRebind('S', 'L');
    grabbed.cursorState = kKeyRebindCursorStateCursorGrabbed;
    PrepareUxRebindCase("ux_key_rebind_list", { MakeEnabledRebind('A', 'K'), grabbed, MakeEnabledRebind('D', 'M') });
    const auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string layout = "inputs.keyboard_layout.";
    OpenKeyboardLayout(window);

    ClickRebindListRect(window, layout + "rebind_row.1");
    Expect(HasUxRect(window, "inputs.keyboard_layout.popup.triggers"), "Expected a click on a rebind to open its menu.");
    Expect(rebinds.size() == 3, "Expected opening a rebind to change nothing.");
    BindKeyboardLayoutTarget(window, false, 'P');
    Expect(rebinds.size() == 3 && rebinds[1].toKey == 'P' && rebinds[1].cursorState == kKeyRebindCursorStateCursorGrabbed,
           "Expected the menu to edit the rebind of the clicked row.");

    ImGui::ClosePopupsOverWindow(nullptr, false);
    RenderKeyboardInputsFrame(window);

    ClickRebindListRect(window, layout + "rebind_remove.0");
    Expect(rebinds.size() == 2 && rebinds[0].fromKey == 'S' && rebinds[1].fromKey == 'D', "Expected X to remove only its own rebind.");

    g_config.keyRebinds.layoutExtraKeys = { VK_F13 };
    ClickRebindListRect(window, layout + "remove_all_rebinds");
    Expect(rebinds.size() == 2, "Expected Remove all rebinds to ask first.");
    ClickKeyboardLayoutRect(window, layout + "remove_all_rebinds_cancel");
    Expect(rebinds.size() == 2, "Expected Cancel to keep the rebinds.");
    ClickRebindListRect(window, layout + "remove_all_rebinds");
    ClickKeyboardLayoutRect(window, layout + "remove_all_rebinds_confirm");
    Expect(rebinds.empty(), "Expected the confirmation to remove every rebind.");
    Expect(g_config.keyRebinds.layoutExtraKeys == std::vector<DWORD>{ VK_F13 }, "Expected the custom key button to stay.");

    g_config.keyRebinds.rebinds = { MakeEnabledRebind('A', 'K'), MakeEnabledRebind('A', 'L') };
    ClickRebindListRect(window, layout + "rebind_row.1");
    BindKeyboardLayoutTarget(window, false, 'P');
    Expect(rebinds.size() == 2 && rebinds[0].toKey == 'K' && rebinds[1].toKey == 'P',
           "Expected the clicked row to be edited when a key has two rebinds.");
    if (runMode == TestRunMode::Visual) { RunVisualLoop(window, "key-rebind-ux-list", &RenderInteractiveSettingsFrame); }
}

void RunUxKeyRebindLeftClickWhileOffTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareUxRebindCase("ux_key_rebind_left_click_while_off");
    g_config.keyRebinds.enabled = false;
    PublishConfigSnapshot();

    OpenKeyboardLayout(window);
    Expect(HasUxRect(window, "inputs.keyboard_layout.not_active"), "Expected the window to say that rebinds are not active.");
    ClickKeyboardLayoutRect(window, "inputs.keyboard_layout.key." + std::to_string(static_cast<unsigned>('A')));
    Expect(HasUxRect(window, "inputs.keyboard_layout.popup.output"), "Expected a left click on a key to open its menu.");
    Expect(g_config.keyRebinds.rebinds.empty(), "Expected opening the menu to add no rebind.");

    BindKeyboardLayoutTarget(window, false, 'K');
    Expect(g_config.keyRebinds.rebinds.size() == 1 && g_config.keyRebinds.rebinds[0].toKey == 'K', "Expected the output to be set.");
    Expect(!g_config.keyRebinds.enabled, "Expected Key Rebinding to stay off.");
}

void RunUxKeyRebindModeSwitchUndoTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    KeyRebind split = MakeEnabledRebind('A', 'K');
    split.useCustomOutput = true;
    split.customOutputVK = 'B';
    split.baseOutputShifted = true;
    split.shiftLayerEnabled = true;
    split.shiftLayerOutputVK = 'C';
    split.shiftLayerUsesCapsLock = true;
    split.sourceCountsForHotkeys = false;
    split.scrollsAgainOnRelease = true;
    PrepareUxRebindCase("ux_key_rebind_mode_switch_undo", { MakeEnabledRebind('D', 'M'), split, MakeEnabledRebind('F', 'N') });
    const std::vector<KeyRebind> original = g_config.keyRebinds.rebinds;
    const auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string popup = "inputs.keyboard_layout.popup.";

    OpenKeyboardLayoutContext(window, 'A');
    ClickKeyboardLayoutRect(window, popup + "full_rebind");
    Expect(rebinds != original, "Expected Full rebind to replace the split outputs.");
    ClickKeyboardLayoutRect(window, popup + "split_rebind");
    Expect(rebinds == original, "Expected Split rebind to bring back every setting.");
    ClickKeyboardLayoutRect(window, popup + "output_disabled");
    Expect(rebinds != original, "Expected Disable key to replace the rebind.");
    ClickKeyboardLayoutRect(window, popup + "full_rebind");
    ClickKeyboardLayoutRect(window, popup + "split_rebind");
    Expect(rebinds == original, "Expected going back over other modes to bring back every setting.");
}

void RunUxKeyRebindSwapTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareUxRebindCase("ux_key_rebind_swap");
    const auto& rebinds = g_config.keyRebinds.rebinds;
    const char* swap = "inputs.keyboard_layout.popup.swap";

    OpenKeyboardLayoutContext(window, 'Q');
    Expect(!HasUxRect(window, swap), "Expected no swap to be offered for an unchanged key.");
    BindKeyboardLayoutTarget(window, false, 'E');
    Expect(rebinds.size() == 1, "Expected setting an output to add only its own rebind.");
    Expect(HasUxRect(window, swap), "Expected the swap to be offered after an output is set.");
    ClickKeyboardLayoutRect(window, swap);
    KeyRebind expected = MakeEnabledRebind('E', 'Q');
    expected.useCustomOutput = true;
    expected.customOutputVK = 'Q';
    Expect(rebinds.size() == 2 && rebinds[0].toKey == 'E' && rebinds[1] == expected, "Expected an ordinary full rebind the other way.");
    Expect(!HasUxRect(window, swap), "Expected the swap to be offered only once.");

    RequestGuiTestOpenKeyboardLayoutContext(VK_LBUTTON);
    RenderKeyboardInputsFrame(window);
    BindKeyboardLayoutTarget(window, false, 'Z');
    Expect(rebinds.size() == 3, "Expected left click to be rebound as before.");
    Expect(!HasUxRect(window, swap), "Expected no offer to make a key press left click.");
}

void RunUxKeyRebindInheritedTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareUxRebindCase("ux_key_rebind_inherited", { MakeEnabledRebind('A', VK_F6) });
    const auto& rebinds = g_config.keyRebinds.rebinds;

    OpenKeyboardLayout(window);
    RenderKeyboardInputsFrame(window);
    const GuiTestKeyboardLayoutKeyLabels defaultLabels = ExpectKeyboardLayoutKeyLabels('A', "Default layout");
    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::CursorFree);
    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
    const GuiTestKeyboardLayoutKeyLabels freeLabels = ExpectKeyboardLayoutKeyLabels('A', "Cursor Free layout");
    Expect(freeLabels.primaryText == defaultLabels.primaryText && freeLabels.secondaryText == defaultLabels.secondaryText,
           "Expected Cursor Free to show the output inherited from Default.");

    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    Expect(HasUxRect(window, "inputs.keyboard_layout.popup.inherited"), "Expected the menu to say that the rebind is inherited.");
    Expect(rebinds.size() == 1, "Expected showing an inherited rebind to add nothing.");

    BindKeyboardLayoutTarget(window, false, 'K');
    Expect(rebinds.size() == 2 && rebinds[0].toKey == VK_F6 && rebinds[0].cursorState == kKeyRebindCursorStateAny,
           "Expected the edit to leave the Default rebind alone.");
    Expect(rebinds[1].toKey == 'K' && rebinds[1].cursorState == kKeyRebindCursorStateCursorFree,
           "Expected the edit to add an entry for Cursor Free.");
    Expect(!HasUxRect(window, "inputs.keyboard_layout.popup.inherited"), "Expected the own entry to be shown now.");
}

void RunUxKeyRebindPickOriginalTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    KeyRebind full = MakeEnabledRebind('A', 'K');
    full.useCustomOutput = true;
    full.customOutputVK = 'K';
    PrepareUxRebindCase("ux_key_rebind_pick_original", { full });

    OpenKeyboardLayoutContext(window, 'A');
    ClickKeyboardLayoutRect(window, "inputs.keyboard_layout.popup.output_pick");
    ClickKeyboardLayoutRect(window, "inputs.keyboard_layout.popup.pick_original");
    Expect(g_config.keyRebinds.rebinds.empty(), "Expected the first entry of the key list to restore the original key.");
}

void RunUxKeyRebindCustomKeysTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareUxRebindCase("ux_key_rebind_custom_keys");
    g_config.keyRebinds.layoutExtraKeys = { VK_TOOLSCREEN_SCROLL_UP };
    PublishConfigSnapshot();
    const auto& extraKeys = g_config.keyRebinds.layoutExtraKeys;

    OpenKeyboardLayout(window);
    RequestGuiTestKeyboardLayoutBeginAddCustomBind();
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('A');
    RenderKeyboardInputsFrame(window);
    Expect(extraKeys.size() == 1, "Expected a key of the picture to get no second button.");
    Expect(HasUxRect(window, "inputs.keyboard_layout.popup.output"), "Expected the menu of that key to open.");

    RequestGuiTestOpenKeyboardLayoutContext(VK_TOOLSCREEN_SCROLL_UP);
    RenderKeyboardInputsFrame(window);
    ClickKeyboardLayoutRect(window, "inputs.keyboard_layout.popup.remove_custom_key");
    Expect(extraKeys.empty(), "Expected a scroll entry under Custom Keys to be removable.");

    const auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string popup = "inputs.keyboard_layout.popup.";
    g_config.keyRebinds.layoutExtraKeys = { VK_F13 };
    RequestGuiTestOpenKeyboardLayoutContext(VK_F13);
    RenderKeyboardInputsFrame(window);
    ClickKeyboardLayoutRect(window, popup + "output_disabled");
    ClickKeyboardLayoutRect(window, popup + "full_rebind");
    RequestGuiTestKeyboardLayoutBeginCustomInputCapture();
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('G');
    RenderKeyboardInputsFrame(window);
    ClickKeyboardLayoutRect(window, popup + "output_disabled");
    Expect(rebinds.size() == 1 && rebinds[0].fromKey == 'G', "Expected Disable key to act on the new input of a moved custom key.");

    ClickKeyboardLayoutRect(window, popup + "full_rebind");
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutBeginCustomInputCapture();
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('H');
    RenderKeyboardInputsFrame(window);
    Expect(extraKeys == std::vector<DWORD>{ 'H' } && rebinds.empty(), "Expected one key press to change the input only, not the output too.");
}

void RunUxKeyRebindLayoutViewSavedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("ux_key_rebind_layout_view_saved",
                      []() {
                          Config config;
                          config.keyRebinds.layoutScale = 2.0f;
                          config.keyRebinds.layoutPhysicalKeys = 2;
                          config.keyRebinds.layoutKeyLabels = 1;
                          WriteConfigFixtureToDisk(config);
                      },
                      []() {
                          ExpectConfigLoadSucceeded("key-rebind-ux-layout-view-saved");
                          Expect(g_config.keyRebinds.layoutScale == 2.0f && g_config.keyRebinds.layoutPhysicalKeys == 2 &&
                                     g_config.keyRebinds.layoutKeyLabels == 1,
                                 "Expected the view options of the Keyboard Layout window to be saved.");
                      },
                      runMode);
}

void RunUxKeyRebindLayoutViewOldConfigTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("ux_key_rebind_layout_view_old_config",
                      []() { WriteRawConfigTomlToDisk("configVersion = 5\n[keyRebinds]\nenabled = true\n"); },
                      []() {
                          ExpectConfigLoadSucceeded("key-rebind-ux-layout-view-old-config");
                          Expect(g_config.keyRebinds.enabled, "Expected the old setting to load.");
                          Expect(g_config.keyRebinds.layoutScale == 1.35f && g_config.keyRebinds.layoutPhysicalKeys == 0 &&
                                     g_config.keyRebinds.layoutKeyLabels == 0,
                                 "Expected an old config to keep today's view of the Keyboard Layout window.");
                      },
                      runMode);
}
