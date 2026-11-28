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

#include "Common.h"
#include "Transport.h"
#include "Objects/Player.h"
#include "WorldSession.h"

#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <string>
#include "MapManager.h"
#include "ObjectMgr.h"
#include "Path.h"
#include "ScriptMgr.h"
#include "WorldPacket.h"
#include "DBCStores.h"
#include "World.h"
#include "GameObjectAI.h"
#include "MapReference.h"
#include "Player.h"
#include "Cell.h"
#include "CellImpl.h"
#include "Totem.h"
#include "GameObjectModel.h"
#include "ObjectAccessor.h"
#include "ScriptObjects.h"
#include "WorldSession.h"
#include <G3D/Vector3.h>
#include <G3D/Quat.h>
#include <G3D/Matrix3.h>
#include <cmath>
#include <unordered_map>


// DEEPRUN_LIVE_TELEMETRY: actual core state, never a browser-side simulation.
namespace
{
    constexpr uint32 DRT_MAP_ID = 369;
    constexpr uint32 DRT_ENTRY_FIRST = 176080;
    constexpr uint32 DRT_ENTRY_LAST = 176085;
    constexpr char DRT_STATE_PREFIX[] = "/home/hans/tortoise-wow/tmp/deeprun-tram-live-";
    constexpr char DRT_EVENTS_PATH[] = "/home/hans/tortoise-wow/tmp/deeprun-tram-events.jsonl";

    bool IsDeeprunTelemetryTransport(Transport const* t)
    {
        return t && t->GetMapId() == DRT_MAP_ID &&
            t->GetEntry() >= DRT_ENTRY_FIRST && t->GetEntry() <= DRT_ENTRY_LAST;
    }

    uint32 DeeprunStationFromY(float y)
    {
        if (y <= 100.0f) return 1;   // Ironforge end
        if (y >= 2400.0f) return 2;  // Stormwind end
        return 0;                    // tunnel / between stations
    }

    char const* DeeprunStationName(uint32 station)
    {
        return station == 1 ? "Ironforge" : station == 2 ? "Stormwind" : "Tunnel";
    }

    std::string DeeprunJsonEscape(std::string const& value)
    {
        std::string out;
        out.reserve(value.size() + 8);
        for (unsigned char c : value)
        {
            switch (c)
            {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20)
                    {
                        char buf[7];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
                        out += buf;
                    }
                    else out += char(c);
            }
        }
        return out;
    }

    bool IsDeeprunBotPassenger(Player const* player)
    {
        // Same core-side criterion already used by DeeprunTriggerDiag.h.
        return player && player->GetSession() && !player->GetSession()->GetSocket();
    }

    std::mutex& DeeprunEventMutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    void AppendDeeprunPassengerEvent(char const* eventType, Transport const* transport, Player const* player)
    {
        if (!IsDeeprunTelemetryTransport(transport) || !player) return;
        std::lock_guard<std::mutex> lock(DeeprunEventMutex());
        std::ofstream out(DRT_EVENTS_PATH, std::ios::app);
        if (!out) return;
        out << "{\"ts\":" << static_cast<long long>(std::time(nullptr))
            << ",\"type\":\"" << eventType << "\""
            << ",\"entry\":" << transport->GetEntry()
            << ",\"transport_guid\":" << transport->GetGUIDLow()
            << ",\"player_guid\":" << player->GetGUIDLow()
            << ",\"name\":\"" << DeeprunJsonEscape(player->GetName()) << "\""
            << ",\"bot\":" << (IsDeeprunBotPassenger(player) ? "true" : "false")
            << "}\n";
    }

    void AppendDeeprunArrival(Transport const* transport, uint32 station)
    {
        if (!IsDeeprunTelemetryTransport(transport)) return;
        std::lock_guard<std::mutex> lock(DeeprunEventMutex());
        std::ofstream out(DRT_EVENTS_PATH, std::ios::app);
        if (!out) return;
        out << "{\"ts\":" << static_cast<long long>(std::time(nullptr))
            << ",\"type\":\"arrival\""
            << ",\"station\":\"" << DeeprunStationName(station) << "\""
            << ",\"entry\":" << transport->GetEntry()
            << ",\"transport_guid\":" << transport->GetGUIDLow()
            << ",\"bots\":[";
        bool first = true;
        for (WorldObject* passenger : transport->GetPassengers())
        {
            Player* player = passenger ? passenger->ToPlayer() : nullptr;
            if (!player || !IsDeeprunBotPassenger(player)) continue;
            if (!first) out << ",";
            first = false;
            out << "{\"guid\":" << player->GetGUIDLow()
                << ",\"name\":\"" << DeeprunJsonEscape(player->GetName()) << "\"}";
        }
        out << "]}\n";
    }
}

