#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <vector>

// A mirror whose capture is due in this frame.
struct MirrorUpdate {
    std::chrono::microseconds overdue{ 0 }; // Since the last update, or since the end of its interval
    int passes = 1;                         // Render passes that the capture takes
    bool canWait = true;
};

// While a frame has more passes than the driver takes at once, mirrors take turns. Each of them still updates this often. A shorter wait
// would ask for more passes just when frames are slow, and keep them slow.
inline constexpr std::chrono::microseconds kMaxMirrorWait{ 1'000'000 / 30 };

// Tells for each update whether it waits for a later frame. The ones that are overdue the longest go first.
inline std::vector<bool> ChooseWaitingMirrors(const std::vector<MirrorUpdate>& updates, int passesPerFrame) {
    std::vector<bool> waits(updates.size(), false);
    std::vector<std::size_t> order;
    int passes = 0;
    for (std::size_t i = 0; i < updates.size(); ++i) {
        if (updates[i].canWait && updates[i].overdue < kMaxMirrorWait) {
            order.push_back(i);
        } else {
            passes += updates[i].passes;
        }
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return updates[a].overdue > updates[b].overdue; });
    for (const std::size_t i : order) {
        if (passes + updates[i].passes <= passesPerFrame) {
            passes += updates[i].passes;
        } else {
            waits[i] = true;
        }
    }
    return waits;
}
