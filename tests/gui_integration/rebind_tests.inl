struct CapturedWindowMessage {
    UINT message = 0;
    WPARAM wParam = 0;
    LPARAM lParam = 0;
};

constexpr wchar_t kRebindCapturePropName[] = L"ToolscreenRebindCapture";
constexpr wchar_t kSubclassedInputCapturePropName[] = L"ToolscreenSubclassedInputCapture";
constexpr LRESULT kCapturedWndProcResult = 0x5A17;

class ScopedKeyboardStateOverride {
  public:
    ScopedKeyboardStateOverride() {
        m_valid = (GetKeyboardState(m_originalState) == TRUE);
        if (!m_valid) {
            memset(m_originalState, 0, sizeof(m_originalState));
        }
        memcpy(m_state, m_originalState, sizeof(m_state));
        for (BYTE& keyState : m_state) {
            keyState &= static_cast<BYTE>(~0x80);
        }
    }

    ~ScopedKeyboardStateOverride() {
        if (m_valid) {
            (void)SetKeyboardState(m_originalState);
        }
    }

    void SetKeyDown(int vk, bool down) {
        SetHighBit(vk, down);
        switch (vk) {
        case VK_SHIFT:
            SetHighBit(VK_LSHIFT, down);
            SetHighBit(VK_RSHIFT, down);
            break;
        case VK_CONTROL:
            SetHighBit(VK_LCONTROL, down);
            SetHighBit(VK_RCONTROL, down);
            break;
        case VK_MENU:
            SetHighBit(VK_LMENU, down);
            SetHighBit(VK_RMENU, down);
            break;
        default:
            break;
        }
    }

    void SetToggle(int vk, bool enabled) {
        if (vk < 0 || vk >= 256) return;
        if (enabled) {
            m_state[vk] |= 0x01;
        } else {
            m_state[vk] &= static_cast<BYTE>(~0x01);
        }
    }

    void Apply() {
        Expect(SetKeyboardState(m_state) == TRUE, "Failed to apply keyboard state override for rebind integration test.");
    }

  private:
    void SetHighBit(int vk, bool down) {
        if (vk < 0 || vk >= 256) return;
        if (down) {
            m_state[vk] |= 0x80;
        } else {
            m_state[vk] &= static_cast<BYTE>(~0x80);
        }
    }

    BYTE m_originalState[256] = {};
    BYTE m_state[256] = {};
    bool m_valid = false;
};

class ScopedCursorVisibilityOverride {
    public:
        explicit ScopedCursorVisibilityOverride(bool visible) {
                SetVisible(visible);
        }

        ~ScopedCursorVisibilityOverride() { SetCursorVisibilityOverrideForTests(false, false); }

    private:
        static void SetVisible(bool visible) {
                SetCursorVisibilityOverrideForTests(true, visible);

                Expect(IsCursorVisible() == visible,
                             std::string("Failed to set cursor visibility to ") + (visible ? "visible" : "hidden") + " for rebind integration test.");
        }
};

class ScopedRebindMessageCapture {
  public:
    explicit ScopedRebindMessageCapture(HWND hwnd) : m_hwnd(hwnd) {
        Expect(m_hwnd != nullptr, "ScopedRebindMessageCapture requires a valid HWND.");
        m_previousWindowProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(m_hwnd, GWLP_WNDPROC));
        Expect(m_previousWindowProc != nullptr, "Failed to read the previous WNDPROC for rebind integration test capture.");
        const BOOL setPropOk = SetPropW(m_hwnd, kRebindCapturePropName, this);
        Expect(setPropOk == TRUE, "Failed to associate rebind message capture with the integration-test window.");
        const LONG_PTR setProcResult = SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&CaptureRouterWndProc));
        Expect(setProcResult != 0, "Failed to install the rebind message capture window procedure.");
        m_previousOriginalWndProc = g_originalWndProc;
        g_originalWndProc = &CaptureOriginalWndProc;
    }

    ~ScopedRebindMessageCapture() {
        g_originalWndProc = m_previousOriginalWndProc;
        if (m_hwnd != nullptr && m_previousWindowProc != nullptr) {
            (void)SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_previousWindowProc));
            (void)RemovePropW(m_hwnd, kRebindCapturePropName);
        }
    }

    void Clear() { messages.clear(); }

    std::vector<CapturedWindowMessage> messages;

  private:
    static ScopedRebindMessageCapture* FromWindow(HWND hwnd) {
        return reinterpret_cast<ScopedRebindMessageCapture*>(GetPropW(hwnd, kRebindCapturePropName));
    }

    static LRESULT CALLBACK CaptureOriginalWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (auto* capture = FromWindow(hwnd)) {
            capture->messages.push_back({ message, wParam, lParam });
        }
        return kCapturedWndProcResult;
    }

    static LRESULT CALLBACK CaptureRouterWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_TOOLSCREEN_KEYDOWN_NO_REBIND || message == WM_TOOLSCREEN_KEYUP_NO_REBIND) {
            InputHandlerResult result = HandleCustomKeyNoRebind(hwnd, message, wParam, lParam);
            if (result.consumed) { return result.result; }
        }

        if (message == WM_TOOLSCREEN_CHAR_NO_REBIND) {
            InputHandlerResult result = HandleCustomCharNoRebind(hwnd, message, wParam, lParam);
            if (result.consumed) { return result.result; }
        }

        if (auto* capture = FromWindow(hwnd)) {
            return CallWindowProc(capture->m_previousWindowProc, hwnd, message, wParam, lParam);
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    HWND m_hwnd = nullptr;
    WNDPROC m_previousWindowProc = nullptr;
    WNDPROC m_previousOriginalWndProc = nullptr;
};

class ScopedSubclassedInputCapture {
  public:
    explicit ScopedSubclassedInputCapture(HWND hwnd) : m_hwnd(hwnd) {
        Expect(m_hwnd != nullptr, "ScopedSubclassedInputCapture requires a valid HWND.");
        m_previousWindowProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(m_hwnd, GWLP_WNDPROC));
        Expect(m_previousWindowProc != nullptr, "Failed to read the previous WNDPROC for subclassed input capture.");
        const BOOL setPropOk = SetPropW(m_hwnd, kSubclassedInputCapturePropName, this);
        Expect(setPropOk == TRUE, "Failed to associate subclassed input capture with the integration-test window.");
        const LONG_PTR setProcResult = SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&SubclassedWndProc));
        Expect(setProcResult != 0, "Failed to install the subclassed input capture window procedure.");
        m_previousOriginalWndProc = g_originalWndProc;
        m_previousSubclassedHwnd = ::g_subclassedHwnd.load(std::memory_order_acquire);
        g_originalWndProc = &CaptureOriginalWndProc;
        ::g_subclassedHwnd.store(m_hwnd, std::memory_order_release);
    }

    ~ScopedSubclassedInputCapture() {
        ResetLocalKeyRepeatState(m_hwnd);
        ::g_subclassedHwnd.store(m_previousSubclassedHwnd, std::memory_order_release);
        g_originalWndProc = m_previousOriginalWndProc;
        if (m_hwnd != nullptr && m_previousWindowProc != nullptr) {
            (void)SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_previousWindowProc));
            (void)RemovePropW(m_hwnd, kSubclassedInputCapturePropName);
        }
    }

    void Clear() { messages.clear(); }

    std::vector<CapturedWindowMessage> messages;

  private:
    static ScopedSubclassedInputCapture* FromWindow(HWND hwnd) {
        return reinterpret_cast<ScopedSubclassedInputCapture*>(GetPropW(hwnd, kSubclassedInputCapturePropName));
    }

    static LRESULT CALLBACK CaptureOriginalWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (auto* capture = FromWindow(hwnd)) {
            capture->messages.push_back({ message, wParam, lParam });
        }
        return kCapturedWndProcResult;
    }

    HWND m_hwnd = nullptr;
    HWND m_previousSubclassedHwnd = nullptr;
    WNDPROC m_previousWindowProc = nullptr;
    WNDPROC m_previousOriginalWndProc = nullptr;
};

static LPARAM BuildTestKeyboardMessageLParamFromScan(UINT scanCodeWithFlags, bool isKeyDown, bool isSystemKey = false, UINT repeatCount = 1) {
    LPARAM out = static_cast<LPARAM>(repeatCount & 0xFFFFu);
    out |= static_cast<LPARAM>(scanCodeWithFlags & 0xFFu) << 16;
    if ((scanCodeWithFlags & 0xFF00u) != 0) {
        out |= static_cast<LPARAM>(1) << 24;
    }
    if (isSystemKey) {
        out |= static_cast<LPARAM>(1) << 29;
    }
    if (!isKeyDown) {
        out |= (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31);
    }
    return out;
}

static LPARAM BuildTestKeyboardMessageLParam(DWORD vk, bool isKeyDown, bool isSystemKey = false, UINT repeatCount = 1) {
    const UINT scanCodeWithFlags = static_cast<UINT>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX));
    return BuildTestKeyboardMessageLParamFromScan(scanCodeWithFlags, isKeyDown, isSystemKey, repeatCount);
}

static KeyRebind MakeEnabledRebind(DWORD fromKey, DWORD toKey) {
    KeyRebind rebind;
    rebind.fromKey = fromKey;
    rebind.toKey = toKey;
    rebind.enabled = true;
    return rebind;
}

static void PrepareRebindRuntimeCase(std::string_view caseName, const std::vector<KeyRebind>& rebinds) {
    const std::filesystem::path root = PrepareCaseDirectory(caseName);
    ResetGlobalTestState(root);
    g_showGui.store(false, std::memory_order_release);
    g_config.keyRebinds = {};
    g_config.keyRebinds.enabled = true;
    g_config.keyRebinds.resolveRebindTargetsForHotkeys = false;
    g_config.keyRebinds.toggleHotkey.clear();
    g_config.keyRebinds.rebinds = rebinds;
    g_config.hotkeys.clear();
    g_config.sensitivityHotkeys.clear();
    PublishConfigSnapshot();
    // Hotkeys stay off for a moment after a key was captured, which an earlier test can have done.
    for (int i = 0; i < 200 && (IsHotkeyBindingActive() || IsRebindBindingActive()); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

static void ExpectCapturedMessage(const ScopedRebindMessageCapture& capture, size_t index, UINT expectedMessage, WPARAM expectedWParam,
                                  const std::string& label) {
    Expect(index < capture.messages.size(), label + " missing captured message at index " + std::to_string(index) + ".");
    const CapturedWindowMessage& message = capture.messages[index];
    Expect(message.message == expectedMessage,
           label + " expected message " + std::to_string(expectedMessage) + ", got " + std::to_string(message.message) + ".");
    Expect(message.wParam == expectedWParam,
           label + " expected wParam " + std::to_string(static_cast<unsigned long long>(expectedWParam)) + ", got " +
               std::to_string(static_cast<unsigned long long>(message.wParam)) + ".");
}

static void ExpectCapturedMessage(const ScopedSubclassedInputCapture& capture, size_t index, UINT expectedMessage, WPARAM expectedWParam,
                                  const std::string& label) {
    Expect(index < capture.messages.size(), label + " missing captured message at index " + std::to_string(index) + ".");
    const CapturedWindowMessage& message = capture.messages[index];
    Expect(message.message == expectedMessage,
           label + " expected message " + std::to_string(expectedMessage) + ", got " + std::to_string(message.message) + ".");
    Expect(message.wParam == expectedWParam,
           label + " expected wParam " + std::to_string(static_cast<unsigned long long>(expectedWParam)) + ", got " +
               std::to_string(static_cast<unsigned long long>(message.wParam)) + ".");
}

static UINT ExtractScanCodeWithFlagsFromLParam(LPARAM lParam) {
    const auto raw = static_cast<unsigned long long>(lParam);
    UINT scanCode = static_cast<UINT>((raw >> 16) & 0xFFu);
    if ((raw & (1ull << 24)) != 0) {
        scanCode |= 0xE000u;
    }
    return scanCode;
}

static void ExpectCapturedScanCode(const ScopedRebindMessageCapture& capture, size_t index, UINT expectedScanCode, const std::string& label) {
    Expect(index < capture.messages.size(), label + " missing captured message at index " + std::to_string(index) + ".");
    const UINT actualScanCode = ExtractScanCodeWithFlagsFromLParam(capture.messages[index].lParam);
    Expect(actualScanCode == expectedScanCode,
           label + " expected scan code " + std::to_string(expectedScanCode) + ", got " + std::to_string(actualScanCode) + ".");
}

static void ExpectCapturedScanCode(const ScopedSubclassedInputCapture& capture, size_t index, UINT expectedScanCode,
                                   const std::string& label) {
    Expect(index < capture.messages.size(), label + " missing captured message at index " + std::to_string(index) + ".");
    const UINT actualScanCode = ExtractScanCodeWithFlagsFromLParam(capture.messages[index].lParam);
    Expect(actualScanCode == expectedScanCode,
           label + " expected scan code " + std::to_string(expectedScanCode) + ", got " + std::to_string(actualScanCode) + ".");
}

static void ExpectSyntheticRebindKeyEvent(size_t index, UINT expectedScanCodeWithFlags, bool expectedKeyDown, const std::string& label) {
    UINT actualScanCodeWithFlags = 0;
    bool actualKeyDown = false;
    Expect(GetSyntheticRebindKeyEventForTest(index, actualScanCodeWithFlags, actualKeyDown),
        label + " missing synthetic rebind key event at index " + std::to_string(index) + ".");
    Expect(actualScanCodeWithFlags == expectedScanCodeWithFlags,
        label + " expected scan code " + std::to_string(expectedScanCodeWithFlags) + ", got " +
         std::to_string(actualScanCodeWithFlags) + ".");
    Expect(actualKeyDown == expectedKeyDown,
        label + " expected keyDown=" + std::string(expectedKeyDown ? "true" : "false") + ", got " +
         (actualKeyDown ? "true" : "false") + ".");
}

static void PrepareRebindGuiCase(std::string_view caseName, const std::vector<KeyRebind>& rebinds = {}) {
    const std::filesystem::path root = PrepareCaseDirectory(caseName);
    ResetGlobalTestState(root);
    g_config.basicModeEnabled = false;
    g_config.keyRebinds = {};
    g_config.keyRebinds.enabled = true;
    g_config.keyRebinds.resolveRebindTargetsForHotkeys = false;
    g_config.keyRebinds.toggleHotkey.clear();
    g_config.keyRebinds.rebinds = rebinds;
    g_config.hotkeys.clear();
    g_config.sensitivityHotkeys.clear();
    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::Any);
    PublishConfigSnapshot();
}

void RunVulkanGuiHotkeyUsesLowLevelExactModifierStateTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    ResetLowLevelExactModifierStateForTest();
    SetLowLevelExactModifierDownForTest(VK_LCONTROL, true);

    Expect(DoesLowLevelHotkeyChordMatchForTest({ VK_LCONTROL, 'I' }, 'I'),
        "Expected Vulkan GUI hotkey matching to use the low-level left-Ctrl state.");
    Expect(!DoesLowLevelHotkeyChordMatchForTest({ VK_RCONTROL, 'I' }, 'I'),
        "Expected left Ctrl not to satisfy a right-Ctrl Vulkan GUI hotkey.");

    SetLowLevelExactModifierDownForTest(VK_LCONTROL, false);
    Expect(!DoesLowLevelHotkeyChordMatchForTest({ VK_LCONTROL, 'I' }, 'I'),
        "Expected the Vulkan GUI hotkey not to match after left Ctrl is released.");
}

void RunLowLevelKeyboardHookRunsOnDedicatedThreadTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    DWORD hookThreadId = 0;
    bool installed = false;
    bool removed = false;
    CycleLowLevelKeyboardHookForTest(hookThreadId, installed, removed);
    StopLowLevelKeyboardHookThread();
    StopLowLevelKeyboardHookThread();

    Expect(installed, "Expected the low-level keyboard hook to install through its owning thread.");
    Expect(hookThreadId != 0 && hookThreadId != GetCurrentThreadId(),
        "Expected the low-level keyboard hook to be owned by a dedicated thread, not the requesting thread.");
    Expect(removed, "Expected the low-level keyboard hook to be removed through its owning thread.");
}

static void RenderKeyboardInputsFrame(DummyWindow& window) {
    RenderSettingsFrame(window, trc("tabs.inputs"), trc("inputs.keyboard"));
}

static bool SkipIfNoModernGuiTestGL(const DummyWindow& window) {
    if (window.hasModernGL()) {
        return false;
    }

    std::cout << "SKIP (no GL 3.3+)" << std::endl;
    return true;
}

static GuiTestInteractionRect ExpectGuiInteractionRect(const char* id, const std::string& label) {
    GuiTestInteractionRect rect;
    Expect(GetGuiTestInteractionRect(id, rect), label + " missing GUI interaction rect '" + id + "'.");
    Expect(std::isfinite(rect.minX) && std::isfinite(rect.minY) && std::isfinite(rect.maxX) && std::isfinite(rect.maxY),
           label + " produced a non-finite GUI interaction rect.");
    if (rect.maxX <= rect.minX) {
        rect.maxX = rect.minX + 8.0f;
    }
    if (rect.maxY <= rect.minY) {
        rect.maxY = rect.minY + 8.0f;
    }
    return rect;
}

static GuiTestKeyboardLayoutKeyLabels ExpectKeyboardLayoutKeyLabels(DWORD vk, const std::string& label) {
    GuiTestKeyboardLayoutKeyLabels labels;
    Expect(GetGuiTestKeyboardLayoutKeyLabels(vk, labels),
           label + " missing keyboard-layout labels for VK " + std::to_string(static_cast<unsigned>(vk)) + ".");
    return labels;
}

static POINT GetClientCenterPoint(HWND hwnd, const GuiTestInteractionRect& rect, const std::string& label) {
    POINT point{};
    point.x = static_cast<LONG>(std::lround((rect.minX + rect.maxX) * 0.5f));
    point.y = static_cast<LONG>(std::lround((rect.minY + rect.maxY) * 0.5f));
    Expect(ScreenToClient(hwnd, &point) == TRUE, label + " failed to convert a screen-space GUI rect to client coordinates.");
    return point;
}

static LPARAM MakeMouseClientLParam(const POINT& point) {
    return MAKELPARAM(static_cast<WORD>(point.x & 0xFFFF), static_cast<WORD>(point.y & 0xFFFF));
}

static void SendGuiMouseMessage(HWND hwnd, UINT message, WPARAM wParam, const POINT& point) {
    (void)SendMessageW(hwnd, message, wParam, MakeMouseClientLParam(point));
}

static void ClickGuiInteractionRect(DummyWindow& window, const char* id, bool rightButton, const std::string& label) {
    const GuiTestInteractionRect rect = ExpectGuiInteractionRect(id, label);
    const POINT point = GetClientCenterPoint(window.hwnd(), rect, label);
    const UINT downMessage = rightButton ? WM_RBUTTONDOWN : WM_LBUTTONDOWN;
    const UINT upMessage = rightButton ? WM_RBUTTONUP : WM_LBUTTONUP;
    const WPARAM downWParam = rightButton ? MK_RBUTTON : MK_LBUTTON;

    SendGuiMouseMessage(window.hwnd(), WM_MOUSEMOVE, 0, point);
    RenderKeyboardInputsFrame(window);

    SendGuiMouseMessage(window.hwnd(), downMessage, downWParam, point);
    RenderKeyboardInputsFrame(window);

    SendGuiMouseMessage(window.hwnd(), upMessage, 0, point);
    RenderKeyboardInputsFrame(window);
}

static void SubmitKeyboardBindingEvent(DWORD vk) {
    RegisterBindingInputEvent(WM_KEYDOWN, static_cast<WPARAM>(vk), BuildTestKeyboardMessageLParam(vk, true));
}

static void OpenKeyboardLayoutContext(DummyWindow& window, DWORD sourceVk) {
    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayout();
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext(sourceVk);
    RenderKeyboardInputsFrame(window);
}

static void OpenKeyboardLayout(DummyWindow& window) {
    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayout();
    RenderKeyboardInputsFrame(window);
}

static void RunKeyboardLayoutTriggerLabelMappingCase(std::string_view caseName, DWORD triggerVk, DWORD forcedScanCode,
                                                     const char* expectedTriggerLabel, TestRunMode runMode) {
    constexpr DWORD kSourceVk = 'A';

    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }

    KeyRebind rebind = MakeEnabledRebind(kSourceVk, triggerVk);
    rebind.useCustomOutput = true;
    rebind.customOutputScanCode = forcedScanCode;
    PrepareRebindGuiCase(caseName, { rebind });

    OpenKeyboardLayout(window);
    ResetGuiTestInteractionRects();
    RenderKeyboardInputsFrame(window);

    const GuiTestKeyboardLayoutKeyLabels labels = ExpectKeyboardLayoutKeyLabels(
        kSourceVk, std::string("Expected keyboard-layout trigger labels for case '") + std::string(caseName) + "'.");
    Expect(labels.primaryText == "CT",
           std::string("Expected keyboard-layout trigger mapping case '") + std::string(caseName) +
               "' to render the compact cannot-type indicator on the source key.");
    Expect(labels.secondaryText == expectedTriggerLabel,
           std::string("Expected keyboard-layout trigger mapping case '") + std::string(caseName) +
               "' to render '" + expectedTriggerLabel + "' instead of a scan-derived fallback label.");
    Expect(labels.shiftLayerText.empty(),
           std::string("Expected keyboard-layout trigger mapping case '") + std::string(caseName) +
               "' to avoid rendering a Shift-layer label.");
}

static void BindKeyboardLayoutTarget(DummyWindow& window, bool splitMode, DWORD targetVk) {
    if (splitMode) {
        RequestGuiTestKeyboardLayoutSetSplitMode(true);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::TriggersVk);
    } else {
        RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    }
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent(targetVk);
    RenderKeyboardInputsFrame(window);
}

static void OpenKeyboardLayoutScanPicker(DummyWindow& window) {
    RequestGuiTestKeyboardLayoutOpenScanPicker();
    RenderKeyboardInputsFrame(window);
}

static void SetKeyboardLayoutScanFilter(DummyWindow& window, GuiTestKeyboardLayoutScanFilterGroup group) {
    RequestGuiTestKeyboardLayoutSetScanFilter(group);
    RenderKeyboardInputsFrame(window);
}

static void SelectKeyboardLayoutScan(DummyWindow& window, DWORD scan) {
    RequestGuiTestKeyboardLayoutSelectScan(scan);
    RenderKeyboardInputsFrame(window);
}

static void ResetKeyboardLayoutScanToDefault(DummyWindow& window) {
    RequestGuiTestKeyboardLayoutResetScanToDefault();
    RenderKeyboardInputsFrame(window);
}

void RunConfigLoadKeyRebindShiftLayerCapsLockParsedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_shift_layer_caps_lock_parsed",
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
shiftLayerEnabled = true
shiftLayerUsesCapsLock = true
shiftLayerOutputVK = 80
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-shift-layer-caps-lock-parsed");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.shiftLayerEnabled, "Expected shiftLayerEnabled fixture state to load.");
                          Expect(rebind.shiftLayerUsesCapsLock,
                                 "Expected shiftLayerUsesCapsLock to parse from the key rebind config fixture.");
                          Expect(rebind.shiftLayerOutputVK == 80, "Expected shiftLayerOutputVK fixture state to load.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindShiftLayerCapsLockDefaultedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_shift_layer_caps_lock_defaulted",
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
shiftLayerEnabled = true
shiftLayerOutputVK = 80
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-shift-layer-caps-lock-defaulted");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(!rebind.shiftLayerUsesCapsLock,
                                 "Expected shiftLayerUsesCapsLock to default to false when omitted from config.");
                      },
                      runMode);
}

void RunConfigLoadKeyRebindCursorStateDefaultedTest(TestRunMode runMode = TestRunMode::Automated) {
    RunConfigLoadCase("config_load_key_rebind_cursor_state_defaulted",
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
)");
                      },
                      []() {
                          ExpectConfigLoadSucceeded("config-load-key-rebind-cursor-state-defaulted");
                          Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected exactly one key rebind fixture to load.");
                          const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
                          Expect(rebind.cursorState == kKeyRebindCursorStateAny,
                                 "Expected key rebind cursorState to default to any when omitted from config.");
                      },
                      runMode);
}

void RunKeyRebindRuntimeFullForwardingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'B';
    PrepareRebindRuntimeCase("key_rebind_runtime_full_forwarding", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM keyDownLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
    Expect(keyDownResult.consumed, "Expected full rebind WM_KEYDOWN to be consumed.");
    Expect(keyDownResult.result == kCapturedWndProcResult, "Expected full rebind WM_KEYDOWN to forward through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_KEYDOWN to forward exactly one key message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Full rebind WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), keyDownLParam);
    Expect(charResult.consumed, "Expected full rebind WM_CHAR to be consumed.");
    Expect(charResult.result == kCapturedWndProcResult, "Expected full rebind WM_CHAR to forward through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_CHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'b', "Full rebind WM_CHAR");

    capture.Clear();
    const InputHandlerResult keyUpResult = HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    Expect(keyUpResult.consumed, "Expected full rebind WM_KEYUP to be consumed.");
    Expect(keyUpResult.result == kCapturedWndProcResult, "Expected full rebind WM_KEYUP to forward through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_KEYUP to forward exactly one key message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Full rebind WM_KEYUP");

    capture.Clear();
    const LPARAM systemKeyDownLParam = BuildTestKeyboardMessageLParam('A', true, true);
    const InputHandlerResult systemKeyDownResult = HandleKeyRebinding(window.hwnd(), WM_SYSKEYDOWN, 'A', systemKeyDownLParam);
    Expect(systemKeyDownResult.consumed, "Expected full rebind WM_SYSKEYDOWN to be consumed.");
    Expect(systemKeyDownResult.result == kCapturedWndProcResult,
           "Expected full rebind WM_SYSKEYDOWN to forward through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_SYSKEYDOWN to forward exactly one key message.");
    ExpectCapturedMessage(capture, 0, WM_SYSKEYDOWN, 'B', "Full rebind WM_SYSKEYDOWN");

    capture.Clear();
    const InputHandlerResult systemCharResult = HandleCharRebinding(window.hwnd(), WM_SYSCHAR, static_cast<WPARAM>('a'), systemKeyDownLParam);
    Expect(systemCharResult.consumed, "Expected full rebind WM_SYSCHAR to be consumed.");
    Expect(systemCharResult.result == kCapturedWndProcResult,
           "Expected full rebind WM_SYSCHAR to forward through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_SYSCHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_SYSCHAR, 'b', "Full rebind WM_SYSCHAR");

    capture.Clear();
    const InputHandlerResult systemKeyUpResult = HandleKeyRebinding(window.hwnd(), WM_SYSKEYUP, 'A', BuildTestKeyboardMessageLParam('A', false, true));
    Expect(systemKeyUpResult.consumed, "Expected full rebind WM_SYSKEYUP to be consumed.");
    Expect(systemKeyUpResult.result == kCapturedWndProcResult,
           "Expected full rebind WM_SYSKEYUP to forward through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_SYSKEYUP to forward exactly one key message.");
    ExpectCapturedMessage(capture, 0, WM_SYSKEYUP, 'B', "Full rebind WM_SYSKEYUP");
}

void RunHotkeyRuntimeSpecificShiftReleaseMatchesExactKeyupTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::filesystem::path root = PrepareCaseDirectory("hotkey_runtime_specific_shift_release_matches_exact_keyup");
    ResetGlobalTestState(root);

    Expect(CheckHotkeyMatch({ VK_RSHIFT }, VK_RSHIFT, {}, true, 1, VK_SHIFT, true, false),
           "Expected a right-Shift hold/release hotkey to match an exact right-Shift keyup.");
    Expect(!CheckHotkeyMatch({ VK_RSHIFT }, VK_LSHIFT, {}, true, 1, VK_SHIFT, true, false),
           "Expected a right-Shift hold/release hotkey not to match a left-Shift keyup.");
}

void RunHotkeyRuntimeExclusionDetectsLowLevelSuppressedKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::filesystem::path root = PrepareCaseDirectory("hotkey_runtime_exclusion_detects_low_level_suppressed_key");
    ResetGlobalTestState(root);

    QueueSuppressedLowLevelKeyForTest(VK_CAPITAL, 0x003A, false);

    Expect(!CheckHotkeyMatch({ 0x46 }, 0x46, { VK_CAPITAL }, false, 1, 0x46, true, true),
           "Expected hotkey to NOT match when Caps Lock is low-level suppressed and listed as exclusion.");

    Expect(CheckHotkeyMatch({ 0x46 }, 0x46, {}, false, 1, 0x46, true, true),
           "Expected hotkey to match when no exclusion keys are specified.");

    ClearLowLevelSuppressedKeysForTest();

    Expect(CheckHotkeyMatch({ 0x46 }, 0x46, { VK_CAPITAL }, false, 1, 0x46, true, true),
           "Expected hotkey to match when Caps Lock exclusion is listed but key is neither pressed nor suppressed.");
}

void RunKeyRebindDeepSuppressionEligibilityTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_CONTROL), "Expected VK_CONTROL to be deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_LCONTROL), "Expected VK_LCONTROL to be deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_RCONTROL), "Expected VK_RCONTROL to be deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_SHIFT), "Expected VK_SHIFT to be deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_LSHIFT), "Expected VK_LSHIFT to be deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_RSHIFT), "Expected VK_RSHIFT to be deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_LMENU), "Expected VK_LMENU to remain deep-suppression eligible.");
    Expect(IsDeepSuppressionEligibleSourceVkForTest(VK_LWIN), "Expected VK_LWIN to remain deep-suppression eligible.");
    Expect(!IsDeepSuppressionEligibleSourceVkForTest('A'), "Expected a regular key to NOT be deep-suppression eligible.");
    Expect(!IsDeepSuppressionEligibleSourceVkForTest(VK_F3), "Expected F3 to NOT be deep-suppression eligible.");

    Expect(ShouldDeepSuppressRebindForTest(VK_CONTROL, VK_F3),
           "Expected Ctrl->F3 to deep-suppress the physical Ctrl so chord reads (narrator/GUI) do not see it.");
    Expect(ShouldDeepSuppressRebindForTest(VK_SHIFT, VK_F3),
           "Expected Shift->F3 to deep-suppress the physical Shift.");
    Expect(ShouldDeepSuppressRebindForTest(VK_CONTROL, 0),
           "Expected a consume-only Ctrl rebind to deep-suppress the physical Ctrl.");
    Expect(!ShouldDeepSuppressRebindForTest(VK_CONTROL, VK_CONTROL),
           "Expected Ctrl->Ctrl (preserving) to NOT deep-suppress.");
    Expect(!ShouldDeepSuppressRebindForTest(VK_SHIFT, VK_SHIFT),
           "Expected Shift->Shift (preserving) to NOT deep-suppress.");
}

void RunHotkeyRuntimeExclusionDetectsSuppressedCtrlShiftTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    const std::filesystem::path root = PrepareCaseDirectory("hotkey_runtime_exclusion_detects_suppressed_ctrl_shift");
    ResetGlobalTestState(root);

    QueueSuppressedLowLevelKeyForTest(VK_LCONTROL, 0x001D, false);
    Expect(!CheckHotkeyMatch({ 0x46 }, 0x46, { VK_CONTROL }, false, 1, 0x46, true, true),
           "Expected hotkey to NOT match when low-level-suppressed Ctrl is listed as exclusion.");
    ClearLowLevelSuppressedKeysForTest();

    QueueSuppressedLowLevelKeyForTest(VK_LSHIFT, 0x002A, false);
    Expect(!CheckHotkeyMatch({ 0x46 }, 0x46, { VK_SHIFT }, false, 1, 0x46, true, true),
           "Expected hotkey to NOT match when low-level-suppressed Shift is listed as exclusion.");
    ClearLowLevelSuppressedKeysForTest();

    Expect(CheckHotkeyMatch({ 0x46 }, 0x46, { VK_CONTROL, VK_SHIFT }, false, 1, 0x46, true, true),
           "Expected hotkey to match when Ctrl/Shift exclusions are neither pressed nor suppressed.");
}

void RunKeyRebindRuntimeSplitVkOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    PrepareRebindRuntimeCase("key_rebind_runtime_split_vk_output", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
    Expect(keyDownResult.consumed, "Expected split rebind WM_KEYDOWN to be consumed.");
    Expect(capture.messages.size() == 1, "Expected split rebind WM_KEYDOWN to forward exactly one key message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Split rebind trigger WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), sourceLParam);
    Expect(charResult.consumed, "Expected split rebind WM_CHAR to be consumed.");
    Expect(capture.messages.size() == 1, "Expected split rebind WM_CHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'c', "Split rebind typed WM_CHAR");

    capture.Clear();
    const LPARAM systemSourceLParam = BuildTestKeyboardMessageLParam('A', true, true);
    const InputHandlerResult systemKeyDownResult = HandleKeyRebinding(window.hwnd(), WM_SYSKEYDOWN, 'A', systemSourceLParam);
    Expect(systemKeyDownResult.consumed, "Expected split rebind WM_SYSKEYDOWN to be consumed.");
    Expect(capture.messages.size() == 1, "Expected split rebind WM_SYSKEYDOWN to forward exactly one key message.");
    ExpectCapturedMessage(capture, 0, WM_SYSKEYDOWN, 'B', "Split rebind trigger WM_SYSKEYDOWN");

    capture.Clear();
    const InputHandlerResult systemCharResult = HandleCharRebinding(window.hwnd(), WM_SYSCHAR, static_cast<WPARAM>('a'), systemSourceLParam);
    Expect(systemCharResult.consumed, "Expected split rebind WM_SYSCHAR to be consumed.");
    Expect(capture.messages.size() == 1, "Expected split rebind WM_SYSCHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_SYSCHAR, 'c', "Split rebind typed WM_SYSCHAR");
}

void RunKeyRebindRuntimeSplitUnicodeOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputUnicode = 0x00F8;
    PrepareRebindRuntimeCase("key_rebind_runtime_split_unicode_output", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), BuildTestKeyboardMessageLParam('A', true));
    Expect(charResult.consumed, "Expected Unicode split rebind WM_CHAR to be consumed.");
    Expect(capture.messages.size() == 1, "Expected Unicode split rebind to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 0x00F8, "Split rebind Unicode WM_CHAR");
}

void RunKeyRebindRuntimeUnicodeOutputIgnoresVkTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputUnicode = '5';
    rebind.customOutputVK = VK_LSHIFT;
    PrepareRebindRuntimeCase("key_rebind_runtime_unicode_output_ignores_vk", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ResetSyntheticRebindKeyEventsForTest();
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
           "Expected the synthetic rebind key event log to start empty for the Unicode-over-VK test.");

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
    Expect(keyDownResult.consumed, "Expected the Unicode-over-VK rebind to consume WM_KEYDOWN.");
    Expect(keyDownResult.result == kCapturedWndProcResult,
           "Expected the Unicode-over-VK rebind to forward the trigger WM_KEYDOWN through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected the Unicode-over-VK rebind to forward exactly one trigger key-down message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Unicode-over-VK rebind trigger WM_KEYDOWN");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
           "Expected Unicode output to ignore the configured VK when handling WM_KEYDOWN.");

    capture.Clear();
    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), sourceLParam);
    Expect(charResult.consumed, "Expected the Unicode-over-VK rebind WM_CHAR to be consumed.");
    Expect(capture.messages.size() == 1, "Expected the Unicode-over-VK rebind to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, '5', "Unicode-over-VK rebind WM_CHAR");

    capture.Clear();
    const InputHandlerResult keyUpResult = HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    Expect(keyUpResult.consumed, "Expected the Unicode-over-VK rebind to consume WM_KEYUP.");
    Expect(keyUpResult.result == kCapturedWndProcResult,
           "Expected the Unicode-over-VK rebind to forward the trigger WM_KEYUP through the original WNDPROC.");
    Expect(capture.messages.size() == 1, "Expected the Unicode-over-VK rebind to forward exactly one trigger key-up message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Unicode-over-VK rebind trigger WM_KEYUP");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
           "Expected Unicode output to ignore the configured VK when handling WM_KEYUP.");
}

void RunKeyRebindRuntimeShiftLayerUnicodeOutputIgnoresVkTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputUnicode = 'c';
    rebind.shiftLayerEnabled = true;
    rebind.shiftLayerOutputUnicode = '5';
    rebind.shiftLayerOutputVK = VK_LSHIFT;
    PrepareRebindRuntimeCase("key_rebind_runtime_shift_layer_unicode_output_ignores_vk", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ResetSyntheticRebindKeyEventsForTest();
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
           "Expected the synthetic rebind key event log to start empty for the Shift-layer Unicode-over-VK test.");

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, true);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
    Expect(keyDownResult.consumed, "Expected the Shift-layer Unicode-over-VK rebind to consume WM_KEYDOWN.");
    Expect(keyDownResult.result == kCapturedWndProcResult,
           "Expected the Shift-layer Unicode-over-VK rebind to forward the trigger WM_KEYDOWN through the original WNDPROC.");
    Expect(capture.messages.size() == 1,
           "Expected the Shift-layer Unicode-over-VK rebind to forward exactly one trigger key-down message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Shift-layer Unicode-over-VK rebind trigger WM_KEYDOWN");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
           "Expected Shift-layer Unicode output to ignore the configured VK when handling WM_KEYDOWN.");

    capture.Clear();
    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), sourceLParam);
    Expect(charResult.consumed, "Expected the Shift-layer Unicode-over-VK rebind WM_CHAR to be consumed.");
    Expect(capture.messages.size() == 1,
           "Expected the Shift-layer Unicode-over-VK rebind to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, '5', "Shift-layer Unicode-over-VK rebind WM_CHAR");

    capture.Clear();
    const InputHandlerResult keyUpResult = HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    Expect(keyUpResult.consumed, "Expected the Shift-layer Unicode-over-VK rebind to consume WM_KEYUP.");
    Expect(keyUpResult.result == kCapturedWndProcResult,
           "Expected the Shift-layer Unicode-over-VK rebind to forward the trigger WM_KEYUP through the original WNDPROC.");
    Expect(capture.messages.size() == 1,
           "Expected the Shift-layer Unicode-over-VK rebind to forward exactly one trigger key-up message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Shift-layer Unicode-over-VK rebind trigger WM_KEYUP");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
           "Expected Shift-layer Unicode output to ignore the configured VK when handling WM_KEYUP.");
}

void RunKeyRebindRuntimeShiftLayerShiftActivatedTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    rebind.shiftLayerEnabled = true;
    rebind.shiftLayerOutputVK = 'D';
    rebind.shiftLayerOutputShifted = true;
    PrepareRebindRuntimeCase("key_rebind_runtime_shift_layer_shift_activated", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, true);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), BuildTestKeyboardMessageLParam('A', true));
    Expect(charResult.consumed, "Expected Shift-layer WM_CHAR to be consumed while Shift is down.");
    Expect(capture.messages.size() == 1, "Expected Shift-layer WM_CHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'D', "Shift-layer WM_CHAR");
}

void RunKeyRebindRuntimeShiftLayerCapsLockActivatedTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    rebind.shiftLayerEnabled = true;
    rebind.shiftLayerUsesCapsLock = true;
    rebind.shiftLayerOutputUnicode = 0x00D8;
    PrepareRebindRuntimeCase("key_rebind_runtime_shift_layer_caps_lock_activated", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, true);
    keyboardState.Apply();

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), BuildTestKeyboardMessageLParam('A', true));
    Expect(charResult.consumed, "Expected Caps-Lock-driven Shift-layer WM_CHAR to be consumed.");
    Expect(capture.messages.size() == 1,
           "Expected Caps-Lock-driven Shift-layer WM_CHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 0x00D8, "Caps-Lock Shift-layer WM_CHAR");
}

void RunKeyRebindRuntimeFullCapsLockHonoredTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'B';
    PrepareRebindRuntimeCase("key_rebind_runtime_full_caps_lock_honored", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, true);
    keyboardState.Apply();

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), BuildTestKeyboardMessageLParam('A', true));
    Expect(charResult.consumed, "Expected full rebind WM_CHAR to be consumed while Caps Lock is on.");
    Expect(capture.messages.size() == 1, "Expected full rebind WM_CHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'B', "Full rebind Caps Lock WM_CHAR");
}

void RunKeyRebindRuntimeSplitCapsLockIgnoredWithoutOptInTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    PrepareRebindRuntimeCase("key_rebind_runtime_split_caps_lock_ignored", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, true);
    keyboardState.Apply();

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), BuildTestKeyboardMessageLParam('A', true));
    Expect(charResult.consumed, "Expected split rebind WM_CHAR to be consumed while Caps Lock is on.");
    Expect(capture.messages.size() == 1, "Expected split rebind WM_CHAR to forward exactly one character message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'c', "Split rebind Caps Lock WM_CHAR");
}

void RunKeyRebindRuntimeNonTypableTriggerConsumesCharTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_non_typable_trigger", { MakeEnabledRebind('A', VK_HOME) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), BuildTestKeyboardMessageLParam('A', true));
    Expect(charResult.consumed, "Expected a rebind that cannot type to consume WM_CHAR.");
    Expect(charResult.result == 0, "Expected a rebind that cannot type to return result 0.");
    Expect(capture.messages.empty(), "Expected a rebind that cannot type to avoid forwarding WM_CHAR.");
}

void RunKeyRebindRuntimeTriggerDisabledStillTypesTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.triggerOutputDisabled = true;
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    PrepareRebindRuntimeCase("key_rebind_runtime_trigger_disabled_still_types", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
    Expect(keyDownResult.consumed, "Expected a trigger-disabled rebind to consume WM_KEYDOWN.");
    Expect(capture.messages.empty(), "Expected a trigger-disabled rebind to avoid forwarding WM_KEYDOWN.");

    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), sourceLParam);
    Expect(charResult.consumed, "Expected a trigger-disabled rebind to consume WM_CHAR.");
    Expect(capture.messages.size() == 1, "Expected a trigger-disabled rebind to still emit one WM_CHAR message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'c', "Trigger-disabled rebind WM_CHAR");
}

void RunKeyRebindRuntimeTypesDisabledStillTriggersTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.baseOutputDisabled = true;
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    PrepareRebindRuntimeCase("key_rebind_runtime_types_disabled_still_triggers", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
    Expect(keyDownResult.consumed, "Expected a types-disabled rebind to consume WM_KEYDOWN.");
    Expect(capture.messages.size() == 1, "Expected a types-disabled rebind to still forward one trigger WM_KEYDOWN message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Types-disabled rebind trigger WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), sourceLParam);
    Expect(charResult.consumed, "Expected a types-disabled rebind to consume WM_CHAR.");
    Expect(capture.messages.empty(), "Expected a types-disabled rebind to avoid forwarding WM_CHAR.");
}

void RunKeyRebindRuntimeShiftTypesDisabledStillTriggersTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'C';
    rebind.shiftLayerEnabled = true;
    rebind.shiftLayerOutputDisabled = true;
    rebind.shiftLayerOutputVK = 'D';
    PrepareRebindRuntimeCase("key_rebind_runtime_shift_types_disabled_still_triggers", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult baseCharResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), sourceLParam);
    Expect(baseCharResult.consumed, "Expected the base split rebind WM_CHAR to be consumed before Shift-layer disable activates.");
    Expect(capture.messages.size() == 1, "Expected the base split rebind to emit one WM_CHAR message before Shift-layer disable activates.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'c', "Base split rebind WM_CHAR before Shift-layer disable");

    capture.Clear();
    keyboardState.SetKeyDown(VK_SHIFT, true);
    keyboardState.Apply();

    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
    Expect(keyDownResult.consumed, "Expected a Shift-layer-types-disabled rebind to consume WM_KEYDOWN.");
    Expect(capture.messages.size() == 1, "Expected a Shift-layer-types-disabled rebind to still forward one trigger WM_KEYDOWN message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Shift-layer-types-disabled rebind trigger WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult shiftCharResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), sourceLParam);
    Expect(shiftCharResult.consumed, "Expected a Shift-layer-types-disabled rebind to consume WM_CHAR while Shift is down.");
    Expect(capture.messages.empty(), "Expected a Shift-layer-types-disabled rebind to avoid forwarding WM_CHAR while Shift is down.");
}

void RunKeyRebindRuntimeMouseSourceEmitsKeyAndCharTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind(VK_LBUTTON, 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'B';
    PrepareRebindRuntimeCase("key_rebind_runtime_mouse_source_emits_key_and_char", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const InputHandlerResult mouseDownResult = HandleKeyRebinding(window.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 34));
    Expect(mouseDownResult.consumed, "Expected a mouse-source rebind to consume WM_LBUTTONDOWN.");
    Expect(mouseDownResult.result == kCapturedWndProcResult,
           "Expected a mouse-source rebind to forward the rebinding result through the original WNDPROC.");
    Expect(capture.messages.size() == 2,
           "Expected a mouse-source rebind to forward both the target WM_KEYDOWN and generated WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Mouse-source rebind WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Mouse-source rebind WM_CHAR");

    capture.Clear();
    const InputHandlerResult mouseUpResult = HandleKeyRebinding(window.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(12, 34));
    Expect(mouseUpResult.consumed, "Expected a mouse-source rebind to consume WM_LBUTTONUP.");
    Expect(capture.messages.size() == 1, "Expected a mouse-source rebind WM_LBUTTONUP to forward exactly one key-up message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Mouse-source rebind WM_KEYUP");
}

void RunKeyRebindRuntimePlainKeyOutputReleasedOnTeardownTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_plain_key_output_released_on_teardown",
                             { MakeEnabledRebind('A', 'B') });
    ScopedRebindMessageCapture capture(window.hwnd());

    const InputHandlerResult keyDownResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    Expect(keyDownResult.consumed, "Expected the plain key-to-key rebind to consume WM_KEYDOWN.");
    Expect(capture.messages.size() == 1, "Expected the plain key rebind to forward exactly one WM_KEYDOWN.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Plain key rebind WM_KEYDOWN");

    capture.Clear();
    (void)HandleActivate(window.hwnd(), WM_KILLFOCUS, 0, 0);
    Expect(capture.messages.size() == 1,
           "Expected losing focus mid-hold to forward a matching WM_KEYUP for the held output key.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Plain key rebind forced-release WM_KEYUP");

    capture.Clear();
    (void)HandleActivate(window.hwnd(), WM_KILLFOCUS, 0, 0);
    Expect(capture.messages.empty(),
           "Expected a second teardown to forward nothing once the held output was already released.");
}

void RunKeyRebindRuntimePassthroughSourceReleasedOnEnableTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_passthrough_source_released_on_enable",
                             { MakeEnabledRebind(VK_LCONTROL, 'Z') });
    g_config.keyRebinds.enabled = false;
    g_config.keyRebinds.toggleHotkey = { VK_F8 };
    PublishConfigSnapshot();

    ScopedRebindMessageCapture capture(window.hwnd());

    const InputHandlerResult downResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_CONTROL, BuildTestKeyboardMessageLParam(VK_LCONTROL, true));
    Expect(!downResult.consumed, "Expected a source keydown while rebinds are disabled to pass through untouched.");
    Expect(capture.messages.empty(), "Expected the disabled-passthrough keydown not to forward any synthetic message.");
    (void)HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'W', BuildTestKeyboardMessageLParam('W', true));

    const InputHandlerResult toggleResult =
        HandleKeyRebindsToggle(window.hwnd(), WM_KEYDOWN, VK_F8, BuildTestKeyboardMessageLParam(VK_F8, true));
    Expect(toggleResult.consumed, "Expected the rebind toggle hotkey to be consumed.");
    Expect(g_config.keyRebinds.enabled, "Expected the toggle hotkey to enable rebinds.");

    Expect(capture.messages.size() == 1, "Expected enabling mid-hold to release the rebound key in the game, and no other.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_CONTROL, "Passthrough source release WM_KEYUP");
}

void RunHotkeyRuntimeExclusionHonoredOnTriggerOnReleaseTest(TestRunMode /*runMode*/ = TestRunMode::Automated) {
    const std::vector<DWORD> keys = { VK_MENU };
    const std::vector<DWORD> exclusions = { VK_SHIFT };

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, true);
    keyboardState.SetKeyDown(VK_MENU, false);
    keyboardState.Apply();

    Expect(!CheckHotkeyMatch(keys, VK_MENU, exclusions, true, 0, VK_MENU, true, false, false),
           "Expected a held Shift exclusion to block an Alt trigger-on-release match.");
    Expect(CheckHotkeyMatch(keys, VK_MENU, exclusions, true, 0, VK_MENU, true, false, true),
           "Expected trigger-on-hold release to skip exclusions so the mode can always deactivate.");

    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.Apply();
    Expect(CheckHotkeyMatch(keys, VK_MENU, exclusions, true, 0, VK_MENU, true, false, false),
           "Expected the Alt trigger-on-release match to succeed when the excluded key is not held.");
}

    void RunKeyRebindRuntimeModifierOutputReleasedOnDeactivateTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        PrepareRebindRuntimeCase("key_rebind_runtime_modifier_output_released_on_deactivate",
                     { MakeEnabledRebind('A', VK_LCONTROL) });

        ResetSyntheticRebindKeyEventsForTest();
        Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
            "Expected the synthetic rebind key event log to start empty.");
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
            "Expected no held synthetic rebind outputs before the modifier rebind test runs.");

        const UINT expectedScanCodeWithFlags = static_cast<UINT>(MapVirtualKeyW(VK_LCONTROL, MAPVK_VK_TO_VSC_EX));
        const InputHandlerResult keyDownResult =
         HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
        Expect(keyDownResult.consumed, "Expected the modifier-output rebind to consume WM_KEYDOWN.");
        Expect(GetSyntheticRebindKeyEventCountForTest() == 1,
            "Expected the modifier-output rebind to synthesize exactly one key-down event.");
        ExpectSyntheticRebindKeyEvent(0, expectedScanCodeWithFlags, true, "Modifier-output rebind WM_KEYDOWN");
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 1,
            "Expected the modifier-output rebind to track one held synthetic output after key down.");

        (void)HandleActivate(window.hwnd(), WM_KILLFOCUS, 0, 0);

        Expect(GetSyntheticRebindKeyEventCountForTest() == 2,
            "Expected the modifier-output rebind to synthesize a matching key-up event on focus loss.");
        ExpectSyntheticRebindKeyEvent(1, expectedScanCodeWithFlags, false, "Modifier-output rebind focus-loss release");
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
            "Expected focus loss to clear all held synthetic rebind outputs.");
    }

    void RunKeyRebindRuntimeSuppressedCapsLockReleasedOnDeactivateTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        PrepareRebindRuntimeCase("key_rebind_runtime_suppressed_caps_lock_released_on_deactivate", {});
        g_config.keyRebinds.enabled = false;
        g_config.keyRebinds.suppressCapsLockToggle = true;
        PublishConfigSnapshot();

        Expect(window.PumpMessages(), "Expected the test window to stay open before suppressed Caps Lock capture setup.");
        ScopedSubclassedInputCapture capture(window.hwnd());
        Expect(window.PumpMessages(), "Expected the test window to stay open after suppressed Caps Lock capture setup.");
        capture.Clear();

        const UINT capsLockScanCodeWithFlags = static_cast<UINT>(MapVirtualKeyW(VK_CAPITAL, MAPVK_VK_TO_VSC_EX));
        QueueSuppressedLowLevelKeyForTest(VK_CAPITAL, capsLockScanCodeWithFlags, false);

        ReleaseActiveLowLevelRebindKeys(window.hwnd());
        Expect(window.PumpMessages(), "Expected releasing suppressed Caps Lock on deactivate to keep the window open.");

        Expect(capture.messages.size() == 1,
            "Expected releasing suppressed Caps Lock without a matching rebind to forward one WM_KEYUP message.");
        ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_CAPITAL, "Suppressed Caps Lock focus-loss release WM_KEYUP");
        ExpectCapturedScanCode(capture, 0, capsLockScanCodeWithFlags, "Suppressed Caps Lock focus-loss release scan code");
    }

    void RunKeyRebindRuntimeCustomModifierOutputUsesSyntheticKeyTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        KeyRebind rebind = MakeEnabledRebind('A', 'B');
        rebind.useCustomOutput = true;
        rebind.customOutputVK = VK_LSHIFT;
        PrepareRebindRuntimeCase("key_rebind_runtime_custom_modifier_output_uses_synthetic_key", { rebind });
        ScopedRebindMessageCapture capture(window.hwnd());

        ResetSyntheticRebindKeyEventsForTest();
        Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
            "Expected the synthetic rebind key event log to start empty for the custom modifier-output test.");
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
            "Expected no held synthetic outputs before the custom modifier-output test runs.");

        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        const UINT expectedScanCodeWithFlags = static_cast<UINT>(MapVirtualKeyW(VK_LSHIFT, MAPVK_VK_TO_VSC_EX));
        const LPARAM sourceLParam = BuildTestKeyboardMessageLParam('A', true);

        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', sourceLParam);
        Expect(keyDownResult.consumed, "Expected a custom modifier-output rebind to consume WM_KEYDOWN.");
        Expect(capture.messages.empty(), "Expected a custom modifier-output rebind to avoid forwarding WM_KEYDOWN messages.");
        Expect(GetSyntheticRebindKeyEventCountForTest() == 1,
            "Expected a custom modifier-output rebind to synthesize one key-down event.");
        ExpectSyntheticRebindKeyEvent(0, expectedScanCodeWithFlags, true, "Custom modifier-output rebind WM_KEYDOWN");
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 1,
            "Expected a custom modifier-output rebind to track one held synthetic output after key down.");

        capture.Clear();
        const InputHandlerResult keyUpResult =
            HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
        Expect(keyUpResult.consumed, "Expected a custom modifier-output rebind to consume WM_KEYUP.");
        Expect(capture.messages.empty(), "Expected a custom modifier-output rebind to avoid forwarding WM_KEYUP messages.");
        Expect(GetSyntheticRebindKeyEventCountForTest() == 2,
            "Expected a custom modifier-output rebind to synthesize a matching key-up event.");
        ExpectSyntheticRebindKeyEvent(1, expectedScanCodeWithFlags, false, "Custom modifier-output rebind WM_KEYUP");
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
            "Expected the custom modifier-output rebind to clear held synthetic output state on key up.");
    }

    void RunKeyRebindRuntimeWndProcKeepsSyntheticModifierHeldTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        KeyRebind rebind = MakeEnabledRebind('N', VK_LSHIFT);
        PrepareRebindRuntimeCase("key_rebind_runtime_wndproc_keeps_synthetic_modifier_held", { rebind });
        ScopedRebindMessageCapture capture(window.hwnd());

        const HWND previousSubclassedHwnd = g_subclassedHwnd.load(std::memory_order_acquire);
        g_subclassedHwnd.store(window.hwnd(), std::memory_order_release);

        ResetSyntheticRebindKeyEventsForTest();
        Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
            "Expected no held synthetic outputs before the subclassed WndProc modifier-hold test runs.");

        const UINT expectedScanCodeWithFlags = static_cast<UINT>(MapVirtualKeyW(VK_LSHIFT, MAPVK_VK_TO_VSC_EX));
        const LPARAM sourceDownLParam = BuildTestKeyboardMessageLParam('N', true);
        const LPARAM sourceUpLParam = BuildTestKeyboardMessageLParam('N', false);

        try {
            const LRESULT keyDownResult = SubclassedWndProc(window.hwnd(), WM_KEYDOWN, 'N', sourceDownLParam);
            Expect(keyDownResult == 0 || keyDownResult == kCapturedWndProcResult,
                "Expected the subclassed WndProc modifier-hold test to return a handled result for WM_KEYDOWN.");
            Expect(GetSyntheticRebindKeyEventCountForTest() == 1,
                "Expected the subclassed WndProc modifier-hold test to synthesize one key-down event.");
            ExpectSyntheticRebindKeyEvent(0, expectedScanCodeWithFlags, true, "Subclassed WndProc modifier-hold WM_KEYDOWN");
            Expect(GetActiveSyntheticRebindOutputCountForTest() == 1,
                "Expected the subclassed WndProc modifier-hold test to keep the synthetic modifier held after WM_KEYDOWN.");

            (void)SubclassedWndProc(window.hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(32, 48));
            Expect(GetActiveSyntheticRebindOutputCountForTest() == 1,
                "Expected unrelated WndProc traffic to preserve a held synthetic modifier output.");

            const LRESULT keyUpResult = SubclassedWndProc(window.hwnd(), WM_KEYUP, 'N', sourceUpLParam);
            Expect(keyUpResult == 0 || keyUpResult == kCapturedWndProcResult,
                "Expected the subclassed WndProc modifier-hold test to return a handled result for WM_KEYUP.");
            Expect(GetSyntheticRebindKeyEventCountForTest() == 2,
                "Expected the subclassed WndProc modifier-hold test to synthesize a matching key-up event.");
            ExpectSyntheticRebindKeyEvent(1, expectedScanCodeWithFlags, false, "Subclassed WndProc modifier-hold WM_KEYUP");
            Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
                "Expected the subclassed WndProc modifier-hold test to release the synthetic modifier on WM_KEYUP.");
        } catch (...) {
            g_subclassedHwnd.store(previousSubclassedHwnd, std::memory_order_release);
            throw;
        }

        g_subclassedHwnd.store(previousSubclassedHwnd, std::memory_order_release);
    }

void RunKeyRebindRuntimeModifierSourceDualShiftReleaseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_modifier_source_dual_shift_release",
                 { MakeEnabledRebind(VK_LSHIFT, VK_LCONTROL) });

    ResetSyntheticRebindKeyEventsForTest();
    Expect(GetSyntheticRebindKeyEventCountForTest() == 0,
        "Expected the synthetic rebind key event log to start empty for the dual-shift release test.");
    Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
        "Expected no held synthetic rebind outputs before the dual-shift release test runs.");

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.Apply();

    const UINT expectedScanCodeWithFlags = static_cast<UINT>(MapVirtualKeyW(VK_LCONTROL, MAPVK_VK_TO_VSC_EX));
    const LPARAM lShiftDownLParam = BuildTestKeyboardMessageLParam(VK_LSHIFT, true);
    const LPARAM rShiftDownLParam = BuildTestKeyboardMessageLParam(VK_RSHIFT, true);
    const LPARAM lShiftUpLParam = BuildTestKeyboardMessageLParam(VK_LSHIFT, false);

    SetPhysicalModifierDownForTest(VK_LSHIFT, true);
    SetPhysicalModifierDownForTest(VK_RSHIFT, false);
    keyboardState.SetKeyDown(VK_LSHIFT, true);
    keyboardState.Apply();

    const InputHandlerResult lShiftDownResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_SHIFT, lShiftDownLParam);
    Expect(lShiftDownResult.consumed, "Expected the LShift modifier-source rebind to consume WM_KEYDOWN.");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 1,
        "Expected one synthetic key-down event after LShift down.");
    ExpectSyntheticRebindKeyEvent(0, expectedScanCodeWithFlags, true, "Dual-shift LShift keydown");
    Expect(GetActiveSyntheticRebindOutputCountForTest() == 1,
        "Expected one held synthetic output after LShift down.");

    SetPhysicalModifierDownForTest(VK_RSHIFT, true);
    keyboardState.SetKeyDown(VK_RSHIFT, true);
    keyboardState.Apply();

    const InputHandlerResult rShiftDownResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_SHIFT, rShiftDownLParam);
    Expect(!rShiftDownResult.consumed, "Expected RShift keydown not to match the LShift-only rebind.");
    Expect(GetActiveSyntheticRebindOutputCountForTest() == 1,
        "Expected the synthetic output to remain held after unrelated RShift keydown.");

    keyboardState.SetKeyDown(VK_LSHIFT, false);
    keyboardState.SetKeyDown(VK_RSHIFT, false);
    keyboardState.Apply();
    SetPhysicalModifierDownForTest(VK_LSHIFT, true);
    SetPhysicalModifierDownForTest(VK_RSHIFT, false);

    const InputHandlerResult lShiftUpResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYUP, VK_SHIFT, lShiftUpLParam);
    Expect(lShiftUpResult.consumed,
        "Expected LShift keyup to release the synthetic output even when VK resolution is inverted by stale physical state.");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 2,
        "Expected a matching synthetic key-up event after LShift release.");
    ExpectSyntheticRebindKeyEvent(1, expectedScanCodeWithFlags, false, "Dual-shift LShift keyup");
    Expect(GetActiveSyntheticRebindOutputCountForTest() == 0,
        "Expected no stuck synthetic outputs after LShift release with stale physical state.");

    ResetPhysicalModifierStateForTest();
}

void RunKeyRebindRuntimeDisabledRebindIgnoredTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.enabled = false;
    PrepareRebindRuntimeCase("key_rebind_runtime_disabled_rebind_ignored", { rebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    const InputHandlerResult keyResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    Expect(!keyResult.consumed, "Expected disabled rebinds to be ignored for WM_KEYDOWN.");
    Expect(capture.messages.empty(), "Expected disabled rebinds to avoid forwarding WM_KEYDOWN.");

    const InputHandlerResult charResult =
        HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), BuildTestKeyboardMessageLParam('A', true));
    Expect(!charResult.consumed, "Expected disabled rebinds to be ignored for WM_CHAR.");
    Expect(capture.messages.empty(), "Expected disabled rebinds to avoid forwarding WM_CHAR.");
}

void RunKeyRebindRuntimeCursorStateKeyupPassthroughTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    KeyRebind cursorGrabbedRebind = MakeEnabledRebind(VK_SPACE, VK_BACK);
    cursorGrabbedRebind.cursorState = kKeyRebindCursorStateCursorGrabbed;

    PrepareRebindRuntimeCase("key_rebind_runtime_cursor_state_keyup_passthrough", { cursorGrabbedRebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    const LPARAM spaceDownLParam = BuildTestKeyboardMessageLParam(VK_SPACE, true);
    const LPARAM spaceUpLParam = BuildTestKeyboardMessageLParam(VK_SPACE, false);

    const InputHandlerResult keyDownResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_SPACE, spaceDownLParam);
    Expect(!keyDownResult.consumed,
        "Expected spacebar keydown to pass through when the cursor is free and the rebind is cursor-grabbed only.");
    Expect(GetUnreboundKeyDownCountForTest() == 1,
        "Expected the unrebound keydown to be tracked for passthrough.");

    capture.Clear();

    KeyRebind cursorFreeRebind = MakeEnabledRebind(VK_SPACE, VK_BACK);
    cursorFreeRebind.cursorState = kKeyRebindCursorStateCursorFree;
    g_config.keyRebinds.rebinds = { cursorFreeRebind };
    PublishConfigSnapshot();

    const InputHandlerResult keyUpResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYUP, VK_SPACE, spaceUpLParam);
    Expect(!keyUpResult.consumed,
        "Expected spacebar keyup to pass through when its keydown was not rebound, even though a rebind now matches.");
    Expect(GetUnreboundKeyDownCountForTest() == 0,
        "Expected the passthrough tracking to be cleared after keyup.");

    capture.Clear();

    const InputHandlerResult reboundDownResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_SPACE, spaceDownLParam);
    Expect(reboundDownResult.consumed,
        "Expected spacebar keydown to be consumed when the rebind matches.");
    Expect(capture.messages.size() == 1,
        "Expected the cursor-free rebind to forward exactly one WM_KEYDOWN message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_BACK, "Cursor-free rebind WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult reboundUpResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYUP, VK_SPACE, spaceUpLParam);
    Expect(reboundUpResult.consumed,
        "Expected spacebar keyup to be consumed when its keydown was rebound.");
    Expect(capture.messages.size() == 1,
        "Expected the cursor-free rebind to forward exactly one WM_KEYUP message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_BACK, "Cursor-free rebind WM_KEYUP");
    Expect(GetUnreboundKeyDownCountForTest() == 0,
        "Expected no passthrough tracking after a fully rebound key down+up cycle.");
}