Transport::Transport() : GameObject(),
    _transportInfo(nullptr), _isMoving(true), _pendingStop(false),
    _passengerTeleportItr(_passengers.begin()), _creationTime(0),
    _pathProgress(0), _startProgress(0)
{
    // Preserve GameObject's UPDATEFLAG_ALL | UPDATEFLAG_HAS_POSITION and add
    // the moving-transport clock. Replacing the inherited flags with only
    // UPDATEFLAG_TRANSPORT sent path progress without an initial XYZ position,
    // so 1.18 clients could not place or render any boat/zeppelin.
    m_updateFlag |= UPDATEFLAG_TRANSPORT;
}

Transport::~Transport()
{
    sObjectAccessor.RemoveObject(this);
    ASSERT(_passengers.empty());
    ASSERT(m_maps.empty());
}

void Transport::AddToWorld()
{
    if (m_model)
        GetMap()->InsertGameObjectModel(*m_model);

    Object::AddToWorld();

    // After Object::AddToWorld so that for initial state the GO is added to the world (and hence handled correctly)
    UpdateCollisionState();

    if (!i_AI)
        AIM_Initialize();
}

void Transport::RemoveFromWorld()
{
    RemoveAllDynObjects();

    if (m_model && GetMap()->ContainsGameObjectModel(*m_model))
        GetMap()->RemoveGameObjectModel(*m_model);

    Object::RemoveFromWorld();
}

bool Transport::Create(uint32 guidlow, uint32 entry, uint32 mapid, float x, float y, float z, float ang, uint32 animprogress)
{
    Relocate(x, y, z, ang);

    if (!IsPositionValid())
    {
        sLog.outError("Transport (GUID: %u) not created. Suggested coordinates isn't valid (X: %f Y: %f)",
                      guidlow, x, y);
        return false;
    }

    Object::_Create(guidlow, 0, HIGHGUID_MO_TRANSPORT);

    GameObjectInfo const* goinfo = sObjectMgr.GetGameObjectInfo(entry);

    if (!goinfo)
    {
        sLog.outErrorDb("Transport not created: entry in `gameobject_template` not found, guidlow: %u map: %u  (X: %f Y: %f Z: %f) ang: %f", guidlow, mapid, x, y, z, ang);
        return false;
    }

    m_goInfo = goinfo;

    TransportTemplate const* tInfo = sTransportMgr.GetTransportTemplate(entry);
    if (!tInfo)
    {
        sLog.outErrorDb("Transport %u (name: %s) will not be created, missing `transport_template` entry.", entry, goinfo->name.c_str());
        return false;
    }

    _transportInfo = tInfo;

    if (tInfo->keyFrames.size() < 2 || tInfo->pathTime < IN_MILLISECONDS)
    {
        sLog.outErrorDb("Transport %u (name: %s) has invalid generated timing (%u frame(s), %u ms period).",
            entry, goinfo->name.c_str(), uint32(tInfo->keyFrames.size()), tInfo->pathTime);
        return false;
    }

    // initialize waypoints
    _nextFrame = tInfo->keyFrames.begin();
    _currentFrame = _nextFrame++;

    // Moving transports use an absolute monotonic clock. This is the contract
    // used by both CMaNGOS and vMaNGOS: the client receives the same clock the
    // server uses to resolve the current DBC path frame, including after a map
    // transfer or a delayed world update.
    _creationTime = WorldTimer::getMSTime();
    _pathProgress = _currentFrame->ArriveTime;
    _startProgress = _pathProgress;
    SetObjectScale(goinfo->size);
    SetUInt32Value(GAMEOBJECT_FACTION, goinfo->faction);
    SetUInt32Value(GAMEOBJECT_FLAGS, goinfo->flags);
    SetPeriod(tInfo->pathTime);
    SetEntry(goinfo->id);
    SetDisplayId(goinfo->displayId);
    SetGoState(GO_STATE_READY);
    SetGoType(GAMEOBJECT_TYPE_MO_TRANSPORT);
    SetGoAnimProgress(animprogress);
    UpdateRotationFields(0.0f, 1.0f);

    sObjectAccessor.AddObject(this);
    return true;
}

