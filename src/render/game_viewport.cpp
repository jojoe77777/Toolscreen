#include "render/game_viewport.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/gl_capture.h"
#include "platform/process.h"
#include "render/render_backend.h"
#include "runtime/app_state.h"
#include "runtime/logic_thread.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <string>

// Thread-local flag to track if glViewport is being called from our own code
thread_local bool g_internalViewportCall = false;

struct PendingViewportRestoreEntry {
    bool active = false;
    uint64_t sequence = 0;
    GLint x = 0;
    GLint y = 0;
    GLsizei width = 0;
    GLsizei height = 0;
};

static thread_local PendingViewportRestoreEntry g_pendingViewportRestore;
static thread_local uint64_t g_glStateHookSequence = 0;

static inline uint64_t NextGlStateHookSequence() {
    return ++g_glStateHookSequence;
}

bool GetTexture2DLevel0Size(GLuint texture, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;
    if (texture == 0 || texture == UINT_MAX || glIsTexture(texture) != GL_TRUE) {
        return false;
    }

    GLint previousActiveTexture = 0;
    GLint previousTexture = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);

    BindTextureDirect(GL_TEXTURE_2D, texture);
    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);

    BindTextureDirect(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glActiveTexture(previousActiveTexture);

    if (textureWidth <= 0 || textureHeight <= 0) {
        return false;
    }

    outWidth = textureWidth;
    outHeight = textureHeight;
    return true;
}

static bool GetLatestViewportForHook(int& outModeW, int& outModeH, bool& outStretchEnabled, int& outStretchX, int& outStretchY,
                                     int& outStretchW, int& outStretchH);

static bool BoundTextureMatchesPreviousFrameModeSize() {
    int modeW = 0;
    int modeH = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchW = 0;
    int stretchH = 0;
    if (!GetLatestViewportForHook(modeW, modeH, stretchEnabled, stretchX, stretchY, stretchW, stretchH)) {
        return false;
    }

    if (modeW <= 0 || modeH <= 0) {
        return false;
    }

    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);
    return textureWidth == modeW && textureHeight == modeH;
}

void OnGameBindTexture(GlBindTextureFn next, GLenum target, GLuint texture) {
    if (next) next(target, texture);
    if (target == GL_TEXTURE_2D && texture != 0) {
        static thread_local const unsigned long s_currentThreadId = platform::GetOwnThreadId();
        const unsigned long lastSwapThreadId = g_lastSwapBuffersThreadId.load(std::memory_order_acquire);
        if (lastSwapThreadId != 0 && s_currentThreadId == lastSwapThreadId && BoundTextureMatchesPreviousFrameModeSize()) {
            g_lastTrackedGameTextureBindId.store(texture, std::memory_order_release);
        }
    }

}

static inline bool BindFramebufferTargetAffectsDraw(GLenum target) {
    return target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER;
}

void OnGameBindFramebuffer(GlBindFramebufferFn next, GLenum target, GLuint framebuffer) {
    if (!next) {
        return;
    }

    const uint64_t hookSequence = NextGlStateHookSequence();
    const PendingViewportRestoreEntry pendingRestore = g_pendingViewportRestore;
    const bool targetAffectsDraw = BindFramebufferTargetAffectsDraw(target);

    const bool shouldRestoreViewport = pendingRestore.active && targetAffectsDraw && framebuffer != 0 &&
                                       hookSequence <= (pendingRestore.sequence + 2);

    next(target, framebuffer);

    if (pendingRestore.active && targetAffectsDraw) {
        g_pendingViewportRestore.active = false;
    }

    if (shouldRestoreViewport) {
        ViewportDirect(pendingRestore.x, pendingRestore.y, pendingRestore.width, pendingRestore.height);
    }
}

// OBS redirect now plugs into the main glBlitFramebuffer hook below.

static std::atomic<uint64_t> lastViewportSize{ 0 };

static uint64_t PackViewportSize(int width, int height) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(width)) << 32) |
           static_cast<uint32_t>(height);
}

static void UnpackViewportSize(uint64_t packed, int& width, int& height) {
    width = static_cast<int>(static_cast<uint32_t>(packed >> 32));
    height = static_cast<int>(static_cast<uint32_t>(packed));
}

static constexpr int kViewportHookRecentModeHistory = 6;

