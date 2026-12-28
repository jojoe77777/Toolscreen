#include "platform/gl_capture.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "platform/gl_platform.h"
#include "platform/windows/opengl_hooks.h"
#include "render/obs_publish.h"
#include "runtime/app_state.h"

#include <Windows.h>

#include <atomic>
#include <chrono>
#include <mutex>

static std::atomic<HMODULE> g_graphicsHookModule{ NULL };
static std::chrono::steady_clock::time_point g_lastGraphicsHookCheck = std::chrono::steady_clock::now();
static constexpr int GRAPHICS_HOOK_CHECK_INTERVAL_MS = 2000;

static std::atomic<bool> g_obsPre113Windowed{ false };
static std::atomic<int> g_obsPre113OffsetX{ 0 };
static std::atomic<int> g_obsPre113OffsetY{ 0 };
static std::atomic<int> g_obsPre113ContentW{ 0 };
static std::atomic<int> g_obsPre113ContentH{ 0 };

static std::atomic<bool> g_obsHookActive{ false };

static GLuint g_obsRedirectFBO = 0;
static std::mutex g_obsHookMutex;
static GLuint g_obsRedirectAttachedTexture = 0;
static int g_obsRedirectAttachedWidth = 0;
static int g_obsRedirectAttachedHeight = 0;

struct ObsRedirectValidationEntry {
    GLuint texture = 0;
    int width = 0;
    int height = 0;
};

static constexpr size_t OBS_REDIRECT_VALIDATION_CACHE_SIZE = 8;
static ObsRedirectValidationEntry g_obsRedirectValidationCache[OBS_REDIRECT_VALIDATION_CACHE_SIZE]{};
static size_t g_obsRedirectValidationCacheNext = 0;

static bool IsObsRedirectAttachmentValidated(GLuint texture, int width, int height) {
    for (const auto& entry : g_obsRedirectValidationCache) {
        if (entry.texture == texture && entry.width == width && entry.height == height) {
            return true;
        }
    }
    return false;
}

static void CacheObsRedirectAttachmentValidation(GLuint texture, int width, int height) {
    g_obsRedirectValidationCache[g_obsRedirectValidationCacheNext] = { texture, width, height };
    g_obsRedirectValidationCacheNext = (g_obsRedirectValidationCacheNext + 1) % OBS_REDIRECT_VALIDATION_CACHE_SIZE;
}

static void ClearObsRedirectAttachmentValidationCache() {
    for (auto& entry : g_obsRedirectValidationCache) {
        entry.texture = 0;
        entry.width = 0;
        entry.height = 0;
    }
    g_obsRedirectValidationCacheNext = 0;
}

namespace platform::gl_capture {

void Poll() {
    PROFILE_SCOPE_CAT("LT OBS Hook Poll", "Logic Thread");
    auto now = std::chrono::steady_clock::now();
    auto msSinceLastCheck = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_lastGraphicsHookCheck).count();

    if (msSinceLastCheck >= GRAPHICS_HOOK_CHECK_INTERVAL_MS) {
        g_lastGraphicsHookCheck = now;
        HMODULE hookModule = GetModuleHandleA("graphics-hook64.dll");
        bool wasDetected = g_graphicsHookDetected.load();
        bool nowDetected = (hookModule != NULL);

        if (nowDetected != wasDetected) {
            g_graphicsHookDetected.store(nowDetected);
            g_graphicsHookModule.store(hookModule);
            if (nowDetected) {
                Log("[OBS] graphics-hook64.dll DETECTED - OpenGL keeps the legacy redirect; Vulkan keeps OBS's "
                    "native present hook and redirects only its validated export copy through the lower "
                    "Toolscreen layer.");
            } else {
                Log("[OBS] graphics-hook64.dll UNLOADED - OBS capture integration inactive.");
            }
        }
    }
}

void EnsureStarted() {
    if (g_obsHookActive.load(std::memory_order_acquire)) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_obsHookMutex);
    if (g_obsHookActive.load(std::memory_order_acquire)) {
        return;
    }

    g_obsHookActive.store(true, std::memory_order_release);

    g_obsOverrideEnabled.store(true, std::memory_order_release);
    Log("OBS Hook: Activated redirect state on main glBlitFramebuffer hook");
}

void BeginFrame(const FrameSize& size) {
    constexpr int kFullscreenTolPx = 1;
    const bool hasWindowClientSize = (size.windowWidth > 0 && size.windowHeight > 0);
    const bool isWindowedPresentation =
        hasWindowClientSize && (size.windowWidth < (size.fullWidth - kFullscreenTolPx) || size.windowHeight < (size.fullHeight - kFullscreenTolPx));

    if (isWindowedPresentation) {
        bool isPre113 = (g_gameVersion < GameVersion(1, 13, 0));
        if (isPre113) {
            ModeViewportInfo viewport = GetCurrentModeViewport();
            int offsetX = 0;
            int offsetY = 0;
            int contentW = size.windowWidth;
            int contentH = size.windowHeight;

            if (viewport.valid && viewport.stretchWidth > 0 && viewport.stretchHeight > 0) {
                offsetX = viewport.stretchX;
                offsetY = viewport.stretchY;
                contentW = viewport.stretchWidth;
                contentH = viewport.stretchHeight;
            } else {
                offsetX = GetCenteredAxisOffset(size.fullWidth, size.windowWidth);
                offsetY = GetCenteredAxisOffset(size.fullHeight, size.windowHeight);
            }

            g_obsPre113Windowed.store(true, std::memory_order_release);
            g_obsPre113OffsetX.store(offsetX, std::memory_order_release);
            g_obsPre113OffsetY.store(offsetY, std::memory_order_release);
            g_obsPre113ContentW.store(contentW, std::memory_order_release);
            g_obsPre113ContentH.store(contentH, std::memory_order_release);
        } else {
            g_obsPre113Windowed.store(false, std::memory_order_release);
        }
    } else {
        g_obsPre113Windowed.store(false, std::memory_order_release);
    }

    const bool shouldUseObsOverride = g_graphicsHookDetected.load(std::memory_order_acquire);
    if (shouldUseObsOverride) {
        AttemptHookGlBlitFramebufferThirdParty();
        EnsureStarted();
        EnableObsOverride();
    } else {
        ClearObsOverride();
    }
}

