#include "render/mirror_schedule.h"

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "  ASSERT FAILED: " << label << '\n';
        ++g_failures;
    }
}

MirrorUpdate Update(int overdueUs, int passes = 1, bool canWait = true) { return { std::chrono::microseconds(overdueUs), passes, canWait }; }

void FewMirrorsNeverWait() {
    Check(ChooseWaitingMirrors({}, 8).empty(), "no mirrors");
    Check(ChooseWaitingMirrors({ Update(10, 3), Update(20, 3), Update(0, 2) }, 8) == std::vector<bool>(3, false), "what fits does not wait");
}

void LongestOverdueGoesFirst() {
    const std::vector<bool> waits = ChooseWaitingMirrors({ Update(100), Update(300), Update(200) }, 2);
    Check(waits == std::vector<bool>({ true, false, false }), "the most recent one waits");
    Check(ChooseWaitingMirrors({ Update(300, 1), Update(200, 3), Update(100, 1) }, 2) == std::vector<bool>({ false, true, false }),
          "a smaller one takes the place that is left");
}

void SomeMirrorsCannotWait() {
    const int late = static_cast<int>(kMaxMirrorWait.count());
    Check(ChooseWaitingMirrors({ Update(late), Update(late), Update(late) }, 1) == std::vector<bool>(3, false), "nobody waits too long");
    Check(ChooseWaitingMirrors({ Update(0, 1, false), Update(300), Update(0, 1, false) }, 2) == std::vector<bool>({ false, true, false }),
          "a mirror without a picture does not wait, and counts");
}

// Twenty mirrors that want every frame. Frames with too many passes take longer.
void SlowFramesRecover() {
    std::vector<int> last(20, 0);
    int now = 0, longest = 0, slowFrames = 0;
    for (int frame = 1; frame <= 300; ++frame) {
        std::vector<MirrorUpdate> updates;
        for (const int time : last) { updates.push_back(Update(now - time, 1, time != 0)); }
        const std::vector<bool> waits = ChooseWaitingMirrors(updates, 8);
        int drawn = 0;
        for (std::size_t i = 0; i < last.size(); ++i) {
            if (waits[i]) { continue; }
            ++drawn;
            longest = (std::max)(longest, frame > 1 ? now - last[i] : 0);
            last[i] = now + 1;
        }
        const bool slow = drawn > 8 || (frame > 100 && frame < 120);
        slowFrames += slow && frame > 1 ? 1 : 0;
        now += slow ? 9000 : 3333;
    }
    Check(slowFrames <= 20, "only the frames that are slow anyway are slow, not " + std::to_string(slowFrames));
    Check(longest <= 30'000, "all of them take turns, but one waited " + std::to_string(longest) + " us");
}

struct TestCase { const char* name; void (*run)(); };
constexpr TestCase kCases[] = {
    { "few_mirrors_never_wait", &FewMirrorsNeverWait },
    { "longest_overdue_goes_first", &LongestOverdueGoesFirst },
    { "some_mirrors_cannot_wait", &SomeMirrorsCannotWait },
    { "slow_frames_recover", &SlowFramesRecover },
};

} // namespace

int main(int argc, char** argv) {
    if (argc != 3 || std::strcmp(argv[1], "--run") != 0) { return 2; }
    for (const TestCase& test : kCases) {
        if (std::strcmp(test.name, argv[2]) != 0) { continue; }
        test.run();
        return g_failures == 0 ? 0 : 1;
    }
    return 2;
}
