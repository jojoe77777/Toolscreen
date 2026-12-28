#pragma once

#include <Windows.h>
#include <optional>

// Windows mouse speed and FilterKeys apply to the whole desktop, and the focused game replaces them with its own. While
// it does, a record in the registry holds the user's values, so that another instance, or the next launch after the game
// was killed, does not mistake the replacement for the user's setting. The key is volatile: it disappears at sign-out,
// which is also when Windows forgets the replaced settings.
//
// Order matters everywhere: write the record before changing the setting, and delete it after restoring the setting. Hold a
// Lock from the first read to the last write, or another thread or instance can take the replacement for the original.
namespace InputSettingOverride {

// Shared by every thread and instance in the session. The same thread may take it more than once.
class Lock {
  public:
    Lock();
    ~Lock();
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

  private:
    bool held_ = false;
};

struct Owner {
    DWORD processId = 0;
    DWORD reserved = 0;
    ULONGLONG creationTime = 0;
};

Owner OwnerFromProcess(HANDLE process);
bool IsRunning(const Owner& owner);

template <typename T> struct Record {
    Owner owner;
    T original{};
    T applied{};
};

bool ReadRecordData(HKEY root, const wchar_t* name, void* data, DWORD size);
bool WriteRecordData(HKEY root, const wchar_t* name, const void* data, DWORD size);
void DeleteRecord(HKEY root, const wchar_t* name);

template <typename T> std::optional<Record<T>> ReadRecord(HKEY root, const wchar_t* name) {
    Record<T> record;
    if (!ReadRecordData(root, name, &record, sizeof(record))) return std::nullopt;
    return record;
}

template <typename T> bool WriteRecord(HKEY root, const wchar_t* name, const T& original, const T& applied) {
    const Record<T> record{ OwnerFromProcess(GetCurrentProcess()), original, applied };
    return WriteRecordData(root, name, &record, sizeof(record));
}

// Reads the setting, looking through an override that is still in force. `read` fills a T and returns success.
template <typename T, typename Read, typename Same>
bool ReadOriginal(HKEY root, const wchar_t* name, Read read, Same same, T& original) {
    // Record first: the instance that is losing focus may restore the setting and delete its record at any moment.
    const auto record = ReadRecord<T>(root, name);
    T current{};
    if (!read(current)) return false;
    original = record && same(current, record->applied) ? record->original : current;
    return true;
}

// Whether another running instance has replaced the setting since this one did, and so will restore it.
template <typename T> bool TakenOver(HKEY root, const wchar_t* name) {
    const auto record = ReadRecord<T>(root, name);
    return record && record->owner.processId != GetCurrentProcessId() && IsRunning(record->owner);
}

// Puts back what an instance that was killed left behind, unless the setting has been changed since.
template <typename T, typename Read, typename Same, typename Restore>
bool RestoreAbandoned(HKEY root, const wchar_t* name, Read read, Same same, Restore restore) {
    const auto record = ReadRecord<T>(root, name);
    if (!record || IsRunning(record->owner)) return false;
    T current{};
    if (!read(current)) return false;
    const bool abandoned = same(current, record->applied);
    if (abandoned && !restore(record->original)) return false;
    DeleteRecord(root, name);
    return abandoned;
}

}
