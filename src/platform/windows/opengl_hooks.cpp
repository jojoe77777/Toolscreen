#include "platform/windows/opengl_hooks.h"

#include "MinHook.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "platform/gl_capture.h"
#include "platform/windows/hook_chain.h"
#include "runtime/app_state.h"
#include "version.h"

#include <array>
#include <cstdint>
#include <intrin.h>
#include <string>

extern "C" NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID* BaseOfImage);

GLVIEWPORTPROC oglViewport = NULL;
GLBINDFRAMEBUFFERPROC oglBindFramebuffer = NULL;
GLBINDFRAMEBUFFERPROC g_oglBindFramebufferDriver = NULL;

// Additional glViewport hook chains for compatibility with driver-level entrypoints and
GLVIEWPORTPROC g_oglViewportDriver = NULL;
GLVIEWPORTPROC g_oglViewportThirdParty = NULL;
std::atomic<void*> g_glViewportDriverHookTarget{ nullptr };
std::atomic<void*> g_glViewportThirdPartyHookTarget{ nullptr };

struct TextureBindingCacheEntry {
    HGLRC context = nullptr;
    GLuint texture2D = 0;
    bool valid = false;
};

std::atomic<int> g_glViewportHookCount{ 0 };
std::atomic<bool> g_glViewportHookedViaGLEW{ false };
std::atomic<bool> g_glViewportHookedViaWGL{ false };

GLBLITNAMEDFRAMEBUFFERPROC oglBlitNamedFramebuffer = NULL;

typedef void(APIENTRY* GLNAMEDFRAMEBUFFERTEXTUREPROC)(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level);
GLNAMEDFRAMEBUFFERTEXTUREPROC oglNamedFramebufferTexture = NULL;

PFNGLBLITFRAMEBUFFERPROC_HOOK oglBlitFramebuffer = NULL;
PFNGLBLITFRAMEBUFFERPROC_HOOK g_oglBlitFramebufferDriver = NULL;
PFNGLBLITFRAMEBUFFERPROC_HOOK g_oglBlitFramebufferThirdParty = NULL;
std::atomic<void*> g_glBlitFramebufferThirdPartyHookTarget{ nullptr };
std::atomic<bool> g_glBlitFramebufferHooked{ false };

GLBINDTEXTUREPROC oglBindTexture = NULL;
GLBINDTEXTUREPROC g_oglBindTextureDriver = NULL;

static __forceinline bool IsDynamicMemoryCaller(void* caller_address) {
    if (!caller_address) {
        return false;
    }

    struct CallerCacheEntry {
        void* caller = nullptr;
        bool isDynamic = false;
    };

    constexpr size_t kCallerCacheSize = 32;
    constexpr size_t kCallerCacheMask = kCallerCacheSize - 1;
    thread_local std::array<CallerCacheEntry, kCallerCacheSize> callerCache{};

    const size_t cacheIndex = (reinterpret_cast<uintptr_t>(caller_address) >> 4) & kCallerCacheMask;
    CallerCacheEntry& entry = callerCache[cacheIndex];
    if (entry.caller == caller_address) {
        return entry.isDynamic;
    }

    PVOID baseOfImage = nullptr;
    const bool isDynamic = (RtlPcToFileHeader(caller_address, &baseOfImage) == NULL);

    entry.caller = caller_address;
    entry.isDynamic = isDynamic;
    return isDynamic;
}

void APIENTRY hkglBlitFramebuffer_ThirdParty(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1,
                                             GLint dstY1, GLbitfield mask, GLenum filter);
void APIENTRY hkglBlitFramebuffer_Driver(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1,
                                         GLint dstY1, GLbitfield mask, GLenum filter);
void APIENTRY hkglNamedFramebufferTexture(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level);