struct ViewportHookCache {
    uint64_t configVersion = UINT64_MAX;
    std::string modeId;
    int screenW = 0;
    int screenH = 0;
    int modeW = 0;
    int modeH = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchW = 0;
    int stretchH = 0;
    int recentModeW[kViewportHookRecentModeHistory] = {};
    int recentModeH[kViewportHookRecentModeHistory] = {};
    int recentModeCount = 0;
    bool valid = false;
};

static ViewportHookCache& GetViewportHookCache() {
    thread_local ViewportHookCache s_cache;
    return s_cache;
}

static void RememberViewportHookModeSize(ViewportHookCache& cache, int modeW, int modeH) {
    if (modeW < 1 || modeH < 1) { return; }

    int existingIndex = -1;
    for (int i = 0; i < cache.recentModeCount; ++i) {
        if (cache.recentModeW[i] == modeW && cache.recentModeH[i] == modeH) {
            existingIndex = i;
            break;
        }
    }

    if (existingIndex >= 0) {
        for (int i = existingIndex; i + 1 < cache.recentModeCount; ++i) {
            cache.recentModeW[i] = cache.recentModeW[i + 1];
            cache.recentModeH[i] = cache.recentModeH[i + 1];
        }
        cache.recentModeW[cache.recentModeCount - 1] = modeW;
        cache.recentModeH[cache.recentModeCount - 1] = modeH;
        return;
    }

    if (cache.recentModeCount < kViewportHookRecentModeHistory) {
        cache.recentModeW[cache.recentModeCount] = modeW;
        cache.recentModeH[cache.recentModeCount] = modeH;
        ++cache.recentModeCount;
        return;
    }

    for (int i = 1; i < kViewportHookRecentModeHistory; ++i) {
        cache.recentModeW[i - 1] = cache.recentModeW[i];
        cache.recentModeH[i - 1] = cache.recentModeH[i];
    }
    cache.recentModeW[kViewportHookRecentModeHistory - 1] = modeW;
    cache.recentModeH[kViewportHookRecentModeHistory - 1] = modeH;
}

static bool MatchesRecentViewportHookModeSize(const ViewportHookCache& cache, int modeW, int modeH) {
    for (int i = 0; i < cache.recentModeCount; ++i) {
        if (cache.recentModeW[i] == modeW && cache.recentModeH[i] == modeH) { return true; }
    }
    return false;
}

static bool GetLatestViewportForHook(int& outModeW, int& outModeH, bool& outStretchEnabled, int& outStretchX, int& outStretchY,
                                     int& outStretchW, int& outStretchH) {
    ViewportHookCache& s_cache = GetViewportHookCache();

    const uint64_t configVersion = g_configSnapshotVersion.load(std::memory_order_acquire);
    const std::string currentModeId = GetPublishedCurrentModeId();

    const int screenW = (std::max)(1, GetCachedWindowWidth());
    const int screenH = (std::max)(1, GetCachedWindowHeight());

    if (s_cache.valid && s_cache.configVersion == configVersion && s_cache.screenW == screenW && s_cache.screenH == screenH &&
        s_cache.modeId == currentModeId) {
        outModeW = s_cache.modeW;
        outModeH = s_cache.modeH;
        outStretchEnabled = s_cache.stretchEnabled;
        outStretchX = s_cache.stretchX;
        outStretchY = s_cache.stretchY;
        outStretchW = s_cache.stretchW;
        outStretchH = s_cache.stretchH;
        return true;
    }

    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap) { return false; }

    const ModeConfig* mode = GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId);
    if (!mode) { return false; }

    if (s_cache.valid && s_cache.modeId != currentModeId) {
        s_cache.recentModeCount = 0;
    } else if (s_cache.valid) {
        RememberViewportHookModeSize(s_cache, s_cache.modeW, s_cache.modeH);
    }

    // Single source of truth: logic-thread-recalculated mode dimensions.
    // Do not re-run relative/expression math in the hook; that can introduce
    // independent rounding/timing drift versus WM_SIZE enforcement.
    int modeW = mode->width;
    int modeH = mode->height;

    if (modeW < 1 || modeH < 1) { return false; }

    s_cache.configVersion = configVersion;
    s_cache.modeId = currentModeId;
    s_cache.screenW = screenW;
    s_cache.screenH = screenH;
    s_cache.modeW = modeW;
    s_cache.modeH = modeH;
    s_cache.stretchEnabled = mode->stretch.enabled;
    if (mode->stretch.enabled) {
        if (EqualsIgnoreCase(mode->id, "Fullscreen")) {
            s_cache.stretchX = 0;
            s_cache.stretchY = 0;
            s_cache.stretchW = screenW;
            s_cache.stretchH = screenH;
        } else {
            s_cache.stretchX = mode->stretch.x;
            s_cache.stretchY = mode->stretch.y;
            s_cache.stretchW = mode->stretch.width;
            s_cache.stretchH = mode->stretch.height;
        }
    } else {
        s_cache.stretchX = GetCenteredAxisOffset(screenW, modeW);
        s_cache.stretchY = GetCenteredAxisOffset(screenH, modeH);
        s_cache.stretchW = modeW;
        s_cache.stretchH = modeH;
    }

    s_cache.valid = true;

    outModeW = s_cache.modeW;
    outModeH = s_cache.modeH;
    outStretchEnabled = s_cache.stretchEnabled;
    outStretchX = s_cache.stretchX;
    outStretchY = s_cache.stretchY;
    outStretchW = s_cache.stretchW;
    outStretchH = s_cache.stretchH;

    return true;
}

