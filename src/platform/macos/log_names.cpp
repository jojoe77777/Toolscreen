#include "platform/log_names.h"

namespace platform {

const LogNames& GetLogNames() {
    static constexpr LogNames kNames{
        .library = "Library",
        .windowSystem = "macOS",
        .openGl = "OpenGL",
        .fonts = "macOS",
        .textInput = "text input",
        .windowResize = "Window resize",
    };
    return kNames;
}

} // namespace platform
