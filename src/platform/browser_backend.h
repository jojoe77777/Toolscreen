#pragma once

#include "features/browser_overlay_status.h"

#include <functional>
#include <string>

// The browser's half of BrowserOverlayConfig, with the sizes and the FPS already limited.
struct BrowserOverlaySettings {
    std::string name;
    std::string url;
    std::string customCss;
    int width = 1280;
    int height = 720;
    int fps = 15;
    bool transparentBackground = false;
    bool muteAudio = true;
    bool hardwareAcceleration = true;
    bool allowSystemMediaKeys = true;
    bool reloadOnUpdate = false;
    int reloadIntervalMs = 0;
};

namespace platform {

// The backend runs on its own until it is stopped and gets everything from browser_overlay_frames.
void StartBrowserBackend();
// Returns once no browser is left. macOS: only on the main thread. Another thread queues the work.
void StopBrowserBackend();
// Without the permission of RequestWindowCapturePermission, video and WebGL stay empty in the overlays. Cheap. Windows: false.
bool BrowsersNeedCapturePermission();

} // namespace platform

// Shared code in features/browser_overlay.cpp that the backends call. Any thread.
namespace browser_overlay_frames {

struct Change {
    bool isNew = false;
    bool url = false;
    bool css = false;
    bool size = false;
    bool transparency = false;
    bool mediaKeys = false;
    bool hardwareAcceleration = false;
};
// Compares the published config with the overlays that the backend knows. onChanged runs for every overlay, also without a change.
// Holds no lock during the callbacks.
void Reconcile(const std::function<void(const BrowserOverlaySettings& settings, const Change& change)>& onChanged,
               const std::function<void(const std::string& name)>& onRemoved);
bool AreOverlaysVisible();

// rgba: top row first, no padding, straight alpha. Copies the pixels.
void SubmitFrame(const std::string& name, const unsigned char* rgba, int width, int height, bool fromTransparentCapture);
void SetStatus(const std::string& name, const BrowserOverlayStatusInfo& info);
// The backend could not start. Every overlay reports this code, also one that is added later.
void SetBackendFailure(int code);
// Does nothing while the address is invalid.
void SetLoadStatus(const std::string& name, const BrowserOverlayStatusInfo& info);
// True once after RequestBrowserOverlayRefresh. Load the page again and capture at once.
bool TakeReloadRequest(const std::string& name);
std::string BuildInjectedCss(const BrowserOverlaySettings& settings);

} // namespace browser_overlay_frames
