// Standalone C++17 test. Add modules/mod-playerbots/src/playerbot to the include path.
#include "RouteSafety.h"

#include <cassert>

int main()
{
    using namespace ai::route_safety;
    Config config;
    DangerGrid grid;
    constexpr uint32_t map = 1;
    constexpr auto alliance = TEAM_ALLIANCE_VIEW;
    constexpr auto horde = TEAM_HORDE_VIEW;
    for (uint8_t i = 0; i < 5; ++i)
        grid.AddMob(map, float(i), 0.0f, 23, 1);
    grid.AddGuard(map, 500.0f, 0.0f, 15, 2);

    assert(!grid.IsGraveyardTrap(alliance, map, 0, 0, 10, config, true));
    grid.Finish(config.minSpawns);
    assert(grid.IsGraveyardTrap(alliance, map, 0, 0, 10, config, true));
    assert(grid.IsGraveyardTrap(alliance, map, 0, 0, 12, config, true));
    assert(!grid.IsGraveyardTrap(alliance, map, 0, 0, 13, config, true));
    assert(!grid.IsGraveyardTrap(alliance, map, 0, 0, 10, config, false));
    assert(!grid.IsGraveyardTrap(horde, map, 0, 0, 10, config, true));
    assert(!grid.IsGraveyardTrap(alliance, map + 1, 0, 0, 10, config, true));
    assert(grid.IsGraveyardTrap(horde, map, 620, 0, 10, config, true));
    assert(grid.IsGraveyardTrap(horde, map, 620, 0, 10, config, false));
    assert(!grid.IsGraveyardTrap(horde, map, 621, 0, 10, config, true));
    config.enabled = false;
    assert(!grid.IsGraveyardTrap(alliance, map, 0, 0, 10, config, true));
    assert(!grid.IsGraveyardTrap(horde, map, 500, 0, 10, config, true));
}
