#pragma once
#include "playerbot/strategy/Value.h"
#include "playerbot/TravelNode.h"
#include "Timer.h" // MOVEMENT_LIFECYCLE_20261001: WorldTimer::getMSTime

// MOVEMENT_LIFECYCLE_20261001
// Move priorities (mod-playerbots / cmangos-playerbots ordering). Defined here,
// not in MovementActions.h, because LastMovement now stores the priority of the
// move it records. A higher priority overrides a running lower-priority move;
// an equal or lower one waits for it (see MovementAction::IsWaitingForLastMove).
// Values are unchanged from the earlier MovementActions.h declaration.
enum class MovementPriority : uint8
{
    MOVEMENT_IDLE   = 0,
    MOVEMENT_NORMAL = 1,
    MOVEMENT_COMBAT = 2,
    MOVEMENT_FORCED = 3
};

// MOVEMENT_LIFECYCLE_20261001: what kind of motion the lifecycle record owns.
enum class MovementLifecycleKind : uint8
{
    NONE  = 0, // no live record (cleared, follow/cast/stop took over)
    POINT = 1, // single-point MovePoint dispatch
    PATH  = 2, // precomputed multi-point MovePath spline
    JUMP  = 3  // MoveJump (JumpTo)
};

namespace ai
{
    class LastMovement
    {
    public:
        LastMovement()
        {
            clear();
        }

        LastMovement(LastMovement& other)
        {
            taxiNodes = other.taxiNodes;
            taxiMaster = other.taxiMaster;
            lastFollow = other.lastFollow;
            lastAreaTrigger = other.lastAreaTrigger;
            lastTransportEntry = other.lastTransportEntry;
            transportLegDock = other.transportLegDock;
            transportLegExit = other.transportLegExit;
            lastPath = other.lastPath;
            lastMoveShort = other.lastMoveShort;
            nextTeleport = other.nextTeleport;
            failedPathMap = other.failedPathMap; failedPathInstance = other.failedPathInstance;
            failedPathCellX = other.failedPathCellX; failedPathCellY = other.failedPathCellY; failedPathCellZ = other.failedPathCellZ;
            failedPathGeneration = other.failedPathGeneration; failedPathRetryUntil = other.failedPathRetryUntil;
            failedPathPartialOnly = other.failedPathPartialOnly;
            fleeCount = other.fleeCount;
            lastFleeAttempt = other.lastFleeAttempt;
            moveEvent = Event();
            // MOVEMENT_LIFECYCLE_20261001
            lifecycleKind = other.lifecycleKind;
            priority = other.priority;
            msTime = other.msTime;
            lastdelayTime = other.lastdelayTime;
            lastDispatchEnd = other.lastDispatchEnd;
            lastDispatchEndPending = other.lastDispatchEndPending;
        }

        void clear()
        {
            lastPath.clear();
            lastFollow = NULL;
            lastAreaTrigger = 0;
            lastTransportEntry = 0;
            transportLegDock = WorldPosition();
            transportLegExit = WorldPosition();
            lastFlee = 0;
            fleeCount = 0;
            lastFleeAttempt = 0;
            lastMoveShort = WorldPosition();
            nextTeleport = 0;
            clearPathFailure();
            clearLifecycle();
            moveEvent = Event();
        }

        // MOVEMENT_LIFECYCLE_20261001: forget the in-flight move record only.
        // Path, transport leg, taxi, flee and failure-cache state are kept.
        void clearLifecycle()
        {
            lifecycleKind = MovementLifecycleKind::NONE;
            priority = MovementPriority::MOVEMENT_IDLE;
            msTime = 0;
            lastdelayTime = 0.0f;
            lastDispatchEnd = WorldPosition();
            lastDispatchEndPending = false;
        }

        bool hasLifecycle() const { return lifecycleKind != MovementLifecycleKind::NONE; }

        // Remaining part of the wait window (ms) at nowMs; 0 when lapsed.
        uint32 lifecycleWaitRemaining(uint32 nowMs) const
        {
            if (!hasLifecycle())
                return 0;
            uint32 const window = lastdelayTime > 0.0f ? uint32(lastdelayTime) : 0u;
            uint32 const elapsed = nowMs - msTime; // wrap-safe unsigned difference
            return elapsed < window ? window - elapsed : 0u;
        }

        // MOVEMENT_LIFECYCLE_20261001: record a move MovementAction launched.
        // requestEnd is where the caller asked to go, dispatchEnd the last
        // vertex of the spline actually launched (a clipped leg of a long path
        // ends short of requestEnd). delayMs is the bounded wait window.
        void SetDispatch(const WorldPosition& requestEnd, const WorldPosition& dispatchEnd, float delayMs,
                         MovementPriority movePriority, MovementLifecycleKind kind, uint32 nowMs)
        {
            lastMoveShort = requestEnd;
            lastDispatchEnd = dispatchEnd;
            lastdelayTime = delayMs > 0.0f ? delayMs : 0.0f;
            priority = movePriority;
            lifecycleKind = kind;
            msTime = nowMs;
            lastDispatchEndPending = false;
        }

