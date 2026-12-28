#include "obs_publish.h"
#include "gui/gui.h"
#include "platform/gl_capture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <array>
#include <mutex>

std::atomic<bool> g_obsOverrideEnabled{ false };
std::atomic<GLuint> g_obsOverrideTexture{ 0 };
std::atomic<int> g_obsOverrideWidth{ 0 };
std::atomic<int> g_obsOverrideHeight{ 0 };

static std::mutex g_obsOverrideSyncMutex;
static GLsync g_obsOverrideProducerFence = nullptr;
static constexpr size_t OBS_OVERRIDE_FENCE_DELETION_DELAY = 64;
static std::array<GLsync, OBS_OVERRIDE_FENCE_DELETION_DELAY> g_obsOverrideProducerFencesToDelete{};
static size_t g_obsOverrideProducerFenceDeleteIndex = 0;

struct ObsOverrideConsumerFence {
    GLuint texture = 0;
    GLsync fence = nullptr;
};

static constexpr size_t OBS_OVERRIDE_CONSUMER_FENCE_COUNT = 8;
static std::array<ObsOverrideConsumerFence, OBS_OVERRIDE_CONSUMER_FENCE_COUNT> g_obsOverrideConsumerFences{};

static std::atomic<uint64_t> g_obsLastGameCaptureSampleTickUs{ 0 };
static std::atomic<uint64_t> g_obsSmoothedGameCaptureIntervalUs{ 0 };

static constexpr int OBS_TARGET_DEFAULT_FPS = 60;
static constexpr int OBS_TARGET_MIN_FPS = 15;
static constexpr int OBS_TARGET_MAX_FPS = 360;
static constexpr int OBS_TARGET_HEADROOM_FPS = 1;
static constexpr int OBS_LIMITED_TARGET_MIN_FPS = 60;
static constexpr uint64_t OBS_TARGET_MIN_INTERVAL_US = 1000;
static constexpr uint64_t OBS_TARGET_STALE_TIMEOUT_US = 2ull * 1000ull * 1000ull;

static uint64_t GetObsSteadyNowUs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

static int ClampObsTargetFramerateValue(int value) {
    if (value < OBS_TARGET_MIN_FPS) { return OBS_TARGET_MIN_FPS; }
    if (value > OBS_TARGET_MAX_FPS) { return OBS_TARGET_MAX_FPS; }
    return value;
}

static int RoundUpToNearestFive(int value) {
    return ((value + 4) / 5) * 5;
}

static bool ShouldLimitObsCaptureFramerate() {
    auto cfgSnapshot = GetConfigSnapshot();
    if (!cfgSnapshot) { return ConfigDefaults::CONFIG_LIMIT_CAPTURE_FRAMERATE; }
    return cfgSnapshot->limitCaptureFramerate;
}

static uint64_t BlendObsGameCaptureIntervalUs(uint64_t currentUs, uint64_t newUs) {
    if (currentUs == 0) { return newUs; }
    return ((currentUs * 3ull) + newUs) / 4ull;
}

void RecordObsGameCaptureSample() {
    const uint64_t nowUs = GetObsSteadyNowUs();
    const uint64_t previousUs = g_obsLastGameCaptureSampleTickUs.exchange(nowUs, std::memory_order_acq_rel);
    if (previousUs == 0 || nowUs <= previousUs) { return; }

    const uint64_t intervalUs = nowUs - previousUs;
    if (intervalUs < OBS_TARGET_MIN_INTERVAL_US) { return; }
    if (intervalUs >= OBS_TARGET_STALE_TIMEOUT_US) {
        g_obsSmoothedGameCaptureIntervalUs.store(0, std::memory_order_release);
        return;
    }

    uint64_t expectedUs = g_obsSmoothedGameCaptureIntervalUs.load(std::memory_order_acquire);
    for (;;) {
        const uint64_t desiredUs = BlendObsGameCaptureIntervalUs(expectedUs, intervalUs);
        if (g_obsSmoothedGameCaptureIntervalUs.compare_exchange_weak(expectedUs, desiredUs, std::memory_order_acq_rel,
                                                                     std::memory_order_acquire)) {
            return;
        }
    }
}

static int CalculateObsTargetFramerate(uint64_t intervalUs) {
    if (intervalUs == 0) { return OBS_TARGET_DEFAULT_FPS; }

    const double sampledFps = 1000000.0 / static_cast<double>(intervalUs);
    const int fpsWithHeadroom = static_cast<int>(std::ceil(sampledFps + static_cast<double>(OBS_TARGET_HEADROOM_FPS)));
    return ClampObsTargetFramerateValue(RoundUpToNearestFive(fpsWithHeadroom));
}

static int ApplyObsCaptureFramerateLimit(int targetFramerate) {
    if (!ShouldLimitObsCaptureFramerate()) { return targetFramerate; }

    const int halvedFramerate = RoundUpToNearestFive(static_cast<int>(std::ceil(static_cast<double>(targetFramerate) * 0.5)));
    return ClampObsTargetFramerateValue((std::max)(OBS_LIMITED_TARGET_MIN_FPS, halvedFramerate));
}