void RunKeyRebindRuntimeHeldOutputReleasedOnRebindChangeTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    KeyRebind initialRebind = MakeEnabledRebind('A', VK_F3);
    PrepareRebindRuntimeCase("key_rebind_runtime_held_output_released_on_rebind_change", { initialRebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    const LPARAM downLParam = BuildTestKeyboardMessageLParam('A', true);
    const LPARAM upLParam = BuildTestKeyboardMessageLParam('A', false);

    const InputHandlerResult downResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', downLParam);
    Expect(downResult.consumed, "Expected the rebind to consume the keydown.");
    Expect(capture.messages.size() == 1, "Expected exactly one forwarded WM_KEYDOWN.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_F3, "Held-output rebind WM_KEYDOWN");

    capture.Clear();

    KeyRebind changedRebind = MakeEnabledRebind('A', VK_BACK);
    g_config.keyRebinds.rebinds = { changedRebind };
    PublishConfigSnapshot();

    const InputHandlerResult upResult = HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', upLParam);
    Expect(upResult.consumed, "Expected the keyup to be consumed while a rebound output is held.");
    Expect(capture.messages.size() == 1, "Expected exactly one forwarded WM_KEYUP.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_F3,
        "Release must key-up the output asserted on keydown (F3), not the output the now-active rebind resolves to.");
}

void RunKeyRebindRuntimeHeldOutputReleasedOnNoMatchUpTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_output_released_on_no_match_up",
                             { MakeEnabledRebind('A', VK_F3) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    const LPARAM downLParam = BuildTestKeyboardMessageLParam('A', true);
    const LPARAM upLParam = BuildTestKeyboardMessageLParam('A', false);

    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', downLParam);
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_F3, "Held-output DOWN forwards F3");

    capture.Clear();
    g_config.keyRebinds.rebinds = {};
    PublishConfigSnapshot();

    HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', upLParam);
    Expect(capture.messages.size() == 1,
        "Expected the held F3 to be released even though no rebind matches the keyup.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_F3,
        "Expected exactly the F3 key-up that the keydown asserted.");
}

void RunKeyRebindRuntimeHeldOutputReleasedOnMouseOutputUpTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_output_released_on_mouse_output_up",
                             { MakeEnabledRebind('A', VK_F3) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    const LPARAM downLParam = BuildTestKeyboardMessageLParam('A', true);
    const LPARAM upLParam = BuildTestKeyboardMessageLParam('A', false);

    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', downLParam);
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_F3, "Held-output DOWN forwards F3");

    capture.Clear();
    g_config.keyRebinds.rebinds = { MakeEnabledRebind('A', VK_RBUTTON) };
    PublishConfigSnapshot();

    HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', upLParam);
    Expect(capture.messages.size() == 1,
        "Expected the held F3 to be released even though the keyup now resolves to a mouse-button output.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_F3,
        "Expected the F3 key-up the keydown asserted, not a mouse-button up.");
}

void RunKeyRebindRuntimeHeldOutputReleasedOnModifierOutputUpTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_output_released_on_modifier_output_up",
                             { MakeEnabledRebind('A', VK_F3) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    const LPARAM downLParam = BuildTestKeyboardMessageLParam('A', true);
    const LPARAM upLParam = BuildTestKeyboardMessageLParam('A', false);

    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', downLParam);
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_F3, "Held-output DOWN forwards F3");

    capture.Clear();
    g_config.keyRebinds.rebinds = { MakeEnabledRebind('A', VK_LSHIFT) };
    PublishConfigSnapshot();

    HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', upLParam);
    Expect(capture.messages.size() == 1,
        "Expected the held F3 to be released even though the keyup now resolves to a modifier output.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_F3,
        "Expected the F3 key-up the keydown asserted, not a modifier release.");
}

void RunKeyRebindRuntimeHeldOutputReleasedOnGuiOpenTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_output_released_on_gui_open",
                             { MakeEnabledRebind(VK_LBUTTON, VK_F3) });
    g_config.guiHotkey = { VK_F6 };
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    g_showGui.store(false, std::memory_order_release);
    const bool previousGlInitialized = g_glInitialized.load(std::memory_order_acquire);
    g_glInitialized.store(true, std::memory_order_release);

    const InputHandlerResult downResult =
        HandleKeyRebinding(window.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 34));
    Expect(downResult.consumed, "Expected the mouse-source rebind to consume the button down.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_F3, "Mouse-source DOWN forwards F3");

    capture.Clear();

    const InputHandlerResult toggleResult =
        HandleGuiToggle(window.hwnd(), WM_KEYDOWN, VK_F6, BuildTestKeyboardMessageLParam(VK_F6, true));
    const bool guiOpened = g_showGui.load(std::memory_order_acquire);

    g_showGui.store(false, std::memory_order_release);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);

    Expect(toggleResult.consumed, "Expected the GUI toggle hotkey to be handled.");
    Expect(guiOpened, "Expected the GUI to open on the toggle hotkey.");
    Expect(capture.messages.size() == 1,
        "Expected opening the GUI while a rebind output is held to release it.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_F3,
        "Expected the held F3 to be released when the Toolscreen GUI opens mid-hold.");
}

static size_t CountCapturedMessages(const ScopedRebindMessageCapture& capture, UINT message) {
    size_t count = 0;
    for (const CapturedWindowMessage& captured : capture.messages) {
        if (captured.message == message) ++count;
    }
    return count;
}

void RunKeyRebindRuntimeHeldMouseOutputReleasedOnceOnUpTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_mouse_output_released_once_on_up",
                             { MakeEnabledRebind('A', VK_RBUTTON) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    Expect(CountCapturedMessages(capture, WM_RBUTTONDOWN) == 1, "Expected the keydown to press the rebound right button.");

    capture.Clear();
    HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    Expect(capture.messages.size() == 1 && CountCapturedMessages(capture, WM_RBUTTONUP) == 1,
           "Expected exactly one right-button release for the keyup.");
}

void RunKeyRebindRuntimeHeldMouseOutputRepeatsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_mouse_output_repeats",
                             { MakeEnabledRebind('A', VK_RBUTTON) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    constexpr LPARAM kPreviousStateDown = 1LL << 30;
    const auto repeat = [&] {
        Expect(HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true) | kPreviousStateDown).consumed,
               "Expected a repeat of the rebound key to stay hidden from the game.");
    };
    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    for (int i = 0; i < 3; ++i) { repeat(); }
    HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));

    Expect(CountCapturedMessages(capture, WM_RBUTTONDOWN) == 4, "Expected a right-button press for the keydown and for each repeat.");
    Expect(CountCapturedMessages(capture, WM_RBUTTONUP) == 1, "Expected one right-button release for the whole hold.");
    Expect(capture.messages.size() == 5, "Expected no other messages while the rebound key repeats.");

    // Opening the settings releases the button. A later repeat presses it again, so the key-up has to release it again.
    capture.Clear();
    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    ReleaseRebindOutputs(window.hwnd());
    repeat();
    HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    Expect(CountCapturedMessages(capture, WM_RBUTTONDOWN) == 2 && CountCapturedMessages(capture, WM_RBUTTONUP) == 2,
           "Expected the button that a repeat pressed again to be released with the key.");
}

void RunKeyRebindRuntimeHeldMouseOutputReleasedOnNoMatchUpTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_mouse_output_released_on_no_match_up",
                             { MakeEnabledRebind('A', VK_RBUTTON) });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    Expect(CountCapturedMessages(capture, WM_RBUTTONDOWN) == 1, "Expected the keydown to press the rebound right button.");

    // The rebind stops matching mid-hold (rebinds toggled off, edited, or a cursor-state rebind no longer applies).
    capture.Clear();
    g_config.keyRebinds.rebinds = {};
    PublishConfigSnapshot();

    const InputHandlerResult upResult =
        HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    Expect(upResult.consumed, "Expected the keyup to be consumed while a rebound mouse button is held.");
    Expect(capture.messages.size() == 1 && CountCapturedMessages(capture, WM_RBUTTONUP) == 1,
           "Expected the held right button to be released even though no rebind matches the keyup.");
}

void RunKeyRebindRuntimeHeldMouseOutputReleasedOnGuiOpenTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    PrepareRebindRuntimeCase("key_rebind_runtime_held_mouse_output_released_on_gui_open",
                             { MakeEnabledRebind('A', VK_RBUTTON) });
    g_config.guiHotkey = { VK_F6 };
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    ScopedCursorVisibilityOverride cursorVisible(true);

    g_showGui.store(false, std::memory_order_release);
    const bool previousGlInitialized = g_glInitialized.load(std::memory_order_acquire);
    g_glInitialized.store(true, std::memory_order_release);

    HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
    const bool pressed = CountCapturedMessages(capture, WM_RBUTTONDOWN) == 1;

    capture.Clear();
    // GUI toggles are debounced globally; an earlier test may have toggled it moments ago.
    g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
    const InputHandlerResult toggleResult =
        HandleGuiToggle(window.hwnd(), WM_KEYDOWN, VK_F6, BuildTestKeyboardMessageLParam(VK_F6, true));
    const bool guiOpened = g_showGui.load(std::memory_order_acquire);
    const size_t releases = CountCapturedMessages(capture, WM_RBUTTONUP);

    g_showGui.store(false, std::memory_order_release);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);

    Expect(pressed, "Expected the keydown to press the rebound right button.");
    Expect(toggleResult.consumed && guiOpened, "Expected the GUI to open on the toggle hotkey.");
    Expect(releases == 1, "Expected opening the GUI while a rebound mouse button is held to release it.");
}

void RunKeyRebindRuntimeCursorStatePriorityAndFallbackTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);

    KeyRebind anyRebind = MakeEnabledRebind('A', 'B');
    anyRebind.useCustomOutput = true;
    anyRebind.customOutputVK = 'B';
    anyRebind.cursorState = kKeyRebindCursorStateAny;

    KeyRebind cursorFreeRebind = MakeEnabledRebind('A', 'C');
    cursorFreeRebind.useCustomOutput = true;
    cursorFreeRebind.customOutputVK = 'C';
    cursorFreeRebind.cursorState = kKeyRebindCursorStateCursorFree;

    KeyRebind cursorGrabbedRebind = MakeEnabledRebind('A', 'D');
    cursorGrabbedRebind.useCustomOutput = true;
    cursorGrabbedRebind.customOutputVK = 'D';
    cursorGrabbedRebind.cursorState = kKeyRebindCursorStateCursorGrabbed;

    PrepareRebindRuntimeCase("key_rebind_runtime_cursor_state_priority_and_fallback",
                             { anyRebind, cursorFreeRebind, cursorGrabbedRebind });
    ScopedRebindMessageCapture capture(window.hwnd());

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM keyDownLParam = BuildTestKeyboardMessageLParam('A', true);

    {
        ScopedCursorVisibilityOverride cursorVisible(true);

        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
        Expect(keyDownResult.consumed, "Expected cursor-free rebind to consume WM_KEYDOWN when the cursor is visible.");
        Expect(capture.messages.size() == 1, "Expected visible-cursor rebind to forward exactly one WM_KEYDOWN message.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'C', "Cursor-free priority WM_KEYDOWN");

        capture.Clear();
        const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), keyDownLParam);
        Expect(charResult.consumed, "Expected cursor-free rebind to consume WM_CHAR when the cursor is visible.");
        Expect(capture.messages.size() == 1, "Expected visible-cursor rebind to forward exactly one WM_CHAR message.");
        ExpectCapturedMessage(capture, 0, WM_CHAR, 'c', "Cursor-free priority WM_CHAR");
    }

    capture.Clear();
    g_config.keyRebinds.rebinds = { anyRebind, cursorGrabbedRebind };
    PublishConfigSnapshot();

    {
        ScopedCursorVisibilityOverride cursorVisible(true);

        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
        Expect(keyDownResult.consumed,
               "Expected Any rebind to consume WM_KEYDOWN when only a non-matching grabbed-specific rebind exists.");
        Expect(capture.messages.size() == 1, "Expected visible-cursor fallback to forward exactly one WM_KEYDOWN message.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Cursor-state fallback WM_KEYDOWN");

        capture.Clear();
        const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), keyDownLParam);
        Expect(charResult.consumed,
               "Expected Any rebind to consume WM_CHAR when only a non-matching grabbed-specific rebind exists.");
        Expect(capture.messages.size() == 1, "Expected visible-cursor fallback to forward exactly one WM_CHAR message.");
        ExpectCapturedMessage(capture, 0, WM_CHAR, 'b', "Cursor-state fallback WM_CHAR");
    }
}

void RunKeyRepeatRuntimeLastPressedOnlyTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_repeat_runtime_last_pressed_only", {});
    g_config.useSystemKeyRepeat = false;
    PublishConfigSnapshot();
    Expect(window.PumpMessages(), "Expected the test window to stay open before local repeat capture setup.");
    ScopedSubclassedInputCapture capture(window.hwnd());
    Expect(window.PumpMessages(), "Expected the test window to stay open after local repeat capture setup.");
    capture.Clear();

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
        Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
        Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
    };

    postAndPump(WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true), "Initial A keydown");
    Expect(capture.messages.size() == 2, "Expected the initial A keydown to forward WM_KEYDOWN and WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'A', "Initial A WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'a', "Initial A WM_CHAR");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "First local repeat tick");
    Expect(capture.messages.size() == 2, "Expected the first local repeat tick to repeat the A keydown and character.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'A', "Repeated A WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'a', "Repeated A WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYDOWN, 'B', BuildTestKeyboardMessageLParam('B', true), "Initial B keydown");
    Expect(capture.messages.size() == 2, "Expected the initial B keydown to forward WM_KEYDOWN and WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Initial B WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Initial B WM_CHAR");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Second local repeat tick");
    Expect(capture.messages.size() == 2, "Expected the second local repeat tick to repeat only the most recently pressed key.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Repeated B WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Repeated B WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYUP, 'B', BuildTestKeyboardMessageLParam('B', false), "B keyup");
    Expect(capture.messages.size() == 1, "Expected releasing B to forward one WM_KEYUP message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "B WM_KEYUP");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Third local repeat tick");
    Expect(capture.messages.empty(), "Expected the earlier A key to stay non-repeating after the newer B key is released.");

    capture.Clear();
    postAndPump(WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false), "A keyup");
}

void RunKeyRepeatRuntimeLocalRepeatUsesRebindTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', 'B');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'B';
    PrepareRebindRuntimeCase("key_repeat_runtime_local_repeat_uses_rebind", { rebind });
    g_config.useSystemKeyRepeat = false;
    PublishConfigSnapshot();
    Expect(window.PumpMessages(), "Expected the test window to stay open before subclassed repeat capture setup.");
    ScopedSubclassedInputCapture capture(window.hwnd());
    Expect(window.PumpMessages(), "Expected the test window to stay open after subclassed repeat capture setup.");
    capture.Clear();

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
        Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
        Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
    };

    postAndPump(WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true), "Initial rebound A keydown");
    Expect(capture.messages.size() == 2, "Expected the initial rebound A keydown to forward the remapped WM_KEYDOWN and WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Initial rebound WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Initial rebound WM_CHAR");

    capture.Clear();
    LPARAM physicalRepeatLParam = BuildTestKeyboardMessageLParam('A', true);
    physicalRepeatLParam |= (static_cast<LPARAM>(1) << 30);
    postAndPump(WM_KEYDOWN, 'A', physicalRepeatLParam, "Physical repeat A keydown");
    Expect(capture.messages.empty(), "Expected physical auto-repeat WM_KEYDOWN/WM_CHAR to be suppressed when local repeat is enabled.");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick with rebound key");
    Expect(capture.messages.size() == 2, "Expected the local repeat tick to flow through the rebind pipeline.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Repeated rebound WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Repeated rebound WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false), "Rebound A keyup");
    Expect(capture.messages.size() == 1, "Expected releasing the rebound A key to forward one remapped WM_KEYUP.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Rebound WM_KEYUP");
}

void RunKeyRepeatRuntimeAutohotkeyDuplicateKeydownTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_repeat_runtime_autohotkey_duplicate_keydown", {});
    g_config.useSystemKeyRepeat = false;
    PublishConfigSnapshot();
    Expect(window.PumpMessages(), "Expected the test window to stay open before AutoHotkey duplicate repeat capture setup.");
    ScopedSubclassedInputCapture capture(window.hwnd());
    Expect(window.PumpMessages(), "Expected the test window to stay open after AutoHotkey duplicate repeat capture setup.");
    capture.Clear();

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
        Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
        Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
    };

    const LPARAM initialKeyDownLParam = BuildTestKeyboardMessageLParam('B', true);
    postAndPump(WM_KEYDOWN, 'B', initialKeyDownLParam, "Initial remapped B keydown");
    Expect(capture.messages.size() == 2, "Expected the initial remapped B keydown to forward WM_KEYDOWN and WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Initial remapped B WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Initial remapped B WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYDOWN, 'B', initialKeyDownLParam, "AutoHotkey-style duplicate B keydown");
    Expect(capture.messages.empty(),
           "Expected duplicate held-key WM_KEYDOWN/WM_CHAR without bit 30 to be suppressed when local repeat is enabled.");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick after duplicate remapped keydown");
    Expect(capture.messages.size() == 2, "Expected local repeat to continue after an AutoHotkey-style duplicate held-key keydown.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Repeated remapped B WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Repeated remapped B WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYUP, 'B', BuildTestKeyboardMessageLParam('B', false), "Remapped B keyup");
    Expect(capture.messages.size() == 1, "Expected releasing the remapped B key to forward one WM_KEYUP.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'B', "Remapped B WM_KEYUP");

    capture.Clear();
    postAndPump(WM_KEYDOWN, 'B', initialKeyDownLParam, "Fresh remapped B keydown after release");
    Expect(capture.messages.size() == 2, "Expected a fresh remapped B keydown after release to forward WM_KEYDOWN and WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "Fresh remapped B WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'b', "Fresh remapped B WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYUP, 'B', BuildTestKeyboardMessageLParam('B', false), "Final remapped B keyup");
}

void RunKeyRepeatRuntimeAutohotkeyRetainedNumpadScanTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_repeat_runtime_autohotkey_retained_numpad_scan", {});
    g_config.useSystemKeyRepeat = false;
    PublishConfigSnapshot();
    Expect(window.PumpMessages(), "Expected the test window to stay open before retained-scan repeat capture setup.");
    ScopedSubclassedInputCapture capture(window.hwnd());
    Expect(window.PumpMessages(), "Expected the test window to stay open after retained-scan repeat capture setup.");
    capture.Clear();

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
        Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
        Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
    };

    const UINT numpadClearScanCodeWithFlags = 0x4C;
    const LPARAM retainedScanKeyDownLParam = BuildTestKeyboardMessageLParamFromScan(numpadClearScanCodeWithFlags, true);
    postAndPump(WM_KEYDOWN, '5', retainedScanKeyDownLParam, "Initial remapped 5 keydown with retained numpad-clear scan");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick after retained numpad-clear scan");
    Expect(capture.messages.size() == 2,
           "Expected local repeat to normalize a retained numpad-clear scan so the remapped digit keeps producing WM_KEYDOWN and WM_CHAR.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, '5', "Repeated retained-scan WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, '5', "Repeated retained-scan WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYUP, '5', BuildTestKeyboardMessageLParamFromScan(numpadClearScanCodeWithFlags, false), "Retained-scan remapped 5 keyup");
}

void RunKeyRepeatRuntimeAutohotkeyNumpadClearCharOverrideTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_repeat_runtime_autohotkey_numpadclear_char_override", {});
    g_config.useSystemKeyRepeat = false;
    PublishConfigSnapshot();
    Expect(window.PumpMessages(), "Expected the test window to stay open before numpad-clear char override capture setup.");
    ScopedSubclassedInputCapture capture(window.hwnd());
    Expect(window.PumpMessages(), "Expected the test window to stay open after numpad-clear char override capture setup.");
    capture.Clear();

    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
        Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
        Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
    };

    const UINT numpadClearScanCodeWithFlags = 0x4C;
    const LPARAM numpadClearKeyDownLParam = BuildTestKeyboardMessageLParamFromScan(numpadClearScanCodeWithFlags, true);
    postAndPump(WM_KEYDOWN, VK_CLEAR, numpadClearKeyDownLParam, "Initial NumpadClear source keydown");

    capture.Clear();
    postAndPump(WM_CHAR, '5', numpadClearKeyDownLParam, "Remapped digit 5 char after NumpadClear keydown");
    Expect(capture.messages.size() == 1, "Expected the remapped digit char to forward once after the source NumpadClear keydown.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, '5', "Initial remapped digit WM_CHAR");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick after NumpadClear char override");
    Expect(capture.messages.size() == 2,
           "Expected local repeat to reuse the observed remapped digit after a non-typing NumpadClear source keydown.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, '5', "Repeated char-override WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, '5', "Repeated char-override WM_CHAR");

    capture.Clear();
    postAndPump(WM_KEYUP, '5', BuildTestKeyboardMessageLParam('5', false), "Remapped digit 5 keyup after NumpadClear source");
    Expect(capture.messages.size() == 1, "Expected the remapped destination keyup to forward once after the NumpadClear source release.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, '5', "Remapped destination WM_KEYUP");

    capture.Clear();
    postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick after remapped destination keyup");
    Expect(capture.messages.empty(), "Expected repeat to stop after the remapped destination keyup releases the held NumpadClear source.");
}

    void RunKeyRepeatRuntimeAutohotkeyTypingThenClearAliasTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        PrepareRebindRuntimeCase("key_repeat_runtime_autohotkey_typing_then_clear_alias", {});
        g_config.useSystemKeyRepeat = false;
        PublishConfigSnapshot();
        Expect(window.PumpMessages(), "Expected the test window to stay open before typing-then-clear alias capture setup.");
        ScopedSubclassedInputCapture capture(window.hwnd());
        Expect(window.PumpMessages(), "Expected the test window to stay open after typing-then-clear alias capture setup.");
        capture.Clear();

        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        const UINT numpadClearScanCodeWithFlags = 0x4C;
        const LPARAM topRowFiveKeyDownLParam = BuildTestKeyboardMessageLParam('5', true);
        const LPARAM numpadClearKeyDownLParam = BuildTestKeyboardMessageLParamFromScan(numpadClearScanCodeWithFlags, true);

        Expect(PostMessageW(window.hwnd(), WM_KEYDOWN, '5', topRowFiveKeyDownLParam) != FALSE,
            "Expected the remapped digit keydown to post successfully.");
        Expect(PostMessageW(window.hwnd(), WM_KEYDOWN, VK_CLEAR, numpadClearKeyDownLParam) != FALSE,
            "Expected the trailing VK_CLEAR alias keydown to post successfully.");
        Expect(window.PumpMessages(), "Expected the typing-then-clear alias sequence to keep the window open while dispatching messages.");

        capture.Clear();
        Expect(PostMessageW(window.hwnd(), WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0) != FALSE,
            "Expected the local repeat tick to post successfully after the alias sequence.");
        Expect(window.PumpMessages(), "Expected the local repeat tick after the alias sequence to keep the window open.");
        Expect(capture.messages.size() == 2,
            "Expected the typing key to remain the repeat output even after an immediate trailing VK_CLEAR alias keydown.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, '5', "Repeated typing-alias WM_KEYDOWN");
        ExpectCapturedMessage(capture, 1, WM_CHAR, '5', "Repeated typing-alias WM_CHAR");

        capture.Clear();
        Expect(PostMessageW(window.hwnd(), WM_KEYUP, VK_CLEAR, BuildTestKeyboardMessageLParamFromScan(numpadClearScanCodeWithFlags, false)) != FALSE,
            "Expected the VK_CLEAR alias keyup to post successfully.");
        Expect(window.PumpMessages(), "Expected the VK_CLEAR alias keyup to keep the window open while dispatching messages.");

        capture.Clear();
        Expect(PostMessageW(window.hwnd(), WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0) != FALSE,
            "Expected the local repeat tick after alias release to post successfully.");
        Expect(window.PumpMessages(), "Expected the local repeat tick after alias release to keep the window open.");
        Expect(capture.messages.empty(), "Expected repeat to stop after the trailing VK_CLEAR alias keyup.");
    }

    void RunKeyRepeatRuntimeModifiersInterruptWhenEnabledTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        PrepareRebindRuntimeCase("key_repeat_runtime_modifiers_interrupt_when_enabled", {});
        g_config.useSystemKeyRepeat = false;
        PublishConfigSnapshot();
        Expect(window.PumpMessages(), "Expected the test window to stay open before modifier interrupt capture setup.");
        ScopedSubclassedInputCapture capture(window.hwnd());
        Expect(window.PumpMessages(), "Expected the test window to stay open after modifier interrupt capture setup.");
        capture.Clear();

        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
            Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
            Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
        };

        postAndPump(WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true), "Initial A keydown before interrupting modifier");
        Expect(capture.messages.size() == 2, "Expected the initial A keydown to forward WM_KEYDOWN and WM_CHAR.");

        capture.Clear();
        keyboardState.SetKeyDown(VK_SHIFT, true);
        keyboardState.Apply();
        postAndPump(WM_KEYDOWN, VK_SHIFT, BuildTestKeyboardMessageLParam(VK_SHIFT, true), "Shift keydown while A is held with interruption enabled");
        Expect(capture.messages.size() == 1, "Expected Shift keydown to forward once when modifier interruption is enabled.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_SHIFT, "Modifier WM_KEYDOWN with repeat interruption");

        capture.Clear();
        postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick after interrupting Shift keydown");
         Expect(capture.messages.empty(),
             "Expected pressing an interrupting modifier to stop the active local key repeat instead of switching repeat ownership to the modifier.");

        capture.Clear();
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.Apply();
        postAndPump(WM_KEYUP, VK_SHIFT, BuildTestKeyboardMessageLParam(VK_SHIFT, false), "Shift keyup after interrupting repeat");
        Expect(capture.messages.size() == 1, "Expected releasing Shift to forward one WM_KEYUP.");
        ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_SHIFT, "Modifier WM_KEYUP after interrupting repeat");

        capture.Clear();
        postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick after releasing interrupting modifier");
        Expect(capture.messages.empty(), "Expected the original A key to stay non-repeating after the interrupting modifier is released.");

        capture.Clear();
        postAndPump(WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false), "A keyup after interrupting repeat");
    }

    void RunKeyRepeatRuntimeModifierReleaseRestartsDelayTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        PrepareRebindRuntimeCase("key_repeat_runtime_modifier_release_restarts_delay", {});
        g_config.useSystemKeyRepeat = false;
        g_config.keyRepeatStartDelay = 100;
        g_config.keyRepeatDelay = 1;
        PublishConfigSnapshot();
        Expect(window.PumpMessages(), "Expected the test window to stay open before modifier-release repeat capture setup.");
        ScopedSubclassedInputCapture capture(window.hwnd());
        Expect(window.PumpMessages(), "Expected the test window to stay open after modifier-release repeat capture setup.");
        capture.Clear();

        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, true);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        auto postAndPump = [&](UINT message, WPARAM wParam, LPARAM lParam, const std::string& label) {
            Expect(PostMessageW(window.hwnd(), message, wParam, lParam) != FALSE, label + " should post successfully.");
            Expect(window.PumpMessages(), label + " should keep the window open while dispatching messages.");
        };

        int effectiveStartDelayMs = 0;
        int effectiveRepeatDelayMs = 0;
        Expect(GetEffectiveKeyRepeatTimings(effectiveStartDelayMs, effectiveRepeatDelayMs),
               "Expected effective key repeat timings to resolve for the modifier-release restart test.");

        postAndPump(WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true), "Initial shifted A keydown");
        Expect(capture.messages.size() == 2, "Expected the initial shifted A keydown to forward WM_KEYDOWN and uppercase WM_CHAR.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'A', "Initial shifted A WM_KEYDOWN");
        ExpectCapturedMessage(capture, 1, WM_CHAR, 'A', "Initial shifted A WM_CHAR");

        capture.Clear();
        postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Local repeat tick while Shift is held");
        Expect(capture.messages.size() == 2, "Expected local repeat to emit shifted output while Shift is held.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'A', "Repeated shifted A WM_KEYDOWN");
        ExpectCapturedMessage(capture, 1, WM_CHAR, 'A', "Repeated shifted A WM_CHAR");

        capture.Clear();
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.Apply();
        postAndPump(WM_KEYUP, VK_SHIFT, BuildTestKeyboardMessageLParam(VK_SHIFT, false), "Shift keyup while A remains held");
        Expect(capture.messages.size() == 1, "Expected releasing Shift to forward one WM_KEYUP.");
        ExpectCapturedMessage(capture, 0, WM_KEYUP, VK_SHIFT, "Shift WM_KEYUP while A remains held");

        capture.Clear();
        postAndPump(WM_TOOLSCREEN_LOCAL_KEY_REPEAT, 0, 0, "Immediate local repeat tick after Shift keyup");
        Expect(capture.messages.empty(), "Expected modifier release to restart the repeat delay before lowercase repeat resumes.");

        std::this_thread::sleep_for(std::chrono::milliseconds(effectiveStartDelayMs + 20));

        capture.Clear();
        Expect(window.PumpMessages(), "Expected the restarted local repeat timer to keep the window open after Shift keyup.");
        Expect(capture.messages.size() == 2,
               "Expected repeat to resume after the restarted delay once Shift is released; got " +
                   std::to_string(capture.messages.size()) + " captured messages.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'A', "Repeated lowercase A WM_KEYDOWN after Shift release");
        ExpectCapturedMessage(capture, 1, WM_CHAR, 'a', "Repeated lowercase A WM_CHAR after Shift release");

        capture.Clear();
        postAndPump(WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false), "A keyup after Shift-release repeat delay restart");
    }

void RunKeyRebindGuiKeyboardLayoutFullBindAndTriggerTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_full_bind_and_trigger");

    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayout();
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);

    SubmitKeyboardBindingEvent('B');
    RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the GUI full rebind flow to create exactly one key rebind.");
    const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
    Expect(rebind.fromKey == 'A', "Expected the GUI full rebind flow to bind from the clicked A key.");
    Expect(rebind.toKey == 'B', "Expected the GUI full rebind flow to bind the trigger output to B.");
    Expect(rebind.useCustomOutput, "Expected the GUI full rebind flow to enable the mirrored output binding state.");
    Expect(rebind.customOutputVK == 'B', "Expected the GUI full rebind flow to store B as the custom output VK.");
    Expect(!rebind.shiftLayerEnabled, "Expected the GUI full rebind flow to leave the shift layer disabled.");

    g_showGui.store(false, std::memory_order_release);
    PublishConfigSnapshot();

    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const LPARAM keyDownLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
    Expect(keyDownResult.consumed, "Expected the GUI-created full rebind to consume WM_KEYDOWN.");
    Expect(capture.messages.size() == 1, "Expected the GUI-created full rebind to forward exactly one WM_KEYDOWN message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "GUI full rebind WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), keyDownLParam);
    Expect(charResult.consumed, "Expected the GUI-created full rebind to consume WM_CHAR.");
    Expect(capture.messages.size() == 1, "Expected the GUI-created full rebind to forward exactly one WM_CHAR message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'b', "GUI full rebind WM_CHAR");
}