void Transport::CleanupsBeforeDelete()
{
    while (!_passengers.empty())
    {
        WorldObject* obj = *_passengers.begin();
        RemovePassenger(obj);
    }

    GameObject::CleanupsBeforeDelete();
}

void Transport::Update(uint32 update_diff, uint32 /*time_diff*/)
{
    uint32 const positionUpdateDelay = 50;

    if (AI())
        AI()->UpdateAI(update_diff);
    else
        AIM_Initialize();

    if (GetKeyFrames().size() <= 1)
        return;

    uint32 const currentMsTime = WorldTimer::getMSTimeDiffToNow(_creationTime) + _startProgress;
    if (_pathProgress >= currentMsTime)
        return;

    uint32 const diff = currentMsTime - _pathProgress;
    if (IsMoving() || !_pendingStop)
        _pathProgress = currentMsTime;

    uint32 const pathProgress = _pathProgress % GetPeriod();

    // Set current waypoint
    // Desired outcome: _currentFrame->DepartureTime < _pathProgress < _nextFrame->ArriveTime
    // ... arrive | ... delay ... | departure
    //      event /         event /
    size_t frameSearchCount = 0;
    for (;;)
    {
        if (pathProgress >= _currentFrame->ArriveTime && pathProgress < _currentFrame->DepartureTime)
        {
            SetMoving(false);
            break;  // its a stop frame and we are waiting
        }

        // not waiting anymore
        SetMoving(true);

        if (pathProgress >= _currentFrame->DepartureTime && pathProgress < _currentFrame->NextArriveTime)
            break;  // found current waypoint

        MoveToNextWaypoint();

        if (++frameSearchCount > GetKeyFrames().size())
        {
            sLog.outError("Transport %u (%s) could not resolve path progress %u within its %u ms period; update skipped.",
                GetEntry(), GetName(), pathProgress, GetPeriod());
            return;
        }

        DEBUG_LOG("Transport %u (%s) moved to node %u %u %f %f %f", GetEntry(), GetName(), _currentFrame->Node->index, _currentFrame->Node->mapid, _currentFrame->Node->x, _currentFrame->Node->y, _currentFrame->Node->z);

        // Departure event
        if (_currentFrame->IsTeleportFrame() || _currentFrame->Node->mapid != GetMapId())
        {
            if (TeleportTransport(_nextFrame->Node->mapid, _nextFrame->Node->x, _nextFrame->Node->y, _nextFrame->Node->z, _nextFrame->InitialOrientation))
                return; // Update more in new map thread
        }
        else if (_currentFrame->IsUpdateFrame())
        {
            SendOutOfRangeUpdateToMap();
            SendCreateUpdateToMap();
        }
    }

    // Set position
    _positionChangeTimer.Update(diff);
    if (_positionChangeTimer.Passed())
    {
        _positionChangeTimer.Reset(positionUpdateDelay);
        if (IsMoving() && pathProgress)
        {
            float t = CalculateSegmentPos(float(pathProgress) * 0.001f);
            G3D::Vector3 pos, dir;
            _currentFrame->Spline->evaluate_percent(_currentFrame->Index, t, pos);
            _currentFrame->Spline->evaluate_derivative(_currentFrame->Index, t, dir);
            UpdatePosition(pos.x, pos.y, pos.z, atan2(dir.y, dir.x) + M_PI);
        }
    }

    // TRANSPORT_LIVE_MONITOR_20261101
    {
        static std::unordered_map<uint32, std::time_t> lastWritten;
        std::time_t now = std::time(nullptr);
        uint32 entry = GetEntry();

        if (lastWritten[entry] != now)
        {
            lastWritten[entry] = now;
            std::string dest = "/home/hans/tortoise-wow/tmp/transport-live-"
                             + std::to_string(entry) + ".json";
            std::string temp = dest + ".tmp";

            std::ofstream out(temp, std::ios::trunc);
            if (out)
            {
                out << "{\"ts\":" << now
                    << ",\"entry\":" << entry
                    << ",\"map\":" << GetMapId()
                    << ",\"x\":" << GetPositionX()
                    << ",\"y\":" << GetPositionY()
                    << ",\"z\":" << GetPositionZ()
                    << "}\n";
                out.close();
                std::rename(temp.c_str(), dest.c_str());
            }
        }
    }
}

