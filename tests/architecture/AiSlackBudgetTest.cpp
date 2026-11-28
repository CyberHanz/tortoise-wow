// AI_MAP_SLACK_BUDGET_20261106: rules of src/shared/AiSlackBudget.h.
#include "AiSlackBudget.h"

#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace AiSlackBudget;

static int g_checks = 0;
static void Check(bool ok, std::string const& what)
{
    ++g_checks;
    if (!ok)
        throw std::runtime_error(what);
}

static constexpr uint64_t Ms(uint64_t ms) { return ms * 1000; }

static SlackInput Base()
{
    SlackInput in;
    in.eligible = true;
    in.maxMs = 30;
    in.marginMs = 10;
    in.averageDiffMs = 125;
    in.baseBudgetMs = 30;
    in.critEwmaUs = Ms(115);
    in.ownEwmaUs = Ms(82);
    in.critTickUs = Ms(115);
    in.ownTickUs = Ms(82);
    return in;
}

// Budget limits and switches of a single grant.
static void TestSlackLimits()
{
    SlackInput in = Base();
    Check(SlackMs(in) == 23, "live-like room 115-82-10 = 23 ms");

    in = Base(); in.maxMs = 0;
    Check(SlackMs(in) == 0, "SlackBudgetMaxMs 0 = off");
    in = Base(); in.maxMs = 15;
    Check(SlackMs(in) == 15, "grant capped at SlackBudgetMaxMs");
    in = Base(); in.maxMs = 200; in.critEwmaUs = in.critTickUs = Ms(400);
    Check(SlackMs(in) == 200, "cap at the config maximum");
    in = Base(); in.eligible = false;
    Check(SlackMs(in) == 0, "non-continent gets nothing");
    in = Base(); in.baseBudgetMs = 0;
    Check(SlackMs(in) == 0, "no time budget (BotBudgetMs 0): nothing to extend");
    in = Base(); in.averageDiffMs = 250;
    Check(SlackMs(in) == 0, "overload threshold (>= 250 ms) switches it off");
    in = Base(); in.averageDiffMs = 249;
    Check(SlackMs(in) == 23, "just below overload still grants");
    in = Base(); in.marginMs = 0;
    Check(SlackMs(in) == 30, "margin 0: room 33, capped 30");
    in = Base(); in.marginMs = 40;
    Check(SlackMs(in) == 0, "margin larger than the room: 0");
    in = Base(); in.critTickUs = Ms(95);
    Check(SlackMs(in) == 3, "last tick tighter than the EWMA wins (95-82-10)");
    in = Base(); in.critEwmaUs = Ms(100);
    Check(SlackMs(in) == 8, "EWMA tighter than the last tick wins (100-82-10)");
    in = Base(); in.ownTickUs = in.critTickUs; in.ownEwmaUs = in.critEwmaUs;
    Check(SlackMs(in) == 0, "the slowest map gets 0");
    in = Base(); in.ownTickUs = Ms(130);
    Check(SlackMs(in) == 0, "a map slower than the critical tick gets 0, no underflow");
    in = Base(); in.critTickUs = Ms(92) + 999; in.ownTickUs = Ms(82);
    Check(SlackMs(in) == 0, "sub-millisecond room rounds down to 0");
}

static void TestExtraUsed()
{
    Check(ExtraUsedUs(Ms(25), 30, 20) == 0, "below the base budget: nothing charged");
    Check(ExtraUsedUs(Ms(30), 30, 20) == 0, "exactly the base budget: nothing charged");
    Check(ExtraUsedUs(Ms(42), 30, 20) == Ms(12), "above base: the excess");
    Check(ExtraUsedUs(Ms(90), 30, 20) == Ms(20), "never more than the grant");
    Check(ExtraUsedUs(Ms(90), 30, 0) == 0, "no grant: a minimum overrun is not charged");
    Check(ExtraUsedUs(Ms(90), 0, 20) == 0, "no base budget: nothing charged");
}

static void TestEwma()
{
    Check(Ewma(0, Ms(80), false) == Ms(80), "first sample initializes");
    uint64_t e = Ms(80);
    for (int i = 0; i < 200; ++i) e = Ewma(e, Ms(120), true);
    Check(e > Ms(119) && e <= Ms(120), "EWMA converges to a stable sample");
    Check(BaseFinishUs(Ms(10), Ms(20)) == 0, "base finish never underflows");
}

// Live-like phase: map 0 (115 ms), map 1 (82 ms), Deeprun Tram instance (28 ms).
static void TestMapDifferences()
{
    PhaseState phase;
    MapSample maps[3];
    maps[0].finishUs = Ms(115); maps[0].eligible = true;
    maps[1].finishUs = Ms(82);  maps[1].eligible = true;
    maps[2].finishUs = Ms(28);  maps[2].eligible = false;
    ComputeGrants(phase, maps, 3, 30, 10, 125, 30);
    Check(maps[0].grantMs == 0, "slowest continent: 0");
    Check(maps[1].grantMs == 23, "faster continent: room minus margin");
    Check(maps[2].grantMs == 0, "instance: never (no idle batch)");
    Check(phase.critTickUs == Ms(115) && phase.critEwmaUs == Ms(115), "critical path = slowest map");

    // An instance can be the slowest job: continents then share its room.
    PhaseState p2;
    MapSample m2[3];
    m2[0].finishUs = Ms(100); m2[0].eligible = true;
    m2[1].finishUs = Ms(80);  m2[1].eligible = true;
    m2[2].finishUs = Ms(140); m2[2].eligible = false;
    ComputeGrants(p2, m2, 3, 30, 10, 125, 30);
    Check(m2[0].grantMs == 30 && m2[1].grantMs == 30, "slow instance leaves room to both continents (capped)");
    Check(m2[2].grantMs == 0, "slow instance itself gets nothing");
}

