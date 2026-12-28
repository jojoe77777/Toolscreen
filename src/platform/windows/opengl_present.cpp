#include "platform/windows/opengl_present.h"

#include "common/utils.h"
#include "platform/windows/crash_handler.h"
#include "platform/windows/glfw_hooks.h"
#include "platform/windows/hook_chain.h"
#include "platform/windows/sdl_hooks.h"
#include "platform/windows/window_attach.h"
#include "render/opengl_frame.h"
#include "testing/game_test_mode.h"

#include <cstdint>
#include <exception>
#include <intrin.h>

extern "C" NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID* BaseOfImage);

WGLSWAPBUFFERS owglSwapBuffers = NULL;
std::atomic<WGLSWAPBUFFERS> g_owglSwapBuffersThirdParty{ nullptr };
std::atomic<void*> g_wglSwapBuffersThirdPartyHookTarget{ nullptr };

static __forceinline bool IsDisallowedThirdPartySwapCaller(void* caller_address) {
    void* installedHookTarget = g_wglSwapBuffersThirdPartyHookTarget.load(std::memory_order_acquire);
    if (installedHookTarget) {
        return false;
    }

    if (!caller_address) {
        return true;
    }

    PVOID baseOfImage = nullptr;
    if (RtlPcToFileHeader(caller_address, &baseOfImage) == NULL || !baseOfImage) {
        return true;
    }

    return !HookChain::IsAllowedSwapBuffersThirdPartyHookAddress(baseOfImage) &&
           !HookChain::IsAllowedSwapBuffersThirdPartyHookAddress(caller_address);
}

static BOOL SwapBuffersHook_Impl(WGLSWAPBUFFERS next, HDC hDc) {
    if (!next) return FALSE;

    // 26.2+ creates a short-lived WGL bootstrap surface before its real Vulkan
    // instance/device. It is not a rendered Minecraft OpenGL frame. Passing it
    // through before even querying the WGL context prevents the legacy backend
    // from latching, initializing GLEW, creating GL objects, or activating the
    // OpenGL OBS redirect in native Vulkan mode. Older OpenGL versions keep the
    // original path byte-for-byte below this gate.
    if ((IsTrackedGlfwNoApiWindow() && !ClearGlfwNoApiIfWindowReportsClientApi()) || IsTrackedSdlNoApiWindow()) {
        static std::atomic<bool> loggedVulkanBootstrapPassThrough{false};
        if (!loggedVulkanBootstrapPassThrough.exchange(
                true, std::memory_order_acq_rel)) {
            LogCategory(
                "init",
                "[VULKAN][NO-GL] Passed through the 26.2+ WGL bootstrap swap "
                "before any WGL context query, GLEW initialization, GL object "
                "creation, or OpenGL OBS redirect.");
        }
        return next(hDc);
    }

    // Merely loading opengl32.dll is not backend detection. A real swap from a
    // live WGL context is the first authoritative OpenGL frame.
    thread_local int s_swapBuffersHookDepth = 0;
    struct SwapBuffersHookDepthScope {
        int& depth;
        explicit SwapBuffersHookDepthScope(int& value) : depth(value) { ++depth; }
        ~SwapBuffersHookDepthScope() { --depth; }
    } depthScope(s_swapBuffersHookDepth);
    if (s_swapBuffersHookDepth > 1) {
        return next(hDc);
    }
    GameTest::OnRenderThreadFrame();

    OpenGlFrame frame;
    StartOpenGlFrame(frame);

    try {
        const HGLRC currentContext = wglGetCurrentContext();
        if (!currentContext) return next(hDc);
        void* trackedWindow = nullptr;
        HWND trackedHwnd = NULL;
        uint64_t trackedGeneration = 0;
        bool trackedNoApi = false;
        bool hasTrackedNativeWindow =
            GetTrackedGlfwWindow(trackedWindow, trackedHwnd, trackedGeneration, trackedNoApi) ||
            GetTrackedSdlWindow(trackedWindow, trackedHwnd, trackedGeneration, trackedNoApi);
        if (!hasTrackedNativeWindow) {
            // Late injection can miss the GLFW or SDL3 create-window hook. A
            // current library-owned OpenGL window is a safe recovery signal;
            // a Vulkan bootstrap WGL context has no such window.
            const auto getCurrent = glfwGetCurrentContextProc.load(std::memory_order_acquire);
            if (getCurrent && (trackedWindow = getCurrent()) && glfwGetWin32WindowProc) {
                trackedHwnd = glfwGetWin32WindowProc(trackedWindow);
                DWORD pid = 0;
                if (trackedHwnd && IsWindow(trackedHwnd) &&
                    GetWindowThreadProcessId(trackedHwnd, &pid) != 0 && pid == GetCurrentProcessId()) {
                    TrackGlfwWindow(trackedWindow, trackedHwnd, false, GetCurrentThreadId());
                    trackedNoApi = false;
                }
            }
            if (!trackedHwnd) {
                const auto getCurrentSdlWindow = sdlGlGetCurrentWindowProc.load(std::memory_order_acquire);
                if (getCurrentSdlWindow && (trackedWindow = getCurrentSdlWindow())) {
                    trackedHwnd = ResolveSdlWindowHwnd(trackedWindow);
                    DWORD pid = 0;
                    if (trackedHwnd && IsWindow(trackedHwnd) &&
                        GetWindowThreadProcessId(trackedHwnd, &pid) != 0 && pid == GetCurrentProcessId()) {
                        TrackSdlWindow(trackedWindow, trackedHwnd, false, GetCurrentThreadId());
                        trackedNoApi = false;
                    }
                }
            }
        }
        const HWND swapHwnd = WindowFromDC(hDc);
        if (hasTrackedNativeWindow && swapHwnd != trackedHwnd && ReplaceHiddenSdlHelperWindow(trackedHwnd, swapHwnd)) {
            GetTrackedSdlWindow(trackedWindow, trackedHwnd, trackedGeneration, trackedNoApi);
        }
        const bool isTrackedWindow = trackedWindow && trackedHwnd && !trackedNoApi && swapHwnd == trackedHwnd;
        const bool isLegacyLwjglWindow = !trackedWindow && IsLegacyLwjglWindow(swapHwnd);
        if (!isTrackedWindow && !isLegacyLwjglWindow) return next(hDc);

        if (!PrepareOpenGlRenderer()) return next(hDc);
        const HWND hwnd = WindowFromDC(hDc);
        if (!DrawOpenGlFrame(frame, hwnd)) return next(hDc);

        SyncLegacyLwjglRequestedResizeOnSwapThread(hwnd);

        MarkOpenGlPresent(frame);
        BOOL result = next(hDc);
        FinishOpenGlFrame(frame);

        return result;
    } catch (const SE_Exception& e) {
        LogException("hkwglSwapBuffers (SEH)", e.getCode(), e.getInfo());
        return next(hDc);
    } catch (const std::exception& e) {
        LogException("hkwglSwapBuffers", e);
        return next(hDc);
    } catch (...) {
        Log("FATAL UNKNOWN EXCEPTION in hkwglSwapBuffers!");
        return next(hDc);
    }
}

