#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "platform/platform_types.h"

struct CursorTrailConfig;

// Where stamps go on one piece of the cursor's path. At(i) is a fraction of the piece.
struct CursorTrailSteps {
    int count = 0;
    float first = 0.0f, step = 0.0f, distance = 1.0f;
    float At(int i) const { return (first + step * static_cast<float>(i)) / distance; }
};

// carry is the distance moved since the last stamp. Without carrySpacing it is ignored and the stamps are spread evenly over
// the piece, so a cursor that moves less than the spacing in every frame leaves no trail.
inline CursorTrailSteps PlaceCursorTrailStamps(float distance, float spacing, int maxCount, bool carrySpacing, float& carry) {
    const float before = carrySpacing ? (std::min)(carry, spacing) : 0.0f;
    if (distance <= 0.0f) { return {}; }
    const int count = static_cast<int>((before + distance) / spacing);
    if (!carrySpacing || count > maxCount) {
        carry = 0.0f;
        const int even = (std::min)(count, maxCount);
        return { even, 1.0f, 1.0f, static_cast<float>(even) };
    }
    carry = before + distance - static_cast<float>(count) * spacing;
    return { count, spacing - before, spacing, distance };
}

constexpr int kCursorTrailDotSize = 64;
std::vector<unsigned char> BuildCursorTrailDot(); // RGBA

void RenderCursorTrail(platform::WindowHandle window, int windowWidth, int windowHeight, const CursorTrailConfig& cfg, uint64_t frameTag = 0);
