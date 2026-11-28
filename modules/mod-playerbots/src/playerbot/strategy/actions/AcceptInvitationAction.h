#pragma once

#include "playerbot/strategy/Action.h"

#include "playerbot/BotSlots.h"
#include "playerbot/TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031
namespace ai
{
    class AcceptInvitationAction : public Action 
    {
    public:
        AcceptInvitationAction(PlayerbotAI* ai) : Action(ai, "accept invitation") {}

        // DISABLE_INVITE_THANKS_20261115: Keep group acceptance silent.
        virtual bool Execute(Event& event) override
        {
            Group* grp = bot->GetGroupInvite();
            if (!grp)
                return false;

            Player* inviter = sObjectMgr.GetPlayer(grp->GetLeaderGuid());
            if (!inviter)
                return false;

            if (grp->IsRaidGroup() && !IsRealPlayer(inviter) && inviter->GetLevel() < 60)
            {
                WorldPacket data(SMSG_GROUP_DECLINE, 10);
                data << bot->GetName();
                sServerFacade.SendPacket(inviter, data);
                bot->UninviteFromGroup();
                return false;
            }

			if (!ai->GetSecurity()->CheckLevelFor(PlayerbotSecurityLevel::PLAYERBOT_SECURITY_INVITE, false, inviter))
            {
                WorldPacket data(SMSG_GROUP_DECLINE, 10);
                data << bot->GetName();
                sServerFacade.SendPacket(inviter, data);
                bot->UninviteFromGroup();
                return false;
            }

            // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): an organic
            // TESTBOT that just left a bot group (LeaveFarAwayAction) declines
            // invitations from bots without a real master for
            // FollowerRejoinMinutes. Real players and their bots: unchanged.
            if (testbot_leveling::AppliesTo(ai))
            {
                PlayerbotAI* inviterAi = GetBotAI(inviter);
                bool const inviterIsBot = inviterAi && !inviterAi->HasRealPlayerMaster();
                std::time_t const leftAt = testbot_leveling::StateOf(ai)->LeftGroupAt();
                std::time_t const now = time(nullptr);
                if (testbot_leveling::RejoinBlocked(true, sPlayerbotAIConfig.testbotLeveling, inviterIsBot, leftAt, now))
                {
                    testbot_leveling::Log(ai, testbot_leveling::LogKind::RejoinDeclined, inviter->GetName(),
                        "left_s_ago=" + std::to_string(uint32(now - leftAt)));
                    WorldPacket data(SMSG_GROUP_DECLINE, 10);
                    data << bot->GetName();
                    sServerFacade.SendPacket(inviter, data);
                    bot->UninviteFromGroup();
                    return false;
                }
            }

            if (bot->isAFK())
                bot->ToggleAFK();

            WorldPacket p;
            uint32 roles_mask = 0;
            p << roles_mask;
            bot->GetSession()->HandleGroupAcceptOpcode(p);

            if (!bot->GetGroup() || !bot->GetGroup()->IsMember(inviter->GetObjectGuid()))
                return false;

            if (sRandomPlayerbotMgr.IsFreeBot(bot))
            {
                ai->SetMaster(inviter);

                std::string defaultMovementStrategy = ai->GetDefaultMovementStrategy();
                ai->ChangeStrategy("+" + defaultMovementStrategy, BotState::BOT_STATE_NON_COMBAT);
            }

            ai->ResetStrategies();
            
            ai->ChangeStrategy("-lfg,-bg", BotState::BOT_STATE_NON_COMBAT);
            ai->Reset();

            sPlayerbotAIConfig.logEvent(ai, "AcceptInvitationAction", grp->GetLeaderName(), std::to_string(grp->GetMembersCount()));

            Player* master = inviter;

            if (GetBotAI(master)) //Copy formation from bot master.
            {
                Formation* masterFormation = MAI_VALUE(Formation*, "formation");
                FormationValue* value = (FormationValue*)context->GetValue<Formation*>("formation");
                value->Load(masterFormation->getName());
            }

            ai->DoSpecificAction("reset raids", event, true);
            ai->DoSpecificAction("update gear", event, true);

            return true;
        }

        virtual bool isUsefulWhenStunned() override { return true; }

#ifdef GenerateBotHelp
        virtual std::string GetHelpName() { return "accept invitation"; }
        virtual std::string GetHelpDescription()
        {
            return "This action makes the bot accept group invitations.\n"
                   "It will automatically handle AFK status and update strategies.\n"
                   "For free bots, the inviter becomes the bot's master.";
        }
        virtual std::vector<std::string> GetUsedActions() { return {"reset raids", "update gear"}; }
        virtual std::vector<std::string> GetUsedValues() { return {"formation"}; }
#endif 
    };

}
