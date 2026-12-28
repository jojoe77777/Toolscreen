#include "virtual_camera.h"
#include "common/i18n.h"
#include "common/utils.h"
#include "platform/game_window.h"
#include "platform/timing.h"
#include "platform/virtual_camera_output.h"
#include "render/render.h"
#include "render/render_backend.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

extern Config g_config;


std::atomic<bool> g_virtualCameraActive{ false };

static std::mutex g_vcMutex;
static std::atomic<const char*> g_vcErrorKey{ nullptr }; // translation key of the last start failure
static std::atomic<int64_t> g_vcLastCaptureTick{ 0 }; // steady_clock, ns
static std::atomic<int> g_vcForcedCaptureFrames{ 0 };
static uint64_t g_vcStopRequestedMs = 0; // guarded by g_vcMutex
static void (*g_vcBeforeUnmap)() = nullptr; // guarded by g_vcMutex

constexpr int kVirtualCameraDefaultFps = 60;
constexpr int kVirtualCameraLimitedFps = 30;
// Programs reading the camera poll the queue state once per frame and reopen it (new size, new mapping) only after
// they have seen it stop, so a restart waits this long.
constexpr uint64_t kVirtualCameraRestartDelayMs = 500;
constexpr int kVirtualCameraForcedFramesAfterReinit = 6;

struct VirtualCameraState {
    bool open = false;
    uint8_t* frame[3] = { nullptr, nullptr, nullptr };
    uint32_t writeIndex = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t capacityWidth = 0;
    uint32_t capacityHeight = 0;
    uint32_t frameCapacityBytes = 0;
    uint64_t interval = 10000000ULL / kVirtualCameraDefaultFps;
    bool active = false;
    bool stopPending = false;
    uint64_t generation = 0;
    uint32_t gpuLeaseCount = 0;
    bool gpuSlotReserved[3] = { false, false, false };
};

static VirtualCameraState g_vcState;

static void ForceVirtualCameraCaptureFrames(int frameCount);
static void FinalizeVirtualCameraStopLocked();

static void SetVirtualCameraError(const char* key, const std::string& logText) {
    g_vcErrorKey.store(key, std::memory_order_release);
    Log("Virtual Camera: " + logText);
}

// Helper to clamp int to byte range (avoids Windows min/max macro conflict)
static inline uint8_t clampToByte(int32_t val) {
    if (val < 0) return 0;
    if (val > 255) return 255;
    return static_cast<uint8_t>(val);
}

enum class VirtualCameraColorSpaceMode {
    Bt601,
    Bt709,
};

static VirtualCameraColorSpaceMode GetVirtualCameraColorSpaceMode(uint32_t width, uint32_t height) {
    return (width >= 1280 || height > 576) ? VirtualCameraColorSpaceMode::Bt709 : VirtualCameraColorSpaceMode::Bt601;
}

static int GetVirtualCameraTargetFps() {
    auto cfgSnapshot = GetConfigSnapshot();
    if (cfgSnapshot && cfgSnapshot->limitCaptureFramerate) {
        return kVirtualCameraLimitedFps;
    }
    return kVirtualCameraDefaultFps;
}

static uint64_t GetVirtualCameraInterval100ns(int fps) {
    if (fps <= 0) { return 10000000ULL / kVirtualCameraDefaultFps; }
    return 10000000ULL / static_cast<uint64_t>(fps);
}

static int64_t GetVirtualCameraMinTicks() {
    const int targetFps = GetVirtualCameraTargetFps();
    if (targetFps <= 0) { return 0; }
    return 1000000000LL / targetFps;
}

static void SyncVirtualCameraIntervalLocked() {
    const uint64_t targetInterval = GetVirtualCameraInterval100ns(GetVirtualCameraTargetFps());
    if (g_vcState.interval == targetInterval) { return; }

    g_vcState.interval = targetInterval;
    if (g_vcState.open) {
        platform::virtual_camera::SetInterval(targetInterval);
    }
}


void RequestVirtualCameraRecoveryFrames() {
    std::lock_guard<std::mutex> lock(g_vcMutex);
    g_vcLastCaptureTick.store(0, std::memory_order_release);
    ForceVirtualCameraCaptureFrames(kVirtualCameraForcedFramesAfterReinit);
}

