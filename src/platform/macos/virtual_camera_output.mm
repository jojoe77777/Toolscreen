#include "platform/virtual_camera_output.h"

#import <CoreMedia/CoreMedia.h>
#import <CoreMediaIO/CMIOHardware.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include "platform/macos/guard.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <sys/mman.h>
#include <time.h>
#include <vector>

// OBS 30 and later install a camera extension with two streams: programs read one, and the other one, the sink, takes pictures.
// Both OBS and this file feed the sink. CoreMediaIO talks to another process, so all of that runs on a queue.
namespace {

using namespace platform::macos;
using namespace platform::virtual_camera;
using Clock = std::chrono::steady_clock;

const CFStringRef kObsCameraUid = CFSTR("7626645E-4425-469E-9D8B-97E0FA59AC75");
constexpr std::size_t kSinkStreamIndex = 1; // OBS picks it by position too
constexpr std::size_t kSlotAlignment = 64 * 1024;
constexpr std::int64_t kUnusedConnectionNs = 3 * static_cast<std::int64_t>(NSEC_PER_SEC);
constexpr int kMaxPixelBuffers = 8;
constexpr auto kRetryPause = std::chrono::seconds(2);

dispatch_queue_t GetCameraQueue() {
    static const dispatch_queue_t queue = dispatch_queue_create("toolscreen.virtual-camera", DISPATCH_QUEUE_SERIAL_WITH_AUTORELEASE_POOL);
    return queue;
}

template <typename Ref> struct CfReleaser {
    void operator()(Ref ref) const { CFRelease(ref); }
};
template <typename Ref> using CfPtr = std::unique_ptr<std::remove_pointer_t<Ref>, CfReleaser<Ref>>;

std::string DescribeStatus(OSStatus status) { return "error " + std::to_string(status); }

// --- Devices. Camera queue only ---

template <typename Id> std::vector<Id> ReadIds(CMIOObjectID object, CMIOObjectPropertySelector selector) {
    const CMIOObjectPropertyAddress address{ selector, kCMIOObjectPropertyScopeGlobal, kCMIOObjectPropertyElementMain };
    UInt32 size = 0;
    if (CMIOObjectGetPropertyDataSize(object, &address, 0, nullptr, &size) != kCMIOHardwareNoError || size == 0) return {};
    std::vector<Id> ids(size / sizeof(Id));
    UInt32 used = 0;
    if (CMIOObjectGetPropertyData(object, &address, 0, nullptr, size, &used, ids.data()) != kCMIOHardwareNoError) return {};
    ids.resize(std::min<std::size_t>(ids.size(), used / sizeof(Id)));
    return ids;
}

std::optional<CMIODeviceID> FindObsCamera() {
    const CMIOObjectPropertyAddress address{ kCMIODevicePropertyDeviceUID, kCMIOObjectPropertyScopeGlobal, kCMIOObjectPropertyElementMain };
    for (const CMIODeviceID device : ReadIds<CMIODeviceID>(kCMIOObjectSystemObject, kCMIOHardwarePropertyDevices)) {
        CFStringRef uid = nullptr;
        UInt32 used = 0;
        if (CMIOObjectGetPropertyData(device, &address, 0, nullptr, sizeof(uid), &used, &uid) != kCMIOHardwareNoError || !uid) continue;
        const CfPtr<CFStringRef> owner(uid);
        if (CFStringCompare(uid, kObsCameraUid, kCFCompareCaseInsensitive) == kCFCompareEqualTo) return device;
    }
    return std::nullopt;
}

std::atomic<bool> g_installed{ true }; // Until the first answer, so that no error flashes up
std::atomic<std::int64_t> g_nextDeviceCheckMs{ 0 };

// --- The sink ---

// Open while an instance lives. Created and destroyed on the camera queue.
class SinkConnection {
  public:
    static std::unique_ptr<SinkConnection> Open(OSStatus& status) {
        const auto device = FindObsCamera();
        g_installed.store(device.has_value());
        if (!device) {
            status = kCMIOHardwareBadDeviceError;
            return nullptr;
        }
        const auto streams = ReadIds<CMIOStreamID>(*device, kCMIODevicePropertyStreams);
        if (streams.size() <= kSinkStreamIndex) {
            status = kCMIOHardwareBadStreamError;
            return nullptr;
        }
        const CMIOStreamID stream = streams[kSinkStreamIndex];
        CMSimpleQueueRef queue = nullptr;
        status = CMIOStreamCopyBufferQueue(stream, [](CMIOStreamID, void*, void*) {}, nullptr, &queue);
        if (status != kCMIOHardwareNoError || !queue) {
            if (queue) CFRelease(queue);
            if (status == kCMIOHardwareNoError) status = kCMIOHardwareUnspecifiedError;
            return nullptr;
        }
        status = CMIODeviceStartStream(*device, stream);
        if (status != kCMIOHardwareNoError) {
            CFRelease(queue);
            return nullptr;
        }
        return std::unique_ptr<SinkConnection>(new SinkConnection(*device, stream, queue));
    }

