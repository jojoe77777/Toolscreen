#include "input/mouse_sensitivity.h"

#include "common/utils.h"
#include "gui/gui.h"

void ResolveMouseSensitivity(float& sensitivityX, float& sensitivityY) {
    sensitivityX = 1.0f;
    sensitivityY = 1.0f;
    {
        std::lock_guard<std::mutex> lock(g_tempSensitivityMutex);
        if (g_tempSensitivityOverride.active) {
            sensitivityX = g_tempSensitivityOverride.sensitivityX;
            sensitivityY = g_tempSensitivityOverride.sensitivityY;
            return;
        }
    }

    const ViewportTransitionSnapshot& transitionSnap =
        g_viewportTransitionSnapshots[g_viewportTransitionSnapshotIndex.load(std::memory_order_acquire)];

    std::string modeId;
    if (transitionSnap.active) {
        modeId = transitionSnap.toModeId;
    } else {
        modeId = GetPublishedCurrentModeId();
    }

    auto inputCfgSnap = GetConfigSnapshot();
    const ModeConfig* mode = inputCfgSnap ? GetModeFromSnapshotOrFallback(*inputCfgSnap, modeId) : nullptr;
    if (mode && mode->sensitivityOverrideEnabled) {
        if (mode->separateXYSensitivity) {
            sensitivityX = mode->modeSensitivityX;
            sensitivityY = mode->modeSensitivityY;
        } else {
            sensitivityX = mode->modeSensitivity;
            sensitivityY = mode->modeSensitivity;
        }
    } else if (inputCfgSnap) {
        sensitivityX = inputCfgSnap->mouseSensitivity;
        sensitivityY = inputCfgSnap->mouseSensitivity;
    }
}