static bool IsReadableExecutablePointer(const void* address) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(address, &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }

    if (mbi.State != MEM_COMMIT) {
        return false;
    }

    const DWORD protect = mbi.Protect & 0xFF;
    return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
           protect == PAGE_EXECUTE_WRITECOPY || protect == PAGE_READONLY || protect == PAGE_READWRITE ||
           protect == PAGE_WRITECOPY;
}

static bool IsAbsoluteJumpStub(const uint8_t* bytes) {
    if (!bytes) {
        return false;
    }

    return (bytes[0] == 0xEB) || (bytes[0] == 0xE9) || (bytes[0] == 0xFF && bytes[1] == 0x25) ||
           (bytes[0] == 0x48 && bytes[1] == 0xB8 && bytes[10] == 0xFF && bytes[11] == 0xE0) ||
           (bytes[0] == 0x49 && bytes[1] == 0xBB && bytes[10] == 0x41 && bytes[11] == 0xFF && bytes[12] == 0xE3);
}

static bool TryResolveJumpTarget(void* current, void*& next) {
    next = nullptr;
    if (!current || !IsReadableExecutablePointer(current)) {
        return false;
    }

    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(current);
    if (bytes[0] == 0xEB) {
        const int8_t rel = *reinterpret_cast<const int8_t*>(bytes + 1);
        next = const_cast<uint8_t*>(bytes + 2 + rel);
    } else if (bytes[0] == 0xE9) {
        const int32_t rel = *reinterpret_cast<const int32_t*>(bytes + 1);
        next = const_cast<uint8_t*>(bytes + 5 + rel);
    } else if (bytes[0] == 0xFF && bytes[1] == 0x25) {
        const int32_t disp = *reinterpret_cast<const int32_t*>(bytes + 2);
        const uint8_t* ripNext = bytes + 6;
        const uint8_t* slot = ripNext + disp;
        if (!IsReadableExecutablePointer(slot)) {
            return false;
        }
        next = *reinterpret_cast<void* const*>(slot);
    } else if (bytes[0] == 0x48 && bytes[1] == 0xB8 && bytes[10] == 0xFF && bytes[11] == 0xE0) {
        next = *reinterpret_cast<void* const*>(bytes + 2);
    } else if (bytes[0] == 0x49 && bytes[1] == 0xBB && bytes[10] == 0x41 && bytes[11] == 0xFF && bytes[12] == 0xE3) {
        next = *reinterpret_cast<void* const*>(bytes + 2);
    }

    return next != nullptr;
}

static void* ResolveBlitFramebufferThirdPartyTarget(void* startAddress) {
    void* current = startAddress;
    for (int depth = 0; depth < 8; ++depth) {
        if (!current || !IsReadableExecutablePointer(current) || !IsAbsoluteJumpStub(reinterpret_cast<const uint8_t*>(current))) {
            return nullptr;
        }

        void* next = nullptr;
        if (!TryResolveJumpTarget(current, next) || !next) {
            return nullptr;
        }

        if (next != reinterpret_cast<void*>(&hkglBlitFramebuffer) &&
            next != reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver) &&
            next != reinterpret_cast<void*>(&hkglBlitFramebuffer_ThirdParty) &&
            next != reinterpret_cast<void*>(oglBlitFramebuffer) &&
            next != reinterpret_cast<void*>(g_oglBlitFramebufferDriver)) {
            return next;
        }

        current = next;
    }

    return nullptr;
}

void APIENTRY hkglBindTexture(GLenum target, GLuint texture) {
    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        if (oglBindTexture) {
            oglBindTexture(target, texture);
            return;
        }
        glBindTexture(target, texture);
        return;
    }

    OnGameBindTexture(oglBindTexture, target, texture);
}

void APIENTRY hkglBindTexture_Driver(GLenum target, GLuint texture) {
    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        if (g_oglBindTextureDriver) {
            g_oglBindTextureDriver(target, texture);
            return;
        }
        if (oglBindTexture) {
            oglBindTexture(target, texture);
            return;
        }
        glBindTexture(target, texture);
        return;
    }

    OnGameBindTexture(g_oglBindTextureDriver, target, texture);
}

