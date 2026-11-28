// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119 / ZONE_LEVEL_FALLBACK_FIX_20261119
// Rules of GroupTravelLevelGuard.h, combined with the existing level gates
// (TravelLevelGuard.h) and the area level resolution (AreaLevelCache.h).
#include "../../modules/mod-playerbots/src/playerbot/GroupTravelLevelGuard.h"
#include "../../modules/mod-playerbots/src/playerbot/TravelLevelGuard.h"
#include "../../modules/mod-playerbots/src/playerbot/AreaLevelCache.h"

#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

namespace gtg = ai::group_travel_guard;
namespace al = ai::area_level;

namespace
{
    // The quest area gate of TravelMgr::IsLocationLevelValid (margin 5,
    // unknown level allowed) at a given gate level.
    bool QuestAreaAllowed(int areaLevel, unsigned gateLevel)
    {
        return !(areaLevel > 0 && areaLevel > int(gateLevel) + 5);
    }

    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: stand-ins for the RouteSafety
    // grid, context and config; the header functions are templates over them.
    struct Ctx { bool active = true; bool escapeOnly = false; unsigned level = 0; };
    struct Cfg {};
    struct Grid
    {
        // Danger: x >= 1000 on map 0.
        mutable int calls = 0;
        bool StartsInDanger(uint32_t map, float x, float, Ctx const& ctx, Cfg const&) const
        {
            ++calls;
            return ctx.active && map == 0 && x >= 1000.f;
        }
    };

    // The area gate as IsLocationLevelValid applies it, for one area level.
    bool LevelValidAt(int areaLevel, unsigned own, unsigned groupGate, bool useGroupGate)
    {
        unsigned const gate = ai::group_travel_guard::EffectiveLevel(own, groupGate,
            ai::group_travel_guard::GroupFloorLower(useGroupGate, own, groupGate));
        return !ai::IsLevelClearlyTooHigh(areaLevel, gate, 5) && QuestAreaAllowed(areaLevel, gate);
    }

    // IsLocationLevelValid's choice of gate level, capital lookup included.
    unsigned GateFor(unsigned own, unsigned groupGate, bool useGroupGate, bool friendlyCapital)
    {
        bool groupGateOn = gtg::GroupFloorLower(useGroupGate, own, groupGate);
        if (groupGateOn && friendlyCapital)
            groupGateOn = false;
        return gtg::EffectiveLevel(own, groupGate, groupGateOn);
    }
}

