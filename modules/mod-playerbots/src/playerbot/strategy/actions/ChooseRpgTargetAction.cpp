
#include "playerbot/playerbot.h"
#include "playerbot/FacilityVisit.h" // FACILITY_VISIT_20261030
#include "playerbot/BotDiagnostics.h"
#include "ChooseRpgTargetAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/values/PossibleRpgTargetsValue.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/strategy/values/BudgetValues.h"
#include "GuildCreateActions.h"
#include "RpgSubActions.h"
#include "playerbot/strategy/values/ItemUsageValue.h"
#include "playerbot/strategy/values/PositionValue.h"
#include "playerbot/strategy/values/TravelValues.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/strategy/generic/RpgStrategy.h"
#include "playerbot/RpgRepeatGuard.h" // RPG_REPEAT_GUARD_20261122
#include <iomanip>
#include <memory>
#include <typeinfo>

using namespace ai;

std::unordered_map<ObjectGuid, uint32> ChooseRpgTargetAction::GetTargetCounts(std::list<ObjectGuid> const& nearGuids)
{
    std::unordered_map<ObjectGuid, uint32> counts;
    if (ai->HasRealPlayerMaster())
        return counts;

    for (auto& i : nearGuids)
    {
        Player* player = sObjectMgr.GetPlayer(i);

        if (!player)
            continue;

        if (!ai->IsSafe(player))
            continue;

        PlayerbotAI* otherAI = GetBotAI(player);

        if (!otherAI)
            continue;

        if (!otherAI->AllowActivity(GRIND_ACTIVITY))
            continue;

        GuidPosition target = PAI_VALUE(GuidPosition, "rpg target");
        if (target)
            ++counts[target];
    }

    return counts;
}

// RPG_TARGET_REUSE_20261114: one selection owns the audited fixed node lists.
// Resolve enabled strategies, triggers and actions live for each candidate.
struct ChooseRpgTargetAction::CandidateDefinitions
{
    struct TriggerNodes
    {
        TriggerNodes() = default;
        TriggerNodes(const TriggerNodes&) = delete;
        TriggerNodes& operator=(const TriggerNodes&) = delete;

        ~TriggerNodes()
        {
            for (TriggerNode* node : nodes)
                delete node;
        }

        std::list<TriggerNode*> nodes;
    };

    const std::list<TriggerNode*>& GetTriggers(Strategy& strategy, TriggerNodes& dynamicNodes)
    {
        // Exact types: module overrides and state-dependent strategies such
        // as RpgCraftStrategy keep their per-candidate InitTriggers call.
        auto const& type = typeid(strategy);
        bool const fixed = type == typeid(RpgStrategy) || type == typeid(RpgQuestStrategy) ||
            type == typeid(RpgVendorStrategy) || type == typeid(RpgExploreStrategy) ||
            type == typeid(RpgMaintenanceStrategy) || type == typeid(RpgGuildStrategy) ||
            type == typeid(RpgBgStrategy) || type == typeid(RpgPlayerStrategy);
        if (!fixed)
        {
            strategy.InitTriggers(dynamicNodes.nodes, BotState::BOT_STATE_NON_COMBAT);
            return dynamicNodes.nodes;
        }

        auto [entry, inserted] = fixedNodes.try_emplace(&strategy);
        if (inserted)
            strategy.InitTriggers(entry->second.nodes, BotState::BOT_STATE_NON_COMBAT);
        return entry->second.nodes;
    }

    std::set<std::string> strategies;
    bool namesLoaded = false;
    std::map<Strategy*, TriggerNodes> fixedNodes;
};


// FACILITY_VISIT_20261030: also remember why the travel target npc of a facility WORK was skipped.
#define SkipRpgTarget(reason){ if(debug) debugTargets[guidP] = reason; if (facilityWork && travelEntryAbs && guidP.GetEntry() == travelEntryAbs) facilitySkip = reason; continue;}