void APIENTRY hkglBindFramebuffer(GLenum target, GLuint framebuffer) {
    if (!oglBindFramebuffer) {
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        oglBindFramebuffer(target, framebuffer);
        return;
    }

    OnGameBindFramebuffer(oglBindFramebuffer, target, framebuffer);
}

void APIENTRY hkglBindFramebuffer_Driver(GLenum target, GLuint framebuffer) {
    if (!g_oglBindFramebufferDriver) {
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        g_oglBindFramebufferDriver(target, framebuffer);
        return;
    }

    OnGameBindFramebuffer(g_oglBindFramebufferDriver, target, framebuffer);
}

void WINAPI hkglViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!oglViewport) {
        return;
    }

    if (g_internalViewportCall) {
        oglViewport(x, y, width, height);
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        oglViewport(x, y, width, height);
        return;
    }

    OnGameViewport(oglViewport, x, y, width, height);
}

// Driver-level glViewport hook (wglGetProcAddress / GLEW-resolved function pointer).
void WINAPI hkglViewport_Driver(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!g_oglViewportDriver) {
        return;
    }

    if (g_internalViewportCall) {
        g_oglViewportDriver(x, y, width, height);
        return;
    }

    void* caller_address = _ReturnAddress();
    if (!IsDynamicMemoryCaller(caller_address)) {
        g_oglViewportDriver(x, y, width, height);
        return;
    }

    OnGameViewport(g_oglViewportDriver, x, y, width, height);
}

void WINAPI hkglViewport_ThirdParty(GLint x, GLint y, GLsizei width, GLsizei height) {
    GLVIEWPORTPROC next = g_oglViewportThirdParty ? g_oglViewportThirdParty : (oglViewport ? oglViewport : g_oglViewportDriver);

    if (!next) {
        return;
    }

    if (g_internalViewportCall) {
        next(x, y, width, height);
        return;
    }

    void* caller_address = _ReturnAddress();

    if (!IsDynamicMemoryCaller(caller_address)) {
        next(x, y, width, height);
        return;
    }

    OnGameViewport(next, x, y, width, height);
}

static bool TryHookGlBlitNamedFramebuffer(void* target, const char* source) {
    if (!target || target == reinterpret_cast<void*>(&hkglBlitNamedFramebuffer)) {
        return false;
    }

    MH_STATUS st = MH_CreateHook(target, reinterpret_cast<void*>(&hkglBlitNamedFramebuffer),
                                 reinterpret_cast<void**>(&oglBlitNamedFramebuffer));
    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) {
        return false;
    }
    st = MH_EnableHook(target);
    if (st != MH_OK && st != MH_ERROR_ENABLED) {
        return false;
    }

    LogCategory("init", std::string("Successfully hooked glBlitNamedFramebuffer via ") + source);
    return true;
}

static void AttemptHookGlBlitNamedFramebufferViaGlew() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;
    if (oglBlitNamedFramebuffer != NULL) {
        s_hooked.store(true, std::memory_order_release);
        return;
    }

    if (IsMinecraft26_2FinalOrNewer(g_gameVersion)) {
        HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
        if (hOpenGL32) {
            typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
            PFN_wglGetProcAddress wglGetProc =
                reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
            const void* exportTarget = reinterpret_cast<void*>(GetProcAddress(hOpenGL32, "glBlitNamedFramebuffer"));
            if (wglGetProc) {
                PROC wglTarget = wglGetProc("glBlitNamedFramebuffer");
                if (wglTarget && reinterpret_cast<void*>(wglTarget) != exportTarget &&
                    TryHookGlBlitNamedFramebuffer(reinterpret_cast<void*>(wglTarget), "wglGetProcAddress")) {
                    s_hooked.store(true, std::memory_order_release);
                    return;
                }
            }
        }
    }

    PFNGLBLITNAMEDFRAMEBUFFERPROC glewTarget = glBlitNamedFramebuffer;
    if (!glewTarget || !TryHookGlBlitNamedFramebuffer(reinterpret_cast<void*>(glewTarget), "GLEW")) return;

    s_hooked.store(true, std::memory_order_release);
}