void Transport::AddPassenger(WorldObject* passenger)
{
    if (!IsInWorld())
        return;

    if (_passengers.insert(passenger).second)
    {
        DEBUG_LOG("Object %s added to transport %s.", passenger->GetName(), GetName());
        passenger->SetTransport(this);
        passenger->m_movementInfo.AddMovementFlag(MOVEFLAG_ONTRANSPORT);
        passenger->m_movementInfo.t_guid = GetObjectGuid();
        if (!passenger->m_movementInfo.t_pos.x)
        {
            passenger->m_movementInfo.t_pos.x = passenger->GetPositionX();
            passenger->m_movementInfo.t_pos.y = passenger->GetPositionY();
            passenger->m_movementInfo.t_pos.z = passenger->GetPositionZ();
            passenger->m_movementInfo.t_pos.o = passenger->GetOrientation();
            CalculatePassengerOffset(passenger->m_movementInfo.t_pos.x, passenger->m_movementInfo.t_pos.y, passenger->m_movementInfo.t_pos.z, &passenger->m_movementInfo.t_pos.o);
        }

        if (Player* player = passenger->ToPlayer())
        {
            ScriptRegistry<TransportScript>::ForEach([&](TransportScript* script)
            {
                script->OnAddPassenger(this, player);
            });
            AppendDeeprunPassengerEvent("boarding", this, player);
        }
    }
}

void Transport::RemovePassenger(WorldObject* passenger)
{
    bool erased = false;
    if (_passengerTeleportItr != _passengers.end())
    {
        PassengerSet::iterator itr = _passengers.find(passenger);
        if (itr != _passengers.end())
        {
            if (itr == _passengerTeleportItr)
                ++_passengerTeleportItr;

            _passengers.erase(itr);
            erased = true;
        }
    }
    else
        erased = _passengers.erase(passenger) > 0;

    if (erased)
    {
        if (Player* player = passenger->ToPlayer())
        {
            ScriptRegistry<TransportScript>::ForEach([&](TransportScript* script)
            {
                script->OnRemovePassenger(this, player);
            });
            AppendDeeprunPassengerEvent("alighting", this, player);
        }

        passenger->SetTransport(nullptr);
        passenger->m_movementInfo.ClearTransportData();
        DEBUG_LOG("Object %s removed from transport %s.", passenger->GetName(), GetName());
    }
}

void Transport::UpdatePosition(float x, float y, float z, float o)
{
    Relocate(x, y, z, o);

    uint32 waypointId = _transportInfo && _currentFrame != GetKeyFrames().end() ? _currentFrame->Node->index : 0;
    ScriptRegistry<TransportScript>::ForEach([&](TransportScript* script)
    {
        script->OnRelocate(this, waypointId, GetMapId(), x, y, z);
    });

    Map* pOldMap = GetMap();
    for (auto const& pMap : m_maps)
    {
        SetMap(pMap);
        UpdateModelPosition();
    }
    SetMap(pOldMap);

    UpdatePassengerPositions(_passengers);
}

