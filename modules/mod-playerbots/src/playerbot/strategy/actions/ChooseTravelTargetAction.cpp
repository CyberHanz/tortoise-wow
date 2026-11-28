
#include "playerbot/playerbot.h"
#include "playerbot/QuestRewardUnique.h" // STALL_UNIQUE_REWARD_20261123
#include "playerbot/strategy/values/DeadValues.h"
#include "playerbot/ResurrectionSickness.h" // RESURRECTION_SICKNESS_WAIT_20261121
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include <vector>
#include <cstring>
#include "playerbot/QuestGoTravel.h"
#include "playerbot/strategy/values/QuestValues.h"
#include "playerbot/QuestTakerSelection.h"
#include "playerbot/QuestTakerPriority.h"
#include "playerbot/QuestTravelRecovery.h"
#include "playerbot/LootObjectStack.h"
#include "ChooseTravelTargetAction.h"
#include "playerbot/DeeprunRequestDiag.h" // DRT_REQ_DIAG_20261127 (TEMP)
#include "playerbot/ExplorationQuestTravel.h" // NEED_QUEST_OBJECTIVE_SPLIT_20261106
#include "playerbot/ExplorationAtGeneric.h" // EXPLORATION_AT_GENERIC_20261106
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/values/TravelValues.h"
#include "playerbot/strategy/values/SharedValueContext.h"
#include "playerbot/strategy/values/GuildValues.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/strategy/values/MaintenanceValues.h" // GROUP_TRAVEL_SHARE_20261127
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/QuestProbeDiag.h"
#include "playerbot/LlmBehaviorDirector.h"
#include "playerbot/DeathLoopGuard.h"
#include "playerbot/TravelNode.h"
#include "Guild/GuildMgr.h"
#include "playerbot/AmmoRestockPolicy.h" // HUNTER_AMMO_FIX_C2_20261018
#include "playerbot/TravelDeadlockRecovery.h" // TRAVEL_DEADLOCK_RECOVERY_20261024
#include "playerbot/TemplateRangeGate.h" // TEMPLATE_RANGE_C1_20261025
#include "playerbot/QuestReturnPolicy.h" // MINE_ROUTE_M5_20261025
#include "playerbot/FacilityTravelLimit.h" // FACILITY_TRAVEL_LIMIT_20261030
#include "playerbot/TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031
#include "playerbot/GroupObjectiveProgressWiring.h" // GROUP_OBJECTIVE_PROGRESS_20261121
#include "playerbot/ClassQuestPriority.h" // CLASS_QUEST_PRIORITY_20261121
#include "playerbot/QuestTakerCondition.h" // QUEST_TAKER_CONDITION_20261122
#include "playerbot/ClassQuestTrainerPlan.h" // CLASS_QUEST_TRAINER_PLAN_20261121
#include "playerbot/strategy/values/BudgetValues.h" // CLASS_QUEST_TRAINER_PLAN_20261121
#include "playerbot/strategy/values/TrainerValues.h" // CLASS_QUEST_TRAINER_PLAN_20261121
#include <memory> // MINE_ROUTE_M5_20261025
#include <iomanip>
#include <cstdio> // ORGANIC_DIAG_M6_20261025
#include <unordered_set>
#include <algorithm> // QUEST_REQSOURCE_TRAVEL_FIX_20261107
#include <optional> // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2

using namespace ai;

static_assert(travel_report_purpose::QuestPurposeMask == ((uint32)TravelDestinationPurpose::QuestGiver |
    (uint32)TravelDestinationPurpose::QuestAllObjective | (uint32)TravelDestinationPurpose::QuestTaker),
    "TravelReportPurpose.h quest mask must match TravelDestinationPurpose");
static_assert(resurrection_sickness::TravelPurposeBlocked(
    (uint32)TravelDestinationPurpose::QuestGiver | (uint32)TravelDestinationPurpose::QuestAllObjective |
    (uint32)TravelDestinationPurpose::QuestTaker | (uint32)TravelDestinationPurpose::Grind |
    (uint32)TravelDestinationPurpose::Boss | (uint32)TravelDestinationPurpose::GatherSkinning |
    (uint32)TravelDestinationPurpose::GatherMining | (uint32)TravelDestinationPurpose::GatherHerbalism |
    (uint32)TravelDestinationPurpose::GatherFishing | (uint32)TravelDestinationPurpose::Explore),
    "sickness blocks quest, grind, boss, gather and explore");
static_assert(!resurrection_sickness::TravelPurposeBlocked(
    (uint32)TravelDestinationPurpose::GenericRpg | (uint32)TravelDestinationPurpose::Trainer |
    (uint32)TravelDestinationPurpose::Repair | (uint32)TravelDestinationPurpose::Vendor |
    (uint32)TravelDestinationPurpose::AH | (uint32)TravelDestinationPurpose::Mail),
    "sickness leaves repair, vendor, mail, trainer and rpg");

inline std::string GetTravelPurposeName(std::string purpose)
{
    if (Qualified::isValidNumberString(purpose) && TravelDestinationPurposeName.find(TravelDestinationPurpose(stoi(purpose))) != TravelDestinationPurposeName.end())
        return TravelDestinationPurposeName.at(TravelDestinationPurpose(stoi(purpose)));

    if (purpose.empty())
        return "quest";

    return purpose;
}

// HUNTER_AMMO_FIX_C2_20261018: the purpose a report names for a target that
// did not come from the search just consumed (TravelReportPurpose.h). Empty
// for ReportSource::Search: ReportTravelTarget then uses the search purpose.
std::string ChooseTravelTargetAction::ReportPurposeFor(travel_report_purpose::ReportSource source, TravelDestination* destination)
{
    uint32 const purposeBits = destination ? (uint32)destination->GetPurpose() : 0;

    switch (travel_report_purpose::ChooseLabel(source, purposeBits))
    {
    case travel_report_purpose::LabelKind::Quest:
        return "quest";
    case travel_report_purpose::LabelKind::DestinationPurpose:
        return GetTravelPurposeName(std::to_string(purposeBits));
    case travel_report_purpose::LabelKind::SearchPurpose:
    default:
        return std::string();
    }
}

// FACILITY_TRAVEL_LIMIT_20261030 (FacilityTravelLimit.h): does the facility
// limit apply to a search with this key (request qualifier / "future travel
// purpose") for this bot? Cheap string check first, the account lookup last.
static bool FacilityTravelLimitApplies(PlayerbotAI* ai, Player* bot, std::string const& key)
{
    auto const& cfg = sPlayerbotAIConfig.facilityTravel;
    if (!cfg.enabled || !facility_travel::IsLimitedSearch(key) || !bot->GetSession())
        return false;

    // TESTBOT_LEVELING_V1_20261031: second tier above MaxLevel (EffectiveConfig).
    return facility_travel::LimitApplies(sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()),
        ai->HasActivePlayerMaster(), bot->GetLevel(), facility_travel::EffectiveConfig(bot->GetLevel(), cfg));
}

// DRT_REQ_DIAG_20261127 (TEMP): one line per consumed search of a watched bot.
static void DrtSearchLine(Player* bot, char const* result, std::string const& purpose, PartitionedTravelList const* list, std::string const& extra)
{
    if (!drt_req_diag::Watched(bot))
        return;
    std::size_t points = 0;
    if (list)
        for (auto const& [partition, partitionPoints] : *list)
            points += partitionPoints.size();
    drt_req_diag::Line(bot, std::string("search result=") + result + " purpose=" + (purpose.empty() ? "-" : purpose) +
        " ranges=" + (list ? std::to_string(list->size()) : std::string("-")) + " points=" + std::to_string(points) +
        (extra.empty() ? std::string() : " " + extra));
}

bool ChooseTravelTargetAction::Execute(Event& event)
{
    TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");

    if(travelTarget->GetStatus() != TravelStatus::TRAVEL_STATUS_PREPARE)
        return false;

    Player* requester = event.getOwner() ? event.getOwner() : (GetMaster() ? GetMaster() : bot);
    FutureDestinations* futureDestinations = AI_VALUE(FutureDestinations*, "future travel destinations");
    std::string futureTravelPurpose = AI_VALUE2(std::string, "manual string", "future travel purpose");
    std::string futureTravelPurposeName = GetTravelPurposeName(futureTravelPurpose);
    uint32 targetRelevance = AI_VALUE2(int, "manual int", "future travel relevance");
    bool const turnInOnlySearch = futureTravelPurpose == "quest" && AI_VALUE2(bool, "manual bool", "future travel turn in only");

    // HUNTER_AMMO_FIX_C2_20261018: this search ends without a target. Its
    // purpose describes nothing any more and is cleared, so no later report
    // (refresh, group copy, reset, go) can inherit it. searchRan: the search
    // came back (or threw) without a usable target; for an ammo vendor search
    // that starts the ten-minute back-off (AmmoRestockPolicy.h).
    auto endSearchWithoutTarget = [&](bool searchRan)
    {
        if (searchRan && turnInOnlySearch)
            travelTarget->NoteTurnInSearchFailed();
        if (searchRan && futureTravelPurpose == AmmoRestock::SearchPurpose)
            SET_AI_VALUE2(int32, "manual int", AmmoRestock::SearchFailedAtValue, int32(time(nullptr)));
        // FACILITY_TRAVEL_LIMIT_20261030: nothing within reach; the request
        // for this facility rests for FacilityTravel.BackoffMinutes.
        if (searchRan && FacilityTravelLimitApplies(ai, bot, futureTravelPurpose))
        {
            SET_AI_VALUE2(int32, "manual int", facility_travel::BackoffValueName(futureTravelPurpose), int32(time(nullptr)));
            sPlayerbotAIConfig.logEvent(ai, "FacilityTravelLimited", futureTravelPurposeName,
                std::to_string(uint32(facility_travel::EffectiveConfig(bot->GetLevel(), sPlayerbotAIConfig.facilityTravel).maxDistance)));
        }
        SET_AI_VALUE2(std::string, "manual string", "future travel purpose", std::string());
    };

    if (!futureDestinations->valid())
    {
        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "choose_travel_target", "no_search_result"); // TRAVEL_STEP_DIAG_20261015
        DrtSearchLine(bot, "invalid_future", futureTravelPurpose, nullptr, std::string()); // DRT_REQ_DIAG_20261127 (TEMP)
        travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_NONE);
        context->ClearValues("no active travel destinations");
        endSearchWithoutTarget(false);
        return false;
    }

    if (IsTravelSearchPending(*futureDestinations))
        return false;

    PartitionedTravelList destinationList;
    try
    {
        destinationList = futureDestinations->get();
    }
    catch (const std::exception& error)
    {
        // The failed future is consumed. Leave PREPARE through the native retry
        // path instead of throwing through the owning map's update barrier.
        sLog.outError("Playerbot travel search failed for bot %u: %s", bot->GetGUIDLow(), error.what());
        DrtSearchLine(bot, "exception", futureTravelPurpose, nullptr, error.what()); // DRT_REQ_DIAG_20261127 (TEMP)
        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "choose_travel_target", "search_failed"); // TRAVEL_STEP_DIAG_20261015
        travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_NONE);
        context->ClearValues("no active travel destinations");
        endSearchWithoutTarget(true);
        return false;
    }

    {
        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "choose_travel_target", "search_consumed"); // TRAVEL_STEP_DIAG_20261015
        travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_NONE);
    }

    // LLM quest plan: the quest of the plan step this search was made for, if any.
    uint32 const plannedQuest = sPlayerbotAIConfig.llmBehaviorEnabled ? sLlmBehaviorDirector.TakePlannedQuest(ai) : 0;

    ai->TellDebug(ai->GetMaster(), "Got " + std::to_string(destinationList.size()) + " new destination ranges for " + futureTravelPurposeName, "debug travel");

    TravelTarget newTarget = TravelTarget(ai);

    if (futureTravelPurpose == "pvp")
        newTarget.SetForced(true);

    if (AI_VALUE2(std::string, "manual string", "future travel condition") == "should travel named::guild meeting")
    {
        newTarget.SetForced(true);
        newTarget.SetRelevance(std::max<uint32>(targetRelevance, 199u));
    }
    else if (AI_VALUE2(std::string, "manual string", "future travel condition") == "should travel named::guild order")
    {
        newTarget.SetForced(true);
        newTarget.SetRelevance(std::max<uint32>(targetRelevance, 198u));
    }
    else
    {
        newTarget.SetRelevance(targetRelevance);
    }

    // QUEST_TRAVEL_RECOVERY_20261016: was this a quest search narrowed to
    // quest takers only? Set by RequestQuestTravelTargetAction every time it
    // starts a search, so it always describes the search consumed here.
    QuestLevelingDiag::TravelApplyNote applyNote;
    if (!SetBestTarget(requester, &newTarget, destinationList, true, &applyNote))
    {
        // A hand-in-only search that found nothing usable must not block the
        // ordinary quest search (objectives, pick-ups, other quest takers):
        // that one value is shared by every quest request. It backs off the
        // hand-in-only search instead; any other failed search is unchanged.
        if (quest_travel_recovery::FailedSearchBlocksQuestTravel(turnInOnlySearch))
            SET_AI_VALUE2(bool, "no active travel destinations", futureTravelPurpose, true);
        ai->TellDebug(ai->GetMaster(), "No target set", "debug travel");

        // TEMPORARY, see the probe in RequestQuestTravelTargetAction. Destinations
        // came back and none of them was accepted - worth telling apart from "none
        // were offered", which looks identical from the outside.
        if (sRandomPlayerbotMgr.IsPinnedBot(bot->GetGUIDLow()))
            Log::Instance().out(LOG_BOT_DIAG, "QUESTPROBE: %s got %u destination ranges for '%s' and picked none",
                bot->GetName(), uint32(destinationList.size()), futureTravelPurpose.c_str());

        if (futureTravelPurposeName == "quest")
            QuestLevelingDiag::LogTravelApply(bot, applyNote.questId, applyNote.entry, applyNote.active,
                applyNote.reason ? applyNote.reason : "none", applyNote.dist);

        // DRT_REQ_DIAG_20261127 (TEMP): applyNote holds the first refused point (SetBestTarget).
        DrtSearchLine(bot, "none", futureTravelPurpose, &destinationList,
            std::string("reject=") + (applyNote.reason ? applyNote.reason : "none") + " reject_active=" + std::to_string(applyNote.active ? 1 : 0) +
            " quest=" + std::to_string(applyNote.questId) + " entry=" + std::to_string(applyNote.entry) +
            " dist=" + std::to_string(int32(applyNote.dist)) + " condition=" + AI_VALUE2(std::string, "manual string", "future travel condition"));

        endSearchWithoutTarget(true);
        return false;
    }

    // UNDERGROUND_NAVMESH_FIX_20261102: the target before the change, for the
    // plan step retry reset below.
    TravelDestination* const previousDestination = travelTarget->GetDestination();
    WorldPosition const* const previousPoint = travelTarget->GetPosition();
    bool const previousPointValid = previousPoint != nullptr;
    WorldPosition const previousPointValue = previousPointValid ? *previousPoint : WorldPosition();

    setNewTarget(requester, &newTarget, travelTarget);

    // DRT_REQ_DIAG_20261127 (TEMP): the pick and the status it left (setNewTarget may refuse it).
    if (drt_req_diag::Watched(bot))
    {
        TravelDestination* const picked = newTarget.GetDestination();
        WorldPosition const* const pickedPoint = newTarget.GetPosition();
        DrtSearchLine(bot, "picked", futureTravelPurpose, &destinationList,
            "dest=\"" + (picked ? picked->GetTitle() : std::string("none")) + "\" entry=" + std::to_string(picked ? picked->GetEntry() : 0) +
            " dest_map=" + std::to_string(pickedPoint ? pickedPoint->getMapId() : 0) +
            " dist=" + std::to_string(pickedPoint ? int32(newTarget.Distance(bot)) : -1) +
            " status_after=" + drt_req_diag::StatusName(uint32(travelTarget->GetStatus())) +
            " condition=" + AI_VALUE2(std::string, "manual string", "future travel condition"));
    }

    // HUNTER_AMMO_FIX_C2_20261018: a found ammo vendor ends the back-off.
    if (futureTravelPurpose == AmmoRestock::SearchPurpose)
        SET_AI_VALUE2(int32, "manual int", AmmoRestock::SearchFailedAtValue, 0);

    // FACILITY_TRAVEL_LIMIT_20261030: a facility in reach ends the back-off.
    if (facility_travel::IsLimitedSearch(futureTravelPurpose))
        SET_AI_VALUE2(int32, "manual int", facility_travel::BackoffValueName(futureTravelPurpose), 0);

    if (turnInOnlySearch)
        travelTarget->NoteTurnInSearchSelected(); // QUEST_TRAVEL_RECOVERY_20261016

    // A target chosen for an LLM plan step starts with a clean move retry
    // count. CopyTarget keeps the previous target's, which would count that
    // target's failed moves against this one.
    // UNDERGROUND_NAVMESH_FIX_20261102: only for a really different
    // destination or point (same rule as TravelTarget::CopyTarget). The same
    // target chosen again keeps its count.
    WorldPosition const* const newPoint = travelTarget->GetPosition();
    bool const samePoint = previousDestination == travelTarget->GetDestination() &&
        (newPoint == previousPoint || (newPoint && previousPointValid && *newPoint == previousPointValue));
    if (plannedQuest && !samePoint)
        if (QuestTravelDestination* dest = dynamic_cast<QuestTravelDestination*>(travelTarget->GetDestination()))
            if (dest->GetQuestId() == plannedQuest)
                travelTarget->SetRetry(true, 0);
    
    return true;
}

bool ChooseTravelTargetAction::isUseful()
{
    // SICKNESS_GRAVEYARD_HOLD_20261121: do not install a prepared search.
    // ChooseGroupTravelTargetAction reaches this too, so a group copy waits.
    if (ResurrectionSicknessBlocksActivity(bot))
        return false;

    if (!ai->AllowActivity(TRAVEL_ACTIVITY))
        return false;

    if (!AI_VALUE(bool, "can move around"))
        return false;

    if (AI_VALUE(bool, "travel target active"))
        return false;

    return true;
}

// GROUP_OBJECTIVE_PROGRESS_20261121: withMembers also counts a near group
// member that is still short. Not for a group copy: a remembered copy would
// be resumed in place of the next copy of the leader's target.
static bool QuestObjectiveStillShort(Player* bot, QuestObjectiveTravelDestination* dest, bool withMembers)
{
    if (!bot || !dest)
        return false;
    Quest const* quest = sObjectMgr.GetQuestTemplate(dest->GetQuestId());
    if (!quest)
        return false;
    bool const memberShort = withMembers && !exploration_quest_travel::IsAreaTriggerQuestEntry(dest->GetEntry());
    auto it = bot->getQuestStatusMap().find(quest->GetQuestId());
    if (it == bot->getQuestStatusMap().end() || it->second.m_rewarded || it->second.m_status != QUEST_STATUS_INCOMPLETE)
        return memberShort && group_objective_progress::AnyNearMemberShort(bot, quest, dest->GetObjective(), false);
    // EXPLORATION_AT_GENERIC_20261106: an areatrigger objective stays short
    // until m_explored, also when the kill/item counts sharing its index are
    // met (mixed quest) or absent (pure explore). Then an interrupted AT trip
    // is remembered and resumed after a fight, death or other errand.
    if (exploration_quest_travel::IsAreaTriggerQuestEntry(dest->GetEntry()))
        return exploration_at::ObjectiveStillShort(true, exploration_quest_travel::NeedsExploreObjective(
            quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT), true, it->second.m_explored), 0, 0);
    uint32 const index = dest->GetObjective();
    if (index >= QUEST_OBJECTIVES_COUNT)
        return false;
    if (quest->ReqItemCount[index] > it->second.m_itemcount[index])
        return true;
    if (quest->ReqCreatureOrGOCount[index] > it->second.m_creatureOrGOcount[index])
        return true;
    return memberShort && group_objective_progress::AnyNearMemberShort(bot, quest, index, false);
}

// FOLLOWER_TURNIN_V4_20261029 (QuestTakerSelection.h): a trip to a member
// taker for a quest id this gated organic TESTBOT leader was already rewarded
// for. Cheap checks first; everyone else returns false here.
static bool MemberTakerTripFor(PlayerbotAI* ai, Player* bot, TravelDestination* destination, uint32& questId)
{
    QuestRelationTravelDestination* relation = dynamic_cast<QuestRelationTravelDestination*>(destination);
    if (!relation || relation->GetPurpose() != TravelDestinationPurpose::QuestTaker)
        return false;

    Group* group = bot->GetGroup();
    if (!group || !group->IsLeader(bot->GetObjectGuid()))
        return false;

    questId = relation->GetQuestId();
    bool const organic = bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    // Rewarded and not in the own log again (a repeatable own turn-in is not
    // a member-taker trip).
    bool const travelerRewarded = bot->GetQuestRewardStatus(questId) && bot->FindQuestSlot(questId) >= MAX_QUEST_LOG_SIZE;
    return IsMemberTakerTrip(BoundedMemberTakerApplies(organic, ai->HasRealPlayerMaster(), true), true, travelerRewarded);
}

