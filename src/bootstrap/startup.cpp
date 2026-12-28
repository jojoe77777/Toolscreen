#include "platform/lifecycle.h"

#include "common/font_assets.h"
#include "common/i18n.h"
#include "common/utils.h"
#include "features/browser_overlay.h"
#include "features/ninjabrain_client.h"
#include "features/window_overlay.h"
#include "gui/gui.h"
#include "platform/crash_handler.h"
#include "platform/file_system.h"
#include "platform/input_settings.h"
#include "platform/log_names.h"
#include "platform/paths.h"
#include "platform/process.h"
#include "platform/timing.h"
#include "runtime/app_state.h"
#include "testing/game_test_mode.h"
#include "third_party/stb_image.h"
#include "version.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

static LogSession g_logSession;

static void LoadConfigAndTexts() {
    lifecycle::RunStep("Loading the config", [] { LoadConfig(); });
    lifecycle::RunStep("Loading the texts", [] {
        LoadLangs();
        LogCategory("init", "Languages list loaded.");

        if (LoadTranslationOrEnglish(g_config.lang)) {
            LogCategory("init", "Loaded translations for language: " + g_config.lang);
        }
    });
}

static void StartConfigThreads() {
    lifecycle::RunStep("Starting the overlay threads", [] {
        if (g_config.ninjabrainOverlay.enabled) {
            StartNinjabrainClient();
        }

        StartWindowCaptureThread();
        StartBrowserOverlayThread();
    });
}

// Set by DllMain when another program kept the config from being read. The game cannot load a DLL or start a thread
// while DllMain waits, so the hook thread loads the config instead. No game-window hook, and so nothing that uses the
// config, exists before that. g_configLoadFailed is set meanwhile, which keeps the defaults from being saved.
static std::string g_heldConfigFile;

static bool HoldConfigLoadIfNeeded() {
    constexpr std::uint64_t kMaxWaitMs = 100;
    const std::uint64_t start = platform::GetTickMs();
    lifecycle::RunStep("Checking the config files", [] { g_heldConfigFile = FindHeldConfigFile(); });
    while (!g_heldConfigFile.empty() && platform::GetTickMs() - start < kMaxWaitMs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        lifecycle::RunStep("Checking the config files", [] { g_heldConfigFile = FindHeldConfigFile(); });
    }
    if (g_heldConfigFile.empty()) return false;
    Log("[STARTUP] Another program is using " + g_heldConfigFile + ", or it cannot be read. The config loads once it can be read.");
    g_configLoadFailed = true;
    return true;
}

// Not static: a test calls it.
void OpenLatestLog() {
    g_toolscreenPath = GetToolscreenPath();
    if (!g_toolscreenPath.empty()) {
        std::wstring logsDir = platform::JoinPath(g_toolscreenPath, L"logs");
        std::wstring latestLogPath = platform::JoinPath(logsDir, L"latest.log");

        if (platform::GetPathKind(latestLogPath) != platform::PathKind::Missing) {
            // Fails while another game writes the file, which must keep it then.
            uint64_t lastWriteTime = 0;
            if (platform::GetSettledFileWriteTicks(latestLogPath, lastWriteTime)) {
                const std::wstring timestamp = platform::GetFileWriteStamp(latestLogPath);

                std::wstring archivedLogPath = platform::JoinPath(logsDir, timestamp + L".log");

                if (platform::GetPathKind(archivedLogPath) != platform::PathKind::Missing) {
                    for (int counter = 1; counter < 100; counter++) {
                        std::wstring altPath = platform::JoinPath(logsDir, timestamp + L"_" + std::to_wstring(counter) + L".log");
                        if (platform::GetPathKind(altPath) == platform::PathKind::Missing) {
                            archivedLogPath = altPath;
                            break;
                        }
                    }
                }

                if (!platform::TryMovePath(latestLogPath, archivedLogPath, false)) {
                    Log("WARNING: Could not rename old log to " + WideToUtf8(archivedLogPath) +
                        ", error code: " + std::to_string(platform::GetLastFileError()));
                } else {
                    // The managed log worker owns compression lifetime;
                    // do not leave detached code running across DLL unload.
                    QueueArchivedLogCompression(archivedLogPath);
                }
            }
        }

        if (AcquireLatestLogSession(logsDir, g_logSession)) {
            {
                std::lock_guard<std::mutex> lock(g_logFileMutex);
                logFile.open(std::filesystem::path(g_logSession.logFilePath), std::ios_base::out | std::ios_base::trunc);
                if (logFile.is_open()) {
                    logFile << BuildLogSessionHeader(g_logSession);
                    logFile.flush();
                }
            }

            if (logFile.is_open()) {
                StartLogThread();
            } else {
                ReleaseLatestLogSession(g_logSession);
            }
        }

        g_modeFilePath = platform::JoinPath(g_toolscreenPath, L"mode.txt");
    }
}

