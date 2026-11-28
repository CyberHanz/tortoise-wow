
#include "playerbot/playerbot.h"
#include "playerbot/BotDiagnostics.h"
#include "RpgSubActions.h"
#include "ChooseRpgTargetAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/values/PossibleRpgTargetsValue.h"
#include "playerbot/strategy/values/Formations.h"
#include "playerbot/strategy/values/SharedValueContext.h"
#include "EmoteAction.h"
#include "GossipDef.h"
#include "GuildCreateActions.h"
#include "SocialMgr.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/FacilityVisit.h" // FACILITY_VISIT_20261030
#include "playerbot/RpgRepeatGuard.h" // RPG_REPEAT_GUARD_20261122
#include "playerbot/QuestProbeDiag.h"
#include "PlayerbotChatAI.h"
#include "playerbot/PlayerbotLLMInterface.h"
#include "playerbot/BotChatBudget.h"
#include "playerbot/TurnInReliable.h" // TURNIN_RELIABLE_N1_20261025
#include "playerbot/FollowerTurnIn.h" // FOLLOWER_TURNIN_V4_20261029
#include "playerbot/QuestTakerSelection.h" // LOW_ACTIVITY_FIX_20261104
#include "playerbot/strategy/values/QuestValues.h" // QUEST_TURNIN_DIAG_20261027: DialogStatusValue


using namespace ai;

// FACILITY_VISIT_20261030 (FacilityVisit.h)
void ai::NoteFacilityRpgAction(PlayerbotAI* ai, std::string const& actionName, bool success)
{
    if (!facility_visit::IsFacilityAction(actionName))
        return;

    AiObjectContext* context = ai->GetAiObjectContext();
    TravelTarget* travel = AI_VALUE(TravelTarget*, "travel target");
    if (!travel || travel->GetStatus() != TravelStatus::TRAVEL_STATUS_WORK || travel->FacilityKind() == facility_visit::Kind::None)
        return;

    GuidPosition const target = AI_VALUE(GuidPosition, "rpg target");
    if (!travel->GetEntry() || target.GetEntry() != (uint32)std::abs(travel->GetEntry()))
        return;

    travel->NoteFacilityAction(actionName, success);
}

// LOW_ACTIVITY_FIX_20261104: end an own quest taker trip that is invalid for
// this bot (target_mismatch at the trip npc and the destination no longer
// active by its own quest status, QuestTakerSelection.h). The existing quest
// travel recovery memory counts it, so the taker is suppressed after repeats;
// IsActive already keeps it out of the next search. Cheap checks first.
static void LowActivityEndInvalidTakerTrip(PlayerbotAI* ai, GuidPosition const& target)
{
    if (!ai || ai->HasRealPlayerMaster() || (!target.IsCreature() && !target.IsGameObject()))
        return;

    AiObjectContext* context = ai->GetAiObjectContext();
    TravelTarget* travel = AI_VALUE(TravelTarget*, "travel target");
    if (!travel)
        return;

    QuestRelationTravelDestination const* relation = dynamic_cast<QuestRelationTravelDestination const*>(travel->GetDestination());
    if (!relation || relation->GetPurpose() != TravelDestinationPurpose::QuestTaker)
        return;

    int32 const entry = target.IsCreature() ? (int32)target.GetEntry() : -1 * (int32)target.GetEntry();
    if (entry != travel->GetEntry())
        return;

    TravelStatus const status = travel->GetStatus();
    bool const tripActive = status == TravelStatus::TRAVEL_STATUS_TRAVEL || status == TravelStatus::TRAVEL_STATUS_WORK;
    bool const targetMatch = organic_turnin::IsOwnQuestRpgTarget(travel->GetEntry(), entry, true, tripActive);
    if (targetMatch || travel->IsGroupCopy() || travel->IsForced())
        return;

    Player* bot = ai->GetBot();
    bool const stillActive = relation->IsActive(bot, PlayerTravelInfo(bot));
    if (!ai::EndInvalidTakerTrip(true, true, true, targetMatch, false, false, stillActive))
        return;

    travel->NoteQuestTravelFailure(quest_travel_recovery::Failure::Unreachable, "invalid_taker");
    travel->SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
}

void RpgHelper::BeforeExecute()
{
    LowActivityEndInvalidTakerTrip(ai, guidP()); // LOW_ACTIVITY_FIX_20261104

    // QUEST_TURNIN_DIAG_20261027: before anything changes; organic only, cheap
    // checks first (switch, owner), throttled per bot.
    if (owner && sPlayerbotAIConfig.organicQuestDiag && IsOrganicRpgBot(ai))
        QuestTurnInDiag();

    bot->SetSelectionGuid(guidP());

    setFacingTo(guidP());

    setFacing(guidP());
}

// TURNIN_RELIABLE_N1_20261025
bool ai::IsOrganicRpgBot(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    return bot && bot->GetSession() && !ai->HasRealPlayerMaster() &&
        sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
}

bool RpgHelper::HasValidTurnIn()
{
    GuidPosition target = guidP();
    if (!target.IsCreature() && !target.IsGameObject())
        return false;

    int32 const entry = target.IsCreature() ? (int32)target.GetEntry() : -1 * (int32)target.GetEntry();
    return AI_VALUE2(bool, "can turn in quest npc", entry);
}

int32 RpgHelper::TurnInFailures()
{
    return AI_VALUE2(int32, "manual int", "turnin keep");
}

// QUEST_TURNIN_PRIO_20261027
bool ai::OrganicOwnQuestRpgTarget(PlayerbotAI* ai, bool& questStepValid)
{
    questStepValid = false;
    AiObjectContext* context = ai->GetAiObjectContext();

    GuidPosition target = AI_VALUE(GuidPosition, "rpg target");
    if (!target.IsCreature() && !target.IsGameObject())
        return false;

    TravelTarget* travel = AI_VALUE(TravelTarget*, "travel target");
    if (!travel)
        return (questStepValid = FollowerTurnInActiveTarget(ai, target)); // FOLLOWER_TURNIN_V4_20261029

    QuestRelationTravelDestination const* relation = dynamic_cast<QuestRelationTravelDestination const*>(travel->GetDestination());
    bool const taker = relation && relation->GetPurpose() == TravelDestinationPurpose::QuestTaker;
    bool const giver = relation && relation->GetPurpose() == TravelDestinationPurpose::QuestGiver;
    TravelStatus const status = travel->GetStatus();
    bool const tripActive = status == TravelStatus::TRAVEL_STATUS_TRAVEL || status == TravelStatus::TRAVEL_STATUS_WORK;

    int32 const entry = target.IsCreature() ? (int32)target.GetEntry() : -1 * (int32)target.GetEntry();
    if (!organic_turnin::IsOwnQuestRpgTarget(travel->GetEntry(), entry, taker || giver, tripActive))
    {
        // FOLLOWER_TURNIN_V4_20261029: a follower has no own taker trip; its
        // valid in-range taker counts as its quest target (hand-in first).
        if (FollowerTurnInActiveTarget(ai, target))
        {
            questStepValid = true;
            return true;
        }
        return false;
    }

    questStepValid = taker ? AI_VALUE2(bool, "can turn in quest npc", entry) : AI_VALUE2(bool, "can accept quest npc", entry);
    return true;
}

