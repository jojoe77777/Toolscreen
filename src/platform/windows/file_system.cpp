#include "platform/file_system.h"

#include "common/utils.h"
#include "config/config_file_safety.h"

#include <Windows.h>
#include <Shlwapi.h>

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <iterator>

namespace {

uint64_t FileTimeToUint64(const FILETIME& fileTime) {
    ULARGE_INTEGER value{};
    value.LowPart = fileTime.dwLowDateTime;
    value.HighPart = fileTime.dwHighDateTime;
    return value.QuadPart;
}

bool GetFileLastWriteTime(const std::wstring& path, FILETIME& outLastWriteTime) {
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
        return false;
    }

    outLastWriteTime = attributes.ftLastWriteTime;
    return true;
}

bool IsTransientFileError(const DWORD errorCode) {
    return errorCode == ERROR_ACCESS_DENIED ||
           errorCode == ERROR_LOCK_VIOLATION ||
           errorCode == ERROR_SHARING_VIOLATION;
}

template <typename Operation>
bool RetryFileOperation(Operation&& operation) {
    constexpr int kMaxAttempts = 60;
    constexpr DWORD kRetryDelayMs = 5;

    DWORD lastError = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        if (operation()) {
            return true;
        }

        lastError = GetLastError();
        if (!IsTransientFileError(lastError) || attempt == (kMaxAttempts - 1)) {
            SetLastError(lastError);
            return false;
        }

        Sleep(kRetryDelayMs);
    }

    SetLastError(lastError);
    return false;
}

bool MovePathWithRetries(const std::wstring& fromPath, const std::wstring& toPath, const DWORD flags) {
    return RetryFileOperation([&]() {
        return MoveFileExW(fromPath.c_str(), toPath.c_str(), flags | MOVEFILE_WRITE_THROUGH);
    });
}

bool ReplacePathAtomically(const std::wstring& tempPath, const std::wstring& finalPath) {
    if (MovePathWithRetries(tempPath, finalPath, MOVEFILE_REPLACE_EXISTING)) {
        return true;
    }

    const DWORD attributes = GetFileAttributesW(finalPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return MovePathWithRetries(tempPath, finalPath, 0);
    }
    if ((attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }

    const std::wstring asidePath = MakeTempSiblingPath(finalPath, L".rename-");
    if (!MovePathWithRetries(finalPath, asidePath, 0)) {
        return false;
    }

    if (MovePathWithRetries(tempPath, finalPath, 0)) {
        std::error_code removeError;
        std::filesystem::remove(std::filesystem::path(asidePath), removeError);
        return true;
    }

    const DWORD lastError = GetLastError();
    if (!MovePathWithRetries(asidePath, finalPath, 0)) {
        Log("ERROR: Could not put " + WideToUtf8(finalPath) + " back after a failed save; the previous copy is " +
            WideToUtf8(asidePath));
    }
    SetLastError(lastError);
    return false;
}

// WriteFile + FlushFileBuffers, so the bytes are on disk before the rename that publishes them. Without the flush a
// power cut shortly after a save can leave a renamed file whose data blocks were never written (zero-length or NULs).
bool WriteBytesDurably(const std::wstring& path, const std::string& bytes) {
    HANDLE file = INVALID_HANDLE_VALUE;
    const bool opened = RetryFileOperation([&]() {
        file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return file != INVALID_HANDLE_VALUE;
    });
    if (!opened) {
        return false;
    }

    bool ok = true;
    size_t offset = 0;
    while (ok && offset < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - offset, 1u << 20));
        DWORD written = 0;
        ok = WriteFile(file, bytes.data() + offset, chunk, &written, nullptr) && written == chunk;
        offset += written;
    }
    if (ok) {
        ok = FlushFileBuffers(file) == TRUE;
    }

    const DWORD lastError = GetLastError();
    CloseHandle(file);
    SetLastError(lastError);
    return ok;
}

bool GetWriteTicks(HANDLE file, uint64_t& ticks) {
    FILETIME writeTime{};
    if (!GetFileTime(file, NULL, NULL, &writeTime)) { return false; }
    ticks = FileTimeToUint64(writeTime);
    return true;
}

} // namespace

namespace platform {

int GetLastFileError() { return static_cast<int>(GetLastError()); }

std::string GetSystemErrorText(int error) {
    wchar_t text[512];
    DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, static_cast<DWORD>(error), 0, text,
                                  static_cast<DWORD>(std::size(text)), NULL);
    while (length > 0 && (text[length - 1] == L'\n' || text[length - 1] == L'\r')) { length--; }
    return WideToUtf8(std::wstring(text, length));
}

PathKind GetPathKind(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return PathKind::Missing;
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? PathKind::Directory : PathKind::File;
}

bool IsNetworkPath(const std::wstring& path) { return PathIsNetworkPathW(path.c_str()) != FALSE; }

bool IsReadOnlyFile(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0;
}

bool IsFileHeldByOtherProgram(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return IsTransientFileError(GetLastError());
    }
    // The file can also be shared while its contents are locked.
    char firstByte = 0;
    DWORD read = 0;
    const bool held = !ReadFile(file, &firstByte, 1, &read, nullptr) && IsTransientFileError(GetLastError());
    CloseHandle(file);
    return held;
}

