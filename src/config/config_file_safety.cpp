#include "config_file_safety.h"

#include "common/profiler.h"
#include "common/utils.h"
#include "platform/file_system.h"
#include "platform/timing.h"
#include "third_party/toml.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <sstream>

namespace {

constexpr size_t kMaxConfigSnapshots = 50;
constexpr auto kStaleTempFileAge = std::chrono::minutes(10);

std::mutex g_recoveryNoticesMutex;
std::vector<ConfigRecoveryNotice> g_recoveryNotices;

bool IsBlank(const std::string& source) {
    return std::all_of(source.begin(), source.end(), [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
}

bool IsValidUtf8(const std::string& source) {
    size_t i = 0;
    while (i < source.size()) {
        const unsigned char lead = static_cast<unsigned char>(source[i]);
        size_t length = 0;
        unsigned int codePoint = 0;
        if (lead < 0x80) {
            ++i;
            continue;
        } else if ((lead & 0xE0) == 0xC0) {
            length = 2;
            codePoint = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            codePoint = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            codePoint = lead & 0x07;
        } else {
            return false;
        }
        if (i + length > source.size()) return false;
        for (size_t k = 1; k < length; ++k) {
            const unsigned char next = static_cast<unsigned char>(source[i + k]);
            if ((next & 0xC0) != 0x80) return false;
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        // Reject overlong encodings, UTF-16 surrogates and values past U+10FFFF.
        static const unsigned int kMinimumForLength[] = { 0, 0, 0x80, 0x800, 0x10000 };
        if (codePoint < kMinimumForLength[length] || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

// Returns why `source` cannot be a file anyone wrote by hand, or an empty string when it is plausible text.
// Empty files, NUL bytes, invalid UTF-8 and binary control bytes come from torn writes, disk damage or other
// programs, never from a person editing the file, so they are safe to replace without asking.
std::string DescribeDiskDamage(const std::string& source) {
    if (IsBlank(source)) {
        return "file is empty";
    }
    if (source.find('\0') != std::string::npos) {
        return "file contains NUL bytes";
    }
    if (!IsValidUtf8(source)) {
        return "file is not valid UTF-8 text";
    }
    const bool hasControlBytes = std::any_of(source.begin(), source.end(), [](unsigned char c) {
        return (c < 0x20 && c != '\t' && c != '\r' && c != '\n') || c == 0x7F;
    });
    if (hasControlBytes) {
        return "file contains binary data";
    }
    return std::string();
}

bool LooksLikeDiskDamage(const std::string& source) {
    return !DescribeDiskDamage(source).empty();
}

std::wstring FileNameOf(const std::wstring& path) {
    return std::filesystem::path(path).filename().wstring();
}

std::string DisplayNameFor(const std::wstring& path) {
    if (!g_toolscreenPath.empty()) {
        std::error_code error;
        const std::filesystem::path relative = std::filesystem::relative(std::filesystem::path(path), std::filesystem::path(g_toolscreenPath), error);
        if (!error && !relative.empty() && relative.wstring().rfind(L"..", 0) != 0) {
            return WideToUtf8(relative.wstring());
        }
    }
    return WideToUtf8(FileNameOf(path));
}

std::wstring LocalTimestampForFileName() {
    std::tm now{};
    platform::GetLocalClock(now);
    wchar_t buffer[32];
    std::wcsftime(buffer, std::size(buffer), L"%Y%m%d-%H%M%S", &now);
    return buffer;
}

std::wstring UnusedCorruptPathFor(const std::wstring& path) {
    const std::wstring base = path + L".corrupt-" + LocalTimestampForFileName();
    std::wstring target = base;
    for (int suffix = 2; platform::GetPathKind(target) != platform::PathKind::Missing && suffix < 100; ++suffix) {
        target = base + L"-" + std::to_wstring(suffix);
    }
    return target;
}

// Renames the damaged file out of the way so restoring a backup does not destroy it.
std::wstring MoveDamagedFileAside(const std::wstring& path) {
    const std::wstring target = UnusedCorruptPathFor(path);
    if (platform::MovePath(path, target, false)) {
        return target;
    }
    Log("WARNING: Could not move damaged " + DisplayNameFor(path) + " aside (error " + std::to_string(platform::GetLastFileError()) + ").");
    return std::wstring();
}

void AddRecoveryNotice(ConfigRecoveryNotice notice) {
    std::lock_guard<std::mutex> lock(g_recoveryNoticesMutex);
    for (const auto& existing : g_recoveryNotices) {
        if (existing.fileName == notice.fileName && existing.restoredFrom == notice.restoredFrom) {
            return;
        }
    }
    g_recoveryNotices.push_back(std::move(notice));
}

bool TryAccept(const TomlSourceAcceptor& accept, const std::string& source, std::string& error) {
    if (std::string damage = DescribeDiskDamage(source); !damage.empty()) {
        error = std::move(damage);
        return false;
    }
    try {
        return accept(source, error);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

std::wstring GetConfigBackupDirectory() {
    return platform::JoinPath(g_toolscreenPath, L"backups");
}

long long SnapshotTimestampFromFileName(const std::wstring& fileName) {
    // config_<unix seconds>.toml
    constexpr size_t kPrefixLength = 7;
    if (fileName.size() <= kPrefixLength) {
        return -1;
    }
    try {
        return std::stoll(fileName.substr(kPrefixLength));
    } catch (...) {
        return -1;
    }
}

// The original name of a "<name><marker><numbers>" file made by MakeTempSiblingPath, or an empty string for other files.
std::wstring OriginalNameOfTempSibling(const std::wstring& fileName, const std::wstring& marker) {
    const size_t at = fileName.rfind(marker);
    if (at == std::wstring::npos || fileName.find_first_not_of(L"0123456789-", at + marker.size()) != std::wstring::npos) {
        return std::wstring();
    }
    const std::wstring original = fileName.substr(0, at);
    return original.find(L".toml") != std::wstring::npos ? original : std::wstring();
}

} // namespace

std::wstring MakeTempSiblingPath(const std::wstring& finalPath, const wchar_t* suffix) {
    // At process exit the save thread can die with its temp file still open, so the final save needs another name.
    static std::atomic<unsigned int> s_counter{ 0 };
    const std::filesystem::path final(finalPath);
    const std::wstring filename = final.filename().wstring();
    return (final.parent_path() /
            (filename + suffix + std::to_wstring(platform::GetOwnProcessId()) + L"-" + std::to_wstring(platform::GetTickMs()) + L"-" +
             std::to_wstring(s_counter++)))
        .wstring();
}

bool ParseTomlSource(const std::string& source, toml::table& outTable, std::string& error) {
#if TOML_EXCEPTIONS
    try {
        outTable = toml::parse(source);
        return true;
    } catch (const toml::parse_error& e) {
        error = std::string(e.description()) + " (line " + std::to_string(e.source().begin.line) + ", column " +
                std::to_string(e.source().begin.column) + ")";
        return false;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
#else
    toml::parse_result result = toml::parse(source);
    if (!result) {
        error = std::string(result.error().description()) + " (line " + std::to_string(result.error().source().begin.line) +
                ", column " + std::to_string(result.error().source().begin.column) + ")";
        return false;
    }
    outTable = std::move(result).table();
    return true;
#endif
}

std::wstring GetTomlBackupPath(const std::wstring& path) {
    return path + L".bak";
}

// Integrity check shared by the save and backup paths: not blank, no NUL bytes, parses as TOML.
static bool IsTomlSourceIntact(const std::string& source, std::string* outError = nullptr) {
    std::string error;
    const auto parses = [](const std::string& s, std::string& e) {
        toml::table tbl;
        return ParseTomlSource(s, tbl, e);
    };
    const bool intact = TryAccept(parses, source, error);
    if (!intact && outError) {
        *outError = error;
    }
    return intact;
}

bool WriteTomlFileSafely(const std::wstring& path, const std::function<bool(std::ostream&)>& writeContents) {
    std::ostringstream out;
    if (!writeContents(out) || !out.good()) {
        return false;
    }
    const std::string contents = out.str();

    // A serializer bug must not replace a loadable file with one the next launch cannot read.
    std::string validationError;
    if (!IsTomlSourceIntact(contents, &validationError)) {
        Log("ERROR: Refusing to save " + DisplayNameFor(path) + ": generated TOML is invalid (" + validationError + ").");
        return false;
    }

    std::string previous;
    if (platform::ReadWholeFile(path, previous) == platform::FileReadResult::Ok) {
        if (previous == contents) {
            return true;
        }
        // Only an intact previous version is worth keeping. A damaged one would push the last good copy out of .bak.
        if (IsTomlSourceIntact(previous) && !platform::WriteFileAtomically(GetTomlBackupPath(path), previous)) {
            Log("WARNING: Could not update backup " + DisplayNameFor(GetTomlBackupPath(path)) + " (error " +
                std::to_string(platform::GetLastFileError()) + ").");
        }
    }

    return platform::WriteFileAtomically(path, contents);
}

TomlFileLoadStatus LoadTomlFileWithRecovery(const std::wstring& path, const std::vector<std::wstring>& extraBackups,
                                            const TomlSourceAcceptor& accept, std::string* outError) {
    std::string source;
    const platform::FileReadResult readResult = platform::ReadWholeFile(path, source);
    if (readResult == platform::FileReadResult::Missing) {
        return TomlFileLoadStatus::Missing;
    }

    std::string primaryError;
    if (readResult == platform::FileReadResult::Failed) {
        const int readError = platform::GetLastFileError();
        primaryError = "could not read file (error " + std::to_string(readError) + ": " + platform::GetSystemErrorText(readError) + ")";
        // Do not treat a file we could not open (locked by another program) as damaged and move it aside.
        if (outError) *outError = primaryError;
        return TomlFileLoadStatus::Unrecoverable;
    }

    if (TryAccept(accept, source, primaryError)) {
        return TomlFileLoadStatus::Loaded;
    }

    const std::string displayName = DisplayNameFor(path);
    Log("WARNING: " + displayName + " is damaged or invalid: " + primaryError + ". Looking for a backup to restore.");

    std::vector<std::wstring> candidates;
    candidates.push_back(GetTomlBackupPath(path));
    candidates.insert(candidates.end(), extraBackups.begin(), extraBackups.end());

    for (const auto& candidate : candidates) {
        std::string backupSource;
        if (platform::ReadWholeFile(candidate, backupSource) != platform::FileReadResult::Ok) {
            continue;
        }
        std::string backupError;
        if (!TryAccept(accept, backupSource, backupError)) {
            Log("WARNING: Backup " + DisplayNameFor(candidate) + " is not usable either: " + backupError);
            continue;
        }

        const std::wstring movedAside = MoveDamagedFileAside(path);
        if (movedAside.empty()) {
            // Restoring now would overwrite the only copy of the user's file.
            break;
        }
        if (!platform::WriteFileAtomically(path, backupSource)) {
            Log("ERROR: Could not restore " + displayName + " from " + DisplayNameFor(candidate) + " (error " +
                std::to_string(platform::GetLastFileError()) + ").");
            platform::MovePath(movedAside, path, false);
            break;
        }

        Log("Restored " + displayName + " from backup " + DisplayNameFor(candidate) + ". The damaged file was kept as " +
            DisplayNameFor(movedAside) + ".");
        AddRecoveryNotice({ displayName, WideToUtf8(FileNameOf(candidate)), WideToUtf8(FileNameOf(movedAside)) });
        return TomlFileLoadStatus::Recovered;
    }

    if (LooksLikeDiskDamage(source)) {
        // Nothing in an empty or binary file is worth keeping in place; let the caller start fresh.
        const std::wstring movedAside = MoveDamagedFileAside(path);
        if (!movedAside.empty()) {
            Log("WARNING: No usable backup for " + displayName + "; moved the damaged file aside as " + DisplayNameFor(movedAside) + ".");
            AddRecoveryNotice({ displayName, std::string(), WideToUtf8(FileNameOf(movedAside)) });
            return TomlFileLoadStatus::Missing;
        }
    }

    if (outError) *outError = primaryError;
    return TomlFileLoadStatus::Unrecoverable;
}

void RestoreFilesLeftAside(const std::wstring& directory) {
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> asideFiles;
    std::vector<std::wstring> unfinishedSaves;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(directory), error)) {
        std::error_code entryError;
        const std::wstring name = entry.path().filename().wstring();
        if (!OriginalNameOfTempSibling(name, L".rename-").empty() && entry.is_regular_file(entryError)) {
            asideFiles.emplace_back(entry.last_write_time(entryError), entry.path());
        } else if (std::wstring original = OriginalNameOfTempSibling(name, L".tmp-"); !original.empty()) {
            unfinishedSaves.push_back(std::move(original));
        }
    }

    std::sort(asideFiles.rbegin(), asideFiles.rend());
    for (const auto& [modified, asidePath] : asideFiles) {
        const std::wstring originalName = OriginalNameOfTempSibling(asidePath.filename().wstring(), L".rename-");
        if (std::find(unfinishedSaves.begin(), unfinishedSaves.end(), originalName) == unfinishedSaves.end()) {
            continue;
        }
        const std::filesystem::path original = asidePath.parent_path() / originalName;
        if (platform::GetPathKind(original.wstring()) == platform::PathKind::Missing &&
            platform::MovePath(asidePath.wstring(), original.wstring(), false)) {
            Log("Put back " + DisplayNameFor(original.wstring()) + ", which an interrupted save had left as " +
                WideToUtf8(asidePath.filename().wstring()) + ".");
        }
    }
}

bool KeepCopyOfUnloadedFile(const std::wstring& path) {
    std::string contents;
    const platform::FileReadResult readResult = platform::ReadWholeFile(path, contents);
    if (readResult == platform::FileReadResult::Missing) {
        return true;
    }
    const std::wstring copyPath = UnusedCorruptPathFor(path);
    if (readResult == platform::FileReadResult::Failed || !platform::WriteFileAtomically(copyPath, contents)) {
        Log("WARNING: Could not keep a copy of " + DisplayNameFor(path) + " (error " + std::to_string(platform::GetLastFileError()) + ").");
        return false;
    }
    Log("Kept " + DisplayNameFor(path) + ", which could not be loaded, as " + DisplayNameFor(copyPath) + ".");
    return true;
}

void AddUnloadedFileNotice(const std::wstring& path) { AddRecoveryNotice({ DisplayNameFor(path), std::string(), std::string() }); }

void RemoveStaleConfigTempFiles(const std::wstring& directory) {
    std::error_code error;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(directory), error)) {
        if (error) {
            break;
        }
        std::error_code entryError;
        if (!entry.is_regular_file(entryError) || entryError) {
            continue;
        }

        const std::wstring name = entry.path().filename().wstring();
        const std::wstring renamedFrom = OriginalNameOfTempSibling(name, L".rename-");
        if (renamedFrom.empty() && OriginalNameOfTempSibling(name, L".tmp-").empty()) {
            continue;
        }
        if (!renamedFrom.empty() && !std::filesystem::exists(entry.path().parent_path() / renamedFrom, entryError)) {
            continue;
        }

        const auto modified = entry.last_write_time(entryError);
        if (entryError || now - modified < kStaleTempFileAge) {
            continue;
        }

        if (std::filesystem::remove(entry.path(), entryError)) {
            Log("Removed leftover temp file from an interrupted save: " + DisplayNameFor(entry.path().wstring()));
        }
    }
}

std::vector<std::wstring> ListConfigBackupsNewestFirst() {
    std::vector<std::pair<long long, std::wstring>> snapshots;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(GetConfigBackupDirectory()), error)) {
        if (error) {
            break;
        }
        std::error_code entryError;
        if (!entry.is_regular_file(entryError) || entryError) {
            continue;
        }
        const std::wstring name = entry.path().filename().wstring();
        if (name.rfind(L"config_", 0) != 0 || entry.path().extension() != L".toml") {
            continue;
        }
        snapshots.emplace_back(SnapshotTimestampFromFileName(name), entry.path().wstring());
    }

    std::sort(snapshots.begin(), snapshots.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return a.second > b.second;
    });

    std::vector<std::wstring> paths;
    paths.reserve(snapshots.size());
    for (auto& snapshot : snapshots) {
        paths.push_back(std::move(snapshot.second));
    }
    return paths;
}

void BackupConfigFile() {
    PROFILE_SCOPE_CAT("Config Backup", "IO Operations");

    if (g_toolscreenPath.empty()) {
        Log("Cannot backup config, toolscreen path is not available.");
        return;
    }

    const std::wstring configPath = platform::JoinPath(g_toolscreenPath, L"config.toml");
    std::string contents;
    if (platform::ReadWholeFile(configPath, contents) != platform::FileReadResult::Ok) {
        Log("Config file could not be read, skipping backup.");
        return;
    }
    if (!IsTomlSourceIntact(contents)) {
        Log("Config file is not valid TOML, skipping backup so older snapshots are kept.");
        return;
    }

    const std::wstring backupDir = GetConfigBackupDirectory();
    std::error_code directoryError;
    std::filesystem::create_directory(std::filesystem::path(backupDir), directoryError);

    std::vector<std::wstring> snapshots = ListConfigBackupsNewestFirst();
    if (!snapshots.empty()) {
        std::string newest;
        if (platform::ReadWholeFile(snapshots.front(), newest) == platform::FileReadResult::Ok && newest == contents) {
            return;
        }
    }

    const auto timestamp =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::wstring backupPath = platform::JoinPath(backupDir, L"config_" + std::to_wstring(timestamp) + L".toml");
    if (!platform::WriteFileAtomically(backupPath, contents)) {
        Log("Failed to backup config file. Error code: " + std::to_string(platform::GetLastFileError()));
        return;
    }
    Log("Config backed up to: " + WideToUtf8(backupPath));

    snapshots = ListConfigBackupsNewestFirst();
    for (size_t i = kMaxConfigSnapshots; i < snapshots.size(); ++i) {
        if (platform::RemoveFile(snapshots[i])) {
            Log("Deleted old backup: " + WideToUtf8(snapshots[i]));
        } else {
            Log("Failed to delete old backup: " + WideToUtf8(snapshots[i]));
        }
    }
}

std::vector<ConfigRecoveryNotice> GetConfigRecoveryNotices() {
    std::lock_guard<std::mutex> lock(g_recoveryNoticesMutex);
    return g_recoveryNotices;
}

void ClearConfigRecoveryNotices() {
    std::lock_guard<std::mutex> lock(g_recoveryNoticesMutex);
    g_recoveryNotices.clear();
}
