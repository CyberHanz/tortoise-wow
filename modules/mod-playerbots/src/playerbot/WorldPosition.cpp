#include "WorldPosition.h"
#include "Maps/UcRouteDiag.h"
#include "GuidPosition.h"
#include "playerbot/TravelMgr.h"
#include "TravelNode.h"
#include "DetailedWorkDiagnostics.h"

#include "Maps/Map.h"

#include "World.h"
#include "Maps/CellImpl.h"
#include "ObjectAccessor.h"
#include "Transports/Transport.h"

#include "Maps/MoveMap.h"
#include "Maps/SwimTerrainGuard.h" // SWIM_TERRAIN_GUARD_20261026
#include "playerbot/LavaRingFixBot.h" // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_SWIM_TERRAIN_GUARD

#ifdef MANGOSBOT_TWO
#include "vmap/VMapFactory.h"
#else
#include "vmap/VMapFactory.h"
#endif

#include <numeric>
#include <cmath>
#include <cstdio> // SWIM_TERRAIN_GUARD_20261026: snprintf
#include <array>
#include <atomic>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <mutex>
#include <unordered_map>

using namespace ai;
using namespace MaNGOS;

WorldPosition::WorldPosition(const uint32 mapId, const GuidPosition& guidP, uint32 instanceId)
{
    if (guidP.mapid !=0 || guidP.coord_x != 0 || guidP.coord_y != 0 || guidP.coord_z !=0) {
        set(WorldPosition(guidP.mapid, guidP.coord_x, guidP.coord_y, guidP.coord_z, guidP.orientation));
        return;
    }

    set(ObjectGuid(guidP), guidP.mapid, instanceId);
 }

void WorldPosition::set(const ObjectGuid& guid, const uint32 mapId, const uint32 instanceId)
{
    switch (guid.GetHigh())
    {
    case HIGHGUID_PLAYER:
    {
        Player* player = sObjectAccessor.FindPlayer(guid);
        if (player)
        {
            set(player);
            return;
        }
        break;
    }
    case HIGHGUID_GAMEOBJECT:
    {
        GameObjectDataPair const* gpair = sObjectMgr.GetGODataPair(guid.GetCounter());
        if (gpair)
        {
            set(gpair);
            return;
        }
        break;
    }
    case HIGHGUID_UNIT:
#ifdef MANGOSBOT_TWO
    case HIGHGUID_VEHICLE:
#endif
    {
        setMapId(mapId);
        setX(1); //Pretend to know so map can be loaded.
        if (Map* map = getMap(instanceId))
        {
            Creature* creature = map->GetAnyTypeCreature(guid);
            if (creature)
            {
                set(creature);
                return;
            }
        }

        CreatureDataPair const* cpair = sObjectMgr.GetCreatureDataPair(guid.GetCounter());
        if (cpair)
        {
            set(cpair);
            return;
        }
        break;
    }
    case HIGHGUID_TRANSPORT:
    case HIGHGUID_MO_TRANSPORT:
    case HIGHGUID_ITEM:
    case HIGHGUID_PET:
    case HIGHGUID_DYNAMICOBJECT:
    case HIGHGUID_CORPSE:
        set(WorldPosition());
        return;
    }

    set(WorldPosition());
}

WorldPosition::WorldPosition(const std::vector<WorldPosition*>& list, const WorldPositionConst conType)
{
    uint32 size = list.size();
    if (size == 0)
        return;
    else if (size == 1)
        set(*list.front());
    else if (conType == WP_RANDOM)
        set(*list[urand(0, size - 1)]);
    else if (conType == WP_CENTROID)
        set(std::accumulate(list.begin(), list.end(), WorldLocation(list[0]->getMapId(), 0, 0, 0, 0), [size](WorldLocation i, WorldPosition* j) {i.coord_x += j->getX() / size; i.coord_y += j->getY() / size; i.coord_z += j->getZ() / size; i.orientation += j->getO() / size; return i; }));
    else if (conType == WP_MEAN_CENTROID)
    {
        WorldPosition pos = WorldPosition(list, WP_CENTROID);
        set(*pos.closestSq(list));
    }
}

WorldPosition::WorldPosition(const std::vector<WorldPosition>& list, const WorldPositionConst conType)
{    
    uint32 size = list.size();
    if (size == 0)
        return;
    else if (size == 1)
        set(list.front());
    else if (conType == WP_RANDOM)
        set(list[urand(0, size - 1)]);
    else if (conType == WP_CENTROID)
        set(std::accumulate(list.begin(), list.end(), WorldLocation(list[0].getMapId(), 0, 0, 0, 0), [size](WorldLocation i, WorldPosition j) {i.coord_x += j.getX() / size; i.coord_y += j.getY() / size; i.coord_z += j.getZ() / size; i.orientation += j.getO() / size; return i; }));
    else if (conType == WP_MEAN_CENTROID)
    {
        WorldPosition pos = WorldPosition(list, WP_CENTROID);
        set(pos.closestSq(list));
    }    
}

float WorldPosition::distance(const WorldPosition& to) const
{
    if(mapid == to.getMapId())
        return relPoint(to).size();

    //this -> mapTransfer | mapTransfer -> center
    return sTravelMgr.MapTransDistance(*this, to);
};

float WorldPosition::fDist(const WorldPosition& to) const
{
    if (mapid == to.getMapId())
        return sqrt(sqDistance2d(to));

    //this -> mapTransfer | mapTransfer -> center
    return sTravelMgr.MapTransDistance(*this, to);
};

//When moving from this along list return last point that falls within range.
//Distance is move distance along path.
WorldPosition WorldPosition::lastInRange(const std::vector<WorldPosition>& list, const float minDist, const float maxDist) const
{
    WorldPosition rPoint;

    float startDist = 0.0f;

    //Enter the path at the closest point.
    for (auto& p : list)
    {
        float curDist = distance(p);
        if (startDist < curDist || p == list.front())
            startDist = curDist + 0.1f;
    }

    float totalDist = 0.0f;

    //Follow the path from the last nearest point
    //Return last point in range.
    for (auto& p : list)
    {
        float curDist = distance(p);

        if (totalDist > 0) //We have started the path. Keep counting.
            totalDist += p.distance(*std::prev(&p, 1));

        if (curDist == startDist) //Start the path here.
            totalDist = startDist;

        if (minDist > 0 && totalDist < minDist)
            continue;

        if (maxDist > 0 && totalDist > maxDist)
            continue; //We do not break here because the path may loop back and have a second startDist point.

        rPoint = p;
    }

    return rPoint;
};

//Todo: remove or adjust to above standard.
WorldPosition WorldPosition::firstOutRange(const std::vector<WorldPosition>& list, const float minDist, const float maxDist) const
{
    WorldPosition rPoint;

    for (auto& p : list)
    {
        if (minDist > 0 && distance(p) < minDist)
            return p;

        if (maxDist > 0 && distance(p) > maxDist)
            return p;

        rPoint = p;
    }

    return rPoint;
}

//Returns true if (on the x-y plane) the position is inside the three points.
bool WorldPosition::isInside(const WorldPosition* p1, const WorldPosition* p2, const WorldPosition* p3) const
{
    if (getMapId() != p1->getMapId() != p2->getMapId() != p3->getMapId())
        return false;

    float d1, d2, d3;
    bool has_neg, has_pos;

    d1 = mSign(p1, p2);
    d2 = mSign(p2, p3);
    d3 = mSign(p3, p1);

    has_neg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    has_pos = (d1 > 0) || (d2 > 0) || (d3 > 0);

    return !(has_neg && has_pos);
}

void WorldPosition::distancePartition(const std::vector<float>& distanceLimits, WorldPosition* to, std::vector<std::vector<WorldPosition*>>& partitions) const
{
    float dist = distance(*to);

    for (uint8 l = 0; l < distanceLimits.size(); l++)
        if (dist <= distanceLimits[l])
            partitions[l].push_back(to);
}

std::vector<std::vector<WorldPosition*>> WorldPosition::distancePartition(const std::vector<float>& distanceLimits, std::vector<WorldPosition*> points) const
{
    std::vector<std::vector<WorldPosition*>> partitions;

    for (auto lim : distanceLimits)
        partitions.push_back({});

    for (auto& point : points)
    {
        distancePartition(distanceLimits, point, partitions);
    }

    return partitions;
}

std::vector<WorldPosition*> WorldPosition::GetNextPoint(std::vector<WorldPosition*> points, uint32 amount) const {
    std::vector<WorldPosition*> retVec;

    if (points.size() < 2)
    {
        if (!points.empty())
            retVec.push_back(points[0]);
        return retVec;
    }

    retVec = std::move(points);

    std::vector<uint32> weights;

    std::transform(retVec.begin(), retVec.end(), std::back_inserter(weights), [this](WorldPosition* point) { return 200000 / (1 + this->distance(*point)); });

    //If any weight is 0 add 1 to all weights.
    for (auto& w : weights)
    {
        if (w > 0)
            continue;

        std::for_each(weights.begin(), weights.end(), [](uint32& d) { d += 1; });
        break;

    }

    std::mt19937 gen(time(0));

    WeightedShuffle(retVec.begin(), retVec.end(), weights.begin(), weights.end(), gen);

    return retVec;
}

std::vector<WorldPosition> WorldPosition::GetNextPoint(std::vector<WorldPosition> points, uint32 amount) const {
    std::vector<WorldPosition> retVec;

    if (points.size() < 2)
    {
        if (points.size() == 1)
            retVec.push_back(points[0]);
        return retVec;
    }

    retVec = std::move(points);


    std::vector<uint32> weights;

    //List of weights based on distance (Gausian curve that starts at 100 and lower to 1 at 1000 distance)
    //std::transform(retVec.begin(), retVec.end(), std::back_inserter(weights), [center](WorldPosition point) { return 1 + 1000 * exp(-1 * pow(point.distance(center) / 400.0, 2)); });

    //List of weights based on distance (Twice the distance = half the weight). Caps out at 200.0000 range.
    std::transform(retVec.begin(), retVec.end(), std::back_inserter(weights), [this](WorldPosition point) { return 200000 / (1 + this->distance(point)); });

    //If any weight is 0 add 1 to all weights.
    for (auto& w : weights)
    {
        if (w > 0)
            continue;

        std::for_each(weights.begin(), weights.end(), [](uint32& d) { d += 1; });
        break;

    }

    std::mt19937 gen(time(0));

    WeightedShuffle(retVec.begin(), retVec.end(), weights.begin(), weights.end(), gen);

    return retVec;
}

