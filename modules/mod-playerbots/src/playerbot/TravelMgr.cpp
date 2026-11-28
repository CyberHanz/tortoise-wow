#include "playerbot/TravelMgr.h"
#include "playerbot/QuestRewardUnique.h" // STALL_UNIQUE_REWARD_20261123
#include "playerbot/DisableProfessions.h" // DISABLE_PROFESSIONS_20261104
#include "playerbot/QuestGoTravel.h"
#include "playerbot/strategy/values/QuestValues.h"
#include "playerbot/QuestTakerSelection.h"
#include "playerbot/QuestBlock.h" // QUEST_BLOCK_20261018
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/QuestProbeDiag.h"
#include "GameEventMgr.h" // TRAVEL_GRAPH_REPAIR_20261031
#include <numeric>
#include <cmath> // TRAVEL_GRAPH_REPAIR_20261031
#include <iomanip>

#include "playerbot/strategy/values/SharedValueContext.h"
#include "playerbot/strategy/values/TravelValues.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "Maps/PathFinder.h"
#include "TravelNode.h"
#include "TravelRoutePolicy.h"
#include "PlayerbotAI.h"
#include "GroupTravelShare.h" // GROUP_TRAVEL_SHARE_TS_20261127
#include "BotTests.h"
#include "ObjectAccessor.h"
#include "Maps/Map.h"
#include "Maps/CellImpl.h"
#include "Maps/GridNotifiersImpl.h"
#include "Maps/MapPersistentStateMgr.h"
#include "Objects/GameObject.h"
#include "QuestLevelingDiag.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/strategy/values/PossibleAttackTargetsValue.h"
#include "BoundedBotThrottle.h" // START_ZONE_LOCK_20261018: refusal log throttle
#include "TemplateRange.h" // TEMPLATE_RANGE_C1_20261025
#include "TemplateRangeGate.h"
#include "QuestAcceptLevel.h" // QUEST_ACCEPT_LEVEL_M3_20261025
#include "NpcLosFix.h" // NPC_LOS_FIX_20261101
#include "QuestItemChain.h" // QUEST_ITEM_CHAIN_M2_20261025
#include "ExplorationQuestTravel.h" // EXPLORATION_QUEST_TRAVEL_FIX_20261106
#include "ExplorationAtGeneric.h" // EXPLORATION_AT_GENERIC_20261106
#include "Database/DBCStores.h" // EXPLORATION_QUEST_TRAVEL_FIX_20261106 IsPointInAreaTriggerZone
#include "OrganicQuestDiag.h" // ORGANIC_DIAG_M6_20261025
#include "TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031
#include "GroupObjectiveProgressWiring.h" // GROUP_OBJECTIVE_PROGRESS_20261121
#include "QuestTakerCondition.h" // QUEST_TAKER_CONDITION_20261122
#include "QuestTakerWorkFocus.h" // QUESTTAKER_WORK_FOCUS_20261122
#include <atomic>
#include <array> // QUEST_ACCEPT_LEVEL_M3_20261025
#include <memory> // START_ZONE_LOCK_20261018 (return)
#include <mutex>
#include <cstdio> // START_ZONE_LOCK_20261018 (GM exception): snprintf
#include <cstring> // EARLY_TESTBOT_UNBLOCK_20261022: strlen
#include "playerbot/DeeprunRequestDiag.h" // DRT_REQ_DIAG_20261127 (TEMP)

using namespace ai;
using namespace MaNGOS;

// Penqle's Singleton<> requires an explicit instantiation in a .cpp file.
INSTANTIATE_SINGLETON_1(ai::TravelMgr);

namespace
{
    // TRAVEL_WORK_RECOVERY_20261018 (F5). Creatures of `entry` in the bot's
    // cached "possible targets" list: alive ones, and of those the free ones.
    // "Free" is exactly the test grind target selection applies
    // (GrindTargetValue::FindTargetForGrinding):
    // PossibleAttackTargetsValue::IsPossibleTarget(unit, bot, sightDistance,
    // false). That public check contains the private IsTapped() (not tapped
    // by someone outside the bot's group) plus attackable, in range, not
    // immune and not crowd-controlled. So the destination counts as exhausted
    // exactly when target selection could not pick any creature of this
    // entry. Reads a value the bot keeps anyway; no extra scan of the map.
    void CountTargetsOfEntry(PlayerbotAI* ai, Player* bot, int32 entry, uint32& alive, uint32& free,
        uint32* tapped = nullptr)
    {
        alive = 0;
        free = 0;

        if (!ai || !bot || entry <= 0)
            return;

        std::list<ObjectGuid> const targets = ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("possible targets")->Get();

        for (auto const& guid : targets)
        {
            if (!guid.IsCreature() || guid.GetEntry() != uint32(entry))
                continue;

            Creature* creature = ai->GetCreature(guid);
            if (!creature || !creature->IsAlive())
                continue;
            if (tapped && bot->GetDistance3dToCenter(creature) > std::min(40.0f, sPlayerbotAIConfig.sightDistance))
                continue;

            ++alive;

            if (PossibleAttackTargetsValue::IsPossibleTarget(creature, bot, sPlayerbotAIConfig.sightDistance, false))
                ++free;
            else if (tapped && creature->HasLootRecipient() && !creature->IsTappedBy(bot))
                ++*tapped;
        }
    }
}

PlayerTravelInfo::PlayerTravelInfo(Player* player)
{
    PlayerbotAI* ai = GetBotAI(player);
    AiObjectContext* context = ai->GetAiObjectContext();

    position = player;

    team = player->GetTeam();
    level = player->GetLevel();
    raceMask = player->getRaceMask();   // QUEST_SELECTION_FIX_20261018
    classMask = player->getClassMask();
    identitySeed = player->GetGUIDLow();
    auto const roster = player->GetRouteRoster();
    if (roster)
        identitySeed = roster->leader.GetCounter();
    currentSkill[SKILL_MINING] = player->GetSkillValue(SKILL_MINING);
    currentSkill[SKILL_HERBALISM] = player->GetSkillValue(SKILL_HERBALISM);
    currentSkill[SKILL_FISHING] = player->GetSkillValue(SKILL_FISHING);
    currentSkill[SKILL_SKINNING] = player->GetSkillValue(SKILL_SKINNING);

    skillMax[SKILL_MINING] = player->GetSkillMax(SKILL_MINING);
    skillMax[SKILL_HERBALISM] = player->GetSkillMax(SKILL_HERBALISM);
    skillMax[SKILL_FISHING] = player->GetSkillMax(SKILL_FISHING);
    skillMax[SKILL_SKINNING] = player->GetSkillMax(SKILL_SKINNING);

    money = player->GetMoney();

    // Read on the bot's own thread; the destination search only reads the copy.
    organic = player->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(player->GetSession()->GetAccountId());

    // START_ZONE_LOCK_20261018: decided here, on the bot's thread; the
    // destination search (IsLocationLevelValid) only reads the copy.
    botGuid = player->GetGUIDLow();
    startZoneLockRace = TravelMgr::GetStartZoneLock(player);
    startZoneLockClass = startZoneLockRace ? player->getClass() : 0;

    if (roster)
        groupSize = uint32(roster->members.size());

    routeSafety = TravelNodeMap::travelRouteSafetyContext(player);
    if (routeSafety.active)
        knownTaxi = player->m_taxi.GetKnownTaxiMask();

    focusList = AI_VALUE(focusQuestTravelList, "focus travel target");

    for (auto& [valueName, value] : boolValues)
        value = AI_VALUE(bool, valueName);

    for (auto& [valueName, value] : uint8Values)
        value = AI_VALUE(uint8, valueName);

    for (auto& [valueName, value] : uint32Values)
        value = AI_VALUE(uint32, valueName);
}

std::string EntryTravelDestination::GetShortName() const
{
    switch (purpose)
    {
    case TravelDestinationPurpose::QuestGiver:
        return "questgiver";
    case TravelDestinationPurpose::QuestObjective1:
    case TravelDestinationPurpose::QuestObjective2:
    case TravelDestinationPurpose::QuestObjective3:
    case TravelDestinationPurpose::QuestObjective4:
        return "questobjective";
    case TravelDestinationPurpose::QuestTaker:
        return "questtaker";
    case TravelDestinationPurpose::Vendor:
        return "vendor";
    case TravelDestinationPurpose::AH:
        return "ah";
    case TravelDestinationPurpose::Repair:
        return "repair";
    case TravelDestinationPurpose::Mail:
        return "mail";
    case TravelDestinationPurpose::Trainer:
        return "trainer";
    case TravelDestinationPurpose::Explore:
        return "explore";
    case TravelDestinationPurpose::GenericRpg:
        return "rpg";
    case TravelDestinationPurpose::Grind:
        return "grind";
    case TravelDestinationPurpose::Boss:
        return  "boss";
    case TravelDestinationPurpose::GatherFishing:
    case TravelDestinationPurpose::GatherHerbalism:
    case TravelDestinationPurpose::GatherMining:
    case TravelDestinationPurpose::GatherSkinning:
        return "gather";
    default:
        return "unknown";
    }
    return "none";
};

std::string QuestTravelDestination::GetTitle() const {
    return ChatHelper::formatQuest(GetQuestTemplate());
}

bool QuestRelationTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    if (!info.GetBoolValue2("has strategy", "rpg quest"))
        return false;

    bool forceThisQuest = info.HasFocusQuest();

    if (forceThisQuest && !info.IsFocusQuest(GetQuestId()))
        return false;

    const Quest* quest = GetQuestTemplate();

    if (GetRelation() == 0)
    {
        // QUEST_BLOCK_20261018: a quest the bot refuses to accept
        // (AcceptAllQuestsAction::ProcessQuest, QuestBlock.h) is no pick-up
        // destination. Quest giver only: GetRelation() is 1 for QuestTaker
        // (TravelMgr.h), so turning such a quest in stays possible.
        if (quest_block::IsQuestBlocked(GetQuestId(), info.GetLevel()))
            return false;

        if (!forceThisQuest && (int32)quest->GetQuestLevel() >= (int32)info.GetLevel() + (int32)5)
            return false;

        // QUEST_SELECTION_FIX_20261018: the core's level window for every
        // pick-up (Player::CanTakeQuest / SatisfyQuestLevel): MaxLevel 0 is
        // "no maximum". It was read as "maximum 0" for all but LLM class
        // quests, which made 97% of the quest givers impossible.
        if (!quest_travel_selection::PickupLevelAllowed(info.GetLevel(), quest->GetMinLevel(), quest->GetMaxLevel()))
            return false;

        // QUEST_ACCEPT_LEVEL_M3_20261025: an organic bot does not travel to pick up
        // a quest whose objectives it cannot work on yet (same level rules as
        // QuestObjectiveTravelDestination::IsPossible). Turn-in is relation 1.
        if (info.IsOrganic() && !forceThisQuest &&
            sTravelMgr.IsOrganicPickupLevelBlocked(GetQuestId(), info.GetLevel(), info.GetBoolValue("can fight elite")))
            return false;

        // QUEST_SCRIPT_ITEM_SOURCE_20261108: no pick-up trip for a quest with an
        // item objective that has no proven source (all bots, same rule as the accept).
        if (!forceThisQuest && sTravelMgr.QuestItemSourceMissing(quest, info.IsOrganic()))
            return false;

        // QUEST_SELECTION_FIX_20261018: race and class of the quest itself
        // (Player::SatisfyQuestRace / SatisfyQuestClass). Prerequisites need
        // the bot's quest log and are checked per quest in IsActive.
        if (!quest_travel_selection::PickupRaceClassAllowed(quest->GetRequiredRaces(), info.GetRaceMask(),
                quest->GetRequiredClasses(), info.GetClassMask(), info.IsInGroup() || info.IsInRaid()))
            return false;

        if (OnMap(info.GetPosition())) //CanTakeQuest will check required conditions which will fail on a different map.
            if (quest->GetRequiredCondition())          //So we skip this quest for now.
                return false;

        if (!info.HasFocusQuest())
        {
            // QUEST_ACTIVITY_20261125: native acceptance needs one free slot.
            // Reserving five/ten blocked new work before grey cleanup's
            // three-slot threshold, even though the log could accept quests.
            if (info.GetUint8Value("free quest log slots") < 1)
                return false;

            //Do not try to pick up dungeon/elite quests in instances without a group.
            if ((quest->GetType() == QUEST_TYPE_ELITE || quest->GetType() == QUEST_TYPE_DUNGEON) && !info.GetBoolValue("can fight boss"))
                return false;
        }
    }
    else
    {
        //Do not try to hand-in dungeon/elite quests in instances without a group.
        if ((quest->GetType() == QUEST_TYPE_ELITE || quest->GetType() == QUEST_TYPE_DUNGEON) && !info.GetBoolValue("can fight boss"))
        {
            if (IsOverWorld(info.GetPosition()))
                return false;
        }
    }

    return true;
}

// FOLLOWER_TURNIN_V2_20261029: per quest id, never entry-wide. Organic TESTBOT
// party members on the bot's map only (the member fetch in
// ChooseTravelTargetAction uses the same filter).
static bool PartyMemberCanRewardQuestId(Player* bot, uint32 questId)
{
    auto roster = bot ? bot->GetRouteRoster() : nullptr;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!roster || !quest)
        return false;

    for (ObjectGuid const& memberGuid : roster->members)
    {
        Player* member = sObjectMgr.GetPlayer(memberGuid);
        if (!member || !member->IsInWorld())
            continue;

        bool const memberOrganic = member->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(member->GetSession()->GetAccountId());
        if (!BoundedMemberTakerMemberCounts(member == bot, GetBotAI(member) != nullptr, memberOrganic, member->GetMapId() == bot->GetMapId()))
            continue;

        if (!member->GetQuestRewardStatus(questId) && member->CanRewardQuest(quest, false))
            return true;
    }

    return false;
}

bool QuestRelationTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const {
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    if(!IsPossible(info))
        return false;

    bool forceThisQuest = info.HasFocusQuest(); //Checked in IsPossible if it's 'this' quest.

    if (GetRelation() == 0)
    {
        // QUEST_BLOCK_20261018: same rule as IsPossible, with the live level
        // (an active pick-up target is dropped when the rule applies).
        if (quest_block::IsQuestBlockedForBot(bot, GetQuestId()))
            return false;

        // TRAVEL_WORK_RECOVERY_20261018 (F1): only a real instance (dungeon,
        // raid, battleground) limits quest givers to the bot's own map. The
        // old test (!IsContinent) also matched transit maps such as the
        // Deeprun Tram (369), so every pick-up trip through the tram was
        // cancelled on arrival there and the bot stayed stranded.
        if (travel_work_recovery::QuestGiverMustShareMap(bot->GetMap()->Instanceable()))
        {
            WorldPosition* closestPoint = GetClosestPoint(bot);

            if (!closestPoint || closestPoint->getMapId() != bot->GetMapId())
                return false;
        }

        // QUEST_SELECTION_FIX_20261018: availability of THIS quest, not of
        // the NPC. The old "can accept quest npc::<entry>" was true when any
        // quest of the NPC was available, so a class quest with an unmet
        // prerequisite (or for another race/class) counted as active because
        // of a different quest of the same giver. "can accept quest id" uses
        // the core (Player::CanTakeQuest: status, race, class, level incl.
        // MaxLevel 0 = none, prerequisites, exclusive group, conditions) plus
        // the per-quest dialog status. "group or" + following party keeps
        // group trips: a member who can take the quest still counts.
        std::string const questQualifier = std::to_string(GetEntry()) + " " + std::to_string(GetQuestId());

        if (forceThisQuest)
        {
            if (!AI_VALUE2(bool, "group or", "following party,can accept quest id::" + questQualifier)) //Noone has yellow exclamation mark.
                if (!AI_VALUE2(bool, "group or", "following party,can accept quest low level id::" + questQualifier)) //Noone can do this quest.
                    return false;
        }
        else
        {
            if (info.GetBoolValue("can fight equal"))
            {
                if (!AI_VALUE2(bool, "group or", "following party,can accept quest id::" + questQualifier)) //Noone has yellow exclamation mark.
                    if (!AI_VALUE2(bool, "group or", "following party,can accept quest low level id::" + questQualifier + ",need quest reward::" + std::to_string(GetQuestId()))) //Noone can do this quest for a usefull reward.
                        return false;
            }
            else
            {
                if (!AI_VALUE2(bool, "group or", "following party,can accept quest id::" + questQualifier)) //Noone has yellow exclamation mark.
                    if (!AI_VALUE2(bool, "group or", "following party,can accept quest low level id::" + questQualifier)) //Noone can pick up this quest for money.
                        return false;
            }
        }
    }
    else
    {
        // A followed member who can turn something in to this entry must not
        // pull this bot onto a quest id it has already been rewarded for.
        // FOLLOWER_TURNIN_V2_20261029: the entry-wide test below is what made
        // that loop possible. For a quest id this bot was already rewarded for,
        // the trip is active only while a party member on this map can hand in
        // THIS quest id now; it ends the moment that member hands it in, leaves
        // the map or the group. Quests not rewarded keep the old test.
        // Organic TESTBOT group leaders only; everyone else keeps the old
        // unconditional return false.
        if (!TravelerMaySelectQuestTaker(bot->GetQuestRewardStatus(GetQuestId())))
        {
            Group* const takerGroup = bot->GetGroup();
            if (!BoundedMemberTakerApplies(info.IsOrganic(), ai->HasRealPlayerMaster(),
                    takerGroup && takerGroup->IsLeader(bot->GetObjectGuid())))
                return false;

            if (!PartyMemberCanRewardQuestId(bot, GetQuestId()))
                return false;
        }
        else if (!ai->HasRealPlayerMaster())
        {
            // LOW_ACTIVITY_FIX_20261104: own quest status first (QuestTakerSelection.h),
            // per quest id, never entry-wide. Applies to TESTBOTs and RNDBOTs.
            Quest const* const ownQuest = GetQuestTemplate();
            bool const ownJustified = ownQuest && OwnTakerStatusJustifies(
                bot->FindQuestSlot(GetQuestId()) < MAX_QUEST_LOG_SIZE || ownQuest->IsAutoComplete(), bot->CanRewardQuest(ownQuest, false) && !quest_reward_unique::RewardBlocked(bot, ownQuest)); // LOW_ACTIVITY_FIX_20261104; STALL_UNIQUE_REWARD_20261123: auto-complete quests are never in the log
            bool leaderAssist = false;
            if (!ownJustified)
            {
                Group* const takerGroup = bot->GetGroup();
                leaderAssist = BoundedMemberTakerApplies(info.IsOrganic(), false,
                        takerGroup && takerGroup->IsLeader(bot->GetObjectGuid())) &&
                    PartyMemberCanRewardQuestId(bot, GetQuestId());
            }
            if (!AutonomousTakerTripAllowed(ownJustified, leaderAssist))
                return false;
        }
        else if (!AI_VALUE2(bool, "group or", "following party,can turn in quest npc::" + std::to_string(GetEntry())))
            return false;

        // QUEST_CHAIN_FIX_20261102: a taker that only a script spawns
        // (spawntimesecs < 0) and is not spawned now is no destination for a
        // bot without a real master (TESTBOT and RNDBOT). Live state: the trip
        // becomes possible again as soon as it spawns. The quest is kept.
        if (GetEntry() < 0 && !ai->HasRealPlayerMaster() &&
            quest_chain_fix::TakerUnspawnedNow(bot, GetQuestId()))
            return false;
    }

    if (GetEntry() > 0)
    {
        return !GuidPosition(HIGHGUID_UNIT, GetEntry()).IsHostileTo(bot);
    }

    return true;
}

std::string QuestRelationTravelDestination::GetTitle() const {
    std::ostringstream out;

    out << "talk to ";

    if (GetRelation() == 0)
        out << "questgiver ";
    else
        out << "questtaker ";

    out << ChatHelper::formatWorldEntry(GetEntry());
    return out.str();
}

// AREA_LEVEL_N5_20261025: checked for the Mudpaw drop quest (quest level 8,
// objective creatures level 8-10, area level 5): the area level and the level
// guard (IsLocationLevelValid / IsLocationClearlyTooHigh) do not block it.
// Below level 7 the quest-level rule here (quest level <= bot level + 1) and
// the creature rule (max level <= bot level + 4) do, on purpose: they are the
// safety checks and stay unchanged. From level 7 nothing in this function
// blocks it; the hand-in-first travel choice did (TURNIN_BACKOFF_N2_20261025).
bool QuestObjectiveTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    if (!info.GetBoolValue2("has strategy", "rpg quest"))
        return false;

    bool forceThisQuest = info.HasFocusQuest();

    if (forceThisQuest && !info.IsFocusQuest(GetQuestId()))
        return false;

    bool skipShouldGrindCheck = false;

    //Check mob level
    if (GetEntry() > 0)
    {
#ifdef MANGOSBOT_TWO
        switch (GetQuestId())
        {
            case 12779: //An End To All Things
                skipShouldGrindCheck = true;
        }
#endif
    }

    if (!forceThisQuest)
    {
        // QUEST_ACCEPT_LEVEL_M3_20261025: same rule as before, now shared with
        // organic quest acceptance (QuestAcceptLevel.h).
        if (!quest_accept_level::ObjectiveQuestLevelAllowed(GetQuestTemplate()->GetQuestLevel(), info.GetLevel()))
            return false;

        if (!skipShouldGrindCheck && GetQuestTemplate()->GetQuestLevel() + 5 > (int)info.GetLevel() && !info.GetBoolValue("can fight equal"))
            return false;
    }

    if (info.IsInRaid() != (GetQuestTemplate()->GetType() == QUEST_TYPE_RAID))
        return false;


    bool skipKillableCheck = false;

    //Check mob level
    if (GetEntry() > 0)
    {
#ifdef MANGOSBOT_TWO        
        switch (GetQuestId()) {
        case 12680: //Grand Theft Palomino
        case 12687: //Into the Realm of Shadows
        case 12698: //The Gift That Keeps On Giving
        case 12779: //An End To All Things
        case 12801: //The Light of Dawn
        case 12701: //Massacre At Light's Point
            skipKillableCheck = true;
        }
#endif

        CreatureInfo const* cInfo = GetCreatureInfo();

        if (cInfo->NpcFlags & UNIT_NPC_FLAG_VENDOR && GetQuestTemplate()->ReqItemId[GetObjective()])
        {
            ItemPrototype const* proto = sObjectMgr.GetItemPrototype(GetQuestTemplate()->ReqItemId[GetObjective()]);
            if (GetQuestTemplate()->ReqItemCount[GetObjective()] * proto->BuyPrice > info.GetMoney()) //Need more money.
                return false;

            skipKillableCheck = true;
        }

        // QUEST_SCRIPT_ITEM_SOURCE_20261108: an npc that gives the item through its
        // script is talked to, not fought: no creature level limit, as for a vendor.
        if (GetQuestTemplate()->ReqItemId[GetObjective()] &&
            sPlayerbotAIConfig.QuestScriptItemSourceFor(uint32(GetEntry()), GetQuestTemplate()->ReqItemId[GetObjective()]))
            skipKillableCheck = true;

        if (!skipKillableCheck && !forceThisQuest)
        {
            // QUEST_ACCEPT_LEVEL_M3_20261025: same rule as before (QuestAcceptLevel.h).
            if (cInfo && !quest_accept_level::ObjectiveCreatureLevelAllowed(cInfo->MaxLevel, info.GetLevel()))
                return false;

            //Do not try to hand-in dungeon/elite quests in instances without a group.
            if (cInfo->Rank > CREATURE_ELITE_NORMAL)
            {
                if (!IsOverWorld(info.GetPosition()) && info.GetPosition().getMapId() != 609 && !info.GetBoolValue("can fight boss"))
                    return false;
                else if (!info.GetBoolValue("can fight elite"))
                    return false;
            }
        }
    }

    if (!forceThisQuest)
    {
        if (!skipKillableCheck && GetQuestTemplate()->GetType() == QUEST_TYPE_ELITE && !info.GetBoolValue("can fight elite"))
            return false;

        //Do not try to do dungeon/elite quests in instances without a group.
        if ((GetQuestTemplate()->GetType() == QUEST_TYPE_ELITE || GetQuestTemplate()->GetType() == QUEST_TYPE_DUNGEON || GetQuestTemplate()->GetType() == QUEST_TYPE_RAID) && !info.GetBoolValue("can fight boss"))
        {
            if (!IsOverWorld(info.GetPosition()))
                return false;
        }

        //Do not try to do pvp quests in bg's (no way to travel there). 
        if (GetQuestTemplate()->GetType() == QUEST_TYPE_PVP)
        {
            if (!IsOverWorld(info.GetPosition()))
                return false;
        }
    }

    return true;
}

bool QuestObjectiveTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const
{
    return EvaluateActivity(bot, info, false);
}

bool QuestObjectiveTravelDestination::EvaluateActivity(Player* bot, const PlayerTravelInfo& info, bool ownStatusCheck,
    creature_work::Availability* observed, bool ignoreLocalAvailability) const
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    if (!IsPossible(info))
        return false;

    bool forceThisQuest = info.HasFocusQuest();

    bool skipKillableCheck = false;

    if (GetEntry() > 0)
    {
#ifdef MANGOSBOT_TWO
        switch (GetQuestId())
        {
            case 12848: //The Endless Hunger
                skipKillableCheck = true;
                break;
            case 12680: //Grand Theft Palomino
                switch (GetEntry())
                {
                    case 28605: //Havenshire horse
                    case 28606:
                    case 28607: return !AI_VALUE2(bool, "trigger active", "in vehicle") && ai->CanSpellClick(bot, GetEntry()); break;
                    case 28653: //Salanar the Horseman
                        return true;
                        break;
                }
                break;
            case 12687: //Into the Realm of Shadows
                switch (GetEntry())
                {
                    case 28768: //Dark Rider of Acherus
                    case 28909:
                    case 28782: //Acherus Deathcharger
                        return !AI_VALUE2(bool, "trigger active", "in vehicle");
                    case 29501: //Scourge Gryphon (return to hand in)
                        return AI_VALUE2(bool, "trigger active", "in vehicle");
                }
                break;
            case 12698: //The Gift That Keeps On Giving
                switch (GetEntry())
                {
                    case 28819: //Scarlet Miner
                        return !bot->FindGuardianWithEntry(28845);
                    case 28658: //Gothic the Harvester
                        return bot->FindGuardianWithEntry(28845);
                }
                break;
            case 12701: //Massacre At Light's Point
                switch (GetEntry())
                {
                    case 28833: //Scarlet Cannon
                        return DistanceTo(bot) < 30.0f;
                }
        }
#endif

        CreatureInfo const* cInfo = GetCreatureInfo();

        if (!skipKillableCheck && cInfo->NpcFlags & UNIT_NPC_FLAG_VENDOR && GetQuestTemplate()->ReqItemId[GetObjective()] &&
            !GuidPosition(HIGHGUID_UNIT, GetEntry()).IsHostileTo(bot))
        {
            skipKillableCheck = true;
        }
    }

    if (!skipKillableCheck)
        skipKillableCheck = ai->CanSpellClick(bot, GetEntry());

    // NEED_QUEST_OBJECTIVE_SPLIT_20261106: AT destinations share an objective
    // index with kill/GO rows on mixed quests. Gate them on m_explored only —
    // not on NeedQuestObjective (concrete counts), which must go false when
    // kills/GO are done so creature destinations become inactive.
    if (exploration_quest_travel::IsAreaTriggerQuestEntry(GetEntry()))
    {
        Quest const* quest = GetQuestTemplate();
        auto const statusIt = bot->getQuestStatusMap().find(GetQuestId());
        if (!quest || statusIt == bot->getQuestStatusMap().end())
            return false;
        if (!exploration_quest_travel::AreaTriggerObjectiveDestinationActive(
                true,
                exploration_quest_travel::NeedsExploreObjective(
                    quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
                    statusIt->second.m_status == QUEST_STATUS_INCOMPLETE,
                    statusIt->second.m_explored)))
            return false;
    }
    else
    {
        std::vector<std::string> qualifier = { std::to_string(GetQuestTemplate()->GetQuestId()), std::to_string(GetObjective()) };

        if (!AI_VALUE2(bool, "group or", "following party,need quest objective::" + Qualified::MultiQualify(qualifier, ","))) //Noone needs the quest objective.
            return false;
    }

    // Item failure memory belongs to the item use, not to every destination
    // of this objective. Native availability and WORK recovery judge the spot.

    // QUEST_REQSOURCE_TRAVEL_FIX_20261107: a drop source of the ReqSource item
    // this objective needs is only a destination while the bot lacks the item.
    // With it in the bag, the objective target is the destination. The open
    // objective was checked just above. Shared rule (QuestValues.cpp), also
    // used by the focus quest path.
    if (QuestSourceDropSatisfied(bot, GetQuestTemplate(), GetObjective(), GetEntry()))
        return false;

    // GO_REQ_ITEM_G2_20261024: an organic TESTBOT without the key / quest item
    // this gameobject needs cannot complete the use; do not pick it. At most a
    // bag count per listed item, only for gameobject objectives that have one.
    if (GetEntry() < 0 && info.IsOrganic() && !ai->HasRealPlayerMaster() && !HasRequiredItems(bot))
        return false;

    // QUEST_ITEM_CHAIN_M2_20261025: an organic TESTBOT that already carries
    // enough source items for the rest of a chain objective goes to the spell
    // focus instead of killing/looting more sources.
    if (GetEntry() > 0 && info.IsOrganic() && !ai->HasRealPlayerMaster())
    {
        if (quest_item_chain::Link const* link = QuestItemChainFor(GetQuestId(), GetObjective()))
        {
            if (link->focusId && quest_item_chain::SourceCoversRemaining(bot->GetItemCount(link->createdItem, false),
                    bot->GetItemCount(link->sourceItem, false), GetQuestTemplate()->ReqItemCount[GetObjective()]))
                return false;
        }
    }

    WorldPosition botPos(bot);

    if (!skipKillableCheck && GetEntry() > 0 && !IsOut(botPos))
    {
        if (ignoreLocalAvailability)
            return true;
        TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");

        bool const workingOnIt = target->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK && target->GetDestination() == this;

        //Only look for the target if it is unique or if we are currently working on it.
        if (IsUnique() || workingOnIt)
        {
            uint32 alive = 0, free = 0;
            uint32 tapped = 0;
            CountTargetsOfEntry(ai, bot, GetEntry(), alive, free, observed ? &tapped : nullptr);

            if (observed)
            {
                *observed = free ? creature_work::Availability::Free :
                    alive && tapped == alive ? creature_work::Availability::Tapped : creature_work::Availability::Empty;
                return true; // The owning status check handles local availability.
            }

            // QUEST_DRY_VISIT_20261024 (R3): remember that there was something
            // to kill during this WORK. Only the bot's own target is touched.
            if (ownStatusCheck && workingOnIt && free)
                target->NoteWorkSawFreeTarget();

            if (!alive)
            {
                // QUEST_OBJECTIVE_WORK_20261024 (R2): an organic bot that just
                // arrived at a spawn whose creature is dead or out of sight waits
                // a short respawn grace instead of ending WORK on the first check.
                bool const organicOwnWork = workingOnIt && info.IsOrganic() && target->IsOrganicOwnObjective();
                return organic_quest::NoAliveKeepsActive(organicOwnWork, uint32(std::max(0, target->GetExpiredTime())));
            }

            // TRAVEL_WORK_RECOVERY_20261018 (F5): alive but all tapped by
            // others. After a short grace the objective counts as exhausted
            // here, so WORK ends instead of waiting out its budget.
            if (travel_work_recovery::KillDestinationExhausted(workingOnIt, true, free, uint32(std::max(0, target->GetExpiredTime()))))
                return false;

            return true;
        }
    }

    return true;
}

std::string QuestObjectiveTravelDestination::GetTitle() const {
    std::ostringstream out;

    if (GetQuestTemplate()->ReqItemCount[GetObjective()] > 0)
        out << "loot " << ChatHelper::formatItem(sObjectMgr.GetItemPrototype(GetQuestTemplate()->ReqItemId[GetObjective()]), 0, 0) << " from";
    else if (GetEntry() > 0)
        out << "kill";
    else
        out << "use";

    out << " " << ChatHelper::formatWorldEntry(GetEntry());

    out << " (objective " << (GetObjective() + 1) << ")";

    return out.str();
}

// GO_REQ_ITEM_G2_20261024: generic, from the gameobject lock and the quest
// template; no quest ids. Called from the constructor only.
void QuestObjectiveTravelDestination::ResolveRequiredItems()
{
    if (GetEntry() >= 0)
        return;

    auto addUnique = [](std::vector<uint32>& list, uint32 itemId)
    {
        if (itemId && std::find(list.begin(), list.end(), itemId) == list.end())
            list.push_back(itemId);
    };

    if (GameObjectInfo const* goInfo = sObjectMgr.GetGameObjectInfo(uint32(-GetEntry())))
    {
        if (uint32 const lockId = goInfo->GetLockId())
        {
            if (LockEntry const* lock = sLockStore.LookupEntry(lockId))
            {
                uint8 slotTypes[MAX_LOCK_CASE];
                for (int i = 0; i < MAX_LOCK_CASE; ++i)
                    slotTypes[i] = uint8(lock->Type[i]);
                if (organic_quest::LockNeedsKeyItem(slotTypes, MAX_LOCK_CASE))
                    for (int i = 0; i < MAX_LOCK_CASE; ++i)
                        if (lock->Type[i] == LOCK_KEY_ITEM)
                            addUnique(requiredKeyItems, lock->Index[i]);
            }
        }
    }

    Quest const* quest = GetQuestTemplate();
    uint8 const objective = GetObjective();
    if (!quest || objective >= QUEST_OBJECTIVES_COUNT)
        return;

    // QUEST_ITEM_CHAIN_M2_20261025: a spell focus object of an item chain needs
    // the source item in the bag (checked by the G2 rule, organic only).
    if (quest_item_chain::Link const* link = QuestItemChainFor(GetQuestId(), objective))
        if (link->focusId && GetEntry() < 0 && SpellFocusOfObject(uint32(-GetEntry())) == link->focusId)
            addUnique(requiredSpellItems, link->sourceItem);

    uint32 const spell = quest->ReqSpell[objective];
    if (!organic_quest::SpellObjectiveOnGameObject(quest->ReqCreatureOrGOId[objective], GetEntry(), spell))
        return;

    std::vector<uint32> candidates = { quest->GetSrcItemId() };
    for (uint32 i = 0; i < QUEST_SOURCE_ITEM_IDS_COUNT; ++i)
        candidates.push_back(quest->ReqSourceId[i]);
    for (uint32 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
        candidates.push_back(quest->ReqItemId[i]);

    for (uint32 const itemId : candidates)
    {
        ItemPrototype const* proto = itemId ? sObjectMgr.GetItemPrototype(itemId) : nullptr;
        if (!proto)
            continue;
        for (uint32 k = 0; k < MAX_ITEM_PROTO_SPELLS; ++k)
        {
            if (proto->Spells[k].SpellId == spell)
            {
                addUnique(requiredSpellItems, itemId);
                break;
            }
        }
    }
}

bool QuestObjectiveTravelDestination::HasRequiredItems(Player* bot) const
{
    if (!bot || (requiredKeyItems.empty() && requiredSpellItems.empty()))
        return true;

    auto hasAny = [bot](std::vector<uint32> const& list)
    {
        for (uint32 const itemId : list)
            if (bot->HasItemCount(itemId, 1, false))
                return true;
        return false;
    };

    return organic_quest::RequiredItemsMet(true, requiredKeyItems.empty(), !requiredKeyItems.empty() && hasAny(requiredKeyItems),
        requiredSpellItems.empty(), !requiredSpellItems.empty() && hasAny(requiredSpellItems));
}

uint8 QuestObjectiveTravelDestination::GetObjective() const
{
    switch (GetPurpose())
    {
    case TravelDestinationPurpose::QuestObjective1:
        return 0;
    case TravelDestinationPurpose::QuestObjective2:
        return 1;
    case TravelDestinationPurpose::QuestObjective3:
        return 2;
    case TravelDestinationPurpose::QuestObjective4:
        return 3;
    default:
        return 0;
    }
    return 0;
}

bool RpgTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    // Don't send low-level bots on RPG travel — the path to any NPC typically
    // crosses level 5+ mobs that kill level 1-4 bots instantly, creating a death loop.
    if (info.GetLevel() < 5)
        return false;

    // RPG_ISPOSSIBLE_AREA_FIX_20261019: no area level check here. The one that
    // stood here read GuidPosition(HIGHGUID_UNIT, GetEntry()), which carries no
    // spawn position: always map 0 (0,0) = area 278 (level 32), so every RPG
    // destination (vendor, repair, trainer, mail, AH, generic rpg) was refused
    // below level 27. The level of each real destination point is checked in
    // TravelMgr::IsLocationLevelValid (level guard, start zone lock) and again
    // in ChooseTravelTargetAction::SetBestTarget.

    //Horde pvp baracks
    if (ClosestMapId(info.GetPosition()) == 450 && info.GetTeam() == ALLIANCE)
        return false;

    //Alliance pvp baracks
    if (ClosestMapId(info.GetPosition()) == 449 && info.GetTeam() == HORDE)
        return false;

    return true;
}