static bool MemberTakerTripDue(PlayerbotAI* ai, uint32 questId)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    std::string const q = std::to_string(questId);
    return MemberTakerOfferDue(uint32(time(nullptr)), uint32(AI_VALUE2(int32, "manual int", "member taker at " + q)),
        AI_VALUE2(int32, "manual int", "member taker n " + q));
}

static void NoteMemberTakerTripStart(PlayerbotAI* ai, uint32 questId)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    std::string const q = std::to_string(questId);
    uint32 const now = uint32(time(nullptr));
    int32 const used = MemberTakerOffersUsed(now, uint32(AI_VALUE2(int32, "manual int", "member taker at " + q)),
        AI_VALUE2(int32, "manual int", "member taker n " + q));
    SET_AI_VALUE2(int32, "manual int", "member taker at " + q, int32(now));
    SET_AI_VALUE2(int32, "manual int", "member taker n " + q, used + 1);
}

void ChooseTravelTargetAction::setNewTarget(Player* requester, TravelTarget* newTarget, TravelTarget* oldTarget, const std::string& reportPurpose)
{
    // FOLLOWER_TURNIN_V4_20261029: every trip start to a member taker counts
    // (own search, group copy, reset). SetBestTarget already skips a member
    // taker whose budget is not due; this is the last check before applying.
    {
        uint32 memberTakerQuest = 0;
        bool const memberTakerTrip = newTarget && MemberTakerTripFor(ai, bot, newTarget->GetDestination(), memberTakerQuest);
        bool const continuation = memberTakerTrip && oldTarget && oldTarget->GetDestination() == newTarget->GetDestination() &&
            (oldTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_READY || oldTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL ||
             oldTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK);
        switch (ClassifyMemberTakerTrip(memberTakerTrip, continuation,
            memberTakerTrip && !continuation && MemberTakerTripDue(ai, memberTakerQuest)))
        {
        case MemberTakerTripStep::Refuse:
            ai->TellDebug(requester, "Member taker trip refused: budget for this quest not due", "debug travel");
            if (drt_req_diag::Watched(bot)) // DRT_REQ_DIAG_20261127 (TEMP)
                drt_req_diag::Line(bot, "refuse reason=member_taker quest=" + std::to_string(memberTakerQuest));
            return;
        case MemberTakerTripStep::Start:
            NoteMemberTakerTripStart(ai, memberTakerQuest);
            break;
        default:
            break;
        }
    }

    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): travel watchdog. An
    // organic TESTBOT's own pick of the same destination again without
    // progress (V1b: WatchdogProgressYards closer or near it; XP does not count) counts; at WatchdogRepeats picks over
    // WatchdogMinSeconds the destination is blacklisted and this trip is not
    // started. Forced trips, group copies and group followers: unchanged.
    if (newTarget && oldTarget && !newTarget->IsForced() && !newTarget->IsGroupCopy() && !testbot_leveling::IsGroupFollower(bot))
    {
        TravelDestination* const dest = newTarget->GetDestination();
        if (dest && !dynamic_cast<NullTravelDestination*>(dest) &&
            !oldTarget->ExhaustedCreaturePointAge(dest, newTarget->GetPosition(), WorldTimer::getMSTime()) &&
            testbot_leveling::WatchdogRefuses(ai, dest, dest->GetTitle(), newTarget->GetPosition() ? newTarget->Distance(bot) : -1.0f, "pick"))
        {
            ai->TellDebug(requester, "Travel watchdog: " + dest->GetTitle() + " picked again without progress, blacklisted", "debug travel");
            if (drt_req_diag::Watched(bot)) // DRT_REQ_DIAG_20261127 (TEMP)
                drt_req_diag::Line(bot, "refuse reason=watchdog dest=\"" + dest->GetTitle() + "\" entry=" + std::to_string(dest->GetEntry()));
            sTravelMgr.SetNullTravelTarget(oldTarget);
            oldTarget->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
            oldTarget->SetExpireIn(60 * IN_MILLISECONDS);
            RESET_AI_VALUE(bool, "travel target active");
            context->ClearValues("no active travel destinations");
            SET_AI_VALUE2(std::string, "manual string", "future travel detail", std::string());
            return;
        }
    }

    QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "set_new_target", "new_target"); // TRAVEL_STEP_DIAG_20261015
    if (CanFreeMoveValue::CanFreeMoveTo(ai, newTarget->GetPosStr()))
        ReportTravelTarget(bot, requester, newTarget, oldTarget, reportPurpose);

    //If we are heading to a creature/npc clear it from the ignore list. 
    if (oldTarget && oldTarget == newTarget && newTarget->GetEntry())
    {
        std::set<ObjectGuid>& ignoreList = context->GetValue<std::set<ObjectGuid>&>("ignore rpg target")->Get();

        for (auto& i : ignoreList)
        {
            if (i.GetEntry() == newTarget->GetEntry())
            {
                ignoreList.erase(i);
            }
        }

        context->GetValue<std::set<ObjectGuid>&>("ignore rpg target")->Set(ignoreList);
    }

    // QUEST_PROBE_20261023: a watched quest left for a different destination.
    if (oldTarget && newTarget)
    {
        auto* fromQuest = dynamic_cast<QuestTravelDestination*>(oldTarget->GetDestination());
        if (fromQuest && fromQuest != newTarget->GetDestination() && quest_probe::Watched(fromQuest->GetQuestId()))
        {
            uint32 have = 0, need = 0;
            if (Quest const* quest = sObjectMgr.GetQuestTemplate(fromQuest->GetQuestId()))
            {
                auto status = bot->getQuestStatusMap().find(quest->GetQuestId());
                uint32 const index = dynamic_cast<QuestObjectiveTravelDestination*>(fromQuest)
                    ? static_cast<QuestObjectiveTravelDestination*>(fromQuest)->GetObjective() : 0;
                if (status != bot->getQuestStatusMap().end() && index < QUEST_OBJECTIVES_COUNT)
                {
                    // The wake, fountain and chest counters live on the creature
                    // or gameobject objective. The source item on the same quest
                    // is already 1/1 once it is in the bag.
                    if (quest->ReqCreatureOrGOCount[index])
                    {
                        have = status->second.m_creatureOrGOcount[index];
                        need = quest->ReqCreatureOrGOCount[index];
                    }
                    else if (index < QUEST_ITEM_OBJECTIVES_COUNT && quest->ReqItemCount[index])
                    {
                        have = status->second.m_itemcount[index];
                        need = quest->ReqItemCount[index];
                    }
                }
            }
            quest_probe::Note(bot, fromQuest->GetQuestId(), quest_probe::TargetLeft,
                oldTarget->GetPosition() ? oldTarget->Distance(bot) : -1.f, fromQuest->GetEntry(),
                "setNewTarget", have, need);
        }
    }

    // One interrupted objective, including a counter that is still zero.
    // A later distraction does not replace it. Resuming it clears it below.
    if (oldTarget && !oldTarget->GetRememberedObjective())
    {
        QuestObjectiveTravelDestination* leaving = dynamic_cast<QuestObjectiveTravelDestination*>(oldTarget->GetDestination());
        bool const sameDestination = leaving && newTarget && leaving == newTarget->GetDestination();
        bool const blocked = leaving && (oldTarget->IsWorkSuppressed(leaving) ||
            oldTarget->IsQuestTravelSuppressed(leaving) ||
            oldTarget->IsQuestStepSuppressed(leaving->GetQuestId(), quest_travel_recovery::Kind::Objective));
        if (quest_go_travel::RememberInterruptedObjective(leaving != nullptr, sameDestination,
            QuestObjectiveStillShort(bot, leaving, !oldTarget->IsGroupCopy()), blocked))
        {
            oldTarget->RememberObjective(leaving, oldTarget->GetPosition());
            quest_probe::Note(bot, leaving->GetQuestId(), quest_probe::Remembered,
                oldTarget->GetPosition() ? oldTarget->Distance(bot) : -1.f, leaving->GetEntry(), "setNewTarget");
        }
        else if (blocked)
            quest_probe::Note(bot, leaving->GetQuestId(), quest_probe::RecoveryBlocked,
                oldTarget->GetPosition() ? oldTarget->Distance(bot) : -1.f, leaving->GetEntry(), "setNewTarget");
    }

    // TURNIN_BACKOFF_N2_20261025: a finished taker trip that is left with the
    // quest still not handed in backs that taker off (organic own trips only,
    // see TravelTarget::NoteTakerMiss). One check per target change.
    if (oldTarget && newTarget)
        oldTarget->NoteTakerMiss(newTarget->GetDestination());

    //Actually apply the new target to the travel target used by the bot.
    oldTarget->CopyTarget(newTarget);

    if (oldTarget->GetRememberedObjective() && oldTarget->GetDestination() == oldTarget->GetRememberedObjective())
        oldTarget->ClearRememberedObjective();

    if (oldTarget->IsForced()) //Make sure travel goes into cooldown after getting to the destination.
        oldTarget->SetExpireIn(HOUR * IN_MILLISECONDS);

    if(!AI_VALUE2(std::string, "manual string", "future travel condition").empty())
        AI_VALUE(TravelTarget*, "travel target")->SetConditions({ AI_VALUE2(std::string, "manual string", "future travel condition")});

    if (QuestObjectiveTravelDestination* dest = dynamic_cast<QuestObjectiveTravelDestination*>(oldTarget->GetDestination()))
    {
        // NEED_QUEST_OBJECTIVE_SPLIT_20261106: AT trips must not expire when
        // concrete NeedQuestObjective goes false after kills/GO are done;
        // IsActive/NeedsExploreObjective already ends them when explored.
        if (!exploration_quest_travel::IsAreaTriggerQuestEntry(dest->GetEntry()))
        {
            std::string condition = "group or::{following party,need quest objective::{" + std::to_string(dest->GetQuestId()) + "," + std::to_string((uint8)dest->GetObjective()) + "}}";
            oldTarget->AddCondition(condition);
        }
        if (Quest const* q = sObjectMgr.GetQuestTemplate(dest->GetQuestId()))
            sPlayerbotAIConfig.logEvent(ai, "QuestTravelToObjective", q->GetTitle(), std::to_string(dest->GetQuestId()));
    }
    else if (QuestRelationTravelDestination* dest = dynamic_cast<QuestRelationTravelDestination*>(oldTarget->GetDestination()))
    {
        std::string condition, qualifier = std::to_string(dest->GetEntry());
        if (dest->GetPurpose() == TravelDestinationPurpose::QuestGiver)
        {
            // QUEST_SELECTION_FIX_20261018: the trip stays valid while THIS
            // quest can be taken (see QuestRelationTravelDestination::IsActive),
            // not while any quest of the giver can.
            std::string const questQualifier = qualifier + " " + std::to_string(dest->GetQuestId());
            condition = "group or::{following party,or::{can accept quest id::" + questQualifier + ",can accept quest low level id::" + questQualifier + "}}";
        }
        else if (Quest const* takerQuest = sObjectMgr.GetQuestTemplate(dest->GetQuestId());
                 takerQuest && quest_taker_condition::TakerConditionAcceptsRepeat(takerQuest->IsAutoComplete(), takerQuest->IsRepeatable()))
        {
            // QUEST_TAKER_CONDITION_20261122 (F4b): the core shows a repeatable
            // auto-complete quest as REWARD_REP, never REWARD2, so such a valid
            // taker trip also holds while "can repeat quest npc" is true.
            condition = "group or::{following party,or::{can turn in quest npc::" + qualifier + ",can repeat quest npc::" + qualifier + "}}";
        }
        else
            condition = "group or::{following party,can turn in quest npc::" + qualifier + "}";

        oldTarget->AddCondition(condition);
        if (Quest const* q = sObjectMgr.GetQuestTemplate(dest->GetQuestId()))
        {
            std::string eventName = (dest->GetPurpose() == TravelDestinationPurpose::QuestGiver) ? "QuestTravelToGiver" : "QuestTravelToTaker";
            sPlayerbotAIConfig.logEvent(ai, eventName, q->GetTitle(), std::to_string(dest->GetQuestId()));
        }

        if (dest->GetPurpose() != TravelDestinationPurpose::QuestGiver)
        {
            float const dist = oldTarget->GetPosition() ? oldTarget->Distance(bot) : -1.f;
            bool const active = dest->IsActive(bot, PlayerTravelInfo(bot));
            QuestLevelingDiag::LogTravelApply(bot, dest->GetQuestId(), dest->GetEntry(), active,
                active ? "ok" : QuestLevelingDiag::TakerInactiveClause(bot, dest), dist);
        }
    }

    oldTarget->SetStatus(TravelStatus::TRAVEL_STATUS_READY);

    //Clear rpg and attack/grind target. We want to travel, not hang around some more.
    RESET_AI_VALUE(GuidPosition,"rpg target");
    RESET_AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target");
    RESET_AI_VALUE(ObjectGuid,"attack target");
    RESET_AI_VALUE(bool, "travel target active");
    context->ClearValues("no active travel destinations");
    SET_AI_VALUE2(std::string, "manual string", "future travel detail", std::string());
};

//Tell the master what travel target we are moving towards.
//This should at some point be rewritten to be denser or perhaps logic moved to ->getTitle()
void ChooseTravelTargetAction::ReportTravelTarget(Player* bot, Player* requester, TravelTarget* newTarget, TravelTarget* oldTarget, const std::string& reportPurpose)
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    TravelDestination* destination = newTarget->GetDestination();

    TravelDestination* oldDestination;

    if (oldTarget)
        oldDestination = oldTarget->GetDestination();

    std::ostringstream out;

    if (newTarget->IsForced())
        out << "(Forced) ";
        
    std::string futureTravelPurpose = AI_VALUE2(std::string, "manual string", "future travel purpose");
    std::string futureTravelPurposeName = GetTravelPurposeName(futureTravelPurpose);

    std::string futureTravelCondition = AI_VALUE2(std::string, "manual string", "future travel condition");
    bool isGuildMeeting = futureTravelCondition == "should travel named::guild meeting";

    std::string futureTravelDetail = AI_VALUE2(std::string, "manual string", "future travel detail");

    std::string shortName = destination->GetShortName();    

    if (typeid(*destination) == typeid(NullTravelDestination))
    {
        out.clear();
        if (!oldDestination || typeid(*oldDestination) != typeid(NullTravelDestination))
            out << "Nowhere to travel. Idling a bit.";
    }
    else
    {
        if (newTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
        {
            out << "Currently";

            if (newTarget->GetPosition() && !newTarget->GetPosition()->getAreaName().empty())
            {
                if (destination->DistanceTo(bot) < 100.0f)
                    out << " in ";
                else
                    out << " near ";

                out << newTarget->GetPosition()->getAreaName();
            }
            else
                out << " traveling";
        }
        else
        {
            if (bot->GetGroup() && !ai->IsGroupLeader() && (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT)))
                out << "I want to travel";
            else if (newTarget->IsGroupCopy() && newTarget->GetGroupmember().GetPlayer())
                out << "Taking " << newTarget->GetGroupmember().GetPlayer()->GetName();
            else if (oldDestination && oldDestination == destination)
                out << "Continuing";
            else
                out << "Traveling";

            if (newTarget->GetPosition())
            {
                out << " " << round(newTarget->Distance(bot)) << "y";
                if (!newTarget->GetPosition()->getAreaName().empty())
                    out << " to " << newTarget->GetPosition()->getAreaName();
            }
        }

        if (shortName.find("quest") == 0)
        {
            QuestTravelDestination* QuestDestination = (QuestTravelDestination*)destination;
            out << " for " << QuestDestination->QuestTravelDestination::GetTitle();
            out << " to " << QuestDestination->GetTitle();
        }
        else if (shortName == "rpg")
        {
            out << " to " << destination->GetTitle();

            if (futureTravelPurpose == "city")
                out << " to hang around in the city";
            else if (futureTravelPurpose == "tabard")
                out << " to buy a tabard";
            else if (futureTravelPurpose == "petition")
                out << " to hand in a petition";
            else
                out << " to roleplay";
        }
        else
        {
            out << " to " << destination->GetTitle();
        }
    }

    if (newTarget->GetRetryCount(false))
        out << " (retry " << newTarget->GetRetryCount(false) << "/5)";
    if (out.str().empty())
        return;

    if (!isGuildMeeting)
        ai->TellPlayerNoFacing(requester, out, PlayerbotSecurityLevel::PLAYERBOT_SECURITY_TALK, false);

    if (!futureTravelDetail.empty())
        ai->TellDebug(requester, "Farming item: " + futureTravelDetail + " from " + destination->GetTitle(), "debug travel");

    std::string message = out.str().c_str();

    if (sPlayerbotAIConfig.hasLog("travel_map.csv"))
    {
        WorldPosition botPos(bot);
        WorldPosition destPos = *newTarget->GetPosition();

        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
        out << bot->GetName() << ",";
        out << std::fixed << std::setprecision(2);

        out << std::to_string(bot->getRace()) << ",";
        out << std::to_string(bot->getClass()) << ",";
        float subLevel = ai->GetLevelFloat();

        out << subLevel << ",";

        if (!destPos)
            destPos = botPos;

        botPos.printWKT({ botPos,destPos }, out, 1);

        if (typeid(*destination) == typeid(NullTravelDestination))
            out << "0,";
        else
            out << round(newTarget->GetDestination()->DistanceTo(botPos)) << ",";

        out << "new," << "\"" << destination->GetTitle() << "\",\"" << message << "\"";

        // HUNTER_AMMO_FIX_C2_20261018: the caller's purpose when given (see
        // ReportPurposeFor), else the purpose of the search just consumed.
        out << "," << (reportPurpose.empty() ? futureTravelPurposeName : reportPurpose);

        sPlayerbotAIConfig.log("travel_map.csv", out.str().c_str());        
    }
}

inline std::string PrintPartion(uint32 sqPartition)
{
    uint32 prevPartition = 0;
    for (auto& partition : travelPartitions)
    {
        if (sqrt(sqPartition) == partition)
            return std::to_string(prevPartition) + "-" + std::to_string(partition);

        prevPartition = partition;
    }

    return "> " + std::to_string(prevPartition);
}

// Death loop guard (DeathLoopGuard.h): why this point must not become the
// travel target, or nullptr. Three checks, cheapest first:
//   destination  the bot was heading for it when it died in a zone
//   zone         the point itself lies in an active zone
//   route        the way there walks into an active zone. The first
//                `routeChecks` candidates get the real route (the node route the
//                movement code will use, TravelNodeMap::getFullPath); later ones,
//                or a point without a node route, the straight line.
// Costs nothing for a bot without an active zone (one value read, one loop
// over three slots). Runs on the bot's own update, never in the asynchronous
// destination search.
static char const* GetDeathLoopRejectReason(PlayerbotAI* ai, Player* bot, TravelDestination* destination, WorldPosition const& position, uint32& routeChecks)
{
    if (!sPlayerbotAIConfig.deathLoop.enabled || ai->IsRealPlayer())
        return nullptr;

    DeathLoopState* deathLoop = ai->GetAiObjectContext()->GetValue<DeathLoopState*>("death loop")->Get();
    time_t const now = time(nullptr);

    // DEATH_LOOP_GIVEUP_AVOID_20261030: a destination can now be avoided
    // without an active zone (corpse run given up, DeathLoopGuard.h). The
    // zone and route checks below still need a zone; without one they are
    // skipped, so no route is computed for that case.
    bool const activeZone = deathLoop->HasActiveZone(now);
    if ((!activeZone && !deathLoop->HasAvoidedDestination(now)) || !UsesConsistentDeathRecovery(ai))
        return nullptr;

    float const radius = sPlayerbotAIConfig.deathLoop.avoidRadius;

    if (deathLoop->IsDestinationAvoided(destination, now))
        return "death_loop_destination";

    if (!activeZone)
        return nullptr;

    if (deathLoop->ZoneAt(position.getMapId(), position.getX(), position.getY(), now, radius))
        return "death_loop_zone";

    WorldPosition const botPos(bot);
    std::vector<DeathLoopPoint> route;

    if (routeChecks < sPlayerbotAIConfig.deathLoop.routeChecks)
    {
        ++routeChecks;
        TravelPath path = sTravelNodeMap.getFullPath(botPos, position, bot);
        for (PathNodePoint const& point : path.getPath())
            route.push_back({ point.point.getMapId(), point.point.getX(), point.point.getY(), point.isWalkable() });
    }

    if (route.empty())
    {
        route.push_back({ botPos.getMapId(), botPos.getX(), botPos.getY(), true });
        route.push_back({ position.getMapId(), position.getX(), position.getY(), botPos.getMapId() == position.getMapId() });
    }

    if (deathLoop->RouteEntersZone(route, now, radius))
        return "death_loop_route";

    return nullptr;
}