bool WorldPosition::IsInStaticLineOfSight(WorldPosition pos, float heightMod) const
{
    if (mapid != pos.mapid)
    {
        return false;
    }
    
    float srcX = coord_x;
    float srcY = coord_y;
    float srcZ = coord_z + heightMod;
    float dstX = pos.coord_x;
    float dstY = pos.coord_y;
    float dstZ = pos.coord_z + heightMod;

    return VMAP::VMapFactory::createOrGetVMapManager()->isInLineOfSight(mapid, srcX, srcY, srcZ, dstX, dstY, dstZ);
}

bool WorldPosition::canFly() const
{
#ifdef MANGOSBOT_ZERO
    return false;
#endif
    if (!getTerrain())
        return false;

    uint32 zoneid, areaid;
    getTerrain()->GetZoneAndAreaId(zoneid, areaid, getX(), getY(), getZ());

#ifdef MANGOSBOT_ONE  
    uint32 v_map = GetVirtualMapForMapAndZone(getMapId(), zoneid);
    MapEntry const* mapEntry = sMapStore.LookupEntry(v_map);
    if (!mapEntry || mapEntry->addon < 1 || !mapEntry->IsContinent())
        return false;
#endif
#ifdef MANGOSBOT_TWO
    // Disallow mounting in wintergrasp when battle is in progress
    if (OutdoorPvP* outdoorPvP = sOutdoorPvPMgr.GetScript(zoneid))
    {
        if (outdoorPvP->IsBattlefield())
            return ((Battlefield*)outdoorPvP)->GetBattlefieldStatus() != BF_STATUS_IN_PROGRESS;
    }

    // don't allow flying in Dalaran restricted areas
    // (no other zones currently has areas with AREA_FLAG_CANNOT_FLY)
    if (AreaTableEntry const* atEntry = GetAreaEntryByAreaID(areaid))
        return (!(atEntry->flags & AREA_FLAG_CANNOT_FLY));
#endif

    return true;
}

float WorldPosition::projectOnSegment(const WorldPosition& p1, const WorldPosition& p2) const
{
    if (p1.getMapId() != p2.getMapId() || p1.getMapId() != getMapId())
        return 0.0f;

    float dx = p2.coord_x - p1.coord_x;
    float dy = p2.coord_y - p1.coord_y;
    float dz = p2.coord_z - p1.coord_z;

    float lenSq = dx * dx + dy * dy + dz * dz;
    if (lenSq == 0.0f)
        return 0.0f; // p1 and p2 are the same point

    return ((coord_x - p1.coord_x) * dx + (coord_y - p1.coord_y) * dy + (coord_z - p1.coord_z) * dz) / lenSq;
}

G3D::Vector3 WorldPosition::getVector3() const
{
    return G3D::Vector3(coord_x, coord_y, coord_z); 
}

std::string WorldPosition::print(uint8 precision, bool onlyXyz) const
{
    std::ostringstream out;

    if (!onlyXyz)
        out << mapid << ";";

    out << std::fixed << std::setprecision(precision);
    out << coord_x;
    out << ';' << coord_y;
    out << ';' << coord_z;

    if (!onlyXyz)
        out << ';' << orientation;

    return out.str();
}

void WorldPosition::printWKT(const std::vector<WorldPosition>& points, std::ostringstream& out, const uint32 dim, const bool loop)
{
    switch (dim) {
    case 0:
        if(points.size() == 1)
            out << "\"POINT(";
        else
            out << "\"MULTIPOINT(";
        break;
    case 1:
        out << "\"LINESTRING(";
        break;
    case 2:
        out << "\"POLYGON((";
    }

    for (auto& p : points)
        out << p.getDisplayX() << " " << p.getDisplayY() << (!loop && &p == &points.back() ? "" : ",");

    if (loop)
        out << points.front().getDisplayX() << " " << points.front().getDisplayY();

    out << (dim == 2 ? "))\"," : ")\",");
}

WorldPosition WorldPosition::getDisplayLocation() const
{ 
    WorldPosition mapOffset = sTravelNodeMap.getMapOffset(getMapId());
    return offset(mapOffset);
};

AreaTableEntry const* WorldPosition::GetArea() const
{
    // getAreaFlag returns an area *flag*; GetById expects an area *id*. Handing
    // one to the other returns whatever area happens to carry that number as its
    // id - a position in the Barrens reported "Silverpine Forest". The warning
    // was already written into isEnemyHomeZoneFor below, which works around it,
    // but this function was left as it was and everything else went on using it.
    //
    // What it cost: TravelMgr::IsLocationLevelValid measures a travel point
    // against the level of the area it sits in, so quest turn-ins were being
    // judged by an unrelated zone's level and discarded.
    return AreaEntry::GetByAreaFlagAndMap(getAreaFlag(), getMapId());
}

bool WorldPosition::isEnemyHomeZoneFor(Team team) const
{
    // Deliberately not GetArea(): that passes an area *flag* to
    // AreaEntry::GetById(), which expects an area *id*, and returns unrelated
    // areas - a position in the Barrens reported "Silverpine Forest".
    AreaEntry const* area = AreaEntry::GetByAreaFlagAndMap(getAreaFlag(), getMapId());
    if (!area)
        return false;

    uint32 areaTeam = area->Team;
    if (areaTeam == AREATEAM_NONE && area->ZoneId)
        if (AreaEntry const* zone = AreaEntry::GetById(area->ZoneId))
            areaTeam = zone->Team;

    return (areaTeam == AREATEAM_ALLY  && team == HORDE)
        || (areaTeam == AREATEAM_HORDE && team == ALLIANCE);
}

std::string WorldPosition::getAreaName(const bool fullName, const bool zoneName) const
{
    if (!isOverworld())
    {
        MapEntry const* map = sMapStore.LookupEntry(getMapId());
        if (map)
            return std::string(map->name ? map->name : "");
    }

    AreaTableEntry const* area = GetArea();

    if (!area)
        return "";

    std::string areaName = area->area_name ? area->area_name : "";

    if (fullName)
    {
        uint16 zoneId = area->zone;

        while (zoneId > 0)
        {
            AreaTableEntry const* parentArea = GetAreaEntryByAreaID(zoneId);

            if (!parentArea)
                break;

            std::string subAreaName = parentArea->area_name ? parentArea->area_name : "";

            if (zoneName)
                areaName = subAreaName;
            else
                areaName = subAreaName + " " + areaName;

            zoneId = parentArea->zone;
        }
    }

    return areaName;
}

int32 WorldPosition::getAreaLevel() const
{
    if (mapid == 609)
        return 1;

    if(GetArea())
        return sTravelMgr.GetAreaLevel(GetArea()->ID);

    return 0;
}

bool WorldPosition::HasAreaFlag(const AreaFlags flag) const
{
    AreaTableEntry const* areaEntry = GetArea();
    if (areaEntry)
    {
        if (areaEntry->zone)
            areaEntry = GetAreaEntryByAreaID(areaEntry->zone);

        if (areaEntry && areaEntry->flags & flag)
            return true;
    }

    return false;
}

bool WorldPosition::HasFaction(const Team team) const
{
    AreaTableEntry const* areaEntry = GetArea();
    if (areaEntry)
    {
        if (areaEntry->team == 2 && team == ALLIANCE)
            return true;
        if (areaEntry->team == 4 && team == HORDE)
            return true;
        if (areaEntry->team == 6)
            return true;
    }
    return false;
}

std::set<GenericTransport*> WorldPosition::getTransports(uint32 entry)
{
    std::set<GenericTransport*> transports;
    for (auto transport : getMap(getFirstInstanceId())->GetTransports()) //Boats&Zeppelins.
        if (!entry || transport->GetEntry() == entry)
            transports.insert(transport);

    if (transports.empty() || !entry) //Elevators&rams
    {
        DetailedWork::Scope transportScan(
            entry ? DetailedWork::TransportScanEntry : DetailedWork::TransportScanZero);

        // gopair->first is a bare spawn id, not an ObjectGuid. Handing it over
        // straight compiled - ObjectGuid has a converting constructor from uint64 -
        // but produced a guid whose high bits are 0 instead of HIGHGUID_GAMEOBJECT,
        // so GetGameObject could never match it and this branch always came back
        // empty. Built properly it needs the entry too, which is gopair->second.id.
        if (!entry)
        {
            // entry == 0 historically means "any transport". The old code called
            // getGameObjectsNear(0, 0), which walks every GO spawn on the map on
            // every lookup. Cache only transport-like spawn metadata per map and
            // refresh periodically so runtime GO reloads are not permanently hidden.
            struct CachedTransportSpawn
            {
                uint32 entry;
                uint32 guid;
            };

            static std::mutex cacheMutex;
            static std::unordered_map<uint32, std::vector<CachedTransportSpawn>> cache;

            uint32 const mapId = getMapId();
            std::vector<CachedTransportSpawn> candidates;

            {
                std::lock_guard<std::mutex> lock(cacheMutex);
                auto itr = cache.find(mapId);

                if (itr == cache.end())
                {
                    std::vector<CachedTransportSpawn> fresh;

                    for (auto gopair : getGameObjectsNear(0.0f, 0))
                    {
                        GameObjectInfo const* data =
                            sGOStorage.LookupEntry<GameObjectInfo>(gopair->second.id);

                        if (!data ||
                            (data->type != GAMEOBJECT_TYPE_TRANSPORT &&
                             data->type != GAMEOBJECT_TYPE_MO_TRANSPORT))
                            continue;

                        fresh.push_back({gopair->second.id, gopair->first});
                    }

                    itr = cache.emplace(mapId, std::move(fresh)).first;
                }

                candidates = itr->second;
            }

            Map* map = getMap(getFirstInstanceId());
            for (CachedTransportSpawn const& spawn : candidates)
                if (GameObject* go = map->GetGameObject(
                        ObjectGuid(HIGHGUID_GAMEOBJECT, spawn.entry, spawn.guid)))
                    if (GenericTransport* transport =
                            dynamic_cast<GenericTransport*>(go))
                        transports.insert(transport);
        }
        else
        {
            // Preserve the existing entry-specific fallback unchanged.
            for (auto gopair : getGameObjectsNear(0.0f, entry))
                if (GameObject* go = getMap(getFirstInstanceId())->GetGameObject(
                        ObjectGuid(HIGHGUID_GAMEOBJECT, gopair->second.id, gopair->first)))
                    if (GenericTransport* transport = dynamic_cast<GenericTransport*>(go))
                        transports.insert(transport);
        }
    }

    return transports;
}

