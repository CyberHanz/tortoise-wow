
#include "playerbot/playerbot.h"
#include "FreeMoveValues.h"
#include "PositionValue.h"
#include "Formations.h"
#include "playerbot/FollowLeaderPath.h" // STALL_UNIQUE_REWARD_20261123
#include "playerbot/ServerFacade.h"


using namespace ai;

GuidPosition FreeMoveCenterValue::Calculate()
{       
    if (ai->HasStrategy("follow", ai->GetState()) ||
        ai->HasStrategy("wander", ai->GetState()))
    {
        Unit* followTarget = AI_VALUE(Unit*, "follow target");

        if (!followTarget)
            return bot;

        //Use bot as center when follow target is on a different map.
        // MAP_AWARE_DISTANCE_20261127: this returned the follow target, so the
        // center lay on the other map: every free-move distance became the
        // map-transfer distance and the follower could neither rpg, loot nor
        // keep a trip of its own. Instance too: same map id, other instance.
        if (followTarget->GetMapId() != bot->GetMapId() || followTarget->GetInstanceId() != bot->GetInstanceId())
            return bot;

        Player* player = dynamic_cast<Player*>(followTarget);

        //Use bot as cetner when follow target is being teleported.
        if (player && player->IsBeingTeleported())
            return bot;

        //Use formation location as reference point.
        Formation* formation = AI_VALUE(Formation*, "formation");
        GuidPosition loc(followTarget->GetObjectGuid(),formation->GetLocation());

        if (Formation::IsNullLocation(loc) || loc.mapid == -1)
            return followTarget;

        //Move the location to a location around follow targets destination.
        // STALL_UNIQUE_REWARD_20261123: only while the leader is on its way (FollowLeaderPath.h).
        if (player && GetBotAI(player) && ai->IsSafe(player) &&
            follow_leader_path::ShiftCenterToPathEnd(bool(PAI_VALUE(WorldPosition, "last long move")), sServerFacade.isMoving(player)))
            loc += (PAI_VALUE(WorldPosition, "last long move") - player);

        return loc;
    }

    PositionEntry pos;

    if (ai->HasStrategy("stay", ai->GetState()) && (pos = AI_VALUE2(PositionEntry, "pos", "stay")).isSet())
        return GuidPosition(bot->GetObjectGuid(), pos.Get());

    if (ai->HasStrategy("guard", ai->GetState()) && (pos = AI_VALUE2(PositionEntry, "pos", "guard")).isSet())
        return GuidPosition(bot->GetObjectGuid(), pos.Get());

    return bot;
}

float FreeMoveRangeValue::Calculate()
{
    if (ai->HasStrategy("stay", ai->GetState()))
        return INTERACTION_DISTANCE;

    // CMaNGOS: permit the designated crowd-control target's spell range
    // instead of pinning the caster to its ordinary follow radius.
    if (AI_VALUE(Unit*, "rti cc target"))
        return ai->GetRange("spell");

    Unit* followTarget = AI_VALUE(Unit*, "follow target");

    if (!followTarget || followTarget == bot)
        return 0;

   if (ai->HasStrategy("wander", ai->GetState()))
   {
       return ai->GetRange("wandermax");
   }
   if (ai->HasStrategy("follow", ai->GetState()))
   {
       return ai->GetRange("follow");
   }
   if (ai->HasStrategy("guard", ai->GetState()))
   {
       return ai->GetRange("guard");
   }
    
   return 0;
}

bool CanFreeMoveValue::CanFreeMove(PlayerbotAI* ai, WorldPosition dest, float range)
{
    if (!dest)
        return true;

    if (!range)
        return true;

    AiObjectContext* context = ai->GetAiObjectContext();

    GuidPosition center = AI_VALUE(GuidPosition, "free move center");
    return center.distance(dest) < range;
}

bool CanFreeMoveValue::CanFreeMoveTo(PlayerbotAI* ai, WorldPosition dest)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    return CanFreeMove(ai, dest, AI_VALUE(float, "free move range"));
}

bool CanFreeMoveValue::CanFreeTarget(PlayerbotAI* ai, WorldPosition dest)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    float range = ai->HasStrategy("stay", BotState::BOT_STATE_NON_COMBAT) ? std::min(ai->GetRange("spell"), AI_VALUE(float, "free move range")) : AI_VALUE(float, "free move range");

    return CanFreeMove(ai, dest, range);
}

bool CanFreeMoveValue::CanFreeAttack(PlayerbotAI* ai, WorldPosition dest)
{
    return CanFreeMove(ai, dest, ai->GetRange("attack"));
}

bool CanFreeMoveValue::Calculate()
{
    float range = 0.0;

    if (qualifier.empty())
        range = AI_VALUE(float, "free move range");
    else
        range = ai->GetRange(qualifier);

    return CanFreeMove(ai, bot, range);
}
