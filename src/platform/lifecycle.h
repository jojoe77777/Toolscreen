#pragma once

#include <functional>

// Startup and exit. Shared code in src/bootstrap/startup.cpp. DllMain and Agent_OnLoad call it and do their own steps in
// between, so that Windows keeps its order.
namespace lifecycle {

// Logs what the step throws under this name. Nothing may leave DllMain, Agent_OnLoad or a thread.
void RunStep(const char* name, const std::function<void()>& step);

// 1. Crash handlers, frame timer, log file and game version.
void Begin();
// 2. Config, texts, game state files and the background threads. A config that another program holds is left out after
//    a short wait. RetryHeldConfig then loads it.
void LoadConfigAndStartThreads();
void RetryHeldConfig(bool lastAttempt);

// Exit, in this order. Sets g_isShuttingDown, gives system settings back and saves the config.
// otherThreadsGone: Windows has ended every other thread, and a lock may belong to one of them, so do not wait for one.
// False when the DLL is unloaded and on macOS, also at process exit: a save that still runs there has to finish first,
// or it would replace the newer config.
void BeginExit(bool otherThreadsGone);
// The process ends. Flushes the log without waiting long. On macOS the other threads still run at this point.
void EndProcessExit();
// Windows only, when the DLL leaves a running game. The platform first joins each thread that can call RetryHeldConfig,
// since that starts the threads below. Then StopThreads, then the low-level keyboard hook and VulkanHooks::Shutdown,
// then CloseLog.
void StopThreads();
void CloseLog();

} // namespace lifecycle
