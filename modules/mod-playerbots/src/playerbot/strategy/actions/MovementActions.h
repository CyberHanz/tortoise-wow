#pragma once

#include "playerbot/strategy/Action.h"
#include "playerbot/strategy/NamedObjectContext.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/TravelNode.h"
#include "Movement/WaypointMovementGenerator.h"
#include "playerbot/strategy/values/HazardsValue.h"
#include "playerbot/strategy/values/LastMovementValue.h"
#include <functional>

// MOVEMENT_LIFECYCLE_20261001: MovementPriority is defined in
// LastMovementValue.h (included above), because LastMovement stores it now.
// Arbitration: a recorded, still-running move of priority P makes
// IsWaitingForLastMove(Q) answer true for Q <= P until its bounded wait window
// lapses or its spline finishes/is replaced. Ported priority callers (MoveTo
// with a MovementPriority, JumpTo) are refused while waiting, as upstream.
// Native MoveTo callers keep their old contract and are only held back by a
// strictly higher-priority move.

namespace ai
{
    // TEMP TD31-DIAG: which branch of ResolveMovePath produced the path.
    // Diagnostics only; reported by the IF AH abnormal-path log in MoveTo2.
    enum class ResolvePathOrigin : uint8
    {
        UNKNOWN              = 0, // not set / empty path returned (TD28)
        EARLY_LASTPATH       = 1, // early return of lastPath (same destination)
        REPLACED_BY_LASTPATH = 2, // fresh path replaced by lastPath (ends closer)
        FRESH_FULLPATH       = 3, // sTravelNodeMap.getFullPath (node route)
        FRESH_NAVMESH        = 4, // WorldPosition::getPathTo (navmesh only)
        SYNTHETIC            = 5, // no path: single end point added
        PARTIAL_FALLBACK     = 6  // MOVEMENT_LIFECYCLE_20261001: bounded native PathFinder leg
    };

    class MovementAction : public Action
    {
    public:
        MovementAction(PlayerbotAI* ai, std::string name) : Action(ai, name) {}

        static bool MinimalMove(PlayerbotAI* ai);
        static bool UseTaxi(PlayerbotAI* ai, uint32 entry = 0, bool needNpc = true,
            Creature* sourceNpc = nullptr);
        static bool UseTransport(PlayerbotAI* ai, uint32 entry, WorldPosition dockPosition, WorldPosition exitPosition,
            bool doTeleport, bool* liftBoardingFailedAtDock = nullptr);

        // LEGACY_RECOVERY for an autonomous boat/zeppelin passenger without a
        // recorded leg. Called from WaitForTransport and, independently of the
        // action queue, from PlayerbotAI::UpdateAI.
        enum class LegacyTransportRecovery : uint8 { NotApplicable, Waiting, Disembarked };
        static LegacyTransportRecovery TryLegacyTransportRecovery(PlayerbotAI* ai);
    protected:
        static bool MoveOnTransport(PlayerbotAI* ai, GenericTransport* transport, bool doTeleport);
        static bool MoveOffTransport(PlayerbotAI* ai, WorldPosition exitPos, bool doTeleport);

        bool ChaseTo(WorldObject *obj, float distance = 0.0f, float angle = 0.0f);
        bool MoveNear(uint32 mapId, float x, float y, float z, float distance = sPlayerbotAIConfig.contactDistance);
        bool FlyDirect(const WorldPosition &startPosition,  const WorldPosition &endPosition , WorldPosition& movePosition, TravelPath movePath);

        inline bool MoveTo(const WorldLocation& location, bool idle = false, bool react = false, bool noPath = false, bool ignoreEnemyTargets = false)
        {
           return MoveTo(location.mapid, location.coord_x, location.coord_y, location.coord_z, idle, react, noPath, ignoreEnemyTargets);
        }



        bool WaitForTransport();


        TravelPath ResolveMovePath(const WorldPosition& startPosition,
            const WorldPosition& endPosition,
            Unit* mover,
            LastMovement& lastMove,
            bool* rawPathFailed = nullptr,
            ResolvePathOrigin* pathOrigin = nullptr,
            route_safety::Context const* safety = nullptr);

        bool HandleSpecialMovement(TravelPath& path);

        void UpdateFlyingState(WorldPosition& movePosition,
            float totalDistance,
            float originalZ,
            float maxDist,
            bool isWalking);

        // MOVEMENT_LIFECYCLE_20261001: requestEnd (the caller's destination)
        // is recorded in LastMovement together with the launched spline end.
        // BOT_STEEP_SLOPES_C1_20261002: false only when a pathfinding point
        // dispatch started no spline while AiPlayerbot.ExcludeSteepSlopes is on.
        bool DispatchMovement(TravelPath movePath, bool generatePath, bool masterWalking,
                              const WorldPosition* requestEnd = nullptr, LastMovement* lastMoveRecord = nullptr,
                              route_safety::Context const* safety = nullptr);

        Unit* GetMover(Player* bot);

        bool MoveTo2(const WorldPosition& endPos, bool idle = false, bool react = false, bool noPath = false, bool ignoreEnemyTargets = false);
        bool TryDangerEscape(route_safety::Context const& safety, LastMovement& lastMove, bool respectFreeMove = false);

