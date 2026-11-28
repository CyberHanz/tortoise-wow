#pragma once

#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/Action.h"
#include "MovementActions.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include "ReviveFromCorpseAction.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "Objects/Corpse.h"

#include "playerbot/BotSlots.h"
// The base class. Came in through botpch.h inside the bot library; a module
// including this header from outside has no botpch.
#include "GenericActions.h"
namespace ai
{
    class ReleaseSpiritAction : public ChatCommandAction
    {
    public:
        ReleaseSpiritAction(PlayerbotAI* ai, std::string name = "release") : ChatCommandAction(ai, name) {}

    public:
        virtual bool Execute(Event& event) override
        {
            Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
            if (sServerFacade.IsAlive(bot))
                return false;

            if (bot->GetCorpse() && bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
            {
                ai->TellPlayerNoFacing(requester, "I am already a spirit", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
                return false;
            }

            WorldPacket& p = event.getPacket();
            if (!p.empty() && p.GetOpcode() == CMSG_REPOP_REQUEST)
                ai->TellPlayerNoFacing(requester, "Releasing...", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
            else
                ai->TellPlayerNoFacing(requester, "Meet me at the graveyard", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

            sLog.outDetail("Bot #%d %s:%d <%s> released", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());

            WorldPacket packet(CMSG_REPOP_REQUEST);
            packet << uint8(0);
            bot->GetSession()->HandleRepopRequestOpcode(packet);

            // add waiting for ress aura
            if (bot->InBattleGround() && !ai->HasAura(2584, bot))
            {
                // cast Waiting for Resurrect
                bot->CastSpell(bot, 2584, TRIGGERED_OLD_TRIGGERED);
            }

            return true;
        }
    };

    class AutoReleaseSpiritAction : public ReleaseSpiritAction 
    {
    public:
        AutoReleaseSpiritAction(PlayerbotAI* ai, std::string name = "auto release") : ReleaseSpiritAction(ai, name) {}

        void ResetResurrectionWait() { m_waitingForResurrection = false; }

        virtual bool Execute(Event& event) override
        {
            sLog.outDetail("Bot #%d %s:%d <%s> auto released", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());

            WorldPacket packet(CMSG_REPOP_REQUEST);
            packet << uint8(0);
            bot->GetSession()->HandleRepopRequestOpcode(packet);

            // add waiting for ress aura
            if (bot->InBattleGround() && !ai->HasAura(2584, bot))
            {
                // cast Waiting for Resurrect
                bot->CastSpell(bot, 2584, TRIGGERED_OLD_TRIGGERED);
            }

            sPlayerbotAIConfig.logEvent(ai, "AutoReleaseSpiritAction");

            return true;
        }

        virtual bool isUseful() override
        {
            if (!sServerFacade.UnitIsDead(bot))
            {
                ResetResurrectionWait();
                return false;
            }

            if (bot->GetCorpse())
                return false;

#ifndef MANGOSBOT_ZERO
            if (bot->InArena())
                return false;
#endif

            if (bot->InBattleGround())
                return !bot->GetCorpse() || !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST);

            if (bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
                return false;

            if (!bot->IsHardcore() && AI_VALUE(bool, "corpse run"))
                return true;

            if (!bot->GetGroup())
                return true;

            if (!bot->IsHardcore() && bot->GetMap()->IsDungeon())
            {
                // Anchor once per death, including changes of master/healer.
                // OnResurrected resets this even if the action never runs alive.
                uint32 const now = WorldTimer::getMSTime();
                if (!m_waitingForResurrection)
                {
                    m_waitingForResurrection = true;
                    m_resurrectionWaitStartedMs = now;
                }
                bool const playerLed = ai->HasActivePlayerMaster() || ai->IsRealPlayer();
                if (!playerLed && WorldTimer::getMSTimeDiff(m_resurrectionWaitStartedMs, now) >= 120 * IN_MILLISECONDS)
                    return true;

                // Player-led parties retain their existing resurrection window.
                // Autonomous parties wait only for a capable surviving caster.
                for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
                {
                    Player* member = ref->getSource();
                    if (member && member != bot && member->IsAlive() &&
                        member->GetMapId() == bot->GetMapId() && member->GetInstanceId() == bot->GetInstanceId() &&
                        (playerLed || CanResurrect(member)))
                        return false;
                }
                return true;
            }

            if (!ai->GetGroupMaster())
                return true;

            if (ai->GetGroupMaster() == bot)
                return true;

            if (!ai->HasActivePlayerMaster())
                return true;

            // Keep the pre-existing Hardcore release rules unchanged.
            if (ai->GetGroupMaster()->GetMapId() == bot->GetMapId() &&
                (bot->GetMap()->IsRaid() || bot->GetMap()->IsDungeon()))
                return false;

            if(sServerFacade.UnitIsDead(ai->GetGroupMaster()))
                return true;

            if (sServerFacade.IsDistanceGreaterThan(AI_VALUE2(float, "distance", "master target"), sPlayerbotAIConfig.sightDistance))
                return true;

            return false;
        }

    private:
        bool CanResurrect(Player* member) const
        {
            if (!member->IsInWorld() || member->IsBeingTeleported() ||
                member->HasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL))
                return false;

            // An in-flight resurrection already passed its initial cast checks.
            for (int type = CURRENT_GENERIC_SPELL; type < CURRENT_MAX_SPELL; ++type)
            {
                Spell* cast = member->GetCurrentSpell(CurrentSpellTypes(type));
                if (cast && cast->m_targets.getUnitTargetGuid() == bot->GetObjectGuid() &&
                    (cast->m_spellInfo->HasEffect(SPELL_EFFECT_RESURRECT) ||
                     cast->m_spellInfo->HasEffect(SPELL_EFFECT_RESURRECT_NEW)))
                    return true;
            }

            // Inspect native spell data without attempting a cast (CheckCast
            // can unmount a human survivor). Do not hardcode healer classes or
            // spell IDs; actual casting still owns target/range/LOS/script checks.
            for (auto const& known : member->GetSpellMap())
            {
                SpellEntry const* spell = sServerFacade.LookupSpellInfo(known.first);
                if (!spell || !member->HasSpell(known.first) ||
                    !(spell->HasEffect(SPELL_EFFECT_RESURRECT) || spell->HasEffect(SPELL_EFFECT_RESURRECT_NEW)) ||
                    !member->IsSpellReady(spell) || member->HasSpellCategoryCooldown(spell->Category) || member->IsSpellProhibited(spell) ||
                    (member->IsInCombat() && spell->IsNonCombatSpell()) ||
                    (spell->PreventionType == SPELL_PREVENTION_TYPE_SILENCE && member->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED)))
                    continue;

                uint32 const cost = Spell::CalculatePowerCost(spell, member);
                if (spell->powerType == POWER_HEALTH ? member->GetHealth() <= cost :
                    spell->powerType >= MAX_POWERS || member->GetPower(Powers(spell->powerType)) < cost)
                    continue;
                bool hasItems = true;
                for (uint32 i = 0; i < MAX_SPELL_REAGENTS; ++i)
                    if (spell->Reagent[i] > 0 && !member->HasItemCount(spell->Reagent[i], spell->ReagentCount[i]))
                        hasItems = false;
                for (uint32 item : spell->Totem)
                    if (item && !member->HasItemCount(item, 1))
                        hasItems = false;
                if (hasItems)
                    return true;
            }
            return false;
        }

        bool m_waitingForResurrection = false;
        uint32 m_resurrectionWaitStartedMs = 0;
    };

    // Request native release/recovery even near a living master, or explicitly
    // retry a blocked instance entrance. This does not bypass entry restrictions,
    // Hardcore, battleground rules or healer safety. Any successful resurrection
    // clears the request through PlayerbotAI::OnResurrected.
    class CorpseRunAction : public ChatCommandAction
    {
    public:
        CorpseRunAction(PlayerbotAI* ai, std::string name = "corpse run") : ChatCommandAction(ai, name) {}

        virtual bool Execute(Event& event) override
        {
            Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

            if (sServerFacade.IsAlive(bot) || (bot->IsHardcore() && !bot->GetCorpse()))
            {
                ai->TellPlayerNoFacing(requester, "I am not dead", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
                return false;
            }

            SET_AI_VALUE(bool, "corpse run", true);
            if (auto* recovery = dynamic_cast<FindCorpseAction*>(context->GetAction("find corpse")))
                recovery->ResetCorpseRecovery();
            ai->TellPlayerNoFacing(requester, "Running to my corpse", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
            return true;
        }
    };

    class RepopAction : public SpiritHealerAction
    {
    public:
        RepopAction(PlayerbotAI* ai, std::string name = "repop") : SpiritHealerAction(ai, name) {}

    public:
        virtual bool Execute(Event& event) override
        {
            Player* requester = event.getOwner() ? event.getOwner() : GetMaster();

            sLog.outDetail("Repop bot #%d %s:%d <%s>", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());

            SET_AI_VALUE(uint32, "death count", 0);

            if (bot->IsDead())
            {
                bot->ResurrectPlayer(1.0f, false);
                bot->SpawnCorpseBones();
                bot->SaveToDB();
            }

            
            if (!ai->HasRealPlayerMaster())
            {
                if (Group* group = bot->GetGroup())
                {
                    sLog.outDetail("Repop: Removing bot #%d %s:%d <%s> from group", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());
                    group->RemoveMember(bot->GetObjectGuid(), 0);
                }
            }

            RESET_AI_VALUE(Unit*, "old target");
            RESET_AI_VALUE(Unit*, "current target");
            RESET_AI_VALUE(Unit*, "pull target");
            RESET_AI_VALUE(bool, "combat::self target");
            RESET_AI_VALUE(WorldPosition, "current position");

            bot->SetSelectionGuid(ObjectGuid());
            ai->TellPlayer(requester, BOT_TEXT("hello"), PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);

            TravelTarget* travelTarget = AI_VALUE(TravelTarget*, "travel target");
            sTravelMgr.SetNullTravelTarget(travelTarget);
            travelTarget->SetStatus(TravelStatus::TRAVEL_STATUS_EXPIRED);
            travelTarget->SetExpireIn(1000);

            // Goblin/High Elf bots are spawned in Durotar/Elwynn instead of their real (custom,
            // player-only, bot-excluded) starting zone - RandomPlayerbotFactory::CreateRandomBot
            // overrides their homebind to reflect this. GetPlayerInfo() below would return the
            // real racial spawn point instead, sending the bot right back to the excluded zone
            // on every death, so route these two races through the homebind branch instead.
            bool useHomebindOverride = bot->getRace() == RACE_GOBLIN || bot->getRace() == RACE_HIGH_ELF;

            // RandomBotPersistentLocation: a random bot the factory has already
            // set up evacuates to its own homebind (the inn it last bound at),
            // never to its race's starting spawn - which for a levelled bot is
            // an arbitrary relocation to a zone far below its level.
            if (!useHomebindOverride && sPlayerbotAIConfig.randomBotPersistentLocation &&
                sRandomPlayerbotMgr.IsRandomBot(bot) && sRandomPlayerbotMgr.IsFactoryInitialized(bot))
            {
                useHomebindOverride = true;
                Log::Instance().out(LOG_BOT_DIAG, "[Relocate] bot=%s guid=%u level=%u map=%u zone=%u reason=repop target=homebind",
                    bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), bot->GetMapId(), bot->GetZoneId());
            }

            PlayerInfo const* defaultPlayerInfo = useHomebindOverride ? nullptr : sObjectMgr.GetPlayerInfo(bot->getRace(), bot->getClass());
            if (defaultPlayerInfo)
            {
                sLog.outDetail("Repop: Teleporting bot #%d %s:%d <%s> to spawn", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());
                //teleport bot to spawn
                bot->TeleportTo(defaultPlayerInfo->mapId, defaultPlayerInfo->positionX, defaultPlayerInfo->positionY, defaultPlayerInfo->positionZ, defaultPlayerInfo->orientation);
                if (IsRealPlayer(bot))
                    bot->SendHeartBeat();
            }
            else
            {
                sLog.outDetail("Repop: Teleporting bot #%d %s:%d <%s> to homebind", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());
                //teleport bot to homebind
                bot->TeleportToHomebind();
                bot->SendHeartBeat();
            }

            sPlayerbotAIConfig.logEvent(ai, "RepopAction");

            return true;
        }

        virtual bool isUseful() override
        {
            if (bot->InBattleGround())
                return false;

            if (ai->HasActivePlayerMaster())
                return false;

            // RNDBOT/TESTBOT: repop resurrects and teleports to homebind or the
            // race spawn without a corpse run or spirit healer. A living bot
            // never uses it (stuck recovery is reset + NavUnstuck). A dead bot
            // uses the normal ghost run / spirit healer (ShouldSpiritHealerValue
            // already escalates on repeated deaths and long ghost time) and
            // repops only as emergency recovery: falling far (under the world)
            // or still a ghost long after the spirit healer route was due.
            if (sRandomPlayerbotMgr.UsesNativeMovementOnly(bot))
            {
                if (!bot->IsDead())
                    return false;

                if (bot->HasMovementFlag(MOVEFLAG_FALLINGFAR))
                    return true;

                Corpse* corpse = bot->GetCorpse();
                if (!corpse)
                    return true; // no corpse to run to: nothing normal is left

                return time(nullptr) - corpse->GetGhostTime() > REPOP_EMERGENCY_GHOST_SECONDS;
            }

            return true;
        }

    private:
        // Corpse recovery stays until it is exhausted or unsafe. This repop is
        // the later emergency, after that walk and the healer have had time.
        static constexpr time_t REPOP_EMERGENCY_GHOST_SECONDS = 30 * MINUTE;
    };

    class SelfResurrectAction : public ChatCommandAction
    {
    public:
        SelfResurrectAction(PlayerbotAI* ai, std::string name = "self resurrect") : ChatCommandAction(ai, name) {}

    public:
        bool Execute(Event& event) override
        {
            WorldPacket packet(CMSG_SELF_RES);
            bot->GetSession()->HandleSelfResOpcode(packet);
            return true;
        }

        bool isPossible() override
        {
            return ai->IsStateActive(BotState::BOT_STATE_DEAD) && bot->GetUInt32Value(PLAYER_SELF_RES_SPELL);
        }
    };
}
