#pragma once

#include <Windows.h>

#include <string>

extern HMODULE g_hModule;

bool ShouldStayInertInProcess(const std::wstring& layerHostPid, DWORD ownPid, const std::wstring& exeName, bool hasJvm);
bool IsHelperOfRestartedGame(std::wstring commandLine, std::wstring javaOptions);
std::wstring FindActiveCopy(HMODULE self, HANDLE& marker);
