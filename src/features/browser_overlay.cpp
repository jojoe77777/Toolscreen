#include "browser_overlay.h"

#include "common/utils.h"
#include "platform/browser_backend.h"
#include "platform/gl_platform.h"
#include "render/render.h"

#include <array>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr size_t kBrowserOverlayUploadPboCount = 3;

struct BrowserOverlayRenderData {
    unsigned char* pixelData = nullptr;
    int width = 0;
    int height = 0;

    BrowserOverlayRenderData() = default;
    ~BrowserOverlayRenderData() {
        if (pixelData) {
            delete[] pixelData;
            pixelData = nullptr;
        }
    }

    BrowserOverlayRenderData(const BrowserOverlayRenderData&) = delete;
    BrowserOverlayRenderData& operator=(const BrowserOverlayRenderData&) = delete;
};

struct BrowserOverlayCacheEntry {
    std::string name;
    std::string url;
    std::string customCss;
    int browserWidth = 1280;
    int browserHeight = 720;
    int fps = 15;
    std::atomic<bool> transparentBackground{ false };
    bool muteAudio = true;
    bool hardwareAcceleration = true;
    bool allowSystemMediaKeys = true;
    bool reloadOnUpdate = false;
    int reloadInterval = 0;
    bool markedForRemoval = false;
    bool reloadRequested = false;
    std::atomic<BrowserOverlayStatusInfo> status{ BrowserOverlayStatusInfo{ BrowserOverlayStatus::Starting, 0 } }; // For the settings

    std::unique_ptr<BrowserOverlayRenderData> writeBuffer = std::make_unique<BrowserOverlayRenderData>();
    std::unique_ptr<BrowserOverlayRenderData> readyBuffer = std::make_unique<BrowserOverlayRenderData>();
    std::unique_ptr<BrowserOverlayRenderData> backBuffer = std::make_unique<BrowserOverlayRenderData>();
    std::atomic<bool> hasNewFrame{ false };
    std::mutex producerMutex; // Guards writeBuffer: a backend can fill it from two threads. Lock before swapMutex
    std::mutex swapMutex;
    std::mutex renderStateMutex;

    GLuint glTextureId = 0;
    int glTextureWidth = 0;
    int glTextureHeight = 0;
    std::array<GLuint, kBrowserOverlayUploadPboCount> uploadPbos{};
    size_t nextUploadPboIndex = 0;
    BrowserOverlayRenderData* lastUploadedRenderData = nullptr;
    BrowserOverlayRenderData* lastPublishedRenderData = nullptr;
    std::shared_ptr<const std::vector<unsigned char>> publishedPixels;
    uint64_t publishedGeneration = 0;
    bool filterInitialized = false;
    bool lastPixelatedScaling = false;
};

struct BrowserOverlayPendingGlCleanup {
    GLuint textureId = 0;
    std::array<GLuint, kBrowserOverlayUploadPboCount> uploadPbos{};
};

struct PixelStoreStateGuard {
    GLint unpackAlignment = 4;
    GLint unpackRowLength = 0;
    GLint unpackSkipRows = 0;
    GLint unpackSkipPixels = 0;

    PixelStoreStateGuard() {
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPixels);
    }

    ~PixelStoreStateGuard() {
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPixels);
    }
};

auto& g_browserOverlayCache = *new std::map<std::string, std::shared_ptr<BrowserOverlayCacheEntry>>; // Never destroyed, see g_monitorThread
std::mutex g_browserOverlayCacheMutex;

std::vector<BrowserOverlayPendingGlCleanup> g_browserOverlayPendingGlCleanup;
std::mutex g_browserOverlayPendingGlCleanupMutex;

bool g_browserBackendStarted = false;
std::atomic<int> g_browserBackendFailure{ 0 };

