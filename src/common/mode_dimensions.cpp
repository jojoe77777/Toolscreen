#include "mode_dimensions.h"

#include "expression_parser.h"

#include "config/config_defaults.h"
#include "gui/gui.h"
#include "runtime/logic_thread.h"

#include <algorithm>
#include <cmath>

bool SyncPreemptiveModeFromEyeZoom(Config& config) {
    ModeConfig* eyezoomMode = nullptr;
    ModeConfig* preemptiveMode = nullptr;
    for (auto& mode : config.modes) {
        if (!eyezoomMode && mode.id == "EyeZoom") { eyezoomMode = &mode; }
        if (!preemptiveMode && mode.id == "Preemptive") { preemptiveMode = &mode; }
    }

    if (!eyezoomMode || !preemptiveMode) { return false; }

    bool changed = false;
    if (preemptiveMode->width != eyezoomMode->width) {
        preemptiveMode->width = eyezoomMode->width;
        changed = true;
    }
    if (preemptiveMode->height != eyezoomMode->height) {
        preemptiveMode->height = eyezoomMode->height;
        changed = true;
    }

    const int syncedManualWidth = (eyezoomMode->manualWidth > 0) ? eyezoomMode->manualWidth : eyezoomMode->width;
    const int syncedManualHeight = (eyezoomMode->manualHeight > 0) ? eyezoomMode->manualHeight : eyezoomMode->height;
    if (preemptiveMode->manualWidth != syncedManualWidth) {
        preemptiveMode->manualWidth = syncedManualWidth;
        changed = true;
    }
    if (preemptiveMode->manualHeight != syncedManualHeight) {
        preemptiveMode->manualHeight = syncedManualHeight;
        changed = true;
    }
    if (preemptiveMode->useRelativeSize) {
        preemptiveMode->useRelativeSize = false;
        changed = true;
    }
    if (preemptiveMode->relativeWidth != -1.0f) {
        preemptiveMode->relativeWidth = -1.0f;
        changed = true;
    }
    if (preemptiveMode->relativeHeight != -1.0f) {
        preemptiveMode->relativeHeight = -1.0f;
        changed = true;
    }
    if (!preemptiveMode->widthExpr.empty()) {
        preemptiveMode->widthExpr.clear();
        changed = true;
    }
    if (!preemptiveMode->heightExpr.empty()) {
        preemptiveMode->heightExpr.clear();
        changed = true;
    }

    return changed;
}

int ResolveModeDisplayWidth(const ModeConfig& mode, int screenW, int screenH) {
    if (screenW < 1) screenW = 1;
    if (screenH < 1) screenH = 1;

    int width = mode.width;
    const bool relativeAllowed = mode.id != "Preemptive";
    const bool widthIsRelative = relativeAllowed && mode.useRelativeSize && mode.relativeWidth >= 0.0f && mode.relativeWidth <= 1.0f;
    if (widthIsRelative) {
        width = static_cast<int>(std::lround(mode.relativeWidth * static_cast<float>(screenW)));
        if (width < 1) width = 1;
    }

    if (mode.id == "Thin" && width < 330) {
        width = 330;
    }

    return width;
}

int ResolveModeDisplayHeight(const ModeConfig& mode, int screenW, int screenH) {
    if (screenW < 1) screenW = 1;
    if (screenH < 1) screenH = 1;

    int height = mode.height;
    const bool relativeAllowed = mode.id != "Preemptive";
    const bool heightIsRelative = relativeAllowed && mode.useRelativeSize && mode.relativeHeight >= 0.0f && mode.relativeHeight <= 1.0f;
    if (heightIsRelative) {
        height = static_cast<int>(std::lround(mode.relativeHeight * static_cast<float>(screenH)));
        if (height < 1) height = 1;
    }

    return height;
}

int GetRelativeOffset(float relative, int screenSize) { return static_cast<int>(std::lround(relative * static_cast<float>(screenSize))); }

void ResolveRelativePosition(MirrorRenderConfig& output, int screenW, int screenH) {
    if (!output.useRelativePosition) { return; }
    if (screenW > 0) { output.x = GetRelativeOffset(output.relativeX, screenW); }
    if (screenH > 0) { output.y = GetRelativeOffset(output.relativeY, screenH); }
}