std::unordered_map<ObjectGuid, float> ChooseRpgTargetAction::GetTargets(Player* requester, bool debug)
{
    TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
    focusQuestTravelList focusList = AI_VALUE(focusQuestTravelList, "focus travel target");

    GuidPosition masterRpgTarget;
    if (requester && ai->IsSafe(requester) && GetBotAI(requester))
    {
        Player* player = requester;
        masterRpgTarget = PAI_VALUE(GuidPosition, "rpg target");
    }

    std::unordered_map<ObjectGuid, float> targets;
    std::vector<ObjectGuid> targetList;
    CandidateDefinitions definitions;

    // FACILITY_VISIT_20261030 (FacilityVisit.h): this bot reached its own
    // trainer / auctioneer / mailbox / vendor / repair npc (WORK). Not for the
    // debug listing.
    facilityFocusGuid = ObjectGuid();
    bool const facilityWork = !debug && travelTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK &&
        travelTarget->FacilityKind() != facility_visit::Kind::None;
    bool const facilityFocus = facilityWork && travelTarget->FacilityFocusApplies();
    uint32 const travelEntryAbs = travelTarget->GetEntry() ? (uint32)std::abs(travelTarget->GetEntry()) : 0;
    std::string facilitySkip;
    ObjectGuid facilitySeenGuid;
    float facilitySeenRelevance = 0.0f;

    //Gather all nearby npc's (+some creatures), game objects and players.
    std::list<ObjectGuid> possibleTargets = AI_VALUE(std::list<ObjectGuid>, "possible rpg targets");
    std::list<ObjectGuid> possibleObjects = bot->GetMap()->IsDungeon() ? AI_VALUE(std::list<ObjectGuid>, "nearest game objects") : AI_VALUE(std::list<ObjectGuid>, "nearest game objects no los");
    std::list<ObjectGuid> possiblePlayers = AI_VALUE(std::list<ObjectGuid>, "nearest friendly players");
    // Count once before sampling players. The old per-target scan disabled
    // crowd avoidance altogether at 200 neighbors, where it is needed most.
    auto targetCounts = GetTargetCounts(possiblePlayers);

    //List of targets that we rpg'ed with before and should be ignored.
    std::set<ObjectGuid>& ignoreList = AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target");

    //Add all targets with an initial priority of 0.
    for (auto target : possibleTargets)
        targets[target] = -1.0f;

    for (auto target : possibleObjects)
        targets[target] = -1.0f;

    //Add up to 5 random players.
    for (uint32 i = 0; i < 5 && possiblePlayers.size(); i++)
    {
        auto p = possiblePlayers.begin();
        std::advance(p, urand(0, possiblePlayers.size() - 1));
        if (ignoreList.find(*p) != ignoreList.end())
            continue;

        targets[*p] = -1.0f;
        possiblePlayers.erase(p);
    }

    if (targets.empty())
        return targets;

    uint32 ignored = 0;

    //1 in 10 chance to skip the ignore list. Otherwise remove targets that should be ignored.
    if (urand(0, 9))
    {
        for (auto target : ignoreList)
        {
            targets.erase(target);
            ignored++;
        }
    }

    if (debug || ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
    {
        std::ostringstream out;
        out << "Rpg: found ";
        out << std::to_string(possibleTargets.size()) + " targets,";
        out << std::to_string(possibleObjects.size()) + " objects,";
        out << std::to_string(possiblePlayers.size()) + " players.";
        out << " Of which " + std::to_string(ignored) + " are ignored.";
        ai->TellPlayerNoFacing(requester, out);
    }

    // Candidate scoring temporarily bypasses proximity, not the subsequent AI tick.
    std::string previousRpgAction = AI_VALUE(std::string, "next rpg action");
    //Force RpgTrigger to be active even if we aren't currently close to the rpg target.
    SET_AI_VALUE(std::string, "next rpg action", this->getName());

    bool hasGoodRelevance = false;
    rgpActionReason.clear();

    //Shuffle the target list to randomly process it each time.
    for (auto& target : targets)
        targetList.push_back(target.first);

    std::shuffle(targetList.begin(), targetList.end(), *GetRandomGenerator());

    //Only check up to 50 targets. Selfbots and bots with a real master can check more.
    uint16 checked = 0, sametarget = 0, maxCheck = 50;
    bool crowdedTravelTargetNoted = false; // TRAVEL_WORK_RECOVERY_20261018 (F6): once per evaluation
    if (ai->HasRealPlayerMaster())
        maxCheck = 500;

    std::unordered_map<ObjectGuid, std::string> debugTargets;

    // Organic TESTBOTs without a real player master: no rpg target in a place
    // the travel level guard calls clearly too high. Rpg has no anchor of its
    // own (free move range is 0 without a follow target), so every next
    // target is picked around wherever the previous one left the bot; a
    // level 1 bot walked from Northshire into Stormwind that way, one npc at
    // a time. The current travel target stays exempt, so a trip the travel
    // gates already approved (a class trainer, a quest giver) is finished.
    bool const organicLevelGuard = !ai->HasRealPlayerMaster() && bot->GetSession() &&
        sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId());

    // QUEST_RPG_FOCUS_R6_20261024 (OrganicQuestCycle.h): an organic bot in WORK
    // at its own kill/collect objective (TravelTarget::IsOrganicOwnObjective:
    // no group copy, not forced, no real master) skips side rpg targets.
    bool const organicObjectiveWork = organicLevelGuard &&
        travelTarget->GetStatus() == TravelStatus::TRAVEL_STATUS_WORK && travelTarget->IsOrganicOwnObjective();

    // TRAVEL_PROGRESS_20261122: at its own quest taker (WORK, not forced, no
    // group copy, no real master) a bot keeps to the taker: side rpg targets
    // (vendors, guards, idle npcs) walked it out of range until the range
    // guard's retries were spent and the WORK timed out as failed. Quest
    // steps and real needs stay candidates, the travel target always.
    bool const ownTakerWork = travelTarget->IsOwnQuestTakerWork();

    // START_ZONE_LOCK_20261018 (StartZoneLock.h): below the lock level an
    // organic bot picks no rpg target outside its start area, the travel
    // target included (one outside is dropped by TravelTarget::CheckStatus).
    uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot);

    // RPG_REPEAT_GUARD_20261122 (RpgRepeatGuard.h): targets left after an idle
    // visit; no lookup at all while the memory is empty or the guard is off.
    rpg_repeat::RecentTargets const& recentTargets = AI_VALUE(rpg_repeat::RecentTargets&, "rpg recent targets");
    bool const revisitGuard = sPlayerbotAIConfig.rpgRevisitDelay && !recentTargets.entries.empty();
    uint32 const revisitNow = uint32(time(nullptr));

    // UNREACHABLE_DEST_MEMORY_20261127: one emptiness check per evaluation.
    uint32 const unreachableNow = WorldTimer::getMSTime();
    bool const unreachableEmpty = ai->GetUnreachableMemory().Empty(unreachableNow);

    for (auto& guid : targetList)
    {
        GuidPosition guidP(guid, bot->GetMapId(), bot->GetInstanceId());        

        if (!guidP)
            SkipRpgTarget("not found on map/instance.");

        // UNREACHABLE_DEST_MEMORY_20261127: the bot's own movement recently
        // ended in a dead end towards this target. Also the travel target and
        // also past the ignore list's 1-in-10 bypass.
        if (!unreachableEmpty && ai->GetUnreachableMemory().IsUnreachable(guidP.getMapId(), guidP.getX(), guidP.getY(), guidP.getZ(), unreachableNow))
            SkipRpgTarget("Recently proven unreachable.");

        // Never approach Mysterious Stranger NPCs — they offer challenge quests bots must not take.
        if (guidP.IsCreature())
        {
            static const uint32 ignoredRpgNpcEntries[] = { 81030, 62609 }; // Mysterious Stranger variants
            bool isIgnoredNpc = false;
            for (uint32 entry : ignoredRpgNpcEntries)
                if ((uint32)guidP.GetEntry() == entry)
                    isIgnoredNpc = true;
            if (isIgnoredNpc)
                SkipRpgTarget("NPC is a challenge-quest giver that bots must ignore.");
        }

        bool isTravelTarget = (travelTarget->GetEntry() != 0 &&
                               (uint32)std::abs(travelTarget->GetEntry()) == guidP.GetEntry());

        //Stop to save peformance.
        if (checked >= maxCheck && !isTravelTarget)
            continue;

        //Check if we are allowed to move to this position. This is based on movement strategies follow, free, guard, stay. Bots are limited to finding targets near the center of those movement strategies.
        //For bots with real players they are also slightly limited in range unless the player stands still for a while. See free move values.
        if (guidP.GetWorldObject(bot->GetInstanceId()) && !CanFreeMoveValue::CanFreeMoveTo(ai, guidP))
            SkipRpgTarget("Can not free move to.");

        if (organicLevelGuard && !isTravelTarget && TravelMgr::IsLocationClearlyTooHigh(guidP, bot->GetLevel()))
            SkipRpgTarget("Area is clearly too high for an organic bot.");

        if (startZoneRace)
        {
            uint32 startZoneArea = 0;
            if (!TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), guidP, &startZoneArea))
            {
                TravelMgr::LogStartZoneRefusal(bot->GetGUIDLow(), bot->GetName(), bot->GetLevel(), startZoneRace, "rpg",
                    nullptr, 0, int32(guidP.GetEntry()), guidP, startZoneArea);
                SkipRpgTarget("Outside my start area (start zone lock).");
            }
        }

        if (guidP.IsGameObject())
        {
            //Ignore game objects that are not spawned or being used by others.
            GameObject* go = guidP.GetGameObject(bot->GetInstanceId());
            if (!go || !sServerFacade.isSpawned(go)
                || go->IsInUse()
                || go->GetGoState() != GO_STATE_READY)
                SkipRpgTarget("Go is not spawned, ready or is in use.");

            //Ignore objects that are too high or low compared to the bot.
            if (fabs(go->GetPositionZ() - bot->GetPositionZ()) > 20.f)
                SkipRpgTarget("Go is too high/low compared to bot.");

            // Never pick an environmental-damage trap (e.g. a "Campfire" GO that also deals
            // fire damage) as an RPG destination - reactive avoidance alone can't fully
            // protect a bot when its actual goal is to walk up to and "use" this exact object
            // (RpgUseTrigger treats GAMEOBJECT_TYPE_TRAP as usable, RpgTriggers.cpp:578),
            // which sends it straight into the real damage radius on arrival regardless of
            // how tight the reactive flee radius is.
            if (sServerFacade.IsEnvironmentalDamageTrap(go))
                SkipRpgTarget("Go is an environmental-damage trap, not a real RPG destination.");
        }
        else if (guidP.IsPlayer())
        {
            Player* player = guidP.GetPlayer();

            //Ignore players that can not be found.
            if (!player)
                SkipRpgTarget("Can not find player.");

            //Ignore yourself.
            if (player == bot)
                SkipRpgTarget("Player is bot.");

            if (!ai->IsSafe(player))
                SkipRpgTarget("Player is not safe.");

            if (GetBotAI(player))
            {
                GuidPosition guidPP = PAI_VALUE(GuidPosition, "rpg target");

                //Ignore bots that are rpg'ing with another player. This is to prevent two bots rpg-ing with eachother.
                if (guidPP.IsPlayer())
                    SkipRpgTarget("Player has bot as rpg target.");

                //Leaders are not allowed to rpg with groupmembers to prevent follow from making members run away.
                if (bot->GetGroup() && player->GetGroup() == bot->GetGroup() && bot->GetGroup()->IsLeader(bot->GetObjectGuid()))
                    SkipRpgTarget("Player is group member and I am leader of same group.");
            }
        }

        // Keep the native crowd limit without rescanning neighbors per candidate.
        // TRAVEL_WORK_RECOVERY_20261018 (F6): the bot's own travel target is
        // only skipped above a fixed limit (TravelWorkRecovery.h). When it is,
        // and the bot is working there, WORK ends as failed (cooldown and a
        // temporary skip of that destination) instead of waiting it out.
        auto occupancy = targetCounts.find(guidP);
        bool crowded = occupancy != targetCounts.end() &&
            travel_work_recovery::SkipCrowdedRpgTarget(occupancy->second, isTravelTarget, urand(5, 15));

        // EARLY_TESTBOT_UNBLOCK_20261022: handing in a finished quest goes
        // before the crowd limit, for organic TESTBOTs (organicLevelGuard:
        // organic account, no real player master). A hand-in is one short
        // interaction; at a start-zone quest hub with hundreds of TESTBOTs
        // the 5-15 limit kept skipping the only npc that takes the quest
        // (41188 at Commander Anarileth). Everything else, the hand-in
        // itself included (RpgEndQuestTrigger, core CanRewardQuest), is
        // unchanged. Only evaluated for a candidate that is crowded.
        if (crowded && organicLevelGuard && (guidP.IsCreature() || guidP.IsGameObject()))
        {
            int32 const questEntry = guidP.IsCreature() ? int32(guidP.GetEntry()) : -int32(guidP.GetEntry());
            if (AI_VALUE2(bool, "can turn in quest npc", questEntry))
            {
                crowded = false;
                TravelMgr::LogEarlyQuestDiag(bot, "rpg_turnin_crowd_bypass", 0, questEntry, occupancy->second);
            }
        }

        if (crowded)
        {
            sametarget++;
            if (isTravelTarget && !debug && !crowdedTravelTargetNoted)
            {
                crowdedTravelTargetNoted = true;
                travelTarget->NoteWorkCrowded();
            }
            SkipRpgTarget("Too many bots are rpging with this npc.");
        }

        //For all rpg actions that are triggered/possible for this target get the highest relevance.
        float relevance = getMaxRelevance(guidP, definitions);

        // QUEST_RPG_FOCUS_R6_20261024: during own objective WORK only the travel
        // target, a quest step or a real need (RpgSubActions.h names) stays a
        // candidate. Uses the reason getMaxRelevance just set: no extra lookup.
        if (organicObjectiveWork && !isTravelTarget)
        {
            std::string const& why = rgpActionReason[guidP];
            bool const questOrNeed = why == "starting a quest at" || why == "handing in a quest at" ||
                why == "using an item on" || why == "repairing at" || why == "selling items to";
            if (!organic_quest::RpgTargetAllowedInObjectiveWork(true, false, questOrNeed))
            {
                checked++; // still counts toward maxCheck: no longer scan
                SkipRpgTarget("Working on my own quest objective (organic).");
            }
        }

        if (ownTakerWork && !isTravelTarget)
        {
            std::string const& why = rgpActionReason[guidP];
            bool const questOrNeed = why == "starting a quest at" || why == "handing in a quest at" ||
                why == "using an item on" || why == "repairing at" || why == "selling items to";
            if (!questOrNeed)
            {
                checked++;
                SkipRpgTarget("At my own quest taker.");
            }
        }

        // RPG_REPEAT_GUARD_20261122: no idle revisit of a target just left.
        // Useful reasons (quest, hand-in, training, buying, selling, repair)
        // and the travel target stay candidates.
        if (revisitGuard && rpg_repeat::BlocksRevisit(recentTargets.IsRecent(guidP.GetRawValue(), revisitNow), isTravelTarget, rgpActionReason[guidP]))
        {
            checked++;
            SkipRpgTarget("Recently visited without a useful interaction.");
        }

        // FACILITY_VISIT_20261030: the facility npc's own (normalised) relevance.
        if (facilityWork && isTravelTarget && relevance > facilitySeenRelevance)
        {
            facilitySeenGuid = guid;
            facilitySeenRelevance = relevance;
        }

        //If this rpg target is our travel target increase the relevance by 50% to make it more likely to be picked.
        if (isTravelTarget)
        {
            if (focusList.empty())
                relevance *= 1.5f;
            else
                relevance *= 10.0f;
        }

        //If we already had a different target with a relevance above 1 and this only has 1 (trivial) skip this target.
        if (!hasGoodRelevance || relevance > 1.0f)
        {
            float newRelevance = relevance;

            //Scale relevance based on distance
            hasGoodRelevance = true;

            if (!isTravelTarget || focusList.empty())
            {
                newRelevance = newRelevance / (1 + sqrt(guidP.sqDistance(bot)) / 30);

                if (relevance > 1.0f && newRelevance <= 1.0f)
                    newRelevance = 1.01f;
            }

            targets[guidP] = newRelevance;
        }

        checked++;
    }

    // FACILITY_VISIT_20261030: a usable facility npc goes before every other
    // candidate except a quest hand-in or an urgent need. Not usable: no focus,
    // the old pick, and the reason is noted for the FacilityVisit line.
    if (facilityWork)
    {
        if (facilitySeenGuid && facility_visit::HasUsableAction(facilitySeenRelevance) && targets[facilitySeenGuid] > 0.0f)
        {
            uint32 dropped = 0;
            if (facilityFocus)
            {
                for (auto& [guid, rel] : targets)
                {
                    if (!facility_visit::DropForFocus(guid == facilitySeenGuid, rel, rgpActionReason[guid]))
                        continue;
                    rel = 0.0f;
                    ++dropped;
                }
                facilityFocusGuid = facilitySeenGuid;
            }
            travelTarget->NoteFacilityCheck(facility_visit::Check::Focused, rgpActionReason[facilitySeenGuid], dropped);
        }
        else if (facilitySeenGuid)
        {
            std::string const why = rgpActionReason[facilitySeenGuid];
            travelTarget->NoteFacilityCheck(facility_visit::Check::NoActiveAction, why.empty() ? "no rpg action" : why, 0);
        }
        else
        {
            std::string why = facilitySkip;
            if (why.empty())
            {
                for (auto const& ignored : ignoreList)
                {
                    if (ignored.GetEntry() == travelEntryAbs)
                    {
                        why = "on ignore list";
                        break;
                    }
                }
            }
            travelTarget->NoteFacilityCheck(facility_visit::Check::NotCandidate, why.empty() ? "not in rpg range" : why, 0);
        }
    }

    if (debug)
    {
        std::sort(targetList.begin(), targetList.end(), [targets](ObjectGuid i, ObjectGuid j) {return targets.at(i) < targets.at(j); });

        for (auto& target : targetList)
        {
            GuidPosition guidP(target, bot->GetMapId(), bot->GetInstanceId());
            std::ostringstream out;
            out << chat->formatGuidPosition(guidP, bot) << " " << targets.at(target) << " ";

            if (debugTargets[target].empty())
                out << rgpActionReason[target];
            else
                out << debugTargets[target];

            ai->TellPlayerNoFacing(requester, out);
        }
    }

    SET_AI_VALUE(std::string, "next rpg action", previousRpgAction);
    return targets;
}