static void ResolveVirtualCameraMonitorSize(int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;

    if (!GetMonitorSizeForWindow(platform::GetGameWindow(), outWidth, outHeight) || outWidth <= 0 || outHeight <= 0) {
        platform::GetMainDisplaySize(outWidth, outHeight);
    }

    if (outWidth < 2) { outWidth = 2; }
    if (outHeight < 2) { outHeight = 2; }
    if ((outWidth & 1) != 0) { --outWidth; }
    if ((outHeight & 1) != 0) { --outHeight; }
}

static uint32_t ResolveVirtualCameraDimension(int configuredValue, int monitorExtent) {
    int resolved = configuredValue;
    if (resolved <= 0) { resolved = monitorExtent; }
    if (monitorExtent > 0) { resolved = (std::min)(resolved, monitorExtent); }
    if (resolved < 2) { resolved = 2; }
    if ((resolved & 1) != 0) { --resolved; }
    return static_cast<uint32_t>(resolved);
}

static void ResolveVirtualCameraAllocationSize(uint32_t requestedWidth,
                                               uint32_t requestedHeight,
                                               uint32_t& outAllocWidth,
                                               uint32_t& outAllocHeight) {
    int screenWidth = 0;
    int screenHeight = 0;
    platform::GetMainDisplaySize(screenWidth, screenHeight);
    if (screenWidth < 2) { screenWidth = 2; }
    if (screenHeight < 2) { screenHeight = 2; }

    outAllocWidth = (std::max)(requestedWidth, static_cast<uint32_t>(screenWidth));
    outAllocHeight = (std::max)(requestedHeight, static_cast<uint32_t>(screenHeight));
    if ((outAllocWidth & 1U) != 0) { --outAllocWidth; }
    if ((outAllocHeight & 1U) != 0) { --outAllocHeight; }
}

static void ForceVirtualCameraCaptureFrames(int frameCount) {
    if (frameCount <= 0) { return; }

    int observed = g_vcForcedCaptureFrames.load(std::memory_order_relaxed);
    while (observed < frameCount &&
           !g_vcForcedCaptureFrames.compare_exchange_weak(observed, frameCount, std::memory_order_acq_rel,
                                                         std::memory_order_relaxed)) {}
}

static void FillVirtualCameraFrameBlack(uint8_t* frameData, uint32_t width, uint32_t height, uint32_t frameCapacityBytes) {
    if (!frameData || width < 2 || height < 2) { return; }

    const uint32_t yPlaneSize = width * height;
    const uint32_t uvPlaneSize = yPlaneSize / 2;
    const uint32_t requiredFrameBytes = yPlaneSize + uvPlaneSize;
    if (requiredFrameBytes > frameCapacityBytes) { return; }

    memset(frameData, 0, frameCapacityBytes);
    memset(frameData, 16, yPlaneSize);
    memset(frameData + yPlaneSize, 128, uvPlaneSize);
}

static void PublishBlankVirtualCameraFrameLocked(uint32_t width, uint32_t height) {
    if (!g_vcState.active || !g_vcState.open || width < 2 || height < 2) { return; }

    const uint32_t requiredFrameBytes = width * height * 3 / 2;
    if (requiredFrameBytes > g_vcState.frameCapacityBytes) { return; }

    if (g_vcState.frame[0]) {
        FillVirtualCameraFrameBlack(g_vcState.frame[0], width, height, g_vcState.frameCapacityBytes);
    }

    platform::virtual_camera::Publish(0, 0, 0);
}

