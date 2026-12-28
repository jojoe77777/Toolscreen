#pragma once

#ifndef GLEW_STATIC
#define GLEW_STATIC
#endif
#include <GL/glew.h>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "platform/cursor_images.h"
#include "platform/platform_types.h"

namespace CursorTextures {
struct CursorData {
    platform::CursorHandle hCursor = nullptr;
    int size = 0;
    std::wstring filePath;
    GLuint texture = 0;
    GLuint invertMaskTexture = 0;
    int hotspotX = 0;
    int hotspotY = 0;
    int bitmapWidth = 32;
    int bitmapHeight = 32;
    int contentLeft = 0;
    int contentTop = 0;
    int contentRight = 0;
    int contentBottom = 0;
    bool hasInvertedPixels = false;
    bool ownsHandle = true;
    bool isIcon = false;
    float drawScale = 1.0f; // For drawing the cursor into a captured frame
    // Backend-neutral decoded pixels. OpenGL keeps using texture/invertMaskTexture;
    // Vulkan uploads these snapshots through its existing per-frame texture ring.
    std::vector<unsigned char> rgbaPixels;
    std::vector<unsigned char> invertRgbaPixels;
};

// std::deque keeps element addresses stable across push_back, so the
// CursorData pointers handed out below stay valid while other threads load more.
extern std::deque<CursorData> g_cursorList;
extern std::mutex g_cursorListMutex;

void LoadCursorTextures();

const CursorData* LoadOrFindCursor(const std::wstring& path, bool isIcon, int size);

const CursorData* FindCursor(const std::wstring& path, int size);

const CursorData* FindCursorByHandle(platform::CursorHandle hCursor);

const CursorData* LoadOrFindCursorFromHandle(platform::CursorHandle hCursor);
bool CopyCursorDataFromHandle(platform::CursorHandle hCursor, CursorData& outData);

const CursorData* LoadOrFindArrowCursor();

void Cleanup();

const CursorData* GetSelectedCursor(const std::string& gameState, int size = 64);

bool GetCursorPathByName(const std::string& cursorName, std::wstring& outPath, bool& outIsIcon);
// Shows the cursor on the screen until the next one is set, for the settings.
void PreviewCursor(const std::string& cursorName, int size);

bool IsCursorFileValid(const std::string& cursorName);

void InitializeCursorDefinitions();
void RefreshCursorDefinitions();

std::vector<std::string> GetAvailableCursorNames();
}

void RenderFakeCursor(platform::WindowHandle window, int windowWidth, int windowHeight);
void RenderFakeCursorToCurrentTarget(platform::WindowHandle window,
                                     int fullWidth,
                                     int fullHeight,
                                     int targetX,
                                     int targetY,
                                     int targetWidth,
                                     int targetHeight,
                                     int sourceWidth,
                                     int sourceHeight);


