#ifndef MANGOS_TESTBOT_LEVELING_WIRING_H
#define MANGOS_TESTBOT_LEVELING_WIRING_H

// TESTBOT_LEVELING_V1_20261031: server side glue for TestbotLeveling.h
// (gate, per-bot memory, rate-limited bot_events.csv lines, watchdog pick).
// Include after "playerbot/playerbot.h".

#include "playerbot/TestbotLeveling.h"
#include "playerbot/PlayerbotAI.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/strategy/AiObjectContext.h"
#include "playerbot/strategy/Value.h"
#include "Group/Group.h"
#include "playerbot/TravelMgr.h" // V1b: quest destinations
#include "playerbot/QuestChainFix.h" // QUEST_CHAIN_FIX_20261102
#include "playerbot/GroupObjectiveProgressWiring.h" // GROUP_OBJECTIVE_PROGRESS_20261121
#include "playerbot/ClassQuestSpellChain.h" // CLASS_SPELL_GREY_PICKUP_20261121
#include <cmath>
#include <ctime>
#include <string>

namespace ai
{
namespace testbot_leveling
{
    // Organic TESTBOT without a real or active player master. Cheap flag
    // first, the account lookup and the master checks after it.
    inline bool AppliesTo(PlayerbotAI* ai)
    {
        if (!sPlayerbotAIConfig.testbotLeveling.enabled || !ai)
            return false;
        Player* bot = ai->GetBot();
        if (!bot || !bot->GetSession())
            return false;
        if (!sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
            return false;
        return Applies(true, true, ai->HasRealPlayerMaster(), ai->HasActivePlayerMaster());
    }

    inline State* StateOf(PlayerbotAI* ai)
    {
        return ai->GetAiObjectContext()->GetValue<State*>("testbot leveling")->Get();
    }

    // One bot_events.csv line (same writer as every other event), at most one
    // per kind and logIntervalSeconds unless forced. detail gets the running
    // count of this kind for the bot ("n=") and the marker version.
    inline void Log(PlayerbotAI* ai, LogKind kind, std::string const& info1, std::string const& detail, bool force = false)
    {
        State* state = StateOf(ai);
        if (!state || !state->LogDue(kind, time(nullptr), sPlayerbotAIConfig.testbotLeveling, force))
            return;
        sPlayerbotAIConfig.logEvent(ai, EventName(kind), info1, detail + ";n=" + std::to_string(state->Count(kind)) + ";v1");
    }

    inline bool IsGroupFollower(Player* bot)
    {
        Group* group = bot ? bot->GetGroup() : nullptr;
        return group && group->GetLeaderGuid() != bot->GetObjectGuid();
    }

    // The target attacks the bot or a member of its group.
    inline bool AttacksBotOrGroup(Player* bot, Unit* target)
    {
        Unit* victim = target ? target->GetVictim() : nullptr;
        if (!victim)
            return false;
        if (victim == bot)
            return true;
        Group* group = bot->GetGroup();
        return group && victim->IsPlayer() && group->IsMember(victim->GetObjectGuid());
    }

    inline uint64_t ProgressKey(Player* bot)
    {
        return (uint64_t(bot->GetLevel()) << 32) | uint64_t(bot->GetUInt32Value(PLAYER_XP));
    }

    inline bool IsGreyQuestFor(Player* bot, Quest const* quest)
    {
        // QUEST_CHAIN_FIX_20261102: TESTBOT grey rule hook only. A grey step
        // toward a quest the bot holds (general chain data, QuestChainFix.h)
        // is not grey for these rules; the callers gate to TESTBOTs.
        return quest && IsGreyQuest(bot->GetLevel(), bot->GetQuestLevelForPlayer(quest), sPlayerbotAIConfig.testbotLeveling) &&
            !quest_chain_fix::IsChainStepFor(bot, quest);
    }

    // V1b: mana counts only while the bot's current power is mana (warriors,
    // rogues and druids in bear / cat form: rage / energy, no mana rule).
    inline bool UsesManaNow(Player* bot, uint32_t* manaPct)
    {
        uint32 const maxMana = bot->GetPowerType() == POWER_MANA ? bot->GetMaxPower(POWER_MANA) : 0;
        *manaPct = maxMana ? uint32(uint64(bot->GetPower(POWER_MANA)) * 100 / maxMana) : 100;
        return maxMana > 0;
    }

    // V1b: is quest grey for this trip? Grey for the traveler when it holds
    // the quest; otherwise (a member taker trip of a group leader) grey when
    // it is grey for every group member on the map that holds it, and for
    // the traveler when no member does.
    inline bool GreyQuestForTrip(Player* bot, Quest const* quest)
    {
        if (!quest)
            return false;
        uint32 const questId = quest->GetQuestId();
        if (bot->FindQuestSlot(questId) < MAX_QUEST_LOG_SIZE)
            return IsGreyQuestFor(bot, quest);
        bool holder = false;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->getSource();
                if (!member || member == bot || !member->IsInWorld() || member->GetMapId() != bot->GetMapId())
                    continue;
                if (member->FindQuestSlot(questId) >= MAX_QUEST_LOG_SIZE)
                    continue;
                holder = true;
                if (!IsGreyQuestFor(member, quest))
                    return false;
            }
        }
        return holder || IsGreyQuestFor(bot, quest);
    }