void RunKeyRebindGuiKeyboardLayoutSplitBindAndTriggerTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_split_bind_and_trigger");

    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayout();
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutSetSplitMode(true);
    RenderKeyboardInputsFrame(window);

    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::TypesVk);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('C');
    RenderKeyboardInputsFrame(window);

    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::TypesVkShift);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('D');
    RenderKeyboardInputsFrame(window);

    RequestGuiTestKeyboardLayoutSetShiftLayerUppercase(true);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutSetShiftLayerUsesCapsLock(true);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::TriggersVk);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('B');
    RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the GUI split rebind flow to create exactly one key rebind.");
    const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
    Expect(rebind.fromKey == 'A', "Expected the GUI split rebind flow to bind from the clicked A key.");
    Expect(rebind.toKey == 'B', "Expected the GUI split rebind flow to bind B as the trigger key.");
    Expect(rebind.useCustomOutput, "Expected the GUI split rebind flow to enable a custom base output.");
    Expect(rebind.customOutputVK == 'C', "Expected the GUI split rebind flow to store C as the base output VK.");
    Expect(rebind.shiftLayerEnabled, "Expected the GUI split rebind flow to enable the shift layer.");
    Expect(rebind.shiftLayerOutputVK == 'D', "Expected the GUI split rebind flow to store D as the shift-layer output VK.");
    Expect(rebind.shiftLayerOutputShifted, "Expected the GUI split rebind flow to store the shift-layer uppercase toggle.");
    Expect(rebind.shiftLayerUsesCapsLock, "Expected the GUI split rebind flow to store the Caps Lock shift-layer toggle.");

    g_showGui.store(false, std::memory_order_release);
    PublishConfigSnapshot();

    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, true);
    keyboardState.Apply();

    const LPARAM keyDownLParam = BuildTestKeyboardMessageLParam('A', true);
    const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
    Expect(keyDownResult.consumed, "Expected the GUI-created split rebind to consume WM_KEYDOWN.");
    Expect(capture.messages.size() == 1, "Expected the GUI-created split rebind to forward exactly one WM_KEYDOWN message.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'B', "GUI split rebind WM_KEYDOWN");

    capture.Clear();
    const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('A'), keyDownLParam);
    Expect(charResult.consumed, "Expected the GUI-created split rebind to consume WM_CHAR.");
    Expect(capture.messages.size() == 1, "Expected the GUI-created split rebind to forward exactly one WM_CHAR message.");
    ExpectCapturedMessage(capture, 0, WM_CHAR, 'D', "GUI split rebind WM_CHAR");
}

    void RunKeyRebindGuiTextOverridePickRejectsNonTypableKeyTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }

        KeyRebind rebind = MakeEnabledRebind('A', 'B');
        PrepareRebindGuiCase("key_rebind_gui_text_override_pick_rejects_non_typable_key", { rebind });

        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);

        RequestGuiTestOpenRebindTextOverrideBind(0);
        RenderKeyboardInputsFrame(window);

        SubmitKeyboardBindingEvent(VK_HOME);
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected the text-override Pick flow to keep the original rebind after rejecting Home.");
        const KeyRebind& rejectedRebind = g_config.keyRebinds.rebinds.front();
        Expect(rejectedRebind.fromKey == 'A', "Expected the rejected text-override Pick flow to keep the source key unchanged.");
        Expect(rejectedRebind.toKey == 'B', "Expected the rejected text-override Pick flow to keep the trigger key unchanged.");
        Expect(rejectedRebind.customOutputVK == 0,
            "Expected the text-override Pick flow to reject Home instead of storing it as a typed-output VK.");
        Expect(!rejectedRebind.useCustomOutput,
            "Expected the text-override Pick flow to leave custom output disabled after rejecting Home.");

        SubmitKeyboardBindingEvent('C');
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected the text-override Pick flow to keep a single rebind after accepting a valid typed-output key.");
        const KeyRebind& acceptedRebind = g_config.keyRebinds.rebinds.front();
        Expect(acceptedRebind.useCustomOutput,
            "Expected the text-override Pick flow to remain active after rejecting Home and then accepting C.");
        Expect(acceptedRebind.customOutputVK == 'C',
            "Expected the text-override Pick flow to keep waiting and accept C after rejecting Home.");
    }

    void RunKeyRebindGuiKeyboardLayoutDisabledOutputTest(TestRunMode runMode = TestRunMode::Automated) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_disabled_output");

        OpenKeyboardLayoutContext(window, 'A');
        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);

        GuiTestInteractionRect popupRect;
        Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.full_rebind", popupRect),
            "Expected the keyboard-layout popup to expose the full rebind option.");
        Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.split_rebind", popupRect),
            "Expected the keyboard-layout popup to expose the split rebind option.");
        Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.output_disabled", popupRect),
            "Expected the keyboard-layout popup to expose the disabled output option.");

        RequestGuiTestKeyboardLayoutSetOutputDisabled(true);
        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);

        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);

        Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.output", popupRect),
            "Expected the keyboard-layout Disable key mode to hide the full output binding row.");
        Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.types", popupRect),
            "Expected the keyboard-layout Disable key mode to hide the types binding row.");
        Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.types_shift", popupRect),
            "Expected the keyboard-layout Disable key mode to hide the Shift-layer types binding row.");
        Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.triggers", popupRect),
            "Expected the keyboard-layout Disable key mode to hide the triggers binding row.");
        Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.custom_input", popupRect),
            "Expected the keyboard-layout Disable key mode to hide the custom-input row.");

        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected the keyboard-layout disabled-output flow to create exactly one key rebind.");
        const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
        Expect(rebind.fromKey == 'A', "Expected the keyboard-layout disabled-output flow to bind from A.");
        Expect(rebind.toKey == 0, "Expected the keyboard-layout disabled-output flow to store a consume-only output.");
        Expect(rebind.enabled, "Expected the keyboard-layout disabled-output flow to keep the consume-only output active.");

        const GuiTestKeyboardLayoutKeyLabels labels =
         ExpectKeyboardLayoutKeyLabels('A', "Expected disabled-output keyboard-layout labels for A.");
        Expect(labels.primaryText == trc("label.none"),
            "Expected the disabled-output keyboard-layout key to render None as the primary label.");
        Expect(labels.secondaryText.empty(),
            "Expected the disabled-output keyboard-layout key to hide the trigger label.");

        g_showGui.store(false, std::memory_order_release);
        PublishConfigSnapshot();

        ScopedRebindMessageCapture capture(window.hwnd());
        const LPARAM keyDownLParam = BuildTestKeyboardMessageLParam('A', true);
        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
        Expect(keyDownResult.consumed, "Expected the GUI-created disabled-output rebind to consume WM_KEYDOWN.");
        Expect(capture.messages.empty(), "Expected the GUI-created disabled-output rebind to avoid forwarding WM_KEYDOWN.");

        const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), keyDownLParam);
        Expect(charResult.consumed, "Expected the GUI-created disabled-output rebind to consume WM_CHAR.");
        Expect(capture.messages.empty(), "Expected the GUI-created disabled-output rebind to avoid forwarding WM_CHAR.");

        g_showGui.store(true, std::memory_order_release);
        RequestGuiTestOpenKeyboardLayoutContext('A');
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutSetOutputDisabled(false);
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.rebinds.empty(),
            "Expected clearing the keyboard-layout disabled-output option to remove the consume-only override.");
    }

        void RunKeyRebindGuiKeyboardLayoutSplitDisabledTargetsTest(TestRunMode runMode = TestRunMode::Automated) {
            DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
            if (SkipIfNoModernGuiTestGL(window)) { return; }
            PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_split_disabled_targets");

            OpenKeyboardLayoutContext(window, 'A');
            RequestGuiTestKeyboardLayoutSetSplitMode(true);
            ResetGuiTestInteractionRects();
            RenderKeyboardInputsFrame(window);

            GuiTestInteractionRect popupRect;
            Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.types_disabled", popupRect),
                "Expected the keyboard-layout split popup to expose the disabled toggle for Types.");
            Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.types_shift_disabled", popupRect),
                "Expected the keyboard-layout split popup to expose the disabled toggle for Types (Shift).");
            Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.triggers_disabled", popupRect),
                "Expected the keyboard-layout split popup to expose the disabled toggle for Triggers.");

            RequestGuiTestKeyboardLayoutSetDisabledTarget(GuiTestKeyboardLayoutDisableTarget::Types, true);
            RenderKeyboardInputsFrame(window);
            RenderKeyboardInputsFrame(window);

            Expect(g_config.keyRebinds.rebinds.size() == 1,
                "Expected the keyboard-layout split disabled-target flow to create exactly one rebind.");
            const KeyRebind& typesDisabledRebind = g_config.keyRebinds.rebinds.front();
            Expect(typesDisabledRebind.baseOutputDisabled,
                "Expected the keyboard-layout split disabled-target flow to mark Types as disabled.");
            GuiTestKeyboardLayoutKeyLabels labels =
             ExpectKeyboardLayoutKeyLabels('A', "Expected split disabled-target keyboard-layout labels after disabling Types.");
            Expect(labels.primaryText == trc("label.none"),
                "Expected the split disabled-target keyboard-layout key to render None as the primary label when Types is disabled.");

            RequestGuiTestKeyboardLayoutSetDisabledTarget(GuiTestKeyboardLayoutDisableTarget::TypesVkShift, true);
            RenderKeyboardInputsFrame(window);
            RenderKeyboardInputsFrame(window);

            const KeyRebind& shiftDisabledRebind = g_config.keyRebinds.rebinds.front();
            Expect(shiftDisabledRebind.shiftLayerEnabled,
                "Expected the keyboard-layout split disabled-target flow to keep the Shift layer enabled when disabling Types (Shift).");
            Expect(shiftDisabledRebind.shiftLayerOutputDisabled,
                "Expected the keyboard-layout split disabled-target flow to mark Types (Shift) as disabled.");
            labels = ExpectKeyboardLayoutKeyLabels('A', "Expected split disabled-target keyboard-layout labels after disabling Types (Shift).");
                Expect(labels.shiftLayerText == trc("label.none"),
                    "Expected the split disabled-target keyboard-layout key to render None for the Shift-layer label.");

                RequestGuiTestKeyboardLayoutSetShiftLayerUsesCapsLock(true);
                RenderKeyboardInputsFrame(window);
                RenderKeyboardInputsFrame(window);

                const KeyRebind& shiftDisabledAfterCapsLockRebind = g_config.keyRebinds.rebinds.front();
                Expect(shiftDisabledAfterCapsLockRebind.shiftLayerOutputDisabled,
                    "Expected toggling the Caps Lock shift-layer checkbox to preserve a disabled Types (Shift) state.");
                labels = ExpectKeyboardLayoutKeyLabels('A', "Expected split disabled-target keyboard-layout labels after toggling Caps Lock activation.");
                Expect(labels.shiftLayerText == trc("label.none"),
                    "Expected the split disabled-target keyboard-layout key to keep rendering None for the Shift-layer label after toggling Caps Lock activation.");

            RequestGuiTestKeyboardLayoutSetDisabledTarget(GuiTestKeyboardLayoutDisableTarget::Triggers, true);
            RenderKeyboardInputsFrame(window);
            RenderKeyboardInputsFrame(window);

            const KeyRebind& triggersDisabledRebind = g_config.keyRebinds.rebinds.front();
            Expect(triggersDisabledRebind.triggerOutputDisabled,
                "Expected the keyboard-layout split disabled-target flow to mark Triggers as disabled.");
            labels = ExpectKeyboardLayoutKeyLabels('A', "Expected split disabled-target keyboard-layout labels after disabling Triggers.");
                Expect(labels.secondaryText == trc("label.none"),
                    "Expected the split disabled-target keyboard-layout key to render None as the trigger label.");
        }

void RunKeyRebindGuiKeyboardLayoutMouseSourceBindAndTriggerTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_mouse_source_bind_and_trigger");

    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayout();
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext(VK_LBUTTON);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);

    SubmitKeyboardBindingEvent('Q');
    RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the GUI mouse-source rebind flow to create exactly one key rebind.");
    const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
    Expect(rebind.fromKey == VK_LBUTTON, "Expected the GUI mouse-source rebind flow to bind from MB1.");
    Expect(rebind.toKey == 'Q', "Expected the GUI mouse-source rebind flow to bind Q as the target key.");
    Expect(rebind.useCustomOutput, "Expected the GUI mouse-source rebind flow to enable mirrored output binding state.");
    Expect(rebind.customOutputVK == 'Q', "Expected the GUI mouse-source rebind flow to store Q as the custom output VK.");

    g_showGui.store(false, std::memory_order_release);
    PublishConfigSnapshot();

    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.SetKeyDown(VK_SHIFT, false);
    keyboardState.SetToggle(VK_CAPITAL, false);
    keyboardState.Apply();

    const InputHandlerResult mouseDownResult = HandleKeyRebinding(window.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(12, 34));
    Expect(mouseDownResult.consumed, "Expected the GUI-created mouse-source rebind to consume WM_LBUTTONDOWN.");
    Expect(capture.messages.size() == 2,
           "Expected the GUI-created mouse-source rebind to forward both WM_KEYDOWN and WM_CHAR for the target key.");
    ExpectCapturedMessage(capture, 0, WM_KEYDOWN, 'Q', "GUI mouse-source rebind WM_KEYDOWN");
    ExpectCapturedMessage(capture, 1, WM_CHAR, 'q', "GUI mouse-source rebind WM_CHAR");

    capture.Clear();
    const InputHandlerResult mouseUpResult = HandleKeyRebinding(window.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(12, 34));
    Expect(mouseUpResult.consumed, "Expected the GUI-created mouse-source rebind to consume WM_LBUTTONUP.");
    Expect(capture.messages.size() == 1, "Expected the GUI-created mouse-source rebind to forward exactly one WM_KEYUP message.");
    ExpectCapturedMessage(capture, 0, WM_KEYUP, 'Q', "GUI mouse-source rebind WM_KEYUP");
}

void RunKeyRebindGuiKeyboardLayoutMouseTriggerLabelMappingTest(TestRunMode runMode = TestRunMode::Automated) {
    RunKeyboardLayoutTriggerLabelMappingCase("key_rebind_gui_keyboard_layout_mouse_trigger_label_mapping",
                                             VK_LBUTTON, 0x0001, "MB1", runMode);
}

void RunKeyRebindGuiKeyboardLayoutXButtonTriggerLabelMappingTest(TestRunMode runMode = TestRunMode::Automated) {
    RunKeyboardLayoutTriggerLabelMappingCase("key_rebind_gui_keyboard_layout_xbutton_trigger_label_mapping",
                                             VK_XBUTTON1, 0x0001, "MB4", runMode);
}

void RunKeyRebindGuiKeyboardLayoutScrollTriggerLabelMappingTest(TestRunMode runMode = TestRunMode::Automated) {
    RunKeyboardLayoutTriggerLabelMappingCase("key_rebind_gui_keyboard_layout_scroll_trigger_label_mapping",
                                             VK_TOOLSCREEN_SCROLL_UP, 0x0001, "SCROLL UP", runMode);
}

void RunKeyRebindGuiKeyboardLayoutPrintScreenLabelTest(TestRunMode runMode = TestRunMode::Automated) {
    Expect(VkToString(VK_SNAPSHOT) == "PRINT SCREEN" && StringToVk("PRINT SCREEN") == VK_SNAPSHOT,
           "Expected the name of Print Screen to be readable in both directions, got " + VkToString(VK_SNAPSHOT));

    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_print_screen_label", { MakeEnabledRebind('A', VK_SNAPSHOT) });
    OpenKeyboardLayout(window);
    RenderKeyboardInputsFrame(window);
    const GuiTestKeyboardLayoutKeyLabels labels = ExpectKeyboardLayoutKeyLabels('A', "Expected labels for a key that sends Print Screen.");
    Expect(labels.secondaryText == "PRINT SCREEN", "Expected the key to be labelled PRINT SCREEN, got " + labels.secondaryText);
}

void RunKeyRebindGuiKeyboardLayoutScrollSourcePopupOptionsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_scroll_source_popup_options");

    OpenKeyboardLayoutContext(window, VK_TOOLSCREEN_SCROLL_UP);
    ResetGuiTestInteractionRects();
    RenderKeyboardInputsFrame(window);

    GuiTestInteractionRect popupRect;
    Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.scroll_enabled", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to expose the default scroll option.");
    Expect(GetGuiTestInteractionRect("inputs.keyboard_layout.popup.scroll_disabled", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to expose the disabled option.");
    Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.full_rebind", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to hide the full rebind option.");
    Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.split_rebind", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to hide the split rebind option.");
    Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.output", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to hide the output binding row.");
    Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.types", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to hide the types binding row.");
    Expect(!GetGuiTestInteractionRect("inputs.keyboard_layout.popup.triggers", popupRect),
        "Expected the scroll-wheel keyboard-layout popup to hide the triggers binding row.");

    RequestGuiTestKeyboardLayoutSetScrollWheelEnabled(false);
    RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.size() == 1,
        "Expected disabling the scroll-wheel source in the keyboard-layout popup to create exactly one override rebind.");
    const KeyRebind& disabledRebind = g_config.keyRebinds.rebinds.front();
    Expect(disabledRebind.fromKey == VK_TOOLSCREEN_SCROLL_UP,
        "Expected disabling the scroll-wheel source in the keyboard-layout popup to keep Scroll Up as the source key.");
        Expect(disabledRebind.toKey == 0,
            "Expected disabling the scroll-wheel source in the keyboard-layout popup to store a consume-only override.");
        Expect(disabledRebind.enabled,
            "Expected disabling the scroll-wheel source in the keyboard-layout popup to keep the consume-only override active.");
    Expect(disabledRebind.cursorState == kKeyRebindCursorStateAny,
        "Expected disabling the scroll-wheel source in the keyboard-layout popup to target the active cursor-state view.");

        g_showGui.store(false, std::memory_order_release);
        PublishConfigSnapshot();
        ScopedRebindMessageCapture capture(window.hwnd());
        const InputHandlerResult blockedWheelResult =
         HandleKeyRebinding(window.hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(320, 240));
        Expect(blockedWheelResult.consumed,
            "Expected disabling the scroll-wheel source in the keyboard-layout popup to consume scroll wheel input.");
        Expect(capture.messages.empty(),
            "Expected disabling the scroll-wheel source in the keyboard-layout popup to avoid forwarding wheel messages.");
        g_showGui.store(true, std::memory_order_release);

    ResetGuiTestInteractionRects();
    RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutSetScrollWheelEnabled(true);
        RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.empty(),
        "Expected re-selecting the default scroll option in the keyboard-layout popup to clear the temporary scroll override.");
}

void RunKeyRebindGuiKeyboardLayoutCursorStateOverrideTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_cursor_state_override");

    OpenKeyboardLayoutContext(window, 'A');
    BindKeyboardLayoutTarget(window, false, 'B');

    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the Any layout bind flow to create exactly one key rebind.");
    Expect(g_config.keyRebinds.rebinds.front().cursorState == kKeyRebindCursorStateAny,
           "Expected the initial keyboard layout bind to target the Any cursor-state layout.");

    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::CursorFree);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('C');
    RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.size() == 2,
           "Expected creating a cursor-free layout override to keep the Any rebind and add a second rebind.");

    const KeyRebind* anyLayoutRebind = nullptr;
    const KeyRebind* cursorFreeLayoutRebind = nullptr;
    for (const KeyRebind& rebind : g_config.keyRebinds.rebinds) {
        if (rebind.fromKey != 'A') continue;
        if (rebind.cursorState == kKeyRebindCursorStateAny) {
            anyLayoutRebind = &rebind;
        } else if (rebind.cursorState == kKeyRebindCursorStateCursorFree) {
            cursorFreeLayoutRebind = &rebind;
        }
    }

    Expect(anyLayoutRebind != nullptr, "Expected the Any keyboard layout rebind to remain after creating a cursor-free override.");
    Expect(cursorFreeLayoutRebind != nullptr,
           "Expected the keyboard layout cursor-free view to create a cursor-free override rebind.");
    Expect(anyLayoutRebind->toKey == 'B' && anyLayoutRebind->customOutputVK == 'B',
           "Expected the Any keyboard layout rebind to preserve its original target.");
    Expect(cursorFreeLayoutRebind->toKey == 'C' && cursorFreeLayoutRebind->customOutputVK == 'C',
           "Expected the cursor-free keyboard layout override to store its own output target.");
}

