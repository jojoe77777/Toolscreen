#include "platform/log_names.h"

namespace platform {

const LogNames& GetLogNames() {
    static constexpr LogNames kNames{
        .library = "DLL",
        .windowSystem = "Win32",
        .openGl = "WGL",
        .fonts = "Windows",
        .textInput = "WM_CHAR",
        .windowResize = "WM_SIZE",
    };
    return kNames;
}

} // namespace platform
