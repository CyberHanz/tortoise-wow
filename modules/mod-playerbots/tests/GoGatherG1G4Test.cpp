// Standalone contract for the GO/gather quest repairs G1-G4 (OrganicQuestCycle.h):
//   GO_DRY_VISIT_G1_20261024, GO_REQ_ITEM_G2_20261024,
//   GO_SAME_OBJECTIVE_G3_20261024, GO_WORK_FOCUS_G4_20261024.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/GoGatherG1G4Test.cpp -o GoGatherG1G4Test
// The wiring into TravelMgr / actions is checked by tests/GoGatherG1G4WiringTest.js.
#include <cstdint>
// QuestGoTravel.h uses the core integer names.
typedef std::uint32_t uint32;
typedef std::int32_t int32;
typedef std::int64_t int64;
#include "playerbot/OrganicQuestCycle.h"
#include "playerbot/QuestGoTravel.h"
#include "playerbot/TravelWorkRecovery.h"

#include <cstdio>

using namespace ai;
using namespace ai::organic_quest;
namespace twr = ai::travel_work_recovery;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } else std::printf("PASS %s\n", #c); } while (0)

// Same composition as TravelTarget::NoteWorkEnd for a quest gameobject WORK
// (Timeout / Inactive, objective counter unchanged, not group/forced/master).
// Returns true when the dry-visit memory was written.
enum class Outcome { Success, DryRecorded, Ignored };
static Outcome GoWorkEnd(twr::Memory& memory, uint64_t key, uint32_t now, bool organic, twr::WorkEnd end,
    bool objectiveMoved, bool spawnReady, bool gathered, bool interactionActive)
{
    if (!objectiveMoved && end != twr::WorkEnd::Crowded && end != twr::WorkEnd::Gathered)
    {
        bool spawnUnavailable = true;
        if (organic)
            spawnUnavailable = !GoVisitCountsAsDry(true, spawnReady, gathered, interactionActive);
        if (!quest_go_travel::SuppressWholeEntry(true, false, spawnUnavailable))
            return Outcome::Ignored;
        twr::Settings settings;
        if (organic)
        {
            settings.baseSuppressMs = ORGANIC_DRY_BASE_MS;
            settings.maxSuppressMs = ORGANIC_DRY_MAX_MS;
        }
        memory.NoteDryObjectiveVisit(key, now, settings);
        return Outcome::DryRecorded;
    }
    memory.NoteSuccess(key);
    return Outcome::Success;
}

int main()
{
    // ---- G1 GO_DRY_VISIT_G1_20261024 ----
    CHECK(GO_INTERACTION_GRACE_MS == 15000);
    CHECK(!RecentGoInteraction(1000, 0));                         // never interacted
    CHECK(RecentGoInteraction(1000, 1000));
    CHECK(RecentGoInteraction(15999, 1000));
    CHECK(!RecentGoInteraction(16000, 1000));
    CHECK(RecentGoInteraction(5000, 0xFFFFF000u));                // timer wrap
    CHECK(GoVisitCountsAsDry(true, true, false, false));          // ready spawn, nothing gained, nothing running
    CHECK(!GoVisitCountsAsDry(true, false, false, false));        // spawn empty / respawning / in use
    CHECK(!GoVisitCountsAsDry(true, true, true, false));          // gathered something
    CHECK(!GoVisitCountsAsDry(true, true, false, true));          // cast / loot / credit pending
    CHECK(!GoVisitCountsAsDry(false, true, false, false));        // RNDBOT and others: never dry

    // spawnUnavailable flag: old behaviour kept for a down spawn and for every non-organic bot.
    CHECK(!quest_go_travel::SuppressWholeEntry(true, false, true));
    CHECK(quest_go_travel::SuppressWholeEntry(true, false, false));
    CHECK(quest_go_travel::SuppressWholeEntry(true, true, true));  // a route failure stays a failure

    {
        // Successful interactions never become failures or dry visits.
        twr::Memory m; uint64_t const key = 42; uint32_t now = 100000;
        // objective counter moved (credit counted at once)
        CHECK(GoWorkEnd(m, key, now, true, twr::WorkEnd::Timeout, true, true, false, false) == Outcome::Success);
        // gather release
        CHECK(GoWorkEnd(m, key, now, true, twr::WorkEnd::Gathered, false, true, false, false) == Outcome::Success);
        // delayed goober / cast-time credit: work ends right after a cast, credit not yet in
        for (int i = 0; i < 5; ++i)
            CHECK(GoWorkEnd(m, key, now + i * 1000, true, twr::WorkEnd::Timeout, false, true, false,
                RecentGoInteraction(now + i * 1000, now)) == Outcome::Ignored);
        // item count rose (another quest's item from this chest counts too)
        CHECK(GoWorkEnd(m, key, now, true, twr::WorkEnd::Inactive, false, true, true, false) == Outcome::Ignored);
        // spawn looted by someone else / respawning
        CHECK(GoWorkEnd(m, key, now, true, twr::WorkEnd::Timeout, false, false, false, false) == Outcome::Ignored);
        CHECK(!m.IsSuppressed(key, now));
        CHECK(m.Failures(key) == 0);
    }
    {
        // A real dry visit (ready spawn, nothing gained, no use for > grace) twice suppresses, organic times.
        twr::Memory m; uint64_t const key = 7; uint32_t const now = 500000;
        CHECK(GoWorkEnd(m, key, now, true, twr::WorkEnd::Timeout, false, true, false,
            RecentGoInteraction(now, now - GO_INTERACTION_GRACE_MS)) == Outcome::DryRecorded);
        CHECK(!m.IsSuppressed(key, now));                         // one dry visit is not enough
        CHECK(GoWorkEnd(m, key, now + 1000, true, twr::WorkEnd::Timeout, false, true, false, false) == Outcome::DryRecorded);
        CHECK(m.IsSuppressed(key, now + 1000));
        CHECK(m.RemainingMs(key, now + 1000) == ORGANIC_DRY_BASE_MS);
        CHECK(!m.IsSuppressed(key, now + 1000 + ORGANIC_DRY_BASE_MS));
        // a success clears it
        CHECK(GoWorkEnd(m, key, now + 2000, true, twr::WorkEnd::Gathered, false, true, true, false) == Outcome::Success);
        CHECK(!m.IsSuppressed(key, now + 2000));
    }
    {
        // RNDBOT / non-organic: the GO branch never writes the memory (old early return).
        twr::Memory m; uint64_t const key = 9; uint32_t const now = 1000;
        for (int i = 0; i < 4; ++i)
            CHECK(GoWorkEnd(m, key, now + i, false, twr::WorkEnd::Timeout, false, true, false, false) == Outcome::Ignored);
        CHECK(!m.IsSuppressed(key, now + 4));
        CHECK(m.Size() == 0);
    }
    CHECK(!twr::IsFailedWork(twr::WorkEnd::Gathered, false, true)); // Gathered is never a failure
    CHECK(twr::ReleaseGatherWork(true, 3, 4));
    CHECK(!twr::ReleaseGatherWork(true, 4, 4));                    // a credit flag alone does not release

    // ---- G2 GO_REQ_ITEM_G2_20261024 ----
    {
        uint8_t none[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        uint8_t key[8] = { 1, 0, 0, 0, 0, 0, 0, 0 };
        uint8_t twoKeys[8] = { 1, 1, 0, 0, 0, 0, 0, 0 };
        uint8_t keyOrSkill[8] = { 1, 2, 0, 0, 0, 0, 0, 0 };
        uint8_t skill[8] = { 2, 0, 0, 0, 0, 0, 0, 0 };
        CHECK(!LockNeedsKeyItem(none, 8));
        CHECK(LockNeedsKeyItem(key, 8));
        CHECK(LockNeedsKeyItem(twoKeys, 8));
        CHECK(!LockNeedsKeyItem(keyOrSkill, 8));                  // can be opened another way
        CHECK(!LockNeedsKeyItem(skill, 8));
    }
    CHECK(SpellObjectiveOnGameObject(-178090, -178090, 20364));   // GO cast objective (data shape, no id in code)
    CHECK(!SpellObjectiveOnGameObject(-178090, -178091, 20364));  // other gameobject of the quest
    CHECK(!SpellObjectiveOnGameObject(-178090, -178090, 0));      // plain GO use
    CHECK(!SpellObjectiveOnGameObject(10556, 10556, 20364));      // creature objective
    CHECK(RequiredItemsMet(true, true, false, true, false));      // nothing needed
    CHECK(!RequiredItemsMet(true, false, false, true, false));    // key missing
    CHECK(RequiredItemsMet(true, false, true, true, false));
    CHECK(!RequiredItemsMet(true, true, false, false, false));    // quest spell item missing
    CHECK(RequiredItemsMet(true, false, true, false, true));
    CHECK(RequiredItemsMet(false, false, false, false, false));   // RNDBOT unchanged

    // ---- G3 GO_SAME_OBJECTIVE_G3_20261024 ----
    CHECK(KeepGatherObjective(true, true, true));
    CHECK(!KeepGatherObjective(false, true, true));               // RNDBOT: expire + search as before
    CHECK(!KeepGatherObjective(true, false, true));               // objective done
    CHECK(!KeepGatherObjective(true, true, false));               // no ready spawn nearby: old search
    {
        float const maxSq = GATHER_NEXT_SPAWN_RANGE * GATHER_NEXT_SPAWN_RANGE;
        float const d[5] = { 0.f, 2500.f, 900.f, 30000.f, 400.f };   // squared distances
        bool const ready[5] = { false, true, true, true, true };      // spawn 0 just looted
        PointCandidate c[5];
        for (int i = 0; i < 5; ++i) { c[i].sqDistance = d[i]; c[i].usable = d[i] <= maxSq; }
        int32_t pick = -1;
        for (int tries = 0; tries < 5; ++tries)
        {
            int32_t const best = NearestOtherPoint(c, 5);
            if (best < 0) break;
            if (ready[best]) { pick = best; break; }
            c[best].usable = false;
        }
        CHECK(pick == 4);                                          // nearest ready, not the looted one
        CHECK(!c[3].usable);                                       // beyond the range: never chosen
        PointCandidate far[1]; far[0].sqDistance = 30000.f; far[0].usable = far[0].sqDistance <= maxSq;
        CHECK(NearestOtherPoint(far, 1) < 0);                      // none in range -> old search
    }

    // ---- G4 GO_WORK_FOCUS_G4_20261024 ----
    CHECK(ObjectiveWorkWindowMs(true, 60000) == ORGANIC_OBJECTIVE_WORK_MS);  // R2 window reused
    CHECK(!RpgTargetAllowedInObjectiveWork(true, false, false));             // R6 reused
    CHECK(AttackDuringGatherWork(false, false, false, 100.f));               // not organic GO work: unchanged
    CHECK(!AttackDuringGatherWork(true, false, false, 5.f));                 // random mob: no pull
    CHECK(AttackDuringGatherWork(true, true, false, 5.f));                   // it attacks me: fight back
    CHECK(AttackDuringGatherWork(true, false, true, 30.f));                  // quest mob nearby
    CHECK(!AttackDuringGatherWork(true, false, true, 41.f));                 // quest mob too far
    CHECK(!EndGatherWorkOnDownSpawn(true, GO_INTERACTION_GRACE_MS - 1, false));
    CHECK(EndGatherWorkOnDownSpawn(true, GO_INTERACTION_GRACE_MS, false));
    CHECK(!EndGatherWorkOnDownSpawn(true, 60000, true));                     // use/cast/loot running
    CHECK(!EndGatherWorkOnDownSpawn(false, 60000, false));                   // RNDBOT unchanged
    {
        // The early end is a respawn wait: never dry.
        twr::Memory m; uint64_t const key = 11;
        for (int i = 0; i < 3; ++i)
            CHECK(GoWorkEnd(m, key, 1000 + i, true, twr::WorkEnd::Timeout, false, false, false, false) == Outcome::Ignored);
        CHECK(!m.IsSuppressed(key, 1003));
    }

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