// Single pass: computes Y for every pixel and UV for every 2x2 block simultaneously
static void ConvertRGBAtoNV12(const uint8_t* __restrict rgba, uint8_t* __restrict nv12, uint32_t width, uint32_t height) {
    const uint32_t yPlaneSize = width * height;
    uint8_t* __restrict yPlane = nv12;
    uint8_t* __restrict uvPlane = nv12 + yPlaneSize;
    const uint32_t stride = width * 4;
    const VirtualCameraColorSpaceMode colorSpaceMode = GetVirtualCameraColorSpaceMode(width, height);

    const int32_t yR = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? 47 : 66;
    const int32_t yG = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? 157 : 129;
    const int32_t yB = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? 16 : 25;
    const int32_t uR = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? -26 : -38;
    const int32_t uG = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? -87 : -74;
    const int32_t uB = 112;
    const int32_t vR = 112;
    const int32_t vG = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? -102 : -94;
    const int32_t vB = colorSpaceMode == VirtualCameraColorSpaceMode::Bt709 ? -10 : -18;

    for (uint32_t y = 0; y < height; y += 2) {
        const uint8_t* __restrict srcRow0 = rgba + (height - 1 - y) * stride;
        const uint8_t* __restrict srcRow1 = rgba + (height - 2 - y) * stride;
        uint8_t* __restrict yRow0 = yPlane + y * width;
        uint8_t* __restrict yRow1 = yPlane + (y + 1) * width;
        uint8_t* __restrict uvRow = uvPlane + (y / 2) * width;

        for (uint32_t x = 0; x < width; x += 2) {
            // Load 2x2 block of RGBA pixels
            const uint8_t* p00 = srcRow0 + x * 4;
            const uint8_t* p10 = srcRow0 + (x + 1) * 4;
            const uint8_t* p01 = srcRow1 + x * 4;
            const uint8_t* p11 = srcRow1 + (x + 1) * 4;

            int32_t y00 = ((yR * p00[0] + yG * p00[1] + yB * p00[2] + 128) >> 8) + 16;
            int32_t y10 = ((yR * p10[0] + yG * p10[1] + yB * p10[2] + 128) >> 8) + 16;
            int32_t y01 = ((yR * p01[0] + yG * p01[1] + yB * p01[2] + 128) >> 8) + 16;
            int32_t y11 = ((yR * p11[0] + yG * p11[1] + yB * p11[2] + 128) >> 8) + 16;

            yRow0[x] = clampToByte(y00);
            yRow0[x + 1] = clampToByte(y10);
            yRow1[x] = clampToByte(y01);
            yRow1[x + 1] = clampToByte(y11);

            // Average RGB of 2x2 block for chroma (shift right by 2 = divide by 4)
            int32_t avgR = (p00[0] + p10[0] + p01[0] + p11[0] + 2) >> 2;
            int32_t avgG = (p00[1] + p10[1] + p01[1] + p11[1] + 2) >> 2;
            int32_t avgB = (p00[2] + p10[2] + p01[2] + p11[2] + 2) >> 2;

            int32_t u = ((uR * avgR + uG * avgG + uB * avgB + 128) >> 8) + 128;
            int32_t v = ((vR * avgR + vG * avgG + vB * avgB + 128) >> 8) + 128;

            uvRow[x] = clampToByte(u);
            uvRow[x + 1] = clampToByte(v);
        }
    }
}

bool IsVirtualCameraDriverInstalled() { return platform::virtual_camera::IsInstalled(); }

bool IsVirtualCameraInUseByOBS() {
    if (g_virtualCameraActive.load(std::memory_order_acquire)) { return false; }

    return platform::virtual_camera::IsUsedByOtherProgram();
}

void GetVirtualCameraMonitorSize(uint32_t& outWidth, uint32_t& outHeight) {
    int monitorWidth = 0;
    int monitorHeight = 0;
    ResolveVirtualCameraMonitorSize(monitorWidth, monitorHeight);
    outWidth = static_cast<uint32_t>(monitorWidth);
    outHeight = static_cast<uint32_t>(monitorHeight);
}

bool GetPreferredVirtualCameraResolution(uint32_t& outWidth, uint32_t& outHeight) {
    outWidth = 0;
    outHeight = 0;

    int monitorWidth = 0;
    int monitorHeight = 0;
    ResolveVirtualCameraMonitorSize(monitorWidth, monitorHeight);

    uint32_t width = ResolveVirtualCameraDimension(0, monitorWidth);
    uint32_t height = ResolveVirtualCameraDimension(0, monitorHeight);
    if (width < 2 || height < 2) { return false; }

    outWidth = width;
    outHeight = height;
    return true;
}

