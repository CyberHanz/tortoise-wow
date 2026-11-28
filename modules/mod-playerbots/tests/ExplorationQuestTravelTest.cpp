// EXPLORATION_QUEST_TRAVEL_FIX_20261106 / FIX2 / NEED_QUEST_OBJECTIVE_SPLIT_20261106
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/ExplorationQuestTravelTest.cpp -o /tmp/ExplorationQuestTravelTest && /tmp/ExplorationQuestTravelTest
#include "playerbot/ExplorationQuestTravel.h"
#include <cstdio>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::exploration_quest_travel;

struct Trig { std::uint32_t id; std::uint32_t quest; float x; float y; };
static Trig const kSample[] = {
    {88, 62, -9843.54f, 127.525f},
    {197, 62, -9796.18f, 157.773f},
    {87, 76, 0, 0},
    {342, 76, 0, 0},
    {97, 287, 0, 0},
    {216, 870, 0, 0},
};

int main()
{
    CHECK(EntryForAreaTrigger(88) == -(1900000000 + 88));
    CHECK(IsAreaTriggerQuestEntry(EntryForAreaTrigger(88)));
    CHECK(AreaTriggerIdFromEntry(EntryForAreaTrigger(197)) == 197);
    CHECK(!IsAreaTriggerQuestEntry(-88));
    CHECK(!IsAreaTriggerQuestEntry(240));
    CHECK(IsAreaTriggerQuestEntry(EntryForAreaTrigger(97)));

    std::unordered_map<std::uint32_t, std::unordered_set<std::int32_t>> byQuest;
    for (auto const& t : kSample)
        byQuest[t.quest].insert(EntryForAreaTrigger(t.id));
    CHECK(byQuest[62].size() == 2);
    CHECK(byQuest[287].count(EntryForAreaTrigger(97)) == 1);

    // FIX2: AT travel raws
    CHECK(!TravelGuidRawIsGameObject(TravelGuidRawForAreaTrigger(88)));
    CHECK(QuestObjectiveSkipsGameObjectReady(EntryForAreaTrigger(88)));
    CHECK(QuestObjectiveSkipsGameObjectReady(240));
    CHECK(!QuestObjectiveSkipsGameObjectReady(-271));

    // NEED_QUEST_OBJECTIVE_SPLIT_20261106 — mixed 287-like
    // Concrete kill row: kills incomplete → need true; kills done → need false
    // even when explore still needed.
    CHECK(ObjectiveHasConcreteReq(false, true));
    CHECK(NeedQuestObjectiveIndex(/*needItems*/false, /*needCreatures*/true, /*needExplore*/true, /*concrete*/true));
    CHECK(!NeedQuestObjectiveIndex(false, false, true, true)); // 5/5 kills, !explored
    CHECK(!NeedQuestObjectiveIndex(false, false, false, true));

    // Explore-only (no concrete req on index): need while !explored
    CHECK(!ObjectiveHasConcreteReq(false, false));
    CHECK(NeedQuestObjectiveIndex(false, false, true, false));
    CHECK(!NeedQuestObjectiveIndex(false, false, false, false));

    // Kill-only (no explore flag ⇒ needExplore false): unchanged
    CHECK(NeedQuestObjectiveIndex(false, true, false, true));
    CHECK(!NeedQuestObjectiveIndex(false, false, false, true));

    // Item objective concrete
    CHECK(NeedQuestObjectiveIndex(true, false, true, true));
    CHECK(!NeedQuestObjectiveIndex(false, false, true, true)); // explore must not keep item row

    // GO-style concrete (creatureOrGo req) not kept alive by explore
    CHECK(!NeedQuestObjectiveIndex(false, false, true, ObjectiveHasConcreteReq(false, true)));

    // AT destination active until explored
    CHECK(AreaTriggerObjectiveDestinationActive(true, true));
    CHECK(!AreaTriggerObjectiveDestinationActive(true, false));
    CHECK(!AreaTriggerObjectiveDestinationActive(false, true));

    // Fetch QuestObjective1 while explore remains
    CHECK(FetchQuestObjective1ForExplore(true));
    CHECK(!FetchQuestObjective1ForExplore(false));

    CHECK(NeedsExploreObjective(true, true, false));
    CHECK(!NeedsExploreObjective(true, true, true));
    CHECK(ShouldFireAreaTrigger(true, true, true));

    if (failures)
    {
        std::printf("FAILED %d\n", failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