// FOLLOWER_TURNIN_V4_20261029 (FollowerTurnIn.h)
bool ai::FollowerTurnInApplies(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!group) // cheap checks first: solo bots and leaders return here
        return false;

    bool const leader = group->IsLeader(bot->GetObjectGuid());
    if (leader)
        return false;

    return follower_turnin::Applies(IsOrganicRpgBot(ai), ai->HasRealPlayerMaster(), true, leader);
}

bool ai::FollowerTurnInTargetValid(PlayerbotAI* ai, GuidPosition target)
{
    if (!target.IsCreature() && !target.IsGameObject())
        return false;

    Player* bot = ai->GetBot();
    if (target.getMapId() != bot->GetMapId())
        return false;

    Player* leader = ai->GetGroupMaster();
    if (!leader || leader == bot || leader->GetMapId() != bot->GetMapId() || !leader->IsInWorld())
        return false;

    // Distances first; the hand-in lookup only for a taker in range.
    if (!follower_turnin::CandidateValid(true, target.distance(bot), bot->GetDistance(leader)))
        return false;

    if (target.IsHostileTo(bot))
        return false;

    AiObjectContext* context = ai->GetAiObjectContext();
    int32 const entry = target.IsCreature() ? (int32)target.GetEntry() : -1 * (int32)target.GetEntry();
    return AI_VALUE2(bool, "can turn in quest npc", entry);
}

bool ai::FollowerTurnInActiveTarget(PlayerbotAI* ai, GuidPosition target)
{
    if (!FollowerTurnInApplies(ai))
        return false;

    AiObjectContext* context = ai->GetAiObjectContext();
    bool const keep = organic_turnin::KeepActive(AI_VALUE2(int32, "manual int", "turnin keep"));
    return follower_turnin::ActiveTarget(true, keep, keep && FollowerTurnInTargetValid(ai, target));
}

GuidPosition ai::FollowerTurnInPick(PlayerbotAI* ai)
{
    if (!FollowerTurnInApplies(ai))
        return GuidPosition();

    AiObjectContext* context = ai->GetAiObjectContext();
    bool const keep = organic_turnin::KeepActive(AI_VALUE2(int32, "manual int", "turnin keep"));
    bool const due = follower_turnin::PickDue(WorldTimer::getMSTime(), uint32(AI_VALUE2(int32, "manual int", "follower turnin ms")));
    if (!keep || !due)
        return GuidPosition();

    Player* bot = ai->GetBot();
    std::set<ObjectGuid>& ignoreList = AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target");
    GuidPosition best;
    float bestDistance = 0.0f;
    for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "possible rpg targets"))
    {
        if (!guid.IsCreature() && !guid.IsGameObject())
            continue;

        if (ignoreList.find(guid) != ignoreList.end()) // a target given up on stays ignored
            continue;

        GuidPosition candidate(guid, bot->GetMapId(), bot->GetInstanceId());
        if (!candidate || !FollowerTurnInTargetValid(ai, candidate))
            continue;

        float const distance = candidate.distance(bot);
        if (!best || distance < bestDistance)
        {
            best = candidate;
            bestDistance = distance;
        }
    }

    return follower_turnin::DirectPick(true, bool(best), keep, due) ? best : GuidPosition();
}

void ai::FollowerTurnInNotePick(PlayerbotAI* ai)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    uint32 const now = WorldTimer::getMSTime();
    SET_AI_VALUE2(int32, "manual int", "follower turnin ms", int32(now ? now : 1));
}

// QUEST_TURNIN_DIAG_20261027
void RpgHelper::QuestTurnInDiag()
{
    TravelTarget* travel = AI_VALUE(TravelTarget*, "travel target");
    QuestRelationTravelDestination const* relation = travel ? dynamic_cast<QuestRelationTravelDestination const*>(travel->GetDestination()) : nullptr;
    if (!relation)
        return;

    GuidPosition target = guidP();
    if (!target.IsCreature() && !target.IsGameObject())
        return;

    int32 const entry = target.IsCreature() ? (int32)target.GetEntry() : -1 * (int32)target.GetEntry();
    // Only at the own quest giver/taker (the npc of the active trip).
    if (entry != travel->GetEntry())
        return;

    uint32 const now = WorldTimer::getMSTime();
    int32 const last = AI_VALUE2(int32, "manual int", "turnin diag ms");
    if (!organic_turnin::TurnInDiagDue(now, uint32(last), organic_turnin::TURNIN_DIAG_INTERVAL_MS))
        return;
    SET_AI_VALUE2(int32, "manual int", "turnin diag ms", int32(now ? now : 1));

    bool const taker = relation->GetPurpose() == TravelDestinationPurpose::QuestTaker;
    uint32 const questId = relation->GetQuestId();
    bool questStepValid = false;
    bool const own = OrganicOwnQuestRpgTarget(ai, questStepValid);
    bool const canTurnIn = AI_VALUE2(bool, "can turn in quest npc", entry);
    bool const canAccept = AI_VALUE2(bool, "can accept quest npc", entry);

    auto const it = bot->getQuestStatusMap().find(questId);
    bool const known = it != bot->getQuestStatusMap().end();
    bool const complete = known && it->second.m_status == QUEST_STATUS_COMPLETE;
    bool const rewarded = known && it->second.m_rewarded;
    float const distance = AI_VALUE2(float, "distance", "rpg target");
    std::string const chosen = owner->getName();

    char const* reason = organic_turnin::NoQuestStepReason(own, taker, canTurnIn, canAccept, complete, rewarded,
        bot->IsInCombat(), distance, INTERACTION_DISTANCE * 1.5f, organic_turnin::IsQuestRpgAction(chosen));

    Log::Instance().out(LOG_BOT_DIAG, "[QuestTurnInDiag] event=rpg_at_quest_target bot=%s guid=%u level=%u quest=%u entry=%d kind=%s action=\"%s\" relevance=%.4f prio=%u canTurnIn=%u canAccept=%u dialog=%u qstatus=%u rewarded=%u dist=%.1f combat=%u travelStatus=%u next=\"%s\" turninKeep=%d reason=%s map=%u x=%.1f y=%.1f",
        bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), questId, entry, taker ? "taker" : "giver",
        chosen.c_str(), owner->getRelevance(), (own && questStepValid) ? 1u : 0u, canTurnIn ? 1u : 0u, canAccept ? 1u : 0u,
        DialogStatusValue::getDialogStatus(bot, entry, 0), known ? uint32(it->second.m_status) : 0u, rewarded ? 1u : 0u,
        distance, bot->IsInCombat() ? 1u : 0u, uint32(travel->GetStatus()),
        AI_VALUE(std::string, "next rpg action").c_str(), TurnInFailures(), reason,
        bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY());
}

