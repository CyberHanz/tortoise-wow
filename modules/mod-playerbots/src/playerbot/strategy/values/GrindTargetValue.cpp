
#include "playerbot/playerbot.h"
#include "GrindTargetValue.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "playerbot/ServerFacade.h"
#include "AttackersValue.h"
#include "PossibleAttackTargetsValue.h"
#include "playerbot/strategy/actions/ChooseTargetActions.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/TravelMgr.h" // START_ZONE_LOCK_20261018
#include "Formulas.h"
#include "playerbot/TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031
#include "playerbot/FakeCombatFix.h" // FAKE_COMBAT_FIX_20261101
#include "playerbot/AiValueCost.h" // AI_VALUE_COST_20261106
#include "playerbot/GroupObjectiveProgressWiring.h" // GROUP_OBJECTIVE_PROGRESS_20261121
#include "playerbot/QuestItemUse.h" // QUEST_ITEM_CAST_STOP_20261122
#include "playerbot/LocalPullSafetyWiring.h"

using namespace ai;

// TESTBOT_LEVELING_V1_20261031: does an incomplete quest that is not grey
// for the bot still need this creature (kill or loot objective)? Same lookup
// as "need for quest", minus grey quests. Only asked for grey creatures that
// "need for quest" already said yes to.
static bool TestbotNeededForNonGreyQuest(PlayerbotAI* ai, Player* bot, uint32 entry)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    bool const organic = value_cost::OrganicTravelBot(bot); // AI_VALUE_COST_20261106: no PlayerTravelInfo
    for (auto const& questStatus : bot->getQuestStatusMap())
    {
        if (questStatus.second.m_status != QUEST_STATUS_INCOMPLETE)
            continue;
        Quest const* quest = sObjectMgr.GetQuestTemplate(questStatus.first);
        if (!quest || !quest->IsActive() || testbot_leveling::IsGreyQuestFor(bot, quest))
            continue;
        for (uint8 objective = 0; objective < QUEST_OBJECTIVES_COUNT; ++objective)
            if (quest->ReqCreatureOrGOId[objective] == int32(entry) && quest_item_use::NeedsKill(
                true, questStatus.second.m_rewarded, int32(entry), quest->ReqSpell[objective],
                questStatus.second.m_creatureOrGOcount[objective], quest->ReqCreatureOrGOCount[objective]))
                return true; // QUEST_ITEM_KILL_HANDOFF_20261122: no static spawn required
        for (uint32 objective = 0; objective < QUEST_OBJECTIVES_COUNT; objective++)
            if (value_cost::QuestObjectiveHasEntry(questStatus.first, objective, int32(entry), organic) &&
                AI_VALUE2(bool, "need quest objective", std::to_string(questStatus.first) + "," + std::to_string(objective)))
                return true;
    }
    return false;
}

Unit* GrindTargetValue::Calculate()
{
    uint32 memberCount = 1;
    Group* group = bot->GetGroup();
    if (group)
        memberCount = group->GetMembersCount();

    // LOCAL_PULL_SAFETY_20261123: a failed bounded voluntary search must not
    // repeat its eight assessments once for every group member.
    if (local_pull::Applies(ai))
        memberCount = 1;

    Unit* target = NULL;
    uint32 assistCount = 0;
    while (!target && assistCount < memberCount)
    {
        target = FindTargetForGrinding(assistCount++);
    }

    return target;
}