void UpdateBrowserOverlayBuffer(BrowserOverlayCacheEntry& entry, const unsigned char* pixels, int width, int height, bool fromTransparentCapture) {
    if (!pixels || width <= 0 || height <= 0) {
        return;
    }

    std::lock_guard<std::mutex> producerLock(entry.producerMutex);
    // Captures of the opaque page have taken over since this frame was captured, and they are newer.
    if (fromTransparentCapture && !entry.transparentBackground) {
        return;
    }

    if (entry.writeBuffer->width != width || entry.writeBuffer->height != height) {
        if (entry.writeBuffer->pixelData) {
            delete[] entry.writeBuffer->pixelData;
            entry.writeBuffer->pixelData = nullptr;
        }
        entry.writeBuffer->width = width;
        entry.writeBuffer->height = height;
        const size_t bufferSize = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        if (bufferSize > 0 && bufferSize < kBrowserOverlayMaxFrameBytes) {
            entry.writeBuffer->pixelData = new unsigned char[bufferSize];
        }
    }

    if (!entry.writeBuffer->pixelData) {
        return;
    }

    const size_t copySize = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    memcpy(entry.writeBuffer->pixelData, pixels, copySize);

    {
        std::lock_guard<std::mutex> lock(entry.swapMutex);
        entry.writeBuffer.swap(entry.readyBuffer);
        entry.hasNewFrame.store(true, std::memory_order_release);
    }
}

void QueueBrowserOverlayGlCleanup(BrowserOverlayCacheEntry& entry) {
    std::lock_guard<std::mutex> renderLock(entry.renderStateMutex);

    BrowserOverlayPendingGlCleanup cleanup{};
    cleanup.textureId = entry.glTextureId;
    cleanup.uploadPbos = entry.uploadPbos;

    entry.glTextureId = 0;
    entry.glTextureWidth = 0;
    entry.glTextureHeight = 0;
    entry.uploadPbos.fill(0);
    entry.nextUploadPboIndex = 0;
    entry.lastUploadedRenderData = nullptr;
    entry.filterInitialized = false;
    entry.lastPixelatedScaling = false;

    bool hasResources = cleanup.textureId != 0;
    if (!hasResources) {
        for (GLuint pboId : cleanup.uploadPbos) {
            if (pboId != 0) {
                hasResources = true;
                break;
            }
        }
    }

    if (!hasResources) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_browserOverlayPendingGlCleanupMutex);
    g_browserOverlayPendingGlCleanup.push_back(cleanup);
}

void FlushBrowserOverlayGlCleanup() {
    if (!platform::gl::HasCurrentContext()) {
        return;
    }

    std::vector<BrowserOverlayPendingGlCleanup> pending;
    {
        std::lock_guard<std::mutex> lock(g_browserOverlayPendingGlCleanupMutex);
        if (g_browserOverlayPendingGlCleanup.empty()) {
            return;
        }
        pending.swap(g_browserOverlayPendingGlCleanup);
    }

    for (const BrowserOverlayPendingGlCleanup& cleanup : pending) {
        if (cleanup.textureId != 0) {
            glDeleteTextures(1, &cleanup.textureId);
        }

        GLuint pboIds[kBrowserOverlayUploadPboCount] = {};
        GLsizei pboCount = 0;
        for (GLuint pboId : cleanup.uploadPbos) {
            if (pboId != 0) {
                pboIds[pboCount++] = pboId;
            }
        }
        if (pboCount > 0) {
            glDeleteBuffers(pboCount, pboIds);
        }
    }
}