void RpgHelper::AfterExecute(bool doDelay, bool waitForGroup, std::string nextAction)
{
    uint32 goToDifferentTargetChance = 10;
    if (ai->HasRealPlayerMaster() || bot->GetGroup())
        goToDifferentTargetChance = 30;

    // TURNIN_RELIABLE_N1_20261025: the roll is made exactly as before; only when
    // it hits does an organic bot with a valid hand-in here keep "rpg".
    if (nextAction == "rpg" && urand(0, 100) < goToDifferentTargetChance)
    {
        bool const organic = IsOrganicRpgBot(ai); // others: no hand-in lookup at all
        if (organic_turnin::AllowCancelRoll(organic, organic && HasValidTurnIn(), organic ? TurnInFailures() : 0))
            nextAction = "rpg cancel";
        else
            ai::botdiag::TraceBehavior(ai, "rpg_turnin_keep", "cancel roll skipped");
    }
    
    SET_AI_VALUE(std::string, "next rpg action", nextAction);
    ai::botdiag::TraceBehavior(ai, "rpg_next", nextAction.c_str());

    if(doDelay)
        setDelay(waitForGroup);
}

// RPG_REPEAT_GUARD_20261122 (RpgRepeatGuard.h): idle time per rpg target in
// two manual ints; time-based, so hibernated bots (one update per ~14.5 s)
// end their visit at the same wall-clock limit as responsive ones.
static uint32 RpgIdleTargetKey(GuidPosition const& guidP)
{
    uint64 const raw = guidP.GetRawValue();
    uint32 const key = uint32(raw ^ (raw >> 32));
    return key ? key : 1;
}

void RpgHelper::AfterIdleExecute()
{
    uint32 const now = uint32(time(nullptr));
    rpg_repeat::IdleStep const step = rpg_repeat::NoteIdleAction(
        uint32(AI_VALUE2(int32, "manual int", "rpg idle target")), uint32(AI_VALUE2(int32, "manual int", "rpg idle since")),
        RpgIdleTargetKey(guidP()), now, sPlayerbotAIConfig.rpgMaxIdleTime);
    SET_AI_VALUE2(int32, "manual int", "rpg idle target", int32(step.target));
    SET_AI_VALUE2(int32, "manual int", "rpg idle since", int32(step.since));

    if (step.cancel)
    {
        // Same hand-in keep as the native cancel roll (TURNIN_RELIABLE_N1).
        bool const organic = IsOrganicRpgBot(ai);
        if (organic_turnin::AllowCancelRoll(organic, organic && HasValidTurnIn(), organic ? TurnInFailures() : 0))
        {
            AfterExecute(true, false, "rpg cancel");
            return;
        }
    }

    AfterExecute();
}

void RpgHelper::setFacingTo(GuidPosition guidPosition)
{
    if (!sPlayerbotAIConfig.turnInRpg)
        return;

    //sServerFacade.SetFacingTo(bot, guidPosition.GetWorldObject());
    MotionMaster& mm = *bot->GetMotionMaster();
    bot->SetFacingTo(bot->GetAngle(guidPosition.GetWorldObject(bot->GetInstanceId())));
    bot->m_movementInfo.RemoveMovementFlag(MovementFlags(MOVEFLAG_SPLINE_ENABLED | MOVEFLAG_FORWARD));
}

void RpgHelper::setFacing(GuidPosition guidPosition)
{
    if (!sPlayerbotAIConfig.turnInRpg)
        return;

    if (!guidPosition.IsUnit())
        return;

    if (guidPosition.IsPlayer())
        return;


    Unit* unit = guidPosition.GetUnit(bot->GetInstanceId());

    if (unit->IsMoving())
        return;

    MotionMaster& mm = *unit->GetMotionMaster();
    unit->SetFacingTo(unit->GetAngle(bot));
    unit->m_movementInfo.RemoveMovementFlag(MovementFlags(MOVEFLAG_SPLINE_ENABLED | MOVEFLAG_FORWARD));
}

void RpgHelper::resetFacing(GuidPosition guidPosition)
{
    if (!sPlayerbotAIConfig.turnInRpg)
        return;

    if (!guidPosition.IsCreature())
        return;

    Creature* unit = guidPosition.GetCreature(bot->GetInstanceId());

    if (unit->IsMoving())
        return;

    CreatureData const* data = guidPosition.GetCreatureData();

    if (data)
    {
        unit->SetFacingTo(data->position.orientation);
        sRandomPlayerbotMgr.AddFacingFix(bot->GetMapId(),bot->GetInstanceId(), guidPosition);
    }
}

void RpgHelper::setDelay(bool waitForGroup)
{
    if ((!ai->HasRealPlayerMaster() && !bot->GetGroup()) || (bot->GetGroup() && bot->GetGroup()->IsLeader(bot->GetObjectGuid()) && waitForGroup))
        ai->SetActionDuration(sPlayerbotAIConfig.rpgDelay);       
    else
        ai->SetActionDuration(sPlayerbotAIConfig.rpgDelay / 5);
}

