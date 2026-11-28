/*
 * Copyright (C) 2008-2014 TrinityCore <http://www.trinitycore.org/>
 * Copyright (C) 2005-2009 MaNGOS <http://getmangos.com/>
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef TRANSPORTS_H
#define TRANSPORTS_H

#include "GameObject.h"
#include "TransportMgr.h"
#include "MapManager.h"

struct CreatureData;

class Transport : public GameObject
{
        friend Transport* TransportMgr::CreateTransport(uint32);

    protected:
        // Ships are only created by TransportMgr; ElevatorTransport derives from this class.
        Transport();
    public:
        typedef std::set<WorldObject*> PassengerSet;

        ~Transport() override;

        void AddToWorld() override;
        void RemoveFromWorld() override;

        bool Create(uint32 guidlow, uint32 entry, uint32 mapid, float x, float y, float z, float ang, uint32 animprogress);
        void CleanupsBeforeDelete() override;

        void Update(uint32 update_diff, uint32 /*time_diff*/) override;

        void BuildUpdate(UpdateDataMapType& data_map);

        void AddPassenger(WorldObject* passenger);
        // cmangos passes a 2nd bool (advised, ignored).
        void AddPassenger(WorldObject* passenger, bool /*advised*/) { AddPassenger(passenger); }
        void RemovePassenger(WorldObject* passenger);
        PassengerSet const& GetPassengers() const { return _passengers; }

        /// This method transforms supplied transport offsets into global coordinates
        void CalculatePassengerPosition(float& x, float& y, float& z, float* o = nullptr) const
        {
            CalculatePassengerPosition(x, y, z, o, GetPositionX(), GetPositionY(), GetPositionZ(), GetOrientation());
        }

        /// This method transforms supplied global coordinates into local offsets
        void CalculatePassengerOffset(float& x, float& y, float& z, float* o = nullptr) const
        {
            CalculatePassengerOffset(x, y, z, o, GetPositionX(), GetPositionY(), GetPositionZ(), GetOrientation());
        }

        uint32 GetPathProgress() const { return _pathProgress; }
        uint32 GetPeriod() const { return GetUInt32Value(GAMEOBJECT_LEVEL); }
        void SetPeriod(uint32 period) { SetUInt32Value(GAMEOBJECT_LEVEL, period); }

        // Elevators have no transport template (no TaxiPath key frames).
        KeyFrameVec const& GetKeyFrames() const
        {
            static KeyFrameVec const noKeyFrames;
            return _transportInfo ? _transportInfo->keyFrames : noKeyFrames;
        }

        void UpdatePosition(float x, float y, float z, float o);

        TransportTemplate const* GetTransportTemplate() const { return _transportInfo; }

        static void CalculatePassengerPosition(float& x, float& y, float& z, float* o, float transX, float transY, float transZ, float transO)
        {
            float inx = x, iny = y, inz = z;
            if (o)
                *o = MapManager::NormalizeOrientation(transO + *o);

            x = transX + inx * std::cos(transO) - iny * std::sin(transO);
            y = transY + iny * std::cos(transO) + inx * std::sin(transO);
            z = transZ + inz;
        }

        static void CalculatePassengerOffset(float& x, float& y, float& z, float* o, float transX, float transY, float transZ, float transO)
        {
            if (o)
                *o = MapManager::NormalizeOrientation(*o - transO);

            z -= transZ;
            y -= transY;    // y = searchedY * std::cos(o) + searchedX * std::sin(o)
            x -= transX;    // x = searchedX * std::cos(o) + searchedY * std::sin(o + pi)
            // Inverse rotation without tan(): numerically stable at 90/270 degrees.
            float const cosO = std::cos(transO);
            float const sinO = std::sin(transO);
            float const inx = x;
            float const iny = y;
            x = inx * cosO + iny * sinO;
            y = iny * cosO - inx * sinO;
        }
        void UpdatePassengerPosition(WorldObject* object);
        void SendOutOfRangeUpdateToMap();
        void SendCreateUpdateToMap();
        void RemoveMapReference(Map* pMap) { m_maps.erase(pMap); }

    private:
        void MoveToNextWaypoint();
        float CalculateSegmentPos(float perc);
        bool TeleportTransport(uint32 newMapid, float x, float y, float z, float o);
    protected:
        void UpdatePassengerPositions(PassengerSet& passengers);
    private:
        void DoEventIfAny(KeyFrame const& node, bool departure);

        //! Helpers to know if stop frame was reached
        bool IsMoving() const { return _isMoving; }
        void SetMoving(bool val) { _isMoving = val; }

        TransportTemplate const* _transportInfo;

        KeyFrameVec::const_iterator _currentFrame;
        KeyFrameVec::const_iterator _nextFrame;
        ShortTimeTracker _positionChangeTimer;
        bool _isMoving;
        bool _pendingStop;

    // Access specifiers only: the declaration order of these members is
    // unchanged (the constructor's initializer list depends on it).
    protected:
        PassengerSet _passengers;
    private:
        PassengerSet::iterator _passengerTeleportItr;

        uint32 _creationTime;
    protected:
        uint32 _pathProgress;
    private:
        uint32 _startProgress;
    protected:
        std::unordered_set<Map*> m_maps;
};

/*
 * Elevators and trams: GAMEOBJECT_TYPE_TRANSPORT (11).
 *
 * Unlike ships they are ordinary grid spawns from `gameobject` (HIGHGUID_GAMEOBJECT,
 * owned by their grid, never registered in TransportMgr or the Transport holder)
 * and the client animates them by itself from TransportAnimation.dbc using the
 * server clock it is sent in the create block. This class only makes the server
 * agree with that animation: Update() places the object where the client shows
 * it and carries passengers along. Nothing sent to clients changes.
 *
 * It derives from Transport purely to reuse the passenger API (AddPassenger,
 * RemovePassenger, CalculatePassenger*); none of the ship path code runs for it.
 * GameObject::ToTransport() stays ship-only on purpose - use dynamic_cast or
 * Map::GetTransport() to get one.
 */
class ElevatorTransport : public Transport
{
    public:
        ElevatorTransport();
        ~ElevatorTransport() override;

        void AddToWorld() override;
        void RemoveFromWorld() override;

        void Update(uint32 update_diff, uint32 time_diff) override;

        TransportAnimation const* GetAnimationInfo() const { return m_animationInfo; }
        uint32 GetCurrentSeg() const { return m_currentSeg; }
        // DRT_FALL_FIX (2026-10-17): true while the last Update() moved the car,
        // false while it is parked at a stop (consecutive equal key frames).
        bool IsMovingNow() const { return m_movingNow; }

    private:
        TransportAnimation const* m_animationInfo;
        uint32 m_currentSeg;
        // DEEPRUN_LIVE_TELEMETRY: snapshot cadence and station transition state.
        uint32 m_telemetryLastWrite;
        uint32 m_telemetryStation;
        bool m_movingNow;   // DRT_FALL_FIX
        void WriteTelemetry(float targetX, float targetY, float targetZ, bool targetValid);
};

#endif
