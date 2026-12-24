#pragma once

#include <cstdint>
#include <atomic>
#include <cstddef>
#include <string>

// This works independently of OBS Studio - the driver just needs to be installed

bool StartVirtualCamera(uint32_t width, uint32_t height);

void StopVirtualCamera();

// Keeps the producer enabled/disabled and resized to the preferred monitor
// resolution. Both render backends call this once per real game frame.
void SyncVirtualCameraRuntimeState(bool enabled);

// Converts a performance counter value to units of 100 ns. Multiplying first would overflow after two days of uptime.
inline uint64_t CounterToVirtualCameraTimestamp(uint64_t counter, uint64_t frequency) {
    return (counter / frequency) * 10000000ULL + (counter % frequency) * 10000000ULL / frequency;
}

// The write functions publish every frame they get. Pace captures with ShouldCaptureVirtualCameraFrame().
bool WriteVirtualCameraFrame(const uint8_t* rgba_data, uint32_t width, uint32_t height, uint64_t timestamp);

// nv12_data must be width*height*3/2 bytes (NV12 format)
bool WriteVirtualCameraFrameNV12(const uint8_t* nv12_data, uint32_t width, uint32_t height, uint64_t timestamp);

bool WriteVirtualCameraFrameNV12Planes(const uint8_t* y_plane, const uint8_t* uv_plane, uint32_t width, uint32_t height,
									   uint64_t timestamp);

// Vulkan can import these page-aligned shared-memory slots and write NV12
// directly from the GPU. Publication is deferred until the command buffer's
// existing completion query retires, so the virtual-camera consumer never sees
// a partially written frame and no full-frame CPU readback is required.
struct VirtualCameraGpuFrame {
    uint8_t* data = nullptr;
    size_t capacityBytes = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t slot = 0;
    uint32_t writeIndex = 0;
    uint64_t timestamp = 0;
    uint64_t generation = 0;
};

bool AcquireVirtualCameraGpuFrame(uint64_t timestamp,
                                  VirtualCameraGpuFrame& outFrame);
bool PublishVirtualCameraGpuFrame(const VirtualCameraGpuFrame& frame);
void AbandonVirtualCameraGpuFrame(const VirtualCameraGpuFrame& frame);

// Called right before the shared memory is unmapped, so the Vulkan renderer can release its imports of it first.
// Runs with the virtual-camera lock held, so it must not call back into this file. nullptr removes it.
void SetVirtualCameraBeforeUnmapCallback(void (*callback)());

bool IsVirtualCameraActive();

// Check if OBS Virtual Camera driver is installed
bool IsVirtualCameraDriverInstalled();

bool IsVirtualCameraInUseByOBS();

bool ShouldCaptureVirtualCameraFrame();

// Stops the producer when its size differs. SyncVirtualCameraRuntimeState starts it again at the preferred size
// once connected programs have had time to notice. Call on the render thread.
bool EnsureVirtualCameraSize(uint32_t width, uint32_t height);

bool GetVirtualCameraResolution(uint32_t& outWidth, uint32_t& outHeight);

void GetVirtualCameraMonitorSize(uint32_t& outWidth, uint32_t& outHeight);

bool GetPreferredVirtualCameraResolution(uint32_t& outWidth, uint32_t& outHeight);

void RequestVirtualCameraRecoveryFrames();

// Why the camera is not running, in the language of the settings. Empty if nothing went wrong.
std::string GetVirtualCameraError();

extern std::atomic<bool> g_virtualCameraActive;


