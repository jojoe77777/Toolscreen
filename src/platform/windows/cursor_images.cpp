#include "platform/cursor_images.h"

#include "common/utils.h"

#include <Windows.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

static void DestroyCursorOrIcon(HCURSOR handle, UINT loadType) {
    if (!handle) return;
    if (loadType == IMAGE_ICON) {
        DestroyIcon(reinterpret_cast<HICON>(handle));
    } else {
        DestroyCursor(handle);
    }
}

namespace platform {

const std::vector<BuiltInCursor>& GetBuiltInCursors() {
    static const std::vector<BuiltInCursor> cursors = {
        { "Arrow", L"C:/Windows/Cursors/aero_arrow.cur" },
        { "Cross (Inverted, small)", L"C:/Windows/Cursors/cross_i.cur" },
        { "Cross (Inverted, medium)", L"C:/Windows/Cursors/cross_im.cur" },
        { "Cross (Inverted, large)", L"C:/Windows/Cursors/cross_il.cur" },
        { "Cross (Inverted, no outline)", L"C:/Windows/Cursors/cross_l.cur" },
        { "Cross (Small)", L"C:/Windows/Cursors/cross_r.cur" },
        { "Cross (Medium)", L"C:/Windows/Cursors/cross_rm.cur" },
        { "Cross (Large)", L"C:/Windows/Cursors/cross_rl.cur" },
    };
    return cursors;
}

bool CursorSourceExists(const std::wstring& source) { return std::filesystem::exists(source); }

bool LoadCursorImage(const std::wstring& source, bool isIcon, int size, DecodedCursor& cursor, std::string& error) {
    const std::string pathStr = WideToUtf8(source);
    const UINT loadType = isIcon ? IMAGE_ICON : IMAGE_CURSOR;

    HCURSOR hCursor = (HCURSOR)LoadImageW(NULL, source.c_str(), loadType, size, size, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    if (!hCursor) {
        DWORD err = GetLastError();
        std::string errMsg;
        switch (err) {
        case ERROR_FILE_NOT_FOUND:
            errMsg = "File not found";
            break;
        case ERROR_PATH_NOT_FOUND:
            errMsg = "Path not found";
            break;
        case ERROR_ACCESS_DENIED:
            errMsg = "Access denied";
            break;
        case ERROR_INVALID_PARAMETER:
            errMsg = "Invalid parameter";
            break;
        case ERROR_NOT_ENOUGH_MEMORY:
            errMsg = "Not enough memory";
            break;
        case ERROR_RESOURCE_TYPE_NOT_FOUND:
            errMsg = "Resource type not found (invalid cursor/icon format?)";
            break;
        default:
            errMsg = "Unknown error";
            break;
        }
        error = "LoadImageW failed for '" + pathStr + "' - Error " + std::to_string(err) + ": " + errMsg;
        return false;
    }

    // (Without this, Windows may pick the nearest embedded variant.)
    if (size > 0) {
        HANDLE scaled = CopyImage(reinterpret_cast<HANDLE>(hCursor), loadType, size, size, 0);
        if (scaled) {
            HCURSOR hScaled = reinterpret_cast<HCURSOR>(scaled);
            if (hScaled != hCursor) {
                DestroyCursorOrIcon(hCursor, loadType);
                hCursor = hScaled;
            }
        } else {
            LogCategory("cursor_textures", "[CursorTextures] WARNING: CopyImage failed to force size to " + std::to_string(size) +
                                               "px for " + pathStr + " (err=" + std::to_string(GetLastError()) + ")");
        }
    }

    ICONINFOEXW iconInfoEx = { 0 };
    iconInfoEx.cbSize = sizeof(ICONINFOEXW);
    bool hasIconInfoEx = GetIconInfoExW(hCursor, &iconInfoEx);

    if (!hasIconInfoEx) {
        DWORD err = GetLastError();
        error = "GetIconInfoExW failed with error " + std::to_string(err);
        DestroyCursorOrIcon(hCursor, loadType);
        return false;
    }

    BITMAP bmp;
    bool isMonochrome = (iconInfoEx.hbmColor == NULL);
    LogCategory("cursor_textures", "[CursorTextures] Cursor type: " + std::string(isMonochrome ? "monochrome" : "color"));

    if (isMonochrome) {
        if (!iconInfoEx.hbmMask) {
            error = "Monochrome cursor has no mask bitmap";
            DestroyCursorOrIcon(hCursor, loadType);
            return false;
        }
        if (!GetObject(iconInfoEx.hbmMask, sizeof(BITMAP), &bmp)) {
            DWORD err = GetLastError();
            error = "GetObject for mask bitmap failed with error " + std::to_string(err);
            DeleteObject(iconInfoEx.hbmMask);
            DestroyCursorOrIcon(hCursor, loadType);
            return false;
        }
    } else {
        if (!GetObject(iconInfoEx.hbmColor, sizeof(BITMAP), &bmp)) {
            DWORD err = GetLastError();
            error = "GetObject for color bitmap failed with error " + std::to_string(err);
            if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
            if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
            DestroyCursorOrIcon(hCursor, loadType);
            return false;
        }
    }

    int width = bmp.bmWidth;
    int height = isMonochrome ? bmp.bmHeight / 2 : bmp.bmHeight;

    if (width <= 0 || height <= 0 || width > 1024 || height > 1024) {
        error = "Invalid bitmap dimensions: " + std::to_string(width) + "x" + std::to_string(height);
        if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
        if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
        DestroyCursorOrIcon(hCursor, loadType);
        return false;
    }

    LogCategory("cursor_textures", "[CursorTextures] Bitmap size: " + std::to_string(width) + "x" + std::to_string(height) +
                                       ", hotspot: (" + std::to_string(iconInfoEx.xHotspot) + ", " + std::to_string(iconInfoEx.yHotspot) +
                                       ")");

    cursor.width = width;
    cursor.height = height;
    cursor.hotspotX = iconInfoEx.xHotspot;
    cursor.hotspotY = iconInfoEx.yHotspot;

    HDC hdcScreen = GetDC(NULL);
    if (!hdcScreen) {
        DWORD err = GetLastError();
        error = "GetDC(NULL) failed with error " + std::to_string(err);
        if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
        if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
        DestroyCursorOrIcon(hCursor, loadType);
        return false;
    }

    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        DWORD err = GetLastError();
        error = "CreateCompatibleDC failed with error " + std::to_string(err);
        ReleaseDC(NULL, hdcScreen);
        if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
        if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
        DestroyCursorOrIcon(hCursor, loadType);
        return false;
    }

    std::vector<unsigned char> pixels(width * height * 4);
    std::vector<unsigned char> invertPixels;

    BITMAPINFO bmi = { 0 };
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    if (isMonochrome) {
        HBITMAP hbmOld = (HBITMAP)SelectObject(hdcMem, iconInfoEx.hbmMask);

        std::vector<unsigned char> maskData(width * bmp.bmHeight * 4);
        BITMAPINFO maskBmi = bmi;
        maskBmi.bmiHeader.biHeight = -bmp.bmHeight;
        GetDIBits(hdcMem, iconInfoEx.hbmMask, 0, bmp.bmHeight, maskData.data(), &maskBmi, DIB_RGB_COLORS);

        invertPixels.assign(width * height * 4, 0);
        bool hasInverted = false;

        // Windows cursor mask logic:
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                int idx = (y * width + x) * 4;
                int andIdx = (y * width + x) * 4;
                int xorIdx = ((y + height) * width + x) * 4;

                unsigned char andValue = maskData[andIdx];
                unsigned char xorValue = maskData[xorIdx];

                // Windows monochrome cursor mask logic (complete specification):

                bool andBit = (andValue > 128);
                bool xorBit = (xorValue > 128);

                if (andBit && !xorBit) {
                    pixels[idx + 0] = 0;
                    pixels[idx + 1] = 0;
                    pixels[idx + 2] = 0;
                    pixels[idx + 3] = 0;
                } else if (!andBit && !xorBit) {
                    pixels[idx + 0] = 0;
                    pixels[idx + 1] = 0;
                    pixels[idx + 2] = 0;
                    pixels[idx + 3] = 255;
                } else if (andBit && xorBit) {
                    pixels[idx + 0] = 0;
                    pixels[idx + 1] = 0;
                    pixels[idx + 2] = 0;
                    pixels[idx + 3] = 0;

                    invertPixels[idx + 0] = 255;
                    invertPixels[idx + 1] = 255;
                    invertPixels[idx + 2] = 255;
                    invertPixels[idx + 3] = 255;
                    hasInverted = true;
                } else {
                    pixels[idx + 0] = 255;
                    pixels[idx + 1] = 255;
                    pixels[idx + 2] = 255;
                    pixels[idx + 3] = 255;
                }
            }
        }

