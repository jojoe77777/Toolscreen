#include "fake_cursor.h"
#include "gui/gui.h"
#include "common/utils.h"
#include "common/gl_overlay.h"
#include "platform/cursor.h"
#include "platform/cursor_images.h"
#include "platform/file_system.h"
#include "platform/game_window.h"
#include "platform/gl_platform.h"
#include "render/render_backend.h"
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <optional>
#include <set>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>

void Log(const std::string& msg);

static std::wstring ResolveCwdPath(const std::wstring& relPath) {
    std::filesystem::path cwdPath = std::filesystem::current_path();
    std::filesystem::path fullPath = cwdPath / relPath;
    return fullPath.wstring();
}

namespace CursorTextures {

namespace {
// Saves and restores the pixel-store state we override on the game's GL context.
struct CursorPixelStoreStateGuard {
    GLint unpackAlignment = 4;
    GLint unpackRowLength = 0;
    GLint unpackSkipRows = 0;
    GLint unpackSkipPixels = 0;
    GLint packAlignment = 4;

    CursorPixelStoreStateGuard() {
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPixels);
        glGetIntegerv(GL_PACK_ALIGNMENT, &packAlignment);
    }

    ~CursorPixelStoreStateGuard() {
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPixels);
        glPixelStorei(GL_PACK_ALIGNMENT, packAlignment);
    }

    CursorPixelStoreStateGuard(const CursorPixelStoreStateGuard&) = delete;
    CursorPixelStoreStateGuard& operator=(const CursorPixelStoreStateGuard&) = delete;
};

// Cursors also load between frames, when the game expects its own texture to stay bound.
struct CursorTextureBindingGuard {
    GLint boundTexture = 0;

    CursorTextureBindingGuard() { glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture); }
    ~CursorTextureBindingGuard() { BindTextureDirect(GL_TEXTURE_2D, static_cast<GLuint>(boundTexture)); }

    CursorTextureBindingGuard(const CursorTextureBindingGuard&) = delete;
    CursorTextureBindingGuard& operator=(const CursorTextureBindingGuard&) = delete;
};
} // namespace

using CursorDef = platform::BuiltInCursor;

static std::vector<CursorDef> AVAILABLE_CURSORS;
static bool g_cursorDefsInitialized = false;
static std::mutex g_cursorDefsMutex;

static void ScanCursorDefinitionsLocked() {
    LogCategory("cursor_textures", "[CursorTextures] ScanCursorDefinitionsLocked starting...");

    const std::vector<CursorDef>& systemCursors = platform::GetBuiltInCursors();
    AVAILABLE_CURSORS = systemCursors;
    LogCategory("cursor_textures", "[CursorTextures] Loaded " + std::to_string(systemCursors.size()) + " system cursor definitions");

    int validSystemCursors = 0;
    for (const auto& cursor : systemCursors) {
        if (platform::CursorSourceExists(cursor.source)) {
            validSystemCursors++;
        } else {
            LogCategory("cursor_textures", "[CursorTextures] WARNING: System cursor not found: " + WideToUtf8(cursor.source));
        }
    }
    LogCategory("cursor_textures", "[CursorTextures] Verified " + std::to_string(validSystemCursors) + "/" +
                                       std::to_string(systemCursors.size()) + " system cursors exist on disk");

    try {
        std::wstring toolscreenPath = GetToolscreenPath();
        if (toolscreenPath.empty()) {
            LogCategory("cursor_textures", "[CursorTextures] ERROR: Failed to get toolscreen path - custom cursors will not be available");
            return;
        }

        std::filesystem::path cursorsPath = std::filesystem::path(toolscreenPath) / "cursors";
        const std::string cursorsPathUtf8 = WideToUtf8(cursorsPath.wstring());
        LogCategory("cursor_textures", "[CursorTextures] Scanning for custom cursors at: " + cursorsPathUtf8);

        if (!std::filesystem::exists(cursorsPath)) {
            LogCategory("cursor_textures", "[CursorTextures] Custom cursors folder does not exist: " + cursorsPathUtf8);
            LogCategory("cursor_textures", "[CursorTextures] To add custom cursors, create this folder and add .cur or .ico files");
        } else if (!std::filesystem::is_directory(cursorsPath)) {
            LogCategory("cursor_textures", "[CursorTextures] ERROR: Cursors path exists but is not a directory: " + cursorsPathUtf8);
        } else {
            int customCursorsFound = 0;
            int filesSkipped = 0;
            for (const auto& entry : std::filesystem::directory_iterator(cursorsPath)) {
                std::error_code fileError; // One unreadable file must not hide the others
                if (entry.is_regular_file(fileError)) {
                    std::wstring ext = entry.path().extension().wstring();
                    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);

                    if (ext == L".cur" || ext == L".ico") {
                        std::string filename = WideToUtf8(entry.path().stem().wstring());
                        std::wstring filepath = entry.path().wstring();

                        bool isIcon = ext == L".ico";

                        AVAILABLE_CURSORS.push_back({ filename, filepath, isIcon });
                        LogCategory("cursor_textures",
                                    "[CursorTextures] Found custom cursor: " + filename + " (" + WideToUtf8(ext) + ")");
                        customCursorsFound++;
                    } else {
                        filesSkipped++;
                    }
                }
            }
            LogCategory("cursor_textures", "[CursorTextures] Found " + std::to_string(customCursorsFound) + " custom cursor(s), skipped " +
                                               std::to_string(filesSkipped) + " non-cursor file(s)");
        }
    } catch (const std::filesystem::filesystem_error& e) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: Filesystem error scanning cursors folder: " +
                                           std::to_string(e.code().value()) + " - " + platform::GetSystemErrorText(e.code().value()));
    } catch (const std::exception& e) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: Exception scanning cursors folder: " + std::string(e.what()));
    } catch (...) { LogCategory("cursor_textures", "[CursorTextures] ERROR: Unknown exception scanning cursors folder"); }

    LogCategory("cursor_textures", "[CursorTextures] ScanCursorDefinitionsLocked complete. Total cursors available: " +
                                       std::to_string(AVAILABLE_CURSORS.size()));
}

