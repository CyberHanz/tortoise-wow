#include "playerbot/playerbot.h"
#include "UnstuckAction.h"
#include "Group/Group.h"
#include "MoveSpline.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/TravelDeadlockRecovery.h"
#include "playerbot/TravelMgr.h"

bool UnstuckAction::Execute(Event& event)
{
    SetDuration(sPlayerbotAIConfig.reactDelay);
    std::string const source = event.getSource();
    Player* bot = ai->GetBot();
    Player* master = ai->GetMaster();

    // None of the recoveries below end a duel: a reset leaves it in place, so
    // whatever the duel was holding up is back on the next tick, and
    // hearthstone/repop only end it as a side effect of moving the bot away.
    // End it first, through the normal cancel/forfeit path, then recover as
    // usual.
    //
    // Only a duel that is at least a minute old. The stuck triggers are not
    // about the duel: "move stuck" is active for any bot that stood still for
    // five minutes, and "combat stuck" times the core's combat flag rather
    // than the bot's combat state, so both can be active the moment a duel is
    // requested or starts. Without the minimum age an idle bot would cancel
    // every duel it is offered.
    if (ai->CancelDuel("unstuck", MINUTE))
        ai->TellDebug(master, "Unstuck: Cancelled the duel before recovering.", "debug unstuck");

    // Default action if no specific source is matched
    if (source.empty())
    {
        ai->TellDebug(master, "Unstuck: No specific source, resetting.", "debug unstuck");
        return ai->DoSpecificAction("reset", event, true);
    }

    bool const moveStuck = source.find("move stuck") != std::string::npos;
    bool const moveLongStuck = source.find("move long stuck") != std::string::npos;
    if (moveStuck || moveLongStuck)
    {
        switch (TryStuckDangerEscape())
        {
            case DangerEscapeResult::Deferred:
                return false;
            case DangerEscapeResult::InProgress:
                return true;
            case DangerEscapeResult::Failed:
                return ai->DoSpecificAction("reset", event, true);
            case DangerEscapeResult::NotApplicable:
                break;
        }
    }

    // Handle move stuck scenarios
    if (moveStuck)
    {
        ai->TellDebug(master, "Unstuck: Move stuck detected, resetting.", "debug unstuck");
        return ai->DoSpecificAction("reset", event, true);
    }

    // Ordinary long-stuck recovery for living RNDBOT/TESTBOTs is a reset.
    // NavUnstuck handles proven navmesh islands separately.
    bool const nativeOnly = sRandomPlayerbotMgr.UsesNativeMovementOnly(bot);
    if (nativeOnly && bot->IsAlive() &&
        (moveLongStuck || source.find("combat long stuck") != std::string::npos))
    {
        ai->TellDebug(master, "Unstuck: Long stuck detected, resetting (no hearthstone/repop for random bots).", "debug unstuck");
        return ai->DoSpecificAction("reset", event, true);
    }

    // Handle long move stuck scenarios
    if (moveLongStuck)
    {
        ai->TellDebug(master, "Unstuck: Long move stuck detected, attempting hearthstone or repop.", "debug unstuck");
        if (AI_VALUE2(bool, "action useful", "hearthstone") && bot->IsAlive())
        {
            return ai->DoSpecificAction("hearthstone", event, true);
        }
        else
        {
            return ai->DoSpecificAction("repop", event, true);
        }
    }

    // Handle combat stuck scenarios
    if (source.find("combat stuck") != std::string::npos)
    {
        ai->TellDebug(master, "Unstuck: Combat stuck detected, resetting position.", "debug unstuck");
        return ai->DoSpecificAction("reset", event, true);
    }

    // Handle long combat stuck scenarios
    if (source.find("combat long stuck") != std::string::npos)
    {
        ai->TellDebug(master, "Unstuck: Long combat stuck detected, attempting hearthstone or repop.", "debug unstuck");
        if (AI_VALUE2(bool, "action useful", "hearthstone") && bot->IsAlive())
        {
            return ai->DoSpecificAction("hearthstone", event, true);
        }
        else
        {
            return ai->DoSpecificAction("repop", event, true);
        }
    }

    // Fallback to reset if no specific condition is met
    ai->TellDebug(master, "Unstuck: Fallback to reset action.", "debug unstuck");
    return ai->DoSpecificAction("reset", event, true);
}

UnstuckAction::DangerEscapeResult UnstuckAction::TryStuckDangerEscape()
{
    // A queued movement-stuck trigger may still run after this spline starts.
    if (dangerEscapeSplineId && bot->movespline && bot->movespline->Initialized() &&
        !bot->movespline->Finalized() && bot->movespline->GetId() == *dangerEscapeSplineId)
        return DangerEscapeResult::InProgress;
    dangerEscapeSplineId.reset();

    if (!bot->IsAlive() || ai->IsStateActive(BotState::BOT_STATE_COMBAT) || bot->IsInCombat())
        return DangerEscapeResult::NotApplicable;

    // The chooser owns PREPARE, including a ready result. A full reset would
    // expire the target and discard its purpose, so that result could never
    // be adopted. This ownership rule also applies outside dangerous cells
    // and with RouteSafety disabled. An already invalidated, pending worker
    // must finish before the native request actions can start a fresh search.
    TravelTarget* target = AI_VALUE(TravelTarget*, "travel target");
    if (target->GetStatus() == TravelStatus::TRAVEL_STATUS_PREPARE ||
        IsTravelSearchPending(*AI_VALUE(FutureDestinations*, "future travel destinations")))
        return DangerEscapeResult::Deferred;

    route_safety::Context const safety = TravelNodeMap::travelRouteSafetyContext(bot);
    if (!safety.active)
        return DangerEscapeResult::NotApplicable;

    if (Spell const* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        if (cast->m_spellInfo->Id == 8690)
            return DangerEscapeResult::InProgress;

    if (!safety.escapeOnly)
        return DangerEscapeResult::NotApplicable;

    TravelDestination const* destination = target->GetDestination();
    if (target->IsPlayerTravelOrder() ||
        (target->IsActive() && destination && !dynamic_cast<NullTravelDestination const*>(destination)))
        return DangerEscapeResult::NotApplicable;

    if (!ai->AllowActivity(TRAVEL_ACTIVITY) || !ai->CanMove() ||
        !MovementAction::isUseful() || !AI_VALUE(bool, "can move around"))
        return DangerEscapeResult::Deferred;

    if (Group* group = bot->GetGroup())
    {
        if (travel_deadlock_recovery::IsLeashedFollower(true, group->IsLeader(bot->GetObjectGuid()),
            ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT),
            ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT),
            ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT),
            ai->HasStrategy("guard", BotState::BOT_STATE_NON_COMBAT)))
            return DangerEscapeResult::Deferred;
    }

    LootObjectStack* loot = AI_VALUE(LootObjectStack*, "available loot");
    if (loot->IsPendingActive() || (AI_VALUE(bool, "has available loot") &&
        loot->GetLoot(sPlayerbotAIConfig.lootDistance).IsLootPossible(bot)))
        return DangerEscapeResult::Deferred;

    if (!TryDangerEscape(safety, AI_VALUE(LastMovement&, "last movement"), true))
        return DangerEscapeResult::Failed;

    if (bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized())
        dangerEscapeSplineId = bot->movespline->GetId();

    return DangerEscapeResult::InProgress;
}
