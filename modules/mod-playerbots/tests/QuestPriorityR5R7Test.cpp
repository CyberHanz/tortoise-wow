// Standalone contract for the R5-R7 rules in OrganicQuestCycle.h
// (testbot-quest-progress-audit-20261024.md): QUEST_PRIORITY_R5_20261024,
// QUEST_RPG_FOCUS_R6_20261024, QUEST_CITY_GATE_R7_20261024.
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestPriorityR5R7Test.cpp -o QuestPriorityR5R7Test
#include "playerbot/OrganicQuestCycle.h"

#include <cstdio>
#include <initializer_list>

using namespace ai::organic_quest;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    // ---- R5 QUEST_PRIORITY_R5_20261024 ----
    // Not organic (RNDBOT, group copy, forced, real master): never skipped.
    for (RefreshKind kind : { RefreshKind::Keep, RefreshKind::Grind, RefreshKind::Pastime })
    {
        CHECK(!SkipTargetRefresh(false, kind, false));
        CHECK(!SkipTargetRefresh(false, kind, true));
    }
    // Organic grind (money grind included) never refreshes itself.
    CHECK(SkipTargetRefresh(true, RefreshKind::Grind, false));
    CHECK(SkipTargetRefresh(true, RefreshKind::Grind, true));
    // Pastime only yields to a waiting hand-in.
    CHECK(SkipTargetRefresh(true, RefreshKind::Pastime, true));
    CHECK(!SkipTargetRefresh(true, RefreshKind::Pastime, false));
    // Quest steps and real needs (repair, vendor, AH, trainer, mail) keep their refresh.
    CHECK(!SkipTargetRefresh(true, RefreshKind::Keep, true));
    CHECK(!SkipTargetRefresh(true, RefreshKind::Keep, false));

    // ---- R6 QUEST_RPG_FOCUS_R6_20261024 ----
    CHECK(RpgTargetAllowedInObjectiveWork(false, false, false));  // not in organic objective WORK: unchanged
    CHECK(RpgTargetAllowedInObjectiveWork(true, true, false));    // own travel target
    CHECK(RpgTargetAllowedInObjectiveWork(true, false, true));    // quest giver/taker, quest item, repair, sell
    CHECK(!RpgTargetAllowedInObjectiveWork(true, false, false));  // side rpg waits

    CHECK(QuestRpgDelayMs(false, 10000) == 10000);                // RNDBOT / group leader / real master
    CHECK(QuestRpgDelayMs(true, 10000) == 2000);                  // organic solo: RpgDelay / 5
    CHECK(QuestRpgDelayMs(true, 3000) == 600);                    // code default RpgDelay
    CHECK(QuestRpgDelayMs(true, 0) == 0);

    // ---- R7 QUEST_CITY_GATE_R7_20261024 ----
    CHECK(AllowCityTrip(false, 6, true, true));                   // RNDBOT: old rules only
    CHECK(!AllowCityTrip(true, ORGANIC_CITY_MIN_LEVEL - 1, false, false));
    CHECK(AllowCityTrip(true, ORGANIC_CITY_MIN_LEVEL, false, false));
    CHECK(AllowCityTrip(true, 60, false, false));
    CHECK(!AllowCityTrip(true, 60, true, false));                 // hand-in waiting
    CHECK(!AllowCityTrip(true, 60, false, true));                 // open objective in the log
    CHECK(ORGANIC_CITY_MIN_LEVEL == 20u);

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