// QUEST_RPG_FOCUS_R6_20261024 (OrganicQuestCycle.h): an organic TESTBOT on its
// own (no group, no real player master) waits RpgDelay / 5 after a quest
// accept or hand-in, like a group member. setDelay already ran; RNDBOT,
// group leaders (they wait for the group) and real-master bots keep it.
void RpgHelper::setQuestDelay()
{
    if (ai->HasRealPlayerMaster() || bot->GetGroup() || !bot->GetSession())
        return;

    if (!sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
        return;

    ai->SetActionDuration(organic_quest::QuestRpgDelayMs(true, sPlayerbotAIConfig.rpgDelay));
}

bool RpgEmoteAction::Execute(Event& event)
{
    rpg->BeforeExecute();

    Unit* unit = rpg->guidP().GetUnit(bot->GetInstanceId());

    uint32 type;

    if (unit && unit->GetEntry() == 620)
    {
        type = TEXTEMOTE_CHICKEN;
        WorldPacket data(SMSG_TEXT_EMOTE);
        data << type;
        data << 1;
        data << rpg->guidP();
        bot->GetSession()->HandleTextEmoteOpcode(data);
    }
    else
        type = TalkAction::GetRandomEmote(rpg->guidP().GetUnit(bot->GetInstanceId()));

    WorldPacket p1;
    p1 << rpg->guid();
    bot->GetSession()->HandleGossipHelloOpcode(p1);

    bot->HandleEmoteCommand(type);

    if (type != TEXTEMOTE_CHICKEN)
        rpg->AfterIdleExecute(); // RPG_REPEAT_GUARD_20261122
    else if(unit && !bot->GetNPCIfCanInteractWith(rpg->guidP(), UNIT_NPC_FLAG_QUESTGIVER) && AI_VALUE(TravelTarget*, "travel target")->GetEntry() == 620)
        rpg->AfterExecute(true,false, "rpg emote");

    DoDelay();

    return true;
}

bool RpgCancelAction::Execute(Event& event)
{
    ai::botdiag::TraceBehavior(ai, "rpg_cancel", event.getSource().c_str());
    rpg->OnCancel();

    if (!urand(0,3) || AI_VALUE(GuidPosition, "rpg target").GetEntry() != AI_VALUE(TravelTarget*, "travel target")->GetEntry() || AI_VALUE(TravelTarget*, "travel target")->GetStatus() != TravelStatus::TRAVEL_STATUS_WORK) //1 out of 4 to ignore current travel target after cancel.
    {
        // TURNIN_RELIABLE_N1_20261025: an organic bot does not ignore a giver it
        // can hand a quest in to now (bounded by the keep counter).
        bool const organic = IsOrganicRpgBot(ai); // others: no hand-in lookup at all
        if (organic_turnin::AllowIgnoreOnCancel(organic, organic && rpg->HasValidTurnIn(), organic ? rpg->TurnInFailures() : 0))
            AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target")); 
        else
            ai::botdiag::TraceBehavior(ai, "rpg_turnin_keep", "ignore skipped");
    }

    // RPG_REPEAT_GUARD_20261122: remember the target left (bounded, expires
    // after RpgRevisitDelay s) so an idle visit is not chosen again at once;
    // the idle clock starts over at the next target.
    if (GuidPosition const left = AI_VALUE(GuidPosition, "rpg target"))
        AI_VALUE(rpg_repeat::RecentTargets&, "rpg recent targets").Note(left.GetRawValue(), uint32(time(nullptr)), sPlayerbotAIConfig.rpgRevisitDelay);
    RESET_AI_VALUE2(int32, "manual int", "rpg idle target");
    RESET_AI_VALUE2(int32, "manual int", "rpg idle since");

    RESET_AI_VALUE(GuidPosition, "rpg target"); rpg->AfterExecute(false, false, ""); DoDelay(); 
    RESET_AI_VALUE2(int32, "manual int", "rpg ai chat line");
    RESET_AI_VALUE2(std::string, "manual string", "llmcontext rpg");
    
    return true;
};

// TURNIN_RELIABLE_N1_20261025
void RpgEndQuestAction::OnQuestAction(bool done)
{
    if (!IsOrganicRpgBot(ai))
        return;

    int32 const failures = rpg->TurnInFailures();
    int32 const next = organic_turnin::NextFailures(failures, done);
    if (next != failures)
        SET_AI_VALUE2(int32, "manual int", "turnin keep", next);

    // QUEST_TURNIN_EXEC_DIAG_20261027: phase (b) executed + (c) rewarded in
    // memory, for the own taker trip only; organic + OrganicQuestDiag, one line
    // per bot per minute. Logging only, no behaviour change.
    if (sPlayerbotAIConfig.organicQuestDiag)
        LogEndQuestExec(done, failures, next);
}

// QUEST_TURNIN_EXEC_DIAG_20261027
void RpgEndQuestAction::LogEndQuestExec(bool done, int32 keepBefore, int32 keepAfter)
{
    TravelTarget* travel = AI_VALUE(TravelTarget*, "travel target");
    QuestRelationTravelDestination const* relation = travel ? dynamic_cast<QuestRelationTravelDestination const*>(travel->GetDestination()) : nullptr;
    if (!relation || relation->GetPurpose() != TravelDestinationPurpose::QuestTaker)
        return;

    GuidPosition target = rpg->guidP();
    int32 const entry = target.IsCreature() ? (int32)target.GetEntry() : -1 * (int32)target.GetEntry();
    if (entry != travel->GetEntry())
        return;

    uint32 const now = WorldTimer::getMSTime();
    int32 const last = AI_VALUE2(int32, "manual int", "turnin exec diag ms");
    if (!organic_turnin::TurnInDiagDue(now, uint32(last), organic_turnin::TURNIN_DIAG_INTERVAL_MS))
        return;
    SET_AI_VALUE2(int32, "manual int", "turnin exec diag ms", int32(now ? now : 1));

    uint32 const questId = relation->GetQuestId();
    auto const it = bot->getQuestStatusMap().find(questId);
    bool const known = it != bot->getQuestStatusMap().end();
    bool const rewardedMem = known && it->second.m_rewarded;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    // CanRewardQuest(quest, false) sends nothing; only asked when nothing was rewarded.
    int const canReward = (!rewardedMem && quest) ? (bot->CanRewardQuest(quest, false) ? 1 : 0) : -1;

    Log::Instance().out(LOG_BOT_DIAG, "[QuestTurnInDiag] event=end_quest_exec bot=%s guid=%u level=%u quest=%u entry=%d executed=%u rewardedMem=%u qstatusMem=%u canReward=%d choices=%u result=%s turninKeep=%d->%d xp=%u money=%u dist=%.1f map=%u x=%.1f y=%.1f",
        bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), questId, entry, done ? 1u : 0u, rewardedMem ? 1u : 0u,
        known ? uint32(it->second.m_status) : 0u, canReward, quest ? uint32(quest->GetRewChoiceItemsCount()) : 0u,
        organic_turnin::EndQuestExecResult(done, rewardedMem), keepBefore, keepAfter,
        bot->GetUInt32Value(PLAYER_XP), bot->GetMoney(), AI_VALUE2(float, "distance", "rpg target"),
        bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY());
}

