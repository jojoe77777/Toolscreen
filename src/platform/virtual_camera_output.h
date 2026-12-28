#pragma once

#include <cstddef>
#include <cstdint>

// The way into OBS's virtual camera. The render thread calls everything here with the virtual camera's lock held, except the two
// questions, which any thread can ask.
namespace platform::virtual_camera {

// Both are asked every frame, so they must not wait for the system.
bool IsInstalled();
bool IsUsedByOtherProgram();

inline constexpr int kSlotCount = 3;
struct Slots {
    std::uint8_t* frames[kSlotCount] = {}; // NV12, aligned to 64 KiB so that Vulkan can import them
    std::size_t capacityBytes = 0;
};

enum class OpenResult { Opened, Pending, TooLarge, NoMemory, StillOpen, NoPermission, Failed };
// capacityWidth and capacityHeight leave room for a larger size later. Pending: call again, the system is still connecting.
OpenResult Open(std::uint32_t width, std::uint32_t height, std::uint32_t capacityWidth, std::uint32_t capacityHeight,
                std::uint64_t interval100ns, Slots& slots);
void SetInterval(std::uint64_t interval100ns);
// Shows a finished slot to the readers.
void Publish(std::uint32_t slot, std::uint32_t writeIndex, std::uint64_t timestamp100ns);
// Tells the readers that no more frames come. The slots stay valid until Close.
void AnnounceStop();
void Close();

// The clock for Publish, in units of 100 ns
std::uint64_t GetTimestamp();

} // namespace platform::virtual_camera