void OnGameViewport(GlViewportFn next, GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!next) return;

    if (g_internalViewportCall) {
        return next(x, y, width, height);
    }

    // Minecraft 26.2+ creates a short-lived WGL surface before rendering through
    // its real no-API Vulkan window. It is not a game viewport and must not seed
    // the live source dimensions later used to translate mouse coordinates.
    // Before Toolscreen's first frame, the tracked window can also be a hidden
    // helper window, and its size would shrink the game into a corner.
    if (GetRenderBackend() != RenderBackend::OpenGL) {
        return next(x, y, width, height);
    }

    const uint64_t hookSequence = NextGlStateHookSequence();
    g_pendingViewportRestore.active = false;

    const ViewportTransitionGeometry transitionSnap = GetViewportTransitionGeometry();
    bool isTransitionActive = transitionSnap.active;
    bool hideAnimationsInGame = false;
    if (isTransitionActive) {
        auto hookConfigSnap = GetConfigSnapshot();
        hideAnimationsInGame = hookConfigSnap ? hookConfigSnap->hideAnimationsInGame : g_config.hideAnimationsInGame;
    }
    const bool cutGameViewportTransition = isTransitionActive && hideAnimationsInGame;

    // Lock-free read of cached mode viewport data (updated by logic_thread)
    const CachedModeViewport& cachedMode = g_viewportModeCache[g_viewportModeCacheIndex.load(std::memory_order_acquire)];

    // The snapshot is updated synchronously on mode switch, while cache has ~16ms lag.
    int modeWidth, modeHeight;
    bool stretchEnabled;
    int stretchX, stretchY, stretchWidth, stretchHeight;

    if (isTransitionActive && !cutGameViewportTransition) {
        modeWidth = transitionSnap.toNativeWidth;
        modeHeight = transitionSnap.toNativeHeight;
        stretchEnabled = true;
        stretchX = transitionSnap.toX;
        stretchY = transitionSnap.toY;
        stretchWidth = transitionSnap.toWidth;
        stretchHeight = transitionSnap.toHeight;
    } else if (GetLatestViewportForHook(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        // Use live, recalculated dimensions so WM_SIZE-driven relative/expression updates
        // are reflected immediately even before the periodic viewport cache refresh.
    } else if (cachedMode.valid) {
        modeWidth = cachedMode.width;
        modeHeight = cachedMode.height;
        stretchEnabled = cachedMode.stretchEnabled;
        stretchX = cachedMode.stretchX;
        stretchY = cachedMode.stretchY;
        stretchWidth = cachedMode.stretchWidth;
        stretchHeight = cachedMode.stretchHeight;
    } else {
        return next(x, y, width, height);
    }

    const ViewportHookCache& hookCache = GetViewportHookCache();
    int lastViewportWValue = 0;
    int lastViewportHValue = 0;
    UnpackViewportSize(lastViewportSize.load(std::memory_order_acquire),
                       lastViewportWValue, lastViewportHValue);
    int requestedViewportW = 0;
    int requestedViewportH = 0;
    int previousRequestedViewportW = 0;
    int previousRequestedViewportH = 0;
    GetRecentRequestedWindowClientResizes(requestedViewportW, requestedViewportH, previousRequestedViewportW, previousRequestedViewportH);

    bool posValid = x == 0 && y == 0;
    bool dimsMatch = false;
    if (isTransitionActive && !cutGameViewportTransition) {
        dimsMatch = (width == transitionSnap.fromNativeWidth && height == transitionSnap.fromNativeHeight) ||
                    (width == transitionSnap.toNativeWidth && height == transitionSnap.toNativeHeight);

        if (!dimsMatch) {
            dimsMatch = (width == modeWidth && height == modeHeight) ||
                        (cachedMode.valid && width == cachedMode.width && height == cachedMode.height);
        }
    } else {
        dimsMatch = (width == modeWidth && height == modeHeight) ||
                    (width == lastViewportWValue && height == lastViewportHValue) ||
                    (cachedMode.valid && width == cachedMode.width && height == cachedMode.height) ||
                    (width == requestedViewportW && height == requestedViewportH) ||
                    (width == previousRequestedViewportW && height == previousRequestedViewportH) ||
                    MatchesRecentViewportHookModeSize(hookCache, static_cast<int>(width), static_cast<int>(height));

        if (isTransitionActive && !dimsMatch) {
            dimsMatch = (width == transitionSnap.toNativeWidth && height == transitionSnap.toNativeHeight);
        }
    }

    if (!posValid || !dimsMatch) {
        /*Log("Returning because viewport parameters don't match mode (x=" + std::to_string(x) + ", y=" + std::to_string(y) +
            ", width=" + std::to_string(width) + ", height=" + std::to_string(height) +
            "), lastViewportW=" + std::to_string(lastViewportWValue) + ", lastViewportH=" + std::to_string(lastViewportHValue) +
            ", requestedViewportW=" + std::to_string(requestedViewportW) + ", requestedViewportH=" + std::to_string(requestedViewportH) +
            ", previousRequestedViewportW=" + std::to_string(previousRequestedViewportW) +
            ", previousRequestedViewportH=" + std::to_string(previousRequestedViewportH) +
            ", cachedModeWidth=" + std::to_string(cachedMode.width) + ", cachedModeHeight=" + std::to_string(cachedMode.height) +
            ", modeWidth=" + std::to_string(modeWidth) + ", modeHeight=" + std::to_string(modeHeight) +
            ", recentModeCount=" + std::to_string(hookCache.recentModeCount) + ")");*/
        return next(x, y, width, height);
    }

    GLint drawFBO = 0;

    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFBO);

    GLint boundTexture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
    if (!IsMinecraftPresentViewport(g_gameVersion, static_cast<unsigned int>(drawFBO), static_cast<unsigned int>(boundTexture))) {
        return next(x, y, width, height);
    }

    if (!g_showGui.load(std::memory_order_acquire)) {
        // Track the latest verified in-game viewport only while the settings GUI is closed.
        // GUI rendering can issue its own viewport calls, and carrying those sizes into
        // post-close mouse translation can desync cursor mapping from the game surface.
        PublishLatestGameViewportSize(static_cast<int>(width), static_cast<int>(height));
    }

    const int screenW = GetCachedWindowWidth();
    const int screenH = GetCachedWindowHeight();
    if (screenW <= 0 || screenH <= 0) {
        return next(x, y, width, height);
    }

    bool useAnimatedDimensions = transitionSnap.active && !cutGameViewportTransition;
    int animatedX = transitionSnap.currentX;
    int animatedY = transitionSnap.currentY;
    int animatedWidth = transitionSnap.currentWidth;
    int animatedHeight = transitionSnap.currentHeight;
    int targetX = transitionSnap.toX;
    int targetY = transitionSnap.toY;
    int targetWidth = transitionSnap.toWidth;
    int targetHeight = transitionSnap.toHeight;

    if (useAnimatedDimensions) {
        bool shouldSkipAnimation = hideAnimationsInGame;

        if (shouldSkipAnimation) {
            stretchX = targetX;
            stretchY = targetY;
            stretchWidth = targetWidth;
            stretchHeight = targetHeight;
        } else {
            stretchX = animatedX;
            stretchY = animatedY;
            stretchWidth = animatedWidth;
            stretchHeight = animatedHeight;
        }
    } else {
        if (!stretchEnabled) {
            stretchX = GetCenteredAxisOffset(screenW, modeWidth);
            stretchY = GetCenteredAxisOffset(screenH, modeHeight);
            stretchWidth = modeWidth;
            stretchHeight = modeHeight;
        }
    }

    // Convert Y coordinate from Windows screen space (top-left origin) to OpenGL viewport space (bottom-left origin)
    int stretchY_gl = screenH - stretchY - stretchHeight;
    /*Log("Applying viewport hook with parameters: x=" + std::to_string(stretchX) + ", y=" + std::to_string(stretchY_gl) +
        ", width=" + std::to_string(stretchWidth) + ", height=" + std::to_string(stretchHeight) +
        ", modeWidth=" + std::to_string(modeWidth) + ", modeHeight=" + std::to_string(modeHeight) +
        ", screenW=" + std::to_string(screenW) + ", screenH=" + std::to_string(screenH) +
        (useAnimatedDimensions ? ", animated" : ""));*/

    g_pendingViewportRestore.active = true;
    g_pendingViewportRestore.sequence = hookSequence;
    g_pendingViewportRestore.x = x;
    g_pendingViewportRestore.y = y;
    g_pendingViewportRestore.width = width;
    g_pendingViewportRestore.height = height;

    return next(stretchX, stretchY_gl, stretchWidth, stretchHeight);
}

