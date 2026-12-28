#pragma once

#include <Windows.h>

#include <string>

extern HMODULE g_hModule;

bool ShouldStayInertInProcess(const std::wstring& layerHostPid, DWORD ownPid, const std::wstring& exeName, bool hasJvm);
std::wstring FindActiveCopy(HMODULE self, HANDLE& marker);
