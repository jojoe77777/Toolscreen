void RunHookInputOverrideRecordTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    using namespace InputSettingOverride;

    // A private hive, so the test never touches the user's registry.
    const std::filesystem::path hive =
        std::filesystem::temp_directory_path() / (L"toolscreen_override_" + std::to_wstring(GetCurrentProcessId()) + L".dat");
    HKEY root = nullptr;
    Expect(RegLoadAppKeyW(hive.c_str(), &root, KEY_ALL_ACCESS, 0, 0) == ERROR_SUCCESS, "Failed to create a private registry hive.");
    ScopeExit cleanup([&] {
        RegCloseKey(root);
        for (const wchar_t* suffix : { L"", L".LOG1", L".LOG2" }) {
            std::error_code ignored;
            std::filesystem::remove(hive.wstring() + suffix, ignored);
        }
    });

    constexpr wchar_t kName[] = L"Speed";
    int setting = 10; // stands in for the Windows setting
    const auto read = [&](int& value) { value = setting; return true; };
    const auto restore = [&](int value) { setting = value; return true; };
    const auto same = std::equal_to<int>();
    int original = 0;

    Expect(ReadOriginal<int>(root, kName, read, same, original) && original == 10, "Without a record the current value is the original.");
    Expect(WriteRecord(root, kName, 10, 3), "The record should be written.");
    setting = 3;
    Expect(ReadOriginal<int>(root, kName, read, same, original) && original == 10,
           "Another instance's override must not be taken for the user's value.");
    Expect(!RestoreAbandoned<int>(root, kName, read, same, restore) && setting == 3, "A running owner restores its own override.");
    Expect(!TakenOver<int>(root, kName), "An instance has not taken over from itself.");
    setting = 7;
    Expect(ReadOriginal<int>(root, kName, read, same, original) && original == 7, "A value changed since the override is the user's.");

    {
        // Two threads doing their first apply together, as the render and logic threads do at startup.
        int lost = 0;
        for (int i = 0; i < 300; ++i) {
            DeleteRecord(root, kName);
            std::atomic<int> shared{ 10 };
            std::atomic<bool> applied{ false };
            std::atomic<int> saved{ 10 };
            std::atomic<int> waiting{ 2 };
            const auto apply = [&] {
                --waiting;
                while (waiting.load() > 0) YieldProcessor();
                const Lock lock;
                const Lock nested;
                if (!applied.load()) {
                    int value = 0;
                    if (ReadOriginal<int>(root, kName, [&](int& v) { v = shared.load(); return true; }, same, value)) saved = value;
                }
                WriteRecord(root, kName, saved.load(), 5);
                shared = 5;
                applied = true;
            };
            std::thread first(apply);
            std::thread second(apply);
            first.join();
            second.join();
            if (saved.load() != 10) ++lost;
        }
        Expect(lost == 0, "Two threads applying at once must keep the user's value.");
    }

    {
        // Stands in for a suspended instance that never releases the lock.
        std::atomic<bool> held{ false };
        std::atomic<bool> release{ false };
        std::thread holder([&] {
            const Lock lock;
            held = true;
            while (!release.load()) Sleep(1);
        });
        while (!held.load()) Sleep(1);
        const ULONGLONG start = GetTickCount64();
        for (int i = 0; i < 6; ++i) {
            const Lock lock;
            const Lock nested;
        }
        const ULONGLONG waited = GetTickCount64() - start;
        release = true;
        holder.join();
        Expect(waited < 1000, "A stuck instance must not stall this one for every setting, waited " + std::to_string(waited) + " ms.");
    }

    STARTUPINFOW startup{ sizeof(startup) };
    PROCESS_INFORMATION other{};
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    Expect(CreateProcessW(self, nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &other),
           "Failed to start a second process.");
    ScopeExit closeOther([&] {
        TerminateProcess(other.hProcess, 0);
        CloseHandle(other.hThread);
        CloseHandle(other.hProcess);
    });

    Record<int> record{ OwnerFromProcess(other.hProcess), 10, 4 };
    setting = 4;
    Expect(WriteRecordData(root, kName, &record, sizeof(record)), "The second process's record should be written.");
    Expect(TakenOver<int>(root, kName), "A running process that replaced the setting has taken over.");
    Expect(!RestoreAbandoned<int>(root, kName, read, same, restore) && setting == 4, "A running process's override must stay.");

    TerminateProcess(other.hProcess, 0);
    WaitForSingleObject(other.hProcess, INFINITE);
    // The process ID stays valid here because this test still holds a handle to it.
    Expect(!TakenOver<int>(root, kName), "A process that was killed no longer owns the setting.");
    Expect(RestoreAbandoned<int>(root, kName, read, same, restore) && setting == 10, "A killed process's override should be undone.");
    Expect(!ReadRecord<int>(root, kName), "The record should be gone after the restore.");

    record.owner = OwnerFromProcess(GetCurrentProcess());
    ++record.owner.creationTime;
    Expect(WriteRecordData(root, kName, &record, sizeof(record)), "The stale record should be written.");
    Expect(!IsRunning(record.owner), "A reused process ID must not count as the owner.");
    setting = 7;
    Expect(!RestoreAbandoned<int>(root, kName, read, same, restore) && setting == 7,
           "A value the user changed after the kill must be kept.");
    Expect(!ReadRecord<int>(root, kName), "A record that no longer applies should be removed.");
}

void PrepareStretchedModeForHookTest(int modeWidth, int modeHeight, int stretchWidth, int stretchHeight) {
    Config config;
    ModeConfig mode;
    mode.id = "Stretched";
    mode.width = mode.manualWidth = modeWidth;
    mode.height = mode.manualHeight = modeHeight;
    mode.stretch.enabled = true;
    mode.stretch.x = 0;
    mode.stretch.y = 0;
    mode.stretch.width = stretchWidth;
    mode.stretch.height = stretchHeight;
    config.modes.push_back(mode);
    config.defaultMode = mode.id;
    g_config = config;
    PublishConfigSnapshot();
    PublishCurrentModeForTests(mode.id);
    // An earlier test in the same process may have left a mode switch animating.
    g_viewportTransitionSnapshots[g_viewportTransitionSnapshotIndex.load(std::memory_order_acquire)].active = false;
}

void RunHookGameTextureMatchesRenderSizeTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    DummyWindow window(kWindowWidth, kWindowHeight);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    PrepareStretchedModeForHookTest(320, 200, 640, 400);

    // The hook ignores callers inside a module, as the game's calls come from JIT code. Call it from generated code too.
    //   sub rsp,40 / mov rax,imm64 / call rax / add rsp,40 / ret
    unsigned char code[] = { 0x48, 0x83, 0xEC, 0x28, 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x28, 0xC3 };
    const auto target = reinterpret_cast<uintptr_t>(&hkglBindTexture);
    std::memcpy(code + 6, &target, sizeof(target));
    void* stub = VirtualAlloc(nullptr, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Expect(stub != nullptr, "Failed to allocate the calling stub.");
    std::memcpy(stub, code, sizeof(code));
    const auto bindFromGame = reinterpret_cast<void(APIENTRY*)(GLenum, GLuint)>(stub);

    GLuint textures[2] = {};
    glGenTextures(2, textures);
    const DWORD previousSwapThread = g_lastSwapBuffersThreadId.exchange(GetCurrentThreadId());
    const GLuint previousTracked = g_lastTrackedGameTextureBindId.exchange(UINT_MAX);
    ScopeExit cleanup([&] {
        g_lastSwapBuffersThreadId.store(previousSwapThread);
        g_lastTrackedGameTextureBindId.store(previousTracked);
        glDeleteTextures(2, textures);
        VirtualFree(stub, 0, MEM_RELEASE);
    });

    const auto bind = [&](GLuint texture, int width, int height) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        bindFromGame(GL_TEXTURE_2D, texture);
    };
    bind(textures[0], 320, 200);
    Expect(g_lastTrackedGameTextureBindId.load() == textures[0], "A texture with the mode's render size should be tracked.");
    bind(textures[1], 640, 400);
    Expect(g_lastTrackedGameTextureBindId.load() == textures[0], "A texture with the on-screen size should not be tracked.");
}

std::array<GLint, 8> g_capturedBlit{};
GLenum g_capturedBlitFilter = 0;

void APIENTRY CaptureBlit(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield,
                          GLenum filter) {
    g_capturedBlitFilter = filter;
    g_capturedBlit = { srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1 };
}

