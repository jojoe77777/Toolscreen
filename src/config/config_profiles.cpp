#include "config_file_safety.h"
#include "config_migration.h"
#include "config_toml.h"
#include "common/i18n.h"
#include "common/utils.h"
#include "features/ninjabrain_client.h"
#include "gui/gui.h"
#include "hooks/input_hook.h"
#include "render/mirror_thread.h"
#include "render/render.h"
#include "runtime/logic_thread.h"
#include "common/mode_dimensions.h"

#include <Windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

void ApplyKeyRepeatSettings();

ProfilesConfig g_profilesConfig;

namespace {

std::mutex g_profilesMutex;
// The active profile's file exists but could not be loaded, so it holds settings that g_config does not. Guarded by g_profilesMutex.
bool s_activeProfileNotLoaded = false;

static std::wstring GetProfilesDir() {
    return g_toolscreenPath + L"\\profiles";
}

static std::wstring GetProfilePath(const std::string& name) {
    return GetProfilesDir() + L"\\" + Utf8ToWide(name) + L".toml";
}

static std::wstring GetProfilesConfigPath() {
    return g_toolscreenPath + L"\\profiles.toml";
}

static bool ProfileNamesEqual(const std::string& a, const std::string& b) {
    if (a == b) return true;
    // Ignores case the way NTFS does, so two names that are equal here share one file.
    const std::wstring wideA = Utf8ToWide(a);
    const std::wstring wideB = Utf8ToWide(b);
    return CompareStringOrdinal(wideA.c_str(), -1, wideB.c_str(), -1, TRUE) == CSTR_EQUAL;
}

static void CopyColor(float dst[3], const float src[3]) {
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
}

static bool ColorsEqual(const float a[3], const float b[3]) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

static bool ProfileSectionsEqual(const ProfileSectionSelection& a, const ProfileSectionSelection& b) {
    return a == b;
}

static toml::array ProfileSectionsToTomlArray(const ProfileSectionSelection& sections) {
    toml::array values;
    if (sections.modes) values.push_back("modes");
    if (sections.mirrors) values.push_back("mirrors");
    if (sections.images) values.push_back("images");
    if (sections.windowOverlays) values.push_back("window_overlays");
    if (sections.browserOverlays) values.push_back("browser_overlays");
    if (sections.ninjabrainOverlay) values.push_back("ninjabrain_overlay");
    if (sections.hotkeys) values.push_back("hotkeys");
    if (sections.inputsMouse) values.push_back("inputs_mouse");
    if (sections.captureWindow) values.push_back("capture_window");
    if (sections.settings) values.push_back("settings");
    if (sections.appearance) values.push_back("appearance");
    return values;
}

static ProfileSectionSelection ProfileSectionsFromToml(const toml::node* node) {
    ProfileSectionSelection sections;
    const toml::array* arr = node != nullptr ? node->as_array() : nullptr;
    if (arr == nullptr) {
        return sections;
    }

    sections = ProfileSectionSelection{};
    sections.modes = false;
    sections.mirrors = false;
    sections.images = false;
    sections.windowOverlays = false;
    sections.browserOverlays = false;
    sections.ninjabrainOverlay = false;
    sections.hotkeys = false;
    sections.inputsMouse = false;
    sections.captureWindow = false;
    sections.settings = false;
    sections.appearance = false;

    for (const auto& entry : *arr) {
        const std::string value = entry.value_or(std::string());
        if (value == "modes") sections.modes = true;
        else if (value == "mirrors") sections.mirrors = true;
        else if (value == "images") sections.images = true;
        else if (value == "window_overlays") sections.windowOverlays = true;
        else if (value == "browser_overlays") sections.browserOverlays = true;
        else if (value == "ninjabrain_overlay") sections.ninjabrainOverlay = true;
        else if (value == "hotkeys") sections.hotkeys = true;
        else if (value == "inputs_mouse") sections.inputsMouse = true;
        else if (value == "capture_window") sections.captureWindow = true;
        else if (value == "settings") sections.settings = true;
        else if (value == "appearance") sections.appearance = true;
    }

    return sections;
}

static bool RenamePathReplacingExisting(const std::wstring& fromPath, const std::wstring& toPath) {
    if (fromPath == toPath) {
        return true;
    }

    if (MovePathWithRetries(fromPath, toPath, MOVEFILE_REPLACE_EXISTING)) {
        return true;
    }

    if (_wcsicmp(fromPath.c_str(), toPath.c_str()) != 0) {
        return false;
    }

    const std::wstring tempPath = MakeTempSiblingPath(fromPath, L".rename-");
    if (!MovePathWithRetries(fromPath, tempPath, MOVEFILE_REPLACE_EXISTING)) {
        return false;
    }

    if (MovePathWithRetries(tempPath, toPath, MOVEFILE_REPLACE_EXISTING)) {
        return true;
    }

    MovePathWithRetries(tempPath, fromPath, MOVEFILE_REPLACE_EXISTING);
    return false;
}

static bool EnsureProfilesDirExists() {
    std::error_code createError;
    std::filesystem::create_directories(std::filesystem::path(GetProfilesDir()), createError);
    std::error_code error;
    if (std::filesystem::is_directory(std::filesystem::path(GetProfilesDir()), error)) {
        return true;
    }
    Log("WARNING: Could not create the profiles folder (error " + std::to_string(createError.value()) + ").");
    return false;
}

// A profile file holds defaults for the sections it does not own, so it also lists the ones it does. Without the list, a
// profile missing from profiles.toml would load those defaults over the shared settings.
constexpr const char* kProfileSectionsKey = "profileSections";

static bool WriteProfileFile(const std::string& name, const ProfileSectionSelection& sections, const std::string& configToml) {
    std::error_code dirError;
    std::filesystem::create_directories(std::filesystem::path(GetProfilesDir()), dirError);

    return WriteTomlFileSafely(GetProfilePath(name), [&](std::ostream& out) {
        toml::table header;
        header.insert(kProfileSectionsKey, ProfileSectionsToTomlArray(sections));
        out << header << "\n" << configToml;
        return true;
    });
}

static bool IsReadOnlyFile(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0;
}

static bool SaveProfileFile(const std::string& name, const ProfileSectionSelection& sections, const Config& config) {
    std::string configToml;
    return SerializeConfigToTomlString(config, configToml) && WriteProfileFile(name, sections, configToml);
}

static bool ReadProfileFile(const std::string& name, std::string& outSource, toml::table& outTable) {
    std::ifstream in(std::filesystem::path(GetProfilePath(name)), std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    outSource = buffer.str();

    std::string error;
    return ParseTomlSource(outSource, outTable, error);
}

static bool WriteTomlTableAtomically(const toml::table& tbl, const std::wstring& path) {
    std::error_code dirError;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), dirError);

