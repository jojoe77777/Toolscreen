#include "render/opengl_frame.h"

#include "common/profiler.h"
#include "common/resize_perf.h"
#include "common/utils.h"
#include "features/fake_cursor.h"
#include "features/virtual_camera.h"
#include "gui/gui.h"
#include "input/hotkeys.h"
#include "platform/crash_handler.h"
#include "platform/game_window.h"
#include "platform/gl_capture.h"
#include "platform/gl_platform.h"
#include "platform/process.h"
#include "render/game_viewport.h"
#include "render/mirror_thread.h"
#include "render/render.h"
#include "render/render_backend.h"
#include "runtime/app_state.h"
#include "runtime/frame_limiter.h"
#include "runtime/logic_thread.h"
#include "testing/game_test_mode.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <memory>
#include <mutex>

// GLEW owns process-global dispatch tables.  Only the first real Minecraft
// WGL context is allowed to populate them (a loader/bootstrap context must
// never win this race).
static std::mutex g_openGlInitializationMutex;
static platform::gl::Context g_openGlRenderContext = nullptr;

// Runs from a destructor during exception unwind, so a fault here must not escape (-> terminate).
static void RestoreGLStateNoThrow(const GLState& s) {
    platform::RunFaultGuarded([](void* state) { RestoreGLState(*static_cast<const GLState*>(state)); }, const_cast<GLState*>(&s));
}

void StartOpenGlFrame(OpenGlFrame& frame) {
    frame.start = std::chrono::high_resolution_clock::now();
    platform::InstallThreadFaultHandler();

    const GLuint trackedFramebufferTextureId = g_lastTrackedGameFramebufferTextureId.load(std::memory_order_acquire);
    const GLuint trackedGameTextureId = (trackedFramebufferTextureId != UINT_MAX)
                                            ? trackedFramebufferTextureId
                                            : g_lastTrackedGameTextureBindId.load(std::memory_order_acquire);
    const unsigned long currentSwapThreadId = platform::GetOwnThreadId();
    const unsigned long previousSwapThreadId = g_lastSwapBuffersThreadId.exchange(currentSwapThreadId, std::memory_order_acq_rel);
    if (previousSwapThreadId != 0 && previousSwapThreadId != currentSwapThreadId) {
        InvalidateTrackedGameTextureId(false);
    }

    {
        PROFILE_SCOPE_CAT("Calculate Game Texture ID", "SwapBuffers");
        const GLuint cachedGameTextureId = g_cachedGameTextureId.load(std::memory_order_acquire);
        if (trackedGameTextureId != UINT_MAX && cachedGameTextureId != trackedGameTextureId) {
            g_cachedGameTextureId.store(trackedGameTextureId, std::memory_order_release);
        }
    }
}

bool PrepareOpenGlRenderer() {
    const platform::gl::Context currentContext = platform::gl::GetCurrentContext();
    std::lock_guard<std::mutex> openGlLock(g_openGlInitializationMutex);
    if (g_glewLoaded.load(std::memory_order_acquire) && g_openGlRenderContext != currentContext) {
        return false;
    }
    if (!g_glewLoaded.load(std::memory_order_acquire)) {
        PROFILE_SCOPE_CAT("GLEW Initialization", "SwapBuffers");
        if (!platform::gl::LoadFunctions()) { return false; }
        g_openGlRenderContext = currentContext;
        g_glewLoaded.store(true, std::memory_order_release);
        LogCategory("init", "[RENDER] GLEW Initialized successfully.");
        g_welcomeToastVisible.store(true);
        CursorTextures::LoadCursorTextures();
        platform::gl::OnFunctionsLoaded();
    }
    // Latch only after a GLFW-owned WGL context has initialized
    // successfully. Failed and bootstrap swaps remain uncommitted.
    if (!TryLatchRenderBackend(RenderBackend::OpenGL)) return false;
    return true;
}

