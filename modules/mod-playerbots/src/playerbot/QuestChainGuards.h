#pragma once

// QUEST_CHAIN_GUARDS_20261024: pure decision rules for the quest-chain repairs
// from quest-chain-audit-20261024.md:
//   P2 QUEST_ITEM_PROTECT_20261024  - quest items stay until the quest is rewarded
//   P3 QUEST_REWARD_SPACE_20261024  - every reward item must fit before RewardQuest
// P1 (QUEST_LOOT_VISIBLE_20261024) and P4 (QUEST_LOOT_BAGPOLICY_20261024) need live Loot and
// Player data only; tests/QuestChainWiringTest.js checks their wiring.
// No core types here, so tests/QuestChainGuardsTest.cpp builds it standalone.
// The callers convert core data (Quest, QuestStatusData, ItemPosCountVec) to these inputs.

#include <cstddef>
#include <cstdint>

namespace ai
{
namespace questchain
{
    // Vanilla QUEST_ITEM_OBJECTIVES_COUNT and QUEST_SOURCE_ITEM_IDS_COUNT.
    // ItemUsageValue.cpp static_asserts that the core uses the same sizes.
    constexpr size_t kItemObjectives = 4;
    constexpr size_t kSourceItems = 4;

    enum class LogQuestState : uint8_t
    {
        Other = 0,
        Incomplete,
        Complete
    };

    // P2: a quest in the log keeps its items until it is rewarded. Same rule as the
    // core's "active quest" test: INCOMPLETE, or COMPLETE and not yet rewarded.
    inline bool QuestHoldsItems(LogQuestState state, bool rewarded)
    {
        return state == LogQuestState::Incomplete || (state == LogQuestState::Complete && !rewarded);
    }

    struct QuestItemRefs
    {
        uint32_t reqItemId[kItemObjectives] = {};
        uint32_t reqItemCount[kItemObjectives] = {};
        // Item the required item is made from (ItemUsageValue::ItemCreatedFrom), 0 if none.
        uint32_t reqItemMadeFrom[kItemObjectives] = {};
        uint32_t reqSourceId[kSourceItems] = {};
        uint32_t srcItemId = 0;
    };

    // P2: the quest still needs this item for turn-in or for an objective
    // (required item, the item it is made from, a source item or the provided item).
    // Counts do not matter: selling or destroying any copy can undo a COMPLETE quest.
    inline bool QuestReferencesItem(QuestItemRefs const& quest, uint32_t itemId)
    {
        if (!itemId)
            return false;

        if (quest.srcItemId == itemId)
            return true;

        for (size_t i = 0; i < kItemObjectives; ++i)
        {
            if (!quest.reqItemCount[i])
                continue;
            if (quest.reqItemId[i] == itemId || quest.reqItemMadeFrom[i] == itemId)
                return true;
        }

        for (size_t i = 0; i < kSourceItems; ++i)
            if (quest.reqSourceId[i] == itemId)
                return true;

        return false;
    }

    // P2: automatic sell/destroy/disenchant must skip a reserved item. Only an explicit
    // command from a real player may still remove it.
    inline bool BlocksAutoRemoval(bool reservedForQuest, bool explicitRealPlayerCommand)
    {
        return reservedForQuest && !explicitRealPlayerCommand;
    }

    // P3: result of CanStoreNewItem for one reward item, and how many currently empty
    // bag slots that store would take.
    struct RewardStoreCheck
    {
        bool storable = true;
        uint32_t newSlots = 0;
    };

    // P3: every reward item must be storable on its own (what the core checks), and all
    // of them together must not need more empty slots than the bags have. Each
    // CanStoreNewItem call sees the same empty slot, so the per-item check alone lets
    // a second reward item vanish. Slots freed by the required items are not counted:
    // the core's own CanRewardQuest(quest, reward) does not count them either.
    inline bool QuestRewardsFit(RewardStoreCheck const* checks, size_t count, uint32_t freeSlots)
    {
        uint32_t needed = 0;
        for (size_t i = 0; i < count; ++i)
        {
            if (!checks[i].storable)
                return false;
            needed += checks[i].newSlots;
        }
        return needed <= freeSlots;
    }
}
}