// QUEST_CYCLE_20261022: this bot already has credit on that objective.
// CREATURE_WORK_RESPAWN_FIX_20261115. Runs only after owner-side selection.
// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P3: useGroupGate = the search's
// escape decision (group_travel_guard::UseGroupGate), passed by the callers.
static WorldPosition* SelectCreatureWorkPoint(PlayerbotAI* ai, Player* bot, TravelTarget const* recovery,
    TravelDestination* destination, PlayerTravelInfo const& info, bool useGroupGate)
{
    uint32 const now = WorldTimer::getMSTime();
    uint8 const startZone = TravelMgr::GetStartZoneLock(bot);
    WorldPosition const origin(bot);
    WorldPosition* best = nullptr;
    creature_work::PointRank bestRank{};
    auto rankPoint = [&](WorldPosition* point, creature_work::PointRank& rank)
    {
        auto const* guid = dynamic_cast<GuidPosition const*>(point);
        if (!guid || !guid->IsCreature() || guid->GetEntry() != uint32(destination->GetEntry()))
            return false;
        rank = {recovery->ExhaustedCreaturePointAge(destination, point, now),
            point->sqDistance(origin), creature_work::Tie(guid->GetCounter(), bot->GetGUIDLow())};
        return true;
    };
    auto eligible = [&](WorldPosition* point)
    {
        return sTravelMgr.IsLocationLevelValid(*point, info, uint32(destination->GetPurpose()), useGroupGate) &&
            !TravelMgr::IsLocationClearlyTooHigh(*point, bot->GetLevel()) &&
            !point->isEnemyHomeZoneFor(bot->GetTeam()) &&
            (!startZone || TravelMgr::IsInStartArea(startZone, bot->getClass(), *point, nullptr));
    };
    destination->VisitMapPointsWhile(origin, FLT_MAX, [&](WorldPosition* point)
    {
        creature_work::PointRank rank{};
        if (rankPoint(point, rank) && (!best || creature_work::Prefer(rank, bestRank)) && eligible(point))
        {
            best = point;
            bestRank = rank;
        }
        return true;
    });
    if (!best)
        return nullptr;

    uint32 routeChecks = 0;
    char const* rejected = GetDeathLoopRejectReason(ai, bot, destination, *best, routeChecks);
    if (!rejected)
        return best;
    if (std::strcmp(rejected, "death_loop_destination") == 0)
        return nullptr;

    // Only a rejected winner needs a second pass. Retain the partition
    // and ranking, and share one bounded route-check budget across retries.
    std::vector<std::pair<WorldPosition*, creature_work::PointRank>> alternatives;
    destination->VisitMapPointsWhile(origin, FLT_MAX, [&](WorldPosition* point)
    {
        creature_work::PointRank rank{};
        if (point != best && rankPoint(point, rank))
            alternatives.emplace_back(point, rank);
        return true;
    });
    std::stable_sort(alternatives.begin(), alternatives.end(), [](auto const& a, auto const& b)
    {
        return creature_work::Prefer(a.second, b.second);
    });
    return creature_work::FirstUsablePoint(alternatives, [&](WorldPosition* point)
    {
        return eligible(point) && !GetDeathLoopRejectReason(ai, bot, destination, *point, routeChecks);
    });
}

bool QuestObjectiveStarted(Player* bot, TravelDestination* destination)
{
    auto* objective = dynamic_cast<QuestObjectiveTravelDestination*>(destination);
    if (!objective || !bot)
        return false;

    auto it = bot->getQuestStatusMap().find(objective->GetQuestId());
    if (it == bot->getQuestStatusMap().end() || it->second.m_rewarded)
        return false;

    uint8 const index = objective->GetObjective();
    if (index >= QUEST_OBJECTIVES_COUNT)
        return false;

    return it->second.m_itemcount[index] > 0 || it->second.m_creatureOrGOcount[index] > 0;
}

// A started objective still has a point that route and work recovery are not
// holding back. One lookup per objective, only while choosing a target.
bool StartedObjectiveStillOpen(Player* bot, TravelTarget const* recovery)
{
    if (!bot)
        return false;

    // MINE_ROUTE_M5_20261025 (QuestReturnPolicy.h): organic TESTBOTs only count
    // objectives that are not done yet, at destinations IsPossible for them.
    bool const organic = bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    std::unique_ptr<PlayerTravelInfo> info;

    // A point of this objective the traveler's recovery does not hold back.
    auto destinationOpen = [&](uint32 questId, uint32 objective) -> bool
    {
        TravelDestinationPurpose const purpose = static_cast<TravelDestinationPurpose>(1u << (objective + 1));
        // TEMPLATE_RANGE_C1_20261025: organic TESTBOTs also check the
        // destinations from templates above the legacy RNDBOT range.
        DestinationList const* const lists[2] = {
            sTravelMgr.GetQuestDestinations(purpose, questId),
            template_range::SeesTemplateExtension(bot) ? sTravelMgr.GetOrganicOnlyQuestDestinations(purpose, questId) : nullptr };

        for (DestinationList const* points : lists)
        {
            if (!points || points->empty())
                continue;

            for (TravelDestination* destination : *points)
            {
                if (!destination)
                    continue;
                if (recovery && (recovery->IsWorkSuppressed(destination) || recovery->IsQuestTravelSuppressed(destination)))
                    continue;
                if (organic)
                {
                    if (!info)
                        info = std::make_unique<PlayerTravelInfo>(bot);
                    if (!quest_return::ObjectiveCountsAsOpen(true, false, destination->IsPossible(*info)))
                        continue;
                }
                return true;
            }
        }
        return false;
    };

    for (auto const& [questId, status] : bot->getQuestStatusMap())
    {
        if (status.m_rewarded || status.m_status != QUEST_STATUS_INCOMPLETE)
            continue;
        if (recovery && recovery->IsQuestStepSuppressed(questId, quest_travel_recovery::Kind::Objective))
            continue;

        Quest const* const questTemplate = organic ? sObjectMgr.GetQuestTemplate(questId) : nullptr;

        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
        {
            if (!status.m_itemcount[objective] && !status.m_creatureOrGOcount[objective])
                continue;

            bool const objectiveDone = questTemplate && quest_return::ObjectiveDone(status.m_itemcount[objective], questTemplate->ReqItemCount[objective],
                status.m_creatureOrGOcount[objective], questTemplate->ReqCreatureOrGOCount[objective]);
            if (organic && !quest_return::ObjectiveCountsAsOpen(true, objectiveDone, true))
                continue;

            if (destinationOpen(questId, objective))
                return true;
        }
    }

    // GROUP_OBJECTIVE_PROGRESS_20261121: an objective a near group member has
    // started and is still short of (per member) keeps the ordinary search too,
    // so the traveler's own turn-in does not pull the group away from it.
    bool memberOpen = false;
    group_objective_progress::ForEachNearMember(bot, [&](Player* member)
    {
        if (memberOpen || member == bot)
            return;
        for (auto const& [questId, status] : member->getQuestStatusMap())
        {
            if (status.m_rewarded || status.m_status != QUEST_STATUS_INCOMPLETE)
                continue;
            if (recovery && recovery->IsQuestStepSuppressed(questId, quest_travel_recovery::Kind::Objective))
                continue;
            Quest const* const questTemplate = sObjectMgr.GetQuestTemplate(questId);
            if (!questTemplate)
                continue;
            for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
            {
                if (!group_objective_progress::MemberStartedShort(true, status.m_itemcount[objective], questTemplate->ReqItemCount[objective],
                        status.m_creatureOrGOcount[objective], questTemplate->ReqCreatureOrGOCount[objective]))
                    continue;
                if (destinationOpen(questId, objective))
                {
                    memberOpen = true;
                    return;
                }
            }
        }
    });

    return memberOpen;
}

//Sets the target to the best destination.
bool ChooseTravelTargetAction::SetBestTarget(Player* requester, TravelTarget* target, PartitionedTravelList& partitionedList, bool onlyActive, QuestLevelingDiag::TravelApplyNote* note, bool groupCopy)
{
    (void)onlyActive;
    bool distanceCheck = true;
    std::unordered_map<TravelDestination*, bool> isActive;
    uint32 deathLoopRouteChecks = 0;

    bool hasTarget = false;

    // A failed timed quest is no longer deliverable. Dropping it puts the
    // status back so the giver can offer it again. The log is at most 25.
    std::vector<uint32> failedTimed;
    for (auto const& [questId, status] : bot->getQuestStatusMap())
    {
        if (status.m_rewarded || status.m_status != QUEST_STATUS_FAILED)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest || !quest_go_travel::RetryFailedTimedQuest(quest->GetLimitTime(), true, false))
            continue;
        failedTimed.push_back(questId);
    }
    for (uint32 questId : failedTimed)
        ai->DropQuest(questId);

    // A quest with LimitTime that can already be turned in goes first.
    // The quest log is at most 25 entries.
    std::unordered_set<uint32> timedTurnIn;
    for (auto const& [questId, status] : bot->getQuestStatusMap())
    {
        if (status.m_rewarded || status.m_status == QUEST_STATUS_FAILED)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        if (!quest || !quest_go_travel::TimedTurnInFirst(quest->GetLimitTime(), bot->CanRewardQuest(quest, false)))
            continue;
        timedTurnIn.insert(questId);
    }

    // The one interrupted objective comes back before a new search, unless a
    // timed delivery can be handed in or recovery has cooled this route.
    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2 (GroupTravelLevelGuard.h):
    // every adopted point - resumed objective, async search result, group copy -
    // is re-judged with the search's own predicates when the group floor of the
    // RouteSafety snapshot applies (TravelMgr::IsDestinationAdoptable). One
    // snapshot per call, taken only when a point actually needs the check.
    WorldPosition const adoptionCenter(requester ? requester : bot);
    std::optional<PlayerTravelInfo> adoptionInfo;
    auto destinationAdoptable = [&](TravelDestination* destination, WorldPosition* position, bool copied) -> bool
    {
        if (!destination || !position || target->IsForced())
            return true;
        if (!adoptionInfo)
            adoptionInfo.emplace(bot);
        if (!group_travel_guard::AdoptionCheckApplies(false, adoptionInfo->IsAutonomousGroupTravel(), copied,
                adoptionInfo->GetLevel(), adoptionInfo->GetAreaGateLevel()))
            return true;
        return TravelMgr::IsDestinationAdoptable(*position, *adoptionInfo, static_cast<uint32>(destination->GetPurpose()), adoptionCenter, copied); // _P3
    };

    TravelTarget* live = AI_VALUE(TravelTarget*, "travel target");
    if (live && live->GetRememberedObjective() && live->GetRememberedPosition())
    {
        QuestObjectiveTravelDestination* remembered = dynamic_cast<QuestObjectiveTravelDestination*>(live->GetRememberedObjective());
        bool const routeBlocked = remembered && (live->IsWorkSuppressed(remembered) ||
            live->IsQuestTravelSuppressed(remembered) ||
            live->IsQuestStepSuppressed(remembered->GetQuestId(), quest_travel_recovery::Kind::Objective));
        bool const blocked = !remembered || routeBlocked;
        bool const stillShort = QuestObjectiveStillShort(bot, remembered, !groupCopy);
        if (!quest_go_travel::ResumeInterruptedObjective(remembered != nullptr, stillShort, !timedTurnIn.empty(), blocked))
        {
            if (routeBlocked)
                quest_probe::Note(bot, remembered->GetQuestId(), quest_probe::RecoveryBlocked,
                    live->GetRememberedPosition() ? live->GetRememberedPosition()->distance(WorldPosition(bot)) : -1.f,
                    remembered->GetEntry(), "SetBestTarget");
            if (!stillShort || blocked)
                live->ClearRememberedObjective();
        }
        else
        {
            // TESTBOT_LEVELING_V1_20261031 (V1b): a resumed objective follows
            // the grey quest trip rule too; otherwise the normal search runs.
            WorldPosition* resumePoint = live->GetRememberedPosition();
            if (!target->IsForced() && !target->IsGroupCopy() &&
                live->ExhaustedCreaturePointAge(remembered, resumePoint, WorldTimer::getMSTime()))
            {
                // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P3: escape-aware level
                // gate, from the one adoption snapshot of this call.
                if (!adoptionInfo)
                    adoptionInfo.emplace(bot);
                resumePoint = SelectCreatureWorkPoint(ai, bot, live, remembered, *adoptionInfo,
                    group_travel_guard::UseGroupGate(TravelMgr::IsEscapeSearch(*adoptionInfo, adoptionCenter)));
            }

            if (resumePoint && !target->IsForced() && testbot_leveling::AppliesTo(ai) && !testbot_leveling::IsGroupFollower(bot) &&
                testbot_leveling::GreyQuestTripRefused(ai, remembered, resumePoint->distance(WorldPosition(bot)), "resume"))
                live->ClearRememberedObjective();
            // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: a resumed objective is
            // an adoption too; refused, the normal search below runs.
            else if (resumePoint && !destinationAdoptable(remembered, resumePoint, false))
                live->ClearRememberedObjective();
            else if (resumePoint)
            {
                quest_probe::Note(bot, remembered->GetQuestId(), quest_probe::Resumed,
                    resumePoint->distance(WorldPosition(bot)), remembered->GetEntry(), "SetBestTarget");
                target->SetTarget(remembered, resumePoint);
                return true;
            }
        }
    }

    // QUEST_TRAVEL_RECOVERY_20261016: quest points this bot repeatedly failed
    // to reach are skipped until their cooldown ends. The memory is on the
    // bot's persistent travel target, not on the target being filled here.
    TravelTarget const* recovery = AI_VALUE(TravelTarget*, "travel target");

    // START_ZONE_LOCK_20261018: the search already keeps an organic bot below
    // the lock level inside its start area; this also covers what did not come
    // from that search (a target copied from a group member).
    uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot);

    auto notePoint = [&](bool isActivePoint, char const* reason, TravelDestination* destination, float pointDist)
    {
        if (!note || !destination)
            return;
        uint32 questId = 0;
        if (destination->GetPurpose() == TravelDestinationPurpose::QuestTaker)
            if (auto* taker = dynamic_cast<QuestRelationTravelDestination*>(destination))
                questId = taker->GetQuestId();
        note->Note(isActivePoint, reason, questId, destination->GetEntry(), pointDist);
    };

    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): blacklist and grey
    // content filters for an organic TESTBOT's own choice (not for a group
    // follower, whose trips follow the leader). Decided once per call.
    bool const testbotFilter = testbot_leveling::AppliesTo(ai) && !testbot_leveling::IsGroupFollower(bot);
    auto const& testbotCfg = sPlayerbotAIConfig.testbotLeveling;
    std::time_t const testbotNow = time(nullptr);
    uint32 const greyMobLevel = testbot_leveling::GreyLevel(bot->GetLevel());
    auto testbotReject = [&](TravelDestination* destination, float distance) -> char const*
    {
        if (!testbotFilter || target->IsForced())
            return nullptr;
        if (testbot_leveling::StateOf(ai)->IsBlacklisted(destination, testbotNow))
        {
            testbot_leveling::Log(ai, testbot_leveling::LogKind::WatchdogSkip, destination->GetTitle(),
                "dist=" + std::to_string(int32(distance)));
            return "testbot_blacklist";
        }
        if (!testbotCfg.greySkip)
            return nullptr;
        // V1b: one grey quest trip rule for all paths (TestbotLevelingWiring.h);
        // member taker trips are judged by the members that hold the quest.
        if (dynamic_cast<QuestTravelDestination*>(destination))
            return testbot_leveling::GreyQuestTripRefused(ai, destination, distance, "search");
        // Grind and skinning trips to creatures that are grey for the bot.
        TravelDestinationPurpose const purpose = destination->GetPurpose();
        if ((purpose == TravelDestinationPurpose::Grind || purpose == TravelDestinationPurpose::GatherSkinning) && destination->GetEntry() > 0)
        {
            CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(uint32(destination->GetEntry()));
            if (info && info->MaxLevel && info->MaxLevel <= greyMobLevel)
            {
                testbot_leveling::Log(ai, testbot_leveling::LogKind::GreyTargetSkip, destination->GetTitle(),
                    std::string(purpose == TravelDestinationPurpose::Grind ? "travel_grind" : "travel_skin") +
                    ";entry=" + std::to_string(destination->GetEntry()) + ";maxlvl=" + std::to_string(info->MaxLevel));
                return "testbot_grey_mob";
            }
        }
        return nullptr;
    };

    TravelDestination* exhaustedFallback = nullptr;
    WorldPosition* exhaustedFallbackPoint = nullptr;
    creature_work::PointRank exhaustedFallbackRank{};
    uint32 const selectionTime = WorldTimer::getMSTime();

    // Eligible points already returned by the search. No world scan.
    auto eligible = [&](TravelDestination* destination, WorldPosition* position, float distance) -> bool
    {
        uint32 const exhaustedAge = recovery && !target->IsForced() && !target->IsGroupCopy() ?
            recovery->ExhaustedCreaturePointAge(destination, position, selectionTime) : 0;
        if (!exhaustedAge && !target->IsForced() && isActive.find(destination) != isActive.end() && !isActive[destination])
            return false;

        if (!target->IsForced() && recovery && recovery->IsQuestTravelSuppressed(destination))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - recently failed to get there", "debug travel");
            notePoint(false, "recovery_suppressed", destination, distance);
            return false;
        }

        // TRAVEL_WORK_RECOVERY_20261018 (F4): a destination where the last
        // WORK phase achieved nothing is skipped for a while.
        if (!target->IsForced() && recovery && recovery->IsWorkSuppressed(destination))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - nothing to do there recently", "debug travel");
            notePoint(false, "work_suppressed", destination, distance);
            return false;
        }

        // UNREACHABLE_DEST_MEMORY_20261127: this bot's own movement recently
        // ended in a dead end towards this point (navmesh end below an
        // unreachable spot). Not chosen again until that memory expires.
        if (!target->IsForced() && position &&
            ai->GetUnreachableMemory().IsUnreachable(position->getMapId(), position->getX(), position->getY(), position->getZ(), selectionTime))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - recently proven unreachable", "debug travel");
            notePoint(false, "unreachable", destination, distance);
            return false;
        }

        // TESTBOT_LEVELING_V1_20261031: blacklist / grey content.
        if (char const* testbotReason = testbotReject(destination, distance))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - " + testbotReason, "debug travel");
            notePoint(false, testbotReason, destination, distance);
            return false;
        }

        // FOLLOWER_TURNIN_V4_20261029: a member-taker trip whose budget for
        // this quest id is not due is never chosen (own search and group copy).
        {
            uint32 memberTakerQuest = 0;
            if (MemberTakerTripFor(ai, bot, destination, memberTakerQuest) &&
                ClassifyMemberTakerTrip(true, false, MemberTakerTripDue(ai, memberTakerQuest)) == MemberTakerTripStep::Refuse)
            {
                ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - member taker budget not due", "debug travel");
                notePoint(false, "member_taker_budget", destination, distance);
                return false;
            }
        }

        // LLM behavior director (default off): a destination the bot was
        // told to stay away from for a while, after the native AI itself
        // failed to move to it. Any other destination is still eligible.
        if (sPlayerbotAIConfig.llmBehaviorEnabled && !target->IsForced() && sLlmBehaviorDirector.IsDestinationAvoided(ai, destination))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - avoided by llm behavior", "debug travel");
            return false;
        }

        if (distanceCheck) //Check if we have moved significantly after getting the destinations.
        {
            WorldPosition center(requester ? requester : bot);
            if (position->distance(center) > distance * 2 && position->distance(center) > 100)
            {
                ai->TellDebug(requester, "We had some destinations but we moved too far since. Trying to get a new list.", "debug travel");
                notePoint(false, "moved", destination, position->distance(center));
                distanceCheck = false;
                return false;
            }

            distanceCheck = false;
        }

        if (!(target->IsForced() || (exhaustedAge ?
            static_cast<QuestObjectiveTravelDestination*>(destination)->EvaluateActivity(bot, PlayerTravelInfo(bot), false, nullptr, true) :
            (isActive[destination] = destination->IsActive(bot, PlayerTravelInfo(bot))))))
        {
            ai->TellDebug(requester, "Not active: " + destination->GetTitle() + " " + std::to_string((uint32)round(destination->DistanceTo(bot))) + "y", "debug travel");
            if (destination->GetPurpose() == TravelDestinationPurpose::QuestTaker)
                notePoint(false, QuestLevelingDiag::TakerInactiveClause(bot, destination), destination, distance);
            else
                notePoint(false, "not_taker", destination, distance);
            QuestLevelingDiag::LogTakerInactive(bot, destination);
            return false;
        }

        // Checked after IsActive so the area lookup only happens for
        // the point that was actually selected.
        if (!target->IsForced() && position && position->isEnemyHomeZoneFor(bot->GetTeam()))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - enemy home zone", "debug travel");
            notePoint(true, "enemy_zone", destination, distance);
            return false;
        }

        // READY_EXPIRED_20261123 (QuestGoTravel.h AdoptSearchedPoint): the
        // same live-map quest object check as CheckStatus (quest_go_down), on
        // this map thread, for the selected point only. A refused point is
        // marked down and the next eligible point is taken.
        if (position && !quest_go_travel::AdoptSearchedPoint(target->IsForced(),
                sTravelMgr.QuestGameObjectPointReady(position, destination->GetEntry(), static_cast<uint32>(destination->GetPurpose()), bot->FindMap())))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - quest object empty or respawning", "debug travel");
            notePoint(true, "quest_go_down", destination, distance);
            return false;
        }

        // Level guard. The destination search already applies it; a
        // target copied from a group member was judged for that
        // member's level and is judged here for this bot's.
        if (!target->IsForced() && position && TravelMgr::IsLocationClearlyTooHigh(*position, bot->GetLevel()))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - area is clearly above my level", "debug travel");
            notePoint(true, "area_level", destination, distance);
            return false;
        }

        // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119 (GroupTravelLevelGuard.h): a
        // copied group target gets this bot's own full area gate. Refusing a
        // copy does not leave the group: the bot keeps following and its own
        // search offers a jointly valid alternative. Player-led bots and
        // forced targets are not judged here.
        // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: same verdict for async
        // search results when the group floor applies, with the search's own
        // escape decision (TravelMgr::IsDestinationAdoptable).
        if (!destinationAdoptable(destination, position, groupCopy))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - not valid for my group", "debug travel");
            notePoint(true, groupCopy ? "group_copy_level" : "group_level", destination, distance);
            return false;
        }

        // START_ZONE_LOCK_20261018 (StartZoneLock.h).
        uint32 startZoneArea = 0;
        if (startZoneRace && !target->IsForced() && position &&
            !TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), *position, &startZoneArea))
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - outside my start area", "debug travel");
            notePoint(true, "start_zone", destination, distance);
            TravelMgr::LogStartZoneRefusal(bot->GetGUIDLow(), bot->GetName(), bot->GetLevel(), startZoneRace, "pick",
                destination, 0, 0, *position, startZoneArea);
            return false;
        }

        // Death loop guard. Also for forced targets (guild meeting,
        // guild order, pvp): those skip every other check above, and
        // a spot the bot keeps dying at is not worth an exception.
        if (char const* deathLoopReason = position ? GetDeathLoopRejectReason(ai, bot, destination, *position, deathLoopRouteChecks) : nullptr)
        {
            ai->TellDebug(requester, "Skipping " + destination->GetTitle() + " - " + deathLoopReason, "debug travel");
            notePoint(true, deathLoopReason, destination, distance);
            return false;
        }