bool StartVirtualCamera(uint32_t width, uint32_t height) {
    if ((width & 1U) != 0) { width -= 1; }
    if ((height & 1U) != 0) { height -= 1; }
    if (width < 2 || height < 2) {
        SetVirtualCameraError("settings.virtual.error_size", "Invalid virtual camera dimensions");
        return false;
    }

    std::lock_guard<std::mutex> lock(g_vcMutex);

    if (g_vcState.stopPending) {
        // The previous Vulkan frame is still retiring.
        g_vcErrorKey.store("settings.virtual.restarting", std::memory_order_release);
        return false;
    }
    if (g_vcState.active) { return true; }
    if (g_vcStopRequestedMs != 0 && platform::GetTickMs() - g_vcStopRequestedMs < kVirtualCameraRestartDelayMs) {
        g_vcErrorKey.store("settings.virtual.restarting", std::memory_order_release);
        return false;
    }

    if (!IsVirtualCameraDriverInstalled()) {
        SetVirtualCameraError("settings.virtual.camera_not_installed", "OBS Virtual Camera driver not installed");
        return false;
    }

    if (IsVirtualCameraInUseByOBS()) {
        SetVirtualCameraError("settings.virtual.camera_in_use", "Virtual camera is currently in use by OBS");
        return false;
    }

    const int targetFps = GetVirtualCameraTargetFps();
    g_vcState.interval = GetVirtualCameraInterval100ns(targetFps);
    g_vcLastCaptureTick.store(0, std::memory_order_release);

    uint32_t allocWidth = 0;
    uint32_t allocHeight = 0;
    ResolveVirtualCameraAllocationSize(width, height, allocWidth, allocHeight);

    platform::virtual_camera::Slots slots;
    switch (platform::virtual_camera::Open(width, height, allocWidth, allocHeight, g_vcState.interval, slots)) {
    case platform::virtual_camera::OpenResult::Opened:
        break;
    case platform::virtual_camera::OpenResult::Pending:
        g_vcErrorKey.store("settings.virtual.restarting", std::memory_order_release);
        return false;
    case platform::virtual_camera::OpenResult::TooLarge:
        g_vcErrorKey.store("settings.virtual.error_size", std::memory_order_release);
        return false;
    case platform::virtual_camera::OpenResult::NoMemory:
        g_vcErrorKey.store("settings.virtual.error_memory", std::memory_order_release);
        return false;
    case platform::virtual_camera::OpenResult::StillOpen:
        g_vcErrorKey.store("settings.virtual.error_still_open", std::memory_order_release);
        return false;
    case platform::virtual_camera::OpenResult::NoPermission:
        g_vcErrorKey.store("settings.virtual.error_permission", std::memory_order_release);
        return false;
    case platform::virtual_camera::OpenResult::Failed:
        g_vcErrorKey.store("settings.virtual.error_not_connected", std::memory_order_release);
        return false;
    }
    g_vcState.open = true;
    g_vcState.writeIndex = 0;
    std::copy(std::begin(slots.frames), std::end(slots.frames), std::begin(g_vcState.frame));

    g_vcState.width = width;
    g_vcState.height = height;
    g_vcState.capacityWidth = allocWidth;
    g_vcState.capacityHeight = allocHeight;
    g_vcState.frameCapacityBytes = static_cast<uint32_t>(slots.capacityBytes);
    g_vcState.active = true;
    g_vcState.stopPending = false;
    ++g_vcState.generation;
    if (g_vcState.generation == 0) ++g_vcState.generation;
    g_vcState.gpuLeaseCount = 0;
    std::fill(
        std::begin(g_vcState.gpuSlotReserved),
        std::end(g_vcState.gpuSlotReserved), false);
    g_virtualCameraActive.store(true, std::memory_order_release);
    g_vcErrorKey.store(nullptr, std::memory_order_release);
    for (int i = 0; i < 3; ++i) {
        FillVirtualCameraFrameBlack(g_vcState.frame[i], width, height, g_vcState.frameCapacityBytes);
    }
    PublishBlankVirtualCameraFrameLocked(width, height);
    ForceVirtualCameraCaptureFrames(kVirtualCameraForcedFramesAfterReinit);

    Log("Virtual Camera: Started at " + std::to_string(width) + "x" + std::to_string(height) + " @ " + std::to_string(targetFps) +
        "fps");
    return true;
}

