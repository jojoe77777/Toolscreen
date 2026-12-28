#include "platform/macos/cocoa.h"

#include "common/cursor_file_decoder.h"
#include "gui/gui.h"
#include "platform/cursor.h"
#include "platform/cursor_images.h"
#include "platform/file_system.h"
#include "platform/imgui_platform.h"
#include "platform/macos/guard.h"
#include "platform/macos/main_thread.h"
#include "platform/macos/tracked_window.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <unordered_set>
#include <utility>

using platform::BuiltInCursor;
using platform::CursorHandle;
using platform::DecodedCursor;

namespace {

// A cursor of this size in pixels is as large as the system's on a display without scaling. Its picture is smaller than that.
constexpr double kStandardSize = 32.0;
constexpr int kMaxCursorSide = 1024;

enum class CrossStyle { WhiteOutline, Inverted, InvertedWithoutOutline };
struct Cross {
    const char* name;
    const wchar_t* source;
    CrossStyle style;
    double length; // Both as a part of the cursor's size
    double thickness;
};
// The sources are absolute, so that nothing resolves them against the working folder.
constexpr const wchar_t* kArrowSource = L"/<builtin>/arrow";
constexpr Cross kCrosses[] = {
    { "Cross (Inverted, small)", L"/<builtin>/cross-inverted-small", CrossStyle::Inverted, 0.50, 1.0 / 32 },
    { "Cross (Inverted, medium)", L"/<builtin>/cross-inverted-medium", CrossStyle::Inverted, 0.62, 3.0 / 64 },
    { "Cross (Inverted, large)", L"/<builtin>/cross-inverted-large", CrossStyle::Inverted, 0.76, 5.0 / 64 },
    { "Cross (Inverted, no outline)", L"/<builtin>/cross-inverted-plain", CrossStyle::InvertedWithoutOutline, 0.70, 4.0 / 64 },
    { "Cross (Small)", L"/<builtin>/cross-small", CrossStyle::WhiteOutline, 0.50, 1.0 / 32 },
    { "Cross (Medium)", L"/<builtin>/cross-medium", CrossStyle::WhiteOutline, 0.62, 3.0 / 64 },
    { "Cross (Large)", L"/<builtin>/cross-large", CrossStyle::WhiteOutline, 0.72, 4.0 / 64 },
};

const Cross* FindCross(const std::wstring& source) {
    const auto found = std::find_if(std::begin(kCrosses), std::end(kCrosses), [&](const Cross& cross) { return source == cross.source; });
    return found != std::end(kCrosses) ? found : nullptr;
}

void SetPixel(std::vector<unsigned char>& bgra, size_t pixel, unsigned char color, unsigned char alpha) {
    std::fill_n(bgra.begin() + static_cast<std::ptrdiff_t>(pixel * 4), 3, color);
    bgra[pixel * 4 + 3] = alpha;
}

void DrawCross(const Cross& cross, int size, DecodedCursor& cursor) {
    const int thickness = (std::max)(1, static_cast<int>(size * cross.thickness));
    const int start = (size - thickness) / 2;
    const int arm = (std::max)(1, static_cast<int>(size * cross.length - thickness) / 2);
    const int outline = cross.style == CrossStyle::InvertedWithoutOutline ? 0 : (std::max)(1, size / 48);

    const auto isInside = [&](int x, int y, int margin) {
        const auto isInBar = [&](int along, int across) {
            return along >= start - arm - margin && along < start + thickness + arm + margin && across >= start - margin &&
                   across < start + thickness + margin;
        };
        return isInBar(x, y) || isInBar(y, x);
    };

    cursor.width = cursor.height = size;
    cursor.hotspotX = cursor.hotspotY = start + thickness / 2;
    const size_t bytes = static_cast<size_t>(size) * size * 4;
    cursor.bgra.assign(bytes, 0);
    const bool inverts = cross.style != CrossStyle::WhiteOutline;
    if (inverts) { cursor.invertBgra.assign(bytes, 0); }
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const size_t pixel = static_cast<size_t>(y) * size + x;
            if (isInside(x, y, 0)) {
                if (inverts) {
                    SetPixel(cursor.invertBgra, pixel, 255, 255);
                } else {
                    SetPixel(cursor.bgra, pixel, 0, 255);
                }
            } else if (isInside(x, y, outline)) {
                SetPixel(cursor.bgra, pixel, inverts ? 0 : 255, 255);
            }
        }
    }
}