bool AreFileNamesEqual(const std::wstring& a, const std::wstring& b) {
    // Ignores case the way NTFS does, so two names that are equal here share one file.
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

FileReadResult ReadWholeFile(const std::wstring& path, std::string& contents) {
    contents.clear();
    HANDLE file = INVALID_HANDLE_VALUE;
    const bool opened = RetryFileOperation([&]() {
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        return file != INVALID_HANDLE_VALUE;
    });
    if (!opened) {
        const DWORD error = GetLastError();
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? FileReadResult::Missing : FileReadResult::Failed;
    }

    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) == TRUE && size.QuadPart >= 0 && size.QuadPart < (256ll << 20);
    if (ok) {
        contents.resize(static_cast<size_t>(size.QuadPart));
        size_t offset = 0;
        while (ok && offset < contents.size()) {
            DWORD read = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(contents.size() - offset, 1u << 20));
            ok = ReadFile(file, contents.data() + offset, chunk, &read, nullptr) == TRUE && read > 0;
            offset += read;
        }
    }
    CloseHandle(file);
    return ok ? FileReadResult::Ok : FileReadResult::Failed;
}

std::FILE* OpenFileForReading(const std::wstring& path) {
    FILE* file = nullptr;
    return _wfopen_s(&file, path.c_str(), L"rb") == 0 ? file : nullptr;
}

bool WriteFileAtomically(const std::wstring& path, const std::string& contents) {
    const std::wstring tempPath = MakeTempSiblingPath(path, L".tmp-");
    if (!WriteBytesDurably(tempPath, contents) || !ReplacePathAtomically(tempPath, path)) {
        const DWORD lastError = GetLastError();
        std::error_code cleanupError;
        std::filesystem::remove(std::filesystem::path(tempPath), cleanupError);
        SetLastError(lastError);
        return false;
    }
    return true;
}

bool CreateNewFile(const std::wstring& path, const std::string& contents) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD written = 0;
    const bool ok = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) &&
                    written == contents.size() && FlushFileBuffers(file) == TRUE;
    const DWORD lastError = GetLastError();
    CloseHandle(file);
    if (!ok) { DeleteFileW(path.c_str()); }
    SetLastError(lastError);
    return ok;
}

FileWriteResult OverwriteFile(const std::wstring& path, const std::string& contents) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return FileWriteResult::NotOpened;
    }

    DWORD written = 0;
    const bool ok = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) && written == contents.size();
    const DWORD lastError = GetLastError();
    CloseHandle(file);
    SetLastError(lastError);
    return ok ? FileWriteResult::Ok : FileWriteResult::Failed;
}

bool MovePath(const std::wstring& from, const std::wstring& to, bool replaceExisting) {
    return MovePathWithRetries(from, to, replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0);
}

bool TryMovePath(const std::wstring& from, const std::wstring& to, bool replaceExisting) {
    const DWORD flags = replaceExisting ? MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH : MOVEFILE_COPY_ALLOWED;
    return MoveFileExW(from.c_str(), to.c_str(), flags) != FALSE;
}

bool RemoveFile(const std::wstring& path) { return DeleteFileW(path.c_str()) != FALSE; }

bool GetFileWriteTicks(const std::wstring& path, std::uint64_t& ticks) {
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) { return false; }
    const bool ok = GetWriteTicks(file, ticks);
    CloseHandle(file);
    return ok;
}

bool GetSettledFileWriteTicks(const std::wstring& path, std::uint64_t& ticks) {
    // Shares reading only, so this fails while a program has the file open for writing.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) { return false; }
    const bool ok = GetWriteTicks(file, ticks);
    CloseHandle(file);
    return ok;
}

std::wstring GetFileWriteStamp(const std::wstring& path) {
    FILETIME lastWriteTime{};
    if (!GetFileLastWriteTime(path, lastWriteTime)) {
        GetSystemTimeAsFileTime(&lastWriteTime);
    }

    FILETIME localFileTime{};
    if (!FileTimeToLocalFileTime(&lastWriteTime, &localFileTime)) {
        localFileTime = lastWriteTime;
    }

    SYSTEMTIME localSystemTime{};
    if (!FileTimeToSystemTime(&localFileTime, &localSystemTime)) {
        GetLocalTime(&localSystemTime);
    }

    wchar_t timestamp[32]{};
    swprintf_s(timestamp,
               L"%04d%02d%02d_%02d%02d%02d",
               localSystemTime.wYear,
               localSystemTime.wMonth,
               localSystemTime.wDay,
               localSystemTime.wHour,
               localSystemTime.wMinute,
               localSystemTime.wSecond);
    return timestamp;
}

struct SharedFileReader::State {
    HANDLE file = INVALID_HANDLE_VALUE;
};

SharedFileReader::SharedFileReader() : state_(std::make_unique<State>()) {}
SharedFileReader::~SharedFileReader() { Close(); }

bool SharedFileReader::Open(const std::wstring& path) {
    Close();
    state_->file =
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    return IsOpen();
}

void SharedFileReader::Close() {
    if (state_->file != INVALID_HANDLE_VALUE) {
        CloseHandle(state_->file);
        state_->file = INVALID_HANDLE_VALUE;
    }
}

bool SharedFileReader::IsOpen() const { return state_->file != INVALID_HANDLE_VALUE; }

bool SharedFileReader::GetWriteTicks(std::uint64_t& ticks) { return ::GetWriteTicks(state_->file, ticks); }

bool SharedFileReader::Read(std::string& contents, std::size_t maxBytes) {
    if (SetFilePointer(state_->file, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) { return false; }

    const DWORD fileSize = GetFileSize(state_->file, NULL);
    if (fileSize == 0 || fileSize >= maxBytes) { return false; }

    contents.resize(fileSize);
    DWORD bytesRead = 0;
    return ReadFile(state_->file, contents.data(), fileSize, &bytesRead, NULL) && bytesRead == fileSize;
}

} // namespace platform