BOOL WINAPI hkwglSwapBuffers(HDC hDc) { return SwapBuffersHook_Impl(owglSwapBuffers, hDc); }

BOOL WINAPI hkwglSwapBuffers_ThirdParty(HDC hDc) {
    void* installedHookTarget = g_wglSwapBuffersThirdPartyHookTarget.load(std::memory_order_acquire);
    if (installedHookTarget == reinterpret_cast<void*>(&hkwglSwapBuffers)) {
        const WGLSWAPBUFFERS thirdParty = g_owglSwapBuffersThirdParty.load(std::memory_order_acquire);
        WGLSWAPBUFFERS next = (thirdParty && thirdParty != reinterpret_cast<WGLSWAPBUFFERS>(&hkwglSwapBuffers_ThirdParty))
                                  ? thirdParty
                                  : owglSwapBuffers;
        return next ? next(hDc) : FALSE;
    }

    void* caller_address = _ReturnAddress();
    if (IsDisallowedThirdPartySwapCaller(caller_address)) {
        const WGLSWAPBUFFERS thirdParty = g_owglSwapBuffersThirdParty.load(std::memory_order_acquire);
        WGLSWAPBUFFERS next = (thirdParty && thirdParty != reinterpret_cast<WGLSWAPBUFFERS>(&hkwglSwapBuffers_ThirdParty))
                                  ? thirdParty
                                  : owglSwapBuffers;
        return next ? next(hDc) : FALSE;
    }

    WGLSWAPBUFFERS next = g_owglSwapBuffersThirdParty.load(std::memory_order_acquire);
    if (!next) next = owglSwapBuffers;
    return SwapBuffersHook_Impl(next, hDc);
}