void RunKeyRebindGuiKeyboardLayoutCursorStateOwnOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_cursor_state_own_output", { MakeEnabledRebind('A', 'B') });
    const auto& rebinds = g_config.keyRebinds.rebinds;

    // In the default layout this would do nothing, so it is not kept.
    OpenKeyboardLayoutContext(window, 'S');
    BindKeyboardLayoutTarget(window, false, 'S');
    Expect(rebinds.size() == 1, "Expected no rebind for a key set to itself in the default layout.");

    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::CursorFree);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    BindKeyboardLayoutTarget(window, false, 'A');
    Expect(rebinds.size() == 2 && rebinds.back().fromKey == 'A' && rebinds.back().toKey == 'A' &&
               rebinds.back().cursorState == kKeyRebindCursorStateCursorFree,
           "Expected a key set to itself in the cursor-free layout to be kept, because the default layout changes it.");

    // Cancelling another edit must not remove it.
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent(VK_ESCAPE);
    RenderKeyboardInputsFrame(window);
    Expect(rebinds.size() == 2, "Expected a cancelled capture to keep the rebind.");
}

    void RunKeyRebindGuiKeyboardLayoutAddCustomBindButtonTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kCustomLayoutSourceVk = VK_F13;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_add_custom_bind_button");

        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestOpenKeyboardLayout();
        RenderKeyboardInputsFrame(window);
            RequestGuiTestKeyboardLayoutBeginAddCustomBind();
            RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent(kCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.layoutExtraKeys.size() == 1,
            "Expected the Add Custom Bind flow to store exactly one extra layout source key.");
        Expect(g_config.keyRebinds.layoutExtraKeys.front() == kCustomLayoutSourceVk,
            "Expected the Add Custom Bind flow to store F13 as the extra layout source key.");

        const std::string customKeyRectId =
         std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kCustomLayoutSourceVk));
            (void)ExpectGuiInteractionRect(customKeyRectId.c_str(),
                            "Expected the custom layout key button to be rendered below the keyboard layout.");
            RequestGuiTestOpenKeyboardLayoutContext(kCustomLayoutSourceVk);
            RenderKeyboardInputsFrame(window);

        RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent('B');
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected configuring the custom layout key to create exactly one key rebind.");
        const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
        Expect(rebind.fromKey == kCustomLayoutSourceVk,
            "Expected the custom layout key rebind to bind from F13.");
        Expect(rebind.toKey == 'B', "Expected the custom layout key rebind to bind B as the target key.");
        Expect(rebind.useCustomOutput,
            "Expected the custom layout key full-bind flow to enable mirrored output binding state.");
        Expect(rebind.customOutputVK == 'B',
            "Expected the custom layout key full-bind flow to store B as the custom output VK.");
    }

    void RunKeyRebindGuiKeyboardLayoutRemoveCustomBindButtonTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kCustomLayoutSourceVk = VK_F13;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_remove_custom_bind_button");

        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestOpenKeyboardLayout();
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginAddCustomBind();
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent(kCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);

        RequestGuiTestOpenKeyboardLayoutContext(kCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent('B');
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.layoutExtraKeys.size() == 1,
               "Expected the remove custom bind fixture to start with one extra layout source key.");
        Expect(g_config.keyRebinds.rebinds.size() == 1,
               "Expected the remove custom bind fixture to start with one configured rebind.");

        RequestGuiTestKeyboardLayoutRemoveCustomKey(kCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutConfirmRemoveCustomKey();
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.layoutExtraKeys.empty(),
               "Expected removing a custom layout key to clear the stored extra layout keys.");
        Expect(g_config.keyRebinds.rebinds.empty(),
               "Expected removing a custom layout key to also delete its saved rebinds.");

        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);
        GuiTestInteractionRect removedKeyRect;
        const std::string customKeyRectId =
            std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kCustomLayoutSourceVk));
        Expect(!GetGuiTestInteractionRect(customKeyRectId.c_str(), removedKeyRect),
               "Expected the removed custom layout key button to disappear from the keyboard layout.");
    }

        void RunKeyRebindGuiKeyboardLayoutAddBuiltInCustomBindButtonTest(TestRunMode runMode = TestRunMode::Automated) {
            constexpr DWORD kBuiltInLayoutSourceVk = VK_F1;

            DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
            if (SkipIfNoModernGuiTestGL(window)) { return; }
            PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_add_built_in_custom_bind_button");

            RenderKeyboardInputsFrame(window);
            RenderKeyboardInputsFrame(window);
            RequestGuiTestOpenKeyboardLayout();
            RenderKeyboardInputsFrame(window);
            RequestGuiTestKeyboardLayoutBeginAddCustomBind();
            RenderKeyboardInputsFrame(window);
            SubmitKeyboardBindingEvent(kBuiltInLayoutSourceVk);
            RenderKeyboardInputsFrame(window);
            Expect(g_config.keyRebinds.layoutExtraKeys.empty(),
                "Expected Add Custom Bind not to add a second button for a key that the keyboard already shows.");

            // Older versions saved such keys.
            g_config.keyRebinds.layoutExtraKeys = { kBuiltInLayoutSourceVk };
            RenderKeyboardInputsFrame(window);
            RenderKeyboardInputsFrame(window);

            const std::string customKeyRectId =
             std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kBuiltInLayoutSourceVk));
            (void)ExpectGuiInteractionRect(customKeyRectId.c_str(),
                            "Expected Add Custom Bind to render a duplicate custom key square for F1.");

            RequestGuiTestOpenKeyboardLayoutContext(kBuiltInLayoutSourceVk);
            RenderKeyboardInputsFrame(window);
            RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
            RenderKeyboardInputsFrame(window);
            SubmitKeyboardBindingEvent('B');
            RenderKeyboardInputsFrame(window);

            Expect(g_config.keyRebinds.rebinds.size() == 1,
                "Expected configuring the built-in custom key square to create one rebind.");
            Expect(g_config.keyRebinds.rebinds.front().fromKey == kBuiltInLayoutSourceVk,
                "Expected the built-in custom key square to edit the F1 rebind.");

            RequestGuiTestKeyboardLayoutRemoveCustomKey(kBuiltInLayoutSourceVk);
            RenderKeyboardInputsFrame(window);

            Expect(g_config.keyRebinds.layoutExtraKeys.empty(),
                "Expected removing a built-in custom square to clear only the explicit custom layout key entry.");
            Expect(g_config.keyRebinds.rebinds.size() == 1,
                "Expected removing a built-in custom square to preserve the underlying rebind.");

            ResetGuiTestInteractionRects();
            RenderKeyboardInputsFrame(window);
            GuiTestInteractionRect removedKeyRect;
            Expect(!GetGuiTestInteractionRect(customKeyRectId.c_str(), removedKeyRect),
                "Expected the duplicate built-in custom key square to disappear after removal.");
        }

    void RunKeyRebindGuiKeyboardLayoutChangeCustomInputPickerTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kOriginalCustomLayoutSourceVk = VK_F13;
        constexpr DWORD kRetargetedCustomLayoutSourceVk = 'G';
        constexpr DWORD kRetargetedCustomLayoutSourceScan = 0x22;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_change_custom_input_picker");

        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestOpenKeyboardLayout();
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginAddCustomBind();
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent(kOriginalCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);

        RequestGuiTestOpenKeyboardLayoutContext(kOriginalCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent('B');
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.layoutExtraKeys.size() == 1,
            "Expected the custom input picker fixture to start with one explicit custom layout key.");
        Expect(g_config.keyRebinds.layoutExtraKeys.front() == kOriginalCustomLayoutSourceVk,
            "Expected the custom input picker fixture to start from F13.");
        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected the custom input picker fixture to start with one configured rebind.");

        RequestGuiTestKeyboardLayoutOpenCustomInputPicker();
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutSelectCustomInputScan(kRetargetedCustomLayoutSourceScan);
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.layoutExtraKeys.size() == 1,
            "Expected retargeting a custom key input to keep exactly one explicit custom layout key.");
        Expect(g_config.keyRebinds.layoutExtraKeys.front() == kRetargetedCustomLayoutSourceVk,
            "Expected retargeting a custom key input to store G as the new custom layout source key.");
        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected retargeting a custom key input to preserve the existing rebind entry.");
        Expect(g_config.keyRebinds.rebinds.front().fromKey == kRetargetedCustomLayoutSourceVk,
            "Expected retargeting a custom key input to migrate the rebind source to G.");
        Expect(g_config.keyRebinds.rebinds.front().toKey == 'B',
            "Expected retargeting a custom key input to preserve the configured output key.");

        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);

        GuiTestInteractionRect customKeyRect;
        const std::string oldCustomKeyRectId =
            std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kOriginalCustomLayoutSourceVk));
        const std::string newCustomKeyRectId =
            std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kRetargetedCustomLayoutSourceVk));
        Expect(!GetGuiTestInteractionRect(oldCustomKeyRectId.c_str(), customKeyRect),
            "Expected the original F13 custom key square to disappear after retargeting its input.");
        Expect(GetGuiTestInteractionRect(newCustomKeyRectId.c_str(), customKeyRect),
            "Expected the retargeted G custom key square to appear after changing the custom input key.");
    }

    void RunKeyRebindGuiKeyboardLayoutChangeCustomInputCaptureTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kOriginalCustomLayoutSourceVk = VK_F13;
        constexpr DWORD kRetargetedCustomLayoutSourceVk = 'G';

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_change_custom_input_capture");

        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestOpenKeyboardLayout();
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginAddCustomBind();
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent(kOriginalCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);

        RequestGuiTestOpenKeyboardLayoutContext(kOriginalCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent('B');
        RenderKeyboardInputsFrame(window);

        RequestGuiTestKeyboardLayoutBeginCustomInputCapture();
        RenderKeyboardInputsFrame(window);
        SubmitKeyboardBindingEvent(kRetargetedCustomLayoutSourceVk);
        RenderKeyboardInputsFrame(window);

        Expect(g_config.keyRebinds.layoutExtraKeys.size() == 1,
            "Expected live-capturing a custom key input to keep exactly one explicit custom layout key.");
        Expect(g_config.keyRebinds.layoutExtraKeys.front() == kRetargetedCustomLayoutSourceVk,
            "Expected live-capturing a custom key input to store G as the new custom layout source key.");
        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected live-capturing a custom key input to preserve the existing rebind entry.");
        Expect(g_config.keyRebinds.rebinds.front().fromKey == kRetargetedCustomLayoutSourceVk,
            "Expected live-capturing a custom key input to migrate the rebind source to G.");
        Expect(g_config.keyRebinds.rebinds.front().toKey == 'B',
            "Expected live-capturing a custom key input to preserve the configured output key.");

        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);

        GuiTestInteractionRect customKeyRect;
        const std::string oldCustomKeyRectId =
            std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kOriginalCustomLayoutSourceVk));
        const std::string newCustomKeyRectId =
            std::string("inputs.keyboard_layout.custom_key.") + std::to_string(static_cast<unsigned>(kRetargetedCustomLayoutSourceVk));
        Expect(!GetGuiTestInteractionRect(oldCustomKeyRectId.c_str(), customKeyRect),
            "Expected the original F13 custom key square to disappear after live-capturing a new input key.");
        Expect(GetGuiTestInteractionRect(newCustomKeyRectId.c_str(), customKeyRect),
            "Expected the retargeted G custom key square to appear after live-capturing a new input key.");
    }

    void RunKeyRebindGuiKeyboardLayoutFullBindScanPickerRuntimeTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kNumpadEnterScan = 0xE01C;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_full_bind_scan_picker_runtime");

        OpenKeyboardLayoutContext(window, 'A');
        BindKeyboardLayoutTarget(window, false, VK_RETURN);
        OpenKeyboardLayoutScanPicker(window);
        SetKeyboardLayoutScanFilter(window, GuiTestKeyboardLayoutScanFilterGroup::Numpad);
        SelectKeyboardLayoutScan(window, kNumpadEnterScan);

        Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the full rebind scan picker flow to create exactly one key rebind.");
        const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
        Expect(rebind.fromKey == 'A', "Expected the full rebind scan picker flow to bind from the clicked A key.");
        Expect(rebind.toKey == VK_RETURN, "Expected the full rebind scan picker flow to bind Return as the trigger key.");
        Expect(rebind.useCustomOutput, "Expected the full rebind scan picker flow to enable custom output state.");
        Expect(rebind.customOutputVK == VK_RETURN, "Expected the full rebind scan picker flow to mirror Return as the output VK.");
        Expect(rebind.customOutputScanCode == kNumpadEnterScan,
            "Expected the full rebind scan picker flow to store the Numpad Enter scan code override.");

        g_showGui.store(false, std::memory_order_release);
        PublishConfigSnapshot();

        ScopedRebindMessageCapture capture(window.hwnd());
        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
        Expect(keyDownResult.consumed, "Expected the GUI-created full rebind scan picker flow to consume WM_KEYDOWN.");
        Expect(capture.messages.size() == 1,
            "Expected the GUI-created full rebind scan picker flow to forward exactly one WM_KEYDOWN message.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_RETURN, "GUI full rebind scan picker WM_KEYDOWN");
        ExpectCapturedScanCode(capture, 0, kNumpadEnterScan, "GUI full rebind scan picker WM_KEYDOWN");
    }

    void RunKeyRebindGuiKeyboardLayoutFullBindScanPickerCannotTypeTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kHomeScan = 0xE047;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_full_bind_scan_picker_cannot_type");

        OpenKeyboardLayoutContext(window, 'A');
        OpenKeyboardLayoutScanPicker(window);
        SetKeyboardLayoutScanFilter(window, GuiTestKeyboardLayoutScanFilterGroup::Nav);
        SelectKeyboardLayoutScan(window, kHomeScan);

        Expect(g_config.keyRebinds.rebinds.size() == 1,
            "Expected the full rebind scan picker cannot-type flow to create exactly one key rebind.");
        const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
        Expect(rebind.fromKey == 'A',
            "Expected the full rebind scan picker cannot-type flow to bind from the clicked A key.");
        Expect(rebind.toKey == VK_HOME,
            "Expected the full rebind scan picker cannot-type flow to resolve Home as the trigger key.");
        Expect(rebind.useCustomOutput,
            "Expected the full rebind scan picker cannot-type flow to keep custom output state enabled.");
        Expect(rebind.customOutputVK == VK_HOME,
            "Expected the full rebind scan picker cannot-type flow to mirror Home as the editable full-output VK.");
        Expect(rebind.customOutputScanCode == kHomeScan,
            "Expected the full rebind scan picker cannot-type flow to store the Home scan code override.");

        ResetGuiTestInteractionRects();
        RenderKeyboardInputsFrame(window);

        const GuiTestKeyboardLayoutKeyLabels labels = ExpectKeyboardLayoutKeyLabels(
            'A', "Expected keyboard-layout labels after selecting Home from the full rebind scan picker.");
        Expect(labels.primaryText == "CT",
            "Expected selecting Home from the full rebind scan picker to render the compact cannot-type indicator.");

        auto osScanName = [](DWORD scanCodeWithFlags) -> std::string {
            LONG keyNameLParam = static_cast<LONG>((scanCodeWithFlags & 0xFF) << 16);
            if ((scanCodeWithFlags & 0xFF00) != 0) { keyNameLParam |= (1 << 24); }
            char keyName[64] = {};
            return GetKeyNameTextA(keyNameLParam, keyName, sizeof(keyName)) > 0 ? std::string(keyName) : std::string();
        };
        const std::string expectedHomeLabel = osScanName(kHomeScan);
        Expect(!expectedHomeLabel.empty() && expectedHomeLabel != osScanName(kHomeScan & 0xFF),
            "Expected the OS to name the extended Home scan code distinctly from Numpad 7 (the extended flag must be honored).");
        Expect(labels.secondaryText == expectedHomeLabel,
            "Expected selecting Home from the full rebind scan picker to render the OS Home label '" + expectedHomeLabel +
                "'. Actual='" + labels.secondaryText + "'");
        Expect(labels.shiftLayerText.empty(),
            "Expected selecting Home from the full rebind scan picker to avoid rendering a Shift-layer label.");

        g_showGui.store(false, std::memory_order_release);
        PublishConfigSnapshot();

        ScopedRebindMessageCapture capture(window.hwnd());
        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        const LPARAM keyDownLParam = BuildTestKeyboardMessageLParam('A', true);
        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', keyDownLParam);
        Expect(keyDownResult.consumed,
            "Expected the full rebind scan picker cannot-type flow to consume WM_KEYDOWN.");
        Expect(capture.messages.size() == 1,
            "Expected the full rebind scan picker cannot-type flow to forward exactly one WM_KEYDOWN message.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_HOME, "GUI full rebind scan picker cannot-type WM_KEYDOWN");
        ExpectCapturedScanCode(capture, 0, kHomeScan, "GUI full rebind scan picker cannot-type WM_KEYDOWN");

        capture.Clear();
        const InputHandlerResult charResult = HandleCharRebinding(window.hwnd(), WM_CHAR, static_cast<WPARAM>('a'), keyDownLParam);
        Expect(charResult.consumed,
            "Expected the full rebind scan picker cannot-type flow to consume WM_CHAR.");
        Expect(capture.messages.empty(),
            "Expected the full rebind scan picker cannot-type flow to avoid forwarding WM_CHAR.");
    }

    void RunKeyRebindGuiKeyboardLayoutScanPickerFilterTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kNumpadEnterScan = 0xE01C;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_scan_picker_filter");

        OpenKeyboardLayoutContext(window, 'A');
        BindKeyboardLayoutTarget(window, true, VK_RETURN);
        OpenKeyboardLayoutScanPicker(window);

        SetKeyboardLayoutScanFilter(window, GuiTestKeyboardLayoutScanFilterGroup::Alpha);
        SelectKeyboardLayoutScan(window, kNumpadEnterScan);

        Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the split rebind scan picker filter flow to create exactly one key rebind.");
        const KeyRebind& blockedRebind = g_config.keyRebinds.rebinds.front();
        Expect(blockedRebind.toKey == VK_RETURN, "Expected the split rebind scan picker filter flow to keep Return as the trigger key.");
        Expect(blockedRebind.customOutputScanCode == 0,
            "Expected the Alpha filter to reject selecting the Numpad Enter scan code override.");
        Expect(!blockedRebind.useCustomOutput,
            "Expected the Alpha filter rejection to avoid enabling custom output state for the trigger scan override.");

        SetKeyboardLayoutScanFilter(window, GuiTestKeyboardLayoutScanFilterGroup::Numpad);
        SelectKeyboardLayoutScan(window, kNumpadEnterScan);

        const KeyRebind& selectedRebind = g_config.keyRebinds.rebinds.front();
        Expect(selectedRebind.customOutputScanCode == kNumpadEnterScan,
            "Expected the Numpad filter to allow selecting the Numpad Enter scan code override.");
        Expect(selectedRebind.useCustomOutput,
            "Expected selecting the Numpad Enter scan code override to enable custom output state.");
    }

    void RunKeyRebindGuiKeyboardLayoutScanPickerResetToDefaultTest(TestRunMode runMode = TestRunMode::Automated) {
        constexpr DWORD kNumpadEnterScan = 0xE01C;
        constexpr DWORD kDefaultEnterScan = 0x001C;

        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        if (SkipIfNoModernGuiTestGL(window)) { return; }
        PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_scan_picker_reset_to_default");

        OpenKeyboardLayoutContext(window, 'A');
        BindKeyboardLayoutTarget(window, true, VK_RETURN);
        OpenKeyboardLayoutScanPicker(window);
        SetKeyboardLayoutScanFilter(window, GuiTestKeyboardLayoutScanFilterGroup::Numpad);
        SelectKeyboardLayoutScan(window, kNumpadEnterScan);

        Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the split rebind scan picker reset flow to create exactly one key rebind.");
        Expect(g_config.keyRebinds.rebinds.front().customOutputScanCode == kNumpadEnterScan,
            "Expected the split rebind scan picker reset flow to start with the Numpad Enter scan code override.");

        ResetKeyboardLayoutScanToDefault(window);

        const KeyRebind& rebind = g_config.keyRebinds.rebinds.front();
        Expect(rebind.fromKey == 'A', "Expected resetting the scan picker to preserve the source key.");
        Expect(rebind.toKey == VK_RETURN, "Expected resetting the scan picker to preserve the trigger key.");
        Expect(rebind.customOutputScanCode == 0, "Expected resetting the scan picker to clear the trigger scan override.");
        Expect(!rebind.useCustomOutput,
            "Expected resetting the scan picker to disable custom output state when no other overrides remain.");

        g_showGui.store(false, std::memory_order_release);
        PublishConfigSnapshot();

        ScopedRebindMessageCapture capture(window.hwnd());
        ScopedKeyboardStateOverride keyboardState;
        keyboardState.SetKeyDown(VK_SHIFT, false);
        keyboardState.SetToggle(VK_CAPITAL, false);
        keyboardState.Apply();

        const InputHandlerResult keyDownResult = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
        Expect(keyDownResult.consumed, "Expected the reset split rebind scan picker flow to consume WM_KEYDOWN.");
        Expect(capture.messages.size() == 1,
            "Expected the reset split rebind scan picker flow to forward exactly one WM_KEYDOWN message.");
        ExpectCapturedMessage(capture, 0, WM_KEYDOWN, VK_RETURN, "GUI split rebind scan picker reset WM_KEYDOWN");
        ExpectCapturedScanCode(capture, 0, kDefaultEnterScan, "GUI split rebind scan picker reset WM_KEYDOWN");
    }

void RunKeyRebindBindingEventKeepsMessageKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;

    struct BindingEventCase {
        DWORD messageVk;
        UINT scan;
        DWORD expectedVk;
        const char* label;
    };
    const BindingEventCase cases[] = {
        { VK_NUMPAD1, 0x4F, VK_NUMPAD1, "Numpad 1" },
        { VK_NUMPAD0, 0x52, VK_NUMPAD0, "Numpad 0" },
        { VK_DECIMAL, 0x53, VK_DECIMAL, "Numpad decimal" },
        { VK_END, 0xE04F, VK_END, "End" },
        { VK_PAUSE, 0x45, VK_PAUSE, "Pause" },
        { VK_SHIFT, 0x36, VK_RSHIFT, "Right Shift" },
        { VK_CONTROL, 0xE01D, VK_RCONTROL, "Right Ctrl" },
    };

    for (const BindingEventCase& testCase : cases) {
        MarkRebindBindingActive();
        uint64_t sequence = GetLatestBindingInputSequence();
        RegisterBindingInputEvent(WM_KEYDOWN, testCase.messageVk, BuildTestKeyboardMessageLParamFromScan(testCase.scan, true));

        DWORD capturedVk = 0;
        ScanCode capturedScanCode = 0;
        bool capturedIsMouse = false;
        Expect(ConsumeBindingInputEventSince(sequence, capturedVk, capturedScanCode, capturedIsMouse),
               std::string("Expected a binding event for ") + testCase.label + ".");
        Expect(capturedVk == testCase.expectedVk, std::string(testCase.label) + " was captured as VK " + std::to_string(capturedVk) +
                                                      " instead of " + std::to_string(testCase.expectedVk) + ".");
        Expect(capturedScanCode == testCase.scan, std::string("Expected the scan code of ") + testCase.label + " to be recorded.");
    }

    // Keys pressed together arrive between two frames.
    uint64_t sequence = GetLatestBindingInputSequence();
    SubmitKeyboardBindingEvent('J');
    SubmitKeyboardBindingEvent('K');
    const std::vector<BindingInputEvent> events = TakeBindingInputEventsSince(sequence);
    Expect(events.size() == 2 && events[0].vk == 'J' && events[1].vk == 'K', "Expected both keys in the order they were pressed.");
    Expect(TakeBindingInputEventsSince(sequence).empty(), "Expected each event only once.");
    for (int i = 0; i < 40; ++i) { SubmitKeyboardBindingEvent(i == 39 ? 'K' : 'J'); }
    const std::vector<BindingInputEvent> latest = TakeBindingInputEventsSince(sequence);
    Expect(latest.size() == 32 && latest.back().vk == 'K', "Expected the newest events after more than fit.");
}

void RunKeyRebindGuiKeyboardLayoutSplitTriggerClearsScanTest(TestRunMode runMode = TestRunMode::Automated) {
    constexpr DWORD kScanK = 0x25;

    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }

    KeyRebind rebind = MakeEnabledRebind('A', 'K');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'B';
    rebind.customOutputScanCode = kScanK;
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_split_trigger_clears_scan", { rebind });

    OpenKeyboardLayoutContext(window, 'A');
    BindKeyboardLayoutTarget(window, true, 'J');

    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the split trigger bind to keep one rebind.");
    const KeyRebind& updated = g_config.keyRebinds.rebinds.front();
    Expect(updated.toKey == 'J', "Expected the split trigger bind to store J.");
    Expect(updated.customOutputScanCode == 0, "Expected a new trigger key to drop the scan code chosen for the old one.");
    Expect(updated.useCustomOutput && updated.customOutputVK == 'B', "Expected the split trigger bind to keep the typed output.");
}

void RunKeyRebindGuiKeyboardLayoutDismissCancelsCaptureTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_dismiss_cancels_capture", { MakeEnabledRebind('A', 'K') });

    OpenKeyboardLayoutContext(window, 'A');
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);

    // Opening the menu of another key replaces the first one without cancelling it.
    RequestGuiTestOpenKeyboardLayoutContext('S');
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('J');
    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);

    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the abandoned capture to leave the rebind list alone.");
    Expect(g_config.keyRebinds.rebinds.front().toKey == 'K', "Expected the abandoned capture to leave the old rebind alone.");

    // A capture that created its rebind leaves an entry that does nothing, which should go away with it.
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);
    Expect(g_config.keyRebinds.rebinds.size() == 2, "Expected starting a capture to add a rebind for S.");
    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    Expect(g_config.keyRebinds.rebinds.size() == 1 && g_config.keyRebinds.rebinds.front().fromKey == 'A',
           "Expected the unused rebind for S to be removed.");
}

// Clicks a control of the open key menu. Mouse messages would not do, see ClickGeneralTabRect.
static void ClickKeyboardLayoutRect(DummyWindow& window, const std::string& id) {
    RenderKeyboardInputsFrame(window);
    const GuiTestInteractionRect rect = ExpectGuiInteractionRect(id.c_str(), id);
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((rect.minX + rect.maxX) * 0.5f, (rect.minY + rect.maxY) * 0.5f);
    RenderKeyboardInputsFrame(window);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    RenderKeyboardInputsFrame(window);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    RenderKeyboardInputsFrame(window);
    RenderKeyboardInputsFrame(window);
}

void RunKeyRebindGuiKeyboardLayoutCancelKeepsRebindTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    KeyRebind rebind = MakeEnabledRebind('A', 'K');
    rebind.baseOutputDisabled = true;
    rebind.triggerOutputDisabled = true;
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_cancel_keeps_rebind", { rebind });
    const auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string popup = "inputs.keyboard_layout.popup.";

    OpenKeyboardLayoutContext(window, 'A');
    RequestGuiTestKeyboardLayoutSetSplitMode(true);
    RenderKeyboardInputsFrame(window);
    rebind = rebinds.front();
    const auto expectUnchanged = [&](const std::string& action) {
        Expect(rebinds.size() == 1, action + " changed the number of rebinds.");
        const KeyRebind& now = rebinds.front();
        Expect(now.toKey == rebind.toKey && now.baseOutputDisabled == rebind.baseOutputDisabled &&
                   now.triggerOutputDisabled == rebind.triggerOutputDisabled && now.shiftLayerEnabled == rebind.shiftLayerEnabled &&
                   now.shiftLayerOutputDisabled == rebind.shiftLayerOutputDisabled && now.customOutputUnicode == rebind.customOutputUnicode,
               action + " changed the rebind.");
    };

    ClickKeyboardLayoutRect(window, popup + "triggers");
    SubmitKeyboardBindingEvent(VK_ESCAPE);
    RenderKeyboardInputsFrame(window);
    expectUnchanged("Cancelling a new trigger key");
    ClickKeyboardLayoutRect(window, popup + "types_custom");
    ClickKeyboardLayoutRect(window, popup + "unicode_cancel");
    expectUnchanged("Cancelling a typed character");
    ClickKeyboardLayoutRect(window, popup + "types_shift_custom");
    ClickKeyboardLayoutRect(window, popup + "unicode_cancel");
    expectUnchanged("Cancelling a typed Shift character");

    const auto typeCharacter = [&](const char* text) {
        ClickKeyboardLayoutRect(window, popup + "types_custom");
        ClickKeyboardLayoutRect(window, popup + "unicode_text");
        ImGui::GetIO().AddInputCharactersUTF8(text);
        RenderKeyboardInputsFrame(window);
        RenderKeyboardInputsFrame(window);
        ClickKeyboardLayoutRect(window, popup + "unicode_apply");
    };
    typeCharacter("U+zz");
    expectUnchanged("Applying text that is not a character");
    ClickKeyboardLayoutRect(window, popup + "unicode_cancel"); // The window stays open and shows why.
    typeCharacter("\\u00E9");
    Expect(rebinds.size() == 1 && rebinds.front().customOutputUnicode == 0xE9, "Expected \\u00E9 to be read as a character code.");
    Expect(!rebinds.front().baseOutputDisabled, "Expected a new character to turn typing back on.");

    // The rebind that a new edit adds goes away with it.
    RequestGuiTestOpenKeyboardLayoutContext('S');
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutSetSplitMode(true);
    RenderKeyboardInputsFrame(window);
    ClickKeyboardLayoutRect(window, popup + "types_shift_custom");
    Expect(rebinds.size() == 2, "Expected starting an edit to add a rebind for S.");
    ClickKeyboardLayoutRect(window, popup + "unicode_cancel");
    Expect(rebinds.size() == 1, "Expected cancelling the edit to remove it.");
}

void RunKeyRebindGuiKeyboardLayoutEnablesRebindTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    KeyRebind rebind = MakeEnabledRebind('A', 'K');
    rebind.enabled = false;
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_enables_rebind", { rebind });

    OpenKeyboardLayoutContext(window, 'A');
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::FullOutputVk);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent(VK_ESCAPE);
    RenderKeyboardInputsFrame(window);
    Expect(g_config.keyRebinds.rebinds.size() == 1 && !g_config.keyRebinds.rebinds.front().enabled,
           "Expected a cancelled edit to leave the rebind turned off.");

    BindKeyboardLayoutTarget(window, false, 'J');
    Expect(g_config.keyRebinds.rebinds.size() == 1, "Expected the edit to reuse the rebind.");
    Expect(g_config.keyRebinds.rebinds.front().enabled && g_config.keyRebinds.rebinds.front().toKey == 'J',
           "Expected a new output to turn the rebind on.");

    // The cursor-free layout does not show the outputs of a rebind that is turned off, so they must not come back there.
    g_config.keyRebinds.rebinds = { rebind };
    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::CursorFree);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext('A');
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutSetSplitMode(true);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutBeginBind(GuiTestKeyboardLayoutBindTarget::TypesVk);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent('C');
    RenderKeyboardInputsFrame(window);
    Expect(g_config.keyRebinds.rebinds.size() == 2 && !g_config.keyRebinds.rebinds.front().enabled,
           "Expected the rebind of the default layout to stay turned off.");
    const KeyRebind& added = g_config.keyRebinds.rebinds.back();
    Expect(added.enabled && added.toKey == 'A' && added.customOutputVK == 'C',
           "Expected only the typed key to change, got trigger " + VkToString(added.toKey));
}

void RunKeyRebindGuiKeyboardLayoutCursorStateClearsCharacterTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    KeyRebind rebind = MakeEnabledRebind('A', 'A');
    rebind.useCustomOutput = true;
    rebind.customOutputUnicode = 0xE9;
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_cursor_state_clears_character", { rebind });
    const auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string popup = "inputs.keyboard_layout.popup.";

    const auto clearCharacter = [&]() {
        RequestGuiTestOpenKeyboardLayoutContext('A');
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutSetSplitMode(true);
        RenderKeyboardInputsFrame(window);
        ClickKeyboardLayoutRect(window, popup + "types_custom");
        ClickKeyboardLayoutRect(window, popup + "unicode_text");
        for (int i = 0; i < 6; ++i) { // U+00E9
            for (const bool down : { true, false }) {
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, down);
                RenderKeyboardInputsFrame(window);
            }
        }
        ClickKeyboardLayoutRect(window, popup + "unicode_apply");
    };

    OpenKeyboardLayout(window);
    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::CursorFree);
    RenderKeyboardInputsFrame(window);
    clearCharacter();
    Expect(rebinds.size() == 2 && rebinds.front().customOutputUnicode == 0xE9, "Expected the default layout to keep its character.");
    Expect(rebinds.back().cursorState == kKeyRebindCursorStateCursorFree && rebinds.back().enabled &&
               rebinds.back().toKey == 'A' && rebinds.back().customOutputUnicode == 0,
           "Expected the cursor-free layout to type the normal key again.");

    g_config.keyRebinds.rebinds = { rebind };
    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::Any);
    RenderKeyboardInputsFrame(window);
    clearCharacter();
    Expect(rebinds.empty(), "Expected nothing to be left after clearing the character of the default layout.");
}

void RunKeyRebindGuiKeyboardLayoutCursorStateKeepsOwnKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_cursor_state_keeps_own_key");
    auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string popup = "inputs.keyboard_layout.popup.";
    OpenKeyboardLayout(window);

    // Changes that leave a key set to itself.
    const auto withChange = [](void (*change)(KeyRebind&)) {
        KeyRebind rebind = MakeEnabledRebind('A', 'A');
        change(rebind);
        return rebind;
    };
    const auto shiftLayer = [](KeyRebind& rebind) {
        rebind.shiftLayerEnabled = true;
        rebind.shiftLayerOutputDisabled = true;
    };
    struct Change {
        std::string control;
        KeyRebind rebind;
    };
    const std::vector<Change> changes = {
        { "types_disabled", withChange([](KeyRebind& rebind) { rebind.baseOutputDisabled = true; }) },
        { "triggers_disabled", withChange([](KeyRebind& rebind) { rebind.triggerOutputDisabled = true; }) },
        { "types_shift_disabled", withChange(shiftLayer) },
        { "types_uppercase", withChange([](KeyRebind& rebind) { rebind.baseOutputShifted = true; }) },
        { "full_rebind", withChange([](KeyRebind& rebind) { rebind.baseOutputDisabled = true; }) },
        { "full_rebind", withChange([](KeyRebind& rebind) { rebind.toKey = 0; }) },
        { "split_rebind", withChange([](KeyRebind& rebind) { rebind.toKey = 0; }) },
    };

    const auto applyChange = [&](const Change& change, GuiTestKeyboardLayoutCursorStateView view, const char* cursorState,
                                 const std::vector<KeyRebind>& others) {
        rebinds = others;
        rebinds.push_back(change.rebind);
        rebinds.back().cursorState = cursorState;
        RequestGuiTestKeyboardLayoutSetCursorStateView(view);
        RenderKeyboardInputsFrame(window);
        RequestGuiTestOpenKeyboardLayoutContext('A');
        RenderKeyboardInputsFrame(window);
        RequestGuiTestKeyboardLayoutSetSplitMode(true);
        RenderKeyboardInputsFrame(window);
        ResetGuiTestInteractionRects();
        ClickKeyboardLayoutRect(window, popup + change.control);
    };

    for (const Change& change : changes) {
        applyChange(change, GuiTestKeyboardLayoutCursorStateView::CursorFree, kKeyRebindCursorStateCursorFree, { MakeEnabledRebind('A', 'B') });
        Expect(rebinds.size() == 2 && rebinds.front().toKey == 'B', change.control + " changed the default layout.");
        const KeyRebind& kept = rebinds.back();
        Expect(kept.enabled && kept.fromKey == 'A' && kept.toKey == 'A' && kept.cursorState == kKeyRebindCursorStateCursorFree &&
                   !kept.baseOutputDisabled && !kept.triggerOutputDisabled && !kept.shiftLayerEnabled && !kept.baseOutputShifted,
               change.control + " did not leave the key set to itself.");

        // Without anything to undo, or in the default layout, the same entry does nothing.
        applyChange(change, GuiTestKeyboardLayoutCursorStateView::CursorFree, kKeyRebindCursorStateCursorFree, { MakeEnabledRebind('S', 'B') });
        Expect(rebinds.size() == 1, change.control + " kept an empty entry in the cursor-free layout.");
        applyChange(change, GuiTestKeyboardLayoutCursorStateView::CursorFree, kKeyRebindCursorStateCursorFree, { MakeEnabledRebind('A', 'A') });
        Expect(rebinds.size() == 1 && rebinds.front().cursorState == kKeyRebindCursorStateAny,
               change.control + " kept an empty entry although the default layout does not change the key.");
        applyChange(change, GuiTestKeyboardLayoutCursorStateView::Any, kKeyRebindCursorStateAny, {});
        Expect(rebinds.empty(), change.control + " kept an empty entry in the default layout.");
    }

    // Reset still removes the entry, which brings the default layout back.
    applyChange(changes.front(), GuiTestKeyboardLayoutCursorStateView::CursorFree, kKeyRebindCursorStateCursorFree,
                { MakeEnabledRebind('A', 'B') });
    ClickKeyboardLayoutRect(window, popup + "reset");
    Expect(rebinds.size() == 1 && rebinds.front().cursorState == kKeyRebindCursorStateAny, "Expected Reset to remove the entry.");

    // Moving a custom key to another key moves the entry with it.
    KeyRebind ownKey = MakeEnabledRebind(VK_F13, VK_F13);
    ownKey.cursorState = kKeyRebindCursorStateCursorFree;
    g_config.keyRebinds.layoutExtraKeys = { VK_F13 };
    rebinds = { MakeEnabledRebind(VK_F13, 'B'), ownKey };
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext(VK_F13);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutOpenCustomInputPicker();
    RenderKeyboardInputsFrame(window);
    RequestGuiTestKeyboardLayoutSelectCustomInputScan(0x22);
    RenderKeyboardInputsFrame(window);
    Expect(rebinds.size() == 2 && rebinds.front().fromKey == 'G' && rebinds.front().toKey == 'B' && rebinds.back().fromKey == 'G' &&
               rebinds.back().toKey == 'G',
           "Expected the moved key to stay set to itself in the cursor-free layout.");
}

void RunKeyRebindGuiKeyboardLayoutCursorStateScrollTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_cursor_state_scroll", { MakeEnabledRebind(VK_TOOLSCREEN_SCROLL_UP, 0) });
    const auto& rebinds = g_config.keyRebinds.rebinds;
    const std::string popup = "inputs.keyboard_layout.popup.";

    OpenKeyboardLayout(window);
    RequestGuiTestKeyboardLayoutSetCursorStateView(GuiTestKeyboardLayoutCursorStateView::CursorFree);
    RenderKeyboardInputsFrame(window);
    RequestGuiTestOpenKeyboardLayoutContext(VK_TOOLSCREEN_SCROLL_UP);
    RenderKeyboardInputsFrame(window);
    ClickKeyboardLayoutRect(window, popup + "scroll_disabled");
    Expect(rebinds.size() == 2 && rebinds.back().toKey == 0, "Expected the cursor-free layout to get its own entry.");
    ClickKeyboardLayoutRect(window, popup + "scroll_enabled");
    Expect(rebinds.size() == 2 && rebinds.front().toKey == 0 && rebinds.back().cursorState == kKeyRebindCursorStateCursorFree &&
               rebinds.back().toKey == VK_TOOLSCREEN_SCROLL_UP,
           "Expected scrolling to be turned back on for a free cursor only.");

    g_showGui.store(false, std::memory_order_release);
    PublishConfigSnapshot();
    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedCursorVisibilityOverride cursorVisible(true);
    const WPARAM wheelUp = MAKEWPARAM(0, WHEEL_DELTA);
    const InputHandlerResult result = HandleKeyRebinding(window.hwnd(), WM_MOUSEWHEEL, wheelUp, MAKELPARAM(320, 240));
    g_showGui.store(true, std::memory_order_release);
    Expect(result.consumed && capture.messages.size() == 1 && capture.messages.front().message == WM_MOUSEWHEEL &&
               GET_WHEEL_DELTA_WPARAM(capture.messages.front().wParam) == WHEEL_DELTA,
           "Expected the game to get the wheel message.");
}

void RunKeyRebindGuiKeyboardLayoutAddCustomBindEscapeTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_gui_keyboard_layout_add_custom_bind_escape");

    OpenKeyboardLayout(window);
    RequestGuiTestKeyboardLayoutBeginAddCustomBind();
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent(VK_ESCAPE);
    RenderKeyboardInputsFrame(window);
    SubmitKeyboardBindingEvent(VK_F13);
    RenderKeyboardInputsFrame(window);
    Expect(g_config.keyRebinds.layoutExtraKeys.empty(), "Expected Escape to cancel adding a key.");
}

// Plays keyboard and mouse events into the whole window procedure, with GetKeyState following them as Windows would.
class InputPlayer {
  public:
    explicit InputPlayer(HWND hwnd) : m_hwnd(hwnd), m_capture(hwnd) { m_keyboardState.Apply(); }

    void Down(DWORD vk) { SendKey(vk, true, false); }
    void Repeat(DWORD vk) { SendKey(vk, true, true); }
    void Up(DWORD vk) { SendKey(vk, false, false); }