//This method will temporary set the rpg target and finds the highest rpg action relevance that 'could' be triggered when near the target.
float ChooseRpgTargetAction::getMaxRelevance(GuidPosition guidP, CandidateDefinitions& definitions)
{
    GuidPosition currentRpgTarget = AI_VALUE(GuidPosition, "rpg target");
    SET_AI_VALUE(GuidPosition, "rpg target", guidP);
    rpgActionName.erase(guidP); // FACILITY_VISIT_20261030

    float maxRelevance = 0.0f;

    if (!definitions.namesLoaded)
    {
        ai->GetAiObjectContext()->GetSupportedStrategies(definitions.strategies);
        definitions.namesLoaded = true;
    }

    for (const auto& strategy : definitions.strategies)
    {
        if (strategy.find("rpg") == std::string::npos)
            continue;

        if (!ai->HasStrategy(strategy, BotState::BOT_STATE_NON_COMBAT))
            continue;

        Strategy* rpgStrategy = ai->GetAiObjectContext()->GetStrategy(strategy);
        CandidateDefinitions::TriggerNodes dynamicNodes;
        const auto& triggerNodes = definitions.GetTriggers(*rpgStrategy, dynamicNodes);

        for (TriggerNode* triggerNode : triggerNodes)
        {
            Trigger* trigger = context->GetTrigger(triggerNode->getName());
            if (!trigger)
                continue;

            float const relevance = triggerNode->getFirstRelevance();
            if (relevance < maxRelevance || relevance > 2.0f)
                continue;

            if (!trigger->IsActive())
                continue;

            // The virtual handler factory runs before visiting either list,
            // as in TriggerNode::getHandlers(). Only the copies are avoided.
            std::unique_ptr<NextAction*, decltype(&NextAction::destroy)> dynamicHandlers(
                trigger->getHandlers(), &NextAction::destroy);
            bool isRpg = false;
            std::string nodeAction; // FACILITY_VISIT_20261030

            auto visitHandlers = [&](const NextAction* const* handlers)
            {
                for (; handlers && *handlers; ++handlers)
                {
                    NextAction const& nextAction = **handlers;
                    Action* action = ai->GetAiObjectContext()->GetAction(nextAction.getName());

                    if (dynamic_cast<RpgEnabled*>(action))
                    {
                        isRpg = true;
                        if (nodeAction.empty())
                            nodeAction = nextAction.getName();
                    }

                    if (auto* subAction = dynamic_cast<RpgSubAction*>(action))
                        rgpActionReason[guidP] = subAction->GetRpgActionName();
                }
            };
            visitHandlers(triggerNode->getOwnHandlers());
            visitHandlers(dynamicHandlers.get());

            if (isRpg)
            {
                maxRelevance = relevance;
                rpgActionName[guidP] = nodeAction; // FACILITY_VISIT_20261030
                if (rgpActionReason[guidP].empty())
                    rgpActionReason[guidP] = triggerNode->getName();
            }
        }
    }

    SET_AI_VALUE(GuidPosition,"rpg target", currentRpgTarget);

    if (!maxRelevance)
        return 0.0;

    //Normalize the relevances from normal engine level to rpg level for better comparison with distance.
    //Ie. trivial actions have 1.001f => 1, normal actions have 1.050f => 50.
    return floor((maxRelevance - 1.0) * 1000.0f);
}