void RunHookPresentBlitWithoutDirectStateAccessTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    DummyWindow window(kWindowWidth, kWindowHeight);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }

    RECT client{};
    GetClientRect(window.hwnd(), &client);
    UpdateCachedWindowMetricsFromSize(client.right, client.bottom);
    PrepareStretchedModeForHookTest(320, 200, 640, 400);

    GLuint texture = 0;
    GLuint framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 320, 200, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);

    const GameVersion previousVersion = g_gameVersion;
    const auto previousBlit = oglBlitFramebuffer;
    oglBlitFramebuffer = &CaptureBlit;
    // The game's size is only reported while the settings window is closed.
    const bool previousShowGui = g_showGui.exchange(false);
    ScopeExit cleanup([&] {
        g_gameVersion = previousVersion;
        oglBlitFramebuffer = previousBlit;
        g_showGui.store(previousShowGui);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &texture);
    });

    const auto present = [&](const GameVersion& version) {
        g_gameVersion = version;
        g_capturedBlit = {};
        hkglBlitFramebuffer(0, 0, 320, 200, 0, 0, 320, 200, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        return g_capturedBlit;
    };
    const std::array<GLint, 8> unchanged = { 0, 0, 320, 200, 0, 0, 320, 200 };
    const std::array<GLint, 8> placed = { 0, 0, 320, 200, 0, client.bottom - 400, 640, client.bottom };
    // Newer Sodium blits the frame on versions that would draw it.
    for (const GameVersion& version : { GameVersion(1, 20, 1), GameVersion(1, 21, 1) }) {
        InvalidateLatestGameViewportSize();
        Expect(present(version) == placed, "A frame presented by a mod's blit should be placed where the mode is shown.");
        int width = 0, height = 0;
        Expect(GetLatestGameViewportSize(width, height) && width == 320 && height == 200, "The blit should report the game's size.");
        hkglBlitFramebuffer(0, 0, 320, 200, 0, 0, 320, 200, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        Expect(g_capturedBlit == placed && g_capturedBlitFilter == GL_NEAREST, "A stretched mode should stay sharp.");
        g_capturedBlit = {};
        hkglBlitFramebuffer(0, 0, 320, 200, 0, 0, 320, 200, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        Expect(g_capturedBlit == unchanged, "A depth copy is not the game's frame.");
        hkglBlitFramebuffer(0, 0, 320, 200, 10, 0, 330, 200, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        Expect(g_capturedBlit == std::array<GLint, 8>{ 0, 0, 320, 200, 10, 0, 330, 200 }, "A copy to elsewhere is not the game's frame.");
    }
    for (const GameVersion& version : { GameVersion(1, 21, 4), GameVersion(1, 21, 5), GameVersion(1, 21, 11), GameVersion(26, 1, 0) }) {
        Expect(present(version) == placed, "The presented frame should be placed where the mode is shown.");
    }

    // 26.2 and newer read only the part that fits in the window. The whole texture has to be shown, with and without the
    // functions of OpenGL 4.5 to ask for its size.
    glBindTexture(GL_TEXTURE_2D, 0);
    for (const bool directStateAccess : { true, false }) {
        const auto previousQuery = __glewGetNamedFramebufferAttachmentParameteriv;
        if (!directStateAccess) { __glewGetNamedFramebufferAttachmentParameteriv = nullptr; }
        ScopeExit restoreQuery([&] { __glewGetNamedFramebufferAttachmentParameteriv = previousQuery; });
        if (directStateAccess && !previousQuery) { continue; }
        g_gameVersion = GameVersion(26, 2, 0);
        g_capturedBlit = {};
        hkglBlitFramebuffer(0, 0, 320, 120, 0, 0, 320, 120, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        Expect(g_capturedBlit == placed, std::string("The whole frame should be shown ") + (directStateAccess ? "with" : "without") +
                                             " direct state access.");
        GLint boundTexture = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
        Expect(boundTexture == 0 && glGetError() == GL_NO_ERROR, "Asking for the size must not change the game's OpenGL state.");
    }

    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    Expect(present(GameVersion(1, 21, 5)) == unchanged, "A blit from the window itself is not the game's frame.");
}

void RunHookBlankCursorTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const auto isBlank = [](int size, BYTE maskByte, uint32_t color) {
        BITMAPINFO format{};
        format.bmiHeader.biSize = sizeof(format.bmiHeader);
        format.bmiHeader.biWidth = size;
        format.bmiHeader.biHeight = -size;
        format.bmiHeader.biPlanes = 1;
        format.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP colorBitmap = CreateDIBSection(nullptr, &format, DIB_RGB_COLORS, &bits, nullptr, 0);
        Expect(colorBitmap != nullptr, "Failed to create the cursor's color bitmap.");
        std::fill_n(static_cast<uint32_t*>(bits), size * size, color);
        const std::vector<BYTE> maskBits(static_cast<size_t>(size) * size / 8, maskByte);
        HBITMAP maskBitmap = CreateBitmap(size, size, 1, 1, maskBits.data());
        ICONINFO info{ FALSE, 0, 0, maskBitmap, colorBitmap };
        HCURSOR cursor = static_cast<HCURSOR>(CreateIconIndirect(&info));
        DeleteObject(maskBitmap);
        DeleteObject(colorBitmap);
        Expect(cursor != nullptr, "Failed to create the test cursor.");
        const bool blank = IsBlankCursor(cursor);
        DestroyCursor(cursor);
        return blank;
    };

    // The sizes Windows uses at 100%, 150% and 200% display scaling.
    for (const int size : { 32, 48, 64 }) {
        Expect(isBlank(size, 0xFF, 0), "A transparent cursor should be blank at " + std::to_string(size) + " pixels.");
        Expect(!isBlank(size, 0xFF, 0xFF000000), "A black cursor drawn through its alpha channel is not blank.");
        Expect(!isBlank(size, 0x00, 0), "A cursor with an opaque mask is not blank.");
    }

    const std::vector<BYTE> andMask(32 * 32 / 8, 0xFF);
    std::vector<BYTE> xorMask(32 * 32 / 8, 0);
    HCURSOR monochrome = CreateCursor(nullptr, 0, 0, 32, 32, andMask.data(), xorMask.data());
    Expect(IsBlankCursor(monochrome), "A transparent black and white cursor should be blank.");
    DestroyCursor(monochrome);
    xorMask[40] = 0xFF;
    HCURSOR inverting = CreateCursor(nullptr, 0, 0, 32, 32, andMask.data(), xorMask.data());
    Expect(!IsBlankCursor(inverting), "A cursor that inverts the screen is not blank.");
    DestroyCursor(inverting);
    Expect(!IsBlankCursor(LoadCursorW(nullptr, IDC_ARROW)), "The arrow is not blank.");
}

void RunHookLayerChildProcessStaysInertTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    Expect(!ShouldStayInertInProcess(L"", 100, L"other.exe", false), "Without the layer variable the DLL was injected on purpose.");
    Expect(!ShouldStayInertInProcess(L"100", 100, L"game.exe", false), "The process that turned on the layer should keep Toolscreen.");
    Expect(ShouldStayInertInProcess(L"100", 200, L"obs64.exe", false), "A program started from the game should not run Toolscreen.");
    Expect(!ShouldStayInertInProcess(L"100", 200, L"javaw.exe", false), "A game started from the game should run Toolscreen.");
    Expect(!ShouldStayInertInProcess(L"100", 200, L"Java.exe", false), "A game started from the game should run Toolscreen.");
    Expect(!ShouldStayInertInProcess(L"100", 200, L"launcher.exe", true), "A program with a Java VM should run Toolscreen.");

    const std::wstring options = L"-Dx=1 \"-agentpath:C:\\x\\Toolscreen.dll\"";
    Expect(!IsHelperOfRestartedGame(L"java -version", L"-Dx=1"), "The variable of the player does not turn off Toolscreen.");
    Expect(!IsHelperOfRestartedGame(L"java -agentpath:C:\\x\\Toolscreen.dll Main", options), "Java got Toolscreen as an argument.");
    Expect(!IsHelperOfRestartedGame(L"java -cp a RelaunchMainWrapper --accessToken x", options), "Cleanroom's second game should run Toolscreen.");
    Expect(!IsHelperOfRestartedGame(L"java @C:\\Temp\\lwjgl3ify-relaunch-1.arg", options), "lwjgl3ify's second game should run Toolscreen.");
    Expect(IsHelperOfRestartedGame(L"java -cp a me.eigenraven.lwjgl3ify.relauncherstub.RelauncherStubMain 7 true java C:\\Temp\\lwjgl3ify-relaunch-1.arg",
                                   options), "lwjgl3ify's helper should not run Toolscreen.");
    Expect(IsHelperOfRestartedGame(L"java -XshowSettings:properties -version", options), "A look at a Java should not run Toolscreen.");
}

void RunHookGameWindowTrackingTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    HMODULE glfw = LoadLibraryW((std::filesystem::path(self).parent_path() / L"toolscreen_fake_glfw.dll").c_str());
    Expect(glfw != nullptr, "Failed to load the stand-in GLFW.");

    const HWND previousSubclassed = g_subclassedHwnd.exchange(nullptr);
    const HWND previousGameWindow = g_minecraftHwnd.exchange(nullptr);
    oglfwCreateWindow = reinterpret_cast<decltype(oglfwCreateWindow)>(GetProcAddress(glfw, "glfwCreateWindow"));
    glfwGetWin32WindowProc = reinterpret_cast<decltype(glfwGetWin32WindowProc)>(GetProcAddress(glfw, "glfwGetWin32Window"));
    oglfwDestroyWindow = [](void* window) { DestroyWindow(static_cast<HWND>(window)); };
    std::vector<void*> windows;
    const auto create = [&] {
        void* window = hkglfwCreateWindow(100, 100, "", nullptr, nullptr);
        Expect(window != nullptr, "The stand-in GLFW should create a window.");
        windows.push_back(window);
        return static_cast<HWND>(window);
    };
    const auto destroy = [&](HWND window) {
        std::erase(windows, static_cast<void*>(window));
        hkglfwDestroyWindow(window);
    };
    ScopeExit cleanup([&] {
        while (!windows.empty()) destroy(static_cast<HWND>(windows.back()));
        oglfwCreateWindow = nullptr;
        glfwGetWin32WindowProc = nullptr;
        oglfwDestroyWindow = nullptr;
        g_subclassedHwnd.store(previousSubclassed);
        g_minecraftHwnd.store(previousGameWindow);
        FreeLibrary(glfw);
    });

    const HWND loadingWindow = create();
    const HWND gameWindow = create();
    Expect(g_minecraftHwnd.load() == gameWindow, "Before anything is rendered, the newest window is the game's.");
    destroy(loadingWindow);
    Expect(g_minecraftHwnd.load() == gameWindow, "Closing a loading window should not change the game window.");

    g_subclassedHwnd.store(gameWindow); // as after the first rendered frame
    const HWND workerWindow = create();
    Expect(g_minecraftHwnd.load() == gameWindow, "A mod's extra window must not replace the rendered game window.");
    destroy(workerWindow);
    Expect(g_minecraftHwnd.load() == gameWindow, "Closing a mod's extra window should not change the game window.");

    const HWND replacement = create();
    destroy(gameWindow);
    Expect(g_minecraftHwnd.load() == replacement, "A replacement window should be tracked once the old one is gone.");
    destroy(replacement);
    const HWND recreated = create();
    Expect(g_minecraftHwnd.load() == recreated, "A window recreated after the old one was closed should be tracked.");
}

static RECT s_viewportTestResult{};

// Minecraft's hidden helper window can be the tracked one until the first frame, so its size must not reach the game.
void RunHookViewportBeforeFirstFrameTest(TestRunMode runMode = TestRunMode::Automated) {
#ifdef _M_X64
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("hook_viewport_before_first_frame"));
    RECT client{};
    GetClientRect(window.hwnd(), &client);
    UpdateCachedWindowMetricsFromSize(client.right, client.bottom);

    // The hook only handles calls from generated code such as Java's, so call it from there.
    // sub rsp,28h / mov rax,hkglViewport / call rax / add rsp,28h / ret
    unsigned char code[] = { 0x48, 0x83, 0xEC, 0x28, 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xD0, 0x48, 0x83, 0xC4, 0x28, 0xC3 };
    void* const hook = reinterpret_cast<void*>(&hkglViewport);
    std::memcpy(code + 6, &hook, sizeof(hook));
    void* const memory = VirtualAlloc(nullptr, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Expect(memory != nullptr, "Failed to allocate the calling code.");
    std::memcpy(memory, code, sizeof(code));
    const auto previousViewport = oglViewport;
    ScopeExit cleanup([&] {
        SetRenderBackendForTests(RenderBackend::Unknown);
        oglViewport = previousViewport;
        VirtualFree(memory, 0, MEM_RELEASE);
    });
    oglViewport = [](GLint x, GLint y, GLsizei width, GLsizei height) { s_viewportTestResult = { x, y, width, height }; };

    ModeConfig mode;
    mode.id = "Fullscreen";
    mode.width = mode.manualWidth = client.right * 2;
    mode.height = mode.manualHeight = client.bottom * 2;
    mode.stretch.enabled = true;
    g_config = Config();
    g_config.defaultMode = mode.id;
    g_config.modes.push_back(mode);
    PublishConfigSnapshot();
    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = mode.id;
        const int nextIndex = 1 - g_currentModeIdIndex.load(std::memory_order_relaxed);
        g_modeIdBuffers[nextIndex] = mode.id;
        g_currentModeIdIndex.store(nextIndex, std::memory_order_release);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    const auto resultingWidth = [&](RenderBackend backend) {
        SetRenderBackendForTests(backend);
        reinterpret_cast<decltype(&hkglViewport)>(memory)(0, 0, mode.width, mode.height);
        return static_cast<int>(s_viewportTestResult.right);
    };
    Expect(resultingWidth(RenderBackend::Unknown) == mode.width, "Before the first frame the game's viewport must stay as it is.");
    Expect(resultingWidth(RenderBackend::OpenGL) == client.right, "After the first frame the viewport should follow the mode.");
#else
    (void)runMode; // the calling code above is x64 only
#endif
}

static int s_presentTestCalls = 0;
static int s_presentTestThrows = 0;
static std::string s_presentTestModeId;
static GLint s_presentTestProgram = 0;

// Runs frames through the wglSwapBuffers hook. Each of them has to present exactly once, drawn or not.
void RunHookOpenGlFramePresentsOnceTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    if (!window.hasModernGL()) { std::cout << "SKIP (no GL 3.3+)" << std::endl; return; }
    ResetGlobalTestState(PrepareCaseDirectory("hook_opengl_frame_presents_once"));
    g_showGui.store(false);
    const HWND hwnd = window.hwnd();
    const HDC hdc = GetDC(hwnd);
    const LONG_PTR originalProc = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    const HWND previousSubclassed = g_subclassedHwnd.exchange(nullptr);
    const WNDPROC previousOriginal = g_originalWndProc;
    g_originalWndProc = nullptr;
    g_logicThreadRunning.store(true); // Keeps the frame from starting it.
    int libraryWindow = 0;
    ScopeExit cleanup([&] {
        ClearTrackedGlfwWindow(&libraryWindow, hwnd);
        CleanupGPUResources();
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, originalProc);
        g_originalWndProc = previousOriginal;
        g_subclassedHwnd.store(previousSubclassed);
        owglSwapBuffers = nullptr;
        g_isShuttingDown.store(false);
        g_logicThreadRunning.store(false);
        g_configLoaded.store(false);
        g_configLoadFailed.store(false);
        g_glewLoaded.store(false);
        platform::CloseFrameTimer();
        SetRenderBackendForTests(RenderBackend::Unknown);
        ReleaseDC(hwnd, hdc);
    });
    owglSwapBuffers = [](HDC) -> BOOL {
        ++s_presentTestCalls;
        s_presentTestModeId = g_lastFrameModeIdBuffers[g_lastFrameModeIdIndex.load()];
        glGetIntegerv(GL_CURRENT_PROGRAM, &s_presentTestProgram);
        if (s_presentTestThrows-- > 0) { throw std::runtime_error("present"); }
        Sleep(20);
        return TRUE;
    };
    const auto swap = [&](const char* state, int expected = 1) {
        s_presentTestCalls = 0;
        const BOOL result = hkwglSwapBuffers(hdc);
        Expect(result == TRUE && s_presentTestCalls == expected,
               std::string("Expected another number of presents ") + state + ": " + std::to_string(s_presentTestCalls));
    };

    swap("for a window that is not the game's");
    Expect(!g_glewLoaded.load() && GetRenderBackend() == RenderBackend::Unknown, "Another window must not start the OpenGL renderer.");

    TrackGlfwWindow(&libraryWindow, hwnd, false, GetCurrentThreadId());
    swap("before the config is loaded");
    Expect(g_glewLoaded.load() && GetRenderBackend() == RenderBackend::OpenGL && g_welcomeToastVisible.load(),
           "The game's first frame should start the OpenGL renderer.");
    Expect(g_subclassedHwnd.load() == nullptr, "Without a config the frame should leave the window alone.");

    RECT client{};
    GetClientRect(hwnd, &client);
    ModeConfig mode;
    mode.id = "Fullscreen";
    mode.width = mode.manualWidth = client.right;
    mode.height = mode.manualHeight = client.bottom;
    ModeConfig thin = mode;
    thin.id = "Thin";
    thin.width = thin.manualWidth = 300;
    g_config = Config();
    g_config.defaultMode = mode.id;
    g_config.modes = { mode, thin };
    g_config.fpsLimit = 10;
    PublishConfigSnapshot();
    const auto publishMode = [](const std::string& id) {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = id;
        PublishCurrentModeIdBuffer(id);
    };
    publishMode(mode.id);
    g_configLoaded.store(true);
    Expect(platform::CreateFrameTimer(), "Expected the timer of the FPS limit.");

    swap("for a drawn frame");
    Expect(s_presentTestModeId == mode.id, "The mode of the frame should be stored before the present.");
    Expect(g_glInitialized.load() && g_minecraftHwnd.load() == hwnd && g_subclassedHwnd.load() == hwnd,
           "The first drawn frame should set up the renderer and the window.");

    const GLuint program = CreateShaderProgram("#version 330 core\nvoid main() { gl_Position = vec4(0.0); }",
                                               "#version 330 core\nout vec4 color;\nvoid main() { color = vec4(1.0); }");
    glUseProgram(program);
    publishMode(thin.id);
    swap("after a mode switch");
    glUseProgram(0);
    glDeleteProgram(program);
    Expect(s_presentTestModeId == thin.id && !g_isTransitioningMode.load(), "The frame after a mode switch should complete the switch.");
    Expect(program != 0 && s_presentTestProgram == static_cast<GLint>(program), "The game's OpenGL state should be back before the present.");

    // The best of several, since other programs can slow down single frames.
    double frameMs = 1000.0;
    double presentMs = 1000.0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 6; ++i) {
        swap("with an FPS limit");
        if (i == 0) { continue; } // It comes late after the frames above, so it does not wait.
        frameMs = (std::min)(frameMs, g_lastFrameTimeMs.load());
        presentMs = (std::min)(presentMs, g_originalFrameTimeMs.load());
    }
    const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
    Expect(elapsed.count() > 450.0, "Expected the FPS limit to hold back the frames: " + std::to_string(elapsed.count()) + " ms.");
    Expect(presentMs > 15.0 && presentMs < 60.0, "Expected the time of the present alone: " + std::to_string(presentMs) + " ms.");
    Expect(frameMs < 20.0, "The time of a frame must not contain the wait for the FPS limit: " + std::to_string(frameMs) + " ms.");

    s_presentTestThrows = 1;
    swap("after an exception in the present", 2);
    s_presentTestThrows = 0;

    g_isShuttingDown.store(true);
    swap("during the exit");
    g_isShuttingDown.store(false);

    g_configLoaded.store(false);
    g_configLoadFailed.store(true);
    g_minecraftHwnd.store(nullptr);
    Expect(window.PrepareRenderSurface(), "GUI integration test window closed unexpectedly.");
    swap("for the error screen");
    Expect(g_minecraftHwnd.load() == hwnd, "The error screen needs the game window for its buttons.");
}

