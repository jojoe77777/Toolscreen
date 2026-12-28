#include "platform/windows/lwjgl_thread_guard.h"
#include "platform/windows/glfw_module.h"

#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

// A deliberately small deterministic model for the generation/latch contract
// used by the injected hooks.  It exercises ordering without a GLFW/Vulkan
// driver or an injected process.
struct StartupLifecycleModel {
    unsigned long long generation = 0;
    void* window = nullptr;
    void* hwnd = nullptr;
    bool noApi = false;
    bool replayPending = false;
    unsigned long long replayGeneration = 0;
    void* replayHwnd = nullptr;
    bool glInitialized = false;
    bool backendLatched = false;
    bool recording = false;
    bool teardownDeferred = false;
    bool relativeMouseMode = false;
    bool guiOpen = false;
    int deferredRelativeMouseMode = -1;

    void Create(void* newWindow, void* newHwnd, bool isNoApi) {
        ++generation;
        window = newWindow;
        hwnd = newHwnd;
        noApi = isNoApi;
        replayPending = false;
    }
    void Destroy(void* destroyedWindow) {
        if (window != destroyedWindow) return;
        ++generation;
        window = nullptr;
        hwnd = nullptr;
        noApi = false;
        replayPending = false;
    }
    void PostReplay() {
        replayPending = window && hwnd;
        replayGeneration = generation;
        replayHwnd = hwnd;
    }
    bool Replay(void* destination) {
        if (!replayPending || destination != hwnd || destination != replayHwnd || replayGeneration != generation) return false;
        replayPending = false;
        return true;
    }
    bool TryOpenGlFrame(bool validGlfwWindow, bool glewSucceeds) {
        if (!validGlfwWindow || noApi || !glewSucceeds) return false;
        glInitialized = true;
        backendLatched = true;
        return true;
    }
    bool TryVulkanFrame(bool hasExactSwapchainHwnd, bool rendererInitializes) {
        if (!hasExactSwapchainHwnd || !rendererInitializes) return false;
        backendLatched = true;
        return true;
    }
    void BeginTeardown() {
        if (recording) teardownDeferred = true;
    }
    void EndRecording() { recording = false; }
    bool SetRelativeMouseMode(bool enabled) {
        if (guiOpen) {
            deferredRelativeMouseMode = enabled ? 1 : 0;
            return true;
        }
        relativeMouseMode = enabled;
        return true;
    }
    void CloseGui() {
        guiOpen = false;
        if (deferredRelativeMouseMode != -1) {
            relativeMouseMode = deferredRelativeMouseMode != 0;
            deferredRelativeMouseMode = -1;
        }
    }
};

void Expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void GlfwDestroyRecreateRejectsStaleReplay() {
    StartupLifecycleModel model;
    void* firstWindow = reinterpret_cast<void*>(1);
    void* firstHwnd = reinterpret_cast<void*>(2);
    void* secondWindow = reinterpret_cast<void*>(3);
    void* secondHwnd = reinterpret_cast<void*>(4);
    model.Create(firstWindow, firstHwnd, true);
    model.PostReplay();
    model.Destroy(firstWindow);
    model.Create(secondWindow, secondHwnd, true);
    Expect(!model.Replay(firstHwnd), "stale GLFW replay must be rejected after recreate");
    model.PostReplay();
    Expect(model.Replay(secondHwnd), "current GLFW replay must be accepted");
}

void LateGlfwDiscoveryDoesNotClassifyBootstrapWgl() {
    StartupLifecycleModel model;
    Expect(!model.TryOpenGlFrame(false, true), "WGL without a GLFW window must pass through");
    model.Create(reinterpret_cast<void*>(1), reinterpret_cast<void*>(2), false);
    Expect(model.TryOpenGlFrame(true, true), "late-discovered GLFW GL window may initialize WGL");
}

void SdlDestroyRecreateRejectsStaleWindow() {
    StartupLifecycleModel model;
    void* firstWindow = reinterpret_cast<void*>(1);
    void* firstHwnd = reinterpret_cast<void*>(2);
    void* secondWindow = reinterpret_cast<void*>(3);
    void* secondHwnd = reinterpret_cast<void*>(4);
    model.Create(firstWindow, firstHwnd, false);
    model.Destroy(firstWindow);
    model.Create(secondWindow, secondHwnd, false);
    model.Destroy(firstWindow);
    Expect(model.window == secondWindow && model.hwnd == secondHwnd,
           "stale SDL3 destroy must not clear the replacement window");
}

