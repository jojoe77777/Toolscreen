#pragma once

#include <Windows.h>

#include <atomic>

bool CreateHookOrDie(LPVOID pTarget, LPVOID pDetour, void** ppOriginal, const char* hookName);
template <typename T> bool CreateHookOrDie(LPVOID pTarget, LPVOID pDetour, T** ppOriginal, const char* hookName) {
    return CreateHookOrDie(pTarget, pDetour, reinterpret_cast<void**>(ppOriginal), hookName);
}

extern std::atomic<size_t> g_failedHookCount;
// The first hooks of the game window are enabled. From then on every new hook has to be enabled at once.
extern std::atomic<bool> g_minHookEnabled;

void KeepHooksIndependent();
bool EnableCreatedHooks();

using GETPROCADDRESSPROC = FARPROC(WINAPI*)(HMODULE, LPCSTR);
extern GETPROCADDRESSPROC oGetProcAddress;
FARPROC WINAPI hkGetProcAddress(HMODULE module, LPCSTR name);

// Waits for the game window, installs the remaining hooks, then
// periodically detects third-party detours (prolog or IAT) and chains behind them.
void StartHookThread();
void StopHookThread();
