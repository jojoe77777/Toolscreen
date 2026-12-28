#include "platform/windows/ui_support.h"

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
static const platform::UiFeatures* s_uiFeaturesForTest = nullptr;

void SetUiFeaturesForTest(const platform::UiFeatures* features) { s_uiFeaturesForTest = features; }
#endif

namespace platform {

const UiFeatures& GetUiFeatures() {
    static constexpr UiFeatures kFeatures{
        .separateCaptureImage = true,
        .pointerSpeed = true,
        .rawInputNote = true,
        .cursorEscape = true,
        .systemWindowSwitch = true,
        .systemQuitShortcut = true,
        .capsLockSuppression = true,
        .windowOverlays = true,
        .windowCaptureMethods = true,
        .windowForceUpdate = true,
        .windowInteraction = true,
        .browserHardwareAcceleration = true,
        .browserMediaKeys = true,
        .hookChaining = true,
        .pcKeyboardLayout = true,
    };
#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
    if (s_uiFeaturesForTest) { return *s_uiFeaturesForTest; }
#endif
    return kFeatures;
}

std::span<const TextOverride> GetTextOverrides() { return {}; }

std::span<const LicenseText> GetPlatformLicenses() {
    static constexpr const char* kMinHook[] = {
        "https://github.com/m417z/minhook-detours",
        "Copyright (c) 2009-2017, Tsuda Kageyu (MinHook)",
        "Modified by m417z",
        "",
        "BSD 2-Clause License",
        "",
        "Redistribution and use in source and binary forms, with or without modification, "
        "are permitted provided that the following conditions are met:",
        "",
        "* Redistributions of source code must retain the above copyright notice.",
        "* Redistributions in binary form must reproduce the above copyright notice.",
        "",
        "THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" "
        "AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE "
        "IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE "
        "ARE DISCLAIMED.",
    };
    static constexpr LicenseText kLicenses[] = { { "minhook-detours", kMinHook } };
    return kLicenses;
}

} // namespace platform