void InitializeCursorDefinitions() {
    std::lock_guard<std::mutex> lock(g_cursorDefsMutex);
    if (g_cursorDefsInitialized) return;

    LogCategory("cursor_textures", "[CursorTextures] InitializeCursorDefinitions starting...");
    ScanCursorDefinitionsLocked();
    g_cursorDefsInitialized = true;
}

static void ClearFailedCursorLoads();

void RefreshCursorDefinitions() {
    {
        std::lock_guard<std::mutex> lock(g_cursorDefsMutex);
        LogCategory("cursor_textures", "[CursorTextures] RefreshCursorDefinitions starting...");
        ScanCursorDefinitionsLocked();
        g_cursorDefsInitialized = true;
    }
    // Let files the user replaced or fixed get another load attempt.
    ClearFailedCursorLoads();
}

// Global cursor list and mutex
std::deque<CursorData> g_cursorList;
std::mutex g_cursorListMutex;

// (path, size) pairs whose load failed. GetSelectedCursor runs on every cursor update,
// so without this a broken cursor file is re-read from disk on every mouse move.
// Guarded by g_cursorListMutex and cleared by RefreshCursorDefinitions.
static std::set<std::pair<std::wstring, int>> s_failedCursorLoads;
static std::string s_lastFallbackLogKey;

static void ClearFailedCursorLoads() {
    std::lock_guard<std::mutex> lock(g_cursorListMutex);
    s_failedCursorLoads.clear();
    s_lastFallbackLogKey.clear();
}

// A load attempted before the OpenGL context is current fails only because glGenTextures
// returns 0; remembering that failure would disable the cursor for the whole session.
static bool CanLoadCursorTextures() {
    return GetRenderBackend() == RenderBackend::Vulkan || platform::gl::HasCurrentContext();
}

static void ComputeCursorContentBounds(CursorData& outData, const std::vector<unsigned char>& pixels,
                                       const std::vector<unsigned char>* invertPixels, int width, int height) {
    int minX = width;
    int minY = height;
    int maxX = -1;
    int maxY = -1;

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int idx = (y * width + x) * 4;
            const unsigned char alpha = pixels[idx + 3];
            const unsigned char invertAlpha = invertPixels ? (*invertPixels)[idx + 3] : 0;
            if (alpha == 0 && invertAlpha == 0) {
                continue;
            }

            minX = (std::min)(minX, x);
            minY = (std::min)(minY, y);
            maxX = (std::max)(maxX, x);
            maxY = (std::max)(maxY, y);
        }
    }

    if (maxX < minX || maxY < minY) {
        outData.contentLeft = 0;
        outData.contentTop = 0;
        outData.contentRight = width;
        outData.contentBottom = height;
        return;
    }

    outData.contentLeft = minX;
    outData.contentTop = minY;
    outData.contentRight = maxX + 1;
    outData.contentBottom = maxY + 1;
}

static std::vector<unsigned char> ConvertBgraToRgba(
    const std::vector<unsigned char>& bgra) {
    std::vector<unsigned char> rgba = bgra;
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        std::swap(rgba[i], rgba[i + 2]);
    }
    return rgba;
}

static void TakeDecodedCursor(const platform::DecodedCursor& decoded, CursorData& outData) {
    outData.bitmapWidth = decoded.width;
    outData.bitmapHeight = decoded.height;
    outData.hotspotX = decoded.hotspotX;
    outData.hotspotY = decoded.hotspotY;
    outData.drawScale = decoded.drawScale;
    outData.hasInvertedPixels = !decoded.invertBgra.empty();
}

