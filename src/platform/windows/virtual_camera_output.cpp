#include "platform/virtual_camera_output.h"

#include "common/utils.h"
#include "features/virtual_camera.h"

#include <Windows.h>

#include <cstring>
#include <string>

#define VIDEO_NAME L"OBSVirtualCamVideo"
#define FRAME_HEADER_SIZE 32
#define ALIGN_SIZE(size, align) size = (((size) + (align - 1)) & (~(align - 1)))

enum queue_state {
    SHARED_QUEUE_STATE_INVALID = 0,
    SHARED_QUEUE_STATE_STARTING = 1,
    SHARED_QUEUE_STATE_READY = 2,
    SHARED_QUEUE_STATE_STOPPING = 3,
};

struct queue_header {
    volatile uint32_t write_idx;
    volatile uint32_t read_idx;
    volatile uint32_t state;
    uint32_t offsets[3];
    uint32_t type;
    uint32_t cx;
    uint32_t cy;
    uint64_t interval;
    uint32_t reserved[8];
};

static HANDLE s_handle = nullptr;
static queue_header* s_header = nullptr;
static uint64_t* s_timestamps[platform::virtual_camera::kSlotCount] = {};

namespace platform::virtual_camera {

bool IsInstalled() {
    HKEY hKey;
    LONG result = RegOpenKeyExA(HKEY_CLASSES_ROOT, "CLSID\\{A3FCE0F5-3493-419F-958A-ABA1250EC20B}", 0, KEY_READ, &hKey);

    if (result == ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return true;
    }

    const char* possiblePaths[] = {
        "C:\\Program Files\\obs-studio\\data\\obs-plugins\\win-dshow\\obs-virtualcam-module64.dll",
        "C:\\Program Files (x86)\\obs-studio\\data\\obs-plugins\\win-dshow\\obs-virtualcam-module64.dll",
    };

    for (const auto& path : possiblePaths) {
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) { return true; }
    }

    return false;
}

bool IsUsedByOtherProgram() {
    HANDLE testHandle = OpenFileMappingW(FILE_MAP_READ, FALSE, VIDEO_NAME);
    if (!testHandle) {
        return false;
    }

    queue_header* testHeader = static_cast<queue_header*>(MapViewOfFile(testHandle, FILE_MAP_READ, 0, 0, sizeof(queue_header)));

    bool inUse = false;
    if (testHeader) {
        inUse = (testHeader->state == SHARED_QUEUE_STATE_READY || testHeader->state == SHARED_QUEUE_STATE_STARTING);
        UnmapViewOfFile(testHeader);
    }

    CloseHandle(testHandle);
    return inUse;
}

OpenResult Open(std::uint32_t width, std::uint32_t height, std::uint32_t capacityWidth, std::uint32_t capacityHeight,
                std::uint64_t interval100ns, Slots& slots) {
    const uint64_t rawFrameSize =
        static_cast<uint64_t>(capacityWidth) *
        static_cast<uint64_t>(capacityHeight) * 3ull / 2ull;
    constexpr uint32_t kGpuImportAlignment = 64u * 1024u;
    if (rawFrameSize > UINT32_MAX - kGpuImportAlignment) {
        Log("Virtual Camera: Virtual camera dimensions exceed shared-memory limits");
        return OpenResult::TooLarge;
    }
    uint32_t frameSize = static_cast<uint32_t>(rawFrameSize);
    ALIGN_SIZE(frameSize, kGpuImportAlignment);
    uint32_t offset_frame[3];
    uint64_t totalSize64;

    totalSize64 = sizeof(queue_header);

    for (int index = 0; index < 3; ++index) {
        // OBS expects a 32-byte frame header immediately before the pixels.
        // Place that header so the following pixel pointer is allocation-
        // granularity aligned and can be imported with
        // VK_EXT_external_memory_host on either supported Windows GPU.
        totalSize64 += FRAME_HEADER_SIZE;
        totalSize64 =
            (totalSize64 + kGpuImportAlignment - 1u) &
            ~(static_cast<uint64_t>(kGpuImportAlignment) - 1u);
        offset_frame[index] =
            static_cast<uint32_t>(totalSize64 - FRAME_HEADER_SIZE);
        totalSize64 += frameSize;
    }
    if (totalSize64 > UINT32_MAX) {
        Log("Virtual Camera: Virtual camera shared-memory allocation is too large");
        return OpenResult::TooLarge;
    }
    const uint32_t totalSize = static_cast<uint32_t>(totalSize64);

    s_handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, totalSize, VIDEO_NAME);

    if (!s_handle) {
        Log("Virtual Camera: Failed to create shared memory (error " + std::to_string(GetLastError()) + ")");
        return OpenResult::NoMemory;
    }

    s_header = static_cast<queue_header*>(MapViewOfFile(s_handle, FILE_MAP_ALL_ACCESS, 0, 0, 0));

    if (!s_header) {
        CloseHandle(s_handle);
        s_handle = nullptr;
        Log("Virtual Camera: Failed to map shared memory");
        return OpenResult::NoMemory;
    }

    // CreateFileMappingW may open an existing (smaller) section held by a consumer.
    MEMORY_BASIC_INFORMATION mappedInfo{};
    if (VirtualQuery(s_header, &mappedInfo, sizeof(mappedInfo)) == 0 || mappedInfo.RegionSize < totalSize) {
        UnmapViewOfFile(s_header);
        s_header = nullptr;
        CloseHandle(s_handle);
        s_handle = nullptr;
        Log("Virtual Camera: Existing shared memory is too small for the requested resolution");
        return OpenResult::StillOpen;
    }

    memset(s_header, 0, sizeof(queue_header));
    s_header->state = SHARED_QUEUE_STATE_STARTING;
    s_header->type = 0;
    s_header->cx = width;
    s_header->cy = height;
    s_header->interval = interval100ns;

    for (int i = 0; i < 3; i++) {
        s_header->offsets[i] = offset_frame[i];
        uint8_t* basePtr = reinterpret_cast<uint8_t*>(s_header);
        s_timestamps[i] = reinterpret_cast<uint64_t*>(basePtr + offset_frame[i]);
        *s_timestamps[i] = 0;
        slots.frames[i] = basePtr + offset_frame[i] + FRAME_HEADER_SIZE;
    }
    slots.capacityBytes = frameSize;
    return OpenResult::Opened;
}

void SetInterval(std::uint64_t interval100ns) { s_header->interval = interval100ns; }

void Publish(std::uint32_t slot, std::uint32_t writeIndex, std::uint64_t timestamp100ns) {
    *s_timestamps[slot] = timestamp100ns;

    MemoryBarrier();

    // Update indices atomically
    s_header->write_idx = writeIndex;
    s_header->read_idx = writeIndex;
    s_header->state = SHARED_QUEUE_STATE_READY;

    MemoryBarrier();
}

void AnnounceStop() {
    s_header->state = SHARED_QUEUE_STATE_STOPPING;
    MemoryBarrier();
}

void Close() {
    UnmapViewOfFile(s_header);
    s_header = nullptr;
    CloseHandle(s_handle);
    s_handle = nullptr;
    for (uint64_t*& timestamp : s_timestamps) { timestamp = nullptr; }
}

std::uint64_t GetTimestamp() {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    static const LARGE_INTEGER frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value;
    }();
    return CounterToVirtualCameraTimestamp(counter.QuadPart, frequency.QuadPart);
}

} // namespace platform::virtual_camera