Unit* GrindTargetValue::FindTargetForGrinding(int assistCount)
{
    uint32 memberCount = 1;
    Group* group = bot->GetGroup();
    Player* master = GetMaster();

    if (master && (master == bot || master->GetMapId() != bot->GetMapId() || master->IsBeingTeleported() || !GetBotAI(master)))
        master = nullptr;

    // TEMP-DEBUG(grind-target): the existing "debug grind" strategy only reaches a
    // real player master via TellPlayer, which silently no-ops for random bots (no
    // master to tell) - mirror the same verdict to a file so masterless random bots
    // are traceable too, tagging the reaction (hostile/neutral/friendly) to see if
    // neutral starting-zone wildlife is being systematically skipped. Remove once
    // the "bots not picking fights" investigation concludes.
    auto logGrind = [&](Unit* u, const std::string& reason)
    {
        if (ai->HasStrategy("debug grind", BotState::BOT_STATE_NON_COMBAT))
            ai->TellPlayer(GetMaster(), chat->formatWorldobject(u) + " " + reason);

        if (sPlayerbotAIConfig.hasLog("grind_target.csv"))
        {
            std::ostringstream out;
            out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
            out << bot->GetName() << ",\"" << u->GetName() << "\"," << u->GetEntry() << ",";
            out << (int)sServerFacade.IsHostileTo(bot, u) << "," << (int)sServerFacade.IsFriendlyTo(bot, u) << ",";
            out << bot->GetDistance(u) << ",\"" << reason << "\"";
            sPlayerbotAIConfig.log("grind_target.csv", out.str().c_str());
        }
    };

    std::list<ObjectGuid> attackers = context->GetValue<std::list<ObjectGuid>>("possible attack targets")->Get();
    for (std::list<ObjectGuid>::iterator i = attackers.begin(); i != attackers.end(); i++)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit || !sServerFacade.IsAlive(unit))
            continue;

        if (!bot->InBattleGround() && !CanFreeMoveValue::CanFreeTarget(ai, GuidPosition(unit)))
        {
            logGrind(unit, "(hostile) ignored (out of free range).");
            continue;
        }

        logGrind(unit, "(hostile) selected.");
        return unit;
    }

    std::list<ObjectGuid> targets = *context->GetValue<std::list<ObjectGuid> >("possible targets");

    if (targets.empty())
        return NULL;

    float distance = 0;
    Unit* result = NULL;

    bool travelTargetWorking = AI_VALUE(bool, "travel target working");
    bool travelTargetTraveling = AI_VALUE(bool, "travel target traveling");
    TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
    // TRAVEL_WORK_RECOVERY_20261018 (F7): typeid() of the pointer is the static
    // pointer type (TravelDestination*), never GrindTravelDestination, so this
    // was always false. Test the object itself.
    bool isGrindTravelDest = travelTarget && dynamic_cast<GrindTravelDestination*>(travelTarget->GetDestination()) != nullptr;

    // QUEST_MOB_PRIORITY_20261024 (R4): an organic bot working on, or walking
    // to, its own kill objective takes the nearest free creature a quest
    // needs before anything else (attackers above still come first). Other
    // bots keep the random rules except for the active indirect kill below.
    bool const organicObjectiveContext = travelTarget && (travelTargetWorking || travelTargetTraveling) &&
        travelTarget->IsOrganicOwnObjective();
    Unit* questResult = nullptr;
    float questDistance = 0.0f;
    bool questResultActive = false;

    // GROUP_OBJECTIVE_PROGRESS_20261121 (GroupObjectiveProgress.h): the
    // creature of the quest objective trip this bot works on or follows (own
    // or the leader's, TRAVEL/WORK) counts as needed for a quest while a near
    // group member is still short of it, also for a bot without the quest and
    // also when it is grey. Every other creature keeps the filters below.
    int32 const activeKillEntry = ActiveQuestKillEntry(ai);
    int32 activeObjectiveEntry = activeKillEntry;
    if (travelTargetWorking || travelTargetTraveling)
    {
        TravelTarget* const followed = AI_VALUE(TravelTarget*, "leader travel target");
        auto* const objective = followed ? dynamic_cast<QuestObjectiveTravelDestination*>(followed->GetDestination()) : nullptr;
        if (!activeObjectiveEntry && objective && objective->GetEntry() > 0 &&
            group_objective_progress::AnyNearMemberShort(bot, sObjectMgr.GetQuestTemplate(objective->GetQuestId()), objective->GetObjective(), false))
            activeObjectiveEntry = objective->GetEntry();
        // QUEST_ITEM_CAST_STOP_20261122 / QUEST_ITEM_KILL_HANDOFF_20261122: a
        // gameobject trip (ritual circle, item use point) helps the kill
        // objective of the same quest slot, e.g. the creature its item summons.
        // ActiveQuestKillEntry also resolves positive indirect use targets,
        // and excludes ReqSpell objectives and already-satisfied kill counts.
    }

    struct MemberInfo {
        Player* player;
        float x, y;
    };
    std::vector<MemberInfo> groupMembers;
    if (group)
    {
        Group::MemberSlotList const& groupSlot = group->GetMemberSlots();
        groupMembers.reserve(groupSlot.size());
        for (Group::member_citerator itr = groupSlot.begin(); itr != groupSlot.end(); itr++)
        {
            Player* member = sObjectMgr.GetPlayer(itr->guid);
            if (member && sServerFacade.IsAlive(member))
                groupMembers.push_back({ member, member->GetPositionX(), member->GetPositionY() });
        }
    }

    std::unordered_map<uint32, bool> needForQuestCache;
    // Quest items that must be used on a creature. Fetched once per search.
    std::list<Item*> questItems = AI_VALUE2(std::list<Item*>, "inventory items", "quest");

    // START_ZONE_LOCK_20261018 (StartZoneLock.h): below the lock level an
    // organic bot does not go looking for mobs outside its start area. Only
    // this search for a new target; attackers (above) are still fought.
    uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot);

    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): an organic TESTBOT
    // picks no grey creature (unless a non-grey quest needs it), nothing above
    // level + MaxPullLevelDiff (quest creatures up to the old +4) and nothing
    // with more than MaxAdds hostile neighbours (+1 per group member near).
    // Only this search for a new voluntary target; attackers (above) and
    // creatures already fighting the bot or its group stay allowed.
    bool const testbotApplies = testbot_leveling::AppliesTo(ai);
    bool const localPullSafety = local_pull::Applies(ai);
    local_pull::Candidates<Creature*> pullCandidates;
    auto const& testbotCfg = sPlayerbotAIConfig.testbotLeveling;
    testbot_leveling::PullLimits testbotLimits;
    uint32 testbotGroupNear = 0;
    std::vector<Unit*> testbotHostiles;
    bool testbotHostilesBuilt = false;
    std::unordered_map<uint32, bool> testbotNeededCache;
    if (testbotApplies)
    {
        testbotLimits = testbot_leveling::LimitsFor(testbot_leveling::StateOf(ai)->IsCautious(time(nullptr)), testbotCfg);
        for (MemberInfo const& member : groupMembers)
            if (member.player != bot && sServerFacade.GetDistance2d(bot, member.player) < sPlayerbotAIConfig.sightDistance)
                ++testbotGroupNear;
    }
    auto testbotAdds = [&](Unit* unit) -> uint32
    {
        if (!testbotHostilesBuilt)
        {
            testbotHostilesBuilt = true;
            for (ObjectGuid const& guid : targets)
            {
                Unit* other = ai->GetUnit(guid);
                if (!other || other->IsPlayer() || !sServerFacade.IsAlive(other) || !sServerFacade.IsHostileTo(other, bot))
                    continue;
                if (Creature* otherCreature = dynamic_cast<Creature*>(other))
                    if (otherCreature->IsCritter())
                        continue;
                testbotHostiles.push_back(other);
            }
        }
        uint32 adds = 0;
        for (Unit* other : testbotHostiles)
            if (other != unit && sServerFacade.GetDistance2d(unit, other) <= testbotCfg.addRadius)
                ++adds;
        return adds;
    };

    for (std::list<ObjectGuid>::iterator tIter = targets.begin(); tIter != targets.end(); tIter++)
    {
        Unit* unit = ai->GetUnit(*tIter);
        if (!unit)
            continue;

#ifdef MANGOSBOT_TWO 
        if (bot->GetMapId() == 609)
        {
            switch (unit->GetEntry())
            {
            case 28605: //Havenshire Stallion
            case 28606: //Havenshire Mare
            case 28607: //Havenshire Cotl
            case 28891: //Scarlet Miner
            case 28819: //Scarlet Miner
            case 28769: //Shadowy tormentor
            case 28768: //Dark Rider of Archeus
                continue;
            case 29080: //Scarlet Champion
            case 29029: //Scarlet Inquisitor
            case 29000: //Scarlet Commander Rodrick
            case 28940: //Scarlet Crusader
            case 28939: //Scarlet Preacher
            case 28936: //Scarlet Commander
            case 28898: //Scarlet Captain
            case 28896: //Scarlet Infantryman
            case 28895: //Scarlet Medic
            case 28892: //Scarlet Peasant
            case 28610: //Scarlet Marksman
                if (AI_VALUE2(bool, "need quest objective", "12680,0"))
                    continue;
                if (AI_VALUE2(bool, "need quest objective", "12701"))
                    continue;
                if (AI_VALUE2(bool, "need quest objective", "12727"))
                    continue;
                if (AI_VALUE2(bool, "need quest objective", "12754"))
                    continue;                
                break;
            case 29102: //HearthglenCrusader
            case 29103: //Tirisfal Crusader
            case 29104: //Scarlet Ballista
                if (AI_VALUE2(bool, "need quest objective", "12779"))
                {
                    if (AI_VALUE2(bool, "trigger active", "in vehicle") && bot->IsWithinDistInMap(unit, sPlayerbotAIConfig.sightDistance))
                        return unit;
                    continue;
                }
                break;
            case 28834: //Scarlet Fleet Defender
            case 28850: //Scarlet Land Canon
            case 28856: //Scarlet Fleet Guardian
                if (AI_VALUE2(bool, "need quest objective", "12701,0"))
                {
                    if (AI_VALUE2(bool, "trigger active", "in vehicle::Scarlet Cannon") && !urand(0, 5))
                        return unit;
                    continue;
                }
            }
        }
#endif

        if (abs(bot->GetPositionZ() - unit->GetPositionZ()) > sPlayerbotAIConfig.spellDistance)
        {
            logGrind(unit, "ignored (to far above/below).");
            continue;
        }

        if (!bot->InBattleGround() && !CanFreeMoveValue::CanFreeTarget(ai, GuidPosition(unit))) //Do not grind mobs far away from master.
        {
            logGrind(unit, "ignored (out of free range).");
            continue;
        }

        if (!bot->InBattleGround() && master &&
            (ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) ||
             ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)) &&
            sServerFacade.GetDistance2d(master, unit) > sPlayerbotAIConfig.proximityDistance)
        {
            logGrind(unit, "ignored (far from master).");
            continue;
        }

        if (!bot->InBattleGround() && (int)unit->GetLevel() - (int)bot->GetLevel() > 4 && !unit->GetObjectGuid().IsPlayer())
        {
            logGrind(unit, std::to_string((int)unit->GetLevel() - (int)bot->GetLevel()) + " levels above bot).");
            continue;
        }

        Creature* creature = dynamic_cast<Creature*>(unit);
        if (creature && creature->GetCreatureInfo() && creature->GetCreatureInfo()->Rank > CREATURE_ELITE_NORMAL && !AI_VALUE(bool, "can fight elite") &&
            !AI_VALUE2(bool, "trigger active", "in vehicle"))
        {
            logGrind(unit, "ignored (can not fight elites currently).");
            continue;
        }

        if (!AttackersValue::IsValid(unit, bot, nullptr, false, false))
        {
            logGrind(unit, "ignored (is pet or evading/unkillable).");
            continue;
        }

        // FAKE_COMBAT_FIX_20261101: not re-picked while ignored as unreachable.
        if (fake_combat_fix::IsIgnored(ai, bot, unit))
            continue;

        if (!PossibleAttackTargetsValue::IsPossibleTarget(unit, bot, sPlayerbotAIConfig.sightDistance, false))
        {
            logGrind(unit, "ignored (tapped, cced or out of range).");
            continue;
        }

        if (creature && creature->IsCritter() && urand(0, 10))
        {
            logGrind(unit, "ignored (ignore critters).");
            continue;
        }

        if (startZoneRace)
        {
            uint32 startZoneArea = 0;
            WorldPosition const unitPos(unit);
            if (!TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), unitPos, &startZoneArea))
            {
                TravelMgr::LogStartZoneRefusal(bot->GetGUIDLow(), bot->GetName(), bot->GetLevel(), startZoneRace, "grind",
                    nullptr, 0, int32(unit->GetEntry()), unitPos, startZoneArea);
                logGrind(unit, "ignored (outside start area, start zone lock).");
                continue;
            }
        }

        float newdistance = sServerFacade.GetDistance2d(bot, unit);

        uint32 entry = unit->GetEntry();
        bool needForQuest = false;
        if (entry)
        {
            auto cacheIt = needForQuestCache.find(entry);
            if (cacheIt != needForQuestCache.end())
            {
                needForQuest = cacheIt->second;
            }
            else
            {
                needForQuest = AI_VALUE2(bool, "need for quest", std::to_string(entry));
                needForQuestCache[entry] = needForQuest;
            }
        }
        bool const helpsActiveObjective = group_objective_progress::HelpsActiveObjective(activeObjectiveEntry, entry, true);
        if (helpsActiveObjective)
            needForQuest = true;

        // A creature the carried quest item can be used on is not a kill.
        if (needForQuest && !questItems.empty())
        {
            GuidPosition const where(unit);
            std::string const whereKey = where.to_string();
            bool useItem = false;
            for (Item* item : questItems)
            {
                if (!item)
                    continue;
                if (AI_VALUE2(bool, "can use item on", std::to_string(item->GetEntry()) + "," + whereKey))
                {
                    useItem = true;
                    break;
                }
            }
            if (useItem)
            {
                logGrind(unit, "ignored (quest item is used on it).");
                continue;
            }
        }

        // TESTBOT_LEVELING_V1_20261031: grey / level / add filter (see above).
        if (testbotApplies && !unit->IsPlayer() && !testbot_leveling::AttacksBotOrGroup(bot, unit))
        {
            // V1c: grey by level (vanilla GetGrayLevel). Not MaNGOS::XP::Gain: that
            // is 0 for every undamaged open-world creature (damage-origin factor
            // 0 when no damage was taken yet), which made every mob "grey".
            if (creature && testbotCfg.greySkip && testbot_leveling::IsGreyLevel(bot->GetLevel(), creature->GetLevel()))
            {
                bool neededNonGrey = helpsActiveObjective;
                if (!neededNonGrey && needForQuest && entry)
                {
                    auto const cached = testbotNeededCache.find(entry);
                    neededNonGrey = cached != testbotNeededCache.end() ? cached->second :
                        (testbotNeededCache[entry] = TestbotNeededForNonGreyQuest(ai, bot, entry));
                }
                if (testbot_leveling::SkipGreyTarget(true, testbotCfg, true, false, neededNonGrey))
                {
                    testbot_leveling::Log(ai, testbot_leveling::LogKind::GreyTargetSkip, unit->GetName(),
                        "grind;entry=" + std::to_string(entry) + ";lvl=" + std::to_string(unit->GetLevel()) +
                        ";quest=" + std::to_string(needForQuest ? 1 : 0));
                    logGrind(unit, "ignored (testbot: grey, no non-grey quest needs it).");
                    continue;
                }
            }

            int32 const levelDiff = int32(unit->GetLevel()) - int32(bot->GetLevel());
            testbot_leveling::PullVerdict verdict = testbot_leveling::JudgeTarget(true, testbotCfg, false, levelDiff, needForQuest, 0, testbotGroupNear, testbotLimits);
            uint32 adds = 0;
            if (!localPullSafety && verdict == testbot_leveling::PullVerdict::Allow && testbotCfg.pullGuard && testbotCfg.addRadius > 0.0f)
            {
                adds = testbotAdds(unit);
                verdict = testbot_leveling::JudgeTarget(true, testbotCfg, false, levelDiff, needForQuest, adds, testbotGroupNear, testbotLimits);
            }
            if (verdict != testbot_leveling::PullVerdict::Allow)
            {
                bool const level = verdict == testbot_leveling::PullVerdict::LevelTooHigh;
                testbot_leveling::Log(ai, level ? testbot_leveling::LogKind::PullRejectLevel : testbot_leveling::LogKind::PullRejectAdds, unit->GetName(),
                    "entry=" + std::to_string(entry) + ";diff=" + std::to_string(levelDiff) + ";adds=" + std::to_string(adds) +
                    ";group_near=" + std::to_string(testbotGroupNear) + ";cautious=" + std::to_string(testbotLimits.cautious ? 1 : 0));
                logGrind(unit, level ? "ignored (testbot: level above pull limit)." : "ignored (testbot: too many adds).");
                continue;
            }
        }

        // QUEST_MOB_PRIORITY_20261024 (R4): plain nearest quest creature.
        bool const activeKill = activeKillEntry > 0 && entry == uint32(activeKillEntry);
        unsigned const pullPriority = activeKill ? 2 : (organicObjectiveContext && needForQuest ? 1 : 0);
        if (localPullSafety && creature && pullPriority)
            pullCandidates.Add(creature, pullPriority, newdistance);
        if ((organicObjectiveContext && needForQuest) || activeKill)
        {
            float const questDist = sServerFacade.GetDistance2d(bot, unit);
            if (!questResult || quest_item_use::PreferKillTarget(activeKill, questResultActive, questDist, questDistance))
            {
                questResult = unit;
                questDistance = questDist;
                questResultActive = activeKill;
            }
        }

        if (entry && !needForQuest)
        {
            // Was < 99 (99% skip chance for anything not tied to an active quest
            // objective) - with grind_target.csv logging live, this was confirmed as
            // the dominant reason bots weren't engaging: 23,863 "no grind target
            // found" against only 664 successful selections in one run, and the
            // rejected candidates were overwhelmingly real, appropriate-level,
            // killable mobs (Rat, Ragged Young Wolf, Duskbat, Defias Cutpurse, etc.),
            // not grey/no-XP ones - bots were holding out for quest-specific kills
            // almost exclusively instead of grinding on anything nearby. Lowered so
            // bots still lean toward quest-relevant kills when traveling somewhere
            // specific, but no longer skip everything else 99% of the time.
            if (urand(0, 100) < 20 && travelTargetWorking && !isGrindTravelDest)
            {
                logGrind(unit, "ignored (not needed for active quest).");
                continue;
            }
            else if (creature && !MaNGOS::XP::Gain(bot, creature) && urand(0, 50))
            {
                logGrind(unit, "ignored (not xp and not needed for quest).");
                continue;
            }
            else if (urand(0, 100) < 75)
            {
                logGrind(unit, "increased distance (not needed for quest).");
                newdistance += 20;
            }
        }

        // TRAVEL_WORK_RECOVERY_20261018 (F7): was "newdistance =+ count * 5",
        // an assignment, and the group loop below then overwrote newdistance
        // anyway, so the penalty never had any effect. It is now added to the
        // distance that is actually compared. GetTargetingPlayerCount only
        // counts group members, so solo bots are unaffected (penalty 0).
        float targetingPenalty = 0.0f;
        if (!bot->InBattleGround())
        {
            int const targeting = GetTargetingPlayerCount(unit);
            if (targeting > assistCount)
            {
                logGrind(unit, std::to_string(targeting) + " bots already targeting).");
                targetingPenalty = targeting * 5.0f;
            }
        }
        newdistance += targetingPenalty;

        if (localPullSafety && creature && !pullPriority)
            pullCandidates.Add(creature, 0, newdistance);

        if (group)
        {
            Group::MemberSlotList const& groupSlot = group->GetMemberSlots();
            for (Group::member_citerator itr = groupSlot.begin(); itr != groupSlot.end(); itr++)
            {
                Player* member = sObjectMgr.GetPlayer(itr->guid);
                if (!member || !sServerFacade.IsAlive(member))
                    continue;

                newdistance = sServerFacade.GetDistance2d(member, unit) + targetingPenalty;
                if (!result || newdistance < distance)
                {
                    distance = newdistance;
                    result = unit;
                }
            }
        }
        else
        {
            if (!result || (newdistance < distance && urand(0, abs(distance - newdistance)) > sPlayerbotAIConfig.sightDistance * 0.1))
            {
                distance = newdistance;
                result = unit;
            }
        }
    }

    if (organic_quest::PreferQuestTarget(organicObjectiveContext || activeKillEntry > 0, questResult != nullptr))
    {
        result = questResult; // QUEST_MOB_PRIORITY_20261024 (R4)
    }

    // Existing quest tiers and legality/grey/item-use filters above stay in
    // charge. Within a tier prefer fewer native adds, then the old distance.
    // Attackers were returned before this voluntary search; PvP stays native.
    if (localPullSafety && (!result || (!result->IsPlayer() && !testbot_leveling::AttacksBotOrGroup(bot, result))))
    {
        local_pull::Assessment safety(ai, targets);
        result = pullCandidates.Select([&](Creature* target) { return safety.Evaluate(target); },
            [&](Creature* target, local_pull::Risk const& risk)
            {
                bool const quest = needForQuestCache[target->GetEntry()] ||
                    int32(target->GetEntry()) == activeObjectiveEntry;
                return risk.Allowed(safety.Limit()) && safety.LevelAllowed(target, quest);
            });
    }

    if (result)
    {
        logGrind(result, "selected.");
    }
    else if (sPlayerbotAIConfig.hasLog("grind_target.csv"))
    {
        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
        out << bot->GetName() << ",\"none\",0,0,0,0,\"no grind target found\"";
        sPlayerbotAIConfig.log("grind_target.csv", out.str().c_str());
    }
    if (!result && ai->HasStrategy("debug grind", BotState::BOT_STATE_NON_COMBAT))
    {
        ai->TellPlayer(GetMaster(), "No grind target found.");
    }

    return result;
}

int GrindTargetValue::GetTargetingPlayerCount( Unit* unit )
{
    Group* group = bot->GetGroup();
    if (!group)
        return 0;

    int count = 0;
    Group::MemberSlotList const& groupSlot = group->GetMemberSlots();
    for (Group::member_citerator itr = groupSlot.begin(); itr != groupSlot.end(); itr++)
    {
        Player *member = sObjectMgr.GetPlayer(itr->guid);
        if( !member || !sServerFacade.IsAlive(member) || member == bot)
            continue;

        PlayerbotAI* ai = GetBotAI(member);
        if ((ai && *ai->GetAiObjectContext()->GetValue<Unit*>("current target") == unit) ||
            (!ai && member->GetSelectionGuid() == unit->GetObjectGuid()))
            count++;
    }

    return count;
}