bool RpgTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    if (!IsPossible(info))
        return false;   

    // Taxi-cheat bots already use flight masters as route graph transitions.
    // Sending them to one as an ambient roleplay destination adds a second,
    // purposeless source of flight-master crowds and random taxi rides.
    if (HasNpcFlag(UNIT_NPC_FLAG_FLIGHTMASTER) && bot->isTaxiCheater())
        return false;

    // DISABLE_PROFESSIONS_20261104: a tradeskill trainer with nothing left to teach this bot
    // (profession spells are filtered out of "available trainers") is no
    // destination, also for a trip that was chosen before. Weapon masters
    // with a trainable weapon skill stay in the list.
    if (GetPurpose() == TravelDestinationPurpose::Trainer && GetEntry() > 0 && disable_professions::Active(ai))
    {
        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(GetEntry());
        if (cInfo && cInfo->TrainerType == TRAINER_TYPE_TRADESKILLS)
        {
            std::vector<int32> const trainers = AI_VALUE2(std::vector<int32>, "available trainers", (uint32)TRAINER_TYPE_TRADESKILLS);
            if (std::find(trainers.begin(), trainers.end(), GetEntry()) == trainers.end())
                return false;
        }
    }

    //Once the target rpged with it is added to the ignore list. We can now move on.
    std::set<ObjectGuid>& ignoreList = AI_VALUE(std::set<ObjectGuid>&,"ignore rpg target");

    for (auto& i : ignoreList)
    {
        if (i.GetEntry() == GetEntry())
        {
            return false;
        }
    }    

    return !GuidPosition(HIGHGUID_UNIT, GetEntry()).IsHostileTo(bot);
}

std::string RpgTravelDestination::GetTitle() const 
{
    std::ostringstream out;

    switch (GetPurpose())
    {    
    case TravelDestinationPurpose::Vendor:
        out << "sell items to";
        break;
    case TravelDestinationPurpose::AH:
        out << "put items on auction at";
        break;
    case TravelDestinationPurpose::Repair:
        out << "repair at";
        break;
    case TravelDestinationPurpose::Mail:
        out << "receive mail from";
        break;
    case TravelDestinationPurpose::Trainer:
        out << "train a skill at";
        break;
    case TravelDestinationPurpose::GenericRpg: 
        out << "find"; //Named travel purpose.
        break;
    default:
        out << "";
        break;
    }

    /*
    out << " " << GetShortName();

    if (GetEntry() > 0)
        out << " npc ";
    else
        out << " object ";

    */

    out << " ";

    out << ChatHelper::formatWorldEntry(GetEntry());

    return out.str();
}

AreaTableEntry const* ZoneTravelDestination::GetArea() const
{
    for (uint32 areaid = 0; areaid <= sAreaStore.GetNumRows(); ++areaid)
    {
        AreaTableEntry const* areaEntry = sAreaStore.LookupEntry<AreaEntry>(areaid);
        if (areaEntry && areaEntry->ID == GetEntry())
        {
            return areaEntry;
        }
    }

    return nullptr;
}

bool ExploreTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    AreaTableEntry const* area = GetArea();

    if (GetLevel() && (uint32)GetLevel() > info.GetLevel() && info.GetLevel() < DEFAULT_MAX_LEVEL)
        return false;

    return true;
}

bool ExploreTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const
{
    if (!IsPossible(info))
        return false;

    AreaTableEntry const* area = GetArea();

    if (area->exploreFlag == 0xffff)
        return false;
    int offset = area->exploreFlag / 32;

    uint32 val = (uint32)(1 << (area->exploreFlag % 32));
    uint32 currFields = bot->GetUInt32Value(PLAYER_EXPLORED_ZONES_1 + offset);

    return !(currFields & val);    
}

bool GrindTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    if (info.GetBoolValue("should sell") && (info.GetBoolValue("can sell") || info.GetBoolValue("can ah sell")))
        return false;

    CreatureInfo const* cInfo = GetCreatureInfo();

#ifdef MANGOSBOT_TWO
    if (cInfo->Rank == CREATURE_ELITE_NORMAL && cInfo->MinLootGold == 0 && info.GetPosition().getMapId() == 609)
        return true;
#endif

    int32 botLevel = info.GetLevel();

    uint8 botPowerLevel = info.GetUint8Value("durability");
    float levelMod = botPowerLevel / 500.0f; //(0-0.2f)
    float levelBoost = botPowerLevel / 50.0f; //(0-2.0f)

    int32 maxLevel = std::max(botLevel * (0.5f + levelMod), botLevel - 5.0f + levelBoost);

    if ((int32)cInfo->MaxLevel > maxLevel) //@lvl5 max = 3, @lvl60 max = 57
        return false;

    int32 minLevel = std::max(botLevel * (0.4f + levelMod), botLevel - 12.0f + levelBoost);

    if ((int32)cInfo->MaxLevel < minLevel) //@lvl5 min = 3, @lvl60 max = 50
        return false;

    if (cInfo->MinLootGold == 0)
        return false;

    if (cInfo->Rank > CREATURE_ELITE_NORMAL && !info.GetBoolValue("can fight elite"))
        return false;

    return true;
}

bool GrindTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    if (!IsPossible(info))
        return false;

    if (!GuidPosition(bot).IsHostileTo(GuidPosition(HIGHGUID_UNIT, GetEntry()), bot->GetInstanceId()))
        return false;

    // TRAVEL_WORK_RECOVERY_20261018 (F5): while the bot works at this grind
    // spot, it stays active only if a free creature of this entry is around
    // (after a short grace). Only for the bot's own WORK on this destination,
    // so the destination search and other bots are unaffected.
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (target && target->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK && target->GetDestination() == this && !IsOut(WorldPosition(bot)))
    {
        uint32 alive = 0, free = 0;
        CountTargetsOfEntry(ai, bot, GetEntry(), alive, free);

        if (travel_work_recovery::KillDestinationExhausted(true, true, free, uint32(std::max(0, target->GetExpiredTime()))))
            return false;
    }

    return true;
}

std::string GrindTravelDestination::GetTitle() const
{
    std::ostringstream out;

    out << "get xp or gold from killing ";

    out << ChatHelper::formatWorldEntry(GetEntry());

    return out.str();
}

bool BossTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    if (!info.GetBoolValue("can fight boss"))
        return false;

    CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(GetEntry());

    if ((int32)cInfo->MaxLevel > info.GetLevel() + 3)
        return false;
    
    const MapEntry* mapEntry = ClosetMapEntry(info.GetPosition());
    
    if (info.IsInGroup())
    {
        if (info.IsInRaid())
        {
#ifndef MANGOSBOT_TWO
            if (mapEntry && mapEntry->IsNonRaidDungeon())
#else
            if (mapEntry && mapEntry->IsNonRaidDungeon())
#endif
                return false;
        }
        else if (mapEntry && mapEntry->IsRaid())
            return false;
    }

    //Ragefire casm
    if (ClosestMapId(info.GetPosition()) == 389 && info.GetTeam() == ALLIANCE)
        return false;

    //Stockades
    if (ClosestMapId(info.GetPosition()) == 34 && info.GetTeam() == HORDE)
        return false;

    //Do not move to overworld bosses/uniques that are far away.
    if (mapEntry && mapEntry->IsContinent() && DistanceTo(info.GetPosition()) > 2000.0f)
        return false;

    return true;
}

bool BossTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    if (!IsPossible(info))
        return false;

    if (!GuidPosition(bot).IsHostileTo(GuidPosition(HIGHGUID_UNIT, GetEntry()), bot->GetInstanceId()))
        return false;

    WorldPosition botPos(bot);

    if (!IsOut(botPos))
    {
        std::list<ObjectGuid> targets = AI_VALUE(std::list<ObjectGuid>, "possible targets");

        for (auto& target : targets)
            if (target.GetEntry() == GetEntry() && target.IsCreature() && ai->GetCreature(target) && ai->GetCreature(target)->IsAlive())
                return true;

        return false;
    }

    if (!AI_VALUE2(bool, "has upgrade",  GetEntry()))
        return false;

    return true;
}

std::string BossTravelDestination::GetTitle() const
{
    std::ostringstream out;

    out << "get loot from ";

    out << ChatHelper::formatWorldEntry(GetEntry());

    return out.str();
}

bool GatherTravelDestination::IsPossible(const PlayerTravelInfo& info) const
{
    uint32 skillId = SKILL_NONE;
    uint32 reqSkillValue = 0;

    if (GetPurpose() == TravelDestinationPurpose::GatherFishing)
    {
        skillId = SKILL_FISHING;

        int32 reqSkillValue = sObjectMgr.GetFishingBaseSkillLevel(GetEntry());

        if (!reqSkillValue) //no fishable zone or area should be 0
            return false;

        if (reqSkillValue > 5)
            reqSkillValue -= 5; //Give chance to levelup.
    }
    else if (GetEntry() > 0)
    {
        CreatureInfo const* cInfo = GetCreatureInfo();

        if (!cInfo)
            return false;

        skillId = cInfo->GetRequiredLootSkill();
        uint32 targetLevel = cInfo->MaxLevel;
        reqSkillValue = targetLevel < 10 ? 1 : targetLevel < 20 ? (targetLevel - 10) * 10 : targetLevel * 5;
    }
    else
    {
        GameObjectInfo const* goInfo = GetGoInfo();

        if (!goInfo)
            return false;

        uint32 lockId = goInfo->GetLockId();
        LockEntry const* lockInfo = sLockStore.LookupEntry(lockId);
        if (!lockInfo)
            return false;

        for (int i = 0; i < 8; ++i)
        {
            if (lockInfo->Type[i] == LOCK_KEY_SKILL)
                if (SkillByLockType(LockType(lockInfo->Index[i])) > 0)
                {
                    skillId = SkillByLockType(LockType(lockInfo->Index[i]));
                    reqSkillValue = std::max((uint32)1, lockInfo->Skill[i]);
                    break;
                }
        }
    }

    if (!info.GetCurrentSkill((SkillType)skillId))
        return false;

    uint32 skillValue = uint32(info.GetCurrentSkill((SkillType)skillId));
    if (reqSkillValue > skillValue)
        return false;

    if (info.GetSkillMax((SkillType)skillId) <= skillValue) //Not able to increase skill.
        return false;

    if (GetPurpose() != TravelDestinationPurpose::GatherFishing && reqSkillValue + 100 < skillValue) //Gray level = no skillup
        return false;

    return true;
}

bool GatherTravelDestination::IsActive(Player* bot, const PlayerTravelInfo& info) const
{
    PlayerbotAI* ai = GetBotAI(bot);
    AiObjectContext* context = ai->GetAiObjectContext();

    if (!IsPossible(info))
        return false;   


    if (GetPurpose() != TravelDestinationPurpose::GatherFishing)
    {
        if (!IsOut(bot))
        {
            if (this->GetEntry() > 0)
            {
                std::list<ObjectGuid> targets = AI_VALUE(std::list<ObjectGuid>, "possible targets");

                for (auto& target : targets)
                    if (target.GetEntry() == GetEntry() && target.IsCreature() && ai->GetCreature(target) && ai->GetCreature(target)->IsAlive())
                        return true;
            }
            else
            {
                std::list<ObjectGuid> targets = AI_VALUE(std::list<ObjectGuid>, "nearest game objects no los");

                for (auto& target : targets)
                    if (target.GetEntry() == GetEntry())
                        return true;
            }

            return false;
        }
    }

    return true;
}

std::string GatherTravelDestination::GetTitle() const {
    std::ostringstream out;

    if (GetPurpose() == TravelDestinationPurpose::GatherFishing)
    {
        out << "fish";
    }
    else
    {   
        switch (GetPurpose())
        {
            case TravelDestinationPurpose::GatherSkinning:
                out << "skin ";
                break;
            case TravelDestinationPurpose::GatherMining:
                out << "mine ";
                break;
            case TravelDestinationPurpose::GatherHerbalism:
                out << "gather from ";
                break;
        }

        out << ChatHelper::formatWorldEntry(GetEntry());
    }

    return out.str();
}

TravelTarget::TravelTarget(PlayerbotAI* ai) : AiObject(ai)
{
    sTravelMgr.SetNullTravelTarget(this);
    SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
}

void TravelTarget::SetTarget(TravelDestination* tDestination1, WorldPosition* wPosition1) {
    if (dynamic_cast<TemporaryTravelDestination*>(tDestination) && tDestination1 != tDestination)
        delete tDestination;

    // A refresh of the same destination must keep a gather that CheckStatus
    // has not released yet. A different destination starts a new trip.
    bool const sameDestination = tDestination1 == tDestination;
    wPosition = wPosition1;
    tDestination = tDestination1;
    creatureWork = {};
    creatureWorkWitness.Clear();
    observedCreatureWork = false;

    if (!sameDestination)
    {
        travelProgress.Reset(); // TRAVEL_PROGRESS_20261122: extensions belong to one destination
        playerTravelOrder = false;
        moveAttemptDistance = -1.f;
        previousObjectivePoint = nullptr; // QUEST_OBJECTIVE_WORK_20261024 (R2)
    }

    if (!sameDestination || !questGathered)
    {
        questGathered = false;
        // Quest gameobjects are the negative entries. Other destinations do
        // not walk the quest log.
        workRecovery.workStart.questItems =
            (tDestination1 && tDestination1->GetEntry() < 0) ? QuestGatherProgress() : 0;
    }

    SetStatus(TravelStatus::TRAVEL_STATUS_TRAVEL);
}

void TravelTarget::CopyTarget(TravelTarget* const target) {
    // QUEST_TRAVEL_RECOVERY_20261016: a move retry count belongs to the
    // destination it was earned on. Kept across a new destination, one failed
    // MoveTo was enough to put a fresh target into cooldown (and would count as
    // an unreachable trip). Same destination again: the count stays.
    bool const sameDestination = target->tDestination == tDestination;
    // UNDERGROUND_NAVMESH_FIX_20261102: another point (spawn / guid) of the
    // same destination is another trip as well. Re-selecting the same
    // destination and point keeps the count.
    bool const samePoint = sameDestination && (target->wPosition == wPosition ||
        (target->wPosition && wPosition && *target->wPosition == *wPosition));

    if (!samePoint)
    {
        moveRetryCount = 0;
        moveAttemptDistance = -1.f;
    }

    SetTarget(target->tDestination, target->wPosition);
    groupMember = target->groupMember;
    forced = target->forced;
    playerTravelOrder = target->playerTravelOrder;
    relevance = target->relevance;
    // TRAVEL_WORK_RECOVERY_20261018 (F4): the refresh count stays with its
    // destination. Copying the fresh 0 every time let "refresh travel target"
    // restart the same destination forever.
    extendRetryCount = travel_work_recovery::RefreshCountAfterCopy(sameDestination, extendRetryCount, target->extendRetryCount);
}

// FACILITY_VISIT_20261030 (FacilityVisit.h) ----------------------------------
static_assert(facility_visit::PurposeTrainer == (uint32)TravelDestinationPurpose::Trainer &&
    facility_visit::PurposeRepair == (uint32)TravelDestinationPurpose::Repair &&
    facility_visit::PurposeVendor == (uint32)TravelDestinationPurpose::Vendor &&
    facility_visit::PurposeAH == (uint32)TravelDestinationPurpose::AH &&
    facility_visit::PurposeMail == (uint32)TravelDestinationPurpose::Mail,
    "FacilityVisit.h purpose bits out of date");

facility_visit::Kind TravelTarget::FacilityKind() const
{
    return tDestination ? facility_visit::KindForPurpose((uint32)tDestination->GetPurpose()) : facility_visit::Kind::None;
}

bool TravelTarget::FacilityFocusApplies() const
{
    facility_visit::FocusInput in;
    in.enabled = sPlayerbotAIConfig.facilityVisitFocus;
    in.kind = FacilityKind();
    in.working = m_status == TravelStatus::TRAVEL_STATUS_WORK;
    in.forced = IsForced();
    in.groupCopy = IsGroupCopy();
    in.realPlayerMaster = ai && ai->HasRealPlayerMaster();
    in.focusRounds = facilityVisit.active ? facilityVisit.focused : 0;
    return facility_visit::FocusApplies(in);
}

void TravelTarget::NoteFacilityCheck(facility_visit::Check check, std::string const& detail, uint32 dropped)
{
    if (m_status == TravelStatus::TRAVEL_STATUS_WORK)
        facilityVisit.NoteCheck(check, detail, dropped);
}

void TravelTarget::NoteFacilityAction(std::string const& action, bool success)
{
    if (m_status == TravelStatus::TRAVEL_STATUS_WORK)
        facilityVisit.NoteAction(action, success);
}

static char const* FacilityVisitStatusName(TravelStatus status)
{
    switch (status)
    {
        case TravelStatus::TRAVEL_STATUS_NONE: return "none";
        case TravelStatus::TRAVEL_STATUS_PREPARE: return "prepare";
        case TravelStatus::TRAVEL_STATUS_READY: return "ready";
        case TravelStatus::TRAVEL_STATUS_TRAVEL: return "travel";
        case TravelStatus::TRAVEL_STATUS_WORK: return "work";
        case TravelStatus::TRAVEL_STATUS_COOLDOWN: return "cooldown";
        case TravelStatus::TRAVEL_STATUS_EXPIRED: return "expired";
        default: return "?";
    }
}

void TravelTarget::EndFacilityVisit(TravelStatus newStatus)
{
    if (!facilityVisit.active)
        return;

    if (sPlayerbotAIConfig.facilityVisitLog && ai && bot)
    {
        std::string const where = std::string(facility_visit::KindName(facilityVisit.kind)) + ":" + std::to_string(facilityVisit.entry);
        sPlayerbotAIConfig.logEvent(ai, "FacilityVisit", where, facilityVisit.Summary(WorldTimer::getMSTime(), FacilityVisitStatusName(newStatus)));
    }

    facilityVisit.active = false;
}

void TravelTarget::SetStatus(TravelStatus status) {
    TravelStatus const diagOldStatus = m_status; // TRAVEL_STEP_DIAG_20261015

    // FACILITY_VISIT_20261030: one line when a facility WORK ends, whatever ends it.
    if (diagOldStatus == TravelStatus::TRAVEL_STATUS_WORK && status != TravelStatus::TRAVEL_STATUS_WORK)
        EndFacilityVisit(status);

    m_status = status;
    startTime = WorldTimer::getMSTime();
    // EXPLORATION_AT_GENERIC_20261106: a new status starts a new budget; a
    // pause of the old one ends here (BeginTravelPause restarts it if needed).
    travelPauseStartMs = 0;
    travelPausedTotalMs = 0;

    switch (m_status) {
    case TravelStatus::TRAVEL_STATUS_NONE:
    case TravelStatus::TRAVEL_STATUS_PREPARE:
    case TravelStatus::TRAVEL_STATUS_EXPIRED:
        statusTime = 1;
        break;
    case TravelStatus::TRAVEL_STATUS_READY:
        statusTime = HOUR *  1000;
        break;
    case TravelStatus::TRAVEL_STATUS_TRAVEL:
        statusTime = GetMaxTravelTime() * 2 + sPlayerbotAIConfig.maxWaitForMove;
        travelStartDistance = (wPosition && bot) ? Distance(bot) : 0.0f; // QUEST_TRAVEL_RECOVERY_20261016
        // TRAVEL_PROGRESS_20261122: a new budget starts its own progress baseline.
        if (bot)
            travelProgress.NewBudget(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(),
                (wPosition && wPosition->getMapId() == bot->GetMapId()) ? travelStartDistance : -1.0f);
        break;
    case TravelStatus::TRAVEL_STATUS_WORK:
        statusTime = WorkExpireDelay(); // QUEST_OBJECTIVE_WORK_20261024 (R2): was GetExpireDelay()
        travelProgress.Reset(); // TRAVEL_PROGRESS_20261122: arrived, the next trip starts over
        // FACILITY_VISIT_20261030: a new facility visit starts here.
        if (diagOldStatus != TravelStatus::TRAVEL_STATUS_WORK && tDestination)
            facilityVisit.Start(FacilityKind(), tDestination->GetEntry(), FacilityFocusApplies(), WorldTimer::getMSTime());
        objectiveAtWork = QuestObjectiveSnapshot(); // QUEST_CYCLE_20261022, GROUP_OBJECTIVE_PROGRESS_20261121
        workSawFreeTarget = false; // QUEST_DRY_VISIT_20261024 (R3)
        takerTurnInFailures = 0; // QUESTTAKER_WORK_FOCUS_20261122
        takerActivationAttempts = 0; // QUESTITEM_TAKER_20261122
        creatureWork = {};
        creatureWorkWitness.Clear();
        observedCreatureWork = false;
        {
            // Level, xp and money start at WORK. The gather count stays the
            // trip baseline so a loot before WORK is still progress.
            uint32 const gatherBaseline = workRecovery.workStart.questItems;
            workRecovery.workStart = GetWorkProgress(); // TRAVEL_WORK_RECOVERY_20261018 (F4)
            if (tDestination->GetEntry() < 0
                && (diagOldStatus == TravelStatus::TRAVEL_STATUS_TRAVEL || diagOldStatus == TravelStatus::TRAVEL_STATUS_READY))
                workRecovery.workStart.questItems = gatherBaseline;
        }
        break;
    case TravelStatus::TRAVEL_STATUS_COOLDOWN:
        statusTime = tDestination->GetCooldownDelay();
    default: break;
    }

    // TRAVEL_STEP_DIAG_20261015: logging only, focus bots only.
    if (bot && QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()))
        QuestLevelingDiag::OnTravelStatusSet(bot, this, uint8(diagOldStatus), uint8(m_status));

    // DRT_REQ_DIAG_20261127 (TEMP): logging only, the watched bots' own travel target only.
    if (bot && ai && drt_req_diag::Watched(bot) && ai->GetAiObjectContext()->HasValue("travel target") &&
        ai->GetAiObjectContext()->GetValue<TravelTarget*>("travel target")->Get() == this)
        drt_req_diag::OnStatus(bot, uint32(diagOldStatus), uint32(m_status), QuestLevelingDiag::CurrentStatusSource(),
            QuestLevelingDiag::CurrentStatusReason(), tDestination ? tDestination->GetTitle() : std::string("none"), GetRetryCount(true));
}

// ---- QUEST_TRAVEL_RECOVERY_20261016 (QuestTravelRecovery.h) ----

namespace
{
    // Event lines only (a suppression starts, a hand-in back-off starts), and
    // only for the focus bots and AiPlayerbot.PinnedBots, so the log stays small.
    bool LogQuestTravelRecovery(Player* bot)
    {
        return bot && (QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()) || sRandomPlayerbotMgr.IsPinnedBot(bot->GetGUIDLow()));
    }
}

bool TravelTarget::GetQuestTravelKey(TravelDestination const* destination, quest_travel_recovery::Key& key)
{
    QuestTravelDestination const* quest = dynamic_cast<QuestTravelDestination const*>(destination);
    if (!quest)
        return false;

    key.questId = quest->GetQuestId();
    key.entry = quest->GetEntry();
    switch (quest->GetPurpose())
    {
        case TravelDestinationPurpose::QuestGiver: key.kind = quest_travel_recovery::Kind::Giver; break;
        case TravelDestinationPurpose::QuestTaker: key.kind = quest_travel_recovery::Kind::Taker; break;
        default:                                   key.kind = quest_travel_recovery::Kind::Objective; break;
    }
    return true;
}

bool TravelTarget::IsQuestTravelSuppressed(TravelDestination const* destination) const
{
    // TURNIN_BACKOFF_N2_20261025: missed hand-ins count too (empty for every
    // bot but an organic TESTBOT, so the early return stays for them).
    // QUEST_TURNIN_RETRIP_20261027: failed re-visits of one giver/taker too.
    if (!questTravelRecovery.memory.Size() && !questTravelRecovery.takerMisses.Size() && !questTravelRecovery.retrips.Size())
        return false;

    quest_travel_recovery::Key key;
    if (!GetQuestTravelKey(destination, key))
        return false;

    uint32 const now = WorldTimer::getMSTime();
    return questTravelRecovery.memory.IsSuppressed(key, now) || questTravelRecovery.takerMisses.IsSuppressed(key, now) ||
        questTravelRecovery.retrips.IsSuppressed(key, now);
}

bool TravelTarget::IsQuestStepSuppressed(uint32 questId, quest_travel_recovery::Kind kind) const
{
    // QUEST_ACTIVITY_20261125: one failed ender must not hide a different
    // ender. Keep the quest fetch while any visible taker is unsuppressed;
    // SetBestTarget still checks each returned destination individually.
    if (kind == quest_travel_recovery::Kind::Taker)
    {
        bool found = false;
        DestinationList const* const lists[] = {
            sTravelMgr.GetQuestDestinations(TravelDestinationPurpose::QuestTaker, questId),
            template_range::SeesTemplateExtension(bot) ?
                sTravelMgr.GetOrganicOnlyQuestDestinations(TravelDestinationPurpose::QuestTaker, questId) : nullptr };
        for (DestinationList const* list : lists)
            if (list)
                for (TravelDestination const* destination : *list)
                {
                    if (!destination)
                        continue;
                    found = true;
                    if (!IsQuestTravelSuppressed(destination))
                        return false;
                }
        return found;
    }
    uint32 const now = WorldTimer::getMSTime();
    return questTravelRecovery.memory.AnySuppressed(questId, kind, now) ||
        questTravelRecovery.takerMisses.AnySuppressed(questId, kind, now) || // TURNIN_BACKOFF_N2_20261025
        questTravelRecovery.retrips.AnySuppressed(questId, kind, now);       // QUEST_TURNIN_RETRIP_20261027
}

// TURNIN_BACKOFF_N2_20261025 (QuestTravelRecovery.h IsTakerMiss/TakerMissSettings).
// Called once per target change, before CopyTarget; no scan.
void TravelTarget::NoteTakerMiss(TravelDestination const* newDestination)
{
    if (!tDestination || !IsOrganicOwnTrip())
        return;

    // QUEST_TURNIN_RETRIP_20261027: the same giver/taker picked again after a
    // visit that did not do the quest step (see IsRetripMiss).
    if (tDestination == newDestination)
    {
        NoteQuestRetrip(true);
        return;
    }

    // QUEST_TURNIN_RETRIP_20261027: leaving a giver/taker whose step got done
    // clears its retrip counter (success reset). Only with a record present.
    if (questTravelRecovery.retrips.Size())
        NoteQuestRetrip(false);

    QuestRelationTravelDestination const* taker = dynamic_cast<QuestRelationTravelDestination const*>(tDestination);
    if (!taker || taker->GetPurpose() != TravelDestinationPurpose::QuestTaker)
        return;

    auto const it = bot->getQuestStatusMap().find(taker->GetQuestId());
    bool const known = it != bot->getQuestStatusMap().end();
    bool const tripEnded = m_status == TravelStatus::TRAVEL_STATUS_WORK || m_status == TravelStatus::TRAVEL_STATUS_COOLDOWN ||
        m_status == TravelStatus::TRAVEL_STATUS_EXPIRED;
    if (!quest_travel_recovery::IsTakerMiss(true, true, false,
        known && it->second.m_status == QUEST_STATUS_COMPLETE, known && it->second.m_rewarded, tripEnded))
        return;

    quest_travel_recovery::Key key;
    if (!GetQuestTravelKey(tDestination, key))
        return;

    uint32 const suppressMs = questTravelRecovery.takerMisses.Note(key, quest_travel_recovery::Failure::Stalled,
        WorldTimer::getMSTime(), quest_travel_recovery::TakerMissSettings());

    if (suppressMs && (LogQuestTravelRecovery(bot) || sPlayerbotAIConfig.organicQuestDiag))
        Log::Instance().out(LOG_BOT_DIAG, "[QuestTravelRecovery] bot=%s guid=%u level=%u event=taker_miss quest=%u entry=%d status=%u misses=%u suppressSec=%u dist=%.1f map=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), key.questId, key.entry, uint32(m_status),
            uint32(questTravelRecovery.takerMisses.Suppressions(key)), suppressMs / IN_MILLISECONDS,
            GetPosition() ? Distance(bot) : -1.0f, bot->GetMapId());
}

bool TravelTarget::HasTakerMiss(TravelDestination const* destination) const
{
    // QUEST_TURNIN_RETRIP_20261027: a taker skipped for failed re-visits counts as missed.
    if (!questTravelRecovery.takerMisses.Size() && !questTravelRecovery.retrips.Size())
        return false;

    quest_travel_recovery::Key key;
    return GetQuestTravelKey(destination, key) &&
        (questTravelRecovery.takerMisses.Suppressions(key) > 0 || questTravelRecovery.retrips.Suppressions(key) > 0);
}

// QUEST_TURNIN_RETRIP_20261027 (QuestTravelRecovery.h IsRetripMiss/RetripSettings).
// Called from NoteTakerMiss only: once per target change, organic own trips
// only, no scan. sameDestination=false: only the success reset is checked.
void TravelTarget::NoteQuestRetrip(bool sameDestination)
{
    QuestRelationTravelDestination const* relation = dynamic_cast<QuestRelationTravelDestination const*>(tDestination);
    if (!relation || !bot)
        return;

    bool const taker = relation->GetPurpose() == TravelDestinationPurpose::QuestTaker;
    if (!taker && relation->GetPurpose() != TravelDestinationPurpose::QuestGiver)
        return;

    auto const it = bot->getQuestStatusMap().find(relation->GetQuestId());
    bool const known = it != bot->getQuestStatusMap().end();
    // Taker: still complete and not rewarded. Giver: still not in the quest log.
    // QUEST_TAKER_CONDITION_20261122 (F5a): a taker quest without any status
    // row was never handed in, so it is no success. It is open only for an
    // auto-complete quest the bot can reward now, otherwise nothing is noted.
    bool stepStillOpen = false;
    if (taker)
    {
        Quest const* const takerQuest = known ? nullptr : sObjectMgr.GetQuestTemplate(relation->GetQuestId());
        quest_taker_condition::TakerStep const step = quest_taker_condition::ClassifyTakerStep(known,
            known && it->second.m_status == QUEST_STATUS_COMPLETE, known && it->second.m_rewarded,
            takerQuest && takerQuest->IsAutoComplete(), takerQuest && bot->CanRewardQuest(takerQuest, false));
        if (step == quest_taker_condition::TakerStep::Unknown)
            return;
        stepStillOpen = step == quest_taker_condition::TakerStep::Open;
    }
    else
        stepStillOpen = !known || (it->second.m_status == QUEST_STATUS_NONE && !it->second.m_rewarded);
    bool const tripEnded = m_status == TravelStatus::TRAVEL_STATUS_WORK || m_status == TravelStatus::TRAVEL_STATUS_COOLDOWN ||
        m_status == TravelStatus::TRAVEL_STATUS_EXPIRED;

    quest_travel_recovery::Key key;
    if (!GetQuestTravelKey(tDestination, key))
        return;

    if (quest_travel_recovery::IsRetripSuccess(true, true, stepStillOpen))
    {
        questTravelRecovery.retrips.Arrived(key);
        return;
    }

    if (!quest_travel_recovery::IsRetripMiss(true, true, sameDestination, stepStillOpen, tripEnded))
        return;

    uint32 const suppressMs = questTravelRecovery.retrips.Note(key, quest_travel_recovery::Failure::Stalled,
        WorldTimer::getMSTime(), quest_travel_recovery::RetripSettings());

    // QUEST_TURNIN_DIAG_20261027: one line per failed re-visit (at most one per
    // target change), throttled per bot and quest.
    TravelMgr::LogQuestTurnInDiag(bot, "retrip", key.questId, key.entry, taker,
        uint32(m_status), GetPosition() ? Distance(bot) : -1.0f,
        uint32(questTravelRecovery.retrips.Failures(key)), uint32(questTravelRecovery.retrips.Suppressions(key)),
        suppressMs / IN_MILLISECONDS);
}

bool TravelTarget::NoteQuestTravelFailure(quest_travel_recovery::Failure failure, char const* reason)
{
    // A trip copied from a group member, a forced trip, or one set for a real
    // player is not this bot's own choice: never remembered against it.
    if (!bot || !ai || groupMember || forced || ai->HasRealPlayerMaster())
        return false;

    quest_travel_recovery::Key key;
    if (!GetQuestTravelKey(tDestination, key))
        return NoteNonQuestRouteFailure(reason); // TRAVEL_DEADLOCK_RECOVERY_20261024

    quest_travel_recovery::Settings const settings;
    uint32 const suppressMs = questTravelRecovery.memory.Note(key, failure, WorldTimer::getMSTime(), settings);

    if (suppressMs && LogQuestTravelRecovery(bot))
    {
        char const* kind = key.kind == quest_travel_recovery::Kind::Taker ? "taker" :
            key.kind == quest_travel_recovery::Kind::Giver ? "giver" : "objective";
        Log::Instance().out(LOG_BOT_DIAG, "[QuestTravelRecovery] bot=%s guid=%u level=%u event=suppress quest=%u entry=%d kind=%s reason=%s suppressions=%u suppressSec=%u map=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), key.questId, key.entry, kind, reason,
            uint32(questTravelRecovery.memory.Suppressions(key)), suppressMs / IN_MILLISECONDS, bot->GetMapId());
    }
    return true;
}

// ---- TRAVEL_DEADLOCK_RECOVERY_20261024 (TravelDeadlockRecovery.h) ----

namespace
{
    ai::travel_deadlock_recovery::Aggregate g_travelDeadlockAggregate;
}

void ai::travel_deadlock_recovery::NoteEvent(Counter counter)
{
    std::uint32_t snapshot[COUNTER_COUNT] = {};
    std::uint32_t elapsedSec = 0;
    if (!g_travelDeadlockAggregate.Note(counter, std::uint32_t(time(nullptr)), AGGREGATE_WINDOW_SEC, snapshot, elapsedSec))
        return;

    // One line per window for all bots, written by whichever bot crossed it.
    // A quiet window writes nothing.
    Log::Instance().out(LOG_BOT_DIAG, "[TravelDeadlock] event=summary window_s=%u follower_leash=%u free_move_blocked=%u follower_request_skipped=%u route_suppressed=%u enabled=%u",
        elapsedSec, snapshot[FollowerLeash], snapshot[FreeMoveBlocked], snapshot[FollowerRequestSkipped], snapshot[RouteSuppressed],
        uint32(sPlayerbotAIConfig.travelDeadlockRecovery));
}

bool TravelTarget::NoteNonQuestRouteFailure(char const* reason)
{
    // NoteQuestTravelFailure already left out group copies, forced trips and
    // bots of a real player, and calls this only without a quest key.
    uint64 const key = GetWorkKey(tDestination);
    if (!travel_deadlock_recovery::NoteNonQuestRouteFailure(sPlayerbotAIConfig.travelDeadlockRecovery, false, key != 0, IsClassTrainerTravel()))
        return false;

    // Same memory, settings and search filter (IsWorkSuppressed in
    // SetBestTarget and refresh) as a failed WORK.
    travel_work_recovery::Settings const settings;
    uint32 const suppressMs = workRecovery.memory.NoteFailure(key, WorldTimer::getMSTime(), settings);
    travel_deadlock_recovery::NoteEvent(travel_deadlock_recovery::RouteSuppressed);

    if (LogQuestTravelRecovery(bot))
        Log::Instance().out(LOG_BOT_DIAG, "[TravelDeadlock] bot=%s guid=%u level=%u event=route_suppress dest=\"%s\" entry=%d reason=%s failures=%u suppressSec=%u map=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), tDestination->GetTitle().c_str(), tDestination->GetEntry(), reason ? reason : "none",
            uint32(workRecovery.memory.Failures(key)), suppressMs / IN_MILLISECONDS, bot->GetMapId());
    return true;
}