    return WriteTomlFileSafely(path, [&tbl](std::ostream& out) {
        out << tbl;
        return true;
    });
}

static ProfileMetadata* FindProfileMetadataLocked(const std::string& name) {
    for (auto& pm : g_profilesConfig.profiles) {
        if (ProfileNamesEqual(pm.name, name)) {
            return &pm;
        }
    }
    return nullptr;
}

static const ProfileMetadata* FindProfileMetadataLockedConst(const std::string& name) {
    for (const auto& pm : g_profilesConfig.profiles) {
        if (ProfileNamesEqual(pm.name, name)) {
            return &pm;
        }
    }
    return nullptr;
}

static std::string ResolveTrackedProfileNameLocked(const std::string& name) {
    const ProfileMetadata* pm = FindProfileMetadataLockedConst(name);
    return pm ? pm->name : std::string();
}

static bool TryGetProfileMetadataLocked(const std::string& name, ProfileMetadata& outMetadata) {
    if (const ProfileMetadata* pm = FindProfileMetadataLockedConst(name)) {
        outMetadata = *pm;
        return true;
    }
    return false;
}

static bool ProfileNameExistsLocked(const std::string& name, const std::string& excludeName = std::string()) {
    for (const auto& pm : g_profilesConfig.profiles) {
        if (!excludeName.empty() && ProfileNamesEqual(pm.name, excludeName)) {
            continue;
        }
        if (ProfileNamesEqual(pm.name, name)) {
            return true;
        }
    }
    return false;
}

static bool LoadProfileConfigFromPath(const std::wstring& path, Config& profileConfig) {
    std::error_code error;
    if (!std::filesystem::exists(std::filesystem::path(path), error)) {
        return false;
    }
    if (!LoadConfigFromTomlFile(path, profileConfig)) {
        return false;
    }
    MigrateConfigToCurrentVersion(profileConfig);
    return true;
}

static std::vector<std::string> ListProfilesOnDiskLocked() {
    std::vector<std::string> names;
    std::error_code error;
    const std::filesystem::path profilesDir = GetProfilesDir();
    if (!std::filesystem::exists(profilesDir, error)) {
        return names;
    }

    for (const auto& entry : std::filesystem::directory_iterator(profilesDir, error)) {
        if (error) {
            break;
        }
        if (!entry.is_regular_file(error) || error) {
            continue;
        }
        if (entry.path().extension() != L".toml") {
            continue;
        }
        names.push_back(WideToUtf8(entry.path().stem().wstring()));
    }

    std::sort(names.begin(), names.end());
    return names;
}

static TomlFileLoadStatus ReadProfilesConfigFile(ProfilesConfig& loaded) {
    const auto parseProfilesConfig = [&loaded](const std::string& source, std::string& error) {
        toml::table tbl;
        if (!ParseTomlSource(source, tbl, error)) {
            return false;
        }

        loaded = ProfilesConfig();
        loaded.activeProfile = tbl["activeProfile"].value_or(std::string(kDefaultProfileName));
        if (auto arr = tbl["profile"].as_array()) {
            for (const auto& elem : *arr) {
                if (auto t = elem.as_table()) {
                    ProfileMetadata pm;
                    pm.name = (*t)["name"].value_or(std::string(""));
                    if (auto colorArr = (*t)["color"].as_array(); colorArr && colorArr->size() >= 3) {
                        pm.color[0] = (*colorArr)[0].value_or(kDefaultProfileColor[0]);
                        pm.color[1] = (*colorArr)[1].value_or(kDefaultProfileColor[1]);
                        pm.color[2] = (*colorArr)[2].value_or(kDefaultProfileColor[2]);
                    }
                    pm.sections = ProfileSectionsFromToml((*t).get("sections"));
                    const bool duplicate = std::any_of(loaded.profiles.begin(), loaded.profiles.end(),
                                                       [&](const ProfileMetadata& other) { return ProfileNamesEqual(other.name, pm.name); });
                    if (!pm.name.empty() && !duplicate) {
                        loaded.profiles.push_back(pm);
                    }
                }
            }
        }
        return true;
    };

    std::string loadError;
    const TomlFileLoadStatus status = LoadTomlFileWithRecovery(GetProfilesConfigPath(), {}, parseProfilesConfig, &loadError);
    if (status != TomlFileLoadStatus::Loaded && status != TomlFileLoadStatus::Recovered) {
        if (status == TomlFileLoadStatus::Unrecoverable) {
            Log("WARNING: profiles.toml could not be loaded (" + loadError + ").");
        }
        loaded = ProfilesConfig();
    }
    return status;
}

static TomlFileLoadStatus LoadProfilesConfigLocked() {
    ProfilesConfig loaded;
    const TomlFileLoadStatus status = ReadProfilesConfigFile(loaded);
    g_profilesConfig = std::move(loaded);
    return status;
}

