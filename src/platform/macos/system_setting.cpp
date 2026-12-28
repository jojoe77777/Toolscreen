#include "platform/macos/system_setting.h"

#include "platform/macos/guard.h"

#include <IOKit/hidsystem/IOHIDEventSystemClient.h>
#include <dispatch/dispatch.h>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <pwd.h>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <utility>

namespace platform::macos {
namespace {

using Values = SystemSettingOverride::Values;

// The system forgets the changed values when it restarts.
std::string GetBootId() {
    char text[64] = {};
    std::size_t size = sizeof(text) - 1;
    return sysctlbyname("kern.bootsessionuuid", text, &size, nullptr, 0) == 0 && text[0] != 0 ? text : "unknown";
}

struct Record {
    pid_t owner = 0;
    Values original;
    Values applied;
};

// Holds the lock that all games share while it lives. Order matters: write the record before the values change, and delete it
// after they are back.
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

    std::optional<Record> Read(std::size_t count) const {
        char text[512] = {};
        if (m_file < 0 || pread(m_file, text, sizeof(text) - 1, 0) <= 0) return std::nullopt;
        std::istringstream stream(text);
        std::string bootId;
        Record record;
        record.original.resize(count);
        record.applied.resize(count);
        stream >> bootId >> record.owner;
        for (auto& value : record.original) stream >> value;
        for (auto& value : record.applied) stream >> value;
        if (!stream || bootId != GetBootId()) return std::nullopt;
        return record;
    }
    bool Write(const Values& original, const Values& applied) const {
        std::string text = GetBootId() + ' ' + std::to_string(getpid());
        for (const auto& values : { original, applied }) {
            for (const std::int64_t value : values) text += ' ' + std::to_string(value);
        }
        text += '\n';
        return m_file >= 0 && ftruncate(m_file, 0) == 0 && pwrite(m_file, text.data(), text.size(), 0) == static_cast<ssize_t>(text.size());
    }
    void Clear() const {
        if (m_file >= 0) (void)ftruncate(m_file, 0);
    }

  private:
    int m_file;
};

bool IsRunning(pid_t process) { return kill(process, 0) == 0 || errno == EPERM; }

// The player's own values, seen through what a game has put in their place.
Values GetOriginal(const Values& current, const std::optional<Record>& record) {
    Values original = current;
    for (std::size_t i = 0; record && i < current.size(); ++i) {
        if (current[i] == record->applied[i]) original[i] = record->original[i];
    }
    return original;
}

IOHIDEventSystemClientRef GetClient() {
    static const IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateSimpleClient(kCFAllocatorDefault);
    return client;
}

std::optional<std::int64_t> ReadProperty(CFStringRef key) {
    const CFTypeRef property = GetClient() ? IOHIDEventSystemClientCopyProperty(GetClient(), key) : nullptr;
    if (!property) return std::nullopt;
    std::int64_t value = 0;
    const bool isNumber =
        CFGetTypeID(property) == CFNumberGetTypeID() && CFNumberGetValue(static_cast<CFNumberRef>(property), kCFNumberSInt64Type, &value);
    CFRelease(property);
    return isNumber ? std::optional(value) : std::nullopt;
}

bool WriteProperty(CFStringRef key, std::int64_t value) {
    const CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
    const bool isSet = GetClient() && IOHIDEventSystemClientSetProperty(GetClient(), key, number);
    CFRelease(number);
    return isSet;
}

dispatch_queue_t GetQueue() {
    static const dispatch_queue_t queue = dispatch_queue_create("toolscreen.system-settings", DISPATCH_QUEUE_SERIAL);
    return queue;
}

} // namespace

SystemSettingOverride::SystemSettingOverride(System system, std::string recordPath)
    : m_system(std::move(system)), m_recordPath(std::move(recordPath)) {}

bool SystemSettingOverride::Apply(const std::vector<std::optional<std::int64_t>>& wanted) {
    const RecordFile file(m_recordPath);
    const auto current = m_system.read();
    if (!current || current->size() != wanted.size()) return false;
    const Values original = GetOriginal(*current, file.Read(wanted.size()));
    Values applied = original;
    for (std::size_t i = 0; i < wanted.size(); ++i) applied[i] = wanted[i].value_or(original[i]);
    // The player's own values are in place while the record changes, so nothing gets lost when a step fails or the game is killed.
    if (original != *current && !m_system.write(original)) return false;
    // Without a record nobody could undo it after a crash.
    return file.Write(original, applied) && m_system.write(applied);
}

void SystemSettingOverride::Restore() {
    const RecordFile file(m_recordPath);
    const auto current = m_system.read();
    if (!current) return;
    const auto record = file.Read(current->size());
    if (!record || (record->owner != getpid() && IsRunning(record->owner))) return;
    const Values original = GetOriginal(*current, record);
    if (original != *current && !m_system.write(original)) return;
    file.Clear();
}

bool SystemSettingOverride::RestoreAbandoned() {
    {
        const RecordFile file(m_recordPath);
        const auto current = m_system.read();
        const auto record = current ? file.Read(current->size()) : std::nullopt;
        if (!record || IsRunning(record->owner)) return false;
    }
    Restore();
    return true;
}

SystemSettingOverride::System GetHidProperties(std::vector<CFStringRef> keys) {
    const auto read = [keys]() -> std::optional<Values> {
        Values values;
        for (const CFStringRef key : keys) {
            const auto value = ReadProperty(key);
            if (!value) return std::nullopt;
            values.push_back(*value);
        }
        return values;
    };
    const auto write = [keys](const Values& values) {
        bool isSet = true;
        for (std::size_t i = 0; i < keys.size(); ++i) isSet = WriteProperty(keys[i], values[i]) && isSet;
        return isSet;
    };
    return { read, write };
}

std::string GetSettingRecordPath(const char* name) {
    // The same for all games of the player. macOS empties the temporary folder after some days, but the setting stays until a restart.
    passwd entry{};
    passwd* user = nullptr;
    char text[4096];
    if (getpwuid_r(getuid(), &entry, text, sizeof(text), &user) != 0 || !user) return {};
    std::string folder = std::string(user->pw_dir) + "/.config";
    (void)mkdir(folder.c_str(), 0700);
    folder += "/toolscreen";
    (void)mkdir(folder.c_str(), 0755);
    return folder + "/original-" + name;
}

void RunOnSettingQueue(const char* what, std::function<void()> work) {
    dispatch_async(GetQueue(), ^{ RunNoThrow(what, work); });
}

void FinishSettingQueue() {
    // A stuck system must not keep the game open.
    const dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(GetQueue(), ^{ dispatch_semaphore_signal(done); });
    (void)dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 500 * static_cast<std::int64_t>(NSEC_PER_MSEC)));
}

} // namespace platform::macos