void Transport::MoveToNextWaypoint()
{
    // Set frames
    _currentFrame = _nextFrame++;
    if (_nextFrame == GetKeyFrames().end())
        _nextFrame = GetKeyFrames().begin();
}

float Transport::CalculateSegmentPos(float now)
{
    KeyFrame const& frame = *_currentFrame;
    const float speed = float(m_goInfo->moTransport.moveSpeed);
    const float accel = float(m_goInfo->moTransport.accelRate);
    float timeSinceStop = frame.TimeFrom + (now - (1.0f / IN_MILLISECONDS) * frame.DepartureTime);
    float timeUntilStop = frame.TimeTo - (now - (1.0f / IN_MILLISECONDS) * frame.DepartureTime);
    float segmentPos, dist;
    float accelTime = _transportInfo->accelTime;
    float accelDist = _transportInfo->accelDist;
    // calculate from nearest stop, less confusing calculation...
    if (timeSinceStop < timeUntilStop)
    {
        if (timeSinceStop < accelTime)
            dist = 0.5f * accel * timeSinceStop * timeSinceStop;
        else
            dist = accelDist + (timeSinceStop - accelTime) * speed;
        segmentPos = dist - frame.DistSinceStop;
    }
    else
    {
        if (timeUntilStop < _transportInfo->accelTime)
            dist = 0.5f * accel * timeUntilStop * timeUntilStop;
        else
            dist = accelDist + (timeUntilStop - accelTime) * speed;
        segmentPos = frame.DistUntilStop - dist;
    }

    return segmentPos / frame.NextDistFromPrev;
}

bool Transport::TeleportTransport(uint32 newMapid, float x, float y, float z, float o)
{
    uint32 const newInstanceId = sMapMgr.GetContinentInstanceId(newMapid, x, y);
    bool const differentMap = newMapid != GetMapId() || newInstanceId != GetInstanceId();
    Map const* oldMap = GetMap();
    
    if (differentMap)
    {
        std::unordered_set<Map*> mapsCopy = m_maps;
        for (auto const& pMap : mapsCopy)
            pMap->Remove<Transport>(this, false);
        MANGOS_ASSERT(m_maps.empty());
    }

    for (_passengerTeleportItr = _passengers.begin(); _passengerTeleportItr != _passengers.end();)
    {
        WorldObject* obj = (*_passengerTeleportItr++);

        float destX, destY, destZ, destO;
        destX = obj->GetTransOffsetX();
        destY = obj->GetTransOffsetY();
        destZ = obj->GetTransOffsetZ();
        destO = obj->GetTransOffsetO();
        CalculatePassengerPosition(destX, destY, destZ, &destO, x, y, z, o);

        switch (obj->GetTypeId())
        {
            case TYPEID_UNIT:
                // Units teleport on transport not implemented.
                RemovePassenger(obj);
                break;
            case TYPEID_GAMEOBJECT:
            {
                MANGOS_ASSERT(false && "clients before wotlk do not support boarding gameobject on transport");
                break;
            }
            case TYPEID_PLAYER:
            {
                // Remove some auras to prevent undermap
                Player* player = obj->ToPlayer();
                if (!player->IsInWorld())
                {
                    RemovePassenger(player);
                    break;
                }

                if (!player->IsAlive())
                    player->ResurrectPlayer(1.0f);

                if (player->IsHardcore())
                    player->SetHCImmunityTimer(20);

                player->RemoveSpellsCausingAura(SPELL_AURA_MOD_CONFUSE);
                player->RemoveSpellsCausingAura(SPELL_AURA_MOD_FEAR);
                player->CombatStopWithPets(true);

                // No need for teleport packet if no map change
                // The client still shows the correct loading screen when one is needed (Grom'Gol-Undercity)
                if (newMapid == player->GetMapId())
                {
                    player->m_movementInfo.SetAsServerSide();
                    player->TeleportPositionRelocation(destX, destY, destZ, destO);
                    if (newInstanceId != player->GetInstanceId())
                        sMapMgr.ScheduleInstanceSwitch(player, newInstanceId);
                }
                else
                    player->TeleportTo(newMapid, destX, destY, destZ, destO,
                        TELE_TO_NOT_LEAVE_TRANSPORT);

                break;
            }
            case TYPEID_DYNAMICOBJECT:
                obj->AddObjectToRemoveList();
                break;
            default:
                break;
        }
    }

    Relocate(x, y, z, o);

    if (differentMap)
    {
        SetLocationInstanceId(newInstanceId);
        Map* newMap = sMapMgr.CreateMap(newMapid, this);
        MANGOS_ASSERT(newMap);
        SetMap(newMap);
        m_maps.insert(newMap);
        newMap->Add<Transport>(this);
    }

    Map* newMap = GetMap();
    MANGOS_ASSERT(newMap && m_maps.find(newMap) != m_maps.end());

    return newMap != oldMap;
}

