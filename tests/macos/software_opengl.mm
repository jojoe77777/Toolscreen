// A Java agent for scripts/macos/check_game.py. GLFW insists on a graphics card for OpenGL, and a virtual Mac has none. This
// drops the demand, so that the game gets the software version of macOS there. A Mac with a graphics card still uses it.
#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <vector>

namespace {

// Plain pointers, so that ARC leaves the ownership rules of init methods to the original.
using InitFunction = void* (*)(void* self, SEL selector, const std::uint32_t* attributes);
InitFunction s_original = nullptr;

bool HasValue(std::uint32_t attribute) {
    constexpr std::uint32_t kWithValue[] = {
        NSOpenGLPFAAuxBuffers, NSOpenGLPFAColorSize,     NSOpenGLPFAAlphaSize, NSOpenGLPFADepthSize,  NSOpenGLPFAStencilSize,
        NSOpenGLPFAAccumSize,  NSOpenGLPFASampleBuffers, NSOpenGLPFASamples,   NSOpenGLPFARendererID, NSOpenGLPFAScreenMask,
        NSOpenGLPFAOpenGLProfile,
    };
    return std::find(std::begin(kWithValue), std::end(kWithValue), attribute) != std::end(kWithValue);
}

void* InitWithoutAcceleration(void* self, SEL selector, const std::uint32_t* attributes) {
    std::vector<std::uint32_t> kept;
    for (const std::uint32_t* attribute = attributes; attribute && *attribute; ++attribute) {
        if (*attribute == NSOpenGLPFAAccelerated) continue;
        kept.push_back(*attribute);
        if (HasValue(*attribute)) kept.push_back(*++attribute);
    }
    kept.push_back(0);
    return s_original(self, selector, kept.data());
}

} // namespace

extern "C" __attribute__((visibility("default"))) std::int32_t Agent_OnLoad(void*, char*, void*) {
    const Method method = class_getInstanceMethod(NSOpenGLPixelFormat.class, @selector(initWithAttributes:));
    s_original = reinterpret_cast<InitFunction>(method_getImplementation(method));
    method_setImplementation(method, reinterpret_cast<IMP>(&InitWithoutAcceleration));
    std::fputs("Test: the game may use software OpenGL.\n", stderr);
    return 0;
}
