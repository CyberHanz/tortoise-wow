#pragma once

#include "playerbot/strategy/Action.h"
#include "QuestAction.h"

namespace ai
{
    class TalkToQuestGiverAction : public QuestAction 
    {
    public:
        TalkToQuestGiverAction(PlayerbotAI* ai) : QuestAction(ai, "talk to quest giver") {}

    protected:
        virtual bool ProcessQuest(Player* requester, Quest const* quest, WorldObject* questGiver) override;

    private:
        bool TurnInQuest(Player* requester, Quest const* quest, WorldObject* questGiver, std::string& out);
        // QUEST_REWARD_SPACE_20261024: the Reward* calls return true only when RewardQuest ran.
        bool RewardNoItem(Quest const* quest, WorldObject* questGiver, std::string& out);
        bool RewardSingleItem(Quest const* quest, WorldObject* questGiver, std::string& out);
        std::set<uint32> BestRewards(Quest const* quest);
        bool RewardMultipleItem(Player* requester, Quest const* quest, WorldObject* questGiver, std::string& out);
        // QUEST_REWARD_SPACE_20261024: the chosen item and every fixed reward item fit together.
        bool RewardItemsFit(Quest const* quest, uint32 rewardIndex) const;
        void AskToSelectReward(Player* requester, Quest const* quest, std::string& out, bool forEquip);
    };
}