        if (!hasInverted) { invertPixels.clear(); }

        SelectObject(hdcMem, hbmOld);
    } else {
        HBITMAP hbmOld = (HBITMAP)SelectObject(hdcMem, iconInfoEx.hbmColor);
        GetDIBits(hdcMem, iconInfoEx.hbmColor, 0, height, pixels.data(), &bmi, DIB_RGB_COLORS);

        bool hasAlpha = false;
        if (bmp.bmBitsPixel == 32) {
            for (int i = 0; i < width * height; ++i) {
                if (pixels[i * 4 + 3] != 0) {
                    hasAlpha = true;
                    break;
                }
            }
        }

        if (!hasAlpha && iconInfoEx.hbmMask) {
            std::vector<unsigned char> maskPixels(width * height * 4);
            SelectObject(hdcMem, iconInfoEx.hbmMask);

            BITMAPINFO maskBmi = { 0 };
            maskBmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            maskBmi.bmiHeader.biWidth = width;
            maskBmi.bmiHeader.biHeight = -height;
            maskBmi.bmiHeader.biPlanes = 1;
            maskBmi.bmiHeader.biBitCount = 32;
            maskBmi.bmiHeader.biCompression = BI_RGB;

            GetDIBits(hdcMem, iconInfoEx.hbmMask, 0, height, maskPixels.data(), &maskBmi, DIB_RGB_COLORS);

            for (int i = 0; i < width * height; ++i) {
                unsigned char maskValue = maskPixels[i * 4];
                pixels[i * 4 + 3] = 255 - maskValue;
            }
        } else if (!hasAlpha) {
            for (int i = 0; i < width * height; ++i) { pixels[i * 4 + 3] = 255; }
        }

        SelectObject(hdcMem, hbmOld);
    }
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
    if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);

    cursor.bgra = std::move(pixels);
    cursor.invertBgra = std::move(invertPixels);
    cursor.drawScale = isIcon ? 1.0f : 1.5f;
    cursor.handle = hCursor;
    return true;
}