static void BuildProfilesConfigToml(toml::table& tbl) {
    tbl.insert("activeProfile", g_profilesConfig.activeProfile);

    toml::array profilesArr;
    for (const auto& pm : g_profilesConfig.profiles) {
        toml::table pt;
        pt.insert("name", pm.name);
        toml::array colorArr;
        colorArr.push_back(pm.color[0]);
        colorArr.push_back(pm.color[1]);
        colorArr.push_back(pm.color[2]);
        pt.insert("color", colorArr);
        pt.insert("sections", ProfileSectionsToTomlArray(pm.sectionsGuessed ? pm.sectionsOnDisk : pm.sections));
        profilesArr.push_back(pt);
    }
    tbl.insert("profile", profilesArr);
}

static bool SaveProfilesConfigLocked() {
    toml::table tbl;
    BuildProfilesConfigToml(tbl);
    return WriteTomlTableAtomically(tbl, GetProfilesConfigPath());
}

static bool ProfilesConfigMatchesLocked(const std::vector<ProfileMetadata>& profiles, const std::string& activeProfile) {
    if (g_profilesConfig.activeProfile != activeProfile) {
        return false;
    }
    if (g_profilesConfig.profiles.size() != profiles.size()) {
        return false;
    }

    for (size_t i = 0; i < profiles.size(); ++i) {
        if (g_profilesConfig.profiles[i].name != profiles[i].name) {
            return false;
        }
        if (!ColorsEqual(g_profilesConfig.profiles[i].color, profiles[i].color)) {
            return false;
        }
        if (!ProfileSectionsEqual(g_profilesConfig.profiles[i].sections, profiles[i].sections)) {
            return false;
        }
        if (g_profilesConfig.profiles[i].sectionsGuessed != profiles[i].sectionsGuessed ||
            !ProfileSectionsEqual(g_profilesConfig.profiles[i].sectionsOnDisk, profiles[i].sectionsOnDisk)) {
            return false;
        }
    }

    return true;
}

// Another game instance may have rewritten profiles.toml. Takes over its list before a profile operation saves ours, so
// its profiles, colors and sections are kept.
static void MergeProfilesFromDiskLocked() {
    ProfilesConfig onDisk;
    if (ReadProfilesConfigFile(onDisk) != TomlFileLoadStatus::Loaded) {
        return;
    }

    for (auto& pm : onDisk.profiles) {
        std::string source;
        toml::table tbl;
        if (ReadProfileFile(pm.name, source, tbl) && tbl[kProfileSectionsKey].is_array()) {
            pm.sections = ProfileSectionsFromToml(tbl.get(kProfileSectionsKey));
        }
    }

    for (const auto& known : g_profilesConfig.profiles) {
        const bool active = ProfileNamesEqual(known.name, g_profilesConfig.activeProfile);
        const auto it = std::find_if(onDisk.profiles.begin(), onDisk.profiles.end(),
                                     [&](const ProfileMetadata& pm) { return ProfileNamesEqual(pm.name, known.name); });
        std::error_code existsError;
        if (it == onDisk.profiles.end()) {
            if (active || std::filesystem::exists(std::filesystem::path(GetProfilePath(known.name)), existsError)) {
                onDisk.profiles.push_back(known);
            }
        } else if (active) {
            // g_config and g_sharedConfig are already split by these sections.
            it->name = known.name;
            if (known.sectionsGuessed && !ProfileSectionsEqual(it->sections, known.sections)) {
                it->sectionsGuessed = true;
                it->sectionsOnDisk = it->sections;
            }
            it->sections = known.sections;
        }
    }

    if (!ProfilesConfigMatchesLocked(onDisk.profiles, g_profilesConfig.activeProfile)) {
        g_profilesConfig.profiles = std::move(onDisk.profiles);
    }
}

static bool SyncProfilesConfigWithDiskLocked(bool seedFromCurrentConfigIfEmpty, bool metadataReadable) {
    if (!EnsureProfilesDirExists()) {
        // An untracked profile sends every edit to config.toml.
        g_profilesConfig.profiles.clear();
        return false;
    }

    std::vector<std::string> profileNames = ListProfilesOnDiskLocked();
    if (profileNames.empty() && seedFromCurrentConfigIfEmpty) {
        Config defaultProfile;
        defaultProfile = Config{};
        ApplyProfileFields(g_config, defaultProfile);
        defaultProfile.configVersion = g_config.configVersion;
        MigrateConfigToCurrentVersion(defaultProfile);
        if (!SaveProfileFile(kDefaultProfileName, ProfileSectionSelection{}, defaultProfile)) {
            Log("EnsureProfilesConfigReady: failed to seed default profile file");
            g_profilesConfig.profiles.clear();
            return false;
        }
        profileNames.push_back(kDefaultProfileName);
    }

    if (profileNames.empty()) {
        g_profilesConfig = ProfilesConfig();
        return false;
    }

    std::vector<ProfileMetadata> normalizedProfiles;
    normalizedProfiles.reserve(profileNames.size());
    for (const auto& profileName : profileNames) {
        ProfileMetadata normalized;
        normalized.name = profileName;
        normalized.sectionsGuessed = !metadataReadable;
        if (const ProfileMetadata* existing = FindProfileMetadataLockedConst(profileName)) {
            CopyColor(normalized.color, existing->color);
            normalized.sections = existing->sections;
        }

        std::string source;
        toml::table tbl;
        if (ReadProfileFile(profileName, source, tbl)) {
            if (tbl[kProfileSectionsKey].is_array()) {
                normalized.sections = ProfileSectionsFromToml(tbl.get(kProfileSectionsKey));
                normalized.sectionsGuessed = false;
            } else if (normalized.sections != ProfileSectionSelection{} && !IsReadOnlyFile(GetProfilePath(profileName))) {
                // Saved by an older version, which kept the list only in profiles.toml. A profile that the user locked
                // keeps using that list, because each failed write would hold up the start of the game.
                WriteProfileFile(profileName, normalized.sections, source);
            }
        }
        normalizedProfiles.push_back(normalized);
    }

    auto findOnDisk = [&](const std::string& name) {
        for (const auto& pm : normalizedProfiles) {
            if (ProfileNamesEqual(pm.name, name)) return pm.name;
        }
        return std::string();
    };
    std::string resolvedActiveProfile = findOnDisk(g_profilesConfig.activeProfile);
    if (resolvedActiveProfile.empty()) {
        Log("The file of the active profile '" + g_profilesConfig.activeProfile + "' is missing, so another profile is used.");
        resolvedActiveProfile = findOnDisk(kDefaultProfileName);
    }
    if (resolvedActiveProfile.empty()) {
        resolvedActiveProfile = normalizedProfiles.front().name;
    }

    if (!ProfilesConfigMatchesLocked(normalizedProfiles, resolvedActiveProfile)) {
        g_profilesConfig.profiles = std::move(normalizedProfiles);
        g_profilesConfig.activeProfile = resolvedActiveProfile;
        if (metadataReadable && !SaveProfilesConfigLocked()) {
            Log("EnsureProfilesConfigReady: failed to persist rebuilt profiles metadata");
        }
    }

    return true;
}

