#include "Config/Config.h"

#include "playerbot/playerbot.h"
#include "TalkToQuestGiverAction.h"
#include "playerbot/strategy/values/ItemUsageValue.h"
#include "playerbot/strategy/values/QuestValues.h"
#include "playerbot/strategy/values/GuildValues.h"
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/QuestProbeDiag.h"
#include "playerbot/RandomItemMgr.h" // QUEST_REWARD_PICK_20261020
#include "playerbot/QuestChainGuards.h" // QUEST_REWARD_SPACE_20261024

using namespace ai;

bool TalkToQuestGiverAction::ProcessQuest(Player* requester, Quest const* quest, WorldObject* questGiver)
{
    bool isCompleted = false;

    std::string outputMessage;
    std::map<std::string, std::string> args;
    args["%quest"] = chat->formatQuest(quest);

    QuestStatus status = bot->GetQuestStatus(quest->GetQuestId());
    if (sPlayerbotAIConfig.syncQuestForPlayer)
    {
        if (requester && (!GetBotAI(requester) || GetBotAI(requester)->IsRealPlayer()))
        {
            QuestStatus masterStatus = requester->GetQuestStatus(quest->GetQuestId());
            if (masterStatus == QUEST_STATUS_INCOMPLETE || masterStatus == QUEST_STATUS_FAILED)
            {
                isCompleted |= CompleteQuest(requester, quest->GetQuestId());
            }
        }
    }

    if (sPlayerbotAIConfig.syncQuestWithPlayer)
    {        
        if (requester && requester->GetQuestStatus(quest->GetQuestId()) == QUEST_STATUS_COMPLETE && (status == QUEST_STATUS_INCOMPLETE || status == QUEST_STATUS_FAILED))
        {
            isCompleted |= CompleteQuest(bot, quest->GetQuestId());
            status = bot->GetQuestStatus(quest->GetQuestId());
        }
    }    

    switch (status)
    {
        case QUEST_STATUS_COMPLETE:
        {
            isCompleted |= TurnInQuest(requester, quest, questGiver, outputMessage);
            break;
        }
        case QUEST_STATUS_INCOMPLETE:
        {
            outputMessage = BOT_TEXT2("quest_status_incomplete", args);
            break;
        }
        case QUEST_STATUS_AVAILABLE:
        case QUEST_STATUS_NONE:
        {
            if (quest->IsAutoComplete() && bot->CanTakeQuest(quest, false) && bot->CanRewardQuest(quest, false))
                isCompleted |= TurnInQuest(requester, quest, questGiver, outputMessage);
            else
                outputMessage = BOT_TEXT2("quest_status_available", args);
            break;
        }
        case QUEST_STATUS_FAILED:
        {
            outputMessage = BOT_TEXT2("quest_status_failed", args);
            break;
        }
    }

    ai->TellPlayer(requester, outputMessage, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

    return isCompleted;
}

bool TalkToQuestGiverAction::TurnInQuest(Player* requester, Quest const* quest, WorldObject* questGiver, std::string& out)
{
    uint32 questID = quest->GetQuestId();
    if (bot->GetQuestRewardStatus(questID))
    {
        return false;
    }
    
    if (sPlayerbotAIConfig.globalSoundEffects)
    {
        bot->PlayDistanceSound(621);
    }

    // QUEST_REWARD_SPACE_20261024: logEvent counts "Quest completed" (BotTests.cpp), so it is
    // written only after a reward really happened.
    bool rewarded = false;
    if (quest->GetRewChoiceItemsCount() == 0)
    {
        rewarded = RewardNoItem(quest, questGiver, out);
    }
    else if (quest->GetRewChoiceItemsCount() == 1)
    {
        rewarded = RewardSingleItem(quest, questGiver, out);
    }
    else 
    {
        rewarded = RewardMultipleItem(requester, quest, questGiver, out);
    }

    // QUEST_REWARD_SPACE_20261024: a refused or postponed turn-in is not a success. It used to
    // return true always, so callers counted a quest that was still in the log as done.
    if (!rewarded)
        return false;

    sPlayerbotAIConfig.logEvent(ai, "TalkToQuestGiverAction", quest->GetTitle(), std::to_string(quest->GetQuestId()));

    if(quest->GetRewChoiceItemsCount() || quest->GetRewItemsCount())
        ai->DoSpecificAction("equip upgrades");

    return true;
}

// QUEST_REWARD_SPACE_20261024: Player::RewardQuest stores a reward item only when
// CanStoreNewItem is OK and silently drops it otherwise. CanRewardQuest(quest, reward) checks each
// reward item on its own; quests with fixed rewards and no choice were not checked at all.
// Read-only: no packet is sent (the core overload sends SMSG_QUESTGIVER_QUEST_FAILED).
bool TalkToQuestGiverAction::RewardItemsFit(Quest const* quest, uint32 rewardIndex) const
{
    std::vector<questchain::RewardStoreCheck> checks;

    auto addItem = [&](uint32 itemId, uint32 count)
    {
        if (!itemId || !count)
            return;

        questchain::RewardStoreCheck check;
        ItemPosCountVec dest;
        check.storable = bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemId, count) == EQUIP_ERR_OK;
        for (ItemPosCount const& pos : dest)
            if (!bot->GetItemByPos(pos.pos))
                ++check.newSlots;
        checks.push_back(check);
    };

    if (quest->GetRewChoiceItemsCount() > 0 && rewardIndex < QUEST_REWARD_CHOICES_COUNT)
        addItem(quest->RewChoiceItemId[rewardIndex], quest->RewChoiceItemCount[rewardIndex]);

    for (uint32 i = 0; i < quest->GetRewItemsCount(); ++i)
        addItem(quest->RewItemId[i], quest->RewItemCount[i]);

    if (checks.empty())
        return true;

    // Free slots in the backpack and in every equipped bag.
    uint32 freeSlots = 0;
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (!bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            ++freeSlots;
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
        if (Bag const* pBag = (Bag*)bot->GetItemByPos(INVENTORY_SLOT_BAG_0, bag))
            freeSlots += pBag->GetFreeSlots();

    return questchain::QuestRewardsFit(checks.data(), checks.size(), freeSlots);
}

bool TalkToQuestGiverAction::RewardNoItem(Quest const* quest, WorldObject* questGiver, std::string& out) 
{
    std::map<std::string, std::string> args;
    args["%quest"] = chat->formatQuest(quest);

    // QUEST_REWARD_SPACE_20261024: fixed reward items (RewItemId) need bag space too.
    if (bot->CanRewardQuest(quest, false) && RewardItemsFit(quest, 0))
    {
        bot->RewardQuest(quest, 0, questGiver, false);
        out = BOT_TEXT2("quest_status_completed", args);

        BroadcastHelper::BroadcastQuestTurnedIn(ai, bot, quest);
        QuestLevelingDiag::LogTurnInResult(bot, quest, bot->GetQuestRewardStatus(quest->GetQuestId()), 0, "no_choice");
        return true;
    }
    else
    {
        out = BOT_TEXT2("quest_status_unable_to_complete", args);
        QuestLevelingDiag::LogTurnInResult(bot, quest, false, 0, "no_choice");
        quest_probe::NoteRewardRefuse(bot, quest);
        return false;
    }
}

bool TalkToQuestGiverAction::RewardSingleItem(Quest const* quest, WorldObject* questGiver, std::string& out)
{
    int index = 0;
    ItemPrototype const *item = sObjectMgr.GetItemPrototype(quest->RewChoiceItemId[index]);

    std::map<std::string, std::string> args;
    args["%quest"] = chat->formatQuest(quest);
    args["%item"] = chat->formatItem(item);

    // QUEST_REWARD_SPACE_20261024: the core check covers each item alone; RewardItemsFit adds the
    // choice item and the fixed items together.
    if (bot->CanRewardQuest(quest, index, false) && RewardItemsFit(quest, index))
    {
        bot->RewardQuest(quest, index, questGiver, true);
        out = BOT_TEXT2("quest_status_complete_single_reward", args);

        BroadcastHelper::BroadcastQuestTurnedIn(ai, bot, quest);
        QuestLevelingDiag::LogTurnInResult(bot, quest, bot->GetQuestRewardStatus(quest->GetQuestId()), int32(index), "single_choice");
        return true;
    }
    else
    {
        out = BOT_TEXT2("quest_status_unable_to_complete", args);
        QuestLevelingDiag::LogTurnInResult(bot, quest, false, int32(index), "single_choice");
        quest_probe::NoteRewardRefuse(bot, quest);
        return false;
    }
}

ItemIds TalkToQuestGiverAction::BestRewards(Quest const* quest)
{
    ItemIds returnIds;
    ItemUsage bestUsage = ItemUsage::ITEM_USAGE_NONE;
    if (quest->GetRewChoiceItemsCount() == 0)
    {
        return returnIds;
    }
    else if (quest->GetRewChoiceItemsCount() == 1)
    {
        return { 0 };
    }
    else
    {
        uint32 guildShareRewardItemId = AI_VALUE(uint32, "guild share quest reward item");
        if (guildShareRewardItemId)
        {
            for (uint8 i = 0; i < quest->GetRewChoiceItemsCount(); ++i)
            {
                if (quest->RewChoiceItemId[i] == guildShareRewardItemId)
                {
                    return { i };
                }
            }
        }

        for (uint8 i = 0; i < quest->GetRewChoiceItemsCount(); ++i)
        {
            ItemUsage usage = AI_VALUE2(ItemUsage, "item usage", quest->RewChoiceItemId[i]);
            if (usage == ItemUsage::ITEM_USAGE_EQUIP)
            {
                bestUsage = ItemUsage::ITEM_USAGE_EQUIP;
            }
            else if (usage == ItemUsage::ITEM_USAGE_BAD_EQUIP && bestUsage != ItemUsage::ITEM_USAGE_EQUIP)
            {
                bestUsage = usage;
            }
            else if (usage != ItemUsage::ITEM_USAGE_NONE && bestUsage == ItemUsage::ITEM_USAGE_NONE)
            {
                bestUsage = usage;
            }
        }
        // QUEST_REWARD_SELL_20261020: if no option is usable for anything but selling (all NONE/VENDOR/AH),
        // take the one with the highest vendor price (ties: lowest index) instead of option 1.
        // Bots with a real player master keep the old behaviour (they may be asked to choose).
        if (!ai->HasRealPlayerMaster())
        {
            bool sellOnly = true;
            uint8 bestSellIndex = 0;
            uint32 bestSellPrice = 0;
            for (uint8 i = 0; i < quest->GetRewChoiceItemsCount(); ++i)
            {
                ItemUsage usage = AI_VALUE2(ItemUsage, "item usage", quest->RewChoiceItemId[i]);
                if (usage != ItemUsage::ITEM_USAGE_NONE && usage != ItemUsage::ITEM_USAGE_VENDOR &&
                    usage != ItemUsage::ITEM_USAGE_AH && usage != ItemUsage::ITEM_USAGE_BROKEN_AH)
                {
                    sellOnly = false;
                    break;
                }

                ItemPrototype const* proto = sObjectMgr.GetItemPrototype(quest->RewChoiceItemId[i]);
                uint32 price = proto ? proto->SellPrice : 0;
                if (i == 0 || price > bestSellPrice)
                {
                    bestSellIndex = i;
                    bestSellPrice = price;
                }
            }

            if (sellOnly)
                return { bestSellIndex };
        }

        for (uint8 i = 0; i < quest->GetRewChoiceItemsCount(); ++i)
        {
            ItemUsage usage = AI_VALUE2(ItemUsage, "item usage", quest->RewChoiceItemId[i]);
            if (usage == bestUsage)
            {
                returnIds.insert(i);
            }
        }
        return returnIds;
    }
}

// QUEST_REWARD_PICK_20261020: rank wearable quest rewards by real upgrade value instead of
// "first option of the best usage class". Only evaluated at turn-in, over <= 6 options.
namespace
{
    struct QuestRewardCandidate
    {
        uint8 index;
        uint8 tier;      // EQUIP 2, BAD_EQUIP 1, FUTURE 0. A direct upgrade wins before any gain.
        int64 statGain;  // ItemStatWeight(new) - ItemStatWeight(item now in the target slot); empty slot = gain vs 0
        int64 valueGain; // (ItemLevel + 5 * Quality)(new) - same(old); empty slot = gain vs 0
        int64 physGain;  // armor + block (armor) or 100 * DPS (weapon), new - old; empty slot = gain vs 0
    };

    int64 QuestRewardItemValue(ItemPrototype const* proto)
    {
        return proto ? int64(proto->ItemLevel) + 5 * int64(proto->Quality) : 0;
    }

    int64 QuestRewardPhysValue(ItemPrototype const* proto)
    {
        if (!proto)
            return 0;
        if (proto->Class == ITEM_CLASS_WEAPON && proto->Delay)
            return int64(100.0f * (proto->Damage[0].DamageMin + proto->Damage[0].DamageMax) / 2.0f / (proto->Delay / 1000.0f) + 0.5f);
        return int64(proto->Armor) + int64(proto->Block);
    }

    // Pure ranking (candidates in ascending option order): biggest stat-weight gain, then item-value gain,
    // then armor/DPS gain; remaining ties keep the lowest option index. Returns -1 if there is no candidate.
    int32 SelectQuestRewardByGain(std::vector<QuestRewardCandidate> const& candidates)
    {
        int32 best = -1;
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            if (best < 0)
            {
                best = int32(i);
                continue;
            }

            QuestRewardCandidate const& c = candidates[i];
            QuestRewardCandidate const& b = candidates[best];
            if (c.tier != b.tier)
            {
                if (c.tier > b.tier)
                    best = int32(i);
                continue;
            }
            if (c.statGain != b.statGain)
            {
                if (c.statGain > b.statGain)
                    best = int32(i);
                continue;
            }
            if (c.valueGain != b.valueGain)
            {
                if (c.valueGain > b.valueGain)
                    best = int32(i);
                continue;
            }
            if (c.physGain > b.physGain)
                best = int32(i);
        }
        return best < 0 ? -1 : int32(candidates[best].index);
    }
}