bool DecodeCursorHandle(CursorHandle handle, DecodedCursor& cursor) {
    const HCURSOR hCursor = static_cast<HCURSOR>(handle);
    if (!hCursor) { return false; }

    ICONINFOEXW iconInfoEx = { 0 };
    iconInfoEx.cbSize = sizeof(ICONINFOEXW);
    if (!GetIconInfoExW(hCursor, &iconInfoEx)) { return false; }

    BITMAP bmp;
    bool isMonochrome = (iconInfoEx.hbmColor == NULL);

    if (isMonochrome) {
        if (!iconInfoEx.hbmMask || !GetObject(iconInfoEx.hbmMask, sizeof(BITMAP), &bmp)) {
            if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
            return false;
        }
    } else {
        if (!GetObject(iconInfoEx.hbmColor, sizeof(BITMAP), &bmp)) {
            if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
            if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
            return false;
        }
    }

    int width = bmp.bmWidth;
    int height = isMonochrome ? bmp.bmHeight / 2 : bmp.bmHeight;

    if (width <= 0 || height <= 0 || width > 1024 || height > 1024) {
        if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
        if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
        return false;
    }

    cursor.width = width;
    cursor.height = height;
    cursor.hotspotX = iconInfoEx.xHotspot;
    cursor.hotspotY = iconInfoEx.yHotspot;

    HDC hdcScreen = GetDC(NULL);
    if (!hdcScreen) {
        if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
        if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
        return false;
    }

    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        ReleaseDC(NULL, hdcScreen);
        if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);
        if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
        return false;
    }

    std::vector<unsigned char> pixels(width * height * 4);
    std::vector<unsigned char> invertPixels;

    BITMAPINFO bmi = { 0 };
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    if (isMonochrome) {
        HBITMAP hbmOld = (HBITMAP)SelectObject(hdcMem, iconInfoEx.hbmMask);
        std::vector<unsigned char> maskData(width * bmp.bmHeight * 4);
        BITMAPINFO maskBmi = bmi;
        maskBmi.bmiHeader.biHeight = -bmp.bmHeight;
        GetDIBits(hdcMem, iconInfoEx.hbmMask, 0, bmp.bmHeight, maskData.data(), &maskBmi, DIB_RGB_COLORS);

        invertPixels.assign(width * height * 4, 0);
        bool hasInverted = false;

        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                int idx = (y * width + x) * 4;
                int andIdx = (y * width + x) * 4;
                int xorIdx = ((y + height) * width + x) * 4;
                unsigned char andValue = maskData[andIdx];
                unsigned char xorValue = maskData[xorIdx];
                bool andBit = (andValue > 128);
                bool xorBit = (xorValue > 128);

                if (andBit && !xorBit) {
                    pixels[idx + 0] = pixels[idx + 1] = pixels[idx + 2] = pixels[idx + 3] = 0;
                } else if (!andBit && !xorBit) {
                    pixels[idx + 0] = pixels[idx + 1] = pixels[idx + 2] = 0;
                    pixels[idx + 3] = 255;
                } else if (andBit && xorBit) {
                    pixels[idx + 0] = pixels[idx + 1] = pixels[idx + 2] = pixels[idx + 3] = 0;
                    invertPixels[idx + 0] = invertPixels[idx + 1] = invertPixels[idx + 2] = invertPixels[idx + 3] = 255;
                    hasInverted = true;
                } else {
                    pixels[idx + 0] = pixels[idx + 1] = pixels[idx + 2] = pixels[idx + 3] = 255;
                }
            }
        }

        if (!hasInverted) { invertPixels.clear(); }
        SelectObject(hdcMem, hbmOld);
    } else {
        HBITMAP hbmOld = (HBITMAP)SelectObject(hdcMem, iconInfoEx.hbmColor);
        GetDIBits(hdcMem, iconInfoEx.hbmColor, 0, height, pixels.data(), &bmi, DIB_RGB_COLORS);

        bool hasAlpha = false;
        if (bmp.bmBitsPixel == 32) {
            for (int i = 0; i < width * height; ++i) {
                if (pixels[i * 4 + 3] != 0) {
                    hasAlpha = true;
                    break;
                }
            }
        }

        if (!hasAlpha && iconInfoEx.hbmMask) {
            std::vector<unsigned char> maskPixels(width * height * 4);
            SelectObject(hdcMem, iconInfoEx.hbmMask);
            BITMAPINFO maskBmi = { 0 };
            maskBmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            maskBmi.bmiHeader.biWidth = width;
            maskBmi.bmiHeader.biHeight = -height;
            maskBmi.bmiHeader.biPlanes = 1;
            maskBmi.bmiHeader.biBitCount = 32;
            maskBmi.bmiHeader.biCompression = BI_RGB;
            GetDIBits(hdcMem, iconInfoEx.hbmMask, 0, height, maskPixels.data(), &maskBmi, DIB_RGB_COLORS);
            for (int i = 0; i < width * height; ++i) { pixels[i * 4 + 3] = 255 - maskPixels[i * 4]; }
        } else if (!hasAlpha) {
            for (int i = 0; i < width * height; ++i) { pixels[i * 4 + 3] = 255; }
        }
        SelectObject(hdcMem, hbmOld);
    }

    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScreen);
    if (iconInfoEx.hbmColor) DeleteObject(iconInfoEx.hbmColor);
    if (iconInfoEx.hbmMask) DeleteObject(iconInfoEx.hbmMask);

    cursor.bgra = std::move(pixels);
    cursor.invertBgra = std::move(invertPixels);
    cursor.drawScale = 1.5f;
    return true;
}