static void AttemptHookGlBlitFramebufferViaWgl() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) return;

    void* pBlitFramebufferExport = reinterpret_cast<void*>(GetProcAddress(hOpenGL32, "glBlitFramebuffer"));

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) return;

    PROC pBlitFramebufferWGL = pwglGetProcAddress("glBlitFramebuffer");
    if (pBlitFramebufferWGL != NULL &&
        reinterpret_cast<void*>(pBlitFramebufferWGL) != reinterpret_cast<void*>(&hkglBlitFramebuffer) &&
        reinterpret_cast<void*>(pBlitFramebufferWGL) != reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBlitFramebufferWGL) != pBlitFramebufferExport) {
        LogCategory("init", "Attempting glBlitFramebuffer hook via wglGetProcAddress: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBlitFramebufferWGL)));

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(pBlitFramebufferWGL), reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver),
                                     reinterpret_cast<void**>(&g_oglBlitFramebufferDriver));
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            st = MH_EnableHook(reinterpret_cast<void*>(pBlitFramebufferWGL));
            if (st == MH_OK || st == MH_ERROR_ENABLED) {
                s_hooked.store(true, std::memory_order_release);
                g_glBlitFramebufferHooked.store(true, std::memory_order_release);
                LogCategory("init", "SUCCESS: glBlitFramebuffer hooked via wglGetProcAddress");
                return;
            }
        }
    }

    PFNGLBLITFRAMEBUFFERPROC_HOOK pBlitFramebufferGLEW = glBlitFramebuffer;
    if (pBlitFramebufferGLEW != NULL &&
        reinterpret_cast<void*>(pBlitFramebufferGLEW) != reinterpret_cast<void*>(&hkglBlitFramebuffer) &&
        reinterpret_cast<void*>(pBlitFramebufferGLEW) != reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBlitFramebufferGLEW) != pBlitFramebufferExport) {
        LogCategory("init", "Attempting glBlitFramebuffer hook via GLEW pointer: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBlitFramebufferGLEW)));

        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(pBlitFramebufferGLEW), reinterpret_cast<void*>(&hkglBlitFramebuffer_Driver),
                                     reinterpret_cast<void**>(&g_oglBlitFramebufferDriver));
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            st = MH_EnableHook(reinterpret_cast<void*>(pBlitFramebufferGLEW));
            if (st == MH_OK || st == MH_ERROR_ENABLED) {
                s_hooked.store(true, std::memory_order_release);
                g_glBlitFramebufferHooked.store(true, std::memory_order_release);
                LogCategory("init", "SUCCESS: glBlitFramebuffer hooked via GLEW pointer");
            }
        }
    }
}

void AttemptHookGlBlitFramebufferThirdParty() {
    if (!g_graphicsHookDetected.load(std::memory_order_acquire)) {
        return;
    }

    if (g_glBlitFramebufferThirdPartyHookTarget.load(std::memory_order_acquire) != nullptr) {
        return;
    }

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) {
        return;
    }

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) {
        return;
    }

    void* startAddress = reinterpret_cast<void*>(pwglGetProcAddress("glBlitFramebuffer"));
    if (!startAddress) {
        return;
    }

    void* hookTarget = ResolveBlitFramebufferThirdPartyTarget(startAddress);
    if (!hookTarget) {
        return;
    }

    if (HookChain::TryCreateAndEnableHook(hookTarget, reinterpret_cast<void*>(&hkglBlitFramebuffer_ThirdParty),
                                          reinterpret_cast<void**>(&g_oglBlitFramebufferThirdParty),
                                          "glBlitFramebuffer (third-party chain)")) {
        g_glBlitFramebufferThirdPartyHookTarget.store(hookTarget, std::memory_order_release);
        LogCategory("hookchain",
                    std::string("[glBlitFramebuffer] installed third-party hook target ") +
                        HookChain::DescribeAddressWithOwner(hookTarget));
    }
}

