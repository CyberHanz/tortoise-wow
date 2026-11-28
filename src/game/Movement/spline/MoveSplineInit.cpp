/*
 * Copyright (C) 2005-2013 MaNGOS <http://getmangos.com/>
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

#include "MoveSplineInit.h"
#include "DetailedWorkDiagnostics.h"
#include <cmath>
#include <atomic>
#include "MoveSpline.h"
#include "packet_builder.h"
#include "Unit.h"
#include "Transport.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Map.h"
#include "Anticheat.h"
#include "WorldPacket.h"

#include "Anticheat/Movement/Movement.hpp"
#include "Player.h"            // DRT_FALL_FIX
#include "WorldSession.h"      // DRT_FALL_FIX

namespace Movement
{
UnitMoveType SelectSpeedType(uint32 moveFlags)
{
    if (moveFlags & MOVEFLAG_SWIMMING)
    {
        if (moveFlags & MOVEFLAG_BACKWARD /*&& speed_obj.swim >= speed_obj.swim_back*/)
            return MOVE_SWIM_BACK;
        else
            return MOVE_SWIM;
    }
    else if (moveFlags & MOVEFLAG_WALK_MODE)
    {
        // if ( speed_obj.run > speed_obj.walk )
        return MOVE_WALK;
    }
    else if (moveFlags & MOVEFLAG_BACKWARD /*&& speed_obj.run >= speed_obj.run_back*/)
        return MOVE_RUN_BACK;

    return MOVE_RUN;
}


void MoveSplineInit::Move(PathFinder const* pfinder)
{
    MovebyPath(pfinder->getPath());
    if (pfinder->GetTransport())
        SetTransport(pfinder->GetTransport()->GetGUIDLow());
    if (pfinder->getPathType() & PATHFIND_FLYPATH)
        SetFly();
}

// Splines carry only the low guid of their transport.
//  - Ships (MO transports) live in the global holder, exactly as before.
//  - Elevators/trams (type 11) are grid objects and are not in it. Without the
//    extra lookups every spline of an elevator passenger (stop, facing, ...)
//    would resolve to "no transport", drop the passenger in Launch() and treat
//    its transport-relative points as world coordinates.
Transport* FindSplineTransport(Unit& unit, uint32 transportLowGuid)
{
    // The transport the unit is riding: the common case, and never ambiguous.
    if (Transport* current = unit.GetTransport())
        if (current->GetGUIDLow() == transportLowGuid)
            return current;

    if (Transport* ship = HashMapHolder<Transport>::Find(ObjectGuid(HIGHGUID_MO_TRANSPORT, transportLowGuid)))
        return ship;

    // An elevator the unit is not (or no longer) a passenger of, e.g. a pet
    // following its owner onto one. Elevators are static `gameobject` spawns,
    // so the spawn data gives the entry needed to build the full guid.
    if (GameObjectData const* data = sObjectMgr.GetGOData(transportLowGuid))
        if (Map* map = unit.FindMap())
            return map->GetTransport(ObjectGuid(HIGHGUID_GAMEOBJECT, data->id, transportLowGuid));

    return nullptr;
}

// A map can change workers between ticks. Per-thread counters can repeat an
// ID for the same unit after that handoff, confusing client movement tracking.
static std::atomic<uint32> splineCounter{1};