static WNDPROC s_chainedTestNextProc = nullptr;
static int s_chainedTestCalls = 0;

void RunHookChainedWindowProcedureTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    ResetGlobalTestState(PrepareCaseDirectory("hook_chained_window_procedure"));
    const HWND hwnd = window.hwnd();
    const LONG_PTR originalProc = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    const HWND previousSubclassed = g_subclassedHwnd.exchange(nullptr);
    const WNDPROC previousOriginal = g_originalWndProc;
    g_originalWndProc = nullptr;
    ScopeExit cleanup([&] {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, originalProc);
        g_originalWndProc = previousOriginal;
        g_subclassedHwnd.store(previousSubclassed);
    });
    const auto currentProc = [&] { return reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC)); };
    const auto install = [&](WNDPROC proc) {
        return reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(proc)));
    };

    Expect(SubclassGameWindow(hwnd) && currentProc() == &SubclassedWndProc, "Expected the window to be subclassed.");
    const WNDPROC forwarding = [](HWND target, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
        ++s_chainedTestCalls;
        return CallWindowProcW(s_chainedTestNextProc, target, message, wParam, lParam);
    };
    s_chainedTestNextProc = install(forwarding);
    Expect(SubclassGameWindow(hwnd) && SubclassGameWindow(hwnd) && currentProc() == forwarding,
           "Expected a procedure that still calls Toolscreen's to stay in front.");
    s_chainedTestCalls = 0;
    SendMessageW(hwnd, WM_NULL, 0, 0);
    Expect(s_chainedTestCalls == 1, "Expected each message to pass through the chain once.");

    (void)install([](HWND target, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
        return DefWindowProcW(target, message, wParam, lParam);
    });
    Expect(SubclassGameWindow(hwnd) && currentProc() == &SubclassedWndProc,
           "Expected Toolscreen to install itself again after its procedure was replaced.");
}

void RunHookConfinedCursorAreaTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    const auto positionChanged = [&](UINT flags) {
        WINDOWPOS position{};
        position.flags = flags;
        return IsConfinedCursorAreaChange(window.hwnd(), WM_WINDOWPOSCHANGED, reinterpret_cast<LPARAM>(&position));
    };
    Expect(positionChanged(SWP_NOMOVE) && positionChanged(SWP_NOSIZE), "Expected a resize or move to update the confined area.");
    Expect(positionChanged(SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED), "Expected removed borders to update the confined area.");
    Expect(!positionChanged(SWP_NOMOVE | SWP_NOSIZE), "Expected a mere activation not to update the confined area.");

    Expect(!IsConfinedCursorAreaChange(window.hwnd(), WM_ENTERSIZEMOVE, 0) && !positionChanged(SWP_NOSIZE),
           "Expected the confined area to wait while the window is dragged.");
    Expect(IsConfinedCursorAreaChange(window.hwnd(), WM_EXITSIZEMOVE, 0), "Expected the end of the drag to update the confined area.");
    Expect(positionChanged(SWP_NOSIZE), "Expected moves after the drag to update the confined area.");
}

static std::vector<std::array<int32_t, 2>> s_sdlTestPixelSizes;

void RunHookSdlDisplayChangeResendsModeSizeTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hook_sdl_display_change_resends_mode_size", {});
    PublishTestHotkeys({}, "Thin");
    ScopedSubclassedInputCapture capture(window.hwnd());
    s_sdlTestPixelSizes.clear();
    SetSdlGameWindowForTest(window.hwnd(), [](void* event) {
        constexpr uint32_t kPixelSizeChanged = 0x207;
        uint32_t type = 0;
        std::array<int32_t, 2> size{};
        std::memcpy(&type, event, sizeof(type));
        std::memcpy(size.data(), static_cast<const uint8_t*>(event) + 20, sizeof(size));
        if (type == kPixelSizeChanged && IsPushingSdlGameWindowResize()) { s_sdlTestPixelSizes.push_back(size); }
        return true;
    });
    ScopeExit cleanup([] { SetSdlGameWindowForTest(nullptr, nullptr); });

    RECT client{};
    GetClientRect(window.hwnd(), &client);
    const auto resize = [&] { SendMessageW(window.hwnd(), WM_SIZE, SIZE_RESTORED, MAKELPARAM(client.right, client.bottom)); };
    const auto takeSizes = [] { return std::exchange(s_sdlTestPixelSizes, {}); };
    const std::vector<std::array<int32_t, 2>> modeSizeOnce = { { 400, 300 } };

    resize();
    Expect(takeSizes() == modeSizeOnce, "Expected a resize to send the game the mode size.");
    Expect(!IsPushingSdlGameWindowResize(), "Expected later events not to count as part of the resize.");
    resize();
    Expect(takeSizes().empty(), "Expected the same size not to be sent again.");

    SendMessageW(window.hwnd(), WM_DISPLAYCHANGE, 32, MAKELPARAM(1920, 1080));
    Expect(takeSizes().empty(), "Expected the size to wait until SDL has queued its own display event.");
    MSG message{};
    while (PeekMessageW(&message, window.hwnd(), WM_TOOLSCREEN_SDL_DISPLAY_CHANGED, WM_TOOLSCREEN_SDL_DISPLAY_CHANGED, PM_REMOVE)) {
        DispatchMessageW(&message);
    }
    Expect(takeSizes() == modeSizeOnce, "Expected a display change to send the mode size again.");

    SendMessageW(window.hwnd(), WM_SIZE, SIZE_MINIMIZED, 0);
    resize();
    Expect(takeSizes() == modeSizeOnce, "Expected restoring a minimized window to send the mode size again.");
}