void WorldPosition::CalculatePassengerPosition(GenericTransport* transport)
{
    transport->CalculatePassengerPosition(coord_x, coord_y, coord_z, &orientation);
}

void WorldPosition::CalculatePassengerOffset(GenericTransport* transport)
{
    transport->CalculatePassengerOffset(coord_x, coord_y, coord_z, &orientation);
}

// UC_ELEVATOR_FIX_20261105: an elevator car parked at its lower stop stands a
// few tenths of a yard above the static floor of its shaft (Undercity lift C:
// car floor -41.2, shaft floor just below). The static-geometry tests below
// then refused every deck point of the parked car (TRANSPORT_PLACE_DIAG 20649
// result=none, 19074x); boarding only worked while the car was still ~5 yd
// up. A static hit does not disqualify a point when the car's own floor
// (dynamic geometry) lies above that static surface, straight under the point,
// within the car's footprint. Elevators and trams only (GAMEOBJECT_TYPE_TRANSPORT);
// boats and zeppelins are unchanged. No relaxation of any other placement test.
static bool ElevatorCarFloorAboveStatic(GenericTransport* transport, float x, float y, float fromZ, float staticHitZ)
{
    if (!transport || fromZ <= staticHitZ)
        return false;

    GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(transport->GetEntry());
    if (!info || info->type != GAMEOBJECT_TYPE_TRANSPORT)
        return false;

    float const dx = x - transport->GetPositionX();
    float const dy = y - transport->GetPositionY();
    if (dx * dx + dy * dy > INTERACTION_DISTANCE * INTERACTION_DISTANCE)
        return false;

    Map const* map = transport->GetMap();
    if (!map)
        return false;

    G3D::Vector3 hit;
    if (!map->GetDynamicObjectHitPos(G3D::Vector3(x, y, fromZ), G3D::Vector3(x, y, staticHitZ), hit, 0.0f))
        return false;

    return hit.z > staticHitZ + 0.05f;
}

bool WorldPosition::isOnTransport(GenericTransport* transport)
{
    if (!transport)
        return false;

    WorldPosition trans(transport);

    if (distance(trans) > 40.0f)
        return false;

    WorldPosition below(*this);

    below.setZ(below.getZ() - 5.0f);

    bool result0 = VMAP::VMapFactory::createOrGetVMapManager()->getObjectHitPos(mapid, coord_x, coord_y, coord_z + 0.5f, below.getX(), below.getY(), below.getZ(), below.coord_x, below.coord_y, below.coord_z, 0.0f);

    // UC_ELEVATOR_FIX_20261105: below now holds the static hit.
    if (result0 && !ElevatorCarFloorAboveStatic(transport, coord_x, coord_y, coord_z + 0.5f, below.getZ()))
        return false;

    return GetHitPosition(below);
}

float WorldPosition::GetTransporFloorOffset(uint32 entry)
{
    auto data = sGOStorage.LookupEntry<GameObjectInfo>(entry);
    switch (data->displayId)
    {
        case 3831: //Subway
            return -10.0f;
        case 807: //Vator
            return -1.25f;
        case 455: //Undervator
            return -0.46f;
        case 3015: //Boat
            return 6.0f;
        case 3031: //Zepelin
            return -17.0f;
        case 7087: //Moonspray
            return 4.88f;
        default:
            return 0.0f;
    }

    return 0.0f;
}

// UC_ELEVATOR_FIX_20261104: the Undercity elevator doors (UNDEADELEVATORDOOR.MDX, display
// 462; entries 20651/20653/20654/20656/20657 among others) are
// GAMEOBJECT_TYPE_TRANSPORT like the cars (UNDEADELEVATOR.MDX, display 455)
// but have no floor: every boarding placement ends with nocenter. A route leg
// over a door is walked; a door is never chosen as the car to board.
bool WorldPosition::IsPassengerTransport(uint32 entry)
{
    GameObjectInfo const* data = entry ? sGOStorage.LookupEntry<GameObjectInfo>(entry) : nullptr;
    if (!data)
        return true;

    switch (data->displayId)
    {
        case 462: // Undervator door
            return false;
        default:
            return true;
    }
}

bool WorldPosition::SetOnTransport(GenericTransport* transport, int32 startHeight, int32 endHeight)
{
    if (!transport)
        return false;
    
    WorldPosition transPos(transport);

    transPos.SetTranpotHeightToFloor(transport->GetEntry());

    if (sqDistance2d(transPos) > 1600)
        return false;

    WorldPosition start(*this), below(*this);

    start.setZ(transPos.getZ() + startHeight);
    below.setZ(transPos.getZ() + endHeight);

    bool result = VMAP::VMapFactory::createOrGetVMapManager()->getObjectHitPos(mapid, coord_x, coord_y, coord_z, below.getX(), below.getY(), below.getZ(), below.coord_x, below.coord_y, below.coord_z, 0.0f);

    // UC_ELEVATOR_FIX_20261105: below now holds the static hit; a parked car's
    // floor above it is still the deck (see ElevatorCarFloorAboveStatic).
    if (result && !ElevatorCarFloorAboveStatic(transport, coord_x, coord_y, start.getZ(), below.getZ()))
        return false;

    bool gotHit = start.GetHitPosition(below);

    if (gotHit)
        set(below);

    return gotHit;
}

namespace
{
    // TEMP (transport-deck-placement-v3): one TRANSPORT_PLACE_DIAG line per
    // teleport-boarding placement, explaining why the returned point passed.
    // Remove with the rest of this block once zeppelin placement is accepted
    // (see doc/TURTLE_DIAGNOSTICS.md).
    bool const kTransportPlaceDiag = true;

    enum DeckReject
    {
        DECK_OK = 0,
        DECK_NO_CENTER_FLOOR,   // candidate column has no deck within +-1 yd
        DECK_MARGIN,            // pre-existing 8-probe deck-margin test failed
        DECK_HOLE,              // footprint sample: no floor (stairwell, edge)
        DECK_RAISED,            // footprint sample: top surface above candidate
        DECK_LOWERED,           // footprint sample: surface below candidate
        DECK_STEP,              // footprint: discontinuity between rings
        DECK_HEADROOM,          // something overhead
        DECK_WALL,              // horizontal body-height ray blocked
        DECK_NAV_POINT,         // navmesh: no random point / outside old boarding area
        DECK_NAV_WALL,          // navmesh: walkable edge/wall closer than the margin
        DECK_REJECT_MAX
    };

    char const* const kDeckRejectNames[DECK_REJECT_MAX] =
    {
        "ok", "nocenter", "margin", "hole", "raised", "lowered", "step", "headroom", "wall", "navpoint", "navwall"
    };

    struct DeckFootprintStats
    {
        float minDz = 0.0f;     // lowest sample relative to candidate floor
        float maxDz = 0.0f;     // highest sample relative to candidate floor
        float maxStep = 0.0f;   // largest ring-to-ring change along a spoke
        uint32 samples = 0;
    };

    // First surface hit going straight down from above head height. Starting
    // above the body is the point: a ray that starts at floor+1 (as
    // SetOnTransport does) begins *inside/under* a cabin, stair housing or
    // sloped roof and reports the deck beneath it as free floor.
    bool SampleDeckTop(WorldPosition const& at, float topZ, float bottomZ, float& outZ)
    {
        WorldPosition from(at);
        from.setZ(topZ);
        WorldPosition to(at);
        to.setZ(bottomZ);

        if (!from.GetHitPosition(to))
            return false;

        outZ = to.getZ();
        return true;
    }

