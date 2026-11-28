// QUEST_CHAIN_GUARDS_20261024. Standalone contract for QuestChainGuards.h (P2 and P3).
// g++ -std=c++17 -Wall -Wextra -I modules/mod-playerbots/src modules/mod-playerbots/tests/QuestChainGuardsTest.cpp -o QuestChainGuardsTest
#include "playerbot/QuestChainGuards.h"

#include <cstdio>

using namespace ai::questchain;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static QuestItemRefs CollectQuest(uint32_t itemId, uint32_t count)
{
    QuestItemRefs q;
    q.reqItemId[0] = itemId;
    q.reqItemCount[0] = count;
    return q;
}

int main()
{
    // --- P2 QUEST_ITEM_PROTECT_20261024: which quests hold their items ---
    CHECK(QuestHoldsItems(LogQuestState::Incomplete, false));
    CHECK(QuestHoldsItems(LogQuestState::Incomplete, true));   // repeatable quest taken again
    CHECK(QuestHoldsItems(LogQuestState::Complete, false));    // the D2 case: done, not turned in
    CHECK(!QuestHoldsItems(LogQuestState::Complete, true));    // already rewarded
    CHECK(!QuestHoldsItems(LogQuestState::Other, false));      // failed / none / available

    // --- P2: which items a quest references ---
    QuestItemRefs collect = CollectQuest(100, 8);
    CHECK(QuestReferencesItem(collect, 100));
    CHECK(!QuestReferencesItem(collect, 101));
    CHECK(!QuestReferencesItem(collect, 0));                   // empty slot id never matches

    // A required id with count 0 is not an objective.
    QuestItemRefs zeroCount = CollectQuest(100, 0);
    CHECK(!QuestReferencesItem(zeroCount, 100));

    // Item the required item is made from.
    QuestItemRefs madeFrom = CollectQuest(200, 1);
    madeFrom.reqItemMadeFrom[0] = 199;
    CHECK(QuestReferencesItem(madeFrom, 199));
    CHECK(QuestReferencesItem(madeFrom, 200));

    // Source item (e.g. a tool used on an objective) and provided item.
    QuestItemRefs source;
    source.reqSourceId[3] = 300;
    source.srcItemId = 301;
    CHECK(QuestReferencesItem(source, 300));
    CHECK(QuestReferencesItem(source, 301));
    CHECK(!QuestReferencesItem(source, 302));

    // Last objective slot is read too.
    QuestItemRefs last;
    last.reqItemId[kItemObjectives - 1] = 400;
    last.reqItemCount[kItemObjectives - 1] = 1;
    CHECK(QuestReferencesItem(last, 400));

    // --- P2: automatic removal ---
    CHECK(BlocksAutoRemoval(true, false));    // rpg sell, smart destroy, trash pass
    CHECK(!BlocksAutoRemoval(true, true));    // a real player typed "sell ..."
    CHECK(!BlocksAutoRemoval(false, false));  // not a quest item: unchanged behaviour

    // --- P3 QUEST_REWARD_SPACE_20261024 ---
    CHECK(QuestRewardsFit(nullptr, 0, 0));    // no reward items: always fits

    RewardStoreCheck one[1];
    one[0].storable = true;
    one[0].newSlots = 1;
    CHECK(QuestRewardsFit(one, 1, 1));
    CHECK(!QuestRewardsFit(one, 1, 0));

    one[0].storable = false;                  // full bags or unique item already owned
    CHECK(!QuestRewardsFit(one, 1, 10));

    // Choice item + fixed item, one empty slot. Each CanStoreNewItem sees the same empty slot
    // and says OK, but RewardQuest would drop the second one.
    RewardStoreCheck two[2];
    two[0].storable = true; two[0].newSlots = 1;
    two[1].storable = true; two[1].newSlots = 1;
    CHECK(!QuestRewardsFit(two, 2, 1));
    CHECK(QuestRewardsFit(two, 2, 2));

    // A reward that only tops up an existing stack needs no new slot.
    two[1].newSlots = 0;
    CHECK(QuestRewardsFit(two, 2, 1));

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
