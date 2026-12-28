#include "window/mode_resize.h"

#include "common/mode_dimensions.h"
#include "common/utils.h"
#include "gui/gui.h"

bool GetModeSizeForRealResize(const std::string& modeId, int clientWidth, int clientHeight, int& width, int& height) {
    auto cfgSnap = GetConfigSnapshot();
    const ModeConfig* mode = cfgSnap ? GetModeFromSnapshotOrFallback(*cfgSnap, modeId) : nullptr;
    if (!mode || mode->width <= 0 || mode->height <= 0) { return false; }
    if (EqualsIgnoreCase(mode->id, "Fullscreen")) {
        width = ResolveModeDisplayWidth(*mode, clientWidth, clientHeight);
        height = ResolveModeDisplayHeight(*mode, clientWidth, clientHeight);
    } else {
        width = mode->width;
        height = mode->height;
    }
    return width > 0 && height > 0;
}
