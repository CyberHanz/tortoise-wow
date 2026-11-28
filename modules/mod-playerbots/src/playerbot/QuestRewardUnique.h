#pragma once
// STALL_UNIQUE_REWARD_20261123 (tmp/IMPL_STALL_UNIQUE_REWARD_20261123.md).
// A finished quest whose reward item the bot cannot receive right now because
// it already carries the item's maximum (unique / max_count, the core answers
// EQUIP_ERR_CANT_CARRY_MORE_OF_THIS) is no turn-in destination: TurnInQuest
// refuses it (RewardItemsFit), so the trip only ended in a WORK timeout and a
// taker suppression, again and again. Nothing is dropped or destroyed; the
// rule is read from the live inventory each time, so the quest is eligible
// again the moment the carried item is used up or gone. Bag space problems
// are not this rule (they stay with RewardItemsFit / the existing handling).
#include <cstdint>

namespace ai
{
namespace quest_reward_unique
{
    // fixedBlocked: fixed reward items (RewItemId) the unique limit refuses.
    // choiceCount / choiceBlocked: offered choice items, and how many of them
    // the unique limit refuses. A choice reward is only blocked when every
    // choice is.
    inline bool RewardBlocked(uint32_t fixedBlocked, uint32_t choiceCount, uint32_t choiceBlocked)
    {
        if (fixedBlocked > 0)
            return true;
        return choiceCount > 0 && choiceBlocked >= choiceCount;
    }
}
}

#ifndef QUEST_REWARD_UNIQUE_STANDALONE
// Live check; callers include playerbot.h first. In-memory only (item
// template cache and the bot's inventory), no DB access.
namespace ai
{
namespace quest_reward_unique
{
    inline bool UniqueLimitRefuses(Player* bot, uint32 itemId, uint32 count)
    {
        if (!itemId || !count)
            return false;
        ItemPosCountVec dest;
        return bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemId, count) == EQUIP_ERR_CANT_CARRY_MORE_OF_THIS;
    }

    inline bool RewardBlocked(Player* bot, Quest const* quest)
    {
        if (!bot || !quest)
            return false;
        uint32 fixedBlocked = 0;
        for (uint32 i = 0; i < quest->GetRewItemsCount() && i < QUEST_REWARDS_COUNT; ++i)
            if (UniqueLimitRefuses(bot, quest->RewItemId[i], quest->RewItemCount[i]))
                ++fixedBlocked;
        uint32 choiceCount = 0;
        uint32 choiceBlocked = 0;
        for (uint32 i = 0; i < QUEST_REWARD_CHOICES_COUNT; ++i)
        {
            if (!quest->RewChoiceItemId[i] || !quest->RewChoiceItemCount[i])
                continue;
            ++choiceCount;
            if (UniqueLimitRefuses(bot, quest->RewChoiceItemId[i], quest->RewChoiceItemCount[i]))
                ++choiceBlocked;
        }
        return RewardBlocked(fixedBlocked, choiceCount, choiceBlocked);
    }
}
}
#endif