static const std::vector<int> STANDARD_SIZES = {
    16, 20, 24, 28, 32, 40, 48, 56, 64, 72, 80, 96, 112, 128, 144, 160, 192, 224, 256, 288, 320
};

static bool LoadSingleCursor(const std::wstring& path, bool isIcon, int size, CursorData& outData) {
    if (path.empty()) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: LoadSingleCursor called with empty path");
        return false;
    }
    if (size <= 0 || size > 512) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: LoadSingleCursor called with invalid size: " + std::to_string(size));
        return false;
    }

    std::wstring resolvedPath = path;
    try {
        if (!std::filesystem::path(path).is_absolute()) { resolvedPath = ResolveCwdPath(path); }
    } catch (const std::exception& e) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: Failed to resolve path: " + std::string(e.what()));
        return false;
    }

    std::string pathStr = WideToUtf8(resolvedPath);
    LogCategory("cursor_textures", "[CursorTextures] Loading cursor: " + pathStr + " at size " + std::to_string(size) +
                                       " (type: " + (isIcon ? "ICON" : "CURSOR") + ")");

    if (!platform::CursorSourceExists(resolvedPath)) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: Cursor file does not exist: " + pathStr);
        return false;
    }

    outData.filePath = path;
    outData.size = size;
    outData.isIcon = isIcon;
    outData.ownsHandle = true;

    platform::DecodedCursor decoded;
    std::string error;
    if (!platform::LoadCursorImage(resolvedPath, isIcon, size, decoded, error)) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: " + error);
        return false;
    }

    const std::vector<unsigned char>& pixels = decoded.bgra;
    const std::vector<unsigned char>& invertPixels = decoded.invertBgra;
    const int width = decoded.width;
    const int height = decoded.height;
    TakeDecodedCursor(decoded, outData);
    outData.hCursor = decoded.handle;

    const bool createOpenGLTexture =
        GetRenderBackend() != RenderBackend::Vulkan;
    std::optional<CursorPixelStoreStateGuard> pixelStoreGuard;
    std::optional<CursorTextureBindingGuard> textureBindingGuard;
    if (createOpenGLTexture) {
        pixelStoreGuard.emplace();
        textureBindingGuard.emplace();
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
    }

    if (outData.hasInvertedPixels && createOpenGLTexture) {
        while (glGetError() != GL_NO_ERROR) {}

        glGenTextures(1, &outData.invertMaskTexture);
        if (outData.invertMaskTexture == 0) {
            LogCategory("cursor_textures", "[CursorTextures] WARNING: Failed to create invert mask texture - glGenTextures returned 0");
            outData.hasInvertedPixels = false;
        } else {
            BindTextureDirect(GL_TEXTURE_2D, outData.invertMaskTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, width, height, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, invertPixels.data());

            GLenum glErr = glGetError();
            if (glErr != GL_NO_ERROR) {
                LogCategory("cursor_textures",
                            "[CursorTextures] WARNING: OpenGL error creating invert mask texture: " + std::to_string(glErr));
                glDeleteTextures(1, &outData.invertMaskTexture);
                outData.invertMaskTexture = 0;
                outData.hasInvertedPixels = false;
            } else {
                LogCategory("cursor_textures",
                            "[CursorTextures] Created invert mask texture ID " + std::to_string(outData.invertMaskTexture));
            }
            BindTextureDirect(GL_TEXTURE_2D, 0);
        }
    }

    ComputeCursorContentBounds(
        outData, pixels,
        outData.hasInvertedPixels ? &invertPixels : nullptr, width, height);
    outData.rgbaPixels = ConvertBgraToRgba(pixels);
    if (outData.hasInvertedPixels) {
        outData.invertRgbaPixels = ConvertBgraToRgba(invertPixels);
    }
    if (!createOpenGLTexture) {
        LogCategory(
            "cursor_textures",
            "[CursorTextures] Decoded backend-neutral cursor pixels without OpenGL for Vulkan.");
        return true;
    }

    while (glGetError() != GL_NO_ERROR) {}

    glGenTextures(1, &outData.texture);
    if (outData.texture == 0) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: glGenTextures returned 0 - OpenGL context may not be valid");
        if (outData.invertMaskTexture) {
            glDeleteTextures(1, &outData.invertMaskTexture);
            outData.invertMaskTexture = 0;
        }
        platform::DestroyCursorHandle(outData.hCursor, outData.isIcon);
        outData.hCursor = nullptr;
        return false;
    }

    BindTextureDirect(GL_TEXTURE_2D, outData.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, pixels.data());

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        std::string errStr;
        switch (err) {
        case GL_INVALID_ENUM:
            errStr = "GL_INVALID_ENUM";
            break;
        case GL_INVALID_VALUE:
            errStr = "GL_INVALID_VALUE";
            break;
        case GL_INVALID_OPERATION:
            errStr = "GL_INVALID_OPERATION";
            break;
        case GL_OUT_OF_MEMORY:
            errStr = "GL_OUT_OF_MEMORY";
            break;
        default:
            errStr = "Unknown (" + std::to_string(err) + ")";
            break;
        }
        LogCategory("cursor_textures", "[CursorTextures] ERROR: OpenGL error during texture creation: " + errStr);
        glDeleteTextures(1, &outData.texture);
        outData.texture = 0;
        if (outData.invertMaskTexture) {
            glDeleteTextures(1, &outData.invertMaskTexture);
            outData.invertMaskTexture = 0;
        }
        platform::DestroyCursorHandle(outData.hCursor, outData.isIcon);
        outData.hCursor = nullptr;
        return false;
    }

    BindTextureDirect(GL_TEXTURE_2D, 0);

    LogCategory("cursor_textures", "[CursorTextures] Successfully created texture ID " + std::to_string(outData.texture) + " (" +
                                       std::to_string(width) + "x" + std::to_string(height) + ") for " + WideToUtf8(path));
    return true;
}