static void AttemptHookGlNamedFramebufferTextureViaGlew() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;
    if (oglNamedFramebufferTexture != NULL) {
        s_hooked.store(true, std::memory_order_release);
        return;
    }

    GLNAMEDFRAMEBUFFERTEXTUREPROC pFunc = glNamedFramebufferTexture;
    if (pFunc == NULL) return;

    MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(pFunc), reinterpret_cast<void*>(&hkglNamedFramebufferTexture),
                                 reinterpret_cast<void**>(&oglNamedFramebufferTexture));
    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) {
        return;
    }
    st = MH_EnableHook(reinterpret_cast<void*>(pFunc));
    if (st != MH_OK && st != MH_ERROR_ENABLED) {
        return;
    }

    s_hooked.store(true, std::memory_order_release);
    LogCategory("init", "Successfully hooked glNamedFramebufferTexture via GLEW");
}

void APIENTRY hkglNamedFramebufferTexture(GLuint framebuffer, GLenum attachment, GLuint texture, GLint level) {
    (void)framebuffer;
    (void)level;

    void* caller_address = _ReturnAddress();
    if (IsDynamicMemoryCaller(caller_address)) {
        TrackNamedFramebufferTextureAttachment(attachment, texture);
    }

    if (oglNamedFramebufferTexture) {
        oglNamedFramebufferTexture(framebuffer, attachment, texture, level);
    }
}

