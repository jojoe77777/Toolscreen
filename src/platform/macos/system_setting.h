#pragma once

#include <CoreFoundation/CoreFoundation.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// Settings of the whole Mac that the focused game replaces with its own, such as the timing of key repeats. They stay when the game
// ends, so a file remembers the player's own values: for the next start after a crash, and for other games that run at the same time.
namespace platform::macos {

class SystemSettingOverride {
  public:
    using Values = std::vector<std::int64_t>;
    struct System {
        std::function<std::optional<Values>()> read;
        std::function<bool(const Values&)> write;
    };

    SystemSettingOverride(System system, std::string recordPath);

    // nullopt keeps the player's own value.
    bool Apply(const std::vector<std::optional<std::int64_t>>& wanted);
    // Leaves a value alone that the player changed meanwhile, and all of them when another game has its own in place.
    void Restore();
    // Undoes what a game left behind that was killed. Returns whether there was something to undo.
    bool RestoreAbandoned();

  private:
    System m_system;
    std::string m_recordPath;
};

// Numbers that the keyboards and mice take from the system. No permission needed.
SystemSettingOverride::System GetHidProperties(std::vector<CFStringRef> keys);
std::string GetSettingRecordPath(const char* name);

// The system is another process, so all calls run on a queue, in order.
void RunOnSettingQueue(const char* what, std::function<void()> work);
// At the end of the process: waits for the queue, but not long.
void FinishSettingQueue();

} // namespace platform::macos