    ~SinkConnection() {
        CMIODeviceStopStream(m_device, m_stream);
        CFRelease(m_queue);
    }
    SinkConnection(const SinkConnection&) = delete;
    SinkConnection& operator=(const SinkConnection&) = delete;

    // Any thread. The camera takes the sample over when this returns true.
    bool Enqueue(CMSampleBufferRef sample) const { return CMSimpleQueueEnqueue(m_queue, sample) == noErr; }

  private:
    SinkConnection(CMIODeviceID device, CMIOStreamID stream, CMSimpleQueueRef queue)
        : m_device(device), m_stream(stream), m_queue(queue) {}

    CMIODeviceID m_device;
    CMIOStreamID m_stream;
    CMSimpleQueueRef m_queue;
};

// The last owner can be any thread, but the stop has to happen on the queue.
std::shared_ptr<const SinkConnection> ShareConnection(std::unique_ptr<SinkConnection> connection) {
    return std::shared_ptr<const SinkConnection>(connection.release(), [](SinkConnection* owned) {
        dispatch_async(GetCameraQueue(), ^{ delete owned; });
    });
}

enum class Phase { Closed, Connecting, Connected, Failed };

std::mutex g_mutex; // Held for moments only, never while the system is called
Phase g_phase = Phase::Closed;
OSStatus g_connectStatus = kCMIOHardwareNoError; // Of the last attempt that ended
Clock::time_point g_failTime;
std::shared_ptr<const SinkConnection> g_connection;
std::uint64_t g_attempt = 0; // An answer to an older attempt is dropped
bool g_inUse = false;        // Open returned Opened, Close has not come yet

void Connect(std::uint64_t attempt) {
    dispatch_async(GetCameraQueue(), ^{
        {
            const std::lock_guard lock(g_mutex);
            if (attempt != g_attempt) return;
        }
        OSStatus status = kCMIOHardwareNoError;
        // Stops right here when the answer comes too late. A stop that is queued would hit the stream of the next attempt.
        std::unique_ptr<SinkConnection> opened;
        RunNoThrowObjC("virtual camera start", [&] { opened = SinkConnection::Open(status); });
        if (!opened && status == kCMIOHardwareNoError) status = kCMIOHardwareUnspecifiedError;
        bool newFailure = false;
        {
            const std::lock_guard lock(g_mutex);
            if (attempt != g_attempt) return;
            newFailure = !opened && status != g_connectStatus;
            g_connectStatus = status;
            if (opened) {
                g_phase = Phase::Connected;
                g_connection = ShareConnection(std::move(opened));
            } else {
                g_phase = Phase::Failed;
                g_failTime = Clock::now();
            }
        }
        if (newFailure) Log("Virtual Camera: Could not connect to the OBS camera, " + DescribeStatus(status));
        // The player can turn the camera off while it connects. Then nobody calls Open again.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kUnusedConnectionNs), GetCameraQueue(), ^{
            const std::lock_guard lock(g_mutex);
            if (attempt != g_attempt || g_inUse) return;
            g_phase = Phase::Closed;
            g_connection.reset();
        });
    });
}