#ifdef MANGOSBOT_TWO
        if (GuidPosition* guidP = static_cast<GuidPosition*>(position))
        {
            if (!bot->InSamePhase(guidP->GetPhaseMask()))
            {
                ai->TellDebug(requester, "Not same phase: " + destination->GetTitle() + " " + std::to_string(round(destination->DistanceTo(bot))) + "y", "debug travel");
                return false;
            }
        }
#endif
        if (exhaustedAge)
        {
            auto const* guid = static_cast<GuidPosition const*>(position);
            creature_work::PointRank const rank{exhaustedAge, distance,
                creature_work::Tie(guid->GetCounter(), bot->GetGUIDLow())};
            if (!exhaustedFallback || creature_work::Prefer(rank, exhaustedFallbackRank))
            {
                exhaustedFallback = destination;
                exhaustedFallbackPoint = position;
                exhaustedFallbackRank = rank;
            }
            return false;
        }
        return true;
    };

    // The "moved too far" check used to abort the search. eligible() clears
    // distanceCheck on that path as well, so a moved bot is detected by the
    // first point and reported through the same debug line. A point that
    // failed only because we moved still returns false; the search continues
    // only when distanceCheck stayed armed, which it does not after a move
    // that was inside the limit. When the move itself rejected the point,
    // distanceCheck is false and the caller must retry. See the flag below.
    bool movedTooFar = false;
    auto eligibleOrMoved = [&](TravelDestination* destination, WorldPosition* position, float distance) -> bool
    {
        bool const before = distanceCheck;
        bool const ok = eligible(destination, position, distance);
        if (before && !distanceCheck && !ok)
        {
            WorldPosition center(requester ? requester : bot);
            if (position->distance(center) > distance * 2 && position->distance(center) > 100)
                movedTooFar = true;
        }
        return ok;
    };

    // QUEST_CYCLE_20261022. Nearest band first, so nearby quests stay combined.
    // A quest taker in the nearest band that has a point is handed in.
    // Otherwise a started objective in that band or the next one wins over an
    // unstarted point. The old 10% skip still applies when neither is present.
    TravelDestination* chosenDestination = nullptr;
    WorldPosition* chosenPosition = nullptr;
    TravelDestination* fallbackDestination = nullptr;
    WorldPosition* fallbackPosition = nullptr;
    TravelDestination* heldGather = nullptr;
    WorldPosition* heldGatherPosition = nullptr;
    TravelDestination* heldKeep = nullptr;
    WorldPosition* heldKeepPosition = nullptr;
    TravelDestination* heldTaker = nullptr;
    WorldPosition* heldTakerPosition = nullptr;
    TravelDestination* heldStarted = nullptr;
    WorldPosition* heldStartedPosition = nullptr;
    uint32 eligibleBands = 0;
    // TURNIN_BACKOFF_N2_20261025 (QuestTravelRecovery.h PreferObjectiveOverTaker):
    // organic own choice only; distances of points the search already returned.
    bool const organicChoice = recovery && recovery->IsOrganicOwnTrip();
    float heldTakerDistance = -1.0f;
    TravelDestination* heldObjective = nullptr;
    WorldPosition* heldObjectivePosition = nullptr;
    float heldObjectiveDistance = -1.0f;

    // GROUP_OBJECTIVE_PROGRESS_20261121: an objective a near group member is
    // short of (started: and has begun) counts for keep / started / gather too,
    // so a leader without the quest stays with it. Not for a group copy (that
    // is judged by the member it was copied from). One lookup per objective.
    std::unordered_map<uint32, bool> memberObjectiveCache;
    auto memberObjective = [&](TravelDestination* destination, bool started) -> bool
    {
        auto* objective = dynamic_cast<QuestObjectiveTravelDestination*>(destination);
        if (groupCopy || !objective || objective->GetObjective() >= QUEST_OBJECTIVES_COUNT ||
            exploration_quest_travel::IsAreaTriggerQuestEntry(objective->GetEntry()))
            return false;
        uint32 const key = (objective->GetQuestId() << 3) | (uint32(objective->GetObjective()) << 1) | (started ? 1u : 0u);
        auto const cached = memberObjectiveCache.find(key);
        if (cached != memberObjectiveCache.end())
            return cached->second;
        bool const result = group_objective_progress::AnyNearMemberShort(bot, sObjectMgr.GetQuestTemplate(objective->GetQuestId()),
            objective->GetObjective(), started);
        memberObjectiveCache.emplace(key, result);
        return result;
    };

    auto objectiveStillShort = [&](TravelDestination* destination) -> bool
    {
        auto* objective = dynamic_cast<QuestObjectiveTravelDestination*>(destination);
        if (!objective)
            return false;
        Quest const* quest = sObjectMgr.GetQuestTemplate(objective->GetQuestId());
        uint8 const index = objective->GetObjective();
        auto status = bot->getQuestStatusMap().find(objective->GetQuestId());
        if (!quest || index >= QUEST_OBJECTIVES_COUNT || status == bot->getQuestStatusMap().end() ||
            status->second.m_rewarded || status->second.m_status != QUEST_STATUS_INCOMPLETE)
            return memberObjective(destination, false);
        if (quest_go_travel::KeepPartialObjective(true, status->second.m_itemcount[index], quest->ReqItemCount[index]))
            return true;
        if (quest_go_travel::KeepPartialObjective(true, status->second.m_creatureOrGOcount[index], quest->ReqCreatureOrGOCount[index]))
            return true;
        return memberObjective(destination, false);
    };
    for (auto& [partition, travelPointList] : partitionedList)
    {
        ai->TellDebug(requester, "Found " + std::to_string(travelPointList.size()) + " points at range " + PrintPartion(partition), "debug travel");

        TravelDestination* taker = nullptr;
        WorldPosition* takerPosition = nullptr;
        TravelDestination* timed = nullptr;
        WorldPosition* timedPosition = nullptr;
        TravelDestination* gather = nullptr;
        WorldPosition* gatherPosition = nullptr;
        TravelDestination* keep = nullptr;
        WorldPosition* keepPosition = nullptr;
        TravelDestination* started = nullptr;
        WorldPosition* startedPosition = nullptr;
        TravelDestination* first = nullptr;
        WorldPosition* firstPosition = nullptr;

        for (auto& [destination, position, distance] : travelPointList)
        {
            if (movedTooFar)
                break;
            if (!eligibleOrMoved(destination, position, distance))
                continue;

            if (!first)
            {
                first = destination;
                firstPosition = position;
            }
            if (!taker && destination->GetPurpose() == TravelDestinationPurpose::QuestTaker)
            {
                taker = destination;
                takerPosition = position;
                if (!heldTaker)
                {
                    heldTaker = destination;
                    heldTakerPosition = position;
                    heldTakerDistance = distance;
                }
            }
            // TURNIN_BACKOFF_N2_20261025: nearest open quest objective (organic only).
            if (organicChoice && !heldObjective && objectiveStillShort(destination))
            {
                heldObjective = destination;
                heldObjectivePosition = position;
                heldObjectiveDistance = distance;
            }
            if (!timed && destination->GetPurpose() == TravelDestinationPurpose::QuestTaker)
            {
                if (QuestTravelDestination* questDest = dynamic_cast<QuestTravelDestination*>(destination))
                {
                    if (timedTurnIn.find(questDest->GetQuestId()) != timedTurnIn.end())
                    {
                        timed = destination;
                        timedPosition = position;
                    }
                }
            }
            // Gameobject spawns of an item objective that is still short.
            if (!gather && destination->GetEntry() < 0 && objectiveStillShort(destination))
            {
                gather = destination;
                gatherPosition = position;
                if (!heldGather)
                {
                    heldGather = destination;
                    heldGatherPosition = position;
                }
            }
            // The objective this bot is already walking stays put while it is short.
            if (!keep && recovery && recovery->GetDestination() &&
                recovery->GetDestination()->GetEntry() == destination->GetEntry() &&
                recovery->GetDestination()->GetPurpose() == destination->GetPurpose() &&
                objectiveStillShort(destination))
            {
                keep = destination;
                keepPosition = position;
                if (!heldKeep)
                {
                    heldKeep = destination;
                    heldKeepPosition = position;
                }
            }
            if (!started && (QuestObjectiveStarted(bot, destination) || memberObjective(destination, true)))
            {
                started = destination;
                startedPosition = position;
                if (!heldStarted)
                {
                    heldStarted = destination;
                    heldStartedPosition = position;
                }
            }
        }

        if (movedTooFar)
            return false;

        if (!first)
            continue;

        if (!taker && !started && !gather && !keep && partition != std::prev(partitionedList.end())->first && !urand(0, 10))
        {
            ai->TellDebug(requester, "Skipping range " + PrintPartion(partition), "debug travel");
            continue;
        }

        ++eligibleBands;

        if (timed)
        {
            chosenDestination = timed;
            chosenPosition = timedPosition;
            break;
        }
        bool const lastBand = partition == std::prev(partitionedList.end())->first;
        if (keep && (eligibleBands >= 2 || lastBand))
        {
            chosenDestination = heldKeep ? heldKeep : keep;
            chosenPosition = heldKeep ? heldKeepPosition : keepPosition;
            break;
        }
        if ((eligibleBands >= 2 || lastBand) && heldTaker && !timed && !heldKeep)
        {
            // TURNIN_BACKOFF_N2_20261025: a nearer open objective goes before a
            // missed or far taker (organic only; false for everyone else).
            if (heldObjective && quest_travel_recovery::PreferObjectiveOverTaker(organicChoice, heldTakerDistance,
                heldObjectiveDistance, organicChoice && recovery->HasTakerMiss(heldTaker)))
            {
                chosenDestination = heldObjective;
                chosenPosition = heldObjectivePosition;
                break;
            }
            chosenDestination = heldTaker;
            chosenPosition = heldTakerPosition;
            break;
        }
        if (heldStarted && !heldKeep && (eligibleBands >= 2 || lastBand))
        {
            chosenDestination = heldStarted;
            chosenPosition = heldStartedPosition;
            break;
        }
        // No partial objective in the first two bands: keep looting the object.
        if (heldGather && !started && !heldKeep && (eligibleBands >= 2 || lastBand))
        {
            chosenDestination = heldGather;
            chosenPosition = heldGatherPosition;
            break;
        }
        if (eligibleBands == 1)
        {
            fallbackDestination = first;
            fallbackPosition = firstPosition;
            continue;
        }

        chosenDestination = fallbackDestination ? fallbackDestination : first;
        chosenPosition = fallbackDestination ? fallbackPosition : firstPosition;
        break;
    }

    if (!chosenDestination && fallbackDestination)
    {
        chosenDestination = fallbackDestination;
        chosenPosition = fallbackPosition;
    }

    if (!chosenDestination && exhaustedFallback && !movedTooFar)
    {
        chosenDestination = exhaustedFallback;
        chosenPosition = exhaustedFallbackPoint;
    }

    // CLASS_QUEST_PRIORITY_20261121: points the search already returned. A
    // finished class quest is handed in before an ordinary objective. An
    // unfinished one wins unless the ordinary point is a short detour.
    // Forced trips, group copies and timed deliveries stay as chosen.
    if (!target->IsForced() && !groupCopy && !movedTooFar)
    {
        auto botClassQuest = [&](TravelDestination* destination) -> Quest const*
        {
            auto* questDest = dynamic_cast<QuestTravelDestination*>(destination);
            if (!questDest || !questDest->IsClassQuest())
                return nullptr;
            Quest const* quest = sObjectMgr.GetQuestTemplate(questDest->GetQuestId());
            if (!quest || !(quest->GetRequiredClasses() & bot->getClassMask()))
                return nullptr;
            if (destination->GetPurpose() == TravelDestinationPurpose::QuestGiver)
                return nullptr;
            return quest;
        };

        struct ClassPoint
        {
            TravelDestination* dest = nullptr;
            WorldPosition* pos = nullptr;
            float dist = 0.f;
            bool handIn = false;
            bool missing = false;
            bool inLog = false; // QUEST_TAKER_CONDITION_20261122 (F4c)
            uint32 questId = 0;
        };
        std::vector<ClassPoint> classPoints;
        for (auto& [partition, travelPointList] : partitionedList)
        {
            for (auto& [destination, position, distance] : travelPointList)
            {
                Quest const* quest = botClassQuest(destination);
                if (!quest || !position)
                    continue;
                uint32 const purpose = uint32(destination->GetPurpose());
                bool const handIn = purpose == uint32(TravelDestinationPurpose::QuestTaker);
                bool const objective = (purpose & uint32(TravelDestinationPurpose::QuestAllObjective)) != 0;
                if (!handIn && !objective)
                    continue;
                ClassPoint point;
                point.dest = destination;
                point.pos = position;
                point.dist = distance;
                point.handIn = handIn;
                point.questId = quest->GetQuestId();
                point.inLog = bot->FindQuestSlot(quest->GetQuestId()) < MAX_QUEST_LOG_SIZE;
                point.missing = class_quest_priority::RewardSpellMissing(
                    quest->GetRewSpell(), !quest->GetRewSpell() || bot->HasSpell(quest->GetRewSpell()),
                    quest->GetRewSpellCast(), !quest->GetRewSpellCast() || bot->HasSpell(quest->GetRewSpellCast()));
                classPoints.push_back(point);
            }
        }
        // QUEST_TAKER_CONDITION_20261122 (F4c): hand-ins first; among them a
        // quest in the own log before an auto-complete step not in the log;
        // then distance.
        std::sort(classPoints.begin(), classPoints.end(), [](ClassPoint const& a, ClassPoint const& b)
        {
            return quest_taker_condition::ClassPointBefore(a.handIn, a.inLog, a.dist, b.handIn, b.inLog, b.dist);
        });

        QuestTravelDestination* chosenQuest = dynamic_cast<QuestTravelDestination*>(chosenDestination);
        bool const chosenTimed = chosenQuest && timedTurnIn.find(chosenQuest->GetQuestId()) != timedTurnIn.end();
        focusQuestTravelList const& focus = AI_VALUE(focusQuestTravelList, "focus travel target");
        TravelDestination* currentDest = recovery ? recovery->GetDestination() : nullptr;
        bool const currentIsClass = currentDest && botClassQuest(currentDest);
        bool const currentIsOrdinary = currentDest && !currentIsClass && dynamic_cast<QuestTravelDestination*>(currentDest);

        uint32 tried = 0;
        for (ClassPoint const& point : classPoints)
        {
            if (tried >= 4 || point.dest == chosenDestination || chosenTimed)
                break;
            float const ordinaryDist = chosenPosition ? chosenPosition->distance(WorldPosition(bot)) : -1.f;
            float const separation = chosenPosition ? chosenPosition->distance(*point.pos) : point.dist;
            bool const focusExcludes = !focus.empty() && focus.find(point.questId) == focus.end();
            if (!class_quest_priority::PreferClassPoint(false, focusExcludes, point.handIn, !point.handIn,
                    ordinaryDist, point.dist, separation, point.missing, currentIsClass, currentIsOrdinary))
                break;
            if (!eligible(point.dest, point.pos, point.dist))
            {
                ++tried;
                continue;
            }
            chosenDestination = point.dest;
            chosenPosition = point.pos;
            break;
        }
    }

    if (chosenDestination && chosenPosition)
    {
        target->SetTarget(chosenDestination, chosenPosition);
        hasTarget = true;

        // ORGANIC_DIAG_M6_20261025: which quest objective an organic TESTBOT picked.
        if (TravelMgr::OrganicDiagEnabled(bot))
        {
            if (auto* objective = dynamic_cast<QuestObjectiveTravelDestination*>(chosenDestination))
            {
                char detail[200];
                snprintf(detail, sizeof(detail), "picked quest=%u objective=%u entry=%d dist=%.1f point=%.1f,%.1f,%.1f",
                    objective->GetQuestId(), uint32(objective->GetObjective()) + 1, objective->GetEntry(),
                    chosenPosition->distance(WorldPosition(bot)), chosenPosition->getX(), chosenPosition->getY(), chosenPosition->getZ());
                TravelMgr::LogOrganicDiag(bot, organic_diag::Kind::Objective, objective->GetQuestId(), detail);
            }
        }
    }         
     
    if(hasTarget)
        ai->TellDebug(requester, "Point at " + std::to_string(uint32(target->Distance(bot))) + "y selected.", "debug travel");

    if (note && !hasTarget)
        note->Note(false, partitionedList.empty() ? "empty" : "none", 0, 0, -1.f);

    return hasTarget;
}

std::vector<std::string> split(const std::string& s, char delim);
char* strstri(const char* haystack, const char* needle);

//Find a destination based on (part of) it's name. Includes zones, ncps and mobs. Picks the closest one that matches.
DestinationList ChooseTravelTargetAction::FindDestination(PlayerTravelInfo info, std::string name, bool zones, bool npcs, bool quests, bool mobs, bool bosses, bool gather)
{
    DestinationList dests;

    //Quests
    if (quests)
    {
        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::QuestGiver, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }
    }

    //Zones
    if (zones)
    {
        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::Explore, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }
    }

    //Npcs
    if (npcs)
    {
        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::GenericRpg, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }
    }

    //Mobs
    if (mobs)
    {
        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::Grind, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }
    }

    //Bosses
    if (bosses)
    {
        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::Boss, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }
    }

    //Gather
    if (gather)
    {
        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::GatherSkinning, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }

        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::GatherMining, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }

        for (auto& d : sTravelMgr.GetDestinations(info, (uint32)TravelDestinationPurpose::GatherHerbalism, {}, false, 1000000.0f))
        {
            if (strstri(d->GetTitle().c_str(), name.c_str()))
                dests.push_back(d);
        }
    }

    if (dests.empty())
        return {};

    return dests;
};