void TravelTarget::NoteQuestTravelArrival()
{
    if (!questTravelRecovery.memory.Size())
        return;

    quest_travel_recovery::Key key;
    if (GetQuestTravelKey(tDestination, key))
        questTravelRecovery.memory.Arrived(key);
}

bool TravelTarget::IsTurnInSearchBackingOff() const
{
    return questTravelRecovery.turnIn.IsActive(WorldTimer::getMSTime());
}

void TravelTarget::NoteTurnInSearchFailed()
{
    quest_travel_recovery::Settings const settings;
    uint32 const backoffMs = questTravelRecovery.turnIn.OnFailedSearch(WorldTimer::getMSTime(), settings);

    if (LogQuestTravelRecovery(bot))
        Log::Instance().out(LOG_BOT_DIAG, "[QuestTravelRecovery] bot=%s guid=%u level=%u event=turnin_backoff failures=%u backoffSec=%u map=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), uint32(questTravelRecovery.turnIn.Failures()),
            backoffMs / IN_MILLISECONDS, bot->GetMapId());
}

// ---- TRAVEL_WORK_RECOVERY_20261018 (TravelWorkRecovery.h) ----

uint64 TravelTarget::GetWorkKey(TravelDestination const* destination)
{
    // Only long-lived destinations owned by TravelMgr have a stable address.
    if (!destination || dynamic_cast<NullTravelDestination const*>(destination) || dynamic_cast<TemporaryTravelDestination const*>(destination))
        return 0;

    return uint64(reinterpret_cast<uintptr_t>(destination));
}

travel_work_recovery::Progress TravelTarget::GetWorkProgress() const
{
    travel_work_recovery::Progress progress;
    if (bot)
    {
        progress.level = bot->GetLevel();
        progress.xp = bot->GetUInt32Value(PLAYER_XP);
        progress.money = bot->GetMoney();
        if (tDestination && tDestination->GetEntry() < 0)
            progress.questItems = QuestGatherProgress();
    }
    return progress;
}

uint32 TravelTarget::QuestGatherProgress() const
{
    if (!bot)
        return 0;

    // One pass over the quest log. Counts stay on COMPLETE until turn-in,
    // so the last item of a quest still raises the sum.
    uint32 sum = 0;
    for (auto const& entry : bot->getQuestStatusMap())
    {
        QuestStatusData const& status = entry.second;
        if (status.m_rewarded)
            continue;
        if (status.m_status != QUEST_STATUS_INCOMPLETE && status.m_status != QUEST_STATUS_COMPLETE)
            continue;

        Quest const* quest = sObjectMgr.GetQuestTemplate(entry.first);
        if (!quest)
            continue;

        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
        {
            sum += status.m_itemcount[objective];
            if (quest->ReqCreatureOrGOId[objective] < 0)
                sum += status.m_creatureOrGOcount[objective];
        }
    }
    return sum;
}

uint32 TravelTarget::QuestObjectiveCount() const
{
    auto const* objective = dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination);
    if (!objective || !bot)
        return 0;

    auto it = bot->getQuestStatusMap().find(objective->GetQuestId());
    if (it == bot->getQuestStatusMap().end())
        return 0;

    uint8 const index = objective->GetObjective();
    if (index >= QUEST_OBJECTIVES_COUNT)
        return 0;

    return it->second.m_itemcount[index] + it->second.m_creatureOrGOcount[index];
}

group_objective_progress::Snapshot TravelTarget::QuestObjectiveSnapshot() const
{
    auto const* objective = dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination);
    if (!objective || !bot)
        return {};
    return group_objective_progress::TakeSnapshot(bot, objective->GetQuestId(), objective->GetObjective());
}

// ---- organic TESTBOT quest cycle (OrganicQuestCycle.h) ----

bool TravelTarget::IsOrganicOwnTrip() const
{
    if (!bot || !ai || groupMember || forced)
        return false;

    if (organicAccount < 0)
        organicAccount = (bot->GetSession() && sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId())) ? 1 : 0;

    return organicAccount == 1 && !ai->HasRealPlayerMaster();
}

bool TravelTarget::IsOrganicOwnObjective() const
{
    // GO_WORK_FOCUS_G4_20261024: quest gameobject objectives (entry < 0) count
    // too (was entry > 0 only). Kill-only rules stay behind their own entry > 0
    // checks (R2 respawn grace, R3 free-target rule, F5 exhausted kill spot).
    return tDestination && tDestination->GetEntry() != 0 &&
        dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination) != nullptr && IsOrganicOwnTrip();
}

// CREATURE_WORK_RESPAWN_FIX_20261115. Selection and observation run on the bot's map.
bool TravelTarget::GenericBotCreatureWorkFixApplies(TravelDestination const* destination) const
{
    return destination && destination->GetEntry() > 0 &&
        dynamic_cast<QuestObjectiveTravelDestination const*>(destination) && OwnCreatureWorkContext();
}

bool TravelTarget::OwnCreatureWorkContext() const
{
    if (!bot || !ai || groupMember || forced || !bot->IsInWorld() || !bot->GetSession())
        return false;

    // Reserved continent partitions still use WorldMap and its ordinary spawns.
    Map const* map = bot->FindMap();
    return creature_work::Applies(true,
        !ai->IsRealPlayer() && !ai->HasRealPlayerMaster(),
        map && map->GetMapEntry() && map->GetMapEntry()->mapType == MAP_COMMON &&
            map->GetInstanceId() < RESERVED_INSTANCES_LAST && !bot->InBattleGround(), true);
}

void TravelTarget::SnapshotExhaustedCreaturePoints(PlayerTravelInfo& info) const
{
    uint32 const now = WorldTimer::getMSTime();
    if (exhaustedCreaturePoints.HasRecent(now) && OwnCreatureWorkContext())
        info.SetExhaustedCreaturePoints(exhaustedCreaturePoints, now, bot->GetInstanceId());
}

namespace
{
    creature_work::Point CreatureWorkPoint(TravelDestination const* destination, WorldPosition const* point,
        uint32 worldPartition = 0)
    {
        auto const* guid = dynamic_cast<GuidPosition const*>(point);
        if (!guid || !guid->IsCreature() || guid->GetEntry() != uint32(destination->GetEntry()))
            return {};
        return {point->getMapId(), guid->GetCounter(), worldPartition};
    }

    bool InCreatureWorkPartition(WorldPosition const& point, uint32 worldPartition)
    {
        if (!worldPartition)
            return true;
        auto const* guid = dynamic_cast<GuidPosition const*>(&point);
        CreatureData const* data = guid ? guid->GetCreatureData() : nullptr;
        return data && data->instanciatedContinentInstanceId == worldPartition;
    }
}

uint32 TravelTarget::ExhaustedCreaturePointAge(TravelDestination const* destination, WorldPosition const* point, uint32 now) const
{
    if (!destination || destination->GetEntry() <= 0 || !point || !bot || point->getMapId() != bot->GetMapId())
        return 0;
    uint32 const age = exhaustedCreaturePoints.Age(CreatureWorkPoint(destination, point, bot->GetInstanceId()), now);
    return age && GenericBotCreatureWorkFixApplies(destination) ? age : 0;
}

bool TravelTarget::CheckCreatureWork(bool& active, char const*& endReason)
{
    using creature_work::Availability;
    if (GetStatus() != TravelStatus::TRAVEL_STATUS_WORK || !wPosition ||
        !GenericBotCreatureWorkFixApplies(tDestination) || wPosition->getMapId() != bot->GetMapId())
        return false;

    auto const* objective = static_cast<QuestObjectiveTravelDestination const*>(tDestination);
    Availability sample = Availability::Unknown;
    active = objective->EvaluateActivity(bot, PlayerTravelInfo(bot), false, &sample);
    if (!active || sample == Availability::Unknown)
        return true;

    observedCreatureWork = true;
    uint32 const now = WorldTimer::getMSTime();
    uint32 const worldPartition = bot->GetInstanceId();
    auto const point = CreatureWorkPoint(tDestination, wPosition, worldPartition);
    if (sample == Availability::Free)
    {
        if (creatureWork.availability != Availability::Free)
            exhaustedCreaturePoints.Forget(point);
        creatureWork.Observe(sample, now);
        creatureWorkWitness.Clear();
        return true;
    }

    Map* map = bot->FindMap();
    float const radius = std::min(40.0f, sPlayerbotAIConfig.sightDistance);
    auto withinObservation = [this, radius, map, worldPartition](WorldPosition const& pos)
    {
        return pos.getMapId() == bot->GetMapId() &&
            bot->GetDistance3dToCenter(pos.getX(), pos.getY(), pos.getZ()) <= radius &&
            map->IsLoaded(pos.getX(), pos.getY()) && InCreatureWorkPartition(pos, worldPartition);
    };
    if (!withinObservation(*wPosition))
        return true;

    if (creatureWork.NeedsPresenceQuery(false))
    {
        // No eligibility filters. Corpses are evidence that this spawn is down.
        auto relevantLivingCreature = [this, radius](Creature* creature)
        {
            return creature->IsInWorld() && creature->IsAlive() &&
                creature->GetEntry() == uint32(tDestination->GetEntry()) &&
                bot->GetDistance3dToCenter(creature) <= radius;
        };
        Creature* witness = nullptr;
        MaNGOS::CreatureSearcher<decltype(relevantLivingCreature)> search(witness, relevantLivingCreature);
        Cell::VisitAllObjects(bot, search, radius, true);
        if (witness)
        {
            creatureWorkWitness = witness->GetObjectGuid();
            if (sample != Availability::Tapped)
                sample = Availability::Unusable;
        }
        else if (sample != Availability::Tapped)
        {
            // A single empty observation covers other loaded points of the same
            // destination in the observed area. Reserve one slot for this point.
            unsigned nearby = 0;
            tDestination->VisitMapPointsWhile(WorldPosition(bot), radius * radius, [&](WorldPosition const* candidate)
            {
                if (candidate && candidate != wPosition && withinObservation(*candidate))
                {
                    auto const key = CreatureWorkPoint(tDestination, candidate, worldPartition);
                    if (key.spawn && key.spawn != point.spawn)
                    {
                        if (!exhaustedCreaturePoints.Age(key, now))
                            exhaustedCreaturePoints.Remember(key, now);
                        ++nearby;
                    }
                }
                return nearby < 3;
            });
            exhaustedCreaturePoints.Remember(point, now);
        }
    }
    else if (sample == Availability::Empty && creatureWorkWitness)
    {
        // Revalidate only at the decision boundary, using the map's existing
        // GUID lookup rather than scanning the grid again.
        bool const deciding = !creatureWork.Waiting(now) || GetTimeLeft() <= 0;
        Creature const* witness = deciding ? map->GetCreature(creatureWorkWitness) : nullptr;
        if (!deciding || (witness && witness->IsInWorld() && witness->IsAlive() &&
            witness->GetEntry() == uint32(tDestination->GetEntry()) && bot->GetDistance3dToCenter(witness) <= radius))
            sample = Availability::Unusable;
    }

    if (sample == Availability::Empty && creatureWork.availability != Availability::Empty &&
        !exhaustedCreaturePoints.Age(point, now))
        exhaustedCreaturePoints.Remember(point, now);

    creatureWork.Observe(sample, now);
    if (!creatureWork.Waiting(now) || GetTimeLeft() <= 0)
    {
        endReason = sample == Availability::Empty ? "spot_empty" :
            sample == Availability::Tapped ? "spot_tapped" : "target_unusable";
        active = false;
    }
    return true;
}

organic_quest::StepKind TravelTarget::GetStepKind() const
{
    if (dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination))
        return organic_quest::StepKind::Objective;
    if (auto const* relation = dynamic_cast<QuestRelationTravelDestination const*>(tDestination))
        return relation->GetRelation() == 0 ? organic_quest::StepKind::Giver : organic_quest::StepKind::Taker;
    return organic_quest::StepKind::Other;
}

bool TravelTarget::QuestStepSucceeded() const
{
    auto const* quest = dynamic_cast<QuestTravelDestination const*>(tDestination);
    if (!quest || !bot)
        return false;

    uint32 const questId = quest->GetQuestId();
    bool const inLog = bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE;
    bool const complete = bot->GetQuestStatus(questId) == QUEST_STATUS_COMPLETE;
    bool const objectiveRose = m_status == TravelStatus::TRAVEL_STATUS_WORK &&
        group_objective_progress::AnyMemberProgressed(objectiveAtWork, QuestObjectiveSnapshot());
    return organic_quest::StepSucceeded(GetStepKind(), inLog, bot->GetQuestRewardStatus(questId), complete, objectiveRose);
}

uint32 TravelTarget::WorkExpireDelay() const
{
    uint32 const base = tDestination ? tDestination->GetExpireDelay() : 0;
    return organic_quest::ObjectiveWorkWindowMs(IsOrganicOwnObjective(), base);
}

bool TravelTarget::IsOwnQuestGameObjectWork() const
{
    if (forced || groupMember || !tDestination || tDestination->GetEntry() >= 0)
        return false;

    return dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination) != nullptr;
}

bool TravelTarget::IsWorkSuppressed(TravelDestination const* destination) const
{
    return workRecovery.memory.Size() && workRecovery.memory.IsSuppressed(GetWorkKey(destination), WorldTimer::getMSTime());
}

uint32 TravelTarget::GetWorkSuppressRemainingMs(TravelDestination const* destination) const
{
    return workRecovery.memory.RemainingMs(GetWorkKey(destination), WorldTimer::getMSTime());
}

uint8 TravelTarget::GetWorkFailures(TravelDestination const* destination) const
{
    return workRecovery.memory.Failures(GetWorkKey(destination));
}

void TravelTarget::NoteWorkEnd(travel_work_recovery::WorkEnd end)
{
    if (!bot || !ai || !tDestination)
        return;

    uint64 const key = GetWorkKey(tDestination);
    if (!key)
        return;

    // QUEST_CYCLE_20261022: experience from a different mob does not count as
    // progress on this objective, and does not clear a dry streak. Two visits
    // that leave the counter unchanged suppress the destination. A visit that
    // moves the counter still clears it below.
    // GROUP_OBJECTIVE_PROGRESS_20261121: moved for any near group member
    // holding the quest, per member (GroupObjectiveProgress.h).
    bool const questObjective = dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination) != nullptr;
    bool const objectiveMoved = questObjective &&
        group_objective_progress::AnyMemberProgressed(objectiveAtWork, QuestObjectiveSnapshot());
    if (questObjective && !objectiveMoved &&
        end != travel_work_recovery::WorkEnd::Crowded && end != travel_work_recovery::WorkEnd::Gathered)
    {
        if (groupMember || forced || ai->HasRealPlayerMaster())
            return;

        if (end == travel_work_recovery::WorkEnd::Timeout || end == travel_work_recovery::WorkEnd::Inactive)
        {
            // One empty or busy spawn cools down on its own. The other
            // spawns of that object stay available. A route that never
            // arrives is recorded elsewhere and still keeps its cooldown.
            if (tDestination->GetEntry() < 0 && wPosition)
            {
                // GO_DRY_VISIT_G1_20261024: pass the real spawn state. An organic
                // bot's visit is dry only at a ready spawn with nothing gathered
                // and no use / cast / loot running or just done (see
                // organic_quest::GoVisitCountsAsDry); then it goes on to the
                // dry-visit memory below (2 dry visits before any suppression).
                // Everyone else: spawnUnavailable stays true, old early return.
                // Cost: one spawn readiness lookup and one quest log pass, only
                // when a GO WORK ends without objective progress.
                bool spawnUnavailable = true;
                if (IsOrganicOwnTrip())
                {
                    bool const spawnReady = sTravelMgr.QuestGameObjectPointReady(wPosition, tDestination->GetEntry(),
                        static_cast<uint32>(tDestination->GetPurpose()), bot->FindMap());
                    bool const gathered = travel_work_recovery::QuestGatherIncreased(
                        workRecovery.workStart.questItems, QuestGatherProgress());
                    spawnUnavailable = !organic_quest::GoVisitCountsAsDry(true, spawnReady, gathered, QuestGoInteractionActive());
                }
                sTravelMgr.MarkQuestGameObjectDown(wPosition, 30);
                if (auto* questDest = dynamic_cast<QuestTravelDestination*>(tDestination))
                    quest_probe::Note(bot, questDest->GetQuestId(), quest_probe::GoTimeout,
                        Distance(bot), questDest->GetEntry(), "NoteWorkEnd");
                if (!quest_go_travel::SuppressWholeEntry(true, false, spawnUnavailable))
                    return;
            }

            // QUEST_DRY_VISIT_20261024 (R3): for an organic bot a kill objective
            // visit is only dry when a free creature of the entry was there to
            // kill. A respawn wait or a spot cleared by other bots is no failure.
            // The suppression that does follow is shorter (3 min, max 20 min).
            bool const generic = observedCreatureWork && GenericBotCreatureWorkFixApplies(tDestination);
            bool const organic = IsOrganicOwnTrip();
            if (generic)
            {
                auto const progress = GetWorkProgress();
                auto const& start = workRecovery.workStart;
                auto* loot = ai->GetAiObjectContext()->GetValue<LootObjectStack*>("available loot")->Get();
                if (!creatureWork.Failed(WorldTimer::getMSTime()) || progress.level > start.level ||
                    progress.xp > start.xp || progress.money > start.money || (loot && loot->IsPendingActive()))
                    return;
            }
            else if (tDestination->GetEntry() > 0 && !organic_quest::CountsAsDryVisit(organic, workSawFreeTarget))
                return;

            travel_work_recovery::Settings settings;
            if (organic || generic)
            {
                settings.baseSuppressMs = organic_quest::ORGANIC_DRY_BASE_MS;
                settings.maxSuppressMs = organic_quest::ORGANIC_DRY_MAX_MS;
            }
            uint32 const suppressMs = workRecovery.memory.NoteDryObjectiveVisit(key, WorldTimer::getMSTime(), settings);
            if (suppressMs && LogQuestTravelRecovery(bot))
                Log::Instance().out(LOG_BOT_DIAG, "[TravelWorkRecovery] bot=%s guid=%u level=%u event=dry_objective dest=\"%s\" entry=%d suppressSec=%u map=%u",
                    bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), tDestination->GetTitle().c_str(), tDestination->GetEntry(),
                    suppressMs / IN_MILLISECONDS, bot->GetMapId());
        }
        return;
    }

    if (objectiveMoved && end != travel_work_recovery::WorkEnd::Crowded)
    {
        workRecovery.memory.NoteSuccess(key);
        extendRetryCount = 0;
        return;
    }

    bool const progress = travel_work_recovery::MadeProgress(workRecovery.workStart, GetWorkProgress());

    if (progress && end != travel_work_recovery::WorkEnd::Crowded)
    {
        // A spot that pays off stays a normal choice, refreshes included.
        workRecovery.memory.NoteSuccess(key);
        extendRetryCount = 0;
        return;
    }

    bool const killDestination = dynamic_cast<GrindTravelDestination const*>(tDestination) || dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination);

    if (!travel_work_recovery::IsFailedWork(end, progress, killDestination))
        return;

    // Same rule as the quest travel memory: a group copy, a forced trip or one
    // set for a real player is not this bot's own choice.
    if (groupMember || forced || ai->HasRealPlayerMaster())
        return;

    travel_work_recovery::Settings const settings;
    uint32 const suppressMs = workRecovery.memory.NoteFailure(key, WorldTimer::getMSTime(), settings);

    if (LogQuestTravelRecovery(bot))
    {
        char const* reason = end == travel_work_recovery::WorkEnd::Timeout ? "timeout" :
            end == travel_work_recovery::WorkEnd::Crowded ? "crowded" :
            end == travel_work_recovery::WorkEnd::Gathered ? "gathered" : "inactive";
        Log::Instance().out(LOG_BOT_DIAG, "[TravelWorkRecovery] bot=%s guid=%u level=%u event=suppress dest=\"%s\" entry=%d reason=%s failures=%u suppressSec=%u map=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), tDestination->GetTitle().c_str(), tDestination->GetEntry(), reason,
            uint32(workRecovery.memory.Failures(key)), suppressMs / IN_MILLISECONDS, bot->GetMapId());
    }
}

// GO_SAME_OBJECTIVE_G3_20261024: the objective counter (items + credits of that
// objective index) is below what the quest asks, read from the quest log now
// (the "need quest objective" value may be cached from before this gather).
bool TravelTarget::QuestObjectiveStillShort() const
{
    auto const* objective = dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination);
    if (!objective || !bot)
        return false;

    Quest const* quest = sObjectMgr.GetQuestTemplate(objective->GetQuestId());
    uint8 const index = objective->GetObjective();
    if (!quest || index >= QUEST_OBJECTIVES_COUNT)
        return false;

    // EXPLORATION_AT_GENERIC_20261106: an areatrigger objective is short until
    // m_explored, whatever the kill/item counts on its index say.
    bool const isAreaTrigger = exploration_quest_travel::IsAreaTriggerQuestEntry(objective->GetEntry());
    bool needExplore = false;
    if (isAreaTrigger)
    {
        auto const it = bot->getQuestStatusMap().find(objective->GetQuestId());
        needExplore = it != bot->getQuestStatusMap().end() && exploration_quest_travel::NeedsExploreObjective(
            quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
            it->second.m_status == QUEST_STATUS_INCOMPLETE, it->second.m_explored);
    }

    uint32 const required = quest->ReqItemCount[index] + quest->ReqCreatureOrGOCount[index];
    return exploration_at::ObjectiveStillShort(isAreaTrigger, needExplore, required,
        isAreaTrigger ? 0 : QuestObjectiveCount());
}

// GO_SAME_OBJECTIVE_G3_20261024: same rules as the R2 refresh (level, quest
// gameobject readiness, start area), nearest first, at most 5 checks.
WorldPosition* TravelTarget::FindNearestReadyGatherPoint() const
{
    if (!bot || !tDestination)
        return nullptr;

    Map* map = bot->FindMap();
    PlayerTravelInfo info(bot);
    uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot);
    WorldPosition const botPos(bot);
    float const maxSq = organic_quest::GATHER_NEXT_SPAWN_RANGE * organic_quest::GATHER_NEXT_SPAWN_RANGE;
    uint32 const purpose = static_cast<uint32>(tDestination->GetPurpose());

    std::vector<WorldPosition*> const points = tDestination->GetPoints();
    std::vector<organic_quest::PointCandidate> candidates(points.size());
    for (size_t i = 0; i < points.size(); ++i)
    {
        WorldPosition* point = points[i];
        if (!point || point->getMapId() != bot->GetMapId())
            continue;
        candidates[i].sqDistance = point->sqDistance(botPos);
        candidates[i].usable = candidates[i].sqDistance <= maxSq;
    }

    for (uint8 tries = 0; tries < 5; ++tries)
    {
        int32 const best = organic_quest::NearestOtherPoint(candidates.data(), candidates.size());
        if (best < 0)
            break;

        WorldPosition* candidate = points[best];
        // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: search's escape decision.
        bool ok = TravelMgr::IsLocationLevelValid(*candidate, info, purpose, !TravelMgr::IsEscapeSearch(info, botPos)) &&
            sTravelMgr.QuestGameObjectPointReady(candidate, tDestination->GetEntry(), purpose, map);
        if (ok && startZoneRace)
            ok = TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), *candidate, nullptr);
        if (ok)
            return candidate;
        candidates[best].usable = false;
    }
    return nullptr;
}

// GO_DRY_VISIT_G1_20261024: a cast, a pending loot window, a released gather
// or a GO use / quest item use within organic_quest::GO_INTERACTION_GRACE_MS.
bool TravelTarget::QuestGoInteractionActive() const
{
    if (questGathered || organic_quest::RecentGoInteraction(WorldTimer::getMSTime(), lastQuestGoInteractionMs))
        return true;
    if (bot && bot->IsNonMeleeSpellCasted(false))
        return true;
    LootObjectStack* loot = ai ? ai->GetAiObjectContext()->GetValue<LootObjectStack*>("available loot")->Get() : nullptr;
    return loot && loot->IsPendingActive();
}

// GO_DRY_VISIT_G1_20261024: organic own quest gameobject work only.
void TravelTarget::NoteQuestGoInteraction()
{
    if (!IsOwnQuestGameObjectWork() || !IsOrganicOwnTrip())
        return;
    lastQuestGoInteractionMs = WorldTimer::getMSTime();
    if (!lastQuestGoInteractionMs)
        lastQuestGoInteractionMs = 1;
}

// GO_DRY_VISIT_G1_20261024: a quest credit (GO use or item) arrived. The
// release in CheckStatus still requires the gather count to have risen, so a
// credit for something else only wakes the check.
void TravelTarget::NoteQuestGoCredit()
{
    if (!IsOwnQuestGameObjectWork() || !IsOrganicOwnTrip())
        return;
    questGathered = true;
    lastQuestGoInteractionMs = WorldTimer::getMSTime();
    if (!lastQuestGoInteractionMs)
        lastQuestGoInteractionMs = 1;
}

void TravelTarget::NoteWorkCrowded()
{
    if (GetStatus() != TravelStatus::TRAVEL_STATUS_WORK)
        return;

    NoteWorkEnd(travel_work_recovery::WorkEnd::Crowded);

    bool const diag = bot && QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow());
    QuestLevelingDiag::TravelStatusReason why(diag, "choose_rpg_target", "travel_target_crowded");
    SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
}

bool TravelTarget::IsDestinationActive(bool ownStatusCheck)
{
    Player* player = bot;
    if (groupMember)
    {
        Player* member = groupMember.GetPlayer();
        if (!ai->IsSafe(member)) //unknown
            return true;
        else
            player = member;
    }

    if (!GetBotAI(player)) //No ai so clear target.
        return false;

    // A selected kill point can be within the destination's outer radius
    // before the bot reaches WORK. Let the owning trip get close enough to
    // observe it, including on its first visit to a unique spawn.
    if ((m_status == TravelStatus::TRAVEL_STATUS_READY || m_status == TravelStatus::TRAVEL_STATUS_TRAVEL) &&
        wPosition && wPosition->getMapId() == bot->GetMapId() &&
        GenericBotCreatureWorkFixApplies(tDestination) && CreatureWorkPoint(tDestination, wPosition).spawn)
        return static_cast<QuestObjectiveTravelDestination const*>(tDestination)->EvaluateActivity(
            player, PlayerTravelInfo(player), false, nullptr, true);

    if (ownStatusCheck && !groupMember)
        if (auto const* objective = dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination))
            return objective->EvaluateActivity(player, PlayerTravelInfo(player), true);
    return tDestination->IsActive(player, PlayerTravelInfo(player));
}

bool TravelTarget::IsConditionsActive(bool clear)
{
    Player* player = bot;
    if (groupMember)
    {
        Player* member = groupMember.GetPlayer();
        if (!ai->IsSafe(member)) //unknown
            return true;
        else
            player = member;
    }

    if (!player || !GetBotAI(player)) //No ai so clear target.
        return false;
        
    AiObjectContext* playerContext = GetBotAI(player)->GetAiObjectContext();

    if (!playerContext)
        return false;

    if (clear)
        for (auto& condition : travelConditions)
            playerContext->ClearValues(condition);

    for (auto& condition : travelConditions)
    {
        auto* value = playerContext->GetValue<bool>(condition);
        if (!value || !value->Get())
        {
            // TRAVEL_STEP_DIAG_20261015: remember which condition failed. Since
            // 20261018 for every bot (only on failure), so debug stuck can show it.
            diagFailedCondition = value ? condition : "unknown:" + condition;
            return false;
        }
    }

    return true;
}


// EXPLORATION_QUEST_TRAVEL_FIX_20261106
void TravelTarget::TryFireExplorationQuestAreaTrigger()
{
    if (!bot || !bot->IsInWorld() || !tDestination)
        return;

    int32 const entry = tDestination->GetEntry();
    if (!exploration_quest_travel::IsAreaTriggerQuestEntry(entry))
        return;

    QuestTravelDestination const* questDest = dynamic_cast<QuestTravelDestination const*>(tDestination);
    if (!questDest)
        return;

    uint32 const questId = questDest->GetQuestId();
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    auto const statusIt = bot->getQuestStatusMap().find(questId);
    if (!quest || statusIt == bot->getQuestStatusMap().end())
        return;

    bool const stillNeeds = exploration_quest_travel::NeedsExploreObjective(
        quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT),
        statusIt->second.m_status == QUEST_STATUS_INCOMPLETE,
        statusIt->second.m_explored);
    if (!stillNeeds)
        return;

    uint32 const triggerId = exploration_quest_travel::AreaTriggerIdFromEntry(entry);
    AreaTriggerEntry const* atEntry = sObjectMgr.GetAreaTrigger(triggerId);
    if (!atEntry || bot->GetMapId() != atEntry->mapid)
        return;

    // Same 5.0f delta as WorldSession::HandleAreaTriggerOpcode.
    bool const inside = ::IsPointInAreaTriggerZone(atEntry, bot->GetMapId(),
        bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), 5.0f);
    if (!exploration_quest_travel::ShouldFireAreaTrigger(true, stillNeeds, inside))
        return;

    // EXPLORATION_AT_GENERIC_20261106: one relay path for the travel target
    // and the generic credit check (same core handler, plus: never a teleport
    // or battleground-entrance trigger, quest row re-checked, no double credit).
    if (ai)
        exploration_at::RelayQuestAreaTrigger(ai, bot, triggerId, ai->GetExplorationAtState());
}

// ---- EXPLORATION_AT_GENERIC_20261106 (ExplorationAtGeneric.h) ----
namespace
{
    bool AtVolumeOf(AreaTriggerEntry const* at, exploration_at::Volume& v)
    {
        if (!at)
            return false;
        v.mapId = at->mapid;
        v.x = at->x; v.y = at->y; v.z = at->z;
        v.radius = at->radius;
        v.boxX = at->box_x; v.boxY = at->box_y; v.boxZ = at->box_z;
        v.boxOrientation = at->box_orientation;
        return true;
    }

    exploration_at::QuestRow AtQuestRowFor(Player* bot, uint32 questId)
    {
        exploration_at::QuestRow row;
        if (!bot || !questId)
            return row;
        row.inLog = bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE;
        auto const it = bot->getQuestStatusMap().find(questId);
        if (it != bot->getQuestStatusMap().end())
        {
            row.incomplete = it->second.m_status == QUEST_STATUS_INCOMPLETE;
            row.explored = it->second.m_explored;
        }
        return row;
    }

    // Areatrigger destination of this travel target (0 if none).
    uint32 AtTriggerOf(TravelDestination const* destination)
    {
        if (!destination)
            return 0;
        int32 const entry = destination->GetEntry();
        return exploration_quest_travel::IsAreaTriggerQuestEntry(entry) ?
            exploration_quest_travel::AreaTriggerIdFromEntry(entry) : 0;
    }
}

ai::exploration_at::TriggerIndex const& ai::exploration_at::GetTriggerIndex()
{
    // Built once, after ObjectMgr has loaded (first bot update). Thread-safe
    // static initialisation; read-only afterwards.
    static TriggerIndex const index = []()
    {
        std::vector<TriggerRow> rows;
        for (auto const& atPair : sObjectMgr.GetAreaTriggersMap())
        {
            uint32 const triggerId = atPair.first;
            uint32 const questId = sObjectMgr.GetQuestForAreaTrigger(triggerId);
            if (!questId || !sObjectMgr.GetQuestTemplate(questId))
                continue;
            TriggerRow row;
            row.triggerId = triggerId;
            row.questId = questId;
            row.teleport = sObjectMgr.GetAreaTriggerTeleport(triggerId) != nullptr;
            row.bgEntrance = sObjectMgr.GetBattlegroundEntranceTrigger(triggerId) != nullptr;
            rows.push_back(row);
        }
        uint32 excluded = 0;
        TriggerIndex built = BuildTriggerIndex(rows, &excluded);
        sLog.outString("%s: %u quests with involved areatriggers (%u rows, %u teleport/bg excluded)",
            Marker, uint32(built.size()), uint32(rows.size()), excluded);
        return built;
    }();
    return index;
}

bool ai::exploration_at::RelayQuestAreaTrigger(PlayerbotAI* ai, Player* bot, uint32 triggerId, CreditState& state)
{
    if (!ai || !bot || !bot->IsInWorld() || !bot->GetSession() || ai->IsRealPlayer() || !triggerId)
        return false;

    // Never a teleport or battleground entrance: the handler would move the bot.
    if (sObjectMgr.GetAreaTriggerTeleport(triggerId) || sObjectMgr.GetBattlegroundEntranceTrigger(triggerId))
        return false;

    AreaTriggerEntry const* at = sObjectMgr.GetAreaTrigger(triggerId);
    if (!at || at->mapid != bot->GetMapId())
        return false;

    BotPhysical physical;
    physical.alive = bot->IsAlive();
    physical.taxiFlying = bot->IsTaxiFlying();
    physical.teleporting = bot->IsBeingTeleported();
    physical.inBattleground = bot->InBattleGround();
    if (!CanRelayNow(physical))
        return false;

    uint32 const questId = sObjectMgr.GetQuestForAreaTrigger(triggerId);
    if (!IsCandidate(AtQuestRowFor(bot, questId)))
        return false;

    if (!::IsPointInAreaTriggerZone(at, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(),
            bot->GetPositionZ(), kCoreAcceptDelta))
        return false;

    uint32 const now = WorldTimer::getMSTime();
    if (RefireBlocked(state, triggerId, now))
        return false;
    NoteFired(state, triggerId, now);

    WorldPacket packet(CMSG_AREATRIGGER);
    packet << triggerId;
    packet.rpos(0);
    bot->GetSession()->HandleAreaTriggerOpcode(packet);

    if (PlayerbotAI* botAi = GetBotAI(bot))
    {
        QuestStatusData const* after = nullptr;
        auto const it = bot->getQuestStatusMap().find(questId);
        if (it != bot->getQuestStatusMap().end())
            after = &it->second;
        Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
        sPlayerbotAIConfig.logEvent(botAi, "ExplorationAtCredit", quest ? quest->GetTitle() : std::to_string(questId),
            "trigger=" + std::to_string(triggerId) + ";quest=" + std::to_string(questId) +
            ";explored=" + std::to_string(after && after->m_explored ? 1 : 0) + ";v1");
    }
    return true;
}

