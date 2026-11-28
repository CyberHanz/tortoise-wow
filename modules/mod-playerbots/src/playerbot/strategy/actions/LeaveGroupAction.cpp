
#include "playerbot/playerbot.h"
#include "LeaveGroupAction.h"
#include "playerbot/TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031

namespace ai
{
    namespace
    {
        bool NeedsUnderlevelRaidDisband(PlayerbotAI* ai)
        {
            Player* const bot = ai->GetBot();
            Group* const group = bot->GetGroup();
            return group && group->IsRaidGroup() && !group->isBGGroup() &&
                group->IsLeader(bot->GetObjectGuid()) && !ai->IsRealPlayer() && bot->GetLevel() < 60;
        }
    }

	bool LeaveGroupAction::Leave(Player* player) 
    {
        if (!player)
            return false;

        Group* group = bot->GetGroup();

        if (ai->HasActivePlayerMaster() && player != bot && player != ai->GetMaster() && player->GetSession() && player->GetSession()->GetSecurity() < SEC_MODERATOR)
            return false;

        bool aiMaster = (ai->GetMaster() && GetBotAI(ai->GetMaster()));

        ai->TellPlayer(player, BOT_TEXT("goodbye"), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_TALK, false);

        bool freeBot = sRandomPlayerbotMgr.IsFreeBot(bot);

        bool shouldStay = freeBot && bot->GetGroup() && player == bot;

        if (!shouldStay)
        {
            if (group)
                sPlayerbotAIConfig.logEvent(ai, "LeaveGroupAction", group->GetLeaderName(), std::to_string(group->GetMembersCount()-1));

            WorldPacket p;
            std::string member = bot->GetName();
            p << uint32(PARTY_OP_LEAVE) << member << uint32(0);
            bot->GetSession()->HandleGroupDisbandOpcode(p);
            if (ai->HasRealPlayerMaster() && ai->GetMaster()->GetObjectGuid() != player->GetObjectGuid())
                bot->Whisper("I left my group", LANG_UNIVERSAL, player->GetObjectGuid());
        }

        if (freeBot)
        {
            GetBotAI(bot)->SetMaster(nullptr);
        }        

        if(!aiMaster)
            ai->ResetStrategies();
        ai->Reset();

        return true;
	}

    bool LeaveFarAwayAction::Execute(Event& event)
    {
        if (NeedsUnderlevelRaidDisband(ai))
        {
            uint32 const groupId = bot->GetGroup()->GetId();
            ObjectGuid const leaderGuid = bot->GetObjectGuid();
            auto* pending = context->GetValue<int32>("manual int", "underlevel raid disband");
            if (uint32(pending->Get()) == groupId)
                return true;
            pending->Set(int32(groupId));

            // The world queue runs before map jobs. Keep only identities across
            // that boundary and recheck leadership, level and member safety there.
            sWorld.AddAsyncTask([groupId, leaderGuid]()
            {
                Player* const leader = sObjectMgr.GetPlayer(leaderGuid);
                PlayerbotAI* const leaderAi = leader ? GetBotAI(leader) : nullptr;
                if (!leaderAi)
                    return;

                auto* pending = leaderAi->GetAiObjectContext()->GetValue<int32>("manual int", "underlevel raid disband");
                if (uint32(pending->Get()) == groupId)
                    pending->Set(0);

                Group* const group = sObjectMgr.GetGroupById(groupId);
                if (!group || leader->GetGroup() != group || !NeedsUnderlevelRaidDisband(leaderAi))
                    return;

                for (auto const& slot : group->GetMemberSlots())
                {
                    Player* member = sObjectMgr.GetPlayer(slot.guid);
                    if (!member)
                        continue;
                    if (!member->IsInWorld() || member->IsBeingTeleported() || !member->FindMap() ||
                        member->GetMap()->Instanceable() || member->IsInCombat() || member->InBattleGround() ||
                        member->InBattleGroundQueue() || member->GetTransport() || member->IsTaxiFlying())
                        return;
                }

                group->Disband();
                sObjectMgr.RemoveGroup(group);
                delete group;
            });
            return true;
        }

        return Leave(ai->GetGroupMaster());
    }