bool ChooseGroupTravelTargetAction::Execute(Event& event)
{
    Group* group = bot->GetGroup();
    if (!group)
        return false;

    // GetPlayers() is this map thread's own list. Members on another map are
    // absent, so their logout cannot supply a Player whose fields are freed.
    // Group membership is the pointer on those players; the group object and
    // its member list are not read again.
    Map* map = bot->GetMap();
    if (!map)
        return false;

    std::vector<Player*> groupPlayers;
    for (auto const& ref : map->GetPlayers())
    {
        Player* member = ref.getSource();
        if (!member || member == bot || member->GetGroup() != group)
            continue;

        groupPlayers.push_back(member);
    }

    // GROUP_TRAVEL_SHARE_20261127: a leader on another map is not in this
    // map's player list; its own trip is read from the group travel share.
    ObjectGuid const leaderGuid = group->GetLeaderGuid();
    bool const leaderElsewhere = !leaderGuid.IsEmpty() && leaderGuid != bot->GetObjectGuid() &&
        std::none_of(groupPlayers.begin(), groupPlayers.end(),
            [&leaderGuid](Player* member) { return member->GetObjectGuid() == leaderGuid; });

    if (groupPlayers.empty() && !leaderElsewhere)
        return false;

    std::shuffle(groupPlayers.begin(), groupPlayers.end(), *GetRandomGenerator());

    PlayerTravelInfo info(bot);

    std::vector<TravelTarget*> groupTargets;

    PartitionedTravelList travelList;

    std::unordered_map<TravelDestination*, std::vector<std::string>> conditions;
    std::unordered_map<TravelDestination*, Player*> playerDesitnations;

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

    //Find targets of the group.
    for (Player* player : groupPlayers)
    {
        if (!ai->IsSafe(player))
            continue;

        if (!GetBotAI(player))
            continue;

        if (!GetBotAI(player)->GetAiObjectContext())
            continue;

        TravelTarget* groupTarget = PAI_VALUE(TravelTarget*, "travel target");

        if (!groupTarget || !groupTarget->GetDestination() || !groupTarget->GetPosition())
            continue;

        if (groupTarget->IsGroupCopy())
            continue;

        if (!groupTarget->IsActive())
            continue;

        if (groupTarget->IsForced())
            continue;

        if (!groupTarget->GetDestination()->IsActive(player, PlayerTravelInfo(player)) || !groupTarget->IsConditionsActive())
        {
            // TRAVEL_WORK_RECOVERY_20261018 (F2): never restart a cooldown that
            // is already running, and never put an empty target (no
            // destination) into cooldown. Both restarted the member's 300 s
            // null cooldown every time, so it never ran out.
            bool const coolingDown = groupTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_COOLDOWN;
            bool const realDestination = groupTarget->GetDestination() && !dynamic_cast<NullTravelDestination*>(groupTarget->GetDestination());

            if (travel_work_recovery::MayCoolDownGroupTarget(coolingDown, realDestination))
            {
                GetBotAI(player)->TellDebug(requester,"Target is cooling down because a group member found it to be inactive.", "debug travel");
                QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(player->GetGUIDLow()), "choose_group_travel_target", "group_target_inactive"); // TRAVEL_STEP_DIAG_20261015
                groupTarget->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
            }
            continue;
        }

        groupTargets.push_back(groupTarget);        
        playerDesitnations[groupTarget->GetDestination()] = player;
        conditions[groupTarget->GetDestination()] = groupTarget->GetConditions();
    }

    std::sort(groupTargets.begin(), groupTargets.end(), [](TravelTarget* i, TravelTarget* j) {return i->GetRelevance() > j->GetRelevance(); });

    ai->TellDebug(requester, std::to_string(groupTargets.size()) + " group targets found.", "debug travel");

    for (auto& groupTarget : groupTargets)
    {
        travelList[0].push_back(TravelPoint(groupTarget->GetDestination(), groupTarget->GetPosition(), groupTarget->GetPosition()->distance(bot)));

        ai->TellDebug(requester, playerDesitnations[groupTarget->GetDestination()]->GetName() + std::string(": ") + groupTarget->GetDestination()->GetShortName() + std::string(" (") + std::to_string(groupTarget->GetRelevance()) + std::string(")"), "debug travel");
    }

    // GROUP_TRAVEL_SHARE_20261127: no trip of a member on this map; copy the
    // leader's own trip when the leader is on another map. The candidate goes
    // through the same SetBestTarget(groupCopy) checks as a same-map copy.
    group_travel_share::Entry shared;
    bool usingShared = false;
    if (travelList[0].empty() && leaderElsewhere &&
        group_travel_share::Read(leaderGuid.GetRawValue(), WorldTimer::getMSTime(), shared) &&
        group_travel_share::UsableCrossMap(shared, group->GetId(), bot->GetMapId(), bot->GetInstanceId()))
    {
        travelList[0].push_back(TravelPoint(shared.destination, shared.position, shared.position->distance(bot)));
        usingShared = true;
        ai->TellDebug(requester, std::string("Leader on another map: ") + shared.destination->GetShortName(), "debug travel");
    }

    if (travelList[0].empty())
        return false;

    TravelTarget* oldTarget = AI_VALUE(TravelTarget*, "travel target");

    TravelTarget newTarget = TravelTarget(ai);

    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119: judged as a group copy.
    if (!SetBestTarget(requester, &newTarget, travelList, true, nullptr, true))
        return false;

    // GROUP_TRAVEL_SHARE_20261127: the copy names the leader (its published
    // position; the Player object on the other map is not read).
    if (usingShared)
    {
        if (newTarget.GetDestination() != shared.destination)
            return false;

        newTarget.SetGroupCopy(GuidPosition(leaderGuid, WorldPosition(shared.mapId, shared.leaderX, shared.leaderY, shared.leaderZ)));

        setNewTarget(requester, &newTarget, oldTarget,
            ReportPurposeFor(travel_report_purpose::ReportSource::GroupCopy, newTarget.GetDestination()));

        oldTarget->SetConditions(shared.conditions);

        return true;
    }
    
    auto memberIt = playerDesitnations.find(newTarget.GetDestination());
    if (memberIt == playerDesitnations.end() || !memberIt->second)
        return false;

    newTarget.SetGroupCopy(GuidPosition(memberIt->second));

    setNewTarget(requester, &newTarget, oldTarget,
        ReportPurposeFor(travel_report_purpose::ReportSource::GroupCopy, newTarget.GetDestination())); // HUNTER_AMMO_FIX_C2_20261018

    oldTarget->SetConditions(conditions[newTarget.GetDestination()]);

    return true;
}

bool ChooseGroupTravelTargetAction::isUseful()
{
    if (bot->InBattleGround())
        return false;

    if (!bot->GetGroup())
        return false;

    // GROUP_TRAVEL_SHARE_20261127: the checks of ChooseTravelTargetAction::
    // isUseful, except the wander leash inside "can move around": copying the
    // leader's own trip is how a wandering follower that is too far away to
    // be leashed back gets its purpose (it still only walks that copy itself
    // when the leader is on another map, see MoveToTravelTargetAction).
    if (ResurrectionSicknessBlocksActivity(bot))
        return false;

    if (!ai->AllowActivity(TRAVEL_ACTIVITY))
        return false;

    if (!CanMoveAroundValue::BaseAllows(ai))
        return false;

    if (AI_VALUE(bool, "travel target active"))
        return false;

    if (AI_VALUE(TravelTarget*, "travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
        return false;

    if (urand(0, 100) < 50)
        return false;

    return true;
}

bool RefreshTravelTargetAction::Execute(Event& event)
{
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");

    TravelDestination* oldDestination = target->GetDestination();

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

    if (target->IsMaxRetry(false))
    {
        ai->TellDebug(requester, "Old destination was tried too many times.", "debug travel");
        return false;
    }

    if (!oldDestination) //Does this target have a destination?
        return false;

    bool const creatureRefresh = target->WasCreatureSpotEmpty() &&
        target->ExhaustedCreaturePointAge(oldDestination, target->GetPosition(), WorldTimer::getMSTime());
    bool const active = creatureRefresh ?
        static_cast<QuestObjectiveTravelDestination*>(oldDestination)->EvaluateActivity(bot, PlayerTravelInfo(bot), false, nullptr, true) :
        target->IsDestinationActive();
    if (!active)
    {
        ai->TellDebug(requester, "Old destination was no longer valid.", "debug travel");
        return false;
    }

    // FOLLOWER_TURNIN_V4_20261029: a refresh restarts a member-taker trip, so
    // it needs the budget like any other start (stamped below on success).
    uint32 memberTakerQuest = 0;
    bool const memberTakerTrip = MemberTakerTripFor(ai, bot, oldDestination, memberTakerQuest);
    if (memberTakerTrip && ClassifyMemberTakerTrip(true, false, MemberTakerTripDue(ai, memberTakerQuest)) == MemberTakerTripStep::Refuse)
    {
        ai->TellDebug(requester, "Member taker trip not refreshed: budget for this quest not due", "debug travel");
        return false;
    }

    // A route that already failed keeps its cooldown. No extra spawn and no
    // extra retry from this refresh.
    if (target->IsMaxRetry(true))
    {
        ai->TellDebug(requester, "Old destination could not be reached.", "debug travel");
        return false;
    }

    // Still outside spell or interaction range: keep this point. A new spawn
    // and another retry wait until the bot is close enough.
    if (oldDestination && target->GetPosition())
    {
        float const useRange = QuestUseRange(bot, oldDestination->GetEntry());
        if (quest_go_travel::HoldPointWhileClosing(target->Distance(bot), useRange,
            oldDestination->GetRadiusMin(), false))
        {
            ai->TellDebug(requester, "Keeping the current point until it is in range.", "debug travel");
            return false;
        }
    }

    // TRAVEL_WORK_RECOVERY_20261018 (F4): no refresh of a destination whose
    // last WORK phase achieved nothing; the normal search picks another one.
    if (!target->IsForced() && target->IsWorkSuppressed(oldDestination))
    {
        ai->TellDebug(requester, "Old destination recently gave nothing to do.", "debug travel");
        return false;
    }

    PlayerTravelInfo info(bot);
    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: the level gate of a refresh
    // uses the search's escape decision (own level in an escape).
    bool const refreshGroupGate = !TravelMgr::IsEscapeSearch(info, WorldPosition(requester ? requester : bot));
    Map* map = bot->FindMap();

    WorldPosition* newPosition = nullptr;
    uint32 deathLoopRouteChecks = 0;
    if (creatureRefresh)
        newPosition = SelectCreatureWorkPoint(ai, bot, target, oldDestination, info, refreshGroupGate); // _P3

    // QUEST_OBJECTIVE_WORK_20261024 (R2): an organic bot refreshing its own kill
    // objective goes to the nearest other spawn of that objective (not the
    // current or the previous point), with the same level, start-zone and
    // quest-object checks as below. The random pick (10/20/90 % chance of a
    // random map, grid or cell) sent it hundreds of yards away after every
    // WORK window. One pass over the destination's points, only on a refresh.
    if (!creatureRefresh && target->IsOrganicOwnObjective())
    {
        uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot);
        WorldPosition const botPos(bot);
        std::vector<WorldPosition*> const points = oldDestination->GetPoints();
        std::vector<organic_quest::PointCandidate> candidates(points.size());
        for (size_t i = 0; i < points.size(); ++i)
        {
            WorldPosition* point = points[i];
            organic_quest::PointCandidate& candidate = candidates[i];
            candidate.excluded = point == target->GetPosition() || point == target->GetPreviousObjectivePoint();
            if (!point || candidate.excluded || point->getMapId() != bot->GetMapId())
                continue;
            candidate.sqDistance = point->sqDistance(botPos);
            candidate.usable = true;
        }

        // Validity checks only for the nearest few, nearest first.
        for (uint8 tries = 0; tries < 5 && !newPosition; ++tries)
        {
            int32 const best = organic_quest::NearestOtherPoint(candidates.data(), candidates.size());
            if (best < 0)
                break;

            WorldPosition* candidate = points[best];
            bool ok = sTravelMgr.IsLocationLevelValid(*candidate, info, (uint32)oldDestination->GetPurpose(), refreshGroupGate) &&
                sTravelMgr.QuestGameObjectPointReady(candidate, oldDestination->GetEntry(), static_cast<uint32>(oldDestination->GetPurpose()), map);
            if (ok && startZoneRace)
                ok = TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), *candidate, nullptr);

            if (ok)
                newPosition = candidate;
            else
                candidates[best].usable = false;
        }

        if (newPosition)
            target->SetPreviousObjectivePoint(target->GetPosition());
    }

    for (uint8 i = 0; !creatureRefresh && i < 5 && !newPosition; i++)
    {
        std::list<uint8> chancesToGoFar = { 10,20,90 }; //Closest map, grid, cell.
        WorldPosition* candidate = oldDestination->GetNextPoint(*target->GetPosition(), chancesToGoFar);
        if (!candidate)
            break;
        if (!sTravelMgr.IsLocationLevelValid(*candidate, info, (uint32)oldDestination->GetPurpose(), refreshGroupGate))
            continue;
        // QUEST_GO_TRAVEL_20261021
        if (!sTravelMgr.QuestGameObjectPointReady(candidate, oldDestination->GetEntry(), static_cast<uint32>(oldDestination->GetPurpose()), map))
        {
            ai->TellDebug(requester, "Skipping an empty or respawning quest object.", "debug travel");
            continue;
        }
        newPosition = candidate;
        break;
    }

    if (!newPosition)
    {
        ai->TellDebug(requester, "No new locations found for old destination.", "debug travel");
        return false;
    }

    // Level guard: a refresh must not move the target into a place clearly
    // above the bot. Without a refresh the normal search picks a new target.
    if (!target->IsForced() && TravelMgr::IsLocationClearlyTooHigh(*newPosition, bot->GetLevel()))
    {
        ai->TellDebug(requester, "New location for old destination is clearly above my level.", "debug travel");
        return false;
    }

    // START_ZONE_LOCK_20261018: the loop above can end on a point that failed
    // IsLocationLevelValid; a refresh must not move the target out of the start area.
    if (!target->IsForced())
    {
        if (uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot))
        {
            uint32 startZoneArea = 0;
            if (!TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), *newPosition, &startZoneArea))
            {
                ai->TellDebug(requester, "New location for old destination is outside my start area.", "debug travel");
                TravelMgr::LogStartZoneRefusal(bot->GetGUIDLow(), bot->GetName(), bot->GetLevel(), startZoneRace, "refresh",
                    oldDestination, 0, 0, *newPosition, startZoneArea);
                return false;
            }
        }
    }

    if (char const* deathLoopReason = creatureRefresh ? nullptr :
        GetDeathLoopRejectReason(ai, bot, oldDestination, *newPosition, deathLoopRouteChecks))
    {
        ai->TellDebug(requester, std::string("New location for old destination rejected: ") + deathLoopReason, "debug travel");
        return false;
    }

    SET_AI_VALUE2(bool, "manual bool", "is travel refresh", true);
    bool conditionsStillActive = AI_VALUE(TravelTarget*, "travel target")->IsConditionsActive(true);
    RESET_AI_VALUE2(bool, "manual bool", "is travel refresh");

    if (!conditionsStillActive)
        return false;

    if (memberTakerTrip) // FOLLOWER_TURNIN_V4_20261029: one trip start used
        NoteMemberTakerTripStart(ai, memberTakerQuest);

    // TESTBOT_LEVELING_V1_20261031: a refresh is a pick of the same
    // destination; the watchdog counts it like a new search does.
    if (!target->IsForced() && !target->IsGroupCopy() && !testbot_leveling::IsGroupFollower(bot) &&
        !(creatureRefresh && target->ExhaustedCreaturePointAge(oldDestination, newPosition, WorldTimer::getMSTime())) &&
        testbot_leveling::WatchdogRefuses(ai, oldDestination, oldDestination->GetTitle(), newPosition->distance(WorldPosition(bot)), "refresh"))
    {
        ai->TellDebug(requester, "Travel watchdog: " + oldDestination->GetTitle() + " refreshed again without progress, blacklisted", "debug travel");
        sTravelMgr.SetNullTravelTarget(target);
        target->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
        target->SetExpireIn(60 * IN_MILLISECONDS);
        RESET_AI_VALUE(bool, "travel target active");
        context->ClearValues("no active travel destinations");
        return false;
    }

    // TESTBOT_LEVELING_V1_20261031 (V1b): a refresh is a new trip start; the
    // grey quest trip rule applies like in the search (far grey taker /
    // objective, grey giver: dropped, the search chooses again).
    if (!target->IsForced() && !testbot_leveling::IsGroupFollower(bot) && testbot_leveling::AppliesTo(ai) &&
        testbot_leveling::GreyQuestTripRefused(ai, oldDestination, newPosition->distance(WorldPosition(bot)), "refresh"))
    {
        ai->TellDebug(requester, "Grey quest " + oldDestination->GetTitle() + " too far, not refreshed", "debug travel");
        sTravelMgr.SetNullTravelTarget(target);
        target->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
        target->SetExpireIn(10 * IN_MILLISECONDS);
        RESET_AI_VALUE(bool, "travel target active");
        context->ClearValues("no active travel destinations");
        return false;
    }

    QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "refresh_travel_target", "refresh_position"); // TRAVEL_STEP_DIAG_20261015
    target->SetTarget(oldDestination, newPosition);

    target->SetStatus(TravelStatus::TRAVEL_STATUS_READY);
    target->IncRetry(false);

    RESET_AI_VALUE(bool, "travel target active");    
    context->ClearValues("no active travel destinations");
    SET_AI_VALUE2(std::string, "manual string", "future travel detail", std::string());

    ai->TellDebug(requester, "Refreshed travel target", "debug travel");
    ReportTravelTarget(bot, requester, target, target,
        ReportPurposeFor(travel_report_purpose::ReportSource::Refresh, oldDestination)); // HUNTER_AMMO_FIX_C2_20261018

    return false;
}

// QUEST_PRIORITY_R5_20261024 (OrganicQuestCycle.h): refresh kind of a destination purpose.
static organic_quest::RefreshKind OrganicRefreshKind(TravelDestinationPurpose purpose)
{
    switch (purpose)
    {
        case TravelDestinationPurpose::Grind:
            return organic_quest::RefreshKind::Grind;
        case TravelDestinationPurpose::GenericRpg:
        case TravelDestinationPurpose::Explore:
        case TravelDestinationPurpose::Boss:
        case TravelDestinationPurpose::GatherSkinning:
        case TravelDestinationPurpose::GatherMining:
        case TravelDestinationPurpose::GatherHerbalism:
        case TravelDestinationPurpose::GatherFishing:
            return organic_quest::RefreshKind::Pastime;
        default:
            return organic_quest::RefreshKind::Keep;
    }
}

bool RefreshTravelTargetAction::isUseful()
{
    if (bot->InBattleGround())
        return false;

    if (!ChooseTravelTargetAction::isUseful())
        return false;

    if (AI_VALUE(TravelTarget*, "travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
        return false;

    if (!WorldPosition(bot).isOverworld())
        return false;

    if (urand(1, 100) <= 10)
        return false;

    // TRAVEL_WORK_RECOVERY_20261018 (F4): see Execute.
    {
        TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
        if (!target->IsForced() && target->IsWorkSuppressed(target->GetDestination()))
            return false;
        // TESTBOT_LEVELING_V1_20261031: a blacklisted destination is not refreshed.
        if (!target->IsForced() && testbot_leveling::IsBlacklistedFor(ai, target->GetDestination()))
            return false;
    }

    // QUEST_PRIORITY_R5_20261024: an organic TESTBOT's own grind trip, or a
    // pastime trip while a quest can be handed in, is not refreshed. The
    // request triggers then choose again with the quest requests ahead of it.
    // RNDBOT, group copies, forced trips and real-master bots: unchanged.
    {
        TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
        if (target->IsOrganicOwnTrip())
        {
            organic_quest::RefreshKind const kind = OrganicRefreshKind(target->GetDestination()->GetPurpose());
            if (organic_quest::SkipTargetRefresh(true, kind,
                    kind == organic_quest::RefreshKind::Pastime && AI_VALUE(bool, "has quest to turn in")))
                return false;
        }
    }

    auto* target = AI_VALUE(TravelTarget*, "travel target");
    auto* destination = target->GetDestination();
    bool const creatureRefresh = target->WasCreatureSpotEmpty() &&
        target->ExhaustedCreaturePointAge(destination, target->GetPosition(), WorldTimer::getMSTime());
    if (!creatureRefresh && !destination->IsActive(bot, PlayerTravelInfo(bot)))
        return false;

    return true;
}

bool ResetTargetAction::Execute(Event& event)
{
    QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "reset_travel_target", "reset"); // TRAVEL_STEP_DIAG_20261015
    TravelTarget* oldTarget = AI_VALUE(TravelTarget*, "travel target");

    context->ClearValues("no active travel destinations");

    TravelTarget newTarget = TravelTarget(ai);
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    setNewTarget(requester, &newTarget, oldTarget,
        ReportPurposeFor(travel_report_purpose::ReportSource::Reset, newTarget.GetDestination())); // HUNTER_AMMO_FIX_C2_20261018

    oldTarget->SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
    oldTarget->SetExpireIn(60000); //1 minute;

    ai->TellDebug(requester, "Cleared travel target fetches", "debug travel");

    return true;
}

// RESET_STALE_BASKET_20261127: relevance of the "has nearby quest taker" ->
// "reset travel target" handler in TravelStrategy.cpp (keep both equal). The
// other handler ("val::not::travel target active") uses 6.0.
static constexpr float NearbyTakerResetRelevance = 6.99f;

bool ResetTargetAction::isUseful()
{
    if (bot->InBattleGround())
        return false;

    // CLASS_QUEST_TRAINER_PLAN_20261121: ChooseTravelTargetAction::isUseful
    // refuses while a trip is active, which made the nearby-turn-in reset
    // unable to run. Sickness, battlegrounds and a search in progress still
    // hold. The trigger itself requires a READY or TRAVEL trip.
    if (ResurrectionSicknessBlocksActivity(bot))
        return false;

    if (!ai->AllowActivity(TRAVEL_ACTIVITY))
        return false;

    if (!AI_VALUE(bool, "can move around"))
        return false;

    if (AI_VALUE(TravelTarget*, "travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
        return false;

    // RESET_STALE_BASKET_20261127: the 6.0 reset ("val::not::travel target
    // active") stays queued when a higher action ends the tick, for up to
    // ExpireActionTime. A bot that ticks again within that time (map 369:
    // 201-303 ms) chose a trip in between, and the old basket wiped it. An
    // active trip (live status, not the 5 s cache) is only reset by the
    // nearby quest taker reset: its own push raises the basket to 6.99
    // (Queue::Merge also takes over its event), and its trigger must still
    // hold now. A 6.0 basket never resets an active trip.
    if (AI_VALUE(TravelTarget*, "travel target")->IsActive())
    {
        if (getRelevance() < NearbyTakerResetRelevance)
            return false;

        Trigger* nearbyTaker = context->GetTrigger("has nearby quest taker");
        if (!nearbyTaker || !nearbyTaker->IsActive())
            return false;
    }

    return true;
}

bool RequestTravelTargetAction::Execute(Event& event)
{
    if (IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
        return false;

    TravelDestinationPurpose actionPurpose = TravelDestinationPurpose(stoi(getQualifier()));

    WorldPosition center = event.getOwner() ? event.getOwner() : (GetMaster() ? GetMaster() : bot);

    ai->TellDebug(ai->GetMaster(), "Getting new destination ranges for " + TravelDestinationPurposeName.at(actionPurpose), "debug travel");

    // FACILITY_TRAVEL_LIMIT_20261030: optional facilities (AH, mail, trainer,
    // generic rpg) within FacilityTravel.MaxDistance for low organic bots;
    // 10000 is GetPartitions' own default, unchanged for everyone else.
    float const maxDistance = facility_travel::SearchMaxDistance(FacilityTravelLimitApplies(ai, bot, getQualifier()),
        10000.0f, facility_travel::EffectiveConfig(bot->GetLevel(), sPlayerbotAIConfig.facilityTravel)); // TESTBOT_LEVELING_V1_20261031

    // DRT_REQ_DIAG_20261127 (TEMP): the watched bots arm the existing partition
    // probe in the worker and log its counts; the search itself is unchanged.
    uint32 const drtGuid = drt_req_diag::Watched(bot) ? bot->GetGUIDLow() : 0;
    std::string const drtKey = drtGuid ? getName() + "::" + getQualifier() : std::string();
    *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center, purpose = actionPurpose, maxDistance, drtGuid, drtKey]()
    {
        QuestLevelingDiag::PartitionProbeScope drtProbe(drtGuid != 0); // DRT_REQ_DIAG_20261127 (TEMP)
        PartitionedTravelList list = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)purpose, {}, true, maxDistance);
        if (drtGuid) // DRT_REQ_DIAG_20261127 (TEMP)
            drt_req_diag::ProbeLine(drtGuid, drt_req_diag::ProbeText(drtKey, QuestLevelingDiag::ConsumePartitionProbe(), list.size()));
        return list;
    });

    {
        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "request_travel_target", "search_started"); // TRAVEL_STEP_DIAG_20261015
        AI_VALUE(TravelTarget*, "travel target")->SetStatus(TravelStatus::TRAVEL_STATUS_PREPARE);
    }
    SET_AI_VALUE2(std::string, "manual string", "future travel purpose", getQualifier());
    SET_AI_VALUE2(std::string, "manual string", "future travel condition", event.getSource());
    SET_AI_VALUE2(int, "manual int", "future travel relevance", relevance * 100);

    return true;
}

