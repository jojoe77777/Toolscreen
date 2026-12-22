#include "version.h"
#include <nlohmann/json.hpp>
#include "utils.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <windows.h>

std::string GetToolscreenVersionString() { return TOOLSCREEN_VERSION_STRING; }

int GetConfigVersion() { return CONFIG_VERSION; }

std::string GetFullVersionInfo() {
    std::ostringstream oss;
    oss << "Toolscreen v" << TOOLSCREEN_VERSION_STRING;
    return oss.str();
}

void LogVersionInfo() {
    std::string versionInfo = GetFullVersionInfo();
    Log("=== " + versionInfo + " ===");
    Log("Toolscreen Version: " + GetToolscreenVersionString());
    Log("Config Version: " + std::to_string(GetConfigVersion()));
}

void PrintVersionToStdout() {
    std::string versionInfo = GetFullVersionInfo();
    std::cout << versionInfo << std::endl;
    std::cout.flush();
}

// Weekly snapshots (24w14a) count as pre-releases of the version they led to. Also reads the ids of the Fabric and Quilt
// installers, such as fabric-loader-0.16.14-1.21.4. The result is not valid for an unknown id.
GameVersion ParseMinecraftVersionId(const std::string& id) {
    GameVersion result;
    std::smatch match;

    static const std::regex loaderRegex(R"(^(?:fabric|quilt)-loader-.+?-(\d+(?:\.\d|w\d).*)$)");
    if (std::regex_search(id, match, loaderRegex)) { return ParseMinecraftVersionId(match[1].str()); }

    static const std::regex releaseRegex(R"(^(\d{1,3})\.(\d{1,3})(?:\.(\d{1,3}))?(?:-([A-Za-z0-9._-]+))?)");
    if (std::regex_search(id, match, releaseRegex)) {
        result = GameVersion(std::stoi(match[1].str()), std::stoi(match[2].str()), match[3].matched ? std::stoi(match[3].str()) : 0);
        result.prerelease = match[4].matched;
        return result;
    }

    // First week (year * 100 + week) of the snapshots for each 1.x version. 1.13 was the first with GLFW.
    struct SnapshotRange {
        int firstWeek;
        int minor;
        int patch;
    };
    static constexpr SnapshotRange kSnapshotRanges[] = {
        { 1743, 13, 0 }, { 1830, 13, 1 }, { 1843, 14, 0 }, { 1934, 15, 0 }, { 2006, 16, 0 }, { 2027, 16, 2 },
        { 2045, 17, 0 }, { 2137, 18, 0 }, { 2203, 18, 2 }, { 2211, 19, 0 }, { 2224, 19, 1 }, { 2242, 19, 3 },
        { 2303, 19, 4 }, { 2312, 20, 0 }, { 2331, 20, 2 }, { 2340, 20, 3 }, { 2351, 20, 5 }, { 2418, 21, 0 },
        { 2433, 21, 2 }, { 2444, 21, 4 }, { 2502, 21, 5 }, { 2515, 21, 6 }, { 2531, 21, 9 }, { 2541, 21, 11 },
    };
    static const std::regex snapshotRegex(R"(^(\d\d)w(\d\d))");
    if (std::regex_search(id, match, snapshotRegex)) {
        const int week = std::stoi(match[1].str()) * 100 + std::stoi(match[2].str());
        for (const SnapshotRange& range : kSnapshotRanges) {
            if (week < range.firstWeek) { break; }
            result = GameVersion(1, range.minor, range.patch);
            result.prerelease = true;
        }
    }
    return result;
}

GameVersion ParseMinecraftVersionFromMMCPack(const std::wstring& mmcPackPath) {
    GameVersion result;

    try {
        // Open via std::filesystem::path so wide Win32 APIs are used.
        std::ifstream file(std::filesystem::path(mmcPackPath), std::ios::binary);
        if (!file.is_open()) {
            Log("Failed to open mmc-pack.json at: " + WideToUtf8(mmcPackPath));
            return result;
        }

        nlohmann::json jsonData = nlohmann::json::parse(file);
        file.close();

        if (jsonData.contains("components") && jsonData["components"].is_array()) {
            for (const auto& component : jsonData["components"]) {
                if (component.contains("cachedName") && component["cachedName"].is_string()) {
                    if (component["cachedName"].get<std::string>() == "Minecraft") {
                        if (component.contains("version") && component["version"].is_string()) {
                            std::string versionStr = component["version"].get<std::string>();

                            std::regex versionRegex(R"((\d+)\.(\d+)(?:\.(\d+))?(?:-([A-Za-z0-9._-]+))?)");
                            std::smatch match;

                            if (std::regex_search(versionStr, match, versionRegex)) {
                                try {
                                    result.major = std::stoi(match[1].str());
                                    result.minor = std::stoi(match[2].str());
                                    result.patch = (match.size() > 3 && match[3].matched) ? std::stoi(match[3].str()) : 0;
                                    result.prerelease = match.size() > 4 && match[4].matched;
                                    result.valid = true;

                                    std::ostringstream oss;
                                    oss << "Detected Minecraft version from mmc-pack.json: " << result.major << "." << result.minor << "."
                                        << result.patch;
                                    Log(oss.str());
                                    return result;
                                } catch (const std::exception& e) {
                                    Log(std::string("Failed to parse version from mmc-pack.json: ") + e.what());
                                }
                            } else if (result = ParseMinecraftVersionId(versionStr); result.valid) {
                                Log("Detected Minecraft version from mmc-pack.json: " + versionStr + " (" + std::to_string(result.major) +
                                    "." + std::to_string(result.minor) + "." + std::to_string(result.patch) + ")");
                                return result;
                            }
                        }
                    }
                }
            }
        }

        Log("Could not find Minecraft component in mmc-pack.json");
    } catch (const std::exception& e) { Log(std::string("Error parsing mmc-pack.json: ") + e.what()); }

    return result;
}