    // "Usable floor around the candidate": contiguous, level walkable surface
    // on concentric rings out to `radius`, sampled along 12 spokes. Every
    // sample must exist (no hole/stairwell/deck edge), be within
    // kLevel of the candidate floor (no raised housing, sloped roof, rail or
    // lower stair), and each ring may differ from the ring inside it on the
    // same spoke by at most kStep (no stair step or slope inside the
    // footprint). Purely relative to the candidate; floor offsets unchanged.
    DeckReject CheckUsableDeckFloor(WorldPosition const& pos, float radius, DeckFootprintStats& stats)
    {
        static float const kLevel = 0.4f;
        static float const kStep = 0.25f;
        static float const kRingSpacing = 0.5f;
        static uint32 const kSpokes = 12;

        float const floorZ = pos.getZ() - 0.1f;   // pos carries a +0.1 lift
        float const topZ = floorZ + 2.2f;
        float const bottomZ = floorZ - 1.0f;

        stats = DeckFootprintStats();

        float centerZ;
        if (!SampleDeckTop(pos, topZ, bottomZ, centerZ))
            return DECK_HOLE;

        ++stats.samples;

        float const centerDz = centerZ - floorZ;
        stats.minDz = stats.maxDz = centerDz;

        if (centerDz > kLevel)
            return DECK_RAISED;     // candidate lies under/inside a structure
        if (centerDz < -kLevel)
            return DECK_LOWERED;

        float prevZ[kSpokes];
        for (uint32 d = 0; d < kSpokes; ++d)
            prevZ[d] = centerZ;

        uint32 const rings = std::max<uint32>(1, uint32(std::ceil(radius / kRingSpacing)));

        for (uint32 r = 1; r <= rings; ++r)
        {
            float const dist = radius * float(r) / float(rings);

            for (uint32 d = 0; d < kSpokes; ++d)
            {
                float const angle = float(d) * 2.0f * M_PI_F / float(kSpokes);
                WorldPosition sample = pos + WorldPosition(0, std::cos(angle) * dist, std::sin(angle) * dist);

                float z;
                if (!SampleDeckTop(sample, topZ, bottomZ, z))
                    return DECK_HOLE;

                ++stats.samples;

                float const dz = z - floorZ;
                float const step = std::fabs(z - prevZ[d]);

                stats.minDz = std::min(stats.minDz, dz);
                stats.maxDz = std::max(stats.maxDz, dz);
                stats.maxStep = std::max(stats.maxStep, step);

                if (dz > kLevel)
                    return DECK_RAISED;
                if (dz < -kLevel)
                    return DECK_LOWERED;
                if (step > kStep)
                    return DECK_STEP;

                prevZ[d] = z;
            }
        }

        return DECK_OK;
    }

    // Open-space test (v2, unchanged apart from returning a reason): nothing
    // overhead and no vertical geometry within `clearance` at knee, waist and
    // chest height, using the normal static + dynamic line of sight.
    DeckReject CheckOpenDeckClearance(WorldPosition const& pos, float clearance)
    {
        WorldPosition overhead(pos);
        overhead.setZ(pos.getZ() + 2.2f);

        if (!pos.IsInLineOfSight(overhead, 0.3f))
            return DECK_HEADROOM;

        float const diagonal = clearance * 0.70710678f;
        float const directions[8][2] =
        {
            { clearance, 0.0f },
            {-clearance, 0.0f },
            { 0.0f, clearance },
            { 0.0f,-clearance },
            { diagonal, diagonal },
            { diagonal,-diagonal },
            {-diagonal, diagonal },
            {-diagonal,-diagonal }
        };

        float const bodyHeights[3] = { 0.5f, 1.0f, 1.5f };

        for (uint32 d = 0; d < 8; ++d)
        {
            WorldPosition side = pos + WorldPosition(0, directions[d][0], directions[d][1]);

            for (uint32 h = 0; h < 3; ++h)
                if (!pos.IsInLineOfSight(side, bodyHeights[h]))
                    return DECK_WALL;
        }

        return DECK_OK;
    }

    DeckReject CheckDeckPlacement(WorldPosition const& pos, WorldPosition const& transPos,
        GenericTransport* transport, float margin, bool mesaElevatorGeometryFix, DeckFootprintStats& stats)
    {
        float const diagonal = margin * 0.70710678f;
        float const offsets[8][2] =
        {
            { margin, 0.0f }, {-margin, 0.0f }, { 0.0f, margin }, { 0.0f,-margin },
            { diagonal, diagonal }, { diagonal,-diagonal }, {-diagonal, diagonal }, {-diagonal,-diagonal }
        };

        for (auto const& offset : offsets)
        {
            WorldPosition probe = pos + WorldPosition(0, offset[0], offset[1]);
            if (!probe.SetOnTransport(transport, 1, -1) ||
                probe.getZ() < transPos.getZ() - 1.0f || probe.getZ() > transPos.getZ() + 1.0f)
                return DECK_MARGIN;

            probe += WorldPosition(0, 0, 0, 0.1f);
            if (!mesaElevatorGeometryFix && !probe.isOnTransport(transport))
                return DECK_MARGIN;
        }

        DeckReject const floor = CheckUsableDeckFloor(pos, margin, stats);
        return floor == DECK_OK ? CheckOpenDeckClearance(pos, margin) : floor;
    }

    // Transport model navmesh (data/mmaps/goNNNN.mmap, loaded per displayId by
    // TransportMgr and already used by PathFinder for passengers). It is baked
    // from the same collision model, in model-local Detour coordinates
    // {y, z, x}, and its polygons are by construction walkable surface eroded
    // by the agent radius from every wall, railing, hole and deck edge. It is
    // used here only as a cheap candidate generator/pre-filter; the collision
    // checks below still decide. Falls back to the old random square when the
    // model has no navmesh or the transport is scaled (the navmesh is baked at
    // scale 1).
    struct TransportNavMesh
    {
        dtNavMeshQuery const* query = nullptr;
        float erosion = 0.0f;   // bake walkableRadius
    };

    float TransportNavRand()
    {
        return rand_norm_f();
    }

    TransportNavMesh GetTransportNavMesh(GenericTransport* transport)
    {
        TransportNavMesh nav;

        if (std::fabs(transport->GetObjectScale() - 1.0f) > 0.01f)
            return nav;

        dtNavMeshQuery const* query =
            MMAP::MMapFactory::createOrGetMMapManager()->GetModelNavMeshQuery(transport->GetDisplayId());

        if (!query || !query->getAttachedNavMesh())
            return nav;

        dtNavMesh const* mesh = query->getAttachedNavMesh();
        auto navRead = mesh->acquireRead();     // same contract as PathFinder
        for (int i = 0; i < mesh->getMaxTiles(); ++i)
        {
            dtMeshTile const* tile = mesh->getTile(i);
            if (tile && tile->header)
            {
                nav.query = query;
                nav.erosion = tile->header->walkableRadius;
                break;
            }
        }

        return nav;
    }

    // Sample a walkable point in model space and classify its wall clearance.
    // Return the candidate in world space using the native passenger transform.
    DeckReject RandomNavMeshDeckPoint(TransportNavMesh const& nav, GenericTransport* transport,
        float fullMargin, float relaxedMargin, bool& fullNavClearance, WorldPosition& out)
    {
        dtQueryFilter filter;
        // Same filter as the native Map::GetWalkRandomPosition() uses for
        // passengers on a transport model navmesh.
        filter.setIncludeFlags(NAV_GROUND);
        filter.setExcludeFlags(NAV_STEEP_SLOPES);

        auto navRead = nav.query->getAttachedNavMesh()->acquireRead();

        dtPolyRef ref = 0;
        float pt[3];

        if (dtStatusFailed(nav.query->findRandomPoint(&filter, TransportNavRand, &ref, pt)) || !ref)
            return DECK_NAV_POINT;

        // The navmesh already accounts for erosion. Detour reports the
        // search radius when there is no wall in range, so one query can
        // classify both margins.
        float const needed = std::max(0.0f, fullMargin - nav.erosion);

        fullNavClearance = true;
        if (needed > 0.0f)
        {
            float wallDist = 0.0f;
            float hitPos[3];
            float hitNormal[3];

            dtStatus const status = nav.query->findDistanceToWall(ref, pt, needed, &filter, &wallDist, hitPos, hitNormal);
            if (dtStatusFailed(status) || dtStatusDetail(status, DT_OUT_OF_NODES))
                return DECK_NAV_POINT;

            if (wallDist < std::max(0.0f, relaxedMargin - nav.erosion))
                return DECK_NAV_WALL;

            fullNavClearance = wallDist >= needed;
        }

        float x = pt[2];
        float y = pt[0];
        float z = pt[1];

        // Cheap level pre-filter in model space: only ~1/3 (boat) and ~1/9
        // (zeppelin) of the walkable navmesh area is main-deck level; roofs,
        // masts and the lower gondola are rejected here without a raycast.
        float const floorOffset = WorldPosition::GetTransporFloorOffset(transport->GetEntry());
        if (z < floorOffset - 1.0f || z > floorOffset + 1.0f)
            return DECK_NAV_POINT;

        float o = 0.0f;
        transport->CalculatePassengerPosition(x, y, z, &o);

        out = WorldPosition(transport->GetMapId(), x, y, z);
        return DECK_OK;
    }

    void LogTransportPlacement(GenericTransport* transport, char const* result, WorldPosition const& pos,
        float radius, DeckFootprintStats const& stats, uint32 tries, uint32 const (&rejects)[DECK_REJECT_MAX],
        bool usedNavMesh)
    {
        if (!kTransportPlaceDiag)
            return;

        // Failed placements repeat every tick while a bot waits at the dock;
        // keep those to one line per second server-wide. Successful boardings
        // are rare and always logged.
        if (!pos)
        {
            static std::atomic<long long> lastNoneMs(0);
            long long const nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            long long last = lastNoneMs.load();
            if (nowMs - last < 1000 || !lastNoneMs.compare_exchange_strong(last, nowMs))
                return;
        }

        GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(transport->GetEntry());

        WorldPosition local(pos);
        if (pos)
            local.CalculatePassengerOffset(transport);

        std::ostringstream rej;
        for (uint32 r = DECK_NO_CENTER_FLOOR; r < DECK_REJECT_MAX; ++r)
            rej << (r == DECK_NO_CENTER_FLOOR ? "" : ",") << kDeckRejectNames[r] << "=" << rejects[r];

        Log::Instance().out(LOG_BOT_DIAG,
            "TRANSPORT_PLACE_DIAG entry=%u display=%u result=%s source=%s tries=%u "
            "local=%.2f,%.2f,%.2f world=%.2f,%.2f,%.2f footprint=%.1f "
            "samples=%u dz=[%.2f,%.2f] maxstep=%.2f rejects={%s}",
            transport->GetEntry(), info ? info->displayId : 0, result,
            usedNavMesh ? "navmesh" : "square", tries,
            local.getX(), local.getY(), local.getZ(),
            pos.getX(), pos.getY(), pos.getZ(), radius,
            stats.samples, stats.minDz, stats.maxDz, stats.maxStep, rej.str().c_str());
    }
}