// DRT_REQ_DIAG_20261127 (TEMP): notes which gate of a travel request answered
// for the watched bots (DeeprunRequestDiag.h) and returns `result` unchanged.
static bool DrtGate(Player* bot, Action* action, std::string const& qualifier, char const* gate, bool result)
{
    if (drt_req_diag::Watched(bot))
        drt_req_diag::NoteEval(bot, action->getName() + (qualifier.empty() ? std::string() : "::" + qualifier), gate);
    return result;
}

bool RequestTravelTargetAction::isUseful() {
    if (IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
        return DrtGate(bot, this, getQualifier(), "pending", false);

    if (bot->InBattleGround())
        return DrtGate(bot, this, getQualifier(), "bg", false);

    if (!ai->AllowActivity(TRAVEL_ACTIVITY))
        return DrtGate(bot, this, getQualifier(), "allow_activity", false);

    if (AI_VALUE(TravelTarget*, "travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
        return DrtGate(bot, this, getQualifier(), "prepare", false);

    if (AI_VALUE(bool, "travel target active"))
        return DrtGate(bot, this, getQualifier(),
            drt_req_diag::Watched(bot) && !AI_VALUE(TravelTarget*, "travel target")->IsActive() ? "active_stale" : "active", false);

    if (AI_VALUE2(bool, "no active travel destinations", (getQualifier().empty() ? "quest" : getQualifier())))
        return DrtGate(bot, this, getQualifier(), "no_active", false);

    // FACILITY_TRAVEL_LIMIT_20261030: the last search for this facility found
    // nothing within reach; do not search again before the back-off ends.
    // Covers every trigger of this request (need travel purpose, mail with
    // money, should travel named). Quest requests (empty key) never match.
    if (FacilityTravelLimitApplies(ai, bot, getQualifier()))
    {
        int32 const failedAt = AI_VALUE2(int32, "manual int", facility_travel::BackoffValueName(getQualifier()));
        if (facility_travel::BackoffActive(failedAt > 0 ? uint32(failedAt) : 0u, uint32(time(nullptr)), sPlayerbotAIConfig.facilityTravel))
        {
            ai->TellDebug(ai->GetMaster(), "Skipped " + GetTravelPurposeName(getQualifier()) + " - nothing within reach recently", "debug travel");
            return DrtGate(bot, this, getQualifier(), "facility", false);
        }
    }

    if (!AI_VALUE(bool, "can move around"))
        return DrtGate(bot, this, getQualifier(), "can_move", false);

    // TRAVEL_DEADLOCK_RECOVERY_20261024: a group member on follow, wander,
    // stay or guard would get any own target released right away by
    // TravelTarget::ReleaseLeashedOwnTarget (READY -> COOLDOWN, no step), and
    // that dead target then blocks "choose group travel target". Forced
    // requests and the class trainer keep going; the group copy is not a
    // request. Off unless AiPlayerbot.TravelDeadlockRecovery = 1.
    if (sPlayerbotAIConfig.travelDeadlockRecovery)
    {
        if (Group* group = bot->GetGroup())
        {
            bool const exempt = dynamic_cast<RequestNamedTravelTargetAction const*>(this) &&
                travel_deadlock_recovery::IsLeashExemptNamedRequest(getQualifier());
            if (!exempt && !group->IsLeader(bot->GetObjectGuid()))
            {
                bool const leashed = travel_deadlock_recovery::IsLeashedFollower(true, false,
                    ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT),
                    ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT),
                    ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT),
                    ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT));
                if (travel_deadlock_recovery::SkipFollowerRequest(true, leashed, exempt))
                {
                    travel_deadlock_recovery::NoteEvent(travel_deadlock_recovery::FollowerRequestSkipped);
                    return DrtGate(bot, this, getQualifier(), "follower", false);
                }
            }
        }
    }

    if (!isAllowed())
    {
        ai->TellDebug(ai->GetMaster(), "Skipped " + GetTravelPurposeName(qualifier) + " because of skip chance", "debug travel");
        return DrtGate(bot, this, getQualifier(), "not_allowed", false);
    }

    return DrtGate(bot, this, getQualifier(), "ok", true);
}

bool RequestTravelTargetAction::isAllowed() const
{
    // SICKNESS_GRAVEYARD_HOLD_20261121: trainer, vendor, repair, mail and
    // generic RPG used to stay allowed and left the graveyard.
    if (ResurrectionSicknessBlocksActivity(bot))
        return false;

    TravelDestinationPurpose actionPurpose = TravelDestinationPurpose(stoi(getQualifier()));

    switch (actionPurpose)
    {
    case TravelDestinationPurpose::Repair:
    case TravelDestinationPurpose::Vendor:
    case TravelDestinationPurpose::AH:
        return urand(1, 100) < 90;
    case TravelDestinationPurpose::Mail:
        if (!AI_VALUE(bool, "should get money"))
            return urand(1, 100) < 30;
        else
            return true;
    case TravelDestinationPurpose::GatherSkinning:
    case TravelDestinationPurpose::GatherMining:
    case TravelDestinationPurpose::GatherHerbalism:
    case TravelDestinationPurpose::GatherFishing:
        if (disable_professions::Active(ai)) // DISABLE_PROFESSIONS_20261104
            return false;
        if (bot->GetGroup())
            return urand(1, 100) < 50;
        else
            return urand(1, 100) < 90;
    case TravelDestinationPurpose::Boss:
        return urand(1, 100) < 50;
    case TravelDestinationPurpose::Explore:
        return urand(1, 100) < 10;
    case TravelDestinationPurpose::GenericRpg:
        return urand(1, 100) < 50;
    case TravelDestinationPurpose::Grind:
        return true;
    default:
        return true;
    }
}

bool RequestNamedTravelTargetAction::Execute(Event& event)
{
    if (IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
        return false;

    std::string travelName = getQualifier();

    WorldPosition center = event.getOwner() ? event.getOwner() : (GetMaster() ? GetMaster() : bot);

    ai->TellDebug(ai->GetMaster(), "Getting new destination ranges for travel " + getQualifier(), "debug travel");

    if (travelName == "pvp")
    {
        std::string WorldPvpLocation;

        //Number between 0 and 100 synced for all bots that shifts 1 every 10 minutes.
        uint32 pvpLocationNumber = ai->GetFixedBotNumber(BotTypeNumber::WORLD_PVP_LOCATION, 100, 0.1f, true);

        if (pvpLocationNumber < 20) //First 200 minutes
            WorldPvpLocation = "Tarren Mill";
        else if (pvpLocationNumber >= 20 && pvpLocationNumber < 40) //Second 200 minutes
            WorldPvpLocation = "The Barrens";
        else if (pvpLocationNumber >= 40 && pvpLocationNumber < 60) //Third 200 minutes
            WorldPvpLocation = "Silithus";
        else if (pvpLocationNumber >= 60 && pvpLocationNumber < 80) //Fourth 200 minutes
            WorldPvpLocation = "Eastern Plaguelands";
        else                                                        //Last 200 minutes
            WorldPvpLocation = "Strangletorn Vale";

        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [travelInfo = PlayerTravelInfo(bot), center, WorldPvpLocation]()
            {
                PartitionedTravelList list;
                for (auto& destination : ChooseTravelTargetAction::FindDestination(travelInfo, WorldPvpLocation, true, false, false, false, false, false))
                {
                    std::list<uint8> chancesToGoFar = { 10,50,90 }; //Closest map, grid, cell.
                    WorldPosition* point = destination->GetNextPoint(center, chancesToGoFar);

                    if (!point)
                        continue;

                    list[0].push_back(TravelPoint(destination, point, point->distance(center)));
                }

                return list;
            }
        );
    }
    else if (travelName == "guild meeting")
    {
        // Parse guild MOTD for the meeting time.
        // Meeting: <location> <start time> <end time>
        std::string meetingLocation;
        if (bot->GetGuildId())
        {
            Guild* guild = sGuildMgr.GetGuildById(bot->GetGuildId());
            if (guild)
            {
                std::string motd = guild->GetMOTD();
                auto pos = motd.find("Meeting:");
                if (pos != std::string::npos)
                {
                    std::string body = motd.substr(pos + 8);
                    body.erase(body.begin(), std::find_if(body.begin(), body.end(), [](unsigned char ch) { return !std::isspace(ch); }));
                    std::vector<std::string> tokens;
                    { std::istringstream iss(body); std::string t; while (iss >> t) tokens.push_back(t); }
                    if (tokens.size() >= 3)
                    {
                        tokens.pop_back(); // end time
                        tokens.pop_back(); // start time
                        std::ostringstream loc;
                        for (size_t i = 0; i < tokens.size(); ++i) { if (i) loc << " "; loc << tokens[i]; }
                        meetingLocation = loc.str();
                    }
                }
            }
        }

        if (meetingLocation.empty())
        {
            ai->TellDebug(ai->GetMaster(), "No meeting location found in guild MOTD", "debug travel");
            return false;
        }

        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [travelInfo = PlayerTravelInfo(bot), center, meetingLocation]()
            {
                PartitionedTravelList list;
                for (auto& destination : ChooseTravelTargetAction::FindDestination(travelInfo, meetingLocation, true, false, false, false, false, false))
                {
                    std::list<uint8> chancesToGoFar = { 10,50,90 };
                    WorldPosition* point = destination->GetNextPoint(center, chancesToGoFar);

                    if (!point)
                        continue;

                    list[0].push_back(TravelPoint(destination, point, point->distance(center)));
                }

                return list;
            }
        );
    }
    else if (travelName == "guild order")
    {
        GuildOrder order = AI_VALUE(GuildOrder, "guild order");

        if (!order.IsTravelOrder())
        {
            ai->TellDebug(ai->GetMaster(), "No valid guild travel order found", "debug travel");
            return false;
        }

        std::string orderTarget = order.target;

        ai->TellDebug(ai->GetMaster(), "Guild order: " + order.GetTypeName() + " " + orderTarget, "debug travel");

        if (order.type == GuildOrderType::QuestReward)
        {
            uint32 questId = order.questId;
            if (!questId)
            {
                ai->TellDebug(ai->GetMaster(), "QuestReward order has no questId", "debug travel");
                return false;
            }

            QuestStatus questStatus = bot->GetQuestStatus(questId);
            bool questComplete = false;
            bool questInProgress = false;

            if (questStatus == QUEST_STATUS_COMPLETE)
                questComplete = true;
            else if (questStatus == QUEST_STATUS_INCOMPLETE)
                questInProgress = true;

            if (!questComplete && questStatus == QUEST_STATUS_INCOMPLETE)
            {
                Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
                if (quest && bot->CanRewardQuest(quest, false))
                    questComplete = true;
            }

            std::vector<int32> objectiveEntries;
            std::vector<int32> questGiverEntries;
            std::vector<int32> questTakerEntries;

            if (questInProgress && !questComplete)
            {
                Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
                if (quest)
                {
                    for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; objective++)
                    {
                        std::vector<std::string> qualifier = { std::to_string(questId), std::to_string(objective) };
                        if (!AI_VALUE2(bool, "need quest objective", Qualified::MultiQualify(qualifier, ",")))
                            continue;

                        if (quest->ReqCreatureOrGOId[objective])
                            objectiveEntries.push_back(quest->ReqCreatureOrGOId[objective]);

                        if (quest->ReqItemId[objective])
                        {
                            // TEMPLATE_RANGE_C1_20261025: organic TESTBOTs include sources above the legacy range.
                            std::list<int32> dropList = template_range::ItemDropSources(bot, quest->ReqItemId[objective]);
                            for (int32 entry : dropList)
                                objectiveEntries.push_back(entry);

                            std::list<int32> vendorList = template_range::ItemVendorSources(bot, quest->ReqItemId[objective]);
                            for (int32 entry : vendorList)
                                objectiveEntries.push_back(entry);
                        }

                        // QUEST_REQSOURCE_TRAVEL_FIX_20261107: drop sources of a
                        // missing ReqSource item, same shared rule as the normal
                        // selection (QuestSourceDropEntries); no entry twice.
                        for (int32 const entry : QuestSourceDropEntries(bot, quest, uint8(objective)))
                            if (std::find(objectiveEntries.begin(), objectiveEntries.end(), entry) == objectiveEntries.end())
                                objectiveEntries.push_back(entry);
                    }
                }
            }

            *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async,
                [partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center, questId,
                questComplete, questInProgress, objectiveEntries]()
                {
                    PartitionedTravelList list;

                    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
                    if (!quest)
                        return list;

                    if (questComplete)
                    {
                        PartitionedTravelList subList = sTravelMgr.GetPartitions(center, partitions, travelInfo,
                            (uint32)TravelDestinationPurpose::QuestTaker, {}, false, 1000000.0f);
                        for (auto& [partition, points] : subList)
                        {
                            for (auto& point : points)
                            {
                                QuestTravelDestination* questDest = dynamic_cast<QuestTravelDestination*>(std::get<TravelDestination*>(point));
                                if (questDest && questDest->GetQuestId() == questId)
                                    list[partition].push_back(point);
                            }
                        }
                    }
                    else if (questInProgress && !objectiveEntries.empty())
                    {
                        uint32 allObjectiveFlags = (uint32)TravelDestinationPurpose::QuestAllObjective;
                        PartitionedTravelList subList = sTravelMgr.GetPartitions(center, partitions, travelInfo,
                            allObjectiveFlags, objectiveEntries, false, 1000000.0f);
                        for (auto& [partition, points] : subList)
                            list[partition].insert(list[partition].end(), points.begin(), points.end());

                        if (list.empty())
                        {
                            subList = sTravelMgr.GetPartitions(center, partitions, travelInfo,
                                (uint32)TravelDestinationPurpose::Grind, objectiveEntries, false, 1000000.0f);
                            for (auto& [partition, points] : subList)
                                list[partition].insert(list[partition].end(), points.begin(), points.end());
                        }
                    }
                    else
                    {
                        PartitionedTravelList subList = sTravelMgr.GetPartitions(center, partitions, travelInfo,
                            (uint32)TravelDestinationPurpose::QuestGiver, {}, false, 1000000.0f);
                        for (auto& [partition, points] : subList)
                        {
                            for (auto& point : points)
                            {
                                QuestTravelDestination* questDest = dynamic_cast<QuestTravelDestination*>(std::get<TravelDestination*>(point));
                                if (questDest && questDest->GetQuestId() == questId)
                                    list[partition].push_back(point);
                            }
                        }
                    }

                    return list;
                }
            );

            SET_AI_VALUE2(std::string, "manual string", "future travel detail", orderTarget);
        }
        else if (order.type == GuildOrderType::Farm || order.type == GuildOrderType::Kill)
        {
            *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [travelInfo = PlayerTravelInfo(bot), center, orderTarget, partitions = travelPartitions]()
                {
                    PartitionedTravelList list;

                    uint32 foundItemId = GuildOrderValue::FindItemByName(orderTarget);

                    if (foundItemId)
                    {
                        std::list<int32> dropEntries = GAI_VALUE2(std::list<int32>, "item drop list", foundItemId);

                        if (!dropEntries.empty())
                        {
                            std::vector<int32> gatherEntries, mobEntries;
                            for (int32 entry : dropEntries)
                            {
                                if (entry < 0)
                                    gatherEntries.push_back(entry);
                                else
                                    mobEntries.push_back(entry);
                            }

                            // Check which gathering skills the bot actually has.
                            bool hasHerbalism = travelInfo.GetCurrentSkill(SKILL_HERBALISM) > 0;
                            bool hasMining = travelInfo.GetCurrentSkill(SKILL_MINING) > 0;
                            bool hasSkinning = travelInfo.GetCurrentSkill(SKILL_SKINNING) > 0;
                            bool hasAnyGathering = hasHerbalism || hasMining || hasSkinning;

                            // Bot has a gathering skill: prioritize gather nodes.
                            if (!gatherEntries.empty() && hasAnyGathering)
                            {
                                // Only query gather purposes the bot can actually use.
                                if (hasHerbalism)
                                {
                                    PartitionedTravelList gatherList = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GatherHerbalism, gatherEntries, true);
                                    for (auto& [partition, points] : gatherList)
                                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                                }
                                if (hasMining)
                                {
                                    PartitionedTravelList gatherList = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GatherMining, gatherEntries, true);
                                    for (auto& [partition, points] : gatherList)
                                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                                }
                                if (hasSkinning)
                                {
                                    PartitionedTravelList gatherList = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GatherSkinning, gatherEntries, true);
                                    for (auto& [partition, points] : gatherList)
                                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                                }
                            }

                            // If entry-based gather lookup failed, try unfiltered gather by purpose
                            // (the travel manager may index nodes by their own entry, not drop-source entry).
                            if (list.empty() && hasAnyGathering && !gatherEntries.empty())
                            {
                                if (hasHerbalism)
                                {
                                    PartitionedTravelList gatherList = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GatherHerbalism);
                                    for (auto& [partition, points] : gatherList)
                                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                                }
                                if (list.empty() && hasMining)
                                {
                                    PartitionedTravelList gatherList = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GatherMining);
                                    for (auto& [partition, points] : gatherList)
                                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                                }
                                if (list.empty() && hasSkinning)
                                {
                                    PartitionedTravelList gatherList = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GatherSkinning);
                                    for (auto& [partition, points] : gatherList)
                                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                                }
                            }

                            // Fall back to mob drops only if no gather nodes were found or bot has no gathering skill.
                            if (list.empty() && !mobEntries.empty() && !hasAnyGathering)
                            {
                                uint32 mobPurpose = (uint32)TravelDestinationPurpose::Grind;

                                list = sTravelMgr.GetPartitions(center, partitions, travelInfo, mobPurpose, mobEntries, false);
                            }
                        }
                    }

                    // Fall back by name: if bot has gathering skills, try gather-only first.
                    if (list.empty())
                    {
                        bool hasHerbalism = travelInfo.GetCurrentSkill(SKILL_HERBALISM) > 0;
                        bool hasMining = travelInfo.GetCurrentSkill(SKILL_MINING) > 0;
                        bool hasSkinning = travelInfo.GetCurrentSkill(SKILL_SKINNING) > 0;
                        bool hasAnyGathering = hasHerbalism || hasMining || hasSkinning;

                        // Try gather nodes by name first if bot can gather.
                        if (hasAnyGathering)
                        {
                            for (auto& destination : ChooseTravelTargetAction::FindDestination(travelInfo, orderTarget, false, false, false, false, false, true))
                            {
                                std::list<uint8> chancesToGoFar = { 10,50,90 };
                                WorldPosition* point = destination->GetNextPoint(center, chancesToGoFar);
                                if (!point) continue;
                                list[0].push_back(TravelPoint(destination, point, point->distance(center)));
                            }
                        }

                        // If still empty, fall back to mobs, bosses and gather nodes.
                        if (list.empty())
                        {
                            bool includeMobs = !hasAnyGathering;
                            for (auto& destination : ChooseTravelTargetAction::FindDestination(travelInfo, orderTarget, false, includeMobs, false, includeMobs, includeMobs, true))
                            {
                                std::list<uint8> chancesToGoFar = { 10,50,90 };
                                WorldPosition* point = destination->GetNextPoint(center, chancesToGoFar);
                                if (!point) continue;
                                list[0].push_back(TravelPoint(destination, point, point->distance(center)));
                            }
                        }
                    }

                    return list;
                }
            );
        }
        else if (order.type == GuildOrderType::Explore)
        {
            *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [travelInfo = PlayerTravelInfo(bot), center, orderTarget]()
                {
                    PartitionedTravelList list;
                    for (auto& destination : ChooseTravelTargetAction::FindDestination(travelInfo, orderTarget, true, false, false, false, false, false))
                    {
                        std::list<uint8> chancesToGoFar = { 10,50,90 };
                        WorldPosition* point = destination->GetNextPoint(center, chancesToGoFar);
                        if (!point) continue;
                        list[0].push_back(TravelPoint(destination, point, point->distance(center)));
                    }

                    return list;
                }
            );
        }
        else if (order.type == GuildOrderType::AuctionHouse)
        {
            *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center]()
                {
                    PartitionedTravelList list = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GenericRpg);

                    for (auto& [partition, travelPoints] : list)
                    {
                        travelPoints.erase(std::remove_if(travelPoints.begin(), travelPoints.end(), [](TravelPoint point)
                            {
                                EntryTravelDestination* dest = (EntryTravelDestination*)std::get<TravelDestination*>(point);
                                if (!dest->GetCreatureInfo())
                                    return true;

                                if (dest->GetCreatureInfo()->NpcFlags & UNIT_NPC_FLAG_AUCTIONEER)
                                    return false;

                                return true;
                            }), travelPoints.end());
                    }
                    return list;
                });
        }
        else
        {
            return false;
        }

        SET_AI_VALUE2(std::string, "manual string", "future travel detail", orderTarget);
    }
    else if (travelName.find("trainer") == 0)
    {
        TrainerType type = TRAINER_TYPE_CLASS;

        if (travelName == "trainer mount")
            type = TRAINER_TYPE_MOUNTS;
        if (travelName == "trainer trade")
            type = TRAINER_TYPE_TRADESKILLS;
        if (travelName == "trainer pet")
            type = TRAINER_TYPE_PETS;

        std::vector<int32> trainerEntries = AI_VALUE2(std::vector <int32>, "available trainers", type);

        if (trainerEntries.empty())
        {
            ai->TellDebug(ai->GetMaster(), "No trainer entries found for " + getQualifier(), "debug travel");
            return false;
        }

        // CLASS_QUEST_TRAINER_PLAN_20261121: a class trainer is searched within
        // 800 yards for one cheap spell and 2000 yards otherwise. Mount, trade
        // and pet trainers keep 10000. The facility cap still only tightens.
        float searchYards = 10000.0f;
        if (type == TRAINER_TYPE_CLASS)
        {
            uint32 affordable = 0;
            uint32 cheapest = 0;
            CountAffordableTrainerSpells(ai, type, AI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::spells), affordable, cheapest);
            searchYards = class_quest_trainer::TrainerSearchYards(affordable, cheapest);
            if (searchYards <= 0.f)
                return false;
        }
        float const maxDistance = facility_travel::SearchMaxDistance(FacilityTravelLimitApplies(ai, bot, travelName),
            searchYards, facility_travel::EffectiveConfig(bot->GetLevel(), sPlayerbotAIConfig.facilityTravel)); // TESTBOT_LEVELING_V1_20261031 / FACILITY_TRAVEL_LIMIT_20261030

        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [entries = trainerEntries, partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center, maxDistance]()
            {
                return sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::Trainer, entries, false, maxDistance);
            });
    }
    else if (travelName == "mount")
    {
        std::vector<int32> mountVendorEntries = AI_VALUE(std::vector <int32>, "available mount vendors");

        if (mountVendorEntries.empty())
        {
            ai->TellDebug(ai->GetMaster(), "No vendor entries found for " + getQualifier(), "debug travel");
            return false;
        }

        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [entries = mountVendorEntries, partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center]()
            {
                return sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::Vendor, entries, false);
            });
    }
    else if (travelName == "reagent vendor")
    {
        std::set<int32> reagentVendorEntrySet;
        std::vector<uint32> missingReagents = NeedsProfessionReagentsValue::GetMissingReagents(ai);
        for (uint32 reagentId : missingReagents)
        {
            std::list<int32> vendorEntries = GAI_VALUE2(std::list<int32>, "item vendor list", reagentId);
            for (int32 entry : vendorEntries)
                reagentVendorEntrySet.insert(entry);
        }

        std::vector<int32> reagentVendorEntries(reagentVendorEntrySet.begin(), reagentVendorEntrySet.end());

        if (reagentVendorEntries.empty())
        {
            ai->TellDebug(ai->GetMaster(), "No reagent vendor entries found", "debug travel");
            return false;
        }

        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [entries = reagentVendorEntries, partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center]()
            {
                return sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::Vendor, entries, false);
            });
    }
    else if (travelName == "ammo vendor")
    {
        // Fix C: only vendors that sell arrows/bullets this hunter can use
        // and pay for. Buying there is the existing rpg buy / BuyAction path.
        std::vector<int32> ammoVendorEntries = HunterAmmoVendorEntries(ai);

        if (ammoVendorEntries.empty())
        {
            ai->TellDebug(ai->GetMaster(), "No ammo vendor entries found", "debug travel");
            return false;
        }

        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [entries = ammoVendorEntries, partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center]()
            {
                return sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::Vendor, entries, false);
            });
    }
    else
    {
        uint32 useFlags;

        if (travelName == "city")
            useFlags = NPCFlags::UNIT_NPC_FLAG_BANKER | NPCFlags::UNIT_NPC_FLAG_BATTLEMASTER | NPCFlags::UNIT_NPC_FLAG_AUCTIONEER;
        else if (travelName == "tabard")
            useFlags = NPCFlags::UNIT_NPC_FLAG_TABARDDESIGNER;
        else if (travelName == "petition")
            useFlags = NPCFlags::UNIT_NPC_FLAG_PETITIONER;


        *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [cityFlags = useFlags, partitions = travelPartitions, travelInfo = PlayerTravelInfo(bot), center]()
            {
                PartitionedTravelList list = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::GenericRpg);

                for (auto& [partition, travelPoints] : list)
                {
                    travelPoints.erase(std::remove_if(travelPoints.begin(), travelPoints.end(), [cityFlags](TravelPoint point)
                        {
                            EntryTravelDestination* dest = (EntryTravelDestination*)std::get<TravelDestination*>(point);
                            if (!dest->GetCreatureInfo())
                                return true;

                            if (dest->GetCreatureInfo()->NpcFlags & cityFlags)
                                return false;

                            return true;
                        }), travelPoints.end());
                }
                return list;
            });
    }

    {
        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "request_travel_target", "search_started"); // TRAVEL_STEP_DIAG_20261015
        if (travelName == "trainer class" && class_quest_trainer::ReadTravelInterrupt(ai).mayTrainer)
            SET_AI_VALUE2(int32, "manual int", "trainer interrupt at", int32(time(nullptr))); // CLASS_QUEST_TRAINER_PLAN_20261121
        AI_VALUE(TravelTarget*, "travel target")->SetStatus(TravelStatus::TRAVEL_STATUS_PREPARE);
    }
    SET_AI_VALUE2(std::string, "manual string", "future travel purpose", getQualifier());
    SET_AI_VALUE2(std::string, "manual string", "future travel condition",
        travelName == "guild meeting" ? "should travel named::guild meeting" :
        travelName == "guild order" ? "should travel named::guild order" :
        event.getSource());
    SET_AI_VALUE2(int, "manual int", "future travel relevance", relevance * 100);

    return true;
}