int32 MoveSplineInit::Launch()
{
    DetailedWork::Scope launchWork(DetailedWork::SplineLaunch, unit.GetGUIDLow());
    float realSpeedRun = 0.0f;
    MoveSpline& move_spline = *unit.movespline;

    Transport* newTransport = nullptr;
    if (args.transportGuid)
        newTransport = FindSplineTransport(unit, args.transportGuid);

    // DRT_FALL_FIX (2026-10-17): a playerbot riding a MOVING elevator/tram
    // (type 11, ElevatorTransport) is not taken off it by a world-space spline
    // (follow, point, path, jump, ...). Below, such a spline would call
    // RemovePassenger() and run in world coordinates while the car drives on
    // (Deeprun ~42 yd/s), leaving the bot behind in the tunnel. Unchanged:
    // creatures, pets, real clients (never elevator passengers), stop
    // splines, splines that carry the car's guid, and cars parked at a stop.
    // Disembarking removes the passenger before its spline, so it still works.
    // Ships are the next guard.
    if (!args.flags.done && unit.IsPlayer())
    {
        if (Transport* riding = unit.GetTransport())
        {
            ElevatorTransport const* car = dynamic_cast<ElevatorTransport const*>(riding);
            if (riding != newTransport && car && car->IsMovingNow())
            {
                Player const& bot = static_cast<Player const&>(unit);
                if (bot.GetSession() && !bot.GetSession()->GetSocket())
                {
                    return 0;
                }
            }

            // A playerbot already registered on a boat or zeppelin stays a
            // passenger when the spline has no transport. Removing it here
            // left the bot in the water while the ship sailed on. Stop
            // splines, splines that carry this ship, elevators, creatures
            // and real clients still fall through. Walking off removes the
            // passenger before its own spline, so that path is unchanged.
            if (riding != newTransport && riding->GetObjectGuid().IsMOTransport())
            {
                Player const& bot = static_cast<Player const&>(unit);
                if (bot.GetSession() && !bot.GetSession()->GetSocket())
                    return 0;
            }
        }
    }
    Vector3 real_position(unit.GetPositionX(), unit.GetPositionY(), unit.GetPositionZ());
    // there is a big chance that current position is unknown if current state is not finalized, need compute it
    // this also allows calculate spline position and update map position in much greater intervals
    if (!move_spline.Finalized())
    {
        real_position = move_spline.ComputePosition();
        Transport* oldTransport = nullptr;
        if (move_spline.GetTransportGuid())
            oldTransport = FindSplineTransport(unit, move_spline.GetTransportGuid());
        if (oldTransport)
            oldTransport->CalculatePassengerPosition(real_position.x, real_position.y, real_position.z);
    }
    if (newTransport)
        newTransport->CalculatePassengerOffset(real_position.x, real_position.y, real_position.z);

    bool const pathWasEmpty = args.path.empty();
    if (pathWasEmpty)
    {
        // should i do the things that user should do?
        MoveTo(real_position);
    }

    // corrent first vertex
    args.path[0] = real_position;
    bool hasMovement = false;
    Vector3 previous = args.path.front();
    for (Vector3 const& point : args.path)
    {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
        {
            sLog.outError("MoveSplineInit::Launch rejected non-finite path for %s", unit.GetGuidStr().c_str());
            return 0;
        }
        hasMovement = hasMovement || (point - previous).squaredMagnitude() > 0.0001f;
        previous = point;
    }
    // Facing/stop/cyclic splines are legitimate without displacement.
    if (!hasMovement && !pathWasEmpty && !args.flags.done && !args.flags.cyclic && !args.flags.isFacing())
    {
        unit.StopMoving();
        return 0;
    }
    uint32 moveFlags = unit.m_movementInfo.GetMovementFlags();
    uint32 oldMoveFlags = moveFlags;
    if (args.flags.done)
    {
        args.flags = MoveSplineFlag::Done;
        moveFlags &= ~(MOVEFLAG_SPLINE_ENABLED | MOVEFLAG_MASK_MOVING);
    }
    else
    {
        moveFlags |= (MOVEFLAG_SPLINE_ENABLED | MOVEFLAG_FORWARD);

        if (args.flags.runmode)
            moveFlags &= ~MOVEFLAG_WALK_MODE;
        else
            moveFlags |= MOVEFLAG_WALK_MODE;
    }

    if (newTransport)
        moveFlags |= MOVEFLAG_ONTRANSPORT;
    else
        moveFlags &= ~MOVEFLAG_ONTRANSPORT;

    if (args.velocity == 0.f)
        realSpeedRun = args.velocity = unit.GetSpeed(SelectSpeedType(moveFlags));
    else
        realSpeedRun = unit.GetSpeed(MOVE_RUN);

    if (!args.Validate(&unit))
        return 0;

    args.splineId = splineCounter.fetch_add(1, std::memory_order_relaxed);

    // A replacement cannot inherit this Unit update's previous arrival credit.
    if (args.flags.done)
        unit.InvalidateMotionTime();
    else
        unit.ClearSplineArrivalIdle();

    /*if (Player* pPlayer = unit.ToPlayer())
        pPlayer->GetCheatData()->ResetJumpCounters();*/

    unit.m_movementInfo.SetMovementFlags((MovementFlags)moveFlags);
    move_spline.SetMovementOrigin(movementType);
    move_spline.Initialize(args);
    
    WorldPacket data(SMSG_MONSTER_MOVE, 64);
    data << unit.GetPackGUID();

    if (newTransport)
    {
        data.SetOpcode(SMSG_MONSTER_MOVE_TRANSPORT);
        data << newTransport->GetPackGUID();
    }

    if (unit.GetTransport() && unit.GetTransport() != newTransport)
    {
        // TEMP ELEV_LEG_DIAG (2026-10-04): log only. Names the spline that takes
        // a player off an elevator (type 11) passenger list. Remove afterwards.
        if (unit.IsPlayer() && !unit.GetTransport()->GetObjectGuid().IsMOTransport())
            Log::Instance().out(LOG_BOT_DIAG, "ELEV_LEG_DIAG bot=%s site=MoveSplineInit::Launch ev=spline_detach origin=%s aboard=%u spline_transport_guid=%u stop=%u",
                unit.GetName(), movementType ? movementType : "none", unit.GetTransport()->GetEntry(),
                args.transportGuid, unsigned(args.flags.done));
        unit.GetTransport()->RemovePassenger(&unit);
    }
    if (newTransport && unit.GetTransport() != newTransport)
        newTransport->AddPassenger(&unit);

    // Stop packet
    if (args.flags.done)
    {
        data << real_position.x << real_position.y << real_position.z;
        data << move_spline.GetId();
        data << uint8(1); // MonsterMoveStop=1
    }
    else
        move_spline.setLastPointSent(PacketBuilder::WriteMonsterMove(move_spline, data));

    // Compress data or not ?
    bool compress = false;

    if (!args.flags.done && args.velocity > 4 * realSpeedRun)
        compress = true;
    else if ((data.wpos() + 2) > 0x10)
        compress = true;
    else if (oldMoveFlags & MOVEFLAG_ROOT)
        compress = true;
    // Since packet size is stored with an uint8, packet size is limited for compressed packets
    if ((data.wpos() + 2) > 0xFF)
        compress = false;

    MovementData mvtData(compress ? nullptr : &unit);
    // Nostalrius: client has a hardcoded limit to spline movement speed : 4*runSpeed.
    // We need to fix this, in case of charges for example (if character has movement slowing effects)
    if (args.velocity > 4 * realSpeedRun && !args.flags.done) // From client
        mvtData.SetUnitSpeed(SMSG_SPLINE_SET_RUN_SPEED, unit.GetObjectGuid(), args.velocity);
    if ((oldMoveFlags & MOVEFLAG_ROOT) && !args.flags.done)
        mvtData.SetSplineOpcode(SMSG_SPLINE_MOVE_UNROOT, unit.GetObjectGuid());
    if (oldMoveFlags & MOVEFLAG_WALK_MODE && !(moveFlags & MOVEFLAG_WALK_MODE)) // Switch to run mode
        mvtData.SetSplineOpcode(SMSG_SPLINE_MOVE_SET_RUN_MODE, unit.GetObjectGuid());
    if (moveFlags & MOVEFLAG_WALK_MODE && !(oldMoveFlags & MOVEFLAG_WALK_MODE)) // Switch to walk mode
        mvtData.SetSplineOpcode(SMSG_SPLINE_MOVE_SET_WALK_MODE, unit.GetObjectGuid());
        
    mvtData.AddPacket(data);
    // Do not forget to restore velocity after movement !
    if (args.velocity > 4 * realSpeedRun && !args.flags.done)
        mvtData.SetUnitSpeed(SMSG_SPLINE_SET_RUN_SPEED, unit.GetObjectGuid(), realSpeedRun);

    // Restore correct walk mode for players
    if (unit.GetTypeId() == TYPEID_PLAYER && (moveFlags & MOVEFLAG_WALK_MODE) != (oldMoveFlags & MOVEFLAG_WALK_MODE))
        mvtData.SetSplineOpcode(oldMoveFlags & MOVEFLAG_WALK_MODE ? SMSG_SPLINE_MOVE_SET_WALK_MODE : SMSG_SPLINE_MOVE_SET_RUN_MODE, unit.GetObjectGuid());

    if (compress)
    {
        WorldPacket data2;
        if (mvtData.BuildPacket(data2)) {
            unit.SendMovementMessageToSet(std::move(data2), true);
        }
        else {
            sLog.outError("[MoveSplineInit] Unable to compress move packet, move spline not sent");
        }
    }
    
    return move_spline.Duration();
}

MoveSplineInit::MoveSplineInit(Unit& m, const char* mvtType) : unit(m), movementType(mvtType)
{
    // mix existing state into new
    args.flags.runmode = !unit.m_movementInfo.HasMovementFlag(MOVEFLAG_WALK_MODE);
    args.flags.flying = unit.m_movementInfo.HasMovementFlag((MovementFlags)(MOVEFLAG_FLYING | MOVEFLAG_LEVITATING));
}

void MoveSplineInit::SetFacingGUID(uint64 guid)
{
    args.flags.EnableFacingTarget();
    args.facing.target = guid;
}

void MoveSplineInit::SetFacing(float angle)
{
    args.facing.angle = G3D::wrap(angle, 0.f, (float)G3D::twoPi());
    args.flags.EnableFacingAngle();
}
}