void ai::exploration_at::Credit(PlayerbotAI* ai, Player* bot, CreditState& state)
{
    if (!ai || !bot || !bot->IsInWorld())
        return;

    uint32 const now = WorldTimer::getMSTime();
    bool const refresh = RefreshDue(state, now);
    if (!refresh && !CheckDue(state, now, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
        return;

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A2_CORRECTION: recheck ownership
    // before using cached candidates. Avoid the master lookup on idle ticks.
    if (!bot->GetSession() || ai->IsRealPlayer() || ai->HasRealPlayerMaster())
    {
        state.lastRefreshMs = now ? now : 1;
        state.candidates.clear();
        return;
    }

    if (refresh)
    {
        state.lastRefreshMs = now ? now : 1;
        state.candidates.clear();
        state.candidatesDirty = true;
        TriggerIndex const& index = GetTriggerIndex();
        if (!index.empty())
        {
            for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
            {
                uint32 const questId = bot->GetQuestSlotQuestId(slot);
                if (!questId)
                    continue;
                auto const found = index.find(questId);
                if (found == index.end() || !IsCandidate(AtQuestRowFor(bot, questId)))
                    continue;
                state.candidates.insert(state.candidates.end(), found->second.begin(), found->second.end());
            }
        }

        if (!CheckDue(state, now, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
            return;
    }

    NoteCheck(state, now, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());

    for (uint32 const triggerId : state.candidates)
    {
        if (RelayQuestAreaTrigger(ai, bot, triggerId, state))
        {
            state.lastRefreshMs = 0; // the quest row changed: rebuild on the next update
            break;
        }
    }
}

void TravelTarget::ApplyTravelPause()
{
    if (!travelPauseStartMs)
        return;
    uint32 const now = WorldTimer::getMSTime();
    if (m_status != TravelStatus::TRAVEL_STATUS_TRAVEL || forced)
    {
        travelPauseStartMs = 0;
        return;
    }
    uint32 const credit = exploration_at::PauseCredit(exploration_at::Elapsed(now, travelPauseStartMs), travelPausedTotalMs);
    startTime += credit; // the expired time does not grow by the paused slice
    travelPausedTotalMs += credit;
    travelPauseStartMs = now ? now : 1;
}

void TravelTarget::BeginTravelPause()
{
    if (travelPauseStartMs)
        return;
    if (!exploration_at::PauseApplies(m_status == TravelStatus::TRAVEL_STATUS_TRAVEL, IsOrganicOwnTrip()))
        return;
    uint32 const now = WorldTimer::getMSTime();
    travelPauseStartMs = now ? now : 1;
}

void TravelTarget::EndTravelPause()
{
    ApplyTravelPause();
    travelPauseStartMs = 0;
}

bool TravelTarget::InExplorationTriggerVolume() const
{
    uint32 const triggerId = AtTriggerOf(tDestination);
    if (!triggerId || !bot)
        return false;
    exploration_at::Volume volume;
    if (!AtVolumeOf(sObjectMgr.GetAreaTrigger(triggerId), volume))
        return false;
    return exploration_at::ArrivedInVolume(volume, bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
}

WorldPosition TravelTarget::ExplorationApproachPoint()
{
    if (!wPosition)
        return WorldPosition();
    uint32 const triggerId = AtTriggerOf(tDestination);
    exploration_at::Volume volume;
    if (!triggerId || !bot || !AtVolumeOf(sObjectMgr.GetAreaTrigger(triggerId), volume) || volume.mapId != wPosition->getMapId())
        return *wPosition;

    if (atApproachKey == wPosition)
        return atApproachPoint;

    // A failed lookup (tile not loaded yet) is retried, throttled.
    uint32 const now = WorldTimer::getMSTime();
    if (atApproachRetryMs && exploration_at::Elapsed(now, atApproachRetryMs) < exploration_at::kApproachRetryMs)
        return *wPosition;

    float horizontal = 0.f, vertical = 0.f;
    exploration_at::SearchExtents(volume, horizontal, vertical);
    // Nearest walkable (ground, not steep/water/magma) navmesh point to the
    // centre within the volume's extents; accepted only inside the volume.
    WorldPosition candidate(volume.mapId, volume.x, volume.y, volume.z, 0.0f);
    bool const found = candidate.ClosestCorrectPoint(horizontal, vertical, bot->GetInstanceId());
    if (!found)
    {
        atApproachRetryMs = now ? now : 1;
        return *wPosition;
    }

    exploration_at::Point const chosen = exploration_at::ChooseApproachPoint(volume, true,
        exploration_at::Point{ candidate.getX(), candidate.getY(), candidate.getZ() });
    atApproachKey = wPosition;
    atApproachRetryMs = 0;
    atApproachPoint = WorldPosition(volume.mapId, chosen.x, chosen.y, chosen.z, 0.0f);
    return atApproachPoint;
}

// TRAVEL_LIFECYCLE_20261122: completion is a state transition, not evidence
// for another WORK extension or a dry-visit/route-failure cooldown.
bool TravelTarget::ReleaseCompletedObjective(char const* source, uint32 completedQuestId)
{
    if (!bot || !ai || !bot->IsInWorld() || ai->IsRealPlayer() || forced || !IsActive())
        return false;
    auto const* objective = dynamic_cast<QuestObjectiveTravelDestination const*>(tDestination);
    if (!objective || (completedQuestId && completedQuestId != objective->GetQuestId()))
        return false;
    Quest const* quest = sObjectMgr.GetQuestTemplate(objective->GetQuestId());
    uint8 const index = objective->GetObjective();
    if (!quest || index >= QUEST_OBJECTIVES_COUNT)
        return false;

    bool recorded = false;
    bool remaining = false;
    bool const atTrigger = AtTriggerOf(tDestination) != 0;
    bool const concrete = exploration_quest_travel::ObjectiveHasConcreteReq(
        quest->ReqItemCount[index] > 0, quest->ReqCreatureOrGOCount[index] > 0);
    bool const explore = quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT);
    auto inspect = [&](Player* member)
    {
        auto const status = member->getQuestStatusMap().find(quest->GetQuestId());
        if (status == member->getQuestStatusMap().end())
            return;
        auto const& row = status->second;
        if (row.m_status == QUEST_STATUS_COMPLETE || row.m_rewarded)
        {
            recorded = true;
            return;
        }
        if (row.m_status != QUEST_STATUS_INCOMPLETE)
            return;
        recorded = true;
        bool const needsExplore = exploration_quest_travel::NeedsExploreObjective(explore, true, row.m_explored);
        // AT routes own the event even when index 0 also holds concrete counts.
        // Empty/custom objectives without a native counter remain unknown.
        if (atTrigger || !concrete)
            remaining = remaining || !explore || needsExplore;
        else
            remaining = remaining || group_objective_progress::MemberShort(true,
                row.m_itemcount[index], quest->ReqItemCount[index],
                row.m_creatureOrGOcount[index], quest->ReqCreatureOrGOCount[index]);
    };
    if (groupMember)
    {
        // A copied target whose owner is on another map is unknown, as in
        // IsDestinationActive. Never read that player's live log cross-map.
        Player* owner = bot->GetMap()->GetPlayer(groupMember);
        if (!owner)
            return false;
        inspect(owner);
    }
    group_objective_progress::ForEachNearMember(bot, inspect);
    if (!recorded || remaining)
        return false;

    TravelStatus const old = m_status;
    if (uint64 const key = GetWorkKey(tDestination))
        workRecovery.memory.NoteSuccess(key);
    extendRetryCount = 0;
    questGathered = false;
    QuestLevelingDiag::TravelStatusReason why(QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()),
        source, "quest_objective_complete");
    SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
    AiObjectContext* context = ai->GetAiObjectContext();
    context->GetValue<bool>("travel target active")->Reset();
    context->GetValue<bool>("travel target working")->Reset();
    context->GetValue<bool>("travel target traveling")->Reset();
    context->GetValue<bool>("travel target ready")->Reset();
    context->ClearValues("no active travel destinations");
    Log::Instance().out(LOG_BOT_DIAG,
        "[TravelLifecycle] bot=%s guid=%u event=objective_complete source=%s quest=%u objective=%u entry=%d old_status=%u new_status=%u group_copy=%u reward=normal_questtaker",
        bot->GetName(), bot->GetGUIDLow(), source, quest->GetQuestId(), uint32(index), objective->GetEntry(),
        uint32(old), uint32(m_status), groupMember ? 1u : 0u);
    return true;
}

void TravelTarget::CheckStatus(char const* diagSource)
{
    if (!IsActive())
        return;

    // Before availability checks and, critically, the progress-based timer
    // extension. Also repairs a completed objective restored by an old target.
    if (ReleaseCompletedObjective(diagSource ? diagSource : "other"))
        return;

    // EXPLORATION_AT_GENERIC_20261106: a pause still running (CheckStatus in
    // combat) is credited before any budget check below.
    ApplyTravelPause();

    // TRAVEL_PROGRESS_20261122 (TravelProgress.h): one position sample per
    // status check (TRAVEL_LIFECYCLE: every 5 s, per update when hibernated).
    if (m_status == TravelStatus::TRAVEL_STATUS_TRAVEL)
        SampleTravelProgress();

    // TRAVEL_STEP_DIAG_20261015: every status change below is named for
    // [TravelStatus]. The guards only set thread-local text for focus bots;
    // the travel logic itself is unchanged.
    bool const diag = bot && (QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()) ||
        drt_req_diag::Watched(bot)); // DRT_REQ_DIAG_20261127 (TEMP): reason text only
    if (!diagSource)
        diagSource = "other";

    if (groupMember)
    {
        Player* member = groupMember.GetPlayer();
        if (!member || (ai->IsSafe(member) && member->GetGroup() != bot->GetGroup()))
        {
            ai->TellDebug(ai->GetMaster(), "Travel target expired because it was from a player that is no longer in the group.", "debug travel");
            QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "group_member_left");
            SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
            return;
        }
    }

    if (!ai->HasStrategy("travel", BotState::BOT_STATE_NON_COMBAT) && !ai->HasStrategy("travel once", BotState::BOT_STATE_NON_COMBAT))
    {
        ai->TellDebug(ai->GetMaster(), "The target is clearing because it was a travel once destination.", "debug travel");
        QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "no_travel_strategy");
        sTravelMgr.SetNullTravelTarget(this);
        return;
    }

    // EXPLORATION_QUEST_TRAVEL_FIX_20261106: while working an areatrigger
    // objective, relay CMSG_AREATRIGGER so AreaExploredOrEventHappens can run.
    if (GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
        TryFireExplorationQuestAreaTrigger();

    // START_ZONE_LOCK_20261018: a target chosen before the lock applied (or
    // before this build) that lies outside the start area is dropped, once:
    // EXPIRED is not active, so this does not run again for it, and the next
    // search only offers points inside. A point found inside is remembered,
    // so this costs one area lookup per target point. Forced targets (go,
    // guild order, pvp) are left alone.
    if (!IsForced() && wPosition && tDestination && wPosition != startZoneVerifiedPos &&
        !dynamic_cast<NullTravelDestination*>(tDestination) &&
        (m_status == TravelStatus::TRAVEL_STATUS_READY || m_status == TravelStatus::TRAVEL_STATUS_TRAVEL || m_status == TravelStatus::TRAVEL_STATUS_WORK))
    {
        if (uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot))
        {
            uint32 areaId = 0;
            if (TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), *wPosition, &areaId))
                startZoneVerifiedPos = wPosition;
            else
            {
                TravelMgr::LogStartZoneRefusal(bot->GetGUIDLow(), bot->GetName(), bot->GetLevel(), startZoneRace, "active",
                    tDestination, 0, 0, *wPosition, areaId);
                ai->TellDebug(ai->GetMaster(), "Travel target dropped because it is outside my start area.", "debug travel");
                QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "start_zone_lock");
                SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
                ai->GetAiObjectContext()->ClearValues("no active travel destinations");
                return;
            }
        }
    }

    // A gather already landed. Release before the empty-object check, which
    // would otherwise expire the trip without clearing a work suppression.
    // One quest-log pass, and only after a loot or a goober use set the flag.
    if (questGathered && (GetStatus() == TravelStatus::TRAVEL_STATUS_READY
        || GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL
        || GetStatus() == TravelStatus::TRAVEL_STATUS_WORK))
    {
        if (IsOwnQuestGameObjectWork() && travel_work_recovery::ReleaseGatherWork(
                true, workRecovery.workStart.questItems, QuestGatherProgress()))
        {
            // GO_SAME_OBJECTIVE_G3_20261024: an organic bot whose objective still
            // needs more keeps it and goes to the nearest ready spawn. Checked
            // only on a gather; RNDBOT and all others expire as before.
            bool const organicOwn = IsOrganicOwnTrip();
            bool const stillNeeded = organicOwn && QuestObjectiveStillShort() && IsDestinationActive();
            WorldPosition* const nextPoint = stillNeeded ? FindNearestReadyGatherPoint() : nullptr;
            bool const keepObjective = organic_quest::KeepGatherObjective(organicOwn, stillNeeded, nextPoint != nullptr);

            ai->TellDebug(ai->GetMaster(), keepObjective ? "Quest object gathered, going to the nearest ready one." :
                "Quest object gathered, choosing the next one.", "debug travel");
            QuestLevelingDiag::TravelStatusReason why(diag, diagSource, keepObjective ? "quest_gather_next_spawn" : "quest_gather_done");
            NoteWorkEnd(travel_work_recovery::WorkEnd::Gathered);
            NoteQuestTravelArrival();
            questGathered = false;
            if (keepObjective)
            {
                // Same destination: SetTarget keeps the R2 previous point, takes
                // the gather count now as the new baseline and starts TRAVEL.
                SetPreviousObjectivePoint(wPosition);
                SetTarget(tDestination, nextPoint);
                return;
            }
            SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
            ai->GetAiObjectContext()->ClearValues("no active travel destinations");
            return;
        }
        questGathered = false;
    }

    // QUEST_GO_TRAVEL_20261021: stop a walk onto a chest or goober that is
    // already empty or waiting to respawn. Checked on this map thread only.
    // GO_WORK_FOCUS_G4_20261024: also an organic bot's own GO WORK, after the
    // interaction grace and with no use / cast / loot running (the longer
    // window must not idle at an emptied spawn). Ends as Timeout: the spawn is
    // not ready, so G1 records no dry visit.
    bool const goWorkDownCheck = !IsForced() && wPosition && tDestination && bot &&
        m_status == TravelStatus::TRAVEL_STATUS_WORK && IsOwnQuestGameObjectWork() && IsOrganicOwnTrip() &&
        organic_quest::EndGatherWorkOnDownSpawn(true, uint32(std::max(0, GetExpiredTime())), QuestGoInteractionActive());
    if (!IsForced() && wPosition && tDestination && bot &&
        (m_status == TravelStatus::TRAVEL_STATUS_READY || m_status == TravelStatus::TRAVEL_STATUS_TRAVEL || goWorkDownCheck) &&
        !sTravelMgr.QuestGameObjectPointReady(wPosition, tDestination->GetEntry(), static_cast<uint32>(tDestination->GetPurpose()), bot->FindMap()))
    {
        if (goWorkDownCheck)
            NoteWorkEnd(travel_work_recovery::WorkEnd::Timeout);
        ai->TellDebug(ai->GetMaster(), "Quest gameobject is empty or respawning.", "debug travel");
        if (auto* questDest = dynamic_cast<QuestTravelDestination*>(tDestination))
            quest_probe::Note(bot, questDest->GetQuestId(), quest_probe::GoDown,
                Distance(bot), questDest->GetEntry(), "CheckStatus");
        QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "quest_go_down");
        SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
        ai->GetAiObjectContext()->ClearValues("no active travel destinations");
        return;
    }

    bool creatureDestinationActive = true;
    char const* creatureEndReason = nullptr;
    bool const checkedCreatureWork = CheckCreatureWork(creatureDestinationActive, creatureEndReason);
    if (creatureEndReason)
    {
        bool const conditionsActive = IsConditionsActive();
        QuestLevelingDiag::TravelStatusReason why(diag, diagSource, conditionsActive ? creatureEndReason : "condition_false");
        if (conditionsActive)
            NoteWorkEnd(travel_work_recovery::WorkEnd::Inactive);
        SetStatus(conditionsActive && WasCreatureSpotEmpty() ?
            TravelStatus::TRAVEL_STATUS_EXPIRED : TravelStatus::TRAVEL_STATUS_COOLDOWN);
        ai->GetAiObjectContext()->ClearValues("no active travel destinations");
        return;
    }

    // TRAVEL_EXPIRED_ARRIVAL_20261121: shared with the running-timer arrival
    // below. Travel-once still clears instead of starting work.
    auto beginArrivedWork = [&]()
    {
        if (ai->HasStrategy("travel once", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellDebug(ai->GetMaster(), "The target is clearing because it was a travel once destination.", "debug travel");
            QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "arrived_travel_once");
            ai->ChangeStrategy("nc -travel once", BotState::BOT_STATE_NON_COMBAT);
            sTravelMgr.SetNullTravelTarget(this);
            return;
        }

        ai->TellDebug(ai->GetMaster(), "The target is starting to work because the destination has been reached.", "debug travel");
        QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "arrived");
        NoteQuestTravelArrival(); // QUEST_TRAVEL_RECOVERY_20261016
        SetStatus(TravelStatus::TRAVEL_STATUS_WORK);
        TryFireExplorationQuestAreaTrigger(); // EXPLORATION_QUEST_TRAVEL_FIX_20261106
    };

    if (statusTime != 0 && GetTimeLeft() <= 0 && !IsForced())
    {
        // TRAVEL_EXPIRED_ARRIVAL_20261121: already inside WithinUseRange starts
        // work. TRAVEL_CLOSE_EXTEND_20261023 stays for a bot that is inside
        // the travel radius or the spell range but still outside that arrival
        // limit. One extension per expire, capped by the existing retries.
        // WORK, cooldown and a maxed retry fall through to the expiry below.
        if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL && wPosition && tDestination && bot)
        {
            float const dist = Distance(bot);
            float const radius = tDestination->GetRadiusMin();
            float const useRange = QuestUseRange(bot, tDestination->GetEntry());
            bool const moveRetryMaxed = IsMaxRetry(true);
            bool const extendRetryMaxed = IsMaxRetry(false);
            quest_go_travel::ExpiredTravelStep step = quest_go_travel::ExpiredTravelOnTimer(
                dist, useRange, radius, moveRetryMaxed, extendRetryMaxed);

            // The running-timer arrival below uses the same two vetoes. An
            // item spell (useRange > 0) does not require line of sight.
            if (step == quest_go_travel::ExpiredTravelStep::Arrive)
            {
                bool arrived = wPosition->getMapId() == bot->GetMapId();
                if (arrived && AtTriggerOf(tDestination))
                    arrived = InExplorationTriggerVolume();
                if (arrived && useRange <= 0.f && npc_los_fix::IsNpcInteractionDestination(tDestination) &&
                    wPosition->getMapId() == bot->GetMapId() && npc_los_fix::Applies(ai, bot) &&
                    !npc_los_fix::BotSeesPoint(bot, wPosition->getX(), wPosition->getY(), wPosition->getZ()))
                    arrived = false;
                if (!arrived)
                    step = (moveRetryMaxed || extendRetryMaxed) ?
                        quest_go_travel::ExpiredTravelStep::Expire : quest_go_travel::ExpiredTravelStep::Extend;
            }

            if (step == quest_go_travel::ExpiredTravelStep::Arrive)
            {
                beginArrivedWork();
                return;
            }
            if (step == quest_go_travel::ExpiredTravelStep::Extend)
            {
                IncRetry(false);
                uint32 extra = GetMaxTravelTime() * 2 + sPlayerbotAIConfig.maxWaitForMove;
                if (extra == 0)
                    extra = 1000;
                SetExpireIn(extra);
                ai->TellDebug(ai->GetMaster(), "Travel target extended to cover the last yards.", "debug travel");
                return;
            }

            // TRAVEL_PROGRESS_20261122 (TravelProgress.h): still on the way
            // (closer, or moving along the route) keeps the destination for
            // another bounded budget. Not after a failed route (move retry
            // cap); the refresh count (5/5) is not used. A real standstill
            // falls through to the expiry and the stalled-trip check below.
            if (!IsForced() && travel_progress::ExtendOnProgress(travelProgress, sPlayerbotAIConfig.travelProgressMaxExtensions, moveRetryMaxed))
            {
                ++travelProgress.extensions;
                SetExpireIn(travel_progress::ExtensionMs(dist, bot->GetSpeed(MOVE_RUN), sPlayerbotAIConfig.maxWaitForMove));
                travelProgress.NewBudget(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(),
                    wPosition->getMapId() == bot->GetMapId() ? dist : -1.0f);
                QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "progress_extended");
                ai->TellDebug(ai->GetMaster(), "Travel target extended: still making progress.", "debug travel");
                return;
            }
        }

        ai->TellDebug(ai->GetMaster(), "Travel target expired because the status time was exceeded.", "debug travel");
        QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "status_time_exceeded",
            diag ? "limit_ms=" + std::to_string(statusTime) + " elapsed_ms=" + std::to_string(GetExpiredTime()) : std::string());

        // QUEST_TRAVEL_RECOVERY_20261016: an expired travel budget is route
        // evidence only when the bot got barely closer and nothing ordinary
        // explains it (combat, death, taxi/transport, a pending loot attempt).
        if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL && wPosition && bot)
        {
            bool const stalled = quest_travel_recovery::IsStalledTrip(travelStartDistance, Distance(bot));

            // QUEST_TAKER_DEADZONE_20261020: the 7-25 yard band IsStalledTrip
            // leaves out, givers and takers only, and only for a bot that has
            // stopped. The two rules never overlap, so a trip counts once.
            quest_travel_recovery::Key deadzoneKey;
            bool const deadzone = !stalled && !bot->IsMoving() && GetQuestTravelKey(tDestination, deadzoneKey) &&
                quest_travel_recovery::IsDeadzoneTrip(deadzoneKey.kind, travelStartDistance, Distance(bot));

            if (stalled || deadzone)
            {
                LootObjectStack* loot = ai->GetAiObjectContext()->GetValue<LootObjectStack*>("available loot")->Get();
                bool const interrupted = quest_travel_recovery::IsInterruption(bot->IsInCombat(), bot->IsAlive(),
                    bot->IsTaxiFlying() || bot->GetTransport() != nullptr, loot && loot->IsPendingActive());
                // A gather on this trip is not a route failure. The search
                // picks another ready object; the route cooldown stays for a
                // trip that collected nothing.
                bool const gathered = tDestination->GetEntry() < 0 && travel_work_recovery::QuestGatherIncreased(
                    workRecovery.workStart.questItems, QuestGatherProgress());
                if (!interrupted && !gathered)
                {
                    if (stalled)
                        NoteQuestTravelFailure(quest_travel_recovery::Failure::Stalled, "stalled");
                    else
                        NoteQuestTravelFailure(quest_travel_recovery::Failure::Deadzone, "deadzone");
                }
            }
        }

        // TRAVEL_WORK_RECOVERY_20261018 (F4): a WORK phase that ran out without
        // any progress marks this destination as failed for a while.
        // QUEST_CYCLE_20261022: a quest objective whose own counter rose keeps
        // the same target for another expire window, up to the existing retry
        // cap, so a started objective is finished before a new search.
        if (GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
        {
            // GROUP_OBJECTIVE_PROGRESS_20261121: a near group member's counter counts.
            group_objective_progress::Snapshot objectiveNow = QuestObjectiveSnapshot();
            if (group_objective_progress::AnyMemberProgressed(objectiveAtWork, objectiveNow) && !IsMaxRetry(false) &&
                IsDestinationActive(true) && IsConditionsActive())
            {
                IncRetry(false);
                objectiveAtWork = std::move(objectiveNow);
                workRecovery.workStart = GetWorkProgress();
                if (uint64 const key = GetWorkKey(tDestination))
                    workRecovery.memory.NoteSuccess(key);
                SetExpireIn(WorkExpireDelay()); // QUEST_OBJECTIVE_WORK_20261024 (R2)
                ai->TellDebug(ai->GetMaster(), "Quest objective progressed, staying on it.", "debug travel");
                QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "objective_extended");
                return;
            }

            NoteWorkEnd(travel_work_recovery::WorkEnd::Timeout);
        }

        SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
        ai->GetAiObjectContext()->ClearValues("no active travel destinations");
        return;
    }

    if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL)
    {
        // The chosen point, not the nearest other spawn of this entry.
        // A spell range tighter than the travel radius is the arrival limit.
        float const pointDistance = (wPosition && bot) ? Distance(bot) : -1.f;
        float const useRange = (tDestination && bot) ? QuestUseRange(bot, tDestination->GetEntry()) : 0.f;
        bool const onDestinationMap = wPosition && bot && wPosition->getMapId() == bot->GetMapId();
        bool HasArrived = onDestinationMap && tDestination && quest_go_travel::WithinUseRange(
            pointDistance, useRange, tDestination->GetRadiusMin());

        // EXPLORATION_AT_GENERIC_20261106: an areatrigger destination is
        // reached inside the real trigger volume, not at <= 5 yd of the centre
        // (the centre can lie under ground or off the navmesh).
        if (tDestination && AtTriggerOf(tDestination))
            HasArrived = onDestinationMap && InExplorationTriggerVolume();

        // NPC_LOS_FIX_20261101: an NPC interaction destination is only
        // reached with line of sight to the NPC's point (or in contact range);
        // the travel keeps moving (TRAVEL_CLOSE_EXTEND above gives the time).
        if (HasArrived && useRange <= 0.f && npc_los_fix::IsNpcInteractionDestination(tDestination) &&
            wPosition->getMapId() == bot->GetMapId() && npc_los_fix::Applies(ai, bot) &&
            !npc_los_fix::BotSeesPoint(bot, wPosition->getX(), wPosition->getY(), wPosition->getZ()))
            HasArrived = false;

        if (HasArrived)
        {
            beginArrivedWork();
            return;
        }
        else if(IsForced()) return; //While traveling do not go into cooldown
    }

    if (GetStatus() != TravelStatus::TRAVEL_STATUS_COOLDOWN)
    {
        bool destinationInactive = !(checkedCreatureWork ? creatureDestinationActive : IsDestinationActive(true)) && !IsForced();
        bool conditionsInactive = !destinationInactive && !IsConditionsActive(); // Only check conditions if destination is still active

        if (destinationInactive || conditionsInactive)
        {
            forced = false;

            // Last item of a gather quest makes the objective inactive in the
            // same moment. That is a finished gather, so the quest search runs
            // now. A real miss still cools down below.
            bool const workEnding = GetStatus() == TravelStatus::TRAVEL_STATUS_WORK;
            if (workEnding && IsOwnQuestGameObjectWork() && travel_work_recovery::ReleaseGatherWork(
                    true, workRecovery.workStart.questItems, QuestGatherProgress()))
            {
                ai->TellDebug(ai->GetMaster(), "Quest object gathered, choosing the next one.", "debug travel");
                QuestLevelingDiag::TravelStatusReason why(diag, diagSource, "quest_gather_done");
                NoteWorkEnd(travel_work_recovery::WorkEnd::Gathered);
                NoteQuestTravelArrival();
                questGathered = false;
                SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
                ai->GetAiObjectContext()->ClearValues("no active travel destinations");
                return;
            }

            // QUEST_STEP_NO_COOLDOWN_20261024 (R1): an organic bot whose quest
            // step just succeeded (quest accepted, objective done, quest handed
            // in) goes on to the next step now. The old 60 s cooldown kept every
            // quest request blocked after each step. Also while still TRAVEL or
            // READY (the step was done on the way, e.g. a hand-in by rpg).
            // QUEST_OBJECTIVE_WORK_20261024 (R2): a WORK at the bot's own
            // objective that ends without success (no creature left after the
            // grace) also skips the cooldown, so the refresh moves on to the
            // next spawn instead of standing idle for a minute.
            if (destinationInactive && IsOrganicOwnTrip())
            {
                organic_quest::StepKind const kind = GetStepKind();
                bool const succeeded = QuestStepSucceeded();
                bool const skipCooldown = organic_quest::SkipStepCooldown(true, kind, succeeded) ||
                    (workEnding && organic_quest::ExpireInsteadOfCooldown(true, kind == organic_quest::StepKind::Objective));
                if (skipCooldown)
                {
                    if (workEnding)
                        NoteWorkEnd(travel_work_recovery::WorkEnd::Inactive);
                    ai->TellDebug(ai->GetMaster(), succeeded ? "Quest step done, choosing the next one." : "Objective spot empty, moving on.", "debug travel");
                    QuestLevelingDiag::TravelStatusReason why(diag, diagSource, succeeded ? "quest_step_done" : "objective_spot_empty");
                    SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
                    ai->GetAiObjectContext()->ClearValues("no active travel destinations");
                    return;
                }
            }

            ai->TellDebug(ai->GetMaster(), "The target is cooling down because the destination was no longer active or the conditions are no longer true.", "debug travel");

            // TRAVEL_WORK_RECOVERY_20261018 (F4/F5): WORK that ends because the
            // destination turned inactive. Only a kill destination without any
            // progress (no free creature left) counts as failed.
            if (destinationInactive && workEnding)
                NoteWorkEnd(travel_work_recovery::WorkEnd::Inactive);

            // QUEST_TAKER_CONDITION_20261122 (F5b): a selected quest taker whose
            // real turn-in condition failed is a failed selection, remembered
            // with the normal hysteresis and a time-bounded suppression
            // (group copies, forced and real-master trips are not noted).
            QuestRelationTravelDestination const* const takerRelation = dynamic_cast<QuestRelationTravelDestination const*>(tDestination);
            if (quest_taker_condition::IsTakerConditionFailure(
                    takerRelation && takerRelation->GetPurpose() == TravelDestinationPurpose::QuestTaker,
                    destinationInactive, conditionsInactive))
                NoteQuestTravelFailure(quest_travel_recovery::Failure::ConditionFalse, "condition_false");

            QuestLevelingDiag::TravelStatusReason why(diag, diagSource,
                destinationInactive ? "destination_inactive" : "condition_false",
                diag && conditionsInactive ? diagFailedCondition : std::string());
            SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
            return;
        }
    }

    // QUESTTAKER_WORK_FOCUS_20261122 (B, QuestTakerWorkFocus.h): a quest taker
    // WORK on the bot's own trip that the bot has left (arrival limit + margin)
    // goes back to READY, so the existing "move to travel target" approaches
    // again. Only on this clock (TRAVEL_LIFECYCLE: every 5 s), cheap checks
    // first, no path search here. Bounded by the refresh retry cap
    // (IsMaxRetry(false)); the grace and the margin keep it from flapping with
    // the 5 yd arrival.
    if (IsOwnQuestTakerWork() && wPosition)
    {
        questtaker_work::WorkRangeInput in;
        in.ownTakerWork = true;
        in.retryMaxed = IsMaxRetry(false);
        in.alive = bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST);
        in.inCombat = bot->IsInCombat();
        in.onTransportOrTaxi = bot->IsTaxiFlying() || bot->GetTransport() != nullptr;
        in.moving = bot->IsMoving();
        in.sameMap = wPosition->getMapId() == bot->GetMapId();
        in.workElapsedMs = GetExpiredTime();
        in.limit = questtaker_work::WorkRangeLimit(tDestination->GetRadiusMin(), INTERACTION_DISTANCE);
        in.distance = in.sameMap ? Distance(bot) : 0.0f;

        // Looked up only when everything else already says "out of range": a
        // taker npc that walked away from its point with the bot next to it
        // is not out of range; minimal tick keeps the old expiry.
        if (questtaker_work::WorkOutOfRange(in))
        {
            int32 const entry = tDestination->GetEntry();
            float const nearRange = INTERACTION_DISTANCE * 1.5f;
            in.withTakerNpc = entry > 0 ? bot->FindNearestCreature(uint32(entry), nearRange, true) != nullptr :
                (entry < 0 && bot->FindNearestGameObject(uint32(-entry), nearRange) != nullptr);
            in.travelAllowed = ai->AllowActivity(TRAVEL_ACTIVITY);
        }

        if (questtaker_work::WorkOutOfRange(in))
        {
            IncRetry(false);
            SetStatus(TravelStatus::TRAVEL_STATUS_READY);
            return;
        }
    }
}

// TRAVEL_PROGRESS_20261122 (TravelProgress.h): field reads and one distance,
// no path search. No credit while fighting, dead, on a taxi or transport.
void TravelTarget::SampleTravelProgress()
{
    if (!bot || !wPosition)
        return;
    bool const credit = bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) && !bot->IsInCombat() &&
        !bot->IsTaxiFlying() && bot->GetTransport() == nullptr;
    float const distance = wPosition->getMapId() == bot->GetMapId() ? Distance(bot) : -1.0f;
    travelProgress.Sample(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), distance, credit);
}

// QUESTTAKER_WORK_FOCUS_20261122 (QuestTakerWorkFocus.h)
bool TravelTarget::IsOwnQuestTakerWork() const
{
    if (m_status != TravelStatus::TRAVEL_STATUS_WORK || !bot || !ai || !tDestination || forced || groupMember)
        return false;

    QuestRelationTravelDestination const* const relation = dynamic_cast<QuestRelationTravelDestination const*>(tDestination);
    return relation && relation->GetPurpose() == TravelDestinationPurpose::QuestTaker &&
        relation->GetEntry() != 0 && !ai->HasRealPlayerMaster();
}

WorldObject* TravelTarget::OwnTakerTurnInObject()
{
    if (!IsOwnQuestTakerWork()) // the cheap gate every other bot stops at
        return nullptr;

    questtaker_work::TurnInInput in;
    in.ownTakerWork = true;
    in.failuresSpent = takerTurnInFailures >= questtaker_work::MAX_TURNIN_FAILURES;
    in.alive = bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST);
    in.inCombat = bot->IsInCombat();
    in.onTransportOrTaxi = bot->IsTaxiFlying() || bot->GetTransport() != nullptr;
    {
        // Status, life and combat first; the value and the lookup come after.
        questtaker_work::TurnInInput pre = in;
        pre.canTurnIn = pre.npcFound = pre.inRange = true;
        if (!questtaker_work::TurnInDue(pre))
            return nullptr;
    }

    int32 const entry = tDestination->GetEntry();
    in.canTurnIn = ai->GetAiObjectContext()->GetValue<bool>("can turn in quest npc", entry)->Get();
    if (!in.canTurnIn)
        return nullptr;

    // The single destination npc by entry, next to the bot (a walking npc too).
    float const lookupRange = INTERACTION_DISTANCE * 1.5f;
    WorldObject* questGiver = nullptr;
    if (entry > 0)
        questGiver = bot->FindNearestCreature(uint32(entry), lookupRange, true);
    else if (GameObject* go = bot->FindNearestGameObject(uint32(-entry), lookupRange))
        questGiver = go->GetGoType() == GAMEOBJECT_TYPE_QUESTGIVER ? go : nullptr;

    in.npcFound = questGiver != nullptr;
    if (questGiver)
    {
        // The same range and sight QuestAction::ProcessQuests requires.
        in.inRange = sServerFacade.GetDistance2d(bot, questGiver) <= INTERACTION_DISTANCE;
        in.lineOfSight = !npc_los_fix::Applies(ai, bot) || npc_los_fix::BotSeesNpc(bot, questGiver);
    }

    return questtaker_work::TurnInDue(in) ? questGiver : nullptr;
}

void TravelTarget::NoteTakerTurnInAttempt(bool handedIn)
{
    if (handedIn)
    {
        takerTurnInFailures = 0;
        // The quest status changed: let the normal status check end the step
        // now (QUEST_STEP_NO_COOLDOWN_20261024) instead of at the next tick.
        CheckStatus(nullptr);
        return;
    }

    if (takerTurnInFailures < 255)
        ++takerTurnInFailures;

    if (questtaker_work::AfterTurnInAttempt(false, takerTurnInFailures) != questtaker_work::TurnInStep::Recover)
        return;

    // The core refused the hand-in repeatedly: the normal quest travel
    // recovery (time-bounded suppression of this taker) and COOLDOWN instead
    // of holding WORK until it expires.
    NoteQuestTravelFailure(quest_travel_recovery::Failure::ConditionFalse, "condition_false");
    SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
}

// QUESTITEM_TAKER_20261122 (QuestTakerWorkFocus.h part A)
questtaker_work::ActivationStep TravelTarget::OwnTakerActivation(Creature** taker, uint32* itemId)
{
    using questtaker_work::ActivationStep;
    if (taker)
        *taker = nullptr;
    if (itemId)
        *itemId = 0;
    if (!IsOwnQuestTakerWork()) // the cheap gate every other bot stops at
        return ActivationStep::None;

    int32 const entry = tDestination->GetEntry();
    std::vector<TakerActivationLink> const* links = entry > 0 ? QuestTakerActivationLinks(uint32(entry)) : nullptr;
    if (!links) // one hash lookup for every taker without an item link
        return ActivationStep::None;

    questtaker_work::ActivationInput in;
    in.ownTakerWork = true;
    in.linked = true;
    in.alive = bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST);
    in.inCombat = bot->IsInCombat();
    in.onTransportOrTaxi = bot->IsTaxiFlying() || bot->GetTransport() != nullptr;
    if (!in.alive || in.inCombat || in.onTransportOrTaxi)
        return ActivationStep::None;

    in.canTurnIn = ai->GetAiObjectContext()->GetValue<bool>("can turn in quest npc", entry)->Get();
    if (!in.canTurnIn)
        return ActivationStep::None;

    float lookupRange = INTERACTION_DISTANCE * 1.5f;
    for (TakerActivationLink const& link : *links)
        lookupRange = std::max(lookupRange, link.range);

    // A living taker is the normal turn-in (OwnTakerTurnInObject); only a
    // corpse of the entry next to the bot is blocked (the core never talks
    // to a dead npc: Player::CanInteractWithNPC).
    if (bot->FindNearestCreature(uint32(entry), lookupRange, true))
        return ActivationStep::None;
    Creature* corpse = bot->FindNearestCreature(uint32(entry), lookupRange, false);
    if (!corpse)
        return ActivationStep::None;
    in.takerBlocked = true;

    TakerActivationLink const* chosen = nullptr;
    for (TakerActivationLink const& link : *links)
    {
        if (!quest_item_use::TargetStateOk(link.type, false, corpse->IsCorpse()))
            continue;
        in.stateMatches = true;
        if (bot->HasItemCount(link.itemId, 1))
        {
            chosen = &link;
            break;
        }
    }
    in.haveItem = chosen != nullptr;
    in.casting = bot->IsNonMeleeSpellCasted(false);
    in.attemptsSpent = takerActivationAttempts >= questtaker_work::MAX_ACTIVATION_ATTEMPTS;
    if (chosen)
    {
        in.inRange = bot->GetDistance(corpse) <= chosen->range;
        in.lineOfSight = !npc_los_fix::Applies(ai, bot) || npc_los_fix::BotSeesNpc(bot, corpse);
    }

    ActivationStep const step = questtaker_work::NextActivation(in);
    if (step == ActivationStep::Activate)
    {
        if (taker)
            *taker = corpse;
        if (itemId)
            *itemId = chosen->itemId;
    }
    return step;
}