// Minecraft centers the mouse in the mode's size. A point outside the window makes SDL3 drop the mouse at the next click.
// SDL counts in points on macOS, so it runs with two pixels per point too.
void RunHookSdlGrabbedMouseStaysInWindowTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hook_sdl_grabbed_mouse_stays_in_window", {});
    PublishTestHotkeys({}, "Thin");
    const HWND hwnd = window.hwnd();
    ScopeExit cleanup([previousWindow = g_lastSdlCursorWindow.load(), previousGrabbed = g_nativeCursorGrabbed.load(),
                       previousHwnd = g_minecraftHwnd.load()] {
        SetSdlGameWindowForTest(nullptr, nullptr);
        g_lastSdlCursorWindow.store(previousWindow);
        g_nativeCursorGrabbed.store(previousGrabbed);
        g_minecraftHwnd.store(previousHwnd);
    });
    g_minecraftHwnd.store(hwnd);
    g_nativeCursorGrabbed.store(false);
    RECT client{};
    GetClientRect(hwnd, &client);
    using Point = std::pair<float, float>;
    float density = 1.0f;
    const auto isWindowCenter = [&] {
        return std::abs(g_sdlMouseForTest.first * density - client.right / 2.0f) <= 1.0f &&
               std::abs(g_sdlMouseForTest.second * density - client.bottom / 2.0f) <= 1.0f;
    };
    const auto warp = [&](const Point& point) { hkSdlWarpMouseInWindow(hwnd, point.first, point.second); };
    const auto check = [&](const Point& gamePoint, const std::string& when) {
        Expect(isWindowCenter(), "Expected SDL's mouse in the center of the window " + when + ", got " +
                                     std::to_string(g_sdlMouseForTest.first) + "," + std::to_string(g_sdlMouseForTest.second) + ".");
        Expect(g_sdlMouseEventForTest == gamePoint, "Expected the game to get its own point " + when + ".");
    };

    for (const bool usesPoints : { false, true }) {
        density = usesPoints ? 2.0f : 1.0f;
        SetSdlGameWindowForTest(hwnd, [](void*) { return true; }, usesPoints ? +[](void*) { return 2.0f; } : nullptr);
        for (const auto& [width, height] : { std::pair{ 384, 16384 }, std::pair{ 400, 300 }, std::pair{ 8000, 200 } }) {
            for (ModeConfig& mode : g_config.modes) {
                if (mode.id == "Thin") { mode.width = width; mode.height = height; }
            }
            PublishConfigSnapshot();
            (void)SwitchToMode("Fullscreen", "test", true); // The size of a mode is read when it starts.
            (void)SwitchToMode("Thin", "test", true);
            const Point center{ width / 2.0f / density, height / 2.0f / density };
            const std::string size = " in a " + std::to_string(width) + "x" + std::to_string(height) + " mode" +
                                     (usesPoints ? " with two pixels per point" : "");
            warp(center);
            check(center, "before the grab" + size);
            (void)hkSdlSetWindowRelativeMouseMode(hwnd, true);
            check(center, "after the grab" + size);
            warp(center);
            (void)hkSdlSetWindowRelativeMouseMode(hwnd, true);
            check(center, "after a resize while grabbed" + size);
            warp(center);
            (void)hkSdlSetWindowRelativeMouseMode(hwnd, false);
            check(center, "after the release" + size);

            POINT origin{};
            ClientToScreen(hwnd, &origin);
            Point global;
            (void)hkSdlGetGlobalMouseState(&global.first, &global.second);
            const Point asked{ global.first - origin.x / density, global.second - origin.y / density };
            Expect(std::abs(asked.first - center.first) <= width / 100 + 2 && std::abs(asked.second - center.second) <= height / 100 + 2,
                   "Expected the game to find the cursor in the center" + size + ", got " + std::to_string(asked.first) + "," +
                       std::to_string(asked.second) + ".");
        }
    }
}

