#import <Foundation/Foundation.h>

#include "platform/file_system.h"
#include "platform/paths.h"
#include "platform/text.h"
#include "platform/timing.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <libproc.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/proc_info.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace platform {
namespace {

constexpr std::size_t kLargestWholeFile = 256u << 20;

thread_local int t_lastError = 0;

bool Fail(int error) {
    t_lastError = error;
    return false;
}

class FileDescriptor {
  public:
    explicit FileDescriptor(int value = -1) : value_(value) {}
    ~FileDescriptor() { Reset(); }
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;

    int Get() const { return value_; }
    bool IsOpen() const { return value_ >= 0; }
    void Reset(int value = -1) {
        if (value_ >= 0) { close(value_); }
        value_ = value;
    }
    int Release() { return std::exchange(value_, -1); }

  private:
    int value_;
};

int OpenRetry(const std::string& path, int flags, mode_t mode = 0) {
    int file = -1;
    do {
        file = open(path.c_str(), flags | O_CLOEXEC, mode);
    } while (file < 0 && errno == EINTR);
    return file;
}

bool WriteAll(int file, const std::string& contents) {
    for (std::size_t offset = 0; offset < contents.size();) {
        const ssize_t written = write(file, contents.data() + offset, std::min<std::size_t>(contents.size() - offset, 1u << 20));
        if (written < 0 && errno == EINTR) { continue; }
        if (written <= 0) { return Fail(written < 0 ? errno : EIO); }
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

// Reads exactly size bytes from the start of the file.
bool ReadExactly(int file, std::string& contents, std::size_t size) {
    contents.resize(size);
    for (std::size_t offset = 0; offset < size;) {
        const ssize_t count = pread(file, contents.data() + offset, std::min<std::size_t>(size - offset, 1u << 20), static_cast<off_t>(offset));
        if (count < 0 && errno == EINTR) { continue; }
        if (count <= 0) { return Fail(count < 0 ? errno : EIO); }
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

// fsync alone only hands the data to the drive, whose cache a power cut empties. Some network drives have no F_FULLFSYNC.
bool FlushToDisk(int file) {
    if (fcntl(file, F_FULLFSYNC) == 0 || fsync(file) == 0) { return true; }
    return Fail(errno);
}

// Creates the file, which must not exist, and leaves nothing behind when it fails.
bool WriteNewFile(const std::string& path, const std::string& contents, const mode_t* mode) {
    FileDescriptor file(OpenRetry(path, O_WRONLY | O_CREAT | O_EXCL, 0644));
    if (!file.IsOpen()) { return Fail(errno); }

    if (mode != nullptr) { fchmod(file.Get(), *mode); }
    bool written = WriteAll(file.Get(), contents) && FlushToDisk(file.Get());
    if (close(file.Release()) != 0 && errno != EINTR && written) { written = Fail(errno); }
    if (!written) { unlink(path.c_str()); }
    return written;
}

std::uint64_t ToTicks(const timespec& time) {
    return time.tv_sec < 0 ? 0 : static_cast<std::uint64_t>(time.tv_sec) * 10'000'000u + static_cast<std::uint64_t>(time.tv_nsec) / 100u;
}

bool StatPath(const std::wstring& path, struct stat& info) {
    return stat(WideToUtf8(path).c_str(), &info) == 0 || Fail(errno);
}

bool IsBusyError(int error) { return error == EBUSY || error == ETXTBSY || error == EAGAIN; }

bool MoveOnce(const std::string& from, const std::string& to, bool replaceExisting) {
    if (replaceExisting) { return rename(from.c_str(), to.c_str()) == 0 || Fail(errno); }

    if (renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0) { return true; }
    if (errno != ENOTSUP && errno != EINVAL) { return Fail(errno); }

    // This drive, exFAT for example, cannot check and rename in one step.
    struct stat source {};
    struct stat target {};
    if (lstat(from.c_str(), &source) != 0) { return Fail(errno); }
    if (lstat(to.c_str(), &target) == 0 && (source.st_dev != target.st_dev || source.st_ino != target.st_ino)) { return Fail(EEXIST); }
    return rename(from.c_str(), to.c_str()) == 0 || Fail(errno);
}

bool MoveWithRetries(const std::string& from, const std::string& to, bool replaceExisting) {
    constexpr int kAttempts = 60;
    for (int attempt = 1; !MoveOnce(from, to, replaceExisting); ++attempt) {
        if (!IsBusyError(t_lastError) || attempt == kAttempts) { return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

NSString* ToNSString(const std::string& utf8) {
    return [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
}

// Ignores letter case and the two ways to write an accent, as APFS does.
bool IsInsideFolder(NSString* path, NSString* folder) {
    if ([folder isEqualToString:@"/"]) { return true; }
    const NSRange found = [path rangeOfString:folder options:NSAnchoredSearch | NSCaseInsensitiveSearch];
    if (found.location == NSNotFound) { return false; }
    const NSUInteger end = NSMaxRange(found);
    return end == path.length || [path characterAtIndex:end] == '/';
}

using FileId = std::pair<std::uint32_t, std::uint64_t>;

// The files that any process of this user has open for writing. Reading is allowed for other users' processes only as root.
std::vector<FileId> ListFilesOpenForWriting() {
    std::vector<FileId> files;
    const uid_t user = geteuid();
    const int neededBytes = proc_listpids(PROC_UID_ONLY, user, nullptr, 0);
    if (neededBytes <= 0) { return files; }
    std::vector<pid_t> processes(static_cast<std::size_t>(neededBytes) / sizeof(pid_t) + 32);
    const int processBytes = proc_listpids(PROC_UID_ONLY, user, processes.data(), static_cast<int>(processes.size() * sizeof(pid_t)));
    processes.resize(processBytes > 0 ? static_cast<std::size_t>(processBytes) / sizeof(pid_t) : 0);

    std::vector<proc_fdinfo> descriptors(1024);
    for (const pid_t process : processes) {
        if (process <= 0) { continue; }
        int bytes = 0;
        for (;;) {
            const int space = static_cast<int>(descriptors.size() * sizeof(proc_fdinfo));
            bytes = proc_pidinfo(process, PROC_PIDLISTFDS, 0, descriptors.data(), space);
            if (bytes < space || descriptors.size() >= (1u << 20)) { break; }
            descriptors.resize(descriptors.size() * 2);
        }
        for (int i = 0; i < bytes / static_cast<int>(sizeof(proc_fdinfo)); ++i) {
            const proc_fdinfo& descriptor = descriptors[static_cast<std::size_t>(i)];
            if (descriptor.proc_fdtype != PROX_FDTYPE_VNODE) { continue; }
            vnode_fdinfo info{};
            const int size = proc_pidfdinfo(process, descriptor.proc_fd, PROC_PIDFDVNODEINFO, &info, sizeof(info));
            if (size == static_cast<int>(sizeof(info)) && (info.pfi.fi_openflags & FWRITE) != 0) {
                files.emplace_back(info.pvi.vi_stat.vst_dev, info.pvi.vi_stat.vst_ino);
            }
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// The list costs some milliseconds, so checks that follow each other share it. It is only good for a file that was last
// written before the list was made.
bool IsOpenForWriting(const FileId& file, std::uint64_t writeTicks) {
    constexpr std::uint64_t kListLifetimeMs = 100;
    static std::mutex mutex;
    static std::vector<FileId> list;
    static std::uint64_t listTickMs = 0;
    static std::uint64_t listTicks = 0;

    std::lock_guard<std::mutex> lock(mutex);
    const std::uint64_t nowMs = GetTickMs();
    if (listTickMs == 0 || nowMs - listTickMs > kListLifetimeMs || writeTicks >= listTicks) {
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        listTicks = ToTicks(now);
        listTickMs = nowMs;
        list = ListFilesOpenForWriting();
    }
    return std::binary_search(list.begin(), list.end(), file);
}

} // namespace

int GetLastFileError() { return t_lastError; }

std::string GetSystemErrorText(int error) {
    char text[256] = {};
    const int result = strerror_r(error, text, sizeof(text));
    return result == 0 || text[0] != '\0' ? std::string(text) : "Unknown error " + std::to_string(error);
}

PathKind GetPathKind(const std::wstring& path) {
    struct stat info {};
    if (!StatPath(path, info)) { return PathKind::Missing; }
    return S_ISDIR(info.st_mode) ? PathKind::Directory : PathKind::File;
}

bool IsNetworkPath(const std::wstring& path) {
    const std::wstring full = IsRelativePath(path) ? JoinPath(GetWorkingDirectory(), path) : path;

    // MNT_NOWAIT: the kernel answers from memory.
    const int count = getfsstat(nullptr, 0, MNT_NOWAIT);
    if (count <= 0) { return false; }
    std::vector<struct statfs> mounts(static_cast<std::size_t>(count) + 8);
    const int found = getfsstat(mounts.data(), static_cast<int>(mounts.size() * sizeof(struct statfs)), MNT_NOWAIT);
    mounts.resize(found > 0 ? static_cast<std::size_t>(found) : 0);

    @autoreleasepool {
        NSString* const file = ToNSString(std::filesystem::path(WideToUtf8(full)).lexically_normal().string());
        if (file == nil) { return false; }
        // The folders of the data volume also show up in "/".
        static NSString* const kDataVolume = @"/System/Volumes/Data/";
        NSUInteger longest = 0;
        bool network = false;
        for (const struct statfs& mount : mounts) {
            NSString* folder = [NSString stringWithUTF8String:mount.f_mntonname];
            if (folder == nil) { continue; }
            if ([folder hasPrefix:kDataVolume] && !IsInsideFolder(file, folder)) {
                folder = [folder substringFromIndex:kDataVolume.length - 1];
            }
            if (folder.length > longest && IsInsideFolder(file, folder)) {
                longest = folder.length;
                network = (mount.f_flags & MNT_LOCAL) == 0;
            }
        }
        return network;
    }
}

bool IsReadOnlyFile(const std::wstring& path) {
    if (access(WideToUtf8(path).c_str(), W_OK) == 0) { return false; }
    return errno == EACCES || errno == EPERM || errno == EROFS;
}

bool IsFileHeldByOtherProgram(const std::wstring& path) {
    const FileDescriptor file(OpenRetry(WideToUtf8(path), O_RDONLY | O_NONBLOCK));
    if (file.IsOpen()) { return false; }
    const int error = errno;
    Fail(error);
    return IsBusyError(error) || error == EACCES || error == EPERM;
}

bool AreFileNamesEqual(const std::wstring& a, const std::wstring& b) {
    if (a == b) { return true; }
    @autoreleasepool {
        NSString* const first = ToNSString(WideToUtf8(a));
        NSString* const second = ToNSString(WideToUtf8(b));
        return first != nil && second != nil && [first compare:second options:NSCaseInsensitiveSearch] == NSOrderedSame;
    }
}

FileReadResult ReadWholeFile(const std::wstring& path, std::string& contents) {
    contents.clear();
    const FileDescriptor file(OpenRetry(WideToUtf8(path), O_RDONLY));
    if (!file.IsOpen()) {
        Fail(errno);
        return t_lastError == ENOENT || t_lastError == ENOTDIR ? FileReadResult::Missing : FileReadResult::Failed;
    }

    struct stat info {};
    if (fstat(file.Get(), &info) != 0) {
        Fail(errno);
        return FileReadResult::Failed;
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0 || static_cast<std::uint64_t>(info.st_size) >= kLargestWholeFile) {
        Fail(S_ISDIR(info.st_mode) ? EISDIR : EFBIG);
        return FileReadResult::Failed;
    }
    if (!ReadExactly(file.Get(), contents, static_cast<std::size_t>(info.st_size))) { return FileReadResult::Failed; }
    return FileReadResult::Ok;
}

std::FILE* OpenFileForReading(const std::wstring& path) {
    FileDescriptor file(OpenRetry(WideToUtf8(path), O_RDONLY));
    std::FILE* const stream = file.IsOpen() ? fdopen(file.Get(), "rb") : nullptr;
    if (stream == nullptr) {
        Fail(errno);
        return nullptr;
    }
    file.Release();
    return stream;
}

bool WriteFileAtomically(const std::wstring& path, const std::string& contents) {
    std::string target = WideToUtf8(path);
    // A rename would replace a link, for example one into a folder with the player's settings, with a plain file.
    if (char* const resolved = realpath(target.c_str(), nullptr)) {
        target = resolved;
        std::free(resolved);
    }

    struct stat old {};
    mode_t oldMode = 0;
    const bool replaces = stat(target.c_str(), &old) == 0;
    if (replaces) {
        if (S_ISDIR(old.st_mode)) { return Fail(EISDIR); }
        // rename does not look at the write permission of the file it replaces.
        if (access(target.c_str(), W_OK) != 0) { return Fail(errno); }
        oldMode = old.st_mode & 07777;
    }

    // The name that MakeTempSiblingPath gives such files, so that the cleanup of interrupted saves finds them.
    static std::atomic<unsigned int> s_counter{ 0 };
    const std::string temp = target + ".tmp-" + std::to_string(getpid()) + "-" + std::to_string(GetTickMs()) + "-" + std::to_string(s_counter++);
    if (!WriteNewFile(temp, contents, replaces ? &oldMode : nullptr)) { return false; }
    if (!MoveWithRetries(temp, target, true)) {
        unlink(temp.c_str());
        return false;
    }

    // Without this the rename itself can get lost, which leaves the old file.
    const FileDescriptor directory(OpenRetry(target.substr(0, target.rfind('/') + 1).append("."), O_RDONLY));
    if (directory.IsOpen()) { fsync(directory.Get()); }
    return true;
}

bool CreateNewFile(const std::wstring& path, const std::string& contents) { return WriteNewFile(WideToUtf8(path), contents, nullptr); }

FileWriteResult OverwriteFile(const std::wstring& path, const std::string& contents) {
    FileDescriptor file(OpenRetry(WideToUtf8(path), O_WRONLY | O_CREAT | O_TRUNC, 0644));
    if (!file.IsOpen()) {
        Fail(errno);
        return FileWriteResult::NotOpened;
    }
    if (!WriteAll(file.Get(), contents)) { return FileWriteResult::Failed; }
    // Network drives can report a full disk only here.
    if (close(file.Release()) != 0 && errno != EINTR) {
        Fail(errno);
        return FileWriteResult::Failed;
    }
    return FileWriteResult::Ok;
}

bool MovePath(const std::wstring& from, const std::wstring& to, bool replaceExisting) {
    return MoveWithRetries(WideToUtf8(from), WideToUtf8(to), replaceExisting);
}

bool TryMovePath(const std::wstring& from, const std::wstring& to, bool replaceExisting) {
    return MoveOnce(WideToUtf8(from), WideToUtf8(to), replaceExisting);
}

bool RemoveFile(const std::wstring& path) { return unlink(WideToUtf8(path).c_str()) == 0 || Fail(errno); }

bool GetFileWriteTicks(const std::wstring& path, std::uint64_t& ticks) {
    struct stat info {};
    if (!StatPath(path, info)) { return false; }
    ticks = ToTicks(info.st_mtimespec);
    return true;
}

bool GetSettledFileWriteTicks(const std::wstring& path, std::uint64_t& ticks) {
    using Version = std::tuple<std::uint32_t, std::uint64_t, off_t, std::uint64_t>;
    static std::mutex mutex;
    static std::map<std::wstring, Version> settled;

    struct stat info {};
    if (!StatPath(path, info)) { return false; }
    const std::uint64_t writeTicks = ToTicks(info.st_mtimespec);
    const FileId file(static_cast<std::uint32_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino));
    const Version version(file.first, file.second, info.st_size, writeTicks);

    std::lock_guard<std::mutex> lock(mutex);
    const auto known = settled.find(path);
    if (known == settled.end() || known->second != version) {
        if (IsOpenForWriting(file, writeTicks)) { return Fail(EBUSY); }
        settled[path] = version;
    }
    ticks = writeTicks;
    return true;
}

std::wstring GetFileWriteStamp(const std::wstring& path) {
    struct stat info {};
    const std::time_t time = StatPath(path, info) ? info.st_mtimespec.tv_sec : std::time(nullptr);
    std::tm local{};
    ToLocalTime(time, local);
    char stamp[32] = {};
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
    return Utf8ToWide(stamp);
}

struct SharedFileReader::State {
    std::string path;
    FileDescriptor file;
    dev_t device = 0;
    ino_t number = 0;

    // Keeps the file that is open when it fails.
    bool Open() {
        FileDescriptor opened(OpenRetry(path, O_RDONLY));
        struct stat info {};
        if (!opened.IsOpen() || fstat(opened.Get(), &info) != 0) { return Fail(errno); }
        file.Reset(opened.Release());
        device = info.st_dev;
        number = info.st_ino;
        return true;
    }
};

SharedFileReader::SharedFileReader() : state_(std::make_unique<State>()) {}
SharedFileReader::~SharedFileReader() = default;

bool SharedFileReader::Open(const std::wstring& path) {
    state_->file.Reset();
    state_->path = WideToUtf8(path);
    return state_->Open();
}

void SharedFileReader::Close() { state_->file.Reset(); }

bool SharedFileReader::IsOpen() const { return state_->file.IsOpen(); }

bool SharedFileReader::GetWriteTicks(std::uint64_t& ticks) {
    if (!IsOpen()) { return Fail(EBADF); }
    struct stat info {};
    // A path that is missing for a moment leaves the old file open.
    if (stat(state_->path.c_str(), &info) == 0 && (info.st_dev != state_->device || info.st_ino != state_->number)) {
        if (!state_->Open()) { return false; }
    }
    if (fstat(state_->file.Get(), &info) != 0) { return Fail(errno); }
    ticks = ToTicks(info.st_mtimespec);
    return true;
}

bool SharedFileReader::Read(std::string& contents, std::size_t maxBytes) {
    contents.clear();
    if (!IsOpen()) { return Fail(EBADF); }
    struct stat before {};
    if (fstat(state_->file.Get(), &before) != 0) { return Fail(errno); }
    if (before.st_size <= 0 || static_cast<std::uint64_t>(before.st_size) >= maxBytes) { return Fail(EFBIG); }
    if (!ReadExactly(state_->file.Get(), contents, static_cast<std::size_t>(before.st_size))) { return false; }
    struct stat after {};
    if (fstat(state_->file.Get(), &after) != 0) { return Fail(errno); }
    return after.st_size == before.st_size || Fail(EBUSY);
}

} // namespace platform