bool DrawOpenGlFrame(OpenGlFrame& frame, platform::WindowHandle window) {
    if (g_isShuttingDown.load()) { return false; }

    // Start logic thread if not already running (handles OBS detection, hotkey resets, etc.)
    if (!g_logicThreadRunning.load() && g_configLoaded.load()) { StartLogicThread(); }

    // A config that failed to load is never marked loaded, so the error screen has to be drawn before the early
    // exit below. The window still needs subclassing so the error screen's buttons receive mouse input.
    if (!g_configLoaded.load() && g_configLoadFailed.load()) {
        if (!window) { return false; }
        platform::SetGameWindow(window);
        platform::AttachToGameWindow(window);
        HandleConfigLoadFailed();
        return false;
    }

    // Early exit if config hasn't been loaded yet (prevents race conditions during startup)
    if (!g_configLoaded.load()) { return false; }

    auto frameCfgSnap = GetConfigSnapshot();
    if (!frameCfgSnap) { return false; }
    const Config& frameCfg = *frameCfgSnap;

    if (!window) { return false; }
    platform::BeginGameFrame(window);

    SyncVirtualCameraRuntimeState(frameCfg.debug.virtualCameraEnabled);

    // This copy is expensive: it blits the full game texture + inserts fences + flushes.
    {
        const bool needCaptureForMirrors = (g_activeMirrorCaptureCount.load(std::memory_order_acquire) > 0);
        const bool needCaptureForEyeZoom = g_showEyeZoom.load(std::memory_order_relaxed) ||
                                           g_isTransitioningFromEyeZoom.load(std::memory_order_relaxed);
        const bool needCaptureForObsOrVc = g_graphicsHookDetected.load(std::memory_order_acquire) || IsVirtualCameraActive() ||
                                           GameTest::ShouldForceSharedObsFrame();

        const long long pickerRequestMs = g_mirrorColorPickerCaptureRequestMs.load(std::memory_order_acquire);
        bool needCaptureForColorPicker = false;
        if (pickerRequestMs != 0) {
            const long long nowMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            needCaptureForColorPicker = (nowMs - pickerRequestMs) < kMirrorColorPickerCaptureRequestTimeoutMs;
        }

        const bool needAsyncCaptureCopy = needCaptureForObsOrVc || needCaptureForColorPicker;
        if (needAsyncCaptureCopy) {
            static auto s_lastMirrorOnlyCaptureSubmit = std::chrono::steady_clock::time_point{};
            static int s_lastMirrorOnlyW = 0;
            static int s_lastMirrorOnlyH = 0;
            bool allowCaptureThisFrame = true;

            GLuint gameTexture = g_cachedGameTextureId.load(std::memory_order_acquire);
            if (gameTexture != UINT_MAX) {
                ModeViewportInfo viewport = GetCurrentModeViewport();
                int textureWidth = 0;
                int textureHeight = 0;
                const bool hasTextureSize = GetTexture2DLevel0Size(gameTexture, textureWidth, textureHeight);
                const int captureWidth = hasTextureSize ? textureWidth : (viewport.valid ? viewport.width : 0);
                const int captureHeight = hasTextureSize ? textureHeight : (viewport.valid ? viewport.height : 0);

                if (captureWidth > 0 && captureHeight > 0) {

                    int throttleFps = 0;
                    if (!needCaptureForObsOrVc && !needCaptureForEyeZoom) {
                        if (needCaptureForMirrors) {
                            const int maxMirrorFps = g_activeMirrorCaptureMaxFps.load(std::memory_order_acquire);
                            if (maxMirrorFps > 0 && !IsMirrorRealtimeFps(maxMirrorFps)) { throttleFps = maxMirrorFps; }
                        } else if (needCaptureForColorPicker) {
                            throttleFps = kMirrorColorPickerCaptureFps;
                        }
                    }
                    if (throttleFps > 0) {
                        const auto now = std::chrono::steady_clock::now();
                        const double intervalMsD = 1000.0 / static_cast<double>((std::max)(1, throttleFps));
                        const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double, std::milli>(intervalMsD));

                        const bool dimsChanged = (captureWidth != s_lastMirrorOnlyW) || (captureHeight != s_lastMirrorOnlyH);

                        if (!dimsChanged && s_lastMirrorOnlyCaptureSubmit.time_since_epoch().count() != 0) {
                            if ((now - s_lastMirrorOnlyCaptureSubmit) < interval) {
                                allowCaptureThisFrame = false;
                            }
                        }

                        if (allowCaptureThisFrame) {
                            s_lastMirrorOnlyCaptureSubmit = now;
                            s_lastMirrorOnlyW = captureWidth;
                            s_lastMirrorOnlyH = captureHeight;
                        }
                    }

                    // SubmitFrameCapture already inserts its own fences and flushes after them;
                    // avoid an extra glFlush here (it can reduce FPS by forcing more driver work per frame).
                    if (allowCaptureThisFrame) {
                        EnsureCaptureTextureInitialized(captureWidth, captureHeight);
                        SubmitFrameCapture(gameTexture, captureWidth, captureHeight);
                    }
                }
            }
        }
    }

    platform::CheckGameWindowAttachment(window);
    platform::ApplyPendingInputState(window);
    RunRequestedInputActions(window);
    ProcessDeferredConfigSave();

    {
        bool showTextureGrid = frameCfg.debug.showTextureGrid;
        ModeViewportInfo viewport = GetCurrentModeViewport();
        // The grid is drawn with the other ImGui content, where the game's GL state is saved and restored
        g_showTextureGrid.store(showTextureGrid, std::memory_order_relaxed);
        g_textureGridModeWidth.store(viewport.width, std::memory_order_relaxed);
        g_textureGridModeHeight.store(viewport.height, std::memory_order_relaxed);
    }

    const int fullW = GetCachedWindowWidth(), fullH = GetCachedWindowHeight();

    int windowWidth = 0, windowHeight = 0;
    platform::GetClientSize(window, windowWidth, windowHeight);

    platform::gl_capture::BeginFrame({ windowWidth, windowHeight, fullW, fullH });

    if (g_configLoadFailed.load()) {
        Log("Configuration load failed");
        HandleConfigLoadFailed();
        return false;
    }

    // Lock-free read of current mode ID from double-buffer
    frame.modeId = GetPublishedCurrentModeId();
    const std::string& desiredModeId = frame.modeId;

    // Lock-free read of last frame mode ID from double-buffer
    std::string lastFrameModeIdCopy = g_lastFrameModeIdBuffers[g_lastFrameModeIdIndex.load(std::memory_order_acquire)];

    if (IsModeTransitionActive()) {
        g_isTransitioningMode = true;
    } else if (lastFrameModeIdCopy != desiredModeId) {
        PROFILE_SCOPE_CAT("Mode Transition Complete", "SwapBuffers");
        g_isTransitioningMode = true;
        Log("Mode transition detected (no animation): " + lastFrameModeIdCopy + " -> " + desiredModeId);

        // The logic thread can publish another size for the mode during this frame, and then asks for it itself. Looking again after
        // each request makes the newest size the last one that the game gets.
        int requestedWidth = 0, requestedHeight = 0;
        for (;;) {
            const auto newestCfg = GetConfigSnapshot();
            const ModeConfig* newMode = newestCfg ? GetModeFromSnapshotOrFallback(*newestCfg, desiredModeId) : nullptr;
            if (!newMode || (newMode->width == requestedWidth && newMode->height == requestedHeight)) { break; }
            requestedWidth = newMode->width;
            requestedHeight = newMode->height;
            platform::RequestGameResize(window, requestedWidth, requestedHeight, "swapbuffers:mode_transition_complete");
        }
    }

    // Note: Video player update is now done in render_thread

    bool showPerformanceOverlay = frameCfg.debug.showPerformanceOverlay;
    bool showProfiler = frameCfg.debug.showProfiler;

    Profiler::GetInstance().SetEnabled(showProfiler);
    if (showProfiler) { Profiler::GetInstance().MarkAsRenderThread(); }

    // Points into frameCfgSnap, which stays alive (and immutable) for the rest of this hook.
    const ModeConfig* modeToRender = GetModeFromSnapshotOrFallback(frameCfg, desiredModeId);
    if (!modeToRender && g_isTransitioningMode) {
        modeToRender = GetModeFromSnapshotOrFallback(frameCfg, lastFrameModeIdCopy);
    }

    if (!modeToRender) {
        Log("ERROR: Could not find mode to render, aborting frame");
        return false;
    }

    bool isEyeZoom = modeToRender->id == "EyeZoom";
    bool shouldRenderGui = g_showGui.load();
    if (!shouldRenderGui) { SaveConfigAfterGuiClose(); }

    bool isTransitioningFromEyeZoom = false;
    int eyeZoomAnimatedViewportX = -1;

    if (IsModeTransitionActive()) {
        ModeTransitionState eyeZoomTransitionState = GetModeTransitionState();
        std::string fromModeId = eyeZoomTransitionState.fromModeId;
        const bool slideAnimationsEnabled = eyeZoomTransitionState.gameTransition == GameTransitionType::Bounce;
        auto interpolateTransitionX = [&]() {
            return static_cast<int>(eyeZoomTransitionState.fromX +
                                    (eyeZoomTransitionState.targetX - eyeZoomTransitionState.fromX) *
                                        eyeZoomTransitionState.moveProgress);
        };

        if (slideAnimationsEnabled && !isEyeZoom && fromModeId == "EyeZoom") {
            isTransitioningFromEyeZoom = true;
            eyeZoomAnimatedViewportX = interpolateTransitionX();
        } else if (slideAnimationsEnabled && isEyeZoom && fromModeId != "EyeZoom") {
            eyeZoomAnimatedViewportX = eyeZoomTransitionState.x;
        }
    }

    // Set global GUI state for render thread to pick up
    g_shouldRenderGui.store(shouldRenderGui, std::memory_order_relaxed);
    g_showPerformanceOverlay.store(showPerformanceOverlay, std::memory_order_relaxed);
    g_showProfiler.store(showProfiler, std::memory_order_relaxed);
    bool hideAnimOnScreenEyeZoom = frameCfg.hideAnimationsInGame;
    bool showEyeZoomOnScreen = isEyeZoom || (isTransitioningFromEyeZoom && !hideAnimOnScreenEyeZoom);
    g_showEyeZoom.store(showEyeZoomOnScreen, std::memory_order_relaxed);
    g_eyeZoomFadeOpacity.store(1.0f, std::memory_order_relaxed);
    g_eyeZoomAnimatedViewportX.store(eyeZoomAnimatedViewportX, std::memory_order_relaxed);
    // Release ensures all preceding EyeZoom stores are visible when the reader acquires this value
    g_isTransitioningFromEyeZoom.store(isTransitioningFromEyeZoom, std::memory_order_release);

    if (!g_glInitialized.load(std::memory_order_acquire)) {
        PROFILE_SCOPE_CAT("GPU Resource Init Check", "SwapBuffers");
        Log("[RENDER] Conditions met for GPU resource initialization.");
        InitializeGPUResources();

        if (!g_glInitialized.load(std::memory_order_acquire)) {
            Log("FATAL: GPU resource initialization failed. Aborting custom render for this frame.");
            return false;
        }
    }

    // Note: Game state reset (wall/title/waiting) is now handled by logic_thread

    GLState s;
    {
        PROFILE_SCOPE_CAT("OpenGL State Backup", "SwapBuffers");
        SaveGLState(&s);
    }
    struct GLStateGuard {
        const GLState* st;
        bool armed;
        ~GLStateGuard() { if (armed) RestoreGLStateNoThrow(*st); }
    } glStateGuard{ &s, true };

    {
        PROFILE_SCOPE_CAT("Texture Cleanup", "SwapBuffers");
        if (g_hasTexturesToDelete.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(g_texturesToDeleteMutex);
            if (!g_texturesToDelete.empty()) {
                glDeleteTextures((GLsizei)g_texturesToDelete.size(), g_texturesToDelete.data());
                g_texturesToDelete.clear();
            }
            g_hasTexturesToDelete.store(false, std::memory_order_release);
        }
    }

    if (g_pendingImageLoad) {
        PROFILE_SCOPE_CAT("Pending Image Load", "SwapBuffers");
        LoadAllImages();
        g_allImagesLoaded = true;
        g_pendingImageLoad = false;
    }

    {
        PROFILE_SCOPE_CAT("Decoded Image Uploads", "SwapBuffers");
        ProcessPendingDecodedImages();
    }

    int current_gameW = modeToRender->width;
    int current_gameH = modeToRender->height;

    g_obsCaptureReady.store(false);

    bool hideAnimOnScreen = frameCfg.hideAnimationsInGame && IsModeTransitionActive();
    {
        PROFILE_SCOPE_CAT("Normal Mode Handling", "Rendering");
        RenderMode(modeToRender, s, current_gameW, current_gameH, hideAnimOnScreen, false);
    }

    // All ImGui rendering is handled by render thread (via FrameRenderRequest ImGui state fields)

    // Render fake cursor overlay if enabled (MUST be after RestoreGLState)
    {
        bool fakeCursorEnabled = frameCfg.debug.fakeCursor;
        if (fakeCursorEnabled) {
            PROFILE_SCOPE_CAT("Fake Cursor Rendering", "Rendering");
            if (IsCursorVisible()) { RenderFakeCursor(window, windowWidth, windowHeight); }
        }
    }

    // OBS capture sampling and the game's SwapBuffers cadence are not
    // phase-locked.  Throttling this compose pass to an independent wall
    // clock can make OBS sample the same published texture twice, even
    // when both OBS and the game are running normally.  Compose once per
    // OpenGL game frame; the OBS consumer remains free to sample at its
    // own rate.
    const bool shouldRenderObsHookFrame =
        g_graphicsHookDetected.load(std::memory_order_acquire) || GameTest::ShouldForceSharedObsFrame();
    const bool shouldRenderVirtualCameraFrame = IsVirtualCameraActive() && ShouldCaptureVirtualCameraFrame();
    const bool shouldRenderSharedObsFrame = shouldRenderObsHookFrame || shouldRenderVirtualCameraFrame;
    bool sharedObsFrameRendered = false;
    if (shouldRenderSharedObsFrame) {
        PROFILE_SCOPE_CAT("Capture Shared OBS/Virtual Camera Frame", "OBS");
        sharedObsFrameRendered = RenderSameThreadObsFrame(modeToRender, s, current_gameW, current_gameH, false);
    }
    if (shouldRenderVirtualCameraFrame && sharedObsFrameRendered) {
        PROFILE_SCOPE_CAT("Capture Virtual Camera Frame", "VirtualCamera");
        CaptureSameThreadVirtualCameraFrame();
    }

    {
        PROFILE_SCOPE_CAT("OpenGL State Restore", "SwapBuffers");
        RestoreGLState(s);
        glStateGuard.armed = false;
    }

    Profiler::GetInstance().EndFrame();

    // Update last frame mode ID using lock-free double-buffer
    // We're the only writer on this thread, so no lock needed - just atomic swap
    {
        int nextIndex = 1 - g_lastFrameModeIdIndex.load(std::memory_order_relaxed);
        g_lastFrameModeIdBuffers[nextIndex] = desiredModeId;
        g_lastFrameModeIdIndex.store(nextIndex, std::memory_order_release);
        g_lastFrameModeId = desiredModeId; // Keep legacy variable in sync (no lock needed - single writer)
    }

    g_isTransitioningMode = false;

    frame.waited = LimitFrameRate(frameCfg.fpsLimit);

    if (IsModeTransitionActive()) {
        PROFILE_SCOPE_CAT("Mode Transition Animation", "SwapBuffers");
        UpdateModeTransition();
    }

    if (frameCfg.debug.delayRenderingUntilFinished) {
        const auto finishStartTime = std::chrono::high_resolution_clock::now();
        glFinish();
        frame.waited += std::chrono::high_resolution_clock::now() - finishStartTime;
    }

    return true;
}

void MarkOpenGlPresent(OpenGlFrame& frame) { frame.presentStart = std::chrono::high_resolution_clock::now(); }

void FinishOpenGlFrame(OpenGlFrame& frame) {
    ResizePerf::OnFrameEnd();

    auto swapEndTime = std::chrono::high_resolution_clock::now();
    std::chrono::duration<double, std::milli> swapDuration = swapEndTime - frame.presentStart;
    g_originalFrameTimeMs = swapDuration.count();

    std::chrono::duration<double, std::milli> fp_ms = frame.presentStart - frame.start - frame.waited;
    g_lastFrameTimeMs = fp_ms.count();

    // Update last frame mode ID for next frame's viewport calculations (lock-free)
    {
        int nextIndex = 1 - g_lastFrameModeIdIndex.load(std::memory_order_relaxed);
        g_lastFrameModeIdBuffers[nextIndex] = frame.modeId;
        g_lastFrameModeIdIndex.store(nextIndex, std::memory_order_release);
        g_lastFrameModeId = frame.modeId;
    }
}