bool LoadArrowCursorImage(DecodedCursor& cursor) {
    HCURSOR sharedCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!sharedCursor) {
        return false;
    }

    HCURSOR ownedCursor = reinterpret_cast<HCURSOR>(CopyImage(reinterpret_cast<HANDLE>(sharedCursor), IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE));
    if (!ownedCursor) {
        return false;
    }

    if (!DecodeCursorHandle(ownedCursor, cursor)) {
        DestroyCursor(ownedCursor);
        return false;
    }
    cursor.handle = ownedCursor;
    return true;
}

void DestroyCursorHandle(CursorHandle handle, bool isIcon) {
    DestroyCursorOrIcon(static_cast<HCURSOR>(handle), isIcon ? IMAGE_ICON : IMAGE_CURSOR);
}

bool GetShownCursor(CursorHandle& handle) {
    handle = nullptr;
    static int s_callCount = 0; // Render thread
    s_callCount++;
    CURSORINFO cursorInfo = { 0 };
    cursorInfo.cbSize = sizeof(CURSORINFO);
    if (!GetCursorInfo(&cursorInfo)) {
        if (s_callCount % 300 == 0) {
            DWORD err = GetLastError();
            Log("[FakeCursor] GetCursorInfo failed with error " + std::to_string(err));
        }
        return false;
    }
    if (!cursorInfo.hCursor) { return false; }
    if (!(cursorInfo.flags & CURSOR_SHOWING)) { return false; }
    handle = cursorInfo.hCursor;
    return true;
}

void ShowCursorHandle(CursorHandle handle) { SetCursor(static_cast<HCURSOR>(handle)); }

} // namespace platform