void LateSdlDiscoveryAcceptsOwnedOpenGlWindow() {
    StartupLifecycleModel model;
    Expect(!model.TryOpenGlFrame(false, true), "WGL without an SDL3 window must pass through");
    model.Create(reinterpret_cast<void*>(1), reinterpret_cast<void*>(2), false);
    Expect(model.TryOpenGlFrame(true, true), "late-discovered SDL3 OpenGL window may initialize WGL");
}

void SdlRelativeMouseModeDefersWhileGuiOpen() {
    StartupLifecycleModel model;
    model.relativeMouseMode = true;
    model.guiOpen = true;
    Expect(model.SetRelativeMouseMode(false), "SDL3 relative-mode hook must preserve SDL success semantics");
    Expect(model.relativeMouseMode, "SDL3 relative-mode change must remain deferred while Toolscreen owns input");
    model.CloseGui();
    Expect(!model.relativeMouseMode, "deferred SDL3 relative-mode change must replay when the GUI closes");
    Expect(model.deferredRelativeMouseMode == -1, "replayed SDL3 relative-mode state must be consumed exactly once");
}

void OpenGlLatchesOnlyAfterInitialization() {
    StartupLifecycleModel model;
    model.Create(reinterpret_cast<void*>(1), reinterpret_cast<void*>(2), false);
    Expect(!model.TryOpenGlFrame(true, false), "failed GLEW init must not latch OpenGL");
    Expect(!model.backendLatched, "failed GLEW init leaves backend unknown");
    Expect(model.TryOpenGlFrame(true, true), "successful GLEW init latches OpenGL");
}

void VulkanRejectsMissingExactWindow() {
    StartupLifecycleModel model;
    Expect(!model.TryVulkanFrame(false, true), "Vulkan without exact tracked swapchain HWND must not latch");
    Expect(!model.backendLatched, "missing Vulkan HWND leaves backend unknown");
}

void VulkanTeardownWaitsForRecording() {
    StartupLifecycleModel model;
    model.recording = true;
    model.BeginTeardown();
    Expect(model.teardownDeferred, "teardown must wait while recording");
    model.EndRecording();
    Expect(!model.recording, "recording completion releases teardown");
}

// Copies of the stand-in GLFW, loaded from a folder of this process's own.
struct FakeGlfw {
    std::filesystem::path directory =
        std::filesystem::temp_directory_path() / (L"toolscreen_fake_glfw_" + std::to_wstring(GetCurrentProcessId()));
    std::vector<HMODULE> modules;
    std::vector<HWND> windows;

    FakeGlfw() { std::filesystem::create_directories(directory); }
    ~FakeGlfw() {
        for (HWND window : windows) DestroyWindow(window);
        for (HMODULE module : modules) FreeLibrary(module);
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }

    HMODULE Load(const wchar_t* fileName) {
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const auto target = directory / fileName;
        std::filesystem::copy_file(std::filesystem::path(self).parent_path() / L"toolscreen_fake_glfw.dll", target);
        HMODULE module = LoadLibraryW(target.c_str());
        Expect(module != nullptr, "the stand-in GLFW must load");
        modules.push_back(module);
        return module;
    }

    HWND CreateGameWindow(HMODULE module) {
        const auto create = reinterpret_cast<void* (*)(int, int, const char*, void*, void*)>(GetProcAddress(module, "glfwCreateWindow"));
        HWND window = static_cast<HWND>(create(100, 100, "", nullptr, nullptr));
        Expect(window != nullptr, "the stand-in GLFW must create a window");
        windows.push_back(window);
        return window;
    }
};

