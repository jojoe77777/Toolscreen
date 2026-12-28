// The record of the player's own tracking speed. A number in shared memory stands in for the system, and child processes for other
// games. The real tracking speed stays as it is.
#include "platform/macos/pointer_speed.h"

#include "common/utils.h"
#include "gui/gui.h"
#include "platform/macos/input_dispatch.h"
#include "render/render.h"
#include "runtime/app_state.h"

#include <csignal>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

// What pointer_speed.cpp needs from the rest of Toolscreen
std::atomic<bool> g_showGui{ false };
std::atomic<bool> g_nativeCursorGrabbed{ false };
std::atomic<bool> g_isGameFocused{ false };
std::atomic<bool> g_isShuttingDown{ false };
void Log(const std::string&) {}
std::shared_ptr<const Config> GetConfigSnapshot() { return nullptr; }
bool platform::macos::AreInputFeaturesReady() { return false; }

namespace {

using platform::macos::PointerSpeedOverride;
using Speed = PointerSpeedOverride::Speed;

int g_failures = 0;
Speed* g_speed = nullptr;
std::string g_path;

void Expect(Speed expected, const char* what) {
    if (*g_speed == expected) return;
    std::cout << "FAILED: " << what << ": expected " << expected << ", got " << *g_speed << "\n";
    ++g_failures;
}

PointerSpeedOverride MakeGame() {
    return PointerSpeedOverride({ [] { return std::optional(*g_speed); },
                                  [](Speed speed) {
                                      *g_speed = speed;
                                      return true;
                                  } },
                                g_path);
}

// A game that runs until EndGame. It has done its work when this returns.
pid_t StartGame(const std::function<void(PointerSpeedOverride&)>& work) {
    int ready[2];
    if (pipe(ready) != 0) std::exit(1);
    const pid_t child = fork();
    if (child == 0) {
        PointerSpeedOverride game = MakeGame();
        work(game);
        (void)!write(ready[1], "x", 1);
        for (;;) pause();
    }
    char byte;
    (void)!read(ready[0], &byte, 1);
    close(ready[0]);
    close(ready[1]);
    return child;
}

void KillGame(pid_t child) {
    kill(child, SIGKILL);
    waitpid(child, nullptr, 0);
}

void OwnSpeedReturns() {
    PointerSpeedOverride game = MakeGame();
    game.Apply(500);
    Expect(500, "the speed applies");
    game.Apply(700); // The player moves the slider
    Expect(700, "another speed applies");
    game.Restore();
    Expect(100, "the player's own speed returns");
    game.Restore();
    Expect(100, "a second time changes nothing");
}

void ChangeByThePlayerStays() {
    PointerSpeedOverride game = MakeGame();
    game.Apply(500);
    *g_speed = 300; // In System Settings
    game.Restore();
    Expect(300, "the new speed of the player stays");
    game.Apply(500);
    game.Restore();
    Expect(300, "and is the one that returns");
}

void KilledGameIsUndone() {
    KillGame(StartGame([](PointerSpeedOverride& game) { game.Apply(500); }));
    Expect(500, "a killed game leaves its speed");
    PointerSpeedOverride next = MakeGame();
    if (!next.RestoreAbandoned()) ++g_failures;
    Expect(100, "the next one undoes it");
    if (next.RestoreAbandoned()) ++g_failures;

    KillGame(StartGame([](PointerSpeedOverride& game) { game.Apply(500); }));
    next.Apply(700);
    next.Restore();
    Expect(100, "a game that applies its own at once finds the right one too");
}

void TwoGamesShareTheSpeed() {
    PointerSpeedOverride first = MakeGame();
    first.Apply(500);
    // The second game gets the focus before the first one knows that it lost it.
    const pid_t second = StartGame([](PointerSpeedOverride& game) { game.Apply(700); });
    first.Restore();
    Expect(700, "the first game leaves the speed of the second one");
    if (first.RestoreAbandoned()) ++g_failures;
    first.Apply(500);
    first.Restore();
    Expect(100, "the player's own speed is not lost");
    KillGame(second);
}

void RestartOfTheSystemForgets() {
    std::ofstream(g_path) << "another-start 1 40 100\n";
    PointerSpeedOverride game = MakeGame();
    if (game.RestoreAbandoned()) ++g_failures;
    Expect(100, "an old record is no reason to change the speed");
    game.Apply(500);
    game.Restore();
    Expect(100, "and not taken for the player's own speed");
}

void NothingChangesWithoutARecord() {
    g_path = "/nowhere/record";
    PointerSpeedOverride game = MakeGame();
    if (game.Apply(500)) ++g_failures;
    Expect(100, "nobody could undo it after a crash");
}

struct TestCase {
    const char* name;
    void (*run)();
};
constexpr TestCase kCases[] = {
    { "own_speed_returns", OwnSpeedReturns },
    { "change_by_the_player_stays", ChangeByThePlayerStays },
    { "killed_game_is_undone", KilledGameIsUndone },
    { "two_games_share_the_speed", TwoGamesShareTheSpeed },
    { "restart_of_the_system_forgets", RestartOfTheSystemForgets },
    { "nothing_changes_without_a_record", NothingChangesWithoutARecord },
};

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--list") {
        for (const TestCase& test : kCases) std::cout << test.name << '\n';
        return 0;
    }
    for (const TestCase& test : kCases) {
        if (argc != 3 || std::string(argv[2]) != test.name) continue;
        g_speed = static_cast<Speed*>(mmap(nullptr, sizeof(Speed), PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0));
        *g_speed = 100;
        char path[] = "/tmp/toolscreen-pointer-speed-test.XXXXXX";
        const int file = mkstemp(path);
        if (file < 0) return 1;
        close(file);
        g_path = path;
        test.run();
        unlink(path);
        return g_failures == 0 ? 0 : 1;
    }
    std::cerr << "Usage: " << argv[0] << " --list | --run <case>\n";
    return 2;
}