int main()
{
    // ---- P2 contract: the RouteSafety snapshot ----
    CHECK(gtg::AreaGateLevel(11, true, 6) == 6);              // open world, group floor 6
    CHECK(gtg::AreaGateLevel(11, false, 6) == 11);            // instance / BG / dead / player-led: own
    CHECK(gtg::AreaGateLevel(11, true, 0) == 11);
    CHECK(gtg::AreaGateLevel(6, true, 11) == 6);              // never above own

    // ---- Effective level ----
    CHECK(gtg::EffectiveLevel(11, 6, true) == 6);
    CHECK(gtg::EffectiveLevel(11, 6, false) == 11);            // escape search: own level
    CHECK(gtg::EffectiveLevel(11, 0, true) == 11);
    CHECK(gtg::EffectiveLevel(6, 11, true) == 6);
    CHECK(!gtg::GroupFloorLower(true, 11, 11));
    CHECK(!gtg::GroupFloorLower(false, 11, 6));
    CHECK(gtg::GroupFloorLower(true, 11, 6));

    // ---- Leader picks a trip valid for the whole group ----
    unsigned const leaderGate = GateFor(11, gtg::AreaGateLevel(11, true, 6), true, false);
    CHECK(leaderGate == 6);
    CHECK(!QuestAreaAllowed(35, leaderGate));                  // Grom'gol 35
    CHECK(ai::IsLevelClearlyTooHigh(35, leaderGate, 5));
    CHECK(QuestAreaAllowed(8, leaderGate));                    // Durotar 8
    CHECK(!ai::IsLevelClearlyTooHigh(15, 11, 5));
    CHECK(ai::IsLevelClearlyTooHigh(15, leaderGate, 5));
    CHECK(GateFor(11, 6, true, true) == 11);                   // friendly capital: own level
    CHECK(GateFor(11, 6, false, false) == 11);                 // escape: own level
    // Instance (review P2-2): level 60 with a level 20 member, instance quest
    // point 40 (+10 dungeon offset handled by the gate itself): the contract is
    // inactive in an instance, so the own level decides, as before the fix.
    CHECK(gtg::AreaGateLevel(60, false, 20) == 60);
    CHECK(LevelValidAt(40, 60, gtg::AreaGateLevel(60, false, 20), true));
    CHECK(!LevelValidAt(40, 60, gtg::AreaGateLevel(60, true, 20), true)); // open world floor would refuse

    // ---- P2-3: which adoptions are re-judged ----
    CHECK(gtg::AdoptionCheckApplies(false, true, true, 11, 11));    // group copy, even without floor
    CHECK(gtg::AdoptionCheckApplies(false, true, false, 11, 6));    // async result / resume under a floor
    CHECK(!gtg::AdoptionCheckApplies(false, true, false, 11, 11));  // solo or equal group: unchanged
    CHECK(!gtg::AdoptionCheckApplies(true, true, true, 11, 6));     // forced
    CHECK(!gtg::AdoptionCheckApplies(false, false, true, 11, 6));   // player-led / instance / BG

    // ---- P2-1: escape identical in search and adoption ----
    Grid grid; Cfg cfg;
    Ctx ctx; ctx.active = true; ctx.escapeOnly = true; ctx.level = 6;
    // Centre in danger (x 1200): escape. Centre safe: no escape even if escapeOnly.
    CHECK(gtg::EscapeSearch(grid, ctx, cfg, 0, 1200.f, 0.f));
    CHECK(!gtg::EscapeSearch(grid, ctx, cfg, 0, 100.f, 0.f));
    Ctx calm = ctx; calm.escapeOnly = false;
    CHECK(!gtg::EscapeSearch(grid, calm, cfg, 0, 1200.f, 0.f));
    CHECK(gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 500.f, 0.f));
    CHECK(!gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 1500.f, 0.f));  // in danger
    CHECK(!gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 1, 500.f, 0.f));   // other map

    // Review scenario: level 11, group floor 6, safe escape destination with
    // area level 15. The search (level gate with useGroupGate = !escaping)
    // accepts it; the adoption verdict must accept it too.
    bool const escaping = gtg::EscapeSearch(grid, ctx, cfg, 0, 1200.f, 0.f);
    bool const searchAccepts = LevelValidAt(15, 11, 6, !escaping) &&
        gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 500.f, 0.f);
    bool lastUseGroupGate = true;
    bool const adoptAccepts = gtg::DestinationAdoptable(escaping,
        [&](bool useGroupGate) { lastUseGroupGate = useGroupGate; return LevelValidAt(15, 11, 6, useGroupGate); },
        gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 500.f, 0.f));
    CHECK(searchAccepts);
    CHECK(adoptAccepts == searchAccepts);
    CHECK(!lastUseGroupGate);                                     // own level, like the search
    // The same point outside an escape: both refuse at the group floor.
    bool const calmSearch = LevelValidAt(15, 11, 6, true);
    bool const calmAdopt = gtg::DestinationAdoptable(false,
        [&](bool useGroupGate) { return LevelValidAt(15, 11, 6, useGroupGate); }, false);
    CHECK(!calmSearch && calmAdopt == calmSearch);
    // An escape destination in danger is refused by both.
    CHECK(!gtg::DestinationAdoptable(true, [&](bool) { return true; },
        gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 1500.f, 0.f)));
    // Outside an escape the escape destination rule is not applied.
    CHECK(gtg::DestinationAdoptable(false, [&](bool) { return true; }, false));

    // ---- P3-1: creature work points use the same escape-aware level gate ----
    // SelectCreatureWorkPoint's level check, modelled: the first point (nearest
    // first) whose area passes IsLocationLevelValid with the given useGroupGate.
    {
        struct Point { int areaLevel; };
        std::vector<Point> const points = { { 15 }, { 35 } };   // nearest: safe escape point, area 15
        auto selectWorkPoint = [&](bool useGroupGate) -> int
        {
            for (size_t i = 0; i < points.size(); ++i)
                if (LevelValidAt(points[i].areaLevel, 11, 6, useGroupGate))
                    return int(i);
            return -1;
        };
        bool const escape = gtg::EscapeSearch(grid, ctx, cfg, 0, 1200.f, 0.f);
        CHECK(escape);
        // Search and adoption accept the level 15 point in this escape ...
        CHECK(LevelValidAt(15, 11, 6, gtg::UseGroupGate(escape)));
        CHECK(gtg::DestinationAdoptable(escape, [&](bool g) { return LevelValidAt(15, 11, 6, g); }, true));
        // ... and so does the creature work selection, for resume and for
        // creatureRefresh alike (both pass UseGroupGate(escape)).
        int const resumePick = selectWorkPoint(gtg::UseGroupGate(escape));
        int const refreshPick = selectWorkPoint(gtg::UseGroupGate(escape));
        CHECK(resumePick == 0 && refreshPick == 0);
        // Counterexample (the reviewed fault): the old default useGroupGate=true
        // refused the same point during the escape.
        CHECK(selectWorkPoint(true) == -1);
        // Outside an escape the group floor still applies to work points.
        CHECK(selectWorkPoint(gtg::UseGroupGate(false)) == -1);
    }

    // ---- P3-2: group copy destination safety outside an escape ----
    {
        Ctx copyCtx; copyCtx.active = true; copyCtx.escapeOnly = false; copyCtx.level = 6;
        // A dangerous destination (x 1500 on map 0) with a valid area level (8).
        bool const levelOk = LevelValidAt(8, 11, 6, true);
        CHECK(levelOk);
        bool const dangerSafe = gtg::CopyDestinationSafe(grid, copyCtx, cfg, 0, 1500.f, 0.f);
        CHECK(!dangerSafe);
        auto level8 = [&](bool g) { return LevelValidAt(8, 11, 6, g); };
        // Group copy outside escape: refused, as before P2.
        CHECK(!gtg::DestinationAdoptable(false, level8, false, true, dangerSafe));
        // Same destination when safe: accepted.
        CHECK(gtg::DestinationAdoptable(false, level8, false, true, gtg::CopyDestinationSafe(grid, copyCtx, cfg, 0, 500.f, 0.f)));
        // Not a group copy (async result / resume): the check does not apply (unchanged).
        CHECK(gtg::DestinationAdoptable(false, level8, false, false, dangerSafe));
        // Inactive context (player-led, instance, BG): no danger verdict.
        Ctx off = copyCtx; off.active = false;
        CHECK(gtg::CopyDestinationSafe(grid, off, cfg, 0, 1500.f, 0.f));
        // In an escape the escape destination rule decides (P2 kept): a
        // dangerous destination is refused, a safe one accepted.
        CHECK(!gtg::DestinationAdoptable(true, level8, gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 1500.f, 0.f), true, true));
        CHECK(gtg::DestinationAdoptable(true, level8, gtg::EscapeDestinationAllowed(grid, ctx, cfg, 0, 0, 500.f, 0.f), true, false));
    }

    // ---- Zone level fallback (ZONE_LEVEL_FALLBACK_FIX_20261119) ----
    // A sub-area without its own level resolves to the first ancestor zone
    // with a level. Real rows: Battle Ring (2177, 0) in Stranglethorn (33,
    // 0, sub-areas Grom'gol 35 / Booty Bay 42); Orgrimmar 10; a custom zone
    // without any level in its chain stays unknown (-1).
    std::vector<al::AreaRecord> records = {
        { 33, 0, 0 }, { 117, 33, 35 }, { 35, 33, 42 }, { 2177, 33, 0 },
        { 1637, 0, 10 },
        { 4016, 0, 0 }, { 5085, 4016, 0 },
    };
    std::unordered_map<uint32_t, int32_t> stored;
    al::AreaLevelResolver resolver(records, stored);
    resolver.AreasNeedingCreatureLevel();
    std::unordered_map<uint32_t, int32_t> creatures;
    auto levels = resolver.Resolve(creatures);
    CHECK(levels[117] == 35);
    CHECK(levels[35] == 42);
    CHECK(levels[33] == (35 + 42) / 2);                 // zone from its sub-areas
    CHECK(levels[2177] == levels[33]);                  // sub-area 0 -> parent zone level
    CHECK(levels[1637] == 10);                          // capital keeps its own level
    CHECK(levels[4016] == al::AreaUnknown);             // custom zone, nothing in the chain
    CHECK(levels[5085] == al::AreaUnknown);             // ... and its sub-area: old behaviour
    CHECK(QuestAreaAllowed(levels[5085], 6));           // unknown stays allowed for quests
    CHECK(!ai::IsLevelClearlyTooHigh(levels[5085], 6, 5));
    CHECK(!QuestAreaAllowed(levels[2177], 6));          // the arena sub-area is now judged as Stranglethorn

    // Areas missing from the resolved table (runtime lookup).
    CHECK(al::FallbackLevel(true, 0, 39) == 39);
    CHECK(al::FallbackLevel(true, 0, 0) == al::AreaUnknown);
    CHECK(al::FallbackLevel(true, 12, 39) == 12);
    CHECK(al::FallbackLevel(false, 0, 39) == al::AreaMissing);

    std::cout << "GroupFollowerTravelGuardTest passed\n";
    return 0;
}