void APIENTRY hkglBlitFramebuffer(GLint srcX0,
                                  GLint srcY0,
                                  GLint srcX1,
                                  GLint srcY1,
                                  GLint dstX0,
                                  GLint dstY0,
                                  GLint dstX1,
                                  GLint dstY1,
                                  GLbitfield mask,
                                  GLenum filter) {
    if (!oglBlitFramebuffer) {
        return;
    }

    OnGameBlitFramebuffer(oglBlitFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void APIENTRY hkglBlitFramebuffer_Driver(GLint srcX0,
                                         GLint srcY0,
                                         GLint srcX1,
                                         GLint srcY1,
                                         GLint dstX0,
                                         GLint dstY0,
                                         GLint dstX1,
                                         GLint dstY1,
                                         GLbitfield mask,
                                         GLenum filter) {
    if (!g_oglBlitFramebufferDriver) {
        return;
    }

    OnGameBlitFramebuffer(g_oglBlitFramebufferDriver, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void APIENTRY hkglBlitFramebuffer_ThirdParty(GLint srcX0,
                                             GLint srcY0,
                                             GLint srcX1,
                                             GLint srcY1,
                                             GLint dstX0,
                                             GLint dstY0,
                                             GLint dstX1,
                                             GLint dstY1,
                                             GLbitfield mask,
                                             GLenum filter) {
    PFNGLBLITFRAMEBUFFERPROC_HOOK next = g_oglBlitFramebufferThirdParty ? g_oglBlitFramebufferThirdParty :
                                         (g_oglBlitFramebufferDriver ? g_oglBlitFramebufferDriver : oglBlitFramebuffer);
    if (!next) {
        return;
    }

    OnGameBlitFramebuffer(next, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void WINAPI hkglBlitNamedFramebuffer(GLuint readFramebuffer, GLuint drawFramebuffer, GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                                     GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {
    OnGameBlitNamedFramebuffer(oglBlitNamedFramebuffer, readFramebuffer, drawFramebuffer, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1,
                               mask, filter);
}

void AttemptAggressiveGlViewportHook() {
    int hooksCreated = 0;

    // We only install ONE additional driver-level hook target at a time.
    if (g_glViewportDriverHookTarget.load(std::memory_order_acquire) != nullptr) {
        return;
    }

    // Strategy 1 (preferred): Hook via wglGetProcAddress (driver-specific implementation)
    if (!g_glViewportHookedViaWGL.load()) {
        typedef PROC(WINAPI * PFN_wglGetProcAddress)(LPCSTR);
        HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
        if (hOpenGL32) {
            PFN_wglGetProcAddress pwglGetProcAddress =
                reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
            if (pwglGetProcAddress) {
                PROC pGlViewportWGL = pwglGetProcAddress("glViewport");
                if (pGlViewportWGL != NULL && reinterpret_cast<void*>(pGlViewportWGL) != reinterpret_cast<void*>(&hkglViewport) &&
                    reinterpret_cast<void*>(pGlViewportWGL) != reinterpret_cast<void*>(&hkglViewport_Driver) &&
                    reinterpret_cast<void*>(pGlViewportWGL) != reinterpret_cast<void*>(oglViewport)) {
                    Log("Attempting glViewport hook via wglGetProcAddress: " + std::to_string(reinterpret_cast<uintptr_t>(pGlViewportWGL)));
                    GLVIEWPORTPROC pViewportFunc = reinterpret_cast<GLVIEWPORTPROC>(pGlViewportWGL);
                    if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pViewportFunc), reinterpret_cast<void*>(&hkglViewport_Driver),
                                               reinterpret_cast<void**>(&g_oglViewportDriver), "glViewport (wglGetProcAddress)")) {
                        g_glViewportHookedViaWGL.store(true);
                        g_glViewportDriverHookTarget.store(reinterpret_cast<void*>(pViewportFunc), std::memory_order_release);
                        hooksCreated++;
                        Log("SUCCESS: glViewport hooked via wglGetProcAddress (driver target)");
                    }
                }
            }
        }
    }

    if (g_glViewportDriverHookTarget.load(std::memory_order_acquire) == nullptr && !g_glViewportHookedViaGLEW.load()) {
        GLVIEWPORTPROC pGlViewportGLEW = glViewport;
        if (pGlViewportGLEW != NULL && reinterpret_cast<void*>(pGlViewportGLEW) != reinterpret_cast<void*>(&hkglViewport) &&
            reinterpret_cast<void*>(pGlViewportGLEW) != reinterpret_cast<void*>(&hkglViewport_Driver) &&
            reinterpret_cast<void*>(pGlViewportGLEW) != reinterpret_cast<void*>(oglViewport)) {
            Log("Attempting glViewport hook via GLEW pointer: " + std::to_string(reinterpret_cast<uintptr_t>(pGlViewportGLEW)));
            if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pGlViewportGLEW), reinterpret_cast<void*>(&hkglViewport_Driver),
                                       reinterpret_cast<void**>(&g_oglViewportDriver), "glViewport (GLEW pointer)")) {
                g_glViewportHookedViaGLEW.store(true);
                g_glViewportDriverHookTarget.store(reinterpret_cast<void*>(pGlViewportGLEW), std::memory_order_release);
                hooksCreated++;
                Log("SUCCESS: glViewport hooked via GLEW pointer (driver target)");
            }
        }
    }

    g_glViewportHookCount.fetch_add(hooksCreated);
    Log("Aggressive glViewport hooking complete. Total additional hooks created: " + std::to_string(hooksCreated));
    Log("Total glViewport hook count: " + std::to_string(g_glViewportHookCount.load()));
}

static void AttemptHookGlBindTextureViaWgl() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) return;

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) return;

    PROC pBindTexWGL = pwglGetProcAddress("glBindTexture");
    if (pBindTexWGL != NULL &&
        reinterpret_cast<void*>(pBindTexWGL) != reinterpret_cast<void*>(&hkglBindTexture) &&
        reinterpret_cast<void*>(pBindTexWGL) != reinterpret_cast<void*>(&hkglBindTexture_Driver) &&
        reinterpret_cast<void*>(pBindTexWGL) != reinterpret_cast<void*>(oglBindTexture)) {
        LogCategory("init", "Attempting glBindTexture hook via wglGetProcAddress: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBindTexWGL)));
        if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pBindTexWGL),
                                              reinterpret_cast<void*>(&hkglBindTexture_Driver),
                                              reinterpret_cast<void**>(&g_oglBindTextureDriver),
                                              "glBindTexture (wglGetProcAddress)")) {
            s_hooked.store(true, std::memory_order_release);
            LogCategory("init", "SUCCESS: glBindTexture hooked via wglGetProcAddress (driver target)");
        }
    }
}