bool TalkToQuestGiverAction::RewardMultipleItem(Player* requester, Quest const* quest, WorldObject* questGiver, std::string& out)
{
    std::map<std::string, std::string> args;
    args["%quest"] = chat->formatQuest(quest);

    std::set<uint32> bestIds;
    std::ostringstream outid;
    auto questRewardOption = static_cast<QuestRewardOptionType>(AI_VALUE(uint8, "quest reward"));
    if (!ai->IsAlt() ||
        (questRewardOption == QuestRewardOptionType::QUEST_REWARD_CONFIG_DRIVEN && sPlayerbotAIConfig.autoPickReward == "yes") ||
        questRewardOption == QuestRewardOptionType::QUEST_REWARD_OPTION_AUTO
    ) {
        //Pick the first item of the best rewards.
        bestIds = BestRewards(quest);
        uint32 rewardIndex = *bestIds.begin();

        // QUEST_REWARD_PICK_20261020: among the options equip upgrades would put on (EQUIP or BAD_EQUIP,
        // EquipAction.cpp:395), take the one with the largest gain over the item now in its slot.
        // QUEST_CYCLE_20261022: ITEM_USAGE_FUTURE (wearable within 5 levels, already class/spec
        // filtered) is a candidate only behind those. At most six options, only at turn-in.
        {
            std::vector<QuestRewardCandidate> wearable;
            for (uint8 i = 0; i < quest->GetRewChoiceItemsCount(); ++i)
            {
                uint32 itemId = quest->RewChoiceItemId[i];
                ItemUsage usage = AI_VALUE2(ItemUsage, "item usage", itemId);
                bool const future = usage == ItemUsage::ITEM_USAGE_FUTURE;
                if (usage != ItemUsage::ITEM_USAGE_EQUIP && usage != ItemUsage::ITEM_USAGE_BAD_EQUIP && !future)
                    continue;

                ItemPrototype const* rewardProto = sObjectMgr.GetItemPrototype(itemId);
                if (!rewardProto)
                    continue;

                Item* oldItem = nullptr;
                GearEquipPlan plan; // GEAR_PIPELINE_W1_20261124
                ItemQualifier rewardQualifier(itemId);
                if (!future)
                {
                    plan = ItemUsageValue::GetEquipPlan(rewardQualifier, bot);
                    if (plan.slot == NULL_SLOT)
                        continue;
                    oldItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, plan.slot);
                }
                else
                {
                    // CanEquipItem rejects the required level before it writes a slot.
                    uint8 const eslot = bot->FindEquipSlot(rewardProto, NULL_SLOT, true);
                    if (eslot != NULL_SLOT)
                        oldItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, eslot);
                }

                ItemPrototype const* oldProto = oldItem ? oldItem->GetProto() : nullptr;
                QuestRewardCandidate candidate;
                candidate.index = i;
                candidate.tier = future ? 0 : (usage == ItemUsage::ITEM_USAGE_EQUIP ? 2 : 1);
                candidate.statGain = future ? int64(sRandomItemMgr.ItemStatWeight(bot, rewardQualifier)) - (oldItem ? int64(sRandomItemMgr.ItemStatWeight(bot, oldItem)) : 0)
                    : int64(plan.after.weight) - int64(plan.before.weight);
                candidate.valueGain = future ? QuestRewardItemValue(rewardProto) - QuestRewardItemValue(oldProto)
                    : int64(plan.after.level) + 5 * int64(plan.after.quality) - int64(plan.before.level) - 5 * int64(plan.before.quality);
                candidate.physGain = QuestRewardPhysValue(rewardProto) - QuestRewardPhysValue(oldProto);
                wearable.push_back(candidate);
            }

            int32 picked = SelectQuestRewardByGain(wearable);
            if (picked >= 0)
                rewardIndex = uint32(picked);
        }

        // QUEST_REWARD_SPACE_20261024: RewardQuest used to run unchecked here; with full bags the
        // chosen item was lost. The choice above (QUEST_REWARD_PICK_20261020) is not changed.
        if (!RewardItemsFit(quest, rewardIndex) || !bot->CanRewardQuest(quest, false))
        {
            out = BOT_TEXT2("quest_status_unable_to_complete", args);
            QuestLevelingDiag::LogTurnInResult(bot, quest, false, int32(rewardIndex), "auto_choice");
            quest_probe::NoteRewardRefuse(bot, quest);
            return false;
        }

        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(quest->RewChoiceItemId[rewardIndex]);
        if(proto)
        {
            args["%item"] = chat->formatItem(proto);
            out = BOT_TEXT2("quest_status_complete_single_reward", args);

            BroadcastHelper::BroadcastQuestTurnedIn(ai, bot, quest);
        }

        bot->RewardQuest(quest, rewardIndex, questGiver, true);
        QuestLevelingDiag::LogTurnInResult(bot, quest, bot->GetQuestRewardStatus(quest->GetQuestId()), int32(rewardIndex), "auto_choice");
        return true;
    }
    else if ((questRewardOption == QuestRewardOptionType::QUEST_REWARD_CONFIG_DRIVEN && sPlayerbotAIConfig.autoPickReward == "no") ||
             questRewardOption == QuestRewardOptionType::QUEST_REWARD_OPTION_LIST
    ) {
        // Old functionality, list rewards.
        AskToSelectReward(requester, quest, out, false);
        QuestLevelingDiag::LogTurnInResult(bot, quest, false, -1, "awaiting_choice");
        return false; // QUEST_REWARD_SPACE_20261024: waiting for the player is not a turn-in
    }
    else
    {
        // Try to pick the usable item. If multiple, list usable rewards.
        bestIds = BestRewards(quest);
        if (bestIds.size() > 1)
        {
            AskToSelectReward(requester, quest, out, true);
            QuestLevelingDiag::LogTurnInResult(bot, quest, false, -1, "awaiting_choice");
            return false; // QUEST_REWARD_SPACE_20261024
        }
        else
        {
            uint32 rewardIndex = bestIds.empty() ? 0 : *bestIds.begin();

            // QUEST_REWARD_SPACE_20261024: same space check as the auto pick.
            if (!RewardItemsFit(quest, rewardIndex) || !bot->CanRewardQuest(quest, false))
            {
                out = BOT_TEXT2("quest_status_unable_to_complete", args);
                QuestLevelingDiag::LogTurnInResult(bot, quest, false, int32(rewardIndex), "usable_choice");
                quest_probe::NoteRewardRefuse(bot, quest);
                return false;
            }

            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(quest->RewChoiceItemId[rewardIndex]);
            if (proto)
            {
                args["%item"] = chat->formatItem(proto);
                out = BOT_TEXT2("quest_status_complete_single_reward", args);

                BroadcastHelper::BroadcastQuestTurnedIn(ai, bot, quest);
            }

            bot->RewardQuest(quest, rewardIndex, questGiver, true);
            QuestLevelingDiag::LogTurnInResult(bot, quest, bot->GetQuestRewardStatus(quest->GetQuestId()), int32(rewardIndex), "usable_choice");
            return true;
        }
    }
}

void TalkToQuestGiverAction::AskToSelectReward(Player* requester, Quest const* quest, std::string& out, bool forEquip)
{
    std::ostringstream msg;
    for (uint8 i = 0; i < quest->GetRewChoiceItemsCount(); ++i)
    {
        ItemPrototype const* item = sObjectMgr.GetItemPrototype(quest->RewChoiceItemId[i]);
        ItemUsage usage = AI_VALUE2(ItemUsage, "item usage", quest->RewChoiceItemId[i]);

        if (!forEquip || BestRewards(quest).count(i) > 0)
        {
            msg << "\n" << chat->formatItem(item);
        }
    }

    std::map<std::string, std::string> args;
    args["%quest"] = chat->formatQuest(quest);
    args["%rewards"] = msg.str();

    out = BOT_TEXT2("quest_status_complete_pick_reward", args);
}