WorldPosition WorldPosition::RandomPointOnTrans(GenericTransport* transport, uint32 radius)
{
    std::vector<WorldPosition> path;
    return RandomPointOnTrans(transport, radius, nullptr, path);
}

WorldPosition WorldPosition::RandomPointOnTrans(GenericTransport* transport, uint32 radius, Player* botForPath, std::vector<WorldPosition>& path)
{
    if (!transport)
        return WorldPosition();

    GenericTransport* oldTrans = botForPath ? botForPath->GetTransport() : nullptr;
    WorldPosition transPos(transport);
    transPos.SetTranpotHeightToFloor(transport->GetEntry());
    WorldPosition bestPos;
    std::vector<WorldPosition> bestPath;

    static constexpr float kRelaxedRadius = 1.0f;
    static constexpr uint32 kMaxDeckAttempts = 100;
    struct DeckCandidate
    {
        WorldPosition pos;
        bool centerChecked;
    };
    std::array<DeckCandidate, kMaxDeckAttempts> relaxedCandidates;
    uint32 relaxedCount = 0;
    uint32 rejects[DECK_REJECT_MAX] = {};

    GameObjectInfo const* placeInfo = sGOStorage.LookupEntry<GameObjectInfo>(transport->GetEntry());
    float const fullMargin = placeInfo && placeInfo->displayId == 3031 ? 2.5f : 1.5f;

    // cmangos/playerbots a1b03ed: a Mesa elevator in its shaft can have
    // static geometry within five yards of a valid deck. Its center and
    // margin probes use SetOnTransport without the isOnTransport veto.
    bool const mesaElevatorGeometryFix = placeInfo && placeInfo->displayId == 360;
    TransportNavMesh const nav = botForPath ? TransportNavMesh() : GetTransportNavMesh(transport);
    float const maxCandidateDistSq = 2.0f * float(radius) * float(radius);

    auto checkCenter = [&](WorldPosition& pos)
    {
        // A nominal height is insufficient for teleport boarding. Walk-on
        // mode retains its path check and the Mesa elevator's center test.
        bool const centerHasFloor = pos.SetOnTransport(transport, 1, -1);
        if ((!botForPath || mesaElevatorGeometryFix) && !centerHasFloor)
        {
            ++rejects[DECK_NO_CENTER_FLOOR];
            return false;
        }

        if (pos.getZ() < transPos.getZ() - 1.0f || pos.getZ() > transPos.getZ() + 1.0f)
            return false;

        pos += WorldPosition(0, 0, 0, 0.1f);
        return mesaElevatorGeometryFix || pos.isOnTransport(transport);
    };

    uint32 tries = 0;
    for (; tries < kMaxDeckAttempts; ++tries)
    {
        WorldPosition pos;
        if (nav.query)
        {
            WorldPosition navPos;
            bool fullNavClearance;
            DeckReject const reason = RandomNavMeshDeckPoint(nav, transport, fullMargin, kRelaxedRadius,
                fullNavClearance, navPos);
            if (reason != DECK_OK)
            {
                ++rejects[reason];
                continue;
            }

            if (transPos.sqDistance2d(navPos) > maxCandidateDistSq)
            {
                ++rejects[DECK_NAV_POINT];
                continue;
            }

            // Navmesh supplies XY. Native collision finds the actual floor.
            pos = transPos;
            pos.setX(navPos.getX());
            pos.setY(navPos.getY());
            if (!fullNavClearance)
            {
                relaxedCandidates[relaxedCount++] = {pos, false};
                continue;
            }
        }
        else
        {
            // Existing candidate source for walk-on mode and for models
            // without a usable navmesh. All collision checks still apply.
            int32 const scaledRadius = int32(radius * 10);
            float const randomX = float(irand(-scaledRadius, scaledRadius)) / 10.0f;
            float const randomY = float(irand(-scaledRadius, scaledRadius)) / 10.0f;
            pos = transPos + WorldPosition(0, randomX, randomY);
        }

        if (!checkCenter(pos))
            continue;

        if (!botForPath)
        {
            DeckFootprintStats stats;
            DeckReject const reason = CheckDeckPlacement(pos, transPos, transport, fullMargin,
                mesaElevatorGeometryFix, stats);
            if (reason == DECK_OK)
            {
                LogTransportPlacement(transport, "full", pos, fullMargin, stats, tries + 1, rejects, nav.query != nullptr);
                path.clear();
                return pos;
            }

            ++rejects[reason];
            relaxedCandidates[relaxedCount++] = {pos, true};
            continue;
        }

        bestPos = pos;
        botForPath->SetTransport(transport);
        std::vector<WorldPosition> posPath = pos.getPathStepFrom(botForPath, botForPath, false);
        if (posPath.empty())
            continue;

        WorldPosition wantedEnd = pos;
        wantedEnd.CalculatePassengerOffset(transport);
        if (wantedEnd.sqDistance(posPath.back()) > 5.0f)
            continue;

        bestPath = posPath;
        if (bestPath.size() > 2)
            break;
    }

    if (!botForPath)
    {
        path.clear();
        // Reuse the same draws after the full search. Test the smaller
        // margin on the deck probes, floor footprint and free space.
        for (uint32 i = 0; i < relaxedCount; ++i)
        {
            DeckCandidate& candidate = relaxedCandidates[i];
            if (!candidate.centerChecked && !checkCenter(candidate.pos))
                continue;

            DeckFootprintStats stats;
            DeckReject const reason = CheckDeckPlacement(candidate.pos, transPos, transport, kRelaxedRadius,
                mesaElevatorGeometryFix, stats);
            if (reason == DECK_OK)
            {
                LogTransportPlacement(transport, "relaxed", candidate.pos, kRelaxedRadius, stats, tries, rejects, nav.query != nullptr);
                return candidate.pos;
            }
            ++rejects[reason];
        }

        LogTransportPlacement(transport, "none", WorldPosition(), kRelaxedRadius, DeckFootprintStats(),
            tries, rejects, nav.query != nullptr);
        return WorldPosition();
    }

    botForPath->SetTransport(oldTrans);
    path = bestPath;
    return bestPos;
}

std::vector<GridPair> WorldPosition::getGridPairs(const WorldPosition& secondPos) const
{
    std::vector<GridPair> retVec;

    int lx = std::min(getGridPair().x_coord, secondPos.getGridPair().x_coord);
    int ly = std::min(getGridPair().y_coord, secondPos.getGridPair().y_coord);
    int ux = std::max(getGridPair().x_coord, secondPos.getGridPair().x_coord);
    int uy = std::max(getGridPair().y_coord, secondPos.getGridPair().y_coord);
    int border = 1;

    lx = std::min(std::max(border, lx), MAX_NUMBER_OF_GRIDS - border);
    ly = std::min(std::max(border, ly), MAX_NUMBER_OF_GRIDS - border);
    ux = std::min(std::max(border, ux), MAX_NUMBER_OF_GRIDS - border);
    uy = std::min(std::max(border, uy), MAX_NUMBER_OF_GRIDS - border);

    for (int x = lx - border; x <= ux + border; x++)
    {
        for (int y = ly - border; y <= uy + border; y++)
        {
            retVec.push_back(GridPair(x, y));
        }
    }

    return retVec;
}

std::vector<WorldPosition> WorldPosition::fromGridPair(const GridPair& gridPair, uint32 mapId)
{
    std::vector<WorldPosition> retVec;
    GridPair g;

    for (uint32 d = 0; d < 4; d++)
    {
        g = gridPair;

        if (d == 1 || d == 2)
            g >> 1;
        if (d == 2 || d == 3)
            g += 1;

        retVec.push_back(WorldPosition(mapId, g));
    }
   
    return retVec;
}

std::vector<WorldPosition> WorldPosition::fromCellPair(const CellPair& cellPair) const
{
    std::vector<WorldPosition> retVec;
    CellPair p;

    for (uint32 d = 0; d < 4; d++)
    {
        p = cellPair;

        if (d == 1 || d == 2)
            p >> 1;
        if (d == 2 || d == 3)
            p += 1;

        retVec.push_back(WorldPosition(getMapId(), p));
    }
    return retVec;
}

std::vector<WorldPosition> WorldPosition::gridFromCellPair(const CellPair& cellPair) const
{    
    Cell c(cellPair);

    return fromGridPair(GridPair(c.GridX(), c.GridY()), getMapId());
}

std::vector<std::pair<int,int>> WorldPosition::getmGridPairs(const WorldPosition& secondPos) const
{
    std::vector<mGridPair> retVec;

    int lx = std::min(getmGridPair().first, secondPos.getmGridPair().first);
    int ly = std::min(getmGridPair().second, secondPos.getmGridPair().second);
    int ux = std::max(getmGridPair().first, secondPos.getmGridPair().first);
    int uy = std::max(getmGridPair().second, secondPos.getmGridPair().second);
    int border = 1;

    lx = std::min(std::max(border, lx), MAX_NUMBER_OF_GRIDS - border);
    ly = std::min(std::max(border, ly), MAX_NUMBER_OF_GRIDS - border);
    ux = std::min(std::max(border, ux), MAX_NUMBER_OF_GRIDS - border);
    uy = std::min(std::max(border, uy), MAX_NUMBER_OF_GRIDS - border);

    for (int x = lx - border; x <= ux + border; x++)
    {
        for (int y = ly - border; y <= uy + border; y++)
        {
            retVec.push_back(std::make_pair(x, y));
        }
    }

    return retVec;
}

std::vector<WorldPosition> WorldPosition::frommGridPair(const mGridPair& gridPair, uint32 mapId)
{
    std::vector<WorldPosition> retVec;
    mGridPair g;

    for (uint32 d = 0; d < 4; d++)
    {
        g = gridPair;

        if (d == 1 || d == 2)
            g.second++;
        if (d == 2 || d == 3)
            g.first++;

        retVec.push_back(WorldPosition(mapId, g));
    }

    return retVec;
}