// --- Pictures. Only the caller of Open, Publish and Close uses this part ---

struct Output {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t interval100ns = 0;
    std::uint8_t* frames[kSlotCount] = {};
    std::size_t slotBytes = 0;
    CfPtr<CVPixelBufferPoolRef> pool;
    CfPtr<CMVideoFormatDescriptionRef> format;
    Clock::time_point stalledSince;
    Clock::time_point lastReconnect;
    bool stalled = false;
    bool errorLogged = false;
};
Output g_output;

void LogOnce(const std::string& message) {
    if (!std::exchange(g_output.errorLogged, true)) Log("Virtual Camera: " + message);
}

CVPixelBufferPoolRef CreatePool(std::uint32_t width, std::uint32_t height) {
    NSDictionary* attributes = @{
        (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (__bridge NSString*)kCVPixelBufferWidthKey : @(width),
        (__bridge NSString*)kCVPixelBufferHeightKey : @(height),
        (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey : @{},
    };
    CVPixelBufferPoolRef pool = nullptr;
    return CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, (__bridge CFDictionaryRef)attributes, &pool) == kCVReturnSuccess ? pool
                                                                                                                                  : nullptr;
}

void CopyPlane(CVPixelBufferRef buffer, std::size_t plane, const std::uint8_t* source, std::size_t rowBytes, std::size_t rows) {
    auto* target = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, plane));
    const std::size_t targetRowBytes = CVPixelBufferGetBytesPerRowOfPlane(buffer, plane);
    if (targetRowBytes == rowBytes) {
        std::memcpy(target, source, rowBytes * rows);
        return;
    }
    for (std::size_t row = 0; row < rows; ++row) std::memcpy(target + row * targetRowBytes, source + row * rowBytes, rowBytes);
}