    // As the low-level hook does it: Windows never learns about the key and the hook posts the message itself.
    void DownSuppressed(DWORD vk) {
        QueueSuppressedLowLevelKeyForTest(vk, MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX), false);
        Send(WM_KEYDOWN, MessageVk(vk), BuildTestKeyboardMessageLParam(vk, true));
    }
    void RepeatSuppressed(DWORD vk) { Send(WM_KEYDOWN, MessageVk(vk), BuildTestKeyboardMessageLParam(vk, true) | kPreviouslyDown); }
    void UpSuppressed(DWORD vk) {
        ClearLowLevelSuppressedKeysForTest();
        Send(WM_KEYUP, MessageVk(vk), BuildTestKeyboardMessageLParam(vk, false));
    }

    void Send(UINT message, WPARAM wParam, LPARAM lParam) { (void)SubclassedWndProc(m_hwnd, message, wParam, lParam); }

    // How many of these messages the game got since the last call.
    size_t Take(UINT message, WPARAM wParam) {
        const auto matches = [&](const CapturedWindowMessage& captured) {
            return captured.message == message && captured.wParam == wParam;
        };
        const size_t count = std::count_if(m_capture.messages.begin(), m_capture.messages.end(), matches);
        std::erase_if(m_capture.messages, matches);
        return count;
    }

    // Whether the game still considers the key down after everything it was sent.
    bool GameHolds(DWORD vk) const {
        bool held = false;
        for (const CapturedWindowMessage& captured : m_capture.messages) {
            if (captured.wParam != vk) continue;
            if (captured.message == WM_KEYDOWN || captured.message == WM_SYSKEYDOWN) held = true;
            if (captured.message == WM_KEYUP || captured.message == WM_SYSKEYUP) held = false;
        }
        return held;
    }

    void Clear() { m_capture.Clear(); }

  private:
    static constexpr LPARAM kPreviouslyDown = 1LL << 30;

    static WPARAM MessageVk(DWORD vk) {
        if (vk == VK_LCONTROL || vk == VK_RCONTROL) return VK_CONTROL;
        if (vk == VK_LSHIFT || vk == VK_RSHIFT) return VK_SHIFT;
        return vk;
    }

    void SendKey(DWORD vk, bool down, bool repeat) {
        m_keyboardState.SetKeyDown(static_cast<int>(vk), down);
        m_keyboardState.Apply();
        Send(down ? WM_KEYDOWN : WM_KEYUP, MessageVk(vk), BuildTestKeyboardMessageLParam(vk, down) | (repeat ? kPreviouslyDown : 0));
    }

    HWND m_hwnd = nullptr;
    ScopedSubclassedInputCapture m_capture;
    ScopedKeyboardStateOverride m_keyboardState;
};

static HotkeyConfig MakeTestModeHotkey(const std::vector<DWORD>& keys, const std::string& mode) {
    HotkeyConfig hotkey;
    hotkey.keys = keys;
    hotkey.mainMode = "Fullscreen";
    hotkey.secondaryMode = mode;
    hotkey.debounce = 0;
    return hotkey;
}

static void PublishTestHotkeys(const std::vector<HotkeyConfig>& hotkeys, const std::string& currentMode = "Fullscreen") {
    g_config.defaultMode = "Fullscreen";
    g_config.modes.clear();
    for (const char* modeId : { "Fullscreen", "Thin", "Wide" }) {
        ModeConfig mode;
        mode.id = modeId;
        mode.width = 400;
        mode.height = 300;
        g_config.modes.push_back(mode);
    }
    g_config.hotkeys = hotkeys;
    ResetAllHotkeySecondaryModes();
    PublishConfigSnapshot();
    if (GetPublishedCurrentModeId() != currentMode) { (void)SwitchToMode(currentMode, "test", true); }
    Expect(GetPublishedCurrentModeId() == currentMode, "Expected the test to start in mode " + currentMode + ".");
}

void RunHotkeyRuntimePressRepeatsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_press_repeats", {});
    HotkeyConfig blocked = MakeTestModeHotkey({ 'B' }, "Wide");
    blocked.blockKeyFromGame = true;
    SensitivityHotkeyConfig sensitivity;
    sensitivity.keys = { 'S' };
    sensitivity.toggle = true;
    sensitivity.debounce = 0;
    g_config.sensitivityHotkeys = { sensitivity };
    HotkeyConfig chord = MakeTestModeHotkey({ VK_LCONTROL, 'K' }, "Wide");
    chord.blockKeyFromGame = true;
    HotkeyConfig debounced = MakeTestModeHotkey({ 'D' }, "Thin");
    debounced.debounce = 60000;
    PublishTestHotkeys({ MakeTestModeHotkey({ 'X' }, "Thin"), blocked, chord, debounced });
    InputPlayer input(window.hwnd());

    input.Down('X');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected the press to switch the mode.");
    input.Repeat('X');
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected a repeat to switch the mode back.");
    input.Repeat('X');
    input.Up('X');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected each repeat to switch the mode again.");
    Expect(input.Take(WM_KEYDOWN, 'X') == 3 && input.Take(WM_KEYUP, 'X') == 1,
           "Expected the game to get the press, the repeats and the release of a hotkey that does not block its key.");

    input.Down('B');
    Expect(GetPublishedCurrentModeId() == "Wide", "Expected the blocked hotkey to switch the mode.");
    input.Repeat('B');
    input.Up('B');
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected a repeat of a blocked hotkey to switch the mode back.");
    Expect(input.Take(WM_KEYDOWN, 'B') == 0 && input.Take(WM_KEYUP, 'B') == 0, "Expected the game to see nothing of a blocked key.");

    input.Down('D');
    input.Repeat('D');
    input.Up('D');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected the debounce to hold back repeats.");

    // The game got the press of K, so it needs the release too, although a repeat triggered a hotkey that blocks K.
    input.Down('K');
    input.Down(VK_LCONTROL);
    input.Repeat('K');
    Expect(GetPublishedCurrentModeId() == "Wide", "Expected a repeat to complete the chord.");
    input.Up('K');
    input.Up(VK_LCONTROL);
    Expect(input.Take(WM_KEYDOWN, 'K') == 1 && input.Take(WM_KEYUP, 'K') == 1, "Expected K not to stay held in the game.");

    const auto isSensitivityActive = [] {
        std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);
        return g_tempSensitivityOverride.active;
    };
    input.Down('S');
    Expect(isSensitivityActive(), "Expected the sensitivity toggle to turn on.");
    input.Repeat('S');
    Expect(!isSensitivityActive(), "Expected a repeat to turn the sensitivity toggle off again.");
    input.Up('S');
    ClearTempSensitivityOverride();
}

void RunHotkeyRuntimeTogglesRepeatTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_toggles_repeat", {});
    g_config.keyRebinds.toggleHotkey = { VK_F7 };
    g_config.guiHotkey = { VK_F8 };
    PublishTestHotkeys({});
    InputPlayer input(window.hwnd());

    // Longer than the toggles' own debounce, which is the only thing holding repeats back.
    constexpr DWORD kPastDebounceMs = 260;
    Sleep(kPastDebounceMs);
    input.Down(VK_F7);
    Expect(!g_config.keyRebinds.enabled, "Expected the toggle hotkey to turn the rebinds off.");
    input.Repeat(VK_F7);
    Expect(!g_config.keyRebinds.enabled, "Expected the debounce to hold back an early repeat.");
    Sleep(kPastDebounceMs);
    input.Repeat(VK_F7);
    input.Up(VK_F7);
    Expect(g_config.keyRebinds.enabled, "Expected a repeat after the debounce to toggle again.");
    Expect(input.Take(WM_KEYDOWN, VK_F7) == 0, "Expected the repeats of a toggle hotkey to stay hidden like its press.");

    const bool previousGlInitialized = g_glInitialized.load(std::memory_order_acquire);
    g_glInitialized.store(true, std::memory_order_release);
    g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
    ResetTransientBindingUiState();
    g_showGui.store(true, std::memory_order_release);
    input.Down(VK_F8);
    const bool hotkeyClosed = !g_showGui.load(std::memory_order_acquire);
    Sleep(kPastDebounceMs);
    input.Repeat(VK_F8);
    const bool repeatOpened = g_showGui.load(std::memory_order_acquire);
    input.Up(VK_F8);
    Sleep(kPastDebounceMs);
    input.Down(VK_ESCAPE);
    const bool closed = !g_showGui.load(std::memory_order_acquire);
    Sleep(kPastDebounceMs);
    input.Repeat(VK_ESCAPE);
    input.Up(VK_ESCAPE);
    g_showGui.store(false, std::memory_order_release);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);
    Expect(hotkeyClosed && repeatOpened, "Expected holding the settings hotkey to close the settings and open them again.");
    Expect(closed, "Expected Escape to close the settings.");
    Expect(input.Take(WM_KEYDOWN, VK_ESCAPE) == 0, "Expected no Escape press to reach the game while the closing Escape is held.");
}

void RunHotkeyRuntimeRebindMatchesTriggerTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind split = MakeEnabledRebind('G', 'F');
    split.useCustomOutput = true;
    split.customOutputVK = 'X';
    split.shiftLayerEnabled = true;
    split.shiftLayerOutputVK = 'Z';
    KeyRebind typesOnly = MakeEnabledRebind('H', 'F');
    typesOnly.triggerOutputDisabled = true;
    typesOnly.useCustomOutput = true;
    typesOnly.customOutputVK = 'X';
    KeyRebind typesFunctionKey = MakeEnabledRebind('J', 'F');
    typesFunctionKey.useCustomOutput = true;
    typesFunctionKey.customOutputVK = VK_F9;
    PrepareRebindRuntimeCase("hotkey_runtime_rebind_matches_trigger", { split, typesOnly, typesFunctionKey });
    Expect(!Config().keyRebinds.resolveRebindTargetsForHotkeys, "Expected hotkeys to ignore rebind targets by default.");

    InputPlayer input(window.hwnd());
    // Whether pressing the source key activates a hotkey set to hotkeyKey.
    const auto activates = [&](DWORD source, DWORD hotkeyKey, bool shift = false) {
        PublishTestHotkeys({ MakeTestModeHotkey({ hotkeyKey }, "Thin") });
        if (shift) input.Down(VK_LSHIFT);
        input.Down(source);
        input.Up(source);
        if (shift) input.Up(VK_LSHIFT);
        return GetPublishedCurrentModeId() == "Thin";
    };

    g_config.keyRebinds.resolveRebindTargetsForHotkeys = true;
    Expect(!activates('G', 'X'), "Expected the key a rebind types not to activate a hotkey.");
    Expect(!activates('G', 'Z', true), "Expected the key a rebind types with Shift not to activate a hotkey.");
    Expect(activates('G', 'F'), "Expected the key a rebind triggers to activate a hotkey.");
    Expect(activates('X', 'X'), "Expected the hotkey's own key to still activate it.");
    Expect(!activates('H', 'X') && !activates('H', 'F'), "Expected a rebind that triggers nothing not to activate a hotkey.");
    Expect(activates('J', VK_F9) && !activates('J', 'F'), "Expected a typed function key to count, because the game gets it pressed.");

    g_config.keyRebinds.resolveRebindTargetsForHotkeys = false;
    Expect(!activates('G', 'F') && activates('G', 'G'), "Expected only the pressed key to count with the option off.");
}

void RunHotkeyRuntimeHoldFollowsItsPressTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('G', 'F');
    PrepareRebindRuntimeCase("hotkey_runtime_hold_follows_its_press", { rebind });
    g_config.keyRebinds.resolveRebindTargetsForHotkeys = true;

    HotkeyConfig chord = MakeTestModeHotkey({ VK_LCONTROL, 'X' }, "Thin");
    chord.triggerOnHold = true;
    chord.blockKeyFromGame = true;
    HotkeyConfig caps = MakeTestModeHotkey({ VK_CAPITAL }, "Thin");
    caps.triggerOnHold = true;
    HotkeyConfig viaRebind = MakeTestModeHotkey({ 'F' }, "Thin");
    viaRebind.triggerOnHold = true;
    PublishTestHotkeys({ chord, caps, viaRebind }, "Wide");
    InputPlayer input(window.hwnd());

    input.Down('X');
    input.Up('X');
    Expect(GetPublishedCurrentModeId() == "Wide", "Expected plain X not to end a mode that the Ctrl+X hold never started.");
    Expect(input.Take(WM_KEYDOWN, 'X') == 1 && input.Take(WM_KEYUP, 'X') == 1, "Expected the game to get plain X as a full press.");

    input.Down(VK_LCONTROL);
    input.Down('X');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected Ctrl+X to start the hold mode.");
    input.Repeat('X');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected the hold mode to survive repeats.");
    input.Up(VK_LCONTROL);
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected releasing the modifier to end the hold mode.");
    input.Repeat('X');
    input.Up('X');
    Expect(input.Take(WM_KEYDOWN, 'X') == 0 && input.Take(WM_KEYUP, 'X') == 0,
           "Expected a blocked hold key to stay hidden until its release.");

    input.DownSuppressed(VK_CAPITAL);
    input.RepeatSuppressed(VK_CAPITAL);
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected a hold on a suppressed Caps Lock to survive repeats.");
    input.UpSuppressed(VK_CAPITAL);
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected releasing the suppressed Caps Lock to end the hold mode.");

    input.Down('G');
    input.Repeat('G');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected a hold matched through a rebind to follow the physical key.");
    input.Up('G');
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected releasing the rebound key to end the hold mode.");
}

void RunHotkeyRuntimeReleaseNeedsItsPressTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_release_needs_its_press", {});
    HotkeyConfig chord = MakeTestModeHotkey({ VK_LCONTROL, 'X' }, "Thin");
    chord.triggerOnRelease = true;
    HotkeyConfig grabbed = MakeTestModeHotkey({ 'Y' }, "Wide");
    grabbed.triggerOnRelease = true;
    grabbed.blockKeyFromGame = true;
    grabbed.conditions.gameState = { "any,cursor_grabbed" };
    PublishTestHotkeys({ chord, grabbed });
    InputPlayer input(window.hwnd());

    input.Down('X');
    input.Up('X');
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected plain X not to fire a Ctrl+X release hotkey.");

    input.Down(VK_LCONTROL);
    input.Down('X');
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected a release hotkey to wait for the release.");
    input.Up(VK_LCONTROL);
    input.Up('X');
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected Ctrl+X to fire on the release of X, even with Ctrl up first.");

    input.Down(VK_LCONTROL);
    input.Down('X');
    input.Down('W');
    input.Up('X');
    input.Up('W');
    input.Up(VK_LCONTROL);
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected another key press to cancel the pending release hotkey.");

    g_showGui.store(true, std::memory_order_release);
    input.Down(VK_LCONTROL);
    input.Down('X');
    input.Up('X');
    input.Up(VK_LCONTROL);
    g_showGui.store(false, std::memory_order_release);
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected typing in the settings not to fire release hotkeys.");

    input.Clear();
    {
        ScopedCursorVisibilityOverride cursorFree(true);
        input.Down('Y');
    }
    {
        ScopedCursorVisibilityOverride cursorGrabbed(false);
        input.Up('Y');
    }
    Expect(GetPublishedCurrentModeId() == "Wide", "Expected the game state at the release to decide.");
    Expect(input.Take(WM_KEYDOWN, 'Y') == 1 && input.Take(WM_KEYUP, 'Y') == 1,
           "Expected the game to get the release of a key whose press it got.");
}

void RunHotkeyRuntimeReleaseUsesStateAtReleaseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_release_uses_state_at_release", {});
    HotkeyConfig grabbed = MakeTestModeHotkey({ 'Y' }, "Wide");
    grabbed.triggerOnRelease = true;
    grabbed.conditions.gameState = { "any,cursor_grabbed" };
    HotkeyConfig free = MakeTestModeHotkey({ 'Y' }, "Thin");
    free.triggerOnRelease = true;
    free.conditions.gameState = { "any,cursor_free" };
    PublishTestHotkeys({ grabbed, free });
    InputPlayer input(window.hwnd());

    const auto press = [&](bool freeAtPress, bool freeAtRelease) {
        {
            ScopedCursorVisibilityOverride cursor(freeAtPress);
            input.Down('Y');
        }
        ScopedCursorVisibilityOverride cursor(freeAtRelease);
        input.Up('Y');
        return GetPublishedCurrentModeId();
    };
    Expect(press(false, true) == "Thin", "Expected the hotkey for a free cursor when the cursor is free at the release.");
    Expect(press(true, false) == "Wide", "Expected the hotkey for a grabbed cursor when the cursor is grabbed at the release.");
    Expect(press(true, true) == "Thin", "Expected the hotkey for a free cursor.");
    Expect(press(false, false) == "Wide", "Expected the hotkey for a grabbed cursor.");
}

void RunHotkeyRuntimeReleaseCanceledByAnyKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    for (const bool cancelOnAnyKey : { true, false }) {
        DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
        PrepareRebindRuntimeCase("hotkey_runtime_release_canceled_by_any_key", { MakeEnabledRebind('Q', 'R') });
        HotkeyConfig release = MakeTestModeHotkey({ 'X' }, "Thin");
        release.triggerOnRelease = true;
        release.cancelReleaseOnAnyKey = cancelOnAnyKey;
        PublishTestHotkeys({ release, MakeTestModeHotkey({ VK_LCONTROL, 'Y' }, "Wide") });
        InputPlayer input(window.hwnd());

        // Whether X still fires after another key went down and up while X was held.
        const auto firesAfter = [&](DWORD otherKey) {
            if (GetPublishedCurrentModeId() != "Fullscreen") { (void)SwitchToMode("Fullscreen", "test", true); }
            input.Down('X');
            input.Down(otherKey);
            input.Up(otherKey);
            input.Up('X');
            return GetPublishedCurrentModeId() == "Thin";
        };
        const std::string version = cancelOnAnyKey ? "A new" : "An old";
        Expect(!firesAfter('W'), version + " release hotkey should be canceled by a key Toolscreen does not use.");
        Expect(firesAfter('Y') == !cancelOnAnyKey, version + " release hotkey got the wrong result for the key of another hotkey.");
        Expect(firesAfter('Q') == !cancelOnAnyKey, version + " release hotkey got the wrong result for a rebound key.");
        Expect(firesAfter(VK_ESCAPE) == !cancelOnAnyKey, version + " release hotkey got the wrong result for Escape.");
    }
}

void RunHotkeyRuntimeSensitivityRemovedHotkeyTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    auto removeWithActive = [](int activeIndex, int removedIndex) {
        ClearTempSensitivityOverride();
        g_tempSensitivityOverride.active = true;
        g_tempSensitivityOverride.activeSensHotkeyIndex = activeIndex;
        OnSensitivityHotkeyRemoved(removedIndex);
        const TempSensitivityOverride result = g_tempSensitivityOverride;
        ClearTempSensitivityOverride();
        return result;
    };
    Expect(!removeWithActive(1, 1).active, "Removing the active sensitivity hotkey should end its sensitivity.");
    Expect(!removeWithActive(-1, 1).active, "A sensitivity without a toggle could belong to the removed hotkey, so it should end.");
    const TempSensitivityOverride later = removeWithActive(2, 1);
    Expect(later.active && later.activeSensHotkeyIndex == 1, "An active hotkey after the removed one should move up.");
    const TempSensitivityOverride earlier = removeWithActive(0, 1);
    Expect(earlier.active && earlier.activeSensHotkeyIndex == 0, "An active hotkey before the removed one should stay as it is.");
}

void RunHotkeyRuntimeOldRebindHidesModifierTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind(VK_LCONTROL, VK_F3);
    rebind.sourceCountsForHotkeys = false;
    PrepareRebindRuntimeCase("hotkey_runtime_old_rebind_hides_modifier", { rebind });
    HotkeyConfig press = MakeTestModeHotkey({ VK_LCONTROL, 'X' }, "Thin");
    HotkeyConfig release = MakeTestModeHotkey({ VK_LCONTROL, 'Y' }, "Wide");
    release.triggerOnRelease = true;
    PublishTestHotkeys({ press, release });
    InputPlayer input(window.hwnd());

    const auto modeAfter = [&](DWORD key) {
        input.DownSuppressed(VK_LCONTROL);
        input.Down(key);
        input.Up(key);
        input.UpSuppressed(VK_LCONTROL);
        return GetPublishedCurrentModeId();
    };
    Expect(modeAfter('X') == "Fullscreen", "Expected a rebind of an older version to keep hiding Ctrl from hotkeys.");
    Expect(modeAfter('Y') == "Wide", "Expected release hotkeys to work with such a rebind, as they did.");

    g_config.keyRebinds.rebinds[0].OnOutputKeyEdited();
    PublishConfigSnapshot();
    input.Down('W'); // The first key after a config change forgets hidden keys in this window, which is not in front.
    input.Up('W');
    Expect(modeAfter('X') == "Thin", "Expected Ctrl to count for hotkeys once the rebind was edited.");
}

void RunHotkeyRuntimeGuiHotkeyIgnoresRebindsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind oldCtrlToShift = MakeEnabledRebind(VK_LCONTROL, VK_RSHIFT);
    oldCtrlToShift.sourceCountsForHotkeys = false;
    PrepareRebindRuntimeCase("hotkey_runtime_gui_hotkey_ignores_rebinds", {});
    g_config.guiHotkey = { VK_LCONTROL, 'I' };
    ScopedCursorVisibilityOverride cursorFree(true);
    const bool previousGlInitialized = g_glInitialized.exchange(true, std::memory_order_acq_rel);
    const bool previousShowGui = g_showGui.exchange(false, std::memory_order_acq_rel);

    const auto opensAfter = [&](const std::vector<KeyRebind>& rebinds, const std::function<void(InputPlayer&)>& play) {
        g_config.keyRebinds.enabled = true;
        g_config.keyRebinds.resolveRebindTargetsForHotkeys = true;
        g_config.keyRebinds.rebinds = rebinds;
        PublishTestHotkeys({});
        bool opened = false;
        {
            InputPlayer input(window.hwnd());
            input.Down('W'); // The first key after a config change forgets hidden keys in this window, which is not in front.
            input.Up('W');
            ResetLowLevelExactModifierStateForTest();
            g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
            play(input);
            opened = g_showGui.exchange(false, std::memory_order_acq_rel);
            for (const DWORD key : { DWORD{ 'I' }, DWORD{ 'J' }, DWORD{ 'A' }, DWORD{ VK_RSHIFT }, DWORD{ VK_LCONTROL } }) { input.Up(key); }
            ReleaseActiveLowLevelRebindKeys(window.hwnd());
        }
        ClearLowLevelSuppressedKeysForTest();
        ResetLowLevelExactModifierStateForTest();
        return opened;
    };
    const auto pressHiddenCtrlI = [](InputPlayer& input) {
        input.DownSuppressed(VK_LCONTROL);
        input.Down('I');
    };
    const auto pressCtrlAnd = [](DWORD key) {
        return [key](InputPlayer& input) {
            input.Down(VK_LCONTROL);
            input.Down(key);
        };
    };
    // A presses Left Ctrl through its rebind, and Windows then reports Left Ctrl as held.
    const auto pressAThenI = [](bool ctrlHeldToo) {
        return [ctrlHeldToo](InputPlayer& input) {
            input.Down('A');
            input.Down(VK_LCONTROL);
            SetLowLevelExactModifierDownForTest(VK_LCONTROL, ctrlHeldToo);
            input.Down('I');
        };
    };

    // Before the cases whose rebinds send real modifier presses, which can change the simulated key state later.
    const bool previousImagesVisible = g_imageOverlaysVisible.exchange(true, std::memory_order_acq_rel);
    g_config.imageOverlaysHotkey = { VK_RSHIFT, 'I' };
    Sleep(260); // The toggle's own debounce.
    const bool shiftIOpens = opensAfter({}, [](InputPlayer& input) {
        input.Down(VK_RSHIFT);
        input.Down('I');
    });
    const bool shiftIToggles = !g_imageOverlaysVisible.exchange(true, std::memory_order_acq_rel);
    g_config.imageOverlaysHotkey.clear();

    const bool plain = opensAfter({}, pressCtrlAnd('I'));
    const bool ctrlToShift = opensAfter({ MakeEnabledRebind(VK_LCONTROL, VK_RSHIFT) }, pressHiddenCtrlI);
    const bool ctrlToShiftOld = opensAfter({ oldCtrlToShift }, pressHiddenCtrlI);
    const bool ctrlToF3 = opensAfter({ MakeEnabledRebind(VK_LCONTROL, VK_F3) }, pressHiddenCtrlI);
    const bool iToJ = opensAfter({ MakeEnabledRebind('I', 'J') }, pressCtrlAnd('I'));
    const bool jToI = opensAfter({ MakeEnabledRebind('J', 'I') }, pressCtrlAnd('J'));
    const bool otherKeyAsCtrl = opensAfter({ MakeEnabledRebind('A', VK_LCONTROL) }, pressAThenI(false));
    const bool bothCtrls = opensAfter({ MakeEnabledRebind('A', VK_LCONTROL) }, pressAThenI(true));
    // The hook saw Ctrl+I, but Ctrl is already up when the window gets the I.
    const auto pressLateI = [](DWORD timeOffset) {
        return [timeOffset](InputPlayer& input) {
            MSG message{};
            PostMessageW(NULL, WM_NULL, 0, 0);
            (void)PeekMessageW(&message, NULL, WM_NULL, WM_NULL, PM_REMOVE); // Gives GetMessageTime a time.
            SetGuiHotkeyPhysicalPressTimeForTest(static_cast<DWORD>(GetMessageTime()) + timeOffset);
            input.Down('I');
            SetGuiHotkeyPhysicalPressTimeForTest(0);
        };
    };
    const bool quickTap = opensAfter({ MakeEnabledRebind(VK_LCONTROL, VK_F3) }, pressLateI(0));
    const bool otherPress = opensAfter({ MakeEnabledRebind(VK_LCONTROL, VK_F3) }, pressLateI(5));
    // The Right Shift that Ctrl presses completes another hotkey with as many keys.
    Sleep(260); // The toggle's own debounce would hide that it took the press.
    g_config.imageOverlaysHotkey = { VK_RSHIFT, 'I' };
    const auto pressCtrlAsShiftI = [](InputPlayer& input) {
        input.DownSuppressed(VK_LCONTROL);
        input.Down(VK_RSHIFT);
        input.Down('I');
    };
    const bool beforeOtherHotkey = opensAfter({ MakeEnabledRebind(VK_LCONTROL, VK_RSHIFT) }, pressCtrlAsShiftI);
    const bool imagesUntouched = g_imageOverlaysVisible.exchange(previousImagesVisible, std::memory_order_acq_rel);
    g_config.imageOverlaysHotkey.clear();

    g_showGui.store(previousShowGui, std::memory_order_release);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);

    Expect(plain, "Expected Ctrl+I to open the settings without rebinds.");
    Expect(ctrlToShift && ctrlToShiftOld && ctrlToF3, "Expected Ctrl+I to open the settings whatever Ctrl is rebound to.");
    Expect(iToJ, "Expected Ctrl+I to open the settings while I is rebound to J.");
    Expect(!jToI, "Expected Ctrl+J not to open the settings while J is rebound to I.");
    Expect(!otherKeyAsCtrl, "Expected a key that is rebound to Ctrl not to count as Ctrl for the settings.");
    Expect(bothCtrls, "Expected Ctrl+I to open the settings while another key presses Ctrl too.");
    Expect(quickTap, "Expected a quick Ctrl+I to open the settings although Ctrl is already up.");
    Expect(!otherPress, "Expected an I without Ctrl not to open the settings after an earlier Ctrl+I.");
    Expect(beforeOtherHotkey && imagesUntouched, "Expected the settings to go before a hotkey that only matches through the rebind.");
    Expect(!shiftIOpens, "Expected the other hotkey not to open the settings.");
    Expect(shiftIToggles, "Expected the other hotkey to work as usual otherwise.");
}

void RunKeyRebindRuntimeOldPauseOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('A', VK_PAUSE);
    rebind.legacyPauseScanCode = true;
    PrepareRebindRuntimeCase("key_rebind_runtime_old_pause_output", { rebind });
    ScopedSubclassedInputCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.Apply();

    const auto tap = [&] {
        capture.Clear();
        (void)HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
        (void)HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
    };
    tap();
    ExpectCapturedScanCode(capture, 0, 0xE01D, "Old Pause rebind press");
    ExpectCapturedScanCode(capture, 1, 0xE01D, "Old Pause rebind release");

    g_config.keyRebinds.rebinds[0].OnOutputKeyEdited();
    PublishConfigSnapshot();
    tap();
    ExpectCapturedScanCode(capture, 0, 0x45, "Pause rebind press");
    ExpectCapturedScanCode(capture, 1, 0x45, "Pause rebind release");
}

void RunKeyRebindPauseScanCodeTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    Expect(platform::KeyToScanCode(Key::Pause) == 0x45, "Expected Pause to have the scan code of its key messages.");
    Expect(platform::KeyToScanCode(Key::NumLock) == 0xE045, "Expected Num Lock to have the extended scan code.");
    Expect(platform::ScanCodeToKey(kLegacyPauseScanCode) == Key::Pause, "Expected E1 1D to name Pause.");

    const auto cannotType = [](DWORD toKey, DWORD scanCode) {
        KeyRebind rebind = MakeEnabledRebind('A', toKey);
        rebind.customOutputScanCode = scanCode;
        rebind.useCustomOutput = scanCode != 0;
        return DoesKeyRebindTriggerCannotType(rebind);
    };
    for (const DWORD scanCode : { 0x0u, 0x45u, 0x1Du, kLegacyPauseScanCode }) {
        Expect(!cannotType(VK_PAUSE, scanCode), "Expected a rebind to Pause to keep its text with scan code " + std::to_string(scanCode) + ".");
    }
    Expect(cannotType('B', 0x1D), "Expected a rebind that sends the scan code of Ctrl not to type.");
}

void RunKeyRebindRuntimeScrollOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_scroll_output", { MakeEnabledRebind('A', VK_TOOLSCREEN_SCROLL_UP) });
    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.Apply();

    const auto notchesPerTap = [&] {
        capture.Clear();
        const auto down = HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true));
        const auto up = HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
        Expect(down.consumed && up.consumed, "Expected the rebound key itself to stay hidden from the game.");
        return std::count_if(capture.messages.begin(), capture.messages.end(),
                             [](const CapturedWindowMessage& message) { return message.message == WM_MOUSEWHEEL; });
    };
    Expect(notchesPerTap() == 1, "Expected one press of a key rebound to scroll to scroll one notch.");

    g_config.keyRebinds.rebinds[0].scrollsAgainOnRelease = true;
    PublishConfigSnapshot();
    Expect(notchesPerTap() == 2, "Expected a scroll rebind of an older version to keep scrolling on release as well.");

    g_config.keyRebinds.rebinds[0].OnOutputKeyEdited();
    PublishConfigSnapshot();
    Expect(notchesPerTap() == 1, "Expected one notch per press once the rebind was edited.");
}

// Minecraft 26.4 hides the cursor in menus after keyboard navigation, without grabbing it.
void RunKeyRebindRuntimeCursorHiddenInMenuTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind menuRebind = MakeEnabledRebind('A', 'B');
    menuRebind.cursorState = kKeyRebindCursorStateCursorFree;
    PrepareRebindRuntimeCase("key_rebind_runtime_cursor_hidden_in_menu", { menuRebind });
    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.Apply();
    ScopedCursorVisibilityOverride cursorHidden(false);

    struct RestoreCursorState {
        void* window = g_lastSdlCursorWindow.load();
        bool grabbed = g_nativeCursorGrabbed.load();
        ~RestoreCursorState() {
            g_lastSdlCursorWindow.store(window);
            g_nativeCursorGrabbed.store(grabbed);
        }
    } restore;
    const auto isRebound = [&](bool usesSdl, bool grabbed) {
        g_lastSdlCursorWindow.store(usesSdl ? window.hwnd() : nullptr);
        g_nativeCursorGrabbed.store(grabbed);
        const bool consumed =
            HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, 'A', BuildTestKeyboardMessageLParam('A', true)).consumed;
        (void)HandleKeyRebinding(window.hwnd(), WM_KEYUP, 'A', BuildTestKeyboardMessageLParam('A', false));
        return consumed;
    };
    Expect(isRebound(true, false), "Expected a menu rebind to work while SDL Minecraft hides a cursor it has not grabbed.");
    Expect(!isRebound(true, true), "Expected a menu rebind to stay off while the cursor is grabbed.");
    Expect(!isRebound(false, false), "Expected a hidden cursor to count as grabbed on versions without SDL3.");
}

