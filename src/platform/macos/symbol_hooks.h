#pragma once

#include <span>
#include <type_traits>

// Functions that the game gets from Toolscreen when it looks them up by name with dlsym or CFBundle. A file lists its own
// wrappers and nobody edits a common table:
//
//     static glfw::DestroyWindowFn s_destroyWindow;   // the real functions
//     static glfw::GetWindowAttribFn s_getWindowAttrib;
//     static void DestroyWindowWrapper(GLFWwindow* window) { ... s_destroyWindow(window); }
//
//     static const SymbolHook kHooks[] = {
//         WrapSymbol("glfwDestroyWindow", DestroyWindowWrapper, s_destroyWindow),
//         ImportSymbol("glfwGetWindowAttrib", s_getWindowAttrib),
//     };
//     static const SymbolHookGroup kHookGroup(HookLibrary::Glfw, kHooks);
//
// Groups register while the dylib loads, before Agent_OnLoad. Their object files have to be linked directly: the linker
// drops them from a static library.
//
// A name has one wrapper at most. Files that need the real function of a name that another file wraps import it. Owners:
//   glfw_window_hooks.mm  create, destroy, hints, size callbacks, glfwSetWindowMonitor, poll and wait
//   sdl_window_hooks.mm   create, destroy, the hkSdl* functions of window/sdl_game_window.h, pump, poll and wait
//   opengl_present.mm     glfwSwapBuffers, SDL_GL_SwapWindow
//   opengl_hooks.cpp      every gl* name
//   glfw_input.mm         input callbacks, input mode, glfwGetKey, glfwGetMouseButton, glfwGetCursorPos, glfwSetCursorPos
//   sdl_input.mm          event filter, keyboard, modifier and mouse state
//   imgui_platform.mm     SDL_StartTextInput, SDL_StopTextInput
// glfwSetCursor and SDL_SetCursor have no wrapper, because cursor.mm replaces -[NSCursor set]. glGetError must not get one:
// Minecraft 26.3 compares its address.
namespace platform::macos {

enum class HookLibrary { OpenGl, Glfw, Sdl3 };

struct SymbolHook {
    const char* name;
    void* wrapper;   // Null: only the real function is wanted
    void** original; // Gets the real function
};

template <typename Function>
SymbolHook WrapSymbol(const char* name, std::type_identity_t<Function>* wrapper, Function*& original) {
    static_assert(std::is_function_v<Function>);
    return { name, reinterpret_cast<void*>(wrapper), reinterpret_cast<void**>(&original) };
}

template <typename Function> SymbolHook ImportSymbol(const char* name, Function*& original) {
    static_assert(std::is_function_v<Function>);
    return { name, nullptr, reinterpret_cast<void**>(&original) };
}

class SymbolHookGroup {
  public:
    SymbolHookGroup(HookLibrary library, std::span<const SymbolHook> hooks) : library(library), hooks(hooks), next(first) { first = this; }
    SymbolHookGroup(const SymbolHookGroup&) = delete;
    SymbolHookGroup& operator=(const SymbolHookGroup&) = delete;

    const HookLibrary library;
    const std::span<const SymbolHook> hooks;
    const SymbolHookGroup* const next;

    inline static constinit const SymbolHookGroup* first = nullptr;
};

// The answer to a lookup of a vk* name. real is never null. Returns real when there is nothing to replace.
using VulkanSymbolInterceptor = void* (*)(const char* name, void* real, const void* caller);

// vulkan_loader.mm defines one of these, next to its interceptor.
struct VulkanSymbolInterceptorRegistration {
    explicit VulkanSymbolInterceptorRegistration(VulkanSymbolInterceptor interceptor) { registered = interceptor; }

    inline static constinit VulkanSymbolInterceptor registered = nullptr;
};

// For the dlsym and CFBundle replacements, on any thread. Returns real when nothing wraps the name, when real is null or
// when it belongs to another library than the one the game uses. caller is an address in the image that asks.
//
// The first accepted function of a library fills the originals of all groups of that library, before this returns. LWJGL
// looks SDL functions up class by class, so waiting for each name could leave an original null when a wrapper needs it.
// An original stays null when the library lacks the function, as GLFW 3.2 lacks glfwGetKeyScancode, and never changes again.
void* FindWrapper(const char* name, void* real, const void* caller);

} // namespace platform::macos