void LoadCursorTextures() {
    std::lock_guard<std::mutex> lock(g_cursorListMutex);

    InitializeCursorDefinitions();

    std::vector<CursorDef> cursorDefs;
    {
        std::lock_guard<std::mutex> defsLock(g_cursorDefsMutex);
        cursorDefs = AVAILABLE_CURSORS;
    }

    LogCategory("cursor_textures", "[CursorTextures] LoadCursorTextures called - loading initial cursors at default size (64px)");

    int totalLoaded = 0;
    const int defaultSize = 64;

    for (const auto& cursorDef : cursorDefs) {
        CursorData cursorData;
        if (LoadSingleCursor(cursorDef.source, cursorDef.isIcon, defaultSize, cursorData)) {
            g_cursorList.push_back(cursorData);
            LogCategory("cursor_textures",
                        "[CursorTextures] Loaded " + WideToUtf8(cursorDef.source) + " at size " + std::to_string(defaultSize));
            totalLoaded++;
        } else {
            LogCategory("cursor_textures",
                        "[CursorTextures] Failed to load " + WideToUtf8(cursorDef.source) + " at size " + std::to_string(defaultSize));
        }
    }

    LogCategory("cursor_textures", "[CursorTextures] Finished loading " + std::to_string(totalLoaded) + " default cursor variants");
}

// NOTE: Caller must NOT hold g_cursorListMutex when calling this function
const CursorData* LoadOrFindCursor(const std::wstring& path, bool isIcon, int size) {
    std::string pathStr = WideToUtf8(path);

    if (path.empty()) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: LoadOrFindCursor called with empty path");
        return nullptr;
    }

    {
        std::lock_guard<std::mutex> lock(g_cursorListMutex);
        for (const auto& cursor : g_cursorList) {
            if (cursor.filePath == path && cursor.size == size) {
                return &cursor;
            }
        }
        if (s_failedCursorLoads.count({ path, size }) != 0) { return nullptr; }
    }

    if (!CanLoadCursorTextures()) { return nullptr; }

    LogCategory("cursor_textures", "[CursorTextures] Loading cursor on-demand: " + pathStr + " at size " + std::to_string(size));
    CursorData newCursorData;
    if (LoadSingleCursor(path, isIcon, size, newCursorData)) {
        std::lock_guard<std::mutex> lock(g_cursorListMutex);
        g_cursorList.push_back(newCursorData);
        LogCategory("cursor_textures",
                    "[CursorTextures] Successfully loaded on-demand cursor. Total loaded: " + std::to_string(g_cursorList.size()));
        return &g_cursorList.back();
    } else {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: Failed to load cursor on-demand: " + pathStr);
        if (CanLoadCursorTextures()) {
            std::lock_guard<std::mutex> lock(g_cursorListMutex);
            s_failedCursorLoads.insert({ path, size });
        }
        return nullptr;
    }
}

const CursorData* FindCursor(const std::wstring& path, int size) {
    if (path.empty()) {
        LogCategory("cursor_textures", "[CursorTextures] ERROR: FindCursor called with empty path");
        return nullptr;
    }

    {
        std::lock_guard<std::mutex> lock(g_cursorListMutex);
        for (const auto& cursor : g_cursorList) {
            if (cursor.filePath == path && cursor.size == size) { return &cursor; }
        }
    }

    bool isIcon = false;
    try {
        std::filesystem::path fsPath(path);
        std::string ext = fsPath.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext == ".ico") {
            isIcon = true;
        } else if (ext != ".cur" && ext != ".ani") {
            LogCategory("cursor_textures", "[CursorTextures] WARNING: Unexpected cursor file extension: " + ext + ", treating as cursor");
        }
    } catch (const std::exception& e) {
        LogCategory("cursor_textures",
                    "[CursorTextures] WARNING: Failed to parse path extension: " + std::string(e.what()) + ", defaulting to IMAGE_CURSOR");
    }

    return LoadOrFindCursor(path, isIcon, size);
}