bool RpgTaxiAction::Execute(Event& event)
{
    rpg->BeforeExecute();

    GuidPosition guidP = rpg->guidP();

    ai->Unmount();

    uint32 node = sObjectMgr.GetNearestTaxiNode(guidP.getX(), guidP.getY(), guidP.getZ(), guidP.getMapId(), bot->GetTeam());

    // RandomBotNativeTaxi: random bots pay their own fare; MovementAction::UseTaxi
    // still credits it for a bot that has the gold or taxi cheat.
    bool const paidFlight = sPlayerbotAIConfig.randomBotNativeTaxi && sRandomPlayerbotMgr.IsRandomBot(bot);

    std::vector<uint32> nodes;
    for (uint32 i = 0; i < sTaxiPathStore.GetNumRows(); ++i)
    {
        TaxiPathEntry const* entry = sTaxiPathStore.LookupEntry(i);
        if (entry && entry->from == node && (bot->m_taxi.IsTaximaskNodeKnown(entry->to) || bot->isTaxiCheater()))
        {
            // Only destinations usable by the bot's own faction. Previously
            // the sole check was whether the flight point is KNOWN - but with
            // "AllFlightPaths = 1" (or isTaxiCheater) every node counts as
            // known, including the enemy's. The randomly drawn destination
            // therefore flew bots straight into enemy towns, where they landed
            // at the flight master (observed live: Alliance bots in The
            // Crossroads and Orgrimmar, Horde bots in Stormwind).
            // A flight point is only usable by a faction if it has a mount
            // entry for it - the same check the core does in
            // ObjectMgr::GetNearestTaxiNode.
            TaxiNodesEntry const* toNode = sObjectMgr.GetTaxiNodeEntry(entry->to);
            if (!toNode || !toNode->MountCreatureID[bot->GetTeam() == ALLIANCE ? 1 : 0])
                continue;

            // RandomBotNativeTaxi: an ambient flight is paid like a player's.
            if (paidFlight && entry->price > bot->GetMoney())
                continue;

            nodes.push_back(i);
        }
    }

    if (nodes.empty())
    {
        sLog.outError("Bot %s - No flight paths available", bot->GetName());
        return false;
    }

    uint32 path = nodes[urand(0, nodes.size() - 1)];
    uint32 money = bot->GetMoney();

    TaxiPathEntry const* entry = sTaxiPathStore.LookupEntry(path);
    if (!entry)
        return false;

    TaxiNodesEntry const* nodeFrom = sTaxiNodesStore.LookupEntry(entry->from);
    TaxiNodesEntry const* nodeTo = sTaxiNodesStore.LookupEntry(entry->to);
    if (!nodeFrom || !nodeTo)
        return false;

    Creature* flightMaster = bot->GetNPCIfCanInteractWith(guidP, UNIT_NPC_FLAG_FLIGHTMASTER);
    if (!flightMaster)
    {
        sLog.outError("Bot %s cannot talk to flightmaster (%zu location available)", bot->GetName(), nodes.size());
        return false;
    }
    // Keep the existing ambient free-flight policy, but use the SAME native
    // eligibility/discovery adapter as purposeful travel. Restore funds on
    // rejection too; the former early return leaked the temporary credit.
    if (!paidFlight)
        bot->SetMoney(uint32(std::min<uint64>(uint64(money) + entry->price, UINT32_MAX)));
    bool const activated = MovementAction::UseTaxi(ai, path, true, flightMaster);
    if (!paidFlight)
        bot->SetMoney(money);
    if (!activated)
    {
        sLog.outError("Bot %s cannot fly %u (%zu location available)", bot->GetName(), path, nodes.size());
        return false;
    }

#ifdef MANGOSBOT_TWO
    bot->ResolvePendingMount();
#endif

    sLog.outDetail("Bot #%d <%s> is flying from %s to %s (%zu location available)", bot->GetGUIDLow(), bot->GetName(), nodeFrom->name[0], nodeTo->name[0], nodes.size());
    rpg->AfterExecute();

    DoDelay();

    return true;
}

bool RpgDiscoverAction::Execute(Event& event)
{
    rpg->BeforeExecute();

    GuidPosition guidP = rpg->guidP();

    uint32 node = sObjectMgr.GetNearestTaxiNode(guidP.getX(), guidP.getY(), guidP.getZ(), guidP.getMapId(), bot->GetTeam());

    if (!node)
        return false;

    Creature* flightMaster = bot->GetNPCIfCanInteractWith(guidP, UNIT_NPC_FLAG_FLIGHTMASTER);

    if (!flightMaster)
        return false;

    rpg->AfterExecute(true, true);

    DoDelay();

    return bot->GetSession()->SendLearnNewTaxiNode(flightMaster);    
}

bool RpgHealAction::Execute(Event& event)
{
    bool retVal = false;

    rpg->BeforeExecute();
    
    switch (bot->getClass())
    {
    case CLASS_PRIEST:
        retVal = ai->DoSpecificAction("lesser heal on party", Event(), true);
        break;
    case CLASS_DRUID:
        retVal=ai->DoSpecificAction("healing touch on party", Event(), true);
        break;
    case CLASS_PALADIN:
        retVal=ai->DoSpecificAction("holy light on party", Event(), true);
        break;
    case CLASS_SHAMAN:
        retVal=ai->DoSpecificAction("healing wave on party", Event(), true);
        break;
    }

    rpg->AfterExecute(true, false);

    DoDelay();

    return retVal;
}

bool RpgUseAction::isUseful()
{
    GuidPosition guidP = rpg->guidP();

    switch (guidP.GetEntry())
    {
        case 190767: {

            //Do not get in cart if miner is moving some other bot. (This is a core bug, minecart will head to other more distant miner if it exists).
            Creature* creature = nullptr;
            MaNGOS::NearestCreatureEntryWithLiveStateInObjectRangeCheck creature_check(*bot, 28841, true, false, 500.0f, true);
            MaNGOS::CreatureLastSearcher<MaNGOS::NearestCreatureEntryWithLiveStateInObjectRangeCheck> searcher(creature, creature_check);
            Cell::VisitGridObjects(bot, searcher, 500.0f);

            if (!creature || guidP.distance(creature) > 300.0f)
                return true;

            return false;
        }            
    }

    return true;
}


bool RpgAIChatAction::isUseful()
{
    GuidPosition guidP = rpg->guidP();

    if (!guidP.IsUnit())
        return false;

    return true;
}

bool RpgAIChatAction::SpeakLine()
{
    if (packets.empty())
        return false;

    delayedPacket delPacket = packets.front();
    WorldPacket packet = delPacket.first;
    uint32 delay = delPacket.second;
    uint8 type, chatTag;
    uint32 lang, senderNameLength, messageLength;
    ObjectGuid senderGuid, targetGuid;
    std::string senderName, message;

    packet.rpos(0);
    packet >> type;
    packet >> lang;

    switch (type)
    {
    case CHAT_MSG_MONSTER_WHISPER:
    case CHAT_MSG_RAID_BOSS_WHISPER:
    case CHAT_MSG_RAID_BOSS_EMOTE:
    case CHAT_MSG_MONSTER_EMOTE:
        packet >> senderGuid; //Deviation from standards. To support emotes.
        packet >> senderNameLength;
        packet >> senderName;
        packet >> targetGuid;
        break;

    case CHAT_MSG_SAY:
    case CHAT_MSG_PARTY:
    case CHAT_MSG_YELL:
        packet >> senderGuid;
        packet >> senderGuid;
        break;

    case CHAT_MSG_MONSTER_SAY:
    case CHAT_MSG_MONSTER_YELL:
        packet >> senderGuid;
        packet >> senderNameLength;
        packet >> senderName;
        packet >> targetGuid;
        break;
    default:
        packet >> senderGuid;
        break;
    }

    packet >> messageLength;
    packet >> message;

    packet >> chatTag;

    if (bot->GetObjectGuid() == senderGuid)
    {
        if (type == CHAT_MSG_EMOTE)
            bot->TextEmote(message.c_str());
        else
            bot->Say(message.c_str(), lang);
        message = bot->GetName() + std::string(": ") + message;
    }
    else
    {
        Unit* unit = ai->GetUnit(senderGuid);

        if (unit)
        {
            if (type == CHAT_MSG_MONSTER_EMOTE)
            {
                std::string emote = unit->GetName() + std::string(" ") + message;
                unit->MonsterTextEmote(emote.c_str(), bot);
            }
            else
            {
                unit->MonsterSay(message.c_str(), lang, bot);               
            }
            
            message = unit->GetName() + std::string(": ") + message;
        }
    }

    if (message.find("d:") == std::string::npos)
    {
        std::string llmContext = AI_VALUE(std::string, "manual string::llmcontext rpg");
        llmContext = llmContext + " " + message;
        PlayerbotLLMInterface::LimitContext(llmContext, llmContext.size());
        SET_AI_VALUE(std::string, "manual string::llmcontext rpg", llmContext);
    }

    packets.pop();

    this->SetDuration(uint32(delay/1000.0f));

    return true;
}