void UploadBrowserOverlayTexture(BrowserOverlayCacheEntry& entry, const BrowserOverlayRenderData& renderData) {
    PixelStoreStateGuard pixelStoreGuard;
    if (entry.glTextureId == 0) {
        glGenTextures(1, &entry.glTextureId);
        BindTextureDirect(GL_TEXTURE_2D, entry.glTextureId);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        entry.filterInitialized = false;
    }

    BindTextureDirect(GL_TEXTURE_2D, entry.glTextureId);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    const size_t bufferSize = static_cast<size_t>(renderData.width) * static_cast<size_t>(renderData.height) * 4;
    bool uploadedWithPbo = false;
    if (bufferSize > 0 && bufferSize < kBrowserOverlayMaxFrameBytes) {
        const size_t pboIndex = entry.nextUploadPboIndex % kBrowserOverlayUploadPboCount;
        entry.nextUploadPboIndex = (pboIndex + 1) % kBrowserOverlayUploadPboCount;

        GLuint& pboId = entry.uploadPbos[pboIndex];
        if (pboId == 0) {
            glGenBuffers(1, &pboId);
        }

        if (pboId != 0) {
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pboId);
            glBufferData(GL_PIXEL_UNPACK_BUFFER, static_cast<GLsizeiptr>(bufferSize), nullptr, GL_STREAM_DRAW);

            GLbitfield mapFlags = GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT;
#ifdef GL_MAP_UNSYNCHRONIZED_BIT
            mapFlags |= GL_MAP_UNSYNCHRONIZED_BIT;
#endif
            void* mapped = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, static_cast<GLsizeiptr>(bufferSize), mapFlags);
            if (mapped) {
                memcpy(mapped, renderData.pixelData, bufferSize);
                const GLboolean unmapped = glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
                if (unmapped == GL_TRUE) {
                    if (entry.glTextureWidth != renderData.width || entry.glTextureHeight != renderData.height) {
                        entry.glTextureWidth = renderData.width;
                        entry.glTextureHeight = renderData.height;
                        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, renderData.width, renderData.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                                     nullptr);
                    } else {
                        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, renderData.width, renderData.height, GL_RGBA, GL_UNSIGNED_BYTE,
                                        nullptr);
                    }
                    uploadedWithPbo = true;
                }
            }

            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        }
    }

    if (!uploadedWithPbo) {
        if (entry.glTextureWidth != renderData.width || entry.glTextureHeight != renderData.height) {
            entry.glTextureWidth = renderData.width;
            entry.glTextureHeight = renderData.height;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, renderData.width, renderData.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         renderData.pixelData);
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, renderData.width, renderData.height, GL_RGBA, GL_UNSIGNED_BYTE,
                            renderData.pixelData);
        }
    }

    entry.lastUploadedRenderData = const_cast<BrowserOverlayRenderData*>(&renderData);
}

bool StageBrowserOverlayTestFrameInternal(const BrowserOverlayConfig& config, const std::vector<unsigned char>& rgbaPixels, int width,
                                         int height) {
    if (width <= 0 || height <= 0) {
        return false;
    }

    const size_t expectedByteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (rgbaPixels.size() != expectedByteCount) {
        return false;
    }

    std::shared_ptr<BrowserOverlayCacheEntry> entry;
    {
        std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
        auto& slot = g_browserOverlayCache[config.name];
        if (!slot) {
            slot = std::make_shared<BrowserOverlayCacheEntry>();
        }

        entry = slot;
        entry->name = config.name;
        entry->url = config.url;
        entry->customCss = config.customCss;
        entry->browserWidth = (std::max)(1, config.browserWidth);
        entry->browserHeight = (std::max)(1, config.browserHeight);
        entry->fps = (std::max)(1, config.fps);
        entry->transparentBackground = config.transparentBackground;
        entry->muteAudio = config.muteAudio;
        entry->allowSystemMediaKeys = config.allowSystemMediaKeys;
        entry->reloadOnUpdate = config.reloadOnUpdate;
        entry->reloadInterval = (std::max)(0, config.reloadInterval);
        entry->markedForRemoval = false;
    }

    std::lock_guard<std::mutex> swapLock(entry->swapMutex);
    entry->readyBuffer = std::make_unique<BrowserOverlayRenderData>();
    entry->readyBuffer->pixelData = new unsigned char[expectedByteCount];
    std::copy(rgbaPixels.begin(), rgbaPixels.end(), entry->readyBuffer->pixelData);
    entry->readyBuffer->width = width;
    entry->readyBuffer->height = height;
    entry->lastUploadedRenderData = nullptr;
    entry->hasNewFrame.store(true, std::memory_order_release);
    return true;
}

