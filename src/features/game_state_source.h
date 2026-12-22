#pragma once

#include <cstdint>
#include <optional>
#include <string>

enum class GameStateSourceKind : int {
    None = 0,
    Hermes = 1,
    StateOutput = 2,
};

namespace game_state_source {

constexpr long long kHermesAliveStaleThresholdMs = 3000;

std::optional<std::string> DeriveStateFromHermesJson(const std::string& text);

// The world loading screen of Minecraft 26.1+, which Hermes reports by its official name. DeriveStateFromHermesJson does not
// tell it from other screens: portals show it too, where "generating" would reset the mode.
bool IsModernHermesLoadingScreen(const std::string& text);

std::optional<std::string> DeriveStateFromStateOutputText(const std::string& text);

GameStateSourceKind Select(bool hermesAlive, bool stateOutputAvailable);

bool EvaluateHermesAlive(const unsigned char bytes[16], uint64_t currentPid, long long nowEpochMs);

// False for a state file left over from an earlier game run. Times are FILETIME values. oldWriteTime starts at 0 and
// keeps the first old time seen: once the write time changes, this run wrote the file, even if the drive's clock is wrong.
bool IsStateFileFromThisRun(uint64_t writeTime, uint64_t processStartTime, uint64_t& oldWriteTime);

}  // namespace game_state_source