// Zero slack: identical maps, a single map, switched off, overloaded.
static void TestZeroSlack()
{
    {
        PhaseState phase;
        MapSample maps[2];
        maps[0].finishUs = maps[1].finishUs = Ms(100);
        maps[0].eligible = maps[1].eligible = true;
        ComputeGrants(phase, maps, 2, 30, 10, 125, 30);
        Check(maps[0].grantMs == 0 && maps[1].grantMs == 0, "equal maps: no slack");
    }
    {
        PhaseState phase;
        MapSample one;
        one.finishUs = Ms(60); one.eligible = true;
        ComputeGrants(phase, &one, 1, 30, 10, 125, 30);
        Check(one.grantMs == 0, "single map is its own critical path");
    }
    {
        PhaseState phase;
        MapSample maps[2];
        maps[0].finishUs = Ms(110); maps[1].finishUs = Ms(98); // 12 ms apart
        maps[0].eligible = maps[1].eligible = true;
        ComputeGrants(phase, maps, 2, 30, 10, 125, 30);
        Check(maps[1].grantMs == 2, "small difference: small grant");
        ComputeGrants(phase, maps, 2, 30, 15, 125, 30);
        Check(maps[1].grantMs == 0, "difference below the margin: 0");
    }
    {
        PhaseState phase;
        MapSample maps[2];
        maps[0].finishUs = Ms(115); maps[1].finishUs = Ms(82);
        maps[0].eligible = maps[1].eligible = true;
        ComputeGrants(phase, maps, 2, 0, 10, 125, 30);
        Check(maps[1].grantMs == 0, "off: measured but no grant");
        Check(maps[1].haveEwma && maps[1].ownEwmaUs == Ms(82), "off: EWMA still measured for diagnostics");
        ComputeGrants(phase, maps, 2, 30, 10, 260, 30);
        Check(maps[1].grantMs == 0, "overloaded world: no grant");
    }
    {
        PhaseState phase;
        ComputeGrants(phase, nullptr, 0, 30, 10, 125, 30);
        Check(!phase.haveCrit, "no maps updated: state untouched");
    }
}

// Closed loop: map 1 spends its full grant every phase. Its finish must stay
// below the slowest map by the margin, and the grant must not oscillate.
static void TestFeedbackStable()
{
    PhaseState phase;
    MapSample maps[2];
    maps[0].eligible = maps[1].eligible = true;
    uint32_t grant1 = 0, previous = 0;
    int changes = 0, closeCalls = 0;
    for (int t = 0; t < 500; ++t)
    {
        uint64_t const jitter0 = Ms(111) + uint64_t((t * 37) % 9) * 1000;  // 111..119
        uint64_t const jitter1 = Ms(80) + uint64_t((t * 53) % 5) * 1000;   // 80..84
        maps[0].finishUs = jitter0; maps[0].extraUs = 0;
        maps[1].extraUs = Ms(grant1);                 // used the whole grant
        maps[1].finishUs = jitter1 + maps[1].extraUs; // so it finished that much later
        Check(maps[1].finishUs < jitter0,
            "map 1 never becomes the slowest map despite jitter (t=" + std::to_string(t) + ")");
        if (maps[1].finishUs + Ms(2) > jitter0) ++closeCalls;
        ComputeGrants(phase, maps, 2, 30, 10, 125, 30);
        Check(maps[0].grantMs == 0, "slowest map stays at 0");
        grant1 = maps[1].grantMs;
        if (t > 50 && grant1 != previous) ++changes;
        previous = grant1;
        Check(grant1 <= 30, "grant within the cap");
    }
    Check(grant1 >= 17 && grant1 <= 29, "steady grant about 115-82-10 (got " + std::to_string(grant1) + ")");
    Check(maps[1].ownEwmaUs < Ms(86), "own EWMA is the base finish, not inflated by its own grant");
    std::printf("  feedback: steady grant %u ms, grant changes after warm-up %d, phases within 2 ms of the slowest map %d/500\n", grant1, changes, closeCalls);
}