void ResolveRelativePositions(Config& config, int screenW, int screenH) {
    for (auto& mirror : config.mirrors) { ResolveRelativePosition(mirror.output, screenW, screenH); }
    for (auto& group : config.mirrorGroups) { ResolveRelativePosition(group.output, screenW, screenH); }
}

void SetAutomaticEyeZoomPlacement(EyeZoomConfig& zoom, int modeWidth, int screenW, int screenH) {
    const int left = (std::max)(1, (screenW - modeWidth) / 2);
    zoom.positionX = left / 10;
    zoom.positionY = screenH / 8;
    zoom.zoomAreaWidth = (std::max)(1, left - 2 * zoom.positionX);
    zoom.zoomAreaHeight = (std::max)(1, screenH - 2 * zoom.positionY);
}

bool HasDefaultEyeZoomPlacement(const EyeZoomConfig& zoom) {
    int screenW = 0, screenH = 0;
    GetScreenSizeWithoutWindow(screenW, screenH);
    EyeZoomConfig automatic;
    SetAutomaticEyeZoomPlacement(automatic, ConfigDefaults::EYEZOOM_WINDOW_WIDTH, screenW, screenH);
    if (zoom.zoomAreaWidth != automatic.zoomAreaWidth || zoom.zoomAreaHeight != automatic.zoomAreaHeight) { return false; }
    // Profiles from before 1.1 have no position.
    return (zoom.positionX == automatic.positionX && zoom.positionY == automatic.positionY) || (zoom.positionX == 0 && zoom.positionY == 0);
}

void RecalculateModeDimensions(Config& config, int screenW, int screenH) {
    ResolveRelativePositions(config, screenW, screenH);

    if (screenW < 1) screenW = 1;
    if (screenH < 1) screenH = 1;

    for (auto& mode : config.modes) {
        if (mode.id == "Fullscreen") {
            // Fullscreen keeps a user-configured internal render size while the
            // live client area controls only the stretch rect.

            mode.stretch.enabled = true;
            mode.stretch.x = 0;
            mode.stretch.y = 0;
            mode.stretch.width = screenW;
            mode.stretch.height = screenH;
        }

        if (mode.id == "Preemptive") {
            mode.useRelativeSize = false;
            mode.relativeWidth = -1.0f;
            mode.relativeHeight = -1.0f;
            mode.widthExpr.clear();
            mode.heightExpr.clear();
        }

        const bool relativeAllowed = mode.id != "Preemptive";
        const bool expressionAllowed = mode.id != "Preemptive";
        const bool widthIsRelative = relativeAllowed && mode.useRelativeSize && mode.relativeWidth >= 0.0f && mode.relativeWidth <= 1.0f;
        const bool heightIsRelative = relativeAllowed && mode.useRelativeSize && mode.relativeHeight >= 0.0f && mode.relativeHeight <= 1.0f;
        const bool widthUsesExpression = expressionAllowed && !widthIsRelative && !mode.widthExpr.empty();
        const bool heightUsesExpression = expressionAllowed && !heightIsRelative && !mode.heightExpr.empty();

        if (widthIsRelative) {
            int newWidth = static_cast<int>(std::lround(mode.relativeWidth * static_cast<float>(screenW)));
            if (newWidth < 1) newWidth = 1;
            mode.width = newWidth;
            if (mode.manualWidth < 1) {
                mode.manualWidth = newWidth;
            }
        }
        if (heightIsRelative) {
            int newHeight = static_cast<int>(std::lround(mode.relativeHeight * static_cast<float>(screenH)));
            if (newHeight < 1) newHeight = 1;
            mode.height = newHeight;
            if (mode.manualHeight < 1) {
                mode.manualHeight = newHeight;
            }
        }

        if (widthUsesExpression) {
            int newWidth = EvaluateExpression(mode.widthExpr, screenW, screenH, mode.width);
            if (newWidth > 0) {
                mode.width = newWidth;
            }
        }
        if (heightUsesExpression) {
            int newHeight = EvaluateExpression(mode.heightExpr, screenW, screenH, mode.height);
            if (newHeight > 0) {
                mode.height = newHeight;
            }
        }

        if (mode.id == "Thin" && mode.width < 330) { mode.width = 330; }
    }

    SyncPreemptiveModeFromEyeZoom(config);
}

void RecalculateModeDimensions() {
    int screenW = GetCachedWindowWidth();
    int screenH = GetCachedWindowHeight();
    RecalculateModeDimensions(g_config, screenW, screenH);
}