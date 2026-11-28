
#include "playerbot/playerbot.h"
#include "ReviveFromCorpseAction.h"
#include "playerbot/PlayerbotFactory.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/FleeManager.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/TravelNode.h" // TRAVEL_GRAPH_REPAIR_20261031 (D)
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/DeadValues.h"
#include "playerbot/strategy/values/PossibleTargetsValue.h"
#include "playerbot/DeathLoopGuard.h"
#include "playerbot/AiValueMemo.h"
#include "playerbot/CorpseReclaimSafety.h"
#include "playerbot/QuestLevelingDiag.h" // TRAVEL_LIFECYCLE_20261122
#include "EnvHazardEndpoint.h" // ENV_HAZARD_ENDPOINT_20261020
#include "Maps/MoveMap.h"
#include "playerbot/TravelNavBuilder.h"
#include "playerbot/strategy/triggers/StuckTriggers.h" // GHOST_HEALER_ANCHOR_PROGRESS_20261120: IsWaitingNotStuck
#include <cstring>

using namespace ai;

static ReclaimSafetyKey GetReclaimSafetyKey(PlayerbotAI* ai, Corpse const& corpse)
{
    Player const* bot = ai->GetBot();
    return {bot, bot->GetMap(), bot->GetMapWorkGeneration(), ai->GetTransitionGeneration(),
        corpse.GetObjectGuid().GetRawValue(), corpse.GetGhostTime(), bot->GetWorldMask(),
        bot->GetLevel(), static_cast<uint32>(bot->GetDeathState()),
        bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST), env_hazard::Enabled(), env_hazard::Margin(),
        bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ()};
}

static uint64 ReclaimDecision(Player* bot)
{
#ifdef PLAYERBOT_ELUNA
    // The between-action hook can change nearby units without moving the bot.
    if (bot->GetEluna())
        return 0;
#else
    (void)bot;
#endif
    return value_memo::DecisionEpoch();
}

static thread_local ReclaimSafetyObservation reclaimSafety;

// DEATH_RECOVERY_CONSISTENCY_20261115: both corpse actions assess the
// actual ghost position, where the native reclaim handler revives the bot.
static bool IsSafeReclaimPosition(Player* bot, AiObjectContext* context, WorldPosition const* landing = nullptr)
{
    WorldPosition const position = landing ? *landing : WorldPosition(bot);
    if (landing ? PossibleTargetsValue::HasResurrectionAggroAt(bot, position) : PossibleTargetsValue::HasReclaimAggro(bot))
        return false;

    if (!env_hazard::Enabled())
        return true;

    float const margin = env_hazard::Margin();
    std::vector<env_hazard::Circle> hazards;
    env_hazard::Collect(bot, AI_VALUE(std::list<HazardPosition>, "hazards"),
        position.getX(), position.getY(), margin, hazards);
    return env_hazard::Clearance({position.getX(), position.getY(), position.getZ()}, hazards,
        margin) >= 0.0f;
}

// GRAVEYARD_SAFETY_FIX_20261115: live checks are only for activation.
// A landing on another map can only be assessed against the read-only grid.
static bool IsSafeSpiritHealerActivation(Player* bot, AiObjectContext* context,
    WorldSafeLocsEntry const* corpseGrave)
{
    WorldPosition const interaction(bot);
    WorldPosition const landing = GetSpiritHealerLanding(bot, corpseGrave, interaction);
    if (IsUnsafeHealerLanding(bot, landing))
        return false;

    if (landing.getMapId() == interaction.getMapId() && landing.getX() == interaction.getX() &&
        landing.getY() == interaction.getY() && landing.getZ() == interaction.getZ())
        return IsSafeReclaimPosition(bot, context);

    return landing.getMapId() != bot->GetMapId() || IsSafeReclaimPosition(bot, context, &landing);
}

// GRAVEYARD_SAFETY_FIX_20261115: only probed on a failed healer attempt
// after an exhausted run. Check the end of a native walk path, not a
// straight-line distance or an unloaded map.
static bool CanResumeCorpseRun(Player* bot, AiObjectContext* context, Corpse const* corpse)
{
    if (!corpse || corpse->GetMapId() != bot->GetMapId() || corpse->GetInstanceId() != bot->GetInstanceId())
        return false;

    if (corpse->IsWithinDistInMap(bot, CORPSE_RECLAIM_RADIUS, true) && IsSafeReclaimPosition(bot, context))
        return true;

    WorldPosition const body(corpse);
    std::vector<WorldPosition> const path = body.getPathStepFrom(WorldPosition(bot), bot, true);
    return path.size() >= 2 && body.isPathTo(path, 2.0f) &&
        IsSafeReclaimPosition(bot, context, &path.back());
}

bool ReviveFromCorpseAction::isUseful()
{
    // A saved/commanded stay strategy must not prevent a ghost reclaiming.
    return bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) || MovementAction::isUseful();
}