bool ChooseRpgTargetAction::Execute(Event& event)
{
    // FOLLOWER_TURNIN_V4_20261029 (FollowerTurnIn.h): an organic TESTBOT
    // follower takes its valid in-range quest taker directly, no weighted
    // random pick. Everyone else: FollowerTurnInPick is empty.
    if (GuidPosition taker = FollowerTurnInPick(ai))
    {
        FollowerTurnInNotePick(ai);
        SET_AI_VALUE(std::string, "next rpg action", "");
        SET_AI_VALUE(GuidPosition, "rpg target", taker);
        ai::botdiag::TraceBehavior(ai, "rpg_selected", "follower turn in");
        return true;
    }

    // Only a follower got past the "travel target traveling" gate in
    // isUseful, and only for the direct pick above: no other pick then.
    if (AI_VALUE(bool, "travel target traveling") && FollowerTurnInApplies(ai))
        return false;

    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    std::unordered_map<ObjectGuid, float> targets = GetTargets(requester);

    if (targets.empty())
        return false;

    GuidPosition masterRpgTarget;
    if (requester && ai->IsSafe(requester) && GetBotAI(requester))
    {
        Player* player = requester;
        masterRpgTarget = PAI_VALUE(GuidPosition, "rpg target");
    }

    //Enable range check for rpg triggers.
    SET_AI_VALUE(std::string, "next rpg action", "");

    bool hasGoodRelevance = false;
    for (auto& [target, relevance] : targets)
    {
        if (relevance > 1.0f)
        {
            hasGoodRelevance = true;
            break;
        }
    }

    uint32 checked = 0;
    for (auto it = begin(targets); it != end(targets);)
    {        
        if (it->second >= 0)
            checked++;

        bool shouldErase = false;
        if (it->second <= 0) //Remove empty targets.
            shouldErase = true;
        else if (hasGoodRelevance && it->second <= 1.0)  //Remove useless targets if there's any good ones.
            shouldErase = true;
        else if (!hasGoodRelevance && requester && requester != bot && (!masterRpgTarget || it->first != masterRpgTarget)) //Remove useless targets if it's not masters target. This prevents group members running all over the place to emote with random npc's which aren't near the master.
            shouldErase = true;

        if (shouldErase)
            it = targets.erase(it);
        else
            ++it;
    }

    //We have no targets. Quit.
    if (targets.empty())
    {
        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            std::ostringstream out;
            out << "found: no targets, " << checked << " checked.";
            ai->TellPlayerNoFacing(requester, out);
        }
        RESET_AI_VALUE(std::set<ObjectGuid>&,"ignore rpg target");
        RESET_AI_VALUE(GuidPosition, "rpg target");
        return false;
    }

    //Report the list of potential targets and their relevance and reason for interaction.
    if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
    {
        std::vector<std::pair<ObjectGuid, float>> sortedTargets(targets.begin(), targets.end());

        std::sort(sortedTargets.begin(), sortedTargets.end(), [](std::pair<ObjectGuid, float>i, std::pair<ObjectGuid, float> j) {return i.second > j.second; });

        ai->TellPlayerNoFacing(requester, "------" + std::to_string(targets.size()) + "------");

        uint32 checked = 0;

        for (auto target : sortedTargets)
        {
            GuidPosition guidP(target.first, bot->GetMapId(), bot->GetInstanceId());

            if (!guidP.GetWorldObject(bot->GetInstanceId()))
                continue;

            std::ostringstream out;
            out << chat->formatWorldobject(guidP.GetWorldObject(bot->GetInstanceId()));

            out << std::fixed << std::setprecision(2);
            out << " " << rgpActionReason[guidP] << " " << target.second;

            ai->TellPlayerNoFacing(requester, out);

            checked++;

            if (checked >= 10)
            {
                std::ostringstream out;
                out << "and " << (sortedTargets.size()-checked) << " more...";
                ai->TellPlayerNoFacing(requester, out);
                break;
            }
        }
    }

    std::set<ObjectGuid>& ignoreList = AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target");

    std::vector<ObjectGuid> guidps;
    std::vector<float> relevances;

    //If we have only trivial targets ignore them all the next time we look for a new target.
    for (auto& target : targets)
    {
        if (!target.second || target.second < 0)
            continue;

        guidps.push_back(target.first);
        relevances.push_back(target.second);

        if (target.second == 1)
            ignoreList.insert(target.first);
    }

    //If we can't find a target clear ignore list and try again later.
    if (guidps.empty())
    {
        RESET_AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target");
        RESET_AI_VALUE(GuidPosition, "rpg target");
        return false;
    }

    //We pick a random target from the list with targets having a higher relevance of being picked.
    WeightedShuffle(guidps.begin(), guidps.end(), relevances.begin(), relevances.end(), *GetRandomGenerator());
    GuidPosition guidP(guidps.front(),bot->GetMapId(), bot->GetInstanceId());

    //If we can't find a target clear ignore list and try again later.
    if (!guidP)
    {
        RESET_AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target");
        RESET_AI_VALUE(GuidPosition, "rpg target");
        return false;
    }

    //Report the target that was found.
    if ((ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT)) && guidP.GetWorldObject(bot->GetInstanceId()))
    {
        std::ostringstream out;
        out << "found: ";
        out << chat->formatWorldobject(guidP.GetWorldObject(bot->GetInstanceId()));

        out << std::fixed << std::setprecision(2);
        out << " " << rgpActionReason[guidP] << " " << targets[guidP];

        ai->TellPlayerNoFacing(requester, out);
    }

    //Save the current rpg target and the ignorelist.
    SET_AI_VALUE(GuidPosition, "rpg target", guidP);
    ignoreList.clear();

    // FACILITY_VISIT_20261030: at the focused facility npc its own action is
    // the next rpg action (RpgActionMultiplier puts the others at 0.1), the
    // same mechanism RpgAction::SetNextRpgAction uses.
    if (facilityFocusGuid && ObjectGuid(guidP) == facilityFocusGuid)
    {
        auto const named = rpgActionName.find(facilityFocusGuid);
        if (named != rpgActionName.end() && !named->second.empty())
            SET_AI_VALUE(std::string, "next rpg action", named->second);
    }
    ai::botdiag::TraceBehavior(ai, "rpg_selected", rgpActionReason[guidP].c_str());

    return true;
}

