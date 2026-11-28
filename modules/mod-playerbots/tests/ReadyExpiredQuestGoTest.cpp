// READY_EXPIRED_20261123: adoption of a searched quest object point (QuestGoTravel.h).
// g++ -std=c++17 -I src tests/ReadyExpiredQuestGoTest.cpp -o ready-expired-test && ./ready-expired-test
#include "playerbot/QuestGoTravel.h"
#include <cstdio>

using namespace ai::quest_go_travel;
static int checks = 0, fails = 0;
static void expect(bool c, char const* n) { ++checks; if (!c) { ++fails; std::printf("FAIL %s\n", n); } }

// CheckStatus READY/TRAVEL: !forced && !ready -> EXPIRED (quest_go_down).
static bool CheckStatusExpires(bool forced, bool ready) { return !forced && !ready; }

// One bot, a pool of points of which only some are spawned. The cached search
// offers every point (stale down window); each adoption is followed by one
// status check. Returns READY->EXPIRED transitions before a spawned point is reached.
static int SimLoop(bool newRule, bool const* spawned, int n, int maxRounds)
{
    int expired = 0, next = 0;
    for (int round = 0; round < maxRounds; ++round)
    {
        int chosen = -1;
        for (int k = 0; k < n && chosen < 0; ++k)
        {
            int const i = (next + k) % n;
            bool const live = QuestGoPointReady(true, spawned[i], spawned[i], spawned[i], false);
            if (!newRule || AdoptSearchedPoint(false, live))
                chosen = i;
        }
        next = (next + 1) % n;
        if (chosen < 0)
            return expired;
        bool const live = QuestGoPointReady(true, spawned[chosen], spawned[chosen], spawned[chosen], false);
        if (!CheckStatusExpires(false, live))
            return expired;
        ++expired;
    }
    return expired;
}

int main()
{
    for (int f = 0; f < 2; ++f)
        for (int r = 0; r < 2; ++r)
            expect(AdoptSearchedPoint(f, r) == !CheckStatusExpires(f, r), "adopt == not expired by CheckStatus");
    expect(!AdoptSearchedPoint(false, false), "down point refused");
    expect(AdoptSearchedPoint(false, true), "ready point adopted");
    expect(AdoptSearchedPoint(true, false), "forced trip unchanged");

    // live predicate unchanged
    expect(QuestGoPointReady(false, false, false, false, false), "unloaded grid without respawn is ready");
    expect(!QuestGoPointReady(true, false, false, false, false), "loaded grid, pool member not spawned: down");
    expect(!QuestGoPointReady(false, false, false, false, true), "respawn pending: down");
    expect(QuestGoPointReady(true, true, true, true, false), "spawned and ready");

    // 32 pool points, 9 spawned (Westfall chest pool shape), spawned ones last.
    bool spawned[32] = {};
    for (int i = 23; i < 32; ++i) spawned[i] = true;
    int const oldLoops = SimLoop(false, spawned, 32, 100);
    int const newLoops = SimLoop(true, spawned, 32, 100);
    expect(oldLoops >= 4, "old rule: repeated READY->EXPIRED");
    expect(newLoops == 0, "new rule: no READY->EXPIRED");

    // nothing spawned: new rule adopts nothing (search falls through), never loops
    bool none[8] = {};
    expect(SimLoop(true, none, 8, 50) == 0, "no spawned point: no adoption, no expiry loop");

    std::printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