void RenamedGlfwIsFoundFromTheGameWindow() {
    FakeGlfw glfw;
    HMODULE renamed = glfw.Load(L"glfw3.dll");
    HWND window = glfw.CreateGameWindow(renamed);
    Expect(GlfwModule::FindForWindow(window) == renamed, "the game window must lead to the renamed GLFW");
    SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&DefWindowProcW));
    Expect(GlfwModule::FindForWindow(window) == renamed, "a subclassed game window must still lead to its GLFW");
    HWND other = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    glfw.windows.push_back(other);
    Expect(GlfwModule::FindForWindow(other) == nullptr, "a renamed GLFW must not be picked for a window it did not create");
    Expect(GlfwModule::FindForWindow(nullptr) == nullptr, "a missing window must not lead to a renamed GLFW");
}

void GlfwThatOwnsTheGameWindowWins() {
    FakeGlfw glfw;
    HMODULE standard = glfw.Load(L"glfw.dll");
    HMODULE custom = glfw.Load(L"custom.dll");
    Expect(GlfwModule::FindForWindow(glfw.CreateGameWindow(custom)) == custom, "a loaded but unused glfw.dll must not win");
    Expect(GlfwModule::FindForWindow(glfw.CreateGameWindow(standard)) == standard, "glfw.dll must win for its own window");
    HWND other = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    glfw.windows.push_back(other);
    Expect(GlfwModule::FindForWindow(other) == standard, "a window GLFW did not create must fall back to glfw.dll");
}

// Copies of the stand-in LWJGL and Java VM, loaded from a folder of this process's own.
struct FakeLwjgl {
    std::filesystem::path directory =
        std::filesystem::temp_directory_path() / (L"toolscreen_fake_lwjgl_" + std::to_wstring(GetCurrentProcessId()));
    HMODULE jvm = nullptr;
    std::vector<HMODULE> modules;

    FakeLwjgl() { jvm = Load(L"java/jvm.dll"); }
    ~FakeLwjgl() {
        LwjglThreadGuard::Stop();
        CallJvm("GuardStop");
        for (HMODULE module : modules) FreeLibrary(module);
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }

    HMODULE Load(const wchar_t* fileName) {
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const auto target = directory / fileName;
        std::filesystem::create_directories(target.parent_path());
        std::filesystem::copy_file(std::filesystem::path(self).parent_path() / L"toolscreen_fake_lwjgl.dll", target);
        HMODULE module = LoadLibraryW(target.c_str());
        Expect(module != nullptr, "the stand-in LWJGL must load");
        modules.push_back(module);
        return module;
    }

    // Runs the thread guard of the second DLL.
    void CallJvm(const char* name) { reinterpret_cast<void (*)()>(GetProcAddress(jvm, name))(); }

    void FinishLoad(HMODULE module) {
        void* vm = nullptr;
        long count = 0;
        reinterpret_cast<long(__stdcall*)(void**, long, long*)>(GetProcAddress(jvm, "JNI_GetCreatedJavaVMs"))(&vm, 1, &count);
        reinterpret_cast<long(__stdcall*)(void*, void*)>(GetProcAddress(module, "JNI_OnLoad"))(vm, nullptr);
    }

    // Ends a thread and tells whether the module was told about it.
    static bool SeesThreadEnd(HMODULE module) {
        const auto ended = reinterpret_cast<long (*)(bool)>(GetProcAddress(module, "EndedThreads"));
        const long before = ended(true) + ended(false);
        std::thread([] {}).join();
        return ended(true) + ended(false) != before;
    }
};

void LwjglThreadCallsStayOffUntilItIsReady() {
    FakeLwjgl fake;
    LwjglThreadGuard::Start();
    HMODULE lwjgl = fake.Load(L"a/lwjgl.dll");
    HMODULE other = fake.Load(L"a/lwjgl_stb.dll");
    Expect(!fake.SeesThreadEnd(lwjgl), "a thread that ends before JNI_OnLoad must not reach lwjgl.dll");
    Expect(fake.SeesThreadEnd(other), "other DLLs must keep their thread notifications");
    LwjglThreadGuard::Restore();
    Expect(!fake.SeesThreadEnd(lwjgl), "a window before JNI_OnLoad must not turn the notifications on again");
    fake.FinishLoad(lwjgl);
    LwjglThreadGuard::Restore();
    Expect(fake.SeesThreadEnd(lwjgl), "LWJGL must be told about ended threads again once it is ready");
}

