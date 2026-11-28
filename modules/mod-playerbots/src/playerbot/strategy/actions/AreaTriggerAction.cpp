
#include "playerbot/playerbot.h"
#include "AreaTriggerAction.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/DeeprunTransitionDiag.h" // TEMP DRT-DIAG

using namespace ai;

bool ReachAreaTriggerAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    uint32 triggerId;

    if (ai->IsRealPlayer() || ai->IsAreaTriggerRelaySuppressed()) // Respect Turtle dungeon exit control.
    {
        // TEMP DRT-DIAG: observation only.
        if (!ai->IsRealPlayer() && drtdiag::Active(bot) &&
            drtdiag::Allow(bot, drtdiag::EV_ACTION, drtdiag::STEADY_INTERVAL_MS, 10))
            drtdiag::Out(bot, "reach_action", "ACTION_SUPPRESSED", "reason=relay_suppressed_dungeon_clear");
        return false;
    }

    WorldPacket p(event.getPacket());
    p.rpos(0);
    p >> triggerId;

    AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(triggerId);
    if(!atEntry)
        return false;

    AreaTrigger const* at = sObjectMgr.GetAreaTrigger(triggerId);
    if (!at)
    {
        WorldPacket p1(CMSG_AREATRIGGER);
        p1 << triggerId;
        p1.rpos(0);
        bot->GetSession()->HandleAreaTriggerOpcode(p1);

        return true;
    }

    if (bot->GetMapId() != atEntry->mapid || bot->GetDistance(atEntry->x, atEntry->y, atEntry->z) > sPlayerbotAIConfig.sightDistance)
    {
        ai->TellError(requester, "I won't follow: too far away");
        return true;
    }

    if (::IsPointInAreaTriggerZone(atEntry, bot->GetMapId(), bot->GetPositionX(),
        bot->GetPositionY(), bot->GetPositionZ(), 0.5f))
    {
        // TEMP DRT-DIAG: pre-call snapshot, then the unchanged call.
        bool const drt = drtdiag::Active(bot);
        drtdiag::ZoneState const drtPre = drt ? drtdiag::Zone(triggerId, bot) : drtdiag::ZoneState();
        uint32 const drtMapBefore = bot->GetMapId();
        if (drt)
            g_drtAreaTriggerResult = nullptr;

        WorldPacket triggerPacket(CMSG_AREATRIGGER);
        triggerPacket << triggerId;
        triggerPacket.rpos(0);
        bot->GetSession()->HandleAreaTriggerOpcode(triggerPacket);

        if (drt) // TEMP DRT-DIAG
            drtdiag::LogHandlerResult(bot, "reach_area_trigger", triggerId, drtPre, drtMapBefore);
        return true;
    }

    uint32 const generation = ai->GetTransitionGeneration();
    uint32 const mapId = bot->GetMapId();
    uint32 const instanceId = bot->GetInstanceId();

    // Let the core PathFinder approach the official DBC trigger center. A
    // portal center can be behind collision; the core may therefore return an
    // incomplete path ending at the closest reachable navmesh point. That is
    // valid only when the actual endpoint is inside the official trigger
    // volume. Shortcuts and maps without mmaps are never accepted here.
    PathFinder path(bot);
    if (!path.calculate(atEntry->x, atEntry->y, atEntry->z, false, false))
    {
        // TEMP DRT-DIAG: observation only.
        if (drtdiag::Active(bot) && drtdiag::Allow(bot, drtdiag::EV_ACTION, drtdiag::STEADY_INTERVAL_MS, 11))
            drtdiag::Out(bot, "reach_action", "NO_ROUTE", "reason=calculate_false trigger=%u", triggerId);
        context->GetValue<LastMovement&>("last area trigger")->Get().clear();
        ai->StopMoving();
        ai->TellError(requester, "I can't safely reach the instance portal");
        return true;
    }

    PathType const pathType = path.getPathType();
    PointsArray portalPath = path.getPath();
    Vector3 const pathEnd = path.getActualEndPosition();
    bool const safePath = !(pathType & (PATHFIND_NOPATH | PATHFIND_SHORTCUT |
        PATHFIND_NOT_USING_PATH)) && portalPath.size() >= 2 &&
        ::IsPointInAreaTriggerZone(atEntry, mapId, pathEnd.x, pathEnd.y, pathEnd.z, 0.5f) &&
        ai->IsTransitionContextCurrent(generation, mapId, instanceId);

    if (!safePath)
    {
        // TEMP DRT-DIAG: observation only.
        if (drtdiag::Active(bot) && drtdiag::Allow(bot, drtdiag::EV_ACTION, drtdiag::STEADY_INTERVAL_MS, 12))
        {
            drtdiag::ZoneState const ze = drtdiag::Zone(triggerId, mapId, pathEnd.x, pathEnd.y, pathEnd.z);
            drtdiag::Out(bot, "reach_action", "TRIGGER_NOT_REACHED",
                "reason=unsafe_path trigger=%u path_type=0x%X points=%u end=%.2f,%.2f,%.2f end_in05=%u end_in50=%u",
                triggerId, uint32(pathType), uint32(portalPath.size()), pathEnd.x, pathEnd.y, pathEnd.z,
                unsigned(ze.in05), unsigned(ze.in50));
        }
        context->GetValue<LastMovement&>("last area trigger")->Get().clear();
        ai->StopMoving();
        ai->TellError(requester, "I can't safely reach the instance portal");
        return true;
    }

    float distance = 0.0f;
    for (size_t i = 1; i < portalPath.size(); ++i)
        distance += (portalPath[i] - portalPath[i - 1]).magnitude();

    MotionMaster& mm = *bot->GetMotionMaster();
    mm.MovePath(portalPath, 0, false, false);
    const float duration = 1000.0f * distance / bot->GetSpeed(MOVE_RUN) + sPlayerbotAIConfig.reactDelay;
    ai->TellError(requester, "Wait for me");
    SetDuration(duration);
    context->GetValue<LastMovement&>("last area trigger")->Get().lastAreaTrigger = triggerId;

    // TEMP DRT-DIAG: observation only (the approach above is unchanged).
    if (drtdiag::Active(bot) && drtdiag::Allow(bot, drtdiag::EV_ACTION, drtdiag::STEADY_INTERVAL_MS, 13))
        drtdiag::Out(bot, "reach_action", "TRIGGER_NOT_REACHED",
            "reason=approach_started trigger=%u path_type=0x%X points=%u end=%.2f,%.2f,%.2f distance=%.2f",
            triggerId, uint32(pathType), uint32(portalPath.size()), pathEnd.x, pathEnd.y, pathEnd.z, distance);

    return true;
}