        bool MoveTo(uint32 mapId, float x, float y, float z, bool idle = false, bool react = false, bool noPath = false, bool ignoreEnemyTargets = false);

        // mod-playerbots carries four more arguments on this call.
        // exact_waypoint, lessDelay and backwards have no counterpart in this
        // generator and are dropped. normal_only maps onto noPath, which is the
        // same request: do not route, go straight.
        // MOVEMENT_LIFECYCLE_20261001: the priority is honoured - the move is
        // refused while IsDuplicateMove / IsWaitingForLastMove(priority) hold,
        // and a dispatched move is recorded with this priority.
        bool MoveTo(uint32 mapId, float x, float y, float z, bool idle, bool react,
                    bool normal_only, bool /*exact_waypoint*/,
                    MovementPriority priority, bool /*lessDelay*/ = false,
                    bool /*backwards*/ = false);

        // MOVEMENT_LIFECYCLE_20261001: true while the recorded move to (x,y,z)
        // is still in flight (its spline has not finished and was not replaced),
        // so re-issuing it would only restart the same motion.
        bool IsDuplicateMove(float x, float y, float z);
        bool MoveTo(Unit* target, float distance = 0.0f);

        // mod-playerbots spelling: jump the bot to a point. Sits on
        // MotionMaster::MoveJump rather than on JumpAction::JumpTowards, which
        // belongs to a different action class and cannot be reached from here.
        // The mapId is accepted and ignored - a jump never leaves the map, and
        // ported callers pass it because their MoveTo takes one.
        // MOVEMENT_LIFECYCLE_20261001: gated and recorded with its priority.
        bool JumpTo(uint32 mapId, float x, float y, float z,
                    MovementPriority priority = MovementPriority::MOVEMENT_NORMAL);

        // MOVEMENT_LIFECYCLE_20261001: mod-playerbots semantics - a recorded
        // move of priority >= the asked priority is waited for while its
        // bounded window (travel time, capped at MaxWaitForMove) runs.
        // Lifecycle-aware, unlike upstream: the wait ends at once when the
        // recorded spline has finished, was interrupted or was replaced
        // (stop, root, cast, follow, teleport, map change), so a leftover wait
        // can no longer refuse the NEXT leg while the bot stands still - the
        // failure the porting module documents against its upstream.
        bool IsWaitingForLastMove(MovementPriority priority = MovementPriority::MOVEMENT_NORMAL);
        bool MoveNear(WorldObject* target, float distance = sPlayerbotAIConfig.contactDistance);
        bool MoveNear(WorldObject* target, float distance, WorldPosition& contact,
            std::function<bool(WorldPosition const&)> const& acceptContact);
        float GetFollowAngle();
        bool CanFollow();
        bool Follow(Unit* target, float distance = 0);
        bool Follow(Unit* target, float distance, float angle);
        float MoveDelay(float distance);
        bool FollowOnTransport(Unit* target);

        void WaitForReach(float distance);
        void WaitForReach(const Movement::PointsArray& path);

        bool IsMovingAllowed(Unit* target);
        bool IsMovingAllowed(uint32 mapId, float x, float y, float z);
        // mod-playerbots also asks the question with no destination: may this
        // bot move at all right now. Answered against the bot's own position,
        // which is the part of the check that does not depend on a target.
        bool IsMovingAllowed();
        bool Flee(Unit *target);
        void ClearIdleState();
        void UpdateMovementState();

        bool isPossible() override;
        bool isUseful() override;

        void CreateWp(Player* wpOwner, float x, float y, float z, float o, uint32 entry, bool important = false);
        float GetAngle(const float x1, const float y1, const float x2, const float y2);

        // Used when this action is executed as a reaction
        bool ShouldReactionInterruptCast() const override { return true; }
        bool ShouldReactionInterruptMovement() const override { return true; }

        // MOVEMENT_LIFECYCLE_20261001 helpers. The *Cached forms take the
        // already fetched LastMovement so one MoveTo pays one context lookup.
        bool IsWaitingForLastMoveCached(LastMovement& lastMove, MovementPriority priority, uint32 nowMs);
        bool IsDuplicateMoveCached(LastMovement& lastMove, float x, float y, float z);
        // The recorded move is still what the bot's MoveSpline is executing.
        bool IsLifecycleMoveInFlight(LastMovement& lastMove);
        // Keep a valid running non-combat move toward the same destination.
        bool TryContinueRunningMove(LastMovement& lastMove, const WorldPosition& endPos, bool idle, bool react);
        // Bounded native-PathFinder leg toward endPos; empty when not valid.
        TravelPath ResolvePartialFallbackPath(const WorldPosition& startPos, const WorldPosition& endPos);
        bool playerDirectedMovement = false; // Set by the action issuing the request.

        // Priority recorded by DispatchMovement for the move being issued.
        MovementPriority requestPriority = MovementPriority::MOVEMENT_IDLE; // IDLE = native caller