void TravelTarget::NoteTakerActivationAttempt()
{
    // Counted per use; a use that worked shows as a living taker on the next
    // check (turn-in). Uses that never wake it end at MAX_ACTIVATION_ATTEMPTS.
    if (takerActivationAttempts < 255)
        ++takerActivationAttempts;
}

void TravelTarget::RecoverTakerActivation()
{
    NoteQuestTravelFailure(quest_travel_recovery::Failure::ConditionFalse, "taker_needs_item");
    SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
}

bool TravelTarget::NeedsReadyRelease()
{
    if (m_status != TravelStatus::TRAVEL_STATUS_READY || forced || !tDestination)
        return false;

    // Same order as CheckStatus: conditions are only read when the destination
    // itself is still active, and a group member that cannot be resolved counts
    // as active inside IsDestinationActive / IsConditionsActive.
    bool const destinationActive = IsDestinationActive();
    bool const conditionsActive = destinationActive && IsConditionsActive();
    return travel_work_recovery::ReadyTargetNeedsRelease(true, false, true, destinationActive, conditionsActive);
}

bool TravelTarget::NeedsLeashedRelease()
{
    bool const isReady = m_status == TravelStatus::TRAVEL_STATUS_READY;
    bool const isTravel = m_status == TravelStatus::TRAVEL_STATUS_TRAVEL;
    if (!isReady && !isTravel)
        return false;

    // Same exemption as MoveTo: a free bot walking to its own class trainer
    // is not stopped by the follower leash or by CanFreeMoveTo.
    bool const classTrainer = IsClassTrainerTravel() && bot && ai &&
        !ai->HasRealPlayerMaster() && sRandomPlayerbotMgr.IsFreeBot(bot);

    bool followerLeash = false;
    bool freeMoveAllowed = true;
    // TRAVEL must read the same live block once its move retries are spent.
    // Otherwise the defaults below make its recovery branch unreachable.
    if ((isReady || IsMaxRetry(true)) && bot && ai)
    {
        if (Group* group = bot->GetGroup())
            if (!group->IsLeader(bot->GetObjectGuid()))
                followerLeash = ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
                    ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT) ||
                    ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) ||
                    ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT);

        if (wPosition)
            freeMoveAllowed = CanFreeMoveValue::CanFreeMoveTo(ai, *wPosition);
    }

    return travel_work_recovery::LeashedOwnTargetNeedsRelease(
        isReady, isTravel, forced, IsGroupCopy(), classTrainer,
        IsMaxRetry(true), freeMoveAllowed, followerLeash);
}

bool TravelTarget::ReleaseLeashedOwnTarget()
{
    if (!NeedsLeashedRelease())
        return false;

    // TRAVEL_DEADLOCK_RECOVERY_20261024: name the block. Same follower test
    // as NeedsLeashedRelease (which only applies it to READY); this runs once
    // per release, not per tick.
    bool followerLeash = false;
    if (bot && ai && m_status == TravelStatus::TRAVEL_STATUS_READY)
        if (Group* group = bot->GetGroup())
            followerLeash = travel_deadlock_recovery::IsLeashedFollower(true, group->IsLeader(bot->GetObjectGuid()),
                ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT),
                ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT),
                ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT),
                ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT));
    travel_deadlock_recovery::NoteEvent(followerLeash ? travel_deadlock_recovery::FollowerLeash : travel_deadlock_recovery::FreeMoveBlocked);
    if (bot && tDestination && LogQuestTravelRecovery(bot))
        Log::Instance().out(LOG_BOT_DIAG, "[TravelDeadlock] bot=%s guid=%u level=%u event=release reason=%s status=%s dest=\"%s\" entry=%d dist=%.1f retry=%u map=%u",
            bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), travel_deadlock_recovery::LeashReason(followerLeash),
            m_status == TravelStatus::TRAVEL_STATUS_READY ? "READY" : "TRAVEL", tDestination->GetTitle().c_str(), tDestination->GetEntry(),
            wPosition ? Distance(bot) : -1.f, GetRetryCount(true), bot->GetMapId());

    // Before COOLDOWN, while the destination is still this target. A group
    // copy, a forced trip and a real player's bot are not recorded.
    NoteQuestTravelFailure(quest_travel_recovery::Failure::Unreachable, "free_move");
    QuestLevelingDiag::TravelStatusReason drtWhy(drt_req_diag::Watched(bot), "release_leashed",
        travel_deadlock_recovery::LeashReason(followerLeash)); // DRT_REQ_DIAG_20261127 (TEMP): reason text only
    SetStatus(TravelStatus::TRAVEL_STATUS_COOLDOWN);
    return true;
}

bool TravelTarget::IsActive() {
    if (m_status == TravelStatus::TRAVEL_STATUS_NONE || m_status == TravelStatus::TRAVEL_STATUS_EXPIRED || m_status == TravelStatus::TRAVEL_STATUS_PREPARE)
        return false;

    return true;
};

TravelState TravelTarget::GetTravelState() {
    if (!tDestination || typeid(*tDestination) == typeid(NullTravelDestination))
        return TravelState::TRAVEL_STATE_IDLE;

    if (typeid(*tDestination) == typeid(QuestRelationTravelDestination))
    {
        if (((QuestRelationTravelDestination*)tDestination)->GetRelation() == 0)
        {
            if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL || GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
                return TravelState::TRAVEL_STATE_TRAVEL_PICK_UP_QUEST;
            if (GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
                return TravelState::TRAVEL_STATE_WORK_PICK_UP_QUEST;
        }
        else
        {
            if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL || GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
                return TravelState::TRAVEL_STATE_TRAVEL_HAND_IN_QUEST;
            if (GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
                return TravelState::TRAVEL_STATE_WORK_HAND_IN_QUEST;
        }
    }
    else if (typeid(*tDestination) == typeid(QuestObjectiveTravelDestination))
    {
        if (GetStatus() == TravelStatus::TRAVEL_STATUS_TRAVEL || GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
            return TravelState::TRAVEL_STATE_TRAVEL_DO_QUEST;
        if (GetStatus() == TravelStatus::TRAVEL_STATUS_WORK)
            return TravelState::TRAVEL_STATE_WORK_DO_QUEST;
    }
    else if (typeid(*tDestination) == typeid(RpgTravelDestination))
    {
        return TravelState::TRAVEL_STATE_TRAVEL_RPG;
    }
    else if (typeid(*tDestination) == typeid(ExploreTravelDestination))
    {
        return TravelState::TRAVEL_STATE_TRAVEL_EXPLORE;
    }

    return TravelState::TRAVEL_STATE_IDLE;
}

void TravelMgr::Clear()
{
#ifndef MANGOSBOT_ZERO
    sObjectAccessor.ExecuteOnAllPlayers([this](Player* plr) { TravelMgr::SetNullTravelTarget(plr); });
#else
    HashMapHolder<Player>::ReadGuard g(HashMapHolder<Player>::GetLock());
    HashMapHolder<Player>::MapType& m = sObjectAccessor.GetPlayers();
    for (HashMapHolder<Player>::MapType::iterator itr = m.begin(); itr != m.end(); ++itr)
        TravelMgr::SetNullTravelTarget(itr->second);
#endif
    // GROUP_TRAVEL_SHARE_TS_20261127: the share holds destination and point
    // pointers too; drop them (and refuse publishes of older reads) before
    // the destinations below are deleted.
    ai::group_travel_share::ClearAll();
    for (auto& [purpose, entries] : destinationMap)
        for (auto& [id, dests] : entries)
            for (auto& dest : dests)
                delete dest;
    destinationMap.clear();
    // TEMPLATE_RANGE_C1_20261025
    for (auto& [purpose, entries] : organicOnlyDestinationMap)
        for (auto& [id, dests] : entries)
            for (auto& dest : dests)
                delete dest;
    organicOnlyDestinationMap.clear();
    pointsMap.clear();
    fishPoints.clear();

    std::lock_guard<std::mutex> guard(m_questGoMutex);
    m_questGoSpawns.clear();
    m_questGoSpawnGuids.clear();
    m_questGoDownUntil.clear();
    m_questGoPublishAt.clear();
}

void TravelMgr::NoteQuestGameObjectSpawn(uint32 mapId, uint32 entry, uint32 dbGuid, float x, float y)
{
    if (!mapId || !entry || !dbGuid)
        return;

    std::lock_guard<std::mutex> guard(m_questGoMutex);
    if (!m_questGoSpawnGuids.insert(dbGuid).second)
        return;

    m_questGoSpawns.push_back(QuestGoSpawn{ mapId, entry, dbGuid, x, y });
}

bool TravelMgr::ObserveQuestGameObject(GuidPosition const& guid, Map* map, time_t now) const
{
    if (!map || !guid.IsGameObject())
        return true;

    time_t respawn = 0;
    if (MapPersistentState* state = map->GetPersistentState())
        respawn = state->GetGORespawnTime(guid.GetCounter());

    bool const gridLoaded = map->IsLoaded(guid.getX(), guid.getY());
    GameObject* go = gridLoaded ? map->GetGameObject(guid) : nullptr;
    bool const present = go && go->IsInWorld();
    bool const spawned = present && go->isSpawned();
    bool const lootReady = present && go->GetLootState() == GO_READY && !go->HasFlag(GAMEOBJECT_FLAGS, GO_FLAG_IN_USE);
    bool const pending = quest_go_travel::RespawnPending(uint32(respawn), uint32(now));
    bool const ready = quest_go_travel::QuestGoPointReady(gridLoaded, present, spawned, lootReady, pending);

    time_t until = 0;
    if (!ready)
    {
        until = respawn > now ? respawn : now + 30;
        if (go && go->GetRespawnTime() > until)
            until = go->GetRespawnTime();
    }

    std::lock_guard<std::mutex> guard(m_questGoMutex);
    if (ready)
        m_questGoDownUntil.erase(guid.GetCounter());
    else
        m_questGoDownUntil[guid.GetCounter()] = until;
    return ready;
}

void TravelMgr::PublishQuestGameObjectAvailability(Map* map)
{
    if (!map)
        return;

    time_t const now = time(nullptr);
    std::vector<QuestGoSpawn> local;
    {
        std::lock_guard<std::mutex> guard(m_questGoMutex);
        time_t& last = m_questGoPublishAt[map->GetId()];
        if (last && now < last + 2)
            return;
        last = now;
        for (QuestGoSpawn const& spawn : m_questGoSpawns)
        {
            if (spawn.mapId == map->GetId())
                local.push_back(spawn);
        }
    }

    for (QuestGoSpawn const& spawn : local)
    {
        GuidPosition guid(HIGHGUID_GAMEOBJECT, spawn.entry, spawn.dbGuid,
            WorldPosition(spawn.mapId, spawn.x, spawn.y, 0.0f));
        ObserveQuestGameObject(guid, map, now);
    }
}

void TravelMgr::MarkQuestGameObjectDown(WorldPosition* position, uint32 seconds)
{
    GuidPosition* guid = dynamic_cast<GuidPosition*>(position);
    if (!guid || !guid->IsGameObject() || !seconds)
        return;

    time_t const until = time(nullptr) + seconds;
    std::lock_guard<std::mutex> guard(m_questGoMutex);
    time_t& slot = m_questGoDownUntil[guid->GetCounter()];
    if (slot < until)
        slot = until;
}

bool TravelMgr::QuestGameObjectPointReady(WorldPosition* position, int32 entry, uint32 purpose, Map* map) const
{
    // EXPLORATION_QUEST_TRAVEL_FIX2_20261106: AT-encoded destinations are
    // coordinates, not lootable GOs — same early-out as creature objectives.
    if (!position || entry >= 0 || exploration_quest_travel::IsAreaTriggerQuestEntry(entry)
        || (uint32(purpose) & uint32(TravelDestinationPurpose::QuestAllObjective)) == 0)
        return true;

    GuidPosition* guid = dynamic_cast<GuidPosition*>(position);
    if (!guid || !guid->IsGameObject())
        return true;

    time_t const now = time(nullptr);
    if (map && map->GetId() == position->getMapId())
        return ObserveQuestGameObject(*guid, map, now);

    std::lock_guard<std::mutex> guard(m_questGoMutex);
    auto const down = m_questGoDownUntil.find(guid->GetCounter());
    return down == m_questGoDownUntil.end() || down->second <= now;
}

// AREA_LEVEL_CACHE_FIX_20261030 (AreaLevelCache.h). The table is resolved once
// by LoadAreaLevels and only read afterwards: the destination search threads
// call this, so it never writes. An area that is not in the table (added
// after startup, or asked before LoadAreaLevels ran) gets its own area_level,
// else its parent zone's resolved level, else -1; an unknown id -2.
int32 TravelMgr::GetAreaLevel(uint32 area_id)
{
    auto lev = areaLevels.find(area_id);

    if (lev != areaLevels.end())
        return lev->second;

    AreaTableEntry const* area = GetAreaEntryByAreaID(area_id);
    int32 parentLevel = 0;

    if (area && area->zone && area->zone != area_id)
    {
        auto parent = areaLevels.find(area->zone);
        if (parent != areaLevels.end())
            parentLevel = parent->second;
        else if (AreaTableEntry const* zone = GetAreaEntryByAreaID(area->zone))
            parentLevel = zone->area_level;
    }

    return area_level::FallbackLevel(area != nullptr, area ? area->area_level : 0, parentLevel);
}

// AREA_LEVEL_CACHE_FIX_20261030: average level of the creatures that count for
// an area level (no npc role is not required here, as before: hostile or
// neutral to both factions), for the given areas only, in one pass over the
// spawn data. Before, every area without a level walked all spawns itself.
std::unordered_map<uint32, int32> TravelMgr::ScanAreaCreatureLevels(const std::vector<uint32>& areaIds) const
{
    std::unordered_map<uint32, int32> levels;
    if (areaIds.empty())
        return levels;

    std::unordered_set<uint32> wanted(areaIds.begin(), areaIds.end());
    std::unordered_set<uint32> maps;
    for (uint32 id : areaIds)
        if (AreaTableEntry const* area = GetAreaEntryByAreaID(id))
            maps.insert(area->MapId);

    FactionTemplateEntry const* humanFaction = sFactionTemplateStore.LookupEntry(1);
    FactionTemplateEntry const* orcFaction = sFactionTemplateStore.LookupEntry(2);

    std::unordered_map<uint32, std::pair<int64, int64>> sums;

    for (auto& creaturePair : WorldPosition().getCreaturesNear())
    {
        CreatureData const& cData = creaturePair->second;

        if (maps.find(cData.position.mapid) == maps.end())
            continue;

        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(cData.creature_id[0]);

        if (!cInfo)
            continue;

        FactionTemplateEntry const* factionEntry = sFactionTemplateStore.LookupEntry(cInfo->Faction);

        if (!factionEntry)
            continue;

        ReputationRank reactionHum = PlayerbotAI::GetFactionReaction(humanFaction, factionEntry);
        ReputationRank reactionOrc = PlayerbotAI::GetFactionReaction(orcFaction, factionEntry);

        if (reactionHum > REP_NEUTRAL || reactionOrc > REP_NEUTRAL)
            continue;

        AreaTableEntry const* area = WorldPosition(creaturePair).GetArea();

        if (!area || wanted.find(area->ID) == wanted.end())
            continue;

        sums[area->ID].first += cInfo->MaxLevel;
        sums[area->ID].second++;
    }

    for (auto const& [id, sum] : sums)
        if (sum.second)
            levels[id] = (int32)std::max<int64>(1, sum.first / sum.second);

    return levels;
}

// AREA_LEVEL_CACHE_FIX_20261030 (AreaLevelCache.h): every area record is
// resolved here once, with the stored rows as input instead of as the answer.
// Valid stored levels are kept; -2, 0, other negative and absurd rows are
// recomputed in memory (the table rows themselves are not changed). Areas that
// have no row yet get one, as before.
void TravelMgr::LoadAreaLevels()
{
    if (areaLevelsLoaded.load())
        return;

    WorldDatabase.PExecute("CREATE TABLE IF NOT EXISTS `ai_playerbot_zone_level` (`id` bigint(20) NOT NULL ,`level` bigint(20) NOT NULL,PRIMARY KEY(`id`))");

    std::unordered_map<uint32, int32> stored;

    {
        auto result = WorldDatabase.PQuery("SELECT id, level FROM ai_playerbot_zone_level");

        if (result)
        {
            do
            {
                Field* fields = result->Fetch();
                stored[fields[0].GetUInt32()] = fields[1].GetInt32();
            } while (result->NextRow());
        }
    }

    // The real records, not 0..GetNumRows(): that is the record count, and
    // area ids run far beyond it.
    std::vector<area_level::AreaRecord> records;
    for (auto it = sAreaStore.begin<AreaEntry>(); it != sAreaStore.end<AreaEntry>(); ++it)
    {
        area_level::AreaRecord record;
        record.id = it->ID;
        record.zone = it->zone;
        record.areaLevel = it->area_level;
        records.push_back(record);
    }

    area_level::AreaLevelResolver resolver(records, stored);

    std::vector<uint32> needCreatures = resolver.AreasNeedingCreatureLevel();
    std::unordered_map<uint32, int32> creatureLevels = ScanAreaCreatureLevels(needCreatures);

    area_level::ResolveStats stats;
    std::vector<area_level::StoredChange> changes;
    std::unordered_map<uint32, area_level::Source> sources;
    std::unordered_map<uint32, int32> resolved = resolver.Resolve(creatureLevels, &stats, &changes, &sources);

    uint32 inserted = 0;
    WorldDatabase.BeginTransaction();
    for (area_level::AreaRecord const& record : records)
    {
        if (stored.find(record.id) != stored.end())
            continue;

        WorldDatabase.PExecute("INSERT INTO `ai_playerbot_zone_level` (`id`, `level`) VALUES ('%u', '%d')", record.id,
            area_level::PersistValue(sources[record.id], resolved[record.id]));
        ++inserted;
    }
    WorldDatabase.CommitTransaction();

    areaLevels = std::move(resolved);
    areaLevelsLoaded.store(true);

    sLog.outString(">> AreaLevelCache: %u areas (%u stored rows): explicit %u, kept stored %u, sub-areas %u, creatures %u (%u scanned), parent %u, unknown %u; %u stored rows invalid, %u stored values not used as stored, %u new rows.",
        stats.areas, uint32(stored.size()), stats.explicitLevel, stats.keptStored, stats.subAreas, stats.creatures,
        uint32(needCreatures.size()), stats.parent, stats.unknown, stats.storedInvalid, stats.storedReplaced, inserted);

    uint32 shown = 0;
    for (area_level::StoredChange const& change : changes)
    {
        if (change.stored == area_level::AreaUnknown && change.level <= 0)
            continue;
        if (++shown > 50)
            break;
        AreaTableEntry const* area = GetAreaEntryByAreaID(change.id);
        sLog.outString(">> AreaLevelCache: area %u \"%s\" stored %d -> %d", change.id,
            (area && area->area_name) ? area->area_name : "?", change.stored, change.level);
    }
}

// Fills the level guard's grid from the creature spawns: once, at startup,
// before any destination search runs. Counts the same creatures the mob
// avoidance below does: no npc role and hostile to both factions.
void TravelMgr::LoadMobLevelGrid()
{
    if (mobLevelGrid.IsFinished())
        return;

    FactionTemplateEntry const* humanFaction = sFactionTemplateStore.LookupEntry(1);
    FactionTemplateEntry const* orcFaction = sFactionTemplateStore.LookupEntry(2);

    uint32 spawns = 0;

    // TRAVEL_GRAPH_REPAIR_20261031: spawns of game events that are not running
    // (e.g. the Qiraji invasion spawns of event 65 inside Feathermoon and
    // Gadgetzan) are no route danger. Read-only query, once at startup.
    eventOnlyCreatureGuids.clear();
    if (auto result = WorldDatabase.Query("SELECT `guid`, `event` FROM `game_event_creature` WHERE `event` > 0"))
    {
        do
        {
            Field* fields = result->Fetch();
            if (!sGameEventMgr.IsActiveEvent(fields[1].GetUInt16()))
                eventOnlyCreatureGuids.insert(fields[0].GetUInt32());
        } while (result->NextRow());
        delete result;
    }

    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        if (!sMapStore.LookupEntry(i))
            continue;

        uint32 mapId = sMapStore.LookupEntry(i)->MapID;

        for (auto& creaturePair : WorldPosition(mapId, 1, 1).getCreaturesNear())
        {
            CreatureData const& cData = creaturePair->second;
            CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(cData.creature_id[0]);

            if (!cInfo)
                continue;

            FactionTemplateEntry const* factionEntry = sFactionTemplateStore.LookupEntry(cInfo->Faction);

            if (!factionEntry)
                continue;

            ReputationRank reactionHum = PlayerbotAI::GetFactionReaction(humanFaction, factionEntry);
            ReputationRank reactionOrc = PlayerbotAI::GetFactionReaction(orcFaction, factionEntry);

            // TRAVEL_GRAPH_REPAIR_20261031 (RouteSafety.h): team-view route grid.
            //  - mobs hostile to both factions (no npc role, no trigger): both views;
            //  - mobs of one faction (no npc role, no guard flag): the other view;
            //  - CREATURE_FLAG_EXTRA_GUARD npcs of one faction: guards of the other view.
            // Triggers / markers and seasonal event NPCs never count.
            {
                uint8 const level = uint8(std::min<uint32>(cInfo->MaxLevel, 255));
                bool const trigger = route_safety::IsTriggerSpawn(cInfo->unit_flags, cInfo->ExtraFlags, cInfo->name.c_str());
                bool const hostileHum = reactionHum < REP_NEUTRAL, hostileOrc = reactionOrc < REP_NEUTRAL;
                float const x = cData.position.coord_x, y = cData.position.coord_y;
                uint32 const map = cData.position.mapid;
                bool const eventOnly = IsEventOnlySpawn(creaturePair->first);
                if ((cInfo->NpcFlags & route_safety::kNpcSpiritHealer) && !eventOnly)
                    spiritHealerSpawns[map].emplace_back(x, y);
                if (!eventOnly && !trigger && !cInfo->NpcFlags && hostileHum && hostileOrc)
                    routeDangerGrid.AddMob(map, x, y, level, 3);
                else if (!eventOnly && !trigger && !route_safety::IsEventSpawn(cInfo->name.c_str()) && hostileHum != hostileOrc)
                {
                    // Hostile to one side and friendly to the other side.
                    bool const friendHum = reactionHum >= REP_FRIENDLY, friendOrc = reactionOrc >= REP_FRIENDLY;
                    uint8 const view = (hostileHum && friendOrc) ? 1 : ((hostileOrc && friendHum) ? 2 : 0); // bit0 Alliance view, bit1 Horde view
                    if (view)
                    {
                        if (cInfo->ExtraFlags & route_safety::kExtraGuard)
                            routeDangerGrid.AddGuard(map, x, y, level, view);
                        else if (!cInfo->NpcFlags)
                            routeDangerGrid.AddMob(map, x, y, level, view);
                    }
                }
            }

            if (cInfo->NpcFlags > 0)
                continue;

            if (reactionHum >= REP_NEUTRAL || reactionOrc >= REP_NEUTRAL)
                continue;

            mobLevelGrid.Add(cData.position.mapid, cData.position.coord_x, cData.position.coord_y, cInfo->MaxLevel);
            spawns++;
        }
    }

    mobLevelGrid.Finish();
    routeDangerGrid.Finish(sPlayerbotAIConfig.routeSafety.minSpawns); // TRAVEL_GRAPH_REPAIR_20261031

    sLog.outString(">> Level guard: %u hostile spawns, %u cells with a mob level.", spawns, uint32(mobLevelGrid.GetCellCount()));
    sLog.outString(">> RouteSafety grid: %u / %u cells with a route level (Alliance / Horde view), %u event-only spawns ignored.",
        uint32(routeDangerGrid.CellCount(route_safety::TEAM_ALLIANCE_VIEW)), uint32(routeDangerGrid.CellCount(route_safety::TEAM_HORDE_VIEW)), uint32(eventOnlyCreatureGuids.size()));
}

// TRAVEL_GRAPH_REPAIR_20261031 (D)
bool TravelMgr::HasSpiritHealerNear(uint32 mapId, float x, float y, float radius) const
{
    auto it = spiritHealerSpawns.find(mapId);
    if (it == spiritHealerSpawns.end())
        return false;
    for (auto const& p : it->second)
        if (std::hypot(p.first - x, p.second - y) <= radius)
            return true;
    return false;
}

bool TravelMgr::IsGraveyardTrap(uint32 mapId, float x, float y, Team team, uint32 level, bool includeMobs) const
{
    uint8 const view = team == ALLIANCE ? route_safety::TEAM_ALLIANCE_VIEW : route_safety::TEAM_HORDE_VIEW;
    return routeDangerGrid.IsGraveyardTrap(view, mapId, x, y, level, sPlayerbotAIConfig.routeSafety, includeMobs);
}

bool TravelMgr::IsLocationClearlyTooHigh(const WorldPosition& position, uint32 botLevel)
{
    if (!sPlayerbotAIConfig.travelLevelGuard)
        return false;

    // The area's own level first. It only resolves where terrain is loaded
    // (0 otherwise, -1/-2 for areas without one).
    int32 level = position.getAreaLevel();

    // Otherwise the creatures that live there. Spawn data is always in
    // memory, so this also answers for the far side of the map.
    if (level <= 0)
        level = sTravelMgr.GetMobLevel(position);

    return IsLevelClearlyTooHigh(level, botLevel, sPlayerbotAIConfig.travelLevelGuardMargin);
}

// ---- START_ZONE_LOCK_20261018 (StartZoneLock.h) ----

namespace
{
    BoundedBotThrottle g_startZoneLockLog;
    uint32 const START_ZONE_LOCK_LOG_MS = 60000;

    // Per race: 0 not checked yet, 1 verified, 2 failed (lock off for the race).
    // Static storage: zero initialised.
    std::atomic<uint8> g_startZoneVerified[16];

    // The area the position lies in, as the core resolves it (WMO area first,
    // then the map's area grid). 0 when it does not resolve.
    uint32 ResolveStartZoneArea(const WorldPosition& position)
    {
        if (!position.isValid())
            return 0;

        AreaEntry const* area = AreaEntry::GetByAreaFlagAndMap(position.getAreaFlag(), position.getMapId());
        return area ? area->ID : 0;
    }

    // The area or one of its parents is listed. The hierarchy in
    // area_template is flat (sub area -> zone); a few steps cover it anyway.
    bool IsListedStartArea(start_zone_lock::StartArea const& start, uint32 areaId)
    {
        for (uint8 depth = 0; areaId && depth < 4; ++depth)
        {
            if (start_zone_lock::Lists(start, areaId))
                return true;

            AreaEntry const* area = AreaEntry::GetById(areaId);
            if (!area || area->ZoneId == areaId)
                break;
            areaId = area->ZoneId;
        }
        return false;
    }

    float StartZoneDistance2d(PlayerInfo const* info, float x, float y)
    {
        float const dx = info->positionX - x;
        float const dy = info->positionY - y;
        return std::sqrt(dx * dx + dy * dy);
    }

    // Once per race: does the start position from playercreateinfo match the
    // table? On a mismatch the lock stays off for that race (never a bot
    // without any allowed destination) and the reason is logged once.
    bool VerifyStartArea(uint8 race, uint8 cls, start_zone_lock::StartArea const& start)
    {
        if (race >= 16)
            return false;

        uint8 const state = g_startZoneVerified[race].load(std::memory_order_relaxed);
        if (state)
            return state == 1;

        PlayerInfo const* info = sObjectMgr.GetPlayerInfo(race, cls);
        uint32 areaId = 0;
        char const* problem = nullptr;

        if (!info)
            problem = "no playercreateinfo";
        else if (info->mapId != start.mapId)
            problem = "start map differs";
        else if (info->areaId != start.zoneId)
            problem = "start zone differs";
        else
        {
            areaId = ResolveStartZoneArea(WorldPosition(info));
            if (!IsListedStartArea(start, areaId))
                problem = "start position is not in a listed area";
        }

        uint8 expected = 0;
        uint8 const result = problem ? 2 : 1;
        if (g_startZoneVerified[race].compare_exchange_strong(expected, result))
        {
            AreaEntry const* area = areaId ? AreaEntry::GetById(areaId) : nullptr;
            if (problem)
                sLog.outError("StartZoneLock: race %u (%s) not locked: %s (playercreateinfo map %u zone %u, start position area %u \"%s\"; table map %u zone %u).",
                    uint32(race), start.name, problem, info ? info->mapId : 0, info ? info->areaId : 0, areaId,
                    area && area->Name ? area->Name : "", start.mapId, start.zoneId);
            else
                sLog.outString("StartZoneLock: race %u start area \"%s\" verified (map %u zone %u, start position area %u \"%s\").",
                    uint32(race), start.name, start.mapId, start.zoneId, areaId, area && area->Name ? area->Name : "");
        }

        return g_startZoneVerified[race].load(std::memory_order_relaxed) == 1;
    }
}

uint8 TravelMgr::GetStartZoneLock(Player* bot)
{
    // Cheapest first: almost every bot leaves at the level test.
    if (!bot || !start_zone_lock::LevelLocked(sPlayerbotAIConfig.startZoneLockMaxLevel, bot->GetLevel()))
        return 0;

    WorldSession* session = bot->GetSession();
    if (!session || !sPlayerbotAIConfig.IsOrganicCreateBotAccount(session->GetAccountId()))
        return 0;

    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai || ai->IsRealPlayer() || ai->HasRealPlayerMaster())
        return 0;

    // START_ZONE_LOCK_20261018 (GM exception): a GM moved this bot during
    // this session (UpdateStartZoneReturn). The GM's spot sticks and the bot
    // plays normally there until it logs out.
    if (ai->GetStartZoneReturnState().externalTeleport)
        return 0;

    if (bot->IsTaxiFlying() || bot->IsBeingTeleported())
        return 0;

    // START_ZONE_LOCK_20261018 (return): a battleground has its own rules.
    if (bot->InBattleGround())
        return 0;

    // A real player anywhere in the group decides where the group goes.
    if (auto roster = bot->GetRouteRoster())
    {
        HashMapHolder<Player>::ReadGuard guard(HashMapHolder<Player>::GetLock());
        auto const& players = HashMapHolder<Player>::GetContainer();
        for (ObjectGuid const& memberGuid : roster->members)
        {
            auto const found = players.find(memberGuid);
            Player* member = found != players.end() ? found->second : nullptr;
            if (!member || member == bot)
                continue;

            PlayerbotAI* memberAi = GetBotAI(member);
            if (!memberAi || memberAi->IsRealPlayer())
                return 0;
        }
    }

    // "focus travel" is a player's order.
    if (!ai->GetAiObjectContext()->GetValue<focusQuestTravelList>("focus travel target")->Get().empty())
        return 0;

    uint8 const race = bot->getRace();
    uint8 const cls = bot->getClass();
    start_zone_lock::StartArea const* start = start_zone_lock::Find(race);
    if (!start)
    {
        if (race < 16)
        {
            uint8 expected = 0;
            if (g_startZoneVerified[race].compare_exchange_strong(expected, 2))
                sLog.outError("StartZoneLock: race %u has no start area in StartZoneLock.h; its bots are not locked.", uint32(race));
        }
        return 0;
    }

    if (!VerifyStartArea(race, cls, *start))
        return 0;

    // START_ZONE_LOCK_20261018 (return): no distance, map or zone condition
    // any more. A bot outside its start area (another zone, another
    // continent) stays locked and is brought back by UpdateStartZoneReturn.
    if (!sObjectMgr.GetPlayerInfo(race, cls))
        return 0;

    return race;
}

bool TravelMgr::IsInStartArea(uint8 race, uint8 cls, const WorldPosition& position, uint32* areaId)
{
    if (areaId)
        *areaId = 0;

    start_zone_lock::StartArea const* start = start_zone_lock::Find(race);
    if (!start)
        return true; // unmapped races are never locked (GetStartZoneLock)

    if (position.getMapId() != start->mapId)
        return false;

    // Far away: outside without touching the terrain.
    PlayerInfo const* info = sObjectMgr.GetPlayerInfo(race, cls);
    float const startDistance = info ? StartZoneDistance2d(info, position.getX(), position.getY()) : -1.0f;
    if (info && startDistance > start_zone_lock::CANDIDATE_RADIUS)
        return false;

    uint32 const area = ResolveStartZoneArea(position);
    if (areaId)
        *areaId = area;

    if (IsListedStartArea(*start, area))
        return true;

    // EARLY_TESTBOT_UNBLOCK_20261022: bare start zone cells near the start
    // position (StartArea::zoneCellRadius; only the High Elf entry sets it).
    return info && start_zone_lock::AcceptsZoneCell(*start, area, startDistance);
}

void TravelMgr::LogStartZoneRefusal(uint32 botGuid, char const* botName, uint32 botLevel, uint8 race, char const* kind,
    TravelDestination const* destination, uint32 purposeFlag, int32 entry, const WorldPosition& position, uint32 areaId)
{
    // One line per bot and kind a minute. The kinds (search, pick, active,
    // refresh, rpg, grind, wander) differ in their first two letters.
    uint32 const kindKey = kind && kind[0] ? (uint32(uint8(kind[0])) << 8) | uint8(kind[1]) : 0;
    uint64 const key = (uint64(botGuid) << 16) | kindKey;
    if (!g_startZoneLockLog.Allow(key, WorldTimer::getMSTime(), START_ZONE_LOCK_LOG_MS))
        return;

    start_zone_lock::StartArea const* start = start_zone_lock::Find(race);
    AreaEntry const* area = areaId ? AreaEntry::GetById(areaId) : nullptr;

    uint32 questId = 0;
    if (QuestTravelDestination const* quest = dynamic_cast<QuestTravelDestination const*>(destination))
        questId = quest->GetQuestId();

    Log::Instance().out(LOG_BOT_DIAG, "[StartZoneLock] event=refuse kind=%s bot=%s guid=%u level=%u race=%u start=\"%s\" lockBelow=%u dest=%s entry=%d quest=%u purpose=0x%x map=%u x=%.1f y=%.1f area=%u \"%s\"",
        kind ? kind : "?", botName ? botName : "?", botGuid, botLevel, uint32(race), start ? start->name : "?",
        sPlayerbotAIConfig.startZoneLockMaxLevel,
        destination ? destination->GetShortName().c_str() : "-", destination ? destination->GetEntry() : entry, questId,
        destination ? uint32(destination->GetPurpose()) : purposeFlag,
        position.getMapId(), position.getX(), position.getY(), areaId, area && area->Name ? area->Name : "");
}

// ---- EARLY_TESTBOT_UNBLOCK_20261022 (diagnostics) ----

namespace
{
    BoundedBotThrottle g_earlyQuestDiagLog;
    uint32 const EARLY_QUEST_DIAG_LOG_MS = 5 * 60 * 1000;
}

void TravelMgr::LogEarlyQuestDiag(Player* bot, char const* event, uint32 questId, int32 entry, uint32 count)
{
    if (!bot || !event)
        return;

    // Key: bot, event (first two letters + length), quest or entry.
    uint32 const eventKey = (uint32(uint8(event[0])) << 16) | (uint32(uint8(event[0] ? event[1] : 0)) << 8) | uint32(uint8(std::strlen(event)));
    uint32 const subject = questId ? questId : uint32(entry);
    uint64 const key = (uint64(bot->GetGUIDLow()) << 32) ^ (uint64(eventKey) << 24) ^ uint64(subject);
    if (!g_earlyQuestDiagLog.Allow(key, WorldTimer::getMSTime(), EARLY_QUEST_DIAG_LOG_MS))
        return;

    WorldPosition const pos(bot);
    AreaEntry const* area = AreaEntry::GetByAreaFlagAndMap(pos.getAreaFlag(), pos.getMapId());
    Quest const* quest = questId ? sObjectMgr.GetQuestTemplate(questId) : nullptr;

    Log::Instance().out(LOG_BOT_DIAG, "[EarlyQuestDiag] event=%s bot=%s guid=%u level=%u race=%u quest=%u \"%s\" entry=%d count=%u map=%u x=%.1f y=%.1f area=%u \"%s\"",
        event, bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), uint32(bot->getRace()), questId,
        quest ? quest->GetTitle().c_str() : "", entry, count, pos.getMapId(), pos.getX(), pos.getY(),
        area ? area->ID : 0, area && area->Name ? area->Name : "");
}