// Updates the entry of an overlay and returns what changed.
browser_overlay_frames::Change UpdateBrowserOverlayEntry(const BrowserOverlaySettings& settings, const BrowserOverlayConfig& config) {
    browser_overlay_frames::Change change;
    std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
    auto& slot = g_browserOverlayCache[config.name];
    if (!slot) {
        slot = std::make_shared<BrowserOverlayCacheEntry>();
        slot->name = config.name;
        change.isNew = true;
    } else {
        change.url = slot->url != config.url;
        change.css = slot->customCss != config.customCss;
        change.size = slot->browserWidth != config.browserWidth || slot->browserHeight != config.browserHeight;
        change.transparency = slot->transparentBackground != config.transparentBackground;
        change.mediaKeys = slot->allowSystemMediaKeys != config.allowSystemMediaKeys;
        change.hardwareAcceleration = slot->hardwareAcceleration != config.hardwareAcceleration;
        slot->markedForRemoval = false;
    }
    slot->url = settings.url;
    slot->customCss = settings.customCss;
    slot->browserWidth = settings.width;
    slot->browserHeight = settings.height;
    slot->fps = settings.fps;
    slot->transparentBackground = settings.transparentBackground;
    slot->muteAudio = settings.muteAudio;
    slot->hardwareAcceleration = settings.hardwareAcceleration;
    slot->allowSystemMediaKeys = settings.allowSystemMediaKeys;
    slot->reloadOnUpdate = settings.reloadOnUpdate;
    slot->reloadInterval = settings.reloadIntervalMs;
    return change;
}

std::shared_ptr<BrowserOverlayCacheEntry> FindBrowserOverlayEntry(const std::string& overlayId) {
    std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
    auto it = g_browserOverlayCache.find(overlayId);
    return it != g_browserOverlayCache.end() ? it->second : nullptr;
}

} // namespace