static bool SaveProfileSnapshotLocked(const std::string& name, const ProfileSectionSelection& sections, const Config& configSnapshot) {
    if (!EnsureProfilesDirExists()) {
        return false;
    }
    if (s_activeProfileNotLoaded && ProfileNamesEqual(name, g_profilesConfig.activeProfile)) {
        if (!KeepCopyOfUnloadedFile(GetProfilePath(name))) {
            return false;
        }
        s_activeProfileNotLoaded = false;
    }
    Config normalizedSnapshot = configSnapshot;
    normalizedSnapshot.configVersion = GetConfigVersion();
    if (const ProfileMetadata* tracked = FindProfileMetadataLockedConst(name); tracked && tracked->sectionsGuessed) {
        // The next launch would trust a list in the file over the one in profiles.toml, so do not write a guess.
        return SaveConfigToTomlFile(normalizedSnapshot, GetProfilePath(name));
    }
    return SaveProfileFile(name, sections, normalizedSnapshot);
}

} // namespace

bool IsValidProfileName(const std::string& name) {
    if (name.empty()) return false;
    for (char c : name) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return false;
    }
    if (name.front() == ' ' || name.back() == ' ' || name.back() == '.') return false;
    static const std::vector<std::string> reserved = {
        "CON", "PRN", "AUX", "NUL",
        "COM1","COM2","COM3","COM4","COM5","COM6","COM7","COM8","COM9",
        "LPT1","LPT2","LPT3","LPT4","LPT5","LPT6","LPT7","LPT8","LPT9"
    };
    std::string upper = name;
    for (auto& c : upper) c = (char)toupper((unsigned char)c);
    for (const auto& r : reserved) {
        if (upper == r) return false;
    }
    if (name.find("..") != std::string::npos) return false;
    return true;
}

bool IsProfileNameTaken(const std::string& name, const std::string& exceptName) {
    // No lock, like the profile list in the GUI: a save on another thread holds it while it writes.
    return ProfileNameExistsLocked(name, exceptName);
}

void ApplyProfileFields(const Config& src, Config& dst) {
    ApplyProfileFields(src, dst, ProfileSectionSelection{});
}

void ApplyProfileFields(const Config& src, Config& dst, const ProfileSectionSelection& sections) {
    if (sections.mirrors) {
        dst.mirrors = src.mirrors;
        dst.mirrorGroups = src.mirrorGroups;
        dst.mirrorGammaMode = src.mirrorGammaMode;
    }
    if (sections.images) {
        dst.images = src.images;
    }
    if (sections.windowOverlays) {
        dst.windowOverlays = src.windowOverlays;
    }
    if (sections.browserOverlays) {
        dst.browserOverlays = src.browserOverlays;
    }
    if (sections.ninjabrainOverlay) {
        dst.ninjabrainOverlay = src.ninjabrainOverlay;
    }
    if (sections.modes) {
        dst.modes = src.modes;
        dst.eyezoom = src.eyezoom;
        dst.defaultMode = src.defaultMode;
    }
    if (sections.hotkeys) {
        dst.hotkeys = src.hotkeys;
        dst.sensitivityHotkeys = src.sensitivityHotkeys;
        dst.guiHotkey = src.guiHotkey;
        dst.borderlessHotkey = src.borderlessHotkey;
        dst.imageOverlaysHotkey = src.imageOverlaysHotkey;
        dst.windowOverlaysHotkey = src.windowOverlaysHotkey;
        dst.ninjabrainOverlayHotkey = src.ninjabrainOverlayHotkey;
    }
    if (sections.inputsMouse) {
        dst.keyRebinds = src.keyRebinds;
        dst.cursors = src.cursors;
        dst.cursorTrail = src.cursorTrail;
        dst.allowCursorEscape = src.allowCursorEscape;
        dst.confineCursor = src.confineCursor;
        dst.mouseSensitivity = src.mouseSensitivity;
        dst.windowsMouseSpeed = src.windowsMouseSpeed;
        dst.useSystemKeyRepeat = src.useSystemKeyRepeat;
        dst.keyRepeatStartDelay = src.keyRepeatStartDelay;
        dst.keyRepeatDelay = src.keyRepeatDelay;
        dst.keyRepeatLegacyAuto = src.keyRepeatLegacyAuto;
    }
    if (sections.captureWindow) {
        dst.autoBorderless = src.autoBorderless;
        dst.hideAnimationsInGame = src.hideAnimationsInGame;
        dst.captureFakeCursor = src.captureFakeCursor;
        dst.limitCaptureFramerate = src.limitCaptureFramerate;
        dst.obsFramerate = src.obsFramerate;
        dst.restoreWindowedModeOnFullscreenExit = src.restoreWindowedModeOnFullscreenExit;
        dst.disableFullscreenPrompt = src.disableFullscreenPrompt;
        dst.startupIndicatorMode = src.startupIndicatorMode;
        dst.startupIndicatorImagePath = src.startupIndicatorImagePath;
        dst.startupIndicatorScale = src.startupIndicatorScale;
    }
    if (sections.settings) {
        dst.debug = src.debug;
        dst.fpsLimit = src.fpsLimit;
        dst.fpsLimitOnVulkan = src.fpsLimitOnVulkan;
        dst.fpsLimitSleepThreshold = src.fpsLimitSleepThreshold;
        dst.disableHookChaining = src.disableHookChaining;
    }
    if (sections.appearance) {
        dst.fontPath = src.fontPath;
        dst.lang = src.lang;
        dst.appearance = src.appearance;
        dst.basicModeEnabled = src.basicModeEnabled;
    }
}