void Transport::UpdatePassengerPositions(PassengerSet& passengers)
{
    for (const auto passenger : passengers)
        UpdatePassengerPosition(passenger);
}
void Transport::UpdatePassengerPosition(WorldObject* passenger)
{
    // transport teleported but passenger not yet (can happen for players)
    if (m_maps.find(passenger->FindMap()) == m_maps.end())
        return;

    // Do not use Unit::UpdatePosition here, we don't want to remove auras
    // as if regular movement occurred
    float x, y, z, o;
    x = passenger->GetTransOffsetX();
    y = passenger->GetTransOffsetY();
    z = passenger->GetTransOffsetZ();
    o = passenger->GetTransOffsetO();
    CalculatePassengerPosition(x, y, z, &o);
    if (!MaNGOS::IsValidMapCoord(x, y, z))
    {
        sLog.outError("[TRANSPORTS] Object %s [guid %u] has invalid position on transport.", passenger->GetName(), passenger->GetGUIDLow());
        return;
    }
    switch (passenger->GetTypeId())
    {
        case TYPEID_UNIT:
        {
            Creature* creature = passenger->ToCreature();
            passenger->GetMap()->CreatureRelocation(creature, x, y, z, o);
            break;
        }
        case TYPEID_PLAYER:
            //relocate only passengers in world and skip any player that might be still logging in/teleporting
            if (passenger->IsInWorld())
                passenger->GetMap()->PlayerRelocation(passenger->ToPlayer(), x, y, z, o);

            break;
        case TYPEID_GAMEOBJECT:
            //passenger->GetMap()->GameObjectRelocation(passenger->ToGameObject(), x, y, z, o, false);
            break;
        case TYPEID_DYNAMICOBJECT:
            //passenger->GetMap()->DynamicObjectRelocation(passenger->ToDynObject(), x, y, z, o);
            break;
        default:
            break;
    }
}

void Transport::DoEventIfAny(KeyFrame const& node, bool departure)
{
}

void Transport::BuildUpdate(UpdateDataMapType& data_map)
{
    Map::PlayerList const& players = GetMap()->GetPlayers();
    if (players.isEmpty())
        return;

    for (const auto& player : players)
        BuildUpdateDataForPlayer(player.getSource(), data_map);

    ClearUpdateMask(true);
}


ElevatorTransport::ElevatorTransport() : Transport(),
    m_animationInfo(nullptr), m_currentSeg(0), m_telemetryLastWrite(0), m_telemetryStation(0), m_movingNow(false)
{
}

ElevatorTransport::~ElevatorTransport()
{
    // ~Transport() asserts both containers are empty. RemoveFromWorld() already
    // emptied them for every object that was in the world; this covers the rest.
    while (!_passengers.empty())
        RemovePassenger(*_passengers.begin());
    m_maps.clear();
}

