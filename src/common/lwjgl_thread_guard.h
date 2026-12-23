#pragma once

#include <windows.h>
#include <winternl.h>

#include <atomic>
#include <cstddef>
#include <type_traits>

// lwjgl.dll from LWJGL 3.2.2 to 3.3.3 crashes the game when a thread ends after the DLL is loaded and before its
// JNI_OnLoad has run: its DLL_THREAD_DETACH code uses a JavaVM pointer that only JNI_OnLoad sets. An injection ends
// threads and can hold up that load, which lines the two up. So its thread notifications stay off until it is ready.
// They must come back on, because LWJGL needs them to detach its native callback threads from the JVM.
// Newer versions do not need this, but they cannot be told apart cheaply, and off-then-on does them no harm.
//
// Toolscreen and liblogger both use this header, each with its own state. The one that turned the notifications off
// for a module turns them on again; the other one sees that they are already off and leaves them alone.
namespace LwjglThreadGuard {

// Start of ntdll's loader entry. The layout is the same for x64 and ARM64.
struct LoaderEntry {
    LIST_ENTRY links[3];
    void* dllBase;
    void* entryPoint;
    ULONG sizeOfImage;
    UNICODE_STRING fullDllName;
    UNICODE_STRING baseDllName;
    ULONG flags;
};
#ifdef _WIN64
static_assert(offsetof(LoaderEntry, dllBase) == 0x30 && offsetof(LoaderEntry, baseDllName) == 0x58 && offsetof(LoaderEntry, flags) == 0x68);
#endif

struct LoadNotification {
    ULONG flags;
    const UNICODE_STRING* fullDllName;
    const UNICODE_STRING* baseDllName;
    void* dllBase;
    ULONG sizeOfImage;
};

constexpr ULONG kDontCallForThreads = 0x40000; // The loader flag that DisableThreadLibraryCalls sets.
constexpr ULONG kReasonLoaded = 1;
constexpr ULONG kReasonUnloaded = 2;

using NotificationFn = void(CALLBACK*)(ULONG, const LoadNotification*, void*);
using EnumerateFn = void(NTAPI*)(LoaderEntry*, void*, BOOLEAN*);
inline LONG(NTAPI* g_registerNotification)(ULONG, NotificationFn, void*, void**) = nullptr;
inline LONG(NTAPI* g_unregisterNotification)(void*) = nullptr;
inline LONG(NTAPI* g_enumerateModules)(ULONG, EnumerateFn, void*) = nullptr;
inline LONG(NTAPI* g_findEntry)(void*, LoaderEntry**) = nullptr;
inline LONG(NTAPI* g_lockLoader)(ULONG, ULONG*, ULONG_PTR*) = nullptr;
inline LONG(NTAPI* g_unlockLoader)(ULONG, ULONG_PTR) = nullptr;

inline void* g_cookie = nullptr;
inline std::atomic<void*> g_guardedModules[16]; // Every lwjgl.dll whose notifications this user turned off.

inline bool IsLwjgl(const UNICODE_STRING* name) noexcept {
    return name && name->Buffer && CompareStringOrdinal(name->Buffer, name->Length / sizeof(wchar_t), L"lwjgl.dll", -1, TRUE) == CSTR_EQUAL;
}

inline LoaderEntry* FindEntry(void* base) noexcept {
    LoaderEntry* entry = nullptr;
    if (!g_findEntry || g_findEntry(base, &entry) < 0 || !entry || entry->dllBase != base || !IsLwjgl(&entry->baseDllName)) return nullptr;
    return entry;
}

inline void* FindJavaVm() noexcept {
    const HMODULE jvm = GetModuleHandleW(L"jvm.dll");
    const auto getCreatedVms =
        jvm ? reinterpret_cast<long(__stdcall*)(void**, long, long*)>(GetProcAddress(jvm, "JNI_GetCreatedJavaVMs")) : nullptr;
    void* vm = nullptr;
    long count = 0;
    return getCreatedVms && getCreatedVms(&vm, 1, &count) == 0 && count > 0 ? vm : nullptr;
}

// JNI_OnLoad has run once the JavaVM pointer is somewhere in the module's variables.
inline bool HasStoredJavaVm(const void* base, const void* vm) noexcept {
    const auto* image = static_cast<const BYTE*>(base);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(headers);
    for (WORD i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section) {
        if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        const auto* value = reinterpret_cast<const void* const volatile*>(image + section->VirtualAddress);
        for (size_t left = section->Misc.VirtualSize / sizeof(void*); left > 0; --left, ++value) {
            if (*value == vm) return true;
        }
    }
    return false;
}

// Runs under the loader's locks.
inline void Guard(void* base) noexcept {
    const LoaderEntry* entry = FindEntry(base);
    if (entry && (entry->flags & kDontCallForThreads)) return;
    if (!DisableThreadLibraryCalls(static_cast<HMODULE>(base))) return;
    // Without the flag where it is expected, Restore could not undo this safely, so the notifications stay off.
    if (!entry || !(entry->flags & kDontCallForThreads)) return;
    for (auto& slot : g_guardedModules) {
        void* empty = nullptr;
        if (slot.compare_exchange_strong(empty, base)) return;
    }
}

inline void CALLBACK OnNotification(ULONG reason, const LoadNotification* data, void*) noexcept {
    if (!data || !IsLwjgl(data->baseDllName)) return;
    if (reason == kReasonLoaded) {
        Guard(data->dllBase);
    } else if (reason == kReasonUnloaded) {
        for (auto& slot : g_guardedModules) {
            void* base = data->dllBase;
            slot.compare_exchange_strong(base, nullptr);
        }
    }
}

inline void NTAPI GuardLoadedModule(LoaderEntry* entry, void*, BOOLEAN*) noexcept {
    if (!IsLwjgl(&entry->baseDllName)) return;
    const void* vm = FindJavaVm();
    if (vm && !HasStoredJavaVm(entry->dllBase, vm)) Guard(entry->dllBase);
}

// Call from DllMain, before anything slow.
inline void Start() noexcept {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto resolve = [ntdll](auto& function, const char* name) {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(GetProcAddress(ntdll, name));
    };
    resolve(g_registerNotification, "LdrRegisterDllNotification");
    resolve(g_unregisterNotification, "LdrUnregisterDllNotification");
    resolve(g_enumerateModules, "LdrEnumerateLoadedModules");
    resolve(g_findEntry, "LdrFindEntryForAddress");
    resolve(g_lockLoader, "LdrLockLoaderLock");
    resolve(g_unlockLoader, "LdrUnlockLoaderLock");
    if (g_registerNotification && g_registerNotification(0, OnNotification, nullptr, &g_cookie) < 0) g_cookie = nullptr;
    if (g_enumerateModules) g_enumerateModules(0, GuardLoadedModule, nullptr);
}

// Call before the DLL that called Start is unloaded.
inline void Stop() noexcept {
    if (g_cookie && g_unregisterNotification) g_unregisterNotification(g_cookie);
    g_cookie = nullptr;
}

// Turns the notifications on again for every module that is ready by now. Call it now and then from a normal thread
// once the game has a visible window. Does nothing when no module is waiting.
inline void Restore() noexcept {
    for (auto& slot : g_guardedModules) {
        void* base = slot.load();
        if (!base || !g_lockLoader || !g_unlockLoader) continue;
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, static_cast<LPCWSTR>(base), &module)) continue;
        const void* vm = module == base ? FindJavaVm() : nullptr;
        ULONG state = 0;
        ULONG_PTR cookie = 0;
        // Only tries the loader lock (2) and checks that it got it (1). The next call tries again.
        if (vm && HasStoredJavaVm(base, vm) && g_lockLoader(2, &state, &cookie) >= 0 && state == 1) {
            if (LoaderEntry* entry = FindEntry(base)) InterlockedAnd(reinterpret_cast<volatile LONG*>(&entry->flags), ~kDontCallForThreads);
            slot.store(nullptr);
            g_unlockLoader(0, cookie);
        }
        FreeLibrary(module);
    }
}

} // namespace LwjglThreadGuard