// macOS cannot invert the screen under a cursor. Those pixels become white, with a black edge that shows on white too.
std::vector<unsigned char> ReplaceInvertedPixels(const DecodedCursor& cursor) {
    std::vector<unsigned char> bgra = cursor.bgra;
    if (cursor.invertBgra.size() != bgra.size()) { return bgra; }

    const auto isInverted = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < cursor.width && y < cursor.height &&
               cursor.invertBgra[(static_cast<size_t>(y) * cursor.width + x) * 4 + 3] != 0;
    };
    for (int y = 0; y < cursor.height; ++y) {
        for (int x = 0; x < cursor.width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * cursor.width + x;
            if (isInverted(x, y)) {
                SetPixel(bgra, pixel, 255, 255);
            } else if (bgra[pixel * 4 + 3] == 0) {
                bool isEdge = false;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) { isEdge = isEdge || isInverted(x + dx, y + dy); }
                }
                if (isEdge) { SetPixel(bgra, pixel, 0, 255); }
            }
        }
    }
    return bgra;
}

// Pixels of the display per point, whether or not the game uses them all.
double GetDisplayScale() {
    if (platform::macos::IsMainThread()) {
        const platform::WindowHandle window = platform::macos::GetTrackedWindow().window;
        if (window != nullptr && platform::macos::IsListedWindow(window)) {
            const double scale = platform::macos::ToNSWindow(window).backingScaleFactor;
            if (scale > 0.0) { return scale; }
        }
    }
    return platform::imgui::GetDefaultCursorSize() / kStandardSize;
}

// Null on failure. The caller owns the handle.
CursorHandle CreateCursor(const DecodedCursor& cursor) {
    NSBitmapImageRep* const bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                             pixelsWide:cursor.width
                                                                             pixelsHigh:cursor.height
                                                                          bitsPerSample:8
                                                                        samplesPerPixel:4
                                                                               hasAlpha:YES
                                                                               isPlanar:NO
                                                                         colorSpaceName:NSDeviceRGBColorSpace
                                                                            bytesPerRow:cursor.width * 4
                                                                           bitsPerPixel:32];
    unsigned char* const target = bitmap.bitmapData;
    if (target == nullptr) { return nullptr; }

    const std::vector<unsigned char> bgra = ReplaceInvertedPixels(cursor);
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
        const unsigned alpha = bgra[i + 3];
        for (size_t channel = 0; channel < 3; ++channel) {
            target[i + channel] = static_cast<unsigned char>((bgra[i + 2 - channel] * alpha + 127) / 255);
        }
        target[i + 3] = static_cast<unsigned char>(alpha);
    }

    const double scale = GetDisplayScale();
    const NSSize size = NSMakeSize(cursor.width / scale, cursor.height / scale);
    bitmap.size = size;
    NSImage* const image = [[NSImage alloc] initWithSize:size];
    [image addRepresentation:bitmap];
    NSCursor* const created = [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint(cursor.hotspotX / scale, cursor.hotspotY / scale)];
    return (__bridge_retained CursorHandle)created;
}