void ElevatorTransport::AddToWorld()
{
    // A grid object like any other game object: map guid lookup, collision
    // model, AI and script hooks. Transport::AddToWorld() is the ship variant.
    GameObject::AddToWorld();

    // Transport::UpdatePassengerPosition() ignores passengers on unknown maps.
    m_maps.insert(GetMap());

    // Establish initial station without recording a false arrival on startup.
    if (IsDeeprunTelemetryTransport(this))
        m_telemetryStation = DeeprunStationFromY(GetPositionY());

    if (!m_animationInfo)
        m_animationInfo = sTransportMgr.GetTransportAnimInfo(GetEntry());
}

void ElevatorTransport::RemoveFromWorld()
{
    // The grid owning this object is unloading (or it is being deleted):
    // nobody may keep pointing at it.
    while (!_passengers.empty())
        RemovePassenger(*_passengers.begin());
    m_maps.clear();

    GameObject::RemoveFromWorld();
}

void ElevatorTransport::Update(uint32 update_diff, uint32 time_diff)
{
    GameObject::Update(update_diff, time_diff);

    if (!IsInWorld() || !m_animationInfo || !m_animationInfo->TotalTime)
        return;

    // The position is a pure function of the clock, the very clock clients are
    // given for this object type in the create block (Object::BuildMovementUpdate).
    // So no state is lost while the object is not updated: whenever an update
    // does run, it lands on the frame the client is showing.
    _pathProgress = WorldTimer::getMSTime() % m_animationInfo->TotalTime;

    TransportAnimationEntry const* nodeNext = m_animationInfo->GetNextAnimNode(_pathProgress);
    TransportAnimationEntry const* nodePrev = m_animationInfo->GetPrevAnimNode(_pathProgress);
    if (!nodeNext || !nodePrev)
        return;

    m_currentSeg = nodePrev->TimeSeg;

    G3D::Vector3 const posPrev(nodePrev->X, nodePrev->Y, nodePrev->Z);
    G3D::Vector3 const posNext(nodeNext->X, nodeNext->Y, nodeNext->Z);
    G3D::Vector3 currentPos;
    if (posPrev == posNext || nodeNext->TimeSeg <= nodePrev->TimeSeg)
        currentPos = posPrev;
    else
    {
        float const nodeProgress = float(_pathProgress - nodePrev->TimeSeg) / float(nodeNext->TimeSeg - nodePrev->TimeSeg);
        currentPos = posPrev.lerp(posNext, nodeProgress);
    }

    // Animation offsets are in the object's own frame (cmangos ElevatorTransport::Update).
    QuaternionData const data = GetLocalRotation();
    G3D::Quat const rotation(data.x, data.y, data.z, data.w);
    currentPos = currentPos * G3D::Matrix3(rotation);
    currentPos.y = -currentPos.y;                           // vanilla/tbc sign convention

    // Spawn position. The GAMEOBJECT_POS_* fields are written once in
    // GameObject::Create() and are what clients place the object by; Relocate()
    // below only moves the server-side position and never touches them.
    float const x = GetFloatValue(GAMEOBJECT_POS_X) + currentPos.x;
    float const y = GetFloatValue(GAMEOBJECT_POS_Y) + currentPos.y;
    float const z = GetFloatValue(GAMEOBJECT_POS_Z) + currentPos.z;

    bool const targetValid = MaNGOS::IsValidMapCoord(x, y, z);
    if (!targetValid)
    {
        // Preserve actual position and expose the invalid target which blocked movement.
        WriteTelemetry(x, y, z, false);
        return;
    }

    // Parked at a stop most of the time: skip the collision tree work then.
    CellPair const oldCell = MaNGOS::ComputeCellPair(GetPositionX(), GetPositionY());
    m_movingNow = std::fabs(x - GetPositionX()) > 0.001f || std::fabs(y - GetPositionY()) > 0.001f || std::fabs(z - GetPositionZ()) > 0.001f; // DRT_FALL_FIX
    if (m_movingNow)
    {
        GetMap()->GameObjectCellRelocation(this, x, y);
        Relocate(x, y, z, GetOrientation());
        UpdateModelPosition();

        // Refresh visibility when the animated transport crosses a cell boundary.
        CellPair const newCell = MaNGOS::ComputeCellPair(GetPositionX(), GetPositionY());
        if (newCell.x_coord != oldCell.x_coord || newCell.y_coord != oldCell.y_coord)
            UpdateObjectVisibility();
    }

    UpdatePassengerPositions(_passengers);
    WriteTelemetry(x, y, z, true);
}