static void ExtractProfileConfig(const Config& full, const ProfileSectionSelection& sections, Config& profile) {
    profile = Config{};
    ApplyProfileFields(full, profile, sections);
    profile.configVersion = GetConfigVersion();
}

static void UpdateSharedConfigFromMergedConfig(const Config& mergedConfig, const ProfileSectionSelection& activeSections) {
    Config updatedShared = mergedConfig;
    ApplyProfileFields(g_sharedConfig, updatedShared, activeSections);
    updatedShared.configVersion = GetConfigVersion();
    g_sharedConfig = std::move(updatedShared);
}

static void ApplyProfileSwitchRuntimeConfig(const Config& previousConfig) {
    if (!LoadTranslation(g_config.lang)) {
        Log("SwitchProfile: failed to load translations for '" + g_config.lang + "'");
    }

    SaveTheme();

    if (ImGui::GetCurrentContext() != nullptr) {
        ApplyAppearanceConfig();
    }

    RequestDynamicGuiFontRefresh(true);
    SetOverlayTextFontSize(g_config.eyezoom.textFontSize);
    InvalidateRebindIndicatorTexture();

    ApplyKeyRepeatSettings();

    if (previousConfig.keyRebinds.enabled != g_config.keyRebinds.enabled) {
        const HWND hwnd = g_minecraftHwnd.load(std::memory_order_relaxed);
        if (g_config.keyRebinds.enabled) {
            ReleaseHeldPassthroughRebindSources(hwnd);
        } else {
            ReleaseRebindOutputs(hwnd);
        }
    }

    if (g_config.confineCursor) {
        ApplyConfineCursorToGameWindow();
    } else {
        ClipCursorDirect(NULL);
    }

    SetGlobalMirrorGammaMode(g_config.mirrorGammaMode);

    const bool previousNinjabrainEnabled = previousConfig.ninjabrainOverlay.enabled;
    const bool currentNinjabrainEnabled = g_config.ninjabrainOverlay.enabled;
    if (!currentNinjabrainEnabled) {
        if (previousNinjabrainEnabled) {
            StopNinjabrainClientAsync();
        }
        return;
    }

    if (!previousNinjabrainEnabled) {
        StartNinjabrainClient();
        return;
    }

    if (previousConfig.ninjabrainOverlay.apiBaseUrl != g_config.ninjabrainOverlay.apiBaseUrl) {
        RestartNinjabrainClientAsync();
    }
}

void SaveProfile(const std::string& name) {
    ProfileMetadata metadata;
    std::string resolvedName = name;
    {
        std::lock_guard<std::mutex> lock(g_profilesMutex);
        const std::string trackedName = ResolveTrackedProfileNameLocked(name);
        if (!trackedName.empty()) {
            resolvedName = trackedName;
        }
        metadata.name = resolvedName;
        (void)TryGetProfileMetadataLocked(resolvedName, metadata);
    }

    Config profileConfig;
    ExtractProfileConfig(g_config, metadata.sections, profileConfig);

    std::lock_guard<std::mutex> lock(g_profilesMutex);
    if (!SaveProfileSnapshotLocked(resolvedName, metadata.sections, profileConfig)) {
        Log("SaveProfile: failed to write profile '" + resolvedName + "'");
    }
}