void RunHotkeyRuntimeGameStateNeedsSourceTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_game_state_needs_source", {});
    HotkeyConfig inWorld = MakeTestModeHotkey({ 'X' }, "Thin");
    inWorld.conditions.gameState = { "inworld,cursor_grabbed" };
    HotkeyConfig cursorOnly = MakeTestModeHotkey({ 'Y' }, "Wide");
    cursorOnly.conditions.gameState = { "any,cursor_grabbed" };
    HotkeyConfig inWorldOld = MakeTestModeHotkey({ 'Z' }, "Thin");
    inWorldOld.conditions = { .gameState = { "inworld,cursor_grabbed" }, .ignoreStatesWithoutSource = false };
    PublishTestHotkeys({ inWorld, cursorOnly, inWorldOld });
    ScopedCursorVisibilityOverride cursorFree(true);
    InputPlayer input(window.hwnd());

    const bool previousAvailable = g_isStateOutputAvailable.exchange(true, std::memory_order_acq_rel);
    input.Down('X');
    input.Up('X');
    const std::string withSource = GetPublishedCurrentModeId();
    g_isStateOutputAvailable.store(false, std::memory_order_release);
    input.Down('Y');
    input.Up('Y');
    const std::string cursorRestricted = GetPublishedCurrentModeId();
    input.Down('Z');
    input.Up('Z');
    const std::string oldWithoutSource = GetPublishedCurrentModeId();
    input.Down('X');
    input.Up('X');
    const std::string withoutSource = GetPublishedCurrentModeId();

    HotkeyConfig loading = MakeTestModeHotkey({ 'L' }, "Wide");
    loading.conditions.gameState = { "generating" };
    PublishTestHotkeys({ loading });
    g_isStateOutputAvailable.store(true, std::memory_order_release);
    input.Down('L');
    input.Up('L');
    const std::string notLoading = GetPublishedCurrentModeId();
    g_isModernLoadingScreen.store(true, std::memory_order_release);
    input.Down('L');
    input.Up('L');
    const std::string modernLoading = GetPublishedCurrentModeId();
    g_isModernLoadingScreen.store(false, std::memory_order_release);
    g_isStateOutputAvailable.store(previousAvailable, std::memory_order_release);

    Expect(oldWithoutSource == cursorRestricted, "Expected a hotkey of an older version not to fire without a game state source.");
    Expect(withSource == "Fullscreen", "Expected the required game state to restrict the hotkey while a source reports it.");
    Expect(cursorRestricted == "Fullscreen", "Expected cursor restrictions to apply without a game state source.");
    Expect(withoutSource == "Thin", "Expected the required game state not to disable the hotkey when no source exists.");
    Expect(notLoading == "Fullscreen" && modernLoading == "Wide",
           "Expected a loading screen hotkey to work on the loading screen of Minecraft 26.1+ only.");
}

void RunHotkeyRuntimeSuppressedModifierMatchesTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_suppressed_modifier_matches",
                             { MakeEnabledRebind(VK_LCONTROL, VK_F3), MakeEnabledRebind(VK_LSHIFT, VK_RCONTROL) });
    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.Apply();

    const std::vector<DWORD> settingsHotkey = { VK_LCONTROL, 'I' };
    const std::vector<DWORD> prefixHotkey = { VK_CAPITAL, 'I' };
    Expect(!CheckHotkeyMatch(settingsHotkey, 'I'), "Expected Ctrl+I to need Ctrl.");
    QueueSuppressedLowLevelKeyForTest(VK_LCONTROL, 0x1D, false);
    QueueSuppressedLowLevelKeyForTest(VK_CAPITAL, 0x3A, false);
    const bool sided = CheckHotkeyMatch(settingsHotkey, 'I');
    const bool generic = CheckHotkeyMatch({ VK_CONTROL, 'I' }, 'I');
    const bool otherSide = CheckHotkeyMatch({ VK_RCONTROL, 'I' }, 'I');
    const bool prefix = CheckHotkeyMatch(prefixHotkey, 'I');
    (void)HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_CONTROL, BuildTestKeyboardMessageLParam(VK_LCONTROL, true));
    const bool afterKeyOutput = CheckHotkeyMatch(settingsHotkey, 'I');
    (void)HandleKeyRebinding(window.hwnd(), WM_KEYUP, VK_CONTROL, BuildTestKeyboardMessageLParam(VK_LCONTROL, false));
    ClearLowLevelSuppressedKeysForTest();

    // Left Shift outputs Right Ctrl, so only the Ctrl that Windows sees may count.
    QueueSuppressedLowLevelKeyForTest(VK_LSHIFT, 0x2A, false);
    (void)HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, VK_SHIFT, BuildTestKeyboardMessageLParam(VK_LSHIFT, true));
    keyboardState.SetKeyDown(VK_RCONTROL, true);
    keyboardState.Apply();
    const bool outputModifier = CheckHotkeyMatch({ VK_RCONTROL, 'I' }, 'I');
    const bool sourceModifier = CheckHotkeyMatch({ VK_LSHIFT, 'I' }, 'I') || CheckHotkeyMatch({ VK_SHIFT, 'I' }, 'I');
    const bool bothModifiers = CheckHotkeyMatch({ VK_RCONTROL, VK_LSHIFT, 'I' }, 'I');
    ClearLowLevelSuppressedKeysForTest();
    (void)HandleKeyRebinding(window.hwnd(), WM_KEYUP, VK_SHIFT, BuildTestKeyboardMessageLParam(VK_LSHIFT, false));

    Expect(afterKeyOutput, "Expected a hidden Ctrl whose rebind presses F3 to keep satisfying Ctrl+I.");
    Expect(outputModifier, "Expected a modifier rebound to another modifier to match by its output.");
    Expect(!sourceModifier && !bothModifiers, "Expected a modifier rebound to another modifier not to count as itself too.");
    Expect(sided && generic, "Expected a held Ctrl that a rebind hides from Windows to satisfy Ctrl+I.");
    Expect(!otherSide, "Expected a hidden left Ctrl not to satisfy a right Ctrl hotkey.");
    Expect(prefix, "Expected a suppressed Caps Lock to satisfy a hotkey that uses it as its first key.");
}

void RunKeyRebindRuntimeEarlyReleaseKeepsSourceHeldTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_early_release_keeps_source_held",
                             { MakeEnabledRebind(VK_LCONTROL, VK_F3), MakeEnabledRebind('A', VK_RCONTROL), MakeEnabledRebind('D', 'B') });
    g_config.guiHotkey = { VK_LCONTROL, 'I' };
    g_config.keyRebinds.toggleHotkey = { VK_F8 };
    PublishConfigSnapshot();
    ScopedRebindMessageCapture capture(window.hwnd());
    ScopedKeyboardStateOverride keyboardState;
    keyboardState.Apply();
    ResetSyntheticRebindKeyEventsForTest();

    const auto down = [&](DWORD vk, WPARAM messageVk, bool repeat = false) {
        const LPARAM lParam = BuildTestKeyboardMessageLParam(vk, true) | (repeat ? 1LL << 30 : 0);
        return HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, messageVk, lParam).consumed;
    };
    const auto up = [&](DWORD vk, WPARAM messageVk) {
        return HandleKeyRebinding(window.hwnd(), WM_KEYUP, messageVk, BuildTestKeyboardMessageLParam(vk, false)).consumed;
    };
    const auto countKeyUps = [&](DWORD vk) {
        return std::count_if(capture.messages.begin(), capture.messages.end(), [&](const CapturedWindowMessage& message) {
            return message.message == WM_KEYUP && message.wParam == vk;
        });
    };
    const auto toggleRebinds = [&] {
        Sleep(260); // The toggle's own debounce.
        (void)HandleKeyRebindsToggle(window.hwnd(), WM_KEYDOWN, VK_F8, BuildTestKeyboardMessageLParam(VK_F8, true));
    };

    // Ctrl is hidden by the low-level hook and presses F3, A presses Right Ctrl. Ctrl+I opens the settings.
    QueueSuppressedLowLevelKeyForTest(VK_LCONTROL, 0x1D, false);
    (void)down(VK_LCONTROL, VK_CONTROL);
    (void)down('A', 'A');
    const bool previousGlInitialized = g_glInitialized.exchange(true, std::memory_order_acq_rel);
    g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
    (void)HandleGuiToggle(window.hwnd(), WM_KEYDOWN, 'I', BuildTestKeyboardMessageLParam('I', true));
    const bool opened = g_showGui.exchange(false, std::memory_order_acq_rel);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);
    const bool stillHidden = IsKeyCurrentlyLowLevelSuppressed(VK_LCONTROL);
    const bool matchesAgain = CheckHotkeyMatch(g_config.guiHotkey, 'I');
    const auto releasedOnOpen = countKeyUps(VK_F3);
    ClearLowLevelSuppressedKeysForTest();
    const bool sourceUpHidden = up(VK_LCONTROL, VK_CONTROL) && up('A', 'A');
    Expect(opened, "Expected Ctrl+I to open the settings.");
    Expect(releasedOnOpen == 1 && countKeyUps(VK_F3) == 1, "Expected F3 to be released once, when the settings opened.");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 2, "Expected Right Ctrl to be pressed and released once.");
    Expect(sourceUpHidden, "Expected the release of a source key whose press the game never saw to stay hidden.");
    Expect(stillHidden && matchesAgain, "Expected a hidden Ctrl to count as held until its own release.");

    // The hook must still know the toggling key is held, or it posts the next repeat as a new press that toggles again.
    QueueSuppressedLowLevelKeyForTest(VK_CAPITAL, 0x3A, false);
    (void)down('D', 'D');
    capture.Clear();
    toggleRebinds();
    const bool capsStillHidden = IsKeyCurrentlyLowLevelSuppressed(VK_CAPITAL);
    ClearLowLevelSuppressedKeysForTest();
    Expect(!g_config.keyRebinds.enabled && capsStillHidden, "Expected turning the rebinds off to leave the held keys known.");
    Expect(countKeyUps('B') == 1, "Expected turning the rebinds off to release B.");
    Expect(!down('D', 'D', true) && !up('D', 'D'), "Expected the game to get the repeats and the release of D while rebinds are off.");

    // Off and on again within one hold of D. The repeat pressed the raw D in the game.
    toggleRebinds();
    (void)down('D', 'D');
    toggleRebinds();
    Expect(!down('D', 'D', true), "Expected D to repeat as itself while rebinds are off.");
    capture.Clear();
    toggleRebinds();
    Expect(g_config.keyRebinds.enabled && countKeyUps('D') == 1, "Expected turning the rebinds on to release the raw D.");
    Expect(up('D', 'D') && countKeyUps('B') == 0, "Expected no second release of B.");
    (void)down('D', 'D');
    Expect(up('D', 'D') && countKeyUps('B') == 1, "Expected the next press of D to work as usual.");
}

void RunKeyRebindRuntimePauseOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const auto withScan = [](KeyRebind rebind, DWORD scan) {
        rebind.useCustomOutput = true;
        rebind.customOutputScanCode = scan;
        return rebind;
    };
    const std::vector<KeyRebind> rebinds = { MakeEnabledRebind('A', VK_PAUSE), withScan(MakeEnabledRebind('S', VK_PAUSE), 0x45),
                                             MakeEnabledRebind('D', VK_NUMLOCK), withScan(MakeEnabledRebind('F', VK_NUMLOCK), 0x45) };
    PrepareRebindRuntimeCase("key_rebind_runtime_pause_output", rebinds);
    {
        ScopedRebindMessageCapture capture(window.hwnd());
        for (const KeyRebind& rebind : rebinds) {
            const DWORD source = rebind.fromKey;
            const bool isPause = rebind.toKey == VK_PAUSE;
            const std::string label = std::string(isPause ? "Pause" : "Num Lock") + " from " + static_cast<char>(source);
            capture.Clear();
            (void)HandleKeyRebinding(window.hwnd(), WM_KEYDOWN, source, BuildTestKeyboardMessageLParam(source, true));
            (void)HandleKeyRebinding(window.hwnd(), WM_KEYUP, source, BuildTestKeyboardMessageLParam(source, false));
            ExpectCapturedMessage(capture, 0, WM_KEYDOWN, rebind.toKey, label);
            ExpectCapturedMessage(capture, 1, WM_KEYUP, rebind.toKey, label);
            // What the keyboard itself sends: only Num Lock has the extended flag.
            ExpectCapturedScanCode(capture, 0, isPause ? 0x45 : 0xE045, label);
            ExpectCapturedScanCode(capture, 1, isPause ? 0x45 : 0xE045, label);
        }
    }

    if (SkipIfNoModernGuiTestGL(window)) { return; }
    PrepareRebindGuiCase("key_rebind_runtime_pause_output_label", rebinds);
    OpenKeyboardLayout(window);
    RenderKeyboardInputsFrame(window);
    Expect(ExpectKeyboardLayoutKeyLabels('A', "Pause output").secondaryText == VkToString(VK_PAUSE),
           "Expected the keyboard layout to label a Pause output as Pause.");
    Expect(ExpectKeyboardLayoutKeyLabels('D', "Num Lock output").secondaryText == VkToString(VK_NUMLOCK),
           "Expected the keyboard layout to label a Num Lock output as Num Lock.");
}

void RunKeyRebindRuntimeHotkeyOnSourceKeepsPairsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_hotkey_on_source_keeps_pairs",
                             { MakeEnabledRebind('X', 'Y'), MakeEnabledRebind('S', 'T') });
    SensitivityHotkeyConfig sensitivity;
    sensitivity.keys = { 'S' };
    g_config.sensitivityHotkeys = { sensitivity };
    PublishTestHotkeys({ MakeTestModeHotkey({ VK_LCONTROL, 'X' }, "Thin") });
    InputPlayer input(window.hwnd());

    input.Down('X');
    Expect(input.GameHolds('Y'), "Expected X to press its rebind output.");
    input.Down(VK_LCONTROL);
    input.Up('X');
    Expect(!input.GameHolds('Y'), "Expected the release of X to release Y although Ctrl+X is a hotkey.");
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected no mode switch from a release.");
    input.Up(VK_LCONTROL);

    input.Down('S');
    input.Up('S');
    Expect(!input.GameHolds('S'), "Expected a source key that its hotkey sent raw to be released raw.");
    Expect(input.Take(WM_KEYUP, 'T') == 0, "Expected no release for an output that was never pressed.");
    ClearTempSensitivityOverride();
}

void RunKeyRebindRuntimeRepeatKeepsPressedRebindTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind grabbed = MakeEnabledRebind('A', 'B');
    grabbed.cursorState = kKeyRebindCursorStateCursorGrabbed;
    KeyRebind free = MakeEnabledRebind('W', 'X');
    free.cursorState = kKeyRebindCursorStateCursorFree;
    KeyRebind freeMouse = MakeEnabledRebind(VK_RBUTTON, 'Z');
    freeMouse.cursorState = kKeyRebindCursorStateCursorFree;
    PrepareRebindRuntimeCase("key_rebind_runtime_repeat_keeps_pressed_rebind", { grabbed, free, freeMouse });
    InputPlayer input(window.hwnd());

    {
        ScopedCursorVisibilityOverride cursorGrabbed(false);
        input.Down('A');
        input.Down('W');
        input.Send(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(10, 10));
    }
    ScopedCursorVisibilityOverride cursorFree(true);
    input.Repeat('A');
    Expect(input.Take(WM_KEYDOWN, 'B') == 2 && input.Take(WM_KEYDOWN, 'A') == 0,
           "Expected repeats of A to keep pressing B after the cursor became free.");
    input.Repeat('W');
    Expect(input.Take(WM_KEYDOWN, 'W') == 2 && input.Take(WM_KEYDOWN, 'X') == 0,
           "Expected repeats of an unrebound W to stay W after a rebind started to match.");
    input.Up('A');
    input.Up('W');
    Expect(input.Take(WM_KEYUP, 'B') == 1, "Expected releasing A to release B.");
    Expect(input.Take(WM_KEYUP, 'W') == 1, "Expected releasing W to release W.");
    input.Send(WM_RBUTTONUP, 0, MAKELPARAM(10, 10));
    Expect(input.Take(WM_RBUTTONUP, 0) == 1, "Expected a mouse button the game saw pressed to be released.");

    input.Down('A');
    input.Repeat('A');
    input.Up('A');
    Expect(input.Take(WM_KEYDOWN, 'A') == 2 && input.Take(WM_KEYUP, 'A') == 1, "Expected the next press to look the rebind up again.");
}

void RunKeyRebindRuntimeToggleKeepsModeSizesTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_toggle_keeps_mode_sizes", {});
    g_config.keyRebinds.toggleHotkey = { VK_F7 };
    PublishTestHotkeys({});
    // As left by a config load before the game window existed.
    for (ModeConfig& mode : g_config.modes) {
        if (mode.id != "Thin") continue;
        mode.useRelativeSize = true;
        mode.relativeWidth = 0.5f;
        mode.relativeHeight = 0.5f;
        mode.width = 7;
        mode.height = 7;
    }
    InputPlayer input(window.hwnd());
    Sleep(260);
    input.Down(VK_F7);
    input.Up(VK_F7);

    const auto snapshot = GetConfigSnapshot();
    const ModeConfig* thin = GetModeFromSnapshot(*snapshot, "Thin");
    Expect(!snapshot->keyRebinds.enabled, "Expected the toggle to publish the disabled rebinds.");
    Expect(thin != nullptr && std::abs(thin->width - GetCachedWindowWidth() / 2) <= 1,
           "Expected the toggle to publish mode sizes for the current window.");
}

void RunKeyRebindRuntimeAltGrControlPassesThroughTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_altgr_control_passes_through", { MakeEnabledRebind(VK_LCONTROL, VK_F3) });
    InputPlayer input(window.hwnd());

    // The message time of a direct call is that of the last message this thread retrieved.
    NoteAltGrControlPressForTest(static_cast<DWORD>(GetMessageTime()));
    input.Down(VK_LCONTROL);
    input.Repeat(VK_LCONTROL);
    input.Up(VK_LCONTROL);
    Expect(input.Take(WM_KEYDOWN, VK_F3) == 0 && input.Take(WM_KEYUP, VK_F3) == 0,
           "Expected the Ctrl that belongs to AltGr not to fire a Left Ctrl rebind.");
    Expect(input.Take(WM_KEYDOWN, VK_CONTROL) == 2 && input.Take(WM_KEYUP, VK_CONTROL) == 1,
           "Expected the game to get the Ctrl that belongs to AltGr.");

    input.Down(VK_LCONTROL);
    input.Up(VK_LCONTROL);
    Expect(input.Take(WM_KEYDOWN, VK_F3) == 1 && input.Take(WM_KEYUP, VK_F3) == 1, "Expected the real Left Ctrl to stay rebound.");

    g_config.keyRebinds.rebinds.clear();
    PublishTestHotkeys({ MakeTestModeHotkey({ VK_LCONTROL }, "Thin") });
    NoteAltGrControlPressForTest(static_cast<DWORD>(GetMessageTime()));
    input.Down(VK_LCONTROL);
    input.Repeat(VK_LCONTROL);
    input.Up(VK_LCONTROL);
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected the repeats of the Ctrl that belongs to AltGr not to trigger a hotkey.");
    input.Down(VK_LCONTROL);
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected the real Left Ctrl to trigger its hotkey.");
    input.Repeat(VK_LCONTROL);
    input.Up(VK_LCONTROL);
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected a repeat of the real Left Ctrl to trigger its hotkey again.");
}

void RunKeyRebindRuntimeMouseMessagesCarryHeldButtonsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_mouse_messages_carry_held_buttons",
                             { MakeEnabledRebind('A', VK_LBUTTON), MakeEnabledRebind(VK_RBUTTON, 'R') });
    ScopedCursorVisibilityOverride cursorFree(true);
    InputPlayer input(window.hwnd());
    const LPARAM position = MAKELPARAM(20, 20);

    input.Down('A');
    input.Send(WM_MBUTTONDOWN, MK_MBUTTON, position);
    input.Send(WM_MBUTTONUP, 0, position);
    Expect(input.Take(WM_MBUTTONDOWN, MK_MBUTTON | MK_LBUTTON) == 1 && input.Take(WM_MBUTTONUP, MK_LBUTTON) == 1,
           "Expected another button's click to report the button a rebind holds.");
    input.Send(WM_RBUTTONDOWN, MK_RBUTTON, position);
    input.Send(WM_MBUTTONDOWN, MK_MBUTTON | MK_RBUTTON, position);
    Expect(input.Take(WM_MBUTTONDOWN, MK_MBUTTON | MK_LBUTTON) == 1,
           "Expected a click not to report a physical button that a rebind replaced.");
    input.Send(WM_RBUTTONUP, MK_MBUTTON, position);
    input.Up('A');
    input.Send(WM_MBUTTONUP, 0, position);
    Expect(input.Take(WM_MBUTTONUP, 0) == 1, "Expected no held button after the rebind released it.");
}

void RunKeyRebindRuntimeShiftReleaseKeepsSharedOutputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_shift_release_keeps_shared_output",
                             { MakeEnabledRebind(VK_LSHIFT, VK_LCONTROL), MakeEnabledRebind(VK_XBUTTON1, VK_LCONTROL) });
    ResetSyntheticRebindKeyEventsForTest();
    InputPlayer input(window.hwnd());

    SetPhysicalModifierDownForTest(VK_LSHIFT, true);
    SetPhysicalModifierDownForTest(VK_RSHIFT, false);
    input.Down(VK_LSHIFT);
    input.Send(WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON1, XBUTTON1), 0);
    SetPhysicalModifierDownForTest(VK_LSHIFT, false);
    input.Up(VK_LSHIFT);
    const size_t eventsWhileButtonHeld = GetSyntheticRebindKeyEventCountForTest();
    input.Send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), 0);
    ResetPhysicalModifierStateForTest();

    Expect(eventsWhileButtonHeld == 1, "Expected releasing Shift to keep the Ctrl that the mouse button still holds.");
    Expect(GetSyntheticRebindKeyEventCountForTest() == 2, "Expected the last source to release Ctrl once.");
    ExpectSyntheticRebindKeyEvent(1, static_cast<UINT>(MapVirtualKeyW(VK_LCONTROL, MAPVK_VK_TO_VSC_EX)), false, "Shared Ctrl release");
}

void RunKeyRebindRuntimeCharNeedsItsKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    KeyRebind rebind = MakeEnabledRebind('1', 'X');
    rebind.useCustomOutput = true;
    rebind.customOutputVK = 'X';
    PrepareRebindRuntimeCase("key_rebind_runtime_char_needs_its_key", { rebind });
    InputPlayer input(window.hwnd());
    const auto type = [&](DWORD vk) {
        input.Down(vk);
        input.Send(WM_CHAR, '1', BuildTestKeyboardMessageLParam(vk, true));
        input.Up(vk);
    };

    type(VK_NUMPAD1);
    Expect(input.Take(WM_CHAR, '1') == 1, "Expected the numpad to type 1 while only the 1 above the letters is rebound.");
    type('1');
    Expect(input.Take(WM_CHAR, '1') == 0 && input.Take(WM_CHAR, 'x') == 1, "Expected the rebound 1 to type X.");
    // Text that no known key press belongs to is still matched by its character.
    ResetExactKeyboardMessageStateForTest();
    input.Send(WM_CHAR, '1', BuildTestKeyboardMessageLParam(VK_NUMPAD1, true));
    Expect(input.Take(WM_CHAR, 'x') == 1, "Expected a character of an unknown key to follow the rebind.");
}

void RunKeyRebindRuntimeToggleSavedWhilePlayingTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_toggle_saved_while_playing", {});
    g_config.keyRebinds.toggleHotkey = { VK_F7 };
    g_configIsDirty.store(true, std::memory_order_release);
    SaveConfigImmediate();
    PublishTestHotkeys({});
    InputPlayer input(window.hwnd());

    Sleep(300); // a toggle within 250 ms of the one before it, from another test for example, is ignored
    SetDeferredConfigSaveDelayForTest(60000);
    input.Down(VK_F7);
    input.Up(VK_F7);
    ProcessDeferredConfigSave();
    const bool waits = g_configIsDirty.load(std::memory_order_acquire);
    SetDeferredConfigSaveDelayForTest(20);
    for (int i = 0; i < 100 && g_configIsDirty.load(std::memory_order_acquire); ++i) {
        Sleep(50);
        ProcessDeferredConfigSave();
    }
    SetDeferredConfigSaveDelayForTest(2000);
    Expect(waits, "Expected the toggled rebinds not to be saved right away.");
    Expect(WaitForConfigSaveIdle(3000) && !g_configIsDirty.load(std::memory_order_acquire), "Expected the save to finish.");
    ReloadConfigFromDisk();
    Expect(!g_config.keyRebinds.enabled, "Expected the toggled state to be saved without opening the settings.");
}

void RunHotkeyRuntimeHoldEndsAfterBackgroundReleaseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_hold_ends_after_background_release", {});
    HotkeyConfig hold = MakeTestModeHotkey({ 'V' }, "Thin");
    hold.triggerOnHold = true;
    PublishTestHotkeys({ hold });
    InputPlayer input(window.hwnd());

    SetPhysicalModifierDownForTest('V', true);
    input.Down('V');
    input.Send(WM_KILLFOCUS, 0, 0);
    const std::string inBackground = GetPublishedCurrentModeId();
    input.Send(WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE, 0, 0);
    const std::string stillHeld = GetPublishedCurrentModeId();
    SetPhysicalModifierDownForTest('V', false);
    input.Send(WM_TOOLSCREEN_APPLY_FOCUS_REGAIN_SIZE, 0, 0);
    const std::string released = GetPublishedCurrentModeId();
    ResetPhysicalModifierStateForTest();

    Expect(inBackground == "Thin", "Expected a held mode to survive losing the focus.");
    Expect(stillHeld == "Thin", "Expected a hold that is still held to go on when the focus comes back.");
    Expect(released == "Fullscreen", "Expected a hold released in another window to end when the focus comes back.");
}

void RunHotkeyRuntimeExclusionDetectsEarlyVulkanKeyTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_exclusion_detects_early_vulkan_key", {});
    HotkeyConfig hotkey = MakeTestModeHotkey({ 'X' }, "Thin");
    hotkey.conditions.exclusions = { VK_CONTROL };
    PublishTestHotkeys({ hotkey });
    InputPlayer input(window.hwnd());

    // GetKeyState does not know about either key yet.
    SetDispatchingVulkanFastPathKeyCopyForTest(true);
    input.Send(WM_KEYDOWN, VK_CONTROL, BuildTestKeyboardMessageLParam(VK_LCONTROL, true));
    input.Send(WM_KEYDOWN, 'X', BuildTestKeyboardMessageLParam('X', true));
    const std::string excluded = GetPublishedCurrentModeId();
    input.Send(WM_KEYUP, 'X', BuildTestKeyboardMessageLParam('X', false));
    input.Send(WM_KEYUP, VK_CONTROL, BuildTestKeyboardMessageLParam(VK_LCONTROL, false));
    input.Send(WM_KEYDOWN, 'X', BuildTestKeyboardMessageLParam('X', true));
    SetDispatchingVulkanFastPathKeyCopyForTest(false);

    Expect(excluded == "Fullscreen", "Expected an excluded key pressed just before to block the hotkey.");
    Expect(GetPublishedCurrentModeId() == "Thin", "Expected the hotkey to fire once the excluded key is up.");
}

void RunHotkeyRuntimeResentVulkanKeyIsOnePressTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    Expect(CountVulkanFastPathCopiesOfResentKeyForTest(window.hwnd(), '1', false) == 1, "A normal key should be copied once.");
    Expect(CountVulkanFastPathCopiesOfResentKeyForTest(window.hwnd(), '1', true) == 1,
           "A key that a remapper swallows and sends again should reach the game as one press.");
    Expect(!IsVulkanFastPathCopyQueuedWithoutFocusForTest(window.hwnd(), '1'), "A key should not be copied once the focus is gone.");
    Expect(CountModifierReleaseRecordsAfterSwallowForTest(window.hwnd(), VK_LCONTROL) == 0,
           "A swallowed Ctrl release should not leave a record for a later release.");
}

void RunHotkeyRuntimeLateVulkanCopyIsDroppedTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_late_vulkan_copy_is_dropped", {});
    PublishTestHotkeys({ MakeTestModeHotkey({ 'X' }, "Thin") });
    InputPlayer input(window.hwnd());
    const LPARAM down = BuildTestKeyboardMessageLParam('X', true);
    const UINT scanCode = (static_cast<UINT>(down) >> 16) & 0xFF;

    // The native press arrives first and turns the mode on. Its late copy must not turn it off again.
    input.Send(WM_KEYDOWN, 'X', down);
    const std::string afterNative = GetPublishedCurrentModeId();
    Sleep(150); // Longer than the debounce, which would hide a second press.
    QueueLateVulkanFastPathCopyForTest('X', scanCode, static_cast<DWORD>(GetMessageTime()));
    input.Send(WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY, 0, 0);
    const std::string afterLateCopy = GetPublishedCurrentModeId();
    // A copy without an earlier native message still works.
    input.Send(WM_KEYUP, 'X', BuildTestKeyboardMessageLParam('X', false));
    Sleep(150);
    QueueLateVulkanFastPathCopyForTest('X', scanCode, static_cast<DWORD>(GetMessageTime()) + 1000);
    input.Send(WM_TOOLSCREEN_VULKAN_FAST_PATH_KEY, 0, 0);

    Expect(afterNative == "Thin", "Expected the native press to switch the mode.");
    Expect(afterLateCopy == "Thin", "Expected the late copy of a handled press to be dropped.");
    Expect(GetPublishedCurrentModeId() == "Fullscreen", "Expected the next copied press to switch the mode back.");
}