bool RpgAIChatAction::WaitForLines()
{
    if (!futPackets.valid())
        return false;

    if (futPackets.wait_for(std::chrono::seconds(0)) == std::future_status::timeout)
        return true;

    for (auto delayedReply : futPackets.get())
        packets.push(delayedReply);

    return false;
}

bool RpgAIChatAction::RequestNewLines()
{
    if (packets.size())
        return false;

    if (futPackets.valid())
        return false;

    int32 chatLine = AI_VALUE2(int32, "manual int", "rpg ai chat line");

    if (chatLine == -1)
        return false;

    if (chatLine == 0)
        chatLine = urand(5, 11);

    bool botIstalking = (chatLine % 2 == 0);

    GuidPosition guidP = rpg->guidP();

    std::string llmContext = AI_VALUE2(std::string, "manual string", "llmcontext rpg");

    Unit* unit = guidP.GetUnit(bot->GetInstanceId());

    std::map<std::string, std::string> placeholders;
    if(botIstalking)
        ChatReplyAction::GetAIChatPlaceholders(placeholders, bot, unit);
    else
        ChatReplyAction::GetAIChatPlaceholders(placeholders, unit, bot);
    ChatReplyAction::GetAIChatPlaceholders(placeholders, bot, "bot");
    ChatReplyAction::GetAIChatPlaceholders(placeholders, unit, "unit", bot);

    std::string prePrompt = sPlayerbotAIConfig.llmPreRpgPrompt;

    if (AI_VALUE2(bool, "trigger active", "rpg start quest"))
        prePrompt += " <unit name> can offer <bot name> a new quest.";
    else if (AI_VALUE2(bool, "trigger active", "rpg end quest"))
        prePrompt += " <bot name> has just finished a quest for <unit name>.";

    if (AI_VALUE2(bool, "trigger active", "rpg repair"))
        prePrompt += " <unit name> can repair <bot name>'s broken equipment.";
    else if (AI_VALUE2(bool, "trigger active", "rpg sell"))
        prePrompt += " <bot name> has items <unit name> will buy.";
    else if (AI_VALUE2(bool, "trigger active", "rpg buy"))
        prePrompt += " <unit name> has items <bot name> wants to buy.";

    if (!placeholders["<unit gossip>"].empty())
        prePrompt += " <unit name>: <unit gossip>";

    // BOT_CHAT_BUDGET_20261019: the old random "ask about the zone / lore /
    // meaning of a chat" lines were not facts. The trigger sentences above
    // are the only topic, and only when that trigger is actually active.

    std::string postPompt;

    if (chatLine == 2)
        postPompt = "[<bot name> has to go. Say goodbye.]";

    postPompt += sPlayerbotAIConfig.llmPostPrompt;

    std::map<std::string, std::string> jsonFill;
    jsonFill["<pre prompt>"] = prePrompt;
    jsonFill["<prompt>"] = "";
    jsonFill["<post prompt>"] = postPompt;

    for (auto& prompt : jsonFill)
    {
        prompt.second = BOT_TEXT2(prompt.second, placeholders);
    }

    uint32 currentLength = jsonFill["<pre prompt>"].size() + jsonFill["<context>"].size() + jsonFill["<prompt>"].size() + llmContext.size();
    PlayerbotLLMInterface::LimitContext(llmContext, currentLength);
    jsonFill["<context>"] = llmContext;

    for (auto& prompt : jsonFill)
    {
        prompt.second = PlayerbotLLMInterface::SanitizeForJson(prompt.second);
    }

    for (auto& prompt : placeholders) //Sanitize now instead of earlier to prevent double Sanitation
    {
        prompt.second = PlayerbotLLMInterface::SanitizeForJson(prompt.second);
    }

    std::string startPattern, endPattern, deletePattern, splitPattern;
    startPattern = PlayerbotTextMgr::GetReplacePlaceholders(sPlayerbotAIConfig.llmResponseStartPattern, placeholders);
    endPattern = PlayerbotTextMgr::GetReplacePlaceholders(sPlayerbotAIConfig.llmResponseEndPattern, placeholders);
    deletePattern = PlayerbotTextMgr::GetReplacePlaceholders(sPlayerbotAIConfig.llmResponseDeletePattern, placeholders);
    splitPattern = PlayerbotTextMgr::GetReplacePlaceholders(sPlayerbotAIConfig.llmResponseSplitPattern, placeholders);

    std::string json = PlayerbotTextMgr::GetReplacePlaceholders(sPlayerbotAIConfig.llmApiJson, jsonFill);

    json = PlayerbotTextMgr::GetReplacePlaceholders(json, placeholders);

    WorldSession* session = bot->GetSession();

    bool debug = GetBotAI(bot)->HasStrategy("debug llm", BotState::BOT_STATE_NON_COMBAT);

    uint32 lang = bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH;

    WorldPacket chatTemplate, emoteTemplate, systemTemplate = ChatReplyAction::GetPacketTemplate(SMSG_CHAT_RESTRICTED, CHAT_MSG_MONSTER_WHISPER, bot, GetMaster());
    if (botIstalking)
    {
        chatTemplate = ChatReplyAction::GetPacketTemplate(SMSG_CHAT_RESTRICTED, CHAT_MSG_SAY, bot, nullptr);
        emoteTemplate = ChatReplyAction::GetPacketTemplate(SMSG_CHAT_RESTRICTED, CHAT_MSG_EMOTE, bot, nullptr);
    }
    else
    {
        chatTemplate = ChatReplyAction::GetPacketTemplate(SMSG_CHAT_RESTRICTED, CHAT_MSG_MONSTER_SAY, unit, bot);
        emoteTemplate = ChatReplyAction::GetPacketTemplate(SMSG_CHAT_RESTRICTED, CHAT_MSG_MONSTER_EMOTE, unit, bot);
    }

    // BOT_CHAT_BUDGET_20261019: this NPC line counts toward the same four
    // in-flight LLM generations as player and bot chat.
    uint64_t const flightKey = bot->GetObjectGuid().GetRawValue();
    // BOT_CHAT_BUDGET_FIX_20261019: NPC lines are background work and may
    // hold at most kMaxBackgroundInFlight slots, so real players keep room.
    if (!ai::bot_chat::Budget::Instance().TryAcquire(flightKey, false))
        return false;

    try
    {
        futPackets = std::async(std::launch::async, [flightKey, json, chatTemplate, emoteTemplate, systemTemplate, startPattern, endPattern, deletePattern, splitPattern, debug]()
        {
            struct Guard
            {
                uint64_t key;
                ~Guard() { ai::bot_chat::Budget::Instance().Release(key); }
            } guard{flightKey};
            return ChatReplyAction::GenerateResponsePackets(json, chatTemplate, emoteTemplate, systemTemplate, startPattern, endPattern, deletePattern, splitPattern, debug, std::string(), std::set<std::string>(), std::set<uint32>(), 0, 0, std::string(), false, std::string(), std::string());
        });
    }
    catch (...)
    {
        ai::bot_chat::Budget::Instance().Release(flightKey);
        return false;
    }

    if (!urand(0, 10))
        chatLine += urand(-2, 2) * 2;
    chatLine--;

    if (chatLine == 0)
        chatLine = -1;
    else
    {
        SET_AI_VALUE(std::string, "next rpg action", "rpg ai chat");
    }

    SET_AI_VALUE2(int32, "manual int", "rpg ai chat line", chatLine);

    return true;
}