bool SaveProfileSnapshot(const std::string& name, const Config& configSnapshot) {
    std::lock_guard<std::mutex> lock(g_profilesMutex);
    ProfileMetadata metadata;
    (void)TryGetProfileMetadataLocked(name, metadata);
    return SaveProfileSnapshotLocked(name, metadata.sections, configSnapshot);
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
std::unique_lock<std::mutex> LockProfilesForTest() { return std::unique_lock<std::mutex>(g_profilesMutex); }
#endif

bool SaveProfileSnapshotIfTracked(const std::string& name, const Config& configSnapshot, bool* outTracked, bool processExiting) {
    std::unique_lock<std::mutex> lock(g_profilesMutex, std::defer_lock);
    if (processExiting) {
        // A save thread that Windows ended may still own the lock, and nothing else runs any more.
        (void)lock.try_lock();
    } else {
        lock.lock();
    }

    ProfileMetadata metadata;
    const bool tracked = TryGetProfileMetadataLocked(name, metadata);
    if (outTracked) *outTracked = tracked;
    if (!tracked) {
        return false;
    }
    return SaveProfileSnapshotLocked(metadata.name, metadata.sections, configSnapshot);
}

bool LoadProfile(const std::string& name) {
    std::wstring path;
    ProfileMetadata metadata;
    {
        std::lock_guard<std::mutex> lock(g_profilesMutex);
        const std::string trackedName = ResolveTrackedProfileNameLocked(name);
        const std::string resolvedName = trackedName.empty() ? name : trackedName;
        metadata.name = resolvedName;
        (void)TryGetProfileMetadataLocked(resolvedName, metadata);
        path = GetProfilePath(resolvedName);
    }

    Config profileConfig;
    const bool loaded = LoadProfileConfigFromPath(path, profileConfig);
    {
        std::lock_guard<std::mutex> lock(g_profilesMutex);
        if (ProfileNamesEqual(metadata.name, g_profilesConfig.activeProfile)) {
            s_activeProfileNotLoaded = !loaded;
        }
    }
    if (!loaded) {
        Log("LoadProfile: failed to parse profile '" + name + "', using current config");
        std::error_code error;
        if (std::filesystem::exists(std::filesystem::path(path), error)) {
            AddUnloadedFileNotice(path);
        }
        return false;
    }

    Config mergedConfig = g_sharedConfig;
    ApplyProfileFields(profileConfig, mergedConfig, metadata.sections);
    g_config = std::move(mergedConfig);
    return true;
}

bool LoadProfilesConfig() {
    std::lock_guard<std::mutex> lock(g_profilesMutex);
    const TomlFileLoadStatus status = LoadProfilesConfigLocked();
    return status == TomlFileLoadStatus::Loaded || status == TomlFileLoadStatus::Recovered;
}

std::string FindHeldConfigFile() {
    if (g_toolscreenPath.empty()) return std::string();
    if (IsFileHeldByOtherProgram(g_toolscreenPath + L"\\config.toml")) return "config.toml";
    if (IsFileHeldByOtherProgram(GetProfilesConfigPath())) return "profiles.toml";

    std::string activeProfile = kDefaultProfileName;
    std::ostringstream source;
    source << std::ifstream(std::filesystem::path(GetProfilesConfigPath()), std::ios::binary).rdbuf();
    toml::table tbl;
    std::string ignored;
    if (ParseTomlSource(source.str(), tbl, ignored)) { activeProfile = tbl["activeProfile"].value_or(activeProfile); }
    return IsFileHeldByOtherProgram(GetProfilePath(activeProfile)) ? "profile " + activeProfile : std::string();
}

void SaveProfilesConfig() {
    std::lock_guard<std::mutex> lock(g_profilesMutex);
    if (!SaveProfilesConfigLocked()) {
        Log("SaveProfilesConfig: failed to write profiles metadata");
    }
}

bool EnsureProfilesConfigReady() {
    std::lock_guard<std::mutex> lock(g_profilesMutex);
    // A profiles.toml that exists but could not be read, such as one another program has locked, still holds the active
    // profile and the colors. Rebuild the list in memory only.
    const bool readable = LoadProfilesConfigLocked() != TomlFileLoadStatus::Unrecoverable;
    return SyncProfilesConfigWithDiskLocked(true, readable);
}

bool SwitchProfile(const std::string& newProfileName) {
    // A save that is still writing would put its older snapshot over the profile saved below.
    if (!WaitForConfigSaveIdle(3000)) {
        Log("SwitchProfile: a config save is still running, not switching to '" + newProfileName + "'");
        return false;
    }

    const Config previousConfig = g_config;
    Config oldProfileConfig;
    Config newProfileConfig;
    ProfileMetadata previousProfileMetadata;
    ProfileMetadata newProfileMetadata;
    std::string resolvedNewProfileName;
    bool failedToSavePreviousProfile = false;
    bool failedToSaveProfilesMetadata = false;

    const bool pendingConfigSave = g_configIsDirty.load(std::memory_order_acquire);

    {
        std::lock_guard<std::mutex> lock(g_profilesMutex);
        MergeProfilesFromDiskLocked();
        resolvedNewProfileName = ResolveTrackedProfileNameLocked(newProfileName);
        if (resolvedNewProfileName.empty()) {
            resolvedNewProfileName = newProfileName;
        }

        newProfileMetadata.name = resolvedNewProfileName;
        (void)TryGetProfileMetadataLocked(resolvedNewProfileName, newProfileMetadata);

        if (!LoadProfileConfigFromPath(GetProfilePath(resolvedNewProfileName), newProfileConfig)) {
            Log("LoadProfile: failed to parse profile '" + resolvedNewProfileName + "', using current config");
            return false;
        }

        const std::string previousTrackedProfileName = ResolveTrackedProfileNameLocked(g_profilesConfig.activeProfile);
        const std::string previousProfileName = previousTrackedProfileName.empty() ? g_profilesConfig.activeProfile : previousTrackedProfileName;

        previousProfileMetadata.name = previousProfileName;
        (void)TryGetProfileMetadataLocked(previousProfileName, previousProfileMetadata);

        if (!previousProfileName.empty()) {
            UpdateSharedConfigFromMergedConfig(g_config, previousProfileMetadata.sections);
            ExtractProfileConfig(g_config, previousProfileMetadata.sections, oldProfileConfig);
        }

        // Without edits there is nothing to put in the place of a file that could not be loaded.
        const bool leaveFileAlone = s_activeProfileNotLoaded && !pendingConfigSave;
        if (!previousProfileName.empty() && !leaveFileAlone &&
            !SaveProfileSnapshotLocked(previousProfileName, previousProfileMetadata.sections, oldProfileConfig)) {
            failedToSavePreviousProfile = true;
        }

        g_profilesConfig.activeProfile = resolvedNewProfileName;
        s_activeProfileNotLoaded = false;
        if (!SaveProfilesConfigLocked()) {
            failedToSaveProfilesMetadata = true;
        }
    }

    if (failedToSavePreviousProfile) {
        Log("SwitchProfile: failed to save previous profile before switching");
    }
    if (failedToSaveProfilesMetadata) {
        Log("SwitchProfile: failed to save profiles metadata");
    }

    g_config = g_sharedConfig;
    ApplyProfileFields(newProfileConfig, g_config, newProfileMetadata.sections);

    RemoveInvalidHotkeyModeReferences(g_config);
    ResetAllHotkeySecondaryModes(g_config);

    {
        std::lock_guard<std::mutex> lock(g_hotkeyMainKeysMutex);
        RebuildHotkeyMainKeys_Internal();
    }

    InvalidateConfigLookupCaches();

    {
        std::lock_guard<std::mutex> imgLock(g_userImagesMutex);
        std::lock_guard<std::mutex> delLock(g_texturesToDeleteMutex);
        for (const auto& [id, inst] : g_userImages) {
            if (inst.isAnimated) {
                for (GLuint tex : inst.frameTextures) {
                    if (tex != 0) {
                        g_texturesToDelete.push_back(tex);
                    }
                }
            } else if (inst.textureId != 0) {
                g_texturesToDelete.push_back(inst.textureId);
            }
        }
        g_userImages.clear();
        g_hasTexturesToDelete.store(true, std::memory_order_release);
    }

    CancelAllImageLoads();

    // Something that has another picture in this profile must not keep the old one if the new one cannot be loaded. An entry
    // without a picture removes it.
    {
        std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
        const auto removePicture = [](DecodedImageData::Type type, const std::string& id) {
            DecodedImageData removed;
            removed.type = type;
            removed.id = id;
            g_decodedImagesQueue.push_back(std::move(removed));
        };
        for (const auto& mode : g_config.modes) {
            for (const auto& previousMode : previousConfig.modes) {
                if (previousMode.id == mode.id && previousMode.background.image != mode.background.image) {
                    removePicture(DecodedImageData::Type::Background, mode.id);
                }
            }
        }
        for (const auto& image : g_config.images) {
            for (const auto& previousImage : previousConfig.images) {
                if (previousImage.name == image.name && previousImage.path != image.path) {
                    removePicture(DecodedImageData::Type::UserImage, image.name);
                }
            }
        }
    }

    g_allImagesLoaded = false;
    g_pendingImageLoad = true;

    RecalculateModeDimensions();
    RequestScreenMetricsRecalculation();
    PublishGuiConfigSnapshot();

    {
        std::lock_guard<std::mutex> lock(g_modeIdMutex);
        g_currentModeId = g_config.defaultMode;
        PublishCurrentModeIdBuffer(g_config.defaultMode);
    }
    ClearTempSensitivityOverride();

    // This path skips SwitchToMode, so the game has to be told about the new mode's size here.
    if (const auto snapshot = GetConfigSnapshot()) {
        if (const ModeConfig* mode = GetModeFromSnapshotOrFallback(*snapshot, g_config.defaultMode)) {
            RequestWindowClientResize(g_minecraftHwnd.load(std::memory_order_relaxed), mode->width, mode->height, "profile_switch");
        }
    }

    WriteCurrentModeToFile(g_config.defaultMode);
    ApplyProfileSwitchRuntimeConfig(previousConfig);
    if (pendingConfigSave) { g_configIsDirty.store(true, std::memory_order_release); }
    return true;
}

bool CreateNewProfile(const std::string& name) {
    if (!IsValidProfileName(name)) return false;

    Config profileConfig;
    ExtractProfileConfig(g_config, ProfileSectionSelection{}, profileConfig);

    std::lock_guard<std::mutex> lock(g_profilesMutex);
    MergeProfilesFromDiskLocked();
    if (ProfileNameExistsLocked(name)) return false;
    if (!SaveProfileSnapshotLocked(name, ProfileSectionSelection{}, profileConfig)) return false;

    ProfileMetadata pm;
    pm.name = name;
    g_profilesConfig.profiles.push_back(pm);
    if (!SaveProfilesConfigLocked()) {
        g_profilesConfig.profiles.pop_back();
        std::error_code cleanupError;
        std::filesystem::remove(std::filesystem::path(GetProfilePath(name)), cleanupError);
        return false;
    }

    return true;
}

bool DuplicateProfile(const std::string& srcName, const std::string& dstName) {
    if (!IsValidProfileName(dstName)) return false;

    std::lock_guard<std::mutex> lock(g_profilesMutex);
    MergeProfilesFromDiskLocked();
    if (ProfileNameExistsLocked(dstName)) return false;

    const std::string resolvedSourceName = ResolveTrackedProfileNameLocked(srcName);
    const std::string trackedSourceName = resolvedSourceName.empty() ? srcName : resolvedSourceName;
    ProfileMetadata sourceMetadata;
    sourceMetadata.name = trackedSourceName;
    (void)TryGetProfileMetadataLocked(trackedSourceName, sourceMetadata);

    if (ProfileNamesEqual(trackedSourceName, g_profilesConfig.activeProfile)) {
        Config activeSnapshot;
        ExtractProfileConfig(g_config, sourceMetadata.sections, activeSnapshot);
        if (!SaveProfileSnapshotLocked(trackedSourceName, sourceMetadata.sections, activeSnapshot)) {
            return false;
        }
    }

    const std::wstring srcPath = GetProfilePath(trackedSourceName);
    Config sourceConfig;
    if (!LoadProfileConfigFromPath(srcPath, sourceConfig)) {
        return false;
    }

    ProfileMetadata pm;
    pm.name = dstName;
    CopyColor(pm.color, sourceMetadata.color);
    pm.sections = sourceMetadata.sectionsGuessed ? sourceMetadata.sectionsOnDisk : sourceMetadata.sections;
    if (!SaveProfileSnapshotLocked(dstName, pm.sections, sourceConfig)) {
        return false;
    }

    g_profilesConfig.profiles.push_back(pm);
    if (!SaveProfilesConfigLocked()) {
        g_profilesConfig.profiles.pop_back();
        std::error_code cleanupError;
        std::filesystem::remove(std::filesystem::path(GetProfilePath(dstName)), cleanupError);
        return false;
    }

    return true;
}

bool DeleteProfile(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_profilesMutex);
    MergeProfilesFromDiskLocked();
    const std::string trackedName = ResolveTrackedProfileNameLocked(name);
    if (trackedName.empty()) return false;
    if (g_profilesConfig.profiles.size() <= 1) return false;
    if (ProfileNamesEqual(trackedName, g_profilesConfig.activeProfile)) return false;

    const std::vector<ProfileMetadata> previousProfiles = g_profilesConfig.profiles;
    auto& profiles = g_profilesConfig.profiles;
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(),
                                  [&](const ProfileMetadata& p) { return ProfileNamesEqual(p.name, trackedName); }),
                   profiles.end());

    if (!SaveProfilesConfigLocked()) {
        g_profilesConfig.profiles = previousProfiles;
        Log("DeleteProfile: failed to update profiles metadata for '" + trackedName + "'");
        return false;
    }

    try {
        std::filesystem::remove(std::filesystem::path(GetProfilePath(trackedName)));
        std::error_code backupError;
        std::filesystem::remove(std::filesystem::path(GetTomlBackupPath(GetProfilePath(trackedName))), backupError);
        return true;
    } catch (const std::exception& e) {
        g_profilesConfig.profiles = previousProfiles;
        SaveProfilesConfigLocked();
        Log("DeleteProfile: failed to delete file for '" + trackedName + "': " + e.what());
    } catch (...) {
        g_profilesConfig.profiles = previousProfiles;
        SaveProfilesConfigLocked();
        Log("DeleteProfile: failed to delete file for '" + trackedName + "'");
    }
    return false;
}

