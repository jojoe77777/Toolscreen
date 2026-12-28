#include "input/mouse_mapping.h"

#include "common/mode_dimensions.h"
#include "common/utils.h"
#include "gui/gui.h"
#include "platform/game_window.h"

#include <algorithm>
#include <cmath>
#include <string>

// Where the game's client area is presented inside the real window: geo.width/height is the game's
// size and geo.stretch* is the rect it is drawn into, both in client pixels.
static bool ResolveMouseTranslationViewport(platform::WindowHandle window, ModeViewportInfo& geo, int& clientW, int& clientH) {
    if (!platform::GetClientSize(window, clientW, clientH)) { return false; }
    if (clientW <= 0 || clientH <= 0) { return false; }

    const std::string currentModeId = GetPublishedCurrentModeId();
    auto cfgSnap = GetConfigSnapshot();
    const ModeConfig* currentMode = cfgSnap ? GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId) : nullptr;
    const bool fullscreenMode = currentMode && EqualsIgnoreCase(currentMode->id, "Fullscreen");

    // Start from the same presented viewport helper the GL hooks use, then correct the
    // source size and any screen-sized output rects using live state from this message.
    if (!ResolvePresentedGameViewport(geo)) {
        if (!currentMode || currentMode->width <= 0 || currentMode->height <= 0) {
            return false;
        }

        geo.valid = true;
        geo.x = 0;
        geo.y = 0;
        geo.width = currentMode->width;
        geo.height = currentMode->height;
        geo.stretchEnabled = currentMode->stretch.enabled;
        if (fullscreenMode) {
            geo.stretchX = 0;
            geo.stretchY = 0;
            geo.stretchWidth = clientW;
            geo.stretchHeight = clientH;
        } else if (currentMode->stretch.enabled) {
            geo.stretchX = currentMode->stretch.x;
            geo.stretchY = currentMode->stretch.y;
            geo.stretchWidth = currentMode->stretch.width;
            geo.stretchHeight = currentMode->stretch.height;
        } else {
            geo.stretchWidth = currentMode->width;
            geo.stretchHeight = currentMode->height;
            geo.stretchX = GetCenteredAxisOffset(clientW, geo.stretchWidth);
            geo.stretchY = GetCenteredAxisOffset(clientH, geo.stretchHeight);
        }
    }

    int liveViewportW = 0;
    int liveViewportH = 0;
    if (GetLatestGameViewportSize(liveViewportW, liveViewportH)) {
        geo.width = liveViewportW;
        geo.height = liveViewportH;
    }

    if (fullscreenMode) {
        geo.stretchEnabled = true;
        geo.stretchX = 0;
        geo.stretchY = 0;
        geo.stretchWidth = clientW;
        geo.stretchHeight = clientH;
    } else if (!geo.stretchEnabled) {
        const int outputWidth = geo.stretchWidth > 0 ? geo.stretchWidth : (currentMode ? currentMode->width : geo.width);
        const int outputHeight = geo.stretchHeight > 0 ? geo.stretchHeight : (currentMode ? currentMode->height : geo.height);
        if (outputWidth <= 0 || outputHeight <= 0) {
            return false;
        }

        geo.stretchWidth = outputWidth;
        geo.stretchHeight = outputHeight;
        geo.stretchX = GetCenteredAxisOffset(clientW, outputWidth);
        geo.stretchY = GetCenteredAxisOffset(clientH, outputHeight);
    }

    return geo.valid && geo.width > 0 && geo.height > 0 && geo.stretchWidth > 0 && geo.stretchHeight > 0;
}

bool MapGamePointToWindow(platform::WindowHandle window, int& x, int& y) {
    ModeViewportInfo geo;
    int clientW = 0;
    int clientH = 0;
    if (!ResolveMouseTranslationViewport(window, geo, clientW, clientH)) { return false; }

    const float scaleX = static_cast<float>(geo.stretchWidth) / static_cast<float>(geo.width);
    const float scaleY = static_cast<float>(geo.stretchHeight) / static_cast<float>(geo.height);
    const int mappedX = geo.stretchX + static_cast<int>(std::lround(static_cast<float>(x) * scaleX));
    const int mappedY = geo.stretchY + static_cast<int>(std::lround(static_cast<float>(y) * scaleY));
    x = (std::clamp)(mappedX, 0, clientW - 1);
    y = (std::clamp)(mappedY, 0, clientH - 1);
    return true;
}

bool MapWindowClientPointToGame(platform::WindowHandle window, int& mouseX, int& mouseY, int& newX, int& newY, int& clientW, int& clientH) {
    ModeViewportInfo geo;
    if (!ResolveMouseTranslationViewport(window, geo, clientW, clientH)) { return false; }

    const int viewportLeft = geo.stretchX;
    const int viewportTop = geo.stretchY;
    const int viewportRight = geo.stretchX + geo.stretchWidth;
    const int viewportBottom = geo.stretchY + geo.stretchHeight;

    const int visibleLeft = (std::max)(0, viewportLeft);
    const int visibleTop = (std::max)(0, viewportTop);
    const int visibleRight = (std::min)(clientW, viewportRight);
    const int visibleBottom = (std::min)(clientH, viewportBottom);

    const int visibleW = visibleRight - visibleLeft;
    const int visibleH = visibleBottom - visibleTop;
    if (visibleW <= 0 || visibleH <= 0) { return false; }

    if (mouseX < visibleLeft) mouseX = visibleLeft;
    if (mouseX >= visibleRight) mouseX = visibleRight - 1;
    if (mouseY < visibleTop) mouseY = visibleTop;
    if (mouseY >= visibleBottom) mouseY = visibleBottom - 1;

    const float scaleX = static_cast<float>(geo.width) / static_cast<float>(geo.stretchWidth);
    const float scaleY = static_cast<float>(geo.height) / static_cast<float>(geo.stretchHeight);

    const float srcOffsetX = static_cast<float>(visibleLeft - viewportLeft) * scaleX;
    const float srcOffsetY = static_cast<float>(visibleTop - viewportTop) * scaleY;

    const float localVisibleX = static_cast<float>(mouseX - visibleLeft);
    const float localVisibleY = static_cast<float>(mouseY - visibleTop);

    newX = static_cast<int>(srcOffsetX + localVisibleX * scaleX);
    newY = static_cast<int>(srcOffsetY + localVisibleY * scaleY);

    if (newX < 0) newX = 0;
    if (newY < 0) newY = 0;
    if (newX >= geo.width) newX = geo.width - 1;
    if (newY >= geo.height) newY = geo.height - 1;
    return true;
}

bool MapWindowPointToGame(platform::WindowHandle window, int& x, int& y) {
    int gameX = 0;
    int gameY = 0;
    int clientW = 0;
    int clientH = 0;
    if (!platform::GetClientSize(window, clientW, clientH) || x < 0 || y < 0 || x >= clientW || y >= clientH) { return false; }
    if (!MapWindowClientPointToGame(window, x, y, gameX, gameY, clientW, clientH)) { return false; }
    x = gameX;
    y = gameY;
    return true;
}
