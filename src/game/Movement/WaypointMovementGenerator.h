/*
 * Copyright (C) 2005-2011 MaNGOS <http://getmangos.com/>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#ifndef MANGOS_WAYPOINTMOVEMENTGENERATOR_H
#define MANGOS_WAYPOINTMOVEMENTGENERATOR_H

/** @page PathMovementGenerator is used to generate movements
 * of waypoints and flight paths.  Each serves the purpose
 * of generate activities so that it generates updated
 * packets for the players.
 */

#include "MovementGenerator.h"
#include "WaypointManager.h"

#include "Player.h"

#include <vector>
#include <set>

#define FLIGHT_TRAVEL_UPDATE  100
#define STOP_TIME_FOR_PLAYER  (30 * IN_MILLISECONDS)
// WAYPOINT_ZERO_DIST_20261025: a waypoint closer than this (3D, squared yd)
// to the creature counts as reached without a spline. Same threshold as the
// displacement guard in MoveSplineInit::Launch (0.01 yd), so every move that
// guard would reject is handled here and every other move is unchanged.
#define WAYPOINT_ZERO_DIST_SQ           0.0001f
// WAYPOINT_ZERO_DIST_20261025: pause applied when a whole path lap was
// completed by zero-distance arrivals only (no real move, no wait time).
#define WAYPOINT_ZERO_DIST_LAP_PAUSE    (1 * IN_MILLISECONDS)

struct CreatureGroupMember;

template<class T, class P>
class PathMovementBase
{
    public:
        PathMovementBase() : i_currentNode(0) {}
        virtual ~PathMovementBase() {};

        bool MovementInProgress(void) const { return (i_currentNode+1) < i_path->size(); }

        // template pattern, not defined .. override required
        void LoadPath(T &);
        uint32 GetCurrentNode() const { return i_currentNode; }

    protected:
        P i_path;
        uint32 i_currentNode;
};

/** WaypointMovementGenerator loads a series of way points
 * from the DB and apply it to the creature's movement generator.
 * Hence, the creature will move according to its predefined way points.
 */

template<class T>
class WaypointMovementGenerator;

template<>
class WaypointMovementGenerator<Creature>
: public MovementGeneratorMedium< Creature, WaypointMovementGenerator<Creature> >,
  public PathMovementBase<Creature, WaypointPath const*>
{
    public:
        // WAYPOINT_ZERO_DIST_20261025: zero-distance arrival state initialised.
        explicit WaypointMovementGenerator(Creature &, bool repeating = true) : i_nextMoveTime(0), m_isArrivalDone(false), m_repeating(repeating), m_isWandering(false), m_lastReachedWaypoint(0), m_PathOrigin(PATH_NO_PATH), m_zeroDistArrivalPending(false), m_zeroDistChain(0) {}
        ~WaypointMovementGenerator() { i_path = nullptr; }
        void Initialize(Creature &u);
        void Interrupt(Creature &);
        void Finalize(Creature &);
        void Reset(Creature &u);
        bool Update(Creature &u, const uint32 &diff);
        void InitializeWaypointPath(Creature& creature, uint32 startPoint, WaypointPathOrigin wpSource, uint32 initialDelay, uint32 overwriteGuid, uint32 overwriteEntry, bool repeat);

        MovementGeneratorType GetMovementGeneratorType() const override { return WAYPOINT_MOTION_TYPE; }

        // now path movement implementation
        bool GetResetPosition(Creature&, float& x, float& y, float& z);
        uint32 getLastReachedWaypoint() const { return m_lastReachedWaypoint; }
        void GetPathInformation(WaypointPathOrigin& wpOrigin) const { wpOrigin = m_PathOrigin; }
        void GetPathInformation(std::ostringstream& oss) const;
        // Read-only view of the path this generator actually runs (may be null).
        WaypointPath const* GetLoadedPath() const { return i_path; }
        bool SetNextWaypoint(uint32 pointId);

        void AddPauseTime(const int32& waitTimeDiff)
        {
            if (i_nextMoveTime.GetExpiry() < waitTimeDiff)
                i_nextMoveTime.Reset(waitTimeDiff);
        }
    protected:
        void LoadPath(uint32 guid, uint32 entry, WaypointPathOrigin wpOrigin);
        void Stop(int32 time) { i_nextMoveTime.Reset(time);}

        bool Stopped() { return !i_nextMoveTime.Passed();}

        bool CanMove(int32 diff)
        {
            i_nextMoveTime.Update(diff);
            return i_nextMoveTime.Passed();
        }

        bool OnArrived(Creature&);
        void StartMove(Creature&);

        void StartMoveNow(Creature& creature)
        {
            i_nextMoveTime.Reset(0);
            StartMove(creature);
        }

        ShortTimeTracker i_nextMoveTime;
        bool m_isArrivalDone;
        bool m_repeating;
        bool m_isWandering;
        uint32 m_lastReachedWaypoint;
        WaypointPathOrigin m_PathOrigin;
        // WAYPOINT_ZERO_DIST_20261025: the current node is at the creature's
        // position; Update() runs the normal OnArrived() on the next tick
        // instead of waiting for a spline that MoveSplineInit refuses.
        bool m_zeroDistArrivalPending;
        // WAYPOINT_ZERO_DIST_20261025: zero-distance arrivals since the last
        // real spline or wait time; bounds degenerate repeating paths.
        uint32 m_zeroDistChain;
};