void TrackNamedFramebufferTextureAttachment(GLenum attachment, GLuint texture) {
    if (attachment != GL_COLOR_ATTACHMENT0) {
        return;
    }

    const unsigned long lastSwapThreadId = g_lastSwapBuffersThreadId.load(std::memory_order_acquire);
    if (lastSwapThreadId != 0 && platform::GetOwnThreadId() != lastSwapThreadId) {
        return;
    }

    g_lastTrackedGameFramebufferTextureId.store(texture != 0 ? texture : UINT_MAX, std::memory_order_release);
}

static inline void TrackCurrentReadFramebufferColorAttachmentTexture() {
    const unsigned long lastSwapThreadId = g_lastSwapBuffersThreadId.load(std::memory_order_acquire);
    if (lastSwapThreadId != 0 && platform::GetOwnThreadId() != lastSwapThreadId) {
        return;
    }

    GLint attachmentType = GL_NONE;
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,
                                          GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,
                                          &attachmentType);
    if (attachmentType != GL_TEXTURE) {
        g_lastTrackedGameFramebufferTextureId.store(UINT_MAX, std::memory_order_release);
        return;
    }

    GLint attachmentName = 0;
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER,
                                          GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,
                                          &attachmentName);
    g_lastTrackedGameFramebufferTextureId.store(attachmentName > 0 ? static_cast<GLuint>(attachmentName) : UINT_MAX,
                                                std::memory_order_release);
}