// QUEST_TURNIN_DIAG_20261027: failed re-visit of the own quest giver/taker
// (TravelTarget::NoteQuestRetrip). Organic own trips only (the caller).
// Throttled per bot and quest, like LogEarlyQuestDiag; no scan.
namespace
{
    BoundedBotThrottle g_questTurnInDiagLog;
    uint32 const QUEST_TURNIN_DIAG_LOG_MS = 60 * 1000;
}

void TravelMgr::LogQuestTurnInDiag(Player* bot, char const* event, uint32 questId, int32 entry, bool taker,
    uint32 travelStatus, float distance, uint32 failures, uint32 suppressions, uint32 suppressSec)
{
    if (!bot || !event)
        return;

    // A suppression that starts is always written; plain counting only with
    // AiPlayerbot.OrganicQuestDiag on.
    if (!suppressSec && !sPlayerbotAIConfig.organicQuestDiag)
        return;

    uint64 const key = (uint64(bot->GetGUIDLow()) << 32) ^ uint64(questId) ^ (uint64(taker ? 1 : 2) << 30);
    if (!suppressSec && !g_questTurnInDiagLog.Allow(key, WorldTimer::getMSTime(), QUEST_TURNIN_DIAG_LOG_MS))
        return;

    auto const it = bot->getQuestStatusMap().find(questId);
    bool const known = it != bot->getQuestStatusMap().end();
    uint32 const dialog = ai::DialogStatusValue::getDialogStatus(bot, entry, questId);

    Log::Instance().out(LOG_BOT_DIAG, "[QuestTurnInDiag] event=%s bot=%s guid=%u level=%u quest=%u entry=%d kind=%s travelStatus=%u dist=%.1f qstatus=%u rewarded=%u dialog=%u combat=%u failures=%u suppressions=%u suppressSec=%u map=%u x=%.1f y=%.1f",
        event, bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), questId, entry, taker ? "taker" : "giver",
        travelStatus, distance, known ? uint32(it->second.m_status) : 0u, known && it->second.m_rewarded ? 1u : 0u,
        dialog, bot->IsInCombat() ? 1u : 0u, failures, suppressions, suppressSec, bot->GetMapId(),
        bot->GetPositionX(), bot->GetPositionY());
}

// ORGANIC_DIAG_M6_20261025
namespace
{
    organic_diag::Throttle g_organicQuestDiag;
}

bool TravelMgr::OrganicDiagEnabled(Player* bot)
{
    if (!sPlayerbotAIConfig.organicQuestDiag || !bot || !bot->GetSession())
        return false;
    return organic_diag::Enabled(true, sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()));
}

void TravelMgr::LogOrganicDiag(Player* bot, organic_diag::Kind kind, uint32 subject, char const* detail)
{
    if (!OrganicDiagEnabled(bot))
        return;
    if (!g_organicQuestDiag.Allow(organic_diag::Key(bot->GetGUIDLow(), kind, subject), WorldTimer::getMSTime(),
            organic_diag::IntervalFor(kind))) // SWIM_ESCAPE_THROTTLE_20261026 (B)
        return;

    WorldPosition const pos(bot);
    Log::Instance().out(LOG_BOT_DIAG, "[OrganicQuestDiag] kind=%s bot=%s guid=%u level=%u subject=%u map=%u x=%.1f y=%.1f z=%.1f zone=%u %s",
        organic_diag::KindName(kind), bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), subject,
        pos.getMapId(), pos.getX(), pos.getY(), pos.getZ(), bot->GetZoneId(), detail ? detail : "");
}

// ---- START_ZONE_LOCK_20261018 (return, StartZoneLock.h ReturnState) ----

namespace
{
    // One return destination per race/class start position, created on first
    // use and never deleted (travel targets of group members may copy it).
    std::mutex g_startZoneReturnMutex;
    std::unique_ptr<StartZoneReturnTravelDestination> g_startZoneReturnDest[16][16];

    StartZoneReturnTravelDestination* GetStartZoneReturnDestination(uint8 race, uint8 cls, char const* areaName)
    {
        if (race >= 16 || cls >= 16)
            return nullptr;

        PlayerInfo const* info = sObjectMgr.GetPlayerInfo(race, cls);
        if (!info)
            return nullptr;

        std::lock_guard<std::mutex> lock(g_startZoneReturnMutex);
        std::unique_ptr<StartZoneReturnTravelDestination>& slot = g_startZoneReturnDest[race][cls];
        if (!slot)
            slot.reset(new StartZoneReturnTravelDestination(areaName,
                WorldPosition(info->mapId, info->positionX, info->positionY, info->positionZ, info->orientation)));
        return slot.get();
    }

    // Server wide: at most RETURN_TELEPORTS_PER_MINUTE teleports a minute.
    uint32 g_startZoneTeleportWindowMs = 0;
    uint32 g_startZoneTeleportCount = 0;

    bool TakeStartZoneTeleport(uint32 now)
    {
        std::lock_guard<std::mutex> lock(g_startZoneReturnMutex);
        if (!g_startZoneTeleportWindowMs || WorldTimer::getMSTimeDiff(g_startZoneTeleportWindowMs, now) >= MINUTE * IN_MILLISECONDS)
        {
            g_startZoneTeleportWindowMs = now ? now : 1;
            g_startZoneTeleportCount = 0;
        }
        if (g_startZoneTeleportCount >= start_zone_lock::RETURN_TELEPORTS_PER_MINUTE)
            return false;
        ++g_startZoneTeleportCount;
        return true;
    }

    // One line per bot and event every intervalMs at most. The events are
    // state changes, so with the default interval every one is written;
    // "return_wait_leader" repeats and gets a long interval.
    BoundedBotThrottle g_startZoneReturnLog;

    void LogStartZoneReturn(Player* bot, uint8 race, char const* event, uint8 eventId, uint32 failures,
        float distance, char const* detail, uint32 intervalMs = start_zone_lock::RETURN_CHECK_MS)
    {
        uint64 const key = (uint64(bot->GetGUIDLow()) << 8) | eventId;
        if (!g_startZoneReturnLog.Allow(key, WorldTimer::getMSTime(), intervalMs))
            return;

        start_zone_lock::StartArea const* start = start_zone_lock::Find(race);
        Log::Instance().out(LOG_BOT_DIAG, "[StartZoneLock] event=%s bot=%s guid=%u level=%u race=%u start=\"%s\" map=%u zone=%u x=%.1f y=%.1f dist=%.0f failures=%u%s%s",
            event, bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), uint32(race), start ? start->name : "?",
            bot->GetMapId(), bot->GetZoneId(), bot->GetPositionX(), bot->GetPositionY(), distance, failures,
            detail ? " " : "", detail ? detail : "");
    }

    enum StartZoneReturnEvent : uint8
    {
        SZR_WALK = 1, SZR_HOME, SZR_FAIL, SZR_TELEPORT, SZR_TELEPORT_FAILED, SZR_BUDGET, SZR_GIVE_UP, SZR_GROUP,
        SZR_SUSPENDED
    };

    // Ends a return walk: the target is dropped the same way as the normal
    // code drops one (null destination, EXPIRED, purposes searched again).
    void DropStartZoneReturnTarget(PlayerbotAI* ai, TravelTarget* target)
    {
        sTravelMgr.SetNullTravelTarget(target);
        target->SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
        ai->GetAiObjectContext()->ClearValues("no active travel destinations");
    }
}

void TravelMgr::UpdateStartZoneReturn(PlayerbotAI* ai)
{
    // Cheapest first: one config read and one level compare for every bot.
    uint32 const maxLevel = sPlayerbotAIConfig.startZoneLockMaxLevel;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !start_zone_lock::LevelLocked(maxLevel, bot->GetLevel()))
        return;

    start_zone_lock::ReturnState& s = ai->GetStartZoneReturnState();
    uint32 const now = WorldTimer::getMSTime();
    if (s.nextCheckMs && !start_zone_lock::TimeReached(now, s.nextCheckMs))
        return;
    // Spread the checks of many bots over the interval.
    s.nextCheckMs = now + start_zone_lock::RETURN_CHECK_MS + (bot->GetGUIDLow() % 1000);
    if (!s.nextCheckMs)
        s.nextCheckMs = 1;

    if (!bot->IsInWorld())
        return;

    AiObjectContext* context = ai->GetAiObjectContext();

    // START_ZONE_LOCK_20261018 (GM exception): detect a GM relocation before
    // the lock test (GetStartZoneLock reads the result). See ReturnState.
    if (s.externalTeleport)
        return;
    {
        uint32 recallMap = 0;
        float recallX = 0.0f, recallY = 0.0f, recallZ = 0.0f, recallO = 0.0f;
        bot->GetRecallPosition(recallMap, recallX, recallY, recallZ, recallO);
        if (!s.recallKnown)
        {
            s.recallKnown = true;
            s.recallMap = recallMap;
            s.recallX = recallX;
            s.recallY = recallY;
            s.recallZ = recallZ;
        }
        else if (start_zone_lock::RecallChanged(s, recallMap, recallX, recallY, recallZ))
        {
            s.externalTeleport = true;
            if (s.walking)
            {
                TravelTarget* target = context->GetValue<TravelTarget*>("travel target")->Get();
                if (target && !target->IsForced() && dynamic_cast<StartZoneReturnTravelDestination*>(target->GetDestination()))
                    DropStartZoneReturnTarget(ai, target);
            }
            s.walking = false;
            s.outsideSinceMs = 0;
            s.failures = 0;
            s.gaveUp = false;

            WorldSession* session = bot->GetSession();
            if (session && sPlayerbotAIConfig.IsOrganicCreateBotAccount(session->GetAccountId()))
            {
                char detail[96];
                snprintf(detail, sizeof(detail), "reason=external_teleport from_map=%u from_x=%.1f from_y=%.1f",
                    recallMap, recallX, recallY);
                LogStartZoneReturn(bot, bot->getRace(), "return_suspended", SZR_SUSPENDED, 0, 0.0f, detail);
            }
            return;
        }
    }

    uint8 const race = GetStartZoneLock(bot);
    if (!race)
    {
        // Not locked right now (real player in control, focus travel, taxi,
        // teleport, battleground, not organic ...): stand down, keep only
        // "relocated". A non-organic bot below the level ends here.
        if (s.walking)
        {
            TravelTarget* target = context->GetValue<TravelTarget*>("travel target")->Get();
            if (target && !target->IsForced() && dynamic_cast<StartZoneReturnTravelDestination*>(target->GetDestination()))
                DropStartZoneReturnTarget(ai, target);
        }
        s.walking = false;
        s.outsideSinceMs = 0;
        s.failures = 0;
        s.gaveUp = false;
        return;
    }

    TravelTarget* target = context->GetValue<TravelTarget*>("travel target")->Get();
    bool const ownTarget = target && dynamic_cast<StartZoneReturnTravelDestination*>(target->GetDestination());

    uint8 const cls = bot->getClass();
    WorldPosition const botPos(bot);
    PlayerInfo const* info = sObjectMgr.GetPlayerInfo(race, cls);
    if (!info)
        return;

    float const distance = StartZoneDistance2d(info, bot->GetPositionX(), bot->GetPositionY());
    bool const sameMap = bot->GetMapId() == info->mapId;

    if (IsInStartArea(race, cls, botPos))
    {
        if (s.walking || s.failures || s.gaveUp)
            LogStartZoneReturn(bot, race, "return_home", SZR_HOME, s.failures, distance, nullptr);
        if (ownTarget)
        {
            ai->TellDebug(ai->GetMaster(), "Back in my start area.", "debug travel");
            DropStartZoneReturnTarget(ai, target);
        }
        s.walking = false;
        s.outsideSinceMs = 0;
        s.failures = 0;
        s.gaveUp = false;
        s.nextActionMs = 0;
        return;
    }

    // Outside. Dead, fighting, on a boat: nothing now. A death during a walk
    // counts as a failed walk (the corpse run is left to the normal code).
    if (!bot->IsAlive())
    {
        if (s.walking)
        {
            s.walking = false;
            ++s.failures;
            s.nextActionMs = now + start_zone_lock::ReturnBackoffMs(s.failures);
            LogStartZoneReturn(bot, race, "return_fail", SZR_FAIL, s.failures, distance, "reason=died");
        }
        return;
    }

    if (bot->IsInCombat() || bot->GetTransport())
    {
        if (s.walking)
            s.progressMs = now; // fighting is not standing still
        return;
    }

    if (!s.outsideSinceMs)
        s.outsideSinceMs = now;

    // A target someone ordered (go, guild order, pvp, test command) stays.
    if (target && target->IsForced())
    {
        s.walking = false;
        return;
    }

    // Walk in progress: arrived (handled above), still moving closer, or failed.
    if (s.walking)
    {
        TravelStatus const status = target ? target->GetStatus() : TravelStatus::TRAVEL_STATUS_NONE;
        char const* failure = nullptr;

        if (!ownTarget)
        {
            // Replaced by the normal search: that can only be a destination
            // inside the start area, which brings the bot back as well.
            s.walking = false;
            return;
        }
        else if (status == TravelStatus::TRAVEL_STATUS_READY || status == TravelStatus::TRAVEL_STATUS_TRAVEL)
        {
            if (distance + start_zone_lock::RETURN_PROGRESS_YARDS < s.bestDistance)
            {
                s.bestDistance = distance;
                s.progressMs = now;
            }
            else if (WorldTimer::getMSTimeDiff(s.progressMs, now) >= start_zone_lock::RETURN_NO_PROGRESS_MS)
                failure = "reason=no_progress";
        }
        else if (status == TravelStatus::TRAVEL_STATUS_COOLDOWN)
            failure = target->IsMaxRetry(true) ? "reason=move_failed" : "reason=cooldown";
        else
            failure = "reason=ended";

        if (!failure)
            return;

        s.walking = false;
        ++s.failures;
        s.nextActionMs = now + start_zone_lock::ReturnBackoffMs(s.failures);
        DropStartZoneReturnTarget(ai, target);
        LogStartZoneReturn(bot, race, "return_fail", SZR_FAIL, s.failures, distance, failure);
        return;
    }

    if (!start_zone_lock::TimeReached(now, s.outsideSinceMs + start_zone_lock::RETURN_GRACE_MS))
        return;
    if (s.nextActionMs && !start_zone_lock::TimeReached(now, s.nextActionMs))
        return;

    // A destination search is running; its result (inside points only) may
    // bring the bot back by itself. Next check.
    if (target && target->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE)
        return;

    // Bot groups: only the leader decides, the members follow it. Moving a
    // member alone would only start a tug of war with its follow strategy.
    if (Group* group = bot->GetGroup())
    {
        if (!group->IsLeader(bot->GetObjectGuid()))
        {
            LogStartZoneReturn(bot, race, "return_wait_leader", SZR_GROUP, s.failures, distance, nullptr, 10 * MINUTE * IN_MILLISECONDS);
            return;
        }
    }

    // An active target inside the start area (from the normal search) is
    // already the way back.
    if (target && target->IsActive() && target->GetPosition() && !ownTarget &&
        target->GetDestination() && !dynamic_cast<NullTravelDestination*>(target->GetDestination()) &&
        IsInStartArea(race, cls, *target->GetPosition()))
        return;

    start_zone_lock::StartArea const* start = start_zone_lock::Find(race);
    char const* const startName = start ? start->name : "?";

    switch (start_zone_lock::ChooseReturnStep(sameMap, distance, s.failures, s.relocated, sPlayerbotAIConfig.startZoneLockReturnTeleport))
    {
    case start_zone_lock::ReturnStep::Walk:
    {
        StartZoneReturnTravelDestination* dest = GetStartZoneReturnDestination(race, cls, startName);
        if (!dest || !target)
            return;

        // Same steps as ChooseTravelTargetAction::setNewTarget, without the
        // chat report: the normal "move to travel target" action does the
        // walking (TravelNodeMap route or PathFinder, never a blind line).
        TravelTarget newTarget(ai);
        newTarget.SetTarget(dest, dest->GetPosition());
        newTarget.SetForced(false);
        target->CopyTarget(&newTarget);
        target->SetConditions({});
        target->SetStatus(TravelStatus::TRAVEL_STATUS_READY);
        context->GetValue<GuidPosition>("rpg target")->Reset();
        context->GetValue<bool>("travel target active")->Reset();
        context->ClearValues("no active travel destinations");

        s.walking = true;
        s.bestDistance = distance;
        s.progressMs = now;
        ai->TellDebug(ai->GetMaster(), "Walking back to my start area.", "debug travel");
        std::string const detail = "attempt=" + std::to_string(uint32(s.failures) + 1) + " to=\"" + dest->GetTitle() + "\"";
        LogStartZoneReturn(bot, race, "return_walk", SZR_WALK, s.failures, distance, detail.c_str());
        return;
    }
    case start_zone_lock::ReturnStep::Relocate:
    {
        // Same commit steps as RandomPlayerbotMgr's teleport plans and the
        // repop to the racial spawn (ReleaseSpiritAction): stop the motion,
        // TeleportTo the playercreateinfo position, reset the AI (drops the
        // travel target, the path and the pending search).
        if (!TakeStartZoneTeleport(now))
        {
            s.nextActionMs = now + MINUTE * IN_MILLISECONDS;
            LogStartZoneReturn(bot, race, "return_teleport_budget", SZR_BUDGET, s.failures, distance, nullptr);
            return;
        }

        char const* const why = !sameMap ? "reason=other_map" : (distance > start_zone_lock::RETURN_WALK_RADIUS ? "reason=too_far" : "reason=walks_failed");
        s.relocated = true; // one try per session, also when it fails
        bot->GetMotionMaster()->Clear();
        bool const teleported = bot->TeleportTo(info->mapId, info->positionX, info->positionY, info->positionZ, info->orientation);
        LogStartZoneReturn(bot, race, teleported ? "return_teleport" : "return_teleport_failed",
            teleported ? SZR_TELEPORT : SZR_TELEPORT_FAILED, s.failures, distance, why);
        if (teleported)
        {
            ai->Reset(true);
            s.walking = false;
            s.failures = 0;
            s.outsideSinceMs = 0;
        }
        else
            s.nextActionMs = now + start_zone_lock::RETURN_GIVE_UP_MS;
        return;
    }
    case start_zone_lock::ReturnStep::GiveUp:
    default:
        if (!s.gaveUp)
            LogStartZoneReturn(bot, race, "return_give_up", SZR_GIVE_UP, s.failures, distance,
                !sPlayerbotAIConfig.startZoneLockReturnTeleport ? "reason=teleport_disabled" : "reason=teleport_used");
        s.gaveUp = true;
        s.failures = 0; // after the wait: walking again
        s.nextActionMs = now + start_zone_lock::RETURN_GIVE_UP_MS;
        return;
    }
}

void TravelMgr::SetMobAvoidArea()
{
    sLog.outString("-Apply mob avoidance maps");

    std::vector<std::future<void>> calculations;

    BarGoLink bar(sMapStore.GetNumRows());

    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        if (!sMapStore.LookupEntry(i))
            continue;
        
        uint32 mapId = sMapStore.LookupEntry(i)->MapID;
        calculations.push_back(std::async([this, mapId] { SetMobAvoidAreaMap(mapId); }));
        bar.step();
    }

    BarGoLink bar2(calculations.size());
    for (uint32 i = 0; i < calculations.size(); i++)
    {
        calculations[i].wait();
        bar2.step();
    }

    sLog.outString(">> Modified navmap areas for %d maps.", sMapStore.GetNumRows());
}

void TravelMgr::SetMobAvoidAreaMap(uint32 mapId) 
{
    PathFinder path(mapId, 0);
    FactionTemplateEntry const* humanFaction = sFactionTemplateStore.LookupEntry(1);
    FactionTemplateEntry const* orcFaction = sFactionTemplateStore.LookupEntry(2);

    std::vector<CreatureDataPair const*> creatures = WorldPosition(mapId, 1,1).getCreaturesNear();

    for (auto& creaturePair : creatures)
    {
        CreatureData const cData = creaturePair->second;
        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(cData.creature_id[0]);

        if (!cInfo)
            continue;

        WorldPosition point = WorldPosition(cData.position.mapid, cData.position.coord_x, cData.position.coord_y, cData.position.coord_z, cData.position.orientation);

        if (cInfo->NpcFlags > 0)
            continue;

        FactionTemplateEntry const* factionEntry = sFactionTemplateStore.LookupEntry(cInfo->Faction);
        ReputationRank reactionHum = PlayerbotAI::GetFactionReaction(humanFaction, factionEntry);
        ReputationRank reactionOrc = PlayerbotAI::GetFactionReaction(orcFaction, factionEntry);

        if (reactionHum >= REP_NEUTRAL || reactionOrc >= REP_NEUTRAL)
            continue;

        if (!point.getTerrain())
            continue;

        if (!point.loadMapAndVMap(0))
            continue;

        path.setArea(point.getMapId(), point.getX(), point.getY(), point.getZ(), 12, 50.0f);
        path.setArea(point.getMapId(), point.getX(), point.getY(), point.getZ(), 13, 20.0f);
    }
}

// Custom player-only starting zones with no MMAP support: Blackstone Island (Goblin, map 1)
// and Thalassian Highlands (High Elf, map 0). Bots are spawned in Durotar/Elwynn instead
// (RandomPlayerbotFactory::CreateRandomBot) and RandomPlayerbotMgr::RandomTeleport already
// excludes these by zone ID for teleport destinations. This is a plain coordinate check
// (bounds taken from the zones' own NPC spawns) rather than a zone-ID lookup because this
// function runs once at startup over every quest-relevant spawn in the game, and
// GetZoneAndAreaId can force-load grid data per call - doing that here deadlocked the server.
static bool IsInBlackstoneOrThalassian(uint32 mapId, float x, float y)
{
    if (mapId == 1 && x > -500.0f && x < 350.0f && y > -7850.0f && y < -7100.0f)
        return true;
    if (mapId == 0 && x > 3000.0f && x < 3800.0f && y > -2800.0f && y < -2250.0f)
        return true;
    return false;
}

// EARLY_TESTBOT_UNBLOCK_20261022: the box above used to be applied while the
// travel table was built, so no bot had a quest giver, quest taker, quest
// objective, grind, rpg, vendor, trainer or gather point inside the Goblin and
// High Elf start zones. Organic TESTBOTs start there and need exactly those
// points (claude/testbot-highelf-goblin-early-chain-stall-20261022.md: 41188
// could never be handed in, 41169's giver was never a destination).
//
// The points are now loaded for everyone and the box is applied per search
// instead: GetPartitions skips them for every bot that is not organic, which
// keeps RNDBOT (and every other non-organic bot) on the old rule. Same box,
// same exceptions as the two load loops had:
//   - quest gameobjects on Blackstone Island were already kept for everyone;
//   - explore and fishing points were never filtered.
static bool IsLegacyStartZoneBoxPoint(TravelDestination const* destination, const WorldPosition& position)
{
    if (!destination || !IsInBlackstoneOrThalassian(position.getMapId(), position.getX(), position.getY()))
        return false;

    uint32 const purpose = uint32(destination->GetPurpose());
    uint32 const questPurposes = uint32(TravelDestinationPurpose::QuestGiver) |
        uint32(TravelDestinationPurpose::QuestAllObjective) | uint32(TravelDestinationPurpose::QuestTaker);

    if (purpose & questPurposes)
        return !(destination->GetEntry() < 0 && position.getMapId() == 1); // Blackstone quest GOs: always kept

    // Second load loop: rpg, trainer, repair, vendor, ah, mail, grind, boss, skinning, mining, herbalism.
    return purpose < uint32(TravelDestinationPurpose::GatherFishing);
}