/** FlightPathMovementGenerator generates movement of the player for the paths
 * and hence generates ground and activities for the player.
 */
class FlightPathMovementGenerator : public MovementGeneratorMedium< Player, FlightPathMovementGenerator >, public PathMovementBase<Player,TaxiPathNodeList const*>
{
    public:
        explicit FlightPathMovementGenerator(TaxiPathNodeList const& pathnodes, uint32 startNode = 0)
        {
            i_path = &pathnodes;
            i_currentNode = startNode;
        }
        void Initialize(Player &);
        void Finalize(Player &);
        void Interrupt(Player &);
        void Reset(Player &, float modSpeed = 1.0f);
        bool Update(Player &, const uint32 &);
        MovementGeneratorType GetMovementGeneratorType() const override { return FLIGHT_MOTION_TYPE; }

        TaxiPathNodeList const& GetPath() { return *i_path; }
        uint32 GetPathAtMapEnd() const;
        bool HasArrived() const { return (i_currentNode >= i_path->size()); }
        void SetCurrentNodeAfterTeleport();
        void SkipCurrentNode() { ++i_currentNode; }
        void DoEventIfAny(Player& player, TaxiPathNodeEntry const& node, bool departure);
        bool GetResetPosition(Player&, float& x, float& y, float& z);
        void UpdateCurrentNode(uint32 newNode) { i_currentNode = newNode; }
};

class PatrolMovementGenerator : public MovementGeneratorMedium<Creature, PatrolMovementGenerator >
{
    public:
        explicit PatrolMovementGenerator(Creature& c) { ASSERT(InitPatrol(c)); }
        explicit PatrolMovementGenerator(ObjectGuid leader, CreatureGroupMember const* member) : _leaderGuid(leader), _groupMember(member) {}
        bool InitPatrol(Creature& c);

        void LoadPath(Creature &c);
        void Initialize(Creature &);
        void Finalize(Creature &);
        void Interrupt(Creature &);
        void Reset(Creature &);
        bool Update(Creature &, const uint32 &);
        void StartMove(Creature&);
        MovementGeneratorType GetMovementGeneratorType() const override { return PATROL_MOTION_TYPE; }

        bool GetResetPosition(Creature&, float& x, float& y, float& z);
    private:
        ObjectGuid _leaderGuid;
        CreatureGroupMember const* _groupMember;
};

#endif
