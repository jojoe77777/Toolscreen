#pragma once

#include <Windows.h>

#include <atomic>

typedef BOOL(WINAPI* WGLSWAPBUFFERS)(HDC);
extern WGLSWAPBUFFERS owglSwapBuffers;
// What another program put behind the hook, and where that hook is. HookChain sets both.
extern std::atomic<WGLSWAPBUFFERS> g_owglSwapBuffersThirdParty;
extern std::atomic<void*> g_wglSwapBuffersThirdPartyHookTarget;

BOOL WINAPI hkwglSwapBuffers(HDC hDc);
BOOL WINAPI hkwglSwapBuffers_ThirdParty(HDC hDc);
