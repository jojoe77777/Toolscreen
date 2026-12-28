#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace platform {

// Windows: GetLastError. macOS: errno. Of the last function below that failed on this thread.
int GetLastFileError();
std::string GetSystemErrorText(int error); // UTF-8

enum class PathKind { Missing, File, Directory };
PathKind GetPathKind(const std::wstring& path);
// Does not touch the drive, so a server that is gone cannot block it.
bool IsNetworkPath(const std::wstring& path);
bool IsReadOnlyFile(const std::wstring& path);
bool IsFileHeldByOtherProgram(const std::wstring& path);
// Compares two file names the way the file system does.
bool AreFileNamesEqual(const std::wstring& a, const std::wstring& b);

enum class FileReadResult { Ok, Missing, Failed };
FileReadResult ReadWholeFile(const std::wstring& path, std::string& contents);
std::FILE* OpenFileForReading(const std::wstring& path);
// Puts the bytes on the disk first and then in place of path, so that a power cut leaves either the old or the new file.
bool WriteFileAtomically(const std::wstring& path, const std::string& contents);
// Fails when path exists.
bool CreateNewFile(const std::wstring& path, const std::string& contents);
enum class FileWriteResult { Ok, NotOpened, Failed };
// One attempt, for temporary files: replaces what path holds and does not flush. Failed can leave a part of the file.
FileWriteResult OverwriteFile(const std::wstring& path, const std::string& contents);
// Tries again for up to a second while another program holds the file.
bool MovePath(const std::wstring& from, const std::wstring& to, bool replaceExisting);
// One attempt. For logs and other files that must not hold up the start of the game.
bool TryMovePath(const std::wstring& from, const std::wstring& to, bool replaceExisting);
bool RemoveFile(const std::wstring& path);

// Write times count 100 ns ticks. GetProcessStartTicks and GetSystemTicks in process.h use the same start.
bool GetFileWriteTicks(const std::wstring& path, std::uint64_t& ticks);
// False also while another program is still writing the file, such as the latest.log of a second game.
bool GetSettledFileWriteTicks(const std::wstring& path, std::uint64_t& ticks);
// Local write time as "YYYYMMDD_HHMMSS" for names of archived logs. The current time when the file has none.
std::wstring GetFileWriteStamp(const std::wstring& path);

// A small file that another program rewrites all the time. One thread.
class SharedFileReader {
  public:
    SharedFileReader();
    ~SharedFileReader();
    SharedFileReader(const SharedFileReader&) = delete;
    SharedFileReader& operator=(const SharedFileReader&) = delete;

    bool Open(const std::wstring& path);
    void Close();
    bool IsOpen() const;
    // macOS opens the path again here when another file replaced it.
    bool GetWriteTicks(std::uint64_t& ticks);
    // False when the file is empty, has maxBytes or more, or changed its size meanwhile.
    bool Read(std::string& contents, std::size_t maxBytes);

  private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace platform
