
#include "playerbot/playerbot.h"
#include <limits> // UNREACHABLE_DEST_MEMORY_20261127
#include "playerbot/BotDiagnostics.h"
#include "playerbot/PerformanceMonitor.h"
#include "BgAiMeasure.h" // AI_BATCH_PROFILE_20261105
#include "MovementActions.h"
#include "DetailedWorkDiagnostics.h"
#include "BoundedBotThrottle.h" // TEMP TD26: resolve_path_long slow-call log throttle
#include "MoveSplineInit.h"
#include "ScriptedGossip.h"
#include "playerbot/GossipTaxiRoutes.h" // GOBLIN_GOSSIP_TAXI_20261022
#include <array>
#include <cmath>
#include <cfloat> // TEMP TD33-DIAG: FLT_MAX in the getNextPoint replay
#include <atomic>        // TEMP ELEV_LEG_DIAG
#include <cstdio>        // TEMP ELEV_LEG_DIAG
#include <cstring>       // TEMP DRT_EXIT_DIAG
#include <mutex>         // TEMP ELEV_LEG_DIAG
#include <unordered_map> // TEMP ELEV_LEG_DIAG
#include "Movement/MotionMaster.h"
#include "Maps/PathFinder.h" // MOVEMENT_LIFECYCLE_20261001: bounded partial fallback
#include "Movement/MovementGenerator.h"
#include "playerbot/FleeManager.h"
#include "playerbot/LootObjectStack.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/values/FreeMoveValues.h"
#include "playerbot/strategy/values/PositionValue.h"
#include "playerbot/strategy/values/Stances.h"
#include "Movement/TargetedMovementGenerator.h"
#include "playerbot/TravelMgr.h"
#include "playerbot/DropGuard.h" // DROP_GUARD_20261028
#include "playerbot/LavaRingFix.h" // LAVA_RING_FIX_20261028
#include "playerbot/LavaRingFixBot.h" // LAVA_RING_FIX_20261028
#include "playerbot/NoRouteFix.h"
#include "playerbot/FakeCombatFix.h" // FAKE_COMBAT_FIX_20261101
#include "vmap/VMapFactory.h" // UNDERGROUND_MOVEMENT_FIX_20261101
#include "playerbot/TravelMovePolicy.h"
#include "playerbot/WaterPathProgress.h" // GHOST_WATER_PATH_PROGRESS_20261120
#include "playerbot/RouteOrderJoin.h"    // ROUTE_ORDER_JOIN_20261121
#include "playerbot/QuestLevelingDiag.h"
#include "playerbot/DeeprunTransitionDiag.h" // TEMP DRT-DIAG
#include "Transports/Transport.h"
#include "Maps/MoveMap.h" // transport-safe-exit: world navmesh query
#include "playerbot/strategy/values/QuestValues.h" // QUEST_ITEM_CAST_STOP_20261122
#ifdef MANGOSBOT_TWO
#include "Entities/Vehicle.h"
#endif
#include "playerbot/strategy/generic/CombatStrategy.h"
#include "playerbot/FollowLeaderPath.h" // STALL_UNIQUE_REWARD_20261123

using namespace ai;

// ---- TEMP ELEV_LEG_DIAG (2026-10-04) ----------------------------------------
// Log only, no behaviour change. Finds what erases the transport leg recorded
// at boarding (lastTransportEntry/transportLegDock/transportLegExit) and what
// detaches a bot from an elevator (GAMEOBJECT_TYPE_TRANSPORT) passenger list.
// Every line is tagged ELEV_LEG_DIAG and only written for a bot that is aboard
// an elevator or holds a leg recorded for one. ElevLegDiagEvent and
// ElevLegDiagState are also called from PlayerbotAI.cpp (declared there).
// Remove all ELEV_LEG_DIAG code once the eraser is known.
static bool ElevLegDiagIsElevator(uint32 entry)
{
    if (!entry)
        return false;

    GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(entry);
    return info && info->type == GAMEOBJECT_TYPE_TRANSPORT;
}

static void ElevLegDiagContext(char* buf, size_t len, PlayerbotAI* ai, Player* bot, LastMovement& lastMove)
{
    GenericTransport* const t = bot->GetTransport();
    char const* origin = (bot->movespline && bot->movespline->GetMovementOrigin()) ? bot->movespline->GetMovementOrigin() : "none";

    std::snprintf(buf, len,
        "aboard=%u leg=%u dock=%.2f,%.2f,%.2f exit=%.2f,%.2f,%.2f pos=%.2f,%.2f,%.2f car_z=%.2f "
        "gen=%u spline=%s spline_fin=%u tele=%u master=%u realmaster=%u group=%u",
        t ? t->GetEntry() : 0u, lastMove.lastTransportEntry,
        lastMove.transportLegDock.getX(), lastMove.transportLegDock.getY(), lastMove.transportLegDock.getZ(),
        lastMove.transportLegExit.getX(), lastMove.transportLegExit.getY(), lastMove.transportLegExit.getZ(),
        bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), t ? t->GetPositionZ() : 0.0f,
        uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType()), origin,
        unsigned(!bot->movespline || bot->movespline->Finalized()),
        unsigned(bot->IsBeingTeleported()),
        unsigned(ai && ai->GetMaster()), unsigned(ai && ai->HasRealPlayerMaster()),
        unsigned(bot->GetGroup() != nullptr));
}

// One line for something that adds/removes the passenger or writes/clears the leg.
void ElevLegDiagEvent(PlayerbotAI* ai, Player* bot, LastMovement& lastMove, char const* site, char const* ev, char const* detail = "")
{
    if (!bot)
        return;

    GenericTransport* const t = bot->GetTransport();
    if (!(t && ElevLegDiagIsElevator(t->GetEntry())) && !ElevLegDiagIsElevator(lastMove.lastTransportEntry))
        return;

    char ctx[512];
    ElevLegDiagContext(ctx, sizeof(ctx), ai, bot, lastMove);
    Log::Instance().out(LOG_BOT_DIAG, "ELEV_LEG_DIAG bot=%s site=%s ev=%s%s%s %s",
        bot->GetName(), site, ev, (detail && detail[0]) ? " " : "", detail ? detail : "", ctx);
}

// One line whenever (elevator the bot is aboard, recorded leg entry) differs
// from what the previous call saw for this bot. 'site' is where the change was
// noticed, not what caused it; the cause is the ev= line(s) printed since the
// previous state line. No ev= line in between means the core changed it.
void ElevLegDiagState(PlayerbotAI* ai, Player* bot, char const* site)
{
    static std::mutex stateMutex;
    static std::unordered_map<uint32, std::pair<uint32, uint32>> states; // guid -> (aboard, leg)
    static std::atomic<uint32> tracked{0};

    if (!ai || !bot || !bot->IsInWorld())
        return;

    GenericTransport* const t = bot->GetTransport();
    uint32 const aboard = (t && !t->GetObjectGuid().IsMOTransport()) ? t->GetEntry() : 0;

    // Nobody is in an elevator state anywhere: no lock, no value lookup.
    if (!aboard && !tracked.load(std::memory_order_relaxed))
        return;

    uint32 const guid = bot->GetGUIDLow();
    std::pair<uint32, uint32> prev(0, 0);
    bool wasTracked = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        auto it = states.find(guid);
        if (it != states.end())
        {
            prev = it->second;
            wasTracked = true;
        }
    }

    if (!aboard && !wasTracked)
        return;

    LastMovement& lastMove = ai->GetAiObjectContext()->GetValue<LastMovement&>("last movement")->Get();
    std::pair<uint32, uint32> const cur(aboard, lastMove.lastTransportEntry);

    if (wasTracked && cur == prev)
        return;

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (!aboard && !ElevLegDiagIsElevator(cur.second))
        {
            if (states.erase(guid))
                tracked.fetch_sub(1, std::memory_order_relaxed);
        }
        else
        {
            auto res = states.emplace(guid, cur);
            if (res.second)
                tracked.fetch_add(1, std::memory_order_relaxed);
            else
                res.first->second = cur;
        }
    }

    char ctx[512];
    ElevLegDiagContext(ctx, sizeof(ctx), ai, bot, lastMove);
    Log::Instance().out(LOG_BOT_DIAG, "ELEV_LEG_DIAG bot=%s site=%s ev=state aboard=%u->%u leg=%u->%u %s",
        bot->GetName(), site, prev.first, cur.first, prev.second, cur.second, ctx);
}
// ---- end TEMP ELEV_LEG_DIAG helpers -----------------------------------------

namespace
{
    // TEMP DRT_EXIT_DIAG: observe the native dock window for three GUIDs.
    constexpr bool kDeeprunExitTrace = true;
    constexpr uint32 kDeeprunExitMaxWindows = 8;
    constexpr std::size_t kDeeprunExitMaxDecisions = 12;

    struct DeeprunExitDecision
    {
        std::string action;
        char const* step = nullptr;
        int32 goalMap = -1;
    };

    struct DeeprunExitWindow
    {
        uint32 number = 0;
        bool open = false;
        uint32 startMs = 0;
        uint32 aiUpdates = 0;
        uint32 followCalls = 0;
        uint32 moveToCalls = 0;
        uint32 waitCalls = 0;
        char const* useResult = "none";
        uint64 carGuid = 0;
        uint64 movementGuid = 0;
        uint32 map = 0;
        uint32 legEntry = 0;
        int32 travelMap = -1;
        int32 travelStatus = -1;
        WorldPosition dock;
        float distanceSq = 0.0f;
        std::size_t decisions = 0;
        std::array<DeeprunExitDecision, kDeeprunExitMaxDecisions> seen;
    };

    std::mutex deeprunExitTraceMutex;

    DeeprunExitWindow* DeeprunExitSlot(Player const* bot)
    {
        if (!kDeeprunExitTrace || !bot)
            return nullptr;

        static std::array<DeeprunExitWindow, 3> slots;
        switch (bot->GetGUIDLow())
        {
            case 50178: return &slots[0]; // Labenk
            case 50708: return &slots[1]; // Avienna
            case 51602: return &slots[2]; // Ernorgrok
            default: return nullptr;
        }
    }

    void LogDeeprunExitWindow(Player const* bot, DeeprunExitWindow const& window, char const* step,
        char const* action = "-", int32 goalMap = -1, float distanceSq = -1.0f, uint32 elapsed = 0)
    {
        Log::Instance().out(LOG_BOT_DIAG,
            "DRT_EXIT_DIAG bot=%s guid=%u window=%u step=%s action=\"%.64s\" "
            "car_guid=%llu movement_guid=%llu map=%u goal_map=%d travel_map=%d travel_status=%d "
            "leg=%u dock=%u:%.2f,%.2f,%.2f distance=%.2f ai_updates=%u follow_calls=%u "
            "moveto_calls=%u wait_calls=%u observed_ms=%u use_result=%s",
            bot->GetName(), bot->GetGUIDLow(), window.number, step, action,
            static_cast<unsigned long long>(window.carGuid), static_cast<unsigned long long>(window.movementGuid),
            window.map, goalMap, window.travelMap, window.travelStatus, window.legEntry,
            window.dock.getMapId(), window.dock.getX(), window.dock.getY(), window.dock.getZ(),
            std::sqrt(distanceSq >= 0.0f ? distanceSq : window.distanceSq),
            window.aiUpdates, window.followCalls, window.moveToCalls, window.waitCalls, elapsed, window.useResult);
    }

    void TraceDeeprunExitDecision(Player const* bot, char const* step, MovementAction* action = nullptr,
        int32 goalMap = -1, float distanceSq = -1.0f)
    {
        DeeprunExitWindow* window = DeeprunExitSlot(bot);
        if (!window)
            return;

        std::lock_guard<std::mutex> lock(deeprunExitTraceMutex);
        if (!window->open)
            return;

        if (std::strcmp(step, "wait_enter") == 0)
            ++window->waitCalls;
        else if (std::strcmp(step, "follow_enter") == 0)
            ++window->followCalls;
        else if (std::strcmp(step, "moveto_enter") == 0)
            ++window->moveToCalls;
        if (distanceSq >= 0.0f)
            window->useResult = step;

        if (window->decisions == window->seen.size())
            return;

        std::string const name = action ? action->getName().substr(0, 64) : "-";
        auto const end = window->seen.begin() + window->decisions;
        if (std::any_of(window->seen.begin(), end, [&](DeeprunExitDecision const& previous)
            { return std::strcmp(previous.step, step) == 0 && previous.action == name && previous.goalMap == goalMap; }))
            return;

        window->seen[window->decisions++] = { name, step, goalMap };
        LogDeeprunExitWindow(bot, *window, step, name.c_str(), goalMap, distanceSq);
    }
}

// TEMP DRT_EXIT_DIAG: run from the serialized AI update even when no movement
// action wins. Keep only snapshots in the slots, never an object pointer.
void ObserveDeeprunExitWindow(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    DeeprunExitWindow* window = DeeprunExitSlot(bot);
    if (!window)
        return;

    std::lock_guard<std::mutex> lock(deeprunExitTraceMutex);
    if (!window->open && window->number == kDeeprunExitMaxWindows)
        return;

    Transport* car = bot->IsInWorld() && bot->GetMapId() == 369 &&
        bot->GetSession() && !bot->GetSession()->GetSocket() ? bot->GetTransport() : nullptr;
    if (car && (car->GetEntry() < 176080 || car->GetEntry() > 176085))
        car = nullptr;

    AiObjectContext* context = ai->GetAiObjectContext();
    LastMovement const* leg = car && context->HasValue("last movement")
        ? &context->GetValue<LastMovement&>("last movement")->Get() : nullptr;
    uint64 const carGuid = car ? car->GetObjectGuid().GetRawValue() : 0;
    WorldPosition const* dock = leg && leg->transportLegDock ? &leg->transportLegDock : nullptr;
    // Finish observing a window even if the route clears its recorded dock.
    if (!dock && window->open && carGuid == window->carGuid)
        dock = &window->dock;

    float const distanceSq = car && dock ? dock->sqDistance(WorldPosition(car)) : -1.0f;
    bool const inRange = distanceSq >= 0.0f && distanceSq < INTERACTION_DISTANCE * INTERACTION_DISTANCE;
    uint32 const now = WorldTimer::getMSTime();
    if (window->open && (!inRange || carGuid != window->carGuid))
    {
        LogDeeprunExitWindow(bot, *window, "window_end", "-", -1, -1.0f,
            WorldTimer::getMSTimeDiff(window->startMs, now));
        window->open = false;
    }
    if (!inRange || (!window->open && window->number == kDeeprunExitMaxWindows))
        return;

    window->map = bot->GetMapId();
    window->carGuid = carGuid;
    window->movementGuid = bot->m_movementInfo.GetTransportGuid().GetRawValue();
    window->legEntry = leg ? leg->lastTransportEntry : 0;
    window->dock = *dock;
    window->distanceSq = distanceSq;
    window->travelStatus = -1;
    window->travelMap = -1;
    if (context->HasValue("travel target"))
        if (TravelTarget const* target = context->GetValue<TravelTarget*>("travel target")->Get())
        {
            window->travelStatus = static_cast<int32>(target->GetStatus());
            if (WorldPosition const* position = target->GetPosition())
                window->travelMap = static_cast<int32>(position->getMapId());
        }

    if (window->open)
    {
        ++window->aiUpdates;
        return;
    }

    window->open = true;
    ++window->number;
    window->startMs = now;
    window->aiUpdates = 1;
    window->followCalls = 0;
    window->moveToCalls = 0;
    window->waitCalls = 0;
    window->useResult = "none";
    window->decisions = 0;
    LogDeeprunExitWindow(bot, *window, "window_begin");
}

namespace
{
    // TEMP RAVMOVE-DIAG: alleen Ravanne (guid 970).
    // Bekende muur/regressieplek in Stormwind:
    //   -8434.27832, 688.83374, 104.179024
    // map tile 30,47 -> mmap 0004730.mmtile
    constexpr uint32 RAVMOVE_GUID = 970;

    bool RavMoveTrace(Player* bot)
    {
        return bot && bot->GetGUIDLow() == RAVMOVE_GUID;
    }

    float RavWallDistance2d(WorldPosition const& pos)
    {
        static WorldPosition const wall(
            0, -8434.27832f, 688.83374f, 104.179024f);

        return std::sqrt(pos.sqDistance2d(wall));
    }

    // MOVEMENT_LIFECYCLE_20261001 -------------------------------------------
    // Spline end vs recorded dispatch end. MovePath re-snaps vertex Z
    // (UpdateAllowedPositionZ) and MovePoint+pathfinding ends on the navmesh
    // end point, which DispatchMovement reads back from the launched spline.
    constexpr float LIFECYCLE_SPLINE_END_TOLERANCE = 1.5f;
    // Wider check used once when the launch-time spline read was lock-busy and
    // only the intended end is known (navmesh end-point snapping).
    constexpr float LIFECYCLE_PENDING_END_TOLERANCE = 10.0f;
    // Same-destination tolerance for IsDuplicateMove (upstream: exact match).
    constexpr float LIFECYCLE_DUPLICATE_TOLERANCE = 0.5f;
    // A running non-combat move is kept while the new request stays within
    // clamp(10% of the remaining distance, MIN, MAX) of the recorded request.
    constexpr float LIFECYCLE_CONTINUE_MIN_DRIFT = 1.0f;
    constexpr float LIFECYCLE_CONTINUE_MAX_DRIFT = 5.0f;
    // Below this much spline time left the move is re-resolved, so the next
    // leg of a clipped long path is launched without a standstill gap.
    constexpr int32 LIFECYCLE_CONTINUE_MIN_REMAINING_MS = 750;
    // A partial fallback leg must end at least this much closer to the goal.
    constexpr float LIFECYCLE_PARTIAL_MIN_PROGRESS = 2.0f;

    // Native MoveTo callers carry no priority; the bot state stands in for it.
    MovementPriority LifecycleRequestPriority(PlayerbotAI* ai, MovementPriority requested)
    {
        if (requested != MovementPriority::MOVEMENT_IDLE)
            return requested;
        return ai->GetState() == BotState::BOT_STATE_COMBAT ?
            MovementPriority::MOVEMENT_COMBAT : MovementPriority::MOVEMENT_NORMAL;
    }

    // State of the bot's live spline. ENDED is definitive; BUSY means the
    // spline is initialized and not finalized but GetDestination's try_lock
    // on the async spline lock failed - inconclusive about the end point
    // only, never a reason to treat the move as finished. One try_lock, no
    // retry, no spin.
    enum class LifecycleSpline : uint8 { ENDED, BUSY, RUNNING };

    LifecycleSpline LifecycleQuerySpline(Player* bot, WorldPosition& out)
    {
        if (!bot || !bot->movespline || !bot->movespline->Initialized() || bot->movespline->Finalized())
            return LifecycleSpline::ENDED;
        float x, y, z;
        if (!bot->GetMotionMaster()->GetDestination(x, y, z))
            return LifecycleSpline::BUSY;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return LifecycleSpline::ENDED;
        out = WorldPosition(bot->GetMapId(), x, y, z);
        return LifecycleSpline::RUNNING;
    }

    // Record a just-launched move. RUNNING records the live spline end; BUSY
    // records the intended end and marks it pending (adopted on the next
    // successful read); ENDED (nothing launched) clears the record.
    void LifecycleRecordLaunch(Player* bot, LastMovement& lastMove, const WorldPosition& requestEnd,
                               const WorldPosition& intendedEnd, MovementPriority priority,
                               MovementLifecycleKind kind)
    {
        WorldPosition splineEnd;
        LifecycleSpline const state = bot->GetTransport() ? LifecycleSpline::ENDED : LifecycleQuerySpline(bot, splineEnd);
        if (state == LifecycleSpline::ENDED)
        {
            lastMove.clearLifecycle();
            return;
        }

        // Wait window = remaining duration of the launched spline
        // (Duration() - time_passed), capped at MaxWaitForMove. A launched
        // point list cannot be used: a single-point MovePoint has path
        // length 0 although its spline may run for seconds.
        int32 const splineLeftMs = bot->movespline->timeElapsed();
        float const delay = std::min(splineLeftMs > 0 ? float(splineLeftMs) : 0.0f,
            float(sPlayerbotAIConfig.maxWaitForMove));

        bool const pending = state == LifecycleSpline::BUSY;
        lastMove.SetDispatch(requestEnd, pending ? intendedEnd : splineEnd, delay, priority, kind,
            WorldTimer::getMSTime());
        lastMove.lastDispatchEndPending = pending;
    }

    // Movement ground predicate shared by the partial fallback guards; the
    // same test as MoveTo2's generatePath without the caller's noPath.
    bool LifecycleIsGroundMove(Player* bot)
    {
        return !bot->IsFlying() && !bot->HasMovementFlag(MOVEFLAG_SWIMMING) && !bot->IsInWater() && !sServerFacade.IsUnderwater(bot);
    }
}

void MovementAction::CreateWp(Player* wpOwner, float x, float y, float z, float o, uint32 entry, bool important)
{
    float dist = wpOwner->GetDistance(x, y, z);
    float delay = 1000.0f * dist / wpOwner->GetSpeed(MOVE_RUN) + sPlayerbotAIConfig.reactDelay;

    //if(!important)
    //    delay *= 0.25;

    Creature* wpCreature = wpOwner->SummonCreature(entry, x, y, z - 1, o, TEMPSPAWN_TIMED_DESPAWN, delay);
    ai->AddAura(wpCreature, 246);

    if (!important)
        wpCreature->SetObjectScale(0.5f);
}

bool MovementAction::isPossible()
{
    return ai->CanMove();
}

bool MovementAction::isUseful()
{
    return !ai->HasStrategy("stay", ai->GetState());
}

bool MovementAction::MoveNear(uint32 mapId, float x, float y, float z, float distance)
{
    float angle = GetFollowAngle();
    return MoveTo(mapId, x + cos(angle) * distance, y + sin(angle) * distance, z);
}

bool MovementAction::MoveNear(WorldObject* target, float distance)
{
    if (!target)
        return false;

#ifdef MANGOS
    distance += target->GetObjectBoundingRadius();
#endif

    float x = target->GetPositionX();
    float y = target->GetPositionY();
    float z = target->GetPositionZ();
    float followAngle = GetFollowAngle();
    for (float angle = followAngle; angle <= followAngle + 2 * M_PI; angle += M_PI_F / 4.0f)
    {
#ifdef CMANGOS
        float dist = distance + target->GetObjectBoundingRadius();
        target->GetNearPoint(bot, x, y, z, bot->GetObjectBoundingRadius(), std::min(dist, ai->GetRange("follow")), angle);
#endif
#ifdef MANGOS
        float x = target->GetPositionX() + cos(angle) * distance,
             y = target->GetPositionY()+ sin(angle) * distance,
             z = target->GetPositionZ();
#endif
        if (!bot->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true))
            continue;

        // MoveTo() returns false both when it genuinely can't path here AND
        // when MoveTo2() decided the bot is already within
        // targetPosRecalcDistance of (x,y,z) and just called StopMoving()
        // (see MoveTo2's own early-return on that same config value). This
        // loop used to treat both cases the same way -- "try the next
        // 45-degree candidate" -- so a bot already standing at one contact
        // point got walked around the target to a different compass point
        // on the very next re-evaluation, instead of being left alone.
        // Predict that specific case ourselves, using the same raw
        // (non-bounding-radius-adjusted) 3D distance and the same threshold
        // MoveTo2 itself compares against, and treat it as success.
        if (bot->GetDistance(x, y, z, SizeFactor::None) < sPlayerbotAIConfig.targetPosRecalcDistance)
        {
            return true;
        }

        bool moved = MoveTo(target->GetMapId(), x, y, z);
        if (moved)
            return true;
    }

    //ai->TellError("All paths not in LOS");
    return false;
}

// SPIRIT_HEALER_APPROACH_FIX_20261115: bounded MoveNear variant for an
// interaction whose acceptable endpoint must survive native navmesh snapping.
bool MovementAction::MoveNear(WorldObject* target, float distance, WorldPosition& contact,
    std::function<bool(WorldPosition const&)> const& acceptContact)
{
    if (!target || !target->IsInMap(bot) || bot->GetTransport() || target->GetTransport())
        return false;

    WorldPosition const start(bot);
    float const localRange = std::min(sPlayerbotAIConfig.sightDistance, sPlayerbotAIConfig.reactDistance);
    float const angle = target->GetAngle(bot);
    std::array<WorldPosition, 3> tried;
    std::size_t count = 0;
    // SPIRIT_HEALER_PATH_CRASH_FIX_20261115: construct once on this bot's
    // action thread, then reuse the live finder for the contact probes.
    PathFinder pathfinder(bot);
    for (float offset : {0.0f, M_PI_F / 2.0f, -M_PI_F / 2.0f})
    {
        float x, y, z;
        target->GetNearPoint(bot, x, y, z, bot->GetObjectBoundingRadius(), distance, angle + offset);
        WorldPosition const point(target->GetMapId(), x, y, z);
        if (start.distance(point) >= localRange ||
            std::any_of(tried.begin(), tried.begin() + count, [&](WorldPosition const& previous)
            { return point.sqDistance(previous) < 0.25f; }))
            continue;
        tried[count++] = point;

        auto const path = point.getPathStepFrom(start, pathfinder, bot, true);
        if (path.size() < 2 || !point.isPathTo(path, 1.0f) ||
            start.distance(path.back()) >= localRange || !acceptContact(path.back()))
            continue;
        if (MoveTo(path.back()))
        {
            contact = path.back();
            return true;
        }
    }
    return false;
}

bool MovementAction::FlyDirect(const WorldPosition &startPosition, const WorldPosition &endPosition, WorldPosition& movePosition, TravelPath movePath)
{
    //Fly directly.
#ifdef MANGOSBOT_ZERO
    return false;
#else
    if (!bot->IsFreeFlying())
        return false;

    if (!startPosition.isOutside())
        return false;

    float totalDistance = startPosition.distance(endPosition);  //Total distance to where we want to go
    float minDist = sPlayerbotAIConfig.targetPosRecalcDistance; //Minium distance a bot should move.
    float maxDist = sPlayerbotAIConfig.reactDistance;           //Maxium distance a bot can move in one single action.

    if (totalDistance < maxDist && !bot->IsFlying())
        return false;

    movePosition = endPosition;

    if (movePosition.getMapId() != startPosition.getMapId() || !movePosition.isOutside() || !movePosition.canFly()) //We can not fly to the end directly.
    {
        std::vector<WorldPosition> path;
        if (movePath.empty()) //Make a path starting at the end backwards to see if we can walk to some better place.
        {
            path = endPosition.getPathTo(startPosition, bot);            
        }
        else
        {
            path = movePath.getPointPath();
            std::reverse(path.begin(), path.end());
        }

        if (path.empty())
            return false;



        for (auto& p : path) //Find the furtest point where we can fly to directly.
            if (p.getMapId() == startPosition.getMapId() && p.isOutside() && p.canFly())
            {
                movePosition = p;
                totalDistance = startPosition.distance(movePosition);
                break;
            }
    }

    if (movePosition.getMapId() != startPosition.getMapId() || !movePosition.isOutside() || !movePosition.canFly())
        return false;

    if (movePosition.distance(startPosition) < minDist)
    {
        movePath.clear();
        AI_VALUE(LastMovement&, "last movement").setPath(movePath);

        if (movePosition.currentHeight() < minDist)
            return false;
        else
            movePosition.setZ(movePosition.getHeight());
    }

    uint32 flyHeight = 0;
    float originalZ = endPosition.getZ();
    bool detailedMove = ai->AllowActivity(DETAILED_MOVE_ACTIVITY);

    //Crop the distance we can travel to maxDist;
    if (totalDistance > maxDist)
    {
        flyHeight = std::min(100.0f, totalDistance / 10.0f);

        movePosition = movePosition.limit(startPosition, maxDist);

        if (!bot->IsFlying())
        {
            WorldPacket data(SMSG_SPLINE_MOVE_SET_FLYING, 9);
            data << bot->GetPackGUID();
            bot->SendMessageToSet(data, true);

            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING2);
#endif
            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_LEVITATING);
        }
    }
    else
    {
        bool needLand = false;

        if (const TerrainInfo* terrain = bot->GetTerrain())
        {
            float height = terrain->GetHeightStatic(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
            float ground = terrain->GetWaterOrGroundLevel(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), height);
            if (bot->GetPositionZ() > originalZ && (bot->GetPositionZ() - originalZ < 5.0f) && (fabs(originalZ - ground) < 5.0f))
                needLand = true;
        }
        if (needLand)
        {
            WorldPacket data(SMSG_SPLINE_MOVE_UNSET_FLYING, 9);
            data << bot->GetPackGUID();
            bot->SendMessageToSet(data, true);

            if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
                bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
            if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
                bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING2);
#endif
            if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
                bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_LEVITATING);
        }
    }

    for (uint32 modZ = 0; modZ < maxDist / 5.0f; modZ++)
    {
        if (movePosition.currentHeight() > flyHeight && startPosition.IsInLineOfSight(movePosition))
            break;

        movePosition.setZ(movePosition.getZ() + 5.0f);

        if (movePosition.distance(startPosition) > maxDist)
            movePosition = movePosition.limit(startPosition, maxDist);
    }

    if (totalDistance > maxDist && !detailedMove && !ai->HasPlayerNearby(movePosition)) //Why walk if you can fly?
    {
        time_t now = time(0);

        AI_VALUE(LastMovement&, "last movement").nextTeleport = now + (time_t)MoveDelay(startPosition.distance(movePosition));

        return bot->TeleportTo(movePosition.getMapId(), movePosition.getX(), movePosition.getY(), movePosition.getZ(), startPosition.getAngleTo(movePosition));
    }

    MotionMaster& mm = *bot->GetMotionMaster();

    //Clean movement if not already moving the same way.
    if (mm.GetCurrent()->GetMovementGeneratorType() != POINT_MOTION_TYPE)
    {
        ai->StopMoving();
        mm.Clear();
    }
    else
    {
        float x, y, z;
        mm.GetDestination(x, y, z);

        if (movePosition.distance(WorldPosition(movePosition.getMapId(), x, y, z, 0)) > minDist)
        {
            ai->StopMoving();
            mm.Clear();
        }
    }
    mm.Clear(false, true);
    mm.MovePoint(movePosition.getMapId(), Position(movePosition.getX(), movePosition.getY(), movePosition.getZ(), 0.f), bot->IsFlying() ? FORCED_MOVEMENT_FLIGHT : FORCED_MOVEMENT_RUN, bot->IsFlying() ? bot->GetSpeed(MOVE_FLIGHT) : 0.f, bot->IsFlying());

    AI_VALUE(LastMovement&, "last movement").lastAreaTrigger = movePosition;

    return true;
#endif
}

// ---- GOBLIN_GOSSIP_TAXI_20261022 (GossipTaxiRoutes.h) ----
namespace
{
    BoundedBotThrottle g_gossipTaxiLog;
    uint32 const GOSSIP_TAXI_LOG_MS = 30000;

    // One [GossipTaxi] line per bot and event every 30 s (LOG_BOT_DIAG).
    void LogGossipTaxi(Player* bot, char const* event, gossip_taxi::Route const& route, Creature const* npc, uint32 options, char const* detail)
    {
        uint64 const key = (uint64(bot->GetGUIDLow()) << 16) ^ (uint64(uint8(event[0])) << 8) ^ uint64(uint8(event[1])) ^ (uint64(route.taxiPathId) << 48);
        if (!g_gossipTaxiLog.Allow(key, WorldTimer::getMSTime(), GOSSIP_TAXI_LOG_MS))
            return;

        Log::Instance().out(LOG_BOT_DIAG, "[GossipTaxi] event=%s bot=%s guid=%u level=%u path=%u npc=%u npcGuid=%u dist=%.1f options=%u quest41169=%u quest41170=%u map=%u x=%.1f y=%.1f detail=%s",
            event, bot->GetName(), bot->GetGUIDLow(), bot->GetLevel(), route.taxiPathId, route.npcEntry,
            npc ? npc->GetGUIDLow() : 0, npc ? bot->GetDistance(npc) : -1.0f, options,
            uint32(bot->GetQuestStatus(41169)), uint32(bot->GetQuestStatus(41170)),
            bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), detail ? detail : "");
    }

    // The player interaction, through the core's own packet handlers: gossip
    // hello at the npc, then the gossip option with the taxi icon. The npc's
    // script (npc_flying_machine) starts the flight itself. Returns true when
    // the bot is on that flight afterwards.
    bool UseGossipTaxi(PlayerbotAI* ai, gossip_taxi::Route const& route)
    {
        Player* bot = ai->GetBot();

        if (bot->IsTaxiFlying())
            return bot->m_taxi.GetCurrentTaxiPath() == route.taxiPathId;

        Creature* npc = bot->FindNearestCreature(route.npcEntry, gossip_taxi::NPC_SEARCH_RANGE, true);
        if (!npc)
        {
            LogGossipTaxi(bot, "no_npc", route, nullptr, 0, "npc not within search range");
            return false;
        }

        // Same check the core's gossip handlers make (distance, faction, alive).
        if (!bot->GetNPCIfCanInteractWith(npc->GetObjectGuid(), UNIT_NPC_FLAG_GOSSIP))
        {
            LogGossipTaxi(bot, "not_interactable", route, npc, 0, "GetNPCIfCanInteractWith failed");
            return false;
        }

        ai->Unmount();

        WorldPacket hello(CMSG_GOSSIP_HELLO);
        hello << npc->GetObjectGuid();
        hello.rpos(0);
        bot->GetSession()->HandleGossipHelloOpcode(hello);

        PlayerMenu* playerMenu = bot->GetPlayerMenu();
        if (!playerMenu)
        {
            LogGossipTaxi(bot, "no_menu", route, npc, 0, "no player menu after gossip hello");
            return false;
        }

        GossipMenu& menu = playerMenu->GetGossipMenu();
        uint32 const options = menu.MenuItemCount();
        int32 taxiOption = -1;
        for (uint32 i = 0; i < options; ++i)
        {
            auto const& option = menu.GetItem(i);
            if (option.m_gIcon == gossip_taxi::TAXI_ICON && option.m_gSender == GOSSIP_SENDER_MAIN &&
                option.m_gOptionId == GOSSIP_ACTION_INFO_DEF + route.actionOffset)
            {
                taxiOption = int32(i);
                break;
            }
        }

        if (taxiOption < 0)
        {
            playerMenu->CloseGossip();
            LogGossipTaxi(bot, "no_taxi_option", route, npc, options, "gossip menu has no taxi option");
            return false;
        }

        WorldPacket select(CMSG_GOSSIP_SELECT_OPTION);
        select << npc->GetObjectGuid();
        select << uint32(taxiOption);
        select.rpos(0);
        bot->GetSession()->HandleGossipSelectOptionOpcode(select);

        bool const flying = bot->IsTaxiFlying() || bot->m_taxi.GetCurrentTaxiPath() == route.taxiPathId;
        LogGossipTaxi(bot, flying ? "flight_started" : "flight_rejected", route, npc, options,
            flying ? "script started the flight" : "gossip selected, no flight");
        return flying;
    }
}

bool MovementAction::UseTaxi(PlayerbotAI* ai, uint32 entry, bool needNpc, Creature* sourceNpc)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    Player* bot = ai->GetBot();

    // A scripted flight always goes through the actual NPC menu and its
    // native conditions, including the script's native fare.
    if (auto const* gossipRoute = gossip_taxi::Find(entry))
        return GenericBotFixApplies(bot) && UseGossipTaxi(ai, *gossipRoute);

    bool const graphTaxi = !sourceNpc && GenericBotFixApplies(bot);
    TaxiPathEntry const* tEntry = sTaxiPathStore.LookupEntry(entry);

    if (!tEntry)
    {
#ifdef MANGOSBOT_TWO
        bot->OnTaxiFlightEject(true);
        ai->Unmount();
#endif
        bool goClick = ai->HandleSpellClick(entry); //Source gryphon of ebonhold.
        return goClick;
    }

    Creature* unit = sourceNpc;

    // Turtle validates both endpoints in the native activation method (not
    // just in the client opcode as CMaNGOS does). Discover only a legitimate
    // source at its interactable flight master; never bypass player checks.
    TaxiNodesEntry const* fromNode = sTaxiNodesStore.LookupEntry(tEntry->from);
    TaxiNodesEntry const* toNode = sTaxiNodesStore.LookupEntry(tEntry->to);
    uint32 const factionIndex = bot->GetTeam() == ALLIANCE ? 1 : 0;
    if (!fromNode || !toNode || !fromNode->MountCreatureID[factionIndex] ||
        !toNode->MountCreatureID[factionIndex])
    {
        ai::botdiag::TraceBehavior(ai, "taxi_reject", "endpoint or faction mount missing", entry);
        return false;
    }
    if ((graphTaxi || !bot->isTaxiCheater()) && !bot->m_taxi.IsTaximaskNodeKnown(tEntry->to))
    {
        ai::botdiag::TraceBehavior(ai, "taxi_reject", "destination not learned", entry);
        return false;
    }

    if (graphTaxi || needNpc || (!bot->isTaxiCheater() && !bot->m_taxi.IsTaximaskNodeKnown(tEntry->from)))
    {
        // RPG taxi already resolved the precise NPC from its target GUID. Keep
        // that established interaction result instead of discarding it and
        // performing a second, cache-dependent lookup at a crowded hub.
        if (unit && sObjectMgr.GetNearestTaxiNode(unit->GetPositionX(), unit->GetPositionY(),
            unit->GetPositionZ(), unit->GetMapId(), bot->GetTeam()) != tEntry->from)
            unit = nullptr;

        // Resolve the exact interactable flight master from the AI's nearby
        // object GUIDs first.  This is the established playerbot interaction
        // path and, unlike a generic grid search, also sees creatures kept in
        // the map's world-object container.  The latter distinction matters
        // at busy hubs: Southshore's Darla was interactable by GUID while
        // FindNearestInteractableNpcWithFlag repeatedly returned null, leaving
        // bots queued at the node and retrying the same long travel leg.
        std::list<ObjectGuid> npcs = AI_VALUE(std::list<ObjectGuid>, "nearest npcs");
        for (ObjectGuid const& guid : npcs)
        {
            if (unit)
                break;

            Creature* candidate = bot->GetNPCIfCanInteractWith(guid, UNIT_NPC_FLAG_FLIGHTMASTER);
            if (!candidate)
                continue;

            if (sObjectMgr.GetNearestTaxiNode(candidate->GetPositionX(), candidate->GetPositionY(),
                candidate->GetPositionZ(), candidate->GetMapId(), bot->GetTeam()) != tEntry->from)
                continue;

            unit = candidate;
            break;
        }

        // Retain the live spatial lookup as a fallback for callers that have
        // not populated the nearby-NPC value yet.
        if (!unit)
        {
            unit = bot->FindNearestInteractableNpcWithFlag(UNIT_NPC_FLAG_FLIGHTMASTER);
            if (unit && sObjectMgr.GetNearestTaxiNode(unit->GetPositionX(), unit->GetPositionY(),
                unit->GetPositionZ(), unit->GetMapId(), bot->GetTeam()) != tEntry->from)
                unit = nullptr;
        }

        if (!unit)
        {
            ai::botdiag::TraceBehavior(ai, "taxi_reject", "no matching interactable flight master", entry);
            return false;
        }

        if (unit && !bot->m_taxi.IsTaximaskNodeKnown(tEntry->from))
        {
            bot->GetSession()->SendLearnNewTaxiNode(unit);

            unit->SetFacingTo(unit->GetAngle(bot));
        }
    }

    if ((graphTaxi || !bot->isTaxiCheater()) && !bot->m_taxi.IsTaximaskNodeKnown(tEntry->from))
    {
        ai::botdiag::TraceBehavior(ai, "taxi_reject", "source not learned after discovery", entry);
        return false;
    }

    uint32 botMoney = bot->GetMoney();
    if (!graphTaxi && (ai->HasCheat(BotCheatMask::gold) || ai->HasCheat(BotCheatMask::taxi)))
    {
        bot->SetMoney(botMoney + tEntry->price);
    }

    bot->OnTaxiFlightEject(true);

    ai->Unmount();

    bool goTaxi = bot->ActivateTaxiPathTo({tEntry->from, tEntry->to}, unit, 1);
    ai::botdiag::TraceBehavior(ai, "taxi_activate", goTaxi ? "accepted" : "native activation rejected", entry);

    if (!goTaxi)
        bot->SetMoney(botMoney);

    return goTaxi;
}

bool MovementAction::MoveOnTransport(PlayerbotAI* ai, GenericTransport* transport, bool doTeleport)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    Player* bot = ai->GetBot();
    if (!transport || !transport->IsInWorld() || transport->FindMap() != bot->FindMap())
        return false;

    GenericTransport* botTrans = bot->GetTransport();
    auto isAttached = [&]()
    {
        return bot->GetTransport() == transport && transport->GetPassengers().count(bot) &&
            bot->m_movementInfo.GetTransportGuid() == transport->GetObjectGuid();
    };

    // Already a registered passenger of this transport. UseTransport() re-enters
    // here on ~50/51 of its calls while the bot waits on board; re-boarding would
    // zero t_pos/t_guid (ClearTransportData below) while AddPassenger() is a no-op
    // for an existing passenger, so UpdatePassengerPosition() would then park the
    // bot at the transport origin.
    if (doTeleport && botTrans == transport)
        return isAttached();

    // RNDBOT/TESTBOT: no hop from one transport straight onto another. The
    // bot leaves the first one at its dock (MoveOffTransport) and boards the
    // next one from there.
    if (doTeleport && botTrans && botTrans != transport && sRandomPlayerbotMgr.UsesNativeMovementOnly(bot))
        return false;

    // AddPassenger ignores duplicates. Check before searching the deck or relocating.
    if (doTeleport && transport->GetPassengers().count(bot))
        return false;

    WorldPosition botPos(bot);
    std::vector<WorldPosition> path;

    WorldPosition transPos = botPos.RandomPointOnTrans(transport, 20.0f, doTeleport ? nullptr : bot, path);

    if (!transPos)
        return false;

    if (doTeleport)
    {
        if (botTrans)
        {
            ElevLegDiagEvent(ai, bot, AI_VALUE(LastMovement&, "last movement"), "MoveOnTransport", "switch_remove"); // TEMP ELEV_LEG_DIAG
            botTrans->RemovePassenger(bot);
        }

        // A still-running world-space spline would be read as a transport offset
        // by Unit::UpdateSplineMovement() as soon as the bot is a passenger.
        ai->StopMoving();

        bot->GetMap()->PlayerRelocation(bot, transPos.getX(), transPos.getY(), transPos.getZ(), bot->GetOrientation());

        // Playerbots can retain stale transport-relative coordinates from an
        // earlier transport. Transport::AddPassenger() only recalculates the
        // passenger offset when t_pos.x is zero, so make sure this boarding
        // starts with clean transport data.
        bot->m_movementInfo.ClearTransportData();

        transport->AddPassenger(bot, true);
        if (!isAttached())
            return false;

        sPlayerbotAIConfig.logEvent(ai, "BoardTransport", transport->GetName(), std::to_string(transport->GetEntry()));
        if (!transport->GetObjectGuid().IsMOTransport()) // TEMP ELEV_LEG_DIAG
            ElevLegDiagEvent(ai, bot, AI_VALUE(LastMovement&, "last movement"), "MoveOnTransport", "board");
        bot->SendHeartBeat();
        return true;
    }

    bot->SetTransport(botTrans);

    if (path.empty())
    {
        path = WorldPosition(transport).getPathStepFrom(botPos, bot);

        if (path.empty())
            return false;
    }
    else
    {
        transport->AddPassenger(bot, true);
        if (!isAttached())
            return false;

        if (botTrans != transport)
        {
            sPlayerbotAIConfig.logEvent(ai, "BoardTransport", transport->GetName(), std::to_string(transport->GetEntry()));
            if (!transport->GetObjectGuid().IsMOTransport()) // TEMP ELEV_LEG_DIAG
                ElevLegDiagEvent(ai, bot, AI_VALUE(LastMovement&, "last movement"), "MoveOnTransport", "board_walk");
        }

        ai->StopMoving();

        if (!bot->GetMotionMaster()->empty())
            if (MovementGenerator* movgen = bot->GetMotionMaster()->top())
                movgen->Interrupt(*bot);

        bot->SendHeartBeat();

        if (!bot->GetMotionMaster()->empty())
            if (MovementGenerator* movgen = bot->GetMotionMaster()->top())
                movgen->Reset(*bot);
    }

    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
    {
        for (auto& p : path)
        {
            Creature* wpCreature = bot->SummonCreature(2334, p.getX(), p.getY(), p.getZ(), 0, TEMPSPAWN_TIMED_DESPAWN, 10000.0f);

            transport->AddPassenger(wpCreature, true);

            wpCreature->NearTeleportTo(p.getX(), p.getY(), p.getZ(), wpCreature->GetOrientation());

            ai->AddAura(wpCreature, 246);

            if (p == path.back())
                ai->AddAura(wpCreature, 1130);
        }
    }

    bot->GetMotionMaster()->Clear();

    std::vector<G3D::Vector3> pointPath = transPos.toPointsArray(path);
#ifndef MANGOSBOT_TWO
    bot->GetMotionMaster()->MovePath(pointPath, FORCED_MOVEMENT_RUN, false, false);
#else
    bot->GetMotionMaster()->MovePath(pointPath, FORCED_MOVEMENT_RUN, false);
#endif

    return true;
}

namespace
{
    // TEMP (transport-safe-exit): one TRANSPORT_SAFE_EXIT_DIAG line per teleport
    // disembark. Remove with LogSafeExit() once exit placement is accepted
    // (doc/TURTLE_DIAGNOSTICS.md).
    bool const kSafeExitDiag = true;

    float SafeExitNavRand()
    {
        return rand_norm_f();
    }

    // D (the stored dock node) is ClosestCorrectPoint() of the vessel's stop:
    // the nearest world-navmesh point to a hull hanging beside the platform,
    // i.e. by construction a point on the platform's walkable boundary, next to
    // the rail/gangway gap. Every teleporting bot lands on exactly that point.
    //
    // At disembark time only, pick a random point of the same navmesh polygon
    // region around D (findRandomPointAroundCircle: connected to D's polygon,
    // as the native Map::GetWalkRandomPosition does), that is
    //   - within kRadius of D (2D) and within kMaxDz of D's height,
    //   - in straight navmesh line of sight from D (Detour raycast, so not
    //     past a rail, pillar or wall - mangoszero's "DeckBlocked" idea),
    //   - at least kWantWall from the nearest navmesh edge/wall.
    // The first such point wins (random => bots spread out). Otherwise the
    // candidate with the most wall clearance that still beats D by kMinGain,
    // otherwise D itself. The stored node and TravelPath are untouched.
    struct SafeExitResult
    {
        WorldPosition pos;
        char const* result = "fallback";
        char const* reason = "";
        float wallD = -1.0f;
        float wall = -1.0f;
        uint32 tries = 0;
    };

    SafeExitResult ChooseSafeTransportExit(Player* bot, WorldPosition const& dock)
    {
        static float const kRadius = 6.0f;
        static float const kMaxDz = 1.5f;
        static float const kWantWall = 2.0f;
        static float const kMinGain = 0.75f;
        static uint32 const kTries = 16;

        SafeExitResult res;
        res.pos = dock;

        if (!dock || dock.getMapId() != bot->GetMapId())
        {
            res.reason = "othermap";
            return res;
        }

        dtNavMeshQuery const* query =
            MMAP::MMapFactory::createOrGetMMapManager()->GetNavMeshQuery(dock.getMapId(), bot->GetInstanceId());

        if (!query || !query->getAttachedNavMesh())
        {
            res.reason = "nonavmesh";
            return res;
        }

        auto navRead = query->getAttachedNavMesh()->acquireRead();

        // Same walkable surface ClosestCorrectPoint() used to make D.
        dtQueryFilter filter;
        filter.setIncludeFlags(NAV_GROUND);
        filter.setExcludeFlags(NAV_STEEP_SLOPES | NAV_WATER | NAV_MAGMA | NAV_SLIME);

        float const dockPt[VERTEX_SIZE] = { dock.getY(), dock.getZ(), dock.getX() };
        float const extents[VERTEX_SIZE] = { 2.0f, 2.0f, 2.0f };
        float startPt[VERTEX_SIZE];
        dtPolyRef startRef = INVALID_POLYREF;

        if (dtStatusFailed(query->findNearestPoly(dockPt, extents, &filter, &startRef, startPt)) || !startRef)
        {
            res.reason = "nopoly";
            return res;
        }

        float hitPos[VERTEX_SIZE];
        float hitNormal[VERTEX_SIZE];
        float wallD = 0.0f;
        if (dtStatusFailed(query->findDistanceToWall(startRef, startPt, kWantWall, &filter, &wallD, hitPos, hitNormal)))
            wallD = 0.0f;
        res.wallD = wallD;

        float bestWall = wallD + kMinGain;
        bool haveBest = false;
        WorldPosition bestPos;

        for (uint32 i = 0; i < kTries; ++i)
        {
            ++res.tries;

            dtPolyRef ref = INVALID_POLYREF;
            float pt[VERTEX_SIZE];

            if (dtStatusFailed(query->findRandomPointAroundCircle(startRef, startPt, kRadius, &filter,
                    SafeExitNavRand, &ref, pt)) || !ref)
                continue;

            if (!std::isfinite(pt[0]) || !std::isfinite(pt[1]) || !std::isfinite(pt[2]))
                continue;

            // The random point may lie beyond the radius (it picks a polygon
            // touching the circle), and on a stair/ledge of the same region.
            float const dx = pt[2] - dock.getX();
            float const dy = pt[0] - dock.getY();
            if (dx * dx + dy * dy > kRadius * kRadius)
                continue;

            if (std::fabs(pt[1] - dock.getZ()) > kMaxDz)
                continue;

            float t = 0.0f;
            dtPolyRef visited[16];
            int visitedCount = 0;
            if (dtStatusFailed(query->raycast(startRef, startPt, pt, &filter, &t, hitNormal, visited, &visitedCount, 16)) ||
                t < 0.999f)
                continue;

            float wall = 0.0f;
            if (dtStatusFailed(query->findDistanceToWall(ref, pt, kWantWall, &filter, &wall, hitPos, hitNormal)))
                continue;

            WorldPosition candidate(dock.getMapId(), pt[2], pt[0], pt[1], dock.getO());

            if (wall >= kWantWall)
            {
                res.pos = candidate;
                res.wall = wall;
                res.result = "safe";
                return res;
            }

            if (wall > bestWall)
            {
                bestWall = wall;
                bestPos = candidate;
                haveBest = true;
            }
        }

        if (haveBest)
        {
            res.pos = bestPos;
            res.wall = bestWall;
            res.result = "best";
            return res;
        }

        res.reason = "nocandidate";
        return res;
    }

    void LogSafeExit(Player* bot, GenericTransport* transport, WorldPosition const& dock, SafeExitResult const& res)
    {
        if (!kSafeExitDiag)
            return;

        Log::Instance().out(LOG_BOT_DIAG,
            "TRANSPORT_SAFE_EXIT_DIAG bot=%s entry=%u map=%u result=%s%s%s tries=%u "
            "D=%.2f,%.2f,%.2f exit=%.2f,%.2f,%.2f distD=%.2f wallD=%.2f wall=%.2f",
            bot->GetName(), transport ? transport->GetEntry() : 0, dock.getMapId(),
            res.result, res.reason[0] ? " reason=" : "", res.reason, res.tries,
            dock.getX(), dock.getY(), dock.getZ(),
            res.pos.getX(), res.pos.getY(), res.pos.getZ(),
            dock.distance(res.pos), res.wallD, res.wall);
    }
}

bool MovementAction::MoveOffTransport(PlayerbotAI* ai, WorldPosition exitPos, bool doTeleport)
{
    AiObjectContext* context = ai->GetAiObjectContext();
    Player* bot = ai->GetBot();
    WorldPosition botPos(bot);

    if (!bot->GetTransport())
    {
        return false;
    }

    GenericTransport* transport = bot->GetTransport();

    if (!transport->GetObjectGuid().IsMOTransport()) // TEMP ELEV_LEG_DIAG
    {
        char diagDetail[96];
        std::snprintf(diagDetail, sizeof(diagDetail), "to=%.2f,%.2f,%.2f teleport=%u",
            exitPos.getX(), exitPos.getY(), exitPos.getZ(), unsigned(doTeleport));
        ElevLegDiagEvent(ai, bot, AI_VALUE(LastMovement&, "last movement"), "MoveOffTransport", "remove", diagDetail);
    }

    transport->RemovePassenger(bot);

    if (doTeleport)
    {
        // Only the destination changes; TeleportTo() and everything around it
        // is as before. The bot is still on D's map (the docked vessel's).
        SafeExitResult const safeExit = ChooseSafeTransportExit(bot, exitPos);
        LogSafeExit(bot, transport, exitPos, safeExit);

        WorldPosition const& target = safeExit.pos;
        bot->TeleportTo(target.getMapId(), target.getX(), target.getY(), target.getZ(), target.getO(), 0);
        return true;
    }

    bot->NearTeleportTo(bot->m_movementInfo.pos.x, bot->m_movementInfo.pos.y, bot->m_movementInfo.pos.z, bot->m_movementInfo.pos.o);

    std::vector<WorldPosition> path = WorldPosition(bot).getPathStepFrom(exitPos, bot, false);

    if (path.empty())
    {
        return false;
    }

    if (exitPos.sqDistance(path.back()) > 5.0f)
    {
        return false;
    }

    bot->GetMotionMaster()->Clear();

    std::vector<G3D::Vector3> pointPath = exitPos.toPointsArray(path);
#ifndef MANGOSBOT_TWO
    bot->GetMotionMaster()->MovePath(pointPath, FORCED_MOVEMENT_RUN, false, false);
#else
    bot->GetMotionMaster()->MovePath(pointPath, FORCED_MOVEMENT_RUN, false);
#endif

    return true;
}

bool MovementAction::UseTransport(PlayerbotAI* ai, uint32 entry, WorldPosition dockPosition, WorldPosition exitPosition,
    bool doTeleport, bool* liftBoardingFailedAtDock)
{
    if (liftBoardingFailedAtDock)
        *liftBoardingFailedAtDock = false;

    AiObjectContext* context = ai->GetAiObjectContext();
    Player* bot = ai->GetBot();
    WorldPosition botPos(bot);

    // cmangos/playerbots a1b03ed: Mesa elevators (Elevatorcar.m2, display 360)
    // move vertically while their X/Y position stays the same.
    auto isMesaElevator = [](GenericTransport* trans) -> bool
    {
        GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(trans->GetEntry());
        return info && info->displayId == 360;
    };

    // Every elevator/tram (GAMEOBJECT_TYPE_TRANSPORT, the core's
    // ElevatorTransport) can have stops straight above one another, not only
    // display 360: Undercity elevator 20652 (display 455) put a bot off 96 yd
    // above its dock. "The car is at this dock" is a 3D test for all of them,
    // so the upper and lower stop are not treated as the same dock position.
    // Boats and zeppelins (GAMEOBJECT_TYPE_MO_TRANSPORT) keep the 2D distance.
    auto isElevatorTransport = [](GenericTransport* trans) -> bool
    {
        GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(trans->GetEntry());
        return info && info->type == GAMEOBJECT_TYPE_TRANSPORT;
    };

    auto dockDistanceSq = [&dockPosition, &isElevatorTransport](GenericTransport* trans) -> float
    {
        if (isElevatorTransport(trans))
            return dockPosition.sqDistance(WorldPosition(trans));

        return dockPosition.sqDistance2d(WorldPosition(trans));
    };

    GenericTransport* transport = bot->GetTransport();

    if (transport)
    {
        GameObjectInfo const* data = sGOStorage.LookupEntry<GameObjectInfo>(transport->GetEntry());
        std::string transportName = transport->GetName();
        if (transportName.empty())
            transportName = data->name;

        float const dockDistSq = dockDistanceSq(transport);

        if (dockPosition.mapid == bot->GetMapId() &&
            dockDistSq < INTERACTION_DISTANCE * INTERACTION_DISTANCE)
        {
            bool const movedOff = MoveOffTransport(ai, exitPosition, doTeleport);
            TraceDeeprunExitDecision(bot, movedOff ? "use_moveoff_true" : "use_moveoff_false",
                nullptr, static_cast<int32>(exitPosition.getMapId()), dockDistSq);
            ai->TellDebug(ai->GetMaster(), "Leaving transport " + transportName, "debug move");
            return true;
        }

        TraceDeeprunExitDecision(bot, dockPosition.mapid == bot->GetMapId() ? "use_outside_dock" : "use_wrong_map",
            nullptr, static_cast<int32>(exitPosition.getMapId()), dockDistSq);
        if (urand(0, 50))
            MoveOnTransport(ai, transport, doTeleport);

        ai->TellDebug(ai->GetMaster(), "Waiting ontop of transport " + transportName + " at " + std::to_string((uint32)dockPosition.fDist(transport)) + "y from docking.", "debug move");

        return false;
    }

    float minDist = 0;

    std::string transportName;

    for (auto& trans : dockPosition.getTransports(entry))
    {
        // UC_ELEVATOR_FIX_20261104: an elevator door (no floor) is never the car to board.
        if (!WorldPosition::IsPassengerTransport(trans->GetEntry()))
            continue;

        // Local addition to a1b03ed. Upstream moves every elevator all the
        // time; here only the car this bot asked for is kept current (see the
        // request below), so the choice of car must not depend on car heights.
        // A Mesa elevator never leaves its shaft: one that is not above/below
        // this dock (the other car of a pair, ~20 yd away) can never stop at
        // it. This cannot exclude a car that would pass the boarding test,
        // since the 2D distance is never larger than the 3D one.
        if (isMesaElevator(trans) &&
            dockPosition.sqDistance2d(WorldPosition(trans)) >= INTERACTION_DISTANCE * INTERACTION_DISTANCE)
            continue;

        // Which car serves this dock is a 2D question for every transport: a
        // car far below/above the dock in its own shaft must still be chosen
        // over an unrelated elevator, door or boat that is nearer in 3D.
        // Whether it is at the dock right now is tested with dockDistanceSq.
        float distance = dockPosition.sqDistance2d(WorldPosition(trans));

        if (minDist && distance > minDist)
            continue;

        transport = trans;
        minDist = distance;

        GameObjectInfo const* data = sGOStorage.LookupEntry<GameObjectInfo>(transport->GetEntry());
        transportName = transport->GetName();
        if (transportName.empty())
            transportName = data->name;
    }

    // Elevators and trams (type 11) are grid objects. The core moves them
    // server-side only while a bot asks for it (Player::RequestElevatorUpdate,
    // consumed by Map::UpdateDiscoveredCells); once aboard, being a passenger
    // keeps the car updated. Ask on every call while waiting, and make no
    // boarding decision on the call that issued a fresh request: the position
    // we would look at may not have been updated for a long time. The request
    // has to outlive the pause the caller takes after "not yet" (WaitForReach).
    if (transport && !transport->GetObjectGuid().IsMOTransport() && dockPosition.mapid == bot->GetMapId())
    {
        uint32 const now = WorldTimer::getMSTime();
        uint32 const lifetime = std::min<uint32>(15000, std::max<uint32>(3000, uint32(sPlayerbotAIConfig.maxWaitForMove) + 2000));
        // Live request for this very car = the core has updated it since.
        bool const positionIsCurrent = bot->GetElevatorUpdateRequest(now) == transport->GetObjectGuid();

        bot->RequestElevatorUpdate(transport->GetObjectGuid(), now, lifetime);

        if (!positionIsCurrent)
        {
            ai->TellDebug(ai->GetMaster(), "Waiting for transport " + transportName + " to report its position.", "debug move");
            return false;
        }
    }

    if (transport && dockPosition.mapid == bot->GetMapId() && dockDistanceSq(transport) < INTERACTION_DISTANCE * INTERACTION_DISTANCE)
    {
        // A walk toward the dock can start before the bot is a passenger.
        bool const boarded = MoveOnTransport(ai, transport, doTeleport) && bot->GetTransport() == transport;
        if (liftBoardingFailedAtDock)
            *liftBoardingFailedAtDock = !boarded && isElevatorTransport(transport);
        return boarded;
    }

    if (transportName.empty())
        ai->TellDebug(ai->GetMaster(), "Waiting for transport on different map.", "debug move");
    else
        ai->TellDebug(ai->GetMaster(), "Waiting for transport " + std::string(transportName) + " at " + std::to_string((uint32)sqrt(minDist)) + "y from docking.", "debug move");

    return false;
}

// A route link (pathObject == vessel) should store the vessel's way from stop A
// to stop B, so the leg in a TravelPath ends at stop B. Some stored links do
// not: Thunder Bluff elevator 4171 stores 913->914 as two copies of stop A.
// The leg in the path then never leaves the stop the bot boards at, and that
// stop would be recorded as the place to get off.
// When every route point of the leg lies at one stop, take stop B and its
// platform from the node graph instead: B is the far end of the link whose
// stored path is exactly these route points. Returns false, leaving the
// path-derived leg in place, for any route that does go somewhere and for a
// leg cut down to a single point (TransportTeleportType 2).
static bool FindLegFarStop(std::vector<PathNodePoint>::const_iterator first, std::vector<PathNodePoint>::const_iterator last,
    uint32 entry, WorldPosition& dock, WorldPosition& exit)
{
    static constexpr float LEG_DOCK_HOP_MAX = 20.0f; // makeDockNode snap radius

    if (!entry)
        return false;

    std::vector<WorldPosition> route;
    for (auto p = first; ; ++p)
    {
        if (p->entry == entry)
            route.push_back(p->point);

        if (p == last)
            break;
    }

    if (route.size() < 2)
        return false;

    WorldPosition const stopA = route.front();
    auto atStopA = [&stopA](WorldPosition const& pos)
    {
        return pos.getMapId() == stopA.getMapId() &&
            pos.sqDistance(stopA) < INTERACTION_DISTANCE * INTERACTION_DISTANCE;
    };

    for (WorldPosition const& pos : route)
        if (!atStopA(pos))
            return false; // the stored route leaves stop A: the path is usable

    std::shared_lock<std::shared_timed_mutex> nodeMapLock(sTravelNodeMap.m_nMapMtx);

    for (TravelNode* node : sTravelNodeMap.getNodes(stopA, INTERACTION_DISTANCE))
    {
        for (auto& link : *node->getLinks())
        {
            TravelNode* const farNode = link.first;
            TravelNodePath* const nodePath = link.second;
            if (!farNode || !nodePath || nodePath->getPathType() != TravelNodePathType::transport ||
                nodePath->getPathObject() != entry)
                continue;

            WorldPosition const stopB = *farNode->getPosition();
            if (atStopA(stopB))
                continue;

            std::vector<WorldPosition> const stored = nodePath->getPath();
            if (stored.size() != route.size())
                continue;

            bool samePath = true;
            for (size_t i = 0; samePath && i < stored.size(); ++i)
                samePath = stored[i].getMapId() == route[i].getMapId() && stored[i].sqDistance(route[i]) < 0.01f;

            if (!samePath)
                continue;

            dock = stopB;
            exit = stopB;

            // Platform of stop B: its short dock hop (pathObject 0 or the
            // vessel). 3D and never stop A itself, so the way back to a stop
            // straight below/above B is not mistaken for one.
            float bestSq = LEG_DOCK_HOP_MAX * LEG_DOCK_HOP_MAX;
            bool havePlatform = false;
            for (auto& hop : *farNode->getLinks())
            {
                if (!hop.first || hop.first == node || !hop.second || hop.second->getPathType() != TravelNodePathType::transport)
                    continue;

                uint64 const hopObject = hop.second->getPathObject();
                if (hopObject != 0 && hopObject != entry)
                    continue;

                WorldPosition const platform = *hop.first->getPosition();
                if (platform.getMapId() != stopB.getMapId() || atStopA(platform))
                    continue;

                float const hopSq = platform.sqDistance(stopB);
                if (hopSq <= bestSq)
                {
                    bestSq = hopSq;
                    exit = platform;
                    havePlatform = true;
                }
            }

            // loadNodeStore() adds every stored node with addNode(checkDuplicate),
            // which returns an already loaded node within 5 yd instead of
            // making a new one. A platform that close to its stop (Thunder
            // Bluff 938, 4.9 yd from 914) is therefore the stop node itself at
            // run time: the dock hop 914->938 became a self link and was
            // dropped, and the platform's walk links now leave from the stop.
            // Their stored paths still start on the platform, so take that.
            if (!havePlatform)
            {
                for (auto& walk : *farNode->getLinks())
                {
                    if (!walk.first || !walk.second || walk.second->getPathType() != TravelNodePathType::walk)
                        continue;

                    std::vector<WorldPosition> const walkPath = walk.second->getPath();
                    if (walkPath.empty())
                        continue;

                    WorldPosition const platform = walkPath.front();
                    if (platform.getMapId() != stopB.getMapId() || atStopA(platform))
                        continue;

                    float const hopSq = platform.sqDistance(stopB);
                    if (hopSq < 1.0f) // starts at the stop itself: not a platform
                        continue;

                    if (hopSq <= bestSq)
                    {
                        bestSq = hopSq;
                        exit = platform;
                    }
                }
            }

            return true;
        }
    }

    return false;
}

// Record the leg a bot just boarded: the last consecutive NODE_TRANSPORT point
// of this entry (the stop we leave at) and the point after it (the exit).
// 'entry' is the PATH key used to find the leg in the path; transport path
// points loaded from the saved node map can still carry pathObject 0 (see
// makeDockNode), so it may be 0. What is stored as lastTransportEntry must be
// the vessel actually boarded, since WaitForTransport/MinimalMove compare it
// with bot->GetTransport()->GetEntry().
static void RecordTransportLeg(LastMovement& lastMove, std::vector<PathNodePoint> const& path, uint32 entry, Player* bot = nullptr,
    PlayerbotAI* diagAi = nullptr, char const* diagSite = "RecordTransportLeg") // TEMP ELEV_LEG_DIAG: last two parameters
{
    GenericTransport* const boarded = bot ? bot->GetTransport() : nullptr;
    uint32 const boardedEntry = boarded ? boarded->GetEntry() : entry;

    auto it = std::find_if(path.begin(), path.end(), [entry](PathNodePoint const& p)
        { return p.type == PathNodeType::NODE_TRANSPORT && p.entry == entry; });
    if (it == path.end())
    {
        if (bot) // TEMP ELEV_LEG_DIAG
        {
            char diagDetail[64];
            std::snprintf(diagDetail, sizeof(diagDetail), "key=%u path_size=%u", entry, uint32(path.size()));
            ElevLegDiagEvent(diagAi, bot, lastMove, diagSite, "record_no_key_point", diagDetail);
        }
        return;
    }

    // The transport part of a TravelPath is one contiguous NODE_TRANSPORT run
    // built from the node graph (generateTransportNodes/makeDockNode):
    //   D_A (platform) , N_A (vessel origin at stop A) ... route ... N_B (vessel origin at stop B) , D_B (platform)
    // The dock hops D<->N can still carry entry 0 while the route carries the
    // vessel entry, so the old "same entry" walk stopped at D_A/N_A: dock was
    // the boarding platform and exit the vessel origin at the departure stop.
    // Walk the whole run instead (path key, boarded entry or 0 all belong to it;
    // another non-zero entry is another vessel and ends it).
    auto sameLeg = [&](PathNodePoint const& p)
    {
        return p.type == PathNodeType::NODE_TRANSPORT &&
            (p.entry == entry || p.entry == boardedEntry || p.entry == 0);
    };

    auto last = it;
    while (std::next(last) != path.end() && sameLeg(*std::next(last)))
        ++last;

    // Where the vessel stops for us is N_B (compared 2D with the vessel origin
    // in UseTransport), and where we step off is the platform D_B after it.
    // The dock hop is short (makeDockNode snaps within 20y of the stop); if the
    // run does not end in one, keep the old semantics (last run point / next point).
    static constexpr float LEG_DOCK_HOP_MAX_2D = 20.0f;
    bool const endsInDockHop = last != it &&
        std::prev(last)->point.getMapId() == last->point.getMapId() &&
        std::prev(last)->point.sqDistance2d(last->point) <= LEG_DOCK_HOP_MAX_2D * LEG_DOCK_HOP_MAX_2D;

    // A stored route that never leaves the boarding stop: far stop from the graph.
    WorldPosition farDock, farExit;
    bool const farStopFromGraph = FindLegFarStop(it, last, entry, farDock, farExit);

    lastMove.lastTransportEntry = boardedEntry;
    if (farStopFromGraph)
    {
        lastMove.transportLegDock = farDock;
        lastMove.transportLegExit = farExit;
    }
    else if (endsInDockHop)
    {
        lastMove.transportLegDock = std::prev(last)->point;
        lastMove.transportLegExit = last->point;

        // makeDockNode() starts the arrival hop at the stop lowered by a per-model
        // offset (Subway -10). UseTransport tests type-11 docks in 3D within 5 yd,
        // so that hop point can never match the car. Use the route point right
        // before the hop (N_B, the car origin at that stop) only when it is the
        // same stop: same X/Y and 5..10.5 yd above the hop point.
        auto const hop = std::prev(last);
        if (hop != it)
        {
            WorldPosition const& stop = std::prev(hop)->point;
            float const dz = stop.getZ() - hop->point.getZ();
            GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(boardedEntry);
            if (info && info->type == GAMEOBJECT_TYPE_TRANSPORT &&
                stop.getMapId() == hop->point.getMapId() &&
                stop.sqDistance2d(hop->point) < 0.5f * 0.5f &&
                dz >= INTERACTION_DISTANCE && dz <= 10.5f)
                lastMove.transportLegDock = stop;
        }
    }
    else
    {
        lastMove.transportLegDock = last->point;
        lastMove.transportLegExit = (std::next(last) != path.end()) ? std::next(last)->point : last->point;
    }

    // UC_ELEVATOR_FIX_20261105: a vertical elevator ride whose run goes on over
    // more than one dock hop at the arrival side (Undercity upper hall: stop ->
    // "Undervatorentry" -> "Undervatorentryentry", both pathObject 0). The rule
    // above then takes a point of the last hop as the dock (live: 1596.0,282.7,
    // 60.1 for car 20649, 9 yd beside the shaft), UseTransport never finds the
    // car within 5 yd of it, and the bot rides up and down without getting off
    // (no MoveOffTransport for 20649 since the restart). Where the car stops for
    // us is the vessel's last route point (N_B); we step off onto the first hop
    // point beside the shaft (D_B). Only when the recorded dock is not already
    // that stop, so every leg that works today keeps its dock and exit.
    if (!farStopFromGraph)
    {
        GameObjectInfo const* legInfo = sGOStorage.LookupEntry<GameObjectInfo>(boardedEntry);
        auto lastVessel = last;
        while (lastVessel != it && lastVessel->entry != entry && lastVessel->entry != boardedEntry)
            --lastVessel;

        static constexpr float LEG_DOCK_HOP_MAX_2D = 20.0f;
        float const stopSq = INTERACTION_DISTANCE * INTERACTION_DISTANCE;
        WorldPosition const& stopA = it->point;
        WorldPosition const& stopB = lastVessel->point;

        bool const verticalRide = legInfo && legInfo->type == GAMEOBJECT_TYPE_TRANSPORT && lastVessel != it &&
            stopA.getMapId() == stopB.getMapId() && stopA.sqDistance2d(stopB) < stopSq &&
            std::fabs(stopA.getZ() - stopB.getZ()) >= INTERACTION_DISTANCE;

        if (verticalRide && lastMove.transportLegDock.getMapId() == stopB.getMapId() &&
            lastMove.transportLegDock.sqDistance(stopB) >= stopSq)
        {
            lastMove.transportLegDock = stopB;
            for (auto p = std::next(lastVessel); p != path.end(); ++p)
            {
                if (p->point.getMapId() != stopB.getMapId())
                    break;
                float const d2 = p->point.sqDistance2d(stopB);
                if (d2 > LEG_DOCK_HOP_MAX_2D * LEG_DOCK_HOP_MAX_2D)
                    break;
                if (d2 >= 1.0f)
                {
                    lastMove.transportLegExit = p->point;
                    break;
                }
                if (p == last)
                    break;
            }
        }
    }

    if (bot) // TEMP ELEV_LEG_DIAG
    {
        char diagDetail[96];
        std::snprintf(diagDetail, sizeof(diagDetail), "key=%u path_size=%u dock_hop=%u far_stop_from_graph=%u", entry, uint32(path.size()), unsigned(endsInDockHop), unsigned(farStopFromGraph));
        ElevLegDiagEvent(diagAi, bot, lastMove, diagSite, "record_ok", diagDetail);
    }
}

bool MovementAction::MinimalMove(PlayerbotAI* ai)
{
    if (!sPlayerbotAIConfig.enableMinimalMove)
        return false;

    // Offline travel (hopping the remaining path by teleport, starting taxis
    // and boarding transports by teleport) is never used for RNDBOT/TESTBOT.
    // An inactive bot stays where it is until it is active again and walks.
    if (sRandomPlayerbotMgr.UsesNativeMovementOnly(ai->GetBot()))
        return false;

    auto pmo1 = sPerformanceMonitor.start(PERF_MON_ACTION, "minimalMove", ai);

    AiObjectContext* context = ai->GetAiObjectContext();
    Player* bot = ai->GetBot();
    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");

    if (bot->IsTaxiFlying() || lastMove.lastPath.RequiresNativeTravel())
        return false;

    // Aboard: the leg recorded at boarding decides, not lastPath (see WaitForTransport).
    if (bot->GetTransport() && lastMove.transportLegDock && lastMove.lastTransportEntry == bot->GetTransport()->GetEntry())
    {
        if (UseTransport(ai, lastMove.lastTransportEntry, lastMove.transportLegDock, lastMove.transportLegExit, true))
        {
            ElevLegDiagEvent(ai, bot, lastMove, "MinimalMove", "leg_clear", "reason=disembarked"); // TEMP ELEV_LEG_DIAG
            lastMove.lastTransportEntry = 0;
            lastMove.transportLegDock = WorldPosition();
            lastMove.transportLegExit = WorldPosition();
            lastMove.setPath(TravelPath());
        }
        return true;
    }

    if (lastMove.lastPath.empty())
        return false;

    time_t now = time(0);

    if (lastMove.nextTeleport > now)
        return false;

    lastMove.nextTeleport = now + sPlayerbotAIConfig.passiveDelay/1000; //For teleports/transports/ect 

    std::vector<PathNodePoint>& path = lastMove.lastPath.getPath();

    auto nextStep = path.begin();

    bool doDelay = true;

    //Taxi handling: Start taxi and remove path until it ends.
    if (nextStep->type == PathNodeType::NODE_FLIGHTPATH)
    {
        if (nextStep->point.sqDistance(bot) > INTERACTION_DISTANCE * INTERACTION_DISTANCE)
        {
            bot->TeleportTo(nextStep->point);

            return true;
        }

        if (!UseTaxi(ai, nextStep->entry, false))
            return false; // Retain this leg; nextTeleport already bounds retries.

        for (auto& step : path)
        {
            if (step.type == PathNodeType::NODE_FLIGHTPATH && step.entry == nextStep->entry)
                continue;

            lastMove.lastPath.cutTo(step, false); //Remove path until next walk or taxi.
            break;
        }

        return true;
    }

   //Transport handling: If not on transport wait for transport and teleport on it when it's near (and cut to last transport point). If on transport wait until it is near exit and teleport to exit.
    if (nextStep != path.end() && nextStep->type == PathNodeType::NODE_TRANSPORT)
    {
        auto exitStep = std::next(nextStep);

        WorldPosition exitPos = (exitStep != path.end()) ? exitStep->point : nextStep->point;

        bool didTransport = UseTransport(ai, nextStep->entry, nextStep->point, exitPos, true);

        if (!didTransport) //We did not board yet or are on the transport so just wait.
        {
            return true;
        }

        if (bot->GetTransport()) //Just boarded
        {
            RecordTransportLeg(lastMove, path, nextStep->entry, bot, ai, "MinimalMove");

            PathNodePoint lastStep = *nextStep;

            for (auto& step : path)
            {
                if (step.type == PathNodeType::NODE_TRANSPORT && step.entry == nextStep->entry)
                {
                    lastStep = step;
                    continue;
                }

                break;
            }

            lastMove.lastPath.cutTo(lastStep, false); //Remove path up to last transport point.

            return true;
        }

        //Ready to exit
        lastMove.lastPath.cutTo(*nextStep, true); //Removing boarding point.

        nextStep = path.begin();

        bot->TeleportTo(nextStep->point);

        return true;
    }

    //Skip over stuff we don't walk.
    if (!nextStep->isWalkable())
    {
        auto it = std::find_if(std::next(nextStep), path.end(), [](const auto& step) {
            return step.isWalkable();
        });

        if (it != path.end())
        {
            nextStep = it;
            doDelay = true;
        }
    }

    if (!nextStep->isWalkable())
        return false;

    if (ai->HasPlayerNearby(nextStep->point, sWorld.getConfig(CONFIG_FLOAT_LISTEN_RANGE_YELL)))
        return true;

    bot->TeleportTo(nextStep->point);

    if (std::next(nextStep) == path.end())
    {
        lastMove.lastPath.clear();
        return true;
    }

    uint32 time = 0;

    for (auto it = std::next(nextStep); it != path.end(); ++it)
    {
        time += (nextStep->point.distance(bot) / bot->GetSpeedInMotion()) * 1000;

        nextStep = it;

        if (!it->isWalkable() || time > sPlayerbotAIConfig.passiveDelay)
            break;
    }

    lastMove.nextTeleport = now + (time / 1000);

    lastMove.lastPath.cutTo(*nextStep, false);

    return true;
}

// LEGACY_RECOVERY: for a passenger with no recorded leg (boarded before the
// leg fixes, or its leg was lost), find the stop of THIS vessel it is at right
// now, from the travel-node graph only (generateTransportNodes/makeDockNode):
// a stop node N has a transport route link with pathObject == vessel entry to
// a distant stop, and a short dock hop (pathObject 0 or entry) to its walkable
// platform node D. Returns the pair whose N is 2D-closest to the vessel; the
// caller only acts when that N is within boarding/exit range (same test as
// UseTransport), so between stops the bot simply stays aboard.
static bool FindLegacyTransportStop(GenericTransport* transport, WorldPosition& dock, WorldPosition& exit, uint32& candidates)
{
    static constexpr float LEGACY_DOCK_HOP_MAX_2D = 20.0f; // makeDockNode snap radius
    static constexpr float LEGACY_STOP_SEARCH_RANGE = 100.0f;

    uint32 const entry = transport->GetEntry();
    WorldPosition const transPos(transport);
    float bestDistSq = FLT_MAX;
    bool found = false;

    std::shared_lock<std::shared_timed_mutex> nodeMapLock(sTravelNodeMap.m_nMapMtx);

    for (TravelNode* node : sTravelNodeMap.getNodes(transPos, LEGACY_STOP_SEARCH_RANGE))
    {
        bool isStopOfThisVessel = false;
        TravelNode* platform = nullptr;

        for (auto& link : *node->getLinks())
        {
            TravelNodePath* nodePath = link.second;
            if (!link.first || !nodePath || nodePath->getPathType() != TravelNodePathType::transport)
                continue;

            uint64 const pathObject = nodePath->getPathObject();
            float const hopSq = node->getPosition()->sqDistance2d(*link.first->getPosition());

            if (hopSq <= LEGACY_DOCK_HOP_MAX_2D * LEGACY_DOCK_HOP_MAX_2D)
            {
                if (pathObject == 0 || pathObject == entry)
                    platform = link.first;
            }
            else if (pathObject == entry)
                isStopOfThisVessel = true;
        }

        if (!isStopOfThisVessel || !platform)
            continue;

        ++candidates;

        float const distSq = node->getPosition()->sqDistance2d(transPos);
        if (distSq < bestDistSq)
        {
            bestDistSq = distSq;
            dock = *node->getPosition();
            exit = *platform->getPosition();
            found = true;
        }
    }

    return found;
}

// LEGACY_RECOVERY: already aboard a boat/zeppelin with no recorded leg at
// all. The original destination is unknown, so leave at the next stop of this
// vessel (immediately if it is at one now) and route afresh from shore.
// Bots with a recorded leg, elevators/trams and bots following a real player
// never enter here. Runs from WaitForTransport (MoveTo2) and every AI update
// (PlayerbotAI::UpdateAI) so other actions cannot make the bot miss the docking
// window. One shared per-bot 1s throttle gates both call sites, and once the bot
// is off the vessel GetTransport() is null, so MoveOffTransport runs only once.
MovementAction::LegacyTransportRecovery MovementAction::TryLegacyTransportRecovery(PlayerbotAI* ai)
{
    if (!ai)
        return LegacyTransportRecovery::NotApplicable;

    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported())
        return LegacyTransportRecovery::NotApplicable;

    GenericTransport* orphanTransport = bot->GetTransport();
    if (!orphanTransport)
        return LegacyTransportRecovery::NotApplicable;

    AiObjectContext* context = ai->GetAiObjectContext();
    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");

    if (lastMove.lastTransportEntry || lastMove.transportLegDock || lastMove.transportLegExit ||
        !orphanTransport->GetGOInfo() || orphanTransport->GetGOInfo()->type != GAMEOBJECT_TYPE_MO_TRANSPORT ||
        ai->HasRealPlayerMaster())
        return LegacyTransportRecovery::NotApplicable;

    uint32 const nowMs = WorldTimer::getMSTime();
    static BoundedBotThrottle legacyRecoveryScanThrottle;
    if (!legacyRecoveryScanThrottle.Allow(bot->GetGUIDLow(), nowMs, 1000))
        return LegacyTransportRecovery::Waiting; // stay aboard between scans

    WorldPosition stopDock, stopExit;
    uint32 candidates = 0;
    bool const haveStop = FindLegacyTransportStop(orphanTransport, stopDock, stopExit, candidates);
    float const stopDist = haveStop ? sqrtf(stopDock.sqDistance2d(WorldPosition(orphanTransport))) : -1.0f;
    bool const atStop = haveStop && stopDock.getMapId() == bot->GetMapId() && stopDist < INTERACTION_DISTANCE;

    if (!atStop)
        return LegacyTransportRecovery::Waiting;

    if (!UseTransport(ai, orphanTransport->GetEntry(), stopDock, stopExit, sPlayerbotAIConfig.transportTeleportType > 0))
    {
        static BoundedBotThrottle legacyRecoveryFailThrottle;
        if (legacyRecoveryFailThrottle.Allow(bot->GetGUIDLow(), nowMs, 10000))
            sLog.outError("LEGACY_RECOVERY bot=%s transport=%u map=%u candidates=%u dist=%.2f action=exit_failed",
                bot->GetName(), orphanTransport->GetEntry(), bot->GetMapId(), candidates, stopDist);
        return LegacyTransportRecovery::Waiting;
    }

    sLog.outError("LEGACY_RECOVERY bot=%s transport=%u map=%u action=disembarked",
        bot->GetName(), orphanTransport->GetEntry(), bot->GetMapId());

    // Off the vessel: drop stale travel/leg state, route afresh from the platform.
    lastMove.lastTransportEntry = 0;
    lastMove.transportLegDock = WorldPosition();
    lastMove.transportLegExit = WorldPosition();
    lastMove.setPath(TravelPath());
    return LegacyTransportRecovery::Disembarked;
}

bool MovementAction::WaitForTransport()
{
    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");

    TraceDeeprunExitDecision(bot, "wait_enter", this);
    ElevLegDiagState(ai, bot, "WaitForTransport"); // TEMP ELEV_LEG_DIAG

    // LEGACY_RECOVERY: already aboard a boat/zeppelin with no recorded leg at
    // all (see TryLegacyTransportRecovery). Also run from PlayerbotAI::UpdateAI.
    switch (TryLegacyTransportRecovery(ai))
    {
        case LegacyTransportRecovery::Waiting:
            return true;  // wait aboard for the next stop
        case LegacyTransportRecovery::Disembarked:
            return false; // off the vessel: route afresh from the platform
        case LegacyTransportRecovery::NotApplicable:
            break;
    }

    // Check if we need to resume transport journey
    if (!lastMove.lastTransportEntry)
    {
        TraceDeeprunExitDecision(bot, "wait_no_leg", this);
        return false;
    }

    GenericTransport* transport = bot->GetTransport();

    // The leg recorded at boarding drives disembarking. lastPath is rewritten
    // by every MoveTo2 while aboard and, for TransportTeleportType 2,
    // UpcommingSpecialMovement() has no on-transport exit branch at all.
    if (!transport || transport->GetEntry() != lastMove.lastTransportEntry || !lastMove.transportLegDock)
    {
        TraceDeeprunExitDecision(bot, !transport ? "wait_no_transport" :
            (transport->GetEntry() != lastMove.lastTransportEntry ? "wait_entry_mismatch" : "wait_no_dock"), this);
        ElevLegDiagEvent(ai, bot, lastMove, "WaitForTransport", "leg_clear", // TEMP ELEV_LEG_DIAG
            !transport ? "reason=no_transport" :
            (transport->GetEntry() != lastMove.lastTransportEntry ? "reason=entry_mismatch" : "reason=no_dock"));
        lastMove.lastTransportEntry = 0;
        lastMove.transportLegDock = WorldPosition();
        lastMove.transportLegExit = WorldPosition();
        return false;
    }

    if (!UseTransport(ai, lastMove.lastTransportEntry, lastMove.transportLegDock, lastMove.transportLegExit, sPlayerbotAIConfig.transportTeleportType > 0))
    {
        TraceDeeprunExitDecision(bot, "wait_keep_aboard", this);
        return true; // still aboard: do not let MoveTo2 overwrite lastPath
    }

    // Disembarked: route afresh from the exit.
    TraceDeeprunExitDecision(bot, "wait_resume_route", this);
    ElevLegDiagEvent(ai, bot, lastMove, "WaitForTransport", "leg_clear", "reason=disembarked"); // TEMP ELEV_LEG_DIAG
    lastMove.lastTransportEntry = 0;
    lastMove.transportLegDock = WorldPosition();
    lastMove.transportLegExit = WorldPosition();
    lastMove.setPath(TravelPath());
    return false;
}

// TD30: vertical tolerance between the bot and the lastPath point it would
// continue from. Same value as the vertical half-extent PathInfo::FindWalkPoly
// searches around a start position (zSearchDist default, PathFinder.h): a
// point further off than that is not on the layer the bot's own path starts on.
static constexpr float TD30_LAST_PATH_LAYER_MAX_Z = 10.0f;

// TD30: false when lastPath continues on another vertical layer than the bot
// (e.g. a path on the Ironforge city floor while the bot is ~50-80 yd below it).
// Uses the start point selection of TravelPath::getNextPoint (ClipPath): the
// walkable point on the bot's map with the smallest 3D distance. The layer is
// wrong when that point is further off vertically than the tolerance plus its
// horizontal distance (steeper than 45 degrees beyond the tolerance), so
// ordinary slopes and stairs with sparse path points are still accepted.
// Without such a point the path is not judged (existing behaviour).
static bool IsLastPathOnBotLayer(TravelPath& lastPath, const WorldPosition& startPosition)
{
    PathNodePoint const* closest = nullptr;
    float minDist = 0.0f;

    for (auto const& p : lastPath.getPath())
    {
        if (p.point.getMapId() != startPosition.getMapId() || !p.isWalkable())
            continue;

        float const curDist = p.point.distance(startPosition);
        if (!closest || curDist <= minDist)
        {
            minDist = curDist;
            closest = &p;
        }
    }

    if (!closest)
        return true;

    float const dXY = sqrtf(closest->point.sqDistance2d(startPosition));
    float const dZ = fabs(closest->point.getZ() - startPosition.getZ());
    return dZ <= TD30_LAST_PATH_LAYER_MAX_Z + dXY;
}

// TW_PATH_FILE_LOG_20261001
// Keep temporary path diagnostics out of the mangos console.
static void TwPathFileLog(char const* line)
{
    static bool const opened =
        sPlayerbotAIConfig.openLog("tw_path.log", "a", true);

    if (opened)
        sPlayerbotAIConfig.log("tw_path.log", line);
}

// TEMP TD31-DIAG: names for the TW_PATH_ABNORMAL log line.
static char const* Td31OriginName(ResolvePathOrigin origin)
{
    switch (origin)
    {
        case ResolvePathOrigin::EARLY_LASTPATH:       return "EARLY_LASTPATH";
        case ResolvePathOrigin::REPLACED_BY_LASTPATH: return "REPLACED_BY_LASTPATH";
        case ResolvePathOrigin::FRESH_FULLPATH:       return "FRESH_FULLPATH";
        case ResolvePathOrigin::FRESH_NAVMESH:        return "FRESH_NAVMESH";
        case ResolvePathOrigin::SYNTHETIC:            return "SYNTHETIC";
        case ResolvePathOrigin::PARTIAL_FALLBACK:     return "PARTIAL_FALLBACK"; // MOVEMENT_LIFECYCLE_20261001
        default:                                      return "UNKNOWN";
    }
}

static char const* Td31NodeTypeName(PathNodeType type)
{
    switch (type)
    {
        case PathNodeType::NODE_PREPATH:       return "PREPATH";
        case PathNodeType::NODE_PATH:          return "PATH";
        case PathNodeType::NODE_NODE:          return "NODE";
        case PathNodeType::NODE_AREA_TRIGGER:  return "AREA_TRIGGER";
        case PathNodeType::NODE_TRANSPORT:     return "TRANSPORT";
        case PathNodeType::NODE_FLIGHTPATH:    return "FLIGHTPATH";
        case PathNodeType::NODE_TELEPORT:      return "TELEPORT";
        case PathNodeType::NODE_STATIC_PORTAL: return "STATIC_PORTAL";
        default:                               return "UNKNOWN";
    }
}

// TEMP TD31-DIAG: same area test as the IF AH abnormal-climb check in MoveTo2
// (map 0, 150 yd 2D around -4900,-950). Used for the makeShortCut comparison
// and the pre-teleport abnormal-path log.
static bool Td31InIfAhWatchArea(Player* bot, const WorldPosition& startPos)
{
    return bot->GetMapId() == 0 &&
        startPos.sqDistance2d(WorldPosition(0, -4900.0f, -950.0f, 0)) < 150.0f * 150.0f;
}

// IF AH abnormal-climb analysis, moved unchanged out of MoveTo2 (TD31-DIAG) so
// the pre-teleport diagnostics use exactly the same test as the reject guard.
// Same loop, same arithmetic, same order.
static bool IsIfAhAbnormalClimb(const WorldPosition& startPos, TravelPath& movePath, float& maxZDelta)
{
    // Calculate total XY distance and total Z change in path
    float totalXY = 0.0f;
    float totalZ = 0.0f;
    maxZDelta = 0.0f;
    WorldPosition prevPos = startPos;

    for (const auto& point : movePath.getPointPath())
    {
        float dXY = sqrtf(prevPos.sqDistance2d(WorldPosition(0, point.coord_x, point.coord_y, 0)));
        float dZ = fabs(point.coord_z - prevPos.coord_z);
        totalXY += dXY;
        totalZ += dZ;
        if (dZ > maxZDelta) maxZDelta = dZ;
        prevPos = point;
    }

    // Check if Z change is abnormally large compared to XY (climbing through roof)
    // Normal walking should have Z/X ratio < 0.5, roof climbing can be > 2.0
    return (totalZ > 5.0f && totalXY > 0.1f && totalZ / totalXY > 1.5f) || maxZDelta > 50.0f;
}

// TEMP TD31-DIAG: one TW_PATH_ABNORMAL line per abnormal path: formatted into
// one buffer and written with a single log call. No throttle.
// jump_idx is the segment with the largest Z step, same order and strict '>'
// as maxZDelta: 0 = bot -> point #0, i = point #(i-1) -> point #i,
// -1 = no Z step at all.
static void Td31LogAbnormalPath(Player* bot, const WorldPosition& startPos, const WorldPosition& endPos,
    TravelPath& movePath, ResolvePathOrigin origin, float maxZDelta, uint32 waterAdj, int32 clipped,
    bool shortCut, bool detailedMove, char const* action)
{
    std::vector<PathNodePoint>& path = movePath.getPath();
    int jumpIdx = -1;
    float jumpDz = 0.0f;
    WorldPosition jumpFrom = startPos;
    WorldPosition jumpTo = startPos;
    char const* jumpFromType = "BOT";
    char const* jumpToType = "NONE";
    WorldPosition prev = startPos;
    char const* prevType = "BOT";
    for (size_t i = 0; i < path.size(); ++i)
    {
        float const dZ = fabs(path[i].point.getZ() - prev.getZ());
        if (dZ > jumpDz)
        {
            jumpDz = dZ;
            jumpIdx = int(i);
            jumpFrom = prev;
            jumpTo = path[i].point;
            jumpFromType = prevType;
            jumpToType = Td31NodeTypeName(path[i].type);
        }
        prev = path[i].point;
        prevType = Td31NodeTypeName(path[i].type);
    }

    WorldPosition const first = movePath.getFront();
    WorldPosition const end = movePath.getBack();
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "TW_PATH_ABNORMAL name=%s guid=%u bot=%.2f,%.2f,%.2f@%u target=%.2f,%.2f,%.2f@%u "
        "end=%.2f,%.2f,%.2f@%u origin=%s points=%u first=%.2f,%.2f,%.2f@%u "
        "jump_idx=%d jump_from=%.2f,%.2f,%.2f jump_to=%.2f,%.2f,%.2f jump_types=%s>%s "
        "maxZ_delta=%.1f water_adj=%u clipped=%d shortcut=%u detailedMove=%u action=%s",
        bot->GetName(), bot->GetGUIDLow(),
        startPos.getX(), startPos.getY(), startPos.getZ(), startPos.getMapId(),
        endPos.getX(), endPos.getY(), endPos.getZ(), endPos.getMapId(),
        end.getX(), end.getY(), end.getZ(), end.getMapId(),
        Td31OriginName(origin), uint32(path.size()),
        first.getX(), first.getY(), first.getZ(), first.getMapId(),
        jumpIdx,
        jumpFrom.getX(), jumpFrom.getY(), jumpFrom.getZ(),
        jumpTo.getX(), jumpTo.getY(), jumpTo.getZ(),
        jumpFromType, jumpToType,
        maxZDelta, waterAdj, int(clipped), unsigned(shortCut), unsigned(detailedMove), action);
    TwPathFileLog(buf);
}

// TEMP TD32-DIAG: clip/selection diagnostics for the IF AH abnormal path.
// Only called right after a TW_PATH_ABNORMAL line (same watch area, same
// abnormal verdict). Reads copies of the path; changes nothing.
//
// raw     = path as ResolveMovePath returned it (before makeShortCut)
// pre     = path as ClipPath received it (after makeShortCut)
// clipPos = WorldPosition(mover), the position ClipPath/getNextPoint used
// chosenIdx = index in pre of the point ClipPath cut to (first match, the
//             same std::find that cutTo uses), -1 if not found
//
// closest_idx replays getNextPoint's start selection (walkable, same map,
// smallest 3D distance, '<=' so the last of equal points). proj_next=1 means
// the chosen point is closest_idx+1 (getNextPoint's projection step).
// alt_* is the walkable same-map point within TD32_ALT_XY (2D) of the mover
// with the smallest |dZ|; better_z=1 when its |dZ| is more than
// TD32_BETTER_Z_MARGIN smaller than the chosen point's.
// *_onlayer counts walkable same-map points within TD32_ALT_XY (2D) and
// TD32_LAYER_DZ vertically of the mover.
// dZ is signed: point Z minus mover Z.
static constexpr float TD32_ALT_XY = 30.0f;
static constexpr float TD32_LAYER_DZ = 3.0f;
static constexpr float TD32_BETTER_Z_MARGIN = 5.0f;
static constexpr int TD32_WINDOW = 3;

static uint32 Td32CountOnLayer(std::vector<PathNodePoint> const& path, const WorldPosition& pos)
{
    uint32 count = 0;
    for (auto const& p : path)
    {
        if (p.point.getMapId() != pos.getMapId() || !p.isWalkable())
            continue;
        if (p.point.sqDistance2d(pos) <= TD32_ALT_XY * TD32_ALT_XY &&
            fabs(p.point.getZ() - pos.getZ()) <= TD32_LAYER_DZ)
            ++count;
    }
    return count;
}

static void Td32LogClipDiag(Player* bot, char const* action, const WorldPosition& clipPos,
    std::vector<PathNodePoint> const& raw, std::vector<PathNodePoint> const& pre,
    int chosenIdx, uint32 postSize)
{
    int closestIdx = -1;
    float closestDist = 0.0f;
    int nearXYIdx = -1;
    float nearXY = 0.0f;
    int altIdx = -1;
    float altAbsDz = 0.0f;

    for (size_t i = 0; i < pre.size(); ++i)
    {
        PathNodePoint const& p = pre[i];
        if (p.point.getMapId() != clipPos.getMapId() || !p.isWalkable())
            continue;

        float const d3 = p.point.distance(clipPos);
        if (closestIdx < 0 || d3 <= closestDist)
        {
            closestDist = d3;
            closestIdx = int(i);
        }

        float const xy = sqrtf(p.point.sqDistance2d(clipPos));
        if (nearXYIdx < 0 || xy < nearXY)
        {
            nearXY = xy;
            nearXYIdx = int(i);
        }

        float const absDz = fabs(p.point.getZ() - clipPos.getZ());
        if (xy <= TD32_ALT_XY && (altIdx < 0 || absDz < altAbsDz))
        {
            altAbsDz = absDz;
            altIdx = int(i);
        }
    }

    auto describe = [&clipPos](std::vector<PathNodePoint> const& path, int idx, char* out, size_t outSize)
    {
        if (idx < 0 || size_t(idx) >= path.size())
        {
            snprintf(out, outSize, "-1");
            return;
        }
        WorldPosition const& pt = path[idx].point;
        snprintf(out, outSize, "%d:%s xy=%.1f dz=%.1f d3=%.1f",
            idx, Td31NodeTypeName(path[idx].type), sqrtf(pt.sqDistance2d(clipPos)),
            pt.getZ() - clipPos.getZ(), pt.distance(clipPos));
    };

    char rawFirst[96], chosen[96], closest[96], nearest[96], alt[96];
    describe(raw, raw.empty() ? -1 : 0, rawFirst, sizeof(rawFirst));
    describe(pre, chosenIdx, chosen, sizeof(chosen));
    describe(pre, closestIdx, closest, sizeof(closest));
    describe(pre, nearXYIdx, nearest, sizeof(nearest));
    describe(pre, altIdx, alt, sizeof(alt));

    float const chosenAbsDz = (chosenIdx >= 0 && size_t(chosenIdx) < pre.size()) ?
        fabs(pre[chosenIdx].point.getZ() - clipPos.getZ()) : 0.0f;
    bool const betterZ = chosenIdx >= 0 && altIdx >= 0 && altAbsDz + TD32_BETTER_Z_MARGIN < chosenAbsDz;
    bool const projNext = chosenIdx >= 0 && closestIdx >= 0 && chosenIdx == closestIdx + 1;
    int const tailCut = chosenIdx >= 0 ? int(pre.size()) - chosenIdx - int(postSize) : -1;

    // Points around the chosen index (or around closest_idx if not found).
    char window[512];
    window[0] = 0;
    int const center = chosenIdx >= 0 ? chosenIdx : closestIdx;
    if (center >= 0)
    {
        int const from = std::max(0, center - TD32_WINDOW);
        int const to = std::min(int(pre.size()) - 1, center + TD32_WINDOW);
        for (int i = from; i <= to; ++i)
        {
            WorldPosition const& pt = pre[i].point;
            char item[80];
            snprintf(item, sizeof(item), "%s%d:%s:%.1f,%.1f,%.1f", i == from ? "" : "|",
                i, Td31NodeTypeName(pre[i].type), pt.getX(), pt.getY(), pt.getZ());
            strncat(window, item, sizeof(window) - strlen(window) - 1);
        }
    }

    char buf[2048];
    snprintf(buf, sizeof(buf),
        "TW_PATH_CLIP name=%s guid=%u action=%s clip_pos=%.2f,%.2f,%.2f@%u "
        "raw_points=%u raw_first=[%s] raw_onlayer=%u "
        "pre_points=%u pre_onlayer=%u post_points=%u tail_cut=%d "
        "chosen=[%s] closest=[%s] proj_next=%u nearest_xy=[%s] alt=[%s] better_z=%u "
        "window=%s",
        bot->GetName(), bot->GetGUIDLow(), action,
        clipPos.getX(), clipPos.getY(), clipPos.getZ(), clipPos.getMapId(),
        uint32(raw.size()), rawFirst, Td32CountOnLayer(raw, clipPos),
        uint32(pre.size()), Td32CountOnLayer(pre, clipPos), postSize, tailCut,
        chosen, closest, unsigned(projNext), nearest, alt, unsigned(betterZ),
        center >= 0 ? window : "-");
    TwPathFileLog(buf);
}

// TEMP TD33-DIAG: short name of the path source for the TD33 trace lines.
static char const* Td33SrcName(ResolvePathOrigin origin)
{
    switch (origin)
    {
        case ResolvePathOrigin::FRESH_FULLPATH:       return "fresh_fullpath";
        case ResolvePathOrigin::FRESH_NAVMESH:        return "fresh_navmesh";
        case ResolvePathOrigin::EARLY_LASTPATH:       return "early_lastpath";
        case ResolvePathOrigin::REPLACED_BY_LASTPATH: return "lastpath_replace";
        case ResolvePathOrigin::SYNTHETIC:            return "synthetic";
        case ResolvePathOrigin::PARTIAL_FALLBACK:     return "partial_fallback"; // MOVEMENT_LIFECYCLE_20261001
        default:                                      return "unknown";
    }
}

// TEMP TD33-DIAG: for rawPathFailed=1 only, the inputs of MoveTo2's
// generatePath predicate (plus transport, which TD29 also checks), read with
// the same calls. Empty string otherwise. noPath and generatePath are the
// values MoveTo2 computed.
static void Td33GenPathFlags(Player* bot, bool rawPathFailed, bool noPath, bool generatePath,
    char* out, size_t outSize)
{
    if (!rawPathFailed)
    {
        out[0] = 0;
        return;
    }

    snprintf(out, outSize,
        " noPath=%u flying=%u swimming=%u inWater=%u underwater=%u transport=%u generatePath=%u",
        unsigned(noPath), unsigned(bot->IsFlying()), unsigned(bot->HasMovementFlag(MOVEFLAG_SWIMMING)),
        unsigned(bot->IsInWater()), unsigned(sServerFacade.IsUnderwater(bot)),
        unsigned(bot->GetTransport() != nullptr), unsigned(generatePath));
}

// TEMP TD33-DIAG: trace a 1-point path that is about to be stored as lastPath
// in MoveTo2 while its single point is off the bot's layer. Only inside the
// IF AH watch area; "abnormal" is the same IsIfAhAbnormalClimb test as the
// reject guard (bot -> point). Diagnostics only: reads the path, stores
// nothing. One log call per hit, no throttle.
//
// site:   resolve  = setPath right after ResolveMovePath (+ TD29 clear)
//         pre_clip = setPath after makeShortCut, before ClipPath
// src:    fresh_fullpath / fresh_navmesh / early_lastpath /
//         lastpath_replace / synthetic / unknown (from ResolvePathOrigin)
// prev_points: size of lastMove.lastPath before this setPath
// shortcut: makeShortCut changed the path (pre_clip only, -1 = n/a)
// dz is signed: point Z minus bot Z.
static void Td33TraceSetPath(Player* bot, char const* site, const WorldPosition& startPos,
    const WorldPosition& endPos, TravelPath& movePath, ResolvePathOrigin origin,
    bool rawPathFailed, uint32 prevPoints, int shortCut, bool noPath, bool generatePath)
{
    if (movePath.getPath().size() != 1 || !Td31InIfAhWatchArea(bot, startPos))
        return;

    float maxZDelta = 0.0f;
    if (!IsIfAhAbnormalClimb(startPos, movePath, maxZDelta))
        return;

    PathNodePoint const& p = movePath.getPath().front();
    WorldPosition const& pt = p.point;
    char genFlags[160];
    Td33GenPathFlags(bot, rawPathFailed, noPath, generatePath, genFlags, sizeof(genFlags));
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "TW_PATH_SETPATH1 name=%s guid=%u site=%s origin=%s src=%s rawPathFailed=%u points=%u type=%s "
        "prev_points=%u shortcut=%d bot=%.2f,%.2f,%.2f@%u point=%.2f,%.2f,%.2f@%u "
        "xy=%.1f dz=%.1f d3=%.1f target=%.2f,%.2f,%.2f@%u target_dist=%.1f point_is_target=%u%s",
        bot->GetName(), bot->GetGUIDLow(), site, Td31OriginName(origin), Td33SrcName(origin),
        unsigned(rawPathFailed), uint32(movePath.getPath().size()), Td31NodeTypeName(p.type),
        prevPoints, shortCut,
        startPos.getX(), startPos.getY(), startPos.getZ(), startPos.getMapId(),
        pt.getX(), pt.getY(), pt.getZ(), pt.getMapId(),
        sqrtf(pt.sqDistance2d(startPos)), pt.getZ() - startPos.getZ(), pt.distance(startPos),
        endPos.getX(), endPos.getY(), endPos.getZ(), endPos.getMapId(),
        startPos.distance(endPos), unsigned(pt == endPos), genFlags);
    TwPathFileLog(buf);
}

// TEMP TD33-DIAG: replay of the start selection ClipPath does on this path:
// TravelPath::getNextPoint(clipPos, 0.0f, false) (private, so replayed here
// step by step with the same public shouldMoveToNextPoint and
// projectOnSegment), followed by cutTo's std::find (first equal element).
// Read-only on the path. Returns the index ClipPath would cut to, or -1.
static int Td33PredictClipIdx(TravelPath& path, const WorldPosition& clipPos)
{
    std::vector<PathNodePoint>& fullPath = path.getPath();
    if (fullPath.empty())
        return -1;

    float minDist = FLT_MAX;
    auto startP = fullPath.begin();

    // getNextPoint: closest walkable point on the same map ('<=': last of equals).
    for (auto p = startP; p != fullPath.end(); p++)
    {
        if (p->point.getMapId() != clipPos.getMapId())
            continue;

        float curDist = p->point.distance(clipPos);

        if (!p->isWalkable())
            continue;

        if (curDist <= minDist)
        {
            minDist = curDist;
            startP = p;
        }
    }

    float moveDist = startP->point.distance(clipPos);

    // getNextPoint: move as far as allowed (maxDist 0.0f, as ClipPath passes).
    for (auto p = startP; p != fullPath.end(); p++)
    {
        if (path.shouldMoveToNextPoint(clipPos, fullPath.begin(), fullPath.end(), p, moveDist, 0.0f))
            continue;

        startP = p;

        break;
    }

    if (startP != fullPath.end() && startP->isWalkable())
    {
        auto nextP = std::next(startP);

        // getNextPoint: bot between startP and nextP -> nextP.
        if (nextP != fullPath.end())
        {
            float project = clipPos.projectOnSegment(startP->point, nextP->point);
            if (project > 0.0f && project < 1.0f)
                startP = nextP;
        }
    }

    if (startP == fullPath.end())
        return -1;

    // cutTo: first element equal to the chosen point.
    auto const it = std::find(fullPath.begin(), fullPath.end(), *startP);
    return it == fullPath.end() ? -1 : int(it - fullPath.begin());
}

// TEMP TD33-DIAG: trace a path of any length that is about to be stored as
// lastPath in MoveTo2 while the point ClipPath would pick from it (replayed
// with Td33PredictClipIdx from the mover's position) is off the bot's layer.
// "Abnormal" is IsIfAhAbnormalClimb on the single segment bot -> chosen point
// (the reject guard's test). Only inside the IF AH watch area. Read-only, one
// log call per hit, no throttle. Also fires for 1-point paths (next to
// TW_PATH_SETPATH1).
//
// onlayer: walkable same-map points of the stored path within TD32_ALT_XY (2D)
//          and TD32_LAYER_DZ of the mover (at site=resolve this is the raw
//          ResolveMovePath path; at pre_clip the path after makeShortCut).
// alt:     walkable same-map point within TD32_ALT_XY (2D) with the smallest
//          |dZ|; better_z=1 when it is more than TD32_BETTER_Z_MARGIN better
//          than the chosen point.
static void Td33TraceSetClipBad(Player* bot, Unit* mover, char const* site, const WorldPosition& startPos,
    const WorldPosition& endPos, TravelPath& movePath, ResolvePathOrigin origin, bool rawPathFailed,
    bool noPath, bool generatePath)
{
    if (movePath.empty() || !Td31InIfAhWatchArea(bot, startPos))
        return;

    WorldPosition const clipPos(mover);
    int const chosenIdx = Td33PredictClipIdx(movePath, clipPos);
    if (chosenIdx < 0)
        return;

    std::vector<PathNodePoint> const& path = movePath.getPath();
    PathNodePoint const& chosen = path[chosenIdx];

    TravelPath chosenOnly;
    chosenOnly.addPoint(chosen);
    float maxZDelta = 0.0f;
    if (!IsIfAhAbnormalClimb(startPos, chosenOnly, maxZDelta))
        return;

    int altIdx = -1;
    float altAbsDz = 0.0f;
    for (size_t i = 0; i < path.size(); ++i)
    {
        PathNodePoint const& p = path[i];
        if (p.point.getMapId() != clipPos.getMapId() || !p.isWalkable())
            continue;
        if (p.point.sqDistance2d(clipPos) > TD32_ALT_XY * TD32_ALT_XY)
            continue;
        float const absDz = fabs(p.point.getZ() - clipPos.getZ());
        if (altIdx < 0 || absDz < altAbsDz)
        {
            altAbsDz = absDz;
            altIdx = int(i);
        }
    }

    WorldPosition const& cp = chosen.point;
    float const chosenAbsDz = fabs(cp.getZ() - clipPos.getZ());
    bool const betterZ = altIdx >= 0 && altAbsDz + TD32_BETTER_Z_MARGIN < chosenAbsDz;

    char alt[128];
    if (altIdx >= 0)
    {
        WorldPosition const& ap = path[altIdx].point;
        snprintf(alt, sizeof(alt), "%d:%s xy=%.1f dz=%.1f d3=%.1f", altIdx, Td31NodeTypeName(path[altIdx].type),
            sqrtf(ap.sqDistance2d(clipPos)), ap.getZ() - clipPos.getZ(), ap.distance(clipPos));
    }
    else
        snprintf(alt, sizeof(alt), "-1");

    char genFlags[160];
    Td33GenPathFlags(bot, rawPathFailed, noPath, generatePath, genFlags, sizeof(genFlags));
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "TW_PATH_SETCLIPBAD name=%s guid=%u site=%s origin=%s src=%s rawPathFailed=%u points=%u "
        "chosen=[%d:%s xy=%.1f dz=%.1f d3=%.1f] onlayer=%u alt=[%s] better_z=%u "
        "bot=%.2f,%.2f,%.2f@%u target=%.2f,%.2f,%.2f@%u%s",
        bot->GetName(), bot->GetGUIDLow(), site, Td31OriginName(origin), Td33SrcName(origin),
        unsigned(rawPathFailed), uint32(path.size()),
        chosenIdx, Td31NodeTypeName(chosen.type),
        sqrtf(cp.sqDistance2d(clipPos)), cp.getZ() - clipPos.getZ(), cp.distance(clipPos),
        Td32CountOnLayer(path, clipPos), alt, unsigned(betterZ),
        startPos.getX(), startPos.getY(), startPos.getZ(), startPos.getMapId(),
        endPos.getX(), endPos.getY(), endPos.getZ(), endPos.getMapId(), genFlags);
    TwPathFileLog(buf);
}

TravelPath MovementAction::ResolveMovePath(const WorldPosition& startPosition, const WorldPosition& endPosition, Unit* mover, LastMovement& lastMove, bool* rawPathFailed, ResolvePathOrigin* pathOrigin, route_safety::Context const* safety)
{
    // TD29: set when node/navmesh pathfinding produced nothing for this request.
    if (rawPathFailed)
        *rawPathFailed = false;

    // TEMP TD31-DIAG: branch that produced the returned path.
    if (pathOrigin)
        *pathOrigin = ResolvePathOrigin::UNKNOWN;

    float totalDistance = startPosition.distance(endPosition);
    float maxDistChange = totalDistance * 0.1f;

    // TD30: a lastPath that no longer belongs to the bot's vertical layer is not
    // reused by either reuse path below. It is not cleared here: MoveTo2 stores
    // the freshly resolved path (or the empty failed path) over it right after
    // this call. Ground movement only, like TD29; transport, flying and
    // swimming keep the existing reuse.
    // ISLAND_EXIT_TAXI_N3_20261025: an organic TESTBOT in water no longer skips
    // the layer check (its stale path, e.g. one planned before it fell in or
    // towards a node above the water, was reused while it swam). It only
    // runs for a non-empty lastPath of a bot in water; transport and flying
    // keep the reuse, every other bot keeps the old rule.
    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_ISLAND_EXIT_N3: the layer check in
    // water now applies to every bot (was organic TESTBOTs only); only a real
    // player's own character keeps the old swim exemption.
    // A2 off-mesh entries always replan. A4 may reuse a M1 prefix while it
    // still advances toward the same request; launch and cooldown are rechecked.
    bool const lastPathUsable = !lastMove.lastPath.empty() && !lastMove.lastPath.HasStartSnap() &&
        (bot->GetTransport() || bot->IsFlying() ||
         ((bot->HasMovementFlag(MOVEFLAG_SWIMMING) || bot->IsInWater() || sServerFacade.IsUnderwater(bot)) &&
          ai->IsRealPlayer()) ||
         IsLastPathOnBotLayer(lastMove.lastPath, startPosition));

    bool const reusePartial = lastPathUsable && lastMove.lastPath.IsPartialWalkFor(
        travel_fallback::TargetKey(endPosition.getMapId(), endPosition.getX(), endPosition.getY(), endPosition.getZ())) &&
        !bot->GetTransport() && !bot->IsTaxiFlying() && !bot->IsFlying() &&
        travel_fallback::ShouldUsePartialPath(true,
            startPosition.getMapId() == endPosition.getMapId(), totalDistance,
            totalDistance - lastMove.lastPath.getBack().distance(endPosition), lastMove.lastPath.getPath().size());

    // Last long path still leads to roughly the same destination.
    if (reusePartial || (lastPathUsable && !lastMove.lastPath.IsPartialWalk() &&
        lastMove.lastPath.getBack().distance(endPosition) < maxDistChange))
    {
        DetailedWork::Scope resolvePathReuse(
            DetailedWork::ResolvePathReuse, bot->GetGUIDLow());
        BgAi::Scope bgPath(BgAi::Cat::Path); // AI_BATCH_PROFILE_20261105
        if (pathOrigin)
            *pathOrigin = ResolvePathOrigin::EARLY_LASTPATH;
        return lastMove.lastPath;
    }

    bool needsLongPath = false;
        
    if (startPosition.getMapId() != endPosition.getMapId())
        needsLongPath = true;
    else if (totalDistance > sPlayerbotAIConfig.sightDistance)
        needsLongPath = true;
#ifdef MANGOSBOT_TWO
    else if (startPosition.getMapId() == 609 && fabs(startPosition.getZ() - endPosition.getZ()) > 20.0f)
        needsLongPath = true;
#endif

    TravelPath outMovePath;
    // TD28: the node route (getFullPath) came back empty for this request.
    bool longPathFailed = false;

    if (needsLongPath && sTravelNodeMap.hasNodes() && !bot->InBattleGround())
    {
        DetailedWork::Scope resolvePathLong(
            DetailedWork::ResolvePathLong, bot->GetGUIDLow());
        BgAi::Scope bgPath(BgAi::Cat::Path); // AI_BATCH_PROFILE_20261105
        // TEMP TD26 (diagnostics only): describe slow individual long-path
        // requests. Measured only while the architecture diagnostics frame is
        // active; calc_calls/calc_us are the delta of the existing
        // TurtleDiagnostics::Path metric (PathInfo::calculate) for this call.
        TurtleDiagnostics::Summary* const td26Summary = TurtleDiagnostics::current;
        uint64 const td26Start = td26Summary ? TurtleDiagnostics::Micros() : 0;
        uint64 const td26CalcCount = td26Summary ? td26Summary->metrics[TurtleDiagnostics::Path].count : 0;
        uint64 const td26CalcTotal = td26Summary ? td26Summary->metrics[TurtleDiagnostics::Path].total : 0;
        outMovePath = sTravelNodeMap.getFullPath(startPosition, endPosition, bot, safety); //Pathfind using nodes.
        longPathFailed = outMovePath.empty();
        if (pathOrigin && !longPathFailed)
            *pathOrigin = ResolvePathOrigin::FRESH_FULLPATH;
        if (td26Summary)
        {
            uint64 const td26Elapsed = TurtleDiagnostics::Micros() - td26Start;
            static BoundedBotThrottle td26Throttle; // max 1 line per bot per 5 s
            if (td26Elapsed >= 5000 && td26Throttle.Allow(bot->GetGUIDLow(), WorldTimer::getMSTime(), 5000))
            {
                // Raw getFullPath result, before the lastPath fallback below.
                bool const td26CrossMap = startPosition.getMapId() != endPosition.getMapId();
                bool const td26Far = totalDistance > sPlayerbotAIConfig.sightDistance;
                char const* const td26Reason = td26CrossMap ? (td26Far ? "both" : "cross_map") : (td26Far ? "distance" : "other");
                bool const td26Ok = !outMovePath.empty();
                // Same Summary for the whole call: it is only reset when the map frame ends.
                bool const td26SameSummary = TurtleDiagnostics::current == td26Summary;
                long long const td26CalcCalls = td26SameSummary ?
                    (long long)(td26Summary->metrics[TurtleDiagnostics::Path].count - td26CalcCount) : -1;
                long long const td26CalcUs = td26SameSummary ?
                    (long long)(td26Summary->metrics[TurtleDiagnostics::Path].total - td26CalcTotal) : -1;
                if (TurtleDiagnostics::sink)
                {
                    char line[768];
                    std::snprintf(line, sizeof(line),
                        "TW_RESOLVE_LONG_SLOW map=%u dest_map=%u cross_map=%u reason=%s guid=%u elapsed_us=%llu "
                        "start=%.2f,%.2f,%.2f dest=%.2f,%.2f,%.2f dist=%.1f result=%s points=%u end_gap=%.1f "
                        "calc_calls=%lld calc_us=%lld",
                        startPosition.getMapId(), endPosition.getMapId(), unsigned(td26CrossMap), td26Reason,
                        bot->GetGUIDLow(), (unsigned long long)td26Elapsed,
                        startPosition.getX(), startPosition.getY(), startPosition.getZ(),
                        endPosition.getX(), endPosition.getY(), endPosition.getZ(), totalDistance,
                        td26Ok ? "ok" : "fail", td26Ok ? uint32(outMovePath.getPath().size()) : 0u,
                        td26Ok ? outMovePath.getBack().distance(endPosition) : -1.0f,
                        td26CalcCalls, td26CalcUs);
                    TurtleDiagnostics::sink(line);
                }
            }
        }
    }
    else
    {
        DetailedWork::Scope resolvePathNavmesh(
            DetailedWork::ResolvePathNavmesh, bot->GetGUIDLow());
        BgAi::Scope bgPath(BgAi::Cat::Path); // AI_BATCH_PROFILE_20261105
        std::vector<WorldPosition> path = startPosition.getPathTo(endPosition, bot); //Navemesh pathfinding only.

        // MOVEMENT_LIFECYCLE_20261001: getPathTo starts from {start} and
        // returns it unchanged when not one step was found. That single point
        // used to pass as a path: the bot "moved" to where it stood and the
        // action reported success. Ground and swimming are a failure, so the
        // MoveTo2 guard and path-failure cache see it. Flying is unchanged.
        bool const swimming = !bot->IsFlying() &&
            (bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING) || sServerFacade.IsUnderwater(bot));
        if (sPlayerbotAIConfig.movementPartialFallback && path.size() < 2 &&
            (LifecycleIsGroundMove(bot) || swimming))
            path.clear();

        outMovePath.addPath(path);
        if (pathOrigin && !outMovePath.empty())
            *pathOrigin = ResolvePathOrigin::FRESH_NAVMESH;
    }

    if (lastPathUsable && !lastMove.lastPath.IsPartialWalk() && !outMovePath.empty() && lastMove.lastPath.getBack().distance(endPosition) <= outMovePath.getBack().distance(endPosition))
    {
        outMovePath = lastMove.lastPath;
        if (pathOrigin)
            *pathOrigin = ResolvePathOrigin::REPLACED_BY_LASTPATH;
    }

    if (outMovePath.empty())
    {
        if (rawPathFailed)
            *rawPathFailed = true;

        // TD28: a failed long route beyond react distance must reach MoveTo2
        // as an empty path, so its existing failed-path guard records the
        // failure (pathFailureRetryMs). The synthetic single end point would be
        // dropped by makeShortCut there anyway, MoveTo2 would report success
        // without moving and the same expensive route would be recomputed on
        // the next AI tick.
        if (longPathFailed && totalDistance > sPlayerbotAIConfig.reactDistance)
            return outMovePath; // TD31-DIAG: origin stays UNKNOWN (empty path)

        // A swimmer with no route must not be handed the raw destination.
        // That single point is a straight MovePoint through whatever is in
        // between, or, when it is the bot's own position, a success that
        // never moves. Flying still gets the synthetic point.
        bool const swimming = !bot->IsFlying() && !bot->GetTransport() &&
            (bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING) || sServerFacade.IsUnderwater(bot));
        if (swimming)
            return outMovePath;

        outMovePath.addPoint(endPosition);
        if (pathOrigin)
            *pathOrigin = ResolvePathOrigin::SYNTHETIC;
    }

    return outMovePath;
}

bool MovementAction::HandleSpecialMovement(TravelPath& path)
{
    PathNodePoint currentPoint = path.getPath().front();
    PathNodePoint nextPoint;
    if (path.getPath().size() > 1)
        nextPoint = *std::next(path.getPath().begin());

    //Game object portals
    if (currentPoint.type == PathNodeType::NODE_STATIC_PORTAL && currentPoint.entry)
    {
        GameObjectInfo const* goInfo = sGOStorage.LookupEntry<GameObjectInfo>(currentPoint.entry);
        if (!goInfo || goInfo->type != GAMEOBJECT_TYPE_SPELLCASTER)
            return false;

        uint32 spellId = goInfo->spellcaster.spellId;
        const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);

        if (pSpellInfo->EffectTriggerSpell[0])
            pSpellInfo = sServerFacade.LookupSpellInfo(pSpellInfo->EffectTriggerSpell[0]);

        bool hasTeleportEffect = pSpellInfo->Effect[0] == SPELL_EFFECT_TELEPORT_UNITS || pSpellInfo->Effect[1] == SPELL_EFFECT_TELEPORT_UNITS || pSpellInfo->Effect[2] == SPELL_EFFECT_TELEPORT_UNITS;
        if (!hasTeleportEffect)
            return false;

        if (bot->IsMounted())
        {
            if (bot->IsFlying() && WorldPosition(bot).currentHeight() > 10.0f)
                return false;
            ai->Unmount();
        }

        std::list<ObjectGuid> gos = *context->GetValue<std::list<ObjectGuid>>("nearest game objects");
        for (auto i = gos.begin(); i != gos.end(); ++i)
        {
            GameObject* go = ai->GetGameObject(*i);
            if (!go || go->GetEntry() != currentPoint.entry)
                continue;

            if (!bot->GetGameObjectIfCanInteractWith(go->GetObjectGuid(), MAX_GAMEOBJECT_TYPE))
                continue;

            std::unique_ptr<WorldPacket> packet(new WorldPacket(CMSG_GAMEOBJ_USE));
            *packet << *i;
            bot->GetSession()->QueuePacket(std::move(packet));
            return true;
        }

        return false;
    }

    if (currentPoint.type == PathNodeType::NODE_AREA_TRIGGER)
    {
        // TEMP DRT-DIAG: log only.
        if (drtdiag::Active(bot))
        {
            drtdiag::ZoneState const z = drtdiag::Zone(currentPoint.entry, bot);
            if (currentPoint.entry)
                drtdiag::NoteSpecialSet(bot, currentPoint.entry);
            if (drtdiag::Allow(bot, drtdiag::EV_SPECIAL_SET, drtdiag::STEADY_INTERVAL_MS, currentPoint.entry ? 1 : 2))
                drtdiag::Out(bot, "special_set", currentPoint.entry ? "TRIGGER_REACHED" : "NATIVE_MOVE_TELEPORT",
                    "trigger=%u action=%s in05=%u in50=%u dist=%.2f next=%u:%.2f,%.2f,%.2f",
                    currentPoint.entry, currentPoint.entry ? "set_last_area_trigger" : "teleport_entry0",
                    unsigned(z.in05), unsigned(z.in50), z.dist, nextPoint.point.getMapId(),
                    nextPoint.point.getX(), nextPoint.point.getY(), nextPoint.point.getZ());
        }

        if (currentPoint.entry)
        {
            AI_VALUE(LastMovement&, "last area trigger").lastAreaTrigger = currentPoint.entry;
            return true;
        }
        else if (bot->IsAlive())
            return bot->TeleportTo(nextPoint.point.getMapId(), nextPoint.point.getX(), nextPoint.point.getY(), nextPoint.point.getZ(), nextPoint.point.getO(), 0) ? true : false;
        else
            return false; // A ghost must cross an actual native portal.
    }

    //We are getting 'on' transport.
    if (nextPoint.type == PathNodeType::NODE_TRANSPORT)
    {
        bool usedTransport = UseTransport(ai, nextPoint.entry, nextPoint.point, WorldPosition(), sPlayerbotAIConfig.transportTeleportType > 0);

        uint32 lastTransportEntry = 0;

        if (usedTransport && bot->GetTransport())
            RecordTransportLeg(AI_VALUE(LastMovement&, "last movement"), path.getPath(), nextPoint.entry, bot, ai, "HandleSpecialMovement.next");

        WaitForReach(1000.0f);
        return true;
    }

    if (currentPoint.type == PathNodeType::NODE_TRANSPORT)
    {
        bool liftBoardingFailedAtDock = false;
        bool const usedTransport = UseTransport(ai, currentPoint.entry, currentPoint.point, nextPoint.point,
            sPlayerbotAIConfig.transportTeleportType > 0, &liftBoardingFailedAtDock);
        if (!bot->GetTransport())
        {
            // Keep the existing exit after disembarking and the lift/tram
            // fallback after a failed attempt at the dock. Boats and zeppelins
            // wait and retry boarding through the same route leg.
            if (bot->IsAlive() && (usedTransport || liftBoardingFailedAtDock))
                return bot->TeleportTo(nextPoint.point.getMapId(), nextPoint.point.getX(), nextPoint.point.getY(), nextPoint.point.getZ(), nextPoint.point.getO(), 0) ? true : false;
        }
        else if (usedTransport)
        {
            RecordTransportLeg(AI_VALUE(LastMovement&, "last movement"), path.getPath(), currentPoint.entry, bot, ai, "HandleSpecialMovement.current");
        }

        WaitForReach(1000.0f);
        return true;
    }

    if (nextPoint.type == PathNodeType::NODE_FLIGHTPATH && nextPoint.entry)
        return UseTaxi(ai, nextPoint.entry, true) ? true : false;

    if (nextPoint.type == PathNodeType::NODE_TELEPORT && nextPoint.entry)
    {
        bool canCastNow = !bot->IsFlying() || WorldPosition(bot).currentHeight() < 10.0f;

        if (nextPoint.entry == 8690) // Hearthstone
        {
            if (AI_VALUE2(bool, "action useful", "hearthstone") && canCastNow)
                return ai->DoSpecificAction("hearthstone", Event("move action"), true) ? true : false;
        }
        else if (sServerFacade.IsSpellReady(bot, nextPoint.entry) && canCastNow && AI_VALUE2(uint32, "has reagents for", nextPoint.entry) > 0)
        {
            if (AI_VALUE2(uint32, "current mount speed", "self target"))
            {
                ai->Unmount();
#ifdef MANGOSBOT_TWO
                return false;
#endif
            }

            ai->RemoveShapeshift();

            if (ai->DoSpecificAction("cast", Event("rpg action", chat->formatWorldobject(bot) + " " + std::to_string(nextPoint.entry)), true))
                return true;
        }

        AI_VALUE(LastMovement&, "last movement").setPath(TravelPath());
        return false;
    }

    return false;
}

void MovementAction::UpdateFlyingState(
    WorldPosition& movePosition,
    float totalDistance,
    float originalZ,
    float maxDist,
    bool isWalking)
{
#ifndef MANGOSBOT_ZERO
    bool isFly = bot->IsFlying();
    bool isFar = false;
    bool needFly = false;
    bool needLand = false;

    // Ascend when the next walking waypoint is far and in clear LOS overhead.
    if (totalDistance > maxDist && isWalking)
    {
        isFar = true;
        needFly = true;

        Position pos = bot->GetPosition();
#ifdef MANGOSBOT_TWO
        if (!bot->GetMap()->IsInLineOfSight(pos.x, pos.y, pos.z + 100.f, movePosition.getX(), movePosition.getY(), movePosition.getZ() + 100.f, bot->GetPhaseMask(), true))
#else
        if (!bot->GetMap()->IsInLineOfSight(pos.x, pos.y, pos.z + 100.f, movePosition.getX(), movePosition.getY(), movePosition.getZ() + 100.f, true))
#endif
            needFly = false;

        if (needFly)
        {
            if (const TerrainInfo* terrain = bot->GetTerrain())
            {
                float destHeight = terrain->GetHeightStatic(movePosition.getX(), movePosition.getY(), movePosition.getZ());
                float destGround = terrain->GetWaterOrGroundLevel(movePosition.getX(), movePosition.getY(), movePosition.getZ(), destHeight);

                float botHeight = terrain->GetHeightStatic(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
                float botGround = terrain->GetWaterOrGroundLevel(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), botHeight);

                // Fly up if the ground isn't blocking the path (skip tunnels).
                if (totalDistance > maxDist && destGround <= movePosition.getZ())
                    movePosition.setZ(std::min(std::max(destGround, botGround) + 100.0f,
                        std::max(movePosition.getZ() + 10.0f, bot->GetPositionZ() + 10.0f)));
                else
                    movePosition.setZ(std::max(std::max(destGround, botGround), bot->GetPositionZ() - 10.0f));
            }
        }
    }

    // Ascend toward a raised destination even when not far (e.g. ledge above).
    if (!isFar && !isFly && originalZ > bot->GetPositionZ() && (originalZ - bot->GetPositionZ()) > 5.0f)
        needFly = true;

    // Descend when close to the ground-level destination.
    if (!isFar && isFly)
    {
        if (const TerrainInfo* terrain = bot->GetTerrain())
        {
            float height = terrain->GetHeightStatic(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
            float ground = terrain->GetWaterOrGroundLevel(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), height);
            if (bot->GetPositionZ() > originalZ && (bot->GetPositionZ() - originalZ < 5.0f) && (fabs(originalZ - ground) < 5.0f))
                needLand = true;
        }
    }

    // Apply FLYING flags.
    if (needFly && !isFly)
    {
        WorldPacket data(SMSG_SPLINE_MOVE_SET_FLYING, 9);
        data << bot->GetPackGUID();
        bot->SendMessageToSet(data, true);

        if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
            bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
        if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
            bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING2);
#endif
        if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
            bot->m_movementInfo.AddMovementFlag(MOVEFLAG_LEVITATING);
    }

    // Remove FLYING flags on landing.
    if (needLand)
    {
        WorldPacket data(SMSG_SPLINE_MOVE_UNSET_FLYING, 9);
        data << bot->GetPackGUID();
        bot->SendMessageToSet(data, true);

        if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
            bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
        if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
            bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING2);
#endif
        if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
            bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_LEVITATING);
    }
#endif // !MANGOSBOT_ZERO
}

// DROP_GUARD_20261028 (DropGuard.h): DispatchMovement never launches a leg
// that drops an organic TESTBOT more than a harmless fall, nor a point the
// height resolution moved down that far (an opening, a floor above a basin).
static bool DropGuardApplies(Player* bot)
{
    drop_guard::Gate gate;
    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115: every bot, not only organic TESTBOTs
    // (the field keeps its name; transport/taxi/flying/swimming stay excluded).
    gate.organic = ai::GenericBotFixApplies(bot);
    if (!gate.organic)
        return false;
    gate.onTransport = bot->GetTransport() != nullptr;
    gate.taxiFlight = bot->IsTaxiFlying();
    gate.flying = bot->IsFlying();
    gate.swimming = bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING) || sServerFacade.IsUnderwater(bot);
    return drop_guard::Applies(gate);
}

// Landing in water or ocean breaks the fall; magma and slime do not
// (LiquidType.dbc: Water/Ocean -> MAP_LIQUID_TYPE_WATER, Magma -> MAGMA).
static bool DropGuardSafeWater(Player* bot, float x, float y, float z)
{
    TerrainInfo const* terrain = bot->GetTerrain();
    if (!terrain)
        return false;
    GridMapLiquidData data;
    GridMapLiquidStatus const status = terrain->getLiquidStatus(x, y, z, MAP_ALL_LIQUIDS, &data);
    if (!(status & (LIQUID_MAP_IN_WATER | LIQUID_MAP_UNDER_WATER)))
        return false;
    return !(data.type_flags & (MAP_LIQUID_TYPE_MAGMA | MAP_LIQUID_TYPE_SLIME));
}

static void DropGuardLog(Player* bot, char const* kind, drop_guard::Result const& r, uint32 points,
    float fx, float fy, float fz, float tx, float ty, float tz, float plannedZ)
{
    char detail[256];
    std::snprintf(detail, sizeof(detail),
        "dispatch declined reason=%s kind=%s point=%u/%u drop=%.1f from=%.1f,%.1f,%.1f to=%.1f,%.1f,%.1f planned_z=%.1f",
        drop_guard::VerdictName(r.verdict), kind, uint32(r.index), points, r.drop, fx, fy, fz, tx, ty, tz, plannedZ);
    TravelMgr::LogOrganicDiag(bot, organic_diag::Kind::DropGuard,
        organic_diag::SubjectFromTag(drop_guard::VerdictName(r.verdict)), detail);
}

// LAVA_RING_FIX_20261028 (LavaRingFix.h): the core resolves a point on a
// floor above a liquid of the same WMO group to the liquid level - 2 (Iron-
// forge lava ring: 501.66 -> 419.23). A bot's resolved height below the
// ground under the point is raised to that ground.
// UNDERGROUND_MOVEMENT_FIX_20261101 (LavaRingFixBot.h)
// ALL_BOTS_GENERIC_FIX_SCOPE_20261115 (LavaRingFixBot.h): a bot driven by
// PlayerbotAI, of any population; a real player's own character never.
bool ai::GenericBotFixApplies(Player* bot)
{
    if (!bot || !bot->GetSession())
        return false;
    PlayerbotAI* const botAi = GetBotAI(bot);
    return botAi && !botAi->IsRealPlayer();
}

bool ai::UndergroundFixApplies(Player* bot)
{
    return GenericBotFixApplies(bot); // ALL_BOTS_GENERIC_FIX_SCOPE_20261115: was IsOrganicCreateBotAccount
}

// UNDERGROUND_NAVMESH_FIX_20261102: a point under the raw terrain that the
// WMO area check misses can still be a real floor (Kharanos inn: the cellar
// stair lies between two group bounding boxes, getAreaInfo is false, the
// stair is 33 yd under the terrain -> Uncorrectable -> the path was refused).
// Accepted only with both proofs: a walkable navmesh poly at this height
// (horizontal 1.5 yd, vertical 1.5 yd) and vmap geometry within 2.5 yd. The
// poly must also belong to a connected walkable network: buried pockets in
// rocks and doodads (Valley of Trials) are small navmesh islands on that same
// vmap geometry, at most ~130 polys there. A point pushed onto buried geometry
// below the navmesh surface fails the poly height check.
namespace
{
    bool UnderTerrainFloorSupported(Player* bot, float x, float y, float z)
    {
        float const polyHorizontal = 1.5f;
        float const polyVertical = 1.5f;
        float const vmapTolerance = 2.5f;
        size_t const minConnectedPolys = 256;

        VMAP::IVMapManager* vmgr = VMAP::VMapFactory::createOrGetVMapManager();
        if (!vmgr || !vmgr->isHeightCalcEnabled())
            return false;
        float const vmapZ = vmgr->getHeight(bot->GetMapId(), x, y, z + 2.0f, 2.0f + vmapTolerance);
        if (vmapZ <= INVALID_HEIGHT || std::fabs(vmapZ - z) > vmapTolerance)
            return false;

        dtNavMeshQuery const* query =
            MMAP::MMapFactory::createOrGetMMapManager()->GetNavMeshQuery(bot->GetMapId(), bot->GetInstanceId());
        if (!query || !query->getAttachedNavMesh())
            return false;
        dtNavMesh const* nav = query->getAttachedNavMesh();
        auto navRead = nav->acquireRead();

        dtQueryFilter filter;
        filter.setIncludeFlags(NAV_GROUND);
        filter.setExcludeFlags(NAV_STEEP_SLOPES | NAV_WATER | NAV_MAGMA | NAV_SLIME);

        float const point[VERTEX_SIZE] = { y, z, x };
        float const extents[VERTEX_SIZE] = { polyHorizontal, vmapTolerance, polyHorizontal };
        float nearest[VERTEX_SIZE];
        dtPolyRef ref = INVALID_POLYREF;
        if (dtStatusFailed(query->findNearestPoly(point, extents, &filter, &ref, nearest)) || !ref)
            return false;
        float const dx = nearest[2] - x;
        float const dy = nearest[0] - y;
        if (std::fabs(nearest[1] - z) > polyVertical || dx * dx + dy * dy > polyHorizontal * polyHorizontal)
            return false;

        std::vector<dtPolyRef> seen;
        seen.reserve(minConnectedPolys);
        seen.push_back(ref);
        for (size_t i = 0; i < seen.size() && seen.size() < minConnectedPolys; ++i)
        {
            dtMeshTile const* tile = nullptr;
            dtPoly const* poly = nullptr;
            if (dtStatusFailed(nav->getTileAndPolyByRef(seen[i], &tile, &poly)))
                continue;
            for (unsigned int k = poly->firstLink; k != DT_NULL_LINK && seen.size() < minConnectedPolys; k = tile->links[k].next)
            {
                dtPolyRef const next = tile->links[k].ref;
                if (!next || std::find(seen.begin(), seen.end(), next) != seen.end())
                    continue;
                dtMeshTile const* nextTile = nullptr;
                dtPoly const* nextPoly = nullptr;
                if (dtStatusFailed(nav->getTileAndPolyByRef(next, &nextTile, &nextPoly)) || !filter.passFilter(next, nextTile, nextPoly))
                    continue;
                seen.push_back(next);
            }
        }
        return seen.size() >= minConnectedPolys;
    }
}

// UNDERGROUND_MOVEMENT_FIX_20261101: once a point is below the terrain,
// TerrainInfo::GetHeightStatic returns geometry under the surface ("already
// under the surface") and UpdateAllowedPositionZ only lowers z, so a path
// planned there stays under the ground (Valley of Trials 2026-11-01: 2.6-4.9
// yd under the terrain). Raw terrain = .map height without vmaps; caves and
// tunnels are WMOs and are left alone.
ai::UnderTerrain ai::LiftUnderTerrainZ(Player* bot, float x, float y, float& z)
{
    float const tolerance = 1.0f;
    float const maxLift = 20.0f;

    if (!std::isfinite(z) || !UndergroundFixApplies(bot) || !bot->IsInWorld() || bot->GetTransport())
        return UnderTerrain::No;
    Map const* map = bot->GetMap();
    TerrainInfo const* terrain = bot->GetTerrain();
    if (!map || !terrain || !map->IsContinent())
        return UnderTerrain::No;

    float const rawZ = terrain->GetHeightStatic(x, y, z, false);
    if (rawZ <= INVALID_HEIGHT || z >= rawZ - tolerance)
        return UnderTerrain::No;

    // Any WMO group under the point (cave, tunnel, building, bridge deck):
    // not touched. Asked from the vmaps directly: TerrainInfo::GetAreaInfo
    // ignores a WMO when terrain lies between it and the point.
    uint32 mogpFlags = 0;
    int32 adtId = 0, rootId = 0, groupId = 0;
    float areaZ = z + 1.0f;
    if (VMAP::VMapFactory::createOrGetVMapManager()->getAreaInfo(bot->GetMapId(), x, y, areaZ, mogpFlags, adtId, rootId, groupId))
        return UnderTerrain::No;

    if (terrain->IsInWater(x, y, z) || terrain->IsInWater(x, y, rawZ))
        return UnderTerrain::No;

    // UNDERGROUND_NAVMESH_FIX_20261102: before Lifted and Uncorrectable. A
    // proven floor is not lifted onto the terrain above it (a bot in a cellar
    // would land on the roof) and is not refused as a path point.
    if (UnderTerrainFloorSupported(bot, x, y, z))
        return UnderTerrain::No;

    if (rawZ - z > maxLift)
        return UnderTerrain::Uncorrectable;

    // Surface: the terrain, or an object standing on it (rock, doodad).
    float surface = terrain->GetHeightStatic(x, y, rawZ + 1.0f, true, DEFAULT_HEIGHT_SEARCH);
    if (surface <= INVALID_HEIGHT || surface < rawZ)
        surface = rawZ;
    z = surface;
    return UnderTerrain::Lifted;
}

void ai::ResolveWalkZ(Player* bot, float x, float y, float& z, UnderTerrain* under)
{
    float const plannedZ = z;
    bot->UpdateAllowedPositionZ(x, y, z);
    UnderTerrain const underResult = LiftUnderTerrainZ(bot, x, y, z); // UNDERGROUND_MOVEMENT_FIX_20261101
    if (under)
        *under = underResult;
    if (!ground_resolve::NeedsCheck(plannedZ, z))
        return;
    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115: liquid-below-floor correction for
    // every bot (was organic TESTBOTs only; Ironforge lava ring, RNDBOTs too).
    if (!GenericBotFixApplies(bot))
        return;
    TerrainInfo const* terrain = bot->GetTerrain();
    if (!terrain)
        return;
    // The same ground GetWaterOrGroundLevel computed for this point.
    float const groundZ = terrain->GetHeightStatic(x, y, plannedZ, true, DEFAULT_WATER_SEARCH);
    float const corrected = ground_resolve::Correct(z, groundZ);
    if (corrected == z)
        return;
    char detail[192];
    std::snprintf(detail, sizeof(detail), "liquid below floor ignored at=%.1f,%.1f planned_z=%.1f liquid_z=%.1f ground_z=%.1f",
        x, y, plannedZ, z, corrected);
    TravelMgr::LogOrganicDiag(bot, organic_diag::Kind::GroundFix, organic_diag::SubjectFromTag("ground_fix"), detail);
    z = corrected;
}

bool MovementAction::DispatchMovement(TravelPath movePath, bool generatePath, bool masterWalking, const WorldPosition* requestEnd, LastMovement* lastMoveRecord, route_safety::Context const* safety)
{
    std::vector<WorldPosition> path = movePath.getPointPath();
    if (path.empty())
        return false;

    MotionMaster& mm = *bot->GetMotionMaster();
    bool const startSnap = movePath.HasStartSnap();
    bool const protectWalk = safety && safety->active && !bot->GetTransport();
    bool const partialWalk = movePath.IsPartialWalk();
    bool const pointDispatch = !generatePath || bot->IsFreeFlying() ||
        (path.size() < 2 && !startSnap && !partialWalk && !protectWalk);

    // Judge the actual XY polyline after clipping and hazard avoidance. Native
    // spline launch replaces vertex zero with the live start.
    auto const walkAllowed = [&](size_t count, auto pointAt)
    {
        auto start = G3D::Vector3(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        if (bot->movespline && !bot->movespline->Finalized() &&
            (bot->IsStopped() || bot->movespline->IsUninterruptible()))
        {
            start = bot->movespline->ComputePosition();
            if (uint32 const transportGuid = bot->movespline->GetTransportGuid())
            {
                Transport* transport = Movement::FindSplineTransport(*bot, transportGuid);
                if (!transport)
                    return false;
                transport->CalculatePassengerPosition(start.x, start.y, start.z);
            }
        }
        return sTravelMgr.GetRouteDangerGrid().AllowsWalk(bot->GetMapId(), count, [&](size_t i)
        {
            auto const point = i ? pointAt(i) : start;
            return std::make_pair(point.x, point.y);
        }, *safety, sPlayerbotAIConfig.routeSafety);
    };

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A2_CORRECTION: use the launch
    // position after MotionMaster::Clear. The native launchers stop a moving
    // spline first; a still-active spline on a stopped unit supplies its
    // interpolated position to MoveSplineInit::Launch.
    auto const safeSnapLeg = [&](uint32 mapId, G3D::Vector3 const& to)
    {
        if (mapId != bot->GetMapId() || !bot->GetMap() || !GenericBotFixApplies(bot) || bot->GetTransport() ||
            bot->IsTaxiFlying() || bot->IsInWater() || bot->IsFlying())
            return false;

        G3D::Vector3 from(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
        if (!bot->movespline)
            return false;
        if (!bot->movespline->Finalized())
        {
            if (bot->movespline->IsUninterruptible() || bot->movespline->GetTransportGuid())
                return false;
            if (bot->IsStopped())
                from = bot->movespline->ComputePosition();
        }

        G3D::Vector3 const delta = to - from;
        float const maxXY = no_route_fix::kSnapRange * 1.4143f;
        if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
            delta.x * delta.x + delta.y * delta.y > maxXY * maxXY ||
            no_route_fix::ClassifySnapHeight(delta.z) != no_route_fix::SnapOutcome::Ok)
            return false;

        float const lift = 0.5f;
#if defined(MANGOSBOT_TWO) || MAX_EXPANSION == 2
        return bot->GetMap()->IsInLineOfSight(from.x, from.y, from.z + lift, to.x, to.y, to.z + lift, 0, true);
#else
        return bot->GetMap()->isInLineOfSight(from.x, from.y, from.z + lift, to.x, to.y, to.z + lift, true);
#endif
    };

    // GHOST_WATER_PATH_PROGRESS_20261120: MoveTo2 lifts the underwater points
    // of a route to a destination that is not under water onto the surface.
    // A leg made only of such lifted points that rises straight above a
    // swimmer at the surface (in water, not under water) moves nothing: the
    // swimmer cannot rise out of the water without moving horizontally.
    // Reporting it as movement kept the caller (e.g. a ghost walking to its
    // spirit healer) succeeding forever. It is no progress while the request
    // is still horizontally away. Unlifted legs (native start/up/over/end,
    // also just below the surface), ascents from depth, dives and every leg
    // with horizontal length are dispatched as before. Placed before both
    // short-circuits below, which would also answer success.
    if (movePath.IsSurfaceLifted())
    {
        bool const swimming = !bot->IsFlying() && !bot->IsFreeFlying() && !bot->GetTransport() &&
            (bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING));
        bool const splineRunning = bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized();
        WorldPosition const live(bot);
        if (swimming && !startSnap && !splineRunning && !path.empty() && requestEnd && requestEnd->getMapId() == live.getMapId() &&
            std::all_of(path.begin(), path.end(), [&](WorldPosition const& p) { return p.getMapId() == live.getMapId(); }))
        {
            float legEndXY = 0.0f;
            float legMinRise = FLT_MAX;
            for (WorldPosition const& p : path)
            {
                legEndXY = std::max(legEndXY, std::sqrt(p.sqDistance2d(live)));
                legMinRise = std::min(legMinRise, p.getZ() - live.getZ());
            }
            if (water_path::SurfaceRiseOnlyLeg(true, legEndXY, legMinRise, std::sqrt(requestEnd->sqDistance2d(live)),
                    sPlayerbotAIConfig.targetPosRecalcDistance) && !sServerFacade.IsUnderwater(bot))
                return false;
        }
    }

    // Same-endpoint short-circuit (movement fix #3): the unconditional
    // mm.Clear() below tears down and restarts the current motion generator
    // on every call, even when the bot is already correctly en route to
    // effectively the same point -- producing visible back/forth as each
    // repeat dispatch re-launches a fresh point generator toward a
    // destination it was already heading to. Scoped to the
    // single-point dispatch case only (mirrors the branch condition below) --
    // a multi-point path's shape can legitimately change even when its final
    // destination doesn't, so only the case the trace actually implicated is
    // short-circuited here. Reuses the same POINT_MOTION_TYPE +
    // GetDestination() pattern already proven safe elsewhere in this file
    // (the "Clean movement if not already moving the same way" check a few
    // functions above).
    // A stopped point generator can retain its old endpoint. It does not
    // prove progress toward a destination on another map.
    bool const crossMapRequest = requestEnd && requestEnd->getMapId() != bot->GetMapId();
    if (pointDispatch && (!crossMapRequest ||
        (bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized())))
    {
        if (mm.GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE)
        {
            float curX, curY, curZ;
            if (mm.GetDestination(curX, curY, curZ))
            {
                WorldPosition curDest(path.back().getMapId(), curX, curY, curZ, 0);
                if (path.back().distance(curDest) < sPlayerbotAIConfig.targetPosRecalcDistance)
                {
                    return true; // already heading to the same point -- don't tear down and restart
                }
            }
        }
    }

    // Already-at-destination short-circuit: the guard above only covers the
    // single-point dispatch branch, and only by comparing against the motion
    // generator's own in-flight destination. A pathfound/multi-point dispatch
    // (generatePath true, path.size() >= 2 -- e.g. MoveNear's typical
    // LOS-based route) skips that guard entirely and always falls through to
    // mm.Clear() below, even when the bot has already physically arrived at
    // path.back() (observed live: curGenType still POINT_MOTION_TYPE, bot
    // already sitting on the final waypoint). Comparing the destination
    // against the bot's actual current position instead covers that case
    // too, on both dispatch branches, without replacing the guard above.
    WorldPosition curPos(bot);
    float const pathEndDistance = path.back().distance(curPos);
    if (!startSnap && pathEndDistance < sPlayerbotAIConfig.targetPosRecalcDistance)
    {
        // Already at this path's last point. That is not a completed move
        // when the requested destination is still elsewhere and no spline
        // is running: MoveTo2 would report success without the bot moving.
        // A running spline keeps the existing short-circuit so a generator
        // already heading to this point is not torn down.
        bool const splineRunning = bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized();
        float const goalDistance = requestEnd && requestEnd->getMapId() == curPos.getMapId()
            ? requestEnd->distance(curPos) : 0.0f;
        if (!splineRunning && (crossMapRequest ||
            CollapsedTravelPathIsNotProgress(pathEndDistance, goalDistance, sPlayerbotAIConfig.targetPosRecalcDistance)))
        {
            // UNREACHABLE_DEST_MEMORY_20261127: the path towards a goal that
            // is still far away ends where the bot already stands - a dead
            // end of the navmesh. Evidence for the unreachable-goal memory
            // (several, spread over time, before the goal is marked).
            if (!crossMapRequest && requestEnd && !ai->IsRealPlayer() && !bot->GetTransport() && !bot->IsTaxiFlying() &&
                travel_fallback::IsDeadEndGoalDistance(goalDistance, sPlayerbotAIConfig.spellDistance))
                ai->GetUnreachableMemory().NoteDeadEnd(requestEnd->getMapId(), requestEnd->getX(), requestEnd->getY(),
                    requestEnd->getZ(), WorldTimer::getMSTime());
            return false;
        }

        return true; // already physically at the final destination -- don't tear down and restart
    }

    mm.Clear();

    // BOT_STEEP_SLOPES_C1_20261002: set when the core is asked to path to a
    // single point itself (MovePoint with MOVE_PATHFINDING).
    bool pathfindingPoint = false;

    ForcedMovement moveMode = masterWalking ? FORCED_MOVEMENT_WALK : FORCED_MOVEMENT_RUN;
#ifndef MANGOSBOT_ZERO
    if (bot->IsFlying())
        moveMode = FORCED_MOVEMENT_FLIGHT;
#endif

    // Direct movement and precomputed paths are alternatives. Launching a
    // point generator and then replacing only its spline leaves that generator
    // able to restart a different trajectory on a later speed change.
    if (pointDispatch)
    {
        WorldPosition movePosition = path.back();

        // UNDERGROUND_MOVEMENT_FIX_20261101: a destination under the terrain is
        // raised to the surface; one that cannot be corrected is refused for
        // this call only (no state kept; normal retries / NavUnstuck go on).
        if (!bot->IsFreeFlying() && movePosition.getMapId() == bot->GetMapId())
        {
            float destZ = movePosition.getZ();
            UnderTerrain const under = LiftUnderTerrainZ(bot, movePosition.getX(), movePosition.getY(), destZ);
            if (under == UnderTerrain::Uncorrectable)
                return false;
            if (under == UnderTerrain::Lifted)
                movePosition.setZ(destZ);
        }

        // DROP_GUARD_20261028: without pathfinding this is one straight leg
        // from the live position to the raw point (MoveSplineInit::MoveTo).
        if (!generatePath && DropGuardApplies(bot) && movePosition.getMapId() == bot->GetMapId())
        {
            drop_guard::Result const guard = drop_guard::CheckLeg(bot->GetPositionZ(), movePosition.getZ(),
                [&]() { return DropGuardSafeWater(bot, movePosition.getX(), movePosition.getY(), movePosition.getZ()); });
            if (guard.verdict != drop_guard::Verdict::Ok)
            {
                DropGuardLog(bot, "point", guard, 2, bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(),
                    movePosition.getX(), movePosition.getY(), movePosition.getZ(), movePosition.getZ());
                return false;
            }
        }

        // RAW_RISE_GUARD_20261123 (DropGuard.h): the same straight leg may not
        // carry the bot up onto a ledge, roof or structure that no navmesh walk
        // reaches. Only a leg rising more than a step pays for one path query.
        if (!generatePath && DropGuardApplies(bot) && movePosition.getMapId() == bot->GetMapId() &&
            drop_guard::RawLegNeedsWalkProof(bot->GetPositionZ(), movePosition.getZ()))
        {
            std::vector<WorldPosition> const walk = movePosition.getPathStepFrom(WorldPosition(bot), bot, true);
            if (!movePosition.isPathTo(walk, drop_guard::kRawRiseReachXY, drop_guard::kRawRiseReachZ))
                return false;
        }

        if (RavMoveTrace(bot))
        {
            WorldPosition const live(bot);
            Log::Instance().out(LOG_BOT_DIAG,
                "[RAVMOVE] phase=dispatch kind=MovePoint "
                "start=%.2f,%.2f,%.2f@%u "
                "dest=%.2f,%.2f,%.2f@%u "
                "points=%u generatePath=%u freeFlying=%u "
                "wall_start=%.1f wall_dest=%.1f",
                live.getX(), live.getY(), live.getZ(), live.getMapId(),
                movePosition.getX(), movePosition.getY(), movePosition.getZ(), movePosition.getMapId(),
                uint32(path.size()), unsigned(generatePath),
                unsigned(bot->IsFreeFlying()),
                RavWallDistance2d(live), RavWallDistance2d(movePosition));
        }

        if (startSnap && !safeSnapLeg(movePosition.getMapId(), movePosition.getVector3()))
            return false;
        if (protectWalk && (movePosition.getMapId() != bot->GetMapId() ||
            !walkAllowed(2, [&](size_t) { return movePosition.getVector3(); })))
            return false;

        // ROUTE_CLIP_GAP_20261121: a ground point with no horizontal progress
        // (the same x/y, a fraction of a yard up) is not a move. Swimmers,
        // taxis, transports and flight keep a vertical leg.
        {
            float const dx = movePosition.getX() - bot->GetPositionX();
            float const dy = movePosition.getY() - bot->GetPositionY();
            if (route_order::VerticalGroundLegIsNotProgress(bot->GetTransport() != nullptr,
                    bot->IsTaxiFlying(), bot->IsFlying() || bot->IsFreeFlying(),
                    bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING) || sServerFacade.IsUnderwater(bot),
                    std::sqrt(dx * dx + dy * dy)))
                return false;
        }

#ifdef MANGOSBOT_ZERO
        // Tortoise's MovePoint signature is (id, x, y, z, options, speed, orientation),
        // NOT cmangos's (id, x, y, z, ForcedMovement, bool generatePath). The ported call
        // below used to pass `moveMode` into `options` and the `generatePath` bool into the
        // `speed` float — so generatePath==true set the velocity to 1.0 yd/s, making bots
        // crawl slower than walking. Translate the intent into proper MoveOptions instead and
        // leave speed at its default so it is derived from the run/walk movement flags.
        uint32 moveOptions = (moveMode == FORCED_MOVEMENT_WALK) ? MOVE_WALK_MODE : MOVE_RUN_MODE;
        if (generatePath)
            moveOptions |= MOVE_PATHFINDING;
        pathfindingPoint = generatePath;
        mm.MovePoint(movePosition.getMapId(),
            movePosition.getX(),
            movePosition.getY(),
            movePosition.getZ(),
            moveOptions);
#else
        mm.MovePoint(movePosition.getMapId(),
            Position(movePosition.getX(), movePosition.getY(), movePosition.getZ(), 0.f),
            moveMode,
            bot->IsFlying() ? bot->GetSpeed(MOVE_FLIGHT) : 0.f,
            bot->IsFlying());
#endif
    }

    else
    {
        // MoveSplineInit::Launch replaces vertex zero with the live position.
        // Preserve the first route vertex when the clipped path starts ahead.
        if ((path.size() == 1 && (startSnap || partialWalk || protectWalk)) || path.front().distance(bot) > 0.01f)
            path.insert(path.begin(), WorldPosition(bot));
        GeneratePathAvoidingHazards(path);

        if (RavMoveTrace(bot) && !path.empty())
        {
            WorldPosition const live(bot);
            WorldPosition const& first = path.front();
            WorldPosition const& last  = path.back();

            Log::Instance().out(LOG_BOT_DIAG,
                "[RAVMOVE] phase=dispatch kind=MovePath "
                "start=%.2f,%.2f,%.2f@%u "
                "first=%.2f,%.2f,%.2f@%u "
                "last=%.2f,%.2f,%.2f@%u "
                "points=%u generatePath=%u "
                "wall_start=%.1f wall_last=%.1f",
                live.getX(), live.getY(), live.getZ(), live.getMapId(),
                first.getX(), first.getY(), first.getZ(), first.getMapId(),
                last.getX(), last.getY(), last.getZ(), last.getMapId(),
                uint32(path.size()), unsigned(generatePath),
                RavWallDistance2d(live), RavWallDistance2d(last));
        }

        std::vector<G3D::Vector3> pointPath = WorldPosition().toPointsArray(path);

        // DROP_GUARD_20261028: planned heights, before the per-point snap below.
        bool const dropGuard = DropGuardApplies(bot);
        std::vector<float> dropGuardPlannedZ;
        if (dropGuard)
        {
            dropGuardPlannedZ.reserve(pointPath.size());
            for (auto const& p : pointPath)
                dropGuardPlannedZ.push_back(p.z);
        }

        bool undergroundRefused = false; // UNDERGROUND_MOVEMENT_FIX_20261101
        for (std::size_t i = 0; i < pointPath.size(); ++i)
        {
            auto& p = pointPath[i];
            if (bot->GetTransport())
                bot->GetTransport()->CalculatePassengerPosition(p.x, p.y, p.z);
            UnderTerrain under = UnderTerrain::No;
            ResolveWalkZ(bot, p.x, p.y, p.z, &under); // LAVA_RING_FIX_20261028; lifts under-terrain points (UNDERGROUND_MOVEMENT_FIX_20261101)
            // UNDERGROUND_MOVEMENT_FIX_20261101: a later point that is still too
            // deep under the terrain refuses this dispatch only. The start point
            // (the bot itself) never does, so a bot under the ground can leave.
            if (i > 0 && under == UnderTerrain::Uncorrectable)
                undergroundRefused = true;
            if (bot->GetTransport())
                bot->GetTransport()->CalculatePassengerOffset(p.x, p.y, p.z);
        }
        if (undergroundRefused)
            return false; // UNDERGROUND_MOVEMENT_FIX_20261101: no state kept, the next call plans again

        // DROP_GUARD_20261028: the launched spline is these points, with the
        // live position in place of point 0. One float compare per point.
        if (dropGuard && !pointPath.empty())
        {
            std::vector<float> resolvedZ;
            resolvedZ.reserve(pointPath.size());
            for (auto const& p : pointPath)
                resolvedZ.push_back(p.z);
            drop_guard::Result const guard = drop_guard::Check(bot->GetPositionZ(), dropGuardPlannedZ.data(), resolvedZ.data(), pointPath.size(),
                [&](std::size_t i) { return DropGuardSafeWater(bot, pointPath[i].x, pointPath[i].y, pointPath[i].z); });
            if (guard.verdict != drop_guard::Verdict::Ok)
            {
                std::size_t const at = guard.index < pointPath.size() ? guard.index : pointPath.size() - 1;
                G3D::Vector3 const& from = at > 0 ? pointPath[at - 1] : pointPath[0];
                G3D::Vector3 const& to = pointPath[at];
                DropGuardLog(bot, "path", guard, uint32(pointPath.size()),
                    at > 1 ? from.x : bot->GetPositionX(), at > 1 ? from.y : bot->GetPositionY(), at > 1 ? from.z : bot->GetPositionZ(),
                    to.x, to.y, to.z, dropGuardPlannedZ[at]);
                return false;
            }
        }

        if (startSnap && !safeSnapLeg(path[1].getMapId(), pointPath[1]))
            return false;

        // ROUTE_CLIP_GAP_20261121: a ground leg that never moves horizontally
        // (the Redridge rise of 0.81 yard at the same x/y) is not progress,
        // even when Launch would start a spline. Swimmers, taxis, transports
        // and flight are not judged. Checked before MovePath so no spline is
        // left running. MoveTo2 then records the path failure and holds the
        // destination for PathFailureRetryMs instead of relaunching this leg
        // on every update.
        {
            float horizontal = 0.0f;
            float const bx = bot->GetPositionX();
            float const by = bot->GetPositionY();
            for (auto const& launched : pointPath)
            {
                float const dx = launched.x - bx;
                float const dy = launched.y - by;
                horizontal = std::max(horizontal, std::sqrt(dx * dx + dy * dy));
            }
            if (route_order::VerticalGroundLegIsNotProgress(bot->GetTransport() != nullptr,
                    bot->IsTaxiFlying(), bot->IsFlying() || bot->IsFreeFlying(),
                    bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING) || sServerFacade.IsUnderwater(bot),
                    horizontal))
                return false;
        }
        if (protectWalk &&
            (std::any_of(path.begin(), path.end(), [&](WorldPosition const& p) { return p.getMapId() != bot->GetMapId(); }) ||
             !walkAllowed(pointPath.size(), [&](size_t i) { return pointPath[i]; })))
            return false;

#ifndef MANGOSBOT_TWO
        // Turtle's compatibility MovePath reads its walk argument, not moveMode.
        mm.MovePath(pointPath, moveMode, false, masterWalking);
#else
        mm.MovePath(pointPath, moveMode, false);
#endif
    }

    // MOVEMENT_LIFECYCLE_20261001: record what was launched. The spline end
    // is read back from the live MoveSpline (a pathfinding MovePoint ends on
    // the navmesh end point, a MovePath on its re-snapped last vertex); no
    // running spline means nothing was launched and no wait is kept.
    // One walk over the launched points, shared by the record and WaitForReach.
    float const launchedLength = WorldPosition().getPathLength(path);

    if (sPlayerbotAIConfig.movementLifecycle)
    {
        LastMovement& lastMove = lastMoveRecord ? *lastMoveRecord : AI_VALUE(LastMovement&, "last movement");
        LifecycleRecordLaunch(bot, lastMove, requestEnd ? *requestEnd : path.back(), path.back(),
            LifecycleRequestPriority(ai, requestPriority),
            pointDispatch ? MovementLifecycleKind::POINT : MovementLifecycleKind::PATH);
    }

    // A launch that left no running spline did not move the bot.
    // BOT_STEEP_SLOPES_C1_20261002: with AiPlayerbot.ExcludeSteepSlopes the
    // core answers a point it cannot route to (PATHFIND_NOPATH) with a path
    // that does not move the bot, where it used to launch a straight line.
    // MotionMaster::MovePoint initializes its generator synchronously, so a
    // spline that is not running here means nothing was launched. A corrected
    // snap can collapse to the live position the same way.
    // ROUTE_ORDER_JOIN_20261121: a ground MovePath does too. Launch rewrites
    // vertex 0 to the live position and StopMoving when every later point
    // lies on it (a ridge leg whose heights resolved back onto the bot).
    // That used to return success, SetRetry cleared the travel failures, and
    // the bot stood on the wall with the full route still stored. It is a
    // failed move: MoveTo2 records the path failure and the travel caller
    // counts a move retry. Taxi, transport and flight keep their own result.
    bool const splineRunning = bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized();
    bool const groundPath = GroundMovePathRequiresSpline(!pointDispatch, bot->GetTransport() != nullptr,
        bot->IsTaxiFlying(), bot->IsFlying() || bot->IsFreeFlying());
    if (!splineRunning && (groundPath || startSnap || partialWalk ||
        (pathfindingPoint && sPlayerbotAIConfig.excludeSteepSlopes && !bot->GetTransport())))
        return false;

    WaitForReach(launchedLength);
    return true;
}


Unit* MovementAction::GetMover(Player* bot)
{
#ifdef MANGOSBOT_TWO
    if (TransportInfo* transportInfo = bot->GetTransportInfo())
    {
        if (transportInfo->IsOnVehicle())
        {
            Unit* vehicle = (Unit*)transportInfo->GetTransport();
            if (vehicle && vehicle->GetVehicleInfo())
            {
                VehicleSeatEntry const* seat = vehicle->GetVehicleInfo()->GetSeatEntry(transportInfo->GetTransportSeat());
                if (!seat || !seat->HasFlag(SEAT_FLAG_CAN_CONTROL))
                    return bot;
            }
            return vehicle;
        }
    }
#endif
    return bot;
}

// GENERIC_DANGER_ESCAPE_FIX_20261115: bounded recovery while already exposed.
// One local native path probe per retry, including when unstuck has no goal.
bool MovementAction::TryDangerEscape(route_safety::Context const& safety, LastMovement& lastMove, bool respectFreeMove)
{
    if (!safety.active || bot->IsInCombat() || bot->IsMoving() || !bot->IsSelfMover() ||
        !LifecycleIsGroundMove(bot) || bot->GetTransport() || bot->IsTaxiFlying() ||
        bot->IsBeingTeleported() || bot->IsNonMeleeSpellCasted(false))
        return false;

    auto const& grid = sTravelMgr.GetRouteDangerGrid();
    auto const& cfg = sPlayerbotAIConfig.routeSafety;
    WorldPosition const start(bot);
    if (!grid.StartsInDanger(start.getMapId(), start.getX(), start.getY(), safety, cfg))
        return false;

    auto* retry = context->GetValue<time_t>("manual time", "danger escape retry");
    time_t const now = time(nullptr);
    if (now < retry->Get())
        return false;
    retry->Set(now + 10);

    std::pair<float, float> exit;
    if (grid.EscapePoint(start.getMapId(), start.getX(), start.getY(), safety, cfg, exit))
    {
        WorldPosition goal(start.getMapId(), exit.first, exit.second, start.getZ());
        float x = goal.getX(), y = goal.getY(), z = goal.getZ();
        bot->UpdateAllowedPositionZ(x, y, z);
        goal.setZ(z);
        if (!respectFreeMove || CanFreeMoveValue::CanFreeMoveTo(ai, goal))
        {
            auto path = goal.getPathStepFrom(start, bot, true);
            uint32 const previousSplineId = bot->movespline ? bot->movespline->GetId() : 0;
            if (path.size() >= 2 && goal.isPathTo(path, 2.0f) &&
                TravelNodeMap::walkAllowed(path, safety) &&
                DispatchMovement(TravelPath(std::move(path)), true, false, &goal, &lastMove, &safety) &&
                bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized() &&
                bot->movespline->GetId() != previousSplineId)
                return true;
        }
    }

    WorldPosition const home(bot->GetHomebindMapId(), bot->GetHomebindX(), bot->GetHomebindY(), bot->GetHomebindZ());
    if (!home.isValid() || (home.getMapId() == start.getMapId() && start.fDist(home) < 100.0f) ||
        grid.StartsInDanger(home.getMapId(), home.getX(), home.getY(), safety, cfg) ||
        !bot->GetItemByEntry(6948) || (respectFreeMove && !CanFreeMoveValue::CanFreeMoveTo(ai, home)))
        return false;

    if (!ai->DoSpecificAction("hearthstone", Event("danger escape"), true))
        return false;

    Spell* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL);
    if (!cast || cast->m_spellInfo->Id != 8690)
        return false;

    SetDuration(ai->GetSpellCastDuration(cast));
    return true;
}

bool MovementAction::MoveTo2(const WorldPosition& endPos, bool idle, bool react, bool noPath, bool ignoreEnemyTargets)
{
    auto traceExit = [&](char const* step)
    {
        TraceDeeprunExitDecision(bot, step, this, static_cast<int32>(endPos.getMapId()));
    };
    traceExit("moveto_enter");
    if (!endPos.isValid() || !std::isfinite(endPos.getX()) || !std::isfinite(endPos.getY()) || !std::isfinite(endPos.getZ()))
    {
        traceExit("moveto_invalid_end");
        QuestLevelingDiag::NoteMoveTo2(bot, "invalid_end"); // JARVEN_DIAG_20261102
        return false;
    }

    if (Spell const* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        if (cast->m_spellInfo->Id == 8690 && !playerDirectedMovement && !react && !bot->IsInCombat() &&
            !ai->IsRealPlayer() && !ai->HasRealPlayerMaster())
        {
            traceExit("moveto_hearthstone_cast");
            return true;
        }

    // QUEST_ITEM_CAST_STOP_20261122: a running quest-item cast (cast time,
    // e.g. a summon at a circle) is left to finish like the Hearthstone.
    // Player orders, reactions (react), combat and real players' bots still
    // move at once and break it.
    if (bot->GetCurrentSpell(CURRENT_GENERIC_SPELL) &&
        quest_item_use::ProtectQuestItemCast(QuestItemCastRunning(bot), playerDirectedMovement, react,
            bot->IsInCombat(), ai->IsRealPlayer(), ai->HasRealPlayerMaster()))
    {
        traceExit("moveto_quest_item_cast");
        return true;
    }

    UpdateMovementState();

    // TEMP DRT-DIAG: map compare first, then focus-group check (log only).
    bool const drt = drtdiag::Active(bot);

    // TEMP DRT-DIAG phase 2: feed the core trigger observation for focus
    // bots (zone entry, missing trigger call, transfer arrival). Read only.
    if (drt)
        drttram::OnMovement(bot, []() { return int32(-1); });

    if (!ai->CanMove())
    {
        traceExit("moveto_cannot_move");
        if (drt) // TEMP DRT-DIAG
            drtdiag::Gate(bot, "NO_MOVE_GATE", "cannot_move", 1, endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ());
        QuestLevelingDiag::NoteMoveTo2(bot, "cannot_move"); // JARVEN_DIAG_20261102
        return false;
    }

    Unit* mover = GetMover(bot);

    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");

    // MOVEMENT_LIFECYCLE_20261001: native callers keep their contract - they
    // are only held back by a still-running move of strictly higher priority
    // (a ported combat/forced move). Priority callers were gated already in
    // the MovementPriority overload of MoveTo.
    uint32 const nowMs = WorldTimer::getMSTime();
    if (sPlayerbotAIConfig.movementLifecycle && requestPriority == MovementPriority::MOVEMENT_IDLE &&
        lastMove.hasLifecycle())
    {
        MovementPriority const nativePriority = LifecycleRequestPriority(ai, requestPriority);
        if (lastMove.priority > nativePriority && IsWaitingForLastMoveCached(lastMove, nativePriority, nowMs))
        {
            traceExit("moveto_held_by_priority");
            if (RavMoveTrace(bot))
                Log::Instance().out(LOG_BOT_DIAG,
                    "[RAVMOVE] phase=lifecycle kind=MoveTo2 result=held_by_priority "
                    "recorded_prio=%u request_prio=%u wait_left=%u",
                    uint32(lastMove.priority), uint32(nativePriority),
                    lastMove.lifecycleWaitRemaining(nowMs));
            if (drt) // TEMP DRT-DIAG
                drtdiag::Gate(bot, "NO_MOVE_GATE", "held_by_priority", 5,
                    endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(),
                    int32(lastMove.lifecycleWaitRemaining(nowMs)));
            // Deferred, not failed: the bot is executing a higher-priority
            // move. Reporting failure would push travel/quest callers into
            // their retry/cooldown paths for a move that is merely queued.
            // Wait out the remaining window (already capped at MaxWaitForMove)
            // and let the caller re-issue afterwards.
            if (!react)
                SetDuration(std::min<uint32>(lastMove.lifecycleWaitRemaining(nowMs), sPlayerbotAIConfig.maxWaitForMove));
            QuestLevelingDiag::NoteMoveTo2(bot, "held_by_priority"); // JARVEN_DIAG_20261102
            return true;
        }
    }

    // MOVEMENT_LIFECYCLE_20261001: a valid running non-combat move toward the
    // same destination is left alone - checked before the failure cache, the
    // teleport/transport logic and every path search, using only the cached
    // LastMovement record and the live MoveSpline (O(1), no allocation).
    if (mover == bot && TryContinueRunningMove(lastMove, endPos, idle, react))
    {
        traceExit("moveto_continue_running");
        QuestLevelingDiag::NoteMoveTo2(bot, "continue_running"); // JARVEN_DIAG_20261102
        return true;
    }

    int32 const destinationCellX = int32(std::floor(endPos.getX() / 8.0f));
    int32 const destinationCellY = int32(std::floor(endPos.getY() / 8.0f));
    int32 const destinationCellZ = int32(std::floor(endPos.getZ() / 8.0f));
    uint32 const generation = ai->GetTransitionGeneration();
    bool const sameFailure = lastMove.failedPathMap == endPos.getMapId() &&
        lastMove.failedPathInstance == bot->GetInstanceId() && lastMove.failedPathGeneration == generation &&
        lastMove.failedPathCellX == destinationCellX && lastMove.failedPathCellY == destinationCellY &&
        lastMove.failedPathCellZ == destinationCellZ;
    bool const failureActive = sameFailure && int32(lastMove.failedPathRetryUntil - nowMs) > 0;
    // MOVEMENT_LIFECYCLE_20261001: a partial-only record does not block; it
    // only suppresses the TravelNode route search below (see failedPathPartialOnly).
    if (failureActive && !lastMove.failedPathPartialOnly)
    {
        traceExit("moveto_path_failure_cache");
        if (drt) // TEMP DRT-DIAG
            drtdiag::Gate(bot, "NO_ROUTE", "path_failure_cache", 2, endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(),
                int32(lastMove.failedPathRetryUntil - nowMs));
        QuestLevelingDiag::NoteMoveTo2(bot, "path_failure_cache"); // JARVEN_DIAG_20261102
        return false;
    }
    if (!sameFailure) lastMove.clearPathFailure();

    bool detailedMove = ai->AllowActivity(DETAILED_MOVE_ACTIVITY, true);
    if (!detailedMove && lastMove.nextTeleport)
    {
        time_t now = time(0);
        if (lastMove.nextTeleport > now)
        {
            traceExit("moveto_teleport_cooldown");
            if (drt) // TEMP DRT-DIAG
                drtdiag::Gate(bot, "NO_MOVE_GATE", "native_teleport_cooldown", 3, endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(),
                    int32((lastMove.nextTeleport - now) * 1000));
            SetDuration((lastMove.nextTeleport - now) * 1000);
            QuestLevelingDiag::NoteMoveTo2(bot, "teleport_cooldown"); // JARVEN_DIAG_20261102
            return true;
        }
    }
    else
        lastMove.nextTeleport = 0;

    if (WaitForTransport())
    {
        if (drt) // TEMP DRT-DIAG
            drtdiag::Gate(bot, "NO_MOVE_GATE", "wait_for_transport", 4, endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(),
                int32(lastMove.lastTransportEntry));
        QuestLevelingDiag::NoteMoveTo2(bot, "wait_for_transport"); // JARVEN_DIAG_20261102
        return true;
    }

    WorldPosition startPos(bot);
    float totalDistance = startPos.distance(endPos);
    float maxDistChange = totalDistance * 0.1f;

    if (RavMoveTrace(bot))
    {
        Log::Instance().out(LOG_BOT_DIAG,
            "[RAVMOVE] phase=request kind=MoveTo2 "
            "start=%.2f,%.2f,%.2f@%u dest=%.2f,%.2f,%.2f@%u "
            "dist=%.1f wall_start=%.1f wall_dest=%.1f "
            "underground=%u motion=%u noPath=%u idle=%u react=%u",
            startPos.getX(), startPos.getY(), startPos.getZ(), startPos.getMapId(),
            endPos.getX(), endPos.getY(), endPos.getZ(), endPos.getMapId(),
            totalDistance,
            RavWallDistance2d(startPos), RavWallDistance2d(endPos),
            unsigned(startPos.isUnderground()),
            uint32(bot->GetMotionMaster()->GetCurrentMovementGeneratorType()),
            unsigned(noPath), unsigned(idle), unsigned(react));
    }

    if (totalDistance < sPlayerbotAIConfig.targetPosRecalcDistance)
    {
        if (!lastMove.lastPath.empty() && lastMove.lastPath.getBack().distance(endPos) <= totalDistance)
        {
            ElevLegDiagEvent(ai, bot, lastMove, "MoveTo2", "leg_clear", "reason=arrived_lastmove_clear"); // TEMP ELEV_LEG_DIAG
            lastMove.clear();
        }

        if (mover == bot)
            ai->StopMoving();
        else
            mover->InterruptMoving(true);

        QuestLevelingDiag::NoteMoveTo2(bot, "at_point"); // JARVEN_DIAG_20261102
        return false;
    }

    WorldPosition flyMovePosition;
    if (FlyDirect(startPos, endPos, flyMovePosition, lastMove.lastPath))
    {
        QuestLevelingDiag::NoteMoveTo2(bot, "fly_direct"); // JARVEN_DIAG_20261102
        return true;
    }

    
    bool isWalking = false;

    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A3: keep tactical/reaction motion
    // on its native path. Check local travel targets as well as long routes.
    route_safety::Context safety;
    if (!playerDirectedMovement && !ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !react &&
        requestPriority != MovementPriority::MOVEMENT_COMBAT &&
        (startPos.getMapId() != endPos.getMapId() || totalDistance > sPlayerbotAIConfig.sightDistance ||
         name == "move to travel target"))
        safety = TravelNodeMap::travelRouteSafetyContext(bot);

    bool rawPathFailed = false;
    ResolvePathOrigin td31Origin = ResolvePathOrigin::UNKNOWN; // TEMP TD31-DIAG
    // MOVEMENT_LIFECYCLE_20261001: inside the retry window of a failed
    // TravelNode route whose partial leg worked, skip ResolveMovePath (no
    // route search, no navmesh walk) and go straight to the one PathFinder
    // request of the partial fallback below. Outside the fallback band the
    // normal pipeline runs as before.
    bool const partialOnlyShortcut = failureActive && lastMove.failedPathPartialOnly &&
        sPlayerbotAIConfig.movementPartialFallback && !bot->GetTransport() &&
        endPos.getMapId() == startPos.getMapId() &&
        totalDistance > sPlayerbotAIConfig.sightDistance &&
        totalDistance <= sPlayerbotAIConfig.reactDistance &&
        LifecycleIsGroundMove(bot);
    TravelPath movePath;
    if (partialOnlyShortcut)
        rawPathFailed = true; // route known to fail for this cell/generation
    else
        movePath = ResolveMovePath(startPos, endPos, mover, lastMove, &rawPathFailed, &td31Origin, &safety);

    // Unchanged predicate, only computed earlier (TD29): nothing between here
    // and the dispatch changes flying/swimming/water state.
    bool generatePath = !noPath && !bot->IsFlying() && !bot->HasMovementFlag(MOVEFLAG_SWIMMING) && !bot->IsInWater() && !sServerFacade.IsUnderwater(bot);

    if (RavMoveTrace(bot))
    {
        if (movePath.empty())
        {
            Log::Instance().out(LOG_BOT_DIAG,
                "[RAVMOVE] phase=resolve kind=MoveTo2 origin=%s "
                "rawPathFailed=%u points=0 generatePath=%u",
                Td33SrcName(td31Origin),
                unsigned(rawPathFailed), unsigned(generatePath));
        }
        else
        {
            WorldPosition const& first = movePath.getFront();
            WorldPosition const& last  = movePath.getBack();

            Log::Instance().out(LOG_BOT_DIAG,
                "[RAVMOVE] phase=resolve kind=MoveTo2 origin=%s "
                "rawPathFailed=%u points=%u generatePath=%u "
                "first=%.2f,%.2f,%.2f@%u "
                "last=%.2f,%.2f,%.2f@%u "
                "wall_last=%.1f",
                Td33SrcName(td31Origin),
                unsigned(rawPathFailed),
                uint32(movePath.getPath().size()),
                unsigned(generatePath),
                first.getX(), first.getY(), first.getZ(), first.getMapId(),
                last.getX(), last.getY(), last.getZ(), last.getMapId(),
                RavWallDistance2d(last));
        }
    }

    // TD29: normally reject a synthetic point produced after real pathfinding
    // failed. Keep the original local fallback only for the specific same-map
    // band where TravelNode routing is used (> SightDistance) but the target is
    // still close enough for local movement (<= ReactDistance).
    bool const longRouteLocalBand =
        rawPathFailed &&
        endPos.getMapId() == startPos.getMapId() &&
        totalDistance > sPlayerbotAIConfig.sightDistance &&
        totalDistance <= sPlayerbotAIConfig.reactDistance &&
        sTravelNodeMap.hasNodes() &&
        !bot->InBattleGround();

    // MOVEMENT_LIFECYCLE_20261001: that band used to keep the blind synthetic
    // end point, dispatched as one MovePoint up to ReactDistance away; when the
    // native PathFinder then finds no path it builds a straight shortcut
    // through geometry. Ground moves in the band now get a bounded leg of a
    // native-PathFinder NORMAL/INCOMPLETE path that makes progress, or fail
    // into the path-failure cache. Water/flying keep the synthetic point.
    bool const partialFallbackBand = sPlayerbotAIConfig.movementPartialFallback &&
        longRouteLocalBand && !bot->GetTransport() && LifecycleIsGroundMove(bot);
    bool partialFallbackUsed = false;
    if (partialFallbackBand)
    {
        TravelPath partial = ResolvePartialFallbackPath(startPos, endPos);
        if (!partial.empty())
        {
            movePath = std::move(partial);
            rawPathFailed = false;
            td31Origin = ResolvePathOrigin::PARTIAL_FALLBACK;
            partialFallbackUsed = true;
            // A validated navmesh polyline: dispatch it as a path even when
            // the caller asked for noPath.
            generatePath = true;
        }
    }

    bool const keepLocalLongPathFallback = longRouteLocalBand && !partialFallbackBand;

    if (rawPathFailed && !bot->GetTransport() &&
        (safety.active || endPos.getMapId() != startPos.getMapId() ||
         partialFallbackBand ||
         (generatePath && !keepLocalLongPathFallback)))
        movePath.clear();

    if (RavMoveTrace(bot) && partialFallbackBand)
    {
        Log::Instance().out(LOG_BOT_DIAG,
            "[RAVMOVE] phase=partial_fallback kind=MoveTo2 result=%s points=%u",
            partialFallbackUsed ? "leg" : "fail", uint32(movePath.getPath().size()));
    }

    if (RavMoveTrace(bot))
    {
        Log::Instance().out(LOG_BOT_DIAG,
            "[RAVMOVE] phase=guard kind=MoveTo2 "
            "origin=%s rawPathFailed=%u keepLocalFallback=%u "
            "remaining_points=%u",
            Td33SrcName(td31Origin),
            unsigned(rawPathFailed),
            unsigned(keepLocalLongPathFallback),
            uint32(movePath.getPath().size()));
    }

    // TEMP TD33-DIAG
    Td33TraceSetPath(bot, "resolve", startPos, endPos, movePath, td31Origin, rawPathFailed,
        uint32(lastMove.lastPath.getPath().size()), -1, noPath, generatePath);
    Td33TraceSetClipBad(bot, mover, "resolve", startPos, endPos, movePath, td31Origin, rawPathFailed,
        noPath, generatePath);
    lastMove.setPath(movePath);

    if (movePath.empty())
    {
        lastMove.failedPathMap = endPos.getMapId(); lastMove.failedPathInstance = bot->GetInstanceId();
        lastMove.failedPathCellX = destinationCellX; lastMove.failedPathCellY = destinationCellY;
        lastMove.failedPathCellZ = destinationCellZ; lastMove.failedPathGeneration = generation;
        lastMove.failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs;
        lastMove.failedPathPartialOnly = false; // MOVEMENT_LIFECYCLE_20261001: blocking failure
        if (drt && drtdiag::Allow(bot, drtdiag::EV_NO_ROUTE, drtdiag::STEADY_INTERVAL_MS, 1)) // TEMP DRT-DIAG
            drtdiag::Out(bot, "no_route", "NO_ROUTE",
                "reason=resolve_empty origin=%s raw_path_failed=%u partial_only=%u dest=%u:%.2f,%.2f,%.2f retry_ms=%u",
                Td33SrcName(td31Origin), unsigned(rawPathFailed), unsigned(partialOnlyShortcut),
                endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(), sPlayerbotAIConfig.pathFailureRetryMs);
        QuestLevelingDiag::NoteMoveTo2(bot, "no_path", rawPathFailed ? Td33SrcName(td31Origin) : "path_cleared"); // JARVEN_DIAG_20261102
        return TryDangerEscape(safety, lastMove);
    }

    if (partialFallbackUsed)
    {
        // MOVEMENT_LIFECYCLE_20261001: the route failed, the partial leg did
        // not. Remember that for one pathFailureRetryMs window so the next
        // legs skip the TravelNode search; an active window is not extended,
        // so the full route is retried at most once per window.
        if (!failureActive)
        {
            lastMove.failedPathMap = endPos.getMapId(); lastMove.failedPathInstance = bot->GetInstanceId();
            lastMove.failedPathCellX = destinationCellX; lastMove.failedPathCellY = destinationCellY;
            lastMove.failedPathCellZ = destinationCellZ; lastMove.failedPathGeneration = generation;
            lastMove.failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs;
        }
        lastMove.failedPathPartialOnly = true;
    }
    else
        lastMove.clearPathFailure();

    // TEMP TD31-DIAG: whether makeShortCut changed the path. The copy is only
    // taken inside the IF AH watch area of the abnormal-climb check below.
    bool const td31Watch = Td31InIfAhWatchArea(bot, startPos);
    std::vector<PathNodePoint> td31BeforeShortCut;
    if (td31Watch)
        td31BeforeShortCut = movePath.getPath();

    if (!bot->GetTransport())
        movePath.makeShortCut(startPos, sPlayerbotAIConfig.reactDistance, bot);

    bool const td31ShortCut = td31Watch && td31BeforeShortCut != movePath.getPath();

    if (movePath.empty())
    {
        lastMove.setPath(movePath);
        lastMove.failedPathMap = endPos.getMapId(); lastMove.failedPathInstance = bot->GetInstanceId();
        lastMove.failedPathCellX = destinationCellX; lastMove.failedPathCellY = destinationCellY;
        lastMove.failedPathCellZ = destinationCellZ; lastMove.failedPathGeneration = generation;
        lastMove.failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs;
        lastMove.failedPathPartialOnly = false;
        if (drt && drtdiag::Allow(bot, drtdiag::EV_NO_ROUTE, drtdiag::STEADY_INTERVAL_MS, 2)) // TEMP DRT-DIAG
            drtdiag::Out(bot, "no_route", "NO_ROUTE", "reason=shortcut_collapsed dest=%u:%.2f,%.2f,%.2f", endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ());
        QuestLevelingDiag::NoteMoveTo2(bot, "shortcut_collapsed"); // JARVEN_DIAG_20261102
        return false;
    }


    TravelNodePathType pathType = TravelNodePathType::none;
    uint32 entry = 0;
    WorldPosition telePosition;
    // TEMP DRT-DIAG: first area-trigger point of this path on the bot's map,
    // read before UpcommingSpecialMovement() may cut the path. Read only.
    uint32 drtTrigger = 0;
    if (drt)
    {
        for (auto const& drtPoint : movePath.getPath())
        {
            if (drtPoint.type == PathNodeType::NODE_AREA_TRIGGER && drtPoint.entry &&
                drtPoint.point.getMapId() == bot->GetMapId())
            {
                drtTrigger = drtPoint.entry;
                break;
            }
        }
    }

    bool specialMovement = movePath.UpcommingSpecialMovement(startPos, sPlayerbotAIConfig.reactDistance,bot->GetTransport());

    // TEMP DRT-DIAG: outcome of the special-movement check (log only).
    if (drt)
    {
        if (drtTrigger)
        {
            drtdiag::ZoneState const z = drtdiag::Zone(drtTrigger, bot);
            uint32 const code = specialMovement ? 1 : (z.in05 ? 2 : (z.in50 ? 3 : 4));
            if (drtdiag::Allow(bot, drtdiag::EV_SPECIAL_EVAL, drtdiag::STEADY_INTERVAL_MS, code))
            {
                PathNodePoint const* drtFront = movePath.getPath().empty() ? nullptr : &movePath.getPath().front();
                drtdiag::Out(bot, "special_eval", specialMovement ? "TRIGGER_REACHED" : "TRIGGER_NOT_REACHED",
                    "trigger=%u special=%u in05=%u in50=%u dist=%.2f path_points=%u front_type=%u front_entry=%u front=%.2f,%.2f,%.2f dest=%u:%.2f,%.2f,%.2f",
                    drtTrigger, unsigned(specialMovement), unsigned(z.in05), unsigned(z.in50), z.dist,
                    uint32(movePath.getPath().size()),
                    drtFront ? uint32(drtFront->type) : 999u, drtFront ? drtFront->entry : 0u,
                    drtFront ? drtFront->point.getX() : 0.f, drtFront ? drtFront->point.getY() : 0.f,
                    drtFront ? drtFront->point.getZ() : 0.f,
                    endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ());
            }
        }
        else if (endPos.getMapId() != bot->GetMapId() &&
            drtdiag::Allow(bot, drtdiag::EV_NO_ROUTE, drtdiag::STEADY_INTERVAL_MS, 3))
        {
            drtdiag::Out(bot, "no_route", "NO_ROUTE",
                "reason=cross_map_path_without_trigger path_points=%u origin=%s dest=%u:%.2f,%.2f,%.2f",
                uint32(movePath.getPath().size()), Td33SrcName(td31Origin),
                endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ());
        }

        drtdiag::StaleCheck(bot, AI_VALUE(LastMovement&, "last area trigger").lastAreaTrigger, "MoveTo2");
    }

    if (specialMovement)
    {
        bool const special = HandleSpecialMovement(movePath);
        QuestLevelingDiag::NoteMoveTo2(bot, "special_movement"); // JARVEN_DIAG_20261102
        return special;
    }
    
    if (bot->GetTransport()) //Transports needed to be handled before now.
    {
        QuestLevelingDiag::NoteMoveTo2(bot, "on_transport"); // JARVEN_DIAG_20261102
        return false;
    }

    if (!movePath.empty())
    {
        lastMove.moveEvent = ai->GetLastEvent();
        // TEMP TD33-DIAG
        Td33TraceSetPath(bot, "pre_clip", startPos, endPos, movePath, td31Origin, rawPathFailed,
            uint32(lastMove.lastPath.getPath().size()), int(td31ShortCut), noPath, generatePath);
        Td33TraceSetClipBad(bot, mover, "pre_clip", startPos, endPos, movePath, td31Origin, rawPathFailed,
            noPath, generatePath);
        lastMove.setPath(movePath);
    }

    // TEMP TD32-DIAG: copy of the path ClipPath receives and the position it
    // clips from, only inside the IF AH watch area.
    std::vector<PathNodePoint> td32BeforeClip;
    WorldPosition td32ClipPos;
    if (td31Watch)
    {
        td32BeforeClip = movePath.getPath();
        td32ClipPos = WorldPosition(mover);
    }

    size_t const td31BeforeClip = movePath.getPath().size(); // TEMP TD31-DIAG
    movePath.ClipPath(ai, mover, ignoreEnemyTargets,
        !playerDirectedMovement && !react && requestPriority != MovementPriority::MOVEMENT_COMBAT);
    int32 const td31Clipped = int32(td31BeforeClip) - int32(movePath.getPath().size()); // TEMP TD31-DIAG

    // TEMP TD32-DIAG: index ClipPath cut to (first match, as cutTo's std::find)
    // and the size right after clipping (before the water-surface Z step).
    int td32ChosenIdx = -1;
    uint32 const td32PostClip = uint32(movePath.getPath().size());
    if (td31Watch && !movePath.empty())
    {
        auto const it = std::find(td32BeforeClip.begin(), td32BeforeClip.end(), movePath.getPath().front());
        if (it != td32BeforeClip.end())
            td32ChosenIdx = int(it - td32BeforeClip.begin());
    }

    if(ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
    {
        // DEBUG_MOVE_SUMMON_GUARD_20261001
        // Do not spawn every path point on every evaluation: Player has a hard
        // active-summon limit. Sample the path and always check SummonCreature().
        uint32 const totalPoints = uint32(movePath.getPath().size());
        uint32 const maxMarkers = 8;
        uint32 const stride = totalPoints > maxMarkers ? (totalPoints + maxMarkers - 1) / maxMarkers : 1;
        uint32 index = 0;

        for (auto& p : movePath.getPath())
        {
            bool const isLast = (p.point == movePath.getBack());

            if (!isLast && (index % stride) != 0)
            {
                ++index;
                continue;
            }

            ++index;

            Creature* wpCreature = bot->SummonCreature(
                2334,
                p.point.getX(), p.point.getY(), p.point.getZ(),
                0, TEMPSPAWN_TIMED_DESPAWN, 2000);

            if (!wpCreature)
            {
                sLog.outDebug("[DEBUG MOVE] %s: waypoint summon limit reached; skipping remaining markers",
                    bot->GetName());
                break;
            }

            ai->AddAura(wpCreature, 246);

            if (isLast)
                ai->AddAura(wpCreature, 1130);
        }
    }

    if (movePath.empty())
    {
        // LOCAL_PULL_SAFETY_20261123: refusal shares the native movement
        // failure deadline. Do not reassess a blocked prefix every AI tick.
        lastMove.setPath(TravelPath());
        lastMove.failedPathMap = endPos.getMapId(); lastMove.failedPathInstance = bot->GetInstanceId();
        lastMove.failedPathCellX = destinationCellX; lastMove.failedPathCellY = destinationCellY;
        lastMove.failedPathCellZ = destinationCellZ; lastMove.failedPathGeneration = generation;
        lastMove.failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs;
        lastMove.failedPathPartialOnly = false;
        if (drt && drtdiag::Allow(bot, drtdiag::EV_NO_ROUTE, drtdiag::STEADY_INTERVAL_MS, 4)) // TEMP DRT-DIAG
            drtdiag::Out(bot, "no_route", "NO_ROUTE", "reason=clip_empty trigger=%u dest=%u:%.2f,%.2f,%.2f",
                drtTrigger, endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ());
        QuestLevelingDiag::NoteMoveTo2(bot, "clip_empty"); // JARVEN_DIAG_20261102
        return false;
    }

    uint32 td31WaterAdj = 0; // TEMP TD31-DIAG: points whose Z was actually changed
    if (movePath.getFront().getMapId() == endPos.getMapId() && !endPos.isUnderWater())
    {
        bool allLifted = true; // GHOST_WATER_PATH_PROGRESS_20261120
        for (auto& p : movePath.getPath())
        {
            if (p.point.isUnderWater())
            {
                float const td31OldZ = p.point.getZ();
                if (!p.point.setAtWaterSurface())
                    allLifted = false;
                if (p.point.getZ() != td31OldZ)
                    ++td31WaterAdj;
            }
            else
                allLifted = false;
        }
        if (allLifted)
            movePath.MarkSurfaceLifted();
    }

    if (!react)
    {
        float fullPathDist = startPos.getPathLength(movePath.getPointPath());
        float waitDist = (totalDistance > sPlayerbotAIConfig.reactDistance) ? fullPathDist - 10.0f : fullPathDist;
        WaitForReach(waitDist);
    }

    if (bot == mover)
    {
        bot->HandleEmoteState(0);
        if (!bot->IsStandState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);

        if (bot->IsNonMeleeSpellCasted(true, false, true))
            ai->InterruptSpell(false);
    }

    // RNDBOT/TESTBOT never skip the walk: whatever DisableActivityPriorities
    // and the activity scaling say, a long move is walked, ridden or flown.
    // The off-mesh entry must pass native spline dispatch and its final guard.
    if (bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) &&
        !safety.active && !movePath.RequiresNativeTravel() &&
        totalDistance > sPlayerbotAIConfig.reactDistance && !detailedMove &&
        !sRandomPlayerbotMgr.UsesNativeMovementOnly(bot))
    {
        WorldPosition teleportPosition = movePath.getBack();
        // Only skip the walk animation via a hard teleport if nobody is
        // watching from either end -- checking just the destination let a
        // bot teleport away in full view of a player standing at its
        // current position, which reads as the bot "zooming" instantly to
        // its new spot instead of walking there.
        if (!ai->HasPlayerNearby(teleportPosition) && !ai->HasPlayerNearby(startPos))
        {
            // TEMP TD31-DIAG: this teleport runs before the IF AH abnormal-climb
            // guard below. Log an abnormal path here too; the teleport itself
            // continues exactly as before.
            if (td31Watch)
            {
                float td31MaxZDelta = 0.0f;
                if (IsIfAhAbnormalClimb(startPos, movePath, td31MaxZDelta))
                {
                    Td31LogAbnormalPath(bot, startPos, endPos, movePath, td31Origin, td31MaxZDelta,
                        td31WaterAdj, td31Clipped, td31ShortCut, detailedMove, "teleport");
                    Td32LogClipDiag(bot, "teleport", td32ClipPos, td31BeforeShortCut, td32BeforeClip,
                        td32ChosenIdx, td32PostClip);
                }
            }

            // TEMP DRT-DIAG: existing native branch (no player near start or
            // end, !detailedMove); only recorded, the branch is unchanged.
            if (drt && drtdiag::Allow(bot, drtdiag::EV_NATIVE_TELEPORT, drtdiag::STEADY_INTERVAL_MS, 1))
            {
                drtdiag::ZoneState const zt = drtdiag::Zone(drtTrigger, teleportPosition.getMapId(),
                    teleportPosition.getX(), teleportPosition.getY(), teleportPosition.getZ());
                drtdiag::Out(bot, "native_teleport", "NATIVE_MOVE_TELEPORT",
                    "trigger=%u target=%u:%.2f,%.2f,%.2f target_in05=%u target_in50=%u total_distance=%.1f",
                    drtTrigger, teleportPosition.getMapId(), teleportPosition.getX(), teleportPosition.getY(),
                    teleportPosition.getZ(), unsigned(zt.in05), unsigned(zt.in50), totalDistance);
            }

            time_t now = time(0);
            lastMove.nextTeleport = now + (time_t)MoveDelay(startPos.distance(teleportPosition));
            QuestLevelingDiag::NoteMoveTo2(bot, "native_teleport"); // JARVEN_DIAG_20261102
            return bot->TeleportTo(teleportPosition.getMapId(),
                teleportPosition.getX(),
                teleportPosition.getY(),
                teleportPosition.getZ(),
                startPos.getAngleTo(teleportPosition));
        }
    }

    bool masterWalking = false;
    if (sPlayerbotAIConfig.walkDistance)
    {
        if (Unit* master = ai->GetMaster())
        {
            if (sServerFacade.IsFriendlyTo(bot, master) && master->m_movementInfo.HasMovementFlag(MOVEFLAG_WALK_MODE) && sServerFacade.GetDistance2d(bot, master) < sPlayerbotAIConfig.walkDistance
                && ai->GetState() != BotState::BOT_STATE_COMBAT)
            {
                masterWalking = true;
            }
        }
    }

#ifndef MANGOSBOT_ZERO
    if (bot->IsFreeFlying())
    {
        if (bot->HasMovementFlag(MOVEFLAG_SWIMMING) && startPos.isInWater() && !startPos.isUnderWater() && !endPos.isInWater())
        {
            generatePath = true;
        }

        WorldPosition movePosition = movePath.getBack();
        //Todo fix this for paths.
        UpdateFlyingState(movePosition, totalDistance, startPos.getZ(), sPlayerbotAIConfig.reactDistance, isWalking);
    }
#endif


    bool isAbnormalClimb = false;

    // DEBUG: Check for Ironforge AH roof climbing bug
    // IF Auction House is at approx -4900, -950, 500 (Military Ward)
    const float IF_AH_X = -4900.0f;
    const float IF_AH_Y = -950.0f;
    const float IF_AH_Z = 500.0f;
    const float IF_AH_MAP = 0.0f;  // Eastern Kingdoms
    const float CHECK_RADIUS = 150.0f;
    
    if (bot->GetMapId() == (uint32)IF_AH_MAP && 
        startPos.sqDistance2d(WorldPosition(0, IF_AH_X, IF_AH_Y, 0)) < CHECK_RADIUS * CHECK_RADIUS && 
        !movePath.empty())
    {
        float maxZDelta = 0.0f;
        isAbnormalClimb = IsIfAhAbnormalClimb(startPos, movePath, maxZDelta);

        if (isAbnormalClimb)
        {
            Td31LogAbnormalPath(bot, startPos, endPos, movePath, td31Origin, maxZDelta,
                td31WaterAdj, td31Clipped, td31ShortCut, detailedMove, "reject");
            Td32LogClipDiag(bot, "reject", td32ClipPos, td31BeforeShortCut, td32BeforeClip,
                td32ChosenIdx, td32PostClip);
        }
    }
    // END DEBUG

    // Reject unchanged; its log is the TW_PATH_ABNORMAL line (action=reject).
    if (isAbnormalClimb)
    {
        QuestLevelingDiag::NoteMoveTo2(bot, "abnormal_climb"); // JARVEN_DIAG_20261102
        return false;
    }

    // A route that was actually found through water is swum along its points.
    // generatePath stays false for a single point, so a swimmer is not sent
    // at the destination in one straight MovePoint. Passengers are excluded:
    // a world path must not be launched while the bot is aboard.
    if (!noPath && !generatePath && !bot->GetTransport() && !bot->IsFlying() &&
        movePath.getPath().size() >= 2 &&
        (bot->IsInWater() || bot->HasMovementFlag(MOVEFLAG_SWIMMING) || sServerFacade.IsUnderwater(bot)))
        generatePath = true;

    // TEMP DRT-DIAG: approach snapshot before the unchanged dispatch.
    bool const drtApproach = drt && drtTrigger && !movePath.empty();
    if (drtApproach)
    {
        WorldPosition const drtBack = movePath.getBack();
        uint32 const backType = uint32(movePath.getPath().back().type);
        bool const pointDispatch = !generatePath || bot->IsFreeFlying() || movePath.getPath().size() < 2;
        drtdiag::ZoneState const zb = drtdiag::Zone(drtTrigger, bot);
        drtdiag::ZoneState const ze = drtdiag::Zone(drtTrigger, drtBack.getMapId(), drtBack.getX(), drtBack.getY(), drtBack.getZ());
        uint32 const code = (pointDispatch ? 1 : 2) + (ze.in05 ? 10 : 0) + (zb.in05 ? 100 : 0);
        if (drtdiag::Allow(bot, drtdiag::EV_APPROACH, drtdiag::STEADY_INTERVAL_MS, code))
            drtdiag::Out(bot, "approach", zb.in05 ? "TRIGGER_REACHED" : "TRIGGER_NOT_REACHED",
                "trigger=%u dispatch=%s generate_path=%u points=%u back=%.2f,%.2f,%.2f back_type=%u back_in05=%u back_in50=%u back_dist=%.2f bot_in05=%u bot_in50=%u bot_dist=%.2f",
                drtTrigger, pointDispatch ? "MovePoint" : "MovePath", unsigned(generatePath),
                uint32(movePath.getPath().size()), drtBack.getX(), drtBack.getY(), drtBack.getZ(), backType,
                unsigned(ze.in05), unsigned(ze.in50), ze.dist, unsigned(zb.in05), unsigned(zb.in50), zb.dist);

        // What the core PathFinder makes of this end point (separate query,
        // result logged only, max once per bot per PROBE_INTERVAL_MS).
        if (!zb.in05 && drtBack.getMapId() == bot->GetMapId())
            drtdiag::PathProbe(bot, pointDispatch ? "movepoint_target" : "movepath_back", drtTrigger,
                drtBack.getX(), drtBack.getY(), drtBack.getZ());
    }

    // UNREACHABLE_DEST_MEMORY_20261127: towards a goal this bot recently
    // proved unreachable, only a path that really gets there is walked. A
    // partial path (it ends short of the goal) would lead the bot back to the
    // same dead end, e.g. right after it was moved away from it. Same failure
    // record as any other refused move. Not for a player's own character or
    // a move a player ordered.
    if (endPos.getMapId() == bot->GetMapId() && !ai->GetUnreachableMemory().Empty(nowMs) &&
        WorldPosition(bot).distance(endPos) <= sPlayerbotAIConfig.spellDistance)
        ai->GetUnreachableMemory().Forget(endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ()); // got there after all
    float const unreachableEndGap = movePath.getBack().getMapId() == endPos.getMapId() ?
        movePath.getBack().distance(endPos) : std::numeric_limits<float>::max();
    if (!ai->IsRealPlayer() && !playerDirectedMovement && !react &&
        travel_fallback::IsDeadEndGoalDistance(unreachableEndGap, sPlayerbotAIConfig.spellDistance) &&
        ai->GetUnreachableMemory().IsUnreachable(endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(), nowMs))
    {
        lastMove.setPath(TravelPath());
        lastMove.failedPathMap = endPos.getMapId(); lastMove.failedPathInstance = bot->GetInstanceId();
        lastMove.failedPathCellX = destinationCellX; lastMove.failedPathCellY = destinationCellY;
        lastMove.failedPathCellZ = destinationCellZ; lastMove.failedPathGeneration = generation;
        lastMove.failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs;
        lastMove.failedPathPartialOnly = false;
        QuestLevelingDiag::NoteMoveTo2(bot, "unreachable_goal"); // JARVEN_DIAG_20261102 reason text
        return false;
    }

    if (movePath.IsPartialWalk())
    {
        uint64 const target = travel_fallback::TargetKey(endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ());
        travel_fallback::ProgressState& partialWalk = ai->GetPartialWalkProgress();
        if (!partialWalk.Allow(target, movePath.getBack().distance(endPos), nowMs))
        {
            // UNREACHABLE_DEST_MEMORY_20261127: the partial walk stopped
            // getting closer: evidence for the unreachable-goal memory.
            if (partialWalk.LastCallStalled() && !ai->IsRealPlayer() && !bot->GetTransport() &&
                travel_fallback::IsDeadEndGoalDistance(unreachableEndGap, sPlayerbotAIConfig.spellDistance))
                ai->GetUnreachableMemory().NoteDeadEnd(endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(), nowMs);
            return false;
        }
        generatePath = true; // M1 already has a native navmesh polyline.
    }
    bool const drtDispatched = DispatchMovement(std::move(movePath), generatePath, masterWalking, &endPos, &lastMove, &safety);

    if (drtApproach) // TEMP DRT-DIAG
    {
        bool const splineRunning = bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized();
        float sx = 0.f, sy = 0.f, sz = 0.f;
        bool const haveDest = splineRunning && bot->GetMotionMaster()->GetDestination(sx, sy, sz);
        drtdiag::ZoneState const zs = haveDest ? drtdiag::Zone(drtTrigger, bot->GetMapId(), sx, sy, sz) : drtdiag::ZoneState();
        uint32 const code = (drtDispatched ? 1 : 2) + (splineRunning ? 10 : 0) + (zs.in05 ? 100 : 0);
        if (drtdiag::Allow(bot, drtdiag::EV_DISPATCH, drtdiag::STEADY_INTERVAL_MS, code))
            drtdiag::Out(bot, "dispatch", drtDispatched ? (haveDest && !zs.in05 ? "TRIGGER_NOT_REACHED" : "DISPATCHED") : "NO_ROUTE",
                "trigger=%u result=%u spline_running=%u spline_dest_known=%u spline_dest=%.2f,%.2f,%.2f dest_in05=%u dest_in50=%u dest_dist=%.2f",
                drtTrigger, unsigned(drtDispatched), unsigned(splineRunning), unsigned(haveDest), sx, sy, sz,
                unsigned(zs.in05), unsigned(zs.in50), zs.dist);
    }

    if (!drtDispatched)
    {
        // BOT_STEEP_SLOPES_C1_20261002: the dispatch started no movement (see
        // DispatchMovement). Not progress: same record as the empty-path
        // failure above, so this destination is held back for
        // PathFailureRetryMs instead of being re-dispatched every AI update,
        // and the caller sees a failed move. The replayed path is dropped so
        // the retry resolves a route from where the bot stands.
        lastMove.setPath(TravelPath());
        lastMove.failedPathMap = endPos.getMapId(); lastMove.failedPathInstance = bot->GetInstanceId();
        lastMove.failedPathCellX = destinationCellX; lastMove.failedPathCellY = destinationCellY;
        lastMove.failedPathCellZ = destinationCellZ; lastMove.failedPathGeneration = generation;
        lastMove.failedPathRetryUntil = nowMs + sPlayerbotAIConfig.pathFailureRetryMs;
        lastMove.failedPathPartialOnly = false;

        if (RavMoveTrace(bot))
            Log::Instance().out(LOG_BOT_DIAG,
                "[RAVMOVE] phase=dispatch kind=MoveTo2 result=no_motion retry_ms=%u",
                sPlayerbotAIConfig.pathFailureRetryMs);

        QuestLevelingDiag::NoteMoveTo2(bot, "dispatch_no_motion"); // JARVEN_DIAG_20261102
        return TryDangerEscape(safety, lastMove);
    }

    if (!idle)
        ClearIdleState();

    QuestLevelingDiag::NoteMoveTo2(bot, "dispatched"); // JARVEN_DIAG_20261102
    return true;
}

bool MovementAction::MoveTo(uint32 mapId, float x, float y, float z, bool idle, bool react, bool noPath, bool ignoreEnemyTargets)
{
    bool const moved = MoveTo2(WorldPosition(mapId, x, y, z), idle, react, noPath, ignoreEnemyTargets);
    NavUnstuck::NoteMove(ai, moved); // NAV_UNSTUCK_20261015: failure streak for the island check
    return moved;

    WorldPosition endPosition(mapId, x, y, z, 0);
    if (!endPosition.isValid())
        return false;

    UpdateMovementState();

    if (!ai->CanMove())
        return false;

    bool isVehicle = false;
    Unit* mover = bot;
#ifdef MANGOSBOT_TWO
    TransportInfo* transportInfo = bot->GetTransportInfo();
    if (transportInfo && transportInfo->IsOnVehicle())
    {
        Unit* vehicle = (Unit*)transportInfo->GetTransport();
        if (vehicle && vehicle->GetVehicleInfo())
        {
            VehicleSeatEntry const* seat = vehicle->GetVehicleInfo()->GetSeatEntry(transportInfo->GetTransportSeat());
            if (!seat || !seat->HasFlag(SEAT_FLAG_CAN_CONTROL))
                return false;
        }

        isVehicle = true;
        mover = vehicle;
    }
#endif

    bool detailedMove = ai->AllowActivity(DETAILED_MOVE_ACTIVITY, true);

    if (!detailedMove)
    {
        time_t now = time(0);
        if (AI_VALUE(LastMovement&, "last movement").nextTeleport > now) //We can not teleport yet. Wait.
        {
            SetDuration((AI_VALUE(LastMovement&, "last movement").nextTeleport - now) * 1000);
            return true;
        }
    }

    float minDist = sPlayerbotAIConfig.targetPosRecalcDistance; //Minimum distance a bot should move.
    float maxDist = sPlayerbotAIConfig.sightDistance;           //Maximum distance a bot can move in one single action.
    float originalZ = z;                                        // save original destination height to check if bot needs to fly up

    bool generatePath = !bot->IsFlying() && !bot->HasMovementFlag(MOVEFLAG_SWIMMING) && !bot->IsInWater() && !sServerFacade.IsUnderwater(bot);
    if (noPath)
        generatePath = false;

    if (!isVehicle && !ai->CanMove())
    {
        if (sServerFacade.UnitIsDead(bot))
        {
            return false;
        }
        if (sServerFacade.isMoving(bot))
        {
            return false;
        }
    }

    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");

    if (WaitForTransport())
        return true;

    WorldPosition startPosition = WorldPosition(bot); //Current location of the bot
    WorldPosition movePosition;

    float totalDistance = startPosition.distance(endPosition); //Total distance to where we want to go
    float maxDistChange = totalDistance * 0.1;                 //Maximum change between previous destination before needing a recalculation
    TravelPath movePath;

    if (totalDistance < minDist)
    {
        if (lastMove.lastMoveShort.distance(endPosition) < maxDistChange)
            lastMove.clear();
        if (mover == bot)
            ai->StopMoving();
        else
            mover->InterruptMoving(true);
        return false;
    }

    bool isWalking = false;

    if (FlyDirect(startPosition, endPosition, movePosition, lastMove.lastPath)) //Try flying in a straight line to target.
        return true;

    if (lastMove.lastMoveShort.distance(endPosition) < maxDistChange && startPosition.distance(lastMove.lastMoveShort) < maxDist && !bot->GetTransport()) //The last short movement was to the same place we want to move now.
        movePosition = endPosition;
    else if (!lastMove.lastPath.empty() && lastMove.lastPath.getBack().distance(endPosition) < maxDistChange) //The last long movement was to the same place we want to move now.
    {
        movePath = lastMove.lastPath;
    }
    else
    {
        movePosition = endPosition;

        if (startPosition.getMapId() != endPosition.getMapId() || totalDistance > maxDist || (startPosition.getMapId() == 609 && fabs(startPosition.getZ() - endPosition.getZ()) > 20.0f))
        {
            if (sTravelNodeMap.hasNodes() && !bot->InBattleGround())
            {
                movePath = sTravelNodeMap.getFullPath(startPosition, endPosition, bot);

                // DEBUG: Log travel node path result - use TellDebug for debug move
                if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                {
                    std::ostringstream out;
                    out << "[Bot " << bot->GetName() << "] DEBUG: TravelNode path result: empty=" << movePath.empty()
                        << ", points=" << movePath.getPath().size()
                        << ", from=(" << startPosition.getX() << "," << startPosition.getY() << "," << startPosition.getZ() << ") "
                        << "to=(" << endPosition.getX() << "," << endPosition.getY() << "," << endPosition.getZ() << ")";
                    ai->TellDebug(ai->GetMaster(), out.str(), "debug move");
                }

                if (movePath.empty())
                {
                    // Debug path issues - use TellDebug for debug move
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                    {
                        std::vector<TravelNode*> startNodes = sTravelNodeMap.getNodes(startPosition);
                        std::vector<TravelNode*> endNodes = sTravelNodeMap.getNodes(endPosition);
                        std::ostringstream out;
                        out << "[Bot " << bot->GetName() << "] Path empty! dist:" << uint32(totalDistance)
                            << " map:" << startPosition.getMapId()
                            << " startNodes:" << startNodes.size()
                            << " endNodes:" << endNodes.size();
                        ai->TellDebug(ai->GetMaster(), out.str(), "debug move");
                    }

                    //We have no path. Beyond 450yd the standard pathfinder will probably move the wrong way.
                    if (sServerFacade.IsDistanceGreaterThan(totalDistance, maxDist * 3))
                    {
                        movePath.clear();
                        movePath.addPoint(endPosition);
                        lastMove.setPath(movePath);

                        if (mover == bot)
                            ai->StopMoving();
                        else
                            mover->InterruptMoving(true);
                        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                            ai->TellPlayerNoFacing(GetMaster(), "I have no path");
                        QuestLevelingDiag::LogTravelMoveTarget(bot, "empty_path", totalDistance, maxDist * 3, &endPosition);
                        return false;
                    }

                    movePosition = endPosition;
                }
                else if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                {
                    std::vector<WorldPosition> beginPath = endPosition.getPathFromPath({startPosition}, bot, 40), endPath;
                    sTravelNodeMap.m_nMapMtx.lock_shared();
                    TravelNodeRoute route = sTravelNodeMap.getRoute(startPosition, endPosition, beginPath, endPath, bot);

                    std::string routeList = "Route: ";

                    for (auto node : route.getNodes())
                    {
                        routeList += node->getName() + (node == route.getNodes().back() ? "" : ",");
                    }

                    if (!routeList.empty())
                        ai->TellPlayerNoFacing(GetMaster(), routeList);

                    route.cleanTempNodes();

                    sTravelNodeMap.m_nMapMtx.unlock_shared();
                }
            }
            else
            {
                //Use standard pathfinder to find a route.
                movePosition = endPosition;
            }
        }
    }

    if (movePath.empty() && movePosition.distance(startPosition) > maxDist)
    {
        // DEBUG: Before VMaps pathfinder - use TellDebug for debug move
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            std::ostringstream out;
            out << "[Bot " << bot->GetName() << "] DEBUG: Before VMaps PathFinder, movePath.empty=" << movePath.empty()
                << ", dist=" << movePosition.distance(startPosition);
            ai->TellDebug(ai->GetMaster(), out.str(), "debug move");
        }

        PathFinder pathfinder(mover);
        //Use standard pathfinder to find a route.
        pathfinder.calculate(movePosition.getX(), movePosition.getY(), movePosition.getZ(), false);
        PathType type = pathfinder.getPathType();
        PointsArray const& points = pathfinder.getPath();

        // DEBUG: After VMaps pathfinder - use TellDebug for debug move
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            std::ostringstream out;
            out << "[Bot " << bot->GetName() << "] DEBUG: After VMaps PathFinder: points=" << points.size()
                << ", pathType=" << (int)type;
            ai->TellDebug(ai->GetMaster(), out.str(), "debug move");
        }

        movePath.addPath(startPosition.fromPointsArray(points));
    }

    if (!lastMove.lastPath.empty() && !movePath.empty() && lastMove.lastPath.getBack().distance(endPosition) <= movePath.getBack().distance(endPosition)) //new path is worse than the last path. Keep going the old path.
    {
        movePath = lastMove.lastPath;
    }

    lastMove.setPath(movePath);

    if (!movePath.empty())
    {
        float oldDist;
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            oldDist = WorldPosition().getPathLength(movePath.getPointPath());

        if (!bot->GetTransport() && urand(0, 1))
            movePath.makeShortCut(startPosition, sPlayerbotAIConfig.reactDistance, bot);

        if (movePath.empty())
        {
            lastMove.setPath(movePath);

            if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                ai->TellPlayerNoFacing(GetMaster(), "Too far from path. Rebuilding.");
            return true;
        }

        TravelNodePathType pathType = TravelNodePathType::none;

        if (movePath.UpcommingSpecialMovement(startPosition, maxDist, bot->GetTransport()))
        {

            PathNodePoint nextPathPoint = movePath.getPath().front();
            PathNodeType pathType = nextPathPoint.type;
            uint32 entry = nextPathPoint.entry;

            if (pathType == PathNodeType::NODE_STATIC_PORTAL && entry) // && !IsRealPlayer(ai))
            {
                //Log bot movement
                if (sPlayerbotAIConfig.hasLog("bot_movement.csv"))
                {
                    WorldPosition telePos;
                    AreaTrigger const* at = sObjectMgr.GetAreaTrigger(entry);
                    if (at)
                        telePos = WorldPosition(at->target_mapId, at->target_X, at->target_Y, at->target_Z, at->target_Orientation);

                    std::ostringstream out;
                    out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
                    out << bot->GetName() << ",";
                    if (telePos && telePos != movePosition)
                        startPosition.printWKT({startPosition, movePosition, telePos}, out, 1);
                    else
                        startPosition.printWKT({startPosition, movePosition}, out, 1);

                    out << std::to_string(bot->getRace()) << ",";
                    out << std::to_string(bot->getClass()) << ",";
                    float subLevel = ai->GetLevelFloat();
                    out << subLevel << ",";
                    out << (entry ? entry : -1);

                    sPlayerbotAIConfig.log("bot_movement.csv", out.str().c_str());
                }

                GameObjectInfo const* goInfo = sGOStorage.LookupEntry<GameObjectInfo>(entry);
                if (!goInfo || goInfo->type != GAMEOBJECT_TYPE_SPELLCASTER)
                    return false;

                uint32 spellId = goInfo->spellcaster.spellId;
                const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(spellId);

                if (pSpellInfo->EffectTriggerSpell[0])
                    pSpellInfo = sServerFacade.LookupSpellInfo(pSpellInfo->EffectTriggerSpell[0]);

                if (pSpellInfo->Effect[0] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[1] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[2] != SPELL_EFFECT_TELEPORT_UNITS)
                    return false;

                if (bot->IsMounted())
                {
                    if (bot->IsFlying() && WorldPosition(bot).currentHeight() > 10.0f)
                        return false;

                    ai->Unmount();
                }

                std::list<ObjectGuid> gos = *context->GetValue<std::list<ObjectGuid>>("nearest game objects");
                for (std::list<ObjectGuid>::iterator i = gos.begin(); i != gos.end(); i++)
                {
                    GameObject* go = ai->GetGameObject(*i);
                    if (!go)
                        continue;

                    if (go->GetEntry() != entry)
                        continue;

                    if (!bot->GetGameObjectIfCanInteractWith(go->GetObjectGuid(), MAX_GAMEOBJECT_TYPE))
                        continue;

                    std::unique_ptr<WorldPacket> packet(new WorldPacket(CMSG_GAMEOBJ_USE));
                    *packet << *i;
                    bot->GetSession()->QueuePacket(std::move(packet));
                    return true;
                }

                return false;
            }

            if (pathType == PathNodeType::NODE_AREA_TRIGGER)
            {
                //Log bot movement
                if (sPlayerbotAIConfig.hasLog("bot_movement.csv"))
                {
                    WorldPosition telePos;
                    if (entry)
                    {
                        AreaTrigger const* at = sObjectMgr.GetAreaTrigger(entry);
                        if (at)
                            telePos = WorldPosition(at->target_mapId, at->target_X, at->target_Y, at->target_Z, at->target_Orientation);
                    }
                    else
                        telePos = movePosition;

                    std::ostringstream out;
                    out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
                    out << bot->GetName() << ",";
                    if (telePos && telePos != movePosition)
                        startPosition.printWKT({startPosition, movePosition, telePos}, out, 1);
                    else
                        startPosition.printWKT({startPosition, movePosition}, out, 1);

                    out << std::to_string(bot->getRace()) << ",";
                    out << std::to_string(bot->getClass()) << ",";
                    float subLevel = ai->GetLevelFloat();
                    out << subLevel << ",";
                    out << (entry ? entry : -1);

                    sPlayerbotAIConfig.log("bot_movement.csv", out.str().c_str());
                }

                if (entry)
                {
                    AI_VALUE(LastMovement&, "last area trigger").lastAreaTrigger = entry;
                }
                else
                    return bot->TeleportTo(movePosition.getMapId(), movePosition.getX(), movePosition.getY(), movePosition.getZ(), movePosition.getO(), 0);
            }

            if (pathType == PathNodeType::NODE_TRANSPORT)
            {
                WorldPosition telePosition = std::next(movePath.getPath().begin())->point;
                bool usedTransport = UseTransport(ai, entry, bot->GetTransport() ? telePosition : movePosition, movePosition, sPlayerbotAIConfig.transportTeleportType > 0);
                if (!usedTransport)
                {
                    if (bot->GetTransport())
                        lastMove.lastTransportEntry = bot->GetTransport()->GetEntry(); // was entry: path key, may be 0

                    WaitForReach(1000.0f);
                }
                else
                {
                    if (!bot->GetTransport())
                    {
                        return bot->TeleportTo(movePosition.getMapId(), movePosition.getX(), movePosition.getY(), movePosition.getZ(), movePosition.getO(), 0);
                    }

                    lastMove.lastTransportEntry = bot->GetTransport()->GetEntry(); // was entry: path key, may be 0

                    WaitForReach(1000.0f);
                }

                return true;

                /*
            if (!bot->GetTransport()) //We are not yet on a transport.
            {
                for (auto& transport : startPosition.getTransports(entry))
                {
                    if (startPosition.isOnTransport(transport))
                    {
                        WorldPosition botPos(bot);
                        transport->AddPassenger(bot, true);
                        bot->NearTeleportTo(bot->m_movementInfo.pos.x, bot->m_movementInfo.pos.y, bot->m_movementInfo.pos.z, bot->m_movementInfo.pos.o);
                        MANGOS_ASSERT(botPos.fDist(bot) < 500.0f);
                        entry = 0;
                        return true;
                    }
                    else
                    {
                        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                            ai->TellPlayer(GetMaster(), "transport at " + std::to_string(uint32(telePosition.distance(transport))) + "yards of entry");

                        if (telePosition.distance(transport) < INTERACTION_DISTANCE) //Transport has arrived Move on.
                        {
                            if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                                ai->TellPlayerNoFacing(GetMaster(), "Moving on to transport " + std::string(transport->GetName()));

                            movePosition = WorldPosition(transport);
                            movePosition.setZ(bot->GetPositionZ());

                            WorldPosition botPos(bot);                           
                            transport->AddPassenger(bot, true);
                            bot->NearTeleportTo(bot->m_movementInfo.pos.x, bot->m_movementInfo.pos.y, bot->m_movementInfo.pos.z, bot->m_movementInfo.pos.o);
                            MANGOS_ASSERT(botPos.fDist(bot) < 500.0f);
                            ai->SetMoveToTransport(true);

                            for (float angle = 0; angle < 8; angle++)
                            {
                                WorldPosition onBoatPos(movePosition);
                                if(bot->GetTransport()->IsTransport())
                                    onBoatPos += WorldPosition(0, cos(angle / 4 * M_PI_F) * 5.0f, sin(angle / 4 * M_PI_F) * 10.0f);
                                std::vector<WorldPosition> step = onBoatPos.getPathStepFrom(bot, bot);
                                if (!step.empty() && abs(step.back().getZ() - movePosition.getZ()) < 2.0f)
                                {
                                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                                        ai->TellPlayerNoFacing(GetMaster(), "Found spot on boat moving to random place around");
                                    movePosition = step.back();
                                    break;
                                }
                            }

                            entry = 0;
                        }
                    }
                }
                if (entry) //We are not on a transport. Wait for it.
                {
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                        ai->TellPlayerNoFacing(GetMaster(), "Waiting on transport");

                    WaitForReach(1000.0f);

                    if (!urand(0, 10) || startPosition.sqDistance2d(movePosition) < INTERACTION_DISTANCE)
                    {
                        if (!movePosition.GetReachableRandomPointOnGround(bot, INTERACTION_DISTANCE * 2, true))
                            return true;

                        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                            ai->TellPlayerNoFacing(GetMaster(), "Wandering while waiting.");
                    }
                    else
                        return true;
                }
            }
            else //We are on transport.
            {
                if (ai->GetMoveToTransport() && startPosition.isOnTransport(bot->GetTransport()))
                {
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                        ai->TellPlayerNoFacing(GetMaster(), "I'm on " + std::string(bot->GetTransport()->GetName()));
                    ai->SetMoveToTransport(false);
                    entry = 0;
                }

                if (movePosition.getMapId() == bot->GetMapId() && ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                    ai->TellPlayer(GetMaster(), "transport at " + std::to_string(uint32(telePosition.distance(bot->GetTransport()))) + "yards of exit");

                if (movePosition.getMapId() == bot->GetMapId() && telePosition.distance(bot->GetTransport()) < INTERACTION_DISTANCE) //We have arived move off.
                {
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                        ai->TellPlayerNoFacing(GetMaster(), "Moving off transport");

                    WorldPosition botPos(bot);
                    bot->GetTransport()->RemovePassenger(bot);
                    bot->NearTeleportTo(bot->m_movementInfo.pos.x, bot->m_movementInfo.pos.y, bot->m_movementInfo.pos.z, bot->m_movementInfo.pos.o);
                    MANGOS_ASSERT(botPos.fDist(bot) < 500.0f);
                    bot->StopMoving();
                }
                else //We are traveling with the boat.
                {
                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                        ai->TellPlayerNoFacing(GetMaster(), "Traveling with transport");

                    WaitForReach(1000.0f);

                    if (!urand(0, 10))
                    {
                        movePosition = bot;
                        if (movePosition.ComputePathToRandomPoint(bot, 10, true).empty() || !movePosition || movePosition.mapid != bot->GetMapId() || !movePosition.isOnTransport(bot->GetTransport()))
                            return true;

                        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                            ai->TellPlayerNoFacing(GetMaster(), "Wandering to random spot on boat");
                    }
                    else
                        return true;
                }
            }
            */
            }

            if (pathType == PathNodeType::NODE_FLIGHTPATH && entry)
            {
                return UseTaxi(ai, entry, true);
            }

            if (pathType == PathNodeType::NODE_TELEPORT && entry)
            {
                if (entry == 8690)
                {
                    if (AI_VALUE2(bool, "action useful", "hearthstone") && (!bot->IsFlying() || WorldPosition(bot).currentHeight() < 10.0f))
                    {
                        return ai->DoSpecificAction("hearthstone", Event("move action"), true);
                    }
                    else
                    {
                        movePath.clear();
                        lastMove.setPath(movePath);
                        return false;
                    }
                }
                else
                {
                    if (sServerFacade.IsSpellReady(bot, entry) && (!bot->IsFlying() || WorldPosition(bot).currentHeight() < 10.0f) && AI_VALUE2(uint32, "has reagents for", entry) > 0)
                    {
                        if (AI_VALUE2(uint32, "current mount speed", "self target"))
                        {
                            ai->Unmount();
#ifdef MANGOSBOT_TWO
                            return false;
#endif
                        }

                        ai->RemoveShapeshift();

                        if (ai->DoSpecificAction("cast", Event("rpg action", chat->formatWorldobject(bot) + " " + std::to_string(entry)), true))
                            return true;
                    }

                    movePath.clear();
                    lastMove.setPath(movePath);
                    return false;
                }
            }

            if (pathType == PathNodeType::NODE_PATH && movePath.getPath().begin()->type != PathNodeType::NODE_FLIGHTPATH)
                isWalking = true;
        }

        //if (!isTransport && bot->GetTransport())
        //    bot->GetTransport()->RemovePassenger(bot);
    }
    else if (bot->GetTransport()) //Wait until we can recalculate.
        return false;

    if (!movePath.empty() && movePath.getBack().distance(movePath.getFront()) > maxDist)
    {
        lastMove.moveEvent = ai->GetLastEvent();
        lastMove.setPath(movePath);
    }

    if (!movePosition || movePosition.getMapId() != bot->GetMapId())
    {
        if (!bot->GetTransport() || movePath.getPath().size() == 1)
            movePath.clear();
        lastMove.setPath(movePath);

        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            ai->TellPlayerNoFacing(GetMaster(), "No point. Rebuilding.");

        return false;
    }

    if (movePosition.distance(startPosition) > maxDist && !bot->GetTransport())
    { //Use standard pathfinder to find a route.
        PathFinder path(mover);
        path.calculate(movePosition.getX(), movePosition.getY(), movePosition.getZ(), false);
        PathType type = path.getPathType();
        PointsArray const& points = path.getPath();
        movePath.addPath(startPosition.fromPointsArray(points));
        TravelNodePathType pathType;
        uint32 entry;
        WorldPosition telepos;
                       
        movePosition = movePath.getBack();
    }

    //Stop the path when we might get aggro.
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !bot->IsDead() && !ignoreEnemyTargets)
    {
        std::list<ObjectGuid> targets = AI_VALUE_LAZY(std::list<ObjectGuid>, "possible attack targets");

        if (!targets.empty() && movePosition)
        {
            PathFinder path(mover);
            path.calculate(movePosition.getX(), movePosition.getY(), movePosition.getZ(), false);
            PathType type = path.getPathType();
            PointsArray const& points = path.getPath();
            bool foundAggro = false;

            for (auto p : points)
            {
                WorldPosition point(startPosition.getMapId(), p.x, p.y, p.z, startPosition.getO());
                for (auto target : targets)
                {
                    if (!target.IsCreature())
                        continue;

                    Unit* unit = ai->GetUnit(target);
                    if (!unit)
                        continue;

                    if (unit->IsDead())
                        continue;

                    if (unit->GetLevel() > bot->GetLevel() + 5)
                        continue;

                    float range = unit->GetAttackDistance(bot);

                    if (WorldPosition(unit).sqDistance(point) > range * range)
                        continue;

                    if (!unit->CanAttackOnSight(bot))
                        continue;

                    if (!unit->IsWithinLOSInMap(bot))
                        continue;

                    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
                        ai->TellPlayerNoFacing(GetMaster(), "Found " + chat->formatWorldobject(unit) + " stopping early.");

                    movePosition = point;
                    foundAggro = true;
                    break;
                }
                if (foundAggro)
                    break;
            }
        }
    }

    if (movePosition == WorldPosition())
    {
        movePath.clear();
        lastMove.setPath(movePath);

        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            ai->TellPlayerNoFacing(GetMaster(), "No point. Rebuilding.");
        return false;
    }

    if (movePosition.getMapId() == endPosition.getMapId() && movePosition.isUnderWater() && !endPosition.isUnderWater()) //Try to swim on the surface.
    {
        movePosition.setZ(movePosition.getHeight(true));

        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            ai->TellPlayerNoFacing(GetMaster(), "Setting movePosition to water surface.");
    }

    //Visual waypoints
    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
    {
        if (!movePath.empty())
        {
            for (auto i : movePath.getPath())
            {
                if (i.point.getMapId() == bot->GetMapId())
                    CreateWp(bot, i.point.getX(), i.point.getY(), i.point.getZ(), 0.0, 2334);
            }
        }
        else
            CreateWp(bot, movePosition.getX(), movePosition.getY(), movePosition.getZ(), 0, 2334, true);
    }

    //Log bot movement
    if (sPlayerbotAIConfig.hasLog("bot_movement.csv") && lastMove.lastMoveShort != movePosition)
    {
        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr() << "+00,";
        out << bot->GetName() << ",";
        startPosition.printWKT({startPosition, movePosition}, out, 1);
        out << std::to_string(bot->getRace()) << ",";
        out << std::to_string(bot->getClass()) << ",";
        float subLevel = ai->GetLevelFloat();
        out << subLevel << ",";
        out << 0;

        sPlayerbotAIConfig.log("bot_movement.csv", out.str().c_str());
    }

    if (!react)
    {
        if (totalDistance > maxDist)
        {
            WaitForReach(startPosition.distance(movePosition) - 10.0f);
        }
        else
        {
            WaitForReach(startPosition.distance(movePosition));
        }
    }

    if (!isVehicle)
    {
        bot->HandleEmoteState(0);
        if (!bot->IsStandState())
            bot->SetStandState(UNIT_STAND_STATE_STAND);

        if (bot->IsNonMeleeSpellCasted(true, false, true))
        {
            ai->InterruptSpell(false);
        }
    }

    MotionMaster& mm = *mover->GetMotionMaster();

    /* Why do we do this?
    if (lastMove.lastMoveShort.distance(movePosition) < minDist)
    {
        bot->StopMoving();
        mm.Clear();
    }
    */

    // Clean movement if not already moving the same way.
    if (mm.GetCurrent()->GetMovementGeneratorType() != POINT_MOTION_TYPE || movePosition.fDist(lastMove.lastMoveShort) > 5.0f)
    {
        if (mover == bot)
            ai->StopMoving();
        else if (mover)
            mover->InterruptMoving(true);
    }

    if (totalDistance > maxDist && !detailedMove && !ai->HasPlayerNearby(movePosition)) //Why walk if you can fly?
    {
        time_t now = time(0);

        lastMove.nextTeleport = now + (time_t)MoveDelay(startPosition.distance(movePosition));

        return bot->TeleportTo(movePosition.getMapId(), movePosition.getX(), movePosition.getY(), movePosition.getZ(), startPosition.getAngleTo(movePosition));
    }

    // walk if master walks and is close
    bool masterWalking = false;
    Unit* master = ai->GetMaster();
    if (master && sServerFacade.IsFriendlyTo(bot, master))
    {
        if (master->m_movementInfo.HasMovementFlag(MOVEFLAG_WALK_MODE) && sServerFacade.GetDistance2d(bot, master) < 20.0f
            && ai->GetState() != BotState::BOT_STATE_COMBAT)
            masterWalking = true;
    }

    // Prevent moving if requested to move into a hazard
    if (IsHazardNearPosition(movePosition))
    {
        if (!react)
        {
            SetDuration(sPlayerbotAIConfig.reactDelay);
        }

        return false;
    }

#ifdef MANGOSBOT_ZERO
        // See note above: map the bot's walk/run + generatePath intent onto Tortoise's
        // MoveOptions instead of mis-passing generatePath as the velocity (1.0 yd/s crawl).
        {
            uint32 moveOptions = masterWalking ? MOVE_WALK_MODE : MOVE_RUN_MODE;
            if (generatePath)
                moveOptions |= MOVE_PATHFINDING;
            mm.MovePoint(movePosition.getMapId(), movePosition.getX(), movePosition.getY(), movePosition.getZ(), moveOptions);
        }
#else
    if (!bot->IsFreeFlying())
    {
        // water transition
        if (bot->HasMovementFlag(MOVEFLAG_SWIMMING) && startPosition.isInWater() && !startPosition.isUnderWater() && !movePosition.isInWater())
            generatePath = true;

        mm.MovePoint(movePosition.getMapId(), movePosition.getX(), movePosition.getY(), movePosition.getZ(), masterWalking ? FORCED_MOVEMENT_WALK : FORCED_MOVEMENT_RUN, generatePath);
    }
    else
    {
        bool needFly = false;
        bool needLand = false;
        bool isFly = bot->IsFlying();
        bool isFar = false;

        // if bot is on flying mount, fly up or down depending on distance to target
        if (totalDistance > maxDist && isWalking)
        {
            isFar = true;
            needFly = true;
            // only use in clear LOS betweek points
            Position pos = bot->GetPosition();
#ifdef MANGOSBOT_TWO
            if (!bot->GetMap()->IsInLineOfSight(pos.x, pos.y, pos.z + 100.f, movePosition.getX(), movePosition.getY(), movePosition.getZ() + 100.f, bot->GetPhaseMask(), true))
#else
            if (!bot->GetMap()->IsInLineOfSight(pos.x, pos.y, pos.z + 100.f, movePosition.getX(), movePosition.getY(), movePosition.getZ() + 100.f, true))
#endif
                needFly = false;

            if (const TerrainInfo* terrain = bot->GetTerrain())
            {
                if (needFly)
                {
                    // get ground level data at next waypoint
                    float height = terrain->GetHeightStatic(movePosition.getX(), movePosition.getY(), movePosition.getZ());
                    float ground = terrain->GetWaterOrGroundLevel(movePosition.getX(), movePosition.getY(), movePosition.getZ(), height);

                    float botheight = terrain->GetHeightStatic(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
                    float botground = terrain->GetWaterOrGroundLevel(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), botheight);

                    // fly up if destination is far
                    if (totalDistance > maxDist && ground <= movePosition.getZ()) // check if ground level is not higher than path (tunnels)
                    {
                        movePosition.setZ(std::min(std::max(ground, botground) + 100.0f, std::max(movePosition.getZ() + 10.0f, bot->GetPositionZ() + 10.0f)));
                    }
                    else
                    {
                        movePosition.setZ(std::max(std::max(ground, botground), bot->GetPositionZ() - 10.0f));
                    }
                }
            }
        }

        if (!isFar && !isFly && originalZ > bot->GetPositionZ() && (originalZ - bot->GetPositionZ()) > 5.0f)
            needFly = true;

        if (needFly && !isFly)
        {
            WorldPacket data(SMSG_SPLINE_MOVE_SET_FLYING, 9);
            data << bot->GetPackGUID();
            bot->SendMessageToSet(data, true);

            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING2);
#endif
            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_LEVITATING);
        }

        if (!isFar && isFly)
        {
            if (const TerrainInfo* terrain = bot->GetTerrain())
            {
                float height = terrain->GetHeightStatic(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
                float ground = terrain->GetWaterOrGroundLevel(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), height);
                if (bot->GetPositionZ() > originalZ && (bot->GetPositionZ() - originalZ < 5.0f) && (fabs(originalZ - ground) < 5.0f))
                    needLand = true;
            }
            if (needLand)
            {
                WorldPacket data(SMSG_SPLINE_MOVE_UNSET_FLYING, 9);
                data << bot->GetPackGUID();
                bot->SendMessageToSet(data, true);

                if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
                if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING2);
#endif
                if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_LEVITATING);
            }
        }
        mm.MovePoint(movePosition.getMapId(), Position(movePosition.getX(), movePosition.getY(), movePosition.getZ(), 0.f), bot->IsFlying() ? FORCED_MOVEMENT_FLIGHT : FORCED_MOVEMENT_RUN, bot->IsFlying() ? bot->GetSpeed(MOVE_FLIGHT) : 0.f, bot->IsFlying());
    }
#endif

    lastMove.lastMoveShort = movePosition;

    if (!idle)
        ClearIdleState();

    return true;
}


bool MovementAction::MoveTo(Unit* target, float distance)
{
    if (!target || !target->IsInWorld())
    {
        //ai->TellError("Seems I am stuck");
        return false;
    }

    float bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();
    float tx = target->GetPositionX(), ty = target->GetPositionY(), tz = target->GetPositionZ();

    if (sServerFacade.IsHostileTo(bot, target))
    {
        Stance* stance = AI_VALUE(Stance*, "stance");
        WorldLocation loc = stance->GetLocation();
        if (Formation::IsNullLocation(loc) || loc.mapid == -1)
        {
            //ai->TellError("Nowhere to move");
            return false;
        }

        tx = loc.coord_x;
        ty = loc.coord_y;
        tz = loc.coord_z;
    }

    float distanceToTarget = sServerFacade.GetDistance2d(bot, tx, ty);
    if (sServerFacade.IsDistanceGreaterThan(distanceToTarget, sPlayerbotAIConfig.targetPosRecalcDistance))
    {
        /*
        float angle = bot->GetAngle(tx, ty);
        float needToGo = distanceToTarget - distance;

        float maxDistance = ai->GetRange("spell");
        if (needToGo > 0 && needToGo > maxDistance)
            needToGo = maxDistance;
        else if (needToGo < 0 && needToGo < -maxDistance)
            needToGo = -maxDistance;

        float dx = cos(angle) * needToGo + bx;
        float dy = sin(angle) * needToGo + by;
        float dz = bz + (tz - bz) * needToGo / distanceToTarget;
        */

        float dx = tx;
        float dy = ty;
        float dz = tz;
        return MoveTo(target->GetMapId(), dx, dy, dz);
    }

    return true;
}

float MovementAction::GetFollowAngle()
{
    Player* master = GetMaster();
    Group* group = master ? master->GetGroup() : bot->GetGroup();
    if (!group || group->GetMembersCount() == 1)
        return 0.0f;

    int index = 1;
    for (GroupReference *ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        if( ref->getSource() == master)
            continue;

        if( ref->getSource() == bot)
            return 2 * M_PI / (group->GetMembersCount() -1) * index;

        index++;
    }
    return 0;
}

bool MovementAction::IsMovingAllowed(Unit* target)
{
    if (!target)
        return false;

    if (bot->GetMapId() != target->GetMapId())
        return false;

    float distance = sServerFacade.GetDistance2d(bot, target);
    if (!bot->InBattleGround() && distance > sPlayerbotAIConfig.reactDistance)
        return false;

    return ai->CanMove();
}

bool MovementAction::IsMovingAllowed(uint32 mapId, float x, float y, float z)
{
    float distance = bot->GetDistance(x, y, z);
    if (!bot->InBattleGround() && distance > sPlayerbotAIConfig.reactDistance)
        return false;

    return ai->CanMove();
}

bool MovementAction::Follow(Unit* target, float distance)
{
    if (!distance)
        distance = ai->GetRange("follow");
    return Follow(target, distance, GetFollowAngle());
}

void MovementAction::UpdateMovementState()
{
    if (bot->IsInWater() || sServerFacade.IsUnderwater(bot))
    {
		bot->m_movementInfo.AddMovementFlag(MOVEFLAG_SWIMMING);
        bot->UpdateSpeed(MOVE_SWIM, true);
    }
    else
    {
		bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_SWIMMING);
        bot->UpdateSpeed(MOVE_SWIM, true);
    }

#ifndef MANGOSBOT_ZERO
    if (bot->IsFlying())
        bot->UpdateSpeed(MOVE_FLIGHT, true);
#endif
}

bool MovementAction::CanFollow()
{
    // Ghost movement belongs to corpse/graveyard recovery, never party follow.
    return bot->IsAlive() && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST);
}

bool MovementAction::Follow(Unit* target, float distance, float angle)
{
    if (!CanFollow())
        return false;

    auto traceExit = [&](char const* step)
    {
        // The MoveTo2 event records the resolved goal map when Follow routes.
        TraceDeeprunExitDecision(bot, step, this);
    };
    traceExit("follow_enter");
    if (!ai->IsSafe(target))
    {
        traceExit("follow_moveto_other_context");
        return MoveTo2(target);
    }

    MotionMaster &mm = *bot->GetMotionMaster();

    distance = distance <= target->GetObjectBoundingRadius() ? 0 : distance - target->GetObjectBoundingRadius();

    UpdateMovementState();

    if (FollowOnTransport(target))
    {
        traceExit("follow_handled_on_transport");
        return true;
    }

    WorldPosition botPos(bot);
    WorldPosition tarPos(target);

    //Move to target corpse if alive.
    if (!target->IsAlive() && bot->IsAlive() && target->GetObjectGuid().IsPlayer())
    {
        Player* pTarget = (Player*)target;

        Corpse* corpse = pTarget->GetCorpse();

        if (corpse)
        {
            WorldPosition cPos(corpse);

            if(botPos.fDist(cPos) > sPlayerbotAIConfig.spellDistance)
            {
                traceExit("follow_moveto_corpse");
                return MoveTo(cPos.getMapId(),cPos.getX(),cPos.getY(), cPos.getZ());
            }
            traceExit("follow_near_corpse");
            return false;
        }
    }

    float tDist = botPos.fDist(tarPos);

    if (tDist > sPlayerbotAIConfig.sightDistance || (target->IsFlying() && !bot->IsFreeFlying()) || target->IsTaxiFlying())
    {
        if (target->GetObjectGuid().IsPlayer())
        {
            Player* player = (Player*)target;

            if (ai->IsSafe(player))
            {
                if (GetBotAI(player)) //Try to move to where the bot is going if it is closer and in the same direction.
                {
                    WorldPosition longMove = PAI_VALUE(WorldPosition, "last long move");

                    // STALL_UNIQUE_REWARD_20261123: only a path end that is not
                    // reached yet and lies nearer the leader (FollowLeaderPath.h).
                    if (longMove && longMove.getMapId() == bot->GetMapId() &&
                        follow_leader_path::UseLeaderPathEnd(botPos.fDist(longMove), longMove.fDist(tarPos), tDist, ai->GetRange("follow")))
                    {
                        traceExit("follow_moveto_leader_path");
                        return MoveTo(longMove.getMapId(), longMove.getX(), longMove.getY(), longMove.getZ());
                    }
                }
            }

            if (player->IsTaxiFlying()) //Move to where the player is flying to.
            {
                const Taxi::Map tMap = player->GetTaxiPathSpline();
                if (!tMap.empty())
                {
                    auto tEnd = tMap.back();

                    if (tEnd)
                    {
                        traceExit("follow_moveto_taxi_end");
                        return MoveTo(tEnd->mapid, tEnd->x, tEnd->y, tEnd->z);
                    }
                }
            }
        }
        if (!target->IsTaxiFlying()/* || bot->GetTransport()*/)
        {
            traceExit("follow_moveto_target");
            return MoveTo(target, ai->GetRange("follow"));
        }
    }

    // Handle water transition
    {
        bool targetInWater = (tarPos.isInWater() || tarPos.isUnderWater()) && !botPos.isInWater() && !botPos.isUnderWater();
        bool selfInWater = (botPos.isInWater() || botPos.isUnderWater()) && !tarPos.isInWater() && !tarPos.isUnderWater();
        bool targetOnSurface = botPos.isUnderWater() && tarPos.isInWater() && !tarPos.isUnderWater();
        bool selfOnSurface = tarPos.isUnderWater() && botPos.isInWater() && !botPos.isUnderWater();
        if ((targetInWater || selfInWater || targetOnSurface || selfOnSurface) && !(tarPos.isUnderWater() && botPos.isUnderWater()))
        {
            // in or out of water
            WorldPosition moveToPos = (targetInWater || selfOnSurface) ? tarPos : botPos;
            Unit* targetToCheck = (targetInWater || selfOnSurface) ? target : bot;
            if (const TerrainInfo* terrain = moveToPos.getTerrain())
            {
                float bottom = terrain->GetHeightStatic(moveToPos.getX(), moveToPos.getY(), moveToPos.getZ());
                float waterLevel = terrain->GetWaterOrGroundLevel(moveToPos.getX(), moveToPos.getY(), moveToPos.getZ(), &bottom, true);
                bool canSwimToTarget = selfOnSurface && botPos.IsInLineOfSight(tarPos);
                moveToPos.setZ(waterLevel);
                if (waterLevel > -200000.0f && waterLevel > bottom)
                {
                    PathFinder pathfinder(bot);
                    //Use standard pathfinder to find a route.
                    WorldPosition prevPoint = botPos;
                    pathfinder.calculate(moveToPos.getVector3(), tarPos.getVector3());
                    Movement::PointsArray const& pathPoints = pathfinder.getPath();
                    if (pathPoints.size() >= 2)
                    {
                        for (uint32 i = 1; i < pathPoints.size() - 1; i++)
                        {
                            WorldPosition pathPoint(bot->GetMapId(), pathPoints[i].x, pathPoints[i].y, pathPoints[i].z);
                            if (selfInWater)
                            {
                                if (pathPoint.isInWater())
                                {
                                    prevPoint = pathPoint;
                                    continue;
                                }
                                if (!MoveTo(prevPoint))
                                {
                                    return MoveTo(pathPoint);
                                }
                                return true;
                            }
                        }
                    }
                    moveToPos = tarPos;
                    return MoveTo(moveToPos);
                }
            }
        }
    }

    bot->HandleEmoteState(0);
    if (!bot->IsStandState())
        bot->SetStandState(UNIT_STAND_STATE_STAND);

    if (bot->IsNonMeleeSpellCasted(true))
    {
        bot->CastStop();
        ai->InterruptSpell();
    }

    AI_VALUE(LastMovement&, "last movement").Set(target);
    ClearIdleState();

#ifndef MANGOSBOT_ZERO
    if (bot->IsFreeFlying())
    {
        if (!bot->IsFlying() && target->IsFlying())
        {
            //Take off
            WorldPacket data(SMSG_SPLINE_MOVE_SET_FLYING, 9);
            data << bot->GetPackGUID();
            bot->SendMessageToSet(data, true);

            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FLYING2);
#endif
            if (!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
                bot->m_movementInfo.AddMovementFlag(MOVEFLAG_LEVITATING);
        }

        if (bot->IsFlying() && !target->IsFlying())
        {
            //Land
            bool needLand = false;

            if (const TerrainInfo* terrain = bot->GetTerrain())
            {
                float height = terrain->GetHeightStatic(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
                float ground = terrain->GetWaterOrGroundLevel(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), height);
                if (bot->GetPositionZ() < ground + 5.0f)
                    needLand = true;
            }
            if (needLand)
            {
                WorldPacket data(SMSG_SPLINE_MOVE_UNSET_FLYING, 9);
                data << bot->GetPackGUID();
                bot->SendMessageToSet(data, true);

                if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING);
#ifdef MANGOSBOT_ONE
                if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FLYING2))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FLYING2);
#endif
                if (bot->m_movementInfo.HasMovementFlag(MOVEFLAG_LEVITATING))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_LEVITATING);

                if(!bot->m_movementInfo.HasMovementFlag(MOVEFLAG_FALLING))
                    bot->m_movementInfo.RemoveMovementFlag(MOVEFLAG_FALLING);
            }
        }
    }
#endif

    // Find jump shortcut
    if (ai->HasStrategy("follow jump", BotState::BOT_STATE_NON_COMBAT) && ai->AllowActivity())
    {
        WorldPosition botPos(bot);
        if (!botPos.isInWater())
        {
            bool tryJump = ai->DoSpecificAction("jump::follow", Event(), true);
            if (tryJump)
            {
                traceExit("follow_jump");
                return true;
            }
        }
    }

    if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE)
    {
        Unit* currentTarget = sServerFacade.GetChaseTarget(bot);
        if (currentTarget && currentTarget->GetObjectGuid() == target->GetObjectGuid() && sServerFacade.GetChaseAngle(bot) == angle && sServerFacade.GetChaseOffset(bot) == distance)
        {
            traceExit("follow_existing_generator");
            return false;
        }
    }

    if (RavMoveTrace(bot))
    {
        WorldPosition const live(bot);
        WorldPosition const tar(target);

        Log::Instance().out(LOG_BOT_DIAG,
            "[RAVMOVE] phase=dispatch kind=MoveFollow "
            "start=%.2f,%.2f,%.2f@%u "
            "target=%.2f,%.2f,%.2f@%u target_guid=%u "
            "distance=%.1f angle=%.3f "
            "wall_start=%.1f wall_target=%.1f",
            live.getX(), live.getY(), live.getZ(), live.getMapId(),
            tar.getX(), tar.getY(), tar.getZ(), tar.getMapId(),
            target->GetObjectGuid().GetCounter(),
            distance, angle,
            RavWallDistance2d(live), RavWallDistance2d(tar));
    }

    mm.MoveFollow(target, distance, angle, true, sPlayerbotAIConfig.boostFollow);
    traceExit("follow_native_generator");
    return true;
}

WorldPosition CalculatePerpendicularPoint(const WorldPosition& A, const WorldPosition& B, float offset, bool left = true)
{
    WorldPosition direction = (B - A);
    if (direction)
        direction = direction/direction.size();

    WorldPosition perpendicularDirection(0,-direction.getY(), direction.getX(), direction.getZ());

    if (!left)
    {
        perpendicularDirection.setX(-perpendicularDirection.getX());
        perpendicularDirection.setY(-perpendicularDirection.getY());
    }

    return B + (perpendicularDirection * offset);
}

bool MovementAction::ChaseTo(WorldObject* obj, float distance, float angle)
{
    if (!ai->CanMove())
    {
        return false;
    }

    // Aboard a boat/zeppelin: MoveChase and MovePath give a player no transport,
    // so their splines make MoveSplineInit::Launch remove the passenger.
    if (bot->GetTransport())
        return false;

    if (!ai->IsSafe(obj))
    {
        return false;
    }

#ifdef MANGOSBOT_TWO
    TransportInfo* transportInfo = bot->GetTransportInfo();
    if (transportInfo && transportInfo->IsOnVehicle())
    {
        Unit* vehicle = (Unit*)transportInfo->GetTransport();
        VehicleSeatEntry const* seat = vehicle->GetVehicleInfo()->GetSeatEntry(transportInfo->GetTransportSeat());
        if (!seat || !seat->HasFlag(SEAT_FLAG_CAN_CONTROL))
            return false;

        //vehicle->GetMotionMaster()->Clear();
        return MoveNear(obj, 30.0f);
        //vehicle->GetMotionMaster()->MoveChase((Unit*)obj, 30.0f, angle);
        //return true;
    }
#endif

    if (ai->HasStrategy("behind", BotState::BOT_STATE_COMBAT))
        angle = GetFollowAngle() / 3 + obj->GetOrientation() + M_PI;

    UpdateMovementState();

    bot->HandleEmoteState(0);
    if (!bot->IsStandState())
        bot->SetStandState(UNIT_STAND_STATE_STAND);

#ifndef MANGOSBOT_ZERO
    if (bot->InArena())
        return MoveNear(obj, std::max(ATTACK_DISTANCE, distance));
#endif

    // Calculate the chase position
    const WorldPosition botPosition(bot);
    const WorldPosition targetPosition(obj);
    const Vector3 botPoint = botPosition.getVector3();
    const Vector3 targetPoint = targetPosition.getVector3();

    const float distanceToTarget = botPosition.distance(targetPosition);

    // FAKE_COMBAT_FIX_20261101: progress of this chase (organic TESTBOTs).
    bool const chaseStalled = fake_combat_fix::NoteChase(ai, bot, obj, distanceToTarget);

    if (distanceToTarget > sPlayerbotAIConfig.sightDistance)
        return MoveTo(targetPosition.getMapId(), targetPosition.getX(), targetPosition.getY(), targetPosition.getZ());

    const Vector3 directionToTarget = (targetPoint - botPoint).directionOrZero();
    const Vector3 endPoint = botPoint + (directionToTarget * std::min(distance, distanceToTarget));
    WorldPosition endPosition(obj->GetMapId(), endPoint.x, endPoint.y, endPoint.z);
    endPosition.setZ(endPosition.getHeight());

    // Check if the end position is inside a hazard
    HazardPosition hazardPosition;
    if (IsHazardNearPosition(endPosition, &hazardPosition))
    {
        // Try to generate a nearby position outside the hazard
        const Vector3 hazardPoint = hazardPosition.first.getVector3();
        const float hazardRangeOffset = hazardPosition.second * 1.5f;

        // Generate point translated to the left
        Vector3 possibleEndPoint = CalculatePerpendicularPoint(endPoint, hazardPoint, hazardRangeOffset, true).getVector3();

        // Check if point is valid
        WorldPosition possibleEndPosition(bot->GetMapId(), possibleEndPoint.x, possibleEndPoint.y, possibleEndPoint.z);
        if (IsValidPosition(possibleEndPosition, botPosition))
        {
            endPosition.coord_x = possibleEndPoint.x;
            endPosition.coord_y = possibleEndPoint.y;
            endPosition.coord_z = possibleEndPoint.z;
        }
        else
        {
            // Generate point translated to the right
            possibleEndPoint = CalculatePerpendicularPoint(endPoint, hazardPoint, hazardRangeOffset, false).getVector3();

            endPosition.coord_x = possibleEndPoint.x;
            endPosition.coord_y = possibleEndPoint.y;
            endPosition.coord_z = possibleEndPoint.z;
        }
    }

    MotionMaster& mm = *bot->GetMotionMaster();

    // Prevent moving if requested to move into a hazard
    if (IsValidPosition(endPosition, botPosition))
    {
        std::vector<WorldPosition> path = botPosition.getPathTo(endPosition,bot);
        if (GeneratePathAvoidingHazards(path))
        {
            float distance = botPosition.getPathLength(path);

            if (RavMoveTrace(bot))
            {
                Log::Instance().out(LOG_BOT_DIAG,
                    "[RAVMOVE] phase=dispatch kind=ChaseMovePath "
                    "start=%.2f,%.2f,%.2f@%u "
                    "target=%.2f,%.2f,%.2f@%u target_guid=%u "
                    "end=%.2f,%.2f,%.2f@%u points=%u "
                    "wall_start=%.1f wall_end=%.1f",
                    botPosition.getX(), botPosition.getY(), botPosition.getZ(), botPosition.getMapId(),
                    targetPosition.getX(), targetPosition.getY(), targetPosition.getZ(), targetPosition.getMapId(),
                    obj->GetObjectGuid().GetCounter(),
                    endPosition.getX(), endPosition.getY(), endPosition.getZ(), endPosition.getMapId(),
                    uint32(path.size()),
                    RavWallDistance2d(botPosition), RavWallDistance2d(endPosition));
            }

            mm.Clear(false, true);

            std::vector<G3D::Vector3> pointsArray = WorldPosition().toPointsArray(path);
#ifndef MANGOSBOT_TWO
            mm.MovePath(pointsArray, FORCED_MOVEMENT_RUN, false, false);
#else
            mm.MovePath(pointsArray, FORCED_MOVEMENT_RUN, false);
#endif
            WaitForReach(distance);
            return true;
        }
    }

    // FAKE_COMBAT_FIX_20261101: the own path above failed and the chase made
    // no progress for CHASE_STALL_SECONDS. Invalid path = the core finder
    // returns PATHFIND_NOPATH, or PATHFIND_INCOMPLETE whose reachable end is
    // neither within reach of the target nor closer to it than the bot is now.
    // Not invalid: a moving target, a normal or swim/flight (NOT_USING_PATH)
    // path, a short stall. Then the target is ignored for this bot for a while
    // and reach fails instead of re-issuing a MoveChase that does not move.
    if (chaseStalled && obj->IsUnit() && !bot->IsInWater() && !bot->IsFlying())
    {
        PathFinder corePath(bot);
        corePath.calculate(targetPoint.x, targetPoint.y, targetPoint.z, false);
        uint32 const pathType = corePath.getPathType();
        bool invalidPath = false;
        if (!(pathType & PATHFIND_NOT_USING_PATH))
        {
            if (pathType & PATHFIND_NOPATH)
                invalidPath = true;
            else if (pathType & PATHFIND_INCOMPLETE)
            {
                Vector3 const reachable = corePath.getActualEndPosition();
                float const endToTarget = (targetPoint - reachable).length();
                invalidPath = endToTarget > std::max(distance, ATTACK_DISTANCE) + 2.0f &&
                    endToTarget >= distanceToTarget - fake_combat_fix::CHASE_PROGRESS_YARDS;
            }
        }

        if (invalidPath)
        {
            fake_combat_fix::MarkIgnored(ai, bot, (Unit*)obj);
            fake_combat_fix::ResetChase(ai);
            // LOW_ACTIVITY_FIX_20261104: an unreachable chase is a failed move for
            // the NavUnstuck streak too, so an off-mesh (NoPoly) bot that only
            // keeps picking unreachable combat targets can reach the rescue.
            NavUnstuck::NoteMove(ai, false);
            if (!sServerFacade.IsInCombat(bot) && mm.GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
            {
                mm.Clear(false, true);
                bot->StopMoving();
                // MOTIONMASTER_CRASH_FIX_20261101: Clear(false, true) also pops the idle
                // generator; an empty stack asserts in MotionMaster::UpdateMotion. Push it back.
                mm.MoveIdle();
            }
            return false;
        }
    }

    if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
    {
        if (!bot->IsStopped() &&
            sServerFacade.GetChaseTarget(bot) == obj && 
            sServerFacade.GetChaseOffset(bot) == distance)
        {
            bot->SetTarget(obj); //Needed to keep chase going in combat.
            bot->Attack((Unit*)obj, false); //Needed to keep chase going in combat.
            return true;
        }
    }

    // charge
    if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == EFFECT_MOTION_TYPE && !bot->IsStopped())
    {
        return false;
    }

    if (!ai->IsSafe(obj)) return false;

    // Find jump shortcut
    if (ai->HasStrategy("follow chase", BotState::BOT_STATE_NON_COMBAT) && ai->AllowActivity())
    {
        bool tryJump = ai->DoSpecificAction("jump::chase", Event(), true);
        if (tryJump)
            return true;
    }

    if (!endPosition.isValid()) return false;
    if (angle > 20) angle = 0;

    bot->SetTarget(obj); //Needed to keep chase going in combat.
    bot->Attack((Unit*)obj, false); //Needed to keep chase going in combat.

    if (RavMoveTrace(bot))
    {
        WorldPosition const live(bot);
        WorldPosition const tar(obj);

        Log::Instance().out(LOG_BOT_DIAG,
            "[RAVMOVE] phase=dispatch kind=MoveChase "
            "start=%.2f,%.2f,%.2f@%u "
            "target=%.2f,%.2f,%.2f@%u target_guid=%u "
            "distance=%.1f angle=%.3f "
            "wall_start=%.1f wall_target=%.1f",
            live.getX(), live.getY(), live.getZ(), live.getMapId(),
            tar.getX(), tar.getY(), tar.getZ(), tar.getMapId(),
            obj->GetObjectGuid().GetCounter(),
            distance, angle,
            RavWallDistance2d(live), RavWallDistance2d(tar));
    }

    mm.MoveChase((Unit*)obj, distance, angle);
    float dist = sServerFacade.GetDistance2d(bot, obj);
    float distDiff = dist > distance ? dist - distance : 0.f;
    WaitForReach(distDiff);

    return true;
}

float MovementAction::MoveDelay(float distance)
{
    return distance / bot->GetSpeed(MOVE_RUN);
}

bool MovementAction::FollowOnTransport(Unit* target)
{
    // Bot and target ride the same transport: nothing to follow. MoveFollow
    // gives a player no transport (TargetedMovementGenerator), so every spline
    // it launches would make MoveSplineInit::Launch remove the passenger. Also
    // drop a FOLLOW generator that is already running from before boarding.
    if (bot->GetTransport() && bot->GetTransport() == target->GetTransport())
    {
        if (bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE)
            bot->GetMotionMaster()->ClearType(FOLLOW_MOTION_TYPE);

        return true;
    }

    bool const onDifferentTransports = bot->m_movementInfo.t_guid != target->m_movementInfo.t_guid;
    if (onDifferentTransports && sServerFacade.IsDistanceLessOrEqualThan(sServerFacade.GetDistance2d(bot, target), sPlayerbotAIConfig.sightDistance))
    {
        // An autonomous bot aboard stays aboard: its recorded transport leg
        // disembarks it. Leaving here would drop it off a docked/moving vessel
        // because its (bot) leader stands on the dock or another transport.
        // Report the follow as handled, so Follow() does not start a
        // world-space MoveFollow that would detach it as well.
        if (bot->GetTransport() && bot->GetTransport() != target->GetTransport() && !ai->HasRealPlayerMaster())
            return true;

        // RNDBOT/TESTBOT without a real player master are never moved from
        // the dock onto a leader's transport, or between two transports, by
        // relocation. They board through their own transport leg (UseTransport)
        // and wait here meanwhile, like the aboard case above.
        if (!ai->HasRealPlayerMaster() && sRandomPlayerbotMgr.UsesNativeMovementOnly(bot))
            return true;

        ai->StopMoving();
        bool sendHeartbeat = false;

        if (GenericTransport* pMyTransport = bot->GetTransport())
        {
            sendHeartbeat = true;
            ElevLegDiagEvent(ai, bot, AI_VALUE(LastMovement&, "last movement"), "FollowOnTransport", "remove"); // TEMP ELEV_LEG_DIAG
            pMyTransport->RemovePassenger(bot);
            bot->Relocate(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
        }

        if (GenericTransport* pHisTransport = target->GetTransport())
        {
            sendHeartbeat = true;
            bot->Relocate(target->GetPositionX(), target->GetPositionY(), target->GetPositionZ());
            pHisTransport->AddPassenger(bot);
            ElevLegDiagEvent(ai, bot, AI_VALUE(LastMovement&, "last movement"), "FollowOnTransport", "add_without_leg"); // TEMP ELEV_LEG_DIAG
        }

        if (sendHeartbeat)
            bot->SendHeartBeat();

        return true;
    }

    return false;
}


void MovementAction::WaitForReach(float distance)
{
    float duration = 1000.0f * MoveDelay(distance) + sPlayerbotAIConfig.reactDelay;
    if (duration > sPlayerbotAIConfig.maxWaitForMove)
        duration = sPlayerbotAIConfig.maxWaitForMove;

    /*Unit* target = *ai->GetAiObjectContext()->GetValue<Unit*>("current target");
    Unit* player = *ai->GetAiObjectContext()->GetValue<Unit*>("enemy player target");
    if ((player || target) && duration > sPlayerbotAIConfig.globalCoolDown)
        duration = sPlayerbotAIConfig.globalCoolDown;*/

    if (duration < 0.0f)
        duration = 0.0f;

    SetDuration(duration);
}

void MovementAction::WaitForReach(const Movement::PointsArray& path)
{
    float distance = 0.0f;
    if(!path.empty())
    {
        const Vector3* previousPoint = &path[0]; 
        for (auto it = path.begin() + 1; it != path.end(); ++it)
        {
            const Vector3& pathPoint = (*it);
            distance += (*previousPoint - pathPoint).length();
            previousPoint = &pathPoint;
        }
    }

    WaitForReach(distance);
}

bool MovementAction::Flee(Unit *target)
{
    Player* master = GetMaster();
    if (!target)
        target = master;

    if (!target)
        return false;

    if (!sPlayerbotAIConfig.fleeingEnabled)
        return false;

    if (!ai->CanMove())
    {
        ai->TellError(GetMaster(), "I am stuck while fleeing");
        return false;
    }

    HostileReference* ref = sServerFacade.GetThreatManager(target).getCurrentVictim();
    const bool isTarget = ref && ref->getTarget() == bot;

    time_t lastFlee = AI_VALUE(LastMovement&, "last movement").lastFlee;
    time_t now = time(0);
    uint32 fleeDelay = urand(2, sPlayerbotAIConfig.returnDelay / 1000);

    // let hunter kite mob
    if (isTarget && bot->getClass() == CLASS_HUNTER)
    {
        fleeDelay = 1;
    }

    if (lastFlee && sServerFacade.isMoving(bot))
    {
        if ((now - lastFlee) <= fleeDelay)
        {
            return true;
        }
    }
    
    const bool isHealer = ai->IsHeal(bot);
    const bool isTank = ai->IsTank(bot);
    const bool isDps = !isHealer && !isTank;
    const bool isRanged = ai->IsRanged(bot);
    const bool needHealer = !isHealer && AI_VALUE2(uint8, "health", "self target") < 50;

    Unit* fleeTarget = nullptr;
    Group* group = bot->GetGroup();
    if (group)
    {
        Unit* spareTarget = nullptr;
        std::vector<Unit*> possibleTargets;
        const float minFleeDistance = 5.0f;
        const float maxFleeDistance = isTarget ? 40.0f : ai->GetRange("spell") * 1.5;
        const float minRangedTargetDistance = ai->GetRange("spell") / 2 + ai->GetRange("follow");

        for (GroupReference* gref = group->GetFirstMember(); gref; gref = gref->next())
        {
            Player* groupMember = gref->getSource();

            // Ignore group member if is not alive or on a different zone
            if (!groupMember || groupMember->IsBeingTeleported() || groupMember == bot || groupMember == master || !sServerFacade.IsAlive(groupMember) || bot->GetMapId() != groupMember->GetMapId())
                continue;

            // Don't flee to group member if too close or too far
            float const distanceToGroupMember = sServerFacade.GetDistance2d(bot, groupMember);
            if (distanceToGroupMember < minFleeDistance || distanceToGroupMember > maxFleeDistance)
                continue;

            if (PlayerbotAI* groupMemberBotAi = GetBotAI(groupMember))
            {
                // Ignore if the group member is affected by an aoe spell
                if (groupMemberBotAi->GetAiObjectContext()->GetValue<bool>("has area debuff", "self target")->Get())
                    continue;
            }

            // If the bot is currently being targeted
            if(isTarget)
            {
                // Try to flee to tank
                if (ai->IsTank(groupMember))
                {
                    float distanceToTank = sServerFacade.GetDistance2d(bot, groupMember);
                    float distanceToTarget = sServerFacade.GetDistance2d(bot, target);
                    if (distanceToTank > minFleeDistance && distanceToTank < maxFleeDistance)
                    {
                        possibleTargets.push_back(groupMember);
                    }
                }
            }
            else
            {
                // Try to flee to healers (group healers together or approach a healer if needed)
                if ((isHealer && ai->IsHeal(groupMember)) || needHealer)
                {
                    const float distanceToTarget = sServerFacade.GetDistance2d(groupMember, target);
                    if (distanceToTarget > minRangedTargetDistance && (needHealer || groupMember->IsWithinLOSInMap(target, true)))
                    {
                        possibleTargets.push_back(groupMember);
                    }
                }
                // Try to flee to ranged (group ranged together)
                else if (isRanged && ai->IsRanged(groupMember))
                {
                    const float distanceToTarget = sServerFacade.GetDistance2d(groupMember, target);
                    if (distanceToTarget > minRangedTargetDistance && distanceToTarget < ai->GetRange("spell") &&
                        groupMember->IsWithinLOSInMap(target, true))
                    {
                        possibleTargets.push_back(groupMember);
                    }
                }
            }
        }

        if (!possibleTargets.empty())
        {
            fleeTarget = possibleTargets[urand(0, possibleTargets.size() - 1)];
        }
        else
        {
            // If nothing was found, let's try the master
            if (master && sServerFacade.IsAlive(master) && master->IsWithinLOSInMap(target, true))
            {
                // Don't flee to group member if too close or too far
                float const distanceToMaster = sServerFacade.GetDistance2d(bot, master);
                if (distanceToMaster > minFleeDistance && distanceToMaster < maxFleeDistance)
                {
                    if(isRanged)
                    {
                        const float distanceToTarget = sServerFacade.GetDistance2d(master, target);
                        if (distanceToTarget > minRangedTargetDistance && distanceToTarget < ai->GetRange("spell"))
                        {
                            fleeTarget = master;
                        }
                    }
                    else
                    {
                        fleeTarget = master;
                    }
                }
            }
        }
    }

    bool succeeded = false;
    if (fleeTarget)
    {
        succeeded = MoveNear(fleeTarget);
    }

    if (!ai->HasRealPlayerMaster() && !ai->IsRealPlayer(target))
    {
        bool fullDistance = false;
        if (target->IsPlayer())
            fullDistance = true;
        if (WorldPosition(bot).isOverworld())
            fullDistance = true;

        float distance = fullDistance ? (ai->GetRange("flee") * 2) : ai->GetRange("flee");

        MotionMaster* mm = bot->GetMotionMaster();

        if (mm->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
        {
            // Penqle's ChaseMovementGenerator is templated; ServerFacade returns safe defaults.
            if (sServerFacade.GetChaseTarget(bot) == target && sServerFacade.GetChaseOffset(bot) == distance)
                return true;
        }

        mm->MoveChase(target, distance, WorldPosition(bot).getAngleTo(target));
        return true;
    }

    // Generate a position to flee
    if(!succeeded)
    {
        if (lastFlee && bot->GetGroup())
        {
            if (!lastFlee)
            {
                AI_VALUE(LastMovement&, "last movement").lastFlee = now;
            }
            else
            {
                if ((now - lastFlee) > fleeDelay)
                {
                    AI_VALUE(LastMovement&, "last movement").lastFlee = 0;
                }
                else
                {
                    succeeded = false;
                }
            }
        }
        bool fullDistance = false;
        if (target->IsPlayer())
            fullDistance = true;
        if (WorldPosition(bot).isOverworld())
            fullDistance = true;

        FleeManager manager(bot, fullDistance ? (ai->GetRange("flee") * 2) : ai->GetRange("flee"), bot->GetAngle(target) + M_PI);
        if (!manager.isUseful())
        {
            return false;
        }

        if (!urand(0, 50) && ai->HasStrategy("emote", BotState::BOT_STATE_NON_COMBAT))
        {
            std::vector<uint32> sounds;
            sounds.push_back(304); // guard
            sounds.push_back(306); // flee
            ai->PlayEmote(sounds[urand(0, sounds.size() - 1)]);
        }

        float rx, ry, rz;
        if (!manager.CalculateDestination(&rx, &ry, &rz))
        {
            ai->TellError(GetMaster(), "Nowhere to flee");
            return false;
        }

        if(MoveTo(target->GetMapId(), rx, ry, rz))
        {
            LastMovement& lm = AI_VALUE(LastMovement&, "last movement");
            // Count successive flee dispatches so FleeMultiplier can detect a flee loop and
            // hand priority back to spellcasting. A dispatch within the return window of the
            // previous one is "subsequent" (loop); otherwise it's a fresh flee episode.
            if (lm.lastFleeAttempt && (now - lm.lastFleeAttempt) <= (time_t)(sPlayerbotAIConfig.returnDelay / 1000))
                lm.fleeCount++;
            else
                lm.fleeCount = 1;
            lm.lastFleeAttempt = now;
            lm.lastFlee = time(0);
            succeeded = true;
        }
    }

    return succeeded;
}

void MovementAction::ClearIdleState()
{
    context->GetValue<time_t>("stay time")->Set(0);
    context->GetValue<ai::PositionMap&>("position")->Get()["random"].Reset();
}

bool MovementAction::IsValidPosition(const WorldPosition& position, const WorldPosition& visibleFromPosition)
{
    const WorldPosition botPosition(bot);
    return botPosition.canPathTo(position, bot) &&
           MaNGOS::IsValidMapCoord(position.getX(), position.getY(), position.getZ(), 0.0f) &&
           position.IsInLineOfSight(visibleFromPosition, bot->GetCollisionHeight()) &&
           !IsHazardNearPosition(position);
}

bool MovementAction::IsHazardNearPosition(const WorldPosition& position, HazardPosition* outHazard)
{
    AiObjectContext* context = GetBotAI(bot)->GetAiObjectContext();
    std::list<HazardPosition> hazards = AI_VALUE(std::list<HazardPosition>, "hazards");
    if (!hazards.empty())
    {
        for (const HazardPosition& hazard : hazards)
        {
            const WorldPosition& hazardPosition = hazard.first;
            const float hazardRange = hazard.second;
            const float distance = position.distance(hazardPosition);
            if (distance <= hazardRange)
            {
                if (outHazard)
                {
                    *outHazard = hazard;
                }

                return true;
            }
        }
    }

    return false;
}

bool MovementAction::GeneratePathAvoidingHazards(std::vector<WorldPosition>& movePath)
{
    std::list<HazardPosition> hazards = AI_VALUE(std::list<HazardPosition>, "hazards");
    if (hazards.empty())
        return false;

    std::vector<WorldPosition> collidingHazards;
    bool pathModified = false;

    // Start the iteration on the second point (the first and last points can't be modified)
    bool firstPoint = true;
    uint8 pointsInserted = 0;
    const uint8 maxPointsInserted = 20;
    WorldPosition previousPosition = movePath.front();
    for (uint32 i = 1; i < movePath.size() - 1; i++)
    {
        bool pointInserted = false;
        WorldPosition pathPoint = movePath[i];
        for (auto& [hazardPosition, hazardRange] : hazards)
        {
            const float hazardRangeOffset = hazardRange * 1.5f;

            // Check if the path point is inside a hazard
            {
                const float distanceToHazard = pathPoint.distance(hazardPosition);
                if (distanceToHazard <= hazardRange)
                {
                    collidingHazards.push_back(hazardPosition);

                    // Move the point out of the hazard range in perpendicular from previous point
                    // Generate point translated to the left
                    WorldPosition possiblePathPoint = CalculatePerpendicularPoint(previousPosition, hazardPosition, hazardRangeOffset, true);

                    // Check if point is valid
                    WorldPosition possiblePathPosition(bot->GetMapId(), possiblePathPoint.getX(), possiblePathPoint.getY(), possiblePathPoint.getZ());
                    if (IsValidPosition(possiblePathPosition, previousPosition))
                    {
                        pathModified = true;
                        pathPoint = possiblePathPoint;
                    }
                    else
                    {
                        // Generate point translated to the right
                        possiblePathPoint = CalculatePerpendicularPoint(previousPosition, hazardPosition, hazardRangeOffset, false);

                        // Check if point is valid
                        WorldPosition possiblePathPosition(bot->GetMapId(), possiblePathPoint.getX(), possiblePathPoint.getY(), possiblePathPoint.getZ());
                        if (IsValidPosition(possiblePathPosition, previousPosition))
                        {
                            pathModified = true;
                            pathPoint = possiblePathPoint;
                        }
                    }
                }
            }

            // Check if the line between the previous point and the current point goes through a hazard
            // Don't check for the line between the first point and second
            if (!firstPoint && (pointsInserted < maxPointsInserted))
            {
                WorldPosition directionFromPreviousPoint = (pathPoint - previousPosition);
                const float distanceToPreviousPoint = std::max(directionFromPreviousPoint.size(), 0.0001f);
                directionFromPreviousPoint = directionFromPreviousPoint / distanceToPreviousPoint;
                WorldPosition inBetweenPathPoint = previousPosition + (directionFromPreviousPoint * distanceToPreviousPoint * 0.5f);

                // Check if the point between path points is inside a hazard
                WorldPosition directionFromHazard = (inBetweenPathPoint - hazardPosition);
                const float distanceToHazard = std::max(directionFromHazard.size(), 0.0001f);
                if (distanceToHazard <= hazardRange)
                {
                    collidingHazards.push_back(hazardPosition);

                    // If so generate a new path point to go around it
                    inBetweenPathPoint = hazardPosition + ((directionFromHazard / distanceToHazard) * hazardRangeOffset);

                    // Check if the point is valid
                    WorldPosition inBetweenPathPosition(bot->GetMapId(), inBetweenPathPoint.getX(), inBetweenPathPoint.getY(), inBetweenPathPoint.getZ());
                    if (IsValidPosition(inBetweenPathPosition, previousPosition))
                    {
                        // Insert the new point to the path (before current point)
                        pathModified = true;
                        pointInserted = true;
                        movePath.insert(movePath.begin() + i, inBetweenPathPoint);
                        pointsInserted++;
                        continue;
                    }
                }
            }
        }

        if (pointInserted)
        {
            // Go back one step to validate the inserted point and move to next loop
            i--;
        }
        else
        {
            firstPoint = false;
            previousPosition.coord_x = pathPoint.getX();
            previousPosition.coord_y = pathPoint.getY();
            previousPosition.coord_z = pathPoint.getZ();
        }
    }

    if (pathModified && !movePath.empty())
    {
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_COMBAT))
        {
            for (auto& pathPoint : movePath)
            {
                bot->SummonCreature(1, pathPoint.getX(), pathPoint.getY(), pathPoint.getZ(), 0.0f, TEMPSPAWN_TIMED_DESPAWN, 5000.0f);
            }

            for (auto& hazards : collidingHazards)
            {
                bot->SummonCreature(15631, hazards.getX(), hazards.getY(), hazards.getZ(), 0.0f, TEMPSPAWN_TIMED_DESPAWN, 5000.0f);
            }
        }

        return true;
    }

    return false;
}

bool FleeAction::Execute(Event& event)
{
    return Flee(AI_VALUE(Unit*, "current target"));
}

bool FleeWithPetAction::Execute(Event& event)
{
    Pet* pet = bot->GetPet();
    if (pet)
    {
        UnitAI* creatureAI = ((Creature*)pet)->AI();
        if (creatureAI)
        {
            creatureAI->SetReactState(REACT_PASSIVE);
            pet->AttackStop();
        }
    }

    return Flee(AI_VALUE(Unit*, "current target"));
}

bool RunAwayAction::Execute(Event& event)
{
    return Flee(AI_VALUE(Unit*, "master target"));
}

bool MoveToLootAction::Execute(Event& event)
{
    LootObject loot = AI_VALUE(LootObject, "loot target");
    if (!loot.IsLootPossible(bot))
    {
        sLog.outDebug("[BOT LOOT] %s: MoveToLoot abort guid=%lu (IsLootPossible=false)",
            bot->GetName(), loot.guid.GetRawValue());
        if (ai->HasStrategy("debug loot", BotState::BOT_STATE_NON_COMBAT))
        {
            WorldObject* wo = loot.GetWorldObject(bot);

            if (!wo)
            {
                ai->TellPlayerNoFacing(GetMaster(), "Can not move to loot " + std::to_string(loot.guid) +  " because it no longer exists.");
            }
            else
            {
                ai->TellPlayerNoFacing(GetMaster(), "Can not move to loot " + ChatHelper::formatWorldobject(wo) + " because it is not possible to loot.");
            }
        }

        // STALE_LOOT_TARGET_GUARD_20261001
        // An impossible loot target must not keep "move to loot" alive forever.
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    WorldObject *wo = loot.GetWorldObject(bot);

    // The object may have disappeared between target selection and execution.
    if (!wo)
    {
        sLog.outDebug("[BOT LOOT] %s: clearing stale loot target guid=%lu (object missing)",
            bot->GetName(), loot.guid.GetRawValue());
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("debug loot", BotState::BOT_STATE_NON_COMBAT))
    {
        std::ostringstream out;
        out << "Moving to loot " << ChatHelper::formatWorldobject(wo);
        ai->TellPlayerNoFacing(GetMaster(), out);
    }

    bool los = sServerFacade.IsWithinLOSInMap(bot, wo);
    float dist = sServerFacade.GetDistance2d(bot, wo);

    // STALE_LOOT_TARGET_GUARD_20261001
    // "available loot" is already range-limited. Apply the same lifecycle
    // boundary to the separate persistent "loot target".
    if (dist > sPlayerbotAIConfig.lootDistance)
    {
        sLog.outDebug("[BOT LOOT] %s: clearing stale loot target guid=%lu dist=%.1f lootDistance=%.1f",
            bot->GetName(), loot.guid.GetRawValue(),
            dist, sPlayerbotAIConfig.lootDistance);
        RESET_AI_VALUE(LootObject, "loot target");
        return false;
    }

    // Quest chests/goobers only. A node the bot cannot close on must not stay
    // in the stack for LOOT_TARGET_TIMEOUT_SECONDS (120) and keep travel
    // yielded the whole time. A corpse has no game object here. Mining and
    // herbalism set skillId, so they never reach this.
    if (loot.skillId == SKILL_NONE)
    {
        if (GameObject* questGo = ai->GetGameObject(loot.guid))
        {
            if (LootObject::IsQuestGatherTarget(bot, questGo))
            {
                LootObjectStack* stack = AI_VALUE(LootObjectStack*, "available loot");
                if (stack->NoteQuestObjectApproach(loot.guid, dist, questGo->IsAtInteractDistance(bot)))
                {
                    RESET_AI_VALUE(LootObject, "loot target");
                    return false;
                }
            }
        }
    }

    // Loot-only fix (does not touch MoveNear() itself, GameObjects, or the no-LOS
    // MoveTo branch below): for a creature corpse whose bounding radius is large
    // relative to its combat reach, MoveNear's usual contact point
    // (boundingRadius + contactDistance from center) can land outside
    // GetMaxLootDistance(creature) -- the same 3D range OpenLootAction::DoLoot and
    // FarFromCurrentLootTrigger gate on. MoveNear never revisits a candidate it
    // already considers "close enough" by its own metric, so the bot parks
    // permanently just outside real loot range while the loot trigger keeps
    // re-selecting "move to loot" forever. Cap the desired final distance from the
    // object's center to whichever is smaller -- the normal contact point, or a
    // small margin inside GetMaxLootDistance -- then back that out into the raw
    // distance MoveNear adds its own boundingRadius to (can go negative; MoveNear's
    // candidate offset magnitude is |distance| regardless of sign, so this is safe
    // and unchanged from MoveNear's own logic).
    float approachDistance = sPlayerbotAIConfig.contactDistance;
    if (Creature* lootCreature = ai->GetCreature(loot.guid))
    {
        float boundingRadius = wo->GetObjectBoundingRadius();
        float desiredCenterDistance = std::min(boundingRadius + sPlayerbotAIConfig.contactDistance,
            bot->GetMaxLootDistance(lootCreature) - 0.5f);
        approachDistance = desiredCenterDistance - boundingRadius;
    }

    bool moved = los ? MoveNear(wo, approachDistance) : MoveTo(WorldPosition(wo));
    sLog.outDebug("[BOT LOOT] %s: MoveToLoot guid=%lu dist=%.1f los=%d via=%s result=%d",
        bot->GetName(), loot.guid.GetRawValue(), dist, los ? 1 : 0, los ? "MoveNear" : "MoveTo", moved ? 1 : 0);
    return moved;
}

bool MoveOutOfEnemyContactAction::Execute(Event& event)
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target)
        return false;

    return MoveTo(target, sPlayerbotAIConfig.contactDistance);
}

bool MoveOutOfEnemyContactAction::isUseful()
{
    return MovementAction::isUseful() && AI_VALUE2(bool, "inside target", "current target");
}

bool SetFacingTargetAction::Execute(Event& event)
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target)
        return false;

    if (bot->IsTaxiFlying())
        return true;

    sServerFacade.SetFacingTo(bot, target);
    //SetDuration(sPlayerbotAIConfig.globalCoolDown);
    return true;
}

bool SetFacingTargetAction::isUseful()
{
    return !AI_VALUE2(bool, "facing", "current target");
}

bool SetFacingTargetAction::isPossible()
{
    if (sServerFacade.IsFrozen(bot) || bot->IsPolymorphed() ||
        (sServerFacade.UnitIsDead(bot) && !bot->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST)) ||
        bot->IsBeingTeleported() ||
        bot->HasAuraType(SPELL_AURA_MOD_CONFUSE) || sServerFacade.IsCharmed(bot) ||
        bot->HasAuraType(SPELL_AURA_MOD_STUN) || bot->IsTaxiFlying() ||
        bot->hasUnitState(UNIT_STAT_CAN_NOT_REACT_OR_LOST_CONTROL))
        return false;

    return true;
}

bool SetBehindTargetAction::Execute(Event& event)
{
    Unit* target = AI_VALUE(Unit*, "current target");
    if (!target)
        return false;

    float angle = GetFollowAngle() / 3 + target->GetOrientation() + M_PI / 2.0f;

    float distance = bot->GetCombinedCombatReach(target, true) * 0.8f;
    float x = target->GetPositionX() + cos(target->GetOrientation()) * -1.0f * distance,
        y = target->GetPositionY() + sin(target->GetOrientation()) * -1.0f * distance,
        z = target->GetPositionZ();
    bot->UpdateGroundPositionZ(x, y, z);

    // prevent going into terrain
    float ox, oy, oz;
    target->GetPosition(ox, oy, oz);
#ifdef MANGOSBOT_TWO
    target->GetMap()->GetHitPosition(ox, oy, oz + bot->GetCollisionHeight(), x, y, z, bot->GetPhaseMask(), -0.5f);
#else
    target->GetMap()->GetHitPosition(ox, oy, oz + bot->GetCollisionHeight(), x, y, z, -0.5f);
#endif

    const bool isLos = target->IsWithinLOS(x, y, z + bot->GetCollisionHeight(), true);
    bool moved = MoveTo(bot->GetMapId(), x, y, z);
    if (!moved && !isLos)
    {
        distance = sPlayerbotAIConfig.contactDistance;
        x = target->GetPositionX() + cos(angle) * distance;
        y = target->GetPositionY() + sin(angle) * distance;
        z = target->GetPositionZ();
        bot->UpdateGroundPositionZ(x, y, z);
        moved = MoveTo(bot->GetMapId(), x, y, z);
    }

    return moved;
}

bool SetBehindTargetAction::isUseful()
{
    if(!MovementAction::isUseful())
        return false;

    Unit* target = AI_VALUE(Unit*, "current target");
    if (target && !bot->IsFacingTargetsBack(target))
    {
        // Don't move behind if the target is too far away
        const float distance = bot->GetDistance(target, false);
        return distance <= 15.0f;
    }

    return false;
}

bool SetBehindTargetAction::isPossible()
{
    if(MovementAction::isPossible())
    {
        // Check if the target is targeting the bot
        Unit* target = AI_VALUE(Unit*, "current target");
        if (target)
        {
            // If the target is a player
            Player* playerTarget = dynamic_cast<Player*>(target);
            if(playerTarget)
            {
                return bot->GetObjectGuid() != playerTarget->GetSelectionGuid();
            }
            // If the target is a NPC
            else 
            {
                return !(target->GetVictim() && (target->GetVictim()->GetObjectGuid() == bot->GetObjectGuid()));
            }
        }
    }

    return false;
}

bool MoveOutOfCollisionAction::Execute(Event& event)
{
    WorldPosition botPos(bot);
    float gx, gy, gz;
    gx = botPos.getX();
    gy = botPos.getY();
    gz = botPos.getZ();

    uint32 tries = 1;
    for (; tries < 10; ++tries)
    {
        gx = botPos.getX();
        gy = botPos.getY();
        gz = botPos.getZ();
#ifndef MANGOSBOT_TWO  
        if (bot->GetMap()->GetReachableRandomPointOnGround(gx, gy, gz, ai->GetRange("follow")))
#else
        if (bot->GetMap()->GetReachableRandomPointOnGround(bot->GetPhaseMask(), gx, gy, gz, ai->GetRange("follow")))
#endif
        {
            return MoveTo(bot->GetMapId(), gx, gy, gz);
        }
    }

    // old style
    float angle = M_PI * 2000 / (float)urand(1, 1000);
    float distance = ai->GetRange("follow");
    return MoveTo(bot->GetMapId(), bot->GetPositionX() + cos(angle) * distance, bot->GetPositionY() + sin(angle) * distance, bot->GetPositionZ());
}

bool MoveOutOfCollisionAction::isUseful()
{
    if(!MovementAction::isUseful())
        return false;

#ifdef MANGOSBOT_TWO
    // do not avoid collision on vehicle
    if (ai->IsInVehicle())
        return false;
#endif

    return AI_VALUE2(bool, "collision", "self target") && ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid> >("nearest friendly players")->Get().size() < 15 &&
        ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid> >("nearest non bot players")->Get().size() > 0;
}

bool MoveRandomAction::Execute(Event& event)
{
    //uint32 randnum = bot->GetGUIDLow();                            //Semi-random but fixed number for each bot.
    //uint32 cycle = floor(WorldTimer::getMSTime() / (1000*60));     //Semi-random number adds 1 each minute.

    //randnum = ((randnum + cycle) % 1000) + 1;

    uint32 randnum = urand(1, 2000);

    float angle = M_PI  * (float)randnum / 1000; //urand(1, 1000);
    float distance = urand(20,200);

    float const x = bot->GetPositionX() + cos(angle) * distance;
    float const y = bot->GetPositionY() + sin(angle) * distance;

    // START_ZONE_LOCK_20261018 (StartZoneLock.h): no random step out of the
    // start area for an organic bot below the lock level.
    if (uint8 const startZoneRace = TravelMgr::GetStartZoneLock(bot))
    {
        uint32 startZoneArea = 0;
        WorldPosition const dest(bot->GetMapId(), x, y, bot->GetPositionZ());
        if (!TravelMgr::IsInStartArea(startZoneRace, bot->getClass(), dest, &startZoneArea))
        {
            TravelMgr::LogStartZoneRefusal(bot->GetGUIDLow(), bot->GetName(), bot->GetLevel(), startZoneRace, "wander",
                nullptr, 0, 0, dest, startZoneArea);
            return false;
        }
    }

    return MoveTo(bot->GetMapId(), x, y, bot->GetPositionZ());
}

bool MoveRandomAction::isUseful()
{    
    return !ai->HasRealPlayerMaster() && ai->GetAiObjectContext()->GetValue<std::list<ObjectGuid> >("nearest friendly players")->Get().size() > urand(25, 100);
}

bool MoveToAction::Execute(Event& event)
{
    std::list<GuidPosition> guidList = AI_VALUE_SAFE(std::list<GuidPosition>, getQualifier());

    if (guidList.empty())
        return false;

    GuidPosition guid = guidList.front();

    return MoveTo(guid.getMapId(), guid.getX(), guid.getY(), guid.getZ());
}

bool JumpAction::isUseful()
{
    return bot->IsInWorld() && ai->HasPlayerNearby() && !ai->IsJumping();
}

// RANDOM_JUMP_LANDING_GUARD_20261015
// A random jump may only land where the bot can walk back from. Without this
// check a forward jump off a bridge or quay lands on navmesh that is not
// connected to anything (e.g. the Stormwind canal ledge below the gate at
// z~80, 15 yd under the walkway) and every later MoveTo fails there.
// Applies to autonomous "jump::random" only; commanded and follow jumps are
// unchanged.
namespace
{
    float const RANDOM_JUMP_IN_PLACE_DIST = 1.0f; // landing this close: no check
    float const RANDOM_JUMP_MAX_DROP = 5.0f;      // larger drop: refuse outright
    uint32 const RANDOM_JUMP_REJECT_LOG_MS = 60000;

    BoundedBotThrottle g_randomJumpRejectLog;

    void LogRandomJumpReject(Player* bot, char const* reason, WorldPosition const& src,
        WorldPosition const& landing, float drop, float dist)
    {
        sLog.outDetail("%s: Jump random fail: %s (drop %.1f, dist %.1f)", bot->GetName(), reason, drop, dist);

        if (!g_randomJumpRejectLog.Allow(bot->GetGUIDLow(), WorldTimer::getMSTime(), RANDOM_JUMP_REJECT_LOG_MS))
            return;

        Log::Instance().out(LOG_BOT_DIAG,
            "[JumpReject] bot=%s guid=%u reason=%s map=%u drop=%.1f dist=%.1f "
            "src=%.1f,%.1f,%.1f land=%.1f,%.1f,%.1f",
            bot->GetName(), bot->GetGUIDLow(), reason, src.getMapId(), drop, dist,
            src.getX(), src.getY(), src.getZ(), landing.getX(), landing.getY(), landing.getZ());
    }
}

bool JumpAction::Execute(ai::Event &event)
{
    // don't jump while casting without real player command
    if (!event.getOwner() && bot->IsNonMeleeSpellCasted(false, false, true))
        return false;

    std::string param = event.getParam();
    std::string qualify = getQualifier();
    std::string options = !param.empty() ? param : !qualify.empty() ? qualify : "";
    bool jumpInPlace = false;
    bool jumpBackward = false;
    bool showLanding = false;
    bool isRtsc = false;
    bool toPosition = false;

    // only show landing
    if (options.find("show") != std::string::npos && options.size() > 5)
    {
        options = options.substr(5);
        showLanding = true;
    }
    // to position
    if (options.find("position") != std::string::npos && options.size() > 9)
    {
        options = options.substr(9);
        toPosition = true;
    }
    // rtsc stuff
    if (options == "rtsc")
    {
        isRtsc = true;
    }
    // handle options
    if (options.empty() || options == "i" || options == "inplace")
    {
        jumpInPlace = true;
    }
    if (options == "r" || options == "random")
    {
        jumpInPlace = frand(0.0f, 1.0f) < sPlayerbotAIConfig.jumpInPlaceChance;
        jumpBackward = frand(0.0f, 1.0f) < sPlayerbotAIConfig.jumpBackwardChance;
        if (sServerFacade.isMoving(bot) || bot->IsMounted())
        {
            jumpInPlace = false;
        }
        if (jumpInPlace)
            jumpBackward = false;
    }
    if (options == "b" || options == "back")
    {
        jumpBackward = true;
        jumpInPlace = false;
    }
    if (options == "f" || options == "forward")
    {
        jumpInPlace = false;
        jumpBackward = false;
    }
    if (ai->HasStrategy("stay", ai->GetState()))
    {
        if (!jumpInPlace && !showLanding)
            return false;
    }

    // find jump position
    if (options == "tome" || options == "follow" || options == "chase" || isRtsc || toPosition)
    {
        if ((options == "tome" || options == "follow") && !CanFollow())
            return false;

        if (options == "follow" && !(ai->HasStrategy("follow", BotState::BOT_STATE_NON_COMBAT) || ai->HasStrategy("wander", BotState::BOT_STATE_NON_COMBAT)))
            return false;

        WorldPosition const src = WorldPosition(bot);
        WorldPosition dest = WorldPosition();
        WorldPosition jumpPoint = WorldPosition();
        WorldPosition possibleLanding = WorldPosition();
        float requiredSpeed = 0.f;
        float distanceTo = 30.f;
        float distanceFrom = 30.f;

        if (options == "tome")
        {
            if (!event.getOwner())
                return false;

            dest = WorldPosition(event.getOwner());
        }

        if (isRtsc)
        {
            WorldPosition spellPosition = AI_VALUE2(WorldPosition, "RTSC saved location", "jump");
            if(!spellPosition)
            {
                RESET_AI_VALUE2(WorldPosition, "RTSC saved location", "jump");
                RESET_AI_VALUE2(WorldPosition, "RTSC saved location", "jump point");
                ai->ChangeStrategy("-rtsc jump", BotState::BOT_STATE_NON_COMBAT);
                return false;
            }

            // already have point - movement handled by rtsc jump command
            WorldPosition jumpPosition = AI_VALUE2(WorldPosition, "RTSC saved location", "jump point");
            if (jumpPosition)
            {
                jumpPoint = jumpPosition;
                requiredSpeed = jumpPosition.getO();
                jumpPoint.orientation = dest.getO();
            }

            dest = spellPosition;
            distanceTo = sPlayerbotAIConfig.sightDistance;
            distanceFrom = 10.f;
        }

        if (options == "follow")
        {
            if (!ai->HasRealPlayerMaster())
                return false;

            Unit* followTarget = AI_VALUE(Unit*, "follow target");
            if (!followTarget || !ai->IsSafe(followTarget))
                return false;

            if ((bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE ||
            bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE) &&
            (bot->GetMotionMaster()->GetCurrent()->GetCurrentTarget() != followTarget ||
            /*bot->InBattleGround() ||*/
            bot->GetTransport()))
                return false;

            // do not try if very close
            Formation* formation = AI_VALUE(Formation*, "formation");
            if (formation)
            {
                WorldLocation loc = formation->GetLocation();
                if (!Formation::IsNullLocation(loc) && loc.mapid != -1)
                {
                    if (sServerFacade.GetDistance2d(bot, loc.coord_x, loc.coord_y) < ai->GetRange("follow") && fabs(src.getZ() - loc.coord_z) < ai->GetRange("follow"))
                        return false;
                }
            }

            dest = WorldPosition(followTarget);
            distanceTo = 30.f;
            distanceFrom = 40.f;
        }

        if (options == "chase")
        {
            Unit* chaseTarget = AI_VALUE(Unit*, "current target");
            if (!chaseTarget || !ai->IsSafe(chaseTarget))
                return false;

            if ((bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE ||
            bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == POINT_MOTION_TYPE) &&
            (bot->GetMotionMaster()->GetCurrent()->GetCurrentTarget() != chaseTarget ||
            /*bot->InBattleGround() ||*/
            bot->GetTransport()))
                return false;

            dest = WorldPosition(chaseTarget);
            distanceTo = 30.f;
            distanceFrom = sPlayerbotAIConfig.sightDistance;
        }

        if (toPosition)
        {
            ai::PositionMap& posMap = context->GetValue<ai::PositionMap&>("position")->Get();
            ai::PositionEntry pos = context->GetValue<ai::PositionMap&>("position")->Get()[options];
            if (!pos.isSet())
                return false;

            dest = WorldPosition(pos.Get());
            distanceTo = 50.0f;
            distanceFrom = 50.0f;
        }

        // try nearby random points
        if (!jumpPoint && ai->AllowActivity())
            jumpPoint = GetPossibleJumpStartForInRange(src, dest, possibleLanding, bot, requiredSpeed, distanceTo, distanceFrom);
        // try with pathfinder
        if (!jumpPoint)
            jumpPoint = GetPossibleJumpStartFor(src, dest, possibleLanding, bot, requiredSpeed, distanceTo, distanceFrom);
        if (jumpPoint && requiredSpeed > 0.f)
        {
            // check if jumping is much faster
            if (options == "follow" || options == "chase" || toPosition)
            {
                if (!IsJumpFasterThanWalking(src, dest, possibleLanding, bot))
                    return false;
            }
            sLog.outDebug("%s: GetPossibleJumpStartFor success! Jump speed: %f", bot->GetName(), requiredSpeed);

            // move to jump point
            if (src != jumpPoint && src.distance(jumpPoint) > sPlayerbotAIConfig.contactDistance)
            {
                if (ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
                {
                    std::string text = "Moving to jumping position!";
                    bot->Say(text, (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
                }

                // see spell action will handle the movement
                if (isRtsc)
                {
                    WorldPosition jumpPosition = AI_VALUE2(WorldPosition, "RTSC saved location", "jump point");
                    if (!jumpPosition)
                    {
                        jumpPoint.orientation = requiredSpeed;
                        SET_AI_VALUE2(WorldPosition, "RTSC saved location", "jump point", jumpPoint);
                        return true;
                    }
                }

                if (showLanding)
                {
                    Creature* wpCreature = bot->SummonCreature(2334, jumpPoint.getX(), jumpPoint.getY(), jumpPoint.getZ() - 1, bot->GetOrientation(), TEMPSPAWN_TIMED_DESPAWN, 3000);
                    PlayerbotAI::AddAura(wpCreature, 246);

                    float pointAngle = src.getAngleTo(jumpPoint);
                    sServerFacade.SetFacingTo(bot, pointAngle, true);
                    bot->HandleEmoteCommand(EMOTE_ONESHOT_POINT);
                    SetDuration(sPlayerbotAIConfig.reactDelay);
                    return true;
                }

                return MoveTo(jumpPoint.getMapId(), jumpPoint.getX(), jumpPoint.getY(), jumpPoint.getZ());
            }
            else // jump from current position
            {
                if (ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
                {
                    std::string text = "Jumping to you!";
                    bot->Say(text, (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
                }

                if (showLanding)
                {
                    Creature* wpCreature = bot->SummonCreature(2334, possibleLanding.getX(), possibleLanding.getY(), possibleLanding.getZ() - 1, bot->GetOrientation(), TEMPSPAWN_TIMED_DESPAWN, 3000);
                    PlayerbotAI::AddAura(wpCreature, 246);

                    float pointAngle = src.getAngleTo(possibleLanding);
                    sServerFacade.SetFacingTo(bot, pointAngle, true);
                    bot->HandleEmoteCommand(EMOTE_ONESHOT_POINT);
                    SetDuration(sPlayerbotAIConfig.reactDelay);
                    return true;
                }

                float pointAngle = jumpPoint.getAngleTo(possibleLanding ? possibleLanding : dest);
                sServerFacade.SetFacingTo(bot, pointAngle, true);
                bool success = JumpTowards(jumpPoint, possibleLanding ? possibleLanding : dest, bot, requiredSpeed, possibleLanding);

                if (isRtsc)
                {
                    RESET_AI_VALUE2(WorldPosition, "RTSC saved location", "jump");
                    RESET_AI_VALUE2(WorldPosition, "RTSC saved location", "jump point");
                    ai->ChangeStrategy("-rtsc jump", BotState::BOT_STATE_NON_COMBAT);
                }
                return success;
            }
        }
        return false;
    }

    float angle = bot->GetOrientation();
    if (jumpBackward)
        angle += M_PI_F;

    float jumpSpeed;
    if (jumpInPlace)
        jumpSpeed = 0.f;
    else
    {
        jumpSpeed = jumpBackward ? bot->GetSpeed(MOVE_WALK) : bot->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed;

        if (options == "r" || options == "random")
        {
            // slow jump
            if (urand(0, 1))
                jumpSpeed = bot->GetSpeed(MOVE_WALK);
        }
    }

    float timeToLand, distToLand, maxHeight;
    bool goodLanding = true;
    std::vector<WorldPosition> path;
    WorldPosition jumpLanding = JumpAction::CalculateJumpParameters(WorldPosition(bot), bot, angle, sPlayerbotAIConfig.jumpVSpeed, jumpSpeed, timeToLand, distToLand, maxHeight, goodLanding, path);
    if (jumpLanding)
    {
        // not jump randomly in the water
        if ((options == "r" || options == "random") && !event.getOwner() && (jumpLanding.isInWater() || jumpLanding.isUnderWater()))
        {
            sLog.outDetail("%s: Jump random fail: landing in water!", bot->GetName());
            return false;
        }

        // RANDOM_JUMP_LANDING_GUARD_20261015: not onto ground the bot cannot walk back from.
        if ((options == "r" || options == "random") && !event.getOwner() && !bot->GetTransport())
        {
            WorldPosition const src(bot);
            float const dist = src.fDist(jumpLanding);

            if (dist >= RANDOM_JUMP_IN_PLACE_DIST)
            {
                float const drop = src.getZ() - jumpLanding.getZ();

                if (drop > RANDOM_JUMP_MAX_DROP)
                {
                    LogRandomJumpReject(bot, "drop", src, jumpLanding, drop, dist);
                    return false;
                }

                // CanWalkTo accepts only PATHFIND_NORMAL, except an incomplete
                // path whose end (here: the bot) is under water. Refuse that
                // case so only a complete walk back counts.
                if (src.isUnderWater())
                {
                    LogRandomJumpReject(bot, "underwater", src, jumpLanding, drop, dist);
                    return false;
                }

                if (!CanWalkTo(jumpLanding, src, bot, sPlayerbotAIConfig.sightDistance))
                {
                    LogRandomJumpReject(bot, "unreachable", src, jumpLanding, drop, dist);
                    return false;
                }
            }
        }

        // only show landing
        if (showLanding || ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            Creature* wpCreature = bot->SummonCreature(2334, jumpLanding.getX(), jumpLanding.getY(), jumpLanding.getZ() - 1, bot->GetOrientation(), TEMPSPAWN_TIMED_DESPAWN, 3000);
            PlayerbotAI::AddAura(wpCreature, 246);
            if (showLanding)
            {
                WorldPosition botPos = WorldPosition(bot);
                float pointAngle = botPos.getAngleTo(jumpLanding);
                sServerFacade.SetFacingTo(bot, pointAngle, true);
                bot->HandleEmoteCommand(EMOTE_ONESHOT_POINT);
                SetDuration(sPlayerbotAIConfig.reactDelay);
                return true;
            }
        }

        // set highest jump point to relocate
        WorldPosition highestPoint = jumpLanding;
        for (auto& point : path)
        {
            if (point.getZ() > highestPoint.getZ())
                highestPoint = point;
        }

        return DoJump(jumpLanding, highestPoint, angle, sPlayerbotAIConfig.jumpVSpeed, jumpSpeed, timeToLand, distToLand, maxHeight, goodLanding, jumpInPlace, jumpBackward, showLanding);
    }
    return false;
}

WorldPosition JumpAction::CalculateJumpParameters(const WorldPosition& src, Unit* jumper, float angle, float vSpeed, float hSpeed, float &timeToLand, float &distanceToLand, float &maxHeight, bool &goodLanding, std::vector<WorldPosition>& path, float maxJumpHeight)
{
    if (!jumper)
        return WorldPosition();

    // static data
    float const m_gravity = 19.2911f;
    float const timeForMaxHeight = vSpeed / m_gravity;
    float velocity = sqrt(vSpeed * vSpeed + hSpeed * hSpeed);
    double jumpVerticalAngle = 48.f * M_PI / 180; // approximate
    maxHeight = vSpeed * timeForMaxHeight - m_gravity * timeForMaxHeight * timeForMaxHeight / 2;   

    // jump in place
    if (hSpeed == 0.f)
    {
        timeToLand = timeForMaxHeight * 2;
        distanceToLand = 0.f;

        // calculate collision up
        float ox, oy, oz;
        ox = src.getX();
        oy = src.getY();
        oz = src.getZ() + 0.5f;
        float fx = ox;
        float fy = oy;
        float fz = oz + maxHeight + jumper->GetCollisionHeight();
#ifdef MANGOSBOT_TWO
        if (jumper->GetMap()->GetHitPosition(ox, oy, oz, fx, fy, fz, jumper->GetPhaseMask(), -0.5f))
#else
        if (jumper->GetMap()->GetHitPosition(ox, oy, oz, fx, fy, fz, -0.5f))
#endif
        {
            // hit object above
            goodLanding = false;
            timeToLand = JumpAction::CalculateJumpTime(fz - oz, vSpeed, true);
            maxHeight = fz;
            return WorldPosition(src.getMapId(), fx, fy, fz - CONTACT_DISTANCE - jumper->GetCollisionHeight());
        }
        else
        {
            // can jump full height and back
            goodLanding = true;
            maxHeight = fz;
            return src;
        }
    }

    float vsin = sin(angle);
    float vcos = cos(angle);

    // calculate approximate distance on ideal surface
    float rough_distance = 2 * timeForMaxHeight * hSpeed;

    // calculate collision
    float const path_part = rough_distance / 10.0f;
    float check_dist = path_part;
    float ox, oy, oz;
    ox = src.getX();
    oy = src.getY();
    oz = src.getZ() + 0.5f;
    bool foundCollision = false;
    for (auto i = 1; i <= 30; i++)
    {
        // not found - calculate very far
        if (i >= 25 && check_dist > (rough_distance + path_part))
        {
            sLog.outDetail("%s: Jump checks too many, possible no collision!", jumper->GetName());
            check_dist += rough_distance;
        }

        float fx = src.getX() + check_dist * vcos;
        float fy = src.getY() + check_dist * vsin;
        float fz = src.getZ() + 0.5f + float((check_dist * tan(jumpVerticalAngle)) - (m_gravity * check_dist * check_dist)/(2 * velocity * velocity * cos(jumpVerticalAngle) * cos(jumpVerticalAngle)));

        // add collision height while ascending
        bool ascending = fz > src.getZ() && check_dist < (rough_distance / 2);
        if (ascending)
            fz += jumper->GetCollisionHeight();

        // add some collision distances
        fx += jumper->GetCollisionWidth() * vcos;
        fy += jumper->GetCollisionWidth() * vsin;

#ifdef MANGOSBOT_TWO
        foundCollision = jumper->GetMap()->GetHitPosition(ox, oy, oz, fx, fy, fz, jumper->GetPhaseMask(), -0.5f);
#else
        foundCollision = jumper->GetMap()->GetHitPosition(ox, oy, oz, fx, fy, fz, -0.5f);
#endif

        if (!foundCollision)
        {
            // check distanct collision
            if (ascending)
                fz += jumper->GetCollisionHeight();

            fx += jumper->GetCollisionWidth() * vcos;
            fy += jumper->GetCollisionWidth() * vsin;

#ifdef MANGOSBOT_TWO
            foundCollision = jumper->GetMap()->GetHitPosition(ox, oy, oz, fx, fy, fz, jumper->GetPhaseMask(), -0.5f);
#else
            foundCollision = jumper->GetMap()->GetHitPosition(ox, oy, oz + 0.5f, fx, fy, fz, -0.5f);
#endif

            if (!foundCollision)
            {
                fx -= jumper->GetCollisionWidth() * vcos;
                fy -= jumper->GetCollisionWidth() * vsin;
                if (ascending)
                    fz -= jumper->GetCollisionHeight();
            }
        }

        path.push_back(WorldPosition(src.getMapId(), fx, fy, fz));

        // vmaps collision not found - check maps (terrain or water)
        if (!foundCollision && !ascending)
        {
            // check ground below current previous point
            float prevGroundZ = oz;
            float nextGroundZ = fz;
            jumper->UpdateAllowedPositionZ(ox, oy, prevGroundZ);
            jumper->UpdateAllowedPositionZ(fx, fy, nextGroundZ);
            // calculated point is lower than terrain - land on terrain
            if (fz < nextGroundZ && oz > prevGroundZ)
            {
                foundCollision = true;
                fx = ox;
                fy = oy;
                fz = prevGroundZ;
            }
        }

        if (maxJumpHeight > 0.f && fabs(src.getZ() - fz) > maxJumpHeight)
            return WorldPosition();

        // vmaps collision found
        if (foundCollision)
        {
            // hit something while ascending
            if (ascending)
            {
                goodLanding = false;
                // reduce landing height by collision height
                float fz_mod = fz - CONTACT_DISTANCE - jumper->GetCollisionHeight();
#ifdef MANGOSBOT_TWO
                jumper->GetMap()->GetHitPosition(fx, fy, fz, fx, fy, fz_mod, jumper->GetPhaseMask(), -0.5f);
#else
                jumper->GetMap()->GetHitPosition(fx, fy, fz, fx, fy, fz_mod, -0.5f);
#endif
                fz = fz_mod;
                //fz = fz - CONTACT_DISTANCE - jumper->GetCollisionHeight();
            }

            WorldPosition destination = WorldPosition(src.getMapId(), fx, fy ,fz);
            if (!IsJumpSafe(src, destination, jumper))
                return WorldPosition();

            distanceToLand = sqrtf(src.sqDistance2d(destination));
            timeToLand = CalculateJumpTime(fz - (src.getZ() + 0.5f), vSpeed, ascending);

            // some error in time calculations - cancel the jump
            if (timeToLand == 0.f)
                return WorldPosition();

            // maybe hit a wall while descending
            if (goodLanding)
            {
                float groundZ = destination.getZ() + 0.5f;
                if (!destination.isInWater())
                    jumper->UpdateAllowedPositionZ(destination.getX(), destination.getY(), groundZ);
                // set to fall after land if not at the ground
                if (groundZ < destination.getZ() && fabs(oz - destination.getZ()) > 5.0f)
                {
                    goodLanding = false;
                }
            }

            maxHeight = fz;
            return destination;
        }

        ox = fx;
        oy = fy;
        oz = fz/* + 0.5f*/;

        check_dist += path_part;
    }

    sLog.outDetail("%s: Jump collision fail to calculate!", jumper->GetName());
    timeToLand = 0.f;
    distanceToLand = 0.f;
    return WorldPosition();
}

float JumpAction::CalculateJumpTime(float srcZ, float destZ, float vSpeed, float hSpeed, float distance)
{
    double jumpVerticalAngle = 48.6717 * M_PI / 180;
    float m_gravity = 19.2911f;
    float timeForMaxHeight = vSpeed / m_gravity;
    float rough_distance = 2 * timeForMaxHeight * hSpeed;
    bool ascending = destZ > srcZ && distance < (rough_distance / 2);
    float jumpTime = 0.f;
    float sqroot = vSpeed * vSpeed - (m_gravity * 2 * (destZ - srcZ));
    // some collision error allowing jump above max height
    if (sqroot < 0.f)
    {
        sLog.outDetail("Jump above max height! srcZ: %f, destZ: %f, distance: %f", srcZ, destZ, distance);
        return 0.f;
    }

    if (ascending)
    {
        jumpTime = (vSpeed - sqrtf(sqroot)) / m_gravity;
    }
    else
        jumpTime = (vSpeed + sqrtf(sqroot)) / m_gravity;

    return jumpTime;
}

float JumpAction::CalculateJumpTime(float z_diff, float vSpeed, bool ascending)
{
    float m_gravity = 19.2911f;
    float jumpTime = 0.f;
    float sqroot = vSpeed * vSpeed - (m_gravity * 2 * (z_diff));
    // some collision error allowing jump above max height
    if (sqroot < 0.f)
    {
        sLog.outDetail("Jump above max height!");
        return 0.f;
    }

    if (ascending)
    {
        jumpTime = (vSpeed - sqrtf(sqroot)) / m_gravity;
    }
    else
        jumpTime = (vSpeed + sqrtf(sqroot)) / m_gravity;

    return jumpTime;
}

bool JumpAction::IsJumpSafe(const WorldPosition &src, const WorldPosition &dest, Unit* jumper)
{
    return CanLand(dest, jumper) && IsNotMagmaSlime(dest, jumper);
}

bool JumpAction::CanWalkTo(const WorldPosition &src, const WorldPosition &dest, Unit* jumper, float maxDistance)
{
    if (!src || !dest)
        return false;

    if (src.getMapId() != dest.getMapId())
        return false;

    if (src.fDist(dest) > sPlayerbotAIConfig.sightDistance)
        return false;

    std::vector<WorldPosition> path = dest.getPathStepFrom(src, jumper, true);
    if (path.empty())
    {
        sLog.outDetail("%s: Jump CanWalkTo Fail! No Path!", jumper->GetName());
        return false;
    }

    float pathLength = src.getPathLength(path);
    // todo add config
    if (pathLength > maxDistance)
    {
        sLog.outDetail("%s: Jump CanWalkTo Fail! Path is too big! Max Distance: %f, Path Distance %f", jumper->GetName(), maxDistance, pathLength);
        return false;
    }

    return true;
}

bool JumpAction::IsJumpFasterThanWalking(const WorldPosition& src, const WorldPosition& dest, const WorldPosition& jumpLanding, Unit* jumper, float maxDistance)
{
    if (!src || !dest || !jumpLanding)
        return false;

    if (src.getMapId() != dest.getMapId() || src.getMapId() != jumpLanding.getMapId())
        return false;

    // landing too far from destination
    if (dest.fDist(jumpLanding) > maxDistance)
        return false;

    std::vector<WorldPosition> pathWalk = dest.getPathStepFrom(src, jumper, true);
    std::vector<WorldPosition> pathJump = dest.getPathStepFrom(jumpLanding, jumper, true);
    if (pathJump.empty())
        return false;
    if (pathWalk.empty())
        return true;

    float pathLengthWalk = src.getPathLength(pathWalk);
    float pathLengthJump = jumpLanding.getPathLength(pathJump);

    if (pathLengthWalk > 20.f && pathLengthWalk > (pathLengthJump * 2))
    {
        sLog.outDebug("%s: Jump IsJumpFasterThanWalking Jumping is faster than walking! Walk Distance: %f, Jump Distance: %f", jumper->GetName(), pathLengthWalk, pathLengthJump);
        return true;
    }

    sLog.outDebug("%s: Jump IsJumpFasterThanWalking Jumping is slower than walking! Walk Distance: %f, Jump Distance: %f", jumper->GetName(), pathLengthWalk, pathLengthJump);
    return false;
}

bool JumpAction::CanLand(const ai::WorldPosition &dest, Unit *jumper)
{
    // do not let jump to abyss
#ifdef MANGOSBOT_TWO
    float mapHeightCheck = jumper->GetMap()->GetHeight(jumper->GetPhaseMask(), dest.getX(), dest.getY(), dest.getZ() + 0.5f);
#else
    float mapHeightCheck = jumper->GetMap()->GetHeight(dest.getX(), dest.getY(), dest.getZ() + 0.5f);
#endif
    if (mapHeightCheck <= INVALID_HEIGHT)
    {
        sLog.outDetail("%s: Jump Fail! Invalid landing height: %f", jumper->GetName(), mapHeightCheck);
        return false;
    }
    return true;
}

bool JumpAction::IsNotMagmaSlime(const WorldPosition &dest, Unit *jumper)
{
    if (const TerrainInfo* terrain = dest.getTerrain())
    {
        if (!terrain->CanCheckLiquidLevel(dest.getX(), dest.getY()))
            return true;

        GridMapLiquidData data;
        if (terrain->getLiquidStatus(dest.getX(), dest.getY(), dest.getZ(), MAP_ALL_LIQUIDS, &data) == LIQUID_MAP_NO_WATER)
            return true;

        switch (data.type_flags)
        {
            case MAP_LIQUID_TYPE_MAGMA:
            case MAP_LIQUID_TYPE_SLIME:
            {
                sLog.outDetail("%s: Jump Fail! Landing is Magma or Slime!", jumper->GetName());
                return false;
            }
        }
    }

    return true;
}

bool JumpAction::CanJumpTo(const WorldPosition& src, const WorldPosition& dest, WorldPosition& possiblelanding, float& jumpAngle, Unit* jumper, float jumpSpeed, float maxDistance)
{
    if (!src || !dest)
        return false;

    if (src.getMapId() != dest.getMapId())
        return false;

    if (src.fDist(dest) > sPlayerbotAIConfig.sightDistance)
        return false;

    // some preparation
    static float m_gravity = 19.2911f;
    float timeForMaxHeight = sPlayerbotAIConfig.jumpVSpeed / m_gravity;
    float maxHeight = sPlayerbotAIConfig.jumpVSpeed * timeForMaxHeight - m_gravity * timeForMaxHeight * timeForMaxHeight / 2;

    // can't jump too high
    if ((src.getZ() + maxHeight) < dest.getZ())
        return false;

    float destAngle = src.getAngleTo(dest);
    for (float angle = destAngle; angle <= destAngle + 2 * M_PI; angle += M_PI_F / 4.0f)
    {
        float timeToLand, distToLand;
        bool goodLanding = true;
        std::vector<WorldPosition> path;
        WorldPosition jumpLanding = JumpAction::CalculateJumpParameters(src, jumper, angle, sPlayerbotAIConfig.jumpVSpeed, jumpSpeed, timeToLand, distToLand, maxHeight, goodLanding, path);
        if (jumpLanding && CanWalkTo(jumpLanding, dest, jumper, maxDistance))
        {
            jumpAngle = angle;
            possiblelanding = jumpLanding;
            return true;
        }
    }

    return false;
}

bool JumpAction::JumpTowards(const ai::WorldPosition &src, const ai::WorldPosition &dest, Unit* jumper, float jumpSpeed, bool preSetLanding)
{
    if (src.getMapId() != dest.getMapId())
        return false;

    if (src.fDist(dest) > sPlayerbotAIConfig.sightDistance)
        return false;

    bool jumpInPlace = false;
    bool jumpBackward = false;

    float angle = src.getAngleTo(dest);

    float timeToLand, distToLand, maxHeight;
    bool goodLanding = true;
    std::vector<WorldPosition> path;
    WorldPosition jumpLanding = JumpAction::CalculateJumpParameters(src, jumper, angle, sPlayerbotAIConfig.jumpVSpeed, jumpSpeed, timeToLand, distToLand, maxHeight, goodLanding, path);
    sLog.outDebug("%s: JumpTowards attempt! Jump speed: %f", bot->GetName(), jumpSpeed);
    if (jumpLanding && goodLanding)
    {
        // set highest jump point to relocate
        WorldPosition highestPoint = dest;
        for (auto& point : path)
        {
            if (point.getZ() > highestPoint.getZ())
                highestPoint = point;
        }

        return DoJump((preSetLanding ? dest : jumpLanding), highestPoint, angle, sPlayerbotAIConfig.jumpVSpeed, jumpSpeed, timeToLand, distToLand, maxHeight, goodLanding, jumpInPlace, jumpBackward, false);
    }

    sLog.outDetail("%s: Jump ForwardTo Fail!", jumper->GetName());
    return false;
}

bool JumpAction::DoJump(const WorldPosition &dest, const WorldPosition& highestPoint, float angle, float vSpeed, float hSpeed, float timeToLand, float distanceToLand, float maxHeight, bool goodLanding, bool jumpInPlace, bool jumpBackward, bool showOnly)
{
    if (!dest)
        return false;

    WorldPosition landing = dest;

    // fix height
    if (goodLanding && !dest.isInWater())
    {
        float ox = dest.getX();
        float oy = dest.getY();
        float oz = dest.getZ() + 0.5f;
        ResolveWalkZ(bot, ox, oy, oz); // LAVA_RING_FIX_20261028: in-place jump on the grate landed at 419.2
        landing = WorldPosition(dest.getMapId(), ox, oy, oz);
    }

    if (!goodLanding)
        ai->SetFallAfterJump();

    ai->InterruptSpell(false);
    ai->StopMoving();
    ai->SetJumpDestination(landing);
    bot->SetFallInformation(0, maxHeight);

    bool slowJump = false;// !jumpBackward && hSpeed == bot->GetSpeed(MOVE_WALK);
    // TODO calculate slow jump (jump + move forward)

    // send move packet before jump
    if (!jumpInPlace && !slowJump)
    {
        bot->m_movementInfo.AddMovementFlag(jumpBackward ? MOVEFLAG_BACKWARD : MOVEFLAG_FORWARD);
        WorldPacket move(jumpBackward ? MSG_MOVE_START_BACKWARD : MSG_MOVE_START_FORWARD);
// write packet info
#ifdef MANGOSBOT_TWO
        move << bot->GetObjectGuid().WriteAsPacked();
#endif
        move << bot->m_movementInfo;
        ai->QueuePacket(move);
    }

    float vsin = jumpInPlace ? 0 : sin(angle);
    float vcos = jumpInPlace ? 1 : cos(angle);

    // write jump info
    uint32 curTime = sWorld.GetCurrentMSTime();
    uint32 jumpTime = curTime + sWorld.GetAverageDiff() * 2 + uint32(timeToLand * static_cast<float>(IN_MILLISECONDS));
    ai->SetJumpTime(jumpTime);
    bot->m_movementInfo.jump.zspeed = -vSpeed;
    bot->m_movementInfo.jump.cosAngle = vcos;
    bot->m_movementInfo.jump.sinAngle = vsin;
    bot->m_movementInfo.jump.xyspeed = slowJump ? 0.f : hSpeed;

    sLog.outDetail("%s: Jump x: %f, y: %f, z: %f, time: %f, dist: %f, inPlace: %u, landTime: %u, curTime: %u", bot->GetName(), landing.getX(), landing.getY(), landing.getZ(), timeToLand, distanceToLand, jumpInPlace, jumpTime, curTime);

    // send jump packet
#ifdef MANGOSBOT_ZERO
    bot->m_movementInfo.AddMovementFlag(MOVEFLAG_JUMPING);
#else
    bot->m_movementInfo.AddMovementFlag(MOVEFLAG_FALLING);
#endif
    
    // client doesn't seem to show proper bigger jump with faster than real speeds
    if (vSpeed > (7.96f * 1.3f) || hSpeed > (bot->GetSpeed(MOVE_RUN) * 1.3f))
    {
        WorldPacket data(MSG_MOVE_KNOCK_BACK);
        data << bot->GetMover()->GetPackGUID();
        data << bot->m_movementInfo;
        data << bot->m_movementInfo.jump.cosAngle;
        data << bot->m_movementInfo.jump.sinAngle;
        data << bot->m_movementInfo.jump.xyspeed;
        data << bot->m_movementInfo.jump.zspeed;
        bot->GetMover()->SendMessageToSetExcept(data, bot);
    }
    else
    {
        WorldPacket jump(MSG_MOVE_JUMP);
        // write packet info
#ifdef MANGOSBOT_TWO
        jump << bot->GetObjectGuid().WriteAsPacked();
#endif
        jump << bot->m_movementInfo;
        ai->QueuePacket(jump);
    }

    // send move packet after jump
    if (!jumpInPlace && slowJump)
    {
        bot->m_movementInfo.AddMovementFlag(jumpBackward ? MOVEFLAG_BACKWARD : MOVEFLAG_FORWARD);
        bot->m_movementInfo.jump.xyspeed = hSpeed;
        WorldPacket move(jumpBackward ? MSG_MOVE_START_BACKWARD : MSG_MOVE_START_FORWARD);
        // write packet info
#ifdef MANGOSBOT_TWO
        move << bot->GetObjectGuid().WriteAsPacked();
#endif
        move << bot->m_movementInfo;
        ai->QueuePacket(move);
    }

    // JUMP_LANDING_FIX_20261101: the server position is no longer moved to the
    // apex of the arc (highestPoint = start z + 0.5 + parabola + collision height
    // on the ascending points, ~2.5-3 yd above the ground). If the landing block
    // in PlayerbotAI::UpdateAI was missed the bot stayed there, floating and with
    // m_fallStartZ set (CanMove() false). The client animation comes from the
    // MSG_MOVE_JUMP/KNOCK_BACK packet above (serialized before this point), and
    // the landing relocates to the landing point, so the server position simply
    // stays on the ground at the start until then.
    (void)highestPoint;
    ai->MarkBotJump();

    if (ai->HasStrategy("debug", BotState::BOT_STATE_NON_COMBAT))
    {
        std::string text = "Jump: cos: " + std::to_string(vcos) + " sin: " + std::to_string(vsin) + " distance: " + std::to_string(distanceToLand) + " speed: " + std::to_string(hSpeed);
        bot->Say(text, (bot->GetTeam() == ALLIANCE ? LANG_COMMON : LANG_ORCISH));
    }

    return true;
}

WorldPosition JumpAction::GetPossibleJumpStartFor(const WorldPosition& src, const WorldPosition& dest, WorldPosition& possibleLanding, Unit* jumper, float &requiredSpeed, float distanceTo, float distanceFrom)
{
    if (!src || !dest)
        return WorldPosition();

    if (src.getMapId() != dest.getMapId())
        return WorldPosition();

    if (src.fDist(dest) > sPlayerbotAIConfig.sightDistance)
        return WorldPosition();

    float jumpAngle;
    // try jump from where at
    if (CanJumpTo(src, dest, possibleLanding, jumpAngle, jumper, bot->GetSpeed(MOVE_WALK), distanceFrom))
    {
        requiredSpeed = bot->GetSpeed(MOVE_WALK);
        return src;
    }
    else
    {
        // try slow jump
        if (CanJumpTo(src, dest, possibleLanding, jumpAngle, jumper, jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed, distanceFrom))
        {
            requiredSpeed = jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed;
            return src;
        }
    }

    // try find a closer point
    std::vector<WorldPosition> path = dest.getPathStepFrom(src, jumper);

    // no path found closer to it...
    if (path.empty() || path.size() == 2)
    {
        sLog.outDetail("%s: Jump Fail! Can't pathfind closer!", jumper->GetName());
        return WorldPosition();
    }

    float pathLength = src.getPathLength(path);
    for (auto& p : path)
    {
        if (p.fDist(src) > distanceTo)
            break;

        // try slow jump
        if (CanJumpTo(p, dest, possibleLanding, jumpAngle, jumper, bot->GetSpeed(MOVE_WALK), distanceFrom))
        {
            requiredSpeed = bot->GetSpeed(MOVE_WALK);
            return p;
        }
        else
        {
            // try fast jump
            if (CanJumpTo(p, dest, possibleLanding, jumpAngle, jumper, jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed, distanceFrom))
            {
                requiredSpeed = jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed;
                return p;
            }
            else
                continue;
        }
    }

    sLog.outDetail("%s: GetPossibleJumpStartFor Failed to find jump point!", jumper->GetName());
    return WorldPosition();
}

WorldPosition JumpAction::GetPossibleJumpStartForInRange(const WorldPosition& src, const WorldPosition& dest, WorldPosition& possibleLanding, Unit* jumper, float& requiredSpeed, float distanceTo, float distanceFrom)
{
    if (!src || !dest)
        return WorldPosition();

    if (src.getMapId() != dest.getMapId())
        return WorldPosition();

    if (src.fDist(dest) > sPlayerbotAIConfig.sightDistance)
        return WorldPosition();

    float jumpAngle;
    // try jump from where at
    if (CanJumpTo(src, dest, possibleLanding, jumpAngle, jumper, jumper->GetSpeed(MOVE_WALK), distanceFrom))
    {
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            jumper->SummonCreature(VISUAL_WAYPOINT, src.getX(), src.getY(), src.getZ(), 0, TEMPSPAWN_TIMED_DESPAWN, 10000);
        }
        requiredSpeed = jumper->GetSpeed(MOVE_WALK);
        return src;
    }
    else
    {
        // try slow jump
        if (CanJumpTo(src, dest, possibleLanding, jumpAngle, jumper, jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed, distanceFrom))
        {
            if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            {
                jumper->SummonCreature(VISUAL_WAYPOINT, src.getX(), src.getY(), src.getZ(), 0, TEMPSPAWN_TIMED_DESPAWN, 10000);
            }
            requiredSpeed = jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed;
            return src;
        }
    }

    // try find a point in range to jump from

    // some limitations
    /*if (range > 40.0f)
        range = 40.0f;
    if (range < 0.1f)
        range = 5.0f;*/

    std::vector<WorldPosition> jumpPoints;

    float gx, gy, gz;
    gx = src.getX();
    gy = src.getY();
    gz = src.getZ();

    uint32 tries = 1;
    uint32 successes = 0;
    uint32 attempts = 0;
    uint32 startTime = WorldTimer::getMSTime();
    for (; tries < 500; ++tries)
    {
        gx = src.getX();
        gy = src.getY();
        gz = src.getZ();
#ifndef MANGOSBOT_TWO  
        if (jumper->GetMap()->GetReachableRandomPointOnGround(gx, gy, gz, distanceTo))
#else
        if (jumper->GetMap()->GetReachableRandomPointOnGround(bot->GetPhaseMask(), gx, gy, gz, distanceTo))
#endif
        {
            WorldPosition p(jumper->GetMapId(), gx, gy, gz);
            ++attempts;
            if (attempts >= 100)
                break;

            // point is not reachable
            if (!CanWalkTo(src, p, jumper))
                continue;

            if (CanJumpTo(p, dest, possibleLanding, jumpAngle, jumper, jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed, distanceFrom))
            {
                requiredSpeed = jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed;
                jumpPoints.push_back(p);
            }
            else
                continue;

            if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
            {
                jumper->SummonCreature(VISUAL_WAYPOINT, gx, gy, gz, 0, TEMPSPAWN_TIMED_DESPAWN, 10000);
            }
            ++successes;
            if (successes >= 10)
                break;
        }
    }

    if (!jumpPoints.empty())
    {
        WorldPosition closest = src.closestSq(jumpPoints);
        if (ai->HasStrategy("debug move", BotState::BOT_STATE_NON_COMBAT))
        {
            Creature* wpCreature = bot->SummonCreature(15631, closest.getX(), closest.getY(), closest.getZ(), closest.getO(), TEMPSPAWN_TIMED_DESPAWN, 2000.0f);
            wpCreature->SetObjectScale(0.2f);
        }

        // recalculate to get landing and angle
        CanJumpTo(closest, dest, possibleLanding, jumpAngle, jumper, jumper->GetSpeedRate(MOVE_RUN) * sPlayerbotAIConfig.jumpHSpeed, distanceFrom);
        return closest;
    }

    sLog.outDetail("%s: GetPossibleJumpStartFor Failed to find jump point!", jumper->GetName());
    return WorldPosition();
}


// See the declaration. Horizontal speed and arc height are the values
// JumpAction uses for its own hops, so a ported jump travels like a native one.
bool MovementAction::JumpTo(uint32 /*mapId*/, float x, float y, float z, MovementPriority priority)
{
    if (!bot)
        return false;

    // MOVEMENT_LIFECYCLE_20261001: gated like upstream JumpTo.
    if (!sPlayerbotAIConfig.movementLifecycle)
    {
        bot->GetMotionMaster()->MoveJump(x, y, z, 10.0f, 5.0f);
        return true;
    }

    LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");
    if (IsDuplicateMoveCached(lastMove, x, y, z) ||
        IsWaitingForLastMoveCached(lastMove, priority, WorldTimer::getMSTime()))
        return false;

    bot->GetMotionMaster()->MoveJump(x, y, z, 10.0f, 5.0f);

    {
        // Same rule as DispatchMovement: remaining live spline duration,
        // capped at MaxWaitForMove (upstream used a fixed 1000 ms).
        WorldPosition const dest(bot->GetMapId(), x, y, z);
        LifecycleRecordLaunch(bot, lastMove, dest, dest, priority, MovementLifecycleKind::JUMP);
    }
    return true;
}

// MOVEMENT_LIFECYCLE_20261001 ------------------------------------------------

bool MovementAction::MoveTo(uint32 mapId, float x, float y, float z, bool idle, bool react,
                            bool normal_only, bool /*exact_waypoint*/,
                            MovementPriority priority, bool /*lessDelay*/, bool /*backwards*/)
{
    if (sPlayerbotAIConfig.movementLifecycle)
    {
        // Upstream order: a move already running to this spot, then a running
        // move of equal or higher priority inside its wait window. One context
        // lookup; MoveTo2 fetches the same reference again (cached value).
        LastMovement& lastMove = AI_VALUE(LastMovement&, "last movement");
        if (IsDuplicateMoveCached(lastMove, x, y, z))
            return false;
        if (IsWaitingForLastMoveCached(lastMove, priority, WorldTimer::getMSTime()))
            return false;
    }

    // Recorded by DispatchMovement. Restored afterwards: the action object is
    // reused, and native callers must not inherit a ported priority.
    MovementPriority const previous = requestPriority;
    requestPriority = priority == MovementPriority::MOVEMENT_IDLE ? MovementPriority::MOVEMENT_NORMAL : priority;
    bool const moved = MoveTo(mapId, x, y, z, idle, react, normal_only);
    requestPriority = previous;
    return moved;
}

bool MovementAction::IsLifecycleMoveInFlight(LastMovement& lastMove)
{
    if (!lastMove.hasLifecycle() || !bot)
        return false;

    // Definitive: no lifecycle move is ever recorded aboard a transport, and a
    // map change ends whatever was recorded. Drop the stale record.
    if (bot->GetTransport() || lastMove.lastDispatchEnd.getMapId() != bot->GetMapId())
    {
        lastMove.clearLifecycle();
        return false;
    }

    // Definitive: the spline has finished (or was never launched).
    if (!bot->movespline || !bot->movespline->Initialized() || bot->movespline->Finalized())
    {
        lastMove.clearLifecycle();
        return false;
    }

    // Not definitive: GetDestination only try_locks the async spline lock.
    // The spline is proven initialized and running, so a busy lock means
    // "still in flight" for this call - answering false would make callers
    // re-resolve and redispatch, interrupting the very spline that runs.
    float x, y, z;
    if (!bot->GetMotionMaster()->GetDestination(x, y, z))
        return true;

    float const dx = lastMove.lastDispatchEnd.getX() - x;
    float const dy = lastMove.lastDispatchEnd.getY() - y;
    float const dz = lastMove.lastDispatchEnd.getZ() - z;
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
    {
        lastMove.clearLifecycle();
        return false;
    }

    float const distSq = dx * dx + dy * dy + dz * dz;
    if (lastMove.lastDispatchEndPending)
    {
        // Launch-time read was busy; lastDispatchEnd is the intended end. A
        // pathfinding MovePoint may end a little off it on the navmesh, so
        // adopt the live end unless it is clearly a different move.
        if (distSq > LIFECYCLE_PENDING_END_TOLERANCE * LIFECYCLE_PENDING_END_TOLERANCE)
        {
            lastMove.clearLifecycle();
            return false;
        }
        lastMove.lastDispatchEnd = WorldPosition(bot->GetMapId(), x, y, z);
        lastMove.lastDispatchEndPending = false;
        return true;
    }

    if (distSq > LIFECYCLE_SPLINE_END_TOLERANCE * LIFECYCLE_SPLINE_END_TOLERANCE)
    {
        // Definitive: a different spline (follow, chase, flee, another
        // MovePoint) replaced ours; the record no longer describes the bot.
        lastMove.clearLifecycle();
        return false;
    }

    return true;
}

bool MovementAction::IsWaitingForLastMove(MovementPriority priority)
{
    if (!sPlayerbotAIConfig.movementLifecycle)
        return false;
    return IsWaitingForLastMoveCached(AI_VALUE(LastMovement&, "last movement"), priority, WorldTimer::getMSTime());
}

// O(1): integer/priority compares first, the spline lock only when needed.
bool MovementAction::IsWaitingForLastMoveCached(LastMovement& lastMove, MovementPriority priority, uint32 nowMs)
{
    if (!sPlayerbotAIConfig.movementLifecycle || !lastMove.hasLifecycle())
        return false;

    // A strictly higher priority overrides the running move.
    if (priority > lastMove.priority)
        return false;

    // Bounded window (travel time capped at MaxWaitForMove; ported callers
    // may zero lastdelayTime to release it early).
    if (!lastMove.lifecycleWaitRemaining(nowMs))
        return false;

    // Lifecycle: only a move that is still being executed holds a wait.
    return IsLifecycleMoveInFlight(lastMove);
}

bool MovementAction::IsDuplicateMove(float x, float y, float z)
{
    if (!sPlayerbotAIConfig.movementLifecycle)
        return false;
    return IsDuplicateMoveCached(AI_VALUE(LastMovement&, "last movement"), x, y, z);
}

bool MovementAction::IsDuplicateMoveCached(LastMovement& lastMove, float x, float y, float z)
{
    if (!sPlayerbotAIConfig.movementLifecycle || !bot || !lastMove.hasLifecycle() ||
        lastMove.lastMoveShort.getMapId() != bot->GetMapId())
        return false;

    float const dx = lastMove.lastMoveShort.getX() - x;
    float const dy = lastMove.lastMoveShort.getY() - y;
    float const dz = lastMove.lastMoveShort.getZ() - z;
    if (dx * dx + dy * dy + dz * dz > LIFECYCLE_DUPLICATE_TOLERANCE * LIFECYCLE_DUPLICATE_TOLERANCE)
        return false;

    return IsLifecycleMoveInFlight(lastMove);
}

bool MovementAction::TryContinueRunningMove(LastMovement& lastMove, const WorldPosition& endPos, bool /*idle*/, bool react)
{
    // Ordered cheapest first; everything before the spline lock is a field
    // read or a compare. No path, no allocation, no scan.
    if (!sPlayerbotAIConfig.movementLifecycle || !lastMove.hasLifecycle())
        return false;

    // Non-combat only: combat positioning keeps re-evaluating every tick.
    if (ai->GetState() != BotState::BOT_STATE_NON_COMBAT || bot->IsInCombat())
        return false;

    // Transports, taxi and flight keep their own handling.
    if (bot->GetTransport() || bot->IsTaxiFlying() || bot->IsFlying())
        return false;

    if (lastMove.lastMoveShort.getMapId() != endPos.getMapId() || bot->GetMapId() != endPos.getMapId())
        return false;

    // Same request: the new destination stays close to the recorded one
    // (squared distances, clamp(10% of remaining distance, MIN, MAX)).
    float const bx = bot->GetPositionX() - endPos.getX();
    float const by = bot->GetPositionY() - endPos.getY();
    float const bz = bot->GetPositionZ() - endPos.getZ();
    float const remainSq = bx * bx + by * by + bz * bz;
    float allowedDrift = LIFECYCLE_CONTINUE_MAX_DRIFT;
    if (remainSq * 0.01f < LIFECYCLE_CONTINUE_MAX_DRIFT * LIFECYCLE_CONTINUE_MAX_DRIFT)
        allowedDrift = std::max(LIFECYCLE_CONTINUE_MIN_DRIFT, std::sqrt(remainSq) * 0.1f);
    float const rx = lastMove.lastMoveShort.getX() - endPos.getX();
    float const ry = lastMove.lastMoveShort.getY() - endPos.getY();
    float const rz = lastMove.lastMoveShort.getZ() - endPos.getZ();
    if (rx * rx + ry * ry + rz * rz > allowedDrift * allowedDrift)
        return false;

    // Live spline still running with enough time left - read before taking
    // the spline lock. Close to the end the move is re-resolved so the next
    // leg (or the final approach) starts without a standstill.
    if (!bot->movespline || !bot->movespline->Initialized() || bot->movespline->Finalized())
    {
        lastMove.clearLifecycle(); // definitive: the recorded move has ended
        return false;
    }
    int32 const remainingMs = bot->movespline->timeElapsed(); // Duration() - time_passed
    if (remainingMs < LIFECYCLE_CONTINUE_MIN_REMAINING_MS)
        return false;

    // Our spline is still the one running (one try_lock in GetDestination).
    if (!IsLifecycleMoveInFlight(lastMove))
        return false;

    if (RavMoveTrace(bot))
    {
        Log::Instance().out(LOG_BOT_DIAG,
            "[RAVMOVE] phase=lifecycle kind=MoveTo2 result=continue "
            "dest=%.2f,%.2f,%.2f@%u spline_end=%.2f,%.2f,%.2f remaining_ms=%d prio=%u",
            endPos.getX(), endPos.getY(), endPos.getZ(), endPos.getMapId(),
            lastMove.lastDispatchEnd.getX(), lastMove.lastDispatchEnd.getY(), lastMove.lastDispatchEnd.getZ(),
            remainingMs, uint32(lastMove.priority));
    }

    // Same contract as a fresh dispatch: a reaction does not wait for reach.
    // Idle state was already cleared when this move was dispatched.
    if (!react)
        SetDuration(std::min<uint32>(uint32(remainingMs), sPlayerbotAIConfig.maxWaitForMove));
    return true;
}

TravelPath MovementAction::ResolvePartialFallbackPath(const WorldPosition& startPos, const WorldPosition& endPos)
{
    TravelPath out;

    if (!bot || startPos.getMapId() != endPos.getMapId() || bot->GetMapId() != startPos.getMapId())
        return out;

    float const startGap = startPos.distance(endPos);
    if (startGap > sPlayerbotAIConfig.reactDistance)
        return out; // bounded request: only the local band

    // Exactly one native PathFinder request, from the bot's live position (the
    // same PathInfo MoveSplineInit uses for MOVE_PATHFINDING). Accepted only as
    // PATHFIND_NORMAL or PATHFIND_INCOMPLETE - SHORTCUT, NOPATH, NOT_USING_PATH
    // or combinations are the straight lines this fallback exists to avoid.
    PathFinder pathfinder(bot);
    pathfinder.calculate(endPos.getX(), endPos.getY(), endPos.getZ(), false);
    PathType const type = pathfinder.getPathType();
    if (type != PATHFIND_NORMAL && type != PATHFIND_INCOMPLETE)
        return out;

    Movement::PointsArray const& raw = pathfinder.getPath();
    if (raw.size() < 2)
        return out;

    // Bound the leg by walked length in one pass. Cut on a vertex when that
    // keeps at least half the budget, otherwise interpolate inside the navmesh
    // segment.
    uint32 const mapId = startPos.getMapId();
    float const maxLength = sPlayerbotAIConfig.movementPartialFallbackMaxLength;
    std::vector<PathNodePoint>& leg = out.getPath();
    leg.reserve(std::min<size_t>(raw.size(), 32));

    auto finite = [](G3D::Vector3 const& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!finite(raw[0]))
        return TravelPath();
    out.addPoint(WorldPosition(mapId, raw[0].x, raw[0].y, raw[0].z));

    float walked = 0.0f;
    for (size_t i = 1; i < raw.size(); ++i)
    {
        if (!finite(raw[i]))
            return TravelPath();
        float const seg = (raw[i] - raw[i - 1]).length();
        if (walked + seg <= maxLength)
        {
            out.addPoint(WorldPosition(mapId, raw[i].x, raw[i].y, raw[i].z));
            walked += seg;
            continue;
        }

        if (walked < maxLength * 0.5f && seg > 0.01f)
        {
            G3D::Vector3 const p = raw[i - 1] + (raw[i] - raw[i - 1]) * ((maxLength - walked) / seg);
            out.addPoint(WorldPosition(mapId, p.x, p.y, p.z));
        }
        break;
    }

    if (leg.size() < 2)
        return TravelPath();

    // Must bring the bot closer to the goal; otherwise it is no fallback, and
    // the failure cache should see the failure instead of a dither.
    if (leg.back().point.distance(endPos) > startGap - LIFECYCLE_PARTIAL_MIN_PROGRESS)
        return TravelPath();

    return out;
}

// See the declaration. The target-less form asks only whether this bot is in a
// state that permits movement at all, so it is answered against the bot's own
// position - the parts of the check that need a destination are skipped.
bool MovementAction::IsMovingAllowed()
{
    if (!bot)
        return false;

    return IsMovingAllowed(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
}