bool ChooseRpgTargetAction::isUseful()
{
    if (!ai->AllowActivity(RPG_ACTIVITY))
        return false;

    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target");

    if (guidP && guidP.distance(bot) < sPlayerbotAIConfig.reactDistance * 2)
        return false;

    // FOLLOWER_TURNIN_V4_20261029: while the leader travels, only an organic
    // follower with a valid in-range quest taker (direct pick allowed now)
    // gets past; every other bot is blocked exactly as before.
    if (AI_VALUE(bool, "travel target traveling") && !FollowerTurnInPick(ai))
        return false;

    if (AI_VALUE(std::list<ObjectGuid>, "possible rpg targets").empty())
        return false;

    //Not stay, not guard, not combat, not trading and group ready.
    if (!AI_VALUE(bool, "can move around"))
        return false;

    //Check if nearby rpg targets (max rpg distance) can be inside the free move range at al.
    float range = AI_VALUE(float, "free move range");
    if(range)
    {
        GuidPosition center(AI_VALUE(GuidPosition, "free move center"));

        if (center.getMapId() != bot->GetMapId())
            return false;

        if (center.sqDistance2d(bot) > range * range + sPlayerbotAIConfig.rpgDistance * sPlayerbotAIConfig.rpgDistance)
            return false;
    }

    return true;
}
