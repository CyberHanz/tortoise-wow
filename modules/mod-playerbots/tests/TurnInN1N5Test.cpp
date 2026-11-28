// TURNIN_RELIABLE_N1_20261025 / TURNIN_BACKOFF_N2_20261025 /
// ISLAND_EXIT_TAXI_N3_20261025 / STALE_TURNIN_LEVEL_N4_20261025 /
// AREA_LEVEL_N5_20261025: standalone tests for the pure rules. Numbers below
// are TEST DATA from the live world/character database (quests 41169/41185,
// Sparkwater Port taxi node 117, navmesh height 5.86); the code has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/TurnInN1N5Test.cpp
#include "playerbot/TurnInReliable.h"
#include "playerbot/QuestTravelRecovery.h"
#include "playerbot/QuestReturnPolicy.h"
#include "playerbot/GossipTaxiRoutes.h"
#include "playerbot/QuestAcceptLevel.h"
#include "playerbot/TravelLevelGuard.h"
#include <cmath>
#include <cstdio>
#include <cstdint>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;

int main()
{
    // ---- N1: hand-in at the rpg target is not lost to rpg randomness
    {
        using namespace organic_turnin;
        CHECK(EndQuestMultiplier(true, 0, 0.8f) == 1.0f);
        CHECK(EndQuestMultiplier(true, MAX_KEEP - 1, 0.8f) == 1.0f);
        CHECK(EndQuestMultiplier(true, MAX_KEEP, 0.8f) == 0.8f);      // bounded
        CHECK(EndQuestMultiplier(false, 0, 0.9f) == 0.9f);            // RNDBOT unchanged
        // 1.090 * 1.0 beats every idle rpg action (1.001 .. 1.003) at any roll
        CHECK(1.090f * EndQuestMultiplier(true, 0, 0.8f) > 1.003f * 1.0f);
        // the old worst case lost: 1.090 * 0.8 < 1.001 * 0.9
        CHECK(1.090f * 0.8f < 1.001f * 0.9f);

        CHECK(!AllowCancelRoll(true, true, 0));
        CHECK(AllowCancelRoll(true, false, 0));                        // nothing to hand in: old roll
        CHECK(AllowCancelRoll(true, true, MAX_KEEP));                  // too many failures: old roll
        CHECK(AllowCancelRoll(false, true, 0));                        // RNDBOT unchanged

        CHECK(!AllowIgnoreOnCancel(true, true, 0));
        CHECK(AllowIgnoreOnCancel(true, false, 0));
        CHECK(AllowIgnoreOnCancel(false, true, 0));
        CHECK(AllowIgnoreOnCancel(true, true, MAX_KEEP));

        CHECK(NextFailures(0, false) == 1);
        CHECK(NextFailures(3, true) == 0);
        CHECK(NextFailures(MAX_KEEP, false) == MAX_KEEP);              // saturates
        std::int32_t f = 0;
        for (int i = 0; i < 20; ++i) f = NextFailures(f, false);
        CHECK(f == MAX_KEEP && !KeepActive(f));
        CHECK(KeepActive(NextFailures(f, true)));
    }

    // ---- N2: missed hand-ins back off, objectives are not pushed out
    {
        using namespace quest_travel_recovery;
        CHECK(IsTakerMiss(true, true, false, true, false, true));
        CHECK(!IsTakerMiss(false, true, false, true, false, true));    // not organic
        CHECK(!IsTakerMiss(true, false, false, true, false, true));    // not a taker trip
        CHECK(!IsTakerMiss(true, true, true, true, false, true));      // same destination
        CHECK(!IsTakerMiss(true, true, false, false, false, true));    // quest no longer complete
        CHECK(!IsTakerMiss(true, true, false, true, true, true));      // handed in
        CHECK(!IsTakerMiss(true, true, false, true, false, false));    // still travelling

        Settings const s = TakerMissSettings();
        CHECK(s.failuresBeforeSuppress == 1);
        Memory m;
        Key const k{ 41169, 1234, Kind::Taker };
        std::uint32_t const t0 = 1000;
        CHECK(m.Note(k, Failure::Stalled, t0, s) == 5u * 60u * 1000u);
        CHECK(m.IsSuppressed(k, t0 + 1));
        CHECK(m.AnySuppressed(41169, Kind::Taker, t0 + 1));
        CHECK(!m.AnySuppressed(41169, Kind::Objective, t0 + 1));
        CHECK(!m.IsSuppressed(k, t0 + 5u * 60u * 1000u + 1));
        std::uint32_t t = t0 + 5u * 60u * 1000u + 2;
        CHECK(m.Note(k, Failure::Stalled, t, s) == 10u * 60u * 1000u); // doubles
        CHECK(m.Suppressions(k) == 2);
        std::uint32_t last = 0;
        for (int i = 0; i < 10; ++i) { t += 61u * 60u * 1000u; last = m.Note(k, Failure::Stalled, t, s); }
        CHECK(last == 60u * 60u * 1000u);                               // capped at 60 min
        // forgotten after 2 h idle
        Memory m2;
        m2.Note(k, Failure::Stalled, t0, s);
        m2.Note(Key{ 1, 1, Kind::Taker }, Failure::Stalled, t0 + 3u * 60u * 60u * 1000u, s);
        CHECK(m2.Suppressions(k) == 0);

        CHECK(!PreferObjectiveOverTaker(false, 900.0f, 50.0f, true));   // RNDBOT unchanged
        CHECK(!PreferObjectiveOverTaker(true, 900.0f, -1.0f, true));    // no objective
        CHECK(PreferObjectiveOverTaker(true, 120.0f, 80.0f, true));     // missed + nearer
        CHECK(!PreferObjectiveOverTaker(true, 80.0f, 120.0f, true));    // missed but farther
        CHECK(!PreferObjectiveOverTaker(true, 120.0f, 30.0f, false));   // near taker stays first
        CHECK(PreferObjectiveOverTaker(true, 900.0f, 250.0f, false));   // far taker, objective < 1/3
        CHECK(!PreferObjectiveOverTaker(true, 900.0f, 300.0f, false));  // exactly 1/3: taker
        CHECK(!PreferObjectiveOverTaker(true, 400.0f, 10.0f, false));   // not far
    }

    // ---- N3: runtime gossip node on the surface, still matching its taxi node
    {
        using namespace gossip_taxi;
        float const dbcZ = 19.91f, ground = 5.86f;                     // Sparkwater Port
        CHECK(SnapNodeZ(dbcZ, ground, INVALID_SURFACE * 2) == ground);
        CHECK(std::fabs(dbcZ - SnapNodeZ(dbcZ, ground, -200000.0f)) <= NODE_MATCH_RANGE);
        CHECK(SnapNodeZ(52.11f, 51.0f, -200000.0f) == 52.11f);          // on the ground already
        CHECK(SnapNodeZ(50.0f, 30.0f, -200000.0f) == 50.0f);            // too far down: would lose the match
        CHECK(SnapNodeZ(20.0f, -200000.0f, -200000.0f) == 20.0f);       // no height known
        CHECK(SnapNodeZ(20.0f, 2.0f, 8.0f) == 8.0f);                    // water above the ground
        CHECK(SnapNodeZ(20.0f, 25.0f, -200000.0f) == 20.0f);            // surface above: keep
        CHECK(SnapNodeZ(20.0f, NAN, -200000.0f) == 20.0f);
        CHECK(SNAP_MAX_DROP < NODE_MATCH_RANGE);
        // SPARKWATER_WALK_N3B_20261025: runtime walk links removed; diagnostics range only.
        CHECK(DIAG_NEAREST_RANGE > 51.3f);                              // Deadeye Shore node 51.3 yd away
    }

    // ---- N4: overdue hand-in below quest level 10 from +2
    {
        using namespace quest_return;
        CHECK(!OverdueTurnIn(6, 5));
        CHECK(OverdueTurnIn(7, 5));                                     // 41169 (QL 5) from level 7
        CHECK(OverdueTurnIn(10, 8));
        CHECK(!OverdueTurnIn(9, 8));                                    // QL 8: 8+2=10 > 9 -> not overdue
        CHECK(!OverdueTurnIn(13, 10));                                  // QL 10: M5 rule +4
        CHECK(OverdueTurnIn(14, 10));
        CHECK(OverdueTurnIn(12, 8));
        CHECK(!OverdueTurnIn(60, 0));                                   // scaling quest
        CHECK(!OverdueTurnIn(60, 0xFFFFFFFFu));                          // -1 stored as uint32
        // M5 rule itself is unchanged
        CHECK(StaleTurnIn(12, 8));
        CHECK(!StaleTurnIn(11, 8));
    }

    // ---- N5: 41185 (QL 8, creatures 8-10, area level 5)
    {
        using namespace quest_accept_level;
        CHECK(!ObjectiveQuestLevelAllowed(8, 6));
        CHECK(ObjectiveQuestLevelAllowed(8, 7));
        CHECK(ObjectiveCreatureLevelAllowed(10, 7));
        CHECK(ObjectiveCreatureLevelAllowed(9, 5));
        CHECK(!ObjectiveCreatureLevelAllowed(10, 5));
        CHECK(!IsLevelClearlyTooHigh(5, 4, 5));     // area level 5 never blocks
        CHECK(!IsLevelClearlyTooHigh(10, 5, 5));    // mob-grid fallback from level 5
        CHECK(IsLevelClearlyTooHigh(10, 4, 5));
    }

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
