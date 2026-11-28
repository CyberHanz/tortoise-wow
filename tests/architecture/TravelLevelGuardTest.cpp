#include "../../modules/mod-playerbots/src/playerbot/TravelLevelGuard.h"

#include <cstdlib>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

namespace
{
    // Hostile spawns on a square lattice: one every `step` yards.
    void Fill(ai::MobLevelGrid& grid, std::uint32_t mapId, float x0, float y0, float x1, float y1, float step, std::uint32_t lowLevel, std::uint32_t highLevel)
    {
        std::uint32_t n = 0;
        for (float x = x0; x < x1; x += step)
            for (float y = y0; y < y1; y += step)
                grid.Add(mapId, x, y, lowLevel + (n++ % (highLevel - lowLevel + 1)));
    }
}

int main()
{
    // The rule itself.
    CHECK(!ai::IsLevelClearlyTooHigh(0, 10, 5));     // unknown level: this rule does not decide
    CHECK(!ai::IsLevelClearlyTooHigh(-1, 10, 5));
    CHECK(!ai::IsLevelClearlyTooHigh(15, 10, 5));    // at the margin is still allowed
    CHECK(ai::IsLevelClearlyTooHigh(16, 10, 5));
    CHECK(ai::IsLevelClearlyTooHigh(33, 10, 5));
    CHECK(!ai::IsLevelClearlyTooHigh(33, 28, 5));
    CHECK(!ai::IsLevelClearlyTooHigh(63, 60, 5));
    CHECK(ai::IsLevelClearlyTooHigh(11, 10, 0));     // margin 0: anything above the bot

    // Non-quest area gate. Margin 0 is the unchanged rule: known level, not
    // above the adjusted bot level (clamped to 1).
    CHECK(!ai::IsNonQuestAreaLevelAllowed(0, 10, 0));   // unknown area stays invalid
    CHECK(!ai::IsNonQuestAreaLevelAllowed(0, 10, 5));
    CHECK(ai::IsNonQuestAreaLevelAllowed(10, 10, 0));
    CHECK(!ai::IsNonQuestAreaLevelAllowed(11, 10, 0));
    CHECK(!ai::IsNonQuestAreaLevelAllowed(2, -1, 0));   // level 1, two deaths: clamped to 1
    CHECK(ai::IsNonQuestAreaLevelAllowed(1, -1, 0));
    CHECK(!ai::IsNonQuestAreaLevelAllowed(0xFFFFFFFFu, 60, 5)); // -1 read as unsigned
    // Organic level 1 bot, margin 5: Northshire (2), Elwynn (6) and Goldshire
    // (5) become valid, Stormwind (10) does not.
    CHECK(ai::IsNonQuestAreaLevelAllowed(2, 1, 5));
    CHECK(ai::IsNonQuestAreaLevelAllowed(6, 1, 5));
    CHECK(ai::IsNonQuestAreaLevelAllowed(5, -3, 5));
    CHECK(!ai::IsNonQuestAreaLevelAllowed(10, 1, 5));
    CHECK(!ai::IsNonQuestAreaLevelAllowed(10, 4, 5));
    CHECK(ai::IsNonQuestAreaLevelAllowed(10, 5, 5));

    ai::MobLevelGrid grid;

    // A low zone (10-14) and next to it a high zone (30-37), both on map 0.
    Fill(grid, 0, -3000.0f, -3000.0f, -1000.0f, -1000.0f, 60.0f, 10, 14);
    Fill(grid, 0, -1000.0f, -3000.0f, 1000.0f, -1000.0f, 60.0f, 30, 37);

    // One world boss in the low zone and a pocket of elites in the high zone.
    grid.Add(0, -2000.0f, -2000.0f, 63);
    for (int i = 0; i < 4; ++i)
        grid.Add(0, 500.0f + i, -2000.0f, 45);

    // A camp inside the high zone with no hostile spawns for 150 yards around
    // its middle: cleared out by using other coordinates for the fill there.
    ai::MobLevelGrid town;
    for (float x = -1000.0f; x < 1000.0f; x += 60.0f)
        for (float y = -1000.0f; y < 1000.0f; y += 60.0f)
            if (std::fabs(x) > 150.0f || std::fabs(y) > 150.0f)
                town.Add(1, x, y, 33);

    // The same position on another map, and a remote spot with two spawns.
    grid.Add(1, -2000.0f, -2000.0f, 55);
    grid.Add(0, 8000.0f, 8000.0f, 40);
    grid.Add(0, 8010.0f, 8000.0f, 40);

    // Not usable before Finish().
    CHECK(!grid.IsFinished());
    CHECK(grid.GetLevel(0, -2000.0f, -2000.0f) == 0);

    grid.Finish();
    town.Finish();
    CHECK(grid.IsFinished());
    CHECK(grid.GetCellCount() > 0);

    // Each zone reports its own creatures.
    std::uint8_t const low = grid.GetLevel(0, -2500.0f, -2500.0f);
    std::uint8_t const high = grid.GetLevel(0, 0.0f, -2000.0f);
    CHECK(low >= 10 && low <= 14);
    CHECK(high >= 30 && high <= 37);

    // A boss or a few elites do not turn a zone into something else.
    std::uint8_t const nearBoss = grid.GetLevel(0, -2000.0f, -2000.0f);
    std::uint8_t const nearElites = grid.GetLevel(0, 500.0f, -2000.0f);
    CHECK(nearBoss >= 10 && nearBoss <= 14);
    CHECK(nearElites >= 30 && nearElites <= 37);

    // Deep inside either zone the other one is not seen.
    CHECK(grid.GetLevel(0, -1300.0f, -2000.0f) <= 14);
    CHECK(grid.GetLevel(0, -700.0f, -2000.0f) >= 30);

    // The quiet middle of a camp still knows which zone it stands in.
    CHECK(town.GetLevel(1, 0.0f, 0.0f) == 33);
    CHECK(town.GetLevel(1, 40.0f, -60.0f) == 33);

    // Maps are separate; too few spawns means no level; far from everything too.
    CHECK(grid.GetLevel(1, -2000.0f, -2000.0f) == 0);
    CHECK(grid.GetLevel(0, 8000.0f, 8000.0f) == 0);
    CHECK(grid.GetLevel(0, 12000.0f, -12000.0f) == 0);
    CHECK(grid.GetLevel(530, 0.0f, 0.0f) == 0);

    // Negative coordinates and cell borders resolve to neighbouring cells.
    CHECK(grid.GetLevel(0, -2999.9f, -2999.9f) >= 10);
    CHECK(grid.GetLevel(0, -1000.1f, -1000.1f) > 0);

    // What the guard does with it: a level 10 bot, margin 5.
    CHECK(!ai::IsLevelClearlyTooHigh(low, 10, 5));
    CHECK(ai::IsLevelClearlyTooHigh(high, 10, 5));
    CHECK(ai::IsLevelClearlyTooHigh(town.GetLevel(1, 0.0f, 0.0f), 10, 5));
    CHECK(!ai::IsLevelClearlyTooHigh(high, 32, 5));
    CHECK(!ai::IsLevelClearlyTooHigh(grid.GetLevel(0, 12000.0f, -12000.0f), 1, 5));

    // Adding after Finish() changes nothing.
    grid.Add(0, 12000.0f, -12000.0f, 60);
    grid.Add(0, 12000.0f, -12000.0f, 60);
    grid.Add(0, 12000.0f, -12000.0f, 60);
    CHECK(grid.GetLevel(0, 12000.0f, -12000.0f) == 0);

    return 0;
}