    bool LeaveFarAwayAction::isUseful()
    {
        if (bot->InBattleGround())
            return false;

        if (bot->InBattleGroundQueue())
            return false;

        if (!bot->GetGroup())
            return false;      

        if (NeedsUnderlevelRaidDisband(ai))
            return true;

        Player* groupMaster = ai->GetGroupMaster();

        if (!groupMaster)
            return false;

        if (ai->HasActivePlayerMaster())
            return false;

        for (GroupReference* gref = bot->GetGroup()->GetFirstMember(); gref; gref = gref->next())
        {
            Player* member = gref->getSource();
            if (!ai->IsSafe(member))
                return false;
        }

        // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): an organic TESTBOT
        // following a bot leader leaves when it is FollowerLeaveLevelDiff
        // levels above the leader (the leader's quests are grey for it) or has
        // FollowerLeaveCompleteQuests complete quests the leader has not
        // (turn-ins it would otherwise carry around). Only out of combat,
        // alive, outside dungeons, without a real player in the group;
        // invitations from bots are then declined for FollowerRejoinMinutes.
        if (groupMaster != bot && testbot_leveling::AppliesTo(ai))
        {
            bool leaderIsBot = GetBotAI(groupMaster) && !GetBotAI(groupMaster)->HasRealPlayerMaster();
            for (GroupReference* gref = bot->GetGroup()->GetFirstMember(); gref && leaderIsBot; gref = gref->next())
                if (Player* member = gref->getSource())
                    if (!GetBotAI(member))
                        leaderIsBot = false;
            bool const safe = sServerFacade.IsAlive(bot) && !sServerFacade.IsInCombat(bot) && !bot->GetMap()->IsDungeon();
            uint32 completeNotLeader = 0;
            if (leaderIsBot && safe)
                for (uint8 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
                    if (uint32 const questId = bot->GetQuestSlotQuestId(slot))
                        if (bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE && groupMaster->GetQuestStatus(questId) != QUEST_STATUS_COMPLETE)
                            ++completeNotLeader;
            testbot_leveling::FollowerDecision const decision = testbot_leveling::JudgeFollower(true, sPlayerbotAIConfig.testbotLeveling,
                true, leaderIsBot, safe, bot->GetLevel(), groupMaster->GetLevel(), completeNotLeader);
            if (decision != testbot_leveling::FollowerDecision::Stay)
            {
                testbot_leveling::Log(ai, testbot_leveling::LogKind::FollowerLeave, groupMaster->GetName(),
                    std::string("reason=") + (decision == testbot_leveling::FollowerDecision::LeaveLevel ? "level" : "turnins") +
                    ";lvl=" + std::to_string(bot->GetLevel()) + ";leader_lvl=" + std::to_string(groupMaster->GetLevel()) +
                    ";complete_not_leader=" + std::to_string(completeNotLeader));
                testbot_leveling::StateOf(ai)->NoteLeftGroup(time(nullptr));
                return true;
            }
        }

        if (!sPlayerbotAIConfig.randomBotGroupNearby)
            return true;

        if (ai->GetGrouperType() == GrouperType::SOLO)
            return true;

        uint32 dCount = AI_VALUE(uint32, "death count");

        if (ai->HasRealPlayerMaster() && !sRandomPlayerbotMgr.IsRandomBot(bot))
            return false;

        if (dCount > 9)
            return true;

        if (dCount > 4 && !ai->HasRealPlayerMaster())
            return true;

        if (bot->GetGuildId() == groupMaster->GetGuildId())
        {
            if (bot->GetLevel() > groupMaster->GetLevel() + 5)
            {
                if(AI_VALUE(bool, "should get money"))
                    return false;
            }
        }

        if (abs(int32(groupMaster->GetLevel() - bot->GetLevel())) > 4)
            return true;

        if (MEM_AI_VALUE(uint32, "experience")->LastChangeDelay() > 15 * MINUTE && MEM_AI_VALUE(uint32, "honor")->LastChangeDelay() > 15 * MINUTE)
            return true;

        return false;
    }
}