// Draws the picture of a cursor with this many pixels per point into the top left corner. The side is a minimum.
bool ReadCursorPixels(NSCursor* source, double pixelsPerPoint, int minimumSide, DecodedCursor& cursor) {
    NSImage* const image = source.image;
    const NSSize size = image.size;
    const double drawnWidth = size.width * pixelsPerPoint;
    const double drawnHeight = size.height * pixelsPerPoint;
    if (image == nil || !(drawnWidth > 0.0) || !(drawnHeight > 0.0) || drawnWidth > kMaxCursorSide || drawnHeight > kMaxCursorSide) {
        return false;
    }
    const int width = (std::max)(minimumSide, static_cast<int>(std::ceil(drawnWidth)));
    const int height = (std::max)(minimumSide, static_cast<int>(std::ceil(drawnHeight)));

    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4, 0);
    const CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    const CGContextRef context =
        CGBitmapContextCreate(pixels.data(), static_cast<size_t>(width), static_cast<size_t>(height), 8, static_cast<size_t>(width) * 4, colors,
                              static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) | static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little));
    CGColorSpaceRelease(colors);
    if (context == nullptr) { return false; }
    [NSGraphicsContext saveGraphicsState];
    @try {
        NSGraphicsContext* const graphics = [NSGraphicsContext graphicsContextWithCGContext:context flipped:NO];
        graphics.imageInterpolation = NSImageInterpolationHigh;
        NSGraphicsContext.currentContext = graphics;
        [image drawInRect:NSMakeRect(0.0, height - drawnHeight, drawnWidth, drawnHeight)
                 fromRect:NSZeroRect
                operation:NSCompositingOperationCopy
                 fraction:1.0];
    } @finally {
        [NSGraphicsContext restoreGraphicsState];
        CGContextRelease(context);
    }

    for (size_t i = 0; i < pixels.size(); i += 4) {
        const unsigned alpha = pixels[i + 3];
        if (alpha == 0 || alpha == 255) { continue; }
        for (size_t channel = 0; channel < 3; ++channel) {
            pixels[i + channel] = static_cast<unsigned char>((std::min)(255u, (pixels[i + channel] * 255u + alpha / 2) / alpha));
        }
    }
    cursor.bgra = std::move(pixels);
    cursor.width = width;
    cursor.height = height;
    cursor.hotspotX = std::clamp(static_cast<int>(source.hotSpot.x * pixelsPerPoint), 0, width - 1);
    cursor.hotspotY = std::clamp(static_cast<int>(source.hotSpot.y * pixelsPerPoint), 0, height - 1);
    return true;
}

bool ReadCursorFile(const std::wstring& path, bool isIcon, int size, DecodedCursor& cursor, std::string& error) {
    std::string contents;
    if (const platform::FileReadResult result = platform::ReadWholeFile(path, contents); result != platform::FileReadResult::Ok) {
        error = result == platform::FileReadResult::Missing ? "File not found" : platform::GetSystemErrorText(platform::GetLastFileError());
        return false;
    }
    CursorFileImage image;
    if (!DecodeCursorFile(std::vector<unsigned char>(contents.begin(), contents.end()), size, image, error)) { return false; }

    const size_t bytes = static_cast<size_t>((std::max)(image.width, 0)) * static_cast<size_t>((std::max)(image.height, 0)) * 4;
    if (image.width > kMaxCursorSide || image.height > kMaxCursorSide || bytes == 0 || image.bgra.size() != bytes) {
        error = "Unusable picture size";
        return false;
    }
    cursor.bgra = std::move(image.bgra);
    cursor.invertBgra = std::move(image.invertBgra);
    cursor.width = image.width;
    cursor.height = image.height;
    // Windows points with the centre of an icon.
    cursor.hotspotX = isIcon ? image.width / 2 : image.hotspotX;
    cursor.hotspotY = isIcon ? image.height / 2 : image.hotspotY;
    return true;
}

std::mutex s_shownMutex;
CursorHandle s_shown = nullptr;
bool s_shownUpdatePending = false;

CursorHandle UpdateShownCursor() {
    CursorHandle handle = nullptr;
    platform::macos::RunNoThrowObjC("reading the current cursor", [&] { handle = (__bridge CursorHandle)NSCursor.currentCursor; });

    const std::lock_guard lock(s_shownMutex);
    // Shared code keeps the picture of each handle for good, so another cursor must never get the same address.
    static std::unordered_set<CursorHandle> kept;
    if (handle != nullptr && kept.insert(handle).second) { CFRetain(handle); }
    s_shown = handle;
    s_shownUpdatePending = false;
    return handle;
}

} // namespace

