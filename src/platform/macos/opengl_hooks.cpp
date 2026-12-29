#include "platform/gl_platform.h"
#include "platform/macos/distant_viewport.h"
#include "platform/macos/guard.h"
#include "platform/macos/symbol_hooks.h"
#include "render/game_viewport.h"
#include "render/render_backend.h"

// The game's lookups of these names get the wrappers below. Toolscreen itself links the functions or loads them through GLEW,
// and its own dylib is never rebound, so its calls do not come through here.
namespace platform::macos {

namespace {

GlViewportFn s_viewport;
GlBindTextureFn s_bindTexture;
GlBindFramebufferFn s_bindFramebuffer;
GlBindFramebufferFn s_bindFramebufferExt;
GlBlitFramebufferFn s_blitFramebuffer;
GlBlitFramebufferFn s_blitFramebufferExt;

// The first frame that Toolscreen draws sets the backend, after g_gameWindowHooksReady and after the GL functions are loaded.
// A Vulkan game never gets here, although it can open an OpenGL window for a moment.
bool IsActive() { return GetRenderBackend() == RenderBackend::OpenGL; }

void SetViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    s_viewport(x, y, width, height);
    RememberGameViewport(x, y, width, height);
}

// OnGameViewport and OnGameBlitFramebuffer call the real function as their last step, so it has not run when they throw.
void ViewportWrapper(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (IsActive() && RunNoThrow("glViewport", [&] { OnGameViewport(&SetViewport, x, y, width, height); })) { return; }
    s_viewport(x, y, width, height);
}

template <GlBlitFramebufferFn& Real>
void BlitFramebufferWrapper(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                            GLbitfield mask, GLenum filter) {
    if (IsActive() && RunNoThrow("glBlitFramebuffer", [&] {
            if (HasDistantGameViewport() && (mask & GL_COLOR_BUFFER_BIT) != 0) {
                GLint framebuffer = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
                // The game copies its picture to the window, and does not need the viewport for it.
                if (framebuffer == 0) { ForgetGameViewport(); }
            }
            OnGameBlitFramebuffer(Real, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
        })) {
        return;
    }
    Real(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

// These two call the real function first, so there is nothing to repeat after an exception.
void BindTextureWrapper(GLenum target, GLuint texture) {
    if (!IsActive()) { return s_bindTexture(target, texture); }
    RunNoThrow("glBindTexture", [&] { OnGameBindTexture(s_bindTexture, target, texture); });
}

template <GlBindFramebufferFn& Real> void BindFramebufferWrapper(GLenum target, GLuint framebuffer) {
    if (!IsActive()) { return Real(target, framebuffer); }
    RunNoThrow("glBindFramebuffer", [&] { OnGameBindFramebuffer(Real, target, framebuffer); });
}

// Minecraft 1.16.5 and older pick the EXT functions when the context lacks ARB_framebuffer_object. The functions with direct
// state access need OpenGL 4.5, which macOS does not have.
const SymbolHook kHooks[] = {
    WrapSymbol("glViewport", ViewportWrapper, s_viewport),
    WrapSymbol("glBindTexture", BindTextureWrapper, s_bindTexture),
    WrapSymbol("glBindFramebuffer", BindFramebufferWrapper<s_bindFramebuffer>, s_bindFramebuffer),
    WrapSymbol("glBindFramebufferEXT", BindFramebufferWrapper<s_bindFramebufferExt>, s_bindFramebufferExt),
    WrapSymbol("glBlitFramebuffer", BlitFramebufferWrapper<s_blitFramebuffer>, s_blitFramebuffer),
    WrapSymbol("glBlitFramebufferEXT", BlitFramebufferWrapper<s_blitFramebufferExt>, s_blitFramebufferExt),
};
const SymbolHookGroup kHookGroup(HookLibrary::OpenGl, kHooks);

} // namespace

} // namespace platform::macos