bool RpgAIChatAction::Execute(Event& event)
{
    if (WaitForLines())
        return true;

    if (SpeakLine())
        return true;

    if (RequestNewLines())
        return true;

    return false;
}

void RpgAIChatAction::ManualChat(GuidPosition target, const std::string& line)
{  
    SET_AI_VALUE(GuidPosition, "rpg target", target);

    std::string llmContext = GAI_VALUE2(std::string, "global string", "llmcontext manual" + std::to_string(target.GetCounter()));

    if (line == "clear")
    {
        llmContext.clear();
        SET_GAI_VALUE2(std::string, "global string", "llmcontext manual" + std::to_string(target.GetCounter()), llmContext);
        bot->SendMessageToPlayer("<conversation restarted>");
        return;
    }
    else if (line == "undo")
    {
        Unit* unit = target.GetUnit(bot->GetInstanceId());
        uint32 lastBot = llmContext.rfind(bot->GetName() + std::string(":"));
        uint32 lastUnit = llmContext.rfind(unit->GetName() + std::string(":"));

        llmContext = llmContext.substr(0, std::max(lastBot,lastUnit));
        SET_GAI_VALUE2(std::string, "global string", "llmcontext manual" + std::to_string(target.GetCounter()), llmContext);
        bot->SendMessageToPlayer("<last message remove>");
        return;
    }
    else if (line == "impersonate")
    {
        SET_AI_VALUE2(int32, "manual int", "rpg ai chat line", 10);

        Unit* unit = target.GetUnit(bot->GetInstanceId());

        std::string unitLine = line.substr(12);

        if (line.find("*") == 0)
            unit->MonsterTextEmote(unitLine.c_str(), bot);
        else
            unit->MonsterSay(unitLine.c_str(), LANG_UNIVERSAL, bot);

        llmContext += std::string(" ") + bot->GetName() + std::string(":") + line;
        SET_GAI_VALUE2(std::string, "global string", "llmcontext manual" + std::to_string(target.GetCounter()), llmContext);
        return;
    }
    else if (line == "continue")
    {
        Unit* unit = target.GetUnit(bot->GetInstanceId());
        uint32 lastBot = llmContext.rfind(bot->GetName() + std::string(":"));
        uint32 lastUnit = llmContext.rfind(unit->GetName() + std::string(":"));

        if(lastBot < lastUnit)
            SET_AI_VALUE2(int32, "manual int", "rpg ai chat line", 11);
        else
            SET_AI_VALUE2(int32, "manual int", "rpg ai chat line", 12);
    }
    else
    {
        SET_AI_VALUE2(int32, "manual int", "rpg ai chat line", 11);

        if (line.find("*") == 0)
            bot->TextEmote(line);
        else
            bot->Say(line, LANG_UNIVERSAL);

        llmContext += std::string(" ") + bot->GetName() + std::string(":") + line;
    }

    SET_AI_VALUE(std::string, "manual string::llmcontext rpg", llmContext);
        

    RequestNewLines();

    futPackets.wait();

    WaitForLines();

    while (packets.size())
    {
        uint32 delay = packets.front().second;
        SpeakLine();

        if(packets.size())
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
    }

    llmContext = AI_VALUE(std::string, "manual string::llmcontext rpg");
    SET_GAI_VALUE2(std::string, "global string", "llmcontext manual" + std::to_string(target.GetCounter()), llmContext);
}

bool RpgTradeUsefulAction::IsTradingItem(uint32 entry)
{
    TradeData* trade = bot->GetTradeData();

    if (!trade)
        return false;

    for (uint8 i = 0; i < TRADE_SLOT_TRADED_COUNT; i++)
    {
        Item* tradeItem = trade->GetItem(TradeSlots(i));

        if (tradeItem && tradeItem->GetEntry() == entry)
            return true;;
    }

    return false;
}

