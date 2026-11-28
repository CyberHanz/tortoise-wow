
#include "playerbot/playerbot.h"
#include "TravelAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "Maps/GridNotifiers.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/CellImpl.h"
#include "World/WorldState.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/TravelWorkRecovery.h" // TRAVEL_WORK_RECOVERY_20261018
#include "playerbot/strategy/actions/UseItemAction.h" // QUESTITEM_TAKER_20261122
#include "playerbot/strategy/values/QuestValues.h" // QUESTITEM_TAKER_20261122


using namespace ai;
using namespace MaNGOS;

bool TravelAction::Execute(Event& event)
{    
    TravelTarget * target = AI_VALUE(TravelTarget *, "travel target");

    // Outside the leash, or move retries already spent: CheckStatus would
    // leave a still-valid destination on READY for up to an hour. Cooldown
    // first so that call does not start a second timer.
    if (target->ReleaseLeashedOwnTarget())
    {
        SET_AI_VALUE2(time_t, "manual time", "next travel check", time(0) + 5);
        return false;
    }

    target->CheckStatus("travel_action"); // TRAVEL_STEP_DIAG_20261015: names the caller in [TravelStatus]

    SET_AI_VALUE2(time_t, "manual time", "next travel check", time(0) + 5);

    return false;
}

// QUESTTAKER_WORK_FOCUS_20261122
bool TurnInAtTravelTakerAction::isUseful()
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    return target && target->IsOwnQuestTakerWork() && !bot->IsInCombat();
}

bool TurnInAtTravelTakerAction::Execute(Event& event)
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    WorldObject* questGiver = target ? target->OwnTakerTurnInObject() : nullptr;
    if (!questGiver)
        return target ? ActivateTaker(target) : false; // QUESTITEM_TAKER_20261122

    // The same call "rpg end quest" makes, with the destination npc as object.
    WorldPacket p(CMSG_QUESTGIVER_COMPLETE_QUEST);
    p << questGiver->GetObjectGuid();
    p.rpos(0);
    bool const handedIn = ai->DoSpecificAction("talk to quest giver", Event("turn in at travel taker", p), true);

    // Success re-checks the travel status; repeated core refusals end the
    // WORK through the quest travel recovery (TravelTarget::NoteTakerTurnInAttempt).
    target->NoteTakerTurnInAttempt(handedIn);
    return true; // an attempt was made; a refusal is counted above
}

// QUESTITEM_TAKER_20261122 (QuestTakerWorkFocus.h part A): the item use that
// wakes a corpse taker, through the existing UseAction cast (core spell and
// script-target checks). The turn-in above follows once the taker lives.
bool TurnInAtTravelTakerAction::ActivateTaker(TravelTarget* target)
{
    Creature* taker = nullptr;
    uint32 itemId = 0;
    questtaker_work::ActivationStep const step = target->OwnTakerActivation(&taker, &itemId);
    if (step == questtaker_work::ActivationStep::Recover)
    {
        target->RecoverTakerActivation();
        return true;
    }
    if (step != questtaker_work::ActivationStep::Activate || !taker || !itemId)
        return false;

    // A cast with a cast time needs a standing bot: stop now, cast next check.
    if (quest_item_use::MustStopBeforeCast(sServerFacade.isMoving(bot), !bot->movespline->Finalized()))
    {
        ai->StopMoving();
        SetDuration(sPlayerbotAIConfig.reactDelay);
        return false;
    }

    UseAction* use = dynamic_cast<UseAction*>(ai->GetAiObjectContext()->GetAction("use"));
    if (!use)
        return false;

    bool const used = use->UseCarriedItem(GetMaster(), itemId, taker, nullptr);
    target->NoteTakerActivationAttempt();
    if (used)
    {
        // MoveTo2 leaves this cast running; the action lasts the cast time.
        UseAction::ItemUseOutcome const& outcome = use->LastItemUseOutcome();
        QuestItemCastStarted(bot, outcome.spellId);
        SetDuration(quest_item_use::KeepCastDuration(outcome.castMs, sPlayerbotAIConfig.globalCoolDown));
    }
    return used;
}

