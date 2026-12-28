#pragma once

#include "platform/platform_types.h"

#include <string>
#include <vector>

namespace platform {

// HCURSOR on Windows, a retained NSCursor* on macOS. Shared code compares it and passes it on, nothing else.
using CursorHandle = void*;

struct BuiltInCursor {
    std::string name;    // Stored in config.toml, so both systems use the same names
    std::wstring source; // A file, or a name that only LoadCursorImage understands
    bool isIcon = false;
};
const std::vector<BuiltInCursor>& GetBuiltInCursors();
bool CursorSourceExists(const std::wstring& source);

struct DecodedCursor {
    std::vector<unsigned char> bgra;       // Top row first, straight alpha
    std::vector<unsigned char> invertBgra; // White where the cursor inverts the screen. Empty when it does not.
    int width = 0;
    int height = 0;
    int hotspotX = 0;
    int hotspotY = 0;
    float drawScale = 1.0f;        // For drawing the cursor into a captured frame
    CursorHandle handle = nullptr; // The caller releases it with DestroyCursorHandle
};
// Reads .cur and .ico files. size is in pixels. error is English text for the log.
bool LoadCursorImage(const std::wstring& source, bool isIcon, int size, DecodedCursor& cursor, std::string& error);
bool LoadArrowCursorImage(DecodedCursor& cursor);
// Does not take the handle over: DecodedCursor::handle stays null.
bool DecodeCursorHandle(CursorHandle handle, DecodedCursor& cursor);
void DestroyCursorHandle(CursorHandle handle, bool isIcon);

// The cursor on the screen. False when it is hidden or unknown. The handle stays the same while the cursor does.
bool GetShownCursor(CursorHandle& handle);
// Window thread.
void ShowCursorHandle(CursorHandle handle);

} // namespace platform
