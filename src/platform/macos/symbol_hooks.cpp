#include "platform/macos/symbol_hooks.h"

#include "platform/macos/guard.h"
#include "platform/macos/import_rebinding.h"

#include <dlfcn.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace platform::macos {
namespace {

struct LibraryState {
    const char* title;
    const char* requiredFunction; // Tells SDL3 from SDL2
    std::atomic<bool> ready{ false };
    std::atomic<bool> otherCopyLogged{ false };
};

constinit LibraryState g_libraries[] = { { "OpenGL", "glGetString" }, { "GLFW", "glfwCreateWindow" }, { "SDL3", "SDL_GetWindowProperties" } };
constinit std::mutex g_fillMutex;

LibraryState& StateOf(HookLibrary library) { return g_libraries[static_cast<int>(library)]; }

bool GetLibrary(const char* name, HookLibrary& library) {
    if (std::strncmp(name, "glfw", 4) == 0) {
        library = HookLibrary::Glfw;
    } else if (std::strncmp(name, "gl", 2) == 0) {
        library = HookLibrary::OpenGl;
    } else if (std::strncmp(name, "SDL_", 4) == 0) {
        library = HookLibrary::Sdl3;
    } else {
        return false;
    }
    return true;
}

const SymbolHook* FindHook(HookLibrary library, const char* name) {
    for (const SymbolHookGroup* group = SymbolHookGroup::first; group; group = group->next) {
        if (group->library != library) continue;
        for (const SymbolHook& hook : group->hooks) {
            if (hook.wrapper && std::strcmp(hook.name, name) == 0) return &hook;
        }
    }
    return nullptr;
}

std::string GetLeafName(const char* path) {
    const char* const slash = std::strrchr(path, '/');
    return slash ? slash + 1 : path;
}

// The library that real belongs to, or null when it is not a usable one. Never closed: the originals point into it, and macOS 13 can
// unload a library that is in use when several threads open and close it.
void* OpenLibraryOf(HookLibrary library, const char* path) {
    if (library == HookLibrary::OpenGl) {
        if (!std::strstr(path, "/OpenGL.framework/")) return nullptr;
        path = "/System/Library/Frameworks/OpenGL.framework/Versions/Current/OpenGL";
    }
    void* const handle = dlopen(path, RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD);
    return handle && dlsym(handle, StateOf(library).requiredFunction) ? handle : nullptr;
}

bool FillOriginals(HookLibrary library, void* real) {
    LibraryState& state = StateOf(library);
    Dl_info info{};
    if (!dladdr(real, &info) || !info.dli_fname) return false;
    void* const handle = OpenLibraryOf(library, info.dli_fname);
    if (!handle) {
        dlerror(); // The game's lookup worked, so it must not find an error of ours.
        return false;
    }

    // Before the lock: a library's initializer can look functions up while its thread holds a lock of dyld.
    std::vector<std::pair<const SymbolHook*, void*>> found;
    std::string missing, twice;
    int wrapped = 0;
    for (const SymbolHookGroup* group = SymbolHookGroup::first; group; group = group->next) {
        if (group->library != library) continue;
        for (const SymbolHook& hook : group->hooks) {
            void* const function = dlsym(handle, hook.name);
            found.emplace_back(&hook, function);
            if (!function) { missing += std::string(" ") + hook.name; }
            if (hook.wrapper && FindHook(library, hook.name) != &hook) { twice += std::string(" ") + hook.name; }
            wrapped += hook.wrapper && function;
        }
    }
    dlerror();
    {
        const std::lock_guard<std::mutex> lock(g_fillMutex);
        if (state.ready.load(std::memory_order_relaxed)) return true;
        for (const auto& [hook, function] : found) *hook->original = function;
        state.ready.store(true, std::memory_order_release);
    }
    LogReboundImages();
    Log(std::string("[HOOKS] ") + state.title + " is " + GetLeafName(info.dli_fname) + ". Functions with a wrapper: " + std::to_string(wrapped) +
        (missing.empty() ? "." : ". Not in this version:" + missing));
    if (!twice.empty()) { Log("[HOOKS] ERROR: More than one wrapper for:" + twice); }
    return true;
}

void* FindLibraryWrapper(HookLibrary library, const char* name, void* real) {
    const SymbolHook* const hook = FindHook(library, name);
    if (!hook) return real;
    LibraryState& state = StateOf(library);
    if (!state.ready.load(std::memory_order_acquire) && !FillOriginals(library, real)) return real;
    if (*hook->original == real) return hook->wrapper;

    if (!state.otherCopyLogged.exchange(true)) {
        Dl_info info{};
        const std::string other = dladdr(real, &info) && info.dli_fname ? GetLeafName(info.dli_fname) : "an unknown library";
        Log(std::string("[HOOKS] ") + name + " also comes from " + other + ". Toolscreen leaves that one alone.");
    }
    return real;
}

} // namespace

void* FindWrapper(const char* name, void* real, const void* caller) {
    if (!name || !real) return real;
    void* result = real;
    RunNoThrow("a function lookup", [&] {
        HookLibrary library;
        if (std::strncmp(name, "vk", 2) == 0) {
            const VulkanSymbolInterceptor intercept = VulkanSymbolInterceptorRegistration::registered;
            if (intercept) result = intercept(name, real, caller);
        } else if (GetLibrary(name, library)) {
            result = FindLibraryWrapper(library, name, real);
        }
    });
    return result;
}

} // namespace platform::macos