    // CLASS_SPELL_GREY_PICKUP_20261121: this bot's class quest, and its forward
    // chain teaches a spell the bot does not know. One map lookup, then HasSpell.
    // Not a class quest, or every taught spell already known: false.
    inline bool MissingClassSpellPickup(Player* bot, Quest const* quest)
    {
        if (!bot || !quest || !quest->GetRequiredClasses())
            return false;
        if ((quest->GetRequiredClasses() & bot->getClassMask()) == 0)
            return false;
        std::vector<uint32> const* spells = class_quest_spell::ForwardTaughtSpells(quest->GetQuestId());
        if (!spells)
            return false;
        for (uint32 spellId : *spells)
            if (!bot->HasSpell(spellId))
                return class_quest_spell::GreyClassSpellPickupAllowed(true, true, false, false, true, true);
        return false;
    }

    // V1b: one rule for every quest trip of an organic TESTBOT (own search,
    // group copy chosen by a leader, resumed objective, refresh): no grey
    // giver, grey taker / objective only within GreyQuestTravelMaxDistance.
    // Returns the reject reason or nullptr; logs TestbotGreyTravelSkip.
    inline char const* GreyQuestTripRefused(PlayerbotAI* ai, TravelDestination* destination, float distance, char const* source)
    {
        auto const& cfg = sPlayerbotAIConfig.testbotLeveling;
        if (!cfg.greySkip || !destination)
            return nullptr;
        QuestTravelDestination* questDest = dynamic_cast<QuestTravelDestination*>(destination);
        if (!questDest)
            return nullptr;
        Player* bot = ai->GetBot();
        Quest const* quest = sObjectMgr.GetQuestTemplate(questDest->GetQuestId());
        if (!quest || !GreyQuestForTrip(bot, quest))
            return nullptr;
        // CLASS_QUEST_PRIORITY_20261121: this bot's own class quest is already
        // in the log. A far grey cap would drop it (The Stolen Tome at 16)
        // while an ordinary group objective stays. Pickups keep the cap.
        if (quest->GetRequiredClasses() && (quest->GetRequiredClasses() & bot->getClassMask()) &&
            destination->GetPurpose() != TravelDestinationPurpose::QuestGiver)
            return nullptr;
        bool const giver = destination->GetPurpose() == TravelDestinationPurpose::QuestGiver;
        // CLASS_SPELL_GREY_PICKUP_20261121: a grey class-quest giver whose
        // quest or a demonstrable later quest teaches a missing class spell.
        // Ordinary givers, known spells, and non-giver trips keep the cap.
        // Player orders never reach here (IsForced). A full log is CanTakeQuest.
        if (giver && MissingClassSpellPickup(bot, quest))
            return nullptr;
        if (JudgeGreyQuestTravel(true, cfg, true, giver, distance) == GreyQuestTravel::Allow)
            return nullptr;
        // GROUP_OBJECTIVE_PROGRESS_20261121: a grey objective a near group
        // member has started and is still short of is finished, at any distance.
        if (auto* objective = dynamic_cast<QuestObjectiveTravelDestination*>(destination))
            if (group_objective_progress::GreyObjectiveTripAllowed(bot->GetGroup() != nullptr, !giver,
                    group_objective_progress::AnyNearMemberShort(bot, quest, objective->GetObjective(), true)))
                return nullptr;
        Log(ai, LogKind::GreyTravelSkip, quest->GetTitle(),
            std::string(giver ? "giver" : (destination->GetPurpose() == TravelDestinationPurpose::QuestTaker ? "taker" : "objective")) +
            ";src=" + source + ";quest=" + std::to_string(quest->GetQuestId()) + ";qlvl=" + std::to_string(bot->GetQuestLevelForPlayer(quest)) +
            ";dist=" + std::to_string(int32(distance)));
        return giver ? "testbot_grey_giver" : "testbot_grey_far";
    }

    // V1b: is any taker of questId within GreyQuestTravelMaxDistance (same map)?
    inline bool GreyTakerNear(Player* bot, uint32 questId)
    {
        DestinationList const* takers = sTravelMgr.GetQuestDestinations(TravelDestinationPurpose::QuestTaker, questId);
        if (!takers)
            return false;
        WorldPosition const pos(bot);
        float const maxDist = sPlayerbotAIConfig.testbotLeveling.greyQuestTravelMaxDistance;
        for (TravelDestination* taker : *takers)
            if (taker && maxDist > 0.0f && taker->IsIn(pos, maxDist)) // IsIn: same map and within maxDist
                return true;
        return false;
    }

    // Watchdog: one pick of dest (own search, refresh, reset). The caller
    // skips forced trips, group copies and group followers. True: this pick
    // blacklisted dest, the caller drops the trip.
    inline bool WatchdogRefuses(PlayerbotAI* ai, void const* dest, std::string const& title, float distToDest, char const* source)
    {
        auto const& cfg = sPlayerbotAIConfig.testbotLeveling;
        if (!cfg.watchdog || !dest || !AppliesTo(ai))
            return false;
        Player* bot = ai->GetBot();
        State* state = StateOf(ai);
        uint32_t seconds = 0, count = 0;
        PickResult const result = state->NotePick(dest, time(nullptr), bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(),
            distToDest, ProgressKey(bot), cfg, &seconds, &count);
        std::string const where = std::string("src=") + source + ";dist=" + std::to_string(int32(std::lround(distToDest)));
        if (result == PickResult::Repeat)
            Log(ai, LogKind::TravelRepick, title, where + ";picks=" + std::to_string(count));
        else if (result == PickResult::Blacklisted)
        {
            Log(ai, LogKind::WatchdogBlacklist, title, where + ";picks=" + std::to_string(cfg.watchdogRepeats) +
                ";blacklist_s=" + std::to_string(seconds), true);
            return true;
        }
        return false;
    }

    inline bool IsBlacklistedFor(PlayerbotAI* ai, void const* dest)
    {
        return dest && AppliesTo(ai) && StateOf(ai)->IsBlacklisted(dest, time(nullptr));
    }
}
}

#endif