bool RequestNamedTravelTargetAction::isAllowed() const
{
    std::string name = getQualifier();
    if (name == "city")
    {
        if (urand(1, 100) > 10)
            return false;
        return true;
    }
    else if (name == "pvp")
    {
        if (urand(0, 4))
            return false;
        return true;
    }
    else if (name == "guild meeting")
        return true;
    else if (name == "reagent vendor")
        return true;
    else if (name == "ammo vendor")
        return true;
    else if (name == "guild order")
        return true;
    else if (name == "mount")
    {
        if (urand(1, 100) > 100)
            return false;
        return true;
    }
    else if (name.find("trainer") == 0)
    {
        if (urand(1, 100) > 100)
            return false;
        return true;
    }
    else if (name == "tabard")
        return true;
    else if (name == "petition")
        return true;

    return false;
}

bool RequestQuestTravelTargetAction::Execute(Event& event)
{
    if (IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
        return false;

    // GENERIC_DANGER_ESCAPE_FIX_20261115: let ordinary quest triggers work
    // during backoff, but don't resubmit work from the same turn-in trigger.
    TravelTarget* recovery = AI_VALUE(TravelTarget*, "travel target");
    bool const turnInBackoff = recovery->IsTurnInSearchBackingOff();
    bool const ownTurnInRequest = QuestTravelSourceIsOwnTurnIn(event.getSource());
    bool const boundedTurnIn = ownTurnInRequest && !event.getOwner() && !ai->IsRealPlayer() &&
        !ai->HasActivePlayerMaster() && quest_chain_fix::IsAutonomous(bot);
    if (boundedTurnIn && turnInBackoff)
        return false;

    WorldPosition center = event.getOwner() ? event.getOwner() : (GetMaster() ? GetMaster() : bot);

    // QUEST_GO_TRAVEL_20261021: publish this map's empty and respawning quest
    // objects before the search runs on a worker thread.
    if (Map* map = bot->FindMap())
        sTravelMgr.PublishQuestGameObjectAvailability(map);

    ai->TellDebug(ai->GetMaster(), "Getting new destination ranges for travel quest", "debug travel");

    // Both search radii below scale with level, which keeps a low level bot near
    // home - a reasonable aim, undone by where the floor sits. At level 1 the
    // pickup radius was 410 yards and the active-quest radius 1075; a starting
    // zone is several thousand across. The bot took a quest, drifted away from
    // the giver while grinding, and could no longer see it: no destination came
    // back, `request quest travel target` returned false, and the engine fell
    // through to `attack anything` for good. Measured on a live realm: ten bots
    // between level 1 and 7 held 23 completed quests between them and logged not
    // one travel event, while the level 10-60 population - radius 8500 upwards -
    // travelled normally. A floor large enough to cover the zone you are standing
    // in fixes that without giving a level 1 bot the run of the continent.
    // The 6.66 and 6.82 triggers name "has quest to turn in" in the event
    // source. That request searches this bot's own rewardable quests and
    // does not add the quest-giver fetch, group objectives, or a fallback.
    //
    // QUEST_TRAVEL_RECOVERY_20261016: the hand-in-only search runs only while
    // it is not backing off after a failed hand-in-only search, and only for
    // quests whose quest taker is not suppressed after repeated route
    // failures. Otherwise this request (6.66/6.82 included) does the ordinary
    // quest search: objectives, pick-ups and the remaining quest takers.
    bool ownTurnIn = ownTurnInRequest && !turnInBackoff;

    std::vector<std::tuple<uint32, int32, float>> ownTakerFetches;
    // MINE_ROUTE_M5_20261025: set below for organic TESTBOTs only.
    bool const organicTurnIn = bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    bool staleTurnIn = false;
    // QUEST_CHAIN_FIX_20261102: any bot without a real master (TESTBOT, RNDBOT).
    bool const chainBot = quest_chain_fix::IsAutonomous(bot);
    if (ownTurnIn)
    {
        // EARLY_TESTBOT_UNBLOCK_20261022: diagnostics for organic TESTBOTs only.
        bool const earlyQuestDiag = bot->GetSession() &&
            sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());

        for (auto& [questId, questStatus] : bot->getQuestStatusMap())
        {
            Quest const* questTemplate = sObjectMgr.GetQuestTemplate(questId);
            if (!questTemplate)
                continue;

            // STALL_UNIQUE_REWARD_20261123: not while the unique limit refuses the reward.
            bool const travelerCanReward = !questStatus.m_rewarded && bot->CanRewardQuest(questTemplate, false) && !quest_reward_unique::RewardBlocked(bot, questTemplate);
            if (!IncludeInOwnTurnInSearch(true, travelerCanReward, QuestTravelFetchKind::Taker))
                continue;

            // EARLY_TESTBOT_UNBLOCK_20261022: a finished quest whose taker has
            // no travel destination with a single loaded point can only be
            // handed in by rpg chance (before this patch: every start-zone
            // taker in the Blackstone/Thalassian box, e.g. 41188 at Anarileth).
            if (earlyQuestDiag)
            {
                bool hasTakerPoint = false;
                if (DestinationList const* takers = sTravelMgr.GetQuestDestinations(TravelDestinationPurpose::QuestTaker, questId))
                    for (TravelDestination* taker : *takers)
                        if (taker && !taker->GetPoints().empty())
                        {
                            hasTakerPoint = true;
                            break;
                        }

                if (!hasTakerPoint)
                    TravelMgr::LogEarlyQuestDiag(bot, "no_taker_destination", questId, 0, 0);
            }

            if (recovery->IsQuestStepSuppressed(questId, quest_travel_recovery::Kind::Taker))
                continue;

            // QUEST_CHAIN_FIX_20261102: taker only spawned by a script and not
            // spawned now: no trip, no overdue hand-in mode for it. Checked
            // again at every search, so it returns once the taker spawns.
            if (chainBot && quest_chain_fix::TakerUnspawnedNow(bot, questId))
                continue;

            ownTakerFetches.push_back({ (uint32)TravelDestinationPurpose::QuestTaker, int32(questId), ActiveQuestSearchRange(bot->GetLevel()) });
            // STALE_TURNIN_LEVEL_N4_20261025: OverdueTurnIn = StaleTurnIn (M5) or, below
            // quest level 10, bot level >= quest level + 2.
            if (organicTurnIn && quest_return::OverdueTurnIn(bot->GetLevel(), questTemplate->GetQuestLevel()))
                staleTurnIn = true;
        }

        if (boundedTurnIn && ownTakerFetches.empty())
        {
            recovery->NoteTurnInSearchFailed();
            return false;
        }
        ownTurnIn = quest_travel_recovery::MayUseTurnInOnlySearch(turnInBackoff, !ownTakerFetches.empty());
    }

    // QUEST_CYCLE_20261022: a started objective that can still be worked keeps
    // the ordinary search, so the turn-in does not replace it. A full log, or
    // no such objective, still hands in first. A taker standing in the nearest
    // band is still chosen by SetBestTarget.
    // MINE_ROUTE_M5_20261025: an organic TESTBOT hands in a long overdue quest
    // (bot level >= quest level + 4) first; other bots keep the rule above.
    bool const logFull = AI_VALUE(uint8, "free quest log slots") == 0;
    bool const startedObjective = StartedObjectiveStillOpen(bot, recovery);
    ownTurnIn = quest_return::KeepOwnTurnIn(organicTurnIn, ownTurnIn, startedObjective, logFull, staleTurnIn);

    std::vector<std::tuple<uint32, int32, float>> destinationFetches;
    if (!ownTurnIn)
        destinationFetches.push_back({ (uint32)TravelDestinationPurpose::QuestGiver, 0, QuestGiverSearchRange(bot->GetLevel()) });
    else
        destinationFetches = ownTakerFetches;

    // FOLLOWER_TURNIN_V2_20261029: organic TESTBOT group leaders only.
    Group* const memberTakerGroup = bot->GetGroup();
    bool const boundedMemberTaker = BoundedMemberTakerApplies(organicTurnIn, ai->HasRealPlayerMaster(),
        memberTakerGroup && memberTakerGroup->IsLeader(bot->GetObjectGuid()));

    for (ObjectGuid guid : AI_VALUE(std::list<ObjectGuid>, "group members"))
    {
        if (ownTurnIn)
            break;

        Player* player = sObjectMgr.GetPlayer(guid);

        if (!player)
            continue;

        if (player->GetMapId() != bot->GetMapId())
            continue;

        if (!GetBotAI(player))
            continue;

        QuestStatusMap& questMap = player->getQuestStatusMap();

        // CLASS_QUEST_PRIORITY_20261121: every search keeps ordinary and class
        // quests together. A 1-in-11 class-only roll swapped the destination
        // each time it fired. SetBestTarget ranks a class quest above an
        // ordinary one unless the ordinary one is a short detour.
        std::vector<std::tuple<uint32, int32, float>> memberFetches;

        //Find destinations related to the active quests.
        for (auto& [questId, questStatus] : questMap)
        {
            uint32 flag = 0;

            Quest const* questTemplate = sObjectMgr.GetQuestTemplate(questId);

            if (!questTemplate)
                continue;

            // Rewarded rows still skip CanRewardQuest. A party member who can
            // hand this quest in does not offer that taker once this bot was
            // already rewarded for the same quest id.
            bool memberRowRewarded = questStatus.m_rewarded;
            bool memberCanReward = !memberRowRewarded && player->CanRewardQuest(questTemplate, false);
            // FOLLOWER_TURNIN_V2_20261029: bounded exception for a member whose
            // quest this bot was already rewarded for (QuestTakerSelection.h).
            bool const travelerRewarded = bot->GetQuestRewardStatus(questId);
            bool memberOfferDue = false;
            uint32 const offerNow = uint32(time(nullptr));
            std::string const offerAtKey = "member taker at " + std::to_string(questId);
            std::string const offerNKey = "member taker n " + std::to_string(questId);
            if (boundedMemberTaker && travelerRewarded && memberCanReward &&
                BoundedMemberTakerMemberCounts(player == bot, true,
                    player->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(player->GetSession()->GetAccountId()), true))
                memberOfferDue = MemberTakerOfferDue(offerNow, uint32(AI_VALUE2(int32, "manual int", offerAtKey)),
                    AI_VALUE2(int32, "manual int", offerNKey));
            switch (ClassifyMemberQuestFetch(memberRowRewarded, memberCanReward, travelerRewarded, memberOfferDue))
            {
            case MemberQuestFetchResult::Skip:
                continue;
            case MemberQuestFetchResult::Taker:
                // QUEST_TRAVEL_RECOVERY_20261016: a suppressed quest taker is
                // left out; it is offered again when its cooldown ends.
                if (recovery->IsQuestStepSuppressed(questId, quest_travel_recovery::Kind::Taker))
                    continue;
                // QUEST_CHAIN_FIX_20261102: as in the own turn-in loop above.
                if (chainBot && quest_chain_fix::TakerUnspawnedNow(bot, questId))
                    continue;
                // FOLLOWER_TURNIN_V4_20261029: no stamp here any more. The budget
                // is used at the actual trip start (setNewTarget / refresh), so a
                // group copy or a resume cannot bypass it; an offer the search
                // does not pick costs nothing.
                flag = (uint32)TravelDestinationPurpose::QuestTaker;
                break;
            case MemberQuestFetchResult::Objectives:
                for (uint32 objective = 0; objective < 4; objective++)
                {
                    TravelDestinationPurpose purposeFlag = (TravelDestinationPurpose)(1 << (objective + 1));

                    std::vector<std::string> qualifier = { std::to_string(questId), std::to_string(objective) };

                    if (AI_VALUE2(bool, "group or", "following party,need quest objective::" + Qualified::MultiQualify(qualifier, ","))) //Noone needs the quest objective.
                        flag = flag | (uint32)purposeFlag;
                }
                // NEED_QUEST_OBJECTIVE_SPLIT_20261106: AT destinations use
                // QuestObjective1; keep fetching them while !m_explored even
                // when concrete counts on index 0 are already complete.
                if (exploration_quest_travel::FetchQuestObjective1ForExplore(
                        exploration_quest_travel::NeedsExploreObjective(
                            questTemplate->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
                            questStatus.m_status == QUEST_STATUS_INCOMPLETE,
                            questStatus.m_explored)))
                    flag |= (uint32)TravelDestinationPurpose::QuestObjective1;
                break;
            }

            if (!flag)
                continue;

            // Quadratic in level, so a level 20 bot searches thirty times further
            // than a level 1 one. The quest giver a bot has to walk back to is by
            // definition inside its own zone, whatever its level.
            std::tuple<uint32, int32, float> const fetch = { flag, questId, ActiveQuestSearchRange(bot->GetLevel()) };

            memberFetches.push_back(fetch);
        }

        destinationFetches.insert(destinationFetches.end(), memberFetches.begin(), memberFetches.end());
    }

    // QUEST_CHAIN_FIX_20261102: auto-complete chain steps toward a quest in
    // the log (e.g. a step whose end script spawns the taker of that quest).
    // They are never in the log, so the loops above cannot see them: missing
    // required items -> the quest's objective destinations (vendors included),
    // otherwise its taker. Bots without a real master; suppressed steps left out.
    std::vector<std::tuple<uint32, int32, float>> chainFetches;
    if (chainBot)
    {
        quest_chain_fix::AppendAutoStepFetches(bot, chainFetches, ActiveQuestSearchRange(bot->GetLevel()));
        chainFetches.erase(std::remove_if(chainFetches.begin(), chainFetches.end(), [&](std::tuple<uint32, int32, float> const& fetch)
            {
                bool const taker = std::get<0>(fetch) & (uint32)TravelDestinationPurpose::QuestTaker;
                return recovery->IsQuestStepSuppressed(uint32(std::get<1>(fetch)),
                    taker ? quest_travel_recovery::Kind::Taker : quest_travel_recovery::Kind::Objective);
            }), chainFetches.end());
        destinationFetches.insert(destinationFetches.end(), chainFetches.begin(), chainFetches.end());
    }

    // A destination is picked by distance alone: SetBestTarget walks the
    // partitions from near to far and takes the first active point in the
    // nearest one. An objective is close by nature - the bot is standing where
    // it grinds - while the giver it has to return to is back in town. So
    // objectives win nearly every time. Measured over 220 minutes with ~1000
    // bots: 392 objective journeys an hour against 119 turn-ins, while 740
    // quests an hour were accepted. Five taken for every one handed in, so the
    // log can only fill; 751 bots sat at the cap and 138 of them held twenty
    // finished quests they could no longer act on. That also costs them their
    // gear, quest rewards being the only source of it.
    //
    // So once a bot is carrying finished work, the turn-in stops competing on
    // distance and simply wins. Counted here rather than taken from
    // getQuestStatusMap().size(), which includes already rewarded entries and
    // reads above the cap - the probe below saw an average of 22 against a
    // limit of 20.
    bool logTurnIn = false;
    bool turnInOnly = false;
    // The full list (objectives and pick-ups) when turnInOnly replaced it. If no
    // taker point survives the search, the async search falls back to it, so a
    // single unreachable taker cannot stop all other quest progress.
    std::vector<std::tuple<uint32, int32, float>> fallbackFetches;
    QuestLevelingDiag::BotPlace place;
    std::vector<QuestLevelingDiag::TurnInMeta> turnInMetas;
    {
        uint32 finished = 0, active = 0;
        for (auto& [questId, questStatus] : bot->getQuestStatusMap())
        {
            if (questStatus.m_rewarded)
                continue;

            active++;
            if (questStatus.m_status == QUEST_STATUS_COMPLETE)
                finished++;
        }

        // One rewardable quest is enough. This used to wait for five finished
        // quests (or a nearly full log); below that, turn-ins competed on
        // distance and lost to the nearer objectives, so bots with one to four
        // finished quests (Ravanne and Malurith held four) never handed in.
        // A QuestTaker fetch exists only when CanRewardQuest() is true for the
        // bot or a bot group member, so this is "one rewardable quest", not
        // just "one quest with status complete".
        {
            std::vector<std::tuple<uint32, int32, float>> handInOnly;
            for (auto& fetch : destinationFetches)
                if (std::get<0>(fetch) & (uint32)TravelDestinationPurpose::QuestTaker)
                    handInOnly.push_back(fetch);

            // QUEST_CHAIN_FIX_20261102: hand-in mode keeps the chain steps
            // (their item objectives), so an overdue hand-in does not shut out
            // the step that makes a hand-in possible. They do not start
            // hand-in mode on their own.
            if (!handInOnly.empty())
                for (auto& fetch : chainFetches)
                    if (!(std::get<0>(fetch) & (uint32)TravelDestinationPurpose::QuestTaker))
                        handInOnly.push_back(fetch);

            // Only if there is somewhere to hand in. An empty list would fall
            // through to the QuestGiver fetch below and send a bot that cannot
            // accept anything off to collect more.
            // QUEST_TRAVEL_RECOVERY_20261016: and not while hand-in-only
            // searches are backing off; then the ordinary search runs.
            if (quest_travel_recovery::MayUseTurnInOnlySearch(turnInBackoff, !handInOnly.empty()) &&
                // MINE_ROUTE_M5_20261025: organic overdue hand-in, as above.
                (!startedObjective || logFull || (organicTurnIn && staleTurnIn)))
            {
                // Own turn-in keeps the fallback empty, so an unreachable
                // taker does not continue into objectives or a quest giver
                // at 6.66 or 6.82.
                if (OwnTurnInMaySearchBeyondTakers(ownTurnIn))
                    fallbackFetches = destinationFetches;
                destinationFetches = handInOnly;
                turnInOnly = true;
            }
        }
        (void)active; // still counted; the "log nearly full" clause is covered by the rule above

        // Focus bots only (Ravanne 970, Malurith 2190).
        logTurnIn = finished > 0 && QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()) &&
            QuestLevelingDiag::Allow(bot->GetGUIDLow(), 2, 15000u);
        place = QuestLevelingDiag::MakePlace(bot, turnInOnly);
        if (logTurnIn)
        {
            for (auto const& entry : bot->getQuestStatusMap())
            {
                if (entry.second.m_rewarded || entry.second.m_status != QUEST_STATUS_COMPLETE)
                    continue;
                Quest const* quest = sObjectMgr.GetQuestTemplate(entry.first);
                if (!quest)
                    continue;
                QuestLevelingDiag::TurnInMeta meta;
                meta.questId = entry.first;
                meta.title = quest->GetTitle();
                meta.reason = QuestLevelingDiag::RewardBlockReason(bot, quest);
                meta.zoneOrSort = quest->GetZoneOrSort();
                for (auto const& fetch : destinationFetches)
                {
                    if ((std::get<0>(fetch) & (uint32)TravelDestinationPurpose::QuestTaker) &&
                        uint32(std::get<1>(fetch)) == entry.first)
                    {
                        meta.fetched = true;
                        meta.range = std::get<2>(fetch);
                        break;
                    }
                }
                if (!meta.fetched)
                    QuestLevelingDiag::LogTurnIn("request", place, meta, nullptr);
                else
                    turnInMetas.push_back(std::move(meta));
            }
        }
    }

    // LLM behavior director (default off): what it prefers is searched
    // first (planFetches). When that search finds no usable point, the
    // native search below runs exactly as it would without the director, so
    // an unreachable preference costs nothing. Hand-in mode included: there
    // the native list is turn-ins only, so a preferred turn-in is searched
    // before the other turn-ins.
    //
    // With the quest plan (QuestPlan.Enable): the first plan step the native
    // rules still accept (LlmBehaviorDirector::CheckQuestStep). Without it:
    // the preferred quest, only when it is among the fetches built above,
    // which means it is active and still has something this bot (or its bot
    // group) needs.
    std::vector<std::tuple<uint32, int32, float>> planFetches;
    if (OwnTurnInMaySearchBeyondTakers(ownTurnIn) && sPlayerbotAIConfig.llmBehaviorEnabled)
    {
        LlmPlanStep step;

        if (sPlayerbotAIConfig.llmQuestPlanEnabled && sLlmBehaviorDirector.GetCurrentPlanStep(ai, PlayerTravelInfo(bot), step))
        {
            switch (step.kind)
            {
                case LlmPlanStepKind::TURN_IN:
                    // QUEST_TRAVEL_RECOVERY_20261016: a suppressed step is not
                    // searched first; the native search below runs instead.
                    if (!recovery->IsQuestStepSuppressed(step.questId, quest_travel_recovery::Kind::Taker))
                        planFetches.push_back({ (uint32)TravelDestinationPurpose::QuestTaker, int32(step.questId), ActiveQuestSearchRange(bot->GetLevel()) });
                    break;
                case LlmPlanStepKind::OBJECTIVE:
                {
                    uint32 flag = 0;
                    for (uint32 objective = 0; objective < 4; objective++)
                    {
                        std::vector<std::string> qualifier = { std::to_string(step.questId), std::to_string(objective) };

                        if (AI_VALUE2(bool, "group or", "following party,need quest objective::" + Qualified::MultiQualify(qualifier, ",")))
                            flag |= (uint32)(1 << (objective + 1));
                    }
                    // NEED_QUEST_OBJECTIVE_SPLIT_20261106
                    if (Quest const* planQuest = sObjectMgr.GetQuestTemplate(step.questId))
                    {
                        auto const st = bot->getQuestStatusMap().find(step.questId);
                        if (st != bot->getQuestStatusMap().end() &&
                            exploration_quest_travel::FetchQuestObjective1ForExplore(
                                exploration_quest_travel::NeedsExploreObjective(
                                    planQuest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
                                    st->second.m_status == QUEST_STATUS_INCOMPLETE,
                                    st->second.m_explored)))
                            flag |= (uint32)TravelDestinationPurpose::QuestObjective1;
                    }

                    if (flag && !recovery->IsQuestStepSuppressed(step.questId, quest_travel_recovery::Kind::Objective))
                        planFetches.push_back({ flag, int32(step.questId), ActiveQuestSearchRange(bot->GetLevel()) });
                    break;
                }
                case LlmPlanStepKind::PICKUP:
                    if (!recovery->IsQuestStepSuppressed(step.questId, quest_travel_recovery::Kind::Giver))
                        planFetches.push_back({ (uint32)TravelDestinationPurpose::QuestGiver, int32(step.questId), QuestGiverSearchRange(bot->GetLevel()) });
                    break;
                default:
                    break;
            }
        }
        else if (uint32 const preferredQuest = sLlmBehaviorDirector.GetPreferredQuest(ai))
        {
            for (auto& fetch : destinationFetches)
                if (std::get<1>(fetch) == int32(preferredQuest))
                    planFetches.push_back(fetch);
        }
    }

    // TEMPORARY probe. 20529 finished quests sit unhanded-in across the bot
    // population and 786 bots have a full quest log, yet the log records only a
    // handful of journeys to a quest taker. The destination is built here, so
    // this records what was on offer; which one then won is already written to
    // bot_events.csv by setNewTarget. Limited to the pinned bots, since a
    // thousand of them would drown the log. Remove once the answer is in.
    if (sRandomPlayerbotMgr.IsPinnedBot(bot->GetGUIDLow()))
    {
        uint32 takers = 0, objectives = 0, givers = 0, readyToHandIn = 0;
        for (auto& [purpose, questId, range] : destinationFetches)
        {
            if (purpose & (uint32)TravelDestinationPurpose::QuestTaker) takers++;
            else if (purpose & (uint32)TravelDestinationPurpose::QuestGiver) givers++;
            else objectives++;
        }

        for (auto& [questId, questStatus] : bot->getQuestStatusMap())
            if (!questStatus.m_rewarded && questStatus.m_status == QUEST_STATUS_COMPLETE)
                readyToHandIn++;

        Log::Instance().out(LOG_BOT_DIAG, "QUESTPROBE: %s has %u finished and unhanded-in, %u quests in the log; offered %u taker, %u objective, %u giver destinations",
            bot->GetName(), readyToHandIn, uint32(bot->getQuestStatusMap().size()),
            takers, objectives, givers);
    }

    PlayerTravelInfo travelInfo(bot);
    AI_VALUE(TravelTarget*, "travel target")->SnapshotExhaustedCreaturePoints(travelInfo);
    // DRT_REQ_DIAG_20261127 (TEMP): the watched bots run the unchanged quest
    // search inside the existing partition probe and log its counts.
    uint32 const drtGuid = drt_req_diag::Watched(bot) ? bot->GetGUIDLow() : 0;
    *AI_VALUE(FutureDestinations*, "future travel destinations") = std::async(std::launch::async, [drtGuid, drtSearch = [partitions = travelPartitions, travelInfo = std::move(travelInfo), center, destinationFetches, fallbackFetches, planFetches, logTurnIn, place, turnInMetas, ownTurnIn]()
        {
            // LLM behavior director: its quest first. Nothing usable found:
            // the native search below, unchanged.
            if (!planFetches.empty())
            {
                PartitionedTravelList planList;
                for (auto [purpose, questId, range] : planFetches)
                {
                    PartitionedTravelList subList = sTravelMgr.GetPartitions(center, partitions, travelInfo, purpose, quest_travel_selection::QuestFetchEntries(questId), true, range); // QUEST_SELECTION_FIX_20261018: questId 0 = any quest
                    for (auto& [partition, points] : subList)
                        planList[partition].insert(planList[partition].end(), points.begin(), points.end());
                }

                if (!planList.empty())
                    return planList;
            }

            PartitionedTravelList list;
            for (auto [purpose, questId, range] : destinationFetches)
            {
                bool const probeThis = logTurnIn && (purpose & (uint32)TravelDestinationPurpose::QuestTaker);
                QuestLevelingDiag::PartitionProbeScope probeScope(probeThis);
                PartitionedTravelList subList = sTravelMgr.GetPartitions(center, partitions, travelInfo, purpose, quest_travel_selection::QuestFetchEntries(questId), true, range); // QUEST_SELECTION_FIX_20261018: questId 0 = any quest
                if (probeThis)
                {
                    QuestLevelingDiag::PartitionStats stats = QuestLevelingDiag::ConsumePartitionProbe();
                    for (auto const& meta : turnInMetas)
                    {
                        if (meta.questId == uint32(questId))
                        {
                            QuestLevelingDiag::LogTurnIn("request", place, meta, &stats);
                            break;
                        }
                    }
                }

                for (auto& [partition, points] : subList)
                    list[partition].insert(list[partition].end(), points.begin(), points.end());
            }

            // Hand-in only found no usable taker: do the ordinary quest search
            // (objectives, pick-ups) instead of only looking for new quests.
            if (list.empty() && !fallbackFetches.empty() && OwnTurnInMaySearchBeyondTakers(ownTurnIn))
            {
                for (auto [purpose, questId, range] : fallbackFetches)
                {
                    if (purpose & (uint32)TravelDestinationPurpose::QuestTaker)
                        continue;

                    PartitionedTravelList subList = sTravelMgr.GetPartitions(center, partitions, travelInfo, purpose, quest_travel_selection::QuestFetchEntries(questId), true, range); // QUEST_SELECTION_FIX_20261018: questId 0 = any quest
                    for (auto& [partition, points] : subList)
                        list[partition].insert(list[partition].end(), points.begin(), points.end());
                }
            }

            // QUEST_SELECTION_FIX_20261018: bounded by level like the other
            // quest searches (was the 10,000 yard default for every level,
            // which sent level 1 bots across the sea for a pick-up).
            if (list.empty() && OwnTurnInMaySearchBeyondTakers(ownTurnIn))
                list = sTravelMgr.GetPartitions(center, partitions, travelInfo, (uint32)TravelDestinationPurpose::QuestGiver, {}, true, QuestGiverFallbackRange(travelInfo.GetLevel()));

            return list;
        }]()
        {
            QuestLevelingDiag::PartitionProbeScope drtProbe(drtGuid != 0); // DRT_REQ_DIAG_20261127 (TEMP)
            PartitionedTravelList list = drtSearch();
            if (drtGuid) // DRT_REQ_DIAG_20261127 (TEMP)
                drt_req_diag::ProbeLine(drtGuid, drt_req_diag::ProbeText("request quest travel target", QuestLevelingDiag::ConsumePartitionProbe(), list.size()));
            return list;
        }
    );

    {
        QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()), "request_travel_target", "search_started"); // TRAVEL_STEP_DIAG_20261015
        if (class_quest_trainer::ReadTravelInterrupt(ai).mayClass)
            SET_AI_VALUE2(int32, "manual int", "class quest interrupt at", int32(time(nullptr))); // CLASS_QUEST_TRAINER_PLAN_20261121
        AI_VALUE(TravelTarget*, "travel target")->SetStatus(TravelStatus::TRAVEL_STATUS_PREPARE);
    }
    SET_AI_VALUE2(std::string, "manual string", "future travel purpose", "quest");
    SET_AI_VALUE2(bool, "manual bool", "future travel turn in only", turnInOnly); // QUEST_TRAVEL_RECOVERY_20261016
    SET_AI_VALUE2(std::string, "manual string", "future travel condition", event.getSource());
    SET_AI_VALUE2(int, "manual int", "future travel relevance", relevance * 100);

    return true;
}