namespace browser_overlay_frames {

void Reconcile(const std::function<void(const BrowserOverlaySettings& settings, const Change& change)>& onChanged,
               const std::function<void(const std::string& name)>& onRemoved) {
    auto snapshot = GetConfigSnapshot();
    if (!snapshot) {
        return;
    }

    std::set<std::string> activeNames;
    for (const auto& config : snapshot->browserOverlays) {
        activeNames.insert(config.name);
        BrowserOverlaySettings settings;
        settings.name = config.name;
        settings.url = config.url;
        settings.customCss = config.customCss;
        settings.width = (std::max)(1, config.browserWidth);
        settings.height = (std::max)(1, config.browserHeight);
        settings.fps = (std::max)(1, config.fps);
        settings.transparentBackground = config.transparentBackground;
        settings.muteAudio = config.muteAudio;
        settings.hardwareAcceleration = config.hardwareAcceleration;
        settings.allowSystemMediaKeys = config.allowSystemMediaKeys;
        settings.reloadOnUpdate = config.reloadOnUpdate;
        settings.reloadIntervalMs = (std::max)(0, config.reloadInterval);
        onChanged(settings, UpdateBrowserOverlayEntry(settings, config));
    }

    std::map<std::string, std::shared_ptr<BrowserOverlayCacheEntry>> removedEntries;
    {
        std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
        for (auto it = g_browserOverlayCache.begin(); it != g_browserOverlayCache.end();) {
            if (it->second && (it->second->markedForRemoval || activeNames.find(it->first) == activeNames.end())) {
                removedEntries.emplace(it->first, std::move(it->second));
                it = g_browserOverlayCache.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (auto& [name, removed] : removedEntries) {
        if (removed) {
            QueueBrowserOverlayGlCleanup(*removed);
            onRemoved(name);
        }
    }
}

bool AreOverlaysVisible() { return g_browserOverlaysVisible.load(std::memory_order_acquire); }

void SubmitFrame(const std::string& name, const unsigned char* rgba, int width, int height, bool fromTransparentCapture) {
    if (const auto entry = FindBrowserOverlayEntry(name)) {
        UpdateBrowserOverlayBuffer(*entry, rgba, width, height, fromTransparentCapture);
    }
}

void SetStatus(const std::string& name, const BrowserOverlayStatusInfo& info) {
    if (const auto entry = FindBrowserOverlayEntry(name)) { entry->status.store(info, std::memory_order_relaxed); }
}

void SetBackendFailure(int code) { g_browserBackendFailure.store(code, std::memory_order_relaxed); }

// With an invalid address the browser keeps the page it had before, whose loads say nothing about the address.
void SetLoadStatus(const std::string& name, const BrowserOverlayStatusInfo& info) {
    const auto entry = FindBrowserOverlayEntry(name);
    if (entry && entry->status.load(std::memory_order_relaxed).status != BrowserOverlayStatus::InvalidAddress) {
        entry->status.store(info, std::memory_order_relaxed);
    }
}

bool TakeReloadRequest(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
    auto it = g_browserOverlayCache.find(name);
    return it != g_browserOverlayCache.end() && it->second && std::exchange(it->second->reloadRequested, false);
}

std::string BuildInjectedCss(const BrowserOverlaySettings& settings) {
    std::string css;

    if (settings.transparentBackground) {
        css += "html, body { background: transparent !important; }\n";
    }

    css += settings.customCss;

    return css;
}

} // namespace browser_overlay_frames

std::string GetBrowserOverlayRetryUrl(const std::string& url) {
    const std::string host = url.substr(0, url.find_first_of("/?#"));
    const std::string hostName = host.substr(0, host.find(':'));
    const bool isLocalhost = hostName == "localhost";
    if (host.empty() || !std::isalnum(static_cast<unsigned char>(host.front())) || host.find_first_of(" \\") != std::string::npos ||
        (!isLocalhost && hostName.find('.') == std::string::npos)) {
        return "";
    }
    const bool isIpAddress = hostName.find_first_not_of("0123456789.") == std::string::npos;
    return (isLocalhost || isIpAddress ? "http://" : "https://") + url;
}

bool ShouldReloadBrowserOverlay(bool reloadRequested, int reloadIntervalMs, long long msSinceLastReload) {
    return reloadRequested || (reloadIntervalMs > 0 && msSinceLastReload >= reloadIntervalMs);
}

bool StageBrowserOverlayTestFrame(const BrowserOverlayConfig& config, const std::vector<unsigned char>& rgbaPixels, int width, int height) {
    return StageBrowserOverlayTestFrameInternal(config, rgbaPixels, width, height);
}

const BrowserOverlayConfig* FindBrowserOverlayConfig(const std::string& overlayId) {
    const auto& overlays = g_config.browserOverlays;
    for (const auto& overlay : overlays) {
        if (overlay.name == overlayId) {
            return &overlay;
        }
    }
    return nullptr;
}

const BrowserOverlayConfig* FindBrowserOverlayConfigIn(const std::string& overlayId, const Config& config) {
    const auto& overlays = config.browserOverlays;
    for (const auto& overlay : overlays) {
        if (overlay.name == overlayId) {
            return &overlay;
        }
    }
    return nullptr;
}

void RemoveBrowserOverlayFromCache(const std::string& overlayId) {
    std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
    auto it = g_browserOverlayCache.find(overlayId);
    if (it != g_browserOverlayCache.end() && it->second) {
        it->second->markedForRemoval = true;
    }
}

void RequestBrowserOverlayRefresh(const std::string& overlayId) {
    std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
    auto it = g_browserOverlayCache.find(overlayId);
    if (it != g_browserOverlayCache.end() && it->second) {
        it->second->reloadRequested = true;
    }
}

BrowserOverlayStatusInfo GetBrowserOverlayStatus(const std::string& overlayId) {
    const int backendFailure = g_browserBackendFailure.load(std::memory_order_relaxed);
    if (backendFailure != 0) { return { BrowserOverlayStatus::WebViewFailed, backendFailure }; }

    std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
    const auto it = g_browserOverlayCache.find(overlayId);
    if (it == g_browserOverlayCache.end() || !it->second || it->second->markedForRemoval) { return {}; }
    return it->second->status.load(std::memory_order_relaxed);
}

void CleanupBrowserOverlayCache() {
    std::vector<std::shared_ptr<BrowserOverlayCacheEntry>> entries;
    {
        std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
        entries.reserve(g_browserOverlayCache.size());
        for (auto& [_, entry] : g_browserOverlayCache) {
            if (!entry) {
                continue;
            }
            entry->markedForRemoval = true;
            entries.push_back(entry);
        }
    }

    for (const auto& entry : entries) {
        if (entry) {
            QueueBrowserOverlayGlCleanup(*entry);
        }
    }

    FlushBrowserOverlayGlCleanup();
}

void StartBrowserOverlayThread() {
    g_browserBackendStarted = true;
    platform::StartBrowserBackend();
}

void StopBrowserOverlayThread() {
    platform::StopBrowserBackend();
    if (!std::exchange(g_browserBackendStarted, false) || g_browserBackendFailure.load(std::memory_order_relaxed) != 0) { return; }

    std::map<std::string, std::shared_ptr<BrowserOverlayCacheEntry>> removedEntries;
    {
        std::lock_guard<std::mutex> lock(g_browserOverlayCacheMutex);
        removedEntries.swap(g_browserOverlayCache);
    }
    for (auto& [_, entry] : removedEntries) {
        if (entry) { QueueBrowserOverlayGlCleanup(*entry); }
    }
}

bool PrepareBrowserOverlayTexture(const BrowserOverlayConfig& config, BrowserOverlayTextureFrame& outFrame) {
    outFrame = {};

    FlushBrowserOverlayGlCleanup();

    std::shared_ptr<BrowserOverlayCacheEntry> entry;
    {
        std::lock_guard<std::mutex> cacheLock(g_browserOverlayCacheMutex);
        auto it = g_browserOverlayCache.find(config.name);
        if (it == g_browserOverlayCache.end() || !it->second) {
            return false;
        }
        entry = it->second;
    }

    if (!entry) {
        return false;
    }

    if (entry->hasNewFrame.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> swapLock(entry->swapMutex);
        if (entry->hasNewFrame.load(std::memory_order_relaxed)) {
            entry->readyBuffer.swap(entry->backBuffer);
            entry->hasNewFrame.store(false, std::memory_order_release);
        }
    }

    BrowserOverlayRenderData* renderData = entry->backBuffer.get();
    std::lock_guard<std::mutex> renderLock(entry->renderStateMutex);
    if (renderData && renderData->pixelData && renderData->width > 0 && renderData->height > 0) {
        if (renderData != entry->lastUploadedRenderData) {
            UploadBrowserOverlayTexture(*entry, *renderData);
        }
    }

    if (entry->glTextureId == 0) {
        return false;
    }

    BindTextureDirect(GL_TEXTURE_2D, entry->glTextureId);
    if (!entry->filterInitialized || entry->lastPixelatedScaling != config.pixelatedScaling) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, config.pixelatedScaling ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, config.pixelatedScaling ? GL_NEAREST : GL_LINEAR);
        entry->lastPixelatedScaling = config.pixelatedScaling;
        entry->filterInitialized = true;
    }

    outFrame.textureId = entry->glTextureId;
    outFrame.textureWidth = entry->glTextureWidth;
    outFrame.textureHeight = entry->glTextureHeight;
    return outFrame.textureId != 0 && outFrame.textureWidth > 0 && outFrame.textureHeight > 0;
}

bool AcquireBrowserOverlayPixelFrame(
    const BrowserOverlayConfig& config, BrowserOverlayPixelFrame& outFrame) {
    outFrame = {};
    std::shared_ptr<BrowserOverlayCacheEntry> entry;
    {
        std::lock_guard<std::mutex> cacheLock(g_browserOverlayCacheMutex);
        auto it = g_browserOverlayCache.find(config.name);
        if (it == g_browserOverlayCache.end() || !it->second) return false;
        entry = it->second;
    }

    if (entry->hasNewFrame.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> swapLock(entry->swapMutex);
        if (entry->hasNewFrame.load(std::memory_order_relaxed)) {
            entry->readyBuffer.swap(entry->backBuffer);
            entry->hasNewFrame.store(false, std::memory_order_release);
        }
    }

    std::lock_guard<std::mutex> renderLock(entry->renderStateMutex);
    BrowserOverlayRenderData* renderData = entry->backBuffer.get();
    if (!renderData || !renderData->pixelData || renderData->width <= 0 ||
        renderData->height <= 0) {
        return false;
    }
    if (renderData != entry->lastPublishedRenderData || !entry->publishedPixels) {
        const size_t byteCount =
            static_cast<size_t>(renderData->width) *
            static_cast<size_t>(renderData->height) * 4;
        auto pixels = std::make_shared<std::vector<unsigned char>>(
            renderData->pixelData, renderData->pixelData + byteCount);
        entry->publishedPixels = std::move(pixels);
        entry->lastPublishedRenderData = renderData;
        ++entry->publishedGeneration;
    }
    outFrame.pixels = entry->publishedPixels;
    outFrame.width = renderData->width;
    outFrame.height = renderData->height;
    entry->glTextureWidth = renderData->width;
    entry->glTextureHeight = renderData->height;
    outFrame.generation = entry->publishedGeneration;
    return static_cast<bool>(outFrame.pixels);
}