namespace lifecycle {

// Runs one part of the startup. An exception that leaves DllMain or a thread ends the game.
void RunStep(const char* name, const std::function<void()>& step) {
    const auto report = [name](const char* reason) {
        const std::string message = std::string("[STARTUP] ERROR: ") + name + " failed: " + SanitizePathForDisplay(std::string(reason));
        Log(message);
        FlushLogsBestEffort(500);
        if (!logFile.is_open()) { platform::WriteDebugOutput("Toolscreen: " + message + "\n"); }
    };
    try {
        step();
    } catch (const std::exception& e) {
        try { report(e.what()); } catch (...) {}
    } catch (...) {
        try { report("unknown error"); } catch (...) {}
    }
}

void Begin() {
    platform::InstallCrashHandlers();

    LogCategory("init", "========================================");
    LogCategory("init", "=== Toolscreen INITIALIZATION START ===");
    LogCategory("init", "========================================");
    PrintVersionToStdout();

    if (platform::CreateFrameTimer()) {
        LogCategory("init", "High-resolution waitable timer created successfully for FPS limiting.");
    } else {
        Log("Warning: Failed to create high-resolution waitable timer. FPS limiting may be less precise.");
    }

    RunStep("Opening the log", [] { OpenLatestLog(); });
    if (!logFile.is_open()) { platform::WriteDebugOutput("Toolscreen: Could not open a log file in the toolscreen folder.\n"); }
    LogCategory("init", std::string("--- ") + platform::GetLogNames().library + " instance attached ---");
    LogVersionInfo();
    if (g_toolscreenPath.empty()) { Log("FATAL: Could not get toolscreen directory."); }

    RunStep("Detecting the game version", [] { g_gameVersion = GetGameVersionFromCommandLine(); });
}

void LoadConfigAndStartThreads() {
    GameVersion minVersion(1, 16, 1);
    GameVersion maxVersion(1, 18, 2);

    if (g_gameVersion.valid) {
        bool inRange = IsVersionInRange(g_gameVersion, minVersion, maxVersion);

        std::ostringstream oss;
        oss << "Game version " << g_gameVersion.major << "." << g_gameVersion.minor << "." << g_gameVersion.patch;
        if (inRange) {
            oss << " is in supported range [1.16.1 - 1.18.2].";
        } else {
            oss << " is outside supported range [1.16.1 - 1.18.2].";
        }
        LogCategory("init", oss.str());
    } else {
        LogCategory("init", "No game version detected from command line.");
    }

    const bool configHeld = HoldConfigLoadIfNeeded();
    if (!configHeld) { LoadConfigAndTexts(); }

    const std::wstring dir = platform::GetWorkingDirectory();
    if (!dir.empty()) {
        g_stateFilePath = platform::JoinPath(platform::JoinPath(dir, L"hermes"), L"state.json");
        g_hermesAliveFilePath = platform::JoinPath(platform::JoinPath(dir, L"hermes"), L"alive");
        g_stateOutputFilePath = platform::JoinPath(dir, L"wpstateout.txt");
        LogCategory("init", "Hermes state path: " + WideToUtf8(g_stateFilePath) +
                                "; State Output path: " + WideToUtf8(g_stateOutputFilePath));

        auto fileExists = [](const std::wstring& path) { return platform::GetPathKind(path) == platform::PathKind::File; };
        const bool hermesPresent = fileExists(g_stateFilePath);
        const bool stateOutputPresent = fileExists(g_stateOutputFilePath);
        g_isStateOutputAvailable.store(hermesPresent || stateOutputPresent, std::memory_order_release);
        if (!hermesPresent && !stateOutputPresent) {
            LogCategory("init",
                        "WARNING: neither hermes/state.json nor wpstateout.txt found. Game-state hotkey restrictions "
                        "will not apply until Hermes (recommended) or State Output is installed.");
        }
    } else {
        Log("FATAL: Could not get current directory for state file path.");
    }

    // Use std::thread instead of CreateThread to ensure proper CRT per-thread
    // initialization (locale facets, errno, etc.). CreateThread skips CRT init which
    RunStep("Starting the monitor threads", [] {
        g_monitorThread = std::thread(FileMonitorThread);
        g_imageMonitorThread = std::thread([]() {
            // Opens every installed font, so it must not hold up DllMain.
            RunStep("Loading the system fonts", [] { LoadSystemFontAssets(); });
            ImageMonitorThread();
        });
    });
    if (!configHeld) { StartConfigThreads(); }
}

// The last attempt, right before the hooks are installed, waits as long as LoadConfig does and then shows its error.
void RetryHeldConfig(bool lastAttempt) {
    if (g_heldConfigFile.empty() || (!lastAttempt && !FindHeldConfigFile().empty())) return;
    g_heldConfigFile.clear();
    g_configLoadFailed = false;
    LoadConfigAndTexts();
    StartConfigThreads();
}

void BeginExit(bool otherThreadsGone) {
    g_isShuttingDown = true;
    Log(std::string(platform::GetLogNames().library) + " Detached. Performing minimal cleanup...");
    GameTest::Shutdown();

    platform::CloseFrameTimer();

    // ONLY save config and stop our own threads
    // Do NOT touch hooks, GPU resources, or game state

    // Restore original Windows mouse speed before exiting
    platform::RestorePointerSpeed();

    platform::RestoreKeyRepeat();

    SaveConfigImmediate(otherThreadsGone);
    Log("Config saved.");
}

void EndProcessExit() {
    Log(std::string(platform::GetLogNames().library) + " cleanup complete (process exit).");
    FlushLogsBestEffort(500);
    ReleaseLatestLogSession(g_logSession);
    GameTest::RecordDetachComplete();
}

void StopThreads() {
    // Stop monitoring threads
    g_stopMonitoring = true;
    if (g_monitorThread.joinable()) { g_monitorThread.join(); }

    g_stopImageMonitoring = true;
    if (g_imageMonitorThread.joinable()) { g_imageMonitorThread.join(); }

    StopNinjabrainClient();
    StopSupportersFetch();

    // Stop background threads
    StopBrowserOverlayThread();
    StopWindowCaptureThread();
}

void CloseLog() {
    Log("Background threads stopped.");

    // Clean up CPU-allocated memory that won't be freed by Windows
    {
        std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
        for (auto& decodedImg : g_decodedImagesQueue) {
            if (decodedImg.data) { stbi_image_free(decodedImg.data); }
        }
        g_decodedImagesQueue.clear();
    }

    // DO NOT:
    // - Delete GPU resources (Windows/driver handles this)

    Log(std::string(platform::GetLogNames().library) + " cleanup complete (minimal cleanup strategy).");

    // Stop async logging thread and flush all pending logs
    StopLogThread();
    FlushLogs();

    {
        std::lock_guard<std::mutex> lock(g_logFileMutex);
        if (logFile.is_open()) {
            logFile.flush();
            logFile.close();
        }
    }

    ReleaseLatestLogSession(g_logSession);
}

} // namespace lifecycle