void TravelMgr::LoadQuestTravelTable()
{
    if (!sTravelMgr.destinationMap.empty())
        return;

    // Clearing store (for reloading case)
    Clear();

    sLog.outString("Loading trainable spells.");
    GAI_VALUE(trainableSpellMap*, "trainable spell map");
    GAI_VALUE(std::vector<MountValue>, "full mount list");
    
    sLog.outString("Loading object locations.");

    EntryGuidps guidpMap = GAI_VALUE(EntryGuidps, "entry guidps");

    sLog.outString("Finding possible travel destinations.");

    EntryQuestRelationMap eMap = GAI_VALUE(EntryQuestRelationMap, "entry quest relation");

    // QUEST_RITUAL_SUMMON_20261121: score only the ritual entries' spawns,
    // already loaded above. One pass at startup, then O(1) point checks.
    QuestRitualBeginResolve();
    for (int32 const signedEntry : QuestRitualCandidateEntries())
    {
        auto const spawns = guidpMap.find(signedEntry);
        if (spawns == guidpMap.end())
            continue;
        for (auto const& spawn : spawns->second)
            QuestRitualNoteSpawn(signedEntry, spawn.getMapId(), spawn.getX(), spawn.getY(), spawn.getZ());
    }
    QuestRitualChooseCircles();

    // QUEST_ITEM_USE_20261122: keep an indirect script target only when the
    // objective entry has no spawn and the target has one.
    QuestScriptUseResolve([&guidpMap](int32 signedEntry)
    {
        auto const spawns = guidpMap.find(signedEntry);
        return spawns != guidpMap.end() && !spawns->second.empty();
    });

    sLog.outString("Creating travel destinations.");

    // EARLY_TESTBOT_UNBLOCK_20261022: points inside the Blackstone/Thalassian
    // box, now loaded for everyone and filtered per search (see above).
    uint32 startZoneBoxQuestPoints = 0, startZoneBoxOtherPoints = 0;

    BarGoLink bar(eMap.size());

    for (auto& [entry, relation] : eMap)
    {


        bar.step();
        for (auto& [questId, flag] : relation)
        {
            // QUEST_ITEM_USE_20261122: a pair that exists only for a script
            // target the resolve step rejected gets no destination.
            if (QuestScriptUseEntryInactive(questId, entry))
                continue;

            if (guidpMap.find(entry) == guidpMap.end())
            {
                sLog.outDebug("Entry %d for quest %d has no valid location.", entry, questId);
                continue;
            }

            std::vector<QuestTravelDestination*> locs;

            for (uint32 purposeFlagNr = 0; purposeFlagNr < 6; purposeFlagNr++)
            {
                TravelDestinationPurpose purposeFlag = (TravelDestinationPurpose)(1 << purposeFlagNr);
                if (flag & (uint32)purposeFlag)
                {
                    QuestTravelDestination* loc = nullptr;

                    if (purposeFlag == TravelDestinationPurpose::QuestGiver || purposeFlag == TravelDestinationPurpose::QuestTaker)
                        loc = AddDestination<QuestRelationTravelDestination>(entry, purposeFlag, questId);
                    else
                        loc = AddDestination<QuestObjectiveTravelDestination>(entry, purposeFlag, questId);

                    locs.push_back(loc);
                }
            }

            if (!locs.empty())
            {
                bool objectiveGo = false;
                // EXPLORATION_QUEST_TRAVEL_FIX2_20261106: AT entries are not
                // real GOs — do not feed NoteQuestGameObjectSpawn / down map.
                if (entry < 0 && !exploration_quest_travel::IsAreaTriggerQuestEntry(entry))
                {
                    for (QuestTravelDestination* loc : locs)
                    {
                        if (uint32(loc->GetPurpose()) & uint32(TravelDestinationPurpose::QuestAllObjective))
                        {
                            objectiveGo = true;
                            break;
                        }
                    }
                }

                for (auto& guidP : guidpMap.at(entry))
                {
                    // QUEST_RITUAL_SUMMON_20261121: other spawns of the circle's
                    // entry are a different room. Only the event's spawn is a point.
                    if (!QuestRitualTravelPointAllowed(questId, entry, guidP.getMapId(), guidP.getX(), guidP.getY(), guidP.getZ()))
                        continue;

                    // Creature quest points in the custom start zones stay out of the
                    // travel graph. Quest gameobjects on Blackstone do not: Garbage
                    // Man chests sit inside this box, and dropping them left the
                    // quest with no destination. Thalassian and the grind/RPG loop
                    // below keep the full filter.
                    //
                    // EARLY_TESTBOT_UNBLOCK_20261022: no longer skipped here.
                    // The point is loaded for everyone; GetPartitions applies
                    // the same rule per search, for non-organic bots only
                    // (IsLegacyStartZoneBoxPoint).
                    bool const blackstoneQuestGo = entry < 0 && guidP.getMapId() == 1
                        && guidP.getX() > -500.0f && guidP.getX() < 350.0f
                        && guidP.getY() > -7850.0f && guidP.getY() < -7100.0f;
                    if (!blackstoneQuestGo && IsInBlackstoneOrThalassian(guidP.getMapId(), guidP.getX(), guidP.getY()))
                        startZoneBoxQuestPoints++;

                    pointsMap.insert(std::make_pair(guidP.GetRawValue(), guidP));

                    for (auto tLoc : locs)
                    {
                        tLoc->AddPoint(&pointsMap.at(guidP.GetRawValue()));
                    }

                    // QUEST_GO_TRAVEL_20261021: remember objective spawns so a
                    // later search can skip one that is empty or respawning.
                    if (objectiveGo)
                        NoteQuestGameObjectSpawn(guidP.getMapId(), guidP.GetEntry(), guidP.GetCounter(), guidP.getX(), guidP.getY());
                }
            }
        }
    }

    sLog.outString("Loading all travel locations.");

    for (auto& [entry, purpose] : GAI_VALUE(EntryTravelPurposeMap, "entry travel purpose"))
    {
        std::vector<TravelDestination*> dests;

        if (guidpMap.find(entry) == guidpMap.end())
            continue;

        for (uint32 purposeFlagNr = 6; purposeFlagNr < 18; purposeFlagNr++)
        {
            TravelDestinationPurpose purposeFlag = (TravelDestinationPurpose)(1 << purposeFlagNr);
            if (purpose & (uint32)purposeFlag)
            {
                switch (purposeFlag) {
                case TravelDestinationPurpose::GenericRpg:
                case TravelDestinationPurpose::Trainer:
                case TravelDestinationPurpose::Repair:
                case TravelDestinationPurpose::Vendor:
                case TravelDestinationPurpose::AH:
                case TravelDestinationPurpose::Mail:
                    dests.push_back(AddDestination<RpgTravelDestination>(entry, purposeFlag));
                    break;
                case TravelDestinationPurpose::GatherSkinning:
                case TravelDestinationPurpose::GatherMining:
                case TravelDestinationPurpose::GatherHerbalism:
                    dests.push_back(AddDestination<GatherTravelDestination>(entry, purposeFlag));
                    break;
                case TravelDestinationPurpose::Grind:
                    dests.push_back(AddDestination<GrindTravelDestination>(entry, purposeFlag));
                    break;
                case TravelDestinationPurpose::Boss:
                    dests.push_back(AddDestination<BossTravelDestination>(entry, purposeFlag));
                    break;
                default:
                    break;
                };
            }
        }

        if (dests.empty())
            continue;

        for (auto& guidP : guidpMap.at(entry))
        {
            // Never send bots to custom player-only starting zones (no MMAP support).
            // EARLY_TESTBOT_UNBLOCK_20261022: organic TESTBOTs excepted. Loaded
            // for everyone, skipped per search for non-organic bots
            // (IsLegacyStartZoneBoxPoint in GetPartitions).
            if (IsInBlackstoneOrThalassian(guidP.getMapId(), guidP.getX(), guidP.getY()))
                startZoneBoxOtherPoints++;

            pointsMap.insert(std::make_pair(guidP.GetRawValue(), guidP));

            for (auto tLoc : dests)
            {
                tLoc->AddPoint(&pointsMap.at(guidP.GetRawValue()));
            }
        }
    }

    // TEMPLATE_RANGE_C1_20261025: destinations that only exist because of
    // templates above the legacy RNDBOT range (gameobjects >= 200000, creatures
    // and items >= 100000). They go to organicOnlyDestinationMap, which only
    // organic TESTBOTs search; destinationMap above is built exactly as before.
    // One pass at startup, no per-tick cost.
    {
        sLog.outString("Creating organic-only travel destinations (templates above the legacy range).");

        uint32 organicQuestDests = 0, organicOtherDests = 0, organicPoints = 0;

        EntryQuestRelationMap const fullMap = GAI_VALUE(EntryQuestRelationMap, "entry quest relation full");

        for (auto& [entry, relation] : fullMap)
        {
            auto const guidps = guidpMap.find(entry);
            if (guidps == guidpMap.end())
                continue;

            auto const legacyEntry = eMap.find(entry);

            for (auto& [questId, fullFlag] : relation)
            {
                // QUEST_ITEM_USE_20261122: same script-target filter as the legacy loop.
                if (QuestScriptUseEntryInactive(questId, entry))
                    continue;

                uint32 legacyFlag = 0;
                if (legacyEntry != eMap.end())
                {
                    auto const legacyQuest = legacyEntry->second.find(questId);
                    if (legacyQuest != legacyEntry->second.end())
                        legacyFlag = legacyQuest->second;
                }

                uint32 const extra = template_range::ExtraFlags(legacyFlag, fullFlag);
                if (!extra)
                    continue;

                std::vector<QuestTravelDestination*> locs;
                bool objectiveGo = false;

                for (uint32 purposeFlagNr = 0; purposeFlagNr < 6; purposeFlagNr++)
                {
                    TravelDestinationPurpose purposeFlag = (TravelDestinationPurpose)(1 << purposeFlagNr);
                    if (!(extra & (uint32)purposeFlag))
                        continue;

                    if (purposeFlag == TravelDestinationPurpose::QuestGiver || purposeFlag == TravelDestinationPurpose::QuestTaker)
                        locs.push_back(AddOrganicOnlyDestination<QuestRelationTravelDestination>(entry, purposeFlag, questId));
                    else
                    {
                        locs.push_back(AddOrganicOnlyDestination<QuestObjectiveTravelDestination>(entry, purposeFlag, questId));
                        // EXPLORATION_QUEST_TRAVEL_FIX2_20261106: skip AT entries.
                        if (entry < 0 && !exploration_quest_travel::IsAreaTriggerQuestEntry(entry))
                            objectiveGo = true;
                    }
                }

                organicQuestDests += uint32(locs.size());

                for (auto& guidP : guidps->second)
                {
                    // QUEST_RITUAL_SUMMON_20261121: same circle filter as the legacy loop.
                    if (!QuestRitualTravelPointAllowed(questId, entry, guidP.getMapId(), guidP.getX(), guidP.getY(), guidP.getZ()))
                        continue;

                    if (pointsMap.insert(std::make_pair(guidP.GetRawValue(), guidP)).second)
                        organicPoints++;

                    for (auto tLoc : locs)
                        tLoc->AddPoint(&pointsMap.at(guidP.GetRawValue()));

                    if (objectiveGo)
                        NoteQuestGameObjectSpawn(guidP.getMapId(), guidP.GetEntry(), guidP.GetCounter(), guidP.getX(), guidP.getY());
                }
            }
        }

        for (auto& [entry, purpose] : GAI_VALUE(EntryTravelPurposeMap, "entry travel purpose extension"))
        {
            auto const guidps = guidpMap.find(entry);
            if (guidps == guidpMap.end())
                continue;

            std::vector<TravelDestination*> dests;

            for (uint32 purposeFlagNr = 6; purposeFlagNr < 18; purposeFlagNr++)
            {
                TravelDestinationPurpose purposeFlag = (TravelDestinationPurpose)(1 << purposeFlagNr);
                if (!(purpose & (uint32)purposeFlag))
                    continue;

                switch (purposeFlag) {
                case TravelDestinationPurpose::GenericRpg:
                case TravelDestinationPurpose::Trainer:
                case TravelDestinationPurpose::Repair:
                case TravelDestinationPurpose::Vendor:
                case TravelDestinationPurpose::AH:
                case TravelDestinationPurpose::Mail:
                    dests.push_back(AddOrganicOnlyDestination<RpgTravelDestination>(entry, purposeFlag));
                    break;
                case TravelDestinationPurpose::GatherSkinning:
                case TravelDestinationPurpose::GatherMining:
                case TravelDestinationPurpose::GatherHerbalism:
                    dests.push_back(AddOrganicOnlyDestination<GatherTravelDestination>(entry, purposeFlag));
                    break;
                case TravelDestinationPurpose::Grind:
                    dests.push_back(AddOrganicOnlyDestination<GrindTravelDestination>(entry, purposeFlag));
                    break;
                case TravelDestinationPurpose::Boss:
                    dests.push_back(AddOrganicOnlyDestination<BossTravelDestination>(entry, purposeFlag));
                    break;
                default:
                    break;
                };
            }

            if (dests.empty())
                continue;

            organicOtherDests += uint32(dests.size());

            for (auto& guidP : guidps->second)
            {
                if (pointsMap.insert(std::make_pair(guidP.GetRawValue(), guidP)).second)
                    organicPoints++;

                for (auto tLoc : dests)
                    tLoc->AddPoint(&pointsMap.at(guidP.GetRawValue()));
            }
        }

        sLog.outString("TemplateRangeC1: %u quest and %u rpg/grind/gather destination links with %u new points loaded for organic TESTBOTs only.",
            organicQuestDests, organicOtherDests, organicPoints);
    }

    sLog.outString("EarlyTestbotUnblock: %u quest point links and %u rpg/grind/gather points in the Blackstone Island / Thalassian Highlands box are loaded for organic TESTBOTs only (other bots skip them per search).",
        startZoneBoxQuestPoints, startZoneBoxOtherPoints);

    // QUEST_ACCEPT_LEVEL_M3_20261025: after both quest destination maps are complete.
    BuildQuestObjectiveLevelTable();

    sLog.outString("Loading Explore locations.");

    //Explore points
    for (auto& creatureDataPair : WorldPosition().getCreaturesNear())
    {
        ExploreTravelDestination* loc;

        AsyncGuidPosition point(creatureDataPair);

        if (!point.isValid())
            continue;

        AreaTableEntry const* area = point.GetArea();
       
        if (!area)
            continue;

        if (!area->exploreFlag)
            continue;

        point.FetchArea();

        pointsMap.insert_or_assign(point.GetRawValue(), point);

        loc = AddDestination<ExploreTravelDestination>(area->ID, TravelDestinationPurpose::Explore);
        loc->AddPoint(&pointsMap.at(point.GetRawValue()));
    }

    GetPopulatedGrids();

    //Analyse log files
    if (sPlayerbotAIConfig.hasLog("log_analysis.csv"))
    {
        sLog.outString("Running analysis.");
        LogAnalysis::RunAnalysis();
    }

    sLog.outString("Clearing log files.");

     //Clear these logs files
    sPlayerbotAIConfig.openLog("zones.csv", "w");
    sPlayerbotAIConfig.openLog("creatures.csv", "w");
    sPlayerbotAIConfig.openLog("gos.csv", "w");
    sPlayerbotAIConfig.openLog("bot_movement.csv", "w");
    sPlayerbotAIConfig.openLog("bot_pathfinding.csv", "w");
    sPlayerbotAIConfig.openLog("pathfind_attempt.csv", "w");
    sPlayerbotAIConfig.openLog("pathfind_attempt_point.csv", "w");
    sPlayerbotAIConfig.openLog("pathfind_result.csv", "w");
    sPlayerbotAIConfig.openLog("load_map_grid.csv", "w");
    sPlayerbotAIConfig.openLog("strategy.csv", "w");

    sPlayerbotAIConfig.openLog("unload_grid.csv", "w");
    sPlayerbotAIConfig.openLog("unload_obj.csv", "w");
    sPlayerbotAIConfig.openLog("bot_events.csv", "w");
    sPlayerbotAIConfig.openLog("travel_map.csv", "w");
    sPlayerbotAIConfig.openLog("quest_map.csv", "w");
    sPlayerbotAIConfig.openLog("activity_pid.csv", "w");
    sPlayerbotAIConfig.openLog("deaths.csv", "w");
    sPlayerbotAIConfig.openLog("player_paths.csv", "w");
    sPlayerbotAIConfig.openLog("travel_destinations.csv", "w");
    sPlayerbotAIConfig.openLog("deadzone.csv", "w"); 
    sPlayerbotAIConfig.openLog("bot_test_results.log", "w", true);
    

    if (sPlayerbotAIConfig.hasLog("activity_pid.csv"))
    {
        std::ostringstream out;
        out << "Timestamp,";

        out << "sWorld.GetCurrentDiff(),";
        out << "sWorld.GetAverageDiff(),";
        out << "sWorld.GetMaxDiff(),";
        out << "virtualMemUsedByMe" << ",";
        out << "activityPercentage,";
        out << "activityPercentageMod,";
        out << "activeBots,";
        out << "playerBots.size(),";
        out << "totalLevel,";
        out << "avarageLevel1-9,";
        out << "avarageLevel10-19,";
        out << "avarageLevel20-29,";
        out << "avarageLevel30-39,";
        out << "avarageLevel40-49,";
        out << "avarageLevel50-59,";
#ifdef MANGOSBOT_ZERO
        out << "avarageLevel60,";
#else
        out << "avarageLevel60-69,";
#ifdef MANGOSBOT_ONE
        out << "avarageLevel70,";
#else
        out << "avarageLevel70-79,";
        out << "avarageLevel80,";
#endif
#endif

        out << "totalGold,";
        out << "avarageGold,";
        out << "totalavarageGearScore,";
        out << "avarageGearScore";

        sPlayerbotAIConfig.log("activity_pid.csv", out.str().c_str());
    }

    sLog.outString("Loading travel nodes.");

    sTravelNodeMap.loadNodeStore();

    sTravelNodeMap.generateAll();

    sTravelNodeMap.printMap();
    sTravelNodeMap.printNodeStore();
    sTravelNodeMap.saveNodeStore();

    LoadFishLocations();
   
    //Creature/gos/zone export.
    if (sPlayerbotAIConfig.hasLog("creatures.csv"))
    {
        sLog.outString("Create creature overlay exports.");

        for (auto& creaturePair : WorldPosition().getCreaturesNear())
        {
            CreatureData const cData = creaturePair->second;
            CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(cData.creature_id[0]);

            if (!cInfo)
                continue;

            WorldPosition point = WorldPosition(cData.position.mapid, cData.position.coord_x, cData.position.coord_y, cData.position.coord_z, cData.position.orientation);

            std::string name = cInfo->name;
            name.erase(remove(name.begin(), name.end(), ','), name.end());
            name.erase(remove(name.begin(), name.end(), '\"'), name.end());

            std::ostringstream out;
            out << name << ",";
            point.printWKT(out);
            out << cInfo->MaxLevel << ",";
            out << cInfo->Rank << ",";
            out << cInfo->Faction << ",";
            out << cInfo->NpcFlags << ",";
            out << point.getAreaName() << ",";
            out << std::fixed;

            sPlayerbotAIConfig.log("creatures.csv", out.str().c_str());
        }
    }

    if (sPlayerbotAIConfig.hasLog("vmangoslines.csv"))
    {

        uint32 mapId = 0;
        std::vector<WorldPosition> pos;

            static float const topNorthSouthLimit[] = {
                2032.048340f, -6927.750000f,
                1634.863403f, -6157.505371f,
                1109.519775f, -5181.036133f,
                1315.204712f, -4096.020508f,
                1073.089233f, -3372.571533f,
                 825.833191f, -3125.778809f,
                 657.343994f, -2314.813232f,
                 424.736145f, -1888.283691f,
                 744.395813f, -1647.935425f,
                1424.160645f,  -654.948181f,
                1447.065308f,  -169.751358f,
                1208.715454f,   189.748703f,
                1596.240356f,   998.616699f,
                1577.923706f,  1293.419922f,
                1458.520264f,  1727.373291f,
                1591.916138f,  3728.139404f
            };

            pos.clear();

# define my_sizeof(type) ((char *)(&type+1)-(char*)(&type))

            int size = my_sizeof(topNorthSouthLimit) / my_sizeof(topNorthSouthLimit[0]);

            for (int32 i = 0; i < size-1; i=i+2)
            {
                if (topNorthSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, topNorthSouthLimit[i], topNorthSouthLimit[i + 1], 0));
            }

            std::ostringstream out;
            out << "topNorthSouthLimit" << ",";
            WorldPosition().printWKT(pos,out,1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const ironforgeAreaSouthLimit[] = {
                -7491.33f,  3093.74f,
                -7472.04f,  -391.88f,
                -6366.68f,  -730.10f,
                -6063.96f, -1411.76f,
                -6087.62f, -2190.21f,
                -6349.54f, -2533.66f,
                -6308.63f, -3049.32f,
                -6107.82f, -3345.30f,
                -6008.49f, -3590.52f,
                -5989.37f, -4312.29f,
                -5806.26f, -5864.11f
            };

            pos.clear();

            size = my_sizeof(ironforgeAreaSouthLimit) / my_sizeof(ironforgeAreaSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (ironforgeAreaSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, ironforgeAreaSouthLimit[i], ironforgeAreaSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();
            
            out << "ironforgeAreaSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const stormwindAreaNorthLimit[] = {
                 -8004.25f,  3714.11f,
                 -8075.00f, -179.00f,
                 -8638.00f, 169.00f,
                 -9044.00f, 35.00f,
                 -9068.00f, -125.00f,
                 -9094.00f, -147.00f,
                 -9206.00f, -290.00f,
                 -9097.00f, -510.00f,
                 -8739.00f, -501.00f,
                 -8725.50f, -1618.45f,
                 -9810.40f, -1698.41f,
                -10049.60f, -1740.40f,
                -10670.61f, -1692.51f,
                -10908.48f, -1563.87f,
                -13006.40f, -1622.80f,
                -12863.23f, -4798.42f
            };

            pos.clear();

            size = my_sizeof(stormwindAreaNorthLimit) / my_sizeof(stormwindAreaNorthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (stormwindAreaNorthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, stormwindAreaNorthLimit[i], stormwindAreaNorthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "stormwindAreaNorthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const stormwindAreaSouthLimit[] = {
                 -8725.337891f,  3535.624023f,
                 -9525.699219f,   910.132568f,
                 -9796.953125f,   839.069580f,
                 -9946.341797f,   743.102844f,
                -10287.361328f,   760.076477f,
                -10083.828125f,   380.389893f,
                -10148.072266f,    80.056450f,
                -10014.583984f,  -161.638519f,
                 -9978.146484f,  -361.638031f,
                 -9877.489258f,  -563.304871f,
                 -9980.967773f, -1128.510498f,
                 -9991.717773f, -1428.793213f,
                 -9887.579102f, -1618.514038f,
                -10169.600586f, -1801.582031f,
                 -9966.274414f, -2227.197754f,
                 -9861.309570f, -2989.841064f,
                 -9944.026367f, -3205.886963f,
                 -9610.209961f, -3648.369385f,
                 -7949.329590f, -4081.389404f,
                 -7910.859375f, -5855.578125f
            };

            pos.clear();

            size = my_sizeof(stormwindAreaSouthLimit) / my_sizeof(stormwindAreaSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (stormwindAreaSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, stormwindAreaSouthLimit[i], stormwindAreaSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "stormwindAreaSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());
            
            mapId = 1;

            static float const teldrassilSouthLimit[] = {
            7916.0f,   3475.0f,
            7916.0f,   1000.0f,
            8283.0f,   -501.0f,
            8804.0f,   -1098.0f
            };

            pos.clear();

            size = my_sizeof(teldrassilSouthLimit) / my_sizeof(teldrassilSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (teldrassilSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, teldrassilSouthLimit[i], teldrassilSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "teldrassilSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());
       
            static float const northMiddleLimit[] = {
                  -2280.00f,  4054.00f,
                  -2401.00f,  2365.00f,
                  -2432.00f,  1338.00f,
                  -2286.00f,   769.00f,
                  -2137.00f,   662.00f,
                  -2044.54f,   489.86f,
                  -1808.52f,   436.39f,
                  -1754.85f,   504.55f,
                  -1094.55f,   651.75f,
                   -747.46f,   647.73f,
                   -685.55f,   408.43f,
                   -311.38f,   114.43f,
                   -358.40f,  -587.42f,
                   -377.92f,  -748.70f,
                   -512.57f,  -919.49f,
                   -280.65f, -1008.87f,
                    -81.29f,  -930.89f,
                    284.31f, -1105.39f,
                    568.86f,  -892.28f,
                   1211.09f, -1135.55f,
                    879.60f, -2110.18f,
                    788.96f, -2276.02f,
                    899.68f, -2625.56f,
                   1281.54f, -2689.42f,
                   1521.82f, -3047.85f,
                   1424.22f, -3365.69f,
                   1694.11f, -3615.20f,
                   2373.78f, -4019.96f,
                   2388.13f, -5124.35f,
                   2193.79f, -5484.38f,
                   1703.57f, -5510.53f,
                   1497.59f, -6376.56f,
                   1368.00f, -8530.00f
            };

            pos.clear();

            size = my_sizeof(northMiddleLimit) / my_sizeof(northMiddleLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (northMiddleLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, northMiddleLimit[i], northMiddleLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "northMiddleLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const durotarSouthLimit[] = {
                    2755.00f, -3766.00f,
                    2225.00f, -3596.00f,
                    1762.00f, -3746.00f,
                    1564.00f, -3943.00f,
                    1184.00f, -3915.00f,
                     737.00f, -3782.00f,
                     -75.00f, -3742.00f,
                    -263.00f, -3836.00f,
                    -173.00f, -4064.00f,
                     -81.00f, -4091.00f,
                     -49.00f, -4089.00f,
                     -16.00f, -4187.00f,
                      -5.00f, -4192.00f,
                     -14.00f, -4551.00f,
                    -397.00f, -4601.00f,
                    -522.00f, -4583.00f,
                    -668.00f, -4539.00f,
                    -790.00f, -4502.00f,
                   -1176.00f, -4213.00f,
                   -1387.00f, -4674.00f,
                   -2243.00f, -6046.00f
            };

            pos.clear();

            size = my_sizeof(durotarSouthLimit) / my_sizeof(durotarSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (durotarSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, durotarSouthLimit[i], durotarSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "durotarSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const valleyoftrialsSouthLimit[] = {
                    -324.00f, -3869.00f,
                    -774.00f, -3992.00f,
                    -965.00f, -4290.00f,
                    -932.00f, -4349.00f,
                    -828.00f, -4414.00f,
                    -661.00f, -4541.00f,
                    -521.00f, -4582.00f
            };

            pos.clear();

            size = my_sizeof(valleyoftrialsSouthLimit) / my_sizeof(valleyoftrialsSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (valleyoftrialsSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, valleyoftrialsSouthLimit[i], valleyoftrialsSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "valleyoftrialsSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const middleToSouthLimit[] = {
                        -2402.01f,      4255.70f,
                    -2475.933105f,  3199.568359f, // Desolace
                    -2344.124023f,  1756.164307f,
                    -2826.438965f,   403.824738f, // Mulgore
                    -3472.819580f,   182.522476f, // Feralas
                    -4365.006836f, -1602.575439f, // the Barrens
                    -4515.219727f, -1681.356079f,
                    -4543.093750f, -1882.869385f, // Thousand Needles
                        -4824.16f,     -2310.11f,
                    -5102.913574f, -2647.062744f,
                    -5248.286621f, -3034.536377f,
                    -5246.920898f, -3339.139893f,
                    -5459.449707f, -4920.155273f, // Tanaris
                        -5437.00f,     -5863.00f
            };

            pos.clear();

            size = my_sizeof(middleToSouthLimit) / my_sizeof(middleToSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (middleToSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, middleToSouthLimit[i], middleToSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "middleToSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const orgrimmarSouthLimit[] = {
                    2132.5076f, -3912.2478f,
                    1944.4298f, -3855.2583f,
                    1735.6906f, -3834.2417f,
                    1654.3671f, -3380.9902f,
                    1593.9861f, -3975.5413f,
                    1439.2548f, -4249.6923f,
                    1436.3106f, -4007.8950f,
                    1393.3199f, -4196.0625f,
                    1445.2428f, -4373.9052f,
                    1407.2349f, -4429.4145f,
                    1464.7142f, -4545.2875f,
                    1584.1331f, -4596.8764f,
                    1716.8065f, -4601.1323f,
                    1875.8312f, -4788.7187f,
                    1979.7647f, -4883.4585f,
                    2219.1562f, -4854.3330f
            };

            pos.clear();

            size = my_sizeof(orgrimmarSouthLimit) / my_sizeof(orgrimmarSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (orgrimmarSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, orgrimmarSouthLimit[i], orgrimmarSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "orgrimmarSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const feralasThousandNeedlesSouthLimit[] = {
                    -6495.4995f, -4711.981f,
                    -6674.9995f, -4515.0019f,
                    -6769.5717f, -4122.4272f,
                    -6838.2651f, -3874.2792f,
                    -6851.1314f, -3659.1179f,
                    -6624.6845f, -3063.3843f,
                    -6416.9067f, -2570.1301f,
                    -5959.8466f, -2287.2634f,
                    -5947.9135f, -1866.5028f,
                    -5947.9135f,  -820.4881f,
                    -5876.7114f,    -3.5138f,
                    -5876.7114f,   917.6407f,
                    -6099.3603f,  1153.2884f,
                    -6021.8989f,  1638.1809f,
                    -6091.6176f,  2335.8892f,
                    -6744.9946f,  2393.4855f,
                    -6973.8608f,  3077.0281f,
                    -7068.7241f,  4376.2304f,
                    -7142.1211f,  4808.4331f
            };


            pos.clear();

            size = my_sizeof(feralasThousandNeedlesSouthLimit) / my_sizeof(feralasThousandNeedlesSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (feralasThousandNeedlesSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, feralasThousandNeedlesSouthLimit[i], feralasThousandNeedlesSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "feralasThousandNeedlesSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            mapId = 530;

            static float const ShattrathAreaSouthLimit[] = {
            -2493.8823f,  5761.6894f,
            -2593.7438f,  4768.7978f,
            -1831.5280f,  3383.5705f
            };

            pos.clear();

            size = my_sizeof(ShattrathAreaSouthLimit) / my_sizeof(ShattrathAreaSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (ShattrathAreaSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, ShattrathAreaSouthLimit[i], ShattrathAreaSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "ShattrathAreaSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const HellfireZangarSouthLimit[] = {

            -531.47265f,  8697.5830f,
            -514.56945f,  7291.2763f,
            -404.92804f,  6976.7958f,
            -593.56475f,  6646.0634f,
            -856.75695f,  6318.5507f,
            -1166.2729f,  5799.7817f,
            -1007.9321f,  4761.1352f,
            -1831.5280f,  3383.5705f,
            -2135.1586f,  2335.4426f,
            -2179.3974f,  896.0285f,
            };

            pos.clear();

            size = my_sizeof(HellfireZangarSouthLimit) / my_sizeof(HellfireZangarSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (HellfireZangarSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, HellfireZangarSouthLimit[i], HellfireZangarSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "HellfireZangarSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());

            static float const BladeEdgeNetherSouthLimit[] = {
            2074.6831f,  8216.6113f,
            1248.3884f,  7472.7592f,
            1118.4877f,  6972.6821f,
            1212.2004f,  6106.2861f,
            1175.4729f,  5633.375f,
            1543.8314f,  3961.8886f,
            };

            pos.clear();

            size = my_sizeof(BladeEdgeNetherSouthLimit) / my_sizeof(BladeEdgeNetherSouthLimit[0]);

            for (int32 i = 0; i < size - 1; i = i + 2)
            {
                if (BladeEdgeNetherSouthLimit[i] == 0)
                    break;
                pos.push_back(WorldPosition(mapId, BladeEdgeNetherSouthLimit[i], BladeEdgeNetherSouthLimit[i + 1], 0));
            }

            out.str("");
            out.clear();

            out << "BladeEdgeNetherSouthLimit" << ",";
            WorldPosition().printWKT(pos, out, 1);
            out << std::fixed;

            sPlayerbotAIConfig.log("vmangoslines.csv", out.str().c_str());
    }

    if (sPlayerbotAIConfig.hasLog("gos.csv"))
    {
        sLog.outString("Create go overlay exports.");
        for (auto& gameObjectPair : WorldPosition().getGameObjectsNear())
        {
            GameObjectData const gData = gameObjectPair->second;
            auto data = sGOStorage.LookupEntry<GameObjectInfo>(gData.id);

            if (!data)
                continue;

            WorldPosition point = WorldPosition(gData.position.mapid, gData.position.coord_x, gData.position.coord_y, gData.position.coord_z, gData.position.orientation);

            std::string name = data->name;
            name.erase(remove(name.begin(), name.end(), ','), name.end());
            name.erase(remove(name.begin(), name.end(), '\"'), name.end());

            std::ostringstream out;
            out << name << ",";
            point.printWKT(out);
            out << data->type << ",";
            out << point.getAreaName() << ",";
            out << std::fixed;

            sPlayerbotAIConfig.log("gos.csv", out.str().c_str());
        }
    }

    if (sPlayerbotAIConfig.hasLog("zones.csv"))
    {
        sLog.outString("Create zone overlay exports.");

        std::unordered_map<std::string, std::vector<WorldPosition>> zoneLocs;

        std::vector<WorldPosition> Locs = {};
        
        for (auto& cdp : WorldPosition().getCreaturesNear())
        {
            WorldPosition point(cdp);
            std::string name = std::to_string(point.getMapId()) + point.getAreaName();

            if (zoneLocs.find(name) == zoneLocs.end())
                zoneLocs.insert_or_assign(name, Locs);

            zoneLocs.at(name).push_back(point);            
        }        

        for (auto& loc : zoneLocs)
        {
            if (loc.second.empty())
                continue;

            if (!sTravelNodeMap.getMapOffset(loc.second.front().getMapId()) && loc.second.front().getMapId() != 0)
                continue;

            std::vector<WorldPosition> points = loc.second;;
           
            std::ostringstream out; 

            WorldPosition pos = WorldPosition(points, WP_MEAN_CENTROID);

            out << "\"center\"" << ",";
            out << points.begin()->getMapId() << ",";
            out << points.begin()->getAreaName() << ",";
            out << points.begin()->getAreaName(true, true) << ",";

            pos.printWKT(out);

            if(points.begin()->GetArea())
                out << std::to_string(points.begin()->getAreaLevel());
            else
                out << std::to_string(-1);

            out << "\n";
            
            out << "\"area\"" << ",";
            out << points.begin()->getMapId() << ",";
            out << points.begin()->getAreaName() << ",";
            out << points.begin()->getAreaName(true, true) << ",";

            WorldPosition().printWKT(points, out, 0);

            if (points.begin()->GetArea())
                out << std::to_string(points.begin()->getAreaLevel());
            else
                out << std::to_string(-1);

            sPlayerbotAIConfig.log("zones.csv", out.str().c_str());
        }
    }    

    if (sPlayerbotAIConfig.hasLog("telecache.csv"))
    {
        sLog.outString("Create telecache overlay exports.");

        sRandomPlayerbotMgr.PrintTeleportCache();
    }

    if (sPlayerbotAIConfig.hasLog("travel_destinations.csv"))
    {
        sLog.outString("Create travel destinations export.");

        for (auto& [purpose, entryDestinations] : destinationMap)
        {
            for (auto& [entry, destinations] : entryDestinations)
            {
                for (auto& destination : destinations)
                {
                    std::ostringstream out;

                    out << TravelDestinationPurposeName.at(purpose) << ",";
                    out << entry << ",";
                    out << destination->GetShortName() << ",";
                    out << "\"" << destination->GetTitle() << "\",";
                    out << destination->GetSize() << ",";
                    out << "\"MultiPoint(";
                    destination->printWKT(out, false);
                    out.seekp(-1, out.cur);
                    out << ")\"";
                    sPlayerbotAIConfig.log("travel_destinations.csv", out.str().c_str());
                }
            }
        }
    }

#ifndef MANGOSBOT_TWO    
    sTerrainMgr.Update(60 * 60 * 24);
#else
    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        if (!sMapStore.LookupEntry(i))
            continue;

        uint32 mapId = sMapStore.LookupEntry(i)->MapID;

        if (WorldPosition(mapId, 0, 0).getMap(0))
            continue;

        WorldPosition::unloadMapAndVMaps(mapId);
    }
#endif     
}

void TravelMgr::GetPopulatedGrids()
{
    sLog.outString("Finding populated grids.");

    BarGoLink bar(sMapStore.GetNumRows());      

    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        bar.step();

        if (!sMapStore.LookupEntry(i))
            continue;

        uint32 mapId = sMapStore.LookupEntry(i)->MapID;

        GetPopulatedGrids(mapId);
    }
}

void TravelMgr::GetPopulatedGrids(uint32 mapId)
{
    EntryGuidps guidpMap = GAI_VALUE(EntryGuidps, "entry guidps");

    for (auto& [entry, guidPs] : guidpMap)
    {
        for (auto& guidP : guidPs)
        {
            if (guidP.getMapId() == mapId)
            {
                populatedGrids[guidP.getMapId()][guidP.getGridPair().x_coord][guidP.getGridPair().y_coord] = true;
            }
        }
    }
}

uint32 TravelMgr::GetFishZone(const AsyncGuidPosition& pos) const
{
    uint32 zone, subzone;
    int32 areaFlag = pos.getAreaFlag();

    TerrainManager::GetZoneAndAreaIdByAreaFlag(zone, subzone, areaFlag, pos.getMapId());

    if (sObjectMgr.GetFishingBaseSkillLevel(subzone))
        return subzone;

    if (sObjectMgr.GetFishingBaseSkillLevel(zone))
        return zone;

    return 0;
}

void TravelMgr::LoadFishLocations()
{
    sLog.outString("Loading Fish locations.");

    fishPoints.clear();
    fishMap.clear();
    destinationMap[TravelDestinationPurpose::GatherFishing].clear();

    auto result = WorldDatabase.Query("SELECT `name`, `map_id`, `position_x`, `position_y`, `position_z`, `orientation`, `description` FROM `ai_playerbot_named_location` WHERE `name` LIKE 'FISH_LOCATION%'");

    if (!result)
    {
        sTravelNodeMap.setHasToGen();
        GetFishLocations();
        sTravelNodeMap.setHasToGen(false);
        SaveFishLocations();
        return;
    }

    uint32 count = 0;
    do
    {
        ++count;

        Field* fields = result->Fetch();

        std::string name = fields[0].GetCppString();
        uint32 mapId = fields[1].GetUInt32();
        float positionX = fields[2].GetFloat();
        float positionY = fields[3].GetFloat();
        float positionZ = fields[4].GetFloat();
        float orientation = fields[5].GetFloat();
        std::string description = fields[6].GetCppString();

        AsyncGuidPosition* point = &fishPoints.emplace_back(GuidPosition(0, WorldPosition(mapId, positionX, positionY, positionZ, orientation)));

        int32 areaFlag = stoi(description);
        point->setAreaFlag(areaFlag);
        uint32 zone = GetFishZone(*point);

        if (!zone)
            continue;

        TravelDestination* dest = AddDestination<GatherTravelDestination>(zone, TravelDestinationPurpose::GatherFishing);                

        dest->AddPoint(point);
        fishMap.AddPoint(point);

    } while (result->NextRow());

    sLog.outString(">> Loaded %u fish locations", count);
    sLog.outString();
}

void TravelMgr::GetFishLocations()
{
    sLog.outString("Generating Fish locations.");

    BarGoLink bar(1000);

    std::vector<std::future<void>> calculations;

    for (int32 mapId = 1000; mapId >= 0; mapId--)
    {       
        bool hashFishing = false;
        for (uint32 i = 0; i < sAreaStore.GetNumRows(); ++i)    // areaflag numbered from 0
        {
            AreaTableEntry const* area = sAreaStore.LookupEntry<AreaEntry>(i);

            if (!area)
                continue;

            if (area->MapId != mapId)
                continue;

            if (!sObjectMgr.GetFishingBaseSkillLevel(area->ID))
                continue;

            hashFishing = true;
            break;
        }

        if (!hashFishing)
            continue;

        calculations.push_back(std::async([this, mapId] { GetFishLocations(mapId); }));

        bar.step();
    }

    BarGoLink bar1(calculations.size());   

    for (uint32 i = 0; i < calculations.size(); i++)
    {
        calculations[i].wait();
        bar1.step();
    }
}

void TravelMgr::GetFishLocations(uint32 mapId)
{
    WorldPosition ironForge(0, -4832.27, -1069.64, 502.268);
    TravelNode* ironForgeNode = sTravelNodeMap.getNode(ironForge);
    WorldPosition orgrimmar(1, 1845.49, -4395.95, 5.19264);

    PathFinder path(mapId,0);

    const int8 subCellPerGrid = 64;
    const float sizeOfSubCell = SIZE_OF_GRIDS / subCellPerGrid;

    std::unordered_map<uint32, std::vector<AsyncGuidPosition>> fishSpots;

    for (uint8 gridx = 0; gridx < 64; ++gridx)
    {
        for (uint8 gridy = 0; gridy < 64; ++gridy)
        {
            if (!populatedGrids[mapId][gridx][gridy])
                continue;

            GridPair grid(gridx, gridy);

            WorldPosition gridPos(mapId, grid);

            for (uint8 cellx = 0; cellx < subCellPerGrid; cellx++)
            {
                for (uint8 celly = 0; celly < subCellPerGrid; celly++)
                {
                    //Get spot in water.
                    WorldPosition waterSpot = gridPos + WorldPosition(mapId, sizeOfSubCell * cellx, sizeOfSubCell * celly);

                    waterSpot.setZ(waterSpot.getHeight(true));

                    if (!waterSpot.isInWater())
                        continue;

                    //Get nearby location on ground.
                    WorldPosition fishSpot;
                    float botAngle = urand(0, 360);
                    bool inWater = true;
                    for (float angle = 0.0f; angle < 360.0f; angle += 45.0f)
                    {
                        fishSpot = waterSpot + WorldPosition(mapId, cos((angle + botAngle) / 180.0f * M_PI_F) * 10, sin((angle + botAngle) / 180.0f * M_PI_F) * 10);

                        fishSpot.setZ(fishSpot.getHeight(false));

                        if (!fishSpot.getTerrain())
                            continue;

                        if (fabs(fishSpot.getZ() - waterSpot.getZ()) > 10.0f)
                            continue;

                        uint32 area = path.getArea(mapId, fishSpot.getX(), fishSpot.getY(), fishSpot.getZ());

                        if (!area || area == NAV_AREA_GROUND_STEEP)
                        {
                        //    sLog.outError("no area %d %f %f %f", mapId, fishSpot.getX(), fishSpot.getY(), fishSpot.getZ());
                            continue;
                        }
                   
                        inWater = fishSpot.isInWater();

                        if (!inWater)
                            break;
                    }

                    if (inWater)
                        continue;

                    AsyncGuidPosition fishPos(GuidPosition(0, fishSpot));
                    fishPos.setO(fishPos.getAngleTo(waterSpot));

                    fishPos.FetchArea();
                    uint32 zone = GetFishZone(fishPos);

                    if (!zone)
                        continue;

                    std::vector<WorldPosition> startPath;
                    std::vector<WorldPosition> endPath;

                    if (fishPos.getMapId() == 0 && sTravelNodeMap.getRoute(ironForge, fishPos, startPath, endPath, nullptr).isEmpty())
                        continue;

                    if (fishPos.getMapId() == 1 && sTravelNodeMap.getRoute(orgrimmar, fishPos, startPath, endPath, nullptr).isEmpty())
                        continue;

                    if (fishPos.getMapId() > 1)
                    {
                        bool noPath = true;
                        for (auto& node : sTravelNodeMap.getNodes(fishPos))
                        {
                            if (!node->hasRouteTo(ironForgeNode))
                                continue;

                            if (!sTravelNodeMap.getFullPath(*node->getPosition(), fishPos).empty())
                            {
                                noPath = false;
                                break;
                            }
                        }

                        if (noPath)
                            continue;
                    }

                    fishSpots[zone].push_back(fishPos);                    
                }
            }
        }
    }

    getDestinationMutex.lock();
    for (auto& [zone, spots] : fishSpots)
    {
        TravelDestination* dest = AddDestination<GatherTravelDestination>(zone, TravelDestinationPurpose::GatherFishing);

        for (auto& spot : spots)
        {
            WorldPosition* point = &fishPoints.emplace_back(spot);
            dest->AddPoint(point);
            fishMap.AddPoint(point);
        }
    }
    getDestinationMutex.unlock();
}

void TravelMgr::SaveFishLocations()
{
    sLog.outString("Saving Fish locations.");

    //Save fishpoints sorted by mapId, areaFlag, X, Y.
    fishPoints.sort([](AsyncGuidPosition i, AsyncGuidPosition j) {
        if (i.getMapId() != j.getMapId()) return i.getMapId() > j.getMapId();
        if (i.getAreaFlag() != j.getAreaFlag()) return i.getAreaFlag() > j.getAreaFlag();
        if (i.getX() != j.getX()) return i.getX() > j.getX();
        return i.getY() > j.getY(); });

    WorldDatabase.BeginTransaction();

    BarGoLink bar(fishPoints.size());

    uint32 count = 0;    

    for (auto& fishPoint : fishPoints)
    {
        std::string name = "FISH_LOCATION_" + std::to_string(fishPoint.getMapId()) + "_" + std::to_string(fishPoint.getAreaFlag()) + "_" + std::to_string(count);
        std::string description = std::to_string(fishPoint.getAreaFlag());
        name.erase(remove(name.begin(), name.end(), '\''), name.end());

        WorldDatabase.PExecute("INSERT INTO `ai_playerbot_named_location` (`name`, `map_id`, `position_x`, `position_y`, `position_z`, `orientation`, `description`) VALUES ('%s', '%d', '%f', '%f', '%f', '%f', '%s')"
            , name.c_str(), fishPoint.getMapId(), fishPoint.getX(), fishPoint.getY(), fishPoint.getZ(), fishPoint.getO(), description.c_str());

        bar.step();
        count++;
    }

    WorldDatabase.CommitTransaction();
}

WorldPosition* TravelMgr::GetFishSpot(WorldPosition start, bool onlyNearestGrid)
{
    //0% Different map, 25% different grid, 25% different cell, 100% different point (inside cell)
    std::list<uint8> chances = { 0, 25, 25, 100 };

    if (onlyNearestGrid)
        chances = { 0, 0, 0, 100 };

    return fishMap.GetNextPoint(start, chances);
}

DestinationList TravelMgr::GetDestinations(const PlayerTravelInfo& info, uint32 purposeFlag, const std::vector<int32>& entries, bool onlyPossible, float maxDistance) const
{
    WorldPosition center = info.GetPosition();
    DestinationList retDests;
    bool const probe = QuestLevelingDiag::PartitionProbeArmed();

    // TEMPLATE_RANGE_C1_20261025: the shared map first (unchanged order), then
    // the organic-only map for organic TESTBOTs. Other bots never see it.
    auto scan = [&](PurposeDestinationMap const& sourceMap)
    {
    for (auto& [purpose, entryDests] : sourceMap)
    {

        if (purposeFlag != (uint32)TravelDestinationPurpose::None && !((uint32)purpose & (uint32)purposeFlag))
            continue;

        for (auto& [destEntry, dests] : entryDests)
        {
            if (!quest_travel_selection::EntryFilterAccepts(entries, destEntry)) // QUEST_SELECTION_FIX_20261018 (same rule, testable)
                continue;

            for (auto& dest : dests)
            {
                if (onlyPossible && !dest->IsPossible(info))
                {
                    if (probe)
                        QuestLevelingDiag::NoteImpossible(dest, info);
                    continue;
                }

                float const destDistance = dest->DistanceTo(center);
                if (maxDistance > 0 && destDistance > maxDistance)
                {
                    if (probe)
                        QuestLevelingDiag::NoteDestRange(destDistance);
                    continue;
                }

                if (destDistance == FLT_MAX) //Do not return destinations on maps you can't path to.
                {
                    if (probe)
                        QuestLevelingDiag::NoteUnreachable();
                    continue;
                }
                
                retDests.push_back(dest);
            }
        }
    }
    };

    scan(destinationMap);
    if (template_range::DestinationVisible(true, info.IsOrganic()))
        scan(organicOnlyDestinationMap);

    return retDests;
}

// QUEST_ACCEPT_LEVEL_M3_20261025: one pass over the quest objective
// destinations of both maps at load. Per objective the easiest destination
// counts (a gameobject or a vendor counts as no creature limit); per quest the
// hardest objective. Afterwards the table is only read.
void TravelMgr::BuildQuestObjectiveLevelTable()
{
    struct ObjectiveFold
    {
        uint32 minLevel = 0;
        bool seen = false;
        bool allElite = true;
    };
    std::unordered_map<uint32, std::array<ObjectiveFold, QUEST_OBJECTIVES_COUNT>> folds;

    TravelDestinationPurpose const purposes[] = { TravelDestinationPurpose::QuestObjective1, TravelDestinationPurpose::QuestObjective2,
        TravelDestinationPurpose::QuestObjective3, TravelDestinationPurpose::QuestObjective4 };

    auto scan = [&](PurposeDestinationMap const& map)
    {
        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT && objective < 4; ++objective)
        {
            auto const purposeIt = map.find(purposes[objective]);
            if (purposeIt == map.end())
                continue;
            for (auto const& [questKey, dests] : purposeIt->second)
            {
                if (questKey <= 0)
                    continue;
                Quest const* quest = sObjectMgr.GetQuestTemplate(uint32(questKey));
                if (!quest)
                    continue;
                for (TravelDestination* dest : dests)
                {
                    if (!dest)
                        continue;
                    int32 const entry = dest->GetEntry();
                    uint32 level = 0;
                    bool elite = false;
                    if (entry > 0)
                    {
                        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(uint32(entry)); // COMPILE_FIX_M3_20261025: instance call
                        if (!cInfo)
                            continue;
                        // Vendor of the objective item: no creature limit (as in IsPossible).
                        bool const vendor = (cInfo->NpcFlags & UNIT_NPC_FLAG_VENDOR) && quest->ReqItemId[objective];
                        // QUEST_SCRIPT_ITEM_SOURCE_20261108: script item source npc, same as a vendor.
                        bool const scriptSource = quest->ReqItemId[objective] &&
                            sPlayerbotAIConfig.QuestScriptItemSourceFor(uint32(entry), quest->ReqItemId[objective]);
                        if (!vendor && !scriptSource)
                        {
                            level = cInfo->MaxLevel;
                            elite = cInfo->Rank > CREATURE_ELITE_NORMAL;
                        }
                    }
                    ObjectiveFold& fold = folds[uint32(questKey)][objective];
                    fold.minLevel = quest_accept_level::FoldObjectiveMin(fold.minLevel, fold.seen, level);
                    fold.seen = true;
                    fold.allElite = fold.allElite && elite;
                }
            }
        }
    };

    scan(destinationMap);
    scan(organicOnlyDestinationMap);

    auto table = std::make_shared<std::unordered_map<uint32, QuestObjectiveLevel>>();
    uint32 limited = 0;
    for (auto const& [questId, objectives] : folds)
    {
        QuestObjectiveLevel row;
        for (ObjectiveFold const& fold : objectives)
        {
            if (!fold.seen)
                continue;
            row.hardestCreatureLevel = quest_accept_level::FoldQuestMax(row.hardestCreatureLevel, fold.minLevel);
            row.eliteOnly = row.eliteOnly || fold.allElite;
        }
        if (row.hardestCreatureLevel || row.eliteOnly)
        {
            (*table)[questId] = row;
            ++limited;
        }
    }

    std::atomic_store(&questObjectiveLevels, std::shared_ptr<const std::unordered_map<uint32, QuestObjectiveLevel>>(table));
    sLog.outString("QuestAcceptLevelM3: %u quests with objective creature level limits (organic pickup check).", limited);
}

uint32 TravelMgr::GetQuestObjectiveCreatureLevel(uint32 questId) const
{
    auto const table = std::atomic_load(&questObjectiveLevels);
    if (!table)
        return 0;
    auto const found = table->find(questId);
    return found == table->end() ? 0 : found->second.hardestCreatureLevel;
}

bool TravelMgr::IsOrganicPickupLevelBlocked(uint32 questId, uint32 botLevel, bool canFightElite) const
{
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest)
        return false;

    uint32 hardest = 0;
    bool eliteOnly = false;
    if (auto const table = std::atomic_load(&questObjectiveLevels))
    {
        auto const found = table->find(questId);
        if (found != table->end())
        {
            hardest = found->second.hardestCreatureLevel;
            eliteOnly = found->second.eliteOnly;
        }
    }

    if (!quest_accept_level::OrganicPickupAllowed(quest->GetQuestLevel(), hardest, botLevel))
        return true;

    // Same rule as the objective elite check: without "can fight elite" an
    // elite-only objective is never possible.
    return eliteOnly && !canFightElite;
}

bool TravelMgr::OrganicPickupBlockedForBot(Player* bot, uint32 questId)
{
    if (!bot || !questId || !bot->GetSession())
        return false;
    if (!sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
        return false;
    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai || ai->HasRealPlayerMaster())
        return false;
    // Already taken (incomplete or complete): stays workable, never refused here.
    if (bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE)
        return false;
    // QUEST_CHAIN_FIX_20261102: already rewarded is not a pick-up; the core
    // refuses it anyway, so it is not counted as a blocked (grey) pick-up.
    if (bot->GetQuestRewardStatus(questId))
        return false;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest)
        return false;
    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): no grey quest pick-up
    // (accept action, rpg giver trigger). Quests already in the log: above.
    if (sPlayerbotAIConfig.testbotLeveling.greySkip && testbot_leveling::AppliesTo(ai) && testbot_leveling::IsGreyQuestFor(bot, quest))
    {
        // CLASS_SPELL_GREY_PICKUP_20261121: the quest or a later quest in its
        // chain teaches a class spell this bot lacks. Ordinary greys stay
        // blocked. A real master already returned above. A full quest log
        // still fails CanTakeQuest. Quests already in the log returned above.
        if (!testbot_leveling::MissingClassSpellPickup(bot, quest))
        {
            testbot_leveling::Log(ai, testbot_leveling::LogKind::GreyPickupBlocked, quest->GetTitle(),
                "quest=" + std::to_string(questId) + ";qlvl=" + std::to_string(bot->GetQuestLevelForPlayer(quest)));
            return true;
        }
    }
    // Cheap level part first; the elite value only when the level part passes.
    if (sTravelMgr.IsOrganicPickupLevelBlocked(questId, bot->GetLevel(), true))
        return true;
    return sTravelMgr.IsOrganicPickupLevelBlocked(questId, bot->GetLevel(),
        ai->GetAiObjectContext()->GetValue<bool>("can fight elite")->Get());
}

// QUEST_SCRIPT_ITEM_SOURCE_20261108
bool TravelMgr::QuestItemSourceMissing(Quest const* quest, bool organic, Player* bot) const
{
    if (!quest || !sPlayerbotAIConfig.skipQuestsWithoutItemSource)
        return false;
    // Destinations are complete once the level table is published (end of
    // LoadQuestTravelTable); before that nothing is reported.
    if (!std::atomic_load(&questObjectiveLevels))
        return false;

    uint32 const questId = quest->GetQuestId();
    for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
    {
        uint32 const itemId = quest->ReqItemId[objective];
        uint32 const count = quest->ReqItemCount[objective];
        if (!itemId || !count)
            continue;

        TravelDestinationPurpose const purpose = TravelDestinationPurpose(1u << (objective + 1));
        bool const hasDestination = GetQuestDestinations(purpose, questId) ||
            (organic && GetOrganicOnlyQuestDestinations(purpose, questId));
        uint32 const carried = bot ? bot->GetItemCount(itemId, false) : 0;

        if (!quest_script_item::ObjectiveHasSource(count, carried, itemId == quest->GetSrcItemId(), hasDestination))
            return true;
    }
    return false;
}

bool TravelMgr::ItemSourceMissingForBot(Player* bot, uint32 questId)
{
    if (!bot || !questId || !bot->GetSession() || !sPlayerbotAIConfig.skipQuestsWithoutItemSource)
        return false;
    PlayerbotAI* ai = GetBotAI(bot);
    if (!ai || ai->HasRealPlayerMaster())
        return false;
    // Pick-up only: a quest in the log or already rewarded is never refused here.
    if (bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE || bot->GetQuestRewardStatus(questId))
        return false;
    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
    if (!quest)
        return false;
    bool const organic = sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());
    return sTravelMgr.QuestItemSourceMissing(quest, organic, bot);
}

// TEMPLATE_RANGE_C1_20261025
const DestinationList* TravelMgr::GetOrganicOnlyQuestDestinations(TravelDestinationPurpose purpose, uint32 questId) const
{
    auto const purposeIt = organicOnlyDestinationMap.find(purpose);
    if (purposeIt == organicOnlyDestinationMap.end())
        return nullptr;

    auto const questIt = purposeIt->second.find(int32(questId));
    if (questIt == purposeIt->second.end() || questIt->second.empty())
        return nullptr;

    return &questIt->second;
}

const DestinationList* TravelMgr::GetQuestDestinations(TravelDestinationPurpose purpose, uint32 questId) const
{
    auto const purposeIt = destinationMap.find(purpose);
    if (purposeIt == destinationMap.end())
        return nullptr;

    auto const questIt = purposeIt->second.find(int32(questId));
    if (questIt == purposeIt->second.end() || questIt->second.empty())
        return nullptr;

    return &questIt->second;
}

void TravelMgr::GetPartitionsLock(bool getLock)
{
    std::unique_lock<std::mutex> lock(sTravelMgr.getDestinationMutex);
    if (getLock)
    {
        sTravelMgr.getDestinationVar.wait(lock, [&] { return sTravelMgr.availableDestinationWorkers; });
        sTravelMgr.availableDestinationWorkers--;

        return;
    }
    
    sTravelMgr.availableDestinationWorkers++;
    sTravelMgr.getDestinationVar.notify_one();
}

// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2 (GroupTravelLevelGuard.h): the
// escape decision GetPartitions makes for its centre. Adoption calls this with
// the same centre, so both sides agree on "escape".
bool TravelMgr::IsEscapeSearch(const PlayerTravelInfo& info, const WorldPosition& center)
{
    return group_travel_guard::EscapeSearch(sTravelMgr.GetRouteDangerGrid(), info.GetRouteSafety(),
        sPlayerbotAIConfig.routeSafety, center.getMapId(), center.getX(), center.getY());
}

// GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: an adopted point (async search
// result, resumed objective, group copy) is judged with the search's own
// per-point predicates: IsLocationLevelValid at the group gate level, at the
// own level in an escape, plus the escape destination rule in an escape. The
// safe-node reachability of the search is not repeated here; the adopted
// route is judged by route planning with the same RouteSafety context.
bool TravelMgr::IsDestinationAdoptable(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, const WorldPosition& center, bool groupCopy)
{
    bool const escaping = IsEscapeSearch(info, center);
    route_safety::Context escapeContext = info.GetRouteSafety();
    escapeContext.escapeOnly = escaping;
    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P3: a group copy outside an
    // escape keeps the pre-P2 destination safety check (copier's snapshot).
    bool const copyDestinationSafe = escaping || !groupCopy ||
        group_travel_guard::CopyDestinationSafe(sTravelMgr.GetRouteDangerGrid(), info.GetRouteSafety(),
            sPlayerbotAIConfig.routeSafety, position.getMapId(), position.getX(), position.getY());
    return group_travel_guard::DestinationAdoptable(escaping,
        [&](bool useGroupGate) { return IsLocationLevelValid(position, info, purposeFlag, useGroupGate); },
        escaping && group_travel_guard::EscapeDestinationAllowed(sTravelMgr.GetRouteDangerGrid(), escapeContext,
            sPlayerbotAIConfig.routeSafety, center.getMapId(), position.getMapId(), position.getX(), position.getY()),
        groupCopy, copyDestinationSafe);
}

bool TravelMgr::IsLocationLevelValid(const WorldPosition& position, const PlayerTravelInfo& info, uint32 purposeFlag, bool useGroupGate)
{
    bool canFightElite = info.GetBoolValue("can fight elite");
    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119: areas are judged at the group
    // gate level (lowest group member on the map for an autonomous bot, own
    // level otherwise; own level in escape searches). The start zone lock and
    // the grind floor below stay on the bot's own level.
    // A friendly capital (trainers, vendors, inns, auction house) is judged at
    // the bot's own level: the group floor does not close a city that the bot
    // itself may visit. Only looked up when the group floor is lower.
    bool groupGate = group_travel_guard::GroupFloorLower(useGroupGate, info.GetLevel(), info.GetAreaGateLevel());
    if (groupGate && position.HasAreaFlag(AREA_FLAG_CAPITAL) && !position.isEnemyHomeZoneFor(info.GetTeam()))
        groupGate = false;
    uint32 const gateLevel = group_travel_guard::EffectiveLevel(info.GetLevel(), info.GetAreaGateLevel(), groupGate);
    int32 botLevel = (int32)gateLevel;

    if (position.getMapId() == 530 && gateLevel < 58) //Outland
        return false;

    if (position.getMapId() == 571 && gateLevel < 68) //Northrend
        return false;

    // START_ZONE_LOCK_20261018: an organic bot below the lock level gets no
    // point outside its racial start area, whatever the purpose (quest giver,
    // quest taker, objective, vendor, trainer, rpg, grind, gather, explore).
    // This is the one place every destination search goes through.
    if (uint8 const startZoneRace = info.GetStartZoneLockRace())
    {
        uint32 areaId = 0;
        if (!IsInStartArea(startZoneRace, info.GetStartZoneLockClass(), position, &areaId))
        {
            // Only points near enough for an area lookup are worth a line
            // (another map or far away: areaId 0, refused silently).
            if (areaId)
                LogStartZoneRefusal(info.GetBotGuid(), nullptr, info.GetLevel(), startZoneRace, "search", nullptr, purposeFlag, 0, position, areaId);
            return false;
        }
    }

    // Level guard, for every purpose and ahead of everything below: no point
    // in a place known to be clearly above the bot. It never fires on an
    // unknown level, so it also holds for quest hand-ins without bringing
    // back the "unresolved area counts as too high" fault described further
    // down, and it closes the gap the quest branch leaves for unresolved
    // areas. Quests a player told the bot to focus on stay the player's
    // call, as they do in the quest destinations' own level checks.
    if (!info.HasFocusQuest() && IsLocationClearlyTooHigh(position, gateLevel))
        return false;

    if (info.GetBoolValue("can fight boss"))
        botLevel += 5;
    else if (canFightElite)
        botLevel += 2;
    else if (!info.GetBoolValue("can fight equal"))
    {
        botLevel -= (int32)(2 + info.GetUint32Value("death count"));
    }

    if (botLevel < 1)
        botLevel = 1;

    // AREA_LEVEL_CACHE_FIX_20261030 (AreaLevelCache.h GateAreaLevel): was read
    // as uint32, so -1/-2 became 4294967295/4294967294 (refused) or, after the
    // dungeon +10, wrapped to 9/8. A negative level is "not known" and the
    // hostile spawn level there is used, as IsLocationClearlyTooHigh does.
    // 0 and real levels are unchanged. The quest branch below is unchanged.
    int32 const rawAreaLevel = position.getAreaLevel();
    uint32 areaLevel = area_level::GateAreaLevel(rawAreaLevel,
        rawAreaLevel < 0 ? sTravelMgr.GetMobLevel(position) : 0u, position.isOverworld(), canFightElite);

    // Quest givers and objectives are not grind targets. The normal level gate
    // below uses the bot's combat capability and death count; for quest travel
    // that can create a death spiral where each death makes even nearby quest
    // destinations less reachable. Pure quest destinations instead use the raw
    // bot level with a small area-level margin. Unknown area levels are allowed.
    uint32 const questPurposes =
        (uint32)TravelDestinationPurpose::QuestGiver |
        (uint32)TravelDestinationPurpose::QuestObjective1 |
        (uint32)TravelDestinationPurpose::QuestObjective2 |
        (uint32)TravelDestinationPurpose::QuestObjective3 |
        (uint32)TravelDestinationPurpose::QuestObjective4;

    if ((purposeFlag & questPurposes) &&
        !(purposeFlag & ~(questPurposes | (uint32)TravelDestinationPurpose::QuestTaker)))
    {
        int32 questAreaLevel = position.getAreaLevel();

        if (questAreaLevel > 0 && !position.isOverworld() && !canFightElite)
            questAreaLevel += 10;

        constexpr int32 questAreaLevelMargin = 5;

        if (questAreaLevel > 0 &&
            questAreaLevel > (int32)gateLevel + questAreaLevelMargin)
            return false;

        return true;
    }

    // Handing a quest in is not a difficulty decision. The bot has already done
    // the work; whether the giver happens to stand in a neighbourhood rated above
    // its level says nothing about whether it should walk back. And the gate was
    // firing for a reason that has nothing to do with level at all: getAreaFlag
    // returns 0 whenever the vmap for that spot is not loaded, which inside the
    // asynchronous destination search is most of the time, and an area level of 0
    // was read here as "too high for you". Measured on a live realm before the
    // fix: of 350 rejected quest-taker points, 299 had no resolvable area
    // whatsoever.
    //
    // Elite and dungeon turn-ins are still held back by
    // QuestRelationTravelDestination::IsPossible, which is where that belongs.
    if (!(purposeFlag & (uint32)TravelDestinationPurpose::QuestTaker))
    {
        // Skip points that are in a area that is too high level. Organic
        // TESTBOTs get the level guard margin here: without it a level 1 bot
        // has no valid non-quest destination at all (start areas are rated
        // 2-6), and its only remaining movement is rpg drift. Everyone else
        // keeps margin 0, the unchanged rule.
        uint32 const margin = info.IsOrganic() ? sPlayerbotAIConfig.travelLevelGuardMargin : 0;
        if (!IsNonQuestAreaLevelAllowed(areaLevel, botLevel, margin))
            return false;
    }

    // Grind-specific: don't grind in a zone whose overall level is at/below the bot's
    // own floor for acceptable mobs - mirrors the per-mob minLevel window already used
    // in GrindTravelDestination::IsPossible(), applied to the zone as a whole so a
    // starting zone's own top-tier mobs can't keep a wildly over-leveled bot latched
    // there with no reason to ever travel farther. Scoped to Grind only (not Rpg/Quest/
    // Gather/Explore) so vendor/quest-turn-in/gather trips to a bot's home zone are
    // unaffected.
    if (purposeFlag & (uint32)TravelDestinationPurpose::Grind)
    {
        int32 rawLevel = (int32)info.GetLevel();
        uint8 botPowerLevel = info.GetUint8Value("durability");
        float levelMod = botPowerLevel / 500.0f;
        float levelBoost = botPowerLevel / 50.0f;
        int32 grindMinLevel = std::max(rawLevel * (0.4f + levelMod), rawLevel - 12.0f + levelBoost);
        if ((int32)areaLevel <= grindMinLevel)
            return false;
    }

    return true;
}

PartitionedTravelList TravelMgr::GetPartitions(const WorldPosition& center, const std::vector<uint32>& distancePartitions, const PlayerTravelInfo& info, uint32 purposeFlag, const std::vector<int32>& entries, bool onlyPossible, float maxDistance) const
{
    sTravelMgr.GetPartitionsLock();
    // Return the native worker permit even if destination lookup/allocation throws.
    struct PartitionPermitRelease
    {
        ~PartitionPermitRelease() { sTravelMgr.GetPartitionsLock(false); }
    } permitRelease;

    PartitionedTravelList pointMap;
    bool const probe = QuestLevelingDiag::PartitionProbeArmed();
    DestinationList destinations = GetDestinations(info, purposeFlag, entries, onlyPossible, maxDistance);
    if (probe)
        QuestLevelingDiag::NoteDestinations(uint32(destinations.size())); // DRT_REQ_DIAG_20261127 (TEMP)

    // No points can survive an empty destination list. Keep the native
    // permit's RAII release, but avoid seed, danger and graph work.
    if (destinations.empty())
        return pointMap;

    unsigned seed = GetStableTravelSelectionSeed(info.GetIdentitySeed(), purposeFlag,
        center.getMapId(), center.getX(), center.getY());
    std::shuffle(destinations.begin(), destinations.end(), std::default_random_engine(seed));

    // TEMPORARY counters. Quest takers are offered to a bot and nothing comes
    // back: 79 destinations across ten bots in 42 minutes produced two journeys,
    // and every failure ended with an empty list. Four things here can discard a
    // destination and from outside they are indistinguishable. Remove once the
    // answer is in.
    uint32 probeTotal = destinations.size(), probeNoPartition = 0, probeNoPoint = 0;
    uint32 probeRejectLevel = 0, probeRejectDistance = 0, probeFarthest = 0;

    // R3: autonomous bots select destinations they can reach over safe
    // links. One graph walk per search (read-only graph and danger). Empty
    // set = no travel node near the bot: then nothing is filtered here (the
    // route itself is still judged in getRoute / the walk fallback).
    route_safety::Context routeSafety = info.GetRouteSafety();
    // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: one escape decision for
    // search and adoption (IsEscapeSearch / IsDestinationAdoptable).
    bool const escaping = IsEscapeSearch(info, center);
    routeSafety.escapeOnly = escaping;
    std::unordered_set<TravelNode*> safeNodes;
    if (routeSafety.active)
        safeNodes = sTravelNodeMap.safeReachable(center, routeSafety, info.GetKnownTaxi(), info.GetMoney());
    uint32 rejectedUnsafe = 0;
    auto safeDestination = [&](WorldPosition const& position) -> bool
    {
        if (escaping)
        {
            // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119_P2: shared with adoption.
            if (!group_travel_guard::EscapeDestinationAllowed(routeDangerGrid, routeSafety, sPlayerbotAIConfig.routeSafety,
                    center.getMapId(), position.getMapId(), position.getX(), position.getY()))
                return false;
            if (safeNodes.empty())
                return routeDangerGrid.AllowsWalk(center.getMapId(), 2, [&](size_t i)
                {
                    return i ? std::make_pair(position.getX(), position.getY()) : std::make_pair(center.getX(), center.getY());
                }, routeSafety, sPlayerbotAIConfig.routeSafety);
        }
        if (safeNodes.empty())
            return true;
        float const range = sPlayerbotAIConfig.routeSafety.destinationNodeRange;
        float dist = range;
        TravelNode* node = sTravelNodeMap.nearestIndexedNode(position, range, &dist);
        if (!node)
            // No travel node near the destination: only a short walk on the
            // bot's own map, which the walk fallback judges like a link.
            return position.getMapId() == center.getMapId() && position.distance(center) <= range;
        if (!escaping && safeNodes.count(node))
            return true;
        // A second near node (other side of a river or cliff) may be the safe one.
        return sTravelNodeMap.hasReachableNodeNear(position, std::min(range, dist + 150.0f), safeNodes,
            escaping ? &routeSafety : nullptr);
    };

    // EARLY_TESTBOT_UNBLOCK_20261022 (IsLegacyStartZoneBoxPoint).
    bool const applyLegacyStartZoneBox = !info.IsOrganic();
    bool const hasExhaustedCreaturePoints = info.HasExhaustedCreaturePoints();

    // Additional level/safety alternatives share one budget across this search.
    uint32 alternativePointsLeft = 64;
    uint32 alternativeOriginsLeft = 8;

    for (auto& dest : destinations)
    {
        TravelPoint point(dest, sTravelMgr.nullWorldPosition, 0.0f);

        std::pair<uint32, std::vector<WorldPosition*>> pointRange = dest->GetClosestPartition(center, distancePartitions);

        if (!pointRange.first)
        {
            probeNoPartition++;
            if (probe)
                QuestLevelingDiag::NoteNoPartition();
            continue;
        }

        MANGOS_ASSERT(pointRange.second.size());
        std::vector<WorldPosition*> points = pointRange.second;
        unsigned const pointSeed = MixTravelRouteSeed(seed ^
            static_cast<uint32>(dest->GetEntry()));
        std::shuffle(points.begin(), points.end(), std::default_random_engine(pointSeed));

        // QUEST_GO_TRAVEL_20261021: the worker only reads the snapshot taken on
        // the map thread. A down object in the nearest band does not hide a
        // ready object farther along the same destination.
        bool kept = false;
        bool sawDown = false;
        bool rejectedNearest = false;
        uint32 keptPartition = pointRange.first;
        bool const checkCreaturePoints = hasExhaustedCreaturePoints && dest->GetEntry() > 0 &&
            dynamic_cast<QuestObjectiveTravelDestination const*>(dest);
        WorldPosition* exhausted = nullptr;
        uint32 exhaustedPartition = 0;
        creature_work::PointRank exhaustedRank{};
        WorldPosition* nearestFresh = nullptr;
        uint32 nearestFreshPartition = 0;
        creature_work::PointRank nearestFreshRank{};
        auto consider = [&](WorldPosition* position, bool nearestBand)
        {
            // EARLY_TESTBOT_UNBLOCK_20261022: the old load-time box, now per
            // search and only for non-organic bots. Handled like a down
            // object, so a destination whose nearest band lies in the box is
            // still offered with its first point outside it, as before.
            if (applyLegacyStartZoneBox && IsLegacyStartZoneBoxPoint(dest, *position))
            {
                sawDown = true;
                return;
            }

            // GROUP_FOLLOWER_TRAVEL_GUARD_FIX_20261119: an escape search keeps
            // the bot's own level (danger escape unchanged).
            if (!IsLocationLevelValid(*position, info, purposeFlag, !escaping))
            {
                rejectedNearest |= nearestBand;
                probeRejectLevel++;
                if (probe)
                    QuestLevelingDiag::NoteLevel(position, position->distance(center));
                return;
            }

            // TRAVEL_GRAPH_REPAIR_20261031 (R3)
            if (!safeDestination(*position))
            {
                rejectedNearest |= nearestBand;
                rejectedUnsafe++;
                if (probe)
                    QuestLevelingDiag::NoteUnsafe(); // DRT_REQ_DIAG_20261127 (TEMP)
                return;
            }

            float distance = position->distance(center);

            if (distance > maxDistance)
            {
                probeRejectDistance++;
                if (distance > probeFarthest)
                    probeFarthest = uint32(distance);
                if (probe)
                    QuestLevelingDiag::NoteDistance(position, distance);
                return;
            }

            if (!QuestGameObjectPointReady(position, dest->GetEntry(), static_cast<uint32>(dest->GetPurpose()), nullptr))
            {
                sawDown = true;
                return;
            }

            uint32 candidatePartition = pointRange.first;
            if (!nearestBand)
            {
                // Same squared band key GetClosestPartition stores. uint32
                // overflow matches that function for the largest bands.
                uint32 key = 0;
                uint32 last = 0;
                float const sq = distance * distance;
                for (uint32 const partition : distancePartitions)
                {
                    uint32 const sqPartition = partition * partition;
                    if (sq < float(sqPartition) && sq >= float(last))
                    {
                        key = sqPartition;
                        break;
                    }
                    last = sqPartition;
                }
                if (!key)
                    return;
                if (kept && distance >= std::get<2>(point))
                {
                    if (!exhausted || distance > std::get<2>(point))
                        return;
                }
                candidatePartition = key;
            }

            if (checkCreaturePoints && position->getMapId() == info.GetPosition().getMapId())
            {
                auto const spawn = CreatureWorkPoint(dest, position);
                creature_work::PointRank const rank{info.ExhaustedCreaturePointAge(spawn), distance,
                    creature_work::Tie(spawn.spawn, info.GetBotGuid())};
                if (rank.exhaustedAge)
                {
                    if (!exhausted || creature_work::Prefer(rank, exhaustedRank))
                    {
                        exhausted = position;
                        exhaustedRank = rank;
                        exhaustedPartition = candidatePartition;
                    }
                    return;
                }
                if (!nearestFresh || creature_work::Prefer(rank, nearestFreshRank))
                {
                    nearestFresh = position;
                    nearestFreshRank = rank;
                    nearestFreshPartition = candidatePartition;
                }
            }

            keptPartition = candidatePartition;
            point = TravelPoint(dest, position, distance);
            kept = true;
            if (probe)
                QuestLevelingDiag::NoteKept(position, distance);
        };

        for (auto& position : points)
            consider(position, true);

        if (!kept && (sawDown || exhausted))
        {
            for (WorldPosition* position : dest->GetPoints())
                consider(position, false);
        }
        else if (!kept && rejectedNearest && alternativePointsLeft && alternativeOriginsLeft && maxDistance > 0.0f)
        {
            // Reuse the indexed visitor and the ordinary alternative filters;
            // never materialize every spawn for this new rejection path.
            uint32 destinationPointsLeft = 16;
            uint32 destinationOriginsLeft = 4;
            auto visitOrigin = [&](WorldPosition const& origin, float distanceToOrigin)
            {
                if (!alternativePointsLeft || !destinationPointsLeft || !alternativeOriginsLeft || !destinationOriginsLeft)
                    return;
                --alternativeOriginsLeft;
                --destinationOriginsLeft;
                float const radius = maxDistance - distanceToOrigin;
                if (radius < 0.0f)
                    return;
                dest->VisitMapPointsWhile(origin, radius * radius, [&](WorldPosition* position)
                {
                    --alternativePointsLeft;
                    --destinationPointsLeft;
                    consider(position, false);
                    return alternativePointsLeft && destinationPointsLeft;
                });
            };

            // The nearest partition belongs to one destination map. On a
            // different map, query around its real transfer arrivals, not the
            // bot's unrelated x/y (TRANSIT_MAP_PARTITION_20261126).
            uint32 const destinationMap = points.front()->getMapId();
            if (destinationMap == center.getMapId())
                visitOrigin(center, 0.0f);
            else if (auto const transfers = mapTransfersMap.find({center.getMapId(), destinationMap}); transfers != mapTransfersMap.end())
                for (MapTransfer const& transfer : transfers->second)
                {
                    if (!alternativePointsLeft || !destinationPointsLeft || !alternativeOriginsLeft || !destinationOriginsLeft)
                        break;
                    WorldPosition const arrival = transfer.GetPointTo();
                    visitOrigin(arrival, std::sqrt(transfer.sqDist(center, arrival)));
                }
        }

        if (exhausted && kept && nearestFresh)
        {
            // A fresh alternate outranks any recently exhausted point.
            // Keep the ordinary shuffled choice for unaffected destinations.
            point = TravelPoint(dest, nearestFresh, nearestFreshRank.distance);
            keptPartition = nearestFreshPartition;
        }
        else if (!kept && exhausted)
        {
            point = TravelPoint(dest, exhausted, exhaustedRank.distance);
            keptPartition = exhaustedPartition;
            kept = true;
        }

        if (kept)
            pointMap[keptPartition].push_back(point);
        else
            probeNoPoint++;
    }

    if (pointMap.empty() && probeTotal && (purposeFlag & (uint32)TravelDestinationPurpose::QuestTaker))
        Log::Instance().out(LOG_BOT_DIAG, "PARTPROBE: level %u, %u taker destinations, none survived - %u had no partition, %u no usable point; points rejected: %u by level, %u by distance (max allowed %.0f, farthest seen %u)",
            info.GetLevel(), probeTotal, probeNoPartition, probeNoPoint,
            probeRejectLevel, probeRejectDistance, maxDistance, probeFarthest);

    if (rejectedUnsafe) // TRAVEL_GRAPH_REPAIR_20261031 (R5)
        TravelNodeMap::noteRouteSafety("destination_filtered");

    return pointMap;
}

void TravelMgr::ShuffleTravelPoints(std::vector<TravelPoint>&points)
{
    unsigned seed = std::chrono::system_clock::now().time_since_epoch().count();
    std::shuffle(points.begin(), points.end(), std::default_random_engine(seed));
    /*
    std::vector<uint32> weights;
    std::transform(points.begin(), points.end(), std::back_inserter(weights), [](TravelPoint point) { return 200000 / (1 + std::get<2>(point)); });

    //If any weight is 0 add 1 to all weights.
    for (auto& w : weights)
    {
        if (w > 0)
            continue;

        std::for_each(weights.begin(), weights.end(), [](uint32& d) { d += 1; });
        break;
    }

    std::mt19937 gen(time(0));

    WeightedShuffle(points.begin(), points.end(), weights.begin(), weights.end(), gen);
    */
}

void TravelMgr::SetNullTravelTarget(TravelTarget* target) const
{
    if (target)
    {
        target->SetTarget(nullTravelDestination, nullWorldPosition);
        target->SetStatus(TravelStatus::TRAVEL_STATUS_NONE);
    }
}

void TravelMgr::SetNullTravelTarget(Player* player) const
{
    if (!player)
        return;

    if (!GetBotAI(player))
        return;

    TravelTarget* target = GetBotAI(player)->GetAiObjectContext()->GetValue<TravelTarget*>("travel target")->Get();

    SetNullTravelTarget(target);
}

void TravelMgr::AddMapTransfer(WorldPosition start, WorldPosition end, float portalDistance, bool makeShortcuts)
{
    uint32 sMap = start.getMapId();
    uint32 eMap = end.getMapId();

    if (sMap == eMap)
        return;
    
    //Calculate shortcuts.
    if(makeShortcuts)
        for (auto& mapTransfers : mapTransfersMap)
        {
            uint32 sMapt = mapTransfers.first.first;
            uint32 eMapt = mapTransfers.first.second;

            for (auto& mapTransfer : mapTransfers.second)
            {
                if (eMapt == sMap && sMapt != eMap) // [S1 >MT> E1 -> S2] >THIS> E2
                {
                    float newDistToEnd = MapTransDistance(mapTransfer.GetPointFrom(), start) + portalDistance;
                    if (MapTransDistance(mapTransfer.GetPointFrom(), end) > newDistToEnd)
                        AddMapTransfer(mapTransfer.GetPointFrom(), end, newDistToEnd, false);
                }

                if (sMapt == eMap && eMapt != sMap) // S1 >THIS> [E1 -> S2 >MT> E2]
                {
                    float newDistToEnd = portalDistance + MapTransDistance(end, mapTransfer.GetPointTo());
                    if (MapTransDistance(start, mapTransfer.GetPointTo()) > newDistToEnd)
                        AddMapTransfer(start, mapTransfer.GetPointTo(), newDistToEnd, false);
                }
            }
        }

    //Add actual transfer.
    auto mapTransfers = mapTransfersMap.find(std::make_pair(start.getMapId(), end.getMapId()));
    
    if (mapTransfers == mapTransfersMap.end())
        mapTransfersMap.insert({ { sMap, eMap }, {MapTransfer(start, end, portalDistance)} });
    else
        mapTransfers->second.push_back(MapTransfer(start, end, portalDistance));        
};

void TravelMgr::LoadMapTransfers()
{
    for (auto& startNode : sTravelNodeMap.getNodes())
    {
        for (auto& [endNode, path] : *startNode->getLinks())
        {
            AddMapTransfer(*startNode->getPosition(), *endNode->getPosition(), path->getDistance());
        }
    }
}

std::vector<std::pair<WorldPosition, float>> TravelMgr::sqMapTransDistances(const WorldPosition& start, uint32 endMapId) const
{
    uint32 startMapId = start.getMapId();
    if (startMapId == endMapId)
        return { { start, 0.0f } };

    auto mapTransfers = mapTransfersMap.find({ startMapId, endMapId });   

    if (mapTransfers == mapTransfersMap.end())
        return {};

    std::vector<std::pair<WorldPosition, float>> retPortals;

    for (auto& mapTrans : mapTransfers->second)
    {
        WorldPosition portalOnEndMap = mapTrans.GetPointTo();

        float sqDist = mapTrans.sqDist(start, portalOnEndMap);

        retPortals.push_back(std::make_pair(portalOnEndMap, sqDist));
    }

    return retPortals;
}

float TravelMgr::MapTransDistance(const WorldPosition& start, const WorldPosition& end, bool toMap) const
{
    //These are the portals on the end map that start can reach.
    std::vector<std::pair<WorldPosition, float>> portals = sqMapTransDistances(start, end.getMapId());

    if (portals.empty())
        return FLT_MAX;

    float minsqDist = FLT_MAX;

    for (auto& [portal, sqDistanceFromStartToPortal] : portals)
    {
        // QUEST_SELECTION_FIX_20261018: (a + b)^2, not a^2 + b^2.
        float sqDist = quest_travel_selection::RouteSqDistance(sqDistanceFromStartToPortal, 0.0f, portal.sqDistance2d(end));
        if (sqDist < minsqDist)
            minsqDist = sqDist;
    }

    return sqrt(minsqDist);
}