// Minecraft presents with a blit to the window since 1.21.2. From 1.21.5 on it uses glBlitNamedFramebuffer when the
// driver has direct state access, and glBlitFramebuffer otherwise.
static bool ShouldRetargetMinecraftBlitFramebuffer(GLint readFBO, GLint drawFBO) {
    return drawFBO == 0 && readFBO != 0 && g_gameVersion >= GameVersion(1, 21, 2);
}

// Earlier versions draw the frame as a quad, which the viewport hook places. Newer Sodium (seen in 0.5.13 and 0.8.15)
// replaces that draw with a full-size color copy, so no viewport call is made.
static bool IsModdedMinecraftPresentBlit(GLint readFBO, GLint drawFBO, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0,
                                         GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask) {
    return drawFBO == 0 && readFBO != 0 && IsResolutionChangeSupported(g_gameVersion) && g_gameVersion < GameVersion(1, 21, 2) &&
           mask == GL_COLOR_BUFFER_BIT && srcX0 == 0 && srcY0 == 0 && srcX1 > 0 && srcY1 > 0 && dstX0 == 0 && dstY0 == 0 &&
           dstX1 == srcX1 && dstY1 == srcY1;
}

static bool GetNamedFramebufferColorAttachmentSize(GLuint framebuffer, int& outWidth, int& outHeight);