    private:
        bool IsValidPosition(const WorldPosition& position, const WorldPosition& visibleFromPosition);
        bool IsHazardNearPosition(const WorldPosition& position, HazardPosition* outHazard = nullptr);
        bool GeneratePathAvoidingHazards(std::vector<WorldPosition>& movePath);
    };

    class FleeAction : public MovementAction
    {
    public:
        FleeAction(PlayerbotAI* ai, float distance = sPlayerbotAIConfig.spellDistance) : MovementAction(ai, "flee"), distance(distance) {}
        virtual bool Execute(Event& event) override;

    private:
        float distance;
    };

    class FleeWithPetAction : public MovementAction
    {
    public:
        FleeWithPetAction(PlayerbotAI* ai) : MovementAction(ai, "flee with pet") {}
        virtual bool Execute(Event& event) override;
    };

    class RunAwayAction : public MovementAction
    {
    public:
        RunAwayAction(PlayerbotAI* ai) : MovementAction(ai, "runaway") {}
        virtual bool Execute(Event& event) override;
    };

    class MoveToLootAction : public MovementAction
    {
    public:
        MoveToLootAction(PlayerbotAI* ai) : MovementAction(ai, "move to loot") {}
        virtual bool Execute(Event& event) override;
    };

    class MoveOutOfEnemyContactAction : public MovementAction
    {
    public:
        MoveOutOfEnemyContactAction(PlayerbotAI* ai) : MovementAction(ai, "move out of enemy contact") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    class SetFacingTargetAction : public Action
    {
    public:
        SetFacingTargetAction(PlayerbotAI* ai) : Action(ai, "set facing") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
        virtual bool isPossible() override;
    };

    class SetBehindTargetAction : public MovementAction
    {
    public:
        SetBehindTargetAction(PlayerbotAI* ai) : MovementAction(ai, "set behind") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
        virtual bool isPossible() override;
    };

    class MoveOutOfCollisionAction : public MovementAction
    {
    public:
        MoveOutOfCollisionAction(PlayerbotAI* ai) : MovementAction(ai, "move out of collision") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    class MoveRandomAction : public MovementAction
    {
    public:
        MoveRandomAction(PlayerbotAI* ai) : MovementAction(ai, "move random") {}
        virtual bool Execute(Event& event) override;
        virtual bool isUseful() override;
    };

    class MoveToAction : public MovementAction, public Qualified
    {
    public:
        MoveToAction(PlayerbotAI* ai, std::string name = "move to") : MovementAction(ai, "name"), Qualified() {}
        virtual bool Execute(Event& event) override;
    };

    class JumpAction : public MovementAction, public Qualified
    {
    public:
        JumpAction(PlayerbotAI* ai) : MovementAction(ai, "jump"), Qualified() {}
        bool Execute(Event& event) override;
        bool isUseful() override;

        static WorldPosition CalculateJumpParameters(const WorldPosition& src, Unit* jumper, float angle, float vSpeed, float hSpeed, float &timeToLand, float &distanceToLand, float &maxHeight, bool &goodLanding, std::vector<WorldPosition> &path, float maxJumpHeight = sPlayerbotAIConfig.jumpHeightLimit);

    private:
        bool DoJump(const WorldPosition& dest, const WorldPosition& highestPoint, float angle, float vSpeed, float hSpeed, float timeToLand, float distanceToLand, float maxHeight, bool goodLanding, bool jumpInPlace, bool jumpBackward, bool showOnly);
        bool JumpTowards(const WorldPosition& src, const WorldPosition& dest, Unit* jumper, float jumpSpeed, bool preSetLanding = false);
        static float CalculateJumpTime(float srcZ, float destZ, float vSpeed, float hSpeed, float distance);
        static float CalculateJumpTime(float z_diff, float vSpeed, bool ascending);

        WorldPosition GetPossibleJumpStartFor(const WorldPosition& src, const WorldPosition& dest, WorldPosition& possiblelanding, Unit* jumper, float &requiredSpeed, float distanceTo, float distanceFrom);
        WorldPosition GetPossibleJumpStartForInRange(const WorldPosition& src, const WorldPosition& dest, WorldPosition& possiblelanding, Unit* jumper, float& requiredSpeed, float distanceTo, float distanceFrom);
        bool CanJumpTo(const WorldPosition& src, const WorldPosition& dest, WorldPosition& possiblelanding, float& jumpAngle, Unit* jumper, float jumpSpeed, float maxDistance = 10.0f);
        bool CanWalkTo(const WorldPosition& src, const WorldPosition& dest, Unit* jumper, float maxDistance = sPlayerbotAIConfig.sightDistance);
        bool IsJumpFasterThanWalking(const WorldPosition& src, const WorldPosition& dest, const WorldPosition& jumpLanding, Unit* jumper, float maxDistance = sPlayerbotAIConfig.sightDistance);

        static bool IsJumpSafe(const WorldPosition& src, const WorldPosition& dest, Unit* jumper);
        static bool CanLand(const WorldPosition& dest, Unit* jumper);
        static bool IsNotMagmaSlime(const WorldPosition& dest, Unit* jumper);
    };
}
