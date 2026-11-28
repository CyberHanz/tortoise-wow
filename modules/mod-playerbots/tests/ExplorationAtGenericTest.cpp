// EXPLORATION_AT_GENERIC_20261106
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/ExplorationAtGenericTest.cpp -o /tmp/ExplorationAtGenericTest && /tmp/ExplorationAtGenericTest
// Test data are live DBC/navmesh samples; production code has no quest-id list.
#include "playerbot/ExplorationAtGeneric.h"
#include "playerbot/ExplorationQuestTravel.h"
#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::exploration_at;
namespace eqt = ai::exploration_quest_travel;

static Volume Sphere(std::uint32_t map, float x, float y, float z, float r)
{
    Volume v; v.mapId = map; v.x = x; v.y = y; v.z = z; v.radius = r; return v;
}

static float Dist(Volume const& v, Point p)
{
    return std::sqrt((p.x - v.x) * (p.x - v.x) + (p.y - v.y) * (p.y - v.y) + (p.z - v.z) * (p.z - v.z));
}

int main()
{
    // ---- volume: sphere (AT 97 Frostmane Hold, radius 15) ----
    Volume const at97 = Sphere(0, -5660.33f, 755.299f, 389.605f, 15.f);
    CHECK(InVolume(at97, 0, -5660.3f, 755.3f, 389.8f, 0.f));
    CHECK(InVolume(at97, 0, -5660.3f + 14.5f, 755.3f, 389.6f, 0.f));
    CHECK(!InVolume(at97, 0, -5660.3f + 18.f, 755.3f, 389.6f, 0.f));
    CHECK(InVolume(at97, 0, -5660.3f + 18.f, 755.3f, 389.6f, kCoreAcceptDelta)); // core +5
    CHECK(!InVolume(at97, 0, -5660.3f + 21.f, 755.3f, 389.6f, kCoreAcceptDelta));
    CHECK(!InVolume(at97, 1, -5660.3f, 755.3f, 389.6f, kCoreAcceptDelta));      // other map
    // Bots seen 124-280 yd away (live 2026-11-06) are outside.
    CHECK(!InVolume(at97, 0, -5537.07f, 537.82f, 390.81f, kCoreAcceptDelta));

    // ---- volume: rotated box ----
    Volume box; box.mapId = 1; box.x = 100.f; box.y = 100.f; box.z = 10.f;
    box.boxX = 20.f; box.boxY = 4.f; box.boxZ = 6.f; box.boxOrientation = float(M_PI / 2);
    // Rotated 90 degrees: the long side now runs along y.
    CHECK(InVolume(box, 1, 100.f, 108.f, 10.f, 0.f));
    CHECK(!InVolume(box, 1, 108.f, 100.f, 10.f, 0.f));
    CHECK(!InVolume(box, 1, 100.f, 100.f, 14.f, 0.f));
    float h = 0.f, vert = 0.f;
    SearchExtents(box, h, vert);
    CHECK(std::fabs(h - std::sqrt(20.f * 20.f + 4.f * 4.f) / 2.f) < 0.01f);
    CHECK(std::fabs(vert - 3.f) < 0.01f);
    SearchExtents(at97, h, vert);
    CHECK(h == 15.f && vert == 15.f);

    // ---- unreachable centres (navmesh probe on data-7272-ge-20261015) ----
    // 437/173 The Dead Fields: centre 43.5 yd under the ground, radius 90.
    Volume const at173 = Sphere(0, 1058.1f, 1554.7f, -15.0f, 90.f);
    Point const ground173{ 1058.1f, 1554.7f, 28.5f };
    Point const p173 = ChooseApproachPoint(at173, true, ground173);
    CHECK(p173.z == ground173.z);
    CHECK(Dist(at173, p173) > 5.f);                    // old <= 5 yd arrival: impossible
    CHECK(ArrivedInVolume(at173, 0, p173.x, p173.y, p173.z)); // new volume arrival: reached
    // Synthetic: a walkable candidate 16.2 yd from the centre of a radius-20 volume
    // (1149/246 geometry; on the live mesh only steep polygons lie inside it).
    Volume const at246 = Sphere(1, -4932.5f, -1596.1f, 84.8f, 20.f);
    Point const p246 = ChooseApproachPoint(at246, true, Point{ -4916.5f, -1596.1f, 87.4f });
    CHECK(p246.x == -4916.5f);
    CHECK(ArrivedInVolume(at246, 1, p246.x, p246.y, p246.z));
    // 1448/362: 7.4 yd vertical, radius 150.
    Volume const at362 = Sphere(0, -10429.4f, -3828.8f, -31.6f, 150.f);
    CHECK(ArrivedInVolume(at362, 0, -10429.4f, -3828.8f, -24.2f));
    // Candidate outside the real volume (tiny trigger): keep the centre.
    Volume const small = Sphere(0, 683.8f, -912.1f, 174.5f, 5.f);
    Point const pSmall = ChooseApproachPoint(small, true, Point{ 683.8f, -905.0f, 174.5f });
    CHECK(pSmall.x == small.x && pSmall.y == small.y && pSmall.z == small.z);
    // Lookup failed (tile not loaded): centre.
    Point const pNone = ChooseApproachPoint(at173, false, ground173);
    CHECK(pNone.z == at173.z);
    // Centre on the mesh (AT 97): the candidate is the centre itself.
    Point const p97 = ChooseApproachPoint(at97, true, Point{ -5660.3f, 755.3f, 389.8f });
    CHECK(ArrivedInVolume(at97, 0, p97.x, p97.y, p97.z));

    // ---- trigger index ----
    std::vector<TriggerRow> rows;
    rows.push_back({ 97, 287, false, false });
    rows.push_back({ 88, 62, false, false });
    rows.push_back({ 197, 62, false, false });
    rows.push_back({ 2175, 9999, true, false }); // teleport trigger with a quest row: never relayed
    rows.push_back({ 4000, 9998, false, true }); // bg entrance: never relayed
    rows.push_back({ 0, 1, false, false });
    std::uint32_t excluded = 0;
    TriggerIndex const index = BuildTriggerIndex(rows, &excluded);
    CHECK(excluded == 2);
    CHECK(index.count(287) == 1 && index.at(287).size() == 1 && index.at(287)[0] == 97);
    CHECK(index.count(62) == 1 && index.at(62).size() == 2); // multi-trigger quest
    CHECK(index.count(9999) == 0);
    CHECK(index.count(9998) == 0);

    // ---- candidates / no double credit ----
    QuestRow pure{ true, true, false };      // pure explore, open
    QuestRow explored{ true, true, true };   // already explored: never again
    QuestRow complete{ true, false, true };  // COMPLETE
    QuestRow notInLog{ false, true, false };
    CHECK(IsCandidate(pure));
    CHECK(!IsCandidate(explored));
    CHECK(!IsCandidate(complete));
    CHECK(!IsCandidate(notInLog));
    BotPhysical ok;
    CHECK(CanRelayNow(ok));
    BotPhysical dead; dead.alive = false; CHECK(!CanRelayNow(dead));
    BotPhysical taxi; taxi.taxiFlying = true; CHECK(!CanRelayNow(taxi));
    BotPhysical tele; tele.teleporting = true; CHECK(!CanRelayNow(tele));
    BotPhysical bg; bg.inBattleground = true; CHECK(!CanRelayNow(bg));

    // ---- StillShort (pure explore / mixed / kill) ----
    // Pure explore quest: no counts, explore open.
    CHECK(ObjectiveStillShort(true, eqt::NeedsExploreObjective(true, true, false), 0, 0));
    // Mixed quest 287, 5/5 kills, explore open: the AT objective is still short.
    CHECK(ObjectiveStillShort(true, eqt::NeedsExploreObjective(true, true, false), 5, 5));
    // Mixed quest, explored: done.
    CHECK(!ObjectiveStillShort(true, eqt::NeedsExploreObjective(true, true, true), 5, 3));
    // Kill destination of the same quest: counts only (unchanged behaviour).
    CHECK(!ObjectiveStillShort(false, true, 5, 5));
    CHECK(ObjectiveStillShort(false, true, 5, 3));
    CHECK(!ObjectiveStillShort(false, false, 0, 0));

    // ---- credit throttle ----
    CreditState s;
    CHECK(RefreshDue(s, 5000));
    CHECK(!CheckDue(s, 5000, 0, 0.f, 0.f, 0.f)); // no candidates: nothing to do
    s.candidates.push_back(97);
    s.lastRefreshMs = 5000;
    CHECK(!RefreshDue(s, 5000 + kCandidateRefreshMs - 1));
    CHECK(RefreshDue(s, 5000 + kCandidateRefreshMs));
    CHECK(CheckDue(s, 5000, 0, 10.f, 10.f, 10.f));  // rebuilt list: checked at once
    NoteCheck(s, 5000, 0, 10.f, 10.f, 10.f);
    CHECK(!CheckDue(s, 5500, 0, 30.f, 10.f, 10.f)); // inside the interval
    CHECK(!CheckDue(s, 6200, 0, 10.5f, 10.f, 10.f)); // not moved 1 yd
    CHECK(CheckDue(s, 6200, 0, 11.5f, 10.f, 10.f));  // moved
    CHECK(CheckDue(s, 6200, 1, 10.f, 10.f, 10.f));   // map change
    s.candidatesDirty = true;
    CHECK(CheckDue(s, 6200, 0, 10.f, 10.f, 10.f));   // dirty list
    // getMSTime wrap: elapsed stays correct.
    CHECK(Elapsed(100u, 0xFFFFFF00u) == 356u);
    // Refire window.
    NoteFired(s, 97, 7000);
    CHECK(RefireBlocked(s, 97, 7000 + kRefireWindowMs - 1));
    CHECK(!RefireBlocked(s, 97, 7000 + kRefireWindowMs));
    CHECK(!RefireBlocked(s, 88, 7001));
    NoteFired(s, 88, 7001);
    CHECK(RefireBlocked(s, 97, 8000));
    CHECK(RefireBlocked(s, 88, 8000));
    CHECK(!RefireBlocked(s, 97, 7000 + kRefireWindowMs));
    CHECK(RefireBlocked(s, 88, 7000 + kRefireWindowMs));
    CreditState wrap;
    NoteFired(wrap, 97, 0);
    CHECK(RefireBlocked(wrap, 97, 1));

    // ---- travel pause ----
    CHECK(PausesInEngine(false));  // combat / dead / reaction
    CHECK(!PausesInEngine(true));  // non-combat
    CHECK(PauseApplies(true, true));
    CHECK(!PauseApplies(false, true)); // READY / WORK / COOLDOWN: native
    CHECK(!PauseApplies(true, false)); // RNDBOT / real-player group / forced: native
    CHECK(PauseCredit(30000, 0) == 30000);
    CHECK(PauseCredit(30000, kMaxTravelPauseMs - 1000) == 1000);
    CHECK(PauseCredit(30000, kMaxTravelPauseMs) == 0);
    // Budget simulation: 194 yd trip budget 58.6 s (live Datykley). 40 s
    // walk, 120 s combat (paused), then the remaining 18.6 s are still there.
    {
        std::int64_t const budget = 58600;
        std::int64_t startTime = 0, now = 0, paused = 0;
        now += 40000;                                // walking
        std::uint32_t const slice = 120000;          // combat
        std::uint32_t const credit = PauseCredit(slice, std::uint32_t(paused));
        now += slice; startTime += credit; paused += credit;
        std::int64_t const left = budget - (now - startTime);
        CHECK(left == 18600);
        // Native (no pause): the trip had expired during the fight.
        CHECK(budget - now < 0);
    }

    if (failures)
    {
        std::printf("FAILED %d\n", failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
