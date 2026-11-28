// Standalone contract for OrganicQuestCycle.h (R1-R4 of testbot-quest-progress-audit-20261024.md).
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/OrganicQuestCycleTest.cpp -o OrganicQuestCycleTest
#include "playerbot/OrganicQuestCycle.h"

#include <cstdio>

using namespace ai::organic_quest;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    // ---- R1 QUEST_STEP_NO_COOLDOWN_20261024 ----
    CHECK(StepSucceeded(StepKind::Giver, true, false, false, false));    // accepted
    CHECK(StepSucceeded(StepKind::Giver, false, true, false, false));    // already rewarded
    CHECK(!StepSucceeded(StepKind::Giver, false, false, false, false));  // giver gone/not accepted
    CHECK(StepSucceeded(StepKind::Taker, false, true, false, false));    // handed in
    CHECK(!StepSucceeded(StepKind::Taker, true, false, true, false));    // still in the log: taker unreachable etc.
    CHECK(StepSucceeded(StepKind::Objective, true, false, true, false)); // quest complete
    CHECK(StepSucceeded(StepKind::Objective, true, false, false, true)); // own counter rose
    CHECK(StepSucceeded(StepKind::Objective, false, false, false, false)); // quest left the log
    CHECK(!StepSucceeded(StepKind::Objective, true, false, false, false)); // nothing happened
    CHECK(!StepSucceeded(StepKind::Other, true, true, true, true));

    CHECK(SkipStepCooldown(true, StepKind::Giver, true));
    CHECK(!SkipStepCooldown(false, StepKind::Giver, true));   // RNDBOT: cooldown unchanged
    CHECK(!SkipStepCooldown(true, StepKind::Taker, false));   // failed step keeps the cooldown
    CHECK(!SkipStepCooldown(true, StepKind::Other, true));    // grind/vendor/rpg unchanged

    // ---- R2 QUEST_OBJECTIVE_WORK_20261024 ----
    CHECK(NoAliveKeepsActive(true, 0));
    CHECK(NoAliveKeepsActive(true, NO_ALIVE_GRACE_MS - 1));
    CHECK(!NoAliveKeepsActive(true, NO_ALIVE_GRACE_MS));
    CHECK(!NoAliveKeepsActive(false, 0));                     // RNDBOT: inactive at once, as before

    CHECK(ObjectiveWorkWindowMs(false, 60000) == 60000);
    CHECK(ObjectiveWorkWindowMs(true, 60000) == ORGANIC_OBJECTIVE_WORK_MS);
    CHECK(ObjectiveWorkWindowMs(true, 300000) == 300000);     // never shorter than the destination's own window

    CHECK(ExpireInsteadOfCooldown(true, true));
    CHECK(!ExpireInsteadOfCooldown(false, true));
    CHECK(!ExpireInsteadOfCooldown(true, false));

    PointCandidate pts[4];
    pts[0].sqDistance = 0.f;   pts[0].usable = true; pts[0].excluded = true;  // current point
    pts[1].sqDistance = 400.f; pts[1].usable = true;
    pts[2].sqDistance = 100.f; pts[2].usable = true; pts[2].excluded = true;  // previous point
    pts[3].sqDistance = 900.f; pts[3].usable = false;                         // other map / too high
    CHECK(NearestOtherPoint(pts, 4) == 1);
    pts[1].usable = false;
    CHECK(NearestOtherPoint(pts, 4) == -1);
    CHECK(NearestOtherPoint(nullptr, 0) == -1);

    // ---- R3 QUEST_DRY_VISIT_20261024 ----
    CHECK(CountsAsDryVisit(false, false));                    // RNDBOT unchanged
    CHECK(CountsAsDryVisit(true, true));
    CHECK(!CountsAsDryVisit(true, false));                    // respawn wait / crowded spot
    CHECK(ORGANIC_DRY_BASE_MS < 10u * 60u * 1000u && ORGANIC_DRY_MAX_MS < 60u * 60u * 1000u);

    // ---- R4 QUEST_MOB_PRIORITY_20261024 ----
    CHECK(PreferQuestTarget(true, true));
    CHECK(!PreferQuestTarget(true, false));
    CHECK(!PreferQuestTarget(false, true));
    CHECK(AttackWhileTravelling(true, true, 39.f));
    CHECK(!AttackWhileTravelling(true, true, 41.f));
    CHECK(!AttackWhileTravelling(true, false, 5.f));
    CHECK(!AttackWhileTravelling(false, true, 5.f));

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