const CursorData* FindCursorByHandle(platform::CursorHandle hCursor) {
    std::lock_guard<std::mutex> lock(g_cursorListMutex);

    for (const auto& cursor : g_cursorList) {
        if (cursor.hCursor == hCursor) { return &cursor; }
    }
    return nullptr;
}

static bool CreateTextureFromDecodedCursor(const platform::DecodedCursor& decoded, CursorData& outData) {
    const std::vector<unsigned char>& pixels = decoded.bgra;
    const std::vector<unsigned char>& invertPixels = decoded.invertBgra;
    const int width = decoded.width;
    const int height = decoded.height;
    TakeDecodedCursor(decoded, outData);

    const bool createOpenGLTexture =
        GetRenderBackend() != RenderBackend::Vulkan;
    std::optional<CursorPixelStoreStateGuard> pixelStoreGuard;
    if (createOpenGLTexture) {
        pixelStoreGuard.emplace();
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
    }

    if (outData.hasInvertedPixels && createOpenGLTexture) {
        while (glGetError() != GL_NO_ERROR) {}
        glGenTextures(1, &outData.invertMaskTexture);
        if (outData.invertMaskTexture != 0) {
            BindTextureDirect(GL_TEXTURE_2D, outData.invertMaskTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, width, height, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, invertPixels.data());
            BindTextureDirect(GL_TEXTURE_2D, 0);
        }
    }

    ComputeCursorContentBounds(outData, pixels, outData.hasInvertedPixels ? &invertPixels : nullptr, width, height);
    outData.rgbaPixels = ConvertBgraToRgba(pixels);
    if (outData.hasInvertedPixels) {
        outData.invertRgbaPixels = ConvertBgraToRgba(invertPixels);
    }
    if (!createOpenGLTexture) {
        return true;
    }

    while (glGetError() != GL_NO_ERROR) {}
    glGenTextures(1, &outData.texture);
    if (outData.texture == 0) {
        if (outData.invertMaskTexture) {
            glDeleteTextures(1, &outData.invertMaskTexture);
            outData.invertMaskTexture = 0;
        }
        return false;
    }

    BindTextureDirect(GL_TEXTURE_2D, outData.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, pixels.data());

    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &outData.texture);
        outData.texture = 0;
        if (outData.invertMaskTexture) {
            glDeleteTextures(1, &outData.invertMaskTexture);
            outData.invertMaskTexture = 0;
        }
        return false;
    }

    BindTextureDirect(GL_TEXTURE_2D, 0);
    return true;
}

// Does NOT take ownership of hCursor - caller keeps it
static bool CreateTextureFromHandle(platform::CursorHandle hCursor, CursorData& outData) {
    platform::DecodedCursor decoded;
    if (!platform::DecodeCursorHandle(hCursor, decoded)) { return false; }

    outData.hCursor = hCursor;
    outData.filePath = L"<system>";
    outData.size = 0;
    outData.isIcon = false;
    outData.ownsHandle = false;
    return CreateTextureFromDecodedCursor(decoded, outData);
}

const CursorData* LoadOrFindCursorFromHandle(platform::CursorHandle hCursor) {
    if (!hCursor) { return nullptr; }

    {
        std::lock_guard<std::mutex> lock(g_cursorListMutex);
        for (const auto& cursor : g_cursorList) {
            if (cursor.hCursor == hCursor) { return &cursor; }
        }
    }

    CursorData newData;
    if (!CreateTextureFromHandle(hCursor, newData)) { return nullptr; }

    std::lock_guard<std::mutex> lock(g_cursorListMutex);
    g_cursorList.push_back(newData);
    return &g_cursorList.back();
}

bool CopyCursorDataFromHandle(platform::CursorHandle hCursor, CursorData& outData) {
    if (!LoadOrFindCursorFromHandle(hCursor)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_cursorListMutex);
    for (const auto& cursor : g_cursorList) {
        if (cursor.hCursor == hCursor) {
            outData = cursor;
            return true;
        }
    }
    return false;
}

const CursorData* LoadOrFindArrowCursor() {
    if (!CanLoadCursorTextures()) {
        return nullptr;
    }

    const std::wstring cacheKey = L"<system:idc_arrow>";
    {
        std::lock_guard<std::mutex> lock(g_cursorListMutex);
        for (const auto& cursor : g_cursorList) {
            if (cursor.filePath == cacheKey) {
                return &cursor;
            }
        }
    }

    platform::DecodedCursor decoded;
    if (!platform::LoadArrowCursorImage(decoded)) {
        return nullptr;
    }

    CursorData newData;
    if (!CreateTextureFromDecodedCursor(decoded, newData)) {
        platform::DestroyCursorHandle(decoded.handle, false);
        return nullptr;
    }

    newData.hCursor = decoded.handle;
    newData.filePath = cacheKey;
    newData.size = 0;
    newData.isIcon = false;
    newData.ownsHandle = true;

    std::lock_guard<std::mutex> lock(g_cursorListMutex);
    g_cursorList.push_back(newData);
    return &g_cursorList.back();
}