bool RequestNamedTravelTargetAction::isUseful()
{
    if (getQualifier() == "trainer class" && class_quest_trainer::ReadTravelInterrupt(ai).mayTrainer)
    {
        if (ResurrectionSicknessBlocksActivity(bot))
            return DrtGate(bot, this, getQualifier(), "interrupt_sickness", false);
        if (IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
            return DrtGate(bot, this, getQualifier(), "interrupt_pending", false);
        if (bot->InBattleGround())
            return DrtGate(bot, this, getQualifier(), "interrupt_bg", false);
        if (!ai->AllowActivity(TRAVEL_ACTIVITY))
            return DrtGate(bot, this, getQualifier(), "interrupt_allow_activity", false);
        if (AI_VALUE(TravelTarget*, "travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
            return DrtGate(bot, this, getQualifier(), "interrupt_prepare", false);
        return DrtGate(bot, this, getQualifier(), "interrupt_ok", true);
    }

    return RequestTravelTargetAction::isUseful();
}

bool RequestQuestTravelTargetAction::isAllowed() const
{
    if (ResurrectionSicknessBlocksActivity(bot))
        return false;

    // CLASS_QUEST_TRAINER_PLAN_20261121: the allow roll must not throw away
    // an interrupt that already passed the distance, age and cooldown gates.
    if (class_quest_trainer::ReadTravelInterrupt(ai).mayClass)
        return true;

    bool const selfCanReward = AI_VALUE(bool, "has quest to turn in");
    bool const questLogFull = AI_VALUE(uint8, "free quest log slots") == 0;
    if (QuestTurnInSkipsAllowRoll(selfCanReward, questLogFull))
        return true;

    if (AI_VALUE(bool, "should get money"))
        return urand(1, 100) < 90;
    else
        return urand(1, 100) < 95;

    return false;
}

bool RequestQuestTravelTargetAction::isUseful()
{
    if (class_quest_trainer::ReadTravelInterrupt(ai).mayClass)
    {
        if (IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
            return DrtGate(bot, this, getQualifier(), "interrupt_pending", false);
        if (bot->InBattleGround())
            return DrtGate(bot, this, getQualifier(), "interrupt_bg", false);
        if (!ai->AllowActivity(TRAVEL_ACTIVITY))
            return DrtGate(bot, this, getQualifier(), "interrupt_allow_activity", false);
        if (AI_VALUE(TravelTarget*, "travel target")->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
            return DrtGate(bot, this, getQualifier(), "interrupt_prepare", false);
        return DrtGate(bot, this, getQualifier(), "interrupt_ok", true);
    }

    return RequestTravelTargetAction::isUseful();
}

bool FocusTravelTargetAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::string text = event.getParam();

    if (text == "?")
    {
        std::set<uint32> questIds = AI_VALUE(focusQuestTravelList, "focus travel target");
        std::ostringstream out;
        if (questIds.empty())
            out << "No quests selected.";
        else
        {
            out << "I will try to only do the following " << questIds.size() << " quests:";

            for (auto questId : questIds)
            {
                const Quest* quest = sObjectMgr.GetQuestTemplate(questId);

                if (quest)
                    out << ChatHelper::formatQuest(quest);
            }

        }
        ai->TellPlayerNoFacing(requester, out.str(), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
        return true;
    }

    std::set<uint32> questIds = ChatHelper::ExtractAllQuestIds(text);

    if (questIds.empty() && !text.empty())
    {
        if (Qualified::isValidNumberString(text))
            questIds.insert(stoi(text));
        else
        {
            std::vector<std::string> qualifiers = Qualified::getMultiQualifiers(text, ",");

            for (auto& qualifier : qualifiers)
                if (Qualified::isValidNumberString(qualifier))
                    questIds.insert(stoi(text));
        }
    }

    SET_AI_VALUE(focusQuestTravelList, "focus travel target", questIds);

    if (!ai->HasStrategy("travel", BotState::BOT_STATE_NON_COMBAT))
        ai->TellError(requester, "travel strategy disabled bot needs this to actually do the quest.");

    if (!ai->HasStrategy("rpg quest", BotState::BOT_STATE_NON_COMBAT))
        ai->TellError(requester, "rpg quest strategy disabled bot needs this to actually do the quest.");

    std::ostringstream out;
    if (questIds.empty())
        out << "I will now do all quests.";
    else
    {
        out << "I will now only try to do the following " << questIds.size() << " quests:";

        for (auto questId : questIds)
        {
            const Quest* quest = sObjectMgr.GetQuestTemplate(questId);

            if (quest)
                out << ChatHelper::formatQuest(quest);
        }

    }
    ai->TellPlayerNoFacing(requester, out.str(), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

    TravelTarget* oldTarget = AI_VALUE(TravelTarget*, "travel target");

    oldTarget->SetExpireIn(1000);
    
    return true;
}