static void FinalizeVirtualCameraStopLocked() {
    if (g_vcState.gpuLeaseCount != 0) return;
    if (g_vcState.open) {
        if (g_vcBeforeUnmap) { g_vcBeforeUnmap(); }
        platform::virtual_camera::Close();
        g_vcState.open = false;
    }

    for (int i = 0; i < 3; i++) {
        g_vcState.frame[i] = nullptr;
    }

    g_vcState.active = false;
    g_vcState.width = 0;
    g_vcState.height = 0;
    g_vcState.capacityWidth = 0;
    g_vcState.capacityHeight = 0;
    g_vcState.frameCapacityBytes = 0;
    g_vcState.stopPending = false;
    std::fill(
        std::begin(g_vcState.gpuSlotReserved),
        std::end(g_vcState.gpuSlotReserved), false);
    g_vcLastCaptureTick.store(0, std::memory_order_release);
    g_vcForcedCaptureFrames.store(0, std::memory_order_release);
}

void StopVirtualCamera() {
    g_virtualCameraActive.store(false, std::memory_order_release);
    g_vcErrorKey.store(nullptr, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_vcMutex);

    if (!g_vcState.active && !g_vcState.stopPending) { return; }

    g_vcState.active = false;
    g_vcState.stopPending = true;
    g_vcStopRequestedMs = platform::GetTickMs();
    if (g_vcState.open) { platform::virtual_camera::AnnounceStop(); }

    if (g_vcState.gpuLeaseCount != 0) {
        Log("Virtual Camera: Stop deferred until " +
            std::to_string(g_vcState.gpuLeaseCount) +
            " Vulkan frame lease(s) retire");
        return;
    }
    FinalizeVirtualCameraStopLocked();

    Log("Virtual Camera: Stopped");
}