bool WorldPosition::isVmapLoaded(uint32 /*mapId*/, int /*x*/, int /*y*/)
{
    // Penqle has no IsTileLoaded equivalent; assume true.
    return true;
}

bool WorldPosition::isMmapLoaded(uint32 mapId, uint32 instanceId, int x, int y)
{
#ifndef MANGOSBOT_TWO
    return MMAP::MMapFactory::createOrGetMMapManager()->IsMMapIsLoaded(mapId, x, y);
#else
    return MMAP::MMapFactory::createOrGetMMapManager()->IsMMapTileLoaded(mapId, instanceId, x, y);
#endif
}

bool WorldPosition::loadMapAndVMap(uint32 mapId, uint32 instanceId, int x, int y)
{
    std::string logName = "load_map_grid.csv";

    bool hasMmap = false;
    if (mapId == 0 || mapId == 1 || mapId == 530 || mapId == 571)
        hasMmap = isMmapLoaded(mapId, 0, x, y);
    else
        hasMmap = isMmapLoaded(mapId, instanceId, x, y);

    if (hasMmap)
        return true;

    if (sTravelMgr.IsBadMmap(mapId, x, y))
        return false;

    bool isLoaded = false;

    if (!hasMmap)
    {
#ifndef MANGOSBOT_TWO
        if (mapId == 0 || mapId == 1 || mapId == 530 || mapId == 571)
            isLoaded = MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), mapId, x, y);
        else
        {
            MMAP::MMapFactory::createOrGetMMapManager()->loadMapInstance(sWorld.GetDataPath(), mapId, instanceId);
            isLoaded = MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), mapId, x, y);
        }
#else
        if (mapId == 0 || mapId == 1 || mapId == 530 || mapId == 571)
        {
            isLoaded = MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), mapId, 0, x, y, 0);
        }
        else
        {
            bool loadedMap = MMAP::MMapFactory::createOrGetMMapManager()->GetNavMesh(mapId, instanceId);

            if (!loadedMap)
                loadedMap = MMAP::MMapFactory::createOrGetMMapManager()->loadMapInstance(sWorld.GetDataPath(), mapId, instanceId);

            if (loadedMap)
                isLoaded = MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), mapId, instanceId, x, y, 0);
        }
#endif


        //if (!isLoaded)
        //    sTravelMgr.AddBadMmap(mapId, x, y);
    }

    //if (!hasVmap)
    //{
    //    loadVMap(mapId, x, y);
    //}

    if (sPlayerbotAIConfig.hasLog(logName))
    {
        std::ostringstream out;
        out << sPlayerbotAIConfig.GetTimestampStr();
        out << "+00,\"mmap\", " << x << "," << y << "," << (sTravelMgr.IsBadMmap(mapId, x, y) ? "0" : "1") << ",";
        printWKT(frommGridPair(mGridPair(x, y), mapId), out, 1, true);
        sPlayerbotAIConfig.log(logName, out.str().c_str());
    }

    return isLoaded;
}

void WorldPosition::loadMapAndVMaps(const WorldPosition& secondPos, uint32 instanceId) const
{
    for (auto& grid : getmGridPairs(secondPos))
    {
        loadMapAndVMap(getMapId(), instanceId, grid.first, grid.second);
    }
}

void WorldPosition::unloadMapAndVMaps(uint32 mapId)
{
#ifndef MANGOSBOT_TWO
    //TerrainInfoAccess* terrain = reinterpret_cast<TerrainInfoAccess*>(const_cast<TerrainInfo*>(sTerrainMgr.LoadTerrain(mapId)));
    //terrain->UnLoadUnused();
#endif
}

bool WorldPosition::loadVMap(uint32 mapId, int x, int y)
{
    if (isVmapLoaded(mapId, x, y))
        return true;

    return VMAP::VMapFactory::createOrGetVMapManager()->loadMap(sWorld.GetDataPath().c_str(), mapId, x, y);
}

std::vector<WorldPosition> WorldPosition::fromPointsArray(const std::vector<G3D::Vector3>& path) const
{
    std::vector<WorldPosition> retVec;
    for (auto p : path)
        retVec.push_back(WorldPosition(getMapId(), p.x, p.y, p.z, getO()));

    return retVec;
}

std::vector<G3D::Vector3> WorldPosition::toPointsArray(const std::vector<WorldPosition>& path) const
{
    std::vector<G3D::Vector3> retVec;
    for (auto p : path)
        retVec.push_back(p.getVector3());

    return retVec;
}

namespace
{
    // SWIM_TERRAIN_GUARD_20261026: the module's own straight swim segments get
    // the same terrain and native WMO-liquid checks as the core, for bots.
    // Only called where a swim segment is about to be accepted.
    bool OrganicSwimGuard(Unit const* unit)
    {
        if (!unit || !sPlayerbotAIConfig.organicSwimTerrainGuard || unit->GetTransport() ||
            unit->GetTypeId() != TYPEID_PLAYER)
            return false;
        Player const* player = static_cast<Player const*>(unit);
        // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_SWIM_TERRAIN_GUARD: every bot (was
        // organic TESTBOTs only); never a real player. Config flag, transport
        // and player-type checks above are unchanged.
        return ai::GenericBotFixApplies(const_cast<Player*>(player));
    }

    void NoteSwimGuard(Unit const* unit, char const* where, WorldPosition const& from, WorldPosition const& to,
        char const* verdict = "declined")
    {
        if (!unit || unit->GetTypeId() != TYPEID_PLAYER)
            return;
        Player* player = const_cast<Player*>(static_cast<Player const*>(unit));
        if (!TravelMgr::OrganicDiagEnabled(player))
            return;
        char detail[200];
        snprintf(detail, sizeof(detail), "swim line under heightmap %s at=%s from=%.1f,%.1f,%.1f to=%.1f,%.1f,%.1f",
            verdict, where, from.getX(), from.getY(), from.getZ(), to.getX(), to.getY(), to.getZ());
        // SWIM_ESCAPE_THROTTLE_20261026 (B): one throttle key per bot and
        // call site (at=), no longer one per destination cell.
        uint32 const subject = organic_diag::SubjectFromTag(where);
        TravelMgr::LogOrganicDiag(player, organic_diag::Kind::SwimTerrain, subject, detail);
    }

    // SWIM_ESCAPE_THROTTLE_20261026 (A): the segment starts at the unit's own
    // position (within 1 yd), so the "already under the terrain" condition is
    // about the bot itself, not about a planned point further along a chain.
    bool StartsAtUnit(WorldPosition const& from, Unit const* unit)
    {
        if (!unit || unit->GetMapId() != from.getMapId())
            return false;
        float const dx = unit->GetPositionX() - from.getX();
        float const dy = unit->GetPositionY() - from.getY();
        float const dz = unit->GetPositionZ() - from.getZ();
        return dx * dx + dy * dy + dz * dz <= 1.0f;
    }

    bool SwimSegmentCutsTerrain(WorldPosition const& from, WorldPosition const& to, Unit const* unit, char const* where,
        bool allowVerticalEscape = false)
    {
        if (from.getMapId() != to.getMapId() || !OrganicSwimGuard(unit))
            return false;
        TerrainInfo const* terrain = from.getTerrain();
        if (!terrain)
            return false;
        auto height = [terrain](float x, float y) { return terrain->GetHeightStatic(x, y, 0.0f, false); };
        bool const cuts = SwimTerrainGuard::CutsTerrain(from.getX(), from.getY(), from.getZ(), to.getX(), to.getY(), to.getZ(),
            [terrain](float x, float y, float z) { return terrain->GetSwimGuardGround(x, y, z); });
        if (!cuts)
            return false;
        // SWIM_ESCAPE_THROTTLE_20261026 (A): only where the caller allows it
        // (the dive), only for the bot's own buried position, only straight up.
        if (allowVerticalEscape && StartsAtUnit(from, unit) &&
            SwimTerrainGuard::IsVerticalEscape(from.getX(), from.getY(), from.getZ(), to.getX(), to.getY(), to.getZ(), height))
        {
            NoteSwimGuard(unit, "dive_escape", from, to, "allowed");
            return false;
        }
        NoteSwimGuard(unit, where, from, to);
        return true;
    }

    // Water to land, after the navmesh and the water-to-water swim route have
    // both declined the segment. BuildUnderwaterPath only runs when both ends
    // are swimmable, and a mesh hole is PATHFIND_NORMAL|PATHFIND_NOT_USING_PATH,
    // which getPathStepFrom does not treat as a route. A collision-free step
    // toward land is. Callers chain steps, so this stays short.
    bool WaterToLandStep(WorldPosition const& from, WorldPosition const& to, Unit const* bot, std::vector<WorldPosition>& out)
    {
        out.clear();
        if (!bot || bot->GetTransport() || bot->IsFlying() || !bot->CanSwim())
            return false;
        if (from.getMapId() != to.getMapId())
            return false;

        TerrainInfo const* terrain = from.getTerrain();
        if (!terrain ||
            !terrain->IsSwimmable(from.getX(), from.getY(), from.getZ()) ||
            terrain->IsSwimmable(to.getX(), to.getY(), to.getZ()))
            return false;

        float const dist = from.distance(to);
        if (!(dist > 2.0f) || !std::isfinite(dist))
            return false;

        Map* map = bot->GetMap();
        if (!map || map->GetId() != from.getMapId())
            return false;

        WorldPosition const step = (to - from) / dist;
        float const maxStep = std::min(dist, 30.0f);

        for (float len = maxStep; len + 0.01f >= 2.0f; len -= 4.0f)
        {
            WorldPosition candidate = from + step * len;
            bool const columnWet = candidate.isInWater() || candidate.isUnderWater();
            if (columnWet)
            {
                if (!candidate.setAtWaterSurface())
                    candidate.setZ(from.getZ());
            }
            else
            {
                float const ground = candidate.getHeight();
                if (std::isfinite(ground) && ground > -100000.0f)
                    candidate.setZ(ground);
                else
                    candidate.setZ(from.getZ());
            }

            auto clearTo = [&](WorldPosition const& p)
            {
                return !map->FindCollisionModel(from.getX(), from.getY(), from.getZ(),
                    p.getX(), p.getY(), p.getZ()) &&
                    !SwimSegmentCutsTerrain(from, p, bot, "water_to_land"); // SWIM_TERRAIN_GUARD_20261026
            };

            if (!clearTo(candidate))
            {
                if (!columnWet)
                    continue;
                candidate.setZ(from.getZ());
                if (!clearTo(candidate))
                    continue;
            }

            if (candidate.sqDistance2d(to) + 1.0f >= from.sqDistance2d(to))
                continue;

            out.push_back(from);
            out.push_back(candidate);
            return true;
        }

        return false;
    }

