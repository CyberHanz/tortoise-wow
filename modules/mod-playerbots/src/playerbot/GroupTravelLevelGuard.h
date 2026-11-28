#ifndef MANGOS_GROUP_TRAVEL_LEVEL_GUARD_H
#define MANGOS_GROUP_TRAVEL_LEVEL_GUARD_H
// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119
//
// Autonomous group travel and the level / RouteSafety gates.
//
// Before: the destination search judged areas at the searching bot's own
// level only (TravelMgr::IsLocationLevelValid). A group leader therefore
// picked trips that were valid for itself, and its lower followers came
// along by physical follow or by copying the target
// (ChooseGroupTravelTargetAction). A copied target only went through
// IsLocationClearlyTooHigh, not the full area gate and not the RouteSafety
// destination check of the search.
//
// Now:
//  - An autonomous bot (no real player master, group leader not a real
//    player) judges destination areas at the lowest level of the group
//    members on its map: the same group floor RouteSafety already uses
//    (TravelNodeMap::travelRouteSafetyContext). The leader thus chooses a
//    trip valid for everyone; nobody leaves the group over it.
//  - A copied group target is judged with the copier's own full area gate
//    (P2: and, in an escape, the shared escape destination rule). A refused copy only means
//    the copy is not taken; the follower keeps following and searches itself.
//  - Player-led travel (real player master or real player leader) keeps the
//    bot's own level and is never judged here.
//  - A friendly capital (AREA_FLAG_CAPITAL on the area or its zone, not an
//    enemy home zone) is judged at the bot's own level: the group floor does
//    not close trainers, vendors, inns or the auction house to it.
//  - Escape searches (RouteSafety escapeOnly) keep the bot's own level, so the
//    danger escape is unchanged.
//  - Only destinations are judged. Routes, transit nodes and transports keep
//    their own checks, so passing through a higher zone is unchanged.
//
// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2 (review 20261119):
//  - Contract: the group floor is the RouteSafety snapshot itself
//    (TravelNodeMap::travelRouteSafetyContext: enabled, autonomous bot, alive,
//    in world, open world - no instance, no battleground -, no real player
//    master or leader; level = lowest group member on the map). No second
//    roster walk. Outside that contract the bot's own level, as before.
//  - Escape: search and adoption decide "escape search" and the escape
//    destination rule with the same functions below (EscapeSearch,
//    EscapeDestinationAllowed); an escape judges levels at the own level.
//  - Adoption: every adopted point (async search result, resumed objective,
//    group copy) is re-judged when the group floor applies; a group copy also
//    at the copier's own level. Solo bots are not re-judged (unchanged).
//
// Standalone (no server headers): tests/architecture/GroupFollowerTravelGuardTest.cpp.

#include <cstdint>

namespace ai
{
namespace group_travel_guard
{
    // The group floor only matters when it is below the bot's own level and
    // the caller did not ask for the own level (escape search).
    inline bool GroupFloorLower(bool requested, uint32_t ownLevel, uint32_t groupGateLevel)
    {
        return requested && groupGateLevel && groupGateLevel < ownLevel;
    }

    // What IsLocationLevelValid measures with: the group gate level, except in
    // an escape search or when the caller asks for the own level.
    inline uint32_t EffectiveLevel(uint32_t ownLevel, uint32_t groupGateLevel, bool useGroupGate)
    {
        if (!useGroupGate || !groupGateLevel || groupGateLevel > ownLevel)
            return ownLevel;
        return groupGateLevel;
    }

    // P2: the group gate level from the RouteSafety snapshot. contractActive =
    // route_safety::Context::active, contractLevel = its (group floor) level.
    inline uint32_t AreaGateLevel(uint32_t ownLevel, bool contractActive, uint32_t contractLevel)
    {
        if (!contractActive || !contractLevel || contractLevel > ownLevel)
            return ownLevel;
        return contractLevel;
    }

    // P2: is an adopted point re-judged? Forced targets and bots outside the
    // autonomous open-world contract never; a group copy always (it was judged
    // for another member); anything else when the group floor is lower than
    // the own level (the search may have used an older floor).
    inline bool AdoptionCheckApplies(bool forced, bool autonomous, bool groupCopy, uint32_t ownLevel, uint32_t groupGateLevel)
    {
        if (forced || !autonomous)
            return false;
        return groupCopy || GroupFloorLower(true, ownLevel, groupGateLevel);
    }

    // P2: the one escape decision for search and adoption: escape-only
    // context and the search centre in danger.
    template <class Grid, class Ctx, class Cfg>
    inline bool EscapeSearch(Grid const& grid, Ctx const& ctx, Cfg const& cfg, uint32_t centerMap, float centerX, float centerY)
    {
        return ctx.escapeOnly && grid.StartsInDanger(centerMap, centerX, centerY, ctx, cfg);
    }

    // P2: the escape destination rule shared by search and adoption: on the
    // centre's map and not itself in danger. (The search additionally needs a
    // safe reachable node; the adopted route is judged by route planning.)
    template <class Grid, class Ctx, class Cfg>
    inline bool EscapeDestinationAllowed(Grid const& grid, Ctx const& ctx, Cfg const& cfg, uint32_t centerMap, uint32_t map, float x, float y)
    {
        return map == centerMap && !grid.StartsInDanger(map, x, y, ctx, cfg);
    }

    // P3 (GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P3): the destination safety
    // check a group copy had before P2, restored outside an escape: the
    // copier's RouteSafety snapshot must not rate the destination itself as
    // dangerous, even when its area level is valid. Inactive context: safe.
    template <class Grid, class Ctx, class Cfg>
    inline bool CopyDestinationSafe(Grid const& grid, Ctx const& ctx, Cfg const& cfg, uint32_t map, float x, float y)
    {
        return !ctx.active || !grid.StartsInDanger(map, x, y, ctx, cfg);
    }

    // P2: the level gate of every search-side check (GetPartitions, adoption,
    // refresh, P3: creature work points): the group floor, except in an escape.
    inline bool UseGroupGate(bool escaping)
    {
        return !escaping;
    }

    // P2: adoption verdict. levelValid(useGroupGate) is
    // TravelMgr::IsLocationLevelValid; an escape uses the own level, exactly
    // as GetPartitions does. P3: outside an escape a group copy also needs
    // CopyDestinationSafe (as before P2); other adoptions do not.
    template <class LevelValid>
    inline bool DestinationAdoptable(bool escaping, LevelValid const& levelValid, bool escapeDestinationAllowed,
        bool groupCopy = false, bool copyDestinationSafe = true)
    {
        if (!levelValid(UseGroupGate(escaping)))
            return false;
        if (escaping)
            return escapeDestinationAllowed;
        return !groupCopy || copyDestinationSafe;
    }
}
}

#endif