GameVersion GetGameVersionFromCommandLine() {
    GameVersion result;

    const std::wstring instMcDir = GetEnvironmentVariableWide(L"INST_MC_DIR");
    if (!instMcDir.empty()) {
        Log(L"INST_MC_DIR environment variable found: " + instMcDir);

        std::filesystem::path instPath(instMcDir);
        std::filesystem::path parentPath = instPath.parent_path();
        std::filesystem::path mmcPackPath = parentPath / L"mmc-pack.json";

        std::error_code ec;
        if (std::filesystem::exists(mmcPackPath, ec)) {
            Log(L"Found mmc-pack.json at: " + mmcPackPath.wstring());
            result = ParseMinecraftVersionFromMMCPack(mmcPackPath.wstring());
            if (result.valid) { return result; }
            Log("Failed to parse version from mmc-pack.json, falling back to command line");
        } else {
            Log(L"mmc-pack.json not found at: " + mmcPackPath.wstring());
        }
    }

    LPWSTR cmdLine = GetCommandLineW();
    if (!cmdLine) {
        Log("Failed to get command line");
        return result;
    }

    std::wstring cmdLineStr(cmdLine);
    Log(L"Command line: " + HideAccountArguments(cmdLineStr));

    std::wregex versionRegex(
        L"(?:--version[=\\s]+|-Dtoolscreen\\.minecraftVersion=)(\\d+)\\.(\\d+)(?:\\.(\\d+))?(?:-([A-Za-z0-9._-]+))?");
    std::wsmatch match;

    if (std::regex_search(cmdLineStr, match, versionRegex)) {
        try {
            result.major = std::stoi(match[1].str());
            result.minor = std::stoi(match[2].str());
            result.patch = (match.size() > 3 && match[3].matched) ? std::stoi(match[3].str()) : 0;
            result.prerelease = match.size() > 4 && match[4].matched;
            result.valid = true;

            std::ostringstream oss;
            oss << "Detected game version: " << result.major << "." << result.minor << "." << result.patch;
            if (result.prerelease) { oss << " (pre-release)"; }
            Log(oss.str());
        } catch (const std::exception& e) { Log(std::string("Failed to parse version numbers: ") + e.what()); }
    } else if (std::regex_search(cmdLineStr, match, std::wregex(L"(?:--version[=\\s]+|-Dtoolscreen\\.minecraftVersion=)([^\\s\"]+)"))) {
        const std::string versionId = WideToUtf8(match[1].str());
        result = ParseMinecraftVersionId(versionId);
        if (result.valid) {
            Log("Detected game version: " + versionId + " (" + std::to_string(result.major) + "." + std::to_string(result.minor) + "." +
                std::to_string(result.patch) + ")");
        } else {
            Log("Unknown game version: " + versionId);
        }
    } else {
        Log("No --version flag found in command line");
    }

    return result;
}

bool IsVersionInRange(const GameVersion& version, const GameVersion& minVer, const GameVersion& maxVer) {
    if (!version.valid) return false;
    return version >= minVer && version <= maxVer;
}

bool IsResolutionChangeSupported(const GameVersion& version) {
    if (!version.valid) { return false; }

    GameVersion minSupportedVersion(1, 13, 0);
    return version >= minSupportedVersion;
}

bool IsMinecraft26_2FinalOrNewer(const GameVersion& version) {
    if (!version.valid) { return false; }

    const bool is26_2Prerelease = version.major == 26 && version.minor == 2 && version.patch == 0 && version.prerelease;
    return !is26_2Prerelease && version >= GameVersion(26, 2, 0);
}