// DEEPRUN_LIVE_TELEMETRY: snapshot from the actual core update loop.
void ElevatorTransport::WriteTelemetry(float targetX, float targetY, float targetZ, bool targetValid)
{
    if (!IsDeeprunTelemetryTransport(this)) return;

    uint32 const nowMs = WorldTimer::getMSTime();
    if (m_telemetryLastWrite && WorldTimer::getMSTimeDiff(m_telemetryLastWrite, nowMs) < 250) return;
    m_telemetryLastWrite = nowMs;

    uint32 const station = DeeprunStationFromY(GetPositionY());
    if (station != m_telemetryStation)
    {
        if (station != 0 && m_telemetryStation == 0)
            AppendDeeprunArrival(this, station);
        m_telemetryStation = station;
    }

    std::string const path = std::string(DRT_STATE_PREFIX) + std::to_string(GetGUIDLow()) + ".json";
    std::string const tempPath = path + ".tmp";
    std::ofstream out(tempPath, std::ios::trunc);
    if (!out) return;

    TransportAnimation const* anim = GetAnimationInfo();
    out << "{\"ts\":" << static_cast<long long>(std::time(nullptr))
        << ",\"entry\":" << GetEntry()
        << ",\"guid\":" << GetGUIDLow()
        << ",\"map\":" << GetMapId()
        << ",\"world_time_ms\":" << nowMs
        << ",\"path_progress_ms\":" << GetPathProgress()
        << ",\"cycle_ms\":" << (anim ? anim->TotalTime : 0)
        << ",\"segment_ms\":" << GetCurrentSeg()
        << ",\"station\":\"" << DeeprunStationName(station) << "\""
        << ",\"actual\":{\"x\":" << GetPositionX() << ",\"y\":" << GetPositionY() << ",\"z\":" << GetPositionZ() << "}"
        << ",\"target\":{\"x\":" << targetX << ",\"y\":" << targetY << ",\"z\":" << targetZ
        << ",\"valid\":" << (targetValid ? "true" : "false") << "}"
        << ",\"passengers\":[";
    bool first = true;
    uint32 botCount = 0;
    for (WorldObject* passenger : GetPassengers())
    {
        Player* player = passenger ? passenger->ToPlayer() : nullptr;
        if (!player) continue;
        bool const bot = IsDeeprunBotPassenger(player);
        if (bot) ++botCount;
        if (!first) out << ",";
        first = false;
        out << "{\"guid\":" << player->GetGUIDLow()
            << ",\"name\":\"" << DeeprunJsonEscape(player->GetName()) << "\""
            << ",\"bot\":" << (bot ? "true" : "false") << "}";
    }
    out << "],\"bot_count\":" << botCount << "}\n";
    out.close();
    if (out) std::rename(tempPath.c_str(), path.c_str());
}

void Transport::SendOutOfRangeUpdateToMap()
{
    for (auto const& pMap : m_maps)
    {
        Map::PlayerList const& players = pMap->GetPlayers();
        if (!players.isEmpty())
        {
            UpdateData data;
            BuildOutOfRangeUpdateBlock(&data);
            WorldPacket packet;
            data.BuildPacket(&packet);
            for (const auto& player : players)
                if (player.getSource()->GetTransport() != this)
                    player.getSource()->SendDirectMessage(&packet);
        }
    }
}

void Transport::SendCreateUpdateToMap()
{
    for (auto const& pMap : m_maps)
    {
        Map::PlayerList const& players = pMap->GetPlayers();
        if (!players.isEmpty())
        {
            for (const auto& player : players)
            {
                if (player.getSource()->GetTransport() != this)
                {
                    UpdateData data;
                    BuildCreateUpdateBlockForPlayer(&data, player.getSource());
                    data.Send(player.getSource()->GetSession());
                }
            }
        }
    }
}