bool ShouldCaptureVirtualCameraFrame() {
    if (!g_virtualCameraActive.load(std::memory_order_acquire)) { return false; }

    int forcedFrames = g_vcForcedCaptureFrames.load(std::memory_order_relaxed);
    while (forcedFrames > 0) {
        if (g_vcForcedCaptureFrames.compare_exchange_weak(forcedFrames, forcedFrames - 1, std::memory_order_acq_rel,
                                                          std::memory_order_relaxed)) {
            return true;
        }
    }

    const int64_t now =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();

    const int64_t minTicks = GetVirtualCameraMinTicks();
    if (minTicks <= 0) { return true; }

    int64_t observed = g_vcLastCaptureTick.load(std::memory_order_relaxed);
    while (true) {
        int64_t desired = now;
        if (observed != 0) {
            const int64_t elapsed = now - observed;
            if (elapsed < minTicks) { return false; }
            // Advance the schedule by one interval rather than to now, so a frame that lands late does not
            // push every later capture back. Resync after a stall longer than one interval.
            if (elapsed < minTicks * 2) { desired = observed + minTicks; }
        }
        if (g_vcLastCaptureTick.compare_exchange_weak(observed, desired, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return true;
        }
    }
}

bool EnsureVirtualCameraSize(uint32_t width, uint32_t height) {
    if ((width & 1U) != 0) { width -= 1; }
    if ((height & 1U) != 0) { height -= 1; }
    if (width < 2 || height < 2) { return false; }

    {
        std::lock_guard<std::mutex> lock(g_vcMutex);
        if (!g_vcState.active) { return false; }
        if (g_vcState.width == width && g_vcState.height == height) { return true; }
    }

    Log("Virtual Camera: Restarting at " + std::to_string(width) + "x" + std::to_string(height));
    StopVirtualCamera();
    if (GetRenderBackend() != RenderBackend::Vulkan) {
        ResetSameThreadVirtualCameraCaptureState();
    }
    return true;
}

bool GetVirtualCameraResolution(uint32_t& outWidth, uint32_t& outHeight) {
    std::lock_guard<std::mutex> lock(g_vcMutex);
    if (!g_vcState.active) {
        outWidth = 0;
        outHeight = 0;
        return false;
    }

    outWidth = g_vcState.width;
    outHeight = g_vcState.height;
    return true;
}

bool WriteVirtualCameraFrame(const uint8_t* rgba_data, uint32_t width, uint32_t height, uint64_t timestamp) {
    if (!g_virtualCameraActive.load(std::memory_order_acquire)) { return false; }

    std::lock_guard<std::mutex> lock(g_vcMutex);

    if (!g_vcState.active || !g_vcState.open) { return false; }
    SyncVirtualCameraIntervalLocked();

    if (width != g_vcState.width || height != g_vcState.height) { return false; }

    uint32_t writeIdx = g_vcState.writeIndex + 1;
    uint32_t idx = writeIdx % 3;
    uint8_t* dst = g_vcState.frame[idx];

    ConvertRGBAtoNV12(rgba_data, dst, width, height);

    g_vcState.writeIndex = writeIdx;
    platform::virtual_camera::Publish(idx, writeIdx, timestamp);

    static int frameCount = 0;
    if (frameCount < 3) {
        uint32_t frameSize = width * height * 3 / 2;
        Log("Virtual Camera: Wrote frame " + std::to_string(frameCount) + " at idx " + std::to_string(idx) +
            " ts=" + std::to_string(timestamp) + " size=" + std::to_string(frameSize));
        frameCount++;
    }

    return true;
}

bool WriteVirtualCameraFrameNV12(const uint8_t* nv12_data, uint32_t width, uint32_t height, uint64_t timestamp) {
    if (!nv12_data) { return false; }

    const size_t yPlaneSize = static_cast<size_t>(width) * static_cast<size_t>(height);
    return WriteVirtualCameraFrameNV12Planes(nv12_data, nv12_data + yPlaneSize, width, height, timestamp);
}

bool WriteVirtualCameraFrameNV12Planes(const uint8_t* y_plane, const uint8_t* uv_plane, uint32_t width, uint32_t height,
                                       uint64_t timestamp) {
    if (!g_virtualCameraActive.load(std::memory_order_acquire)) { return false; }
    if (!y_plane || !uv_plane) { return false; }

    std::lock_guard<std::mutex> lock(g_vcMutex);

    if (!g_vcState.active || !g_vcState.open) { return false; }
    SyncVirtualCameraIntervalLocked();

    if (width != g_vcState.width || height != g_vcState.height) { return false; }

    uint32_t writeIdx = g_vcState.writeIndex + 1;
    uint32_t idx = writeIdx % 3;

    const size_t yPlaneSize = static_cast<size_t>(width) * static_cast<size_t>(height);
    const size_t uvPlaneSize = yPlaneSize / 2u;
    memcpy(g_vcState.frame[idx], y_plane, yPlaneSize);
    memcpy(g_vcState.frame[idx] + yPlaneSize, uv_plane, uvPlaneSize);

    g_vcState.writeIndex = writeIdx;
    platform::virtual_camera::Publish(idx, writeIdx, timestamp);

    return true;
}

bool AcquireVirtualCameraGpuFrame(
    uint64_t timestamp, VirtualCameraGpuFrame& outFrame) {
    outFrame = {};
    if (!g_virtualCameraActive.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(g_vcMutex);
    if (!g_vcState.active || !g_vcState.open ||
        g_vcState.stopPending || g_vcState.width < 2 ||
        g_vcState.height < 2) {
        return false;
    }

    const uint32_t firstWrite = g_vcState.writeIndex + 1u;
    for (uint32_t offset = 0; offset < 3; ++offset) {
        const uint32_t writeIndex = firstWrite + offset;
        const uint32_t slot = writeIndex % 3u;
        if (g_vcState.gpuSlotReserved[slot]) continue;
        g_vcState.gpuSlotReserved[slot] = true;
        ++g_vcState.gpuLeaseCount;
        outFrame.data = g_vcState.frame[slot];
        outFrame.capacityBytes = g_vcState.frameCapacityBytes;
        outFrame.width = g_vcState.width;
        outFrame.height = g_vcState.height;
        outFrame.slot = slot;
        outFrame.writeIndex = writeIndex;
        outFrame.timestamp = timestamp;
        outFrame.generation = g_vcState.generation;
        return true;
    }
    return false;
}

bool PublishVirtualCameraGpuFrame(const VirtualCameraGpuFrame& frame) {
    std::lock_guard<std::mutex> lock(g_vcMutex);
    if (frame.slot >= 3 || frame.generation != g_vcState.generation ||
        !g_vcState.gpuSlotReserved[frame.slot]) {
        return false;
    }
    g_vcState.gpuSlotReserved[frame.slot] = false;
    if (g_vcState.gpuLeaseCount > 0) --g_vcState.gpuLeaseCount;

    bool published = false;
    if (g_vcState.active && !g_vcState.stopPending && g_vcState.open &&
        frame.width == g_vcState.width && frame.height == g_vcState.height) {
        g_vcState.writeIndex = frame.writeIndex;
        platform::virtual_camera::Publish(frame.slot, frame.writeIndex, frame.timestamp);
        published = true;
    }
    if (g_vcState.stopPending && g_vcState.gpuLeaseCount == 0) {
        FinalizeVirtualCameraStopLocked();
        Log("Virtual Camera: Stopped after Vulkan frame retirement");
    }
    return published;
}

void AbandonVirtualCameraGpuFrame(const VirtualCameraGpuFrame& frame) {
    std::lock_guard<std::mutex> lock(g_vcMutex);
    if (frame.slot >= 3 || frame.generation != g_vcState.generation ||
        !g_vcState.gpuSlotReserved[frame.slot]) {
        return;
    }
    g_vcState.gpuSlotReserved[frame.slot] = false;
    if (g_vcState.gpuLeaseCount > 0) --g_vcState.gpuLeaseCount;
    if (g_vcState.stopPending && g_vcState.gpuLeaseCount == 0) {
        FinalizeVirtualCameraStopLocked();
        Log("Virtual Camera: Stopped after abandoned Vulkan frame retirement");
    }
}

void SetVirtualCameraBeforeUnmapCallback(void (*callback)()) {
    std::lock_guard<std::mutex> lock(g_vcMutex);
    g_vcBeforeUnmap = callback;
}

bool IsVirtualCameraActive() { return g_virtualCameraActive.load(std::memory_order_acquire); }

std::string GetVirtualCameraError() {
    const char* const key = g_vcErrorKey.load(std::memory_order_acquire);
    return key ? tr(key) : std::string();
}

void SyncVirtualCameraRuntimeState(bool enabled) {
    static constexpr auto kVirtualCameraRetryInterval = std::chrono::milliseconds(100);
    static auto s_lastStartAttempt = std::chrono::steady_clock::time_point{};
    static uint32_t s_lastAttemptWidth = 0;
    static uint32_t s_lastAttemptHeight = 0;

    if (!enabled) {
        if (IsVirtualCameraActive()) { StopVirtualCamera(); }
        s_lastStartAttempt = std::chrono::steady_clock::time_point{};
        s_lastAttemptWidth = 0;
        s_lastAttemptHeight = 0;
        return;
    }

    if (!IsVirtualCameraDriverInstalled()) { return; }

    uint32_t width = 0;
    uint32_t height = 0;
    if (!GetPreferredVirtualCameraResolution(width, height)) { return; }

    if (IsVirtualCameraActive()) {
        // At a different preferred resolution this stops the camera, and a later call starts it again below.
        uint32_t activeWidth = 0, activeHeight = 0;
        if (GetVirtualCameraResolution(activeWidth, activeHeight) &&
            (activeWidth != width || activeHeight != height)) {
            EnsureVirtualCameraSize(width, height);
        }
        s_lastStartAttempt = std::chrono::steady_clock::time_point{};
        return;
    }

    if (IsVirtualCameraInUseByOBS()) { return; }

    const auto now = std::chrono::steady_clock::now();
    const bool dimensionsChanged = width != s_lastAttemptWidth || height != s_lastAttemptHeight;
    if (!dimensionsChanged && s_lastStartAttempt.time_since_epoch().count() != 0 &&
        (now - s_lastStartAttempt) < kVirtualCameraRetryInterval) {
        return;
    }

    s_lastStartAttempt = now;
    s_lastAttemptWidth = width;
    s_lastAttemptHeight = height;
    StartVirtualCamera(width, height);
}