// The part of Minecraft 26.3's Window that goes fullscreen and back. width and height follow the resize events.
struct FakeSdlMinecraftWindow {
    HWND hwnd = nullptr;
    int width = 0, height = 0;
    int windowedWidth = 0, windowedHeight = 0;
    RECT windowedRect{};

    std::array<int, 2> ClientSize() const {
        RECT client{};
        GetClientRect(hwnd, &client);
        return { client.right, client.bottom };
    }
    RECT Monitor() const {
        RECT monitor{};
        Expect(GetMonitorRectForWindow(hwnd, monitor), "Expected the test window to be on a monitor.");
        return monitor;
    }
    void SetStyle(DWORD style) { SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(style)); }

    void RememberWindowedSize() {
        windowedWidth = (std::max)(width, 320);
        windowedHeight = (std::max)(height, 240);
        GetWindowRect(hwnd, &windowedRect);
    }
    void ApplyBorderless() {
        const RECT monitor = Monitor();
        (void)hkSdlSetWindowFullscreenMode(hwnd, nullptr);
        SetStyle(WS_POPUP);
        (void)hkSdlSetWindowSize(hwnd, monitor.right - monitor.left + 1, monitor.bottom - monitor.top);
        SetWindowPos(hwnd, nullptr, monitor.left, monitor.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void ApplyExclusive() {
        const RECT monitor = Monitor();
        const int mode = 0;
        (void)hkSdlSetWindowFullscreenMode(hwnd, &mode);
        SetStyle(WS_POPUP);
        SetWindowPos(hwnd, nullptr, monitor.left, monitor.top, monitor.right - monitor.left, monitor.bottom - monitor.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // SDL restores the border first. Leaving exclusive fullscreen, it also restores the size it knows.
    void ApplyWindowed(bool wasExclusive) {
        SetStyle(WS_OVERLAPPEDWINDOW);
        if (wasExclusive) {
            SetWindowPos(hwnd, nullptr, windowedRect.left, windowedRect.top, windowedRect.right - windowedRect.left,
                         windowedRect.bottom - windowedRect.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        (void)hkSdlSetWindowSize(hwnd, windowedWidth, windowedHeight);
        SetWindowPos(hwnd, nullptr, windowedRect.left, windowedRect.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
};
static FakeSdlMinecraftWindow s_fakeSdlMinecraft;

void RunHookSdlFullscreenExitRestoresSizeTest(TestRunMode runMode = TestRunMode::Automated) {
    DummyWindow window(kWindowWidth, kWindowHeight, runMode == TestRunMode::Visual);
    PrepareRebindRuntimeCase("hook_sdl_fullscreen_exit_restores_size", {});
    PublishTestHotkeys({}, "Fullscreen");
    g_config.restoreWindowedModeOnFullscreenExit = true;
    ModeConfig& fullscreen = g_config.modes.front();
    fullscreen.useRelativeSize = true;
    fullscreen.relativeWidth = 1.0f;
    fullscreen.relativeHeight = 1.0f;
    PublishConfigSnapshot();

    const HWND hwnd = window.hwnd();
    const WNDPROC previousProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    const WNDPROC previousOriginal = g_originalWndProc;
    g_originalWndProc = &DefWindowProcW;
    const HWND previousSubclassed = ::g_subclassedHwnd.exchange(hwnd);
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&SubclassedWndProc));
    s_fakeSdlMinecraft = {};
    s_fakeSdlMinecraft.hwnd = hwnd;
    SetSdlGameWindowForTest(hwnd, [](void* event) {
        constexpr uint32_t kResized = 0x206;
        uint32_t type = 0;
        std::array<int32_t, 2> size{};
        std::memcpy(&type, event, sizeof(type));
        std::memcpy(size.data(), static_cast<const uint8_t*>(event) + 20, sizeof(size));
        if (type == kResized) {
            s_fakeSdlMinecraft.width = size[0];
            s_fakeSdlMinecraft.height = size[1];
        }
        return true;
    });
    ScopeExit cleanup([&] {
        SetSdlGameWindowForTest(nullptr, nullptr);
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(previousProc));
        ::g_subclassedHwnd.store(previousSubclassed);
        g_originalWndProc = previousOriginal;
    });

    FakeSdlMinecraftWindow& game = s_fakeSdlMinecraft;
    using Size = std::array<int, 2>;
    const auto text = [](const Size& size) { return std::to_string(size[0]) + "x" + std::to_string(size[1]); };
    const auto useMode = [&](const std::string& mode) {
        if (GetPublishedCurrentModeId() != mode) { (void)SwitchToMode(mode, "test", true); }
        const Size client = game.ClientSize();
        SendMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(client[0], client[1]));
    };
    const auto expectSize = [&](const Size& expected, const std::string& label) {
        Expect(game.ClientSize() == expected, label + ": expected a " + text(expected) + " client, got " + text(game.ClientSize()) + ".");
    };
    // A size that is neither half the monitor nor a mode size, so nothing else can end up there.
    SetWindowPos(hwnd, nullptr, 60, 50, 917, 641, SWP_NOZORDER | SWP_NOACTIVATE);
    const Size windowed = game.ClientSize();
    const Size thin = { 400, 300 };

    for (const bool exclusive : { false, true }) {
        const std::string kind = exclusive ? "Exclusive" : "Borderless";
        for (const char* mode : { "Thin", "Fullscreen" }) {
            useMode(mode);
            const Size expectedGame = std::string_view(mode) == "Thin" ? thin : windowed;
            Expect(Size{ game.width, game.height } == expectedGame, "Expected the game to run at the size of its mode.");
            game.RememberWindowedSize();
            exclusive ? game.ApplyExclusive() : game.ApplyBorderless();
            Expect(game.ClientSize() != windowed, "Expected the test window to go fullscreen.");
            // The size at the time of the switch counts, whatever mode is active when the game leaves.
            useMode("Wide");
            // The logic thread may refresh the cached size between SDL's steps.
            (void)GetCachedWindowWidth();
            game.ApplyWindowed(exclusive);
            expectSize(windowed, kind + " fullscreen entered from " + mode);
            RECT outer{};
            GetWindowRect(hwnd, &outer);
            Expect(outer.left == 60 && outer.top == 50, kind + " fullscreen entered from " + mode + " should keep the window's position.");
        }
    }

    g_config.modes.front().relativeWidth = 0.5f;
    g_config.modes.front().relativeHeight = 0.5f;
    PublishConfigSnapshot();
    useMode("Fullscreen");
    for (int cycle = 0; cycle < 2; ++cycle) {
        Expect(game.width == static_cast<int>(std::lround(windowed[0] * 0.5f)), "Expected the game to run at half the window's size.");
        game.RememberWindowedSize();
        game.ApplyBorderless();
        game.ApplyWindowed(false);
        expectSize(windowed, "Half internal resolution, cycle " + std::to_string(cycle));
    }

    useMode("Thin");
    game.RememberWindowedSize();
    game.ApplyBorderless();
    SetWindowPos(hwnd, nullptr, 0, 0, 700, 500, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    game.ApplyExclusive();
    game.ApplyWindowed(true);
    expectSize(windowed, "Borderless changed to exclusive fullscreen");

    useMode("Thin");
    game.RememberWindowedSize();
    game.ApplyExclusive();
    game.windowedWidth = 640;
    game.windowedHeight = 480;
    game.ApplyWindowed(true);
    expectSize({ 640, 480 }, "A size the game chose itself");

    SetWindowPos(hwnd, nullptr, 60, 50, 917, 641, SWP_NOZORDER | SWP_NOACTIVATE);
    g_config.restoreWindowedModeOnFullscreenExit = false;
    PublishConfigSnapshot();
    useMode("Thin");
    game.RememberWindowedSize();
    game.ApplyBorderless();
    game.ApplyWindowed(false);
    expectSize(thin, "With the setting off");
}

static int WINAPI ReplacementForFailureTest() { return 2; }

void RunHookFailureKeepsOthersTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    // A function that returns 1 and can be hooked, and one that is too short: a single ret before other code.
    auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    Expect(code != nullptr, "Expected memory for the test functions.");
    std::memset(code, 0xCC, 4096);
    const unsigned char good[] = { 0xB8, 1, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0xC3 };
    const unsigned char tooShort[] = { 0xC3, 0x93, 0x48, 0x89, 0xC8, 0xC3, 0x48, 0x31, 0xC0, 0xC3 };
    std::memcpy(code, good, sizeof(good));
    std::memcpy(code + 256, tooShort, sizeof(tooShort));
    std::memcpy(code + 512, good, sizeof(good));

    const MH_STATUS initialized = MH_Initialize();
    void* original = nullptr;
    for (size_t offset : { 0, 256, 512 }) {
        Expect(MH_CreateHook(code + offset, reinterpret_cast<void*>(&ReplacementForFailureTest), &original) == MH_OK,
               "Expected to create the test hook.");
    }
    KeepHooksIndependent();
    const bool enabled = EnableCreatedHooks();
    const size_t failed = g_failedHookCount;
    const auto call = [&](size_t offset) { return reinterpret_cast<int(WINAPI*)()>(code + offset)(); };
    const int first = call(0), last = call(512);
    const bool shortUntouched = std::memcmp(code + 256, tooShort, sizeof(tooShort)) == 0;
    const bool enabledAgain = EnableCreatedHooks();
    const size_t failedAgain = g_failedHookCount;
    // The function can be hooked now, as when another program was changing it before.
    std::memcpy(code + 256, good, sizeof(good));
    const bool enabledLate = EnableCreatedHooks() && g_failedHookCount == 0 && call(256) == 2 && call(0) == 2;

    MH_SetBulkOperationMode(FALSE, nullptr);
    for (size_t offset : { 0, 256, 512 }) { MH_RemoveHook(code + offset); }
    if (initialized == MH_OK) { MH_Uninitialize(); }
    VirtualFree(code, 0, MEM_RELEASE);
    Expect(enabled && first == 2 && last == 2, "Expected the other hooks to work when one cannot be installed.");
    Expect(failed == 1 && shortUntouched, "Expected the function that cannot be hooked to stay unchanged and be counted.");
    Expect(enabledAgain && failedAgain == 1, "Expected another attempt to be safe.");
    Expect(enabledLate, "Expected a later attempt to install the missing hook.");
}

void RunHookSecondCopyTest(TestRunMode runMode = TestRunMode::Automated) {
    (void)runMode;
    const std::filesystem::path root = PrepareCaseDirectory("hook_second_copy");
    HMODULE self = GetModuleHandleW(nullptr);
    HANDLE first = NULL;
    Expect(FindActiveCopy(self, first).empty() && first != NULL, "Expected the first copy to start.");
    HANDLE second = NULL;
    Expect(!FindActiveCopy(self, second).empty() && second == NULL, "Expected the second copy to find the first one.");
    CloseHandle(first);
    Expect(FindActiveCopy(self, first).empty() && first != NULL, "Expected a copy to start after the first one was unloaded.");
    CloseHandle(first);

    // Any Toolscreen.dll without the new export counts as an older version.
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::filesystem::copy_file(std::filesystem::path(exe).parent_path() / "toolscreen_fake_glfw.dll", root / "Toolscreen.dll");
    HMODULE old = LoadLibraryW((root / "Toolscreen.dll").c_str());
    Expect(old != nullptr, "Expected the stand-in for an older version to load.");
    const std::wstring found = FindActiveCopy(self, first);
    FreeLibrary(old);
    Expect(std::filesystem::path(found).filename() == L"Toolscreen.dll" && first == NULL, "Expected an older version to be found.");
}
