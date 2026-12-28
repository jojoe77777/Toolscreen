#include "platform/macos/pointer_speed.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/input_settings.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_dispatch.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hidsystem/IOHIDEventSystemClient.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <iterator>
#include <mutex>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <utility>

namespace platform::macos {
namespace {

using Speed = PointerSpeedOverride::Speed;

// The system forgets a changed speed when it restarts.
std::string GetBootId() {
    char text[64] = {};
    std::size_t size = sizeof(text) - 1;
    return sysctlbyname("kern.bootsessionuuid", text, &size, nullptr, 0) == 0 && text[0] != 0 ? text : "unknown";
}

struct Record {
    std::string bootId;
    pid_t owner = 0;
    Speed original = 0;
    Speed applied = 0;
};

// Holds the lock that all games share while it lives. Order matters: write the record before the speed changes, and delete it
// after the speed is back.
class RecordFile {
  public:
    explicit RecordFile(const std::string& path) : m_file(open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600)) {
        while (m_file >= 0 && flock(m_file, LOCK_EX) != 0 && errno == EINTR) {}
    }
    ~RecordFile() {
        if (m_file >= 0) close(m_file);
    }
    RecordFile(const RecordFile&) = delete;
    RecordFile& operator=(const RecordFile&) = delete;

    std::optional<Record> Read() const {
        char text[256] = {};
        if (m_file < 0 || pread(m_file, text, sizeof(text) - 1, 0) <= 0) return std::nullopt;
        std::istringstream stream(text);
        Record record;
        if (!(stream >> record.bootId >> record.owner >> record.original >> record.applied) || record.bootId != GetBootId()) return std::nullopt;
        return record;
    }
    bool Write(Speed original, Speed applied) const {
        const std::string text = GetBootId() + ' ' + std::to_string(getpid()) + ' ' + std::to_string(original) + ' ' + std::to_string(applied) + '\n';
        return m_file >= 0 && ftruncate(m_file, 0) == 0 && pwrite(m_file, text.data(), text.size(), 0) == static_cast<ssize_t>(text.size());
    }
    void Clear() const {
        if (m_file >= 0) (void)ftruncate(m_file, 0);
    }

  private:
    int m_file;
};

bool IsRunning(pid_t process) { return kill(process, 0) == 0 || errno == EPERM; }

} // namespace

PointerSpeedOverride::PointerSpeedOverride(System system, std::string recordPath) : m_system(std::move(system)), m_recordPath(std::move(recordPath)) {}

bool PointerSpeedOverride::Apply(Speed speed) {
    const RecordFile file(m_recordPath);
    const auto current = m_system.read();
    if (!current) return false;
    const auto record = file.Read();
    const Speed original = record && record->applied == *current ? record->original : *current;
    // Without a record nobody could undo it after a crash.
    return file.Write(original, speed) && m_system.write(speed);
}

void PointerSpeedOverride::Restore() {
    const RecordFile file(m_recordPath);
    const auto record = file.Read();
    if (!record || (record->owner != getpid() && IsRunning(record->owner))) return;
    if (m_system.read() == record->applied && !m_system.write(record->original)) return;
    file.Clear();
}

bool PointerSpeedOverride::RestoreAbandoned() {
    {
        const RecordFile file(m_recordPath);
        const auto record = file.Read();
        if (!record || IsRunning(record->owner)) return false;
    }
    Restore();
    return true;
}

namespace {

const CFStringRef kSpeedKey = CFSTR("HIDMouseAcceleration"); // kIOHIDMouseAccelerationTypeKey, in 65536ths

IOHIDEventSystemClientRef GetClient() {
    static const IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateSimpleClient(kCFAllocatorDefault);
    return client;
}

std::optional<Speed> ReadSystemSpeed() {
    if (!GetClient()) return std::nullopt;
    const CFTypeRef value = IOHIDEventSystemClientCopyProperty(GetClient(), kSpeedKey);
    if (!value) return std::nullopt;
    Speed speed = 0;
    const bool isNumber = CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &speed);
    CFRelease(value);
    return isNumber ? std::optional(speed) : std::nullopt;
}

bool WriteSystemSpeed(Speed speed) {
    const CFNumberRef value = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &speed);
    const bool isSet = GetClient() && IOHIDEventSystemClientSetProperty(GetClient(), kSpeedKey, value);
    CFRelease(value);
    return isSet;
}

std::string GetRecordPath() {
    char folder[1024] = {};
    if (confstr(_CS_DARWIN_USER_TEMP_DIR, folder, sizeof(folder)) == 0) return "/tmp/toolscreen-pointer-speed-" + std::to_string(getuid());
    return std::string(folder) + "toolscreen-pointer-speed";
}

// The system is another process, so all calls run here.
dispatch_queue_t GetQueue() {
    static const dispatch_queue_t queue = dispatch_queue_create("toolscreen.pointer-speed", DISPATCH_QUEUE_SERIAL);
    return queue;
}

PointerSpeedOverride& GetOverride() {
    static PointerSpeedOverride speed({ ReadSystemSpeed, WriteSystemSpeed }, GetRecordPath());
    return speed;
}

std::mutex g_mutex; // Keeps the queue in the order of the decisions
std::atomic<int> g_configuredStep{ 0 };
std::atomic<int> g_appliedStep{ 0 }; // 0: the player's own speed

void ApplyStep(int step) {
    if (g_appliedStep.load(std::memory_order_acquire) == step) return;
    const std::lock_guard lock(g_mutex);
    if (g_appliedStep.exchange(step) == step) return;
    dispatch_async(GetQueue(), ^{
        RunNoThrow("the tracking speed", [&] {
            if (step == 0) return GetOverride().Restore();
            const double speed = kTrackingSpeeds[step - 1];
            static bool isLogged = false;
            if (!GetOverride().Apply(static_cast<Speed>(speed * 65536.0)) && !std::exchange(isLogged, true)) {
                Log("[MACOS] The system does not let Toolscreen change the tracking speed.");
            }
        });
    });
}

} // namespace

void UpdatePointerSpeed() {
    // While the game holds the cursor, the speed would change how fast the player turns.
    const bool isCursorFree = g_showGui.load(std::memory_order_acquire) || !g_nativeCursorGrabbed.load(std::memory_order_acquire);
    const bool applies = isCursorFree && g_isGameFocused.load(std::memory_order_acquire) && AreInputFeaturesReady();
    ApplyStep(applies ? g_configuredStep.load(std::memory_order_acquire) : 0);
}

} // namespace platform::macos

namespace platform {

using namespace macos;

void ApplyPointerSpeed() {
    static std::once_flag s_once;
    std::call_once(s_once, [] {
        dispatch_async(GetQueue(), ^{
            RunNoThrow("the tracking speed", [] {
                if (GetOverride().RestoreAbandoned()) Log("Restored the tracking speed left behind by a game that did not exit normally.");
            });
        });
    });
    const auto config = GetConfigSnapshot();
    g_configuredStep = config ? std::clamp(config->trackingSpeed, 0, static_cast<int>(std::size(kTrackingSpeeds))) : 0;
    UpdatePointerSpeed();
}

void RestorePointerSpeed() {
    ApplyStep(0);
    if (!g_isShuttingDown.load(std::memory_order_acquire)) return;
    // Nothing on the queue runs after the end of the process. Not longer than this, or a stuck system would keep the game open.
    const dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(GetQueue(), ^{ dispatch_semaphore_signal(done); });
    (void)dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 500 * static_cast<std::int64_t>(NSEC_PER_MSEC)));
}

} // namespace platform