void RunHotkeyRuntimeSettingsKeepPressedKeysTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_settings_keep_pressed_keys", {});
    g_config.guiHotkey = { VK_LCONTROL, 'I' };
    g_config.imageOverlaysHotkey = { 'O' };
    g_config.keyRebinds.toggleHotkey = { VK_F7 };
    PublishTestHotkeys({});
    ScopedCursorVisibilityOverride cursorFree(true);
    InputPlayer input(window.hwnd());
    const bool previousGlInitialized = g_glInitialized.exchange(true, std::memory_order_acq_rel);
    const bool previousImagesVisible = g_imageOverlaysVisible.exchange(true, std::memory_order_acq_rel);
    g_wasCursorVisible.store(true);

    // Presses Ctrl+Shift+I and tells whether the settings stay open.
    const auto staysOpen = [&] {
        g_showGui.store(true, std::memory_order_release);
        g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
        for (const DWORD key : { VK_LCONTROL, VK_LSHIFT, static_cast<int>('I') }) { input.Down(key); }
        const bool open = g_showGui.load(std::memory_order_acquire);
        for (const DWORD key : { static_cast<int>('I'), VK_LSHIFT, VK_LCONTROL }) { input.Up(key); }
        return open;
    };
    constexpr DWORD kPastBindingGraceMs = 300;
    MarkHotkeyBindingActive();
    const bool openWhileBindingHotkey = staysOpen();
    ResetTransientBindingUiState();
    Sleep(kPastBindingGraceMs);
    MarkRebindCaptureActive();
    const bool openWhileBindingRebind = staysOpen();
    ResetTransientBindingUiState();
    Sleep(kPastBindingGraceMs);
    MarkRebindBindingActive();
    const bool openWithLayoutWindow = staysOpen();
    ResetTransientBindingUiState();
    Sleep(kPastBindingGraceMs);

    g_showGui.store(true, std::memory_order_release);
    g_imguiWantTextInput.store(true, std::memory_order_release);
    input.Down('O');
    input.Up('O');
    const bool toggledWhileTyping = !g_imageOverlaysVisible.load(std::memory_order_acquire);
    input.Down(VK_F7);
    input.Up(VK_F7);
    const bool functionKeyToggled = !g_config.keyRebinds.enabled;
    g_imguiWantTextInput.store(false, std::memory_order_release);
    input.Down('O');
    input.Up('O');
    const bool toggledOtherwise = !g_imageOverlaysVisible.load(std::memory_order_acquire);

    input.Send(WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    const bool wheelReachedGame = input.Take(WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA)) != 0;
    g_showGui.store(false, std::memory_order_release);
    ImGuiInputQueue_Clear();
    g_imageOverlaysVisible.store(previousImagesVisible, std::memory_order_release);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);

    Expect(openWhileBindingHotkey, "Expected the settings hotkey not to close the settings while a hotkey is being bound.");
    Expect(openWhileBindingRebind, "Expected the settings hotkey not to close the settings while a rebind waits for its key.");
    Expect(!openWithLayoutWindow, "Expected the settings hotkey to work while the keyboard layout is merely open.");
    Expect(!toggledWhileTyping, "Expected a letter typed into a text field not to toggle the image overlays.");
    Expect(functionKeyToggled, "Expected function keys to toggle even while a text field is active.");
    Expect(toggledOtherwise, "Expected the letter to toggle the image overlays while no text field is active.");
    Expect(!wheelReachedGame, "Expected horizontal scrolling in the settings not to reach the game.");
}

void RunHotkeyRuntimeOverlayFocusReleasesHeldInputTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_overlay_focus_releases_held_input",
                             { MakeEnabledRebind('G', 'F'), MakeEnabledRebind(VK_XBUTTON1, 'H'), MakeEnabledRebind('B', VK_MBUTTON) });
    HotkeyConfig hold = MakeTestModeHotkey({ 'V' }, "Thin");
    hold.triggerOnHold = true;
    PublishTestHotkeys({ hold });
    InputPlayer input(window.hwnd());

    const HWND overlayWindow = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 10, 10, HWND_MESSAGE, nullptr, nullptr, nullptr);
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        auto& entry = g_windowOverlayCache["Held"];
        entry = std::make_shared<WindowOverlayCacheEntry>();
        entry->targetWindow.store(reinterpret_cast<platform::ForeignWindowId>(overlayWindow));
    }
    const bool previousVisible = g_windowOverlaysVisible.exchange(true, std::memory_order_acq_rel);

    for (const DWORD key : { 'G', 'W', 'V' }) { input.Down(key); }
    input.Send(WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON1, XBUTTON1), 0);
    input.Send(WM_LBUTTONDOWN, MK_LBUTTON, 0);
    FocusWindowOverlay("Held");
    input.Send(WM_CHAR, 'w', BuildTestKeyboardMessageLParam('W', true));
    for (const DWORD key : { 'G', 'W', 'V' }) { input.Up(key); }
    input.Send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), 0);
    input.Send(WM_LBUTTONUP, 0, 0);
    // A click that never reached the game must not send it a release.
    input.Send(WM_RBUTTONUP, 0, 0);
    const std::string mode = GetPublishedCurrentModeId();
    const bool stillFocused = IsWindowOverlayFocused();

    UnfocusWindowOverlay();
    input.Down('B');
    input.Send(WM_RBUTTONDOWN, MK_RBUTTON, 0);
    FocusWindowOverlay("Held");
    input.Send(WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON2 | MK_RBUTTON, XBUTTON2), 0);
    input.Send(WM_RBUTTONUP, MK_XBUTTON2, 0);
    const size_t releasesWithGameButtons = input.Take(WM_RBUTTONUP, MK_MBUTTON);
    UnfocusWindowOverlay();
    input.Send(WM_LBUTTONDOWN, MK_LBUTTON | MK_XBUTTON2, 0);
    const size_t pressesWithGameButtons = input.Take(WM_LBUTTONDOWN, MK_LBUTTON | MK_MBUTTON);
    input.Send(WM_LBUTTONUP, MK_XBUTTON2, 0);
    input.Send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), 0);
    const size_t overlayButtonReleases = input.Take(WM_XBUTTONUP, MAKEWPARAM(MK_MBUTTON, XBUTTON2));
    input.Up('B');
    FocusWindowOverlay("Held");

    g_showGui.store(true, std::memory_order_release);
    g_imguiWantCaptureMouse.store(true, std::memory_order_release);
    const bool overlayTookSettingsMouse = HandleWindowOverlayMouse(window.hwnd(), WM_MOUSEMOVE, 0, 0).consumed;
    input.Send(WM_LBUTTONDOWN, MK_LBUTTON, 0);
    const bool focusedAfterSettingsClick = IsWindowOverlayFocused();
    input.Send(WM_LBUTTONUP, 0, 0);
    g_imguiWantCaptureMouse.store(false, std::memory_order_release);
    g_showGui.store(false, std::memory_order_release);
    ImGuiInputQueue_Clear();

    UnfocusWindowOverlay();
    g_windowOverlaysVisible.store(previousVisible, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_windowOverlayCacheMutex);
        g_windowOverlayCache.erase("Held");
    }
    DestroyWindow(overlayWindow);

    Expect(stillFocused, "Expected the overlay to keep the focus while the held keys are released.");
    Expect(!input.GameHolds('F') && !input.GameHolds('H') && !input.GameHolds('W'),
           "Expected every key held before the overlay took the focus to be released in the game.");
    Expect(input.Take(WM_KEYUP, 'G') == 0 && input.Take(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1)) == 0,
           "Expected the game not to get the release of a rebound source.");
    Expect(input.Take(WM_LBUTTONUP, 0) == 1, "Expected the held left button to be released in the game once.");
    Expect(input.Take(WM_RBUTTONUP, 0) == 0, "Expected no release for a button the game never saw pressed.");
    Expect(releasesWithGameButtons == 1,
           "Expected the forwarded release to report the button a rebind holds and not the one the overlay took.");
    Expect(pressesWithGameButtons == 1, "Expected a later click not to report the button the overlay took.");
    Expect(overlayButtonReleases == 0, "Expected the game not to get the release of a press the overlay took.");
    Expect(input.Take(WM_CHAR, 'w') == 0, "Expected text typed into the overlay not to reach the game.");
    Expect(mode == "Fullscreen", "Expected releasing the hold hotkey to end its mode while an overlay has the focus.");
    Expect(!overlayTookSettingsMouse, "Expected the mouse to belong to the settings while it is over them.");
    Expect(!focusedAfterSettingsClick, "Expected a click in the settings to take the focus from the overlay.");
}

// The kinds of messages that the shared input code tells apart only by their event.
void RunKeyRebindRuntimeWindowProcedureMessageKindsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_window_procedure_message_kinds",
                             { MakeEnabledRebind(VK_LBUTTON, VK_RBUTTON), MakeEnabledRebind(VK_TOOLSCREEN_SCROLL_UP, 'B'),
                               MakeEnabledRebind(VK_XBUTTON1, 'G') });
    InputPlayer input(window.hwnd());
    const LPARAM point = MAKELPARAM(20, 30);

    input.Send(WM_LBUTTONDBLCLK, MK_LBUTTON, point);
    Expect(input.Take(WM_LBUTTONDBLCLK, MK_LBUTTON) == 1, "Expected a double click to be no press for rebinds.");
    input.Send(WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), point);
    Expect(input.Take(WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA)) == 1, "Expected a rebound wheel to leave sideways scrolling alone.");
    input.Send(WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), point);
    Expect(input.Take(WM_KEYDOWN, 'B') == 1 && input.Take(WM_KEYUP, 'B') == 1, "Expected one wheel notch to press and release its key.");
    input.Send(WM_MOUSEWHEEL, 0, point);
    Expect(input.Take(WM_MOUSEWHEEL, 0) == 1, "Expected a wheel message without a direction to reach the game.");
    // Injected keyboard input can carry the code of a mouse button.
    input.Down(VK_XBUTTON1);
    input.Up(VK_XBUTTON1);
    Expect(input.Take(WM_KEYDOWN, 'G') == 1 && input.Take(WM_KEYUP, 'G') == 1, "Expected a key-up with a mouse button code to be a release.");

    g_showGui.store(true, std::memory_order_release);
    ScopeExit closeSettings([] {
        g_showGui.store(false, std::memory_order_release);
        ImGuiInputQueue_Clear();
    });
    Expect(SubclassedWndProc(window.hwnd(), WM_INPUT, 0, 0) == 1 && input.Take(WM_INPUT, 0) == 0, "Expected the settings to keep raw input.");
    input.Send(WM_CHAR, 'x', 1);
    input.Send(WM_MOUSEMOVE, 0, point);
    Expect(input.Take(WM_CHAR, 'x') == 0 && input.Take(WM_MOUSEMOVE, 0) == 0, "Expected the settings to keep text and mouse moves.");
    input.Send(WM_SYSCHAR, 'x', 1);
    input.Send(WM_DEADCHAR, 'x', 1);
    Expect(input.Take(WM_SYSCHAR, 'x') == 1 && input.Take(WM_DEADCHAR, 'x') == 1, "Expected Alt text and dead keys to pass the settings.");
    input.Up('C');
    input.Up(VK_XBUTTON2);
    Expect(input.Take(WM_KEYUP, 'C') == 1 && input.Take(WM_KEYUP, VK_XBUTTON2) == 1, "Expected every key-up to pass the settings.");
}

void RunHotkeyRuntimeSettingsOpenShowsCursorTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_settings_open_shows_cursor", {});
    g_config.guiHotkey = { 'I' };
    PublishTestHotkeys({});
    InputPlayer input(window.hwnd());
    const bool previousGlInitialized = g_glInitialized.exchange(true, std::memory_order_acq_rel);
    const GameVersion previousVersion = g_gameVersion;

    struct Result {
        bool opened, forcesCursor, wasFree, takesSetCursor;
    };
    const auto open = [&](const GameVersion& version, bool cursorVisible) {
        ScopedCursorVisibilityOverride cursor(cursorVisible);
        g_gameVersion = version;
        g_forceVisibleCursorWhileGuiOpen.store(cursorVisible, std::memory_order_release);
        g_wasCursorVisible.store(!cursorVisible, std::memory_order_release);
        g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
        input.Down('I');
        input.Up('I');
        const Result result{ g_showGui.load(std::memory_order_acquire), g_forceVisibleCursorWhileGuiOpen.load(std::memory_order_acquire),
                             g_wasCursorVisible.load(std::memory_order_acquire),
                             HandleSetCursor(window.hwnd(), WM_SETCURSOR, 0, MAKELPARAM(HTCAPTION, WM_MOUSEMOVE), "title").consumed };
        g_showGui.store(false, std::memory_order_release);
        ImGuiInputQueue_Clear();
        return result;
    };
    const Result grabbed = open(GameVersion(1, 16, 1), false);
    const Result free = open(GameVersion(1, 16, 1), true);
    const Result oldGame = open(GameVersion(1, 12, 2), false);

    g_forceVisibleCursorWhileGuiOpen.store(false, std::memory_order_release);
    g_wasCursorVisible.store(true, std::memory_order_release);
    g_gameVersion = previousVersion;
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);

    Expect(grabbed.opened && free.opened && oldGame.opened, "Expected the hotkey to open the settings.");
    Expect(grabbed.forcesCursor && grabbed.takesSetCursor, "Expected the settings to show the cursor that the game had hidden.");
    Expect(!free.forcesCursor && !free.takesSetCursor, "Expected the settings to leave a visible cursor alone.");
    Expect(!oldGame.forcesCursor, "Expected no forced cursor before 1.13.");
    Expect(!grabbed.wasFree && free.wasFree, "Expected the settings to remember whether the game had shown the cursor.");
}

void RunVulkanGuiHotkeyPressCountsOnceTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_vulkan_gui_press_counts_once", {});
    g_config.guiHotkey = { VK_LCONTROL, 'I' };
    PublishTestHotkeys({ MakeTestModeHotkey({ VK_LCONTROL, VK_LSHIFT, 'I' }, "Thin") });
    ScopedCursorVisibilityOverride cursorFree(true);
    InputPlayer input(window.hwnd());
    const bool previousGlInitialized = g_glInitialized.exchange(true, std::memory_order_acq_rel);

    // The key messages below get the time of the last message this thread retrieved.
    const auto setMessageTimeToNow = [&] {
        MSG message{};
        PostMessageW(window.hwnd(), WM_NULL, 0, 0);
        (void)PeekMessageW(&message, window.hwnd(), WM_NULL, WM_NULL, PM_REMOVE);
    };
    const auto press = [&] {
        g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
        input.Down('I');
        input.Up('I');
    };
    (void)ConsumeGuiHotkeyHandledByWindow();
    input.Down(VK_LCONTROL);
    setMessageTimeToNow();
    g_lastGuiToggleTimeMs.store(0, std::memory_order_relaxed);
    ToggleSettingsGuiFromRenderer(window.hwnd());
    const bool openedByPoll = g_showGui.load(std::memory_order_acquire);
    press();
    const bool openAfterLateMessage = g_showGui.load(std::memory_order_acquire);
    const bool pollIgnoresLateMessage = ConsumeGuiHotkeyHandledByWindow();
    Sleep(50);
    setMessageTimeToNow();
    press();
    const bool openAfterNextPress = g_showGui.load(std::memory_order_acquire);
    const bool pollIgnoresNextPress = ConsumeGuiHotkeyHandledByWindow();
    g_showGui.store(false, std::memory_order_release);
    g_glInitialized.store(previousGlInitialized, std::memory_order_release);

    SetLowLevelExactModifierDownForTest(VK_LCONTROL, true);
    const bool longerWithoutShift = IsLongerHotkeyThanGuiHotkeyHeld(g_config);
    SetLowLevelExactModifierDownForTest(VK_LSHIFT, true);
    const bool longerWithShift = IsLongerHotkeyThanGuiHotkeyHeld(g_config);
    ResetLowLevelExactModifierStateForTest();

    Expect(openedByPoll, "Expected the frame poll to open the settings.");
    Expect(openAfterLateMessage && !pollIgnoresLateMessage, "Expected the late key message of the same press not to close them again.");
    Expect(!openAfterNextPress, "Expected the next press to close the settings.");
    Expect(pollIgnoresNextPress, "Expected the frame poll to learn that the window handled the press.");
    Expect(!longerWithoutShift && longerWithShift, "Expected Ctrl+Shift+I to take the press from Ctrl+I only while Shift is held.");
}

void RunHotkeyRuntimeSettingsClickStaysHiddenTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_settings_click_stays_hidden", {});
    InputPlayer input(window.hwnd());

    input.Send(WM_RBUTTONDOWN, MK_RBUTTON, 0);
    input.Clear();
    g_showGui.store(true, std::memory_order_release);
    input.Send(WM_LBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 0);
    input.Send(WM_RBUTTONUP, MK_LBUTTON, 0);
    const size_t cleanReleases = input.Take(WM_RBUTTONUP, 0);
    const size_t releasesWithLeft = input.Take(WM_RBUTTONUP, MK_LBUTTON);
    g_showGui.store(false, std::memory_order_release);
    input.Send(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 0);
    const size_t cleanPresses = input.Take(WM_RBUTTONDOWN, MK_RBUTTON);
    input.Send(WM_LBUTTONUP, MK_RBUTTON, 0);
    const size_t strayReleases = input.Take(WM_LBUTTONUP, MK_RBUTTON);
    input.Send(WM_RBUTTONUP, 0, 0);

    // The next click belongs to the game again, also after one that began and ended in the settings.
    g_showGui.store(true, std::memory_order_release);
    input.Send(WM_LBUTTONDOWN, MK_LBUTTON, 0);
    input.Send(WM_LBUTTONUP, 0, 0);
    g_showGui.store(false, std::memory_order_release);
    ImGuiInputQueue_Clear();
    input.Clear();
    input.Send(WM_LBUTTONDOWN, MK_LBUTTON, 0);
    input.Send(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 0);
    input.Send(WM_RBUTTONUP, MK_LBUTTON, 0);
    input.Send(WM_LBUTTONUP, 0, 0);
    const bool gameClickUnchanged = input.Take(WM_LBUTTONDOWN, MK_LBUTTON) == 1 &&
                                    input.Take(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON) == 1 &&
                                    input.Take(WM_RBUTTONUP, MK_LBUTTON) == 1 && input.Take(WM_LBUTTONUP, 0) == 1;

    Expect(cleanReleases == 1 && releasesWithLeft == 0,
           "Expected the release of a button held since before the settings not to report the click in them.");
    Expect(cleanPresses == 1, "Expected the game not to learn of the click once the settings are closed.");
    Expect(strayReleases == 0, "Expected the game not to get the release of a click that began in the settings.");
    Expect(gameClickUnchanged, "Expected later clicks to reach the game with every held button.");
}

void RunHotkeyRuntimeSwappedMouseButtonsTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_swapped_mouse_buttons", {});
    HotkeyConfig held = MakeTestModeHotkey({ VK_RBUTTON, 'X' }, "Thin");
    HotkeyConfig excluded = MakeTestModeHotkey({ 'Y' }, "Wide");
    excluded.conditions.exclusions = { VK_RBUTTON };
    FakeMouseButtons mouse;
    InputPlayer input(window.hwnd());

    // Windows calls the right button by that name in its messages, whichever physical button it is.
    for (const bool swapped : { false, true }) {
        mouse.swapped = swapped;
        const int physicalRight = swapped ? VK_LBUTTON : VK_RBUTTON;
        const int physicalLeft = swapped ? VK_RBUTTON : VK_LBUTTON;
        const auto modeAfter = [&](int physicalButton, DWORD key) {
            PublishTestHotkeys({ held, excluded });
            mouse.physicalDown = { physicalButton };
            input.Down(key);
            input.Up(key);
            mouse.physicalDown.clear();
            return GetPublishedCurrentModeId();
        };
        const std::string context = swapped ? " with swapped buttons." : " without swapped buttons.";
        Expect(modeAfter(physicalRight, 'X') == "Thin", "Expected right button + X to work" + context);
        Expect(modeAfter(physicalLeft, 'X') == "Fullscreen", "Expected left button + X to do nothing" + context);
        Expect(modeAfter(physicalRight, 'Y') == "Fullscreen", "Expected the held right button to exclude Y" + context);
        Expect(modeAfter(physicalLeft, 'Y') == "Wide", "Expected the held left button not to exclude Y" + context);

        mouse.physicalDown = { physicalLeft };
        Expect(IsPrimaryMouseButtonDown() && (GetLogicalAsyncKeyState(VK_RBUTTON) & 0x8000) == 0,
               "Expected the primary button to follow the Windows setting" + context);
        mouse.physicalDown = { VK_MBUTTON };
        Expect((GetLogicalAsyncKeyState(VK_MBUTTON) & 0x8000) != 0, "Expected other buttons to keep their name" + context);
        mouse.physicalDown.clear();
    }
}

struct SdlMouseTestState {
    bool relative = true;
    std::vector<std::array<uint8_t, 128>> events; // SDL's queue
    size_t hiddenOwnEvents = 0;
};
static SdlMouseTestState s_sdlMouseTestState;

void RunKeyRebindRuntimeSdlRelativeMouseTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("key_rebind_runtime_sdl_relative_mouse",
                             { MakeEnabledRebind('A', VK_RBUTTON), MakeEnabledRebind('B', VK_TOOLSCREEN_SCROLL_DOWN),
                               MakeEnabledRebind(VK_XBUTTON1, VK_F3), MakeEnabledRebind(VK_RBUTTON, 'R') });
    ScopedCursorVisibilityOverride cursorGrabbed(false);
    InputPlayer input(window.hwnd());

    s_sdlMouseTestState = {};
    SdlMouseApi api;
    api.getKeyboardFocus = []() -> void* { return &s_sdlMouseTestState; };
    api.getWindowId = [](void*) -> uint32_t { return 3; };
    api.getWindowRelativeMouseMode = [](void*) { return s_sdlMouseTestState.relative; };
    api.getMouseState = [](float*, float*) -> uint32_t { return 0; };
    api.pushEvent = [](void* event) {
        if (ShouldHideSdlMouseEventFromGame(event)) ++s_sdlMouseTestState.hiddenOwnEvents;
        s_sdlMouseTestState.events.push_back(*static_cast<const std::array<uint8_t, 128>*>(event));
        return true;
    };
    SetSdlMouseApiForTest(api);
    const bool previousGrabbed = g_nativeCursorGrabbed.exchange(true, std::memory_order_acq_rel);

    const auto takeEvents = [] { return std::exchange(s_sdlMouseTestState.events, {}); };
    const auto isButtonEvent = [](const std::array<uint8_t, 128>& event, uint32_t type, uint8_t button) {
        uint32_t actualType = 0;
        uint32_t windowId = 0;
        std::memcpy(&actualType, event.data(), sizeof(actualType));
        std::memcpy(&windowId, event.data() + 16, sizeof(windowId));
        return actualType == type && windowId == 3 && event[24] == button && event[25] == (type == 0x401 ? 1 : 0);
    };

    input.Down('A');
    input.Repeat('A');
    const auto pressed = takeEvents();
    input.Send(WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(20, 20));
    const bool clickUnchanged = input.Take(WM_MBUTTONDOWN, MK_MBUTTON) == 1;
    // The cursor becomes free mid-hold. SDL never recorded the press, so only an event can release it.
    s_sdlMouseTestState.relative = false;
    input.Up('A');
    const auto released = takeEvents();
    s_sdlMouseTestState.relative = true;
    input.Down('B');
    const auto scrolled = takeEvents();
    input.Up('B');

    std::array<uint8_t, 128> physical{};
    const auto isHidden = [&](uint32_t type, uint8_t button) {
        std::memcpy(physical.data(), &type, sizeof(type));
        physical[24] = button;
        return ShouldHideSdlMouseEventFromGame(physical.data());
    };
    const bool sourceHidden = isHidden(0x401, 4);
    const bool sourceReleaseHidden = isHidden(0x402, 4);
    const bool nextReleasePasses = !isHidden(0x402, 4);
    const bool otherButtonPasses = !isHidden(0x401, 1) && !isHidden(0x402, 1);
    // The release follows its press even if the cursor becomes free or the rebinds go off in between.
    (void)isHidden(0x401, 4);
    g_nativeCursorGrabbed.store(false, std::memory_order_release);
    g_config.keyRebinds.enabled = false;
    PublishConfigSnapshot();
    const bool lateReleaseHidden = isHidden(0x402, 4);
    const bool visiblePressPasses = !isHidden(0x401, 4);
    g_nativeCursorGrabbed.store(true, std::memory_order_release);
    g_config.keyRebinds.enabled = true;
    PublishConfigSnapshot();
    const bool visibleReleasePasses = !isHidden(0x402, 4);
    (void)isHidden(0x401, 4);
    (void)HandleActivate(window.hwnd(), WM_KILLFOCUS, 0, 0);
    const bool releaseAfterFocusLossPasses = !isHidden(0x402, 4);
    g_config.hotkeys = { MakeTestModeHotkey({ VK_LSHIFT, VK_XBUTTON1 }, "Thin") };
    PublishConfigSnapshot();
    const bool hotkeyButtonPasses = !isHidden(0x401, 4);
    g_nativeCursorGrabbed.store(false, std::memory_order_release);
    const bool freeCursorPasses = !isHidden(0x401, 3);

    g_nativeCursorGrabbed.store(previousGrabbed, std::memory_order_release);
    SetSdlMouseApiForTest({});

    Expect(pressed.size() == 1 && isButtonEvent(pressed[0], 0x401, 3), "Expected the rebind to queue one SDL right-button press for the hold.");
    Expect(released.size() == 1 && isButtonEvent(released[0], 0x402, 3), "Expected the rebind to queue the matching release.");
    Expect(clickUnchanged, "Expected mouse messages not to report a button that SDL got as an event.");
    float wheelY = 0.0f;
    if (scrolled.size() == 1) std::memcpy(&wheelY, scrolled[0].data() + 28, sizeof(wheelY));
    Expect(wheelY == -1.0f, "Expected the scroll rebind to queue one SDL wheel step down.");
    Expect(s_sdlMouseTestState.hiddenOwnEvents == 0, "Expected the rebind's own events not to be taken for the physical buttons.");
    Expect(sourceHidden, "Expected a rebound mouse button's own press to stay hidden from the game.");
    Expect(sourceReleaseHidden && lateReleaseHidden, "Expected the release of a hidden press to stay hidden too.");
    Expect(visiblePressPasses && visibleReleasePasses, "Expected the game to get the release of every press it saw.");
    Expect(releaseAfterFocusLossPasses, "Expected losing the focus to forget the hidden presses.");
    Expect(nextReleasePasses && otherButtonPasses && hotkeyButtonPasses && freeCursorPasses,
           "Expected every other SDL mouse event to reach the game.");
}

void RunHotkeyRuntimeSdlBlockedMouseButtonTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hotkey_runtime_sdl_blocked_mouse_button",
                             { MakeEnabledRebind(VK_XBUTTON2, VK_F3), MakeEnabledRebind('A', VK_XBUTTON1) });
    HotkeyConfig blocked = MakeTestModeHotkey({ VK_XBUTTON1 }, "Thin");
    blocked.blockKeyFromGame = true;
    // Its game state never matches here, so the rebind of the same button takes the press.
    HotkeyConfig rebound = MakeTestModeHotkey({ VK_XBUTTON2 }, "Wide");
    rebound.conditions.gameState = { "any,cursor_free" };
    ScopedCursorVisibilityOverride cursorGrabbed(false);
    PublishTestHotkeys({ blocked, rebound });
    InputPlayer input(window.hwnd());

    s_sdlMouseTestState = {};
    SdlMouseApi api;
    api.getKeyboardFocus = []() -> void* { return &s_sdlMouseTestState; };
    api.getWindowId = [](void*) -> uint32_t { return 3; };
    api.getWindowRelativeMouseMode = [](void*) { return s_sdlMouseTestState.relative; };
    api.getMouseState = [](float*, float*) -> uint32_t { return 0; };
    api.pushEvent = [](void* event) {
        s_sdlMouseTestState.events.push_back(*static_cast<const std::array<uint8_t, 128>*>(event));
        return true;
    };
    api.filterEvents = [](bool (*filter)(void*, void*), void* userdata) {
        std::erase_if(s_sdlMouseTestState.events, [&](auto& event) { return !filter(userdata, event.data()); });
    };
    SetSdlMouseApiForTest(api);
    const bool previousGrabbed = g_nativeCursorGrabbed.exchange(true, std::memory_order_acq_rel);
    ScopeExit cleanup([&] {
        (void)HandleActivate(window.hwnd(), WM_KILLFOCUS, 0, 0);
        g_nativeCursorGrabbed.store(previousGrabbed, std::memory_order_release);
        SetSdlMouseApiForTest({});
    });

    // What SDL's raw input thread does with a button of the mouse.
    uint64_t timestamp = 0;
    const auto raw = [&](uint8_t button, bool down) {
        std::array<uint8_t, 128> event{};
        const uint32_t type = down ? 0x401 : 0x402;
        ++timestamp;
        std::memcpy(event.data(), &type, sizeof(type));
        std::memcpy(event.data() + 8, &timestamp, sizeof(timestamp));
        event[24] = button;
        event[25] = down;
        if (!ShouldHideSdlMouseEventFromGame(event.data())) { s_sdlMouseTestState.events.push_back(event); }
    };
    // The window message of the same press or release. It gets the time of the last message this thread retrieved.
    const auto message = [&](uint8_t button, bool down) {
        MSG retrieved{};
        PostMessageW(window.hwnd(), WM_APP, 0, 0);
        (void)PeekMessageW(&retrieved, window.hwnd(), WM_APP, WM_APP, PM_REMOVE);
        input.Send(down ? WM_XBUTTONDOWN : WM_XBUTTONUP, MAKEWPARAM(0, button == 4 ? XBUTTON1 : XBUTTON2), 0);
    };
    // What the game reads, such as "+4 -4 " for a click of button 4.
    const auto game = [&] {
        std::string read;
        for (const auto& event : std::exchange(s_sdlMouseTestState.events, {})) {
            uint32_t type = 0;
            std::memcpy(&type, event.data(), sizeof(type));
            read += (type == 0x401 ? "+" : "-") + std::to_string(event[24]) + " ";
        }
        return read;
    };
    const auto expectGame = [&](const std::string& expected, const std::string& context) {
        const std::string read = game();
        Expect(read == expected, context + " Expected the game to read '" + expected + "', got '" + read + "'.");
    };

    for (const uint8_t button : { uint8_t{ 4 }, uint8_t{ 5 } }) {
        const std::string name = button == 4 ? "Blocked hotkey: " : "Rebound hotkey button: ";
        const std::string press = "+" + std::to_string(button) + " ", release = "-" + std::to_string(button) + " ";

        raw(1, true);
        raw(button, true);
        raw(1, false);
        message(button, true);
        expectGame("+1 -1 ", name + "only this button should leave the queue.");
        raw(button, false);
        message(button, false);
        expectGame("", name + "the release should follow its press.");

        raw(button, true);
        raw(button, false);
        raw(1, true);
        message(button, true);
        message(button, false);
        raw(1, false);
        expectGame("+1 -1 ", name + "a click that ended before its message should be gone completely.");

        raw(button, true);
        expectGame(press, name + "the game can be faster than the message.");
        message(button, true);
        raw(button, false);
        message(button, false);
        expectGame(release, name + "a press the game has needs its release.");

        message(button, true);
        raw(button, true);
        raw(button, false);
        message(button, false);
        expectGame("", name + "the message can be faster than SDL's thread.");

        message(button, true);
        Sleep(80);
        raw(button, true);
        raw(button, false);
        message(button, false);
        expectGame(press + release, name + "a later press is another one.");

        // The focus goes away before SDL's thread delivers the press.
        message(button, true);
        (void)HandleActivate(window.hwnd(), WM_KILLFOCUS, 0, 0);
        raw(button, true);
        raw(button, false);
        expectGame(press + release, name + "losing the focus should forget the press.");
        message(button, false);
    }

    // A rebind's own output of the same button is not the physical one.
    raw(4, true);
    input.Down('A');
    input.Up('A');
    raw(1, true);
    raw(4, false);
    raw(1, false);
    message(4, true);
    message(4, false);
    expectGame("+4 -4 +1 -1 ", "Rebind output: only the physical click should leave the queue.");

    s_sdlMouseTestState.relative = false;
    raw(4, true);
    message(4, true);
    raw(4, false);
    message(4, false);
    expectGame("+4 -4 ", "Free cursor: SDL takes the buttons from the window messages, so its queue should stay as it is.");
    s_sdlMouseTestState.relative = true;

    // Settings of an older version.
    blocked.blockGrabbedMouseButton = rebound.blockGrabbedMouseButton = false;
    PublishTestHotkeys({ blocked, rebound });
    for (const uint8_t button : { uint8_t{ 4 }, uint8_t{ 5 } }) {
        raw(button, true);
        message(button, true);
        raw(button, false);
        message(button, false);
        expectGame("+" + std::to_string(button) + " -" + std::to_string(button) + " ", "Older settings: the game should keep the button.");
    }
}