static void AttemptHookGlBindFramebufferViaWgl() {
    static std::atomic<bool> s_hooked{ false };
    if (s_hooked.load(std::memory_order_acquire)) return;

    HMODULE hOpenGL32 = GetModuleHandle(L"opengl32.dll");
    if (!hOpenGL32) return;

    typedef PROC(WINAPI* PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress pwglGetProcAddress =
        reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(hOpenGL32, "wglGetProcAddress"));
    if (!pwglGetProcAddress) return;

    PROC pBindFramebufferWGL = pwglGetProcAddress("glBindFramebuffer");
    if (pBindFramebufferWGL != NULL &&
        reinterpret_cast<void*>(pBindFramebufferWGL) != reinterpret_cast<void*>(&hkglBindFramebuffer) &&
        reinterpret_cast<void*>(pBindFramebufferWGL) != reinterpret_cast<void*>(&hkglBindFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBindFramebufferWGL) != reinterpret_cast<void*>(oglBindFramebuffer)) {
        LogCategory("init", "Attempting glBindFramebuffer hook via wglGetProcAddress: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBindFramebufferWGL)));
        if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pBindFramebufferWGL),
                                              reinterpret_cast<void*>(&hkglBindFramebuffer_Driver),
                                              reinterpret_cast<void**>(&g_oglBindFramebufferDriver),
                                              "glBindFramebuffer (wglGetProcAddress)")) {
            s_hooked.store(true, std::memory_order_release);
            LogCategory("init", "SUCCESS: glBindFramebuffer hooked via wglGetProcAddress (driver target)");
            return;
        }
    }

    GLBINDFRAMEBUFFERPROC pBindFramebufferGLEW = glBindFramebuffer;
    if (pBindFramebufferGLEW != NULL &&
        reinterpret_cast<void*>(pBindFramebufferGLEW) != reinterpret_cast<void*>(&hkglBindFramebuffer) &&
        reinterpret_cast<void*>(pBindFramebufferGLEW) != reinterpret_cast<void*>(&hkglBindFramebuffer_Driver) &&
        reinterpret_cast<void*>(pBindFramebufferGLEW) != reinterpret_cast<void*>(oglBindFramebuffer)) {
        LogCategory("init", "Attempting glBindFramebuffer hook via GLEW pointer: " +
                   std::to_string(reinterpret_cast<uintptr_t>(pBindFramebufferGLEW)));
        if (HookChain::TryCreateAndEnableHook(reinterpret_cast<void*>(pBindFramebufferGLEW),
                                              reinterpret_cast<void*>(&hkglBindFramebuffer_Driver),
                                              reinterpret_cast<void**>(&g_oglBindFramebufferDriver),
                                              "glBindFramebuffer (GLEW pointer)")) {
            s_hooked.store(true, std::memory_order_release);
            LogCategory("init", "SUCCESS: glBindFramebuffer hooked via GLEW pointer (driver target)");
        }
    }
}

void platform::gl::OnFunctionsLoaded() {
    AttemptHookGlBlitFramebufferViaWgl();
    platform::gl_capture::EnsureStarted();
    AttemptAggressiveGlViewportHook();
    AttemptHookGlBindTextureViaWgl();
    AttemptHookGlBindFramebufferViaWgl();
    AttemptHookGlNamedFramebufferTextureViaGlew();
    AttemptHookGlBlitNamedFramebufferViaGlew();
}