void LwjglAlreadyLoadedIsOnlyGuardedWhileNotReady() {
    FakeLwjgl fake;
    HMODULE ready = fake.Load(L"a/lwjgl.dll");
    HMODULE loading = fake.Load(L"b/lwjgl.dll");
    HMODULE optedOut = fake.Load(L"c/lwjgl.dll");
    DisableThreadLibraryCalls(optedOut);
    fake.FinishLoad(ready);
    LwjglThreadGuard::Start();
    Expect(fake.SeesThreadEnd(ready), "an lwjgl.dll that is ready must be left alone");
    Expect(!fake.SeesThreadEnd(loading), "a second lwjgl.dll that is still loading must be guarded");
    fake.FinishLoad(loading);
    fake.FinishLoad(optedOut);
    LwjglThreadGuard::Restore();
    Expect(fake.SeesThreadEnd(loading), "the second lwjgl.dll must get its notifications back");
    Expect(!fake.SeesThreadEnd(optedOut), "notifications that something else turned off must stay off");
}

void LwjglGuardWorksWithTwoUsersAndUnload() {
    FakeLwjgl fake;
    fake.CallJvm("GuardStart");
    LwjglThreadGuard::Start();
    HMODULE lwjgl = fake.Load(L"a/lwjgl.dll");
    for (int i = 0; i < 20; ++i) {
        FreeLibrary(lwjgl);
        lwjgl = LoadLibraryW((fake.directory / L"a/lwjgl.dll").c_str());
    }
    fake.modules.back() = lwjgl;
    HMODULE second = fake.Load(L"b/lwjgl.dll");
    Expect(!fake.SeesThreadEnd(lwjgl), "an lwjgl.dll loaded again must be guarded");
    LwjglThreadGuard::Restore();
    fake.CallJvm("GuardRestore");
    Expect(!fake.SeesThreadEnd(lwjgl), "neither user may turn the notifications on too early");
    fake.FinishLoad(lwjgl);
    fake.FinishLoad(second);
    fake.CallJvm("GuardRestore");
    LwjglThreadGuard::Restore();
    Expect(fake.SeesThreadEnd(lwjgl) && fake.SeesThreadEnd(second), "the notifications must come back when both DLLs use the guard");
}

struct TestCase { const char* name; std::function<void()> run; };
const std::vector<TestCase>& Registry() {
    static const std::vector<TestCase> tests = {
        {"glfw_destroy_recreate_rejects_stale_replay", GlfwDestroyRecreateRejectsStaleReplay},
        {"late_glfw_discovery_does_not_classify_bootstrap_wgl", LateGlfwDiscoveryDoesNotClassifyBootstrapWgl},
        {"sdl_destroy_recreate_rejects_stale_window", SdlDestroyRecreateRejectsStaleWindow},
        {"late_sdl_discovery_accepts_owned_opengl_window", LateSdlDiscoveryAcceptsOwnedOpenGlWindow},
        {"sdl_relative_mouse_mode_defers_while_gui_open", SdlRelativeMouseModeDefersWhileGuiOpen},
        {"opengl_latches_only_after_initialization", OpenGlLatchesOnlyAfterInitialization},
        {"vulkan_rejects_missing_exact_window", VulkanRejectsMissingExactWindow},
        {"vulkan_teardown_waits_for_recording", VulkanTeardownWaitsForRecording},
        {"renamed_glfw_is_found_from_the_game_window", RenamedGlfwIsFoundFromTheGameWindow},
        {"glfw_that_owns_the_game_window_wins", GlfwThatOwnsTheGameWindowWins},
        {"lwjgl_thread_calls_stay_off_until_it_is_ready", LwjglThreadCallsStayOffUntilItIsReady},
        {"lwjgl_already_loaded_is_only_guarded_while_not_ready", LwjglAlreadyLoadedIsOnlyGuardedWhileNotReady},
        {"lwjgl_guard_works_with_two_users_and_unload", LwjglGuardWorksWithTwoUsersAndUnload},
    };
    return tests;
}
}

int main(int argc, char** argv) {
    const std::string selected = argc == 3 && std::string(argv[1]) == "--run" ? argv[2] : "";
    try {
        for (const auto& test : Registry()) {
            if (!selected.empty() && selected != test.name) continue;
            test.run();
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