bool ReviveFromCorpseAction::Execute(Event& event)
{
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    Player* master = ai->GetGroupMaster();
    Corpse* corpse = bot->GetCorpse();

    // follow master when master revives
    WorldPacket& p = event.getPacket();
    if (!p.empty() && p.GetOpcode() == CMSG_RECLAIM_CORPSE && master && !corpse && sServerFacade.IsAlive(bot))
    {
        if (sServerFacade.IsDistanceLessThan(AI_VALUE2(float, "distance", "master target"), sPlayerbotAIConfig.farDistance))
        {
            std::string defaultMovementStrategy = ai->GetDefaultMovementStrategy();

            if (!ai->HasStrategy(defaultMovementStrategy, BotState::BOT_STATE_NON_COMBAT))
            {
                ai->TellPlayerNoFacing(requester, "Welcome back!", PlayerbotSecurityLevel::PLAYERBOT_SECURITY_ALLOW_ALL, false);
                ai->ChangeStrategy("+" + defaultMovementStrategy + ",-stay", BotState::BOT_STATE_NON_COMBAT);
                return true;
            }
        }
    }

    if (!corpse)
        return false;

    bool const consistentRecovery = UsesConsistentDeathRecovery(ai);
    if (consistentRecovery)
    {
        if (!bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) ||
            !corpse->IsWithinDistInMap(bot, CORPSE_RECLAIM_RADIUS, true))
            return false;

        if (AI_VALUE(bool, "should spirit healer"))
        {
            // RECOVERY_DESTINATION_LATCH_20261121: already inside reclaim range.
            // A safe corpse wins over the healer. An unsafe landing still waits.
            if (!IsSafeReclaimPosition(bot, context))
                return false;
        }
    }

    // Death loop guard: FindCorpseAction judged this corpse run unsafe and
    // handed the decision to the spirit healer. Do not reclaim among the mobs
    // through the "corpse near" trigger in the meantime.
    if (!consistentRecovery && sPlayerbotAIConfig.deathLoop.enabled && !ai->HasActivePlayerMaster() &&
        AI_VALUE(DeathLoopState*, "death loop")->IsSpiritHealerCommitted())
        return false;

    auto isSafeToReclaim = [&](ReclaimSafetyKey const& key)
    {
        auto const observed = reclaimSafety.Take(key, ReclaimDecision(bot), value_memo::ExecutionSerial());
        return observed ? *observed : IsSafeReclaimPosition(bot, context);
    };

    if (corpse->GetGhostTime() + bot->GetCorpseReclaimDelay(corpse->GetType() == CORPSE_RESURRECTABLE_PVP) > time(nullptr))
    {
        if (consistentRecovery && !isSafeToReclaim(GetReclaimSafetyKey(ai, *corpse)))
            return false;

        int64 wait = corpse->GetGhostTime() + bot->GetCorpseReclaimDelay(corpse->GetType() == CORPSE_RESURRECTABLE_PVP) - time(nullptr);
        sLog.outDetail("[BOT CORPSE] %s: revive from corpse - reclaim delay not elapsed (%llds left), waiting at corpse",
            bot->GetName(), (long long)wait);

        // Stable death-state behaviour: we are already at the corpse and merely
        // waiting for the authoritative core reclaim timer. Do not let the dead
        // strategy fall through to another destination meanwhile.
        ai->StopMoving();
        return true;
    }

    if (master && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
    {
        //Revive with master.
        if (bot != master && sServerFacade.UnitIsDead(master) && master->GetCorpse() && sServerFacade.IsDistanceLessThan(AI_VALUE2(float, "distance", "master target"), sPlayerbotAIConfig.farDistance))
        {
            sLog.outDetail("[BOT CORPSE] %s: revive from corpse - BLOCKED: master is dead & nearby, waiting to revive together", bot->GetName());
            return false;
        }
    }

    ReclaimSafetyKey checkedPosition{};
    uint64 const reclaimAction = value_memo::ExecutionSerial();
    if (consistentRecovery)
    {
        checkedPosition = GetReclaimSafetyKey(ai, *corpse);
        if (!isSafeToReclaim(checkedPosition))
            return false;
    }

    sLog.outDetail("[BOT CORPSE] %s: revive from corpse - RECLAIMING corpse now", bot->GetName());
    sLog.outDetail("Bot #%d %s:%d <%s> revives at body", bot->GetGUIDLow(), bot->GetTeam() == ALLIANCE ? "A" : "H", bot->GetLevel(), bot->GetName());

    ai->StopMoving();
    if (consistentRecovery)
    {
        // StopMoving processes a native movement packet. If it changes the
        // landing point or interrupts ghost recovery, validate again.
        Corpse const* currentCorpse = bot->GetCorpse();
        if (!bot->IsInWorld() || bot->IsBeingTeleported() || !currentCorpse || currentCorpse != corpse ||
            !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
            return false;

        if ((reclaimAction != value_memo::ExecutionSerial() || !(checkedPosition == GetReclaimSafetyKey(ai, *currentCorpse))) &&
            !IsSafeReclaimPosition(bot, context))
            return false;
    }
    WorldPacket packet(CMSG_RECLAIM_CORPSE);
    packet << bot->GetObjectGuid();
    bot->GetSession()->HandleReclaimCorpseOpcode(packet);

    if (!sServerFacade.IsAlive(bot))
        return false;

    SET_AI_VALUE(bool, "corpse run", false);
    // Deliberately NOT resetting "death count" here. BestGraveyardValue only
    // switches to a graveyard outside the current zone once the count reaches
    // DEATH_COUNT_BEFORE_TRYING_ANOTHER_GRAVEYARD - but a bot resurrecting is
    // exactly the moment the count has to survive. Resetting here pinned it at
    // 1 forever, so the escape hatch was unreachable and bots that died inside
    // an enemy town (Razor Hill, Aerie Peak) resurrected into the same guards
    // indefinitely. The count is still cleared by XpGainAction, i.e. once the
    // bot is alive and earning again.
    sPlayerbotAIConfig.logEvent(ai, "ReviveFromCorpseAction");

    return true;
}

// Read-only geometry test on the corpse's map. PathInfo's unit-less
// constructor cannot calculate a route in this core; use the existing bounded
// unit-less builder without creating a unit/map object. The query is local to
// one entrance-selection pass, reused across candidates, then released.
static float CorpseEntrancePathLength(WorldLocation const& landing, Corpse const& corpse, dtNavMeshQuery& query)
{
    if (landing.mapId != corpse.GetMapId())
        return -1.0f;

    auto* manager = MMAP::MMapFactory::createOrGetMMapManager();
    float const grid = 533.33333f;
    int const ax = std::max(0, int(32.0f - std::max(landing.y, corpse.GetPositionY()) / grid) - 1);
    int const bx = std::min(63, int(32.0f - std::min(landing.y, corpse.GetPositionY()) / grid) + 1);
    int const ay = std::max(0, int(32.0f - std::max(landing.x, corpse.GetPositionX()) / grid) - 1);
    int const by = std::min(63, int(32.0f - std::min(landing.x, corpse.GetPositionX()) / grid) + 1);
    for (int x = ax; x <= bx; ++x)
        for (int y = ay; y <= by; ++y)
            manager->loadMap(landing.mapId, x, y);

    dtNavMesh const* mesh = manager->GetNavMesh(landing.mapId);
    if (!mesh)
        return -1.0f;
    auto read = mesh->acquireRead();
    // The movement query's 3072-node pool can truncate a valid long wing.
    // Keep that shared query unchanged; bound this one-off geometry check.
    if (query.getAttachedNavMesh() != mesh && dtStatusFailed(query.init(mesh, 8192)))
        return -1.0f;
    dtQueryFilter filter;
    // Native player walking/swimming filter inside an instance: no overworld
    // machine-driven steep-slope exclusion and no lava/slime shortcut.
    filter.setIncludeFlags(NAV_GROUND | NAV_WATER);
    filter.setExcludeFlags(0);
    TravelNav::Result const path = TravelNav::Build(&query,
        {landing.x, landing.y, landing.z},
        {corpse.GetPositionX(), corpse.GetPositionY(), corpse.GetPositionZ()},
        5.0f, 12, 3.0f, &filter);
    return path.complete ? path.length : -1.0f;
}

static std::pair<bool, float> CorpseEntranceRank(WorldLocation const& landing, Corpse const& corpse, dtNavMeshQuery& query)
{
    float const distance = CorpseEntrancePathLength(landing, corpse, query);
    if (distance >= 0.0f)
        return {false, distance};

    // A complete route identifies connected wings, but is not an entry
    // prerequisite: lava/off-mesh/transport corpses or missing mmaps may have
    // no walk route. Fall back to the native landing nearest the corpse in
    // 3D, never the exterior door nearest the ghost.
    float const dx = landing.x - corpse.GetPositionX();
    float const dy = landing.y - corpse.GetPositionY();
    float const dz = landing.z - corpse.GetPositionZ();
    return {true, std::sqrt(dx * dx + dy * dy + dz * dz)};
}

bool FindCorpseAction::RecoverInstanceCorpse(Corpse const& corpse)
{
    auto& route = m_instanceRecovery;
    // Another native movement owner may temporarily suppress portal relays.
    // Defer rather than treating its cancellation as a failed corpse route.
    if (ai->IsAreaTriggerRelaySuppressed())
    {
        route.transitionRequested = false;
        route.bestDistance = -1.0f;
        return false;
    }
    if (route.corpseId != corpse.GetGUIDLow() || route.released != corpse.GetGhostTime() ||
        route.corpseMapId != corpse.GetMapId() || route.corpseX != corpse.GetPositionX() ||
        route.corpseY != corpse.GetPositionY() || route.corpseZ != corpse.GetPositionZ() ||
        route.mapId != bot->GetMapId() || route.instanceId != bot->GetInstanceId())
    {
        route = {};
        route.corpseId = corpse.GetGUIDLow();
        route.released = corpse.GetGhostTime();
        route.corpseMapId = corpse.GetMapId();
        route.corpseX = corpse.GetPositionX();
        route.corpseY = corpse.GetPositionY();
        route.corpseZ = corpse.GetPositionZ();
        route.mapId = bot->GetMapId();
        route.instanceId = bot->GetInstanceId();

        // Use Turtle's teleport table, not the zero-valued CMaNGOS DBC
        // destination compatibility fields. Match the same dungeon ancestry
        // that HandleAreaTriggerOpcode authorizes for a released ghost.
        std::set<uint32> visited;
        dtNavMeshQuery entranceQuery;
        for (uint32 mapId = corpse.GetMapId(); mapId && visited.insert(mapId).second;)
        {
            MapEntry const* map = sMapStorage.LookupEntry<MapEntry>(mapId);
            if (!map || !map->IsDungeon())
                break;
            std::pair<bool, float> nearest{true, std::numeric_limits<float>::max()};
            for (auto const& entry : sObjectMgr.GetAreaTriggersMap())
            {
                AreaTriggerEntry const& trigger = entry.second;
                if (trigger.mapid != bot->GetMapId())
                    continue;
                AreaTriggerTeleport const* teleport = sObjectMgr.GetAreaTriggerTeleport(entry.first);
                if (!teleport || teleport->destination.mapId != mapId)
                    continue;
                // Match the actual native landing, including linked-dungeon
                // redirection. A nearby exterior door may lead to another wing.
                AreaTriggerTeleport const* landing = teleport;
                if (teleport->destination.mapId != corpse.GetMapId())
                    landing = sObjectMgr.GetMapEntranceTrigger(corpse.GetMapId());
                if (!landing || landing->destination.mapId != corpse.GetMapId())
                    continue;
                auto const rank = CorpseEntranceRank(landing->destination, corpse, entranceQuery);
                if (rank < nearest || (rank == nearest && entry.first < route.triggerId))
                {
                    nearest = rank;
                    route.triggerId = entry.first;
                }
            }
            if (route.triggerId)
                break;
            mapId = map->parent;
        }
    }

    auto fail = [&]()
    {
        if (!route.blocked)
        {
            route.blocked = true;
            ai->StopMoving();
            if (GetMaster())
                ai->TellError(GetMaster(), "I cannot reach or enter my corpse's instance. Say 'corpse run' to retry.");
        }
        return false;
    };
    if (route.blocked)
        return false;

    AreaTriggerEntry const* entrance = sObjectMgr.GetAreaTrigger(route.triggerId);
    if (!entrance || entrance->mapid != bot->GetMapId())
        return fail();

    if (route.transitionRequested)
        return ai->HasPendingTransition() ? true : fail();

    float const distance = bot->GetDistance(entrance->x, entrance->y, entrance->z);
    time_t const now = time(nullptr);
    if (route.bestDistance < 0.0f || distance <= route.bestDistance - 2.0f)
    {
        route.bestDistance = distance;
        route.lastProgress = now;
    }
    if (now - route.lastProgress >= 30)
        return fail();

    if (distance <= sPlayerbotAIConfig.sightDistance)
    {
        // The existing controller validates the portal volume/path and owns
        // its six-attempt/15-second entry limit. Never reopen it automatically.
        route.transitionRequested = true;
        ai->RequestUrgentTransition(route.triggerId);
        return true;
    }
    if (bot->IsMoving())
        return true;
    if (MoveTo(entrance->mapid, entrance->x, entrance->y, entrance->z, false, false))
    {
        route.moveFailures = 0;
        return true;
    }
    if (++route.moveFailures >= 2)
        return fail();
    SetDuration(sPlayerbotAIConfig.reactDelay);
    return false;
}

bool FindCorpseAction::Execute(Event& event)
{
    if (bot->InBattleGround())
        return false;

    Corpse* corpse = bot->GetCorpse();
    if (!corpse)
    {
        sLog.outDetail("[BOT CORPSE] %s: find corpse - no corpse, abort", bot->GetName());
        return false;
    }

    // Instance entry resurrects through the native portal handler. Do not
    // interpret a missing cross-map travel-graph path as a healer failure.
    MapEntry const* corpseMap = sMapStorage.LookupEntry<MapEntry>(corpse->GetMapId());
    if (!ai->IsRealPlayer() && !bot->IsHardcore() && bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) &&
        bot->GetMapId() != corpse->GetMapId() && corpseMap && corpseMap->IsDungeon())
        return RecoverInstanceCorpse(*corpse);

    bool const consistentRecovery = UsesConsistentDeathRecovery(ai);
    bool const trackRecovery = CorpseRunIsTracked(bot);
    if (consistentRecovery &&
        (!bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) || AI_VALUE(bool, "should spirit healer")))
        return false;

    if (trackRecovery && !consistentRecovery && AI_VALUE(bool, "should spirit healer"))
        return false;

    // A corpse-run command also authorizes release while a living master is
    // nearby. Released ghosts always recover independently of the master.
    bool manualCorpseRun = AI_VALUE(bool, "corpse run");

    Player* master = ai->GetGroupMaster();
    // An unreleased body can wait for a nearby master's resurrection spell.
    // Once released, recover the bot's own corpse even if its master is nearby.
    if (master && !manualCorpseRun && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
    {
        float masterTargetDist = AI_VALUE2(float, "distance", "master target");
        if (!GetBotAI(master) && sServerFacade.IsDistanceLessThan(masterTargetDist, sPlayerbotAIConfig.farDistance))
        {
            sLog.outDetail("[BOT CORPSE] %s: find corpse - BLOCKED: real-player master within farDistance (dist=%.1f < %.1f). Waiting for master to resurrect. Say 'corpse run' to override.",
                bot->GetName(), masterTargetDist, sPlayerbotAIConfig.farDistance);
            return false;
        }
    }

    WorldPosition botPos(bot), corpsePos(corpse), moveToPos = corpsePos, masterPos(master);
    float reclaimDist = CORPSE_RECLAIM_RADIUS - 5.0f;
    float corpseDist = botPos.distance(corpsePos);

    //If player fell through terrain move corpse to player position.
    if (IsRealPlayer(bot) && botPos.getMapId() == moveToPos.getMapId())
    {
        //Try to correct the position upward.
        if (!moveToPos.ClosestCorrectPoint(5.0f, 500.0f, bot->GetInstanceId()))
        {
            //Revive in place.
            corpse->Relocate(botPos.getX(), botPos.getY(), botPos.getZ());
            corpsePos = corpse;
            corpseDist = botPos.distance(corpsePos);
        }
        else
        {
            corpse->Relocate(moveToPos.getX(), moveToPos.getY(), moveToPos.getZ());
            corpsePos = corpse;
            corpseDist = botPos.distance(corpsePos);
        }
    }

    std::time_t const now = time(nullptr);
    int64 deadTime = now - corpse->GetGhostTime();
    bool const atCorpse = corpse->IsWithinDistInMap(bot, CORPSE_RECLAIM_RADIUS, true);
    DeathLoopState* recovery = nullptr;
    bool unsafeReclaim = false;
    bool moveToMaster = !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) &&
        master && master != bot && masterPos.fDist(corpsePos) < reclaimDist;
    if (consistentRecovery)
    {
        recovery = AI_VALUE(DeathLoopState*, "death loop");
        recovery->BeginRecovery(corpse->GetGUIDLow(), corpse->GetGhostTime());
        if (corpse->IsWithinDistInMap(bot, CORPSE_RECLAIM_RADIUS, true))
        {
            ReclaimSafetyKey const checkedPosition = GetReclaimSafetyKey(ai, *corpse);
            unsafeReclaim = !IsSafeReclaimPosition(bot, context);
            bool const yieldToReclaim = !moveToMaster || botPos.fDist(masterPos) < sPlayerbotAIConfig.spellDistance;
            if (unsafeReclaim || yieldToReclaim)
                reclaimSafety.Record(checkedPosition, !unsafeReclaim, ReclaimDecision(bot), value_memo::ExecutionSerial());

            if (!unsafeReclaim && yieldToReclaim)
                return false;

            bool const canEscalate = unsafeReclaim && !recovery->IsCorpseFallbackActive() &&
                sPlayerbotAIConfig.deathLoop.enabled;
            // GENERIC_DANGER_ESCAPE_FIX_20261115: if both sites are unsafe,
            // start bounded recovery now. The healer still checks its landing.
            if (canEscalate && IsUnsafeHealerLanding(bot, corpsePos))
            {
                WorldSafeLocsEntry const* grave = GetSpiritHealerCorpseGrave(bot);
                if (grave && IsUnsafeHealerLanding(bot, WorldPosition(grave)))
                {
                    recovery->CommitSpiritHealer();
                    RESET_AI_VALUE(bool, "should spirit healer");
                    return true;
                }
            }

            if (canEscalate && deadTime > 8 * MINUTE &&
                recovery->ZoneAt(corpse->GetMapId(), corpse->GetPositionX(), corpse->GetPositionY(),
                    now, sPlayerbotAIConfig.deathLoop.avoidRadius))
            {
                sLog.outDetail("[BOT CORPSE] %s: find corpse - deadTime>8min, hostiles at corpse inside death loop zone, using spirit healer", bot->GetName());
                Log::Instance().out(LOG_BOT_DIAG, "[DeathLoop] bot=%s guid=%u corpse_run=unsafe action=spirit_healer", bot->GetName(), bot->GetGUIDLow());
                recovery->CommitSpiritHealer();
                RESET_AI_VALUE(bool, "should spirit healer");
                return true;
            }
        }

        if (!recovery->ContinueCorpseFallback(corpseDist, now, atCorpse))
        {
            RESET_AI_VALUE(bool, "should spirit healer");
            return false;
        }
    }
    else if (trackRecovery)
    {
        recovery = AI_VALUE(DeathLoopState*, "death loop");
        recovery->BeginRecovery(corpse->GetGUIDLow(), corpse->GetGhostTime());
        if (!recovery->ContinueCorpseFallback(corpseDist, now, atCorpse))
        {
            RESET_AI_VALUE(bool, "should spirit healer");
            return false;
        }
    }

    moveToMaster = moveToMaster && !unsafeReclaim;

    sLog.outDetail("[BOT CORPSE] %s: find corpse - corpseDist=%.1f reclaimDist=%.1f reactDist=%.1f moveToMaster=%d deadTime=%llds",
        bot->GetName(), corpseDist, reclaimDist, sPlayerbotAIConfig.reactDistance, moveToMaster ? 1 : 0, (long long)deadTime);

    // ENV_HAZARD_ENDPOINT_20261020: the yield below revives the bot where
    // the ghost stands. If that spot is inside a harmful trap / hazard memory
    // and a strictly safe spot exists within reclaim range, walk there first
    // (ghosts take no damage); the next step yields from the safe spot. With
    // no safe spot in range the native yield is kept (never blocks a revive).
    bool hzRelocate = false;
    WorldPosition hzSafePos;
    if (env_hazard::Enabled() && corpseDist < reclaimDist && !moveToMaster &&
        botPos.getMapId() == corpsePos.getMapId())
    {
        env_hazard::Point const hzCenter = { corpsePos.getX(), corpsePos.getY(), corpsePos.getZ() };
        env_hazard::Point const hzNative = { botPos.getX(), botPos.getY(), botPos.getZ() };
        float const hzAngle = corpseDist > 0.1f ?
            std::atan2(botPos.getY() - corpsePos.getY(), botPos.getX() - corpsePos.getX()) : 0.0f;
        float const hzRing = std::min(std::max(corpseDist, 8.0f), reclaimDist - 2.0f); // stays strictly inside the yield range
        uint64 const hzKey = (uint64(corpse->GetGUIDLow()) << 2) | 3u;
        float hx, hy, hz;
        env_hazard::Pick hzHow = env_hazard::Pick::NoHazard;
        if (env_hazard::AdjustEndPoint(bot, AI_VALUE(std::list<HazardPosition>, "hazards"), m_envHazardCache,
                hzKey, hzCenter, hzNative, hzAngle, hzRing, reclaimDist - 2.0f, hx, hy, hz, &hzHow) &&
            (hzHow == env_hazard::Pick::Rotated || hzHow == env_hazard::Pick::PushedOut))
        {
            hzSafePos = WorldPosition(corpsePos.getMapId(), hx, hy, hz, 0.0f);
            float const hzGround = hzSafePos.getHeight();
            if (hzGround > -10000.0f && std::fabs(hzGround - hz) < 10.0f) // INVALID_HEIGHT guard
                hzSafePos.setZ(hzGround);
            hzRelocate = true;
        }
    }

    //Should we ressurect? If so, return false.
    if (!consistentRecovery && corpseDist < reclaimDist && !hzRelocate)
    {
        if (moveToMaster) //We are near master.
        {
            if (botPos.fDist(masterPos) < sPlayerbotAIConfig.spellDistance)
            {
                sLog.outDetail("[BOT CORPSE] %s: find corpse - within reclaimDist & near master, yielding to revive-from-corpse", bot->GetName());
                return false;
            }
        }
        else if (deadTime > 8 * MINUTE) //We have walked too long already.
        {
            // Death loop guard: the 8 minute rule revives even with hostiles
            // around, which is exactly how a bot keeps dying at one corpse.
            // Inside an active death loop zone, and only when hostiles are
            // really there, give the corpse run up for the spirit healer
            // instead (another graveyard, see BestGraveyardValue). Without
            // hostiles the normal revive below goes ahead.
            if (sPlayerbotAIConfig.deathLoop.enabled && !ai->HasActivePlayerMaster())
            {
                DeathLoopState* deathLoop = AI_VALUE(DeathLoopState*, "death loop");
                if (deathLoop->ZoneAt(corpse->GetMapId(), corpse->GetPositionX(), corpse->GetPositionY(),
                    time(nullptr), sPlayerbotAIConfig.deathLoop.avoidRadius))
                {
                    std::list<ObjectGuid> units = AI_VALUE(std::list<ObjectGuid>, "possible targets no los");
                    if (botPos.getUnitsAggro(units, bot) > 0)
                    {
                        sLog.outDetail("[BOT CORPSE] %s: find corpse - deadTime>8min, hostiles at corpse inside death loop zone, using spirit healer", bot->GetName());
                        Log::Instance().out(LOG_BOT_DIAG, "[DeathLoop] bot=%s guid=%u corpse_run=unsafe action=spirit_healer", bot->GetName(), bot->GetGUIDLow());
                        deathLoop->CommitSpiritHealer();
                        return true; // "should spirit healer" takes over on the next tick
                    }
                }
            }

            sLog.outDetail("[BOT CORPSE] %s: find corpse - within reclaimDist & deadTime>8min, yielding to revive-from-corpse", bot->GetName());
            return false;
        }
        else
        {
            std::list<ObjectGuid> units = AI_VALUE(std::list<ObjectGuid>, "possible targets no los");

            if (botPos.getUnitsAggro(units, bot) == 0) //There are no mobs near.
            {
                sLog.outDetail("[BOT CORPSE] %s: find corpse - within reclaimDist & no mobs near, yielding to revive-from-corpse", bot->GetName());
                return false;
            }
        }
    }

    //If we are getting close move to a save ressurrection spot instead of just the corpse.
    if (corpseDist < sPlayerbotAIConfig.reactDistance)
    {
        if (moveToMaster)
        {
            if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            {
                std::ostringstream out;
                out << "Moving to revive near master.";
                ai->TellPlayerNoFacing(GetMaster(), out);
            }
            moveToPos = masterPos;
        }
        else
        {
            FleeManager manager(bot, reclaimDist, 0.0, urand(0, 1), moveToPos);

            bool const useful = manager.isUseful();
            if (useful || unsafeReclaim)
            {
                float rx, ry, rz;
                if (useful && manager.CalculateDestination(&rx, &ry, &rz))
                {
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                    {
                        std::ostringstream out;
                        out << "Moving to revive some where safe.";
                        ai->TellPlayerNoFacing(GetMaster(), out);
                    }
                    moveToPos = WorldPosition(moveToPos.getMapId(), rx, ry, rz, 0.0);
                }
                else if (!moveToPos.GetReachableRandomPointOnGround(bot, reclaimDist, urand(0, 1)))
                {
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                    {
                        std::ostringstream out;
                        out << "Moving to revive at corpse.";
                        ai->TellPlayerNoFacing(GetMaster(), out);
                    }
                    moveToPos = corpsePos;
                }
            }
        }
    }
    else
    {
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            std::ostringstream out;
            out << "Moving towards corpse.";
            ai->TellPlayerNoFacing(GetMaster(), out);
        }
    }

    if (hzRelocate) // ENV_HAZARD_ENDPOINT_20261020
        moveToPos = hzSafePos;

    //Actual mobing part.
    bool moved = false;

    // Every released ghost walks its recovery route, regardless of account
    // classification or activity scaling.
    if (!bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) &&
        !consistentRecovery && !sRandomPlayerbotMgr.UsesNativeMovementOnly(bot) &&
        !ai->AllowActivity(DETAILED_MOVE_ACTIVITY) && !ai->HasPlayerNearby(moveToPos))
    {
        uint32 delay = sServerFacade.GetDistance2d(bot, corpse) / bot->GetSpeed(MOVE_RUN); //Time a bot would take to travel to it's corpse.
        delay = std::min(delay, uint32(10 * MINUTE)); //Cap time to get to corpse at 10 minutes.

        if (deadTime > delay)
        {
            sLog.outDetail("[BOT CORPSE] %s: find corpse - no detailed-move activity, teleporting to corpse (deadTime=%llds > delay=%us)",
                bot->GetName(), (long long)deadTime, delay);
            bot->GetMotionMaster()->Clear();
            bot->TeleportTo(moveToPos.getMapId(), moveToPos.getX(), moveToPos.getY(), moveToPos.getZ(), 0);
            if (IsRealPlayer(bot))
                bot->SendHeartBeat();
        }
        else
        {
            sLog.outDetail("[BOT CORPSE] %s: find corpse - no detailed-move activity, waiting out teleport delay (deadTime=%llds < delay=%us)",
                bot->GetName(), (long long)deadTime, delay);
        }

        moved = true;
    }
    else
    {
        // A healer spline is not progress toward the corpse. Retarget instead
        // of riding it until it ends and then turning around.
        bool const ridingHealer = recovery && recovery->HealerWalkActive();
#ifndef MANGOSBOT_ZERO
        if (bot->IsMovingIgnoreFlying() && !ridingHealer)
            moved = true;
#else
        if (bot->IsMoving() && !ridingHealer)
            moved = true;
#endif
        if (moved)
        {
            sLog.outDetail("[BOT CORPSE] %s: find corpse - already moving towards corpse", bot->GetName());
            if (recovery)
                recovery->NoteCorpseMove(true, now);
        }
        else
        {

            moved = MoveTo(moveToPos.getMapId(), moveToPos.getX(), moveToPos.getY(), moveToPos.getZ(), false, false);
            sLog.outDetail("[BOT CORPSE] %s: find corpse - MoveTo(%.1f,%.1f,%.1f) returned %s",
                bot->GetName(), moveToPos.getX(), moveToPos.getY(), moveToPos.getZ(), moved ? "true" : "false");

            if (recovery)
            {
                if (moved)
                    recovery->NoteCorpseWalk();
                recovery->NoteCorpseMove(moved, now);
                if (recovery->NeedsHealerAfterCorpseFailure())
                    RESET_AI_VALUE(bool, "should spirit healer");
            }
        }
    }

    return moved;
}