    // A chest (or any other end) that sits in the liquid column. isUnderWater()
    // is false when the sample is a couple of yards under the heightmap floor;
    // the liquid surface is still the right test, and a point buried deeper
    // than interaction range stays unreachable.
    bool ColumnBelowLiquid(WorldPosition const& end)
    {
        if (end.isUnderWater())
            return true;

        float const water = end.getWaterLevel();
        if (!(water > -100000.0f) || water - end.getZ() <= 2.0f)
            return false;

        float const floorZ = end.getGroundLevel();
        return std::isfinite(floorZ) && end.getZ() >= floorZ - 5.0f;
    }
}

//A single pathfinding attempt from one position to another. Returns pathfinding status and path.
std::vector<WorldPosition> WorldPosition::getPathStepFrom(const WorldPosition& startPos, PathFinder& pathfinder, const Unit* bot, bool forceNormalPath) const
{
    std::hash<std::thread::id> hasher;
    uint32 instanceId;
    if (sTravelNodeMap.gethasToGen())
        instanceId = 0;
    else if (!bot || bot->GetMapId() != startPos.getMapId())
        instanceId = hasher(std::this_thread::get_id());
    else
        instanceId = bot->GetInstanceId();
    //Load mmaps and vmaps between the two points.

    loadMapAndVMaps(startPos, instanceId);

    PointsArray points;
    PathType type;

    WorldPosition start = startPos, end = *this;

    if (bot && bot->GetTransport())
    {
        start.CalculatePassengerOffset(bot->GetTransport());
        end.CalculatePassengerOffset(bot->GetTransport());
    }

    bool const ucCalculated = pathfinder.calculate(start.getVector3(), end.getVector3(), false);

    // SWIM_TERRAIN_GUARD_20261026: the core declined a swim line under the
    // heightmap for this bot (diagnostics only; the path is already safe).
    if (pathfinder.SwimTerrainGuardHit())
        NoteSwimGuard(bot, "core", start, end);

    points = pathfinder.getPath();

    if (bot && bot->GetTransport())
    {
        for (auto& p : points)
            bot->GetTransport()->CalculatePassengerPosition(p.x, p.y, p.z);
    }

    type = pathfinder.getPathType();
    uc_route_diag::Note("native from=%.2f,%.2f,%.2f to=%.2f,%.2f,%.2f type=0x%x points=%u swim_guard=%u calculated=%u", start.getX(), start.getY(), start.getZ(), end.getX(), end.getY(), end.getZ(), unsigned(type), unsigned(points.size()), unsigned(pathfinder.SwimTerrainGuardHit()), unsigned(ucCalculated));

    std::vector<WorldPosition> retvec = fromPointsArray(points);

    if (type == PATHFIND_INCOMPLETE)
    {
        WorldPosition lastPoint = retvec.back();

        float dist = lastPoint.distance(end);

        if (lastPoint.distance(end) < 50.0f && lastPoint.isUnderWater() && end.isUnderWater() && lastPoint.IsInLineOfSight(end))
        {
            if (dist < 5.0f)
                retvec.push_back(end);
            else
            {
                WorldPosition stepPoint = lastPoint + ((end - lastPoint) / dist * 5.0f);
                retvec.push_back(stepPoint);
            }

            return retvec;
        }
    }

    bool swimRoute = !forceNormalPath
        && retvec.size() >= 2
        && (type & PATHFIND_UNDERWATER)
        && (type & PATHFIND_NORMAL)
        && !(type & (PATHFIND_NOPATH | PATHFIND_SHORTCUT | PATHFIND_NOT_USING_PATH | PATHFIND_FLYPATH | PATHFIND_CASTER));

    // PathFinder tests this segment before BuildUnderwaterPath snaps the end
    // onto the liquid surface. The returned points are a different ray.
    if (swimRoute && bot && bot->GetMap())
    {
        bool const ucCollision = bot->GetMap()->FindCollisionModel(start.getX(), start.getY(), start.getZ(),
                end.getX(), end.getY(), end.getZ());
        uc_route_diag::Note("swim_collision blocked=%u", unsigned(ucCollision));
        if (ucCollision)
            swimRoute = false;
    }

    // SWIM_TERRAIN_GUARD_20261026: every leg of the swim route stays above the
    // heightmap (organic TESTBOTs; no-op for everyone else). The core already
    // declines such a line for them; this covers a PathFinder without that
    // owner. The short INCOMPLETE dive step above (<= 5 yd) is never judged
    // (SwimTerrainGuard::kEndSkip), so it is left as it was.
    if (swimRoute)
    {
        for (size_t i = 1; i < retvec.size(); ++i)
            if (SwimSegmentCutsTerrain(retvec[i - 1], retvec[i], bot, "swim_route"))
            {
                swimRoute = false;
                break;
            }
    }

    // A mesh path that stops on the surface is not the chest. Dive the last
    // stretch only when it is short and clear. A blocked hull stays blocked.
    // forceNormalPath is the jump check: that must stay on the mesh.
    if (!forceNormalPath && isUnderWater() && !retvec.empty() && !isPathTo(retvec, 1.0f))
        extendPathUnderWater(retvec, bot);

    if ((!forceNormalPath && type == PATHFIND_INCOMPLETE) || type == PATHFIND_NORMAL || swimRoute)
        return retvec;

    // Offsets above are transport-local. The swim step is a world segment,
    // and only from water onto land. Water-to-water stays on swimRoute.
    if (!forceNormalPath && bot && !bot->GetTransport())
    {
        std::vector<WorldPosition> shoreStep;
        if (WaterToLandStep(startPos, *this, bot, shoreStep))
            return shoreStep;
    }

    // FindWalkPoly refuses a polygon more than 3 yards above the query and
    // only searches 10 yards down, so a submerged end under a higher mesh
    // ledge comes back as a hole (NORMAL|NOT_USING_PATH) and was discarded.
    // Path to that ledge, then dive. A chord through a hull still fails in
    // extendPathUnderWater. Jump checks do not get here.
    if (!forceNormalPath && bot && !bot->GetTransport() && !bot->IsFlying() && bot->CanSwim() && ColumnBelowLiquid(*this))
    {
        float const water = getWaterLevel();
        std::vector<WorldPosition> bestProgress;
        float bestGain = 0.0f;
        float const lifts[] = {6.0f, 12.0f, 18.0f, 24.0f};

        for (float lift : lifts)
        {
            if (water > -100000.0f && getZ() + lift > water - 1.0f)
                break;

            WorldPosition stand = *this;
            stand.setZ(getZ() + lift);

            pathfinder.calculate(start.getVector3(), stand.getVector3(), false);
            PathType const standType = pathfinder.getPathType();
            std::vector<WorldPosition> standPath = fromPointsArray(pathfinder.getPath());

            if (standPath.empty() || (standType & (PATHFIND_NOPATH | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
                continue;

            if (stand.isPathTo(standPath, 5.0f))
            {
                if (extendPathUnderWater(standPath, bot))
                    return standPath;
                continue;
            }

            float const gain = start.distance(*this) - standPath.back().distance(*this);
            if (gain > bestGain && start.distance(standPath.back()) > sPlayerbotAIConfig.targetPosRecalcDistance)
            {
                bestGain = gain;
                bestProgress = std::move(standPath);
            }
        }

        if (!bestProgress.empty())
            return bestProgress;
    }

    uc_route_diag::Note("reject=native_type_not_accepted type=0x%x water_to_land_and_dive_failed=1", unsigned(type));
    return {};
}

std::vector<WorldPosition> WorldPosition::getPathStepFrom(const WorldPosition& startPos, const Unit* bot, bool forceNormalPath) const
{
    PathFinder pathfinder(bot);
    return getPathStepFrom(startPos, pathfinder, bot, forceNormalPath);
}

bool WorldPosition::isPathTo(const std::vector<WorldPosition>& path, float const maxDistance, float const maxZDistance) const
{
    float realMaxDistance = maxDistance ? maxDistance : sPlayerbotAIConfig.targetPosRecalcDistance;
    if (uc_route_diag::current)
        uc_route_diag::Note("endpoint_check empty=%u map_match=%u xy=%.2f limit=%.2f dz=%.2f zlimit=%.2f", unsigned(path.empty()), unsigned(!path.empty() && path.back().getMapId() == getMapId()), path.empty() ? -1.0f : std::sqrt(sqDistance2d(path.back())), realMaxDistance, path.empty() ? -1.0f : std::fabs(path.back().getZ() - getZ()), maxZDistance);
    return !path.empty() && path.back().getMapId() == getMapId() && sqDistance2d(path.back()) < realMaxDistance * realMaxDistance && abs(path.back().getZ() - getZ()) < maxZDistance;
};

bool WorldPosition::extendPathUnderWater(std::vector<WorldPosition>& path, Unit const* unit) const
{
    if (!ColumnBelowLiquid(*this) || path.empty() || path.back().getMapId() != getMapId())
        return false;

    if (isPathTo(path, 1.0f))
        return true;

    WorldPosition const& from = path.back();
    if (from.sqDistance2d(*this) > 20.0f * 20.0f)
        return false;
    if (from.distance(*this) > 40.0f)
        return false;

    if (!unit || unit->GetMapId() != getMapId() || !unit->GetMap())
        return false;

    // The last 3 yards are the chest's own volume (and a floor that can sit
    // a yard or two above a buried spawn). A hull that blocks the column
    // before that still rejects the dive. 3 yards is inside interact range.
    auto clearColumn = [&](WorldPosition const& aim)
    {
        if (unit->GetMap()->FindCollisionModel(from.getX(), from.getY(), from.getZ(), aim.getX(), aim.getY(), aim.getZ()))
            return false;
        // SWIM_TERRAIN_GUARD_20261026: the dive stays above the heightmap
        // (the last 3 yd, the chest's own volume, are not judged).
        // SWIM_ESCAPE_THROTTLE_20261026 (A): a buried bot may rise straight up.
        if (SwimSegmentCutsTerrain(from, aim, unit, "dive", true))
            return false;
        return from.IsInLineOfSight(aim);
    };

    bool clear = clearColumn(*this);
    if (!clear)
    {
        float const dist = from.distance(*this);
        if (dist > 3.0f)
        {
            WorldPosition const step = (*this - from) / dist;
            clear = clearColumn(from + step * (dist - 3.0f));
        }
    }

    if (!clear)
        return false;

    path.push_back(*this);
    return isPathTo(path, 1.0f);
}

bool WorldPosition::setAtWaterSurface()
{
    if (!isInWater() && !isUnderWater())
        return false;

    float waterLevel = getWaterLevel();
    if (waterLevel > -100000.0f)
    {
        coord_z = waterLevel + 0.5f;
        return true;
    }
    return false;
}


bool WorldPosition::cropPathTo(std::vector<WorldPosition>& path, const float maxDistance) const
{
    float realMaxDistance = maxDistance ? maxDistance : sPlayerbotAIConfig.targetPosRecalcDistance; 

    if (path.empty())
        return false;

   auto bestPos = std::min_element(path.begin(), path.end(), [this](WorldPosition i, WorldPosition j) {return this->sqDistance(i) < this->sqDistance(j); });

   if (bestPos == path.end())
       return false;

   bool insRange = this->sqDistance(*bestPos) <= realMaxDistance * realMaxDistance;

   path.erase(std::next(bestPos), path.end());

   return insRange;
}

//A sequential series of pathfinding attempts. Returns the complete path and if the patfinder eventually found a way to the destination.
std::vector<WorldPosition> WorldPosition::getPathFromPath(const std::vector<WorldPosition>& startPath, const Unit* bot, uint8 maxAttempt) const
{
    //We start at the end of the last path.
    WorldPosition currentPos = startPath.back();

    //No pathfinding across maps.
    if (getMapId() != currentPos.getMapId())
        return { };

    std::vector<WorldPosition> subPath, fullPath = startPath;

    std::hash<std::thread::id> hasher;
    uint32 instanceId;
    if (sTravelNodeMap.gethasToGen())
        instanceId = 0;
    else if (!bot || bot->GetMapId() != currentPos.getMapId())
        instanceId = hasher(std::this_thread::get_id());
    else
        instanceId = bot->GetInstanceId();
    //Load mmaps and vmaps between the two points.

    std::unique_ptr<PathFinder> pathfinder = nullptr;

    if (bot && instanceId == bot->GetInstanceId())
        pathfinder = std::make_unique<PathFinder>(bot);
    else
        pathfinder = std::make_unique<PathFinder>(getMapId(), instanceId);

    pathfinder->setAreaCost(NAV_AREA_WATER, 10.0f);
    pathfinder->setAreaCost(12, 5.0f);
    pathfinder->setAreaCost(13, 20.0f);

    //Limit the pathfinding attempts
    for (uint32 i = 0; i < maxAttempt; i++)
    {
        //Try to pathfind to this position.
        subPath = getPathStepFrom(currentPos, *pathfinder, bot);

        //If we could not find a path return what we have now.
        if (subPath.empty() || currentPos.distance(subPath.back()) < sPlayerbotAIConfig.targetPosRecalcDistance)
            break;

        //Append the path excluding the start (this should be the same as the end of the startPath)
        fullPath.insert(fullPath.end(), std::next(subPath.begin(), 1), subPath.end());

        //Are we there yet?
        if (isPathTo(subPath))
            break;

        //Continue pathfinding.
        currentPos = subPath.back();
    }

    return fullPath;
}

bool WorldPosition::ClosestCorrectPoint(float maxRange, float maxHeight, uint32 instanceId)
{
    MANGOS_ASSERT(std::isfinite(coord_x) && std::isfinite(coord_y) && std::isfinite(coord_z));

    MMAP::MMapManager* mmap = MMAP::MMapFactory::createOrGetMMapManager();

    MANGOS_ASSERT(mmap);

    dtNavMeshQuery const* query = mmap->GetNavMeshQuery(getMapId(), instanceId);

    if (!query || !query->getAttachedNavMesh())
        return false;

    float curPoint[VERTEX_SIZE] = {coord_y, coord_z, coord_x };
    float extend[VERTEX_SIZE] = { maxRange, maxHeight, maxRange };
    float newPoint[VERTEX_SIZE] = {};

    dtQueryFilter filter;
    dtPolyRef polyRef = INVALID_POLYREF;

    uint16 includeFlags = 0;
    uint16 excludeFlags = 0;

    includeFlags |= (NAV_GROUND );
    excludeFlags |= (NAV_MAGMA_SLIME | NAV_GROUND_STEEP | NAV_WATER);


    filter.setIncludeFlags(includeFlags);
    filter.setExcludeFlags(excludeFlags);

    dtStatus dtResult = query->findNearestPoly(curPoint, extend, &filter, &polyRef, newPoint);

    // A failed query need not write a point. Preserve the caller's position.
    if (!dtStatusSucceed(dtResult) || polyRef == INVALID_POLYREF ||
        !std::isfinite(newPoint[0]) || !std::isfinite(newPoint[1]) || !std::isfinite(newPoint[2]))
        return false;

    coord_y = newPoint[0];
    coord_z = newPoint[1];
    coord_x = newPoint[2];

    return true;
}

bool WorldPosition::GetReachableRandomPointOnGround(const Player* bot, const float radius, const bool randomRange) 
{
#ifndef MANGOSBOT_TWO         
    return getMap(bot ? bot->GetInstanceId() : getFirstInstanceId())->GetReachableRandomPointOnGround(coord_x, coord_y, coord_z, radius, randomRange);
#else
    return getMap(bot ? bot->GetInstanceId() : getFirstInstanceId())->GetReachableRandomPointOnGround(bot->GetPhaseMask(), coord_x, coord_y, coord_z, radius, randomRange);
#endif
}

bool WorldPosition::isUnderground() const
{
    float groundZ = getMap(getFirstInstanceId())->GetHeight(coord_x, coord_y, coord_z+0.5f, true), maxZ;
    maxZ = getTerrain()->GetWaterOrGroundLevel(coord_x, coord_y, coord_z + 0.5f, &groundZ, true);

    if (maxZ > INVALID_HEIGHT)
    {
        if (coord_z + 0.5f > maxZ)
            return false;
        else if (coord_z < groundZ)
            return true;
    }

    return true;
}

std::vector<WorldPosition> WorldPosition::ComputePathToRandomPoint(const Player* bot, const float radius, const bool randomRange)
{
    WorldPosition start = *this;

    float angle = rand_norm_f() * 2 * M_PI_F;
    float range = radius;

    if (randomRange)
        range *= rand_norm_f();

    coord_x += range * cos(angle);
    coord_y += range * sin(angle);

    PathFinder pathfinder(bot);

    pathfinder.setAreaCost(NAV_AREA_WATER, 10.0f);
    pathfinder.setAreaCost(12, 5.0f);
    pathfinder.setAreaCost(13, 20.0f);

    std::vector<WorldPosition> path = getPathStepFrom(start, pathfinder, bot);
    
    if (path.size())
        set(path.back());
    else
        set(start);

    return path;
}

uint32 WorldPosition::getUnitsAggro(const std::list<ObjectGuid>& units, const Player* bot) const
{
    uint32 count = 0;
    for (auto guid : units)
    {
        Unit* unit = GuidPosition(guid,bot).GetUnit(bot->GetInstanceId()); 
        
        if (!unit) continue; 
        
        if (this->sqDistance(unit) > unit->GetAttackDistance(bot) * unit->GetAttackDistance(bot))
            continue;

        count++;
    }

    return count;
};



bool FindPointCreatureData::operator()(CreatureDataPair const& dataPair)
{
    if (!entry || dataPair.second.creature_id[0] == entry)
        if ((!point || dataPair.second.position.mapid == point.getMapId()) && (!radius || point.sqDistance(WorldPosition(dataPair.second.position.mapid, dataPair.second.position.coord_x, dataPair.second.position.coord_y, dataPair.second.position.coord_z)) < radius * radius))
        {
            data.push_back(&dataPair);
        }

    return false;
}

bool FindPointGameObjectData::operator()(GameObjectDataPair const& dataPair)
{
    if (!entry || dataPair.second.id == entry)
        if ((!point || dataPair.second.position.mapid == point.getMapId()) && (!radius || point.sqDistance(WorldPosition(dataPair.second.position.mapid, dataPair.second.position.coord_x, dataPair.second.position.coord_y, dataPair.second.position.coord_z)) < radius * radius))
        {
            data.push_back(&dataPair);
        }

    return false;
}

std::vector<CreatureDataPair const*> WorldPosition::getCreaturesNear(const float radius, const uint32 entry) const
{
    FindPointCreatureData worker(*this, radius, entry);
    sObjectMgr.DoCreatureData(worker);
    return worker.GetResult();
}

std::vector<GameObjectDataPair const*> WorldPosition::getGameObjectsNear(const float radius, const uint32 entry) const
{
    FindPointGameObjectData worker(*this, radius, entry);
    sObjectMgr.DoGOData(worker);
    return worker.GetResult();
}
