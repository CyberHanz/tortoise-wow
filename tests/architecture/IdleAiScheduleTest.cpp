#include "IdleAiSchedule.h"

#include <iostream>
#include <stdexcept>
#include <vector>

static void Check(bool ok, char const* what)
{
    if (!ok)
        throw std::runtime_error(what);
}

static std::vector<uint32_t> RunBatch(std::vector<IdleAiSchedule::Bot> bots, bool fair,
    size_t count, size_t minimum, bool budgetSpent, uint32_t& cursor, size_t& pass1)
{
    IdleAiSchedule::Batch batch(bots, cursor, count, minimum, 15000, fair);
    std::vector<uint32_t> ran;
    IdleAiSchedule::Pick pick;
    while (batch.Next(pick, ran.size() >= minimum && budgetSpent))
        ran.push_back(bots[pick.index].guid);
    cursor = batch.Cursor();
    pass1 = batch.Pass1();
    Check(batch.Processed() == ran.size(), "processed count");
    return ran;
}

// 10,000 due bots, 16 executions per tick, pass 2 cut off because pass 1 spent
// the CPU budget. A served bot is due again after 1s and old again after 15s.
// Tick is 200ms, so the old window is 80 ticks: 80 * 16 = 1280 GUIDs.
static void RunPopulation(bool fair, int ticks, std::vector<uint32_t>& services, uint32_t& cursor)
{
    constexpr int population = 10000;
    constexpr int tickMs = 200;
    constexpr int requeueTicks = 5;
    constexpr uint32_t maxDeferral = 15000;
    struct Sim { int nextDue; int dueSince; };
    std::vector<Sim> bots(population);
    services.assign(population + 1, 0);
    for (int i = 0; i < population; ++i)
    {
        bots[i].nextDue = 0;
        bots[i].dueSince = -75;
    }
    cursor = 0;
    for (int tick = 0; tick < ticks; ++tick)
    {
        std::vector<IdleAiSchedule::Bot> ring;
        ring.reserve(population);
        for (int i = 0; i < population; ++i)
        {
            if (bots[i].nextDue > tick)
                continue;
            ring.push_back({uint32_t(i + 1), uint32_t((tick - bots[i].dueSince) * tickMs), false});
        }
        IdleAiSchedule::Batch batch(ring, cursor, 32, 16, maxDeferral, fair);
        IdleAiSchedule::Pick pick;
        size_t executed = 0;
        while (batch.Next(pick, executed >= 16))
        {
            uint32_t const guid = ring[pick.index].guid;
            ++services[guid];
            ++executed;
            bots[guid - 1].nextDue = tick + requeueTicks;
            bots[guid - 1].dueSince = tick + requeueTicks;
        }
        cursor = batch.Cursor();
        Check(executed == 16, "a spent budget still runs only the minimum");
    }
}

int main()
{
    std::vector<IdleAiSchedule::Bot> open;
    for (uint32_t guid = 1; guid <= 100; ++guid)
        open.push_back({guid, 20000, false});
    uint32_t fairCursor = 0, oldCursor = 0;
    size_t fairPass1 = 0, oldPass1 = 0;
    auto const fairOpen = RunBatch(open, true, 32, 16, false, fairCursor, fairPass1);
    auto const oldOpen = RunBatch(open, false, 32, 16, false, oldCursor, oldPass1);
    Check(fairOpen == oldOpen && fairOpen.size() == 32, "an open budget serves the same 32 bots");
    Check(fairCursor == 32 && oldCursor == 32, "an open budget leaves both cursors on the last bot");
    Check(fairPass1 == 16 && oldPass1 == 16, "pass 1 still stops at the minimum");

    std::vector<IdleAiSchedule::Bot> starved = open;
    fairCursor = oldCursor = 0;
    auto const fairCut = RunBatch(starved, true, 32, 16, true, fairCursor, fairPass1);
    auto const oldCut = RunBatch(starved, false, 32, 16, true, oldCursor, oldPass1);
    Check(fairCut.size() == 16 && oldCut.size() == 16, "a spent budget does not raise the batch");
    Check(fairCursor == 16, "pass 1 alone moves the fair cursor");
    Check(oldCursor == 0, "pass 1 alone leaves the old cursor");

    std::vector<IdleAiSchedule::Bot> fewOld;
    for (uint32_t guid = 1; guid <= 40; ++guid)
        fewOld.push_back({guid, guid <= 10 ? 20000u : 0u, false});
    fairCursor = 0;
    auto const floor = RunBatch(fewOld, true, 32, 16, true, fairCursor, fairPass1);
    Check(fairPass1 == 10 && floor.size() == 16, "the minimum is still filled when pass 1 is short");
    Check(floor.front() == 1 && floor[9] == 10 && floor.back() == 16, "pass 2 continues in GUID order");

    std::vector<uint32_t> unfair, fair;
    uint32_t unfairCursor = 0;
    RunPopulation(false, 626, unfair, unfairCursor);
    RunPopulation(true, 626, fair, fairCursor);
    Check(unfairCursor == 0, "old cursor stays on the frozen window");
    uint32_t unfairSeen = 0;
    for (uint32_t guid = 1; guid <= 10000; ++guid)
        if (unfair[guid])
            ++unfairSeen;
    Check(unfairSeen == 1280, "old rule keeps serving the same 1280 GUIDs");
    Check(unfair[1] > 1 && unfair[1280] > 1, "that window is served again");
    Check(unfair[1281] == 0 && unfair[10000] == 0, "every GUID past the window starves");
    uint32_t fairTwice = 0;
    for (uint32_t guid = 1; guid <= 10000; ++guid)
    {
        Check(fair[guid] >= 1, "fair rule reaches every bot before repeating");
        if (fair[guid] == 2)
        {
            Check(guid <= 16, "only the wrapped head has a second update");
            ++fairTwice;
        }
        else
            Check(fair[guid] == 1, "everyone else has exactly one update");
    }
    Check(fairTwice == 16 && fairCursor == 16, "the cursor wraps only after the whole ring");
    std::cout << "PASS: fair idle cursor covers 10000 bots; FairIdleCursor=0 repeats 1280 GUIDs and starves the rest\n";
}
