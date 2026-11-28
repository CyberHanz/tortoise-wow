#include "playerbot/strategy/Action.h"
#include "ChooseTargetActions.h"
#include "Movement/MovementGenerator.h"
#include "AI/CreatureAI.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/DeathLoopGuard.h" // DEATH_LOOP_WEAK_NO_PULL_20261030
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/strategy/values/DeadValues.h" // RESURRECTION_SICKNESS_WAIT_20261121
#include "playerbot/ResurrectionSickness.h"
#include "playerbot/TestbotLevelingWiring.h" // TESTBOT_LEVELING_V1_20261031
#include "playerbot/strategy/values/QuestValues.h" // QUEST_ITEM_KILL_HANDOFF_20261122

bool DpsAssistAction::Execute(Event& event)
{
    if (ResurrectionSicknessBlocksActivity(bot))
    {
        Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
        for (ObjectGuid const& guid : AI_VALUE(std::list<ObjectGuid>, "attackers targeting me"))
        {
            Unit* attacker = ai->GetUnit(guid);
            if (attacker && attacker->IsAlive() && SicknessAllowsAttack(bot, attacker))
                return Attack(requester, attacker);
        }
        return false;
    }

    return AttackAction::Execute(event);
}

bool DpsAssistAction::isUseful()
{
    // A sick bot only assists the enemy that is actually hitting it.
    if (ResurrectionSicknessBlocksActivity(bot))
        return !AI_VALUE(std::list<ObjectGuid>, "attackers targeting me").empty();

    // if carry flag, do not start fight
    if (bot->HasAura(23333) || bot->HasAura(23335) || bot->HasAura(34976))
        return false;

    Unit* target = GetTarget();
    return target && target->IsInWorld() && target->GetMapId() == bot->GetMapId() &&
        !sServerFacade.UnitIsDead(target) && !sServerFacade.IsFriendlyTo(bot, target);
}

// DEATH_LOOP_WEAK_NO_PULL_20261030: cheap checks first; the gear scan only
// runs when the durability value is already at or below the threshold.
static bool WeakNoPullApplies(PlayerbotAI* ai, Player* bot, Unit* target)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    bool const sick = ai->HasAura(SPELL_ID_PASSIVE_RESURRECTION_SICKNESS, bot);
    uint32 const durability = AI_VALUE(uint8, "durability");
    uint32 const limit = sPlayerbotAIConfig.deathLoop.weakNoPullDurability;
    if (!sick && (!limit || durability > limit))
        return false;

    if (!bot->GetSession() || !sPlayerbotAIConfig.IsOrganicCreateBotAccount(bot->GetSession()->GetAccountId()))
        return false;

    // "durability" is 0 for broken gear and for no durability-carrying gear.
    bool hasDurableGear = false;
    for (int slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END && !hasDurableGear; ++slot)
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            hasDurableGear = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY) > 0;

    return WeakVoluntaryFightBlocked(true, sick, hasDurableGear, durability, target->GetVictim() == bot,
        sPlayerbotAIConfig.deathLoop);
}

