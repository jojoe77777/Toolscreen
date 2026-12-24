#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "gui/gui.h"
#include <GL/glew.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Starts the address with "https://" ("http://" for this PC and plain IP addresses) if it only lacks that, like
// "twitch.tv/name". Empty for anything else.
std::string GetBrowserOverlayRetryUrl(const std::string& url);

bool ShouldReloadBrowserOverlay(bool reloadRequested, int reloadIntervalMs, long long msSinceLastReload);

// The entry after lastServed, starting over at the end, so every overlay gets its turn.
template <typename Map> typename Map::iterator NextBrowserOverlayInTurn(Map& pending, const std::string& lastServed) {
    auto it = pending.upper_bound(lastServed);
    return it != pending.end() ? it : pending.begin();
}

// What the browser of an overlay is doing. Unknown until the browser thread has picked the overlay up.
enum class BrowserOverlayStatus {
    Unknown,
    Starting,
    Loading,
    Loaded,
    InvalidAddress,
    AddressNotFound,
    CannotConnect,
    TimedOut,
    BadCertificate,
    HttpError,
    LoadFailed,
    WebViewFailed,
    BrowserExited,
};

struct BrowserOverlayStatusInfo {
    BrowserOverlayStatus status = BrowserOverlayStatus::Unknown;
    int code = 0; // The HTTP status for HttpError, the WebView2 or Windows error for the other failures
};

struct BrowserOverlayTextureFrame {
    GLuint textureId = 0;
    int textureWidth = 0;
    int textureHeight = 0;
};

struct BrowserOverlayPixelFrame {
    std::shared_ptr<const std::vector<unsigned char>> pixels;
    int width = 0;
    int height = 0;
    uint64_t generation = 0;
};

void StartBrowserOverlayThread();
void StopBrowserOverlayThread();
void CleanupBrowserOverlayCache();
void RemoveBrowserOverlayFromCache(const std::string& overlayId);
void RequestBrowserOverlayRefresh(const std::string& overlayId);
BrowserOverlayStatusInfo GetBrowserOverlayStatus(const std::string& overlayId);
const BrowserOverlayConfig* FindBrowserOverlayConfig(const std::string& overlayId);
const BrowserOverlayConfig* FindBrowserOverlayConfigIn(const std::string& overlayId, const Config& config);
bool StageBrowserOverlayTestFrame(const BrowserOverlayConfig& config, const std::vector<unsigned char>& rgbaPixels, int width, int height);
bool PrepareBrowserOverlayTexture(const BrowserOverlayConfig& config, BrowserOverlayTextureFrame& outFrame);
bool AcquireBrowserOverlayPixelFrame(const BrowserOverlayConfig& config, BrowserOverlayPixelFrame& outFrame);