// Minecraft 26.2+ presents its main target with source rectangles clamped to the
// physical window: 26.2 copies the window-sized corner, 26.3 copies
// min(window, texture) per axis. Once Toolscreen has resized that target to the
// mode, sample all of it so the mode-sized frame is scaled into its presentation
// rectangle instead of being cropped.
static void ExpandMinecraftPresentSourceRect(GLuint readFramebuffer, GLint& srcX0, GLint& srcY0, GLint& srcX1, GLint& srcY1) {
    if (!IsMinecraft26_2FinalOrNewer(g_gameVersion)) return;
    if (srcX0 != 0 || srcY0 != 0 || srcX1 <= 0 || srcY1 <= 0) return;
    int attachmentWidth = 0;
    int attachmentHeight = 0;
    if (GetNamedFramebufferColorAttachmentSize(readFramebuffer, attachmentWidth, attachmentHeight)) {
        srcX1 = attachmentWidth;
        srcY1 = attachmentHeight;
    }
}

// The same without direct state access. It only knows the framebuffer that is bound for reading, which is the one a plain
// glBlitFramebuffer reads from.
static bool GetReadFramebufferColorAttachmentSize(GLuint framebuffer, int& outWidth, int& outHeight) {
    GLint readFramebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    if (framebuffer == 0 || static_cast<GLuint>(readFramebuffer) != framebuffer) { return false; }

    const auto getAttachment = [](GLenum name) {
        GLint value = 0;
        glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, name, &value);
        return value;
    };
    if (getAttachment(GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE) != GL_TEXTURE) { return false; }
    const GLint attachmentName = getAttachment(GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME);
    if (attachmentName <= 0) { return false; }
    const GLint attachmentLevel = getAttachment(GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL);

    GLint previousTexture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    BindTextureDirect(GL_TEXTURE_2D, static_cast<GLuint>(attachmentName));
    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, attachmentLevel, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, attachmentLevel, GL_TEXTURE_HEIGHT, &textureHeight);
    BindTextureDirect(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    if (textureWidth <= 0 || textureHeight <= 0) { return false; }

    outWidth = textureWidth;
    outHeight = textureHeight;
    return true;
}

