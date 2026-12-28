// Runs the lookups of the game's libraries against import_rebinding.cpp and symbol_hooks.cpp. Each case is a process of its own,
// because an original is filled once.
#include "platform/macos/import_rebinding.h"
#include "platform/macos/symbol_hooks.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>

#include <atomic>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

static std::vector<std::string> g_log;
void Log(const std::string& message) { g_log.push_back(message); }

using namespace platform::macos;

namespace {

int g_failures = 0;

void Check(bool condition, const char* label) {
    if (!condition) {
        std::cerr << "  ASSERT FAILED: " << label << '\n';
        ++g_failures;
    }
}

using IntFn = int();
IntFn* s_pollEvents;
IntFn* s_swapBuffers;
IntFn* s_getTime;
IntFn* s_getKeyScancode; // The test library lacks it, as GLFW 3.2 does
IntFn* s_sdlPollEvent;
int g_wrapperCalls = 0;

int PollEventsWrapper() {
    ++g_wrapperCalls;
    return s_pollEvents();
}
int SwapBuffersWrapper() { return s_swapBuffers(); }
int GetKeyScancodeWrapper() { return -1; }
int SdlPollEventWrapper() { return s_sdlPollEvent(); }

const SymbolHook kWindowHooks[] = {
    WrapSymbol("glfwPollEvents", PollEventsWrapper, s_pollEvents),
    ImportSymbol("glfwGetTime", s_getTime),
};
const SymbolHookGroup kWindowGroup(HookLibrary::Glfw, kWindowHooks);

const SymbolHook kOtherHooks[] = {
    WrapSymbol("glfwSwapBuffers", SwapBuffersWrapper, s_swapBuffers),
    WrapSymbol("glfwGetKeyScancode", GetKeyScancodeWrapper, s_getKeyScancode),
};
const SymbolHookGroup kOtherGroup(HookLibrary::Glfw, kOtherHooks);

const SymbolHook kSdlHooks[] = { WrapSymbol("SDL_PollEvent", SdlPollEventWrapper, s_sdlPollEvent) };
const SymbolHookGroup kSdlGroup(HookLibrary::Sdl3, kSdlHooks);

using ViewportFn = void(int, int, int, int);
ViewportFn* s_viewport;
void ViewportWrapper(int x, int y, int width, int height) { s_viewport(x, y, width, height); }
const SymbolHook kGlHooks[] = { WrapSymbol("glViewport", ViewportWrapper, s_viewport) };
const SymbolHookGroup kGlGroup(HookLibrary::OpenGl, kGlHooks);

const void* g_vulkanCaller = nullptr;
char g_vulkanReplacement;
void* InterceptVulkan(const char*, void*, const void* caller) {
    g_vulkanCaller = caller;
    return &g_vulkanReplacement;
}
const VulkanSymbolInterceptorRegistration kVulkanRegistration(InterceptVulkan);

struct Caller {
    explicit Caller(const char* file) {
        handle = Open(file);
        lookup = reinterpret_cast<void* (*)(void*, const char*)>(dlsym(handle, "CallerDlsym"));
        bundleLookup = reinterpret_cast<void* (*)(CFBundleRef, CFStringRef)>(dlsym(handle, "CallerBundleLookup"));
        findOwn = reinterpret_cast<void* (*)(const char*)>(dlsym(handle, "CallerFindOwn"));
    }

    static void* Open(const char* file) {
        char executable[PATH_MAX];
        uint32_t size = sizeof(executable);
        if (_NSGetExecutablePath(executable, &size) != 0) std::exit(3);
        const std::string path = (std::filesystem::path(executable).parent_path() / file).string();
        void* const handle = dlopen(path.c_str(), RTLD_LAZY | RTLD_LOCAL);
        if (!handle) {
            std::cerr << "  " << dlerror() << '\n';
            std::exit(3);
        }
        return handle;
    }