bool RedirectBlit(GLint readFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1,
                  GLint dstY1, GLbitfield mask, GLenum filter) {
    if (!g_obsOverrideEnabled.load(std::memory_order_acquire)) {
        return false;
    }

    if (readFramebuffer != 0) {
        return false;
    }

    RecordObsGameCaptureSample();

    PublishedObsTexture published;
    GetPublishedObsTexture(published);
    const GLuint obsTexture = published.texture;
    const GLsync obsFence = published.producerFence;
    const bool needsFenceWait = obsFence != nullptr;
    const int overrideWidth = published.width;
    const int overrideHeight = published.height;
    const bool usingOverrideTexture = (obsTexture != 0 && overrideWidth > 0 && overrideHeight > 0);
    const bool mustReattachOverride =
        usingOverrideTexture &&
        (g_obsRedirectAttachedTexture != obsTexture || g_obsRedirectAttachedWidth != overrideWidth ||
         g_obsRedirectAttachedHeight != overrideHeight);

    if (obsTexture == 0) {
        return false;
    }

    PROFILE_SCOPE_CAT("OBS Capture Redirect", "OBS Hook");

    if (needsFenceWait && obsFence && glIsSync(obsFence)) { glWaitSync(obsFence, 0, GL_TIMEOUT_IGNORED); }

    if (needsFenceWait && glMemoryBarrier) { glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT); }

    if (g_obsRedirectFBO == 0) {
        glGenFramebuffers(1, &g_obsRedirectFBO);
        g_obsRedirectAttachedTexture = 0;
    }

    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_obsRedirectFBO);
    if (g_obsRedirectAttachedTexture != obsTexture || mustReattachOverride) {
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, obsTexture, 0);

        if (!IsObsRedirectAttachmentValidated(obsTexture, overrideWidth, overrideHeight)) {
            GLenum status = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
            if (status != GL_FRAMEBUFFER_COMPLETE) {
                static GLenum lastLoggedStatus = GL_FRAMEBUFFER_COMPLETE;
                if (status != lastLoggedStatus) {
                    Log("[OBS Hook] WARNING: Redirect FBO incomplete! Status: " + std::to_string(status) +
                        ", Texture: " + std::to_string(obsTexture));
                    lastLoggedStatus = status;
                }
                g_obsRedirectAttachedTexture = 0;
                g_obsRedirectAttachedWidth = 0;
                g_obsRedirectAttachedHeight = 0;
                glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
                BlitFramebufferDirect(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
                return true;
            }
            CacheObsRedirectAttachmentValidation(obsTexture, overrideWidth, overrideHeight);
        }

        g_obsRedirectAttachedTexture = obsTexture;
        g_obsRedirectAttachedWidth = overrideWidth;
        g_obsRedirectAttachedHeight = overrideHeight;
    }

    GLint blitSrcX0 = srcX0;
    GLint blitSrcY0 = srcY0;
    GLint blitSrcX1 = srcX1;
    GLint blitSrcY1 = srcY1;
    if (usingOverrideTexture && overrideWidth > 0 && overrideHeight > 0) {
        blitSrcX0 = 0;
        blitSrcY0 = 0;
        blitSrcX1 = overrideWidth;
        blitSrcY1 = overrideHeight;
    } else if (g_obsPre113Windowed.load(std::memory_order_acquire)) {
        int offsetX = g_obsPre113OffsetX.load(std::memory_order_acquire);
        int offsetY = g_obsPre113OffsetY.load(std::memory_order_acquire);
        blitSrcX0 = srcX0 + offsetX;
        blitSrcY0 = srcY0 + offsetY;
        blitSrcX1 = srcX1 + offsetX;
        blitSrcY1 = srcY1 + offsetY;
    }

    BlitFramebufferDirect(blitSrcX0, blitSrcY0, blitSrcX1, blitSrcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);

    // Keep the published texture from being rendered into again until this
    // context has finished sampling it.  This matters when OBS capture runs
    // on a different shared context and the two-texture ring wraps quickly.
    PublishObsOverrideConsumerFence(obsTexture);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    return true;
}

void ForgetAttachedTexture() {
    g_obsRedirectAttachedTexture = 0;
    g_obsRedirectAttachedWidth = 0;
    g_obsRedirectAttachedHeight = 0;
    ClearObsRedirectAttachmentValidationCache();
}

} // namespace platform::gl_capture
