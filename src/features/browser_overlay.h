#pragma once

#include "features/browser_overlay_status.h"
#include "gui/gui.h"
#include <GL/glew.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

inline constexpr std::size_t kBrowserOverlayMaxFrameBytes = 100ull * 1024ull * 1024ull; // A frame has to be smaller

// Starts the address with "https://" ("http://" for this PC and plain IP addresses) if it only lacks that, like
// "twitch.tv/name". Empty for anything else.
std::string GetBrowserOverlayRetryUrl(const std::string& url);

bool ShouldReloadBrowserOverlay(bool reloadRequested, int reloadIntervalMs, long long msSinceLastReload);

// The entry after lastServed, starting over at the end, so every overlay gets its turn.
template <typename Map> typename Map::iterator NextBrowserOverlayInTurn(Map& pending, const std::string& lastServed) {
    auto it = pending.upper_bound(lastServed);
    return it != pending.end() ? it : pending.begin();
}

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