    void* handle = nullptr;
    void* (*lookup)(void*, const char*) = nullptr;
    void* (*bundleLookup)(CFBundleRef, CFStringRef) = nullptr;
    void* (*findOwn)(const char*) = nullptr;
};

template <typename Function> void* Address(Function* function) { return reinterpret_cast<void*>(function); }

int Call(void* function) { return function ? reinterpret_cast<int (*)()>(function)() : -100; }

void ReboundImages() {
    const Caller early("hook_test_caller_1.dylib");
    InstallImportRebinding();
    const Caller late("hook_test_caller_2.dylib");
    void* const glfw = Caller::Open("hook_test_library_1.dylib");

    void* const real = dlsym(glfw, "glfwPollEvents");
    Check(real && real != Address(&PollEventsWrapper), "the test's own dlsym stays the real one");
    Check(early.lookup(glfw, "glfwPollEvents") == Address(&PollEventsWrapper), "an image from before the rebinding gets the wrapper");
    Check(late.lookup(glfw, "glfwPollEvents") == Address(&PollEventsWrapper), "an image that loads later gets the wrapper");
    Check(Address(s_pollEvents) == real, "the original is the real function");
    Check(Call(late.lookup(glfw, "glfwPollEvents")) == 1 && g_wrapperCalls == 1, "a call goes through the wrapper to the library");
}

void OtherLookupsUnchanged() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    const Caller other("hook_test_caller_2.dylib");
    void* const glfw = Caller::Open("hook_test_library_1.dylib");

    Check(caller.lookup(glfw, "glfwCreateWindow") == dlsym(glfw, "glfwCreateWindow"), "a function without a wrapper");
    Check(caller.lookup(glfw, "glfwGetTime") == dlsym(glfw, "glfwGetTime"), "a function that is only imported");
    Check(caller.lookup(glfw, "glfwMissing") == nullptr, "a function that does not exist");
    Check(dlerror() != nullptr, "the error of a failed lookup is still there");
    Check(caller.lookup(RTLD_DEFAULT, "malloc") == dlsym(RTLD_DEFAULT, "malloc"), "a system function");
    Check(Call(caller.findOwn("CallerMarker")) == 1, "RTLD_SELF finds the caller's own function");
    Check(Call(other.findOwn("CallerMarker")) == 2, "RTLD_SELF in the second caller");
    Check(Call(caller.findOwn("glfwCallerMarker")) == 1, "RTLD_SELF for a name with a known prefix");
}

void LookupFunctionsReplaced() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    void* const glfw = Caller::Open("hook_test_library_1.dylib");

    const auto lookup = reinterpret_cast<void* (*)(void*, const char*)>(caller.lookup(RTLD_DEFAULT, "dlsym"));
    Check(Address(lookup) != Address(&dlsym), "dlsym looked up by name is the replacement");
    Check(lookup && lookup(glfw, "glfwPollEvents") == Address(&PollEventsWrapper), "and it returns wrappers");
    Check(caller.lookup(RTLD_DEFAULT, "CFBundleGetFunctionPointerForName") != Address(&CFBundleGetFunctionPointerForName),
          "the CFBundle function looked up by name is the replacement");
}

void OriginalsFilledTogether() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    void* const glfw = Caller::Open("hook_test_library_1.dylib");

    caller.lookup(glfw, "glfwPollEvents");
    Check(Address(s_swapBuffers) == dlsym(glfw, "glfwSwapBuffers"), "a wrapped function of another group");
    Check(Address(s_getTime) == dlsym(glfw, "glfwGetTime"), "an imported function");
    Check(s_getKeyScancode == nullptr, "a function that the library lacks stays null");
    Check(caller.lookup(glfw, "glfwGetKeyScancode") == nullptr, "and the game does not get a wrapper for it");
    Check(dlerror() != nullptr, "a failed lookup keeps its error");
    Check(s_sdlPollEvent == nullptr, "SDL stays untouched");
    bool logged = false;
    for (const std::string& line : g_log) logged = logged || line.find("glfwGetKeyScancode") != std::string::npos;
    Check(logged, "the missing function is in the log");
}

void SecondLibraryLeftAlone() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    void* const first = Caller::Open("hook_test_library_1.dylib");
    void* const second = Caller::Open("hook_test_library_2.dylib");

    Check(caller.lookup(first, "glfwPollEvents") == Address(&PollEventsWrapper), "the first library has the wrapper");
    Check(Call(caller.lookup(second, "glfwPollEvents")) == 2, "the second library keeps its own function");
    Check(s_pollEvents && s_pollEvents() == 1, "the original still belongs to the first");
}