bool UpdateProfileMetadata(const std::string& currentName, const std::string& newName, const float color[3],
                           const ProfileSectionSelection& sections) {
    if (!IsValidProfileName(newName)) return false;

    std::lock_guard<std::mutex> lock(g_profilesMutex);
    MergeProfilesFromDiskLocked();
    ProfileMetadata* existing = FindProfileMetadataLocked(currentName);
    if (!existing) return false;
    if (ProfileNameExistsLocked(newName, existing->name)) return false;

    const ProfileMetadata previousMetadata = *existing;
    const std::string previousActiveProfile = g_profilesConfig.activeProfile;
    const bool renameRequested = previousMetadata.name != newName;
    const bool wasActive = ProfileNamesEqual(g_profilesConfig.activeProfile, previousMetadata.name);
    const bool sectionsChanged = !ProfileSectionsEqual(previousMetadata.sections, sections);

    if (sectionsChanged && !wasActive) {
        return false;
    }

    Config updatedSharedConfig;
    Config updatedProfileSnapshot;
    if (wasActive && sectionsChanged) {
        updatedSharedConfig = g_config;
        ApplyProfileFields(g_sharedConfig, updatedSharedConfig, sections);
        updatedSharedConfig.configVersion = GetConfigVersion();
        ExtractProfileConfig(g_config, sections, updatedProfileSnapshot);
    }

    existing->name = newName;
    CopyColor(existing->color, color);
    existing->sections = sections;
    if (sectionsChanged) {
        existing->sectionsGuessed = false;
    }
    if (wasActive) {
        g_profilesConfig.activeProfile = newName;
    }

    if (!SaveProfilesConfigLocked()) {
        *existing = previousMetadata;
        g_profilesConfig.activeProfile = previousActiveProfile;
        return false;
    }

    if (renameRequested && !RenamePathReplacingExisting(GetProfilePath(previousMetadata.name), GetProfilePath(newName))) {
        *existing = previousMetadata;
        g_profilesConfig.activeProfile = previousActiveProfile;
        SaveProfilesConfigLocked();
        return false;
    }

    const std::wstring oldBackup = GetTomlBackupPath(GetProfilePath(previousMetadata.name));
    const std::wstring newBackup = GetTomlBackupPath(GetProfilePath(newName));
    if (renameRequested) {
        // Keep the profile's backup with it. A stale .bak left under the old name could otherwise be restored into
        // an unrelated profile created later with that name. Move it before the save below, which writes a newer one.
        std::error_code backupError;
        if (!std::filesystem::exists(std::filesystem::path(oldBackup), backupError)) {
            std::filesystem::remove(std::filesystem::path(newBackup), backupError);
        } else if (!RenamePathReplacingExisting(oldBackup, newBackup)) {
            std::filesystem::remove(std::filesystem::path(oldBackup), backupError);
            std::filesystem::remove(std::filesystem::path(newBackup), backupError);
        }
    }

    if (wasActive && sectionsChanged && !SaveProfileSnapshotLocked(newName, sections, updatedProfileSnapshot)) {
        if (renameRequested) {
            RenamePathReplacingExisting(newBackup, oldBackup);
            RenamePathReplacingExisting(GetProfilePath(newName), GetProfilePath(previousMetadata.name));
        }
        *existing = previousMetadata;
        g_profilesConfig.activeProfile = previousActiveProfile;
        SaveProfilesConfigLocked();
        return false;
    }

    if (wasActive && sectionsChanged) {
        g_sharedConfig = std::move(updatedSharedConfig);
        g_configIsDirty.store(true, std::memory_order_release);
    }

    return true;
}

