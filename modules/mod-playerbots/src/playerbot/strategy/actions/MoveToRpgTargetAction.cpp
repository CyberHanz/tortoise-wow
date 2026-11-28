
#include "playerbot/playerbot.h"
#include "playerbot/BotDiagnostics.h"
#include "MoveToRpgTargetAction.h"
#include "ChooseRpgTargetAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/strategy/values/PossibleRpgTargetsValue.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/TravelMgr.h"
#include "StableTargetPosition.h"
#include "playerbot/QuestGoTravel.h"
#include "playerbot/strategy/values/QuestValues.h"
#include "EnvHazardEndpoint.h" // ENV_HAZARD_ENDPOINT_20261020
#include "RpgSubActions.h" // FOLLOWER_TURNIN_V4_20261029
#include "playerbot/NpcLosFix.h" // NPC_LOS_FIX_20261101
#include "playerbot/strategy/values/DeadValues.h" // SICKNESS_GRAVEYARD_HOLD_20261121
#include "playerbot/ResurrectionSickness.h"

using namespace ai;

bool MoveToRpgTargetAction::Execute(Event& event)
{
    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target");
    Unit* unit = ai->GetUnit(guidP);
    GameObject* go = ai->GetGameObject(guidP);
    Player* player = guidP.GetPlayer();

    WorldObject* wo;
    if (unit)
    {
        wo = unit;
    }
    else if(go)
        wo = go;
    else
    {
        RESET_AI_VALUE(GuidPosition, "rpg target");
        return false;
    }

    if (guidP.IsPlayer())
    {
        Player* player = guidP.GetPlayer();

        if (player && ai->IsSafe(player) && GetBotAI(player))
        {
            GuidPosition guidPP = PAI_VALUE(GuidPosition, "rpg target");

            if (guidPP.IsPlayer())
            {
                ai::botdiag::TraceBehavior(ai, "rpg_drop", "player target is pursuing another player");
                AI_VALUE(std::set<ObjectGuid>&,"ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

                RESET_AI_VALUE(GuidPosition, "rpg target");

                if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
                {
                    ai->TellPlayerNoFacing(GetMaster(), "Rpg player target is targeting me. Drop target");
                }
                return false;
            }
        }
    }

    if (unit && unit->IsMoving() && !urand(0, 20) && guidP.sqDistance2d(bot) < INTERACTION_DISTANCE * INTERACTION_DISTANCE * 2)
    {
        ai::botdiag::TraceBehavior(ai, "rpg_drop", "moving target random abandonment");
        AI_VALUE(std::set<ObjectGuid>&,"ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

        RESET_AI_VALUE(GuidPosition,"rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Rpg target is moving. Random drop target.");
        }
        return false;
    }

    // FOLLOWER_TURNIN_V4_20261029: an organic follower's valid in-range quest
    // taker is not dropped for the free move center (the leader's shifted
    // formation spot); the taker range itself bounds the walk.
    if (!CanFreeMoveValue::CanFreeMoveTo(ai, wo) && !FollowerTurnInActiveTarget(ai, guidP))
    {
        ai::botdiag::TraceBehavior(ai, "rpg_drop", "outside free movement range");
        AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

        RESET_AI_VALUE(GuidPosition, "rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Rpg target is far from mater. Random drop target.");
        }
        return false;
    }

    if (guidP.distance(bot) > sPlayerbotAIConfig.reactDistance * 2)
    {
        ai::botdiag::TraceBehavior(ai, "rpg_drop", "beyond reaction range");
        AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

        RESET_AI_VALUE(GuidPosition, "rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Rpg target is beyond react distance. Drop target");
        }
        return false;
    }

    if (guidP.IsGameObject() && guidP.sqDistance2d(bot) < INTERACTION_DISTANCE * INTERACTION_DISTANCE && guidP.distance(bot) > INTERACTION_DISTANCE * 1.5 && !urand(0, 5))
    {
        ai::botdiag::TraceBehavior(ai, "rpg_drop", "object height separation");
        AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

        RESET_AI_VALUE(GuidPosition, "rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Under/above object drop rpg target");
        }
        return false;
    }

    if (!urand(0, 50))
    {
        ai::botdiag::TraceBehavior(ai, "rpg_drop", "native random abandonment");
        AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

        RESET_AI_VALUE(GuidPosition, "rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Random drop rpg target");
        }
        return false;
    }

    float x = wo->GetPositionX();
    float y = wo->GetPositionY();
    float z = wo->GetPositionZ();
    float mapId = wo->GetMapId();

    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
    {
        std::string name = chat->formatWorldobject(wo);

        ai->Poi(x, y, name);
    }
	
	if (sPlayerbotAIConfig.RandombotsWalkingRPG)
        if (!bot->GetTerrain()->IsOutdoors(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()))
            bot->m_movementInfo.AddMovementFlag(MOVEFLAG_WALK_MODE);

    float angle;
    float distance = 1.0f;
    int32 const signedEntry = guidP.IsGameObject() ? -int32(guidP.GetEntry()) : int32(guidP.GetEntry());
    float const approachCap = quest_go_travel::ApproachDistance(
        INTERACTION_DISTANCE, QuestUseRange(bot, signedEntry), 0.6f);

    // Static service NPCs and game objects need one stable approach point per
    // bot. Re-rolling the angle whenever movement stopped caused the visible
    // queue-shaped oscillation at flight masters and other town services.
    bool const movingUnit = unit && unit->IsMoving();
    if (!movingUnit)
    {
        StableTargetOffset const offset = GetStableTargetOffset(
            bot->GetGUIDLow(), guidP.GetCounter(), x, y);
        angle = offset.angle;
        distance = offset.scale * (approachCap / INTERACTION_DISTANCE);
    }
    else if (bot->IsWithinLOS(x, y, z, true))
    {
        if (!unit->HasInArc(bot))
            angle = wo->GetOrientation() + (M_PI * irand(-10, 10) / 100.0); //20 degrees infront of target (leading it's movement)
        else
            angle = wo->GetAngle(bot); //Current approuch angle.

        if (guidP.sqDistance2d(bot) < INTERACTION_DISTANCE * INTERACTION_DISTANCE)
            distance = sqrt(guidP.sqDistance2d(bot)); //Stay at this distance.
        else
            distance = frand(0.5, 1);
    }
    else
        angle = 2 * M_PI * urand(0, 100) / 100.0; //A circle around the target.

    x += cos(angle) * INTERACTION_DISTANCE * distance;
    y += sin(angle) * INTERACTION_DISTANCE * distance;

    // NPC_LOS_FIX_20261101: a static NPC's approach point must see it and
    // walk to it directly (not from behind a wall); else another angle, else
    // the NPC position.
    bool const npcLos = !movingUnit && npc_los_fix::IsNpc(wo) && npc_los_fix::Applies(ai, bot);
    bool npcLosAtNpc = false;
    if (npcLos)
    {
        float lx, ly, lz, la;
        npc_los_fix::ChooseApproach(bot, m_npcLosCache, guidP.GetCounter(),
            wo->GetPositionX(), wo->GetPositionY(), wo->GetPositionZ(), angle, INTERACTION_DISTANCE * distance,
            lx, ly, lz, la, npcLosAtNpc);
        x = lx; y = ly; z = lz;
        angle = la;
    }

    // ENV_HAZARD_ENDPOINT_20261020: static targets only (a moving target has
    // no stable end point). Same stable angle/radius, out of harmful traps
    // and hazard memory, still inside INTERACTION_DISTANCE of the target.
    if (env_hazard::Enabled() && !movingUnit && !npcLosAtNpc) // NPC_LOS_FIX_20261101: NPC position fallback stays
    {
        env_hazard::Point const hzCenter = { wo->GetPositionX(), wo->GetPositionY(), wo->GetPositionZ() };
        env_hazard::Point const hzNative = { x, y, z };
        uint64 const hzKey = (uint64(guidP.GetCounter()) << 2) | 2u;
        float hx, hy, hz;
        if (env_hazard::AdjustEndPoint(bot, AI_VALUE(std::list<HazardPosition>, "hazards"), m_envHazardCache,
            hzKey, hzCenter, hzNative, angle, INTERACTION_DISTANCE * distance, approachCap, hx, hy, hz))
        {
            x = hx; y = hy; z = hz;
        }
    }

    WorldPosition movePos(mapId, x, y, z);
    
    if (movePos.distance(bot) < sPlayerbotAIConfig.sightDistance)
    {
        if (!movePos.ClosestCorrectPoint(5.0f, 5.0f, bot->GetInstanceId()) || abs(movePos.getZ()- z) > 10.0f)
        {
            ai->TellDebug(GetMaster(), "Can not path to desired location around " + chat->formatWorldobject(guidP.GetWorldObject(bot->GetInstanceId())) + " trying again later.", "debug move");
            // Reuse native target rejection so the next choice can make progress.
            ai::botdiag::TraceBehavior(ai, "rpg_drop", "no corrected navigation point");
            AI_VALUE(std::set<ObjectGuid>&, "ignore rpg target").insert(guidP);
            RESET_AI_VALUE(GuidPosition, "rpg target");
            return false;
        }
    }

    bool couldMove;

    if (unit && unit->GetTypeId() == TYPEID_UNIT && unit->IsMoving() && bot->GetDistance(unit) < INTERACTION_DISTANCE * 2 && unit->GetMotionMaster()->GetCurrentMovementGeneratorType() != IDLE_MOTION_TYPE)
    {

        Creature* creature = static_cast<Creature*>(unit);


        if (creature)
            if (uint32 pauseTimer = creature->GetInteractionPauseTimer())
                creature->GetMotionMaster()->PauseWaypoints(pauseTimer);
    }
    // ClosestCorrectPoint modifies movePos; do not discard the navigable point.
    couldMove = MoveTo(movePos.getMapId(), movePos.getX(), movePos.getY(), movePos.getZ(), false, false);
    ai::botdiag::TraceBehavior(ai, "rpg_move", couldMove ? "accepted" : "rejected");

    // NPC_LOS_FIX_20261101: in range but without line of sight counts as far.
    if (!couldMove && (movePos.distance(bot) > INTERACTION_DISTANCE ||
        (npcLos && !npc_los_fix::BotSeesNpc(bot, wo))))
    {
        AI_VALUE(std::set<ObjectGuid>&,"ignore rpg target").insert(AI_VALUE(GuidPosition, "rpg target"));

        RESET_AI_VALUE(GuidPosition, "rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Could not move to rpg target. Drop rpg target");
        }

        return false;
    }

    if ((ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT)) && guidP.GetWorldObject(bot->GetInstanceId()))
    {
        if (couldMove)
        {
            std::ostringstream out;
            out << "Heading to: ";
            out << chat->formatWorldobject(guidP.GetWorldObject(bot->GetInstanceId()));
            ai->TellPlayerNoFacing(GetMaster(), out);
        }
        else
        {
            std::ostringstream out;
            out << "Near: ";
            out << chat->formatWorldobject(guidP.GetWorldObject(bot->GetInstanceId()));
            ai->TellPlayerNoFacing(GetMaster(), out);
        }
    }

    return couldMove;
}

