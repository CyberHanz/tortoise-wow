// Standalone C++17 test. Add modules/mod-playerbots/src/playerbot to the include path.
#include "RouteSafety.h"

#include <cassert>
#include <initializer_list>

int main()
{
    using namespace ai::route_safety;
    Config cfg;
    DangerGrid grid;
    constexpr uint32_t map = 1;
    for (uint8_t i = 0; i < 5; ++i)
        grid.AddMob(map, 10.0f, 10.0f, 23, 1);
    grid.AddGuard(map, 350.0f, 350.0f, 20, 1);
    grid.Finish(cfg.minSpawns);

    Context escape{true, TEAM_ALLIANCE_VIEW, 10, true};
    auto allows = [&](std::initializer_list<std::pair<float, float>> path, Context const& context)
    {
        return grid.AllowsWalk(map, path.size(), [&](size_t i) { return path.begin()[i]; }, context, cfg);
    };

    assert(grid.StartsInDanger(map, 150, 50, escape, cfg));
    assert(allows({{150, 50}, {250, 50}}, escape));
    assert(allows({{150, 50}, {170, 50}}, escape));
    assert(!allows({{150, 50}, {150, 50}}, escape));
    assert(!allows({{150, 50}, {125, 50}}, escape));
    assert(!allows({{150, 50}, {250, 50}, {150, 50}}, escape));
    assert(!allows({{250, 50}, {150, 50}}, escape));
    assert(!allows({{150, 150}, {250, 250}}, escape));
    assert(!allows({{150, 50}, {-50, 50}, {150, 50}, {250, 50}}, escape));

    Context ordinary = escape;
    ordinary.escapeOnly = false;
    assert(allows({{250, 50}, {150, 50}}, ordinary));
    assert(!grid.StartsInDanger(map, 150, 50, {true, TEAM_HORDE_VIEW, 10}, cfg));
    assert(!grid.StartsInDanger(map, 150, 50, {true, TEAM_ALLIANCE_VIEW, 13}, cfg));
    auto const risk = grid.WalkDanger(map, {{250, 50}, {150, 50}}, cfg.densify);
    assert(Judge(risk, ordinary, cfg) == Verdict::Safe);
    assert(risk.peakMob[TEAM_ALLIANCE_VIEW] == 23);
}