bool FindCorpseAction::isUseful()
{
    if (bot->InBattleGround())
        return false;

    return bot->GetCorpse();
}

bool SpiritHealerAction::Execute(Event& event)
{
    // TRAVEL_LIFECYCLE_20261122: revalidate queued/direct requests against
    // native life state before reading a stale corpse, path or recovery latch.
    if (bot->IsAlive())
    {
        m_healerApproach = SpiritHealerApproach{};
        if (QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()))
            Log::Instance().out(LOG_BOT_DIAG, "[TravelLifecycle] bot=%s guid=%u event=healer_rejected reason=alive ghost=%u ai_state=%u",
                bot->GetName(), bot->GetGUIDLow(), bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) ? 1u : 0u, uint32(ai->GetState()));
        return false;
    }
    Player* requester = event.getOwner() ? event.getOwner() : GetMaster();
    Corpse* corpse = bot->GetCorpse();
    bool const consistentRecovery = UsesConsistentDeathRecovery(ai);
    if (!consistentRecovery)
        m_healerApproach.ResetAnchor();
    if (!bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) ||
        (!consistentRecovery && !corpse && !CorpseRunIsTracked(bot)))
    {
        ai->TellPlayerNoFacing(requester, "I am not a spirit");
        return false;
    }

    DeathLoopState* recovery = nullptr;
    if (consistentRecovery)
    {
        recovery = AI_VALUE(DeathLoopState*, "death loop");
        recovery->BeginRecovery(corpse ? corpse->GetGUIDLow() : 0, corpse ? corpse->GetGhostTime() : 0);
        if (recovery->IsCorpseFallbackActive() || !recovery->CanRetryHealer(time(nullptr)))
        {
            m_healerApproach.ResetAnchor();
            return false;
        }

        m_healerApproach.BeginRecovery(corpse ? corpse->GetGUIDLow() : 0,
            corpse ? corpse->GetGhostTime() : 0, bot->GetMapWorkGeneration());
    }
    else if (CorpseRunIsTracked(bot))
    {
        recovery = AI_VALUE(DeathLoopState*, "death loop");
        recovery->BeginRecovery(corpse ? corpse->GetGUIDLow() : 0, corpse ? corpse->GetGhostTime() : 0);
        if (!recovery->CanRetryHealer(time(nullptr)))
        {
            m_healerApproach.ResetAnchor();
            return false;
        }
    }

    auto healerFailed = [&](bool unsafeLanding = false)
    {
        m_healerApproach.ResetAnchor();
        if (recovery)
        {
            recovery->NoteHealerFailure(time(nullptr), unsafeLanding);
            if (recovery->IsCorpseFallbackExhausted())
                recovery->ObserveCorpseRetry(CanResumeCorpseRun(bot, context, bot->GetCorpse()));
            RESET_AI_VALUE(bool, "should spirit healer");
        }
        return false;
    };

    auto noteHealerWalk = [&]()
    {
        if (recovery)
            recovery->NoteHealerWalk();
    };

    GuidPosition grave = corpse ? AI_VALUE(GuidPosition, "best graveyard") :
        AI_VALUE2(GuidPosition, "graveyard", "self");
    if (!grave && !consistentRecovery)
    {
        sLog.outDetail(
            "ERROR: no graveyard in SpiritHealerAction for bot #%d %s:%d <%s>",
            bot->GetGUIDLow(),
            bot->GetTeam() == ALLIANCE ? "A" : "H",
            bot->GetLevel(),
            bot->GetName()
        );
        return healerFailed();
    }

    // OMaNGOS production fix: the WorldSafeLoc graveyard anchor is not
    // necessarily the Spirit Healer's actual position. Some healers are
    // several yards away from the anchor, outside interaction range.
    Unit* nearestSpiritHealer = nullptr;
    float nearestSpiritHealerDist = 1000000.0f;
    WorldSafeLocsEntry const* corpseGrave = consistentRecovery ? GetSpiritHealerCorpseGrave(bot) : nullptr;
    std::optional<bool> safeActivation;
    struct ApproachCandidate
    {
        Creature* healer = nullptr;
        float distance = std::numeric_limits<float>::max();
    };
    std::array<ApproachCandidate, 2> approaches{};
    bool trackedHealerVisible = false;
    bool healerAtAnchorVisible = false;
    std::time_t const now = time(nullptr);

    std::list<ObjectGuid> npcs = AI_VALUE(std::list<ObjectGuid>, "nearest npcs");
    for (std::list<ObjectGuid>::iterator i = npcs.begin(); i != npcs.end(); ++i)
    {
        Unit* unit = ai->GetUnit(*i);
        if (!unit || !unit->HasFlag(UNIT_NPC_FLAGS, UNIT_NPC_FLAG_SPIRITHEALER))
            continue;

        // SPIRIT_HEALER_APPROACH_FIX_20261115: keep interaction and approach
        // candidates separate. A nearer NPC outside 3D range cannot hide
        // one the ghost could use immediately.
        if (consistentRecovery)
        {
            Creature* candidate = unit->ToCreature();
            if (!candidate || !candidate->IsInMap(bot))
                continue;

            if (grave && candidate->GetMapId() == grave.getMapId() &&
                std::hypot(candidate->GetPositionX() - grave.getX(), candidate->GetPositionY() - grave.getY()) <= 60.0f)
                healerAtAnchorVisible = true;

            char const* failure = nullptr;
            if (bot->CanInteractWithNPC(candidate, UNIT_NPC_FLAG_SPIRITHEALER, &failure))
            {
                float const distance = bot->GetDistance(candidate, SizeFactor::None);
                if (distance < nearestSpiritHealerDist)
                {
                    nearestSpiritHealer = candidate;
                    nearestSpiritHealerDist = distance;
                }
                continue;
            }

            if (!failure || std::strcmp(failure, "npc_out_of_range_or_map") != 0)
                continue;
            uint64 const guid = candidate->GetObjectGuid().GetRawValue();
            if (guid == m_healerApproach.Target())
            {
                trackedHealerVisible = true;
                continue;
            }
            if (!m_healerApproach.CanApproach(guid, now))
                continue;

            ApproachCandidate entry{candidate, bot->GetDistance(candidate, SizeFactor::None)};
            for (auto& slot : approaches)
                if (entry.distance < slot.distance)
                    std::swap(entry, slot);
            continue;
        }

        float const distance = sServerFacade.GetDistance2d(bot, unit);
        if (distance < nearestSpiritHealerDist)
        {
            nearestSpiritHealerDist = distance;
            nearestSpiritHealer = unit;
        }
    }

    if (consistentRecovery && nearestSpiritHealer)
    {
        safeActivation = IsSafeSpiritHealerActivation(bot, context, corpseGrave);
        if (!*safeActivation)
        {
            TravelNodeMap::noteRouteSafety("healer_skipped");
            nearestSpiritHealer = nullptr;
        }
    }

    if (nearestSpiritHealer)
    {
        // Let the core make the authoritative interaction/range decision.
        Creature* healer = bot->GetNPCIfCanInteractWith(
            nearestSpiritHealer->GetObjectGuid(),
            UNIT_NPC_FLAG_SPIRITHEALER);

        if (healer)
        {
            // RECOVERY_DESTINATION_LATCH_20261121: do not destroy a corpse that
            // is still a safe, in-range reclaim. SpawnCorpseBones would end it.
            if (corpse && corpse->GetMapId() == bot->GetMapId() &&
                corpse->GetInstanceId() == bot->GetInstanceId() &&
                corpse->IsWithinDistInMap(bot, CORPSE_RECLAIM_RADIUS, true) &&
                IsSafeReclaimPosition(bot, context))
                return false;

            if (consistentRecovery && !safeActivation.value_or(false))
                return healerFailed(true);

            sLog.outDetail("[BOT CORPSE] %s: activating real spirit healer %s",
                bot->GetName(), healer->GetObjectGuid().GetString().c_str());

            WorldPacket packet(CMSG_SPIRIT_HEALER_ACTIVATE, 8);
            packet << healer->GetObjectGuid();
            bot->GetSession()->HandleSpiritHealerActivateOpcode(packet);

            if (sServerFacade.IsAlive(bot))
            {
                m_healerApproach = SpiritHealerApproach{};
                SET_AI_VALUE(bool, "corpse run", false);
                context->GetValue<Unit*>("current target")->Set(nullptr);
                bot->SetSelectionGuid(ObjectGuid());
                bot->SaveToDB();

                sPlayerbotAIConfig.logEvent(ai, "ReviveFromSpiritHealerAction");
                return true;
            }

            if (consistentRecovery)
                return healerFailed();
        }

        if (consistentRecovery)
            return healerFailed();

        // Healer is visible but not yet interactable: close the last yards to
        // the NPC itself, not merely to the graveyard anchor.
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            std::ostringstream out;
            out << "Moving towards actual spirit healer.";
            ai->TellPlayerNoFacing(GetMaster(), out);
        }

        if (MoveTo(
            nearestSpiritHealer->GetMapId(),
            nearestSpiritHealer->GetPositionX(),
            nearestSpiritHealer->GetPositionY(),
            nearestSpiritHealer->GetPositionZ(),
            false, false))
        {
            noteHealerWalk();
            return true;
        }

        return healerFailed(safeActivation == false);
    }

    if (consistentRecovery)
    {
        // Keep a failed NPC out of the next healer retry's shortlist.
        std::time_t const retryAt = now + 2 * DeathLoopState::HealerRetrySeconds;
        if (uint64 const tracked = m_healerApproach.Target())
        {
            bool const moving = bot->IsMoving() ||
                IsDuplicateMove(m_healerContact.getX(), m_healerContact.getY(), m_healerContact.getZ());
            if (trackedHealerVisible && m_healerApproach.Continue(WorldPosition(bot).distance(m_healerContact), moving, now))
            {
                noteHealerWalk();
                return true;
            }
            m_healerApproach.Reject(tracked, retryAt);
        }

        for (ApproachCandidate const& entry : approaches)
        {
            Creature* candidate = entry.healer;
            if (!candidate)
                break;

            auto acceptContact = [&](WorldPosition const& contact)
            {
                return candidate->IsWithinDist3d(contact.getX(), contact.getY(), contact.getZ(),
                           INTERACTION_DISTANCE + bot->GetObjectBoundingRadius()) &&
                    (!sPlayerbotAIConfig.routeSafety.enabled ||
                        !IsUnsafeHealerLanding(bot, GetSpiritHealerLanding(bot, corpseGrave, contact)));
            };
            uint64 const guid = candidate->GetObjectGuid().GetRawValue();
            if (MoveNear(candidate, INTERACTION_DISTANCE * 0.5f, m_healerContact, acceptContact))
            {
                m_healerApproach.Start(guid, WorldPosition(bot).distance(m_healerContact), now);
                noteHealerWalk();
                return true;
            }
            m_healerApproach.Reject(guid, retryAt);
        }

        // Walking to the anchor would retry the same failed approach.
        if (healerAtAnchorVisible)
            return healerFailed(safeActivation == false);
    }

    bool const unsafeAnchor = grave && consistentRecovery && sPlayerbotAIConfig.routeSafety.enabled &&
        IsUnsafeHealerLanding(bot, GetSpiritHealerLanding(bot, corpseGrave, grave));
    if (!grave || unsafeAnchor)
        return healerFailed(unsafeAnchor || safeActivation == false);

    // GHOST_HEALER_ANCHOR_PROGRESS_20261120: preserve the existing recovery
    // exceptions. An accepted route may first go away from the anchor. Read
    // its remaining length from LastMovement rather than treating that detour
    // as a stall, and explicitly pause the observation during transport waits.
    if (consistentRecovery)
    {
        WorldPosition const position(bot);
        LastMovement& movement = AI_VALUE(LastMovement&, "last movement");
        float remaining = -1.0f;
        if (!movement.lastPath.empty() && movement.lastMoveShort.getMapId() == grave.getMapId() &&
            movement.lastMoveShort.distance(grave) <= 1.0f)
            remaining = SpiritHealerApproach::RemainingRouteDistance(position, movement.lastPath.getPath(),
                bot->IsInWater() && !bot->IsUnderwater() && !grave.isUnderWater());
        if (!m_healerApproach.AnchorProgress({grave.getMapId(), grave.getX(), grave.getY(), grave.getZ()},
            {position.getMapId(), position.getX(), position.getY(), position.getZ()},
            position.distance(grave), remaining, IsWaitingNotStuck(ai, bot), now))
            return healerFailed(safeActivation == false);
    }

    // Healer is not loaded/visible yet. Walk to the graveyard anchor; once the
    // NPC enters visibility the branch above takes over and walks to the angel.
    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
    {
        std::ostringstream out;
        out << "Moving towards graveyard.";
        ai->TellPlayerNoFacing(GetMaster(), out);
    }

    if (MoveTo(grave.getMapId(), grave.getX(), grave.getY(), grave.getZ(), false, false))
    {
        noteHealerWalk();
        return true;
    }

    return healerFailed(safeActivation == false);
}