bool MoveToRpgTargetAction::isUseful()
{
    // SICKNESS_GRAVEYARD_HOLD_20261121: once a quest target is cleared, this
    // move is no longer suppressed by "travel target traveling".
    if (ResurrectionSicknessBlocksActivity(bot))
    {
        if (resurrection_sickness::VoluntaryMoveSuppressed(true, bot->IsInCombat(),
                !AI_VALUE(std::list<ObjectGuid>, "attackers targeting me").empty()))
        {
            MotionMaster* motion = bot->GetMotionMaster();
            if (motion && motion->GetCurrentMovementGeneratorType() != IDLE_MOTION_TYPE)
                ai->StopMoving();
        }
        return false;
    }

    GuidPosition guidP = AI_VALUE(GuidPosition, "rpg target");
    WorldPosition oldPosition = guidP;

    if (!guidP)
        return false;

    WorldObject* wo = guidP.GetWorldObject(bot->GetInstanceId());

    if (!wo)
    {
        RESET_AI_VALUE(GuidPosition, "rpg target");

        if (ai->HasStrategy("debug rpg", BotState::BOT_STATE_NON_COMBAT))
        {
            ai->TellPlayerNoFacing(GetMaster(), "Target could not be found. Drop rpg target");
        }
        return false;
    }

    if(MEM_AI_VALUE(WorldPosition, "current position")->LastChangeDelay() < 60)
        if (bot->IsMoving() && bot->GetMotionMaster() && bot->GetMotionMaster()->GetCurrentMovementGeneratorType() != FOLLOW_MOTION_TYPE)
            return false;

    // FOLLOWER_TURNIN_V4_20261029: only an organic follower walking to its
    // valid in-range quest taker passes while the leader travels.
    if (AI_VALUE(bool, "travel target traveling") && !FollowerTurnInActiveTarget(ai, guidP))
        return false;

    // NPC_LOS_FIX_20261101: an NPC in range but out of line of sight still
    // needs the move (only static NPCs; moving ones keep the native rule).
    if (AI_VALUE2(float, "distance", "rpg target") < INTERACTION_DISTANCE)
    {
        Unit* unit = dynamic_cast<Unit*>(wo);
        if (!npc_los_fix::IsNpc(wo) || (unit && unit->IsMoving()) || !npc_los_fix::Applies(ai, bot) ||
            npc_los_fix::BotSeesNpc(bot, wo))
            return false;
    }

    if (!AI_VALUE(bool, "can move around"))
        return false;

    // LOOT_PENDING_MOVEMENT_GUARD_20261002
    // Pending attempts are deliberately hidden from "has available loot".
    // Keep voluntary movement stopped until the attempt is resolved/released.
    if (AI_VALUE(LootObjectStack*, "available loot")->IsPendingActive())
        return false;

    if (AI_VALUE(bool, "has available loot"))
    {
        LootObject lootObject = AI_VALUE(LootObjectStack*, "available loot")->GetLoot(sPlayerbotAIConfig.lootDistance);
        if (lootObject.IsLootPossible(bot))
            return false;
    }

    return true;
}