bool AttackAnythingAction::isUseful()
{
    if (ResurrectionSicknessBlocksActivity(bot))
        return false;

    if (!ai->AllowActivity(GRIND_ACTIVITY)) //Bot not allowed to be active
        return false;

    if (ai->HasRealPlayerMaster())
        return false;

    // Class-trainer trip: do not pull. Aggro still enters the combat engine.
    if (AI_VALUE(bool, "class trainer travel"))
        return false;

    // LOOT_PENDING_MOVEMENT_GUARD_20261002
    // Do not voluntarily start a new grind fight while a loot/gather cast is
    // still running or waiting for its completion response. Real combat uses
    // the combat engine and is intentionally not blocked here.
    if (AI_VALUE(LootObjectStack*, "available loot")->IsPendingActive())
        return false;

    if (!AI_VALUE(bool, "can move around"))
        return false;

    Unit* target = GetTarget();

    if (!target || !ai->IsSafe(target))
        return false;

    // DEATH_LOOP_WEAK_NO_PULL_20261030 (DeathLoopGuard.h): an organic TESTBOT
    // with Resurrection Sickness or worn-out gear starts no fight itself.
    // A target that is attacking the bot stays allowed (self defence); real
    // combat is the combat engine's and is not touched here.
    if (sPlayerbotAIConfig.deathLoop.weakNoPull && WeakNoPullApplies(ai, bot, target))
        return false;

    // TESTBOT_LEVELING_V1_20261031 (TestbotLeveling.h): an organic TESTBOT
    // rests to RestHealthPct / RestManaPct (cautious mode after DeathsPerHour:
    // stricter) before a voluntary pull; regen and the food / drink triggers
    // run meanwhile. A target attacking the bot or its group stays allowed,
    // real combat is the combat engine's. Grey / level / add limits are
    // applied when the grind target is chosen (GrindTargetValue).
    if (sPlayerbotAIConfig.testbotLeveling.pullGuard && !testbot_leveling::AttacksBotOrGroup(bot, target) && testbot_leveling::AppliesTo(ai))
    {
        testbot_leveling::State* state = testbot_leveling::StateOf(ai);
        testbot_leveling::PullLimits const limits = testbot_leveling::LimitsFor(state->IsCautious(time(nullptr)), sPlayerbotAIConfig.testbotLeveling);
        // V1b: mana only while the current power is mana (warrior, rogue,
        // druid in bear / cat form: health only); a hold lasts at most
        // RestMaxSeconds, then one pull is allowed (no endless wait).
        uint32 manaPct = 100;
        bool const usesMana = testbot_leveling::UsesManaNow(bot, &manaPct);
        uint32 const healthPct = uint32(bot->GetHealthPercent());
        // V1c: never hold a bot that is in combat or has attackers (it must
        // fight back; resting is impossible there anyway).
        bool const underAttack = bot->IsInCombat() || !bot->GetAttackers().empty();
        bool const need = !underAttack &&
            testbot_leveling::JudgeRest(true, sPlayerbotAIConfig.testbotLeveling, false, healthPct, usesMana, manaPct, limits) ==
            testbot_leveling::PullVerdict::NeedRest;
        bool timedOut = false;
        bool const hold = state->RestHold(need, time(nullptr), sPlayerbotAIConfig.testbotLeveling, &timedOut);
        if (hold || timedOut)
        {
            testbot_leveling::Log(ai, testbot_leveling::LogKind::RestBeforePull, target->GetName(),
                "hp=" + std::to_string(healthPct) + ";mana=" + std::to_string(usesMana ? int32(manaPct) : -1) +
                ";need=" + std::to_string(limits.restHealthPct) + "/" + std::to_string(limits.restManaPct) +
                ";cautious=" + std::to_string(limits.cautious ? 1 : 0) + ";timeout=" + std::to_string(timedOut ? 1 : 0), timedOut);
            if (hold)
                return false;
        }
    }

    if (ai->ContainsStrategy(STRATEGY_TYPE_HEAL) && !ai->HasStrategy("offdps", BotState::BOT_STATE_COMBAT))
        return false;

    // A selected active kill objective is a voluntary pull even when it has
    // NO_AGGRO or is behind the bot. Keep all rest, sickness, player-master,
    // activity, level/add, leash and legal-target checks above/in GrindTarget.
    // Read the followed quest's live counter, including nearby group members;
    // a summon need not have a travel spawn or a cached "need for quest" hit.
    if (int32(target->GetEntry()) == ActiveQuestKillEntry(ai) &&
        bot->GetDistance(target) <= organic_quest::TRAVEL_ATTACK_RANGE)
        return true;

    if(!target->IsPlayer() && bot->isInFront(target,target->GetAttackDistance(bot)*1.5f, M_PI_F*0.5f) && target->CanAttackOnSight(bot) && target->GetLevel() < bot->GetLevel() + 3.0) //Attack before being attacked.
        return true;

    // QUEST_MOB_PRIORITY_20261024 (R4): an organic bot walking to its own kill
    // objective pulls a quest creature within 40 yards instead of passing it
    // on the way to the exact spawn point. "need for quest" is cached (5 s).
    if (AI_VALUE(bool, "travel target traveling"))
    {
        TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
        if (travelTarget && travelTarget->IsOrganicOwnObjective() && organic_quest::AttackWhileTravelling(true,
                AI_VALUE2(bool, "need for quest", std::to_string(target->GetEntry())), bot->GetDistance(target)))
            return true;
    }

    // GO_WORK_FOCUS_G4_20261024: during its own quest gameobject WORK an
    // organic bot pulls no random mob, only one attacking it or one a quest
    // needs within 40 yards. Aggro still goes to the combat engine. Two cached
    // values, only while that WORK runs.
    if (AI_VALUE(bool, "travel target working"))
    {
        TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
        if (travelTarget && travelTarget->GetEntry() < 0 && travelTarget->IsOrganicOwnObjective())
            return organic_quest::AttackDuringGatherWork(true, target->GetVictim() == bot,
                AI_VALUE2(bool, "need for quest", std::to_string(target->GetEntry())), bot->GetDistance(target));
    }

    if (AI_VALUE(bool, "travel target traveling") && CanFreeMoveValue::CanFreeMoveTo(ai, *AI_VALUE(TravelTarget*,"travel target")->GetPosition())) //Bot is traveling
        return false;

    return true;
}

bool ai::AttackAnythingAction::isPossible()
{
    return AttackAction::isPossible() && GetTarget();
}

