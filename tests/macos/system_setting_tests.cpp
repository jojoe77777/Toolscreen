// The record of the player's own settings. Two numbers in shared memory stand in for the system, and child processes for other games.
// The real settings stay as they are.
#include "platform/macos/system_setting.h"

#include <csignal>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

void Log(const std::string&) {}

namespace {

using platform::macos::SystemSettingOverride;
using Values = SystemSettingOverride::Values;

int g_failures = 0;
std::int64_t* g_system = nullptr;
std::string g_path;
int g_writesUntilFailure = -1; // Negative: none fails

void Check(bool condition, const char* what) {
    if (condition) return;
    std::cout << "FAILED: " << what << "\n";
    ++g_failures;
}

void Expect(std::int64_t first, std::int64_t second, const char* what) {
    if (g_system[0] == first && g_system[1] == second) return;
    std::cout << "FAILED: " << what << ": expected " << first << " " << second << ", got " << g_system[0] << " " << g_system[1] << "\n";
    ++g_failures;
}

SystemSettingOverride MakeGame() {
    return SystemSettingOverride({ [] { return std::optional(Values{ g_system[0], g_system[1] }); },
                                   [](const Values& values) {
                                       if (g_writesUntilFailure == 0) return false;
                                       if (g_writesUntilFailure > 0) --g_writesUntilFailure;
                                       g_system[0] = values[0];
                                       g_system[1] = values[1];
                                       return true;
                                   } },
                                 g_path);
}

// A game that runs until EndGame. It has done its work when this returns.
pid_t StartGame(const std::function<void(SystemSettingOverride&)>& work) {
    int ready[2];
    if (pipe(ready) != 0) std::exit(1);
    const pid_t child = fork();
    if (child == 0) {
        SystemSettingOverride game = MakeGame();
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

void OwnValuesReturn() {
    SystemSettingOverride game = MakeGame();
    Check(game.Apply({ 500, 50 }), "the values can change");
    Expect(500, 50, "the values apply");
    game.Apply({ 700, 70 }); // The player moves the sliders
    Expect(700, 70, "other values apply");
    game.Restore();
    Expect(100, 10, "the player's own values return");
    game.Restore();
    Expect(100, 10, "a second time changes nothing");
}

void OnlyWantedValuesChange() {
    SystemSettingOverride game = MakeGame();
    game.Apply({ 500, std::nullopt });
    Expect(500, 10, "the second one stays");
    game.Apply({ std::nullopt, 50 });
    Expect(100, 50, "now the first one is back");
    game.Restore();
    Expect(100, 10, "the player's own values return");
}

void ChangeByThePlayerStays() {
    SystemSettingOverride game = MakeGame();
    game.Apply({ 500, 50 });
    g_system[0] = 300; // In System Settings
    game.Restore();
    Expect(300, 10, "the new value of the player stays, and the other one returns");
    game.Apply({ 500, 50 });
    game.Restore();
    Expect(300, 10, "and is the one that returns");
}

void FailureLosesNothing() {
    for (const int writes : { 0, 1 }) {
        SystemSettingOverride game = MakeGame();
        game.Apply({ 500, 50 });
        g_writesUntilFailure = writes;
        Check(!game.Apply({ 700, 70 }), "it fails");
        g_writesUntilFailure = -1;
        game.Restore();
        Expect(100, 10, "the player's own values return");
    }
}

void KilledGameIsUndone() {
    KillGame(StartGame([](SystemSettingOverride& game) { game.Apply({ 500, 50 }); }));
    Expect(500, 50, "a killed game leaves its values");
    SystemSettingOverride next = MakeGame();
    Check(next.RestoreAbandoned(), "the next one finds them");
    Expect(100, 10, "and undoes them");
    Check(!next.RestoreAbandoned(), "only once");

    KillGame(StartGame([](SystemSettingOverride& game) { game.Apply({ 500, 50 }); }));
    next.Apply({ 700, std::nullopt });
    Expect(700, 10, "a game that applies its own at once undoes the rest");
    next.Restore();
    Expect(100, 10, "and finds the right ones too");
}

void TwoGamesShareASetting() {
    SystemSettingOverride first = MakeGame();
    first.Apply({ 500, 50 });
    // The second game gets the focus before the first one knows that it lost it.
    const pid_t second = StartGame([](SystemSettingOverride& game) { game.Apply({ 700, 70 }); });
    first.Restore();
    Expect(700, 70, "the first game leaves the values of the second one");
    Check(!first.RestoreAbandoned(), "which still runs");
    first.Apply({ 500, 50 });
    first.Restore();
    Expect(100, 10, "the player's own values are not lost");
    KillGame(second);
}

void RestartOfTheSystemForgets() {
    std::ofstream(g_path) << "another-start 1 40 4 100 10\n";
    SystemSettingOverride game = MakeGame();
    Check(!game.RestoreAbandoned(), "an old record means nothing");
    Expect(100, 10, "and changes nothing");
    game.Apply({ 500, 50 });
    game.Restore();
    Expect(100, 10, "it is not taken for the player's own values");
}

void NothingChangesWithoutARecord() {
    g_path = "/nowhere/record";
    SystemSettingOverride game = MakeGame();
    Check(!game.Apply({ 500, 50 }), "it fails");
    Expect(100, 10, "nobody could undo it after a crash");
}

struct TestCase {
    const char* name;
    void (*run)();
};
constexpr TestCase kCases[] = {
    { "own_values_return", OwnValuesReturn },
    { "only_wanted_values_change", OnlyWantedValuesChange },
    { "change_by_the_player_stays", ChangeByThePlayerStays },
    { "failure_loses_nothing", FailureLosesNothing },
    { "killed_game_is_undone", KilledGameIsUndone },
    { "two_games_share_a_setting", TwoGamesShareASetting },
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
        g_system = static_cast<std::int64_t*>(mmap(nullptr, 2 * sizeof(std::int64_t), PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0));
        g_system[0] = 100;
        g_system[1] = 10;
        char path[] = "/tmp/toolscreen-system-setting-test.XXXXXX";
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