bool RenameProfile(const std::string& oldName, const std::string& newName) {
    float color[3] = { kDefaultProfileColor[0], kDefaultProfileColor[1], kDefaultProfileColor[2] };
    ProfileSectionSelection sections;
    {
        std::lock_guard<std::mutex> lock(g_profilesMutex);
        MergeProfilesFromDiskLocked();
        const ProfileMetadata* existing = FindProfileMetadataLockedConst(oldName);
        if (!existing) return false;
        CopyColor(color, existing->color);
        sections = existing->sections;
    }
    return UpdateProfileMetadata(oldName, newName, color, sections);
}

bool MigrateToProfiles() {
    std::lock_guard<std::mutex> lock(g_profilesMutex);
    std::error_code error;
    if (std::filesystem::exists(std::filesystem::path(GetProfilesDir()), error)) return false;

    if (!EnsureProfilesDirExists()) {
        Log("MigrateToProfiles: failed to create profiles directory");
        return false;
    }

    Config defaultProfile;
    ExtractProfileConfig(g_config, ProfileSectionSelection{}, defaultProfile);
    if (!SaveProfileSnapshotLocked(kDefaultProfileName, ProfileSectionSelection{}, defaultProfile)) {
        Log("MigrateToProfiles: failed to save default profile");
        return false;
    }

    g_profilesConfig.activeProfile = kDefaultProfileName;
    g_profilesConfig.profiles.clear();
    ProfileMetadata pm;
    pm.name = kDefaultProfileName;
    g_profilesConfig.profiles.push_back(pm);
    if (!SaveProfilesConfigLocked()) {
        Log("MigrateToProfiles: failed to save profiles metadata");
        return false;
    }

    return true;
}