namespace platform {

const std::vector<BuiltInCursor>& GetBuiltInCursors() {
    static const std::vector<BuiltInCursor> cursors = [] {
        std::vector<BuiltInCursor> list{ { "Arrow", kArrowSource } };
        for (const Cross& cross : kCrosses) { list.push_back({ cross.name, cross.source }); }
        return list;
    }();
    return cursors;
}

bool CursorSourceExists(const std::wstring& source) {
    return source == kArrowSource || FindCross(source) != nullptr || GetPathKind(source) == PathKind::File;
}

bool LoadCursorImage(const std::wstring& source, bool isIcon, int size, DecodedCursor& cursor, std::string& error) {
    cursor = {};
    error.clear();
    if (size <= 0 || size > kMaxCursorSide) {
        error = "Invalid size";
        return false;
    }

    DecodedCursor loaded;
    bool isRead = false;
    macos::RunNoThrowObjC("loading a cursor", [&] {
        @autoreleasepool {
            if (source == kArrowSource) {
                isRead = ReadCursorPixels(NSCursor.arrowCursor, size / kStandardSize, size, loaded);
            } else if (const Cross* const cross = FindCross(source)) {
                DrawCross(*cross, size, loaded);
                isRead = true;
            } else {
                isRead = ReadCursorFile(source, isIcon, size, loaded, error);
            }
            if (isRead) { loaded.handle = CreateCursor(loaded); }
        }
    });
    if (loaded.handle == nullptr) {
        if (error.empty()) { error = isRead ? "Could not create the cursor" : "Could not draw the cursor"; }
        return false;
    }
    cursor = std::move(loaded);
    return true;
}

bool LoadArrowCursorImage(DecodedCursor& cursor) {
    std::string error;
    if (LoadCursorImage(kArrowSource, false, imgui::GetDefaultCursorSize(), cursor, error)) { return true; }
    Log("ERROR: Could not load the arrow cursor: " + error);
    return false;
}

bool DecodeCursorHandle(CursorHandle handle, DecodedCursor& cursor) {
    cursor = {};
    if (handle == nullptr) { return false; }
    // Frames have the game's pixels, which are points when the game turned the Retina framebuffer off.
    const double pixelsPerPoint = macos::GetWindowMetrics().PixelsPerPoint();
    DecodedCursor decoded;
    bool isRead = false;
    macos::RunNoThrowObjC("reading a cursor", [&] {
        @autoreleasepool { isRead = ReadCursorPixels((__bridge NSCursor*)handle, pixelsPerPoint, 1, decoded); }
    });
    if (isRead) { cursor = std::move(decoded); }
    return isRead;
}

void DestroyCursorHandle(CursorHandle handle, bool) {
    if (handle != nullptr) { CFRelease(handle); }
}

bool GetShownCursor(CursorHandle& handle) {
    handle = nullptr;
    if (!IsSystemCursorShown() && !g_showGui.load(std::memory_order_acquire)) { return false; }

    if (macos::IsMainThread()) {
        handle = UpdateShownCursor();
        return handle != nullptr;
    }
    bool needsUpdate = false;
    {
        const std::lock_guard lock(s_shownMutex);
        handle = s_shown;
        needsUpdate = !std::exchange(s_shownUpdatePending, true);
    }
    if (needsUpdate) { macos::RunOnMainThread([] { UpdateShownCursor(); }); }
    return handle != nullptr;
}

void ShowCursorHandle(CursorHandle handle) {
    if (handle == nullptr) { return; }
    NSCursor* const cursor = (__bridge NSCursor*)handle;
    if (macos::IsMainThread()) {
        macos::RunNoThrowObjC("showing a cursor", [&] { [cursor set]; });
    } else {
        macos::RunOnMainThread([cursor] { macos::RunNoThrowObjC("showing a cursor", [&] { [cursor set]; }); });
    }
}

} // namespace platform