bool ai::AttackAnythingAction::Execute(Event& event)
{
    bool result = AttackAction::Execute(event);
    if (result)
    {
        Unit* grindTarget = GetTarget();
        if (grindTarget)
        {
            std::string grindName = grindTarget->GetName();
            if (!grindName.empty())
            {
                sPlayerbotAIConfig.logEvent(ai, "AttackAnythingAction", grindName + " (lvl " + std::to_string(grindTarget->GetLevel()) + ")", std::to_string(grindTarget->GetEntry()));

                if (ai->HasStrategy("pull", BotState::BOT_STATE_COMBAT))
                {
                    if (PullStrategy* strategy = PullStrategy::Get(ai))
                    {
                        if (strategy->CanDoPullAction(grindTarget) && (ai->GetBot()->getClass() == CLASS_DRUID || ai->GetBot()->getClass() == CLASS_PALADIN || AI_VALUE2(uint32, "item count", "ammo")))
                        {
                            Event pullEvent("attack anything", grindTarget->GetObjectGuid());
                            bool doAction = ai->DoSpecificAction("pull my target", pullEvent, true);

                            if (doAction)
                            {
                                return true;
                            }
                        }
                    }
                }

                context->GetValue<ObjectGuid>("attack target")->Set(grindTarget->GetObjectGuid());
                ai->StopMoving();
            }
        }
    }

    return result;
}

bool AttackEnemyPlayerAction::isUseful()
{
    return !sPlayerbotAIConfig.IsInPvpProhibitedZone(sServerFacade.GetAreaId(bot));
}

bool AttackEnemyFlagCarrierAction::isUseful()
{
    Unit* target = context->GetValue<Unit*>("enemy flag carrier")->Get();
    // Was bot->HasAura(...) (2026-07-27, fixed) - that's the "am I personally
    // carrying a flag" check used correctly one function above in
    // DpsAssistAction::isUseful() ("if carry flag, do not start fight"), but
    // it was copy-pasted here unchanged. Requiring the ATTACKING bot to
    // already be a flag carrier made this action nearly always false for a
    // normal bot chasing the enemy flag carrier, since regular chasers don't
    // carry a flag - confirmed live: bots chased flag carriers relentlessly
    // but never actually attacked once they caught up. The check belongs on
    // the TARGET (confirming it's genuinely still an active flag carrier),
    // not on the attacker.
    return target && sServerFacade.IsDistanceLessOrEqualThan(sServerFacade.GetDistance2d(bot, target), 75.0f) && (target->HasAura(23333) || target->HasAura(23335) || target->HasAura(34976));
}

bool SelectNewTargetAction::Execute(Event& event)
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (target && sServerFacade.UnitIsDead(target))
    {
        // Save the dead target for later looting
        ObjectGuid guid = target->GetObjectGuid();
        if (guid)
        {
            AI_VALUE(LootObjectStack*, "available loot")->Add(guid);
        }
    }

    // Clear the target variables
    ObjectGuid attackTarget = AI_VALUE(ObjectGuid, "attack target");
    std::list<ObjectGuid> possible = AI_VALUE(std::list<ObjectGuid>, "possible targets no los");
    if (attackTarget && find(possible.begin(), possible.end(), attackTarget) == possible.end())
    {
        SET_AI_VALUE(ObjectGuid, "attack target", ObjectGuid());
    }

    // Save the old target and clear the current target
    if(target)
    {
        SET_AI_VALUE(Unit*, "old target", target);
        SET_AI_VALUE(Unit*, "current target", nullptr);
    }
    
    // Stop attacking
    bot->SetSelectionGuid(ObjectGuid());
    ai->InterruptSpell();
    bot->AttackStop();


    bool moreAttackers = false;
    // Check if there is any enemy targets available to attack
    if (AI_VALUE(bool, "has attackers"))
    {
        if (ai->HasStrategy("pvp", BotState::BOT_STATE_COMBAT) ||
            ai->HasStrategy("duel", BotState::BOT_STATE_COMBAT))
        {
            // Check if there is an enemy player nearby
            if (AI_VALUE(bool, "has enemy player targets"))
            {
                moreAttackers = true;
                return ai->DoSpecificAction("attack enemy player", event, true);
            }
        }

        // Let the dps/tank assist pick a target to attack
        if (ai->HasStrategy("dps assist", BotState::BOT_STATE_NON_COMBAT))
        {
            moreAttackers = true;
            return ai->DoSpecificAction("dps assist", event, true);
        }
        else if (ai->HasStrategy("tank assist", BotState::BOT_STATE_NON_COMBAT))
        {
            moreAttackers = true;
            return ai->DoSpecificAction("tank assist", event, true);
        }
    }
    
    if (!moreAttackers)
    {
        // Stop pet attacking
        Pet* pet = bot->GetPet();
        if (pet)
        {
            UnitAI* creatureAI = ((Creature*)pet)->AI();
            if (creatureAI)
            {
                // Send pet action packet
                const ObjectGuid& petGuid = pet->GetObjectGuid();
                const ObjectGuid& targetGuid = ObjectGuid();
                const uint8 flag = ACT_COMMAND;
                const uint32 spellId = COMMAND_FOLLOW;
                const uint32 command = (flag << 24) | spellId;

                WorldPacket data(CMSG_PET_ACTION);
                data << petGuid;
                data << command;
                data << targetGuid;
                bot->GetSession()->HandlePetAction(data);
            }
        }
    }

    return false;
}