const CursorData* GetSelectedCursor(const std::string& gameState, int size) {
    // Get cursor name and size for the current game state from config snapshot (thread-safe)
    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap) return nullptr;

    std::string selectedCursorName = "";
    int selectedSize = size;

    if (!cfgSnap->cursors.enabled) {
        return nullptr;
    }

    if (gameState == "title") {
        selectedCursorName = cfgSnap->cursors.title.cursorName;
        selectedSize = cfgSnap->cursors.title.cursorSize;
    } else if (gameState == "wall") {
        selectedCursorName = cfgSnap->cursors.wall.cursorName;
        selectedSize = cfgSnap->cursors.wall.cursorSize;
    } else {
        selectedCursorName = cfgSnap->cursors.ingame.cursorName;
        selectedSize = cfgSnap->cursors.ingame.cursorSize;
    }

    std::wstring cursorPath;
    bool isIcon = false;
    GetCursorPathByName(selectedCursorName, cursorPath, isIcon);

    // LoadOrFindCursor checks the cache first and loads with the definition's own
    // load type, so a separate FindCursor pass would only repeat a failed load.
    const CursorData* cursorData = cursorPath.empty() ? nullptr : LoadOrFindCursor(cursorPath, isIcon, selectedSize);
    if (cursorData) { return cursorData; }

    {
        std::lock_guard<std::mutex> lock(g_cursorListMutex);
        // This runs on every cursor update, so log the fallback once per missing cursor.
        const std::string fallbackLogKey = selectedCursorName + "@" + std::to_string(selectedSize);
        const bool shouldLog = fallbackLogKey != s_lastFallbackLogKey;
        s_lastFallbackLogKey = fallbackLogKey;
        if (shouldLog) {
            Log("[GetSelectedCursor] Cursor '" + selectedCursorName + "' not found at size " + std::to_string(selectedSize) +
                ", trying fallback");
        }

        for (const auto& cursor : g_cursorList) {
            if (cursor.size == selectedSize &&
                (cursor.texture != 0 || !cursor.rgbaPixels.empty())) {
                if (shouldLog) { Log("[GetSelectedCursor] Fallback: using cursor from " + WideToUtf8(cursor.filePath)); }
                return &cursor;
            }
        }
        for (const auto& cursor : g_cursorList) {
            if (cursor.texture != 0 || !cursor.rgbaPixels.empty()) {
                if (shouldLog) {
                    Log("[GetSelectedCursor] Fallback: using cursor from " + WideToUtf8(cursor.filePath) + " at size " +
                        std::to_string(cursor.size));
                }
                return &cursor;
            }
        }

        if (shouldLog) { Log("[GetSelectedCursor] No fallback cursor available, rendering nothing"); }
    }
    return nullptr;
}

bool GetCursorPathByName(const std::string& cursorName, std::wstring& outPath, bool& outIsIcon) {
    if (!g_cursorDefsInitialized) { InitializeCursorDefinitions(); }

    std::lock_guard<std::mutex> lock(g_cursorDefsMutex);
    const CursorDef* selectedDef = nullptr;
    for (const auto& def : AVAILABLE_CURSORS) {
        if (def.name == cursorName) {
            selectedDef = &def;
            break;
        }
    }

    if (selectedDef) {
        outPath = selectedDef->source;
        outIsIcon = selectedDef->isIcon;
        return true;
    } else {
        LogCategory("cursor_textures", "[CursorTextures] WARNING: Unknown cursor name '" + cursorName + "'");
        LogCategory("cursor_textures", "[CursorTextures] Available cursors: " + std::to_string(AVAILABLE_CURSORS.size()));
        for (const auto& def : AVAILABLE_CURSORS) { LogCategory("cursor_textures", "[CursorTextures]   - " + def.name); }

        if (!AVAILABLE_CURSORS.empty()) {
            outPath = AVAILABLE_CURSORS[0].source;
            outIsIcon = AVAILABLE_CURSORS[0].isIcon;
            LogCategory("cursor_textures", "[CursorTextures] Using first available cursor as fallback: " + AVAILABLE_CURSORS[0].name);
            return false;
        }

        outPath = L"";
        outIsIcon = false;
        LogCategory("cursor_textures", "[CursorTextures] ERROR: No cursors available for fallback");
        return false;
    }
}

void PreviewCursor(const std::string& cursorName, int size) {
    std::wstring cursorPath;
    bool isIcon = false;
    GetCursorPathByName(cursorName, cursorPath, isIcon);

    const CursorData* cursorData = LoadOrFindCursor(cursorPath, isIcon, size);
    if (cursorData && cursorData->hCursor) { platform::ShowCursorHandle(cursorData->hCursor); }
}