bool RpgTradeUsefulAction::Execute(Event& event)
{
    rpg->BeforeExecute();

    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target");

    Player* player = guidP.GetPlayer();

    if (!player)
        return false;

    std::list<Item*> items = AI_VALUE(std::list<Item*>, "items useful to give");

    if (items.empty())
        return false;

    Item* item = items.front();

    std::ostringstream param;

    param << chat->formatWorldobject(player);
    param << " ";
    param << chat->formatItem(item);

    if (ai->IsRealPlayer() && !bot->GetTradeData()) //Start the trade from the other side to open the window
    {
        WorldPacket packet(CMSG_INITIATE_TRADE);
        packet << bot->GetObjectGuid();
        player->GetSession()->HandleInitiateTradeOpcode(packet);
    }

    if (!IsTradingItem(item->GetEntry()))
        ai->DoSpecificAction("trade", Event("rpg action", param.str().c_str()), true);

    bool isTrading = bot->GetTradeData();

    if (isTrading)
    {
        if (IsTradingItem(item->GetEntry())) //Did we manage to add the item to the trade?
        {
            if (bot->GetGroup() && bot->GetGroup()->IsMember(guidP))
                ai->TellPlayerNoFacing(GetMaster(), "You can use this " + chat->formatItem(item) + " better than me, " + player->GetName() + ".", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
            else
                bot->Say("You can use this " + chat->formatItem(item) + " better than me, " + player->GetName() + ".", (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));

            if (!urand(0, 4) || items.size() < 2) //Complete the trade if we have no more items to trade.
            {
                //bot->Say("End trade with" + chat->formatWorldobject(player), (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
                WorldPacket p;
                uint32 status = TRADE_STATUS_TRADE_ACCEPT;
                p << status;
                bot->GetSession()->HandleAcceptTradeOpcode(p);
            }
        }
        //else
        //   bot->Say("Start trade with" + chat->formatWorldobject(player), (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));

        ai->SetActionDuration(sPlayerbotAIConfig.rpgDelay);
    }

    rpg->AfterExecute(isTrading, true, isTrading ? "rpg trade useful" : "rpg");

    DoDelay();

    return isTrading;
}

bool RpgEnchantAction::Execute(Event& event)
{
    rpg->BeforeExecute();

    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target");

    Player* player = guidP.GetPlayer();

    if (!player)
        return false;

    if (!ai->IsSafe(player))
        return false;

    std::list<Item*> items = AI_VALUE(std::list<Item*>, "items useful to enchant");

    if (items.empty())
        return false;

    std::vector<uint32> enchantSpells = AI_VALUE(std::vector<uint32>, "enchant spells");

    //Needs more logic to pick best enchant to apply instead of a random one that's bette than current.
    std::shuffle(enchantSpells.begin(), enchantSpells.end(), *GetRandomGenerator());

    for (auto& spellId : enchantSpells)
    {
        Item* item = PAI_VALUE2(Item*, "item for spell", spellId);

        if (std::find(items.begin(), items.end(), item) == items.end())
            continue;

        std::ostringstream param;

        param << chat->formatWorldobject(bot);
        param << " ";
        param << chat->formatItem(item);

        ai->TellDebug(ai->GetMaster(), "enchanting" + param.str(), "debug rpg");

        if (IsRealPlayer(player) && !player->GetTradeData()) //Start the trade from the other side to open the window
        {
            ai->TellDebug(ai->GetMaster(), "open trade window", "debug rpg");
            WorldPacket packet(CMSG_INITIATE_TRADE);
            packet << player->GetObjectGuid();
            bot->GetSession()->HandleInitiateTradeOpcode(packet);
        }

        if (!player->GetTradeData() || !player->GetTradeData()->HasItem(item->GetObjectGuid()))
        {
            ai->TellDebug(ai->GetMaster(), "starting trade", "debug rpg");
            GetBotAI(player)->DoSpecificAction("trade", Event("rpg action", param.str().c_str()), true);
        }

        bool isTrading = bot->GetTradeData();

        if (isTrading)
        {
            if (player->GetTradeData()->HasItem(item->GetObjectGuid())) //Did we manage to add the item to the trade?
            {
                uint32 duration;
                Unit* target = nullptr;

                ai->TellDebug(ai->GetMaster(), "set enchant spell", "debug rpg");
                bool didCast = ai->CastSpell(spellId, target, item, true, &duration);

                if (didCast)
                {
                    ai->TellDebug(ai->GetMaster(), "accept trade", "debug rpg");
                    if (bot->GetGroup() && bot->GetGroup()->IsMember(guidP))
                        ai->TellPlayerNoFacing(GetMaster(), "Let me enchant this " + chat->formatItem(item) + " with " + chat->formatSpell(spellId) + " for you " + player->GetName() + ".", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
                    else
                        bot->Say("Let me enchant this " + chat->formatItem(item) + " with " + chat->formatSpell(spellId) + " for you " + player->GetName() + ".", (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));

                    WorldPacket p;
                    uint32 status = TRADE_STATUS_TRADE_ACCEPT;
                    p << status;
                    bot->GetSession()->HandleAcceptTradeOpcode(p);
                }
            }

            ai->SetActionDuration(sPlayerbotAIConfig.rpgDelay);            
        }

        rpg->AfterExecute(isTrading, true, isTrading ? "rpg enchant" : "rpg");

        DoDelay();

        return isTrading;
    }

    return false;
}

bool RpgDuelAction::isUseful()
{
    // do not offer duel in non pvp areas
    if (sPlayerbotAIConfig.IsInPvpProhibitedZone(sServerFacade.GetAreaId(bot)))
        return false;

    // Players can only fight a duel with each other outside (=not inside dungeons and not in capital cities)
    AreaTableEntry const* casterAreaEntry = GetAreaEntryByAreaID(sServerFacade.GetAreaId(bot));
    if (casterAreaEntry && !(casterAreaEntry->flags & AREA_FLAG_DUEL))
    {
        // Dueling isn't allowed here
        return false;
    }

    return true;
}

bool RpgDuelAction::Execute(Event& event)
{
    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target");

    Player* player = guidP.GetPlayer();

    if (!player)
        return false;   

    return ai->DoSpecificAction("cast", Event("rpg action", chat->formatWorldobject(player) + " 7266"), true);
}

bool RpgItemAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target"), objectGuidP;

    if (sServerFacade.isMoving(bot))
    {
        ai->StopMoving();
        rpg->AfterExecute(true, false, "rpg item");
        return true;
    }

    GameObject* gameObjectTarget = nullptr;
    Unit* unitTarget = nullptr;
    if (guidP.IsUnit())
    {
        unitTarget = guidP.GetUnit(bot->GetInstanceId());
    }
    else if (guidP.IsGameObject())
    {
        gameObjectTarget = guidP.GetGameObject(bot->GetInstanceId());
    }

    std::list<Item*> questItems = AI_VALUE2(std::list<Item*>, "inventory items", "quest");

    bool used = false;
    for (Item* item : questItems)
    {
        if (AI_VALUE2(bool, "can use item on", Qualified::MultiQualify({ std::to_string(item->GetProto()->ItemId),guidP.to_string() }, ",")))
        {
            if (gameObjectTarget)
            {
                used = UseItem(requester, item->GetEntry(), gameObjectTarget);
            }
            else
            {
                used = UseItem(requester, item->GetEntry(), unitTarget);
            }
        }
    }

    if (used && !GetDuration())
    {
        SetDuration(sPlayerbotAIConfig.globalCoolDown);
    }

    if (!used)
    {
        TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
        TravelDestination* dest = target ? target->GetDestination() : nullptr;
        auto* questDest = dynamic_cast<QuestTravelDestination*>(dest);
        if (questDest && quest_probe::Watched(questDest->GetQuestId()))
            quest_probe::Note(bot, questDest->GetQuestId(), quest_probe::ItemFail,
                target->GetPosition() ? target->Distance(bot) : -1.f, dest->GetEntry(), "RpgItem");
    }

    return used;
}

bool RpgSpellClickAction::Execute(Event& event)
{
    rpg->BeforeExecute();

    GuidPosition guidP = rpg->guidP();

#ifdef MANGOSBOT_TWO
    if (!guidP.IsCreatureOrVehicle())
#endif
        return false;
   
    bool result = ai->HandleSpellClick(guidP);
    
    rpg->AfterExecute(result);
    DoDelay();
    
    return result;
}