bool TravelAction::isUseful()
{
    if (!AI_VALUE(bool,"travel target active"))
        return false;

    // TRAVEL_WORK_RECOVERY_20261018 (F3): an expired WORK or COOLDOWN is always
    // finished, also for a moving bot or a group member that follows. Only
    // CheckStatus ends those statuses, and before this they could sit at a
    // negative time left for minutes. Cheap: two field reads.
    {
        TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
        TravelStatus const status = target->GetStatus();
        if (travel_work_recovery::IsExpiredTimedStatus(
                status == TravelStatus::TRAVEL_STATUS_WORK || status == TravelStatus::TRAVEL_STATUS_COOLDOWN,
                target->GetTimeLeft()))
            return true;

        // A quest gather already landed. CheckStatus has to run on this tick,
        // also while the bot is still walking to the next object. One bool;
        // the quest log is not read here.
        if (status == TravelStatus::TRAVEL_STATUS_WORK && target->HasQuestGatherLoot())
            return true;

        // Inactive READY: same bypass as an expired WORK/COOLDOWN. The follower,
        // moving and next-check gates below are why CheckStatus never saw it.
        // CheckStatus itself applies the normal cooldown; this does not.
        // A still-valid READY outside the leash uses the same bypass: MoveTo
        // refuses and would otherwise never change the status.
        if (target->NeedsReadyRelease() || target->NeedsLeashedRelease())
            return true;
    }

    if (bot->GetGroup() && !bot->GetGroup()->IsLeader(bot->GetObjectGuid()))
        if (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT))
            return false;

    if (sServerFacade.isMoving(bot))
        return false;

    if (AI_VALUE2(time_t, "manual time", "next travel check") > time(0))
        return false;

    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
        return true;
    
    if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_COOLDOWN)
        return true;

    if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_READY && !urand(0, 20))
        return true;

    return false;
}

bool MoveToDarkPortalAction::Execute(Event& event)
{
    if (bot->GetGroup())
        if (!ai->IsGroupLeader() && ai->HasActivePlayerMaster() && !GetBotAI(GetBotAI(bot)->GetGroupMaster()))
            return false;

#ifndef MANGOSBOT_ZERO
    if (sWorldState.GetExpansion() == EXPANSION_TBC && bot->GetLevel() > 57)
    {
        if ((bot->GetTeam() == ALLIANCE && bot->GetQuestStatus(10119) == QUEST_STATUS_NONE) || (bot->GetTeam() == HORDE && bot->GetQuestStatus(9407) == QUEST_STATUS_NONE))
        {
            if (!sServerFacade.IsInCombat(bot))
            {
                if (bot->GetTeam() == ALLIANCE)
                {
                    Quest const* quest = sObjectMgr.GetQuestTemplate(10119);
                    if (quest && bot->CanAddQuest(quest, false))
                    {
                        CreatureDataPair const* dataPair = sRandomPlayerbotMgr.GetCreatureDataByEntry(16841);
                        if (dataPair)
                        {
                            ObjectGuid npcGuid = ObjectGuid(HIGHGUID_UNIT, 16841, dataPair->first);
                            Creature* npc = bot->GetMap()->GetCreature(npcGuid);
                            bot->AddQuest(quest, npc);
                        }
                    }
                }
                else
                {
                    Quest const* quest = sObjectMgr.GetQuestTemplate(9407);
                    if (quest && bot->CanAddQuest(quest, false))
                    {
                        CreatureDataPair const* dataPair = sRandomPlayerbotMgr.GetCreatureDataByEntry(19254);
                        if (dataPair)
                        {
                            ObjectGuid npcGuid = ObjectGuid(HIGHGUID_UNIT, 19254, dataPair->first);
                            Creature* npc = bot->GetMap()->GetCreature(npcGuid);
                            bot->AddQuest(quest, npc);
                        }
                    }
                }
            }
            return MoveTo(0, -11815.1f, -3190.39f, -30.7338f, false, true);
        }
        else
        {
            return MoveTo(0, -11906.9f, -3208.53f, -14.8616f, false, true);
        }
    }
    else if (sWorldState.GetExpansion() == EXPANSION_NONE)
    {
        if (urand(0, 1))
            return MoveTo(0, -11891.500f, -3207.010f, -14.798f, false, true);
        else
            return MoveTo(0, -11815.1f, -3190.39f, -30.7338f, false, true);
    }
#endif
    return false;
}

bool MoveToDarkPortalAction::isUseful()
{
#ifndef MANGOSBOT_ZERO
    return bot->GetLevel() > 54;
#endif
    return false;
}

bool DarkPortalAzerothAction::Execute(Event& event)
{
#ifndef MANGOSBOT_ZERO
    if (sWorldState.GetExpansion() == EXPANSION_TBC && bot->GetLevel() > 57)
    {
        WorldPacket packet(CMSG_AREATRIGGER);
        packet << 4354;

        return GetBotAI(bot)->DoSpecificAction("reach area trigger", Event("travel action", packet));
    }
#endif
    return false;
}

bool DarkPortalAzerothAction::isUseful()
{
#ifndef MANGOSBOT_ZERO
    return bot->GetLevel() > 57;
#endif
    return false;
}

bool MoveFromDarkPortalAction::Execute(Event& event)
{
    RESET_AI_VALUE(GuidPosition,"rpg target");

    if (bot->GetTeam() == ALLIANCE)
        return MoveTo(530, -319.261f, 1027.213f, 54.172638f, false, true);
    else
        return MoveTo(530, -180.444f, 1027.947f, 54.181538f, false, true);

    return false;
}