void Sdl2LeftAlone() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    void* const sdl2 = Caller::Open("hook_test_library_sdl2.dylib");
    void* const sdl3 = Caller::Open("hook_test_library_1.dylib");

    Check(Call(caller.lookup(sdl2, "SDL_PollEvent")) == 3 && s_sdlPollEvent == nullptr, "SDL2 is not taken for SDL3");
    Check(dlerror() == nullptr, "a lookup that worked leaves no error");
    Check(caller.lookup(sdl3, "SDL_PollEvent") == Address(&SdlPollEventWrapper), "SDL3 has the wrapper afterwards");
}

void OpenGlThroughBothWays() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    const CFBundleRef bundle = CFBundleGetBundleWithIdentifier(CFSTR("com.apple.opengl"));
    Check(bundle != nullptr, "the OpenGL bundle is loaded");
    if (bundle) {
        Check(caller.bundleLookup(bundle, CFSTR("glViewport")) == Address(&ViewportWrapper), "CFBundle, as in LWJGL 3.2.1 to 3.3.1");
        Check(caller.bundleLookup(bundle, CFSTR("glGetError")) == CFBundleGetFunctionPointerForName(bundle, CFSTR("glGetError")),
              "glGetError keeps its address");
    }
    void* const handle = dlopen("/System/Library/Frameworks/OpenGL.framework/Versions/Current/OpenGL", RTLD_LAZY | RTLD_LOCAL);
    Check(caller.lookup(handle, "glViewport") == Address(&ViewportWrapper), "dlsym, as in later versions");
    Check(Address(s_viewport) == dlsym(handle, "glViewport"), "the original is the real function");
}

void VulkanInterceptorAsked() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    void* const vulkan = Caller::Open("hook_test_library_1.dylib");

    Check(caller.lookup(vulkan, "vkCreateInstance") == &g_vulkanReplacement, "the interceptor's answer is returned");
    Dl_info asked{}, expected{};
    Check(dladdr(g_vulkanCaller, &asked) && dladdr(Address(caller.lookup), &expected) && asked.dli_fbase == expected.dli_fbase,
          "it learns which image asks");
}

void ManyThreadsAtOnce() {
    InstallImportRebinding();
    const Caller caller("hook_test_caller_1.dylib");
    void* const glfw = Caller::Open("hook_test_library_1.dylib");
    std::atomic<int> wrong{ 0 };
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&] {
            for (int round = 0; round < 2000; ++round) {
                if (caller.lookup(glfw, "glfwPollEvents") != Address(&PollEventsWrapper) || !s_swapBuffers) ++wrong;
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    Check(wrong == 0, "each thread gets the wrapper and finds the originals filled");
}

struct TestCase { const char* name; std::function<void()> run; };

const std::vector<TestCase>& Registry() {
    static const std::vector<TestCase> cases = {
        {"rebound_images", &ReboundImages},
        {"other_lookups_unchanged", &OtherLookupsUnchanged},
        {"lookup_functions_replaced", &LookupFunctionsReplaced},
        {"originals_filled_together", &OriginalsFilledTogether},
        {"second_library_left_alone", &SecondLibraryLeftAlone},
        {"sdl2_left_alone", &Sdl2LeftAlone},
        {"opengl_through_both_ways", &OpenGlThroughBothWays},
        {"vulkan_interceptor_asked", &VulkanInterceptorAsked},
        {"many_threads_at_once", &ManyThreadsAtOnce},
    };
    return cases;
}

int RunNamed(const std::string& name) {
    for (const auto& test : Registry()) {
        if (name != test.name) continue;
        test.run();
        for (const std::string& line : g_log) std::cout << "  " << line << '\n';
        return g_failures == 0 ? 0 : 1;
    }
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const auto& test : Registry()) std::cout << test.name << '\n';
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--run") == 0) return RunNamed(argv[2]);
    return 2;
}
