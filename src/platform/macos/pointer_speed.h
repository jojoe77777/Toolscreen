#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

// The tracking speed of macOS while the game shows a cursor. It applies to every program and stays when the game ends, so a
// file remembers the player's own speed: for the next start after a crash, and for other games that run at the same time.
namespace platform::macos {

// What the slider in System Settings offers, from slow to fast. The fourth is the default.
inline constexpr double kTrackingSpeeds[] = { 0.0, 0.125, 0.5, 0.6875, 0.875, 1.0, 1.5, 2.0, 2.5, 3.0 };

class PointerSpeedOverride {
  public:
    // The speed as the system counts it
    using Speed = std::int64_t;
    struct System {
        std::function<std::optional<Speed>()> read;
        std::function<bool(Speed)> write;
    };

    PointerSpeedOverride(System system, std::string recordPath);

    bool Apply(Speed speed);
    // Leaves the speed alone when the player changed it meanwhile, or when another game has its own in place.
    void Restore();
    // Undoes what a game left behind that was killed. Returns whether there was something to undo.
    bool RestoreAbandoned();

  private:
    System m_system;
    std::string m_recordPath;
};

// Any thread. Compares what should apply now with what does, which is cheap when nothing changed.
void UpdatePointerSpeed();

} // namespace platform::macos