bool IsCursorFileValid(const std::string& cursorName) {
    if (!g_cursorDefsInitialized) { InitializeCursorDefinitions(); }

    std::lock_guard<std::mutex> lock(g_cursorDefsMutex);

    if (cursorName.empty()) {
        LogCategory("cursor_textures", "[CursorTextures] IsCursorFileValid: Empty cursor name provided");
        return false;
    }

    const CursorDef* selectedDef = nullptr;
    for (const auto& def : AVAILABLE_CURSORS) {
        if (def.name == cursorName) {
            selectedDef = &def;
            break;
        }
    }

    if (!selectedDef) {
        LogCategory("cursor_textures", "[CursorTextures] IsCursorFileValid: Cursor '" + cursorName + "' not found in definitions");
        return false;
    }

    std::wstring resolvedPath = selectedDef->source;
    try {
        if (!std::filesystem::path(selectedDef->source).is_absolute()) { resolvedPath = ResolveCwdPath(selectedDef->source); }
    } catch (const std::exception& e) {
        LogCategory("cursor_textures",
                    "[CursorTextures] IsCursorFileValid: Failed to resolve path for '" + cursorName + "': " + std::string(e.what()));
        return false;
    }

    bool exists = platform::CursorSourceExists(resolvedPath);
    if (!exists) {
        LogCategory("cursor_textures", "[CursorTextures] IsCursorFileValid: Cursor file does not exist: " + WideToUtf8(resolvedPath));
    }
    return exists;
}

void Cleanup() {
    std::lock_guard<std::mutex> lock(g_cursorListMutex);

    LogCategory("cursor_textures",
                "[CursorTextures] Cleanup: Starting cleanup of " + std::to_string(g_cursorList.size()) + " cursor entries");

    int texturesDeleted = 0;
    int invertMasksDeleted = 0;
    int cursorsDestroyed = 0;

    for (auto& cursor : g_cursorList) {
        if (cursor.texture) {
            glDeleteTextures(1, &cursor.texture);
            cursor.texture = 0;
            texturesDeleted++;
        }
        if (cursor.invertMaskTexture) {
            glDeleteTextures(1, &cursor.invertMaskTexture);
            cursor.invertMaskTexture = 0;
            invertMasksDeleted++;
        }
        if (cursor.hCursor && cursor.ownsHandle) {
            platform::DestroyCursorHandle(cursor.hCursor, cursor.isIcon);
            cursor.hCursor = nullptr;
            cursorsDestroyed++;
        } else if (cursor.hCursor) {
            cursor.hCursor = nullptr;
        }
    }

    g_cursorList.clear();
    LogCategory("cursor_textures", "[CursorTextures] Cleanup complete: " + std::to_string(texturesDeleted) + " textures, " +
                                       std::to_string(invertMasksDeleted) + " invert masks, " + std::to_string(cursorsDestroyed) +
                                       " cursor handles");
}

std::vector<std::string> GetAvailableCursorNames() {
    if (!g_cursorDefsInitialized) { InitializeCursorDefinitions(); }

    std::lock_guard<std::mutex> lock(g_cursorDefsMutex);
    std::vector<std::string> names;
    names.reserve(AVAILABLE_CURSORS.size());
    for (const auto& cursor : AVAILABLE_CURSORS) { names.push_back(cursor.name); }
    return names;
}

}

static int s_fakeCursorLogCounter = 0;
static const int FAKE_CURSOR_LOG_INTERVAL = 300;

static gloverlay::QuadBatch s_fcBatch;