static void RetireObsOverrideProducerFenceLocked(GLsync fence) {
    if (!fence) { return; }

    GLsync& delayedFence = g_obsOverrideProducerFencesToDelete[g_obsOverrideProducerFenceDeleteIndex];
    if (delayedFence && glIsSync(delayedFence)) { glDeleteSync(delayedFence); }
    delayedFence = fence;
    g_obsOverrideProducerFenceDeleteIndex =
        (g_obsOverrideProducerFenceDeleteIndex + 1) % OBS_OVERRIDE_FENCE_DELETION_DELAY;
}

static GLsync TakeObsOverrideConsumerFence(GLuint texture) {
    if (texture == 0) { return nullptr; }

    std::lock_guard<std::mutex> lock(g_obsOverrideSyncMutex);
    for (auto& entry : g_obsOverrideConsumerFences) {
        if (entry.texture == texture) {
            GLsync fence = entry.fence;
            entry.texture = 0;
            entry.fence = nullptr;
            return fence;
        }
    }
    return nullptr;
}

void PublishObsOverrideConsumerFence(GLuint texture) {
    if (texture == 0) { return; }

    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!fence) { return; }
    // The producer may be on another context and must be able to see the
    // fence before it considers this texture available for reuse.
    glFlush();

    std::lock_guard<std::mutex> lock(g_obsOverrideSyncMutex);
    ObsOverrideConsumerFence* freeEntry = nullptr;
    for (auto& entry : g_obsOverrideConsumerFences) {
        if (entry.texture == texture) {
            // A later fence in this context also covers the earlier sample.
            if (entry.fence && glIsSync(entry.fence)) { glDeleteSync(entry.fence); }
            entry.fence = fence;
            return;
        }
        if (!freeEntry && entry.texture == 0) { freeEntry = &entry; }
    }

    if (freeEntry) {
        freeEntry->texture = texture;
        freeEntry->fence = fence;
        return;
    }

    // This should only be reachable after a resize/reinitialization churn.
    // Keep the newest fence rather than leaking it.
    if (glIsSync(fence)) { glDeleteSync(fence); }
}

void WaitForObsOverrideTextureConsumer(GLuint texture) {
    GLsync fence = TakeObsOverrideConsumerFence(texture);
    if (!fence) { return; }

    if (glIsSync(fence)) { glWaitSync(fence, 0, GL_TIMEOUT_IGNORED); }
    if (glIsSync(fence)) { glDeleteSync(fence); }
}

int GetObsTargetFramerate() {
    const uint64_t lastSampleUs = g_obsLastGameCaptureSampleTickUs.load(std::memory_order_acquire);
    const uint64_t smoothedIntervalUs = g_obsSmoothedGameCaptureIntervalUs.load(std::memory_order_acquire);
    if (lastSampleUs == 0 || smoothedIntervalUs == 0) { return ApplyObsCaptureFramerateLimit(OBS_TARGET_DEFAULT_FPS); }

    const uint64_t nowUs = GetObsSteadyNowUs();
    if (nowUs > lastSampleUs && (nowUs - lastSampleUs) >= OBS_TARGET_STALE_TIMEOUT_US) {
        return ApplyObsCaptureFramerateLimit(OBS_TARGET_DEFAULT_FPS);
    }

    return ApplyObsCaptureFramerateLimit(CalculateObsTargetFramerate(smoothedIntervalUs));
}

bool GetPublishedObsTexture(PublishedObsTexture& published) {
    published = {};

    std::lock_guard<std::mutex> lock(g_obsOverrideSyncMutex);
    const GLuint overrideTexture = g_obsOverrideTexture.load(std::memory_order_acquire);
    if (overrideTexture != 0) {
        published.width = g_obsOverrideWidth.load(std::memory_order_acquire);
        published.height = g_obsOverrideHeight.load(std::memory_order_acquire);
        published.producerFence = g_obsOverrideProducerFence;
        published.texture = overrideTexture;
        return true;
    }

    return false;
}

void SetObsOverrideTexture(GLuint texture, int width, int height) {
    GLsync producerFence = nullptr;
    if (texture != 0 && width > 0 && height > 0) {
        producerFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        // Make both the texture writes and the fence visible to a capture
        // context before publishing the new texture pointer.
        glFlush();
    }

    std::lock_guard<std::mutex> lock(g_obsOverrideSyncMutex);
    RetireObsOverrideProducerFenceLocked(g_obsOverrideProducerFence);
    g_obsOverrideProducerFence = producerFence;
    g_obsOverrideTexture.store(texture, std::memory_order_release);
    g_obsOverrideWidth.store(width, std::memory_order_release);
    g_obsOverrideHeight.store(height, std::memory_order_release);
    g_obsOverrideEnabled.store(true, std::memory_order_release);
}

void ClearObsOverride() {
    g_obsOverrideEnabled.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_obsOverrideSyncMutex);
    RetireObsOverrideProducerFenceLocked(g_obsOverrideProducerFence);
    g_obsOverrideProducerFence = nullptr;
    g_obsOverrideTexture.store(0, std::memory_order_release);
    g_obsOverrideWidth.store(0, std::memory_order_release);
    g_obsOverrideHeight.store(0, std::memory_order_release);
    platform::gl_capture::ForgetAttachedTexture();
}

void EnableObsOverride() {
    g_obsOverrideEnabled.store(true, std::memory_order_release);
}
