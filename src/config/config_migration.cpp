#include "config/config_migration.h"

#include "config/config_types.h"

bool MigrateConfigToCurrentVersion(Config& config) {
    const int loadedVersion = config.configVersion;
    const int currentVersion = GetConfigVersion();
    if (loadedVersion >= currentVersion) {
        return false;
    }

    if (loadedVersion < 3) {
        config.fpsLimit = 0;
        config.fpsLimitOnVulkan = true;
        config.limitCaptureFramerate = false;
    }

    config.configVersion = currentVersion;
    return true;
}