// Queried every call: Minecraft 26.x deletes and recreates its main target on
// resize, and drivers commonly hand the new texture the old name, so a cache
// keyed on the texture name returns the previous size after a mode switch.
static bool GetNamedFramebufferColorAttachmentSize(GLuint framebuffer, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;
    // Minecraft falls back to bind+glBlitFramebuffer without ARB_direct_state_access.
    if (!glGetNamedFramebufferAttachmentParameteriv || !glGetTextureLevelParameteriv) {
        return GetReadFramebufferColorAttachmentSize(framebuffer, outWidth, outHeight);
    }

    GLint attachmentName = 0;
    glGetNamedFramebufferAttachmentParameteriv(framebuffer, GL_COLOR_ATTACHMENT0,
                                                GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &attachmentName);
    if (attachmentName <= 0) { return false; }

    GLint attachmentType = GL_NONE;
    glGetNamedFramebufferAttachmentParameteriv(framebuffer, GL_COLOR_ATTACHMENT0,
                                                GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &attachmentType);
    if (attachmentType != GL_TEXTURE) { return false; }

    GLint attachmentLevel = 0;
    glGetNamedFramebufferAttachmentParameteriv(framebuffer, GL_COLOR_ATTACHMENT0,
                                                GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &attachmentLevel);

    GLint textureWidth = 0;
    GLint textureHeight = 0;
    glGetTextureLevelParameteriv(static_cast<GLuint>(attachmentName), attachmentLevel, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTextureLevelParameteriv(static_cast<GLuint>(attachmentName), attachmentLevel, GL_TEXTURE_HEIGHT, &textureHeight);
    if (textureWidth <= 0 || textureHeight <= 0) { return false; }

    outWidth = textureWidth;
    outHeight = textureHeight;
    return true;
}

void OnGameBlitFramebuffer(GlBlitFramebufferFn next,
                           GLint srcX0,
                           GLint srcY0,
                           GLint srcX1,
                           GLint srcY1,
                           GLint dstX0,
                           GLint dstY0,
                           GLint dstX1,
                           GLint dstY1,
                           GLbitfield mask,
                           GLenum filter) {
    if (!next) {
        return;
    }

    GLint readFBO = 0;
    GLint drawFBO = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFBO);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFBO);

    const bool moddedPresent =
        IsModdedMinecraftPresentBlit(readFBO, drawFBO, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask);
    if (moddedPresent && !g_showGui.load(std::memory_order_acquire)) {
        // The viewport hook does this for the versions' own draw; mouse positions are translated with it.
        PublishLatestGameViewportSize(srcX1, srcY1);
    }

    if (moddedPresent || ShouldRetargetMinecraftBlitFramebuffer(readFBO, drawFBO)) {
        if ((mask & GL_COLOR_BUFFER_BIT) != 0) {
            TrackCurrentReadFramebufferColorAttachmentTexture();
        }

        int resolvedDstX0 = 0;
        int resolvedDstY0 = 0;
        int resolvedDstX1 = 0;
        int resolvedDstY1 = 0;
        if (ResolvePresentedGameBlitRect(resolvedDstX0, resolvedDstY0, resolvedDstX1, resolvedDstY1)) {
            ExpandMinecraftPresentSourceRect(static_cast<GLuint>(readFBO), srcX0, srcY0, srcX1, srcY1);
            // Sodium asks for linear, which has no effect at its 1:1 size. The draw it replaces scales with nearest.
            if (moddedPresent) { filter = GL_NEAREST; }
            next(srcX0, srcY0, srcX1, srcY1, resolvedDstX0, resolvedDstY0, resolvedDstX1, resolvedDstY1, mask, filter);
            return;
        }
    }

    if (platform::gl_capture::RedirectBlit(readFBO, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter)) {
        return;
    }

    next(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

static bool ResolvePresentedGameViewportGeometry(int& outModeWidth,
                                                 int& outModeHeight,
                                                 bool& outStretchEnabled,
                                                 int& outStretchX,
                                                 int& outStretchY,
                                                 int& outStretchWidth,
                                                 int& outStretchHeight) {
    const ViewportTransitionGeometry transitionSnap = GetViewportTransitionGeometry();
    bool hideAnimationsInGame = false;
    if (transitionSnap.active) {
        auto hookConfigSnap = GetConfigSnapshot();
        hideAnimationsInGame = hookConfigSnap ? hookConfigSnap->hideAnimationsInGame : g_config.hideAnimationsInGame;
    }
    const bool cutGameViewportTransition = transitionSnap.active && hideAnimationsInGame;
    const CachedModeViewport& cachedMode = g_viewportModeCache[g_viewportModeCacheIndex.load(std::memory_order_acquire)];
    int modeWidth = 0;
    int modeHeight = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchWidth = 0;
    int stretchHeight = 0;

    if (transitionSnap.active && !cutGameViewportTransition) {
        modeWidth = transitionSnap.toNativeWidth;
        modeHeight = transitionSnap.toNativeHeight;
        stretchEnabled = true;
        stretchX = transitionSnap.toX;
        stretchY = transitionSnap.toY;
        stretchWidth = transitionSnap.toWidth;
        stretchHeight = transitionSnap.toHeight;
    } else if (GetLatestViewportForHook(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        // Use live, recalculated dimensions so WM_SIZE-driven relative/expression updates
        // are reflected immediately even before the periodic viewport cache refresh.
    } else if (cachedMode.valid) {
        modeWidth = cachedMode.width;
        modeHeight = cachedMode.height;
        stretchEnabled = cachedMode.stretchEnabled;
        stretchX = cachedMode.stretchX;
        stretchY = cachedMode.stretchY;
        stretchWidth = cachedMode.stretchWidth;
        stretchHeight = cachedMode.stretchHeight;
    } else {
        return false;
    }

    const int screenW = GetCachedWindowWidth();
    const int screenH = GetCachedWindowHeight();
    if (screenW <= 0 || screenH <= 0) { return false; }

    if (transitionSnap.active && !cutGameViewportTransition) {
        if (hideAnimationsInGame) {
            stretchX = transitionSnap.toX;
            stretchY = transitionSnap.toY;
            stretchWidth = transitionSnap.toWidth;
            stretchHeight = transitionSnap.toHeight;
        } else {
            stretchX = transitionSnap.currentX;
            stretchY = transitionSnap.currentY;
            stretchWidth = transitionSnap.currentWidth;
            stretchHeight = transitionSnap.currentHeight;
        }
    } else if (!stretchEnabled) {
        stretchX = GetCenteredAxisOffset(screenW, modeWidth);
        stretchY = GetCenteredAxisOffset(screenH, modeHeight);
        stretchWidth = modeWidth;
        stretchHeight = modeHeight;
    }

    outModeWidth = modeWidth;
    outModeHeight = modeHeight;
    outStretchEnabled = stretchEnabled;
    outStretchX = stretchX;
    outStretchY = stretchY;
    outStretchWidth = stretchWidth;
    outStretchHeight = stretchHeight;

    return true;
}

bool ResolvePresentedGameViewport(ModeViewportInfo& outViewport) {
    int modeWidth = 0;
    int modeHeight = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchWidth = 0;
    int stretchHeight = 0;

    if (!ResolvePresentedGameViewportGeometry(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        return false;
    }

    outViewport.valid = true;
    outViewport.x = 0;
    outViewport.y = 0;
    outViewport.width = modeWidth;
    outViewport.height = modeHeight;
    outViewport.stretchEnabled = stretchEnabled;
    outViewport.stretchX = stretchX;
    outViewport.stretchY = stretchY;
    outViewport.stretchWidth = stretchWidth;
    outViewport.stretchHeight = stretchHeight;
    return true;
}

bool GetLatestGameViewportSize(int& outWidth, int& outHeight) {
    if (g_showGui.load(std::memory_order_acquire)) {
        outWidth = 0;
        outHeight = 0;
        return false;
    }

    int width = 0;
    int height = 0;
    UnpackViewportSize(lastViewportSize.load(std::memory_order_acquire), width, height);
    if (width <= 0 || height <= 0) {
        outWidth = 0;
        outHeight = 0;
        return false;
    }

    outWidth = width;
    outHeight = height;
    return true;
}

void PublishLatestGameViewportSize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    lastViewportSize.store(PackViewportSize(width, height), std::memory_order_release);
}

void InvalidateLatestGameViewportSize() {
    lastViewportSize.store(0, std::memory_order_release);
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void SetLatestGameViewportSizeForTests(int width, int height) {
    const int safeWidth = (std::max)(0, width);
    const int safeHeight = (std::max)(0, height);
    lastViewportSize.store(PackViewportSize(safeWidth, safeHeight), std::memory_order_release);
}
#endif

bool ResolvePresentedGameBlitRect(int& outDstX0, int& outDstY0, int& outDstX1, int& outDstY1) {
    int modeWidth = 0;
    int modeHeight = 0;
    bool stretchEnabled = false;
    int stretchX = 0;
    int stretchY = 0;
    int stretchWidth = 0;
    int stretchHeight = 0;

    if (!ResolvePresentedGameViewportGeometry(modeWidth, modeHeight, stretchEnabled, stretchX, stretchY, stretchWidth, stretchHeight)) {
        return false;
    }

    const int screenH = GetCachedWindowHeight();
    if (screenH <= 0) { return false; }

    outDstX0 = stretchX;
    outDstY0 = screenH - stretchY - stretchHeight;
    outDstX1 = stretchX + stretchWidth;
    outDstY1 = screenH - stretchY;
    return true;
}

void OnGameBlitNamedFramebuffer(GlBlitNamedFramebufferFn next, GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0,
                                GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {
    const bool use26_2Path = IsMinecraft26_2FinalOrNewer(g_gameVersion);
    const bool shouldBypass = use26_2Path ?
        !ShouldRetargetMinecraftBlitFramebuffer(static_cast<GLint>(readFramebuffer), static_cast<GLint>(drawFramebuffer)) :
        drawFramebuffer != 0;
    if (shouldBypass) {
        return next(readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
    }

    int resolvedDstX0 = 0;
    int resolvedDstY0 = 0;
    int resolvedDstX1 = 0;
    int resolvedDstY1 = 0;
    if (ResolvePresentedGameBlitRect(resolvedDstX0, resolvedDstY0, resolvedDstX1, resolvedDstY1)) {
        ExpandMinecraftPresentSourceRect(readFramebuffer, srcX0, srcY0, srcX1, srcY1);
        return next(readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, resolvedDstX0, resolvedDstY0, resolvedDstX1,
                    resolvedDstY1, mask, filter);
    }

    return next(readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}
