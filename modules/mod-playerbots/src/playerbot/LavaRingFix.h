#pragma once

// LAVA_RING_FIX_20261028: pure policy, two rules for organic TESTBOTs.
//
// 1. ground_resolve - a walking bot never ends below the floor under it.
//
//    Proven cause (t17c, core vmap code replayed on the live Ironforge vmap):
//    WorldObject::UpdateAllowedPositionZ (player branch, Object.cpp:2017)
//    asks TerrainInfo::GetWaterOrGroundLevel (GridMap.cpp:1141). That finds
//    the ground with GetHeightStatic (correct, e.g. the Commons floor 501.66)
//    and then calls getLiquidStatus(x, y, ground). In a WMO group that holds
//    both a floor and a liquid (Ironforge lava ring: groups 8-11 and 61-65,
//    magma 421.23 about 80 yd below the floor), VMapManager2::GetLiquidLevel
//    replaces the ground with the group floor found by a downward ray that
//    starts exactly on the floor. IntersectTriangle needs t > 0, so that
//    floor is often missed and the basin bottom (415.8-418.6) is used. The
//    liquid then counts as "under the point": LIQUID_MAP_ABOVE_WATER.
//    GetWaterOrGroundLevel treats any non-zero status as liquid and returns
//    level - 2 = 419.23, and UpdateAllowedPositionZ lowers z to it.
//    Live: (-4965.0,-940.2) planned 503.8, ground 501.66, resolved 419.23;
//    41 % of the lower ring (grate, 483.16) and 0.4 % of the Commons floor.
//    A liquid level below the ground found under the point is never where a
//    walker ends: the resolved height is raised back to that ground.
//    Real water is unchanged (its level - 2 lies above the lake bottom).
//
// 2. env_heartbeat - a bot reports the position it rests at.
//
//    Proven cause: Player environment flags (IN_MAGMA, ...) are set only by
//    Player::UpdateTerainEnvironmentFlags, called from Player::SetPosition
//    (Player.cpp:7779-7785) or its area-check timer. A client sends movement
//    packets; a bot does not. A bot that rests in magma at a position it
//    reached without SetPosition (login: Relocate from the DB; jump or
//    knockback landing: Relocate) keeps flags 0, the ENVIRONMENTAL mirror
//    timer never starts and it takes no lava damage (live: 14 TESTBOTs in the
//    Ironforge magma, alive; Thelkugil at 419.2 for 2 h). Once per new rest
//    position the bot reports it, exactly like a client heartbeat:
//    Player::SetPosition with the unchanged position (no relocation, no aura
//    interrupt, no teleport).

#include <cmath>
#include <cstdint>

namespace ground_resolve
{
    constexpr float kInvalidHeight = -100000.0f; // GridMap.h INVALID_HEIGHT

    // Only a point UpdateAllowedPositionZ lowered by more than this is
    // checked again (one extra height query, never on a normal floor point).
    constexpr float kCheckBelow = 2.0f;

    inline bool NeedsCheck(float plannedZ, float resolvedZ)
    {
        return std::isfinite(plannedZ) && std::isfinite(resolvedZ) && plannedZ - resolvedZ > kCheckBelow;
    }

    // ground: TerrainInfo::GetHeightStatic(x, y, plannedZ, true,
    // DEFAULT_WATER_SEARCH), the same ground GetWaterOrGroundLevel used.
    inline float Correct(float resolvedZ, float groundZ)
    {
        if (!std::isfinite(groundZ) || groundZ <= kInvalidHeight || !std::isfinite(resolvedZ))
            return resolvedZ;
        return resolvedZ < groundZ ? groundZ : resolvedZ;
    }
}

namespace env_heartbeat
{
    struct Gate
    {
        bool organic = false;
        bool inWorld = false;
        bool teleporting = false;
        bool onTransport = false; // passenger: position is an offset
        bool taxiFlight = false;
        bool atRest = false;      // no spline, not jumping
    };

    inline bool Applies(Gate const& g)
    {
        return g.organic && g.inWorld && !g.teleporting && !g.onTransport && !g.taxiFlight && g.atRest;
    }

    struct Reported
    {
        bool valid = false;
        std::uint32_t mapId = 0;
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    // A rest position is reported once; staying there needs no new report.
    constexpr float kSamePlace = 0.05f;

    inline bool Due(Reported const& last, std::uint32_t mapId, float x, float y, float z)
    {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return false;
        if (!last.valid || last.mapId != mapId)
            return true;
        return std::fabs(last.x - x) > kSamePlace || std::fabs(last.y - y) > kSamePlace || std::fabs(last.z - z) > kSamePlace;
    }

    inline Reported Remember(std::uint32_t mapId, float x, float y, float z)
    {
        Reported r;
        r.valid = true;
        r.mapId = mapId;
        r.x = x;
        r.y = y;
        r.z = z;
        return r;
    }
}