bool AreaTriggerAction::Execute(Event& event)
{
    LastMovement& movement = context->GetValue<LastMovement&>("last area trigger")->Get();

    uint32 triggerId = movement.lastAreaTrigger;
    movement.lastAreaTrigger = 0;

    // TEMP DRT-DIAG: evaluated before the call (the call may change the map).
    bool const drt = drtdiag::Active(bot);
    if (drt)
        drtdiag::NoteConsumed(bot);

    // Module gate: while an exit-sensitive run owns this bot, a teleport
    // trigger underfoot must NOT be relayed (the consume above still clears
    // it so the trigger cannot fire later either). Non-teleport triggers are
    // not this action's business anyway - it returns before the relay for
    // those below.
    if (ai->IsAreaTriggerRelaySuppressed())
    {
        if (drt && drtdiag::Allow(bot, drtdiag::EV_ACTION, 250, 20)) // TEMP DRT-DIAG
            drtdiag::Out(bot, "area_trigger_action", "ACTION_SUPPRESSED",
                "trigger=%u reason=relay_suppressed_dungeon_clear", triggerId);
        return false;
    }

    AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(triggerId);
    if(!atEntry)
    {
        if (drt && drtdiag::Allow(bot, drtdiag::EV_ACTION, 250, 21)) // TEMP DRT-DIAG
            drtdiag::Out(bot, "area_trigger_action", "ACTION_NOT_RUN", "trigger=%u reason=no_trigger_entry", triggerId);
        return false;
    }

    AreaTrigger const* at = sObjectMgr.GetAreaTrigger(triggerId);
    if (!at)
    {
        if (drt && drtdiag::Allow(bot, drtdiag::EV_ACTION, 250, 22)) // TEMP DRT-DIAG
            drtdiag::Out(bot, "area_trigger_action", "ACTION_NOT_RUN", "trigger=%u reason=no_trigger_template", triggerId);
        return true;
    }

    // TEMP DRT-DIAG: pre-call snapshot; the call below is unchanged.
    drtdiag::ZoneState const drtPre = drt ? drtdiag::Zone(triggerId, bot) : drtdiag::ZoneState();
    uint32 const drtMapBefore = bot->GetMapId();
    if (drt)
    {
        if (drtdiag::Allow(bot, drtdiag::EV_ACTION, 250, 23))
            drtdiag::Out(bot, "area_trigger_action", "ACTION_RUN",
                "trigger=%u in05=%u in50=%u dist=%.2f", triggerId,
                unsigned(drtPre.in05), unsigned(drtPre.in50), drtPre.dist);
        g_drtAreaTriggerResult = nullptr;
    }

    WorldPacket p(CMSG_AREATRIGGER);
    p << triggerId;
    p.rpos(0);
    bot->GetSession()->HandleAreaTriggerOpcode(p);

    if (drt) // TEMP DRT-DIAG
        drtdiag::LogHandlerResult(bot, "area_trigger_action", triggerId, drtPre, drtMapBefore);
    return true;
}
