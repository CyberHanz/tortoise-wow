
#include "playerbot/playerbot.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/DeadValues.h"
#include "playerbot/ResurrectionSickness.h"
#include "BotStateTriggers.h"
#include "playerbot/FakeCombatFix.h" // FAKE_COMBAT_FIX_20261101
#include "playerbot/TravelMgr.h" // FAKE_COMBAT_FIX_20261101
#include "playerbot/TravelWorkRecovery.h" // FAKE_COMBAT_FIX_20261101

using namespace ai;

namespace
{
void LogCombatStateDiag(PlayerbotAI* ai, Player* bot, const char* phase, bool hasAttackers)
{
    if (!bot || std::string(bot->GetName()) != "Malurith")
        return;

    std::list<ObjectGuid> attackers =
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid>>("attackers", 1)->Get();

    std::ostringstream out;
    out << "[CombatStateDiag]"
        << " bot=" << bot->GetName()
        << " phase=" << phase
        << " coreCombat=" << (sServerFacade.IsInCombat(bot) ? 1 : 0)
        << " hasAttackers=" << (hasAttackers ? 1 : 0)
        << " attackers=" << attackers.size();

    for (ObjectGuid const& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);

        if (!unit)
        {
            out << " [missing]";
            continue;
        }

        out << " [" << unit->GetName()
            << " combat=" << (sServerFacade.IsInCombat(unit) ? 1 : 0);

        if (Unit* victim = unit->GetVictim())
            out << " victim=" << victim->GetName();

        out << "]";
    }

    if (Group* group = bot->GetGroup())
    {
        out << " group=";

        Group::MemberSlotList const& members = group->GetMemberSlots();
        for (Group::member_citerator itr = members.begin(); itr != members.end(); ++itr)
        {
            Player* member = sObjectMgr.GetPlayer(itr->guid);
            if (!member)
                continue;

            out << "[" << member->GetName()
                << " dist=" << sServerFacade.GetDistance2d(bot, member)
                << " combat=" << (sServerFacade.IsInCombat(member) ? 1 : 0)
                << "]";
        }
    }

    Log::Instance().out(LOG_BOT_DIAG, "%s", out.str().c_str());
}
}

// FAKE_COMBAT_FIX_20261101: combat engine with attackers, but the core has
// the bot out of combat and no attacker really fights it, its pet or a group
// member (only own/member targets, e.g. an unreachable mob). Pulling, ranged,
// healing and group fights have a real attacker within seconds or move the
// bot, so only a bot that also stays within COMBAT_STALL_RADIUS for
// COMBAT_STALL_SECONDS leaves: those attackers are ignored for this bot.
// Meanwhile an expired travel status is closed as TravelAction would (the
// travel triggers run in the non-combat engine only).
static bool FakeCombatEnded(PlayerbotAI* ai, Player* bot)
{
    if (!fake_combat_fix::Applies(ai, bot))
        return false;

    if (!sServerFacade.IsAlive(bot) || sServerFacade.IsInCombat(bot))
    {
        fake_combat_fix::ResetCombatStall(ai);
        return false;
    }

    AiObjectContext* context = ai->GetAiObjectContext();
    std::list<ObjectGuid> const attackers = AI_VALUE2(std::list<ObjectGuid>, "attackers", 1);
    std::vector<Unit*> fake;
    for (ObjectGuid const& guid : attackers)
    {
        Unit* unit = ai->GetUnit(guid);
        if (!unit)
            continue;
        if (fake_combat_fix::IsRealThreat(unit, bot))
        {
            fake_combat_fix::ResetCombatStall(ai);
            return false;
        }
        fake.push_back(unit);
    }

    // Same order as TravelAction::Execute; only statuses TravelAction::isUseful
    // lets through regardless of movement/follow gates.
    if (TravelTarget* target = AI_VALUE(TravelTarget*, "travel target"))
    {
        TravelStatus const status = target->GetStatus();
        bool const expired = travel_work_recovery::IsExpiredTimedStatus(
            status == TravelStatus::TRAVEL_STATUS_WORK || status == TravelStatus::TRAVEL_STATUS_COOLDOWN,
            target->GetTimeLeft());
        if ((expired || target->NeedsReadyRelease() || target->NeedsLeashedRelease()) &&
            AI_VALUE2(time_t, "manual time", "next travel check") <= time(nullptr))
        {
            if (!target->ReleaseLeashedOwnTarget())
                target->CheckStatus("fake_combat");
            SET_AI_VALUE2(time_t, "manual time", "next travel check", time(nullptr) + 5);
        }
    }

    if (!fake_combat_fix::CombatStalled(ai, bot))
        return false;

    for (Unit* unit : fake)
        fake_combat_fix::MarkIgnored(ai, bot, unit);
    fake_combat_fix::ResetCombatStall(ai);
    fake_combat_fix::ResetChase(ai);
    bot->AttackStop();
    if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
    {
        bot->GetMotionMaster()->Clear(false, true);
        bot->StopMoving();
        // MOTIONMASTER_CRASH_FIX_20261101: Clear(false, true) also pops the idle
        // generator; an empty stack asserts in MotionMaster::UpdateMotion. Push it back.
        bot->GetMotionMaster()->MoveIdle();
    }
    return true;
}

bool CombatStartTrigger::IsActive()
{
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !ai->IsStateActive(BotState::BOT_STATE_DEAD))
    {
        // Check if any member of the group (near this bot) is getting attacked.
        // During Resurrection Sickness only an enemy targeting this bot opens combat.
        bool hasAttackers = AI_VALUE(bool, "has attackers");
        bool const targeted = !AI_VALUE(std::list<ObjectGuid>, "attackers targeting me").empty();
        bool const allowed = resurrection_sickness::CombatStartAllowed(
            ResurrectionSicknessBlocksActivity(bot), targeted, hasAttackers);
        if (allowed)
            LogCombatStateDiag(ai, bot, "start", hasAttackers);
        return allowed;
    }

    return false;
}

bool SicknessDefenseTrigger::IsActive()
{
    bool const targeted = !AI_VALUE(std::list<ObjectGuid>, "attackers targeting me").empty();
    return resurrection_sickness::RetreatHasPriority(
        ResurrectionSicknessBlocksActivity(bot), targeted);
}

bool CombatEndTrigger::IsActive()
{
    // Check if the bot is currently in combat
    if (ai->IsStateActive(BotState::BOT_STATE_COMBAT))
    {
        // Check if any member of the group (near this bot) is getting attacked
        bool hasAttackers = AI_VALUE(bool, "has attackers");
        if (!hasAttackers)
            LogCombatStateDiag(ai, bot, "end", hasAttackers);

        // FAKE_COMBAT_FIX_20261101: attackers left, but none of them fights.
        if (hasAttackers && FakeCombatEnded(ai, bot))
            return true;

        return !hasAttackers;
    }

    return false;
}

bool DeathTrigger::IsActive()
{
    return !ai->IsStateActive(BotState::BOT_STATE_DEAD) && !sServerFacade.IsAlive(bot);
}

bool ResurrectTrigger::IsActive()
{
    return ai->IsStateActive(BotState::BOT_STATE_DEAD) && sServerFacade.IsAlive(bot);
}