#include "platform/windows/input_setting_override.h"

#include <atomic>

namespace InputSettingOverride {

static constexpr wchar_t kRecordKey[] = L"Software\\ToolscreenInputOverrides";

static HANDLE SharedMutex() {
    static const HANDLE mutex = [] {
        const HANDLE shared = CreateMutexW(nullptr, FALSE, L"Local\\ToolscreenInputOverrides");
        // A game running as administrator may own the name. This process's threads still need the lock.
        return shared ? shared : CreateMutexW(nullptr, FALSE, nullptr);
    }();
    return mutex;
}

static thread_local int s_lockDepth = 0;

Lock::Lock() {
    if (s_lockDepth++ > 0) return; // The outer Lock already holds the mutex, or gave up waiting for it.

    // The timeouts keep a suspended instance from freezing this one: after one failed wait, the next few seconds do not wait
    // again. An abandoned mutex belonged to a killed game or thread.
    static std::atomic<ULONGLONG> s_noWaitUntil{ 0 };
    const DWORD result = WaitForSingleObject(SharedMutex(), GetTickCount64() < s_noWaitUntil.load() ? 0 : 250);
    held_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    if (!held_) s_noWaitUntil.store(GetTickCount64() + 5000);
}

Lock::~Lock() {
    --s_lockDepth;
    if (held_) ReleaseMutex(SharedMutex());
}

Owner OwnerFromProcess(HANDLE process) {
    Owner owner;
    FILETIME created{};
    FILETIME unused{};
    owner.processId = GetProcessId(process);
    if (GetProcessTimes(process, &created, &unused, &unused, &unused)) {
        owner.creationTime = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    }
    return owner;
}

bool IsRunning(const Owner& owner) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, owner.processId);
    // A process that exists but cannot be opened may still be the owner.
    if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
    // A launcher's open handle keeps an exited game's process ID valid, and Windows reuses IDs.
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
                         OwnerFromProcess(process).creationTime == owner.creationTime;
    CloseHandle(process);
    return running;
}

bool ReadRecordData(HKEY root, const wchar_t* name, void* data, DWORD size) {
    DWORD read = size;
    return RegGetValueW(root, kRecordKey, name, RRF_RT_REG_BINARY, nullptr, data, &read) == ERROR_SUCCESS && read == size;
}

bool WriteRecordData(HKEY root, const wchar_t* name, const void* data, DWORD size) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, kRecordKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const bool written = RegSetValueExW(key, name, 0, REG_BINARY, static_cast<const BYTE*>(data), size) == ERROR_SUCCESS;
    RegCloseKey(key);
    return written;
}

void DeleteRecord(HKEY root, const wchar_t* name) { RegDeleteKeyValueW(root, kRecordKey, name); }

}