// The critical map changes: map 1 suddenly becomes the slowest.
static void TestCriticalSwitch()
{
    PhaseState phase;
    MapSample maps[2];
    maps[0].eligible = maps[1].eligible = true;
    for (int t = 0; t < 100; ++t)
    {
        maps[0].finishUs = Ms(115); maps[0].extraUs = 0;
        maps[1].finishUs = Ms(82) + Ms(maps[1].grantMs); maps[1].extraUs = Ms(maps[1].grantMs);
        ComputeGrants(phase, maps, 2, 30, 10, 125, 30);
    }
    Check(maps[1].grantMs == 23, "before the switch map 1 has slack");
    maps[0].finishUs = Ms(90); maps[0].extraUs = 0;
    maps[1].finishUs = Ms(130); maps[1].extraUs = 0;
    ComputeGrants(phase, maps, 2, 30, 10, 125, 30);
    Check(maps[1].grantMs == 0, "the new slowest map loses its grant in the same phase");
    Check(maps[0].grantMs <= 30, "the old slowest map is bounded by the last tick");
    Check(maps[0].grantMs <= (130 - 90 - 10), "and never above the last-tick room");
    // Map 1 stays slow: map 0's EWMA-based room catches up gradually.
    for (int t = 0; t < 100; ++t)
    {
        maps[0].finishUs = Ms(90) + Ms(maps[0].grantMs); maps[0].extraUs = Ms(maps[0].grantMs);
        maps[1].finishUs = Ms(130); maps[1].extraUs = 0;
        ComputeGrants(phase, maps, 2, 30, 10, 125, 30);
        Check(maps[0].finishUs <= Ms(130), "old slowest map never becomes critical again");
    }
    Check(maps[0].grantMs >= 29 && maps[0].grantMs <= 30, "after the switch the other continent gets its room (130-90-10, us rounding)");
}

// The adaptive count-cap percentage.
static void TestPercent()
{
    // Old rule, for comparison: every time-budget break counted as overload.
    {
        uint32_t pct = 100;
        for (int i = 0; i < 10; ++i)
        {
            bool const costOver = true; // always true after a time break
            if (costOver) pct = std::max<uint32_t>(25, pct - std::min<uint32_t>(25, pct));
        }
        Check(pct == 25, "old rule: pinned at 25 % by budget breaks (the bug)");
    }
    // New rule: budget breaks at a normal world diff leave the percentage alone.
    {
        uint32_t pct = 100, streak = 0;
        for (int i = 0; i < 1000; ++i)
            Check(UpdatePercent(pct, streak, 30, 125, false, 20) == PercentChange::None, "no change at 125 ms");
        Check(pct == 100, "new rule: stays 100 % at 125 ms average diff");
    }
    // Real overload lowers in steps of 25 to the floor.
    {
        uint32_t pct = 100, streak = 7;
        Check(UpdatePercent(pct, streak, 30, 250, false, 20) == PercentChange::Down && pct == 75 && streak == 0, "overload: 100 -> 75");
        UpdatePercent(pct, streak, 30, 300, false, 20);
        UpdatePercent(pct, streak, 30, 300, false, 20);
        Check(pct == 25, "floor 25");
        Check(UpdatePercent(pct, streak, 30, 300, false, 20) == PercentChange::Down && pct == 25, "stays at floor");
        // No time budget: never lowered (unchanged behaviour).
        uint32_t p0 = 100, s0 = 0;
        UpdatePercent(p0, s0, 0, 400, false, 20);
        Check(p0 == 100, "BotBudgetMs 0: not lowered");
    }
    // Recovery: as before at <= 120 ms ...
    {
        uint32_t pct = 25, streak = 0;
        for (int i = 0; i < 19; ++i) UpdatePercent(pct, streak, 30, 120, false, 20);
        Check(pct == 25, "19 good batches: not yet");
        Check(UpdatePercent(pct, streak, 30, 120, false, 20) == PercentChange::Up && pct == 35, "20th: +10");
    }
    // ... or when the count cap ended the batch (between 120 and 250 ms).
    {
        uint32_t pct = 25, streak = 0;
        for (int i = 0; i < 40; ++i) UpdatePercent(pct, streak, 30, 125, false, 20);
        Check(pct == 25, "125 ms, time-limited: percentage irrelevant, unchanged");
        for (int i = 0; i < 20; ++i) UpdatePercent(pct, streak, 30, 125, true, 20);
        Check(pct == 35, "125 ms, count-capped batches: recovers");
        for (int i = 0; i < 200; ++i) UpdatePercent(pct, streak, 30, 200, true, 20);
        Check(pct == 100, "recovers to 100 max");
        Check(UpdatePercent(pct, streak, 30, 100, false, 1) == PercentChange::None && pct == 100, "no Up at the cap");
    }
    // Count values the scheduler derives (configured 128, floor 16).
    auto count = [](uint32_t pct) { return std::max<size_t>(16, size_t(128) * pct / 100); };
    Check(count(25) == 32 && count(100) == 128, "count cap 32 at 25 %, 128 at 100 %");
}

int main()
{
    try
    {
        TestSlackLimits();
        TestExtraUsed();
        TestEwma();
        TestMapDifferences();
        TestZeroSlack();
        TestFeedbackStable();
        TestCriticalSwitch();
        TestPercent();
    }
    catch (std::exception const& e)
    {
        std::cerr << "FAIL after " << g_checks << " checks: " << e.what() << '\n';
        return 1;
    }
    std::cout << "AiSlackBudgetTest: ALL PASS (" << g_checks << " checks)\n";
    return 0;
}