bool SpiritHealerAction::isUseful()
{
    if (bot->IsAlive())
    {
        if (QuestLevelingDiag::IsFocusBot(bot->GetGUIDLow()) &&
            QuestLevelingDiag::Allow(bot->GetGUIDLow(), 0x544C0001u, 15000u))
            Log::Instance().out(LOG_BOT_DIAG, "[TravelLifecycle] bot=%s guid=%u event=healer_rejected reason=alive ghost=%u ai_state=%u site=useful",
                bot->GetName(), bot->GetGUIDLow(), bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) ? 1u : 0u, uint32(ai->GetState()));
        return false;
    }
    if (bot->InBattleGround())
        return false;

    if (!bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST))
        return false;

    Corpse* corpse = bot->GetCorpse();
    if (corpse && corpse->GetMapId() == bot->GetMapId() &&
        corpse->GetInstanceId() == bot->GetInstanceId() &&
        corpse->IsWithinDistInMap(bot, CORPSE_RECLAIM_RADIUS, true) &&
        IsSafeReclaimPosition(bot, context))
        return false;

    if (UsesConsistentDeathRecovery(ai))
    {
        DeathLoopState* recovery = AI_VALUE(DeathLoopState*, "death loop");
        if (recovery->MatchesRecovery(corpse ? corpse->GetGUIDLow() : 0, corpse ? corpse->GetGhostTime() : 0))
            return !recovery->IsCorpseFallbackActive() && recovery->CanRetryHealer(time(nullptr));
    }

    return true;
}