static void RenderFakeCursorInternal(platform::WindowHandle window,
                                     int fullWidth,
                                     int fullHeight,
                                     int targetX,
                                     int targetY,
                                     int targetWidth,
                                     int targetHeight,
                                     int sourceWidth,
                                     int sourceHeight,
                                     bool bindDefaultFramebuffer) {
    if (!window || fullWidth <= 0 || fullHeight <= 0 || targetWidth <= 0 || targetHeight <= 0) { return; }

    s_fakeCursorLogCounter++;
    bool shouldLog = (s_fakeCursorLogCounter % FAKE_CURSOR_LOG_INTERVAL == 0);

    platform::CursorHandle shownCursor = nullptr;
    if (!platform::GetShownCursor(shownCursor)) { return; }

    const CursorTextures::CursorData* cursorData = CursorTextures::LoadOrFindCursorFromHandle(shownCursor);

    if (!cursorData) {
        if (shouldLog) {
            Log("[FakeCursor] Cursor handle 0x" + std::to_string(reinterpret_cast<uintptr_t>(shownCursor)) +
                " could not be resolved to a texture");
        }
        return;
    }

    ScreenRect gameClientRectInScreen;
    if (!platform::GetClientRectOnScreen(window, gameClientRectInScreen)) {
        if (shouldLog) {
            const int err = platform::GetLastFileError();
            Log("[FakeCursor] GetWindowClientRectInScreen failed with error " + std::to_string(err));
        }
        return;
    }

    const int actualGameWindowWidth = gameClientRectInScreen.right - gameClientRectInScreen.left;
    const int actualGameWindowHeight = gameClientRectInScreen.bottom - gameClientRectInScreen.top;
    if (actualGameWindowWidth <= 0 || actualGameWindowHeight <= 0) { return; }

    ScreenPoint cursorPos;
    if (!platform::GetCursorInWindow(window, cursorPos) ||
        !IsInside(cursorPos, { 0, 0, actualGameWindowWidth, actualGameWindowHeight })) {
        return;
    }

    const bool projectAcrossWholeWindow = sourceWidth > 0 && sourceHeight > 0;
    const int projectionX = projectAcrossWholeWindow ? 0 : targetX;
    const int projectionY = projectAcrossWholeWindow ? 0 : targetY;
    const int projectionWidth = projectAcrossWholeWindow ? fullWidth : targetWidth;
    const int projectionHeight = projectAcrossWholeWindow ? fullHeight : targetHeight;

    if (projectionWidth <= 0 || projectionHeight <= 0) { return; }

    // The bitmap is already at the user's desired cursor size (includes Windows cursor scaling)

    float offset = cursorData->drawScale;

    int systemCursorWidth = cursorData->bitmapWidth;
    int systemCursorHeight = cursorData->bitmapHeight;
    if (systemCursorWidth <= 0 || systemCursorHeight <= 0) { return; }

    int scaledCursorWidth = (systemCursorWidth * projectionWidth) / actualGameWindowWidth;
    int scaledCursorHeight = (systemCursorHeight * projectionHeight) / actualGameWindowHeight;

    int scaledHotspotX = static_cast<int>((cursorData->hotspotX * scaledCursorWidth * offset) / systemCursorWidth);
    int scaledHotspotY = static_cast<int>((cursorData->hotspotY * scaledCursorHeight * offset) / systemCursorHeight);

    int renderWidth = static_cast<int>(scaledCursorWidth * offset);
    int renderHeight = static_cast<int>(scaledCursorHeight * offset);

    const double projectedCursorX = (static_cast<double>(cursorPos.x) * projectionWidth) /
                                    static_cast<double>(actualGameWindowWidth);
    const double projectedCursorY = (static_cast<double>(cursorPos.y) * projectionHeight) /
                                    static_cast<double>(actualGameWindowHeight);

    int cursorX = projectionX + static_cast<int>(projectedCursorX) - scaledHotspotX;
    int cursorY = projectionY + static_cast<int>(projectedCursorY) - scaledHotspotY;

    if (renderWidth > 0 && renderHeight > 0 && renderWidth < 512 && renderHeight < 512) {
        if (!s_fcBatch.Ensure()) { return; }

        const float invHalfW = 2.0f / static_cast<float>(fullWidth);
        const float invHalfH = 2.0f / static_cast<float>(fullHeight);
        auto DrawCursorQuad = [&](int x, int y) {
            const float x0 = static_cast<float>(x) * invHalfW - 1.0f;
            const float y0 = 1.0f - static_cast<float>(y) * invHalfH;
            const float x1 = static_cast<float>(x + renderWidth) * invHalfW - 1.0f;
            const float y1 = 1.0f - static_cast<float>(y + renderHeight) * invHalfH;
            const float quad[48] = {
                x0, y0, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                x1, y0, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                x1, y1, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                x0, y0, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                x1, y1, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                x0, y1, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
            };
            s_fcBatch.Draw(quad, 6);
        };

        gloverlay::ScopedState glState;
        glDisable(GL_STENCIL_TEST);
        if (bindDefaultFramebuffer) { glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); }

        BindTextureDirect(GL_TEXTURE_2D, cursorData->texture);
        DrawCursorQuad(cursorX, cursorY);

        if (cursorData->hasInvertedPixels && cursorData->invertMaskTexture != 0) {
            BindTextureDirect(GL_TEXTURE_2D, cursorData->invertMaskTexture);
            glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
            DrawCursorQuad(cursorX, cursorY);
        }
    }
}

void RenderFakeCursor(platform::WindowHandle window, int windowWidth, int windowHeight) {
    RenderFakeCursorInternal(window, windowWidth, windowHeight, 0, 0, windowWidth, windowHeight, 0, 0, true);
}

void RenderFakeCursorToCurrentTarget(platform::WindowHandle window,
                                     int fullWidth,
                                     int fullHeight,
                                     int targetX,
                                     int targetY,
                                     int targetWidth,
                                     int targetHeight,
                                     int sourceWidth,
                                     int sourceHeight) {
    RenderFakeCursorInternal(window, fullWidth, fullHeight, targetX, targetY, targetWidth, targetHeight, sourceWidth,
                             sourceHeight, false);
}



