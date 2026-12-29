#include "platform/macos/cocoa.h"

#include "common/utils.h"
#include "platform/lifecycle.h"
#include "platform/macos/guard.h"
#include "platform/macos/import_rebinding.h"
#include "platform/macos/present_scope.h"
#include "platform/paths.h"
#include "platform/process.h"
#include "version.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <mutex>
#include <string>

using platform::macos::RunNoThrowObjC;

namespace {

constexpr char kActivePidVariable[] = "TOOLSCREEN_ACTIVE_PID";

bool g_active = false;

std::string GetOwnPath() {
    Dl_info info{};
    return dladdr(reinterpret_cast<const void*>(&GetOwnPath), &info) && info.dli_fname ? info.dli_fname : "";
}

// The launcher's wrapper and a -agentpath in the Java arguments can each bring a copy. Both would hook and draw. The variable
// carries the process id because a Java program that the game starts inherits it.
bool IsOtherCopyActive() {
    const char* const active = getenv(kActivePidVariable);
    const std::string own = std::to_string(getpid());
    if (active && own == active) return true;
    setenv(kActivePidVariable, own.c_str(), 1);
    return false;
}

// Empty when the game has no such library, apart from the one at ignoredPath.
std::string FindLibrary(const char* name, const std::string& ignoredPath = "") {
    for (std::uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* const path = _dyld_get_image_name(i);
        if (path && ignoredPath != path && std::filesystem::path(path).filename() == name) return path;
    }
    return "";
}

// The active copy writes latest.log, so this copy writes a log of its own next to it.
void LogInactiveCopy(const std::string& ownPath) {
    const std::string otherPath = FindLibrary("Toolscreen.dylib", ownPath);
    const std::string message = "[STARTUP] This copy of Toolscreen v" + GetToolscreenVersionString() + " (" + SanitizePathForDisplay(ownPath) +
                                ") stays inactive, because another copy is already running in this game: " +
                                (otherPath.empty() ? "unknown path" : SanitizePathForDisplay(otherPath));
    platform::WriteDebugOutput("Toolscreen: " + message + "\n");
    const std::wstring toolscreenPath = GetToolscreenPath();
    LogSession session;
    if (toolscreenPath.empty() || !AcquireLatestLogSession(platform::JoinPath(toolscreenPath, L"logs"), session)) return;
    std::ofstream(std::filesystem::path(session.logFilePath), std::ios::binary) << BuildLogSessionHeader(session) << message << "\n";
    ReleaseLatestLogSession(session);
}

// The wrapper lets Java load liblogger before Toolscreen. This is for Java arguments that name only Toolscreen.
void LoadLibLogger() {
    if (!FindLibrary("liblogger.dylib").empty()) return;
    Log("[STARTUP] Toolscreen loads liblogger, because the Java arguments do not. Add -agentpath for it in front of the one for Toolscreen.");
    const std::filesystem::path path = std::filesystem::path(GetOwnPath()).parent_path() / "liblogger.dylib";
    if (!dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)) {
        const char* const reason = dlerror();
        Log("[STARTUP] WARNING: Could not load liblogger.dylib: " + SanitizePathForDisplay(std::string(reason ? reason : "unknown error")));
    }
}

void LogSystem() {
#if defined(__arm64__)
    const char* const processor = "arm64";
#else
    int translated = 0;
    std::size_t size = sizeof(translated);
    const bool rosetta = sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr, 0) == 0 && translated == 1;
    const char* const processor = rosetta ? "x86_64 under Rosetta" : "x86_64";
#endif
    const NSOperatingSystemVersion version = NSProcessInfo.processInfo.operatingSystemVersion;
    Log("[STARTUP] macOS " + std::to_string(version.majorVersion) + "." + std::to_string(version.minorVersion) + "." +
        std::to_string(version.patchVersion) + ", " + processor + ".");
}

// Agent_OnUnload and atexit both lead here. The later one waits, or the process could end while the config is being written.
void StopToolscreen() {
    static constinit std::once_flag once;
    std::call_once(once, [] {
        @autoreleasepool {
            RunNoThrowObjC("the exit", [] {
                g_isShuttingDown = true;
                platform::macos::PresentScope::WaitForOtherPresents(std::chrono::milliseconds(500));
                lifecycle::BeginExit(false);
                lifecycle::EndProcessExit();
            });
        }
    });
}

void StartToolscreen() {
    if (g_active) {
        Log("[STARTUP] Java loads this copy of Toolscreen twice. Remove -agentpath from the Java arguments or the wrapper command.");
        return;
    }
    const std::string ownPath = GetOwnPath();
    if (IsOtherCopyActive()) {
        LogInactiveCopy(ownPath);
        return;
    }
    const std::uint64_t start = platform::GetSystemTicks();
    g_active = true;

    platform::macos::InstallImportRebinding();
    lifecycle::Begin();
    lifecycle::RunStep("Reading the system version", [] { LogSystem(); });
    platform::macos::LogReboundImages();
    lifecycle::LoadConfigAndStartThreads();
    atexit(&StopToolscreen);

    std::uint64_t processStart = 0;
    if (platform::GetProcessStartTicks(platform::GetOwnProcessId(), processStart)) {
        Log("[STARTUP] Loaded " + std::to_string(static_cast<std::int64_t>(start - processStart) / 10000) + "ms after the game process started, in " +
            std::to_string(static_cast<std::int64_t>(platform::GetSystemTicks() - start) / 10000) + "ms.");
    }
}

} // namespace

// The JVM calls this on the thread that creates it, before any Java code runs. AppKit does not run yet: no windows, no NSApp.
extern "C" __attribute__((visibility("default"))) int Agent_OnLoad(void*, char*, void*) {
    if (getenv("TOOLSCREEN_CHECK_ONLY")) return 0; // The wrapper only wants to know whether Java can load this file.
    @autoreleasepool {
        const bool wasActive = g_active;
        RunNoThrowObjC("Agent_OnLoad", [] { StartToolscreen(); });
        // Also after an error in the step before. An inactive copy leaves it to the active one.
        if (g_active && !wasActive) { RunNoThrowObjC("the start of liblogger", [] { LoadLibLogger(); }); }
    }
    return 0; // Any other value ends the game.
}

extern "C" __attribute__((visibility("default"))) void Agent_OnUnload(void*) {
    if (g_active) StopToolscreen();
}
