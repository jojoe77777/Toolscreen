// A stand-in for lwjgl.dll and jvm.dll in the startup tests. Like LWJGL 3.2.2 to 3.3.3, it needs the JavaVM pointer from
// JNI_OnLoad when a thread ends, but it counts the threads instead of crashing. It has its own copy of the thread guard,
// so it can also act as the second DLL that uses it.

#include "platform/windows/lwjgl_thread_guard.h"

namespace {
int g_vm = 0;
void* g_storedVm = nullptr;
volatile LONG g_threadsBeforeLoad = 0;
volatile LONG g_threadsAfterLoad = 0;
}

extern "C" {

__declspec(dllexport) long __stdcall JNI_GetCreatedJavaVMs(void** vm, long, long* count) {
    *vm = &g_vm;
    *count = 1;
    return 0;
}

__declspec(dllexport) long __stdcall JNI_OnLoad(void* vm, void*) {
    g_storedVm = vm;
    return 0x00010006;
}

__declspec(dllexport) long EndedThreads(bool beforeLoad) { return beforeLoad ? g_threadsBeforeLoad : g_threadsAfterLoad; }

__declspec(dllexport) void GuardStart() { LwjglThreadGuard::Start(); }
__declspec(dllexport) void GuardStop() { LwjglThreadGuard::Stop(); }
__declspec(dllexport) void GuardRestore() { LwjglThreadGuard::Restore(); }

}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void*) {
    if (reason == DLL_THREAD_DETACH) InterlockedIncrement(g_storedVm ? &g_threadsAfterLoad : &g_threadsBeforeLoad);
    return TRUE;
}
