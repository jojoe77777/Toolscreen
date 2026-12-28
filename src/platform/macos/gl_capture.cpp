#include "platform/gl_capture.h"

// OBS on macOS records a window or a display from its own process. It loads nothing into the game, so there is no blit to
// redirect and nothing to detect.
namespace platform::gl_capture {

void Poll() {}

void EnsureStarted() {}

void BeginFrame(const FrameSize&) {}

bool RedirectBlit(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum) { return false; }

void ForgetAttachedTexture() {}

} // namespace platform::gl_capture
