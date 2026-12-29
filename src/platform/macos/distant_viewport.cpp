#include "platform/macos/distant_viewport.h"

#include "render/game_viewport.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <atomic>
#include <climits>

namespace platform::macos {

namespace {

constexpr GLint kFarthestStart = -4096;

struct Viewport {
    GLint x = 0;
    GLint y = 0;
    GLsizei width = 0;
    GLsizei height = 0;
};
thread_local Viewport t_distant; // Without a width when there is nothing to fix
thread_local GLuint t_framebuffer = 0;

// Drawing the frame looks for it in the same order, but only at the swap.
GLuint GetGameTexture() {
    for (const std::atomic<GLuint>* texture : { &g_lastTrackedGameFramebufferTextureId, &g_lastTrackedGameTextureBindId, &g_cachedGameTextureId }) {
        if (const GLuint name = texture->load(std::memory_order_acquire); name != UINT_MAX) { return name; }
    }
    return UINT_MAX;
}

} // namespace

void RememberGameViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (x < kFarthestStart || y < kFarthestStart) { t_distant = { x, y, width, height }; }
}

void ForgetGameViewport() { t_distant = {}; }

bool HasDistantGameViewport() { return t_distant.width > 0; }

void FixDistantGameViewport() {
    const Viewport target = t_distant;
    if (target.width <= 0) return;
    const GLuint texture = GetGameTexture();
    int width = 0;
    int height = 0;
    if (texture == UINT_MAX || !GetTexture2DLevel0Size(texture, width, height)) return;

    GLint readFramebuffer = 0;
    GLint drawFramebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);

    if (!t_framebuffer) { glGenFramebuffers(1, &t_framebuffer); }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t_framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        BlitFramebufferDirect(0, 0, width, height, target.x, target.y, target.x + target.width, target.y + target.height, GL_COLOR_BUFFER_BIT,
                              GL_NEAREST);
        t_distant = {};
    }
    // The game can delete the texture at any time.
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(readFramebuffer));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(drawFramebuffer));
    if (scissor) { glEnable(GL_SCISSOR_TEST); }
}

} // namespace platform::macos