// The same choice as in the shared conversion to NV12
void SetColorAttachments(CVPixelBufferRef buffer, std::uint32_t width, std::uint32_t height) {
    const bool bt709 = width >= 1280 || height > 576;
    CVBufferSetAttachment(buffer, kCVImageBufferYCbCrMatrixKey,
                          bt709 ? kCVImageBufferYCbCrMatrix_ITU_R_709_2 : kCVImageBufferYCbCrMatrix_ITU_R_601_4,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(buffer, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(buffer, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2,
                          kCVAttachmentMode_ShouldPropagate);
}

CfPtr<CMSampleBufferRef> MakeSample(const std::uint8_t* nv12, std::uint64_t timestamp100ns) {
    static NSDictionary* const poolLimit = @{ (__bridge NSString*)kCVPixelBufferPoolAllocationThresholdKey : @(kMaxPixelBuffers) };
    CVPixelBufferRef created = nullptr;
    // Fails while the camera still has all buffers. Then this picture is left out.
    if (CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(kCFAllocatorDefault, g_output.pool.get(), (__bridge CFDictionaryRef)poolLimit,
                                                            &created) != kCVReturnSuccess) {
        return nullptr;
    }
    const CfPtr<CVPixelBufferRef> buffer(created);
    if (CVPixelBufferLockBaseAddress(created, static_cast<CVPixelBufferLockFlags>(0)) != kCVReturnSuccess) return nullptr;
    const std::size_t lumaBytes = static_cast<std::size_t>(g_output.width) * g_output.height;
    CopyPlane(created, 0, nv12, g_output.width, g_output.height);
    CopyPlane(created, 1, nv12 + lumaBytes, g_output.width, g_output.height / 2);
    CVPixelBufferUnlockBaseAddress(created, static_cast<CVPixelBufferLockFlags>(0));
    SetColorAttachments(created, g_output.width, g_output.height);

    // The format holds the attachments, so it has to come from a finished buffer.
    if (!g_output.format || !CMVideoFormatDescriptionMatchesImageBuffer(g_output.format.get(), created)) {
        CMVideoFormatDescriptionRef format = nullptr;
        const OSStatus status = CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, created, &format);
        if (status != noErr) {
            LogOnce("Could not describe a frame, " + DescribeStatus(status));
            return nullptr;
        }
        g_output.format.reset(format);
    }

    const std::uint64_t timestamp = timestamp100ns != 0 ? timestamp100ns : GetTimestamp();
    CMSampleTimingInfo timing = kCMTimingInfoInvalid;
    timing.duration = CMTimeMake(static_cast<std::int64_t>(g_output.interval100ns), 10'000'000);
    timing.presentationTimeStamp = CMTimeMake(static_cast<std::int64_t>(timestamp * 100), NSEC_PER_SEC);
    CMSampleBufferRef sample = nullptr;
    const OSStatus status =
        CMSampleBufferCreateReadyWithImageBuffer(kCFAllocatorDefault, created, g_output.format.get(), &timing, &sample);
    if (status != noErr) LogOnce("Could not make a frame, " + DescribeStatus(status));
    return CfPtr<CMSampleBufferRef>(sample);
}

// When OBS stops its own output, the camera stops reading for everybody. A new start makes it read again. The caller must
// not hold the connection, or its stop would run after the new start and end the camera for good.
void ReconnectAfterStall() {
    const auto now = Clock::now();
    if (!std::exchange(g_output.stalled, true)) g_output.stalledSince = now;
    if (now - g_output.stalledSince < std::chrono::seconds(2) || now - g_output.lastReconnect < std::chrono::seconds(5)) return;
    g_output.stalled = false;
    g_output.lastReconnect = now;
    Log("Virtual Camera: The camera takes no frames. Connecting again");

    std::shared_ptr<const SinkConnection> old;
    std::uint64_t attempt = 0;
    {
        const std::lock_guard lock(g_mutex);
        old = std::move(g_connection);
        g_connection.reset();
        g_phase = Phase::Connecting;
        attempt = ++g_attempt;
    }
    old.reset(); // Queues the stop in front of the new start
    Connect(attempt);
}

OpenResult ToOpenResult(OSStatus status) {
    return status == kCMIODevicePermissionsError ? OpenResult::NoPermission : OpenResult::Failed;
}

// Metal takes this memory without a copy, and for that it has to be a mapping of its own.
std::uint8_t* MapSlot(std::size_t bytes) {
    const std::size_t reserved = bytes + kSlotAlignment;
    void* const memory = mmap(nullptr, reserved, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (memory == MAP_FAILED) return nullptr;
    auto* const start = static_cast<std::uint8_t*>(memory);
    const std::size_t before = (kSlotAlignment - reinterpret_cast<std::uintptr_t>(start) % kSlotAlignment) % kSlotAlignment;
    if (before > 0) munmap(start, before);
    munmap(start + before + bytes, kSlotAlignment - before);
    return start + before;
}

void FreeOutput() {
    for (std::uint8_t* frame : g_output.frames) {
        if (frame) munmap(frame, g_output.slotBytes);
    }
    g_output = {};
}

} // namespace

namespace platform::virtual_camera {

bool IsInstalled() {
    const std::int64_t now = Clock::now().time_since_epoch() / std::chrono::milliseconds(1);
    std::int64_t next = g_nextDeviceCheckMs.load(std::memory_order_relaxed);
    if (now >= next && g_nextDeviceCheckMs.compare_exchange_strong(next, now + 2000)) {
        dispatch_async(GetCameraQueue(), ^{
            RunNoThrowObjC("virtual camera devices", [] { g_installed.store(FindObsCamera().has_value()); });
        });
    }
    return g_installed.load();
}

// macOS has no sign for it: "running somewhere" is also true while a program only reads the camera.
bool IsUsedByOtherProgram() { return false; }

OpenResult Open(std::uint32_t width, std::uint32_t height, std::uint32_t capacityWidth, std::uint32_t capacityHeight,
                std::uint64_t interval100ns, Slots& slots) {
    slots = {};
    const std::uint64_t capacity = static_cast<std::uint64_t>(std::max(width, capacityWidth)) * std::max(height, capacityHeight) * 3 / 2;
    if (width < 2 || height < 2 || capacity > std::numeric_limits<std::uint32_t>::max() - kSlotAlignment) return OpenResult::TooLarge;

    {
        const std::lock_guard lock(g_mutex);
        if (g_inUse) return OpenResult::StillOpen;
        switch (g_phase) {
        case Phase::Closed:
            g_phase = Phase::Connecting;
            g_connectStatus = kCMIOHardwareNoError;
            Connect(++g_attempt);
            return OpenResult::Pending;
        case Phase::Failed:
            // The caller asks ten times a second.
            if (Clock::now() - g_failTime >= kRetryPause) {
                g_phase = Phase::Connecting;
                Connect(++g_attempt);
            }
            return ToOpenResult(g_connectStatus);
        case Phase::Connecting:
            // A new attempt does not hide the failure before it.
            return g_connectStatus == kCMIOHardwareNoError ? OpenResult::Pending : ToOpenResult(g_connectStatus);
        case Phase::Connected:
            g_inUse = true;
            break;
        }
    }

    const std::size_t slotBytes = (static_cast<std::size_t>(capacity) + kSlotAlignment - 1) / kSlotAlignment * kSlotAlignment;
    g_output = {};
    g_output.width = width & ~1u;
    g_output.height = height & ~1u;
    g_output.interval100ns = interval100ns;
    g_output.slotBytes = slotBytes;
    bool complete = true;
    for (std::uint8_t*& frame : g_output.frames) {
        frame = MapSlot(slotBytes);
        complete = complete && frame;
    }
    @autoreleasepool {
        if (complete) g_output.pool.reset(CreatePool(g_output.width, g_output.height));
    }
    if (!g_output.pool) {
        Close();
        return OpenResult::NoMemory;
    }
    std::copy(std::begin(g_output.frames), std::end(g_output.frames), std::begin(slots.frames));
    slots.capacityBytes = slotBytes;
    return OpenResult::Opened;
}

void SetInterval(std::uint64_t interval100ns) { g_output.interval100ns = interval100ns; }

void Publish(std::uint32_t slot, std::uint32_t, std::uint64_t timestamp100ns) {
    if (slot >= kSlotCount || !g_output.frames[slot] || !g_output.pool) return;
    std::shared_ptr<const SinkConnection> connection;
    {
        const std::lock_guard lock(g_mutex);
        if (g_phase == Phase::Connected) connection = g_connection;
    }
    if (!connection) {
        ReconnectAfterStall();
        return;
    }
    bool taken = false;
    @autoreleasepool {
        CfPtr<CMSampleBufferRef> sample = MakeSample(g_output.frames[slot], timestamp100ns);
        taken = sample && connection->Enqueue(sample.get());
        if (taken) (void)sample.release();
    }
    connection.reset();
    if (taken) g_output.stalled = false;
    else ReconnectAfterStall();
}

// The camera shows its own picture as soon as the stream stops.
void AnnounceStop() {}

void Close() {
    std::shared_ptr<const SinkConnection> connection;
    {
        const std::lock_guard lock(g_mutex);
        connection = std::move(g_connection);
        g_connection.reset();
        g_phase = Phase::Closed;
        g_inUse = false;
        ++g_attempt;
    }
    connection.reset();
    FreeOutput();
}

std::uint64_t GetTimestamp() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 100; }

} // namespace platform::virtual_camera