        void clearPathFailure()
        {
            failedPathMap = UINT32_MAX; failedPathInstance = 0;
            failedPathCellX = failedPathCellY = failedPathCellZ = 0;
            failedPathGeneration = 0; failedPathRetryUntil = 0;
            failedPathPartialOnly = false;
        }
        // A follow (or Set(NULL) from cast/stay) hands movement to another
        // owner: the lifecycle record no longer describes what the bot does.
        void Set(Unit* lastFollow)
        {
            setPath(TravelPath());
            this->lastFollow = lastFollow;
            clearLifecycle();
        }

        void setPath(TravelPath path) { lastPath = path; }

        // MOVEMENT_LIFECYCLE_20261001: mod-playerbots signature. Records the
        // destination, the wait window (ms) and the priority of a move that
        // was issued outside DispatchMovement (JumpTo, ported callers).
        // A delay of 0 releases the wait while keeping the destination for
        // IsDuplicateMove, as the porting code expects when it "zeroes" it.
        void Set(uint32 mapId, float x, float y, float z, float o, float delay,
                 MovementPriority movePriority = MovementPriority::MOVEMENT_NORMAL)
        {
            WorldPosition const dest(mapId, x, y, z, o);
            SetDispatch(dest, dest, delay, movePriority, MovementLifecycleKind::POINT, WorldTimer::getMSTime());
        }

        // MOVEMENT_LIFECYCLE_20261001 lifecycle record. Read through
        // MovementAction::IsWaitingForLastMove / IsDuplicateMove, which also
        // check the live MoveSpline so a finished, interrupted or replaced
        // move never keeps a stale wait.
        MovementLifecycleKind lifecycleKind = MovementLifecycleKind::NONE;
        MovementPriority priority = MovementPriority::MOVEMENT_IDLE;
        uint32 msTime = 0;          // WorldTimer::getMSTime() at dispatch
        float lastdelayTime = 0.0f; // bounded wait window in ms
        WorldPosition lastDispatchEnd; // final vertex of the launched spline
        // lastDispatchEnd is the intended end, not yet read back from the live
        // spline (its lock was busy at launch); adopted on the first read.
        bool lastDispatchEndPending = false;
    public:
        std::vector<uint32> taxiNodes;
        ObjectGuid taxiMaster;
        Unit* lastFollow;
        uint32 lastAreaTrigger;
        uint32 lastTransportEntry = 0;
        // Transport leg recorded at boarding: where the vessel stops for us
        // (last NODE_TRANSPORT point of the leg) and where we step off.
        WorldPosition transportLegDock;
        WorldPosition transportLegExit;
        time_t lastFlee;
        // Number of flee actions dispatched in quick succession (within returnDelay of each
        // other). Used to detect a "subsequent" flee loop so spellcasting can take priority.
        uint32 fleeCount;
        // Wall-clock of the last dispatched flee, used to decide whether the next flee is
        // "subsequent" (close in time) or a fresh flee (window lapsed -> count resets).
        time_t lastFleeAttempt;
        TravelPath lastPath;
        WorldPosition lastMoveShort;
        time_t nextTeleport;
        uint32 failedPathMap = UINT32_MAX, failedPathInstance = 0;
        int32 failedPathCellX = 0, failedPathCellY = 0, failedPathCellZ = 0;
        uint32 failedPathGeneration = 0, failedPathRetryUntil = 0;
        // MOVEMENT_LIFECYCLE_20261001: the recorded failure is a failed
        // TravelNode route for which a bounded partial leg did succeed. While
        // failedPathRetryUntil runs, MoveTo2 skips the route search for this
        // destination cell and only asks the native PathFinder for the next
        // leg; when that fails too it becomes a plain (blocking) failure.
        bool failedPathPartialOnly = false;
        Event moveEvent;
    };

    class LastMovementValue : public ManualSetValue<LastMovement&>
    {
    public:
        LastMovementValue(PlayerbotAI* ai) : ManualSetValue<LastMovement&>(ai, data) {}
    private:
        LastMovement data = LastMovement();
    };

    class StayTimeValue : public ManualSetValue<time_t>
    {
    public:
        StayTimeValue(PlayerbotAI* ai) : ManualSetValue<time_t>(ai, 0) {}
    };

    class LastLongMoveValue : public CalculatedValue<WorldPosition>
    {
    public:
        LastLongMoveValue(PlayerbotAI* ai) : CalculatedValue<WorldPosition>(ai, "last long move", 30) {}

        WorldPosition Calculate() override;
    };


    class HomeBindValue : public CalculatedValue<WorldPosition>
    {
    public:
        HomeBindValue(PlayerbotAI* ai) : CalculatedValue<WorldPosition>(ai, "home bind", 30) {}

        WorldPosition Calculate() override;

        virtual std::string Format() override;
    };